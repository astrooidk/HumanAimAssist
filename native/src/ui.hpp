#pragma once

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

// Jewware presentation layer: a small, owned drawing + component system on top
// of GDI+. Everything is expressed in logical units and scaled to the device by
// Canvas, so the same layout is pixel-crisp at any display scale.
//
// The backend (aimtrainer::*) is untouched by this layer: pages read and write
// the existing settings structures and call the existing persistence helpers.

namespace jew {

struct Color {
    std::uint8_t r{};
    std::uint8_t g{};
    std::uint8_t b{};
    std::uint8_t a{255};
};

constexpr Color color_from_hex(unsigned value, std::uint8_t alpha = 255) noexcept {
    return Color{static_cast<std::uint8_t>((value >> 16U) & 0xFFU),
                 static_cast<std::uint8_t>((value >> 8U) & 0xFFU),
                 static_cast<std::uint8_t>(value & 0xFFU), alpha};
}

constexpr Color with_alpha(Color value, unsigned alpha) noexcept {
    return Color{value.r, value.g, value.b, static_cast<std::uint8_t>(alpha > 255U ? 255U : alpha)};
}

constexpr Color mix(Color a, Color b, float t) noexcept {
    const auto channel = [t](std::uint8_t x, std::uint8_t y) {
        const float value = static_cast<float>(x) + (static_cast<float>(y) - static_cast<float>(x)) * t;
        if (value < 0.0F) return static_cast<std::uint8_t>(0);
        if (value > 255.0F) return static_cast<std::uint8_t>(255);
        return static_cast<std::uint8_t>(value + 0.5F);
    };
    return Color{channel(a.r, b.r), channel(a.g, b.g), channel(a.b, b.b),
                 channel(a.a, b.a)};
}

// The identity: graphite chassis, one violet "spectral" light, restrained
// telemetry colours. Accent is used as light, never as paint.
namespace palette {

inline constexpr Color ink{0x08, 0x09, 0x0D, 255};
inline constexpr Color rail{0x0C, 0x0E, 0x15, 255};
inline constexpr Color rail_hover{0x14, 0x17, 0x21, 255};
inline constexpr Color surface{0x10, 0x13, 0x1A, 255};
inline constexpr Color card{0x16, 0x1A, 0x24, 255};
inline constexpr Color card_raised{0x1C, 0x21, 0x30, 255};
inline constexpr Color inset{0x0E, 0x11, 0x18, 255};
inline constexpr Color control{0x23, 0x28, 0x38, 255};
inline constexpr Color control_hover{0x2D, 0x34, 0x49, 255};
inline constexpr Color control_press{0x1B, 0x1F, 0x2C, 255};

inline constexpr Color violet{0x9A, 0x86, 0xFF, 255};
inline constexpr Color violet_deep{0x6C, 0x57, 0xE6, 255};
inline constexpr Color periwinkle{0x72, 0x93, 0xFF, 255};
inline constexpr Color violet_ghost{0x8F, 0x7B, 0xFF, 46};
inline constexpr Color periwinkle_ghost{0x6E, 0x8B, 0xFF, 36};

inline constexpr Color text{0xF4, 0xF6, 0xFB, 255};
inline constexpr Color text_soft{0xCF, 0xD5, 0xE4, 255};
inline constexpr Color muted{0xA3, 0xAA, 0xBD, 255};
inline constexpr Color dim{0x70, 0x78, 0x92, 255};

inline constexpr Color hairline{0xFF, 0xFF, 0xFF, 22};
inline constexpr Color hairline_strong{0xFF, 0xFF, 0xFF, 38};
inline constexpr Color input_edge{0xFF, 0xFF, 0xFF, 44};

inline constexpr Color mint{0x63, 0xDB, 0xA9, 255};
inline constexpr Color amber{0xF0, 0xBC, 0x66, 255};
inline constexpr Color rose{0xF4, 0x76, 0x8A, 255};

inline constexpr Color canvas_base{0x06, 0x07, 0x0A, 255};
inline constexpr Color canvas_grid{0x14, 0x17, 0x20, 255};
inline constexpr Color canvas_line{0x2A, 0x2F, 0x40, 255};

}  // namespace palette

struct Point {
    float x{};
    float y{};
};

struct Size {
    float w{};
    float h{};
};

struct Rect {
    float x{};
    float y{};
    float w{};
    float h{};

