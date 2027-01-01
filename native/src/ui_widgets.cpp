#include "ui.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace jew {
namespace {

constexpr float kPopupItem = 32.0F;
constexpr float kPopupPad = 5.0F;
constexpr float kPopupGap = 6.0F;

PopupRequest g_popup;

float clamp01(float value) { return std::clamp(value, 0.0F, 1.0F); }

void focus_ring(Canvas& canvas, const Rect& rect, float radius, float strength) {
    if (strength <= 0.02F) return;
    canvas.stroke_rounded(Rect{rect.x - 2.5F, rect.y - 2.5F, rect.w + 5.0F, rect.h + 5.0F},
                          radius + 2.5F, with_alpha(palette::violet, static_cast<unsigned>(150.0F * strength)),
                          1.5F);
}

bool keyboard_activate(const Ui& ui, const std::string& id, bool enabled) {
    if (!enabled || !ui.focused(id)) return false;
    const Input& in = ui.input();
    return in.key(VK_RETURN) || in.key(VK_SPACE);
}

Rect popup_bounds(Canvas& canvas, const Rect& anchor, const std::vector<std::string>& items) {
    float width = std::max(anchor.w, 128.0F);
    for (const auto& item : items) {
        const Size text = canvas.measure(item, FontRole::text, type::body, type::medium);
        width = std::max(width, text.w + 58.0F);
    }
    const float height = static_cast<float>(items.size()) * kPopupItem + kPopupPad * 2.0F;
    const float max_x = static_cast<float>(canvas.device_width()) / canvas.scale();
    const float max_y = static_cast<float>(canvas.device_height()) / canvas.scale();
    float x = std::clamp(anchor.x, 4.0F, std::max(4.0F, max_x - width - 4.0F));
    float y = anchor.bottom() + kPopupGap;
    if (y + height > max_y - 6.0F) y = std::max(6.0F, anchor.y - height - kPopupGap);
    return Rect{x, y, width, height};
}

// Draws the switch shell without interaction, used by both the standalone
// switch and the row variant so they can never drift apart.
void paint_switch(Canvas& canvas, const Rect& box, float on, float hover) {
    const float width = 40.0F;
    const float height = 22.0F;
    const Rect track{box.x + (box.w - width) * 0.5F, box.cy() - height * 0.5F, width, height};
    const Color off_base = mix(palette::control, palette::control_hover, hover);
    const Color top = mix(off_base, color_from_hex(0x9A88FF), on);
    const Color bottom = mix(off_base, color_from_hex(0x7089FF), on);
    canvas.fill_rounded_gradient(track, height * 0.5F, top, bottom, true);
    canvas.stroke_rounded(track, height * 0.5F,
                          mix(palette::hairline_strong, with_alpha(palette::violet, 170), on), 1.0F);
    const float knob_x = track.x + 11.0F + on * (width - height);
    const Color knob = mix(color_from_hex(0xAEB6C8), color_from_hex(0xFFFFFF), on);
    canvas.fill_circle(knob_x, track.cy() + 0.8F, 8.0F, with_alpha(color_from_hex(0x000000), 70));
    canvas.fill_circle(knob_x, track.cy(), 7.2F, knob);
}

bool combo(Ui& ui, const std::string& id, const Rect& rect, const std::vector<std::string>& items,
           int index, std::function<void(int)> on_commit) {
    Canvas& canvas = ui.canvas();
    const bool open = ui.popup_open(id);
    const Interaction it = ui.interact(id, rect, true);
    const float hover = ui.animate(id + "|hover", it.hover ? 1.0F : 0.0F, 18.0F);
    const float open_k = ui.animate(id + "|open", open ? 1.0F : 0.0F, 24.0F);
    if (it.clicked) {
        if (open) ui.close_popup();
        else ui.open_popup(id);
    }
    const float radius = metrics::control_radius;
    canvas.fill_rounded(rect, radius, mix(palette::inset, palette::control, 0.45F + 0.5F * hover));
    canvas.stroke_rounded(rect, radius,
                          mix(mix(palette::input_edge, with_alpha(palette::violet, 120), hover * 0.5F),
                              with_alpha(palette::violet, 190), open_k),
                          1.0F);
    const std::string value = (index >= 0 && index < static_cast<int>(items.size()))
                                  ? items[static_cast<std::size_t>(index)]
                                  : std::string("Select");
    canvas.text(Rect{rect.x + 12.0F, rect.y, rect.w - 42.0F, rect.h}, value, FontRole::text, type::body,
                type::medium, palette::text);
    const float angle = open_k * 3.14159265F;
    const float cx = rect.right() - 17.0F;
    const float cy = rect.cy();
    const float ca = std::cos(angle);
    const float sa = std::sin(angle);
    const auto rotate = [&](float dx, float dy) {
        return Point{cx + dx * ca - dy * sa, cy + dx * sa + dy * ca};
    };
    const std::vector<Point> chevron{rotate(-4.4F, -1.9F), rotate(0.0F, 2.6F), rotate(4.4F, -1.9F)};
    canvas.polyline(chevron, mix(palette::muted, palette::text, hover), 1.6F);
    focus_ring(canvas, rect, radius, ui.animate(id + "|focus", ui.focused(id) ? 1.0F : 0.0F, 22.0F));
    if (it.clicked) ui.set_focus(id);

    if (open) {
        PopupRequest& request = pending_popup();
        request.valid = true;
        request.id = id;
        request.rect = rect;
        request.items = items;
        request.current = index;
        request.on_commit = std::move(on_commit);
        ui.push_modal(popup_bounds(canvas, rect, items));
    }
    return it.clicked;
}

Interaction button_surface(Ui& ui, const std::string& id, const Rect& rect, ButtonKind kind, bool enabled) {
    Canvas& canvas = ui.canvas();
    Interaction it = ui.interact(id, rect, enabled);
    const float hover = ui.animate(id + "|hover", it.hover ? 1.0F : 0.0F, 20.0F);
    const float focus = ui.animate(id + "|focus", ui.focused(id) ? 1.0F : 0.0F, 24.0F);
    const float press = it.press;
    const float radius = metrics::control_radius;
    if (it.clicked) ui.set_focus(id);

    if (!enabled) {
        if (kind == ButtonKind::primary) {
            canvas.fill_rounded(rect, radius, with_alpha(palette::violet, 34));
        } else if (kind != ButtonKind::ghost) {
            canvas.fill_rounded(rect, radius, palette::inset);
        }
        canvas.stroke_rounded(rect, radius, palette::hairline);
        return it;
    }

    switch (kind) {
    case ButtonKind::primary: {
        Color top = mix(color_from_hex(0x9381FF), color_from_hex(0xAC9EFF), hover);
        Color bottom = mix(color_from_hex(0x6B55E4), color_from_hex(0x7D6BF4), hover);
        top = mix(top, color_from_hex(0x5B49C9), press * 0.8F);
        bottom = mix(bottom, color_from_hex(0x4F3FBC), press * 0.8F);
        canvas.shadow(rect, radius, 8.0F + 5.0F * hover, 3.0F,
                      with_alpha(palette::violet, static_cast<unsigned>((64.0F + 44.0F * hover) * (1.0F - 0.4F * press))));
        canvas.fill_rounded_gradient(rect, radius, top, bottom, true);
        canvas.stroke_rounded(Rect{rect.x + 0.5F, rect.y + 0.5F, rect.w - 1.0F, rect.h - 1.0F}, radius,
                              with_alpha(color_from_hex(0xFFFFFF), 46), 1.0F);
        break;
    }
    case ButtonKind::secondary: {
        Color base = mix(palette::control, palette::control_hover, hover);
        base = mix(base, palette::control_press, press);
        canvas.fill_rounded(rect, radius, base);
        canvas.stroke_rounded(rect, radius,
                              mix(palette::hairline_strong, with_alpha(palette::violet, 110), hover * 0.7F));
        break;
    }
    case ButtonKind::ghost: {
        const float tint = hover * (1.0F - 0.35F * press);
        if (tint > 0.01F) {
            canvas.fill_rounded(rect, radius, with_alpha(color_from_hex(0xFFFFFF), static_cast<unsigned>(15.0F * tint)));
        }
        if (hover > 0.3F) {
            canvas.stroke_rounded(rect, radius, with_alpha(palette::hairline_strong, static_cast<unsigned>(160.0F * hover)));
        }
        break;
    }
    case ButtonKind::danger: {
        canvas.fill_rounded(rect, radius,
                            mix(with_alpha(palette::rose, 26), with_alpha(palette::rose, 52), hover));
        canvas.stroke_rounded(rect, radius,
                              with_alpha(palette::rose, static_cast<unsigned>(74.0F + 80.0F * hover)));
        break;
    }
    }
    focus_ring(canvas, rect, radius, focus);
    return it;
}

Color button_text_color(ButtonKind kind, bool enabled, float hover) {
    if (!enabled) return palette::dim;
    switch (kind) {
    case ButtonKind::primary: return color_from_hex(0xFFFFFF);
    case ButtonKind::danger: return mix(palette::rose, palette::text, 0.35F + 0.2F * hover);
    case ButtonKind::secondary:
    case ButtonKind::ghost: return mix(palette::text_soft, palette::text, 0.35F + 0.65F * hover);
    }
    return palette::text;
}

float hover_value(const Ui& ui, const std::string& id) { return ui.value_of(id + "|hover"); }

}  // namespace

