// PicoHook.dll: the only PicoStart code that runs inside explorer.exe. PicoStart.exe injects it into the taskbar thread with a
// WH_GETMESSAGE hook (HookInject). Inside explorer it:
// - stops twinui.dll registering the Win and Ctrl+Esc shell hotkeys, so Windows sends Progman WM_SYSCOMMAND SC_TASKLIST instead;
// - eats that message on Progman's thread and toggles PicoStart (the Win key);
// - eats left clicks on each taskbar's Start button, so the blocked stock menu never starts, and toggles PicoStart on release.
// Explorer never waits on PicoStart: it posts one message, or starts PicoStart.exe when the menu window is missing.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>
#include <wchar.h>

static HMODULE g_self;
static HHOOK g_prog, g_mouse;
static void** g_slot;  // twinui's import of ShellRegisterHotKey, while patched
static FARPROC g_real;  // user32's ShellRegisterHotKey
static HWND g_down;     // taskbar whose Start button got the left button down
static bool g_on, g_openAtDown;
static UINT g_toggleMsg, g_unhookMsg;
constexpr wchar_t kProp[] = L"PicoStart.Hooked";  // on Shell_TrayWnd: one copy of the hook per explorer

// ---- the Win key: twinui registers it with user32's ShellRegisterHotKey (ordinal 2671, not exported by name)

using RegisterFn = BOOL(WINAPI*)(HWND, int, UINT, UINT, HWND);
static BOOL WINAPI NoStartKeys(HWND hwnd, int id, UINT mods, UINT vk, HWND target) {
  if ((mods == MOD_WIN && vk == 0) || (mods == MOD_CONTROL && vk == VK_ESCAPE)) return FALSE;  // Win alone, Ctrl+Esc
  return reinterpret_cast<RegisterFn>(g_real)(hwnd, id, mods, vk, target);
}
static void NTAPI DropStartKeys(ULONG_PTR) {  // runs on the thread that registered them: ids 1 and 2 are Win and Ctrl+Esc
  UnregisterHotKey(nullptr, 1);
  UnregisterHotKey(nullptr, 2);
}

// The IAT slot through which `module` calls `ordinal` of `dll`, from the normal or the delay-load import table.
static void** ImportSlot(HMODULE module, char const* dll, WORD ordinal) {
  auto base = reinterpret_cast<BYTE*>(module);
  auto& dirs = reinterpret_cast<IMAGE_NT_HEADERS*>(base + reinterpret_cast<IMAGE_DOS_HEADER*>(base)->e_lfanew)->OptionalHeader.DataDirectory;
  auto find = [&](DWORD nameRva, DWORD iatRva, DWORD intRva) -> void** {
    if (!iatRva || !intRva || _stricmp(reinterpret_cast<char*>(base + nameRva), dll)) return nullptr;
    auto names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + intRva);
    auto slots = reinterpret_cast<void**>(base + iatRva);
    for (; names->u1.AddressOfData; ++names, ++slots)
      if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) && IMAGE_ORDINAL(names->u1.Ordinal) == ordinal) return slots;
    return nullptr;
  };
  if (DWORD rva = dirs[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress)
    for (auto d = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + rva); d->Name; ++d)
      if (auto s = find(d->Name, d->FirstThunk, d->OriginalFirstThunk)) return s;
  if (DWORD rva = dirs[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT].VirtualAddress)
    for (auto d = reinterpret_cast<IMAGE_DELAYLOAD_DESCRIPTOR*>(base + rva); d->DllNameRVA; ++d)
      if (auto s = find(d->DllNameRVA, d->ImportAddressTableRVA, d->ImportNameTableRVA)) return s;
  return nullptr;
}
static void Patch(void** slot, void* to) {
  DWORD old;
  VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old);
  InterlockedExchangePointer(slot, to);
  VirtualProtect(slot, sizeof *slot, old, &old);
}

// ---- telling PicoStart