    [[nodiscard]] float right() const noexcept { return x + w; }
    [[nodiscard]] float bottom() const noexcept { return y + h; }
    [[nodiscard]] float cx() const noexcept { return x + w * 0.5F; }
    [[nodiscard]] float cy() const noexcept { return y + h * 0.5F; }

    [[nodiscard]] bool contains(float px, float py) const noexcept {
        return px >= x && px < x + w && py >= y && py < y + h;
    }

    [[nodiscard]] Rect inset(float amount) const noexcept {
        return Rect{x + amount, y + amount, w - amount * 2.0F, h - amount * 2.0F};
    }

    [[nodiscard]] Rect inset(float lx, float ty, float rx, float by) const noexcept {
        return Rect{x + lx, y + ty, w - lx - rx, h - ty - by};
    }

    [[nodiscard]] Rect cut_left(float amount) const noexcept {
        return Rect{x, y, amount, h};
    }

    [[nodiscard]] Rect cut_right(float amount) const noexcept {
        return Rect{x + w - amount, y, amount, h};
    }

    [[nodiscard]] Rect take_top(float amount) const noexcept {
        return Rect{x, y, w, amount};
    }

    [[nodiscard]] Rect below(float amount) const noexcept {
        return Rect{x, y + h + amount, w, h};
    }

    [[nodiscard]] Rect moved(float dx, float dy) const noexcept {
        return Rect{x + dx, y + dy, w, h};
    }

    [[nodiscard]] Rect clamped_to(const Rect& bounds) const noexcept;
};

enum class FontRole { display, text, mono };
enum class Align { left, center, right };
enum class Icon {
    assist,
    sliders,
    layers,
    dashboard,
    target,
    settings,
    pulse,
    search,
    bell,
    chevron_down,
    chevron_right,
    check,
    close,
    palette,
    lock,
    eye,
    mouse,
    keyboard,
    monitor,
    bolt,
    play,
    stop,
    pause,
    plus,
    trash,
    copy,
    folder,
    shield,
    spark,
    refresh,
    arrow_left,
    waves
};
enum class CursorShape { arrow, hand, text, resize_horizontal, cross };

class Canvas {
public:
    Canvas();
    ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    // Starts a frame into the back buffer; the buffer is rebuilt on resize.
    bool begin(HDC target, int width, int height, float scale);
    void end();

    [[nodiscard]] float scale() const noexcept;
    [[nodiscard]] int device_width() const noexcept;
    [[nodiscard]] int device_height() const noexcept;

    void fill(const Rect& rect, Color color);
    void fill_rounded(const Rect& rect, float radius, Color color);
    void fill_rounded_gradient(const Rect& rect, float radius, Color from, Color to, bool vertical);
    void stroke_rounded(const Rect& rect, float radius, Color color, float width = 1.0F);
    void shadow(const Rect& rect, float radius, float spread, float offset_y, Color tint);
    void hairline_h(float x1, float x2, float y, Color color);
    void hairline_v(float x, float y1, float y2, Color color);
    void line(const Point& from, const Point& to, Color color, float width = 1.0F);
    void polyline(const std::vector<Point>& points, Color color, float width, bool closed = false);
    void fill_circle(float cx, float cy, float radius, Color color);
    void stroke_circle(float cx, float cy, float radius, Color color, float width = 1.0F);
    void stroke_arc(float cx, float cy, float radius, float start_degrees, float sweep_degrees,
                    Color color, float width);
    void fill_polygon(const std::vector<Point>& points, Color color);
    void glow(float cx, float cy, float radius, Color color);

