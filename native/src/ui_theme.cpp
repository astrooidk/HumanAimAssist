#include "ui.hpp"

#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace jew {
namespace {

ULONG_PTR g_token = 0;
bool g_started = false;
bool g_reduced_motion = false;

const wchar_t* g_sans_family = L"Segoe UI";
const wchar_t* g_semibold_family = L"Segoe UI Semibold";
const wchar_t* g_mono_family = L"Consolas";
bool g_semibold_is_face = false;

bool family_available(const wchar_t* name) {
    Gdiplus::FontFamily family(name);
    return family.IsAvailable() != FALSE;
}

std::wstring widen_utf8(const std::string& text) {
    if (text.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (count <= 1) {
        return std::wstring(text.begin(), text.end());
    }
    std::wstring result(static_cast<std::size_t>(count - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, result.data(), count);
    return result;
}

Gdiplus::Color to_gdi(Color value) {
    return Gdiplus::Color(value.a, value.r, value.g, value.b);
}

Gdiplus::RectF to_gdi(const Rect& rect, float scale) {
    return Gdiplus::RectF(rect.x * scale, rect.y * scale, rect.w * scale, rect.h * scale);
}

void make_rounded_path(Gdiplus::GraphicsPath& path, const Rect& rect, float radius, float scale) {
    const float x = rect.x * scale;
    const float y = rect.y * scale;
    const float w = rect.w * scale;
    const float h = rect.h * scale;
    const float limit = std::min(w, h) * 0.5F;
    const float r = std::clamp(radius * scale, 0.0F, limit);
    if (r <= 0.5F) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    const float d = r * 2.0F;
    path.AddArc(x, y, d, d, 180.0F, 90.0F);
    path.AddArc(x + w - d, y, d, d, 270.0F, 90.0F);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0F, 90.0F);
    path.AddArc(x, y + h - d, d, d, 90.0F, 90.0F);
    path.CloseFigure();
}

void paint_icon(Gdiplus::Graphics& g, Icon icon, const Rect& box, Color color, float stroke, float scale) {
    const float x = box.x * scale;
    const float y = box.y * scale;
    const float w = box.w * scale;
    const float h = box.h * scale;
    const float unit = w / 24.0F;
    const auto px = [x, unit](float value) { return x + value * unit; };
    const auto py = [y, h](float value) { return y + value * (h / 24.0F); };

    Gdiplus::Pen pen(to_gdi(color), std::max(1.0F, stroke * unit));
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    Gdiplus::SolidBrush brush(to_gdi(color));

    const auto poly = [&](std::initializer_list<Gdiplus::PointF> points, bool closed) {
        std::vector<Gdiplus::PointF> scaled;
        scaled.reserve(points.size());
        for (const auto& item : points) scaled.push_back(Gdiplus::PointF(px(item.X), py(item.Y)));
        if (closed) {
            g.DrawPolygon(&pen, scaled.data(), static_cast<INT>(scaled.size()));
        } else {
            g.DrawLines(&pen, scaled.data(), static_cast<INT>(scaled.size()));
        }
    };
    const auto seg = [&](float ax, float ay, float bx, float by) {
        g.DrawLine(&pen, px(ax), py(ay), px(bx), py(by));
    };
    const auto dot = [&](float cx, float cy, float radius) {
        g.FillEllipse(&brush, px(cx - radius), py(cy - radius), radius * 2.0F * unit,
                      radius * 2.0F * unit);
    };
    const auto ring = [&](float cx, float cy, float radius) {
        g.DrawEllipse(&pen, px(cx - radius), py(cy - radius), radius * 2.0F * unit,
                      radius * 2.0F * unit);
    };
    const auto arc = [&](float ax, float ay, float aw, float ah, float start, float sweep) {
        g.DrawArc(&pen, px(ax), py(ay), aw * unit, ah * unit, start, sweep);
    };
    const auto round_box = [&](Gdiplus::GraphicsPath& path, float bx, float by, float bw, float bh, float radius) {
        const Gdiplus::RectF r(px(bx), py(by), bw * unit, bh * unit);
        const float d = radius * unit * 2.0F;
        if (d <= 0.5F) {
            path.AddRectangle(r);
        } else {
            path.AddArc(r.X, r.Y, d, d, 180.0F, 90.0F);
            path.AddArc(r.GetRight() - d, r.Y, d, d, 270.0F, 90.0F);
            path.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0.0F, 90.0F);
            path.AddArc(r.X, r.GetBottom() - d, d, d, 90.0F, 90.0F);
            path.CloseFigure();
        }
    };

    switch (icon) {
    case Icon::assist:
        ring(12.0F, 12.0F, 7.0F);
        seg(12.0F, 2.2F, 12.0F, 5.6F);
        seg(12.0F, 18.4F, 12.0F, 21.8F);
        seg(2.2F, 12.0F, 5.6F, 12.0F);
        seg(18.4F, 12.0F, 21.8F, 12.0F);
        dot(12.0F, 12.0F, 1.2F);
        break;
    case Icon::sliders:
        seg(3.0F, 6.5F, 21.0F, 6.5F);
        seg(3.0F, 12.0F, 21.0F, 12.0F);
        seg(3.0F, 17.5F, 21.0F, 17.5F);
        dot(9.0F, 6.5F, 2.3F);
        dot(15.5F, 12.0F, 2.3F);
        dot(7.0F, 17.5F, 2.3F);
        break;
    case Icon::layers:
        poly({{12.0F, 3.2F}, {21.0F, 7.6F}, {12.0F, 12.0F}, {3.0F, 7.6F}}, true);
        poly({{3.4F, 12.2F}, {12.0F, 16.4F}, {20.6F, 12.2F}}, false);
        poly({{3.4F, 16.2F}, {12.0F, 20.4F}, {20.6F, 16.2F}}, false);
        break;
    case Icon::dashboard: {
        Gdiplus::GraphicsPath a;
        Gdiplus::GraphicsPath b;
        Gdiplus::GraphicsPath c;
        Gdiplus::GraphicsPath d;
        round_box(a, 3.5F, 3.5F, 7.0F, 9.0F, 1.6F);
        round_box(b, 13.5F, 3.5F, 7.0F, 5.6F, 1.6F);
        round_box(c, 3.5F, 15.4F, 7.0F, 5.1F, 1.6F);
        round_box(d, 13.5F, 12.0F, 7.0F, 8.5F, 1.6F);
        g.DrawPath(&pen, &a);
        g.DrawPath(&pen, &b);
        g.DrawPath(&pen, &c);
        g.DrawPath(&pen, &d);
        break;
    }
    case Icon::target:
        ring(12.0F, 12.0F, 8.6F);
        ring(12.0F, 12.0F, 4.4F);
        dot(12.0F, 12.0F, 1.3F);
        break;
    case Icon::settings:
        ring(12.0F, 12.0F, 3.0F);
        for (int index = 0; index < 8; ++index) {
            const float angle = static_cast<float>(index) * 0.78539816F;
            const float cx = std::cos(angle);
            const float cy = std::sin(angle);
            seg(12.0F + cx * 6.2F, 12.0F + cy * 6.2F, 12.0F + cx * 8.8F, 12.0F + cy * 8.8F);
        }
        break;
    case Icon::pulse:
        poly({{2.4F, 12.6F}, {7.2F, 12.6F}, {9.7F, 6.4F}, {13.6F, 18.0F}, {16.0F, 10.2F},
              {17.9F, 12.6F}, {21.6F, 12.6F}}, false);
        break;
    case Icon::search:
        ring(10.6F, 10.6F, 6.0F);
        seg(15.2F, 15.2F, 20.6F, 20.6F);
        break;
    case Icon::bell:
        arc(6.4F, 3.6F, 11.2F, 13.0F, 180.0F, 180.0F);
        seg(6.4F, 10.1F, 5.4F, 16.8F);
        seg(17.6F, 10.1F, 18.6F, 16.8F);
        seg(4.6F, 16.8F, 19.4F, 16.8F);
        arc(9.6F, 17.4F, 4.8F, 4.4F, 15.0F, 150.0F);
        break;
    case Icon::chevron_down:
        poly({{6.2F, 9.4F}, {12.0F, 15.2F}, {17.8F, 9.4F}}, false);
        break;
    case Icon::chevron_right:
        poly({{9.4F, 6.2F}, {15.2F, 12.0F}, {9.4F, 17.8F}}, false);
        break;
    case Icon::check:
        poly({{5.0F, 12.6F}, {10.0F, 17.4F}, {19.0F, 7.0F}}, false);
        break;
    case Icon::close:
        seg(6.4F, 6.4F, 17.6F, 17.6F);
        seg(17.6F, 6.4F, 6.4F, 17.6F);
        break;
    case Icon::palette:
        ring(12.0F, 12.0F, 8.4F);
        dot(9.2F, 9.0F, 1.4F);
        dot(14.8F, 8.6F, 1.4F);
        dot(15.4F, 14.2F, 1.4F);
        break;
    case Icon::lock: {
        Gdiplus::GraphicsPath body;
        round_box(body, 4.8F, 10.4F, 14.4F, 9.8F, 2.2F);
        g.DrawPath(&pen, &body);
        arc(8.2F, 3.6F, 7.6F, 9.4F, 180.0F, 180.0F);
        seg(8.2F, 8.3F, 8.2F, 10.4F);
        seg(15.8F, 8.3F, 15.8F, 10.4F);
        dot(12.0F, 15.2F, 1.3F);
        break;
    }
    case Icon::eye:
        arc(2.0F, 5.0F, 20.0F, 14.0F, 180.0F, 180.0F);
        arc(2.0F, 5.0F, 20.0F, 14.0F, 0.0F, 180.0F);
        dot(12.0F, 12.0F, 2.7F);
        break;
    case Icon::mouse: {
        Gdiplus::GraphicsPath body;
        round_box(body, 7.0F, 2.8F, 10.0F, 18.4F, 4.6F);
        g.DrawPath(&pen, &body);
        seg(7.0F, 10.8F, 17.0F, 10.8F);
        Gdiplus::GraphicsPath wheel;
        round_box(wheel, 10.8F, 5.6F, 2.4F, 3.6F, 1.2F);
        g.FillPath(&brush, &wheel);
        break;
    }
    case Icon::keyboard: {
        Gdiplus::GraphicsPath body;
        round_box(body, 2.4F, 5.8F, 19.2F, 12.4F, 2.4F);
        g.DrawPath(&pen, &body);
        dot(6.6F, 10.0F, 1.0F);
        dot(10.2F, 10.0F, 1.0F);
        dot(13.8F, 10.0F, 1.0F);
        dot(17.4F, 10.0F, 1.0F);
        seg(8.2F, 14.6F, 15.8F, 14.6F);
        break;
    }
    case Icon::monitor: {
        Gdiplus::GraphicsPath body;
        round_box(body, 2.6F, 4.2F, 18.8F, 12.4F, 2.2F);
        g.DrawPath(&pen, &body);
        seg(12.0F, 16.6F, 12.0F, 20.0F);
        seg(8.0F, 20.0F, 16.0F, 20.0F);
        break;
    }
    case Icon::bolt: {
        std::vector<Gdiplus::PointF> bolt;
        bolt.emplace_back(px(13.4F), py(2.4F));
        bolt.emplace_back(px(5.0F), py(13.2F));
        bolt.emplace_back(px(11.0F), py(13.2F));
        bolt.emplace_back(px(10.2F), py(21.6F));
        bolt.emplace_back(px(19.0F), py(10.6F));
        bolt.emplace_back(px(13.0F), py(10.6F));
        g.FillPolygon(&brush, bolt.data(), static_cast<INT>(bolt.size()));
        break;
    }
    case Icon::play: {
        Gdiplus::PointF points[3] = {Gdiplus::PointF(px(8.0F), py(5.2F)),
                                     Gdiplus::PointF(px(18.6F), py(12.0F)),
                                     Gdiplus::PointF(px(8.0F), py(18.8F))};
        g.FillPolygon(&brush, points, 3);
        break;
    }
    case Icon::stop: {
        Gdiplus::GraphicsPath square;
        round_box(square, 6.4F, 6.4F, 11.2F, 11.2F, 2.0F);
        g.FillPath(&brush, &square);
        break;
    }
    case Icon::pause: {
        Gdiplus::GraphicsPath left;
        Gdiplus::GraphicsPath right;
        round_box(left, 6.8F, 5.2F, 3.6F, 13.6F, 1.4F);
        round_box(right, 13.6F, 5.2F, 3.6F, 13.6F, 1.4F);
        g.FillPath(&brush, &left);
        g.FillPath(&brush, &right);
        break;
    }
    case Icon::plus:
        seg(12.0F, 5.0F, 12.0F, 19.0F);
        seg(5.0F, 12.0F, 19.0F, 12.0F);
        break;
    case Icon::trash:
        seg(4.0F, 6.8F, 20.0F, 6.8F);
        poly({{9.0F, 6.8F}, {9.4F, 4.4F}, {14.6F, 4.4F}, {15.0F, 6.8F}}, false);
        poly({{6.4F, 6.8F}, {7.4F, 19.6F}, {16.6F, 19.6F}, {17.6F, 6.8F}}, false);
        seg(10.4F, 10.2F, 10.4F, 16.2F);
        seg(13.6F, 10.2F, 13.6F, 16.2F);
        break;
    case Icon::copy: {
        Gdiplus::GraphicsPath front;
        round_box(front, 8.6F, 8.6F, 11.6F, 11.6F, 2.0F);
        g.DrawPath(&pen, &front);
        poly({{15.4F, 5.4F}, {5.8F, 5.4F}, {4.4F, 6.8F}, {4.4F, 15.6F}}, false);
        break;
    }
    case Icon::folder:
        poly({{3.2F, 19.0F}, {3.2F, 6.2F}, {9.8F, 6.2F}, {12.0F, 9.0F}, {20.8F, 9.0F},
              {20.8F, 19.0F}}, true);
        break;
    case Icon::shield:
        poly({{12.0F, 3.0F}, {20.0F, 6.0F}, {20.0F, 12.0F}, {17.2F, 17.8F}, {12.0F, 21.0F},
              {6.8F, 17.8F}, {4.0F, 12.0F}, {4.0F, 6.0F}}, true);
        break;
    case Icon::spark:
        poly({{12.0F, 3.0F}, {14.0F, 10.0F}, {21.0F, 12.0F}, {14.0F, 14.0F}, {12.0F, 21.0F},
              {10.0F, 14.0F}, {3.0F, 12.0F}, {10.0F, 10.0F}}, true);
        break;
    case Icon::refresh:
        arc(4.0F, 4.0F, 16.0F, 16.0F, 40.0F, 280.0F);
        poly({{6.6F, 5.4F}, {6.0F, 9.8F}, {10.2F, 9.0F}}, false);
        break;
    case Icon::arrow_left:
        seg(19.0F, 12.0F, 5.0F, 12.0F);
        poly({{11.0F, 6.0F}, {5.0F, 12.0F}, {11.0F, 18.0F}}, false);
        break;
    case Icon::waves:
        seg(3.2F, 7.6F, 17.0F, 7.6F);
        seg(3.2F, 12.0F, 20.8F, 12.0F);
        seg(3.2F, 16.4F, 13.4F, 16.4F);
        break;
    }
}

}  // namespace

