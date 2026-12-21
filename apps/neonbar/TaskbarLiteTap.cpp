// TaskbarLiteTap.dll - XAML diagnostics TAP. It is loaded INTO explorer.exe (by
// TaskbarLite.exe, through a WH_CALLWNDPROC hook) and it is the piece that actually styles the
// taskbar:
//
//   Taskbar.TaskbarFrame > Grid#RootGrid > Taskbar.TaskbarBackground#BackgroundControl > Grid
//       > Rectangle#BackgroundFill     <- the taskbar background
//       > Rectangle#BackgroundStroke   <- the 1px separator line on top
//
// The fill is either cleared or painted with a colour + opacity, the stroke is cleared unless
// the user wants to keep the separator line, and the hover-preview flyout gets a clear, Windows'
// own grey, or a solid colour background.
//
// Why the DLL does the attaching itself: InitializeXamlDiagnosticsEx only works reliably when
// it is called from *inside* the XAML process (that is what TranslucentTB and the Windhawk
// taskbar mods do). Calling it from another process fails with 0x80070490 (ERROR_NOT_FOUND).
//
// Build: see README.md (MSVC, x64, static CRT).

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <new>
#include <stdarg.h>
#include <stdio.h>
#include <hstring.h>
#include <ocidl.h>
#include <inspectable.h>
#include <windows.ui.xaml.h>
#include <windows.ui.xaml.controls.h>
#include <windows.ui.xaml.media.h>
#include <windows.ui.xaml.shapes.h>
#include <xamlom.h>
#include <roapi.h>
#include <wrl/client.h>
#include <wrl/wrappers/corewrappers.h>
#include "settings_ini.h"

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Wrappers::HStringReference;

// Settings shared with TaskbarLite.exe through %APPDATA%\NeonBar\settings.ini (settings_ini.h).

// Preview window backgrounds: clear, Windows' own grey, or a solid colour.
static const DWORD kPreviewClear = 0;
static const DWORD kPreviewGray = 1;
static const DWORD kPreviewColor = 2;

struct Settings
{
    DWORD taskbarColor = 0x000000;
    DWORD taskbarOpacity = 0;          // percent; 0 means fully clear
    bool  removeSeparator = true;
    DWORD previewMode = kPreviewGray;
    DWORD previewColor = 0x000000;
    DWORD previewOpacity = 100;
    bool  menuColor = false;           // false leaves the menus at Windows' own look
    DWORD menuRgb = 0x000000;
    DWORD menuOpacity = 100;
};

static Settings ReadSettings()
{
    Settings s;
    wchar_t path[MAX_PATH];
    IniDoc d;
    IniInit(&d);
    if (SettingsFile(path, MAX_PATH)) IniLoadFile(&d, path);   // missing or unreadable: defaults
    IniReadDword(&d, L"TaskbarColor", &s.taskbarColor);
    if (!IniReadDword(&d, L"TaskbarOpacity", &s.taskbarOpacity)) s.taskbarOpacity = 0;
    if (s.taskbarOpacity > 100) s.taskbarOpacity = 100;

    DWORD sep = 1;
    if (IniReadDword(&d, L"RemoveSeparator", &sep)) s.removeSeparator = sep != 0;

    DWORD mode = 0;
    if (!IniReadDword(&d, L"PreviewMode", &mode) ||
        (mode != kPreviewClear && mode != kPreviewColor))
        mode = kPreviewGray;
    s.previewMode = mode;

    DWORD v = 0;
    if (IniReadDword(&d, L"PreviewColor", &v)) s.previewColor = v & 0xFFFFFF;
    if (IniReadDword(&d, L"PreviewOpacity", &v)) s.previewOpacity = v > 100 ? 100 : v;
    if (IniReadDword(&d, L"MenuMode", &v)) s.menuColor = v == 1;
    if (IniReadDword(&d, L"MenuColor", &v)) s.menuRgb = v & 0xFFFFFF;
    if (IniReadDword(&d, L"MenuOpacity", &v)) s.menuOpacity = v > 100 ? 100 : v;
    IniFree(&d);
    return s;
}

// A flyout adds several styled elements at once; within a second they share one read of the file.
static Settings CachedSettings(bool reload = false)
{
    static Settings s;
    static ULONGLONG at = 0;
    const ULONGLONG now = GetTickCount64();
    if (reload || !at || now - at > 1000) { s = ReadSettings(); at = now; }
    return s;
}