PopupRequest& pending_popup() { return g_popup; }

bool button(Ui& ui, const std::string& id, const Rect& rect, const std::string& label, ButtonKind kind,
            bool enabled) {
    const Interaction it = button_surface(ui, id, rect, kind, enabled);
    const bool clicked = it.clicked || keyboard_activate(ui, id, enabled);
    const float hover = hover_value(ui, id);
    const float press = it.press;
    ui.canvas().text(rect.moved(0.0F, press * 0.7F), label, FontRole::text, type::label,
                     kind == ButtonKind::primary ? type::semibold : type::medium,
                     button_text_color(kind, enabled, hover), Align::center);
    return clicked;
}

bool action_button(Ui& ui, const std::string& id, const Rect& rect, Icon icon, const std::string& label,
                   ButtonKind kind, bool enabled) {
    const Interaction it = button_surface(ui, id, rect, kind, enabled);
    const bool clicked = it.clicked || keyboard_activate(ui, id, enabled);
    Canvas& canvas = ui.canvas();
    const float hover = hover_value(ui, id);
    const Color ink = button_text_color(kind, enabled, hover);
    const Size text = canvas.measure(label, FontRole::text, type::label, type::medium);
    const float icon_size = 15.0F;
    const float gap = 8.0F;
    const float total = std::min(rect.w - 16.0F, icon_size + gap + text.w);
    const float start = rect.x + (rect.w - total) * 0.5F;
    const float dy = it.press * 0.7F;
    canvas.icon(icon, Rect{start, rect.cy() - icon_size * 0.5F + dy, icon_size, icon_size}, ink, 1.7F);
    canvas.text(Rect{start + icon_size + gap, rect.y + dy, total - icon_size - gap + 6.0F, rect.h}, label,
                FontRole::text, type::label, type::medium, ink);
    return clicked;
}