Rect Rect::clamped_to(const Rect& bounds) const noexcept {
    Rect result = *this;
    if (result.w > bounds.w) result.w = bounds.w;
    if (result.h > bounds.h) result.h = bounds.h;
    if (result.x < bounds.x) result.x = bounds.x;
    if (result.y < bounds.y) result.y = bounds.y;
    if (result.x + result.w > bounds.x + bounds.w) result.x = bounds.x + bounds.w - result.w;
    if (result.y + result.h > bounds.y + bounds.h) result.y = bounds.y + bounds.h - result.h;
    return result;
}

bool ui_startup() {
    if (g_started) return true;
    Gdiplus::GdiplusStartupInput input;
    if (Gdiplus::GdiplusStartup(&g_token, &input, nullptr) != Gdiplus::Ok) return false;
    g_started = true;

    BOOL animations = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0) != FALSE) {
        g_reduced_motion = animations == FALSE;
    }

    if (family_available(L"Segoe UI Variable Text")) {
        g_sans_family = L"Segoe UI Variable Text";
    }
    if (family_available(L"Segoe UI Semibold")) {
        g_semibold_family = L"Segoe UI Semibold";
        g_semibold_is_face = true;
    } else if (family_available(L"Segoe UI Variable Display")) {
        g_semibold_family = L"Segoe UI Variable Display";
    }
    if (family_available(L"Cascadia Mono")) {
        g_mono_family = L"Cascadia Mono";
    } else if (!family_available(L"Consolas")) {
        g_mono_family = L"Courier New";
    }
    return true;
}