    void push_clip(const Rect& rect);
    void pop_clip();

    void text(const Rect& box, const std::string& value, FontRole role, float size, int weight,
              Color color, Align align = Align::left);
    void text_wrapped(const Rect& box, const std::string& value, FontRole role, float size, int weight,
                      Color color);
    [[nodiscard]] Size measure(const std::string& value, FontRole role, float size, int weight) const;

    void icon(Icon icon, const Rect& box, Color color, float stroke = 1.6F);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Typography roles resolved once per process.
namespace type {
inline constexpr float page_title = 23.0F;
inline constexpr float card_title = 13.0F;
inline constexpr float label = 13.0F;
inline constexpr float body = 12.5F;
inline constexpr float helper = 11.5F;
inline constexpr float meta = 10.5F;
inline constexpr float metric = 26.0F;
inline constexpr float rail_caption = 9.0F;
inline constexpr int regular = 400;
inline constexpr int medium = 500;
inline constexpr int semibold = 600;
inline constexpr int bold = 700;
}  // namespace type

namespace metrics {
inline constexpr float rail_width = 58.0F;
inline constexpr float sidebar_width = 238.0F;
inline constexpr float topbar_height = 58.0F;
inline constexpr float content_padding = 26.0F;
inline constexpr float row_height = 46.0F;
inline constexpr float card_radius = 12.0F;
inline constexpr float control_radius = 8.0F;
inline constexpr float chip_radius = 6.0F;
}  // namespace metrics

bool ui_startup();
void ui_shutdown();
[[nodiscard]] bool ui_reduced_motion();
[[nodiscard]] float ui_now_seconds();

struct Input {
    float x{};
    float y{};
    bool inside{};
    bool down{};
    bool pressed{};
    bool released{};
    float wheel{};
    bool shift{};
    bool control{};
    float dt{1.0F / 60.0F};
    std::vector<unsigned> keys;
    std::string typed;

    [[nodiscard]] bool key(unsigned virtual_key) const;
};

struct ScrollState {
    float offset{};
    float view{};
    float max{};
    float grab{};
    bool dragging{};
};

struct Anim {
    float value{};
    float target{};
};

struct UiState {
    std::unordered_map<std::string, Anim> anims;
    std::string active;
    std::string focus;
    std::string popup;
    std::vector<std::string> focus_order;
    int focus_index{-1};
    int popup_hover{-1};
    float caret_seconds{};
    bool animating{};
    Rect modal{};
    bool has_modal{};
    std::string tooltip;
    std::string tooltip_pending;
    float tooltip_x{};
    float tooltip_y{};
    float tooltip_w{};
    float tooltip_h{};
    float tooltip_time{};
    CursorShape cursor{CursorShape::arrow};
    bool editing{};
};

struct Interaction {
    bool hover{};
    bool down{};
    bool clicked{};
    float press{};  // 0..1 animated depression, for visual feedback
};

class Ui {
public:
    Ui(Canvas& canvas, const Input& input, UiState& state);

    [[nodiscard]] Canvas& canvas() const noexcept { return canvas_; }
    [[nodiscard]] const Input& input() const noexcept { return input_; }
    [[nodiscard]] UiState& state() noexcept { return state_; }
    [[nodiscard]] float dt() const noexcept { return input_.dt; }

    [[nodiscard]] Interaction interact(const std::string& id, const Rect& rect, bool enabled = true,
                                       CursorShape shape = CursorShape::hand);
    [[nodiscard]] bool hovered(const Rect& rect, bool enabled = true, CursorShape shape = CursorShape::hand);
    [[nodiscard]] bool blocked(const Rect& rect) const;
    [[nodiscard]] bool focused(const std::string& id) const { return state_.focus == id; }

    // Smooth value that follows target with a dt-stable exponential curve.
    [[nodiscard]] float animate(const std::string& key, float target, float rate = 16.0F);
    [[nodiscard]] float value_of(const std::string& key) const;

