// Direct2D and DirectWrite drawing into Windows.UI.Composition drawing surfaces.
#include "neonstart.h"
#include <d2d1helper.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <windows.ui.composition.interop.h>
#include <algorithm>
#include <cmath>
#include <map>

using namespace winrt;
namespace abi = ABI::Windows::UI::Composition;

static wuc::Compositor g_comp{nullptr};
static wuc::CompositionGraphicsDevice g_device{nullptr};
static com_ptr<ID2D1Factory1> g_d2d;
static com_ptr<IDWriteFactory> g_dw;
static com_ptr<IWICImagingFactory> g_wic;

static com_ptr<ID2D1Device> g_drawing;
static com_ptr<IDXGIDevice3> g_dxgi;

static com_ptr<ID2D1Device> MakeDevice() {
  com_ptr<ID3D11Device> d3d;
  // WARP draws the small 2D surfaces on the CPU; the GPU driver stays out of the process (measured: 99 to 62 MB private,
  // 65 to 30 threads). Blur and animation still run on the GPU in DWM.
  for (auto type : {D3D_DRIVER_TYPE_WARP, D3D_DRIVER_TYPE_HARDWARE})
    if (SUCCEEDED(D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                    D3D11_SDK_VERSION, d3d.put(), nullptr, nullptr)))
      break;
  com_ptr<ID2D1Device> dev;
  check_hresult(g_d2d->CreateDevice(d3d.as<IDXGIDevice>().get(), dev.put()));
  g_drawing = dev;
  g_dxgi = d3d.try_as<IDXGIDevice3>();
  return dev;
}

void GfxInit(wuc::Compositor const& comp, std::function<void()> onDeviceReplaced) {
  g_comp = comp;
  check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr, g_d2d.put_void()));
  check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(g_dw.put())));
  g_wic = create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
  check_hresult(comp.as<abi::ICompositorInterop>()->CreateGraphicsDevice(
      MakeDevice().get(), reinterpret_cast<abi::ICompositionGraphicsDevice**>(put_abi(g_device))));
  g_device.RenderingDeviceReplaced([cb = std::move(onDeviceReplaced)](auto&&, auto&&) { cb(); });
}

void GfxTrim() {
  if (g_drawing) g_drawing->ClearResources(0);
  if (g_dxgi) g_dxgi->Trim();
}

wuc::SpriteVisual Paint(float w, float h, float scale, Draw const& draw) {
  using namespace winrt::Windows::Graphics::DirectX;
  auto surface = g_device.CreateDrawingSurface({std::ceil(w * scale), std::ceil(h * scale)},
                                               DirectXPixelFormat::B8G8R8A8UIntNormalized, DirectXAlphaMode::Premultiplied);
  // Visuals are laid out in DIPs under a parent scaled by `scale`, so map 1 surface pixel to 1 screen pixel.
  auto brush = g_comp.CreateSurfaceBrush(surface);
  brush.Stretch(wuc::CompositionStretch::None);
  brush.HorizontalAlignmentRatio(0);
  brush.VerticalAlignmentRatio(0);
  brush.Scale({1 / scale, 1 / scale});
  auto sprite = g_comp.CreateSpriteVisual();
  sprite.Size({w, h});
  sprite.Brush(brush);
  Repaint(sprite, scale, draw);
  return sprite;
}

void Repaint(wuc::SpriteVisual const& sprite, float scale, Draw const& draw) {
  auto surface = sprite.Brush().as<wuc::CompositionSurfaceBrush>().Surface().as<wuc::CompositionDrawingSurface>();
  auto interop = surface.as<abi::ICompositionDrawingSurfaceInterop>();
  com_ptr<DC> dc;
  POINT off{};
  HRESULT hr = interop->BeginDraw(nullptr, __uuidof(DC), dc.put_void(), &off);
  if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == D2DERR_RECREATE_TARGET) {
    // New device: Composition then raises RenderingDeviceReplaced and the menu rebuilds.
    g_device.as<abi::ICompositionGraphicsDeviceInterop>()->SetRenderingDevice(MakeDevice().get());
    return;
  }
  check_hresult(hr);
  auto size = surface.Size();
  dc->SetDpi(96 * scale, 96 * scale);
  dc->SetTransform(D2D1::Matrix3x2F::Translation(off.x / scale, off.y / scale));
  dc->PushAxisAlignedClip({0, 0, size.Width / scale, size.Height / scale}, D2D1_ANTIALIAS_MODE_ALIASED);
  dc->Clear({0, 0, 0, 0});
  dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);  // ClearType needs an opaque background
  draw(dc.get());
  dc->PopAxisAlignedClip();
  interop->EndDraw();
}