void ui_shutdown() {
    if (!g_started) return;
    Gdiplus::GdiplusShutdown(g_token);
    g_started = false;
}

bool ui_reduced_motion() { return g_reduced_motion; }

float ui_now_seconds() {
    static LARGE_INTEGER frequency = [] {
        LARGE_INTEGER value{};
        QueryPerformanceFrequency(&value);
        return value;
    }();
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    if (frequency.QuadPart == 0) return 0.0F;
    return static_cast<float>(static_cast<double>(counter.QuadPart) / static_cast<double>(frequency.QuadPart));
}

const Gdiplus::Font* acquire_font(std::unordered_map<std::uint64_t, Gdiplus::Font*>& fonts,
                                  FontRole role, float size, int weight, float scale) {
    const auto rounded = static_cast<std::uint64_t>(std::lround(size * 10.0F));
    const std::uint64_t key = (static_cast<std::uint64_t>(role) << 48) |
                              ((static_cast<std::uint64_t>(std::clamp(weight, 100, 900)) / 100ULL) << 32) |
                              rounded;
    const auto found = fonts.find(key);
    if (found != fonts.end()) return found->second;

    const wchar_t* family = g_sans_family;
    INT style = Gdiplus::FontStyleRegular;
    if (role == FontRole::mono) {
        family = g_mono_family;
        if (weight >= 600) style = Gdiplus::FontStyleBold;
    } else if (weight >= 600) {
        family = g_semibold_family;
        if (!g_semibold_is_face) style = Gdiplus::FontStyleBold;
    }
    const wchar_t* effective = family;
    {
        Gdiplus::FontFamily probe(family);
        if (!probe.IsAvailable()) effective = L"Segoe UI";
    }
    Gdiplus::FontFamily font_family(effective);
    auto* font = new Gdiplus::Font(&font_family, std::max(6.0F, size * scale), style, Gdiplus::UnitPixel);
    fonts.emplace(key, font);
    return font;
}

