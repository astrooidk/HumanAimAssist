#include "core.hpp"
#include "runtime.hpp"
#include "ui.hpp"

#include <windows.h>
#include <commdlg.h>
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;
using jew::Align;
using jew::ButtonKind;
using jew::Color;
using jew::FontRole;
using jew::Icon;
using jew::Rect;

constexpr UINT_PTR kFrameTimer = 1;
constexpr COLORREF kTransparentKey = RGB(0, 255, 0);
constexpr COLORREF kOverlayText = RGB(238, 240, 246);

// Page composition constants, all in logical units.
namespace lay {
constexpr float section_header = 42.0F;
constexpr float card_pad = 12.0F;
constexpr float card_gap = 14.0F;
constexpr float slider = 60.0F;
constexpr float toggle = 46.0F;
constexpr float toggle_helper = 56.0F;
constexpr float combo = 54.0F;
constexpr float check = 36.0F;
constexpr float col_gap = 30.0F;
constexpr float inset = 18.0F;
constexpr float page_header = 84.0F;
}  // namespace lay

float ease_out(float t) {
    const float clamped = std::clamp(t, 0.0F, 1.0F);
    const float inverse = 1.0F - clamped;
    return 1.0F - inverse * inverse * inverse;
}

std::wstring widen_utf8(const std::string& text) {
    if (text.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (count <= 1) return std::wstring(text.begin(), text.end());
    std::wstring result(static_cast<std::size_t>(count - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, result.data(), count);
    return result;
}

jew::Color parse_hex_color(const std::string& hex) {
    if (!aimtrainer::valid_hex_color(hex)) return jew::palette::violet;
    const auto value = static_cast<unsigned long>(std::strtoul(hex.c_str() + 1, nullptr, 16));
    return jew::color_from_hex(static_cast<unsigned>(value));
}

std::string hex_from_colorref(COLORREF color) {
    char buffer[16]{};
    std::snprintf(buffer, sizeof(buffer), "#%02x%02x%02x", static_cast<unsigned>(GetRValue(color)),
                  static_cast<unsigned>(GetGValue(color)), static_cast<unsigned>(GetBValue(color)));
    return buffer;
}

enum class Page { Assist, AssistSettings, AssistProfiles, Dashboard, Practice, PracticeSettings, PracticeProfiles, Diagnostics };

constexpr int kPageCount = 8;

struct NavEntry {
    Page page;
    Icon icon;
    const char* label;
    const char* group;
};

constexpr std::array<NavEntry, kPageCount> kNavEntries{{
    {Page::Assist, Icon::assist, "Assist", "assistance"},
    {Page::AssistSettings, Icon::sliders, "Assist settings", "assistance"},
    {Page::AssistProfiles, Icon::layers, "Assist profiles", "assistance"},
    {Page::Dashboard, Icon::dashboard, "Dashboard", "practice"},
    {Page::Practice, Icon::target, "Practice range", "practice"},
    {Page::PracticeSettings, Icon::sliders, "Practice settings", "practice"},
    {Page::PracticeProfiles, Icon::layers, "Practice profiles", "practice"},
    {Page::Diagnostics, Icon::pulse, "Diagnostics", "system"},
}};

struct RailEntry {
    Icon icon;
    const char* label;
    const char* group;
    Page first;
};

constexpr std::array<RailEntry, 3> kRailEntries{{
    {Icon::assist, "Assistance", "assistance", Page::Assist},
    {Icon::target, "Practice", "practice", Page::Practice},
    {Icon::pulse, "Diagnostics", "system", Page::Diagnostics},
}};

const char* page_group(Page page) {
    for (const auto& entry : kNavEntries) {
        if (entry.page == page) return entry.group;
    }
    return "assistance";
}

const char* page_title(Page page) {
    switch (page) {
    case Page::Assist: return "Assist";
    case Page::AssistSettings: return "Assist settings";
    case Page::AssistProfiles: return "Assist profiles";
    case Page::Dashboard: return "Dashboard";
    case Page::Practice: return "Practice range";
    case Page::PracticeSettings: return "Practice settings";
    case Page::PracticeProfiles: return "Practice profiles";
    case Page::Diagnostics: return "Diagnostics";
    }
    return "";
}

const char* page_description(Page page) {
    switch (page) {
    case Page::Assist: return "Live status for model-backed screen detection and hold-gated cursor assistance.";
    case Page::AssistSettings: return "Capture region, target selection, cursor response and overlay.";
    case Page::AssistProfiles: return "Named presets for capture, targeting and overlay settings.";
    case Page::Dashboard: return "Your session at a glance, with a direct way back into the range.";
    case Page::Practice: return "Warm up against moving targets with your normal mouse.";
    case Page::PracticeSettings: return "Targets, session length, render cap and crosshair appearance.";
    case Page::PracticeProfiles: return "Named presets for the local practice range.";
    case Page::Diagnostics: return "Check settings, profiles, scoring and CPU inference.";
    }
    return "";
}

const char* group_label(const char* group) {
    if (std::string_view(group) == "assistance") return "Assistance";
    if (std::string_view(group) == "practice") return "Practice";
    return "System";
}

struct Toast {
    std::string text;
    int tone{};
    double born{};
    double life{3.4};
};

struct ActivityEntry {
    std::string text;
    int tone{};
    double at{};
};

struct Confirm {
    std::string title;
    std::string message;
    std::string confirm_label;
    bool danger{};
    std::function<void()> on_confirm;
};

struct App {
    explicit App(std::filesystem::path base)
        : base_directory(std::move(base)),
          config_path(base_directory / L"config.ini"),
          assist_config_path(base_directory / L"assist.ini"),
          profile_directory(base_directory / L"profiles"),
          assist_profile_directory(base_directory / L"assist_profiles"),
          diagnostics_path(base_directory / L"diagnostics.log"),
          settings(aimtrainer::load_settings(config_path)),
          detection_settings(aimtrainer::normalize_settings(aimtrainer::load_detection_settings(assist_config_path))),
          session(settings) {}

    HWND window = nullptr;
    HWND overlay_window = nullptr;
    std::filesystem::path base_directory;
    std::filesystem::path config_path;
    std::filesystem::path assist_config_path;
    std::filesystem::path profile_directory;
    std::filesystem::path assist_profile_directory;
    std::filesystem::path diagnostics_path;
    aimtrainer::Settings settings;
    aimtrainer::DetectionSettings detection_settings;
    aimtrainer::DetectionRuntime runtime;
    aimtrainer::PracticeSession session;
    aimtrainer::RuntimeStatus status;

    jew::Canvas canvas;
    jew::UiState ui_state;
    jew::Input input;
    std::array<jew::ScrollState, kPageCount> scrolls{};
    std::map<std::string, std::string> fields;

    float scale = 1.0F;
    float dt = 1.0F / 60.0F;
    int client_width = 0;
    int client_height = 0;

    Page page = Page::Assist;
    double page_changed_at = 0.0;

    bool assist_dirty = false;
    bool practice_dirty = false;
    std::string status_line{"Detection is stopped"};
    int status_tone = 0;

    std::vector<std::string> assist_profiles;
    std::string assist_profile_selected;
    std::vector<std::string> practice_profiles;
    std::string practice_profile_selected;

    std::string diagnostics_report;

    std::string search_text;
    bool notifications_open = false;
    int unread = 0;
    int pending_colour = 0;
    bool tracking = false;
    std::vector<ActivityEntry> activity;
    std::vector<Toast> toasts;
    Confirm confirm;

    aimtrainer::Point practice_cursor{};
    bool practice_cursor_inside = false;
    jew::Rect practice_canvas{};

    Clock::time_point last_tick = Clock::now();
    Clock::time_point last_paint = Clock::now();
    Clock::time_point last_running_refresh = Clock::now();
    Clock::time_point last_overlay_refresh = Clock::now();
    Clock::time_point last_practice_paint = Clock::now();
    double started_at = 0.0;
};

// ---------------------------------------------------------------------------
// Small shared services: notifications, navigation, persistence helpers
// ---------------------------------------------------------------------------

void push_toast(App& app, const std::string& text, int tone = 0, double life = 3.4) {
    const double now = jew::ui_now_seconds();
    for (auto& toast : app.toasts) {
        if (toast.text == text) {
            toast.born = now;
            return;
        }
    }
    app.toasts.push_back(Toast{text, tone, now, life});
    if (app.toasts.size() > 4) app.toasts.erase(app.toasts.begin());
}

void push_activity(App& app, const std::string& text, int tone = 0) {
    app.activity.insert(app.activity.begin(), ActivityEntry{text, tone, jew::ui_now_seconds()});
    app.unread = std::min(99, app.unread + 1);
    if (app.activity.size() > 40) app.activity.resize(40);
}

void report(App& app, const std::string& text, int tone = 0) {
    app.status_line = text;
    app.status_tone = tone;
    push_activity(app, text, tone);
    push_toast(app, text, tone, tone == 3 ? 5.0 : 3.4);
}

void go_to(App& app, Page page) {
    if (app.page == page) return;
    app.page = page;
    app.page_changed_at = jew::ui_now_seconds();
    app.ui_state.popup.clear();
    app.ui_state.focus.clear();
    app.ui_state.active.clear();
    app.notifications_open = false;
    app.search_text.clear();
}

void apply_assist_settings(App& app) {
    app.detection_settings = aimtrainer::normalize_settings(app.detection_settings);
    app.runtime.update_settings(app.detection_settings);
    if (app.overlay_window != nullptr) InvalidateRect(app.overlay_window, nullptr, FALSE);
}

void mark_assist_dirty(App& app) {
    if (!app.assist_dirty) {
        app.assist_dirty = true;
        app.status_line = "Unsaved assist settings";
        app.status_tone = 2;
    }
}

void apply_practice_settings(App& app) {
    app.settings = aimtrainer::clamp_settings(app.settings);
    app.session.set_settings(app.settings);
}

void mark_practice_dirty(App& app) {
    if (!app.practice_dirty) {
        app.practice_dirty = true;
        app.status_line = "Unsaved practice settings";
        app.status_tone = 2;
    }
}

void refresh_assist_profiles(App& app) {
    app.assist_profiles = aimtrainer::list_detection_profiles(app.assist_profile_directory);
    const auto found = std::find(app.assist_profiles.begin(), app.assist_profiles.end(), app.assist_profile_selected);
    if (found == app.assist_profiles.end()) app.assist_profile_selected.clear();
}

void refresh_practice_profiles(App& app) {
    app.practice_profiles = aimtrainer::list_profiles(app.profile_directory);
    const auto found = std::find(app.practice_profiles.begin(), app.practice_profiles.end(), app.practice_profile_selected);
    if (found == app.practice_profiles.end()) app.practice_profile_selected.clear();
}

bool save_assist(App& app) {
    std::string error;
    if (!aimtrainer::save_detection_settings_atomic(app.assist_config_path, app.detection_settings, &error)) {
        report(app, "Assist settings were not saved: " + error, 3);
        return false;
    }
    app.assist_dirty = false;
    apply_assist_settings(app);
    report(app, "Assist settings saved and applied", 1);
    return true;
}

bool save_practice(App& app) {
    std::string error;
    apply_practice_settings(app);
    if (!aimtrainer::save_settings_atomic(app.config_path, app.settings, &error)) {
        report(app, "Practice settings were not saved: " + error, 3);
        return false;
    }
    app.practice_dirty = false;
    report(app, "Practice settings saved", 1);
    return true;
}

void ask_confirm(App& app, std::string title, std::string message, std::string confirm_label, bool danger,
                 std::function<void()> on_confirm) {
    app.confirm = Confirm{std::move(title), std::move(message), std::move(confirm_label), danger, std::move(on_confirm)};
    app.notifications_open = false;
    app.ui_state.popup.clear();
    app.ui_state.focus.clear();
    app.ui_state.active.clear();
}

std::string& field(App& app, const std::string& key) { return app.fields[key]; }

// ---------------------------------------------------------------------------
// Practice range canvas
// ---------------------------------------------------------------------------

Rect main_area(const App& app) {
    const float lw = static_cast<float>(app.client_width) / app.scale;
    const float lh = static_cast<float>(app.client_height) / app.scale;
    return Rect{jew::metrics::rail_width + jew::metrics::sidebar_width,
                jew::metrics::topbar_height + jew::metrics::content_padding,
                lw - jew::metrics::rail_width - jew::metrics::sidebar_width - jew::metrics::content_padding,
                lh - jew::metrics::topbar_height - jew::metrics::content_padding * 2.0F};
}

Rect practice_canvas_rect(const App& app) {
    const Rect main = main_area(app);
    const float top = main.y + lay::page_header + 68.0F + 14.0F;
    return Rect{main.x, top, main.w, std::max(160.0F, main.bottom() - top)};
}

void draw_practice_canvas(App& app, jew::Ui& ui, const Rect& area) {
    jew::Canvas& canvas = ui.canvas();
    app.practice_canvas = area;
    canvas.fill_rounded(area, 12.0F, jew::palette::canvas_base);
    canvas.push_clip(area);
    canvas.glow(area.cx(), area.cy(), std::max(area.w, area.h) * 0.55F, jew::with_alpha(jew::palette::violet, 22));

    constexpr float grid = 36.0F;
    for (float x = area.x + grid; x < area.right(); x += grid) {
        canvas.hairline_v(x, area.y, area.bottom(), jew::palette::canvas_grid);
    }
    for (float y = area.y + grid; y < area.bottom(); y += grid) {
        canvas.hairline_h(area.x, area.right(), y, jew::palette::canvas_grid);
    }

    const auto& stats = app.session.stats();
    const auto& targets = app.session.targets();
    const auto candidate = app.session.nearest_target(app.practice_cursor);
    const float ox = area.x;
    const float oy = area.y;

    if (!stats.active && targets.empty()) {
        const float cx = area.cx();
        const float cy = area.cy();
        canvas.icon(Icon::target, Rect{cx - 16.0F, cy - 62.0F, 32.0F, 32.0F},
                    jew::with_alpha(jew::palette::violet, 190), 1.4F);
        canvas.text(Rect{cx - 220.0F, cy - 20.0F, 440.0F, 24.0F}, "The range is quiet", FontRole::text, 16.0F,
                    jew::type::semibold, jew::palette::text_soft, Align::center);
        canvas.text(Rect{cx - 250.0F, cy + 6.0F, 500.0F, 20.0F}, "Start a session to warm up against moving targets.",
                    FontRole::text, jew::type::body, jew::type::regular, jew::palette::muted, Align::center);
        canvas.stroke_rounded(area, 12.0F, jew::palette::hairline);
        canvas.pop_clip();
        return;
    }

    for (std::size_t index = 0; index < targets.size(); ++index) {
        const auto& target = targets[index];
        const float tx = ox + static_cast<float>(target.position.x);
        const float ty = oy + static_cast<float>(target.position.y);
        const float radius = static_cast<float>(target.radius);
        const bool highlighted = candidate.has_value() && *candidate == index;
        if (app.settings.show_trails) {
            canvas.line(jew::Point{tx, ty},
                        jew::Point{tx - static_cast<float>(target.velocity.x) * 0.12F,
                                   ty - static_cast<float>(target.velocity.y) * 0.12F},
                        jew::palette::canvas_line, 2.0F);
        }
        if (highlighted) {
            canvas.glow(tx, ty, radius * 2.4F, jew::with_alpha(jew::palette::violet, 80));
        }
        canvas.fill_circle(tx, ty, radius, highlighted ? jew::with_alpha(jew::palette::violet, 70)
                                                       : jew::with_alpha(jew::palette::periwinkle, 30));
        canvas.stroke_circle(tx, ty, radius, highlighted ? jew::color_from_hex(0xBFB2FF) : jew::palette::violet, 2.0F);
        canvas.fill_circle(tx, ty, 3.2F, jew::palette::text);
        if (app.settings.show_labels) {
            canvas.text(Rect{tx - 56.0F, ty + radius + 6.0F, 112.0F, 16.0F},
                        "Target " + std::to_string(target.id), FontRole::text, jew::type::meta, jew::type::medium,
                        jew::palette::muted, Align::center);
        }
    }

    if (!app.practice_cursor_inside && !stats.active) {
        app.practice_cursor = {static_cast<double>(area.w) * 0.5, static_cast<double>(area.h) * 0.5};
    }
    const float px = ox + static_cast<float>(app.practice_cursor.x);
    const float py = oy + static_cast<float>(app.practice_cursor.y);
    if (app.settings.show_aim_radius && app.settings.aim_radius > 0) {
        canvas.stroke_circle(px, py, static_cast<float>(app.settings.aim_radius),
                             jew::with_alpha(jew::palette::violet, 70), 1.0F);
    }
    if (app.settings.show_crosshair) {
        const double seconds = jew::ui_now_seconds();
        const auto triangles = aimtrainer::star_geometry(app.practice_cursor, seconds, app.settings);
        const Color tint = parse_hex_color(app.settings.crosshair_color);
        for (const auto& triangle : triangles) {
            std::vector<jew::Point> points;
            for (const auto& vertex : triangle) {
                points.push_back(jew::Point{ox + static_cast<float>(vertex.x), oy + static_cast<float>(vertex.y)});
            }
            canvas.polyline(points, tint, static_cast<float>(app.settings.crosshair_width), true);
        }
    }
    canvas.pop_clip();
    canvas.stroke_rounded(area, 12.0F, jew::palette::hairline);
}

// ---------------------------------------------------------------------------
// Detection overlay (layered colour-keyed window, behaviour preserved)
// ---------------------------------------------------------------------------

void draw_overlay_line(HDC dc, COLORREF color, int width, int x1, int y1, int x2, int y2) {
    HPEN pen = CreatePen(PS_SOLID, width, color);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    MoveToEx(dc, x1, y1, nullptr);
    LineTo(dc, x2, y2);
    SelectObject(dc, old_pen);
    DeleteObject(pen);
}

COLORREF to_colorref(Color color) { return RGB(color.r, color.g, color.b); }

void draw_overlay(HWND hwnd, App* app) {
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(hwnd, &paint);
    RECT rect{};
    GetClientRect(hwnd, &rect);
    HBRUSH transparent = CreateSolidBrush(kTransparentKey);
    FillRect(dc, &rect, transparent);
    DeleteObject(transparent);
    SetBkMode(dc, TRANSPARENT);

    const auto status = app->runtime.status();
    const auto& settings = app->detection_settings;
    const int center_x = status.overlay_x + settings.region_width / 2;
    const int center_y = status.overlay_y + settings.region_height / 2;
    if (settings.show_capture_border) {
        HPEN border_pen = CreatePen(PS_DOT, 1, to_colorref(jew::palette::violet));
        HGDIOBJ old_pen = SelectObject(dc, border_pen);
        HGDIOBJ old_brush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
        Rectangle(dc, status.overlay_x, status.overlay_y,
                  status.overlay_x + settings.region_width, status.overlay_y + settings.region_height);
        SelectObject(dc, old_brush);
        SelectObject(dc, old_pen);
        DeleteObject(border_pen);
    }
    if (settings.show_aim_radius && settings.aim_radius > 0) {
        HPEN ring_pen = CreatePen(PS_DOT, 1, to_colorref(jew::palette::periwinkle));
        HGDIOBJ old_pen = SelectObject(dc, ring_pen);
        HGDIOBJ old_brush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
        Ellipse(dc, center_x - settings.aim_radius, center_y - settings.aim_radius,
                center_x + settings.aim_radius, center_y + settings.aim_radius);
        SelectObject(dc, old_brush);
        SelectObject(dc, old_pen);
        DeleteObject(ring_pen);
    }
    if (settings.show_crosshair) {
        const COLORREF color = to_colorref(parse_hex_color(settings.crosshair_color));
        draw_overlay_line(dc, color, settings.crosshair_width,
                          center_x - settings.crosshair_size, center_y,
                          center_x + settings.crosshair_size, center_y);
        draw_overlay_line(dc, color, settings.crosshair_width,
                          center_x, center_y - settings.crosshair_size,
                          center_x, center_y + settings.crosshair_size);
        Ellipse(dc, center_x - 2, center_y - 2, center_x + 3, center_y + 3);
    }
    if (settings.show_boxes || settings.show_labels || settings.show_confidence) {
        const COLORREF box_color = to_colorref(parse_hex_color(settings.crosshair_color));
        for (const auto& detection : status.detections) {
            const int left = status.overlay_x + static_cast<int>(std::lround(detection.left));
            const int top = status.overlay_y + static_cast<int>(std::lround(detection.top));
            const int right = status.overlay_x + static_cast<int>(std::lround(detection.right));
            const int bottom = status.overlay_y + static_cast<int>(std::lround(detection.bottom));
            if (settings.show_boxes) {
                HPEN box_pen = CreatePen(PS_SOLID, 2, box_color);
                HGDIOBJ old_pen = SelectObject(dc, box_pen);
                HGDIOBJ old_brush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
                Rectangle(dc, left, top, right, bottom);
                SelectObject(dc, old_brush);
                SelectObject(dc, old_pen);
                DeleteObject(box_pen);
            }
            if (settings.show_labels || settings.show_confidence) {
                const wchar_t* class_name = detection.class_id == 0 ? L"PERSON" :
                                            detection.class_id == 1 ? L"HEAD" : L"TARGET";
                wchar_t label[96]{};
                if (settings.show_labels && settings.show_confidence) {
                    swprintf_s(label, std::size(label), L"%s  %.0f%%", class_name, detection.confidence * 100.0F);
                } else if (settings.show_confidence) {
                    swprintf_s(label, std::size(label), L"%.0f%%", detection.confidence * 100.0F);
                } else {
                    swprintf_s(label, std::size(label), L"%s", class_name);
                }
                SetTextColor(dc, kOverlayText);
                RECT text_rect{left, std::max(0, top - 22), std::max(left + 80, right), top};
                DrawTextW(dc, label, -1, &text_rect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
        }
    }
    if (status.selected_target && status.selected_target->detection_index < status.detections.size()) {
        const auto& target = *status.selected_target;
        const int target_x = status.overlay_x + static_cast<int>(std::lround(target.aim_point.x));
        const int target_y = status.overlay_y + static_cast<int>(std::lround(target.aim_point.y));
        if (settings.show_target_line) {
            draw_overlay_line(dc, RGB(255, 190, 94), 2, center_x, center_y, target_x, target_y);
        }
        if (settings.show_prediction_line) {
            const int predicted_x = status.overlay_x + static_cast<int>(std::lround(target.predicted_point.x));
            const int predicted_y = status.overlay_y + static_cast<int>(std::lround(target.predicted_point.y));
            draw_overlay_line(dc, RGB(125, 238, 190), 2, target_x, target_y, predicted_x, predicted_y);
        }
    }
    EndPaint(hwnd, &paint);
}

void update_overlay(App* app, const aimtrainer::RuntimeStatus& status) {
    if (app->overlay_window == nullptr) return;
    const bool visible = status.running && app->detection_settings.show_overlay;
    if (!visible) {
        ShowWindow(app->overlay_window, SW_HIDE);
        return;
    }
    const int width = std::max(1, GetSystemMetrics(SM_CXSCREEN));
    const int height = std::max(1, GetSystemMetrics(SM_CYSCREEN));
    SetWindowPos(app->overlay_window, HWND_TOPMOST, 0, 0, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(app->overlay_window, nullptr, FALSE);
}

LRESULT CALLBACK OverlayProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        app = static_cast<App*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        if (app != nullptr) draw_overlay(hwnd, app);
        return 0;
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

// ---------------------------------------------------------------------------
// Operations invoked from the interface. All of them reuse the existing
// persistence, profile and runtime entry points.
// ---------------------------------------------------------------------------

void start_assist(App& app) {
    if (app.overlay_window == nullptr) {
        report(app, "The transparent overlay could not be created, so assistance was not started.", 3);
        return;
    }
    apply_assist_settings(app);
    const auto model_path = app.base_directory / L"models" /
                            std::filesystem::path(app.detection_settings.model_name);
    std::error_code file_error;
    if (!std::filesystem::is_regular_file(model_path, file_error) || file_error) {
        report(app, "The ONNX model is missing beside the application: " + model_path.string(), 3);
        return;
    }
    std::string error;
    if (!app.runtime.start(model_path, app.detection_settings, &error)) {
        report(app, "Assistance did not start: " + error, 3);
        return;
    }
    app.last_running_refresh = Clock::now() - std::chrono::seconds(1);
    report(app, "Assistance started. Hold the activation key for cursor movement.", 1);
}

void stop_assist(App& app) {
    app.runtime.stop();
    report(app, "Assistance stopped", 0);
}

void toggle_assist_pause(App& app) {
    const auto status = app.runtime.status();
    if (!status.running) return;
    app.runtime.set_paused(!status.paused);
    report(app, status.paused ? "Assistance paused" : "Assistance resumed", status.paused ? 2 : 1);
}

void start_practice(App& app) {
    apply_practice_settings(app);
    const Rect area = practice_canvas_rect(app);
    app.practice_cursor = {static_cast<double>(std::max(1.0F, area.w)) * 0.5,
                           static_cast<double>(std::max(1.0F, area.h)) * 0.5};
    app.session.start(std::max(1.0F, area.w), std::max(1.0F, area.h));
    app.last_practice_paint = Clock::now();
    app.last_tick = Clock::now();
    go_to(app, Page::Practice);
    report(app, "Practice session started", 0);
}

void stop_practice(App& app) {
    app.session.stop();
    report(app, "Practice stopped", 0);
}

bool choose_color(App& app, std::string& target_hex) {
    static COLORREF custom_colors[16]{};
    const Color current = parse_hex_color(target_hex);
    CHOOSECOLORW chooser{};
    chooser.lStructSize = sizeof(chooser);
    chooser.hwndOwner = app.window;
    chooser.rgbResult = RGB(current.r, current.g, current.b);
    chooser.lpCustColors = custom_colors;
    chooser.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (!ChooseColorW(&chooser)) return false;
    target_hex = hex_from_colorref(chooser.rgbResult);
    return true;
}

std::string run_app_diagnostics(App& app) {
    std::string text = aimtrainer::run_diagnostics(app.config_path, app.profile_directory);
    text += "\nModel-backed detection\n";
    const auto model_path = app.base_directory / L"models" /
                            std::filesystem::path(app.detection_settings.model_name);
    std::error_code file_error;
    if (!std::filesystem::is_regular_file(model_path, file_error) || file_error) {
        text += "FAIL  ONNX model is unavailable: " + model_path.string() + "\n";
        return text;
    }
    text += "PASS  ONNX model file found\n";
    std::string error;
    if (aimtrainer::run_model_inference_smoke_test(model_path, &error)) {
        text += "PASS  CPU ONNX inference completed\n";
    } else {
        text += "FAIL  CPU ONNX inference: " + error + "\n";
    }
    return text;
}

void copy_to_clipboard(App& app, const std::string& text) {
    if (!OpenClipboard(app.window)) return;
    EmptyClipboard();
    const std::wstring wide = widen_utf8(text);
    const SIZE_T bytes = (wide.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (memory != nullptr) {
        auto* destination = static_cast<wchar_t*>(GlobalLock(memory));
        if (destination != nullptr) {
            std::copy(wide.begin(), wide.end(), destination);
            destination[wide.size()] = L'\0';
            GlobalUnlock(memory);
            SetClipboardData(CF_UNICODETEXT, memory);
        } else {
            GlobalFree(memory);
        }
    }
    CloseClipboard();
}

// --- Assist profiles -------------------------------------------------------

void assist_profile_save_as(App& app) {
    const std::string name = field(app, "assist.profile.name");
    std::string error;
    apply_assist_settings(app);
    if (!aimtrainer::save_detection_profile(app.assist_profile_directory, name, app.detection_settings, &error)) {
        report(app, error, 3);
        return;
    }
    refresh_assist_profiles(app);
    app.assist_profile_selected = aimtrainer::sanitize_profile_name(name);
    report(app, "Assist profile saved", 1);
}

void assist_profile_do_load(App& app) {
    const std::string name = app.assist_profile_selected;
    std::string error;
    const auto loaded = aimtrainer::load_detection_profile(app.assist_profile_directory, name, &error);
    if (!loaded) {
        report(app, error, 3);
        return;
    }
    app.detection_settings = aimtrainer::normalize_settings(*loaded);
    app.assist_dirty = false;
    apply_assist_settings(app);
    report(app, "Assist profile loaded", 1);
}

void assist_profile_load(App& app) {
    if (app.assist_profile_selected.empty()) {
        report(app, "Select an assist profile first", 2);
        return;
    }
    if (app.assist_dirty) {
        const std::string name = app.assist_profile_selected;
        ask_confirm(app, "Discard unsaved changes?",
                    "Your edited assist settings have not been saved. Loading \"" + name + "\" replaces them.",
                    "Load profile", true, [&app]() { assist_profile_do_load(app); });
        return;
    }
    assist_profile_do_load(app);
}

void assist_profile_rename(App& app) {
    const std::string old_name = app.assist_profile_selected;
    const std::string new_name = field(app, "assist.profile.name");
    if (old_name.empty()) {
        report(app, "Select an assist profile to rename", 2);
        return;
    }
    std::string error;
    if (!aimtrainer::rename_detection_profile(app.assist_profile_directory, old_name, new_name, &error)) {
        report(app, error, 3);
        return;
    }
    app.assist_profile_selected = aimtrainer::sanitize_profile_name(new_name);
    refresh_assist_profiles(app);
    report(app, "Assist profile renamed", 1);
}

void assist_profile_delete(App& app) {
    const std::string name = app.assist_profile_selected;
    if (name.empty()) {
        report(app, "Select an assist profile to delete", 2);
        return;
    }
    ask_confirm(app, "Delete profile?",
                "\"" + name + "\" will be removed from the assist profiles folder. This cannot be undone.",
                "Delete profile", true, [&app, name]() {
                    std::string error;
                    if (!aimtrainer::delete_detection_profile(app.assist_profile_directory, name, &error)) {
                        report(app, error, 3);
                        return;
                    }
                    refresh_assist_profiles(app);
                    report(app, "Assist profile deleted", 1);
                });
}

// --- Practice profiles -----------------------------------------------------

void practice_profile_save_as(App& app) {
    const std::string name = field(app, "practice.profile.name");
    std::string error;
    apply_practice_settings(app);
    if (!aimtrainer::save_profile(app.profile_directory, name, app.settings, &error)) {
        report(app, error, 3);
        return;
    }
    refresh_practice_profiles(app);
    app.practice_profile_selected = aimtrainer::sanitize_profile_name(name);
    report(app, "Practice profile saved", 1);
}

void practice_profile_do_load(App& app) {
    std::string error;
    const auto loaded = aimtrainer::load_profile(app.profile_directory, app.practice_profile_selected, &error);
    if (!loaded) {
        report(app, error, 3);
        return;
    }
    app.settings = aimtrainer::clamp_settings(*loaded);
    app.practice_dirty = false;
    apply_practice_settings(app);
    report(app, "Practice profile loaded. Save settings to make it the default.", 1);
}

void practice_profile_load(App& app) {
    if (app.practice_profile_selected.empty()) {
        report(app, "Select a practice profile first", 2);
        return;
    }
    if (app.practice_dirty) {
        ask_confirm(app, "Discard unsaved changes?",
                    "Your edited practice settings have not been saved. Loading a profile replaces them.",
                    "Load profile", true, [&app]() { practice_profile_do_load(app); });
        return;
    }
    practice_profile_do_load(app);
}

void practice_profile_rename(App& app) {
    const std::string old_name = app.practice_profile_selected;
    const std::string new_name = field(app, "practice.profile.name");
    if (old_name.empty()) {
        report(app, "Select a practice profile to rename", 2);
        return;
    }
    std::string error;
    if (!aimtrainer::rename_profile(app.profile_directory, old_name, new_name, &error)) {
        report(app, error, 3);
        return;
    }
    app.practice_profile_selected = aimtrainer::sanitize_profile_name(new_name);
    refresh_practice_profiles(app);
    report(app, "Practice profile renamed", 1);
}

void practice_profile_delete(App& app) {
    const std::string name = app.practice_profile_selected;
    if (name.empty()) {
        report(app, "Select a practice profile to delete", 2);
        return;
    }
    ask_confirm(app, "Delete profile?",
                "\"" + name + "\" will be removed from the practice profiles folder. This cannot be undone.",
                "Delete profile", true, [&app, name]() {
                    std::string error;
                    if (!aimtrainer::delete_profile(app.profile_directory, name, &error)) {
                        report(app, error, 3);
                        return;
                    }
                    refresh_practice_profiles(app);
                    report(app, "Practice profile deleted", 1);
                });
}

void practice_profile_duplicate(App& app) {
    const std::string source = app.practice_profile_selected;
    const std::string destination = field(app, "practice.profile.name");
    if (source.empty() || destination.empty() || source == destination) {
        report(app, "Select a profile and enter a different name for its copy", 2);
        return;
    }
    std::string error;
    const auto source_settings = aimtrainer::load_profile(app.profile_directory, source, &error);
    if (!source_settings || !aimtrainer::save_profile(app.profile_directory, destination, *source_settings, &error)) {
        report(app, error, 3);
        return;
    }
    refresh_practice_profiles(app);
    app.practice_profile_selected = aimtrainer::sanitize_profile_name(destination);
    report(app, "Practice profile duplicated", 1);
}

// ---------------------------------------------------------------------------
// Chrome: rail, sidebar, top bar
// ---------------------------------------------------------------------------

bool contains_case_insensitive(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) return true;
    const auto lower = [](char value) { return static_cast<char>(std::tolower(static_cast<unsigned char>(value))); };
    std::string hay = haystack;
    std::string pin = needle;
    std::transform(hay.begin(), hay.end(), hay.begin(), lower);
    std::transform(pin.begin(), pin.end(), pin.begin(), lower);
    return hay.find(pin) != std::string::npos;
}

Color tone_color(int tone) {
    switch (tone) {
    case 1: return jew::palette::mint;
    case 2: return jew::palette::amber;
    case 3: return jew::palette::rose;
    default: return jew::palette::violet;
    }
}

Color status_color(const aimtrainer::RuntimeStatus& status) {
    if (!status.error.empty()) return jew::palette::rose;
    if (status.running && status.paused) return jew::palette::amber;
    if (status.running && !status.model_ready) return jew::palette::amber;
    if (status.running) return jew::palette::mint;
    return Color{0x7C, 0x84, 0x99, 255};
}

std::string status_text(const aimtrainer::RuntimeStatus& status) {
    if (!status.error.empty()) return "Error";
    if (status.running && status.paused) return "Paused";
    if (status.running && !status.model_ready) return "Loading model";
    if (status.running) return "Running";
    return "Stopped";
}

void draw_brand_tile(jew::Canvas& canvas, const Rect& tile) {
    canvas.shadow(tile, 10.0F, 8.0F, 3.0F, jew::with_alpha(jew::palette::violet, 70));
    canvas.fill_rounded_gradient(tile, 10.0F, jew::color_from_hex(0x9A88FF), jew::color_from_hex(0x6C7BFF), true);
    canvas.stroke_rounded(tile, 10.0F, jew::with_alpha(jew::color_from_hex(0xFFFFFF), 40));
    canvas.icon(Icon::spark, tile.inset(7.0F), jew::color_from_hex(0xFFFFFF), 1.9F);
}

void draw_fill_card(jew::Canvas& canvas, const Rect& rect) {
    canvas.fill_rounded(rect, 10.0F, jew::palette::card);
    canvas.stroke_rounded(rect, 10.0F, jew::palette::hairline);
}

void draw_rail(App& app, jew::Ui& ui, float lw, float lh) {
    jew::Canvas& canvas = ui.canvas();
    const float width = jew::metrics::rail_width;
    canvas.fill(Rect{0.0F, 0.0F, width, lh}, jew::palette::rail);
    canvas.hairline_v(width - 0.5F, 0.0F, lh, jew::palette::hairline);

    draw_brand_tile(canvas, Rect{12.0F, 14.0F, 34.0F, 34.0F});

    const char* current_group = page_group(app.page);
    float y = 74.0F;
    for (std::size_t index = 0; index < kRailEntries.size(); ++index) {
        const auto& entry = kRailEntries[index];
        const Rect slot{0.0F, y, width, 48.0F};
        const bool selected = std::string_view(entry.group) == current_group;
        if (jew::rail_item(ui, "rail|" + std::to_string(index), slot, entry.icon, entry.label, selected)) {
            go_to(app, entry.first);
        }
        y += 52.0F;
    }

    // Bottom of the rail: a quiet live indicator for detection state.
    const Color tone = status_color(app.status);
    const float pulse = app.status.running && !app.status.paused
                            ? static_cast<float>(std::fmod(jew::ui_now_seconds(), 1.6) / 1.6)
                            : 0.0F;
    const float cx = width * 0.5F;
    const float cy = lh - 34.0F;
    const Rect indicator{cx - 16.0F, cy - 16.0F, 32.0F, 32.0F};
    canvas.fill_rounded(indicator, 11.0F, jew::with_alpha(tone, 22));
    canvas.stroke_rounded(indicator, 11.0F, jew::with_alpha(tone, 70));
    if (app.status.running && !app.status.paused) {
        canvas.stroke_circle(cx, cy, 3.0F + pulse * 6.0F, jew::with_alpha(tone, static_cast<unsigned>(150.0F * (1.0F - pulse))), 1.2F);
    }
    canvas.fill_circle(cx, cy, 3.4F, tone);
    if (ui.hovered(indicator, true, jew::CursorShape::arrow)) {
        ui.capture_tooltip(indicator, "Detection: " + status_text(app.status));
    }
    if (ui.interact("rail|status", indicator, true).clicked) go_to(app, Page::Assist);
}

void draw_sidebar(App& app, jew::Ui& ui, float lh) {
    jew::Canvas& canvas = ui.canvas();
    const float x = jew::metrics::rail_width;
    const float width = jew::metrics::sidebar_width;
    const Rect side{x, 0.0F, width, lh};
    canvas.fill(side, jew::palette::surface);
    canvas.hairline_v(side.right() - 0.5F, 0.0F, lh, jew::palette::hairline);

    // Identity block.
    canvas.text(Rect{x + 20.0F, 16.0F, width - 40.0F, 26.0F}, "Jewware", FontRole::display, 19.0F,
                jew::type::semibold, jew::palette::text);
    canvas.text(Rect{x + 21.0F, 43.0F, width - 40.0F, 16.0F}, "Precision screen assistance", FontRole::text,
                jew::type::meta, jew::type::regular, jew::palette::dim);
    canvas.hairline_h(x + 16.0F, side.right() - 16.0F, 68.0F, jew::palette::hairline);

    // Navigation list: every section stays visible, search narrows it.
    const std::string query = app.search_text;
    float y = 82.0F;
    int matches = 0;
    const char* groups[3]{"assistance", "practice", "system"};
    for (const char* group : groups) {
        bool header_drawn = false;
        for (std::size_t index = 0; index < kNavEntries.size(); ++index) {
            const auto& entry = kNavEntries[index];
            if (std::string_view(entry.group) != group) continue;
            if (!contains_case_insensitive(entry.label, query)) continue;
            if (!header_drawn) {
                canvas.text(Rect{x + 21.0F, y, width - 42.0F, 18.0F}, group_label(group), FontRole::text,
                            jew::type::meta, jew::type::semibold, jew::palette::dim);
                y += 22.0F;
                header_drawn = true;
            }
            const Rect slot{x + 10.0F, y, width - 20.0F, 38.0F};
            const bool selected = entry.page == app.page;
            if (jew::nav_item(ui, "nav|" + std::to_string(index), slot, entry.icon, entry.label, selected)) {
                go_to(app, entry.page);
            }
            y += 40.0F;
            ++matches;
        }
        if (header_drawn) y += 8.0F;
    }
    if (matches == 0) {
        canvas.text(Rect{x + 21.0F, y + 6.0F, width - 42.0F, 18.0F}, "No pages match that search.", FontRole::text,
                    jew::type::helper, jew::type::regular, jew::palette::muted);
    }

    // Live state block at the bottom of the sidebar.
    const Rect live{x + 12.0F, lh - 92.0F, width - 24.0F, 76.0F};
    draw_fill_card(canvas, live);
    const Color tone = status_color(app.status);
    const float pulse = app.status.running && !app.status.paused
                            ? static_cast<float>(std::fmod(jew::ui_now_seconds(), 1.6) / 1.6)
                            : 0.0F;
    if (pulse > 0.0F) {
        canvas.stroke_circle(live.x + 18.0F, live.y + 22.0F, 4.0F + pulse * 6.0F,
                             jew::with_alpha(tone, static_cast<unsigned>(140.0F * (1.0F - pulse))), 1.2F);
    }
    canvas.fill_circle(live.x + 18.0F, live.y + 22.0F, 3.6F, tone);
    canvas.text(Rect{live.x + 30.0F, live.y + 12.0F, live.w - 76.0F, 20.0F}, status_text(app.status),
                FontRole::text, jew::type::body, jew::type::semibold, jew::palette::text);
    if (app.status.running) {
        char fps[32]{};
        std::snprintf(fps, sizeof(fps), "%.0f fps", app.status.capture_fps);
        canvas.text(Rect{live.x + live.w - 72.0F, live.y + 12.0F, 60.0F, 20.0F}, fps, FontRole::text,
                    jew::type::meta, jew::type::medium, jew::palette::muted, Align::right);
    }
    std::string line = app.status.error.empty() ? app.status_line : app.status.error;
    canvas.text(Rect{live.x + 14.0F, live.y + 38.0F, live.w - 28.0F, 16.0F}, line, FontRole::text, jew::type::meta,
                jew::type::regular, app.status_tone == 3 ? jew::palette::rose : jew::palette::muted);
    if (ui.interact("sidebar|live", live, true).clicked) go_to(app, Page::Assist);
}

void draw_topbar(App& app, jew::Ui& ui, float lw) {
    jew::Canvas& canvas = ui.canvas();
    const float x = jew::metrics::rail_width + jew::metrics::sidebar_width;
    const float height = jew::metrics::topbar_height;
    const Rect bar{x, 0.0F, lw - x, height};
    canvas.fill(bar, jew::palette::surface);
    canvas.hairline_h(x, lw, height - 0.5F, jew::palette::hairline);

    // Breadcrumb.
    const std::string group = group_label(page_group(app.page));
    const float crumb_y = height * 0.5F - 12.0F;
    canvas.text(Rect{x + 26.0F, crumb_y, 110.0F, 24.0F}, group, FontRole::text, jew::type::body, jew::type::regular,
                jew::palette::muted);
    const float group_w = canvas.measure(group, FontRole::text, jew::type::body, jew::type::regular).w;
    canvas.icon(Icon::chevron_right, Rect{x + 32.0F + group_w, crumb_y + 6.0F, 12.0F, 12.0F}, jew::palette::dim, 1.6F);
    canvas.text(Rect{x + 50.0F + group_w, crumb_y, 240.0F, 24.0F}, page_title(app.page), FontRole::text,
                jew::type::body, jew::type::medium, jew::palette::text);

    // Right cluster: status pill, notifications, search.
    const float right = lw - 22.0F;
    const float pill_w = 122.0F;
    const Rect pill{right - pill_w, height * 0.5F - 14.0F, pill_w, 28.0F};
    const float pulse = app.status.running && !app.status.paused
                            ? static_cast<float>(std::fmod(jew::ui_now_seconds(), 1.6) / 1.6)
                            : 0.0F;
    jew::status_pill(ui, pill, status_text(app.status), status_color(app.status), pulse);
    if (ui.interact("topbar|status", pill, true).clicked) go_to(app, Page::Assist);

    const Rect bell{pill.x - 44.0F, height * 0.5F - 18.0F, 36.0F, 36.0F};
    if (jew::icon_button(ui, "topbar|bell", bell, Icon::bell, "Activity", true, app.notifications_open)) {
        app.notifications_open = !app.notifications_open;
        if (app.notifications_open) app.unread = 0;
    }
    if (app.unread > 0 && !app.notifications_open) {
        canvas.fill_circle(bell.cx() + 6.0F, bell.cy() - 6.0F, 4.5F, jew::palette::rose);
        canvas.stroke_circle(bell.cx() + 6.0F, bell.cy() - 6.0F, 4.5F, jew::palette::surface, 2.0F);
        canvas.fill_circle(bell.cx() + 6.0F, bell.cy() - 6.0F, 2.4F, jew::palette::rose);
    }

    const float search_w = std::clamp(bell.x - 12.0F - (x + 280.0F), 150.0F, 220.0F);
    const Rect search{bell.x - 12.0F - search_w, height * 0.5F - 16.0F, search_w, 32.0F};
    static_cast<void>(jew::text_field(ui, "topbar|search", search, app.search_text, "Search pages", true));
    if (ui.focused("topbar|search") && ui.input().key(VK_RETURN)) {
        for (const auto& entry : kNavEntries) {
            if (contains_case_insensitive(entry.label, app.search_text)) {
                const Page destination = entry.page;
                app.search_text.clear();
                go_to(app, destination);
                break;
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Floating layers: activity panel, confirmation, toasts
// ---------------------------------------------------------------------------

std::string relative_time(double at) {
    const double elapsed = std::max(0.0, jew::ui_now_seconds() - at);
    if (elapsed < 3.0) return "just now";
    if (elapsed < 60.0) return std::to_string(static_cast<int>(elapsed)) + "s ago";
    if (elapsed < 3600.0) return std::to_string(static_cast<int>(elapsed / 60.0)) + "m ago";
    return std::to_string(static_cast<int>(elapsed / 3600.0)) + "h ago";
}

void draw_notifications(App& app, jew::Ui& ui, float lw, float lh) {
    jew::Canvas& canvas = ui.canvas();
    const float k = ui.animate("#notifications", app.notifications_open ? 1.0F : 0.0F, 28.0F);
    if (k <= 0.02F && !app.notifications_open) return;
    const auto fade = [k](Color color) {
        return jew::with_alpha(color, static_cast<unsigned>(static_cast<float>(color.a) * std::clamp(k, 0.0F, 1.0F)));
    };
    const float width = 348.0F;
    const float height = 376.0F;
    const Rect panel{lw - 22.0F - width, jew::metrics::topbar_height + 6.0F - (1.0F - k) * 10.0F, width, height};
    canvas.shadow(panel, 14.0F, 18.0F, 8.0F, jew::with_alpha(jew::palette::ink, static_cast<unsigned>(200.0F * k)));
    canvas.fill_rounded(panel, 14.0F, fade(jew::palette::card_raised));
    canvas.stroke_rounded(panel, 14.0F, fade(jew::palette::hairline_strong));

    canvas.text(Rect{panel.x + 18.0F, panel.y + 12.0F, 200.0F, 24.0F}, "Activity", FontRole::text, 14.0F,
                jew::type::semibold, fade(jew::palette::text));
    const Rect clear{panel.right() - 78.0F, panel.y + 10.0F, 60.0F, 28.0F};
    if (app.notifications_open && jew::button(ui, "activity|clear", clear, "Clear", ButtonKind::ghost,
                                              !app.activity.empty())) {
        app.activity.clear();
        app.unread = 0;
    }
    canvas.hairline_h(panel.x + 12.0F, panel.right() - 12.0F, panel.y + 46.0F, fade(jew::palette::hairline));

    if (app.activity.empty()) {
        canvas.icon(Icon::bell, Rect{panel.cx() - 13.0F, panel.y + 116.0F, 26.0F, 26.0F},
                    fade(jew::palette::dim), 1.5F);
        canvas.text(Rect{panel.x + 30.0F, panel.y + 152.0F, panel.w - 60.0F, 20.0F}, "Nothing has happened yet",
                    FontRole::text, jew::type::body, jew::type::medium, fade(jew::palette::text_soft), Align::center);
        canvas.text(Rect{panel.x + 30.0F, panel.y + 174.0F, panel.w - 60.0F, 20.0F},
                    "Saved settings, profile changes and detection events appear here.",
                    FontRole::text, jew::type::helper, jew::type::regular, fade(jew::palette::dim), Align::center);
    } else {
        float y = panel.y + 54.0F;
        int shown = 0;
        for (const auto& entry : app.activity) {
            if (shown >= 6) break;
            if (y + 48.0F > panel.bottom() - 8.0F) break;
            const Color tone = tone_color(entry.tone);
            canvas.fill_circle(panel.x + 23.0F, y + 15.0F, 3.0F, fade(tone));
            canvas.text(Rect{panel.x + 36.0F, y + 4.0F, panel.w - 54.0F, 18.0F}, entry.text, FontRole::text,
                        jew::type::body, jew::type::medium, fade(jew::palette::text_soft));
            canvas.text(Rect{panel.x + 36.0F, y + 22.0F, panel.w - 54.0F, 16.0F}, relative_time(entry.at),
                        FontRole::text, jew::type::meta, jew::type::regular, fade(jew::palette::dim));
            y += 48.0F;
            ++shown;
        }
    }

    if (app.notifications_open) {
        const jew::Input& in = ui.input();
        if ((in.pressed && !panel.contains(in.x, in.y)) || in.key(VK_ESCAPE)) {
            app.notifications_open = false;
        }
    }
}

void draw_confirm(App& app, jew::Ui& ui, float lw, float lh) {
    const bool open = app.confirm.on_confirm != nullptr;
    const float k = ui.animate("#confirm", open ? 1.0F : 0.0F, 30.0F);
    if (k <= 0.02F && !open) return;
    jew::Canvas& canvas = ui.canvas();
    const auto fade = [k](Color color) {
        return jew::with_alpha(color, static_cast<unsigned>(static_cast<float>(color.a) * std::clamp(k, 0.0F, 1.0F)));
    };
    canvas.fill(Rect{0.0F, 0.0F, lw, lh}, jew::with_alpha(jew::palette::ink, static_cast<unsigned>(185.0F * k)));
    const float width = 430.0F;
    const float height = 184.0F;
    const Rect box{(lw - width) * 0.5F, (lh - height) * 0.5F + (1.0F - k) * 8.0F, width, height};
    canvas.shadow(box, 18.0F, 26.0F, 12.0F, jew::with_alpha(jew::palette::ink, static_cast<unsigned>(230.0F * k)));
    canvas.fill_rounded(box, 18.0F, fade(jew::palette::card_raised));
    canvas.stroke_rounded(box, 18.0F, fade(jew::palette::hairline_strong));

    const Color tone = app.confirm.danger ? jew::palette::rose : jew::palette::violet;
    const Rect tile{box.x + 22.0F, box.y + 22.0F, 34.0F, 34.0F};
    canvas.fill_rounded(tile, 10.0F, jew::with_alpha(tone, static_cast<unsigned>(34.0F * k)));
    canvas.stroke_rounded(tile, 10.0F, jew::with_alpha(tone, static_cast<unsigned>(90.0F * k)));
    canvas.icon(app.confirm.danger ? Icon::trash : Icon::refresh, tile.inset(8.0F), fade(tone), 1.7F);

    canvas.text(Rect{box.x + 68.0F, box.y + 24.0F, box.w - 90.0F, 24.0F}, app.confirm.title, FontRole::text, 15.0F,
                jew::type::semibold, fade(jew::palette::text));
    canvas.text_wrapped(Rect{box.x + 24.0F, box.y + 72.0F, box.w - 48.0F, 56.0F}, app.confirm.message,
                        FontRole::text, jew::type::body, jew::type::regular, fade(jew::palette::muted));

    bool confirmed = false;
    bool cancelled = false;
    if (open) {
        const float by = box.bottom() - 54.0F;
        const Rect cancel{box.right() - 24.0F - 118.0F - 10.0F - 96.0F, by, 96.0F, 36.0F};
        const Rect accept{box.right() - 24.0F - 118.0F, by, 118.0F, 36.0F};
        if (jew::button(ui, "confirm|cancel", cancel, "Cancel", ButtonKind::secondary)) cancelled = true;
        if (jew::button(ui, "confirm|accept", accept, app.confirm.confirm_label,
                        app.confirm.danger ? ButtonKind::danger : ButtonKind::primary)) {
            confirmed = true;
        }
        if (ui.input().key(VK_ESCAPE)) cancelled = true;
    }
    if (confirmed) {
        auto action = std::move(app.confirm.on_confirm);
        app.confirm.on_confirm = nullptr;
        if (action) action();
    } else if (cancelled) {
        app.confirm.on_confirm = nullptr;
    }
}

void draw_toasts(App& app, jew::Ui& ui, float lw, float lh) {
    jew::Canvas& canvas = ui.canvas();
    const double now = jew::ui_now_seconds();
    float y = lh - 18.0F;
    for (int index = static_cast<int>(app.toasts.size()) - 1; index >= 0; --index) {
        const Toast& toast = app.toasts[static_cast<std::size_t>(index)];
        const double age = now - toast.born;
        const float appear = ease_out(static_cast<float>(age / 0.18));
        const float exit = static_cast<float>(std::clamp((age - toast.life) / 0.24, 0.0, 1.0));
        const float k = appear * (1.0F - exit);
        if (k <= 0.01F) continue;
        const float width = 308.0F;
        const float height = 46.0F;
        y -= height;
        const Rect box{lw - 20.0F - width + (1.0F - k) * 26.0F, y, width, height};
        const Color tone = tone_color(toast.tone);
        canvas.shadow(box, 11.0F, 12.0F, 5.0F, jew::with_alpha(jew::palette::ink, static_cast<unsigned>(170.0F * k)));
        canvas.fill_rounded(box, 11.0F, jew::with_alpha(jew::palette::card_raised, static_cast<unsigned>(250.0F * k)));
        canvas.stroke_rounded(box, 11.0F, jew::with_alpha(jew::palette::hairline_strong, static_cast<unsigned>(255.0F * k)));
        canvas.fill_rounded(Rect{box.x + 1.0F, box.y + 11.0F, 3.0F, box.h - 22.0F}, 1.5F,
                            jew::with_alpha(tone, static_cast<unsigned>(235.0F * k)));
        const Icon icon = toast.tone == 1 ? Icon::check : toast.tone == 2 ? Icon::bolt : toast.tone == 3 ? Icon::close : Icon::spark;
        canvas.icon(icon, Rect{box.x + 16.0F, box.cy() - 8.0F, 16.0F, 16.0F},
                    jew::with_alpha(tone, static_cast<unsigned>(240.0F * k)), 1.8F);
        canvas.text(Rect{box.x + 40.0F, box.y, box.w - 54.0F, box.h}, toast.text, FontRole::text, jew::type::body,
                    jew::type::medium, jew::with_alpha(jew::palette::text, static_cast<unsigned>(255.0F * k)));
        y -= 8.0F;
    }
}

// ---------------------------------------------------------------------------
// Page helpers and pages
// ---------------------------------------------------------------------------

constexpr std::array<int, 22> kKeyCodes{
    0x02, 0x01, 0x04, 0x05, 0x06, 0x70, 0x71, 0x72, 0x73, 0x74, 0x75,
    0x76, 0x77, 0x78, 0x79, 0x7a, 0x7b, 0x20, 0x10, 0x11, 0x12, 0x1b
};
constexpr std::array<const char*, 22> kKeyNames{
    "Right mouse", "Left mouse", "Middle mouse", "Mouse 4", "Mouse 5",
    "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12",
    "Space", "Shift", "Ctrl", "Alt", "Escape"
};
constexpr std::array<const char*, 5> kColorValues{"#45c3ff", "#b58aff", "#65e6b4", "#f2f6ff", "#ffbd69"};
constexpr std::array<const char*, 5> kColorNames{"Sky blue", "Violet", "Mint", "White", "Amber"};

int key_index(int code) {
    for (std::size_t index = 0; index < kKeyCodes.size(); ++index) {
        if (kKeyCodes[index] == code) return static_cast<int>(index);
    }
    return 0;
}

std::string key_label(int code) {
    for (std::size_t index = 0; index < kKeyCodes.size(); ++index) {
        if (kKeyCodes[index] == code) return kKeyNames[index];
    }
    return "Unbound";
}

std::vector<std::string> key_items() {
    std::vector<std::string> items;
    items.reserve(kKeyNames.size());
    for (const auto* name : kKeyNames) items.emplace_back(name);
    return items;
}

std::vector<std::string> color_items() {
    std::vector<std::string> items;
    items.reserve(kColorNames.size() + 1);
    for (const auto* name : kColorNames) items.emplace_back(name);
    items.emplace_back("Custom colour");
    return items;
}

int color_index_for(const std::string& hex) {
    for (std::size_t index = 0; index < kColorValues.size(); ++index) {
        if (hex == kColorValues[index]) return static_cast<int>(index);
    }
    return static_cast<int>(kColorValues.size());
}

struct Pair {
    Rect first;
    Rect second;
};

Pair columns(const Rect& inner, float y, float height) {
    const float width = (inner.w - lay::col_gap) * 0.5F;
    return Pair{Rect{inner.x, y, width, height}, Rect{inner.x + width + lay::col_gap, y, width, height}};
}

void run_diagnostics_action(App& app) {
    app.diagnostics_report = run_app_diagnostics(app);
    std::ofstream log(app.diagnostics_path, std::ios::trunc);
    if (log) log << app.diagnostics_report;
    report(app, "Diagnostics complete. The report was saved beside the application.", 1);
}

void draw_page_assist(App& app, jew::Ui& ui, const Rect& body);
void draw_page_assist_settings(App& app, jew::Ui& ui, const Rect& body);
void draw_page_assist_profiles(App& app, jew::Ui& ui, const Rect& body);
void draw_page_dashboard(App& app, jew::Ui& ui, const Rect& body);
void draw_page_practice(App& app, jew::Ui& ui, const Rect& body);
void draw_page_practice_settings(App& app, jew::Ui& ui, const Rect& body);
void draw_page_practice_profiles(App& app, jew::Ui& ui, const Rect& body);
void draw_page_diagnostics(App& app, jew::Ui& ui, const Rect& body);

void kv_row(jew::Canvas& canvas, float x, float y, float width, const std::string& label,
            const std::string& value, Color value_color = jew::palette::text) {
    canvas.text(Rect{x, y, width * 0.56F, 26.0F}, label, FontRole::text, jew::type::body, jew::type::regular,
                jew::palette::muted);
    canvas.text(Rect{x + width * 0.4F, y, width * 0.6F, 26.0F}, value, FontRole::text, jew::type::body,
                jew::type::medium, value_color, Align::right);
}

int draw_sticky_footer(jew::Ui& ui, const Rect& body, bool dirty, const char* id_prefix, const char* save_label) {
    jew::Canvas& canvas = ui.canvas();
    const Rect bar{body.x, body.bottom() - 54.0F, body.w, 54.0F};
    canvas.fill_rounded(bar, 12.0F, jew::palette::card);
    canvas.stroke_rounded(bar, 12.0F, jew::palette::hairline);
    const Color tone = dirty ? jew::palette::amber : jew::palette::mint;
    canvas.fill_circle(bar.x + 22.0F, bar.cy(), 3.4F, tone);
    canvas.text(Rect{bar.x + 34.0F, bar.y, bar.w - 380.0F, bar.h}, dirty ? "Unsaved changes" : "No unsaved changes",
                FontRole::text, jew::type::body, jew::type::medium,
                dirty ? jew::palette::amber : jew::palette::text_soft);
    const Rect restore{bar.right() - 24.0F - 140.0F - 10.0F - 150.0F, bar.cy() - 18.0F, 150.0F, 36.0F};
    const Rect save{bar.right() - 24.0F - 140.0F, bar.cy() - 18.0F, 140.0F, 36.0F};
    int result = 0;
    if (jew::button(ui, std::string(id_prefix) + "|defaults", restore, "Restore defaults", ButtonKind::secondary)) result = 1;
    if (jew::button(ui, std::string(id_prefix) + "|save", save, save_label, ButtonKind::primary)) result = 2;
    return result;
}

bool profile_row(jew::Ui& ui, const std::string& id, const Rect& rect, const std::string& name, bool selected) {
    jew::Canvas& canvas = ui.canvas();
    const jew::Interaction it = ui.interact(id, rect, true);
    const float hover = ui.animate(id + "|h", it.hover ? 1.0F : 0.0F, 20.0F);
    const float sel = ui.animate(id + "|s", selected ? 1.0F : 0.0F, 22.0F);
    if (sel > 0.01F) {
        canvas.fill_rounded(rect, 8.0F, jew::with_alpha(jew::palette::violet, static_cast<unsigned>(40.0F * sel)));
        canvas.stroke_rounded(rect, 8.0F, jew::with_alpha(jew::palette::violet, static_cast<unsigned>(110.0F * sel)));
    } else if (hover > 0.01F) {
        canvas.fill_rounded(rect, 8.0F, jew::with_alpha(jew::color_from_hex(0xFFFFFF), static_cast<unsigned>(10.0F * hover)));
    }
    canvas.icon(selected ? Icon::layers : Icon::folder, Rect{rect.x + 12.0F, rect.cy() - 8.0F, 16.0F, 16.0F},
                selected ? jew::color_from_hex(0xC9BCFF) : jew::palette::muted, 1.6F);
    canvas.text(Rect{rect.x + 36.0F, rect.y, rect.w - 48.0F, rect.h}, name, FontRole::text, jew::type::body,
                selected ? jew::type::semibold : jew::type::regular,
                selected ? jew::palette::text : jew::palette::text_soft);
    const bool keyboard = ui.focused(id) && ui.input().key(VK_RETURN);
    return it.clicked || keyboard;
}

void draw_page_assist(App& app, jew::Ui& ui, const Rect& body) {
    jew::Canvas& canvas = ui.canvas();
    const auto& status = app.status;
    const float total = 132.0F + lay::card_gap + 42.0F + lay::card_gap + 200.0F + lay::card_gap + 146.0F + 16.0F;
    jew::ScrollArea scroll(ui, "assist|scroll", body, app.scrolls[static_cast<int>(Page::Assist)], total);
    const Rect content = scroll.content();
    const float pulse = (status.running && !status.paused)
                            ? static_cast<float>(std::fmod(jew::ui_now_seconds(), 1.6) / 1.6)
                            : 0.0F;
    const Color tone = status_color(status);
    float y = content.y;

    // Hero: live state and telemetry.
    const Rect hero{content.x, y, content.w, 132.0F};
    jew::card(ui, hero, true);
    jew::status_pill(ui, Rect{hero.x + 20.0F, hero.y + 16.0F, 140.0F, 26.0F}, status_text(status), tone, pulse);
    const float metrics_w = 4.0F * 98.0F;
    const float metrics_x = hero.right() - 20.0F - metrics_w;
    const float text_w = std::max(160.0F, metrics_x - hero.x - 44.0F);
    std::string headline;
    std::string detail;
    Color headline_color = jew::palette::text;
    if (!status.error.empty()) {
        headline = "Detection error";
        detail = status.error;
        headline_color = jew::mix(jew::palette::rose, jew::palette::text, 0.45F);
    } else if (status.running && !status.model_ready) {
        headline = "Loading the model";
        detail = status.reason;
    } else if (status.running && status.paused) {
        headline = "Assistance is paused";
        detail = status.reason;
    } else if (status.running) {
        headline = "Detection is running";
        detail = status.reason;
    } else {
        headline = "Detection is stopped";
        detail = "Nothing is captured and no cursor movement is possible until you start assistance.";
    }
    canvas.text(Rect{hero.x + 20.0F, hero.y + 50.0F, text_w, 30.0F}, headline, FontRole::display, 19.0F,
                jew::type::semibold, headline_color);
    canvas.text_wrapped(Rect{hero.x + 20.0F, hero.y + 82.0F, text_w, 40.0F}, detail, FontRole::text,
                        jew::type::body, jew::type::regular,
                        status.error.empty() ? jew::palette::muted : jew::palette::rose);
    canvas.hairline_v(metrics_x - 14.0F, hero.y + 26.0F, hero.bottom() - 26.0F, jew::palette::hairline);
    const char* labels[4]{"Capture FPS", "Inference FPS", "Latency ms", "Detections"};
    std::string values[4];
    if (status.running) {
        char buffer[32]{};
        std::snprintf(buffer, sizeof(buffer), "%.0f", status.capture_fps);
        values[0] = buffer;
        std::snprintf(buffer, sizeof(buffer), "%.0f", status.inference_fps);
        values[1] = buffer;
        std::snprintf(buffer, sizeof(buffer), "%.1f", status.inference_ms);
        values[2] = buffer;
        values[3] = std::to_string(status.detection_count);
    } else {
        for (auto& value : values) value = "\u2014";
    }
    for (int index = 0; index < 4; ++index) {
        const float cell_x = metrics_x + static_cast<float>(index) * 98.0F;
        canvas.text(Rect{cell_x, hero.y + 32.0F, 92.0F, 34.0F}, values[index], FontRole::display, 22.0F,
                    jew::type::semibold, status.running ? jew::palette::text : jew::palette::dim);
        canvas.text(Rect{cell_x, hero.y + 68.0F, 94.0F, 18.0F}, labels[index], FontRole::text, jew::type::meta,
                    jew::type::medium, jew::palette::dim);
    }

    // Primary controls.
    y = hero.bottom() + 14.0F;
    const bool running = status.running;
    if (jew::action_button(ui, "assist|start", Rect{content.x, y, 180.0F, 42.0F}, Icon::play, "Start assistance",
                           ButtonKind::primary, !running)) {
        start_assist(app);
    }
    if (jew::action_button(ui, "assist|pause", Rect{content.x + 192.0F, y, 132.0F, 42.0F},
                           status.paused ? Icon::play : Icon::pause, status.paused ? "Resume" : "Pause",
                           ButtonKind::secondary, running)) {
        toggle_assist_pause(app);
    }
    if (jew::action_button(ui, "assist|stop", Rect{content.x + 336.0F, y, 104.0F, 42.0F}, Icon::stop, "Stop",
                           ButtonKind::secondary, running)) {
        stop_assist(app);
    }

    y += 56.0F;
    const Pair pair = columns(content, y, 200.0F);
    {
        const Rect card = pair.first;
        jew::card(ui, card);
        jew::section_header(ui, Rect{card.x + 18.0F, card.y + 12.0F, card.w - 36.0F, 24.0F}, "Activation", "hold-gated");
        const float inner_x = card.x + 18.0F;
        const float inner_w = card.w - 36.0F;
        const std::string movement = status.aiming ? "Aiming" : status.activation_held ? "Key held, idle" : "Idle";
        kv_row(canvas, inner_x, card.y + 46.0F, inner_w, "Activation key", key_label(app.detection_settings.activation_key));
        kv_row(canvas, inner_x, card.y + 74.0F, inner_w, "Pause key", key_label(app.detection_settings.pause_key));
        kv_row(canvas, inner_x, card.y + 102.0F, inner_w, "Cursor movement", movement,
               status.aiming ? jew::palette::mint : jew::palette::text);
        canvas.text_wrapped(Rect{inner_x, card.y + 136.0F, inner_w, 52.0F},
                            "Cursor movement is applied only while the activation key is held. Releasing it, pressing the pause key or choosing Stop interrupts immediately.",
                            FontRole::text, jew::type::helper, jew::type::regular, jew::palette::dim);
    }
    {
        const Rect card = pair.second;
        jew::card(ui, card);
        jew::section_header(ui, Rect{card.x + 18.0F, card.y + 12.0F, card.w - 36.0F, 24.0F}, "Capture & model",
                            status.model_name.empty() ? app.detection_settings.model_name : status.model_name);
        const auto& settings = app.detection_settings;
        const float inner_x = card.x + 18.0F;
        const float inner_w = card.w - 36.0F;
        kv_row(canvas, inner_x, card.y + 46.0F, inner_w, "Region",
               std::to_string(settings.region_width) + " x " + std::to_string(settings.region_height) + " px");
        kv_row(canvas, inner_x, card.y + 74.0F, inner_w, "Offset",
               std::to_string(settings.region_offset_x) + ", " + std::to_string(settings.region_offset_y));
        kv_row(canvas, inner_x, card.y + 102.0F, inner_w, "Confidence", std::to_string(settings.confidence_percent) + "%");
        kv_row(canvas, inner_x, card.y + 130.0F, inner_w, "Capture limit", std::to_string(settings.capture_fps) + " fps");
        kv_row(canvas, inner_x, card.y + 158.0F, inner_w, "Overlay limit", std::to_string(settings.render_fps) + " fps");
    }

    y = pair.first.bottom() + lay::card_gap;
    {
        const Rect card{content.x, y, content.w, 146.0F};
        jew::card(ui, card);
        jew::section_header(ui, Rect{card.x + 18.0F, card.y + 12.0F, card.w - 36.0F, 24.0F}, "How assistance behaves",
                            "visible and interruptible");
        const char* lines[3]{
            "Cursor movement only happens while the activation key is held.",
            "Releasing the key, pressing pause or choosing Stop stops movement at once.",
            "No automatic clicks, no hidden input methods, no anti-cheat bypass."
        };
        float line_y = card.y + 46.0F;
        for (const auto* line : lines) {
            canvas.icon(Icon::shield, Rect{card.x + 20.0F, line_y + 3.0F, 15.0F, 15.0F}, jew::palette::violet, 1.6F);
            canvas.text(Rect{card.x + 44.0F, line_y, card.w - 64.0F, 22.0F}, line, FontRole::text, jew::type::body,
                        jew::type::regular, jew::palette::text_soft);
            line_y += 28.0F;
        }
    }
}

void draw_page_assist_settings(App& app, jew::Ui& ui, const Rect& body) {
    jew::Canvas& canvas = ui.canvas();
    auto& settings = app.detection_settings;
    const float capture_h = lay::section_header + 3.0F * lay::slider + lay::card_pad;
    const float targeting_h = lay::section_header + lay::slider + 3.0F * lay::toggle + lay::card_pad;
    const float cursor_h = lay::section_header + 2.0F * lay::slider + lay::card_pad;
    const float keys_h = lay::section_header + 2.0F * lay::combo + lay::card_pad;
    const float overlay_h = lay::section_header + 5.0F * lay::toggle + lay::slider + 54.0F + lay::card_pad;
    const float total = capture_h + targeting_h + cursor_h + keys_h + overlay_h + 4.0F * lay::card_gap + 10.0F;

    const auto commit = [&app]() {
        mark_assist_dirty(app);
        apply_assist_settings(app);
    };
    const auto slider_cell = [&](const Rect& cell, const std::string& id, const std::string& label, int& value,
                                 int lo, int hi, const std::string& suffix) {
        const float span = static_cast<float>(std::max(1, hi - lo));
        float fraction = (static_cast<float>(value) - lo) / span;
        const std::string text = std::to_string(value) + suffix;
        if (jew::slider_row(ui, id, cell, label, text, fraction, 1.0F / span)) {
            value = std::clamp(lo + static_cast<int>(std::lround(fraction * span)), lo, hi);
            commit();
        }
    };
    const auto percent_cell = [&](const Rect& cell, const std::string& id, const std::string& label, double& value,
                                  int lo, int hi) {
        int current = static_cast<int>(std::lround(value * 100.0));
        const float span = static_cast<float>(hi - lo);
        float fraction = static_cast<float>(current - lo) / span;
        const std::string text = std::to_string(current) + "%";
        if (jew::slider_row(ui, id, cell, label, text, fraction, 1.0F / span)) {
            current = std::clamp(lo + static_cast<int>(std::lround(fraction * span)), lo, hi);
            value = static_cast<double>(current) / 100.0;
            commit();
        }
    };
    const auto toggle_cell = [&](const std::string& id, const std::string& label, bool& value, const Rect& cell) {
        if (jew::toggle_row(ui, id, cell, label, "", value)) commit();
    };

    {
        const Rect view{body.x, body.y, body.w, body.h - 64.0F};
        jew::ScrollArea scroll(ui, "assistsettings|scroll", view, app.scrolls[static_cast<int>(Page::AssistSettings)], total);
        const Rect content = scroll.content();
        float y = content.y;

    // -- Capture region
    {
        const Rect card{content.x, y, content.w, capture_h};
        jew::card(ui, card);
        jew::section_header(ui, Rect{card.x + 18.0F, card.y + 12.0F, card.w - 36.0F, 24.0F}, "Capture region",
                            "the screen area the detector reads");
        const Rect inner{card.x + 18.0F, card.y + lay::section_header, card.w - 36.0F, 0.0F};
        const Pair r0 = columns(inner, inner.y, lay::slider);
        slider_cell(r0.first, "as|width", "Capture width", settings.region_width, 160, 1920, " px");
        slider_cell(r0.second, "as|height", "Capture height", settings.region_height, 160, 1080, " px");
        const Pair r1 = columns(inner, inner.y + lay::slider, lay::slider);
        slider_cell(r1.first, "as|offsetx", "Horizontal offset", settings.region_offset_x, -960, 960, " px");
        slider_cell(r1.second, "as|offsety", "Vertical offset", settings.region_offset_y, -540, 540, " px");
        const Pair r2 = columns(inner, inner.y + 2.0F * lay::slider, lay::slider);
        slider_cell(r2.first, "as|capturefps", "Capture limit", settings.capture_fps, 5, 240, " fps");
        slider_cell(r2.second, "as|renderfps", "Overlay limit", settings.render_fps, 1, 240, " fps");
        y = card.bottom() + lay::card_gap;
    }

    // -- Target selection
    {
        const Rect card{content.x, y, content.w, targeting_h};
        jew::card(ui, card);
        jew::section_header(ui, Rect{card.x + 18.0F, card.y + 12.0F, card.w - 36.0F, 24.0F}, "Target selection",
                            "which detection is chosen and held");
        const Rect inner{card.x + 18.0F, card.y + lay::section_header, card.w - 36.0F, 0.0F};
        const Pair r0 = columns(inner, inner.y, lay::slider);
        slider_cell(r0.first, "as|confidence", "Model confidence", settings.confidence_percent, 1, 99, "%");
        slider_cell(r0.second, "as|aimradius", "Aim radius (0 = off)", settings.aim_radius, 0, 1200, " px");
        float row_y = inner.y + lay::slider;
        toggle_cell("as|lock", "Keep a stable tracked target", settings.lock_target, Rect{inner.x, row_y, inner.w, lay::toggle});
        row_y += lay::toggle;
        toggle_cell("as|training", "Include training-target classes", settings.include_training_targets, Rect{inner.x, row_y, inner.w, lay::toggle});
        row_y += lay::toggle;
        toggle_cell("as|head", "Prefer a head point when present", settings.prefer_head_point, Rect{inner.x, row_y, inner.w, lay::toggle});
        y = card.bottom() + lay::card_gap;
    }

    // -- Cursor response
    {
        const Rect card{content.x, y, content.w, cursor_h};
        jew::card(ui, card);
        jew::section_header(ui, Rect{card.x + 18.0F, card.y + 12.0F, card.w - 36.0F, 24.0F}, "Cursor response",
                            "how movement is smoothed while the key is held");
        const Rect inner{card.x + 18.0F, card.y + lay::section_header, card.w - 36.0F, 0.0F};
        const Pair r0 = columns(inner, inner.y, lay::slider);
        percent_cell(r0.first, "as|sensitivity", "Cursor response", settings.sensitivity, 1, 200);
        percent_cell(r0.second, "as|smoothing", "Smoothing", settings.smoothing, 5, 100);
        const Pair r1 = columns(inner, inner.y + lay::slider, lay::slider);
        percent_cell(r1.first, "as|bodyoffset", "Body point offset", settings.body_point_offset, 0, 100);
        int prediction_ms = static_cast<int>(std::lround(settings.prediction_seconds * 1000.0));
        float prediction_fraction = static_cast<float>(prediction_ms) / 500.0F;
        if (jew::slider_row(ui, "as|prediction", r1.second, "Prediction", std::to_string(prediction_ms) + " ms",
                            prediction_fraction, 1.0F / 500.0F)) {
            prediction_ms = std::clamp(static_cast<int>(std::lround(prediction_fraction * 500.0F)), 0, 500);
            settings.prediction_seconds = static_cast<double>(prediction_ms) / 1000.0;
            commit();
        }
        y = card.bottom() + lay::card_gap;
    }

    // -- Keys
    {
        const Rect card{content.x, y, content.w, keys_h};
        jew::card(ui, card);
        jew::section_header(ui, Rect{card.x + 18.0F, card.y + 12.0F, card.w - 36.0F, 24.0F}, "Keys",
                            "hold to assist, tap to pause");
        const Rect inner{card.x + 18.0F, card.y + lay::section_header, card.w - 36.0F, 0.0F};
        jew::dropdown_row(ui, "as|actkey", Rect{inner.x, inner.y, inner.w, lay::combo}, "Activation key",
                          key_items(), key_index(settings.activation_key), [&app](int choice) {
                              if (choice < 0 || static_cast<std::size_t>(choice) >= kKeyCodes.size()) return;
                              app.detection_settings.activation_key = kKeyCodes[static_cast<std::size_t>(choice)];
                              mark_assist_dirty(app);
                              apply_assist_settings(app);
                          });
        jew::dropdown_row(ui, "as|pausekey", Rect{inner.x, inner.y + lay::combo, inner.w, lay::combo}, "Pause key",
                          key_items(), key_index(settings.pause_key), [&app](int choice) {
                              if (choice < 0 || static_cast<std::size_t>(choice) >= kKeyCodes.size()) return;
                              app.detection_settings.pause_key = kKeyCodes[static_cast<std::size_t>(choice)];
                              mark_assist_dirty(app);
                              apply_assist_settings(app);
                          });
        y = card.bottom() + lay::card_gap;
    }

    // -- Overlay & crosshair
    {
        const Rect card{content.x, y, content.w, overlay_h};
        jew::card(ui, card);
        jew::section_header(ui, Rect{card.x + 18.0F, card.y + 12.0F, card.w - 36.0F, 24.0F}, "Overlay & crosshair",
                            "what the visible overlay draws");
        const Rect inner{card.x + 18.0F, card.y + lay::section_header, card.w - 36.0F, 0.0F};
        struct Flag {
            const char* id;
            const char* label;
            bool* value;
        };
        const Flag flags[9]{
            {"as|showoverlay", "Show transparent overlay", &settings.show_overlay},
            {"as|showborder", "Capture-region border", &settings.show_capture_border},
            {"as|showboxes", "Detection boxes", &settings.show_boxes},
            {"as|showlabels", "Class labels", &settings.show_labels},
            {"as|showconfidence", "Confidence values", &settings.show_confidence},
            {"as|showtargetline", "Selected-target line", &settings.show_target_line},
            {"as|showprediction", "Prediction line", &settings.show_prediction_line},
            {"as|showaimradius", "Aim-radius ring", &settings.show_aim_radius},
            {"as|showcrosshair", "Center crosshair", &settings.show_crosshair},
        };
        const float col_w = (inner.w - 24.0F) * 0.5F;
        for (int index = 0; index < 9; ++index) {
            const int column = index % 2;
            const int row = index / 2;
            const Rect cell{inner.x + static_cast<float>(column) * (col_w + 24.0F),
                            inner.y + static_cast<float>(row) * lay::toggle, col_w, lay::toggle};
            toggle_cell(flags[index].id, flags[index].label, *flags[index].value, cell);
        }
        const float sliders_y = inner.y + 5.0F * lay::toggle;
        const float third_w = (inner.w - 2.0F * 30.0F) / 3.0F;
        const Rect cell0{inner.x, sliders_y, third_w, lay::slider};
        const Rect cell1{inner.x + third_w + 30.0F, sliders_y, third_w, lay::slider};
        const Rect cell2{inner.x + 2.0F * (third_w + 30.0F), sliders_y, third_w, lay::slider};
        slider_cell(cell0, "as|xhairsize", "Crosshair size", settings.crosshair_size, 3, 80, " px");
        slider_cell(cell1, "as|xhairwidth", "Crosshair width", settings.crosshair_width, 1, 8, " px");
        int period_tenths = static_cast<int>(std::lround(settings.crosshair_period * 10.0));
        float period_fraction = static_cast<float>(period_tenths) / 200.0F;
        const std::string period_text = period_tenths == 0 ? "Still" : jew::trim_number(period_tenths / 10.0, 1) + " s";
        if (jew::slider_row(ui, "as|xhairperiod", cell2, "Spin period", period_text, period_fraction,
                            1.0F / 200.0F)) {
            period_tenths = std::clamp(static_cast<int>(std::lround(period_fraction * 200.0F)), 0, 200);
            settings.crosshair_period = static_cast<double>(period_tenths) / 10.0;
            commit();
        }
        const Rect colour_row{inner.x, sliders_y + lay::slider, inner.w, 54.0F};
        jew::dropdown_row(ui, "as|xhaircolor", colour_row, "Crosshair colour", color_items(),
                          color_index_for(settings.crosshair_color), [&app](int choice) {
                              if (choice >= 0 && static_cast<std::size_t>(choice) < kColorValues.size()) {
                                  app.detection_settings.crosshair_color = kColorValues[static_cast<std::size_t>(choice)];
                                  mark_assist_dirty(app);
                                  apply_assist_settings(app);
                              } else {
                                  app.pending_colour = 1;
                              }
                          });
        const Color swatch = parse_hex_color(settings.crosshair_color);
        canvas.fill_circle(colour_row.x + 128.0F, colour_row.cy(), 5.0F, swatch);
        canvas.stroke_circle(colour_row.x + 128.0F, colour_row.cy(), 5.0F, jew::with_alpha(jew::palette::text, 70), 1.0F);
    }
    }

    const int action = draw_sticky_footer(ui, body, app.assist_dirty, "assistsave", "Save & apply");
    if (action == 1) {
        ask_confirm(app, "Restore assist defaults?",
                    "Every assist setting returns to its built-in default. Current edits are replaced.",
                    "Restore defaults", app.assist_dirty, [&app]() {
                        app.detection_settings = aimtrainer::DetectionSettings{};
                        apply_assist_settings(app);
                        mark_assist_dirty(app);
                        report(app, "Assist settings restored to defaults. Save to keep them.", 2);
                    });
    } else if (action == 2) {
        save_assist(app);
    }
}

void draw_page_assist_profiles(App& app, jew::Ui& ui, const Rect& body) {
    jew::Canvas& canvas = ui.canvas();
    const float left_w = std::clamp(body.w * 0.44F, 250.0F, 420.0F);
    const Rect left{body.x, body.y, left_w, body.h};
    const Rect right{body.x + left_w + 14.0F, body.y, body.w - left_w - 14.0F, body.h};
    jew::card(ui, left);
    jew::card(ui, right);

    jew::section_header(ui, Rect{left.x + 18.0F, left.y + 12.0F, left.w - 36.0F, 24.0F}, "Saved profiles",
                        std::to_string(app.assist_profiles.size()) + " stored");
    const Rect list_area{left.x + 8.0F, left.y + lay::section_header, left.w - 16.0F, left.h - lay::section_header - 10.0F};
    if (app.assist_profiles.empty()) {
        canvas.icon(Icon::layers, Rect{list_area.cx() - 14.0F, list_area.y + 52.0F, 28.0F, 28.0F},
                    jew::palette::dim, 1.5F);
        canvas.text(Rect{list_area.x + 16.0F, list_area.y + 92.0F, list_area.w - 32.0F, 20.0F}, "No assist profiles yet",
                    FontRole::text, jew::type::body, jew::type::medium, jew::palette::text_soft, Align::center);
        canvas.text_wrapped(Rect{list_area.x + 30.0F, list_area.y + 116.0F, list_area.w - 60.0F, 44.0F},
                            "Name a configuration on the right and choose Save as to keep it here.",
                            FontRole::text, jew::type::helper, jew::type::regular, jew::palette::dim);
    } else {
        const float list_h = std::max(list_area.h, static_cast<float>(app.assist_profiles.size()) * 44.0F + 8.0F);
        jew::ScrollArea list_scroll(ui, "assistprofiles|list", list_area,
                                    app.scrolls[static_cast<int>(Page::AssistProfiles)], list_h);
        const Rect content = list_scroll.content();
        float row_y = content.y + 4.0F;
        for (std::size_t index = 0; index < app.assist_profiles.size(); ++index) {
            const std::string& name = app.assist_profiles[index];
            const bool selected = name == app.assist_profile_selected;
            if (profile_row(ui, "assistprofile|row" + std::to_string(index),
                            Rect{content.x, row_y, content.w, 40.0F}, name, selected)) {
                app.assist_profile_selected = name;
                field(app, "assist.profile.name") = name;
            }
            row_y += 44.0F;
        }
    }

    jew::section_header(ui, Rect{right.x + 18.0F, right.y + 12.0F, right.w - 36.0F, 24.0F}, "Store or apply",
                        "assist_profiles");
    const Rect inner{right.x + 18.0F, right.y + lay::section_header + 8.0F, right.w - 36.0F, 0.0F};
    canvas.text(Rect{inner.x, inner.y, inner.w, 18.0F}, "Profile name", FontRole::text, jew::type::meta,
                jew::type::semibold, jew::palette::dim);
    std::string& name = field(app, "assist.profile.name");
    static_cast<void>(jew::text_field(ui, "assistprofile|name", Rect{inner.x, inner.y + 22.0F, std::min(inner.w, 330.0F), 36.0F},
                                      name, "Name this configuration", false));
    float button_y = inner.y + 72.0F;
    const float button_w = std::min(inner.w, 200.0F);
    const bool has_selection = !app.assist_profile_selected.empty();
    if (jew::button(ui, "assistprofile|saveas", Rect{inner.x, button_y, button_w, 38.0F}, "Save as", ButtonKind::primary)) {
        assist_profile_save_as(app);
    }
    button_y += 46.0F;
    if (jew::button(ui, "assistprofile|load", Rect{inner.x, button_y, button_w, 38.0F}, "Load selected", ButtonKind::secondary, has_selection)) {
        assist_profile_load(app);
    }
    button_y += 46.0F;
    if (jew::button(ui, "assistprofile|rename", Rect{inner.x, button_y, button_w, 38.0F}, "Rename selected", ButtonKind::secondary, has_selection)) {
        assist_profile_rename(app);
    }
    button_y += 46.0F;
    if (jew::button(ui, "assistprofile|delete", Rect{inner.x, button_y, button_w, 38.0F}, "Delete selected", ButtonKind::danger, has_selection)) {
        assist_profile_delete(app);
    }
    button_y += 58.0F;
    canvas.text_wrapped(Rect{inner.x, button_y, inner.w, 72.0F},
                        "A profile keeps capture region, target selection, cursor response, keys and overlay settings together. Selecting a profile copies its name into the field above; loading asks before replacing unsaved edits.",
                        FontRole::text, jew::type::helper, jew::type::regular, jew::palette::dim);
}

void draw_page_dashboard(App& app, jew::Ui& ui, const Rect& body) {
    jew::Canvas& canvas = ui.canvas();
    const auto& stats = app.session.stats();
    const float total = 112.0F + lay::card_gap + 104.0F + lay::card_gap + 212.0F + 12.0F;
    jew::ScrollArea scroll(ui, "dashboard|scroll", body, app.scrolls[static_cast<int>(Page::Dashboard)], total);
    const Rect content = scroll.content();
    float y = content.y;

    const float card_w = (content.w - 2.0F * 14.0F) / 3.0F;
    struct Stat {
        const char* label;
        std::string value;
        const char* note;
        Color tone;
    };
    const Stat cards[3]{
        {"Hits", std::to_string(stats.hits), "targets struck this session", jew::palette::mint},
        {"Accuracy", jew::format_float(static_cast<float>(stats.accuracy_percent()), 0) + "%", "of all clicks placed", jew::palette::violet},
        {"Best streak", std::to_string(stats.best_streak), "consecutive hits in a row", jew::palette::amber},
    };
    for (int index = 0; index < 3; ++index) {
        const Rect card{content.x + static_cast<float>(index) * (card_w + 14.0F), y, card_w, 112.0F};
        jew::card(ui, card);
        canvas.fill_circle(card.x + 20.0F, card.y + 24.0F, 3.2F, cards[index].tone);
        canvas.text(Rect{card.x + 32.0F, card.y + 14.0F, card.w - 44.0F, 20.0F}, cards[index].label, FontRole::text,
                    jew::type::meta, jew::type::semibold, jew::palette::muted);
        canvas.text(Rect{card.x + 18.0F, card.y + 42.0F, card.w - 36.0F, 36.0F}, cards[index].value, FontRole::display,
                    28.0F, jew::type::semibold, jew::palette::text);
        canvas.text(Rect{card.x + 18.0F, card.y + 82.0F, card.w - 36.0F, 18.0F}, cards[index].note, FontRole::text,
                    jew::type::helper, jew::type::regular, jew::palette::dim);
    }
    y += 112.0F + lay::card_gap;

    {
        const Rect card{content.x, y, content.w, 104.0F};
        jew::card(ui, card);
        std::string headline;
        std::string detail;
        if (stats.active) {
            headline = "Session in progress";
            const int remaining = std::max(0, app.settings.duration_seconds - static_cast<int>(stats.elapsed_seconds));
            detail = std::to_string(remaining) + " seconds remaining. Click the targets in the practice range.";
        } else if (stats.shots() > 0) {
            headline = "Last session complete";
            detail = "Start again when you are ready; every session counts from zero.";
        } else {
            headline = "Ready when you are";
            detail = "A session uses your normal mouse. Nothing runs in the background.";
        }
        canvas.text(Rect{card.x + 20.0F, card.y + 18.0F, card.w - 40.0F, 26.0F}, headline, FontRole::display, 17.0F,
                    jew::type::semibold, jew::palette::text);
        canvas.text(Rect{card.x + 20.0F, card.y + 46.0F, card.w - 40.0F, 20.0F}, detail, FontRole::text,
                    jew::type::body, jew::type::regular, jew::palette::muted);
        const Rect track{card.x + 20.0F, card.y + 78.0F, card.w - 40.0F, 6.0F};
        canvas.fill_rounded(track, 3.0F, jew::palette::control);
        const float duration = static_cast<float>(std::max(1, app.settings.duration_seconds));
        const float elapsed = stats.active ? std::clamp(static_cast<float>(stats.elapsed_seconds) / duration, 0.0F, 1.0F)
                                           : (stats.shots() > 0 ? 1.0F : 0.0F);
        if (elapsed > 0.005F) {
            canvas.fill_rounded_gradient(Rect{track.x, track.y, std::max(6.0F, track.w * elapsed), track.h}, 3.0F,
                                         jew::palette::violet, jew::palette::periwinkle, false);
        }
    }
    y += 104.0F + lay::card_gap;

    {
        const Rect card{content.x, y, content.w, 212.0F};
        jew::card(ui, card);
        jew::section_header(ui, Rect{card.x + 18.0F, card.y + 12.0F, card.w - 36.0F, 24.0F}, "Recent activity",
                            "this run");
        if (app.activity.empty()) {
            canvas.text(Rect{card.x + 20.0F, card.y + 62.0F, card.w - 40.0F, 20.0F},
                        "Detection events, saved settings and profile changes will appear here.",
                        FontRole::text, jew::type::body, jew::type::regular, jew::palette::dim);
        } else {
            float row_y = card.y + 46.0F;
            int shown = 0;
            for (const auto& entry : app.activity) {
                if (shown >= 6) break;
                canvas.fill_circle(card.x + 24.0F, row_y + 11.0F, 3.0F, tone_color(entry.tone));
                canvas.text(Rect{card.x + 38.0F, row_y, card.w - 140.0F, 22.0F}, entry.text, FontRole::text,
                            jew::type::body, jew::type::regular, jew::palette::text_soft);
                canvas.text(Rect{card.right() - 110.0F, row_y, 92.0F, 22.0F}, relative_time(entry.at),
                            FontRole::text, jew::type::meta, jew::type::regular, jew::palette::dim, Align::right);
                row_y += 27.0F;
                ++shown;
            }
        }
    }
}

void draw_page_practice(App& app, jew::Ui& ui, const Rect& body) {
    jew::Canvas& canvas = ui.canvas();
    const auto& stats = app.session.stats();
    const Rect strip{body.x, body.y, body.w, 64.0F};
    jew::card(ui, strip);
    const float cell_w = strip.w / 5.0F;
    const int remaining = std::max(0, app.settings.duration_seconds - static_cast<int>(stats.elapsed_seconds));
    struct Cell {
        const char* label;
        std::string value;
    };
    const Cell cells[5]{
        {"Hits", std::to_string(stats.hits)},
        {"Misses", std::to_string(stats.misses)},
        {"Accuracy", jew::format_float(static_cast<float>(stats.accuracy_percent()), 0) + "%"},
        {"Best streak", std::to_string(stats.best_streak)},
        {"Time left", stats.active ? std::to_string(remaining) + " s" : std::string("\u2014")},
    };
    for (int index = 0; index < 5; ++index) {
        const float cell_x = strip.x + static_cast<float>(index) * cell_w;
        if (index > 0) canvas.hairline_v(cell_x, strip.y + 14.0F, strip.bottom() - 14.0F, jew::palette::hairline);
        canvas.text(Rect{cell_x + 18.0F, strip.y + 10.0F, cell_w - 26.0F, 16.0F}, cells[index].label, FontRole::text,
                    jew::type::meta, jew::type::medium, jew::palette::dim);
        canvas.text(Rect{cell_x + 18.0F, strip.y + 27.0F, cell_w - 26.0F, 28.0F}, cells[index].value, FontRole::display,
                    20.0F, jew::type::semibold, jew::palette::text);
    }
    const Rect area{body.x, strip.bottom() + 14.0F, body.w, std::max(140.0F, body.bottom() - strip.bottom() - 14.0F)};
    draw_practice_canvas(app, ui, area);
}

void draw_page_practice_settings(App& app, jew::Ui& ui, const Rect& body) {
    jew::Canvas& canvas = ui.canvas();
    auto& settings = app.settings;
    const float targets_h = lay::section_header + 2.0F * lay::slider + lay::card_pad;
    const float render_h = lay::section_header + lay::slider + 2.0F * lay::toggle + lay::card_pad;
    const float crosshair_h = lay::section_header + lay::slider + 54.0F + lay::card_pad;
    const float total = targets_h + render_h + crosshair_h + 2.0F * lay::card_gap + 10.0F;

    const auto commit = [&app]() {
        mark_practice_dirty(app);
        apply_practice_settings(app);
    };
    const auto slider_cell = [&](const Rect& cell, const std::string& id, const std::string& label, int& value,
                                 int lo, int hi, const std::string& suffix, const char* zero_text) {
        const float span = static_cast<float>(std::max(1, hi - lo));
        float fraction = (static_cast<float>(value) - lo) / span;
        const std::string text = (value == 0 && zero_text != nullptr) ? std::string(zero_text)
                                                                       : std::to_string(value) + suffix;
        if (jew::slider_row(ui, id, cell, label, text, fraction, 1.0F / span)) {
            value = std::clamp(lo + static_cast<int>(std::lround(fraction * span)), lo, hi);
            commit();
        }
    };
    const auto toggle_cell = [&](const std::string& id, const std::string& label, bool& value, const Rect& cell) {
        if (jew::toggle_row(ui, id, cell, label, "", value)) commit();
    };

    {
        const Rect view{body.x, body.y, body.w, body.h - 64.0F};
        jew::ScrollArea scroll(ui, "practicesettings|scroll", view, app.scrolls[static_cast<int>(Page::PracticeSettings)], total);
        const Rect content = scroll.content();
        float y = content.y;

    {
        const Rect card{content.x, y, content.w, targets_h};
        jew::card(ui, card);
        jew::section_header(ui, Rect{card.x + 18.0F, card.y + 12.0F, card.w - 36.0F, 24.0F}, "Targets",
                            "how the range is populated");
        const Rect inner{card.x + 18.0F, card.y + lay::section_header, card.w - 36.0F, 0.0F};
        const Pair r0 = columns(inner, inner.y, lay::slider);
        slider_cell(r0.first, "ps|radius", "Target size", settings.target_radius, 8, 60, " px", nullptr);
        slider_cell(r0.second, "ps|speed", "Target speed", settings.target_speed, 20, 700, " px/s", nullptr);
        const Pair r1 = columns(inner, inner.y + lay::slider, lay::slider);
        slider_cell(r1.first, "ps|count", "Targets at once", settings.target_count, 1, 12, "", nullptr);
        slider_cell(r1.second, "ps|duration", "Session length", settings.duration_seconds, 15, 300, " s", nullptr);
        y = card.bottom() + lay::card_gap;
    }

    {
        const Rect card{content.x, y, content.w, render_h};
        jew::card(ui, card);
        jew::section_header(ui, Rect{card.x + 18.0F, card.y + 12.0F, card.w - 36.0F, 24.0F}, "Range & render",
                            "pacing and highlights");
        const Rect inner{card.x + 18.0F, card.y + lay::section_header, card.w - 36.0F, 0.0F};
        const Pair r0 = columns(inner, inner.y, lay::slider);
        slider_cell(r0.first, "ps|fpscap", "Render cap", settings.fps_cap, 0, 240, " fps", "Uncapped");
        slider_cell(r0.second, "ps|aimradius", "Aim-radius highlight", settings.aim_radius, 0, 600, " px", "Off");
        const float col_w = (inner.w - 24.0F) * 0.5F;
        const float tiles_y = inner.y + lay::slider;
        toggle_cell("ps|crosshair", "Show spinning star crosshair", settings.show_crosshair, Rect{inner.x, tiles_y, col_w, lay::toggle});
        toggle_cell("ps|ring", "Show aim-radius ring", settings.show_aim_radius, Rect{inner.x + col_w + 24.0F, tiles_y, col_w, lay::toggle});
        toggle_cell("ps|labels", "Show target labels", settings.show_labels, Rect{inner.x, tiles_y + lay::toggle, col_w, lay::toggle});
        toggle_cell("ps|trails", "Show target motion trails", settings.show_trails, Rect{inner.x + col_w + 24.0F, tiles_y + lay::toggle, col_w, lay::toggle});
        y = card.bottom() + lay::card_gap;
    }

    {
        const Rect card{content.x, y, content.w, crosshair_h};
        jew::card(ui, card);
        jew::section_header(ui, Rect{card.x + 18.0F, card.y + 12.0F, card.w - 36.0F, 24.0F}, "Crosshair",
                            "appearance of the spinning star");
        const Rect inner{card.x + 18.0F, card.y + lay::section_header, card.w - 36.0F, 0.0F};
        const float third_w = (inner.w - 2.0F * 30.0F) / 3.0F;
        const Rect cell0{inner.x, inner.y, third_w, lay::slider};
        const Rect cell1{inner.x + third_w + 30.0F, inner.y, third_w, lay::slider};
        const Rect cell2{inner.x + 2.0F * (third_w + 30.0F), inner.y, third_w, lay::slider};
        slider_cell(cell0, "ps|xhairsize", "Star size", settings.crosshair_size, 4, 50, " px", nullptr);
        slider_cell(cell1, "ps|xhairwidth", "Line width", settings.crosshair_width, 1, 8, " px", nullptr);
        int spin = static_cast<int>(std::lround(settings.crosshair_speed));
        float spin_fraction = static_cast<float>(spin) / 20.0F;
        const std::string spin_text = spin == 0 ? "Still" : std::to_string(spin) + " s";
        if (jew::slider_row(ui, "ps|xhairspin", cell2, "Spin period", spin_text, spin_fraction, 1.0F / 20.0F)) {
            spin = std::clamp(static_cast<int>(std::lround(spin_fraction * 20.0F)), 0, 20);
            settings.crosshair_speed = static_cast<double>(spin);
            commit();
        }
        const Rect colour_row{inner.x, inner.y + lay::slider, inner.w, 54.0F};
        jew::dropdown_row(ui, "ps|xhaircolor", colour_row, "Star colour", color_items(),
                          color_index_for(settings.crosshair_color), [&app](int choice) {
                              if (choice >= 0 && static_cast<std::size_t>(choice) < kColorValues.size()) {
                                  app.settings.crosshair_color = kColorValues[static_cast<std::size_t>(choice)];
                                  mark_practice_dirty(app);
                                  apply_practice_settings(app);
                              } else {
                                  app.pending_colour = 2;
                              }
                          });
        const Color swatch = parse_hex_color(settings.crosshair_color);
        canvas.fill_circle(colour_row.x + 108.0F, colour_row.cy(), 5.0F, swatch);
        canvas.stroke_circle(colour_row.x + 108.0F, colour_row.cy(), 5.0F, jew::with_alpha(jew::palette::text, 70), 1.0F);
    }
    }

    const int action = draw_sticky_footer(ui, body, app.practice_dirty, "practicesave", "Save changes");
    if (action == 1) {
        ask_confirm(app, "Restore practice defaults?",
                    "Every practice setting returns to its built-in default. Current edits are replaced.",
                    "Restore defaults", app.practice_dirty, [&app]() {
                        app.settings = aimtrainer::Settings{};
                        apply_practice_settings(app);
                        mark_practice_dirty(app);
                        report(app, "Practice settings restored to defaults. Save to keep them.", 2);
                    });
    } else if (action == 2) {
        save_practice(app);
    }
}

void draw_page_practice_profiles(App& app, jew::Ui& ui, const Rect& body) {
    jew::Canvas& canvas = ui.canvas();
    const float left_w = std::clamp(body.w * 0.44F, 250.0F, 420.0F);
    const Rect left{body.x, body.y, left_w, body.h};
    const Rect right{body.x + left_w + 14.0F, body.y, body.w - left_w - 14.0F, body.h};
    jew::card(ui, left);
    jew::card(ui, right);

    jew::section_header(ui, Rect{left.x + 18.0F, left.y + 12.0F, left.w - 36.0F, 24.0F}, "Saved profiles",
                        std::to_string(app.practice_profiles.size()) + " stored");
    const Rect list_area{left.x + 8.0F, left.y + lay::section_header, left.w - 16.0F, left.h - lay::section_header - 10.0F};
    if (app.practice_profiles.empty()) {
        canvas.icon(Icon::layers, Rect{list_area.cx() - 14.0F, list_area.y + 52.0F, 28.0F, 28.0F},
                    jew::palette::dim, 1.5F);
        canvas.text(Rect{list_area.x + 16.0F, list_area.y + 92.0F, list_area.w - 32.0F, 20.0F}, "No practice profiles yet",
                    FontRole::text, jew::type::body, jew::type::medium, jew::palette::text_soft, Align::center);
        canvas.text_wrapped(Rect{list_area.x + 30.0F, list_area.y + 116.0F, list_area.w - 60.0F, 44.0F},
                            "Name a configuration on the right and choose Save as to keep it here.",
                            FontRole::text, jew::type::helper, jew::type::regular, jew::palette::dim);
    } else {
        const float list_h = std::max(list_area.h, static_cast<float>(app.practice_profiles.size()) * 44.0F + 8.0F);
        jew::ScrollArea list_scroll(ui, "practiceprofiles|list", list_area,
                                    app.scrolls[static_cast<int>(Page::PracticeProfiles)], list_h);
        const Rect content = list_scroll.content();
        float row_y = content.y + 4.0F;
        for (std::size_t index = 0; index < app.practice_profiles.size(); ++index) {
            const std::string& name = app.practice_profiles[index];
            const bool selected = name == app.practice_profile_selected;
            if (profile_row(ui, "practiceprofile|row" + std::to_string(index),
                            Rect{content.x, row_y, content.w, 40.0F}, name, selected)) {
                app.practice_profile_selected = name;
                field(app, "practice.profile.name") = name;
            }
            row_y += 44.0F;
        }
    }

    jew::section_header(ui, Rect{right.x + 18.0F, right.y + 12.0F, right.w - 36.0F, 24.0F}, "Store or apply",
                        "profiles");
    const Rect inner{right.x + 18.0F, right.y + lay::section_header + 8.0F, right.w - 36.0F, 0.0F};
    canvas.text(Rect{inner.x, inner.y, inner.w, 18.0F}, "Profile name", FontRole::text, jew::type::meta,
                jew::type::semibold, jew::palette::dim);
    std::string& name = field(app, "practice.profile.name");
    static_cast<void>(jew::text_field(ui, "practiceprofile|name", Rect{inner.x, inner.y + 22.0F, std::min(inner.w, 330.0F), 36.0F},
                                      name, "Name this configuration", false));
    float button_y = inner.y + 72.0F;
    const float button_w = std::min(inner.w, 200.0F);
    const bool has_selection = !app.practice_profile_selected.empty();
    if (jew::button(ui, "practiceprofile|saveas", Rect{inner.x, button_y, button_w, 38.0F}, "Save as", ButtonKind::primary)) {
        practice_profile_save_as(app);
    }
    button_y += 46.0F;
    if (jew::button(ui, "practiceprofile|load", Rect{inner.x, button_y, button_w, 38.0F}, "Load selected", ButtonKind::secondary, has_selection)) {
        practice_profile_load(app);
    }
    button_y += 46.0F;
    if (jew::button(ui, "practiceprofile|duplicate", Rect{inner.x, button_y, button_w, 38.0F}, "Duplicate selected", ButtonKind::secondary, has_selection)) {
        practice_profile_duplicate(app);
    }
    button_y += 46.0F;
    if (jew::button(ui, "practiceprofile|rename", Rect{inner.x, button_y, button_w, 38.0F}, "Rename selected", ButtonKind::secondary, has_selection)) {
        practice_profile_rename(app);
    }
    button_y += 46.0F;
    if (jew::button(ui, "practiceprofile|delete", Rect{inner.x, button_y, button_w, 38.0F}, "Delete selected", ButtonKind::danger, has_selection)) {
        practice_profile_delete(app);
    }
    button_y += 58.0F;
    canvas.text_wrapped(Rect{inner.x, button_y, inner.w, 96.0F},
                        "Practice profiles store targets, session length, render cap and crosshair appearance. Duplicating copies the selected profile under the name in the field above; loading asks before replacing unsaved edits.",
                        FontRole::text, jew::type::helper, jew::type::regular, jew::palette::dim);
}

void draw_page_diagnostics(App& app, jew::Ui& ui, const Rect& body) {
    jew::Canvas& canvas = ui.canvas();
    const Rect card{body.x, body.y, body.w, body.h};
    jew::card(ui, card);
    jew::section_header(ui, Rect{card.x + 18.0F, card.y + 12.0F, card.w - 36.0F, 24.0F}, "Diagnostic report",
                        app.diagnostics_report.empty() ? "not run yet" : "also written to diagnostics.log");
    const Rect area{card.x + 8.0F, card.y + lay::section_header, card.w - 16.0F, card.h - lay::section_header - 10.0F};
    if (app.diagnostics_report.empty()) {
        canvas.icon(Icon::pulse, Rect{area.cx() - 16.0F, area.y + 48.0F, 32.0F, 32.0F}, jew::palette::dim, 1.5F);
        canvas.text(Rect{area.x + 20.0F, area.y + 92.0F, area.w - 40.0F, 22.0F}, "No report yet", FontRole::text, 16.0F,
                    jew::type::semibold, jew::palette::text_soft, Align::center);
        canvas.text(Rect{area.x + 20.0F, area.y + 118.0F, area.w - 40.0F, 20.0F},
                    "Checks settings, profile storage, target scoring and CPU inference on this machine.",
                    FontRole::text, jew::type::body, jew::type::regular, jew::palette::muted, Align::center);
        const Rect run{area.cx() - 90.0F, area.y + 152.0F, 180.0F, 40.0F};
        if (jew::action_button(ui, "diag|run-empty", run, Icon::pulse, "Run diagnostics", ButtonKind::primary)) {
            run_diagnostics_action(app);
        }
        return;
    }

    std::vector<std::string> lines;
    std::string current;
    for (const char ch : app.diagnostics_report) {
        if (ch == '\n') {
            lines.push_back(current);
            current.clear();
        } else if (ch != '\r') {
            current.push_back(ch);
        }
    }
    if (!current.empty()) lines.push_back(current);

    const float line_h = 19.0F;
    const float content_h = std::max(area.h, static_cast<float>(lines.size()) * line_h + 20.0F);
    jew::ScrollArea scroll(ui, "diagnostics|scroll", area, app.scrolls[static_cast<int>(Page::Diagnostics)], content_h);
    const Rect content = scroll.content();
    float line_y = content.y + 6.0F;
    for (const auto& line : lines) {
        Color color = jew::palette::text_soft;
        if (line.rfind("PASS", 0) == 0) color = jew::palette::mint;
        else if (line.rfind("FAIL", 0) == 0) color = jew::palette::rose;
        else if (line.rfind("WARN", 0) == 0) color = jew::palette::amber;
        else if (line.rfind("INFO", 0) == 0) color = jew::palette::muted;
        else if (line.rfind("Model-backed", 0) == 0 || line.rfind("Aim Trainer diagnostics", 0) == 0) {
            color = jew::palette::text;
        }
        if (!line.empty()) {
            canvas.text(Rect{content.x + 12.0F, line_y, content.w - 24.0F, line_h}, line, FontRole::mono, 12.0F,
                        jew::type::regular, color);
        }
        line_y += line_h;
    }
}

// ---------------------------------------------------------------------------
// Page header actions and the frame
// ---------------------------------------------------------------------------

void draw_header_actions(App& app, jew::Ui& ui, const Rect& header) {
    const float height = 38.0F;
    const float y = header.y + 6.0F;
    float right = header.right();
    const auto place = [&](float width) {
        right -= width;
        const Rect slot{right, y, width, height};
        right -= 10.0F;
        return slot;
    };
    switch (app.page) {
    case Page::Dashboard:
        if (jew::action_button(ui, "hdr|start", place(172.0F), Icon::play, "Start practice", ButtonKind::primary)) {
            start_practice(app);
        }
        break;
    case Page::Practice: {
        const bool active = app.session.stats().active;
        if (jew::button(ui, "hdr|stop", place(88.0F), "Stop", ButtonKind::secondary,
                        active || app.session.stats().shots() > 0)) {
            stop_practice(app);
        }
        if (jew::action_button(ui, "hdr|start", place(active ? 180.0F : 158.0F), Icon::play,
                               active ? "Restart session" : "Start session", ButtonKind::primary)) {
            start_practice(app);
        }
        break;
    }
    case Page::Diagnostics:
        if (jew::action_button(ui, "hdr|copy", place(142.0F), Icon::copy, "Copy report", ButtonKind::secondary,
                               !app.diagnostics_report.empty())) {
            copy_to_clipboard(app, app.diagnostics_report);
            report(app, "Report copied to the clipboard", 1);
        }
        if (jew::action_button(ui, "hdr|run", place(164.0F), Icon::pulse, "Run diagnostics", ButtonKind::primary)) {
            run_diagnostics_action(app);
        }
        break;
    default:
        break;
    }
}

void render_frame(App& app, HDC target) {
    if (app.client_width <= 0 || app.client_height <= 0) return;
    if (!app.canvas.begin(target, app.client_width, app.client_height, app.scale)) return;
    jew::Canvas& canvas = app.canvas;
    jew::Input& in = app.input;
    in.dt = app.dt;
    app.ui_state.has_modal = false;
    app.ui_state.editing = false;
    app.ui_state.cursor = jew::CursorShape::arrow;
    app.ui_state.tooltip_pending.clear();
    jew::pending_popup() = jew::PopupRequest{};
    app.ui_state.caret_seconds = static_cast<float>(jew::ui_now_seconds());
    app.status = app.runtime.status();

    const float lw = static_cast<float>(app.client_width) / app.scale;
    const float lh = static_cast<float>(app.client_height) / app.scale;
    jew::Ui ui(canvas, in, app.ui_state);

    const bool blocked = app.confirm.on_confirm != nullptr || app.notifications_open;
    if (blocked) {
        ui.push_modal(Rect{0.0F, 0.0F, lw, lh});
        app.ui_state.focus.clear();
    }

    canvas.fill(Rect{0.0F, 0.0F, lw, lh}, jew::palette::ink);
    draw_rail(app, ui, lw, lh);
    draw_sidebar(app, ui, lh);
    draw_topbar(app, ui, lw);

    const Rect main = main_area(app);
    canvas.push_clip(main);
    const float transition = ease_out(static_cast<float>((jew::ui_now_seconds() - app.page_changed_at) / 0.26));
    canvas.text(Rect{main.x, main.y + 2.0F, std::max(120.0F, main.w - 340.0F), 32.0F}, page_title(app.page),
                FontRole::display, jew::type::page_title, jew::type::semibold, jew::palette::text);
    canvas.text(Rect{main.x, main.y + 38.0F, std::max(120.0F, main.w - 340.0F), 18.0F}, page_description(app.page),
                FontRole::text, jew::type::body, jew::type::regular, jew::palette::muted);
    draw_header_actions(app, ui, Rect{main.x + main.w - 420.0F, main.y + 2.0F, 420.0F, 42.0F});
    const float slide = (1.0F - transition) * 10.0F;
    const Rect body{main.x, main.y + lay::page_header + slide, main.w, main.h - lay::page_header};
    switch (app.page) {
    case Page::Assist: draw_page_assist(app, ui, body); break;
    case Page::AssistSettings: draw_page_assist_settings(app, ui, body); break;
    case Page::AssistProfiles: draw_page_assist_profiles(app, ui, body); break;
    case Page::Dashboard: draw_page_dashboard(app, ui, body); break;
    case Page::Practice: draw_page_practice(app, ui, body); break;
    case Page::PracticeSettings: draw_page_practice_settings(app, ui, body); break;
    case Page::PracticeProfiles: draw_page_practice_profiles(app, ui, body); break;
    case Page::Diagnostics: draw_page_diagnostics(app, ui, body); break;
    }
    canvas.pop_clip();

    if (app.notifications_open || ui.value_of("#notifications") > 0.02F) {
        ui.clear_modal();
        draw_notifications(app, ui, lw, lh);
    }
    if (app.confirm.on_confirm != nullptr || ui.value_of("#confirm") > 0.02F) {
        ui.clear_modal();
        draw_confirm(app, ui, lw, lh);
    }
    jew::render_popup(ui);
    draw_toasts(app, ui, lw, lh);
    ui.draw_tooltip();
    app.canvas.end();

    in.pressed = false;
    in.released = false;
    in.wheel = 0.0F;
    in.keys.clear();
    in.typed.clear();
}

void tick(App& app) {
    const auto now = Clock::now();
    const float elapsed = std::chrono::duration<float>(now - app.last_tick).count();
    app.last_tick = now;
    bool redraw = false;

    if (app.pending_colour != 0) {
        const int which = app.pending_colour;
        app.pending_colour = 0;
        if (which == 1) {
            if (choose_color(app, app.detection_settings.crosshair_color)) {
                mark_assist_dirty(app);
                apply_assist_settings(app);
            }
        } else if (choose_color(app, app.settings.crosshair_color)) {
            mark_practice_dirty(app);
            apply_practice_settings(app);
        }
        redraw = true;
    }

    if (app.session.stats().active) {
        const float cap_seconds = app.settings.fps_cap > 0 ? 1.0F / static_cast<float>(app.settings.fps_cap) : 0.0F;
        if (cap_seconds <= 0.0F ||
            std::chrono::duration<float>(now - app.last_practice_paint).count() >= cap_seconds) {
            app.last_practice_paint = now;
            const Rect area = practice_canvas_rect(app);
            app.session.advance(elapsed, static_cast<double>(std::max(1.0F, area.w)),
                                static_cast<double>(std::max(1.0F, area.h)));
            redraw = true;
        }
    }

    const double overlay_interval = 1.0 / static_cast<double>(std::max(1, app.detection_settings.render_fps));
    if (std::chrono::duration<double>(now - app.last_overlay_refresh).count() >= overlay_interval) {
        app.last_overlay_refresh = now;
        update_overlay(&app, app.runtime.status());
    }

    if (app.status.running && std::chrono::duration<double>(now - app.last_running_refresh).count() >= 0.12) {
        app.last_running_refresh = now;
        redraw = true;
    }

    const double seconds = jew::ui_now_seconds();
    app.toasts.erase(std::remove_if(app.toasts.begin(), app.toasts.end(), [seconds](const Toast& toast) {
                         return seconds - toast.born > toast.life + 0.45;
                     }),
                     app.toasts.end());

    if (jew::ui_has_motion(app.ui_state) || !app.toasts.empty() || !app.ui_state.tooltip_pending.empty() ||
        !app.ui_state.tooltip.empty() || app.notifications_open || app.confirm.on_confirm != nullptr ||
        (app.status.running && !app.status.paused)) {
        redraw = true;
    }
    if (redraw) InvalidateRect(app.window, nullptr, FALSE);
}

std::filesystem::path executable_directory() {
    std::wstring buffer(32768, L'\0');
    const DWORD count = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (count == 0 || count >= buffer.size()) return std::filesystem::current_path();
    buffer.resize(count);
    return std::filesystem::path(buffer).parent_path();
}

void build_ui(App& app) {
    HDC screen = GetDC(nullptr);
    const int dpi = screen != nullptr ? GetDeviceCaps(screen, LOGPIXELSX) : 96;
    if (screen != nullptr) ReleaseDC(nullptr, screen);
    app.scale = std::clamp(static_cast<float>(dpi) / 96.0F, 1.0F, 3.0F);
    app.started_at = jew::ui_now_seconds();
    app.last_tick = Clock::now();
    app.last_paint = Clock::now();
    app.last_practice_paint = Clock::now();
    app.page_changed_at = app.started_at - 1.0;

    if (!std::filesystem::exists(app.config_path)) {
        std::string ignored;
        aimtrainer::save_settings_atomic(app.config_path, app.settings, &ignored);
    }
    if (!std::filesystem::exists(app.assist_config_path)) {
        std::string ignored;
        aimtrainer::save_detection_settings_atomic(app.assist_config_path, app.detection_settings, &ignored);
    }
    refresh_assist_profiles(app);
    refresh_practice_profiles(app);
    app.status_line = "Detection is stopped";
    app.status_tone = 0;

    SetTimer(app.window, kFrameTimer, 16, nullptr);
    app.overlay_window = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
        L"JewwareOverlay", L"Jewware detection overlay", WS_POPUP, 0, 0,
        std::max(1, GetSystemMetrics(SM_CXSCREEN)), std::max(1, GetSystemMetrics(SM_CYSCREEN)), app.window, nullptr,
        GetModuleHandleW(nullptr), &app);
    if (app.overlay_window != nullptr) {
        SetLayeredWindowAttributes(app.overlay_window, kTransparentKey, 255, LWA_COLORKEY);
    } else {
        app.status_line = "Visible overlay could not be created; cursor assistance is unavailable";
        app.status_tone = 3;
    }
}

void update_pointer(App& app, LPARAM lparam) {
    app.input.x = static_cast<float>(GET_X_LPARAM(lparam)) / app.scale;
    app.input.y = static_cast<float>(GET_Y_LPARAM(lparam)) / app.scale;
}

LRESULT CALLBACK MainProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        app = static_cast<App*>(create->lpCreateParams);
        app->window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    switch (message) {
    case WM_CREATE:
        build_ui(*app);
        return 0;
    case WM_GETMINMAXINFO: {
        auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
        const float scale = app != nullptr && app->scale > 0.0F ? app->scale : 1.0F;
        limits->ptMinTrackSize.x = static_cast<LONG>(1100.0F * scale);
        limits->ptMinTrackSize.y = static_cast<LONG>(740.0F * scale);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(hwnd, &paint);
        if (app != nullptr) {
            RECT rect{};
            GetClientRect(hwnd, &rect);
            if (rect.right != app->client_width || rect.bottom != app->client_height) {
                app->client_width = rect.right;
                app->client_height = rect.bottom;
                app->dt = 1.0F / 60.0F;
            } else {
                const auto now = Clock::now();
                app->dt = std::clamp(std::chrono::duration<float>(now - app->last_paint).count(), 0.001F, 0.1F);
                app->last_paint = now;
            }
            render_frame(*app, dc);
        }
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_SIZE:
        if (app != nullptr) {
            app->client_width = LOWORD(lparam);
            app->client_height = HIWORD(lparam);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_TIMER:
        if (app != nullptr && wparam == kFrameTimer) tick(*app);
        return 0;
    case WM_MOUSEMOVE:
        if (app == nullptr) return 0;
        update_pointer(*app, lparam);
        app->input.inside = true;
        if (!app->tracking) {
            TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tracking);
            app->tracking = true;
        }
        if (app->page == Page::Practice && app->practice_canvas.contains(app->input.x, app->input.y)) {
            app->practice_cursor = {static_cast<double>(app->input.x - app->practice_canvas.x),
                                    static_cast<double>(app->input.y - app->practice_canvas.y)};
            app->practice_cursor_inside = true;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_MOUSELEAVE:
        if (app != nullptr) {
            app->input.inside = false;
            app->practice_cursor_inside = false;
            app->tracking = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (app == nullptr) return 0;
        update_pointer(*app, lparam);
        app->input.down = true;
        app->input.pressed = true;
        SetCapture(hwnd);
        SetFocus(hwnd);
        if (app->page == Page::Practice && app->session.stats().active &&
            app->practice_canvas.contains(app->input.x, app->input.y)) {
            const auto result = app->session.click({static_cast<double>(app->input.x - app->practice_canvas.x),
                                                    static_cast<double>(app->input.y - app->practice_canvas.y)});
            app->status_line = result == aimtrainer::ClickResult::Hit ? "Hit" : "Miss";
            app->status_tone = result == aimtrainer::ClickResult::Hit ? 1 : 0;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP:
        if (app == nullptr) return 0;
        update_pointer(*app, lparam);
        app->input.down = false;
        app->input.released = true;
        ReleaseCapture();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_MOUSEWHEEL:
        if (app == nullptr) return 0;
        app->input.wheel += static_cast<float>(GET_WHEEL_DELTA_WPARAM(wparam)) / static_cast<float>(WHEEL_DELTA);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_KEYDOWN:
        if (app != nullptr) {
            app->input.keys.push_back(static_cast<unsigned>(wparam));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_CHAR:
        if (app != nullptr) {
            const auto character = static_cast<wchar_t>(wparam);
            if (character >= 32 && character < 127) app->input.typed.push_back(static_cast<char>(character));
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT && app != nullptr) {
            LPCWSTR name = IDC_ARROW;
            switch (app->ui_state.cursor) {
            case jew::CursorShape::hand: name = IDC_HAND; break;
            case jew::CursorShape::text: name = IDC_IBEAM; break;
            case jew::CursorShape::resize_horizontal: name = IDC_SIZEWE; break;
            case jew::CursorShape::cross: name = IDC_CROSS; break;
            case jew::CursorShape::arrow: break;
            }
            SetCursor(LoadCursorW(nullptr, name));
            return TRUE;
        }
        break;
    case WM_DESTROY:
        if (app != nullptr) {
            KillTimer(hwnd, kFrameTimer);
            app->runtime.stop();
            if (app->overlay_window != nullptr) {
                DestroyWindow(app->overlay_window);
                app->overlay_window = nullptr;
            }
        }
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

bool smoke_test_windows_ready(App& app) {
    if (app.window == nullptr || !IsWindow(app.window)) return false;
    if (app.overlay_window == nullptr || !IsWindow(app.overlay_window)) return false;
    HDC screen = GetDC(nullptr);
    if (screen == nullptr) return false;
    HDC memory = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, 1360, 900);
    HGDIOBJ previous = SelectObject(memory, bitmap);
    app.client_width = 1360;
    app.client_height = 900;
    app.dt = 1.0F / 60.0F;
    bool ok = false;
    for (int index = 0; index < kPageCount; ++index) {
        app.page = static_cast<Page>(index);
        app.page_changed_at = jew::ui_now_seconds() - 1.0;
        app.scrolls[static_cast<std::size_t>(index)].offset = 0.0F;
        render_frame(app, memory);
        ok = app.canvas.device_width() == 1360 && app.canvas.device_height() == 900;
        if (!ok) break;
    }
    app.page = Page::Assist;
    SelectObject(memory, previous);
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    return ok;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR command_line, int show_command) {
    const std::wstring_view arguments(command_line == nullptr ? L"" : command_line);
    const bool smoke_test = arguments.find(L"--smoke-test") != std::wstring_view::npos;
    const auto startup_error = [smoke_test](const wchar_t* message) {
        if (!smoke_test) MessageBoxW(nullptr, message, L"Jewware", MB_ICONERROR | MB_OK);
        OutputDebugStringW(message);
        OutputDebugStringW(L"\n");
        return 1;
    };
    SetProcessDPIAware();
    if (!jew::ui_startup()) {
        return startup_error(L"Jewware could not initialize its graphics layer.");
    }

    WNDCLASSEXW overlay_class{sizeof(WNDCLASSEXW)};
    overlay_class.lpfnWndProc = OverlayProc;
    overlay_class.hInstance = instance;
    overlay_class.hbrBackground = nullptr;
    overlay_class.lpszClassName = L"JewwareOverlay";
    if (!RegisterClassExW(&overlay_class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        jew::ui_shutdown();
        return startup_error(L"Jewware could not register its detection overlay.");
    }
    WNDCLASSEXW window_class{sizeof(WNDCLASSEXW)};
    window_class.lpfnWndProc = MainProc;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = nullptr;
    window_class.lpszClassName = L"JewwareMainWindow";
    if (!RegisterClassExW(&window_class)) {
        jew::ui_shutdown();
        return startup_error(L"Jewware could not register its main window.");
    }

    App app(executable_directory());
    if (smoke_test) {
        const auto model_path = app.base_directory / L"models" /
                                std::filesystem::path(app.detection_settings.model_name);
        if (!std::filesystem::is_regular_file(app.assist_config_path)) {
            jew::ui_shutdown();
            return startup_error(L"The assist settings file is missing from the package.");
        }
        std::string inference_error;
        if (!aimtrainer::run_model_inference_smoke_test(model_path, &inference_error)) {
            const std::wstring message = L"CPU ONNX inference smoke test failed: " + widen_utf8(inference_error);
            jew::ui_shutdown();
            return startup_error(message.c_str());
        }
    }
    HWND window = CreateWindowExW(0, window_class.lpszClassName, L"Jewware", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                  CW_USEDEFAULT, CW_USEDEFAULT, 1360, 900, nullptr, nullptr, instance, &app);
    if (window == nullptr) {
        jew::ui_shutdown();
        return startup_error(L"Jewware could not create its main window.");
    }
    if (smoke_test && !smoke_test_windows_ready(app)) {
        DestroyWindow(window);
        jew::ui_shutdown();
        return startup_error(L"The Jewware window or its drawing layer was not ready.");
    }
    ShowWindow(window, smoke_test ? SW_HIDE : show_command);
    UpdateWindow(window);
    if (smoke_test) PostMessageW(window, WM_CLOSE, 0, 0);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    jew::ui_shutdown();
    return static_cast<int>(message.wParam);
}