D2D1_COLOR_F Rgb(uint32_t rgb, float alpha) {
  return {((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f, alpha};
}

void Outline(DC* dc, D2D1_RECT_F r, float radius, D2D1_COLOR_F color, float width) {
  com_ptr<ID2D1SolidColorBrush> brush;
  dc->CreateSolidColorBrush(color, brush.put());
  const float h = width / 2;  // the stroke stays inside r
  dc->DrawRoundedRectangle({{r.left + h, r.top + h, r.right - h, r.bottom - h}, radius - h, radius - h}, brush.get(), width);
}

void Fill(DC* dc, D2D1_RECT_F r, float radius, D2D1_COLOR_F color) {
  com_ptr<ID2D1SolidColorBrush> brush;
  dc->CreateSolidColorBrush(color, brush.put());
  if (radius > 0)
    dc->FillRoundedRectangle({r, radius, radius}, brush.get());
  else
    dc->FillRectangle(r, brush.get());
}

static IDWriteTextFormat* Format(float size, Font font) {
  static std::map<std::pair<int, Font>, com_ptr<IDWriteTextFormat>> cache;
  auto& fmt = cache[{int(size * 10), font}];
  if (!fmt) {
    check_hresult(g_dw->CreateTextFormat(font == Font::Icon ? L"Segoe Fluent Icons" : L"Segoe UI Variable Text", nullptr,
                                         font == Font::Semibold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                                         DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", fmt.put()));
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    com_ptr<IDWriteInlineObject> ellipsis;
    g_dw->CreateEllipsisTrimmingSign(fmt.get(), ellipsis.put());
    DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    fmt->SetTrimming(&trim, ellipsis.get());
  }
  return fmt.get();
}

void Text(DC* dc, std::wstring_view s, float size, Font font, D2D1_RECT_F r, D2D1_COLOR_F color, DWRITE_TEXT_ALIGNMENT align) {
  com_ptr<ID2D1SolidColorBrush> brush;
  dc->CreateSolidColorBrush(color, brush.put());
  auto fmt = Format(size, font);
  fmt->SetTextAlignment(align);
  dc->DrawTextW(s.data(), UINT32(s.size()), fmt, r, brush.get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
}

void TextHit(DC* dc, std::wstring_view s, float size, D2D1_RECT_F r, D2D1_COLOR_F color, size_t hit, size_t hitLen, D2D1_COLOR_F hitColor) {
  auto fmt = Format(size, Font::Text);
  fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
  com_ptr<IDWriteTextLayout> layout;
  com_ptr<ID2D1SolidColorBrush> brush, hitBrush;
  if (FAILED(g_dw->CreateTextLayout(s.data(), UINT32(s.size()), fmt, r.right - r.left, r.bottom - r.top, layout.put()))) return;
  dc->CreateSolidColorBrush(color, brush.put());
  dc->CreateSolidColorBrush(hitColor, hitBrush.put());
  if (hitLen) {
    DWRITE_TEXT_RANGE range{UINT32(hit), UINT32(hitLen)};
    layout->SetFontWeight(DWRITE_FONT_WEIGHT_SEMI_BOLD, range);
    layout->SetDrawingEffect(hitBrush.get(), range);
  }
  dc->DrawTextLayout({r.left, r.top}, layout.get(), brush.get());
}

float TextWidth(std::wstring_view s, float size, Font font) {
  com_ptr<IDWriteTextLayout> layout;
  check_hresult(g_dw->CreateTextLayout(s.data(), UINT32(s.size()), Format(size, font), 10000, 100, layout.put()));
  DWRITE_TEXT_METRICS m{};
  layout->GetMetrics(&m);
  return m.widthIncludingTrailingWhitespace;
}

size_t TextCharAt(std::wstring_view s, float size, Font font, float x) {
  com_ptr<IDWriteTextLayout> layout;
  check_hresult(g_dw->CreateTextLayout(s.data(), UINT32(s.size()), Format(size, font), 10000, 100, layout.put()));
  layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);  // Text() leaves the shared format at any alignment
  BOOL trailing = FALSE, inside = FALSE;
  DWRITE_HIT_TEST_METRICS m{};
  layout->HitTestPoint(x, 0, &trailing, &inside, &m);
  return std::min(s.size(), size_t(m.textPosition + (trailing ? m.length : 0)));
}

void Image(DC* dc, IWICBitmapSource* bmp, D2D1_RECT_F r) {
  com_ptr<ID2D1Bitmap1> b;
  if (bmp && SUCCEEDED(dc->CreateBitmapFromWicBitmap(bmp, nullptr, b.put())))
    dc->DrawBitmap(b.get(), r, 1, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
}

uint32_t Dominant(uint32_t const* px, size_t n) {
  struct { float w, r, g, b; } bins[12]{};  // by hue, so a two-color icon gives one of its colors, not their gray average
  for (size_t i = 0; i < n; ++i) {
    const float a = float(px[i] >> 24);
    if (a < 128) continue;
    const float r = ((px[i] >> 16) & 255) / a, g = ((px[i] >> 8) & 255) / a, b = (px[i] & 255) / a;
    const float hi = std::max({r, g, b}), span = hi - std::min({r, g, b});
    if (span < .15f) continue;
    const float hue = hi == r ? (g - b) / span + 6 : hi == g ? (b - r) / span + 2 : (r - g) / span + 4;  // sixths of the wheel
    auto& bin = bins[int(hue * 2) % 12];
    bin.w += span, bin.r += r * span, bin.g += g * span, bin.b += b * span;
  }
  auto const& top = *std::max_element(std::begin(bins), std::end(bins), [](auto const& x, auto const& y) { return x.w < y.w; });
  if (top.w <= n * .01f) return 0;
  auto byte = [&](float v) { return uint32_t(std::lround(std::min(1.f, v / top.w) * 255)); };
  return byte(top.r) << 16 | byte(top.g) << 8 | byte(top.b);
}

uint32_t IconColor(IWICBitmapSource* bmp) {
  UINT w = 0, h = 0;
  if (!bmp || FAILED(bmp->GetSize(&w, &h))) return 0;
  std::vector<uint32_t> px(size_t(w) * h);
  return SUCCEEDED(bmp->CopyPixels(nullptr, w * 4, w * h * 4, reinterpret_cast<BYTE*>(px.data()))) ? Dominant(px.data(), px.size()) : 0;
}

void CircleImage(DC* dc, IWICBitmapSource* bmp, D2D1_RECT_F r) {
  com_ptr<ID2D1Bitmap1> b;
  com_ptr<ID2D1BitmapBrush> brush;
  if (!bmp || FAILED(dc->CreateBitmapFromWicBitmap(bmp, nullptr, b.put())) || FAILED(dc->CreateBitmapBrush(b.get(), brush.put())))
    return;
  auto size = b->GetSize();
  brush->SetTransform(D2D1::Matrix3x2F::Scale((r.right - r.left) / size.width, (r.bottom - r.top) / size.height) *
                      D2D1::Matrix3x2F::Translation(r.left, r.top));
  dc->FillEllipse({{(r.left + r.right) / 2, (r.top + r.bottom) / 2}, (r.right - r.left) / 2, (r.bottom - r.top) / 2}, brush.get());
}

static Bitmap ToPbgra(IWICImagingFactory* wic, IWICBitmapSource* src) {
  com_ptr<IWICBitmapSource> conv;
  com_ptr<IWICBitmap> out;
  if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, src, conv.put())) ||
      FAILED(wic->CreateBitmapFromSource(conv.get(), WICBitmapCacheOnLoad, out.put())))
    return nullptr;
  return out;
}

// Asked for a size above an old icon's largest (often 48), Windows returns that icon inside a bordered square, which shows as a
// box around it. Such a result has a solid top row; a real icon almost never does.
static bool Framed(HBITMAP hbm) {
  BITMAP bm{};
  if (!GetObjectW(hbm, sizeof bm, &bm) || bm.bmBitsPixel != 32 || bm.bmWidth < 8) return false;
  BITMAPINFO bi{{sizeof(BITMAPINFOHEADER), bm.bmWidth, -bm.bmHeight, 1, 32, BI_RGB}};
  std::vector<DWORD> top(bm.bmWidth);
  HDC dc = GetDC(nullptr);
  const int got = GetDIBits(dc, hbm, 0, 1, top.data(), &bi, DIB_RGB_COLORS);
  ReleaseDC(nullptr, dc);
  return got == 1 && std::all_of(top.begin(), top.end(), [](DWORD p) { return p >> 24 != 0; });
}

Bitmap IconOf(IWICImagingFactory* wic, IShellItem* item, int px) {
  com_ptr<IShellItemImageFactory> factory;
  HBITMAP hbm{};
  if (FAILED(item->QueryInterface(factory.put()))) return nullptr;
  for (int size : {px, 48, 32}) {  // a framed icon: the largest real size, which Direct2D scales up when drawing
    if (size > px) continue;
    if (FAILED(factory->GetImage({size, size}, SIIGBF_ICONONLY, &hbm))) return nullptr;
    if (size == 32 || !Framed(hbm)) break;
    DeleteObject(hbm);
    hbm = nullptr;
  }
  com_ptr<IWICBitmap> wb;
  HRESULT hr = wic->CreateBitmapFromHBITMAP(hbm, nullptr, WICBitmapUsePremultipliedAlpha, wb.put());
  DeleteObject(hbm);
  return SUCCEEDED(hr) ? ToPbgra(wic, wb.get()) : nullptr;
}

Bitmap LoadImageFile(std::wstring const& path) {
  com_ptr<IWICBitmapDecoder> dec;
  com_ptr<IWICBitmapFrameDecode> frame;
  if (FAILED(g_wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, dec.put())) ||
      FAILED(dec->GetFrame(0, frame.put())))
    return nullptr;
  return ToPbgra(g_wic.get(), frame.get());
}