// The brush has to be created inside explorer's XAML runtime, on its UI thread (we are on it).
static ComPtr<ABI::Windows::UI::Xaml::Media::ISolidColorBrush> MakeSolidBrush(DWORD rgb, BYTE alpha)
{
    ComPtr<ABI::Windows::UI::Xaml::Media::ISolidColorBrush> brush;
    ComPtr<IActivationFactory> factory;
    HStringReference cls(RuntimeClass_Windows_UI_Xaml_Media_SolidColorBrush);
    if (FAILED(RoGetActivationFactory(cls.Get(), IID_PPV_ARGS(factory.GetAddressOf())))) return brush;
    ComPtr<IInspectable> instance;
    if (FAILED(factory->ActivateInstance(instance.GetAddressOf()))) return brush;
    if (FAILED(instance.As(&brush))) return brush;

    ABI::Windows::UI::Color c;
    c.A = alpha;
    c.R = (BYTE)((rgb >> 16) & 0xFF);
    c.G = (BYTE)((rgb >> 8) & 0xFF);
    c.B = (BYTE)(rgb & 0xFF);
    if (FAILED(brush->put_Color(c))) brush.Reset();
    return brush;
}

// ---------------------------------------------------------------------------------------------
// Parent links. FrameworkElement::Parent is null for elements created inside templates (the
// flyout fill is one), so the ancestry comes from the ParentChildRelation the diagnostics API
// hands us with every Add instead. This code runs inside explorer for every element of the
// taskbar's tree, so the table is fixed-size open addressing with a bounded probe: O(1), no
// allocations, no locks.
// ---------------------------------------------------------------------------------------------
static const int kLinkSlots = 4096;          // power of two, ~64 KB of pointers
static const int kLinkProbe = 16;            // bounded probe, keeps a miss cheap
static InstanceHandle g_linkKey[kLinkSlots];
static InstanceHandle g_linkValue[kLinkSlots];

static inline unsigned LinkHash(InstanceHandle h)
{
    unsigned long long x = (unsigned long long)h;
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    return (unsigned)x & (kLinkSlots - 1);
}

static void RememberLink(InstanceHandle child, InstanceHandle parent)
{
    if (!child) return;

    const unsigned start = LinkHash(child);
    unsigned i = start;
    for (int probes = 0; probes < kLinkProbe; probes++, i = (i + 1) & (kLinkSlots - 1))
    {
        if (g_linkKey[i] == child) { g_linkValue[i] = parent; return; }
        if (!g_linkKey[i]) { g_linkKey[i] = child; g_linkValue[i] = parent; return; }
    }
    g_linkKey[start] = child;                        // table crowded: drop one old entry
    g_linkValue[start] = parent;
}

static InstanceHandle ParentOf(InstanceHandle child)
{
    if (!child) return 0;

    unsigned i = LinkHash(child);
    for (int probes = 0; probes < kLinkProbe; probes++, i = (i + 1) & (kLinkSlots - 1))
    {
        if (g_linkKey[i] == child) return g_linkValue[i];
        if (!g_linkKey[i]) return 0;
    }
    return 0;
}

// Elements we have styled, so a second run of the exe can restyle them without a restart.
static const int kSlots = 16;
struct HandleList
{
    InstanceHandle h[kSlots];
    int n = 0;
};
static HandleList g_taskbarControls;
static HandleList g_taskbarFills;
static HandleList g_taskbarStrokes;
static HandleList g_previewFills;
static HandleList g_previewBorders;
static HandleList g_jumpBorders;      // ShellExperienceHost keeps its app menus alive between opens

static void Remember(IXamlDiagnostics* diag, HandleList& list, InstanceHandle h)
{
    for (int i = 0; i < list.n; i++)
        if (list.h[i] == h) return;

    if (list.n < kSlots) { list.h[list.n++] = h; return; }

    ComPtr<IInspectable> probe;
    for (int i = 0; i < list.n; i++)
        if (FAILED(diag->GetIInspectableFromHandle(list.h[i], probe.ReleaseAndGetAddressOf())))
        {
            list.h[i] = h;              // a closed flyout's slot: reuse it
            return;
        }
}

class Tap;

static Tap* g_instance = nullptr;   // live TAP, so a second run can restyle

// {A7D3F1C2-6B4E-4E8A-9C21-5D8E7B2F4A63}
static const CLSID CLSID_TaskbarLiteTap =
    { 0xa7d3f1c2, 0x6b4e, 0x4e8a, { 0x9c, 0x21, 0x5d, 0x8e, 0x7b, 0x2f, 0x4a, 0x63 } };

// The host creates this before installing the hook; we signal it once the tree is attached.
static const wchar_t* kReadyEventName = L"Local\\TaskbarLiteTapReady";

static HINSTANCE g_hinst = nullptr;
static bool g_isExplorer = true;    // false inside ShellExperienceHost (taskbar app menus)