bool icon_button(Ui& ui, const std::string& id, const Rect& rect, Icon icon, const std::string& tooltip,
                 bool enabled, bool selected) {
    Canvas& canvas = ui.canvas();
    const Interaction it = ui.interact(id, rect, enabled);
    const float hover = ui.animate(id + "|hover", it.hover ? 1.0F : 0.0F, 20.0F);
    const float sel = ui.animate(id + "|sel", selected ? 1.0F : 0.0F, 20.0F);
    const float focus = ui.animate(id + "|focus", ui.focused(id) ? 1.0F : 0.0F, 22.0F);
    const bool clicked = it.clicked || keyboard_activate(ui, id, enabled);
    if (it.clicked) ui.set_focus(id);
    const float radius = std::min(rect.w, rect.h) * 0.28F;
    if (hover > 0.01F) {
        canvas.fill_rounded(rect, radius, with_alpha(color_from_hex(0xFFFFFF), static_cast<unsigned>(16.0F * hover)));
    }
    if (sel > 0.01F) {
        canvas.fill_rounded(rect, radius, with_alpha(palette::violet, static_cast<unsigned>(46.0F * sel)));
    }
    if (it.down) canvas.fill_rounded(rect, radius, with_alpha(color_from_hex(0x000000), 40));
    Color tint = mix(palette::muted, palette::text, hover);
    tint = mix(tint, color_from_hex(0xCBBFFF), sel);
    if (!enabled) tint = palette::dim;
    const float side = std::min(rect.w, rect.h) * 0.52F;
    canvas.icon(icon, Rect{rect.cx() - side * 0.5F, rect.cy() - side * 0.5F, side, side}, tint, 1.7F);
    focus_ring(canvas, rect, radius, focus);
    if (it.hover && !tooltip.empty()) ui.capture_tooltip(rect, tooltip);
    return clicked;
}

bool nav_item(Ui& ui, const std::string& id, const Rect& rect, Icon icon, const std::string& label,
              bool selected, const std::string& trailing) {
    Canvas& canvas = ui.canvas();
    const Interaction it = ui.interact(id, rect, true);
    const float hover = ui.animate(id + "|hover", it.hover ? 1.0F : 0.0F, 20.0F);
    const float sel = ui.animate(id + "|sel", selected ? 1.0F : 0.0F, 22.0F);
    const float focus = ui.animate(id + "|focus", ui.focused(id) ? 1.0F : 0.0F, 22.0F);
    if (it.clicked) ui.set_focus(id);
    const float radius = 9.0F;

    if (hover > 0.01F) {
        canvas.fill_rounded(rect, radius, with_alpha(color_from_hex(0xFFFFFF), static_cast<unsigned>(9.0F * hover * (1.0F - sel))));
    }
    if (sel > 0.01F) {
        canvas.fill_rounded_gradient(rect, radius, with_alpha(palette::violet, static_cast<unsigned>(78.0F * sel)),
                                     with_alpha(palette::periwinkle, static_cast<unsigned>(24.0F * sel)), false);
        canvas.stroke_rounded(rect, radius, with_alpha(palette::violet, static_cast<unsigned>(120.0F * sel)));
    }
    if (it.down) canvas.fill_rounded(rect, radius, with_alpha(color_from_hex(0x000000), 34));

    // Selection marker grows from its centre instead of snapping in.
    const float marker_h = 16.0F * sel;
    if (marker_h > 0.5F) {
        canvas.fill_rounded(Rect{rect.x - 1.0F, rect.cy() - marker_h * 0.5F, 3.0F, marker_h}, 1.5F, palette::violet);
        canvas.glow(rect.x + 1.0F, rect.cy(), 12.0F, with_alpha(palette::violet, static_cast<unsigned>(70.0F * sel)));
    }

    const Color icon_color = mix(mix(palette::muted, palette::text, hover), color_from_hex(0xCDBFFF), sel);
    canvas.icon(icon, Rect{rect.x + 13.0F, rect.cy() - 9.0F, 18.0F, 18.0F}, icon_color, 1.6F);
    const Color label_color = mix(mix(palette::text_soft, palette::text, hover * 0.6F), color_from_hex(0xF6F4FF), sel);
    const float trailing_w = trailing.empty() ? 0.0F : 34.0F;
    canvas.text(Rect{rect.x + 41.0F, rect.y, rect.w - 50.0F - trailing_w, rect.h}, label, FontRole::text,
                type::label, selected ? type::semibold : type::medium, label_color);
    if (!trailing.empty()) {
        canvas.text(Rect{rect.x + rect.w - 12.0F - trailing_w, rect.y, trailing_w, rect.h}, trailing,
                    FontRole::text, type::meta, type::medium, mix(palette::dim, palette::muted, sel));
    }
    focus_ring(canvas, rect, radius, focus);
    return it.clicked || keyboard_activate(ui, id, true);
}

