#pragma once
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <unordered_map>
using Microsoft::WRL::ComPtr;

// Native fallback is shared by every PTY. The terminal remains responsible
// for cell widths; font metrics never move subsequent text.
class Fallback {
  ComPtr<ID2D1Factory> d2;
  ComPtr<IDWriteFactory> dw;
  ComPtr<ID2D1DCRenderTarget> target;
  ComPtr<ID2D1SolidColorBrush> brush;
  ComPtr<IDWriteTextFormat> format;
  struct Item {
    RECT r;
    COLORREF color;
    bool bold;
    std::wstring text;
  };
  std::vector<Item> queue;
  std::unordered_map<wchar_t, bool> missing;
  std::unordered_map<std::wstring, ComPtr<IDWriteTextLayout>> cache;

public:
  void reset(int size) {
    missing.clear();
    cache.clear();
    format.Reset();
    if (!dw)
      DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                          reinterpret_cast<IUnknown **>(dw.GetAddressOf()));
    if (!d2)
      D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2.GetAddressOf());
    if (!dw || !d2)
      return;
    if (!target) {
      auto props = D2D1::RenderTargetProperties(
          D2D1_RENDER_TARGET_TYPE_SOFTWARE,
          D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
          96, 96);
      if (FAILED(d2->CreateDCRenderTarget(&props, target.GetAddressOf())))
        return;
      target->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f),
                                    brush.GetAddressOf());
    }
    if (SUCCEEDED(dw->CreateTextFormat(
            L"Segoe UI Symbol", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, float(size),
            L"en-US", format.GetAddressOf())))
      format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  }
  bool add(HDC dc, RECT r, const std::wstring &s, COLORREF fg, bool bold) {
    if (!format || !brush || s.empty() || (s.size() == 1 && s[0] < 128))
      return false;
    if (s.size() == 1) {
      auto [it, fresh] = missing.try_emplace(s[0], false);
      if (fresh) {
        WORD index = 0;
        it->second =
            GetGlyphIndicesW(dc, s.data(), 1, &index,
                             GGI_MARK_NONEXISTING_GLYPHS) == GDI_ERROR ||
            index == 0xffff || !index;
      }
      if (!it->second)
        return false;
    }
    queue.push_back({r, fg, bold, s});
    return true;
  }
  void flush(HDC dc, RECT area) {
    if (queue.empty())
      return;
    if (SUCCEEDED(target->BindDC(dc, &area))) {
      target->BeginDraw();
      for (auto &i : queue) {
        if (cache.size() >= 2048)
          cache.clear();
        auto &layout = cache[i.text + (i.bold ? L"\1" : L"\2")];
        if (!layout) {
          if (FAILED(dw->CreateTextLayout(i.text.data(), i.text.size(),
                                          format.Get(), 128, 128,
                                          layout.GetAddressOf())))
            continue;
          if (i.bold)
            layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD,
                                  {0, UINT32(i.text.size())});
        }
        DWRITE_TEXT_METRICS m{};
        layout->GetMetrics(&m);
        DWRITE_OVERHANG_METRICS o{};
        layout->GetOverhangMetrics(&o);
        float w = float(i.r.right - i.r.left), h = float(i.r.bottom - i.r.top);
        float width = std::max(m.width, 128.f + o.right + o.left),
              height = std::max(m.height, 128.f + o.top + o.bottom);
        float scale = std::min(
            {1.f, w / std::max(width, 1.f), h / std::max(height, 1.f)});
        float x = i.r.left + (w - m.width * scale) / 2,
              y = i.r.top + (h - m.height * scale) / 2;
        target->PushAxisAlignedClip(
            D2D1::RectF(i.r.left, i.r.top, i.r.right, i.r.bottom),
            D2D1_ANTIALIAS_MODE_ALIASED);
        target->SetTransform(D2D1::Matrix3x2F(scale, 0, 0, scale, x, y));
        brush->SetColor(D2D1::ColorF(GetRValue(i.color) / 255.f,
                                     GetGValue(i.color) / 255.f,
                                     GetBValue(i.color) / 255.f));
        target->DrawTextLayout({0, 0}, layout.Get(), brush.Get());
        target->SetTransform(D2D1::Matrix3x2F::Identity());
        target->PopAxisAlignedClip();
      }
      target->EndDraw();
    }
    queue.clear();
  }
};