static void TapLog(const char* fmt, ...)
{
    char buf[400];
    va_list a;
    va_start(a, fmt);
    vsnprintf(buf, sizeof(buf), fmt, a);
    va_end(a);

    wchar_t path[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, path)) return;
    if (wcscat_s(path, MAX_PATH, L"TaskbarLite.log") != 0) return;
    HANDLE f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD w;
    WriteFile(f, buf, (DWORD)lstrlenA(buf), &w, nullptr);
    WriteFile(f, "\r\n", 2, &w, nullptr);
    CloseHandle(f);
}

static void SignalReady()
{
    HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, kReadyEventName);
    if (!ev) return;
    SetEvent(ev);
    CloseHandle(ev);
}

class Tap;

class Tap final : public IObjectWithSite, public IVisualTreeServiceCallback2
{
    LONG m_ref = 1;
    ComPtr<IUnknown> m_site;
    ComPtr<IXamlDiagnostics> m_diag;
    ComPtr<IVisualTreeService> m_tree;
    int m_controls = 0;
    int m_fills = 0;
    int m_strokes = 0;
    int m_preview = 0;

    bool NameIs(InstanceHandle h, const wchar_t* name, bool exact)
    {
        ComPtr<IInspectable> obj;
        if (FAILED(m_diag->GetIInspectableFromHandle(h, obj.GetAddressOf()))) return false;
        ComPtr<ABI::Windows::UI::Xaml::IFrameworkElement> fe;
        if (FAILED(obj.As(&fe))) return false;

        HSTRING s = nullptr;
        if (FAILED(fe->get_Name(&s)) || !s) return false;
        UINT32 len = 0;
        const wchar_t* raw = WindowsGetStringRawBuffer(s, &len);
        const bool hit = raw && (exact ? wcscmp(raw, name) == 0 : wcsstr(raw, name) != nullptr);
        WindowsDeleteString(s);
        return hit;
    }

    bool AncestorIs(InstanceHandle h, const wchar_t* name, bool exact)
    {
        InstanceHandle p = ParentOf(h);
        for (int depth = 0; depth < 16 && p; depth++)
        {
            if (NameIs(p, name, exact)) return true;
            p = ParentOf(p);
        }
        return false;
    }

    // The taskbar's fill and stroke live under Taskbar.TaskbarBackground#BackgroundControl. The
    // hover-preview popup reuses the element names (BackgroundFill, BackgroundStroke) but its
    // container is HoverFlyoutBackgroundControl - or, on some builds, something else again. So
    // the exact "BackgroundControl" ancestor is the only reliable test: whatever is not under it
    // belongs to a preview and must be coloured, never hidden.
    bool ClassHas(InstanceHandle h, const wchar_t* part)
    {
        ComPtr<IInspectable> obj;
        if (FAILED(m_diag->GetIInspectableFromHandle(h, obj.GetAddressOf()))) return false;
        HSTRING s = nullptr;
        if (FAILED(obj->GetRuntimeClassName(&s)) || !s) return false;
        const wchar_t* raw = WindowsGetStringRawBuffer(s, nullptr);
        const bool hit = raw && wcsstr(raw, part) != nullptr;
        WindowsDeleteString(s);
        return hit;
    }

    // The ancestor must be the Taskbar.TaskbarBackground named BackgroundControl, the same test
    // that finds the control itself. A preview popup that reuses the name has another type. The
    // old extra "RootGrid ancestor" test failed on 26300 updates that dropped that Grid.
    bool UnderTaskbarBackground(InstanceHandle h)
    {
        InstanceHandle p = ParentOf(h);
        for (int depth = 0; depth < 16 && p; depth++)
        {
            if (NameIs(p, L"BackgroundControl", true) && ClassHas(p, L"TaskbarBackground")) return true;
            p = ParentOf(p);
        }
        return false;
    }

    bool SetOpacity(InstanceHandle h, double v)
    {
        ComPtr<IInspectable> obj;
        if (FAILED(m_diag->GetIInspectableFromHandle(h, obj.GetAddressOf()))) return false;
        ComPtr<ABI::Windows::UI::Xaml::IUIElement> ui;
        if (FAILED(obj.As(&ui))) return false;
        return SUCCEEDED(ui->put_Opacity(v));
    }

    bool PaintSolid(InstanceHandle h, DWORD rgb, BYTE alpha)
    {
        ComPtr<IInspectable> obj;
        if (FAILED(m_diag->GetIInspectableFromHandle(h, obj.GetAddressOf()))) return false;
        ComPtr<ABI::Windows::UI::Xaml::Shapes::IShape> shape;
        if (FAILED(obj.As(&shape))) return false;

        ComPtr<ABI::Windows::UI::Xaml::Media::ISolidColorBrush> brush = MakeSolidBrush(rgb, alpha);
        if (!brush) { TapLog("[tap] could not create a solid brush"); return false; }

        ComPtr<ABI::Windows::UI::Xaml::Media::IBrush> asBrush;
        brush.As(&asBrush);
        if (FAILED(shape->put_Fill(asBrush.Get()))) { TapLog("[tap] put_Fill failed"); return false; }

        ComPtr<ABI::Windows::UI::Xaml::IUIElement> ui;
        if (SUCCEEDED(obj.As(&ui))) ui->put_Opacity(1.0);
        return true;
    }