// wParam bit 0: opened by the keyboard. Bit 1: the menu was open when the Start button was pressed, so the press closed it.
static void Toggle(HWND taskbar, WPARAM how) {
  if (HWND menu = FindWindowW(L"PicoStart.Menu", nullptr)) {
    DWORD pid = 0;
    GetWindowThreadProcessId(menu, &pid);
    AllowSetForegroundWindow(pid);  // explorer owns the input, so it can let the menu take focus
    PostMessageW(menu, g_toggleMsg, how, LPARAM(taskbar));
    return;
  }
  // shortcut: a hung PicoStart gets the message late; the stock menu is no fallback since Enabled blocks its host
  wchar_t exe[MAX_PATH], cmd[MAX_PATH + 24] = L"\"";
  const DWORD n = GetModuleFileNameW(g_self, exe, MAX_PATH);
  wchar_t* slash = wcsrchr(exe, L'\\');
  if (!n || n == MAX_PATH || !slash || wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - exe), L"PicoStart.exe")) return;
  wcscat_s(cmd, exe);
  wcscat_s(cmd, L"\" -hooked -show");  // opens once loaded
  STARTUPINFOW si{sizeof si};
  PROCESS_INFORMATION pi;
  AllowSetForegroundWindow(ASFW_ANY);
  if (CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) CloseHandle(pi.hThread), CloseHandle(pi.hProcess);
}

// ---- leaving explorer

static DWORD WINAPI Unload(void*) {
  Sleep(1000);  // lets hook calls already running on explorer's threads return before the code goes away
  FreeLibraryAndExitThread(g_self, 0);
}
static void Leave() {
  if (!g_on) return;
  g_on = false;
  UnhookWindowsHookEx(g_prog);
  UnhookWindowsHookEx(g_mouse);
  if (HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr)) RemovePropW(tray, kProp);
  // The Win key opens Windows' own menu again: without its hotkey Windows sends SC_TASKLIST, which Progman handles.
  const bool ours = g_slot && *g_slot == reinterpret_cast<void*>(NoStartKeys);
  if (ours) Patch(g_slot, reinterpret_cast<void*>(g_real));
  if (!g_slot || ours)  // another program chained after this patch still calls in here: stay loaded
    if (HANDLE t = CreateThread(nullptr, 0, Unload, nullptr, 0, nullptr)) CloseHandle(t);
}

// ---- hooks

static LRESULT CALLBACK ProgmanHook(int code, WPARAM wp, LPARAM lp) {
  if (code == HC_ACTION && wp == PM_REMOVE) {
    MSG* m = reinterpret_cast<MSG*>(lp);
    if (m->message == WM_SYSCOMMAND && (m->wParam & 0xfff0) == SC_TASKLIST) {  // the Win key or Ctrl+Esc
      m->message = WM_NULL;
      Toggle(FindWindowW(L"Shell_TrayWnd", nullptr), 1);
    } else if (m->message == g_unhookMsg) {
      m->message = WM_NULL;
      Leave();
    }
  }
  return CallNextHookEx(nullptr, code, wp, lp);
}

// The taskbar (main or secondary) whose Start button is under pt, or null. Only x is checked, as the button fills the bar.
static HWND StartAt(HWND hwnd, POINT pt) {
  HWND bar = GetAncestor(hwnd, GA_ROOT);
  wchar_t cls[32];
  if (!bar || !GetClassNameW(bar, cls, 32) || (wcscmp(cls, L"Shell_TrayWnd") && wcscmp(cls, L"Shell_SecondaryTrayWnd"))) return nullptr;
  HWND start = FindWindowExW(bar, nullptr, L"Start", nullptr);  // the legacy button window tracks the XAML button's place
  RECT r;
  if (!start || !GetWindowRect(start, &r)) return nullptr;
  r.right += MulDiv(1, GetDpiForWindow(bar), 96);  // its box is a pixel narrower than the XAML hit area
  return pt.x >= r.left && pt.x < r.right ? bar : nullptr;
}