bool rail_item(Ui& ui, const std::string& id, const Rect& rect, Icon icon, const std::string& tooltip,
               bool selected) {
    Canvas& canvas = ui.canvas();
    const Interaction it = ui.interact(id, rect, true);
    const float hover = ui.animate(id + "|hover", it.hover ? 1.0F : 0.0F, 20.0F);
    const float sel = ui.animate(id + "|sel", selected ? 1.0F : 0.0F, 22.0F);
    const float focus = ui.animate(id + "|focus", ui.focused(id) ? 1.0F : 0.0F, 22.0F);
    if (it.clicked) ui.set_focus(id);
    const Rect tile{rect.x + 7.0F, rect.cy() - 20.0F, 44.0F, 40.0F};
    if (hover > 0.01F) {
        canvas.fill_rounded(tile, 11.0F, with_alpha(color_from_hex(0xFFFFFF), static_cast<unsigned>(12.0F * hover)));
    }
    if (sel > 0.01F) {
        canvas.fill_rounded_gradient(tile, 11.0F, with_alpha(palette::violet, static_cast<unsigned>(74.0F * sel)),
                                     with_alpha(palette::periwinkle, static_cast<unsigned>(26.0F * sel)), true);
        canvas.stroke_rounded(tile, 11.0F, with_alpha(palette::violet, static_cast<unsigned>(120.0F * sel)));
        canvas.glow(rect.x + 2.0F, rect.cy(), 20.0F, with_alpha(palette::violet, static_cast<unsigned>(60.0F * sel)));
        const float marker_h = 18.0F * sel;
        canvas.fill_rounded(Rect{rect.x, rect.cy() - marker_h * 0.5F, 2.5F, marker_h}, 1.25F, palette::violet);
    }
    const Color tint = mix(mix(palette::muted, palette::text, hover), color_from_hex(0xD9D0FF), sel);
    canvas.icon(icon, Rect{tile.cx() - 10.0F, tile.cy() - 10.0F, 20.0F, 20.0F}, tint, 1.6F);
    focus_ring(canvas, tile, 11.0F, focus);
    if (it.hover && !tooltip.empty()) ui.capture_tooltip(rect, tooltip);
    return it.clicked || keyboard_activate(ui, id, true);
}

bool toggle_row(Ui& ui, const std::string& id, const Rect& row, const std::string& label,
                const std::string& helper, bool& value, bool enabled) {
    Canvas& canvas = ui.canvas();
    const Interaction it = ui.interact(id, row, enabled);
    const float hover = ui.animate(id + "|hover", it.hover ? 1.0F : 0.0F, 18.0F);
    const float on = ui.animate(id + "|on", value ? 1.0F : 0.0F, 26.0F);
    const float focus = ui.animate(id + "|focus", ui.focused(id) ? 1.0F : 0.0F, 22.0F);
    bool changed = false;
    if (it.clicked) {
        value = !value;
        changed = true;
        ui.set_focus(id);
    } else if (keyboard_activate(ui, id, enabled)) {
        value = !value;
        changed = true;
    }
    const Rect pill{row.x - 10.0F, row.y, row.w + 20.0F, row.h};
    if (hover > 0.01F) {
        canvas.fill_rounded(pill, 8.0F, with_alpha(color_from_hex(0xFFFFFF), static_cast<unsigned>(7.0F * hover)));
    }
    focus_ring(canvas, pill, 8.0F, focus);
    const float text_w = row.w - 52.0F;
    const Color label_color = enabled ? mix(palette::text_soft, palette::text, 0.35F + 0.65F * hover) : palette::dim;
    if (helper.empty()) {
        canvas.text(Rect{row.x, row.y, text_w, row.h}, label, FontRole::text, type::label, type::medium, label_color);
    } else {
        canvas.text(Rect{row.x, row.y + 7.0F, text_w, 18.0F}, label, FontRole::text, type::label, type::medium, label_color);
        canvas.text(Rect{row.x, row.y + 25.0F, text_w, 16.0F}, helper, FontRole::text, type::helper, type::regular,
                    enabled ? palette::dim : with_alpha(palette::dim, 150));
    }
    paint_switch(canvas, Rect{row.right() - 44.0F, row.y, 44.0F, row.h}, on, enabled ? hover : 0.0F);
    return changed;
}