    void StyleTaskbarControl(InstanceHandle h, const Settings& s)
    {
        SetOpacity(h, s.taskbarOpacity == 0 ? 0.0 : 1.0);
        ++m_controls;
    }

    void StyleTaskbarFill(InstanceHandle h, const Settings& s)
    {
        if (s.taskbarOpacity == 0)
            SetOpacity(h, 0.0);
        else
            PaintSolid(h, s.taskbarColor, (BYTE)((s.taskbarOpacity * 255) / 100));
        ++m_fills;
    }

    void StyleTaskbarStroke(InstanceHandle h, const Settings& s)
    {
        SetOpacity(h, s.removeSeparator ? 0.0 : 1.0);
        ++m_strokes;
    }

    // Clear mode: hide the fill and blank the containers around it. Windows' grey option writes
    // nothing except restoring the fill, so the popup is left exactly as the shell built it.
    void ClearPreviewFill(InstanceHandle h)
    {
        SetOpacity(h, 0.0);

        InstanceHandle p = ParentOf(h);
        for (int depth = 0; depth < 4 && p; depth++)
        {
            ComPtr<IInspectable> obj;
            ComPtr<ABI::Windows::UI::Xaml::Controls::IPanel> panel;
            if (SUCCEEDED(m_diag->GetIInspectableFromHandle(p, obj.GetAddressOf())) &&
                SUCCEEDED(obj.As(&panel)))
                panel->put_Background(nullptr);
            p = ParentOf(p);
        }
    }

    // The visible popup is Rectangle#BackgroundFill, carrying an AcrylicBrush the shell applies
    // after the element is added, inside Border#HoverFlyoutBackground. Setting the fill's brush
    // does not stick (the shell overwrites it), but the border around it is never touched by the
    // shell, so the colour goes there while the acrylic fill is hidden.
    InstanceHandle FindPreviewBorder(InstanceHandle h)
    {
        InstanceHandle p = ParentOf(h);
        for (int depth = 0; depth < 8 && p; depth++)
        {
            if (NameIs(p, L"HoverFlyoutBackground", true)) return p;
            p = ParentOf(p);
        }
        return 0;
    }

    // These borders carry the shell's acrylic brush. It is kept the first time a border is
    // painted, so switching back to Windows default puts the acrylic back.
    InstanceHandle m_jumpOrigHandle[kSlots] = {};
    ComPtr<ABI::Windows::UI::Xaml::Media::IBrush> m_jumpOrigBrush[kSlots];

    void StyleJumpBorder(InstanceHandle h, const Settings& s)
    {
        ComPtr<IInspectable> obj;
        ComPtr<ABI::Windows::UI::Xaml::Controls::IBorder> b;
        if (FAILED(m_diag->GetIInspectableFromHandle(h, obj.GetAddressOf())) || FAILED(obj.As(&b))) return;

        int slot = -1;
        for (int i = 0; i < kSlots && slot < 0; i++)
            if (m_jumpOrigHandle[i] == h) slot = i;

        if (!s.menuColor)
        {
            if (slot >= 0) b->put_Background(m_jumpOrigBrush[slot].Get());
            return;
        }
        if (slot < 0)
        {
            for (int i = 0; i < kSlots && slot < 0; i++)
                if (!m_jumpOrigHandle[i]) slot = i;
            if (slot < 0) slot = (int)(h % kSlots);       // full: reuse a slot of a closed menu
            m_jumpOrigHandle[slot] = h;
            m_jumpOrigBrush[slot].Reset();
            b->get_Background(m_jumpOrigBrush[slot].GetAddressOf());
        }
        PaintPreviewBorder(h, s.menuRgb, (BYTE)((s.menuOpacity * 255) / 100));
    }

    void PaintPreviewBorder(InstanceHandle border, DWORD rgb, BYTE alpha)
    {
        ComPtr<IInspectable> obj;
        if (FAILED(m_diag->GetIInspectableFromHandle(border, obj.GetAddressOf()))) return;
        ComPtr<ABI::Windows::UI::Xaml::Controls::IBorder> b;
        if (FAILED(obj.As(&b))) return;

        ComPtr<ABI::Windows::UI::Xaml::Media::IBrush> brush;
        if (alpha)
        {
            ComPtr<ABI::Windows::UI::Xaml::Media::ISolidColorBrush> solid = MakeSolidBrush(rgb, alpha);
            if (solid) solid.As(&brush);
        }
        b->put_Background(brush.Get());       // null restores the transparent default
    }