    void set_focus(const std::string& id);
    void clear_focus();
    [[nodiscard]] bool popup_open(const std::string& id) const { return state_.popup == id; }
    void open_popup(const std::string& id);
    void close_popup();
    void push_modal(const Rect& rect);
    void clear_modal();
    void capture_tooltip(const Rect& anchor, const std::string& text);
    void draw_tooltip();
    void reset_cursor();

private:
    Canvas& canvas_;
    const Input& input_;
    UiState& state_;
};

[[nodiscard]] bool ui_has_motion(const UiState& state);

enum class ButtonKind { primary, secondary, ghost, danger };
enum class ToggleKind { switch_control, check };

bool button(Ui& ui, const std::string& id, const Rect& rect, const std::string& label, ButtonKind kind,
            bool enabled = true);
bool icon_button(Ui& ui, const std::string& id, const Rect& rect, Icon icon, const std::string& tooltip,
                 bool enabled = true, bool selected = false);
bool action_button(Ui& ui, const std::string& id, const Rect& rect, Icon icon, const std::string& label,
                   ButtonKind kind, bool enabled = true);
bool nav_item(Ui& ui, const std::string& id, const Rect& rect, Icon icon, const std::string& label,
              bool selected, const std::string& trailing = {});
bool rail_item(Ui& ui, const std::string& id, const Rect& rect, Icon icon, const std::string& tooltip,
               bool selected);
bool toggle_row(Ui& ui, const std::string& id, const Rect& row, const std::string& label,
                const std::string& helper, bool& value, bool enabled = true);
bool check_row(Ui& ui, const std::string& id, const Rect& row, const std::string& label, bool& value,
               bool enabled = true);
bool slider_row(Ui& ui, const std::string& id, const Rect& row, const std::string& label,
                const std::string& value_text, float& fraction, float step);
bool dropdown_row(Ui& ui, const std::string& id, const Rect& row, const std::string& label,
                  const std::vector<std::string>& items, int index,
                  std::function<void(int)> on_commit = {});
bool text_field(Ui& ui, const std::string& id, const Rect& rect, std::string& buffer,
                const std::string& placeholder, bool with_icon = false);
void label_text(Ui& ui, const Rect& rect, const std::string& value, float size, int weight, Color color,
                Align align = Align::left);
void card(Ui& ui, const Rect& rect, bool raised = false);
void hairline(Ui& ui, float x1, float x2, float y);
void section_header(Ui& ui, const Rect& rect, const std::string& title, const std::string& detail = {});
void keycap(Ui& ui, const Rect& rect, const std::string& text);
void status_pill(Ui& ui, const Rect& rect, const std::string& label, Color tone, float pulse);
void badge(Ui& ui, const Rect& rect, const std::string& text, Color tone);
void render_popup(Ui& ui);

struct PopupRequest {
    bool valid{};
    std::string id;
    Rect rect{};
    std::vector<std::string> items;
    int current{};
    std::function<void(int)> on_commit;
};

[[nodiscard]] PopupRequest& pending_popup();

struct ScrollArea {
    ScrollArea(Ui& ui, const std::string& id, const Rect& viewport, ScrollState& state,
               float content_height);
    ~ScrollArea();
    ScrollArea(const ScrollArea&) = delete;
    ScrollArea& operator=(const ScrollArea&) = delete;

    [[nodiscard]] Rect content() const noexcept { return content_; }

private:
    Ui& ui_;
    ScrollState& state_;
    Rect viewport_{};
    Rect content_{};
    std::string id_;
};

// Shared helpers for small formatting jobs used by pages.
[[nodiscard]] std::string format_int(int value);
[[nodiscard]] std::string format_float(float value, int decimals);
[[nodiscard]] std::string format_percent(float fraction, int decimals = 0);
[[nodiscard]] std::string trim_number(double value, int decimals);

}  // namespace jew