bool check_row(Ui& ui, const std::string& id, const Rect& row, const std::string& label, bool& value,
               bool enabled) {
    Canvas& canvas = ui.canvas();
    const Interaction it = ui.interact(id, row, enabled);
    const float hover = ui.animate(id + "|hover", it.hover ? 1.0F : 0.0F, 18.0F);
    const float on = ui.animate(id + "|on", value ? 1.0F : 0.0F, 28.0F);
    const float focus = ui.animate(id + "|focus", ui.focused(id) ? 1.0F : 0.0F, 22.0F);
    bool changed = false;
    if (it.clicked) {
        value = !value;
        changed = true;
        ui.set_focus(id);
    } else if (keyboard_activate(ui, id, enabled)) {
        value = !value;
        changed = true;
    }
    const Rect pill{row.x - 10.0F, row.y, row.w + 20.0F, row.h};
    if (hover > 0.01F) {
        canvas.fill_rounded(pill, 8.0F, with_alpha(color_from_hex(0xFFFFFF), static_cast<unsigned>(7.0F * hover)));
    }
    focus_ring(canvas, pill, 8.0F, focus);
    const Rect box{row.x + 1.0F, row.cy() - 9.0F, 18.0F, 18.0F};
    canvas.fill_rounded(box, 5.0F, mix(palette::inset, palette::control, 0.7F));
    if (on > 0.01F) {
        canvas.fill_rounded_gradient(box, 5.0F, with_alpha(color_from_hex(0x9887FF), static_cast<unsigned>(255.0F * on)),
                                     with_alpha(color_from_hex(0x6F86FF), static_cast<unsigned>(255.0F * on)), true);
    }
    canvas.stroke_rounded(box, 5.0F, mix(palette::input_edge, with_alpha(color_from_hex(0xFFFFFF), 90), on));
    canvas.stroke_rounded(box, 5.0F, with_alpha(palette::violet, static_cast<unsigned>(120.0F * hover * (1.0F - on))), 1.0F);
    if (on > 0.05F) {
        canvas.push_clip(box);
        canvas.icon(Icon::check, Rect{box.x, box.y, 18.0F, 18.0F}, with_alpha(color_from_hex(0xFFFFFF), static_cast<unsigned>(255.0F * on)), 2.4F);
        canvas.pop_clip();
    }
    const float label_x = row.x + 30.0F;
    canvas.text(Rect{label_x, row.y, row.w - 34.0F, row.h}, label, FontRole::text, type::label, type::regular,
                enabled ? mix(palette::text_soft, palette::text, 0.3F + 0.7F * hover) : palette::dim);
    return changed;
}

bool slider_row(Ui& ui, const std::string& id, const Rect& row, const std::string& label,
                const std::string& value_text, float& fraction, float step) {
    Canvas& canvas = ui.canvas();
    const Input& in = ui.input();
    fraction = clamp01(fraction);
    const Rect label_rect{row.x, row.y + 5.0F, row.w - 96.0F, 20.0F};
    const Rect value_rect{row.x + row.w - 104.0F, row.y + 5.0F, 104.0F, 20.0F};
    const Rect track_hit{row.x, row.y + 27.0F, row.w, 20.0F};
    const float knob_r = 7.0F;
    const Rect track{row.x + 2.0F, track_hit.cy() - 2.5F, row.w - 4.0F, 5.0F};

    const bool hover = ui.hovered(track_hit, true, CursorShape::hand);
    if (hover && in.pressed) {
        ui.state().active = id;
        ui.set_focus(id);
    }
    const bool dragging = ui.state().active == id && in.down;
    bool changed = false;
    const auto apply = [&](float pointer_x) {
        const float left = track.x + knob_r;
        const float right = track.right() - knob_r;
        float t = clamp01((pointer_x - left) / std::max(1.0F, right - left));
        if (step > 0.0F) t = clamp01(std::round(t / step) * step);
        if (std::fabs(t - fraction) > 0.0001F) {
            fraction = t;
            changed = true;
        }
    };
    if (dragging) apply(in.x);
    if (ui.focused(id)) {
        float delta = 0.0F;
        if (in.key(VK_LEFT) || in.key(VK_DOWN)) delta -= step;
        if (in.key(VK_RIGHT) || in.key(VK_UP)) delta += step;
        if (in.key(VK_PRIOR)) delta -= step * 10.0F;
        if (in.key(VK_NEXT)) delta += step * 10.0F;
        if (delta != 0.0F && step > 0.0F) {
            fraction = clamp01(std::round((fraction + delta) / step) * step);
            changed = true;
        }
        if (in.key(VK_HOME)) {
            fraction = 0.0F;
            changed = true;
        }
        if (in.key(VK_END)) {
            fraction = 1.0F;
            changed = true;
        }
    }
    if (in.released && ui.state().active == id) ui.state().active.clear();

    const float activity = ui.animate(id + "|active", (dragging || hover) ? 1.0F : 0.0F, 22.0F);
    const float focus = ui.animate(id + "|focus", ui.focused(id) ? 1.0F : 0.0F, 22.0F);
    const float used = ui.animate(id + "|used", fraction > 0.001F ? 1.0F : 0.0F, 18.0F);
    focus_ring(canvas, Rect{row.x - 10.0F, row.y + 1.0F, row.w + 20.0F, row.h - 2.0F}, 9.0F, focus);
    canvas.text(label_rect, label, FontRole::text, type::label, type::medium,
                mix(palette::text_soft, palette::text, 0.35F + 0.5F * activity));
    canvas.text(value_rect, value_text, FontRole::text, type::body, type::semibold,
                mix(mix(palette::text_soft, color_from_hex(0xD9CFFF), 0.5F), color_from_hex(0xE6DEFF), activity),
                Align::right);

    canvas.fill_rounded(track, 2.5F, palette::control);
    const float knob_x = track.x + knob_r + fraction * (track.w - knob_r * 2.0F);
    const float fill_w = std::max(0.0F, knob_x - track.x);
    if (fill_w > 0.5F) {
        canvas.fill_rounded_gradient(Rect{track.x, track.y, fill_w, track.h}, 2.5F,
                                     mix(palette::control_hover, color_from_hex(0x9381FF), used),
                                     mix(palette::control_hover, color_from_hex(0x6F86FF), used), false);
    }
    if (activity > 0.01F) {
        canvas.glow(knob_x, track.cy(), 16.0F + 6.0F * activity, with_alpha(palette::violet, static_cast<unsigned>(90.0F * activity)));
    }
    const float radius = 7.0F + 1.2F * activity;
    canvas.fill_circle(knob_x, track.cy(), radius, mix(palette::violet_deep, palette::violet, 0.45F + 0.55F * activity));
    canvas.fill_circle(knob_x, track.cy(), radius - 2.8F, color_from_hex(0xFFFFFF));
    return changed;
}