struct Canvas::Impl {
    HDC target{};
    int width{};
    int height{};
    float scale{1.0F};
    Gdiplus::Bitmap* bitmap{};
    Gdiplus::Graphics* graphics{};
    bool ready{};
    std::unordered_map<std::uint64_t, Gdiplus::Font*> fonts;
    std::vector<UINT> clips;

    void release() {
        for (auto& entry : fonts) delete entry.second;
        fonts.clear();
        delete graphics;
        graphics = nullptr;
        delete bitmap;
        bitmap = nullptr;
        clips.clear();
        ready = false;
    }

    ~Impl() { release(); }
};

Canvas::Canvas() : impl_(std::make_unique<Impl>()) {}
Canvas::~Canvas() = default;

bool Canvas::begin(HDC target, int width, int height, float scale) {
    if (target == nullptr || width <= 0 || height <= 0 || !g_started) return false;
    impl_->ready = false;
    if (impl_->bitmap == nullptr || impl_->width != width || impl_->height != height) {
        for (auto& entry : impl_->fonts) delete entry.second;
        impl_->fonts.clear();
        delete impl_->graphics;
        impl_->graphics = nullptr;
        delete impl_->bitmap;
        impl_->bitmap = nullptr;
        impl_->clips.clear();
        impl_->bitmap = new Gdiplus::Bitmap(width, height, PixelFormat32bppPARGB);
        if (impl_->bitmap->GetLastStatus() != Gdiplus::Ok) {
            delete impl_->bitmap;
            impl_->bitmap = nullptr;
            return false;
        }
        impl_->bitmap->SetResolution(96.0F, 96.0F);
        impl_->graphics = new Gdiplus::Graphics(impl_->bitmap);
        impl_->graphics->SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        impl_->graphics->SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        impl_->graphics->SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        impl_->graphics->SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
        impl_->width = width;
        impl_->height = height;
    }
    impl_->target = target;
    impl_->scale = scale > 0.0F ? scale : 1.0F;
    impl_->clips.clear();
    impl_->graphics->ResetClip();
    impl_->graphics->ResetTransform();
    impl_->ready = true;
    return true;
}

