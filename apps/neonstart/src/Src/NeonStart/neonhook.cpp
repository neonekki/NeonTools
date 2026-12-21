// NeonHook.dll: the only NeonStart code that runs inside explorer.exe. NeonStart.exe injects it into the taskbar thread with a
// WH_GETMESSAGE hook (HookInject). Inside explorer it:
// - stops twinui.dll registering the Win and Ctrl+Esc shell hotkeys, so Windows sends Progman WM_SYSCOMMAND SC_TASKLIST instead;
// - eats that message on Progman's thread and toggles NeonStart (the Win key);
// - eats left clicks on each taskbar's Start button and toggles NeonStart on release. The button never sees the press, so it
//   plays no click animation; its hover highlight stays. The stock menu never starts (issue #5).
// - catches touch, pen and keyboard presses of the button where Windows opens the stock menu: a message the button posts to
//   Progman (kStartClick, build 26300), and the immersive launcher's ShowStartView (older builds).
// Explorer never waits on NeonStart: it posts one message, or starts NeonStart.exe when the menu window is missing.
// Everything it does goes to %LOCALAPPDATA%\NeonStart\neonstart.log (neonlog.h).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <servprov.h>
#include <string.h>
#include <wchar.h>
#include "neonlog.h"

#define LOG(...) NeonLog(L"hook", __VA_ARGS__)

static HMODULE g_self;
static HHOOK g_prog, g_mouse;
static void** g_slot;  // twinui's import of ShellRegisterHotKey, while patched
static FARPROC g_real;  // user32's ShellRegisterHotKey
static HWND g_down;     // taskbar that got the last left button down
static bool g_on, g_openAtDown;
static ULONGLONG g_downAt;  // tick of the press g_down and g_openAtDown belong to
static wchar_t const* g_lastVia;  // route of the last Start button toggle
static HWND g_startDown;  // taskbar whose Start button got the eaten left button down
static ULONGLONG g_lastStart;  // tick of the last Start button toggle
static HANDLE g_patcher;       // the thread patching the launcher
static int g_progmanLogged;
// Posted to Progman by the Start button, after its own press animation (wParam 1; build 26300).
constexpr UINT kStartClick = WM_USER + 0x133;
static UINT g_toggleMsg, g_unhookMsg;
constexpr wchar_t kProp[] = L"NeonStart.Hooked";  // on Shell_TrayWnd: one copy of the hook per explorer

static void Patch(void** slot, void* to) {
  DWORD old;
  VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old);
  InterlockedExchangePointer(slot, to);
  VirtualProtect(slot, sizeof *slot, old, &old);
}

// ---- the Win key: twinui registers it with user32's ShellRegisterHotKey (ordinal 2671, not exported by name)

using RegisterFn = BOOL(WINAPI*)(HWND, int, UINT, UINT, HWND);
static BOOL WINAPI NoStartKeys(HWND hwnd, int id, UINT mods, UINT vk, HWND target) {
  if ((mods == MOD_WIN && vk == 0) || (mods == MOD_CONTROL && vk == VK_ESCAPE)) return FALSE;  // Win alone, Ctrl+Esc
  return reinterpret_cast<RegisterFn>(g_real)(hwnd, id, mods, vk, target);
}
static void NTAPI DropStartKeys(ULONG_PTR) {  // runs on the thread that registered them: ids 1 and 2 are Win and Ctrl+Esc
  const BOOL win = UnregisterHotKey(nullptr, 1), ctrlEsc = UnregisterHotKey(nullptr, 2);
  LOG(L"stock Win and Ctrl+Esc hotkeys dropped: %d %d", win, ctrlEsc);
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

// ---- telling NeonStart

// wParam bit 0: opened by the keyboard. Bit 1: the menu was open when the Start button was pressed, so the press closed it.
static void Toggle(HWND taskbar, WPARAM how) {
  if (HWND menu = FindWindowW(L"NeonStart.Menu", nullptr)) {
    DWORD pid = 0;
    GetWindowThreadProcessId(menu, &pid);
    AllowSetForegroundWindow(pid);  // explorer owns the input, so it can let the menu take focus
    const BOOL ok = PostMessageW(menu, g_toggleMsg, how, LPARAM(taskbar));
    LOG(L"toggle %llu posted to NeonStart (pid %lu): %d, error %lu", static_cast<unsigned long long>(how), pid, ok, ok ? 0 : GetLastError());
    return;
  }
  // Under NeonTools, Neond starts it, so NeonStart stays Neond's child (one group in Task Manager).
  if (HWND neond = FindWindowW(L"NeonTools.Neond", nullptr)) {
    DWORD pid = 0;
    GetWindowThreadProcessId(neond, &pid);
    AllowSetForegroundWindow(pid);  // Neond passes it on to NeonStart, which opens the menu
    const BOOL ok = PostMessageW(neond, RegisterWindowMessageW(L"NeonTools.OpenStart"), how, 0);
    LOG(L"toggle: NeonStart was not running, asked Neond (pid %lu): %d", pid, ok);
    if (ok) return;
  }
  // shortcut: a hung NeonStart gets the message late; the stock menu is no fallback since Enabled blocks its host
  wchar_t exe[MAX_PATH], cmd[MAX_PATH + 24] = L"\"";
  const DWORD n = GetModuleFileNameW(g_self, exe, MAX_PATH);
  wchar_t* slash = wcsrchr(exe, L'\\');
  if (!n || n == MAX_PATH || !slash || wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - exe), L"NeonTools.exe")) return LOG(L"toggle: no NeonTools.exe path");
  wcscat_s(cmd, exe);
  wcscat_s(cmd, L"\" -hooked -show");  // opens once loaded
  STARTUPINFOW si{sizeof si};
  PROCESS_INFORMATION pi;
  AllowSetForegroundWindow(ASFW_ANY);
  if (CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
    LOG(L"toggle: NeonStart was not running, started %s (pid %lu)", exe, pi.dwProcessId);
    CloseHandle(pi.hThread), CloseHandle(pi.hProcess);
  } else {
    LOG(L"toggle: NeonStart was not running, starting %s failed, error %lu", exe, GetLastError());
  }
}