    // The Border is its own element in the tree, so style it the moment it appears rather than
    // relying on walking the fill's parents back to it: the ancestry of template-built elements
    // is not always complete by the time the flyout's fill shows up.
    void StylePreviewBorder(InstanceHandle h, const Settings& s)
    {
        if (s.previewMode == kPreviewColor)
            PaintPreviewBorder(h, s.previewColor,
                               (BYTE)((s.previewOpacity * 255) / 100));
        else
            PaintPreviewBorder(h, 0, 0);
    }

    void StylePreviewFill(InstanceHandle h, const Settings& s)
    {
        if (s.previewMode == kPreviewClear)
        {
            ClearPreviewFill(h);
            InstanceHandle border = FindPreviewBorder(h);
            if (border) PaintPreviewBorder(border, 0, 0);
        }
        else if (s.previewMode == kPreviewColor)
        {
            SetOpacity(h, 0.0);               // hide the shell's acrylic fill
            // The border usually arrived as its own element already; this walk is only a fallback
            // for a flyout whose ancestry happens to be complete.
            InstanceHandle border = FindPreviewBorder(h);
            if (border)
                PaintPreviewBorder(border, s.previewColor,
                                   (BYTE)((s.previewOpacity * 255) / 100));
        }
        else
        {
            // Windows default: put the fill back and drop any border tint.
            SetOpacity(h, 1.0);
            InstanceHandle border = FindPreviewBorder(h);
            if (border) PaintPreviewBorder(border, 0, 0);
        }
        ++m_preview;
    }