void Canvas::end() {
    if (!impl_->ready || impl_->target == nullptr || impl_->bitmap == nullptr) return;
    Gdiplus::Graphics screen(impl_->target);
    screen.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
    screen.SetInterpolationMode(Gdiplus::InterpolationModeNearestNeighbor);
    screen.SetPixelOffsetMode(Gdiplus::PixelOffsetModeNone);
    screen.DrawImage(impl_->bitmap, Gdiplus::Rect(0, 0, impl_->width, impl_->height), 0, 0,
                     impl_->width, impl_->height, Gdiplus::UnitPixel);
    impl_->ready = false;
}

float Canvas::scale() const noexcept { return impl_->scale; }
int Canvas::device_width() const noexcept { return impl_->width; }
int Canvas::device_height() const noexcept { return impl_->height; }

void Canvas::fill(const Rect& rect, Color color) {
    if (rect.w <= 0.0F || rect.h <= 0.0F) return;
    Gdiplus::SolidBrush brush(to_gdi(color));
    impl_->graphics->FillRectangle(&brush, to_gdi(rect, impl_->scale));
}

void Canvas::fill_rounded(const Rect& rect, float radius, Color color) {
    if (rect.w <= 0.0F || rect.h <= 0.0F) return;
    Gdiplus::GraphicsPath path;
    make_rounded_path(path, rect, radius, impl_->scale);
    Gdiplus::SolidBrush brush(to_gdi(color));
    impl_->graphics->FillPath(&brush, &path);
}

void Canvas::fill_rounded_gradient(const Rect& rect, float radius, Color from, Color to, bool vertical) {
    if (rect.w <= 0.0F || rect.h <= 0.0F) return;
    Gdiplus::GraphicsPath path;
    make_rounded_path(path, rect, radius, impl_->scale);
    Gdiplus::RectF bounds = to_gdi(rect, impl_->scale);
    Gdiplus::LinearGradientBrush brush(bounds, to_gdi(from), to_gdi(to),
                                       vertical ? Gdiplus::LinearGradientModeVertical
                                                : Gdiplus::LinearGradientModeHorizontal);
    impl_->graphics->FillPath(&brush, &path);
}

void Canvas::stroke_rounded(const Rect& rect, float radius, Color color, float width) {
    if (rect.w <= 0.0F || rect.h <= 0.0F) return;
    Gdiplus::GraphicsPath path;
    make_rounded_path(path, rect, radius, impl_->scale);
    Gdiplus::Pen pen(to_gdi(color), std::max(1.0F, width * impl_->scale));
    impl_->graphics->DrawPath(&pen, &path);
}

