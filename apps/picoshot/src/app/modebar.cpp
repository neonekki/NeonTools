#include "app/modebar.h"
#include "common/settings.h"

// The segments show icons only; these names appear on hover.
static const wchar_t* const kSegLabels[4] = { L"Region", L"Window", L"Fullscreen", L"Fullscreen options" };

// Windows app theme: HKCU ...\Themes\Personalize AppsUseLightTheme, 0 = dark. Missing = light.
static bool SystemUsesDark()
{
    DWORD v = 1, size = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &size) != ERROR_SUCCESS)
        return false;
    return v == 0;
}

bool ThemeIsDark(int theme)
{
    return theme == THEME_DARK || (theme == THEME_SYSTEM && SystemUsesDark());
}

void BarInit(ModeBar* bar, int theme)
{
    ZeroMemory(bar, sizeof(*bar));
    bar->monitor = -1;
    bar->hover = BAR_NONE;
    bool dark = ThemeIsDark(theme);
    if (dark) bar->colors = { RGB(0x00, 0x00, 0x00), RGB(0x3A, 0x3A, 0x3E), RGB(0xF2, 0xF2, 0xF2),
                              RGB(0x2A, 0x2A, 0x2E), RGB(0x2F, 0x6F, 0xEB), RGB(0xFF, 0xFF, 0xFF) };
    else bar->colors = { RGB(0xF7, 0xF7, 0xF8), RGB(0xC9, 0xC9, 0xCE), RGB(0x1E, 0x1E, 0x22),
                         RGB(0xE3, 0xE3, 0xE8), RGB(0x2F, 0x6F, 0xEB), RGB(0xFF, 0xFF, 0xFF) };
}

void BarFree(ModeBar* bar)
{
    if (bar->font) DeleteObject(bar->font);
    bar->font = nullptr;
}

static int S(const ModeBar* bar, int px)
{
    return MulDiv(px, (int)bar->dpi, 96);
}

static const int kIcon = 16;   // mode icon size at 100%

// Mode icons, drawn in a sz x sz box at (x, y) in rgb (0xRRGGBB). Line half width hw.
static void ModeIcon(Canvas* c, int mode, float x, float y, float sz, float hw, DWORD rgb)
{
    float l = x + hw, t = y + hw, r = x + sz - hw, b = y + sz - hw;
    if (mode == BAR_REGION) {
        // Four corner brackets around a small center cross: a selection being drawn.
        float k = sz * 0.32f;
        CanvasSegment(c, l, t, l + k, t, hw);
        CanvasSegment(c, l, t, l, t + k, hw);
        CanvasSegment(c, r, t, r - k, t, hw);
        CanvasSegment(c, r, t, r, t + k, hw);
        CanvasSegment(c, l, b, l + k, b, hw);
        CanvasSegment(c, l, b, l, b - k, hw);
        CanvasSegment(c, r, b, r - k, b, hw);
        CanvasSegment(c, r, b, r, b - k, hw);
        float cx = x + sz / 2, cy = y + sz / 2, a = sz * 0.14f;
        CanvasSegment(c, cx - a, cy, cx + a, cy, hw);
        CanvasSegment(c, cx, cy - a, cx, cy + a, hw);
    } else if (mode == BAR_WINDOW) {
        // A window: outline plus a filled title bar.
        float top = y + sz * 0.12f, bot = y + sz * 0.88f;
        CanvasRectStroke(c, l, top, r, bot, hw);
        CanvasRoundRect(c, l, top, r, top + sz * 0.22f, 0.0f);
    } else {
        // A monitor on a stand.
        float bot = y + sz * 0.70f, cx = x + sz / 2;
        CanvasRectStroke(c, l, t + sz * 0.04f, r, bot, hw);
        CanvasSegment(c, cx, bot, cx, b - hw, hw);
        CanvasSegment(c, cx - sz * 0.25f, b - hw, cx + sz * 0.25f, b - hw, hw);
    }
    CanvasFill(c, rgb);
}

static DWORD ToRgb(COLORREF c)
{
    return ((DWORD)GetRValue(c) << 16) | ((DWORD)GetGValue(c) << 8) | GetBValue(c);
}

