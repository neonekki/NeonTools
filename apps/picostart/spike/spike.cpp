// Phase 0 window spike: one 34 px rounded, blurred, OLED black panel per monitor.
// Win32 + Windows.UI.Composition only. Exits on Esc or after 30 s.
#include <windows.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <DispatcherQueue.h>
#include <windows.ui.composition.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <chrono>
#include <cmath>
#include <vector>

namespace wuc = winrt::Windows::UI::Composition;
using namespace std::chrono_literals;

constexpr float kW = 620, kH = 560, kRadius = 34, kRise = 64;
constexpr DWORD kUseHostBackdropBrush = 17;  // DWMWA_USE_HOSTBACKDROPBRUSH, Windows 11

static wuc::Compositor g_comp{nullptr};
static std::vector<wuc::Desktop::DesktopWindowTarget> g_targets;  // targets must outlive the windows

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if ((m == WM_KEYDOWN && w == VK_ESCAPE) || m == WM_TIMER) PostQuitMessage(0);
  return DefWindowProcW(h, m, w, l);
}

static wuc::CompositionColorBrush Brush(uint8_t a, uint8_t r, uint8_t g, uint8_t b) {
  return g_comp.CreateColorBrush(winrt::Windows::UI::Color{a, r, g, b});
}

static BOOL CALLBACK AddPanel(HMONITOR mon, HDC, LPRECT, LPARAM) {
  MONITORINFO mi{sizeof mi};
  GetMonitorInfoW(mon, &mi);
  UINT dpi = 96, dpiY;
  GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpi, &dpiY);
  const float s = dpi / 96.f;
  const int w = lroundf(kW * s), h = lroundf(kH * s);
  const RECT& wa = mi.rcWork;
  const int x = wa.left + (wa.right - wa.left - w) / 2, y = wa.bottom - h - lroundf(12 * s);

  HWND hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"PicoSpike",
                              L"PicoStart spike", WS_POPUP, x, y, w, h, nullptr, nullptr, nullptr, nullptr);
  BOOL on = TRUE;
  DwmSetWindowAttribute(hwnd, kUseHostBackdropBrush, &on, sizeof on);
  DWM_WINDOW_CORNER_PREFERENCE corners = DWMWCP_DONOTROUND;
  DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof corners);
  COLORREF noBorder = DWMWA_COLOR_NONE;
  DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &noBorder, sizeof noBorder);
  // Aliased region with a smaller radius than the clip: it holds the whole anti-aliased edge,
  // and clicks in the transparent corners fall through to the window below.
  const int rr = lroundf(2 * kRadius * s) - 6;
  SetWindowRgn(hwnd, CreateRoundRectRgn(0, 0, w + 1, h + 1, rr, rr), FALSE);

  wuc::Desktop::DesktopWindowTarget target{nullptr};
  winrt::check_hresult(g_comp.as<ABI::Windows::UI::Composition::Desktop::ICompositorDesktopInterop>()->CreateDesktopWindowTarget(
      hwnd, TRUE, reinterpret_cast<ABI::Windows::UI::Composition::Desktop::IDesktopWindowTarget**>(winrt::put_abi(target))));

  const winrt::Windows::Foundation::Numerics::float2 size{float(w), float(h)};
  auto panel = g_comp.CreateContainerVisual();
  panel.Size(size);
  auto clipShape = g_comp.CreateRoundedRectangleGeometry();
  clipShape.Size(size);
  clipShape.CornerRadius({kRadius * s, kRadius * s});
  panel.Clip(g_comp.CreateGeometricClip(clipShape));

  auto blur = g_comp.CreateSpriteVisual();  // DWM-blurred content behind the window
  blur.RelativeSizeAdjustment({1, 1});
  blur.Brush(g_comp.CreateHostBackdropBrush());
  auto tint = g_comp.CreateSpriteVisual();  // OLED black at 72%
  tint.RelativeSizeAdjustment({1, 1});
  tint.Brush(Brush(184, 0, 0, 0));

  auto border = g_comp.CreateShapeVisual();  // 1 px white 11%
  border.Size(size);
  auto borderShape = g_comp.CreateRoundedRectangleGeometry();
  borderShape.Offset({0.5f, 0.5f});
  borderShape.Size({w - 1.f, h - 1.f});
  borderShape.CornerRadius({kRadius * s - 0.5f, kRadius * s - 0.5f});
  auto stroke = g_comp.CreateSpriteShape(borderShape);
  stroke.StrokeBrush(Brush(28, 255, 255, 255));
  stroke.StrokeThickness(1);
  border.Shapes().Append(stroke);

  panel.Children().InsertAtTop(blur);
  panel.Children().InsertAtTop(tint);
  panel.Children().InsertAtTop(border);
  target.Root(panel);

  // Open motion from the plan: slide up 64 px and fade, 400 ms, cubic-bezier(.1,.9,.2,1).
  auto ease = g_comp.CreateCubicBezierEasingFunction({.1f, .9f}, {.2f, 1.f});
  auto rise = g_comp.CreateVector3KeyFrameAnimation();
  rise.InsertKeyFrame(0, {0, kRise * s, 0});
  rise.InsertKeyFrame(1, {0, 0, 0}, ease);
  rise.Duration(400ms);
  auto fade = g_comp.CreateScalarKeyFrameAnimation();
  fade.InsertKeyFrame(0, 0);
  fade.InsertKeyFrame(1, 1, ease);
  fade.Duration(400ms);
  panel.StartAnimation(L"Offset", rise);
  panel.StartAnimation(L"Opacity", fade);

  ShowWindow(hwnd, SW_SHOW);
  SetForegroundWindow(hwnd);
  SetTimer(hwnd, 1, 30000, nullptr);
  g_targets.push_back(target);
  return TRUE;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  winrt::init_apartment(winrt::apartment_type::single_threaded);
  DispatcherQueueOptions opts{sizeof opts, DQTYPE_THREAD_CURRENT, DQTAT_COM_STA};
  winrt::Windows::System::DispatcherQueueController queue{nullptr};
  winrt::check_hresult(CreateDispatcherQueueController(
      opts, reinterpret_cast<ABI::Windows::System::IDispatcherQueueController**>(winrt::put_abi(queue))));
  g_comp = wuc::Compositor();

  WNDCLASSW wc{};
  wc.lpfnWndProc = WndProc;
  wc.hInstance = inst;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.lpszClassName = L"PicoSpike";
  RegisterClassW(&wc);
  EnumDisplayMonitors(nullptr, nullptr, AddPanel, 0);

  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0)) DispatchMessageW(&msg);
  return 0;
}