// NeonStart sets this property while the menu is open. Its window stays visible through the close animation, so
// IsWindowVisible would swallow a click made during it.
static bool MenuOpen() {
  HWND menu = FindWindowW(L"NeonStart.Menu", nullptr);
  return menu && GetPropW(menu, L"NeonStart.Open");
}

// The Start button was clicked (or tapped, or pressed with the keyboard), by any route.
static void StartPressed(wchar_t const* via) {
  const ULONGLONG now = GetTickCount64();
  // one press can arrive by two routes; two clicks by the same route are two presses
  if (via != g_lastVia && now - g_lastStart < 300) return LOG(L"Start button via %s: same press as the last one, ignored", via);
  g_lastStart = now, g_lastVia = via;
  if (now - g_downAt > 1000) g_down = nullptr;  // an older taskbar press says nothing about this one
  const bool open = g_down ? g_openAtDown : MenuOpen();
  Toggle(g_down ? g_down : FindWindowW(L"Shell_TrayWnd", nullptr), open ? 2 : 0);
  LOG(L"Start button via %s, menu was %s", via, open ? L"open" : L"closed");
  g_down = nullptr;
}

// ---- the immersive launcher: builds that do not post kStartClick open the stock menu through its ShowStartView
// (IImmersiveLauncher, vtable slot 3, as in ExplorerPatcher). Build 26300 does not serve it (QueryService: E_NOTIMPL).

static const CLSID kImmersiveShell = {0xc2f03a33, 0x21f5, 0x47fa, {0xb4, 0xbb, 0x15, 0x63, 0x62, 0xa2, 0xf2, 0x39}};
static const GUID kLauncherService = {0x6f86e01c, 0xc649, 0x4d61, {0xbe, 0x23, 0xf1, 0x32, 0x2d, 0xde, 0xca, 0x9d}};
static const IID kLauncher = {0xd8d60399, 0xa0f1, 0xf987, {0x55, 0x51, 0x32, 0x1f, 0xd1, 0xb4, 0x98, 0x64}};
static void** g_showSlot;  // the launcher's ShowStartView, while patched
static void* g_realShow;

static HRESULT STDMETHODCALLTYPE ShowStartView(void*, int method, int flags) {
  LOG(L"launcher ShowStartView(method %d, flags %d)", method, flags);
  StartPressed(L"launcher");
  return S_OK;  // the stock menu stays closed; its host is blocked anyway
}