bool dropdown_row(Ui& ui, const std::string& id, const Rect& row, const std::string& label,
                  const std::vector<std::string>& items, int index, std::function<void(int)> on_commit) {
    Canvas& canvas = ui.canvas();
    const float control_w = std::clamp(row.w * 0.42F, 148.0F, 236.0F);
    const Rect control{row.right() - control_w, row.cy() - 17.0F, control_w, 34.0F};
    canvas.text(Rect{row.x, row.y, row.w - control_w - 18.0F, row.h}, label, FontRole::text, type::label,
                type::medium, palette::text_soft);
    return combo(ui, id, control, items, index, std::move(on_commit));
}

bool text_field(Ui& ui, const std::string& id, const Rect& rect, std::string& buffer,
                const std::string& placeholder, bool with_icon) {
    Canvas& canvas = ui.canvas();
    const Input& in = ui.input();
    const Interaction it = ui.interact(id, rect, true, CursorShape::text);
    if (it.hover && in.pressed) ui.set_focus(id);
    const float hover = ui.animate(id + "|hover", it.hover ? 1.0F : 0.0F, 18.0F);
    bool focused = ui.focused(id);
    bool changed = false;
    constexpr std::size_t limit = 64;

    if (focused) {
        ui.state().editing = true;
        for (const char ch : in.typed) {
            if (ch >= 32 && ch < 127 && buffer.size() < limit) {
                buffer.push_back(ch);
                changed = true;
            }
        }
        if (in.key(VK_BACK) && !buffer.empty()) {
            buffer.pop_back();
            changed = true;
        }
        if (in.key(VK_ESCAPE)) {
            ui.clear_focus();
            focused = false;
        }
    }
    const float focus_k = ui.animate(id + "|focus", focused ? 1.0F : 0.0F, 22.0F);
    const float radius = metrics::control_radius;
    canvas.fill_rounded(rect, radius, mix(palette::inset, palette::control, 0.3F + 0.35F * hover));
    canvas.stroke_rounded(rect, radius, mix(mix(palette::input_edge, with_alpha(palette::violet, 110), hover * 0.4F),
                                            with_alpha(palette::violet, 200), focus_k), 1.0F);
    if (focus_k > 0.02F) {
        canvas.stroke_rounded(Rect{rect.x - 2.0F, rect.y - 2.0F, rect.w + 4.0F, rect.h + 4.0F}, radius + 2.0F,
                              with_alpha(palette::violet, static_cast<unsigned>(70.0F * focus_k)), 2.0F);
    }
    const float text_x = rect.x + (with_icon ? 36.0F : 12.0F);
    if (with_icon) {
        canvas.icon(Icon::search, Rect{rect.x + 11.0F, rect.cy() - 7.5F, 15.0F, 15.0F},
                    mix(palette::dim, palette::muted, 0.4F + 0.6F * focus_k), 1.7F);
    }
    const Rect text_area{text_x, rect.y, rect.w - (text_x - rect.x) - 10.0F, rect.h};
    canvas.push_clip(text_area);
    if (buffer.empty()) {
        canvas.text(text_area, placeholder, FontRole::text, type::body, type::regular,
                    with_alpha(palette::dim, focused ? 150U : 210U));
    } else {
        canvas.text(text_area, buffer, FontRole::text, type::body, type::regular, palette::text);
    }
    if (focused) {
        const float caret_x = text_x + canvas.measure(buffer, FontRole::text, type::body, type::regular).w + 1.0F;
        const bool blink = std::fmod(ui.state().caret_seconds, 1.0F) < 0.55F;
        if (blink) {
            canvas.fill_rounded(Rect{caret_x, rect.cy() - 8.0F, 1.6F, 16.0F}, 0.8F, color_from_hex(0xD6CCFF));
        }
        ui.state().animating = true;
    }
    canvas.pop_clip();
    return changed;
}

void label_text(Ui& ui, const Rect& rect, const std::string& value, float size, int weight, Color color,
                Align align) {
    ui.canvas().text(rect, value, FontRole::text, size, weight, color, align);
}