void Canvas::shadow(const Rect& rect, float radius, float spread, float offset_y, Color tint) {
    constexpr int layers = 5;
    const float step = spread / static_cast<float>(layers);
    for (int index = layers; index >= 1; --index) {
        const float grow = step * static_cast<float>(index);
        const float falloff = 1.0F - static_cast<float>(index) / static_cast<float>(layers + 1);
        const auto alpha = static_cast<unsigned>(tint.a * falloff * falloff);
        stroke_rounded(Rect{rect.x - grow, rect.y + offset_y - grow, rect.w + grow * 2.0F,
                            rect.h + grow * 2.0F},
                       radius + grow, with_alpha(tint, alpha), std::max(1.0F, step * 1.6F));
    }
}

void Canvas::hairline_h(float x1, float x2, float y, Color color) {
    const float s = impl_->scale;
    const Gdiplus::Pen pen(to_gdi(color), 1.0F);
    impl_->graphics->DrawLine(&pen, x1 * s, std::floor(y * s) + 0.5F, x2 * s, std::floor(y * s) + 0.5F);
}

void Canvas::hairline_v(float x, float y1, float y2, Color color) {
    const float s = impl_->scale;
    const Gdiplus::Pen pen(to_gdi(color), 1.0F);
    impl_->graphics->DrawLine(&pen, std::floor(x * s) + 0.5F, y1 * s, std::floor(x * s) + 0.5F, y2 * s);
}

void Canvas::line(const Point& from, const Point& to, Color color, float width) {
    const float s = impl_->scale;
    Gdiplus::Pen pen(to_gdi(color), std::max(1.0F, width * s));
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    impl_->graphics->DrawLine(&pen, from.x * s, from.y * s, to.x * s, to.y * s);
}

void Canvas::polyline(const std::vector<Point>& points, Color color, float width, bool closed) {
    if (points.size() < 2) return;
    const float s = impl_->scale;
    std::vector<Gdiplus::PointF> scaled;
    scaled.reserve(points.size());
    for (const auto& item : points) scaled.emplace_back(item.x * s, item.y * s);
    Gdiplus::Pen pen(to_gdi(color), std::max(1.0F, width * s));
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    pen.SetLineJoin(Gdiplus::LineJoinRound);
    if (closed) {
        impl_->graphics->DrawPolygon(&pen, scaled.data(), static_cast<INT>(scaled.size()));
    } else {
        impl_->graphics->DrawLines(&pen, scaled.data(), static_cast<INT>(scaled.size()));
    }
}

void Canvas::fill_circle(float cx, float cy, float radius, Color color) {
    if (radius <= 0.0F) return;
    const float s = impl_->scale;
    Gdiplus::SolidBrush brush(to_gdi(color));
    impl_->graphics->FillEllipse(&brush, (cx - radius) * s, (cy - radius) * s, radius * 2.0F * s,
                                 radius * 2.0F * s);
}

void Canvas::stroke_circle(float cx, float cy, float radius, Color color, float width) {
    if (radius <= 0.0F) return;
    const float s = impl_->scale;
    Gdiplus::Pen pen(to_gdi(color), std::max(1.0F, width * s));
    impl_->graphics->DrawEllipse(&pen, (cx - radius) * s, (cy - radius) * s, radius * 2.0F * s,
                                 radius * 2.0F * s);
}

void Canvas::stroke_arc(float cx, float cy, float radius, float start_degrees, float sweep_degrees,
                        Color color, float width) {
    if (radius <= 0.0F) return;
    const float s = impl_->scale;
    Gdiplus::Pen pen(to_gdi(color), std::max(1.0F, width * s));
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    impl_->graphics->DrawArc(&pen, (cx - radius) * s, (cy - radius) * s, radius * 2.0F * s,
                             radius * 2.0F * s, start_degrees, sweep_degrees);
}

void Canvas::fill_polygon(const std::vector<Point>& points, Color color) {
    if (points.size() < 3) return;
    const float s = impl_->scale;
    std::vector<Gdiplus::PointF> scaled;
    scaled.reserve(points.size());
    for (const auto& item : points) scaled.emplace_back(item.x * s, item.y * s);
    Gdiplus::SolidBrush brush(to_gdi(color));
    impl_->graphics->FillPolygon(&brush, scaled.data(), static_cast<INT>(scaled.size()));
}

void Canvas::glow(float cx, float cy, float radius, Color color) {
    if (radius <= 0.0F) return;
    const float s = impl_->scale;
    Gdiplus::GraphicsPath path;
    path.AddEllipse((cx - radius) * s, (cy - radius) * s, radius * 2.0F * s, radius * 2.0F * s);
    Gdiplus::PathGradientBrush brush(&path);
    const Gdiplus::Color center = to_gdi(color);
    const Gdiplus::Color edge = to_gdi(with_alpha(color, 0));
    INT surround_count = 1;
    brush.SetCenterColor(center);
    brush.SetSurroundColors(&edge, &surround_count);
    impl_->graphics->FillPath(&brush, &path);
}