    // MenuFlyoutPresenter.Background has no visible effect in the shell's menus, so the colour
    // goes on the Border around the presenter's ScrollViewer, which draws the menu's surface.
    void PaintMenu(InstanceHandle scroller, const Settings& s)
    {
        ComPtr<IInspectable> obj;
        ComPtr<ABI::Windows::UI::Xaml::Controls::IBorder> border;
        const InstanceHandle parent = ParentOf(scroller);
        if (!parent || FAILED(m_diag->GetIInspectableFromHandle(parent, obj.GetAddressOf())) ||
            FAILED(obj.As(&border)))
        {
            TapLog("[tap] menu border not found");
            return;
        }

        ComPtr<ABI::Windows::UI::Xaml::Media::ISolidColorBrush> solid =
            MakeSolidBrush(s.menuRgb, (BYTE)((s.menuOpacity * 255) / 100));
        ComPtr<ABI::Windows::UI::Xaml::Media::IBrush> brush;
        if (solid) solid.As(&brush);
        if (!brush || FAILED(border->put_Background(brush.Get()))) TapLog("[tap] menu colour failed");
    }

public:
    // IUnknown (one AddRef/Release covers both bases)
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IObjectWithSite))
            *ppv = static_cast<IObjectWithSite*>(this);
        else if (riid == __uuidof(IVisualTreeServiceCallback) || riid == __uuidof(IVisualTreeServiceCallback2))
            *ppv = static_cast<IVisualTreeServiceCallback2*>(this);
        else { *ppv = nullptr; return E_NOINTERFACE; }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }
    STDMETHODIMP_(ULONG) Release() override
    {
        ULONG r = InterlockedDecrement(&m_ref);
        if (!r) delete this;
        return r;
    }

    // IObjectWithSite - called by the XAML diagnostics infrastructure inside explorer.
    STDMETHODIMP SetSite(IUnknown* site) override
    {
        m_site = site;
        if (!site)
        {
            // Detached: a later run of the exe must not reach a released TAP.
            if (g_instance == this) g_instance = nullptr;
            m_tree.Reset();
            m_diag.Reset();
            return S_OK;
        }
        g_instance = this;
        // The replay below lists everything again, with this instance's handles.
        g_taskbarControls.n = g_taskbarFills.n = g_taskbarStrokes.n = 0;
        g_previewFills.n = g_previewBorders.n = g_jumpBorders.n = 0;

        HRESULT hr = site->QueryInterface(IID_PPV_ARGS(m_diag.GetAddressOf()));
        if (FAILED(hr)) { TapLog("[tap] no IXamlDiagnostics hr=0x%08X", (unsigned)hr); return hr; }

        ComPtr<IVisualTreeService> tree;
        hr = m_diag.As(&tree);
        if (FAILED(hr)) { TapLog("[tap] no IVisualTreeService hr=0x%08X", (unsigned)hr); return hr; }
        m_tree = tree;

        // Replays the existing tree as Add mutations, then keeps new elements coming.
        hr = m_tree->AdviseVisualTreeChange(this);

        // One summary line: the log is the only trace we get out of explorer, and a line per
        // element made it unreadable.
        const Settings s = ReadSettings();
        TapLog("[tap] attached hr=0x%08X: taskbar %s, separator %s, preview %s, %d element(s)",
               (unsigned)hr,
               s.taskbarOpacity == 0 ? "clear" : "coloured",
               s.removeSeparator ? "removed" : "kept",
               s.previewMode == kPreviewClear ? "clear"
                   : (s.previewMode == kPreviewColor ? "colour" : "windows default"),
               m_controls + m_fills + m_strokes + m_preview);
        return hr;
    }
    STDMETHODIMP GetSite(REFIID riid, void** ppv) override
    {
        return m_site ? m_site->QueryInterface(riid, ppv) : E_FAIL;
    }

    // Called when the exe runs again while this TAP is still attached, so changed settings take
    // effect without an explorer restart.
    void RefreshStyles()
    {
        const Settings s = CachedSettings(true);

        for (int i = 0; i < g_taskbarControls.n; i++) StyleTaskbarControl(g_taskbarControls.h[i], s);
        for (int i = 0; i < g_taskbarFills.n; i++) StyleTaskbarFill(g_taskbarFills.h[i], s);
        for (int i = 0; i < g_taskbarStrokes.n; i++) StyleTaskbarStroke(g_taskbarStrokes.h[i], s);
        for (int i = 0; i < g_previewFills.n; i++) StylePreviewFill(g_previewFills.h[i], s);
        for (int i = 0; i < g_previewBorders.n; i++) StylePreviewBorder(g_previewBorders.h[i], s);
        for (int i = 0; i < g_jumpBorders.n; i++) StyleJumpBorder(g_jumpBorders.h[i], s);
        if (!g_isExplorer) return;            // ShellExperienceHost refreshes on every menu open

        TapLog("[tap] settings re-applied: taskbar %s, separator %s, preview %s",
               s.taskbarOpacity == 0 ? "clear" : "coloured",
               s.removeSeparator ? "removed" : "kept",
               s.previewMode == kPreviewClear ? "clear"
                   : (s.previewMode == kPreviewColor ? "colour" : "windows default"));
    }

    // IVisualTreeServiceCallback
    STDMETHODIMP OnVisualTreeChange(ParentChildRelation rel, VisualElement el, VisualMutationType type) override
    {
        if ((int)type != 0 || g_instance != this) return S_OK;   // 0 == Add; an older attach is done
        if (!el.Handle || !el.Name || !el.Type) return S_OK;

        // Links are kept for every element (the ancestry of the ones we style runs through
        // unnamed containers), but nothing else happens until a name we style shows up: the
        // ancestor walk and the settings read are only paid for those few elements.
        RememberLink(el.Handle, rel.Parent);

        const bool isControl = wcsstr(el.Type, L"TaskbarBackground") != nullptr &&
                               wcscmp(el.Name, L"BackgroundControl") == 0;
        const bool isRectangle = wcsstr(el.Type, L"Rectangle") != nullptr;
        const bool isFill = isRectangle && wcscmp(el.Name, L"BackgroundFill") == 0;
        const bool isStroke = isRectangle && wcscmp(el.Name, L"BackgroundStroke") == 0;
        const bool isPreviewBorder = wcsstr(el.Type, L"Border") != nullptr &&
                                     wcscmp(el.Name, L"HoverFlyoutBackground") == 0;
        // The menu's ScrollViewer: its parent is the Border that draws the menu background.
        const bool isMenu = wcsstr(el.Type, L"ScrollViewer") != nullptr &&
                            wcscmp(el.Name, L"MenuFlyoutPresenterScrollViewer") == 0;
        // A taskbar app's right-click menu (ShellExperienceHost): JumpListRestyledAcrylic covers it
        // on current builds, JumpListAcrylic and SystemItemsAcrylic (Close window, End task) are
        // its two halves on others.
        const bool isJumpList = wcsstr(el.Type, L"Border") != nullptr &&
                                (wcscmp(el.Name, L"JumpListRestyledAcrylic") == 0 ||
                                 wcscmp(el.Name, L"JumpListAcrylic") == 0 ||
                                 wcscmp(el.Name, L"SystemItemsAcrylic") == 0);
        if (!isControl && !isFill && !isStroke && !isPreviewBorder && !isMenu && !isJumpList) return S_OK;
        // Outside explorer only menus are styled: other shell surfaces reuse the taskbar's names.
        if (!g_isExplorer && !isMenu && !isJumpList) return S_OK;

        const Settings s = CachedSettings();

        // The taskbar's right-click menu and the Start button's (Win+X); both are XAML
        // MenuFlyouts in explorer. Menus are rebuilt on every open, so nothing is remembered.
        if (isJumpList)
        {
            Remember(m_diag.Get(), g_jumpBorders, el.Handle);
            StyleJumpBorder(el.Handle, s);
            return S_OK;
        }

        if (isMenu)
        {
            if (s.menuColor) PaintMenu(el.Handle, s);
            return S_OK;
        }

        if (isPreviewBorder)
        {
            Remember(m_diag.Get(), g_previewBorders, el.Handle);
            StylePreviewBorder(el.Handle, s);
            return S_OK;
        }
        const bool taskbar = isControl || UnderTaskbarBackground(el.Handle);
        if (!taskbar && AncestorIs(el.Handle, L"BackgroundControl", true))
            TapLog("[tap] fill under a BackgroundControl that is not the taskbar's: preview");

        // The background control: opaque holder of the fill and the stroke.
        if (isControl)
        {
            Remember(m_diag.Get(), g_taskbarControls, el.Handle);
            StyleTaskbarControl(el.Handle, s);
            return S_OK;
        }

        if (!taskbar)
        {
            if (isFill)
            {
                Remember(m_diag.Get(), g_previewFills, el.Handle);
                StylePreviewFill(el.Handle, s);
            }
            return S_OK;
        }

        if (isFill)
        {
            Remember(m_diag.Get(), g_taskbarFills, el.Handle);
            StyleTaskbarFill(el.Handle, s);
        }
        else
        {
            Remember(m_diag.Get(), g_taskbarStrokes, el.Handle);
            StyleTaskbarStroke(el.Handle, s);
        }
        return S_OK;
    }

    // IVisualTreeServiceCallback2
    STDMETHODIMP OnElementStateChanged(InstanceHandle, VisualElementState, LPCWSTR) override { return S_OK; }
};