static LRESULT CALLBACK MouseHook(int code, WPARAM wp, LPARAM lp) {
  if (code == HC_ACTION) {
    auto* m = reinterpret_cast<MOUSEHOOKSTRUCT*>(lp);
    const bool down = wp == WM_LBUTTONDOWN || wp == WM_NCLBUTTONDOWN || wp == WM_LBUTTONDBLCLK || wp == WM_NCLBUTTONDBLCLK;
    if (down && (g_down = StartAt(m->hwnd, m->pt))) {
      HWND menu = FindWindowW(L"PicoStart.Menu", nullptr);
      g_openAtDown = menu && IsWindowVisible(menu);
      return 1;
    }
    if ((wp == WM_LBUTTONUP || wp == WM_NCLBUTTONUP) && g_down) {
      HWND bar = g_down;
      g_down = nullptr;
      if (StartAt(m->hwnd, m->pt) == bar) Toggle(bar, g_openAtDown ? 2 : 0);  // released on the button: a click
      return 1;
    }
  }
  // Start clicks are eaten: reaching Windows' own button they start the blocked stock menu, which shows "Critical error" and
  // takes focus from PicoStart, closing it again.
  return CallNextHookEx(nullptr, code, wp, lp);
}

static void Enter() {
  HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr), prog = GetShellWindow();
  if (!tray || !prog || GetPropW(tray, kProp)) return;  // another copy already runs in this explorer
  wchar_t path[MAX_PATH];
  if (!GetModuleFileNameW(g_self, path, MAX_PATH) || !LoadLibraryW(path)) return;  // pinned: PicoStart removes the injection hook
  g_toggleMsg = RegisterWindowMessageW(L"PicoStart.Toggle");
  g_unhookMsg = RegisterWindowMessageW(L"PicoStart.Unhook");
  g_prog = SetWindowsHookExW(WH_GETMESSAGE, ProgmanHook, nullptr, GetWindowThreadProcessId(prog, nullptr));
  g_mouse = SetWindowsHookExW(WH_MOUSE, MouseHook, nullptr, GetCurrentThreadId());
  g_on = true;
  SetPropW(tray, kProp, HANDLE(g_self));
  g_real = GetProcAddress(GetModuleHandleW(L"user32.dll"), MAKEINTRESOURCEA(2671));
  HMODULE twinui = GetModuleHandleW(L"twinui.dll");
  if (!g_real || !twinui || !(g_slot = ImportSlot(twinui, "user32.dll", 2671))) return;
  Patch(g_slot, reinterpret_cast<void*>(NoStartKeys));
  // twinui registered the keys at sign-in already: drop them on its own thread
  if (HWND shell = FindWindowW(L"ApplicationManager_ImmersiveShellWindow", nullptr))
    if (HANDLE t = OpenThread(THREAD_SET_CONTEXT, FALSE, GetWindowThreadProcessId(shell, nullptr))) QueueUserAPC(DropStartKeys, t, 0), CloseHandle(t);
}

// PicoStart.exe's injection hook on the taskbar thread. The first message sets everything up; then PicoStart is told to remove
// the hook (WM_CLEAR to its hook window), which may take a few more messages.
extern "C" __declspec(dllexport) LRESULT CALLBACK HookInject(int code, WPARAM wp, LPARAM lp) {
  if (code == HC_ACTION) {
    if (!g_on) Enter();  // also after a Leave() whose unload has not run yet: Enter pins the DLL again
    if (HWND w = FindWindowW(L"PicoStart.HookWindow", nullptr)) PostMessageW(w, WM_CLEAR, 0, 0);
  }
  return CallNextHookEx(nullptr, code, wp, lp);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void*) {
  if (reason == DLL_PROCESS_ATTACH) g_self = inst, DisableThreadLibraryCalls(inst);
  return TRUE;
}