void Canvas::push_clip(const Rect& rect) {
    impl_->clips.push_back(impl_->graphics->Save());
    impl_->graphics->IntersectClip(to_gdi(rect, impl_->scale));
}

void Canvas::pop_clip() {
    if (impl_->clips.empty()) return;
    impl_->graphics->Restore(impl_->clips.back());
    impl_->clips.pop_back();
}

void Canvas::text(const Rect& box, const std::string& value, FontRole role, float size, int weight,
                  Color color, Align align) {
    if (value.empty() || box.w <= 0.0F) return;
    const float s = impl_->scale;
    const Gdiplus::Font* font = acquire_font(impl_->fonts, role, size, weight, s);
    if (font == nullptr) return;
    const std::wstring wide = widen_utf8(value);
    Gdiplus::StringFormat format;
    format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsNoClip);
    format.SetAlignment(align == Align::left ? Gdiplus::StringAlignmentNear
                       : align == Align::center ? Gdiplus::StringAlignmentCenter
                                                : Gdiplus::StringAlignmentFar);
    format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    format.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    Gdiplus::SolidBrush brush(to_gdi(color));
    impl_->graphics->DrawString(wide.c_str(), static_cast<INT>(wide.size()), font, to_gdi(box, s),
                                &format, &brush);
}

void Canvas::text_wrapped(const Rect& box, const std::string& value, FontRole role, float size,
                          int weight, Color color) {
    if (value.empty() || box.w <= 0.0F) return;
    const float s = impl_->scale;
    const Gdiplus::Font* font = acquire_font(impl_->fonts, role, size, weight, s);
    if (font == nullptr) return;
    const std::wstring wide = widen_utf8(value);
    Gdiplus::StringFormat format;
    format.SetFormatFlags(0);
    format.SetAlignment(Gdiplus::StringAlignmentNear);
    format.SetLineAlignment(Gdiplus::StringAlignmentNear);
    format.SetTrimming(Gdiplus::StringTrimmingEllipsisWord);
    Gdiplus::SolidBrush brush(to_gdi(color));
    impl_->graphics->DrawString(wide.c_str(), static_cast<INT>(wide.size()), font, to_gdi(box, s),
                                &format, &brush);
}

Size Canvas::measure(const std::string& value, FontRole role, float size, int weight) const {
    if (value.empty()) return Size{};
    const float s = impl_->scale;
    const Gdiplus::Font* font = acquire_font(impl_->fonts, role, size, weight, s);
    if (font == nullptr || impl_->graphics == nullptr) return Size{};
    const std::wstring wide = widen_utf8(value);
    Gdiplus::StringFormat format;
    format.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap | Gdiplus::StringFormatFlagsNoClip);
    Gdiplus::RectF bounds{};
    impl_->graphics->MeasureString(wide.c_str(), static_cast<INT>(wide.size()), font,
                                   Gdiplus::RectF(0.0F, 0.0F, 8192.0F, 1024.0F), &format, &bounds);
    return Size{bounds.Width / s, bounds.Height / s};
}

void Canvas::icon(Icon icon, const Rect& box, Color color, float stroke) {
    if (box.w <= 0.0F || box.h <= 0.0F) return;
    paint_icon(*impl_->graphics, icon, box, color, stroke, impl_->scale);
}

// ---------------------------------------------------------------------------
// Interaction state
// ---------------------------------------------------------------------------

bool Input::key(unsigned virtual_key) const {
    return std::find(keys.begin(), keys.end(), virtual_key) != keys.end();
}

bool ui_has_motion(const UiState& state) {
    for (const auto& entry : state.anims) {
        if (std::fabs(entry.second.value - entry.second.target) > 0.002F) return true;
    }
    return false;
}

Ui::Ui(Canvas& canvas, const Input& input, UiState& state)
    : canvas_(canvas), input_(input), state_(state) {}

bool Ui::blocked(const Rect& rect) const {
    return state_.has_modal && state_.modal.contains(input_.x, input_.y) && !rect.contains(input_.x, input_.y);
}

bool Ui::hovered(const Rect& rect, bool enabled, CursorShape shape) {
    if (!enabled || state_.has_modal) return false;
    if (!rect.contains(input_.x, input_.y)) return false;
    state_.cursor = shape;
    return true;
}

Interaction Ui::interact(const std::string& id, const Rect& rect, bool enabled, CursorShape shape) {
    Interaction result;
    result.hover = hovered(rect, enabled, shape);
    if (enabled && result.hover && input_.pressed) {
        state_.active = id;
        state_.focus.clear();
    }
    if (state_.active == id) {
        result.down = input_.down;
        result.clicked = input_.released && result.hover;
        if (input_.released) state_.active.clear();
    }
    result.press = animate(id + "|press", result.down ? 1.0F : 0.0F, 26.0F);
    return result;
}