void card(Ui& ui, const Rect& rect, bool raised) {
    Canvas& canvas = ui.canvas();
    canvas.shadow(rect, metrics::card_radius, raised ? 10.0F : 6.0F, 4.0F,
                  with_alpha(palette::ink, raised ? 170 : 110));
    canvas.fill_rounded(rect, metrics::card_radius, raised ? palette::card_raised : palette::card);
    canvas.stroke_rounded(rect, metrics::card_radius, palette::hairline);
    // A hairline of light along the top edge reads as a bevel without a border.
    canvas.hairline_h(rect.x + metrics::card_radius, rect.right() - metrics::card_radius, rect.y + 0.5F,
                      with_alpha(color_from_hex(0xFFFFFF), 14));
}

void hairline(Ui& ui, float x1, float x2, float y) {
    ui.canvas().hairline_h(x1, x2, y, palette::hairline);
}

void section_header(Ui& ui, const Rect& rect, const std::string& title, const std::string& detail) {
    Canvas& canvas = ui.canvas();
    canvas.text(Rect{rect.x, rect.y, rect.w - 180.0F, rect.h}, title, FontRole::text, type::card_title,
                type::semibold, color_from_hex(0xE4E8F4));
    if (!detail.empty()) {
        canvas.text(Rect{rect.x + 140.0F, rect.y, rect.w - 140.0F, rect.h}, detail, FontRole::text, type::helper,
                    type::regular, palette::muted, Align::right);
    }
}

void keycap(Ui& ui, const Rect& rect, const std::string& text) {
    Canvas& canvas = ui.canvas();
    canvas.fill_rounded(rect, metrics::chip_radius, color_from_hex(0x1C1F2A));
    canvas.hairline_h(rect.x + 4.0F, rect.right() - 4.0F, rect.bottom() - 1.5F, with_alpha(color_from_hex(0x000000), 120));
    canvas.stroke_rounded(rect, metrics::chip_radius, palette::hairline_strong);
    canvas.text(rect, text, FontRole::mono, type::meta, type::medium, color_from_hex(0xD3D7E4), Align::center);
}

void status_pill(Ui& ui, const Rect& rect, const std::string& label, Color tone, float pulse) {
    Canvas& canvas = ui.canvas();
    canvas.fill_rounded(rect, rect.h * 0.5F, with_alpha(tone, 26));
    canvas.stroke_rounded(rect, rect.h * 0.5F, with_alpha(tone, 74));
    const float dot_x = rect.x + 14.0F;
    const float dot_y = rect.cy();
    if (pulse > 0.0F) {
        const float phase = std::fmod(pulse, 1.0F);
        canvas.stroke_circle(dot_x, dot_y, 3.0F + phase * 5.0F, with_alpha(tone, static_cast<unsigned>(150.0F * (1.0F - phase))), 1.2F);
        canvas.glow(dot_x, dot_y, 11.0F, with_alpha(tone, 80));
    }
    canvas.fill_circle(dot_x, dot_y, 3.2F, tone);
    canvas.text(Rect{rect.x + 24.0F, rect.y, rect.w - 32.0F, rect.h}, label, FontRole::text, type::helper,
                type::semibold, mix(tone, color_from_hex(0xFFFFFF), 0.42F));
}

void badge(Ui& ui, const Rect& rect, const std::string& text, Color tone) {
    Canvas& canvas = ui.canvas();
    canvas.fill_rounded(rect, 5.0F, with_alpha(tone, 30));
    canvas.text(rect, text, FontRole::text, type::meta, type::semibold, mix(tone, color_from_hex(0xFFFFFF), 0.35F),
                Align::center);
}