class Factory final : public IClassFactory
{
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override
    {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IClassFactory)) { *ppv = this; return S_OK; }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }   // static object
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID riid, void** ppv) override
    {
        if (outer) return CLASS_E_NOAGGREGATION;
        Tap* t = new (std::nothrow) Tap();
        if (!t) return E_OUTOFMEMORY;
        HRESULT hr = t->QueryInterface(riid, ppv);
        t->Release();
        return hr;
    }
    STDMETHODIMP LockServer(BOOL) override { return S_OK; }
};

// ---------------------------------------------------------------------------------------------
// Attaching. Runs on explorer's UI thread (that is where the hook fires), which is also the
// thread that owns the taskbar's XAML objects, so everything below stays on the right thread.
// ---------------------------------------------------------------------------------------------

static volatile LONG g_attached = 0;

// TaskbarLite.exe sends WM_NULL with this wParam; must match kTapPing in TaskbarLite.cpp.
static const WPARAM kTapPing = 0x54424C54;

extern "C" __declspec(dllexport) LRESULT CALLBACK TapHookProc(int nCode, WPARAM wParam, LPARAM lParam);

// A taskbar app's right-click menu (jump list) is drawn by ShellExperienceHost, which has no window
// to hook until one opens. It becomes the foreground window when it does, so explorer's copy of
// the TAP watches the foreground and hooks that thread each time.
static DWORD g_shellTid = 0;

static bool IsShellExperienceHost(DWORD pid)
{
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return false;
    wchar_t path[MAX_PATH];
    DWORD n = MAX_PATH;
    const bool ok = QueryFullProcessImageNameW(p, 0, path, &n) != FALSE;
    CloseHandle(p);
    if (!ok) return false;
    const wchar_t* name = wcsrchr(path, L'\\');
    return name && _wcsicmp(name + 1, L"ShellExperienceHost.exe") == 0;
}

// True when the process holds the TAP, or when that cannot be told.
static bool HasTap(DWORD pid)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
    if (snap == INVALID_HANDLE_VALUE) return true;
    MODULEENTRY32W me = { sizeof(me) };
    bool found = false;
    for (BOOL more = Module32FirstW(snap, &me); more && !found; more = Module32NextW(snap, &me))
        found = _wcsicmp(me.szModule, L"TaskbarLiteTap.dll") == 0;
    CloseHandle(snap);
    return found;
}