float Ui::animate(const std::string& key, float target, float rate) {
    const auto found = state_.anims.find(key);
    if (found == state_.anims.end()) {
        state_.anims.emplace(key, Anim{target, target});
        return target;
    }
    Anim& entry = found->second;
    entry.target = target;
    if (g_reduced_motion) {
        entry.value = target;
        return target;
    }
    const float delta = target - entry.value;
    if (std::fabs(delta) < 0.0015F) {
        entry.value = target;
        return target;
    }
    const float blend = 1.0F - std::exp(-std::max(0.0F, rate) * std::max(0.0F, input_.dt));
    entry.value += delta * blend;
    return entry.value;
}

float Ui::value_of(const std::string& key) const {
    const auto found = state_.anims.find(key);
    return found == state_.anims.end() ? 0.0F : found->second.value;
}

void Ui::set_focus(const std::string& id) { state_.focus = id; }
void Ui::clear_focus() { state_.focus.clear(); }
void Ui::open_popup(const std::string& id) {
    state_.popup = id;
    state_.popup_hover = -1;
}
void Ui::close_popup() {
    state_.popup.clear();
    state_.popup_hover = -1;
}
void Ui::push_modal(const Rect& rect) {
    state_.has_modal = true;
    state_.modal = rect;
}
void Ui::clear_modal() { state_.has_modal = false; }
void Ui::capture_tooltip(const Rect& anchor, const std::string& text) {
    if (text.empty()) return;
    state_.tooltip_pending = text;
    state_.tooltip_x = anchor.x;
    state_.tooltip_y = anchor.y;
    state_.tooltip_w = anchor.w;
    state_.tooltip_h = anchor.h;
}
void Ui::reset_cursor() { state_.cursor = CursorShape::arrow; }

void Ui::draw_tooltip() {
    if (state_.tooltip_pending.empty()) {
        state_.tooltip_time = 0.0F;
        state_.tooltip.clear();
        return;
    }
    if (state_.tooltip_pending != state_.tooltip) {
        state_.tooltip = state_.tooltip_pending;
        state_.tooltip_time = input_.dt;
        return;
    }
    state_.tooltip_time += input_.dt;
    if (state_.tooltip_time < 0.45F) return;
    const float appear = std::clamp((state_.tooltip_time - 0.45F) / 0.14F, 0.0F, 1.0F);
    const Size text = canvas_.measure(state_.tooltip, FontRole::text, type::helper, type::medium);
    const float width = text.w + 18.0F;
    const float height = 26.0F;
    const float logical_width = static_cast<float>(canvas_.device_width()) / canvas_.scale();
    float x = state_.tooltip_x + state_.tooltip_w * 0.5F - width * 0.5F;
    float y = state_.tooltip_y + state_.tooltip_h + 8.0F;
    if (x < 6.0F) x = 6.0F;
    if (x + width > logical_width - 6.0F) x = logical_width - width - 6.0F;
    const Rect box{x, y + (1.0F - appear) * 3.0F, width, height};
    canvas_.shadow(box, 8.0F, 8.0F, 2.0F, with_alpha(palette::ink, 120));
    canvas_.fill_rounded(box, 8.0F, with_alpha(color_from_hex(0x20242F), static_cast<unsigned>(250.0F * appear)));
    canvas_.stroke_rounded(box, 8.0F, with_alpha(palette::hairline_strong, static_cast<unsigned>(255.0F * appear)));
    canvas_.text(box, state_.tooltip, FontRole::text, type::helper, type::medium,
                 with_alpha(palette::text, static_cast<unsigned>(255.0F * appear)), Align::center);
}

// ---------------------------------------------------------------------------
// Formatting helpers
// ---------------------------------------------------------------------------

std::string format_int(int value) { return std::to_string(value); }

std::string format_float(float value, int decimals) {
    char buffer[48]{};
    const int places = std::clamp(decimals, 0, 6);
    std::snprintf(buffer, sizeof(buffer), "%.*f", places, static_cast<double>(value));
    return buffer;
}

std::string format_percent(float fraction, int decimals) {
    return format_float(fraction * 100.0F, decimals) + "%";
}

std::string trim_number(double value, int decimals) {
    std::string text = format_float(static_cast<float>(value), std::clamp(decimals, 0, 6));
    if (text.find('.') != std::string::npos) {
        while (!text.empty() && text.back() == '0') text.pop_back();
        if (!text.empty() && text.back() == '.') text.pop_back();
    }
    if (text == "-0") text = "0";
    return text;
}

}  // namespace jew