void render_popup(Ui& ui) {
    PopupRequest& request = g_popup;
    if (!request.valid) return;
    Canvas& canvas = ui.canvas();
    const Input& in = ui.input();
    const Rect panel = popup_bounds(canvas, request.rect, request.items);
    const float reveal = ui.animate("#popup|" + request.id, 1.0F, 30.0F);
    const Rect box = panel.moved(0.0F, (1.0F - reveal) * -4.0F);
    const auto alpha_of = [reveal](unsigned base) {
        return static_cast<unsigned>(static_cast<float>(base) * (0.35F + 0.65F * reveal));
    };

    canvas.shadow(box, 10.0F, 14.0F, 8.0F, with_alpha(palette::ink, 200));
    canvas.fill_rounded(box, 10.0F, with_alpha(palette::card_raised, alpha_of(255)));
    canvas.stroke_rounded(box, 10.0F, with_alpha(palette::hairline_strong, alpha_of(255)));

    const int count = static_cast<int>(request.items.size());
    int highlighted = -1;
    if (in.key(VK_DOWN)) {
        const int base = ui.state().popup_hover < 0 ? request.current : ui.state().popup_hover;
        ui.state().popup_hover = std::clamp(base + 1, 0, count - 1);
    }
    if (in.key(VK_UP)) {
        const int base = ui.state().popup_hover < 0 ? request.current : ui.state().popup_hover;
        ui.state().popup_hover = std::clamp(base - 1, 0, count - 1);
    }

    const auto commit = [&](int choice) {
        ui.state().active.clear();
        ui.close_popup();
        g_popup.valid = false;
        if (request.on_commit) request.on_commit(choice);
    };

    for (int index = 0; index < count; ++index) {
        const Rect row{box.x + kPopupPad, box.y + kPopupPad + static_cast<float>(index) * kPopupItem,
                       box.w - kPopupPad * 2.0F, kPopupItem};
        const bool over = row.contains(in.x, in.y);
        if (over) highlighted = index;
        if (over && in.pressed) ui.state().active = request.id + "|item";
        const bool hovered = over || ui.state().popup_hover == index;
        if (hovered) {
            canvas.fill_rounded(row, 6.0F, with_alpha(palette::violet, 46));
        }
        const bool selected = index == request.current;
        if (selected) {
            canvas.icon(Icon::check, Rect{row.right() - 22.0F, row.cy() - 6.0F, 12.0F, 12.0F},
                        color_from_hex(0xCFC2FF), 2.0F);
        }
        canvas.text(Rect{row.x + 10.0F, row.y, row.w - 38.0F, row.h}, request.items[static_cast<std::size_t>(index)],
                    FontRole::text, type::body, selected ? type::semibold : type::regular,
                    selected ? color_from_hex(0xEDE8FF) : (hovered ? palette::text : palette::text_soft));
        if (ui.state().active == request.id + "|item" && in.released && over) {
            commit(index);
            return;
        }
    }
    if (ui.state().popup_hover >= 0 && highlighted < 0) highlighted = ui.state().popup_hover;
    (void)highlighted;
    if (in.released && ui.state().active == request.id + "|item") ui.state().active.clear();

    if (in.key(VK_ESCAPE)) {
        ui.close_popup();
        g_popup.valid = false;
        return;
    }
    if (in.key(VK_RETURN) && ui.state().popup_hover >= 0) {
        commit(std::clamp(ui.state().popup_hover, 0, count - 1));
        return;
    }
    if (in.pressed && !box.contains(in.x, in.y) && !request.rect.contains(in.x, in.y)) {
        ui.close_popup();
        g_popup.valid = false;
    }
}

namespace {

Rect scroll_thumb(const Rect& viewport, const ScrollState& state, float content_height) {
    const float thumb_h = std::max(38.0F, viewport.h * viewport.h / std::max(1.0F, content_height));
    const float range = std::max(1.0F, viewport.h - thumb_h);
    const float ratio = state.max > 0.0F ? clamp01(state.view / state.max) : 0.0F;
    return Rect{viewport.right() - 7.0F, viewport.y + ratio * range, 5.0F, thumb_h};
}

}  // namespace

ScrollArea::ScrollArea(Ui& ui, const std::string& id, const Rect& viewport, ScrollState& state,
                       float content_height)
    : ui_(ui), state_(state), viewport_(viewport), id_(id) {
    Canvas& canvas = ui.canvas();
    const Input& in = ui.input();
    state_.max = std::max(0.0F, content_height - viewport.h);
    if (state_.max > 0.0F) {
        if (ui.hovered(viewport, true, CursorShape::arrow) && std::fabs(in.wheel) > 0.01F) {
            state_.offset = std::clamp(state_.offset - in.wheel * 74.0F, 0.0F, state_.max);
        }
        const Rect thumb = scroll_thumb(viewport, state_, content_height);
        const Rect gutter{viewport.right() - 10.0F, viewport.y, 10.0F, viewport.h};
        if (ui.hovered(gutter, true, CursorShape::arrow) && in.pressed) {
            ui.state().active = id_ + "|scroll";
            state_.grab = thumb.contains(in.x, in.y) ? in.y - thumb.y : thumb.h * 0.5F;
        }
        if (ui.state().active == id_ + "|scroll") {
            state_.dragging = in.down;
            if (in.down) {
                const float range = std::max(1.0F, viewport.h - thumb.h);
                const float ratio = clamp01((in.y - state_.grab - viewport.y) / range);
                state_.offset = ratio * state_.max;
            } else if (in.released) {
                ui.state().active.clear();
            }
        } else {
            state_.dragging = false;
        }
    }
    state_.offset = std::clamp(state_.offset, 0.0F, state_.max);
    state_.view = ui.animate(id_ + "|view", state_.offset, state_.dragging ? 40.0F : 22.0F);
    content_ = Rect{viewport.x, viewport.y - state_.view,
                    viewport.w - (state_.max > 0.0F ? 12.0F : 0.0F), content_height};
    canvas.push_clip(viewport);
}

ScrollArea::~ScrollArea() {
    Canvas& canvas = ui_.canvas();
    canvas.pop_clip();
    if (state_.max <= 0.0F) return;
    const Input& in = ui_.input();
    const float content_height = state_.max + viewport_.h;
    const Rect thumb = scroll_thumb(viewport_, state_, content_height);
    const float hover_k = ui_.animate(id_ + "|bar", (state_.dragging || thumb.contains(in.x, in.y)) ? 1.0F : 0.0F, 18.0F);
    if (state_.dragging || thumb.contains(in.x, in.y)) ui_.state().cursor = CursorShape::hand;
    canvas.fill_rounded(thumb, 2.5F, with_alpha(color_from_hex(0xFFFFFF), static_cast<unsigned>(24.0F + 70.0F * hover_k)));
}

}  // namespace jew