static void CALLBACK OnForeground(HWINEVENTHOOK, DWORD, HWND hwnd, LONG idObject, LONG, DWORD, DWORD)
{
    if (!hwnd || idObject != OBJID_WINDOW) return;
    DWORD pid = 0;
    const DWORD tid = GetWindowThreadProcessId(hwnd, &pid);
    if (!tid || !IsShellExperienceHost(pid)) return;
    // Menus at Windows' look need no TAP there. One already attached may have painted a cached
    // menu (also before an Explorer restart), so it is still pinged to put the acrylic back.
    if (!ReadSettings().menuColor && !HasTap(pid)) return;

    HHOOK hook = SetWindowsHookExW(WH_CALLWNDPROC, TapHookProc, g_hinst, tid);
    if (!hook) { TapLog("[tap] could not hook ShellExperienceHost (%lu)", GetLastError()); return; }
    DWORD_PTR res = 0;
    // SMTO_NORMAL keeps the taskbar thread answering sent messages while it waits.
    SendMessageTimeoutW(hwnd, WM_NULL, kTapPing, 0, SMTO_NORMAL | SMTO_ABORTIFHUNG, 1500, &res);
    UnhookWindowsHookEx(hook);
    // Every open is pinged: the first attaches, later ones repaint the cached menu from the
    // current settings, since ShellExperienceHost reuses it.
    if (tid != g_shellTid) TapLog("[tap] ShellExperienceHost thread %lu pinged", tid);
    g_shellTid = tid;
}

// taskbars: how many the exe sees. It is told "ready" once that many are styled, and pings again
// until then. Attached before explorer has built the taskbar, a TAP finds nothing and may hear of
// nothing later, and advising it again hangs. So each of those pings attaches a new one.
static void TryStart(int taskbars)
{
    const bool first = InterlockedCompareExchange(&g_attached, 0, 0) == 0;
    if (!first && g_taskbarControls.n >= taskbars)
    {
        // Already attached in this explorer session (the exe was run again).
        if (g_instance) g_instance->RefreshStyles();
        SignalReady();
        return;
    }

    wchar_t self[MAX_PATH];
    if (!GetModuleFileNameW(g_hinst, self, MAX_PATH))
    {
        TapLog("[tap] GetModuleFileName failed (%lu)", GetLastError());
        return;
    }

    HMODULE wux = LoadLibraryExW(L"Windows.UI.Xaml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!wux)
    {
        TapLog("[tap] cannot load Windows.UI.Xaml.dll (%lu)", GetLastError());
        return;
    }
    auto ixde = reinterpret_cast<decltype(&InitializeXamlDiagnosticsEx)>(
        GetProcAddress(wux, "InitializeXamlDiagnosticsEx"));
    if (!ixde)
    {
        TapLog("[tap] InitializeXamlDiagnosticsEx missing");
        return;
    }

    // ERROR_NOT_FOUND means the connection name is taken; try the next one.
    // wszDllXamlDiagnostics must be an empty string, not nullptr.
    HRESULT hr = E_FAIL;
    for (int i = 1; i <= 500; i++)
    {
        wchar_t name[64];
        _snwprintf_s(name, _countof(name), _TRUNCATE, L"VisualDiagConnection%d", i);
        hr = ixde(name, GetCurrentProcessId(), L"", self, CLSID_TaskbarLiteTap, nullptr);
        if (hr != HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) break;
    }
    TapLog("[tap] InitializeXamlDiagnosticsEx hr=0x%08X", (unsigned)hr);

    if (SUCCEEDED(hr))
    {
        InterlockedExchange(&g_attached, 1);
        if (g_isExplorer && first &&
            !SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, OnForeground,
                             0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS))
            TapLog("[tap] foreground hook failed (%lu)", GetLastError());
    }
}

// Loaded into explorer by TaskbarLite.exe via SetWindowsHookEx(WH_CALLWNDPROC).
extern "C" __declspec(dllexport) LRESULT CALLBACK TapHookProc(int nCode, WPARAM wParam, LPARAM lParam)
{
    // React to the exe's own ping only. Every other message sent to the taskbar thread passes
    // through, so each run attaches or refreshes once, however long explorer has been up.
    const CWPSTRUCT* cwp = reinterpret_cast<const CWPSTRUCT*>(lParam);
    if (nCode >= 0 && cwp && cwp->message == WM_NULL && cwp->wParam == kTapPing)
        TryStart((int)cwp->lParam);
    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

#pragma comment(linker, "/EXPORT:DllGetClassObject,PRIVATE")
#pragma comment(linker, "/EXPORT:DllCanUnloadNow,PRIVATE")

extern "C" HRESULT __stdcall DllGetClassObject(REFCLSID clsid, REFIID riid, void** ppv)
{
    static Factory f;
    if (clsid != CLSID_TaskbarLiteTap) return CLASS_E_CLASSNOTAVAILABLE;
    return f.QueryInterface(riid, ppv);
}

extern "C" HRESULT __stdcall DllCanUnloadNow() { return S_FALSE; }  // stay loaded in explorer

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_hinst = h;
        wchar_t exe[MAX_PATH];
        if (GetModuleFileNameW(nullptr, exe, MAX_PATH))
        {
            const wchar_t* name = wcsrchr(exe, L'\\');
            g_isExplorer = name && _wcsicmp(name + 1, L"explorer.exe") == 0;
        }
        DisableThreadLibraryCalls(h);
    }
    return TRUE;
}