static void EnsureFont(ModeBar* bar, UINT dpi)
{
    if (bar->font && bar->dpi == dpi) return;
    if (bar->font) DeleteObject(bar->font);
    bar->dpi = dpi;
    bar->font = CreateFontW(-S(bar, 14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                            CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

static int TextWidth(HDC dc, HFONT font, const wchar_t* s)
{
    HGDIOBJ old = SelectObject(dc, font);
    SIZE sz = {};
    GetTextExtentPoint32W(dc, s, lstrlenW(s), &sz);
    SelectObject(dc, old);
    return sz.cx;
}

void BarPlace(ModeBar* bar, HDC dc, const MonitorFrame* frames, int count, int monitor)
{
    if (monitor < 0 || monitor >= count) monitor = 0;
    bar->monitor = monitor;
    bar->menuOpen = false;
    EnsureFont(bar, frames[monitor].dpi);
    // Height, padding and corners match the drawing toolbar (toolbar.cpp).
    int h = S(bar, 32), arrow = S(bar, 26), inset = S(bar, 6);
    int w[4] = { S(bar, 40), S(bar, 40), S(bar, 40), arrow };
    for (int i = 0; i < 4; i++) bar->tipW[i] = TextWidth(dc, bar->font, kSegLabels[i]) + 2 * S(bar, 10);
    int total = w[0] + w[1] + w[2] + w[3] + 2 * inset;
    const RECT& m = frames[monitor].rc;
    int x = m.left + (m.right - m.left - total) / 2, y = m.top + S(bar, 16);
    SetRect(&bar->box, x, y, x + total, y + h + 2 * inset);
    int cx = x + inset;
    for (int i = 0; i < 4; i++) {
        SetRect(&bar->seg[i], cx, y + inset, cx + w[i], y + inset + h);
        cx += w[i];
    }
}

void BarOpenMenu(ModeBar* bar, HDC dc, const MonitorFrame* frames, int count)
{
    bar->itemCount = count + 2;
    lstrcpyW(bar->labels[0], L"Current monitor");
    for (int i = 0; i < count; i++)
        wsprintfW(bar->labels[i + 1], L"Monitor %d    %d \x00D7 %d", i + 1, frames[i].rc.right - frames[i].rc.left,
                  frames[i].rc.bottom - frames[i].rc.top);
    lstrcpyW(bar->labels[count + 1], L"All monitors");
    int pad = S(bar, 14), ih = S(bar, 32), inset = S(bar, 6), width = 0;
    for (int i = 0; i < bar->itemCount; i++) {
        int tw = TextWidth(dc, bar->font, bar->labels[i]) + 2 * pad;
        if (tw > width) width = tw;
    }
    // Right-aligned under the Fullscreen and arrow segments, kept on the bar's monitor.
    const RECT& m = frames[bar->monitor].rc;
    int right = bar->seg[BAR_ARROW].right + inset;
    int left = right - width - 2 * inset;
    if (left < m.left) { left = m.left; right = left + width + 2 * inset; }
    int top = bar->box.bottom + S(bar, 6);
    SetRect(&bar->menu, left, top, right, top + bar->itemCount * ih + 2 * inset);
    for (int i = 0; i < bar->itemCount; i++)
        SetRect(&bar->items[i], left + inset, top + inset + i * ih, right - inset, top + inset + (i + 1) * ih);
    bar->menuOpen = true;
}

void BarCloseMenu(ModeBar* bar)
{
    bar->menuOpen = false;
}

int BarHitTest(const ModeBar* bar, POINT p)
{
    if (bar->monitor < 0) return BAR_NONE;
    if (bar->menuOpen) {
        for (int i = 0; i < bar->itemCount; i++)
            if (PtInRect(&bar->items[i], p)) return BAR_ITEM + i;
        if (PtInRect(&bar->menu, p)) return BAR_BACK;
    }
    for (int i = 0; i < 4; i++)
        if (PtInRect(&bar->seg[i], p)) return i;
    return PtInRect(&bar->box, p) ? BAR_BACK : BAR_NONE;
}

RECT BarTip(const ModeBar* bar, const wchar_t** text)
{
    RECT t = {};
    int i = bar->hover;
    if (bar->monitor < 0 || bar->menuOpen || i < BAR_REGION || i > BAR_ARROW) return t;
    int cx = (bar->seg[i].left + bar->seg[i].right) / 2, top = bar->box.bottom + S(bar, 6);
    SetRect(&t, cx - bar->tipW[i] / 2, top, cx + (bar->tipW[i] + 1) / 2, top + S(bar, 26));
    if (text) *text = kSegLabels[i];
    return t;
}

RECT BarExtent(const ModeBar* bar)
{
    RECT r = bar->box, t = BarTip(bar, nullptr);
    if (bar->menuOpen) UnionRect(&r, &r, &bar->menu);
    if (!IsRectEmpty(&t)) UnionRect(&r, &r, &t);
    return r;
}

static void Fill(HDC dc, const RECT& r, COLORREF c, int radius)
{
    HBRUSH b = CreateSolidBrush(c);
    HGDIOBJ ob = SelectObject(dc, b);
    HGDIOBJ op = SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, r.left, r.top, r.right + 1, r.bottom + 1, radius, radius);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(b);
}

// Anti-aliased on the canvas, as the toolbar draws; GDI when there is no canvas.
static void Round(Canvas* cv, HDC dc, const RECT& r, COLORREF c, int radius)
{
    if (!cv) return Fill(dc, r, c, 2 * radius);
    GdiFlush();   // earlier GDI text must land first
    CanvasRoundRect(cv, (float)r.left, (float)r.top, (float)r.right, (float)r.bottom, (float)radius);
    CanvasFill(cv, ToRgb(c));
}

static void Panel(Canvas* cv, HDC dc, const RECT& r, const BarColors& c, int radius, bool frosted)
{
    if (frosted) return;
    Round(cv, dc, r, c.edge, radius);
    RECT in = r;
    InflateRect(&in, -1, -1);
    Round(cv, dc, in, c.back, radius - 1);
}

static void Label(HDC dc, const RECT& r, const wchar_t* s, COLORREF c, UINT align)
{
    SetTextColor(dc, c);
    RECT t = r;
    DrawTextW(dc, s, -1, &t, align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

void BarDraw(const ModeBar* bar, HDC dc, int mode, bool frosted, Canvas* cv)
{
    if (bar->monitor < 0) return;
    const BarColors& c = bar->colors;
    int radius = S(bar, 10), inner = S(bar, 6);
    HGDIOBJ of = SelectObject(dc, bar->font);
    SetBkMode(dc, TRANSPARENT);

    Panel(cv, dc, bar->box, c, radius, frosted);
    for (int i = 0; i < 4; i++) {
        bool selected = (i == BAR_REGION && mode == MODE_REGION) || (i == BAR_WINDOW && mode == MODE_WINDOW) ||
                        (i == BAR_FULLSCREEN && mode == MODE_FULLSCREEN) || (i == BAR_ARROW && bar->menuOpen);
        if (selected) Round(cv, dc, bar->seg[i], c.selected, inner);
        else if (bar->hover == i) Round(cv, dc, bar->seg[i], c.hover, inner);
        COLORREF tc = selected ? c.selectedText : c.text;
        if (i < 3) {
            // The icon, centered in the segment.
            const RECT& sr = bar->seg[i];
            int icon = S(bar, kIcon);
            int x0 = (sr.left + sr.right - icon) / 2;
            if (cv) {
                GdiFlush();   // the fills above must land before the canvas writes the same pixels
                float hw = 0.8f * (float)bar->dpi / 96.0f;
                ModeIcon(cv, i, (float)x0, (float)((sr.top + sr.bottom - icon) / 2), (float)icon, hw, ToRgb(tc));
            }
        } else {
            // A small down-pointing triangle.
            const RECT& r = bar->seg[i];
            int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2, a = S(bar, 4);
            POINT tri[3] = { { cx - a, cy - a / 2 }, { cx + a + 1, cy - a / 2 }, { cx, cy + a / 2 + 1 } };
            HBRUSH b = CreateSolidBrush(tc);
            HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, GetStockObject(NULL_PEN));
            Polygon(dc, tri, 3);
            SelectObject(dc, op);
            SelectObject(dc, ob);
            DeleteObject(b);
        }
    }

    if (bar->menuOpen) {
        Panel(cv, dc, bar->menu, c, radius, frosted);
        int pad = S(bar, 14);
        for (int i = 0; i < bar->itemCount; i++) {
            if (bar->hover == BAR_ITEM + i) Round(cv, dc, bar->items[i], c.hover, inner);
            RECT t = bar->items[i];
            t.left += pad;
            Label(dc, t, bar->labels[i], c.text, DT_LEFT);
        }
    }
    const wchar_t* tipText = nullptr;
    RECT tip = BarTip(bar, &tipText);
    if (cv && !IsRectEmpty(&tip)) {
        GdiFlush();
        CanvasRoundRect(cv, (float)tip.left, (float)tip.top, (float)tip.right, (float)tip.bottom, (float)S(bar, 5));
        CanvasFill(cv, 0x000000, 235);
        Label(dc, tip, tipText, RGB(0xF2, 0xF2, 0xF2), DT_CENTER);
    }
    SelectObject(dc, of);
}