static DWORD WINAPI PatchLauncher(void*) {  // a thread of its own: explorer's threads never wait on COM here
  const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  IServiceProvider* shell = nullptr;
  IUnknown* launcher = nullptr;
  HRESULT hr = CoCreateInstance(kImmersiveShell, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&shell));
  if (SUCCEEDED(hr)) hr = shell->QueryService(kLauncherService, kLauncher, reinterpret_cast<void**>(&launcher));
  if (FAILED(hr) || !launcher) {
    LOG(L"launcher not served (0x%08X): the Start button must post kStartClick", static_cast<unsigned>(hr));
  } else {
    void** slot = *reinterpret_cast<void***>(launcher) + 3;
    HMODULE owner = nullptr;
    wchar_t path[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(*slot), &owner))
      GetModuleFileNameW(owner, path, MAX_PATH);
    wchar_t const* name = wcsrchr(path, L'\\') ? wcsrchr(path, L'\\') + 1 : path;
    // Only explorer's own launcher: a COM proxy (another apartment) has a vtable in combase, and patching that would be wrong.
    if (_wcsnicmp(name, L"twinui", 6)) {
      LOG(L"launcher's ShowStartView is in %s, not twinui: not patched", name);
    } else if (g_on && !g_showSlot) {
      g_realShow = *slot;
      g_showSlot = slot;
      Patch(slot, reinterpret_cast<void*>(ShowStartView));
      LOG(L"launcher's ShowStartView in %s patched", name);
    }
  }
  if (launcher) launcher->Release();
  if (shell) shell->Release();
  if (SUCCEEDED(init)) CoUninitialize();
  return 0;
}

// ---- leaving explorer

static DWORD WINAPI Unload(void*) {
  if (g_patcher) WaitForSingleObject(g_patcher, 10000);
  Sleep(1000);  // lets hook calls already running on explorer's threads return before the code goes away
  LOG(L"unloaded");
  FreeLibraryAndExitThread(g_self, 0);
}
static void Leave() {
  if (!g_on) return;
  g_on = false;
  UnhookWindowsHookEx(g_prog);
  UnhookWindowsHookEx(g_mouse);
  if (HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr)) RemovePropW(tray, kProp);
  // The Win key opens Windows' own menu again: without its hotkey Windows sends SC_TASKLIST, which Progman handles.
  const bool keys = g_slot && *g_slot == reinterpret_cast<void*>(NoStartKeys);
  const bool show = g_showSlot && *g_showSlot == reinterpret_cast<void*>(ShowStartView);
  if (keys) Patch(g_slot, reinterpret_cast<void*>(g_real));
  if (show) Patch(g_showSlot, g_realShow), g_showSlot = nullptr;
  // another program chained after a patch still calls in here: stay loaded
  const bool chained = (g_slot && !keys) || (g_showSlot && !show);
  LOG(L"leaving explorer%s", chained ? L", staying loaded: another program patched after NeonHook" : L"");
  if (!chained)
    if (HANDLE t = CreateThread(nullptr, 0, Unload, nullptr, 0, nullptr)) CloseHandle(t);
}

// ---- hooks

static LRESULT CALLBACK ProgmanHook(int code, WPARAM wp, LPARAM lp) {
  if (code == HC_ACTION && wp == PM_REMOVE) {
    MSG* m = reinterpret_cast<MSG*>(lp);
    if (m->message == WM_SYSCOMMAND && (m->wParam & 0xfff0) == SC_TASKLIST) {  // the Win key or Ctrl+Esc
      m->message = WM_NULL;
      Toggle(FindWindowW(L"Shell_TrayWnd", nullptr), 1);
      LOG(L"Win key");
    } else if (m->message == kStartClick && m->hwnd == GetShellWindow()) {  // the Start button, by mouse, touch, pen or keyboard
      m->message = WM_NULL;
      StartPressed(L"Progman message");
    } else if (m->message == g_unhookMsg) {
      m->message = WM_NULL;
      Leave();
    } else if (m->message >= WM_USER && m->message < WM_APP && m->hwnd == GetShellWindow() && g_progmanLogged++ < 200) {
      // shows which message a build's Start button posts, if it is a new one (the first 200, so it cannot fill the log)
      LOG(L"Progman got WM_USER+0x%X (wParam 0x%llX, lParam 0x%llX)", m->message - WM_USER, static_cast<unsigned long long>(m->wParam),
          static_cast<unsigned long long>(m->lParam));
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

// Eats left clicks on the Start buttons. Other presses on a taskbar pass through and are noted: a tap or pen press on Start
// arrives later by another route, after it has taken focus from an open NeonStart and closed it.
static LRESULT CALLBACK MouseHook(int code, WPARAM wp, LPARAM lp) {
  if (code == HC_ACTION) {
    auto* m = reinterpret_cast<MOUSEHOOKSTRUCT*>(lp);
    const bool down = wp == WM_LBUTTONDOWN || wp == WM_NCLBUTTONDOWN || wp == WM_LBUTTONDBLCLK || wp == WM_NCLBUTTONDBLCLK;
    if (down && (g_startDown = StartAt(m->hwnd, m->pt))) {
      g_openAtDown = MenuOpen();
      return 1;
    }
    if ((wp == WM_LBUTTONUP || wp == WM_NCLBUTTONUP) && g_startDown) {
      HWND bar = g_startDown;
      g_startDown = nullptr;
      if (StartAt(m->hwnd, m->pt) == bar) {  // released on the button: a click
        g_down = bar, g_downAt = GetTickCount64();
        StartPressed(L"mouse");
      }
      return 1;
    }
  }
  if (code == HC_ACTION && (wp == WM_LBUTTONDOWN || wp == WM_NCLBUTTONDOWN)) {
    HWND bar = GetAncestor(reinterpret_cast<MOUSEHOOKSTRUCT*>(lp)->hwnd, GA_ROOT);
    wchar_t cls[32];
    if (bar && GetClassNameW(bar, cls, 32) && (!wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd"))) {
      g_down = bar, g_downAt = GetTickCount64();
      g_openAtDown = MenuOpen();
    }
  }
  return CallNextHookEx(nullptr, code, wp, lp);
}

static void Enter() {
  wchar_t path[MAX_PATH] = L"?";
  GetModuleFileNameW(g_self, path, MAX_PATH);
  HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr), prog = GetShellWindow();
  if (!tray || !prog) return LOG(L"%s: no taskbar (%p) or Progman (%p) yet", path, tray, prog);
  if (HANDLE other = GetPropW(tray, kProp)) {  // another copy already runs in this explorer
    wchar_t otherPath[MAX_PATH] = L"?";
    GetModuleFileNameW(static_cast<HMODULE>(other), otherPath, MAX_PATH);
    return LOG(L"%s %s not started: explorer already runs %s%s", NEONSTART_VERSION, path, otherPath,
               other == g_self ? L"" : L" (an older copy: restart the PC to drop it)");
  }
  if (!LoadLibraryW(path)) return LOG(L"%s: pinning failed, error %lu", path, GetLastError());  // NeonStart removes the injection hook
  g_toggleMsg = RegisterWindowMessageW(L"NeonStart.Toggle");
  g_unhookMsg = RegisterWindowMessageW(L"NeonStart.Unhook");
  g_prog = SetWindowsHookExW(WH_GETMESSAGE, ProgmanHook, nullptr, GetWindowThreadProcessId(prog, nullptr));
  g_mouse = SetWindowsHookExW(WH_MOUSE, MouseHook, nullptr, GetCurrentThreadId());
  g_on = true;
  SetPropW(tray, kProp, HANDLE(g_self));
  LOG(L"%s %s in explorer: Progman hook %p, mouse hook %p", NEONSTART_VERSION, path, g_prog, g_mouse);
  if (g_patcher) CloseHandle(g_patcher);
  g_patcher = CreateThread(nullptr, 0, PatchLauncher, nullptr, 0, nullptr);
  g_real = GetProcAddress(GetModuleHandleW(L"user32.dll"), MAKEINTRESOURCEA(2671));
  HMODULE twinui = GetModuleHandleW(L"twinui.dll");
  if (!g_real || !twinui || !(g_slot = ImportSlot(twinui, "user32.dll", 2671)))
    return LOG(L"Win key hotkey not patched: ShellRegisterHotKey %p, twinui %p, import %p", g_real, twinui, g_slot);
  Patch(g_slot, reinterpret_cast<void*>(NoStartKeys));
  // twinui registered the keys at sign-in already: drop them on its own thread
  HWND shell = FindWindowW(L"ApplicationManager_ImmersiveShellWindow", nullptr);
  HANDLE t = shell ? OpenThread(THREAD_SET_CONTEXT, FALSE, GetWindowThreadProcessId(shell, nullptr)) : nullptr;
  if (t) QueueUserAPC(DropStartKeys, t, 0), CloseHandle(t);
  LOG(L"Win key hotkey patched; immersive shell window %p, thread %s", shell, t ? L"queued" : L"not found");
}

// NeonStart.exe's injection hook on the taskbar thread. The first message sets everything up; then NeonStart is told to remove
// the hook (WM_CLEAR to its hook window), which may take a few more messages.
extern "C" __declspec(dllexport) LRESULT CALLBACK HookInject(int code, WPARAM wp, LPARAM lp) {
  if (code == HC_ACTION) {
    if (!g_on) Enter();  // also after a Leave() whose unload has not run yet: Enter pins the DLL again
    if (HWND w = FindWindowW(L"NeonStart.HookWindow", nullptr)) PostMessageW(w, WM_CLEAR, 0, 0);
  }
  return CallNextHookEx(nullptr, code, wp, lp);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void*) {
  if (reason == DLL_PROCESS_ATTACH) g_self = inst, DisableThreadLibraryCalls(inst);
  return TRUE;
}