#include "core.hpp"
#include "runtime.hpp"

#include <windows.h>
#include <commdlg.h>

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include <imkit/imkit.h>

#include <d3d11.h>
#include <dxgi.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

using Clock = std::chrono::steady_clock;

template <typename T, std::size_t N>
constexpr std::span<const T> Span(const T (&values)[N]) noexcept {
    return std::span<const T>(values, N);
}

enum class Page { Assist, AssistSettings, AssistProfiles, Diagnostics };
constexpr int kPageCount = 4;
constexpr COLORREF kTransparentKey = RGB(0, 255, 0);

struct Toast {
    int id{};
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
    bool pending{};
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
          detection_settings(aimtrainer::normalize_settings(aimtrainer::load_detection_settings(assist_config_path))) {}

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
    aimtrainer::RuntimeStatus status;

    Page page = Page::Assist;
    bool quit = false;
    bool assist_dirty = false;
    std::string status_line{"Detection is stopped"};
    int status_tone = 0;

    std::vector<std::string> assist_profiles;
    std::string assist_profile_selected;
    std::map<std::string, std::string> profile_bindings;
    std::map<std::string, std::string> profile_games;
    std::string foreground_process;
    Clock::time_point last_foreground_poll = Clock::now();
    std::string last_auto_switch_note;
    std::string last_calibration_message;
    bool calibration_seen = false;

    std::string diagnostics_report;
    bool notifications_open = false;
    int unread = 0;
    int pending_colour = 0;
    std::vector<ActivityEntry> activity;
    std::vector<Toast> toasts;
    int next_toast_id = 1;
    Confirm confirm;
    imkit::ToolbarState toolbar{};
    Clock::time_point last_overlay_refresh = Clock::now();

    char profile_name[64]{};
    char profile_game[64]{};
    char search[64]{};
};

struct Graphics {
    ID3D11Device* device{};
    ID3D11DeviceContext* context{};
    IDXGISwapChain* swap_chain{};
    ID3D11RenderTargetView* rtv{};

    bool create(HWND hwnd) {
        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferCount = 2;
        desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.OutputWindow = hwnd;
        desc.SampleDesc.Count = 1;
        desc.Windowed = TRUE;
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        const D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
        D3D_FEATURE_LEVEL level{};
        const HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels,
                                                         2, D3D11_SDK_VERSION, &desc, &swap_chain, &device, &level,
                                                         &context);
        if (FAILED(hr)) return false;
        return create_target();
    }

    bool create_target() {
        if (swap_chain == nullptr) return false;
        ID3D11Texture2D* backbuffer = nullptr;
        if (FAILED(swap_chain->GetBuffer(0, IID_PPV_ARGS(&backbuffer))) || backbuffer == nullptr) return false;
        const HRESULT hr = device->CreateRenderTargetView(backbuffer, nullptr, &rtv);
        backbuffer->Release();
        return SUCCEEDED(hr);
    }

    void release_target() {
        if (rtv != nullptr) { rtv->Release(); rtv = nullptr; }
    }

    bool resize(UINT width, UINT height) {
        if (swap_chain == nullptr || width == 0 || height == 0) return false;
        release_target();
        if (FAILED(swap_chain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0))) return false;
        return create_target();
    }

    void shutdown() {
        release_target();
        if (swap_chain != nullptr) { swap_chain->Release(); swap_chain = nullptr; }
        if (context != nullptr) { context->Release(); context = nullptr; }
        if (device != nullptr) { device->Release(); device = nullptr; }
    }
};

struct UiGlobals {
    imkit::Theme theme{};
    imkit::IconAtlas icons{};
    std::vector<ID3D11Texture2D*> icon_textures;
    std::vector<ID3D11ShaderResourceView*> icon_views;
    ImFont* regular{};
    ImFont* emphasis{};
    ImFont* display{};
    ImFont* mono{};
    float scale = 1.0F;
    bool reduced_motion = false;
};

UiGlobals g_ui;
App* g_app = nullptr;
bool g_resize_pending = false;
UINT g_resize_width = 0;
UINT g_resize_height = 0;

// ---------------------------------------------------------------------------
// Services (unchanged behaviour from the previous window implementation)
// ---------------------------------------------------------------------------

double now_seconds() {
    return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
}

void push_toast(App& app, const std::string& text, int tone = 0, double life = 3.4) {
    const double now = now_seconds();
    for (auto& toast : app.toasts) {
        if (toast.text == text) {
            toast.born = now;
            return;
        }
    }
    app.toasts.push_back(Toast{app.next_toast_id++, text, tone, now, life});
    if (app.toasts.size() > 4) app.toasts.erase(app.toasts.begin());
}

void push_activity(App& app, const std::string& text, int tone = 0) {
    app.activity.insert(app.activity.begin(), ActivityEntry{text, tone, now_seconds()});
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
    app.notifications_open = false;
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

std::string foreground_process_name() {
    HWND foreground = GetForegroundWindow();
    if (foreground == nullptr) return {};
    DWORD process_id = 0;
    GetWindowThreadProcessId(foreground, &process_id);
    if (process_id == 0 || process_id == GetCurrentProcessId()) return {};
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_id);
    if (process == nullptr) return {};
    wchar_t buffer[1024]{};
    DWORD size = static_cast<DWORD>(sizeof(buffer) / sizeof(buffer[0]));
    std::string result;
    if (QueryFullProcessImageNameW(process, 0, buffer, &size)) {
        const std::wstring path(buffer, size);
        const auto slash = path.find_last_of(L"\\/");
        const std::wstring base = slash == std::wstring::npos ? path : path.substr(slash + 1);
        result.reserve(base.size());
        for (const wchar_t ch : base) {
            if (ch < 128) result.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        }
    }
    CloseHandle(process);
    return result;
}

void refresh_assist_profiles(App& app) {
    app.assist_profiles = aimtrainer::list_detection_profiles(app.assist_profile_directory);
    app.profile_bindings.clear();
    app.profile_games.clear();
    for (const auto& name : app.assist_profiles) {
        std::string error;
        const auto loaded = aimtrainer::load_detection_profile(app.assist_profile_directory, name, &error);
        if (!loaded || loaded->game_process.empty()) continue;
        app.profile_games[name] = loaded->game_process;
        app.profile_bindings[loaded->game_process] = name;
    }
    const auto found = std::find(app.assist_profiles.begin(), app.assist_profiles.end(), app.assist_profile_selected);
    if (found == app.assist_profiles.end()) app.assist_profile_selected.clear();
}

void set_buffer(char* buffer, std::size_t capacity, const std::string& text) {
    std::snprintf(buffer, capacity, "%s", text.c_str());
}

bool save_assist(App& app) {
    std::string error;
    app.detection_settings.game_process = aimtrainer::sanitize_process_name(app.profile_game);
    app.detection_settings = aimtrainer::normalize_settings(app.detection_settings);
    if (!aimtrainer::save_detection_settings_atomic(app.assist_config_path, app.detection_settings, &error)) {
        report(app, "Assist settings were not saved: " + error, 3);
        return false;
    }
    app.assist_dirty = false;
    apply_assist_settings(app);
    report(app, "Assist settings saved and applied", 1);
    return true;
}

void ask_confirm(App& app, std::string title, std::string message, std::string confirm_label, bool danger,
                 std::function<void()> on_confirm) {
    app.confirm = Confirm{true, std::move(title), std::move(message), std::move(confirm_label), danger,
                          std::move(on_confirm)};
    app.notifications_open = false;
}

void start_assist(App& app) {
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

void start_calibration_action(App& app) {
    const auto status = app.runtime.status();
    if (!status.running) {
        report(app, "Start assistance before calibrating aim gain", 2);
        return;
    }
    app.calibration_seen = false;
    app.last_calibration_message.clear();
    app.runtime.start_calibration();
    report(app, "Calibration started. Hold the activation key on a visible target.", 1);
}

void cancel_calibration_action(App& app) {
    app.runtime.cancel_calibration();
    report(app, "Calibration cancelled", 0);
}

void poll_foreground_profile(App& app) {
    const auto now = Clock::now();
    if (now - app.last_foreground_poll < std::chrono::milliseconds(500)) return;
    app.last_foreground_poll = now;
    const std::string process = foreground_process_name();
    app.foreground_process = process;
    if (process.empty() || !app.detection_settings.auto_switch_profiles) return;
    const auto found = app.profile_bindings.find(process);
    if (found == app.profile_bindings.end()) return;
    const std::string& profile = found->second;
    if (profile == app.assist_profile_selected) return;
    if (app.assist_dirty) {
        if (app.last_auto_switch_note != process) {
            app.last_auto_switch_note = process;
            report(app, "Profile \"" + profile + "\" matches " + process + "; save or discard edits to switch", 2);
        }
        return;
    }
    std::string error;
    const auto loaded = aimtrainer::load_detection_profile(app.assist_profile_directory, profile, &error);
    if (!loaded) return;
    const bool keep_auto_switch = app.detection_settings.auto_switch_profiles;
    app.detection_settings = aimtrainer::normalize_settings(*loaded);
    app.detection_settings.auto_switch_profiles = keep_auto_switch;
    app.assist_profile_selected = profile;
    app.assist_dirty = false;
    set_buffer(app.profile_name, sizeof(app.profile_name), profile);
    set_buffer(app.profile_game, sizeof(app.profile_game), app.detection_settings.game_process);
    apply_assist_settings(app);
    report(app, "Switched to profile \"" + profile + "\" for " + process, 1);
}

bool choose_color(App& app, std::string& target_hex) {
    static COLORREF custom_colors[16]{};
    if (!aimtrainer::valid_hex_color(target_hex)) target_hex = "#45c3ff";
    const unsigned value = static_cast<unsigned>(std::strtoul(target_hex.c_str() + 1, nullptr, 16));
    CHOOSECOLORW chooser{};
    chooser.lStructSize = sizeof(chooser);
    chooser.hwndOwner = app.window;
    chooser.rgbResult = RGB((value >> 16U) & 0xFFU, (value >> 8U) & 0xFFU, value & 0xFFU);
    chooser.lpCustColors = custom_colors;
    chooser.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (!ChooseColorW(&chooser)) return false;
    char buffer[16]{};
    std::snprintf(buffer, sizeof(buffer), "#%02x%02x%02x", static_cast<unsigned>(GetRValue(chooser.rgbResult)),
                  static_cast<unsigned>(GetGValue(chooser.rgbResult)), static_cast<unsigned>(GetBValue(chooser.rgbResult)));
    target_hex = buffer;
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

void run_diagnostics_action(App& app) {
    app.diagnostics_report = run_app_diagnostics(app);
    std::ofstream log(app.diagnostics_path, std::ios::trunc);
    if (log) log << app.diagnostics_report;
    report(app, "Diagnostics complete. The report was saved beside the application.", 1);
}

void copy_to_clipboard(App& app, const std::string& text) {
    if (!OpenClipboard(app.window)) return;
    EmptyClipboard();
    const int count = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (count > 0) {
        const SIZE_T bytes = static_cast<SIZE_T>(count) * sizeof(wchar_t);
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (memory != nullptr) {
            auto* destination = static_cast<wchar_t*>(GlobalLock(memory));
            if (destination != nullptr) {
                MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, destination, count);
                GlobalUnlock(memory);
                SetClipboardData(CF_UNICODETEXT, memory);
            } else {
                GlobalFree(memory);
            }
        }
    }
    CloseClipboard();
}

// --- Profiles ---------------------------------------------------------------

void assist_profile_save_as(App& app) {
    std::string error;
    app.detection_settings.game_process = aimtrainer::sanitize_process_name(app.profile_game);
    apply_assist_settings(app);
    if (!aimtrainer::save_detection_profile(app.assist_profile_directory, app.profile_name,
                                            app.detection_settings, &error)) {
        report(app, error, 3);
        return;
    }
    refresh_assist_profiles(app);
    app.assist_profile_selected = aimtrainer::sanitize_profile_name(app.profile_name);
    report(app, "Assist profile saved", 1);
}

void assist_profile_bind(App& app) {
    const std::string name = app.assist_profile_selected;
    if (name.empty()) {
        report(app, "Select an assist profile first", 2);
        return;
    }
    std::string error;
    auto loaded = aimtrainer::load_detection_profile(app.assist_profile_directory, name, &error);
    if (!loaded) {
        report(app, error, 3);
        return;
    }
    const std::string process = aimtrainer::sanitize_process_name(app.profile_game);
    loaded->game_process = process;
    if (!aimtrainer::save_detection_profile(app.assist_profile_directory, name, *loaded, &error)) {
        report(app, error, 3);
        return;
    }
    set_buffer(app.profile_game, sizeof(app.profile_game), process);
    if (name == app.assist_profile_selected) {
        app.detection_settings.game_process = process;
        apply_assist_settings(app);
    }
    refresh_assist_profiles(app);
    report(app, process.empty() ? "Game binding cleared for \"" + name + "\""
                                : "\"" + name + "\" is now bound to " + process, 1);
}

void assist_profile_do_load(App& app) {
    const std::string name = app.assist_profile_selected;
    std::string error;
    const auto loaded = aimtrainer::load_detection_profile(app.assist_profile_directory, name, &error);
    if (!loaded) {
        report(app, error, 3);
        return;
    }
    const bool keep_auto_switch = app.detection_settings.auto_switch_profiles;
    app.detection_settings = aimtrainer::normalize_settings(*loaded);
    app.detection_settings.auto_switch_profiles = keep_auto_switch;
    app.assist_dirty = false;
    set_buffer(app.profile_game, sizeof(app.profile_game), app.detection_settings.game_process);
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
    const std::string new_name = app.profile_name;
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

// ---------------------------------------------------------------------------
// Detection overlay (GDI layered window, behaviour preserved)
// ---------------------------------------------------------------------------

void draw_overlay_line(HDC dc, COLORREF color, int width, int x1, int y1, int x2, int y2) {
    HPEN pen = CreatePen(PS_SOLID, width, color);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    MoveToEx(dc, x1, y1, nullptr);
    LineTo(dc, x2, y2);
    SelectObject(dc, old_pen);
    DeleteObject(pen);
}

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
        HPEN border_pen = CreatePen(PS_DOT, 1, RGB(158, 130, 255));
        HGDIOBJ old_pen = SelectObject(dc, border_pen);
        HGDIOBJ old_brush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
        Rectangle(dc, status.overlay_x, status.overlay_y,
                  status.overlay_x + settings.region_width, status.overlay_y + settings.region_height);
        SelectObject(dc, old_brush);
        SelectObject(dc, old_pen);
        DeleteObject(border_pen);
    }
    if (settings.show_aim_radius && settings.aim_radius > 0) {
        HPEN ring_pen = CreatePen(PS_DOT, 1, RGB(111, 169, 255));
        HGDIOBJ old_pen = SelectObject(dc, ring_pen);
        HGDIOBJ old_brush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
        Ellipse(dc, center_x - settings.aim_radius, center_y - settings.aim_radius,
                center_x + settings.aim_radius, center_y + settings.aim_radius);
        SelectObject(dc, old_brush);
        SelectObject(dc, old_pen);
        DeleteObject(ring_pen);
    }
    if (settings.show_crosshair) {
        const unsigned value = static_cast<unsigned>(std::strtoul(settings.crosshair_color.c_str() + 1, nullptr, 16));
        const COLORREF color = RGB((value >> 16U) & 0xFFU, (value >> 8U) & 0xFFU, value & 0xFFU);
        draw_overlay_line(dc, color, settings.crosshair_width,
                          center_x - settings.crosshair_size, center_y,
                          center_x + settings.crosshair_size, center_y);
        draw_overlay_line(dc, color, settings.crosshair_width,
                          center_x, center_y - settings.crosshair_size,
                          center_x, center_y + settings.crosshair_size);
        Ellipse(dc, center_x - 2, center_y - 2, center_x + 3, center_y + 3);
    }
    if (settings.show_boxes || settings.show_labels || settings.show_confidence) {
        const unsigned value = static_cast<unsigned>(std::strtoul(settings.crosshair_color.c_str() + 1, nullptr, 16));
        const COLORREF box_color = RGB((value >> 16U) & 0xFFU, (value >> 8U) & 0xFFU, value & 0xFFU);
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
                SetTextColor(dc, RGB(238, 240, 246));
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
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

// ---------------------------------------------------------------------------
// ImGui + ImKit presentation
// ---------------------------------------------------------------------------

const char* page_title(Page page) {
    switch (page) {
    case Page::Assist: return "Assist";
    case Page::AssistSettings: return "Assist settings";
    case Page::AssistProfiles: return "Assist profiles";
    case Page::Diagnostics: return "Diagnostics";
    }
    return "";
}

const char* page_description(Page page) {
    switch (page) {
    case Page::Assist: return "Live status for model-backed detection and hold-gated cursor assistance.";
    case Page::AssistSettings: return "Capture region, target selection, cursor response and overlay.";
    case Page::AssistProfiles: return "Named presets for capture, targeting and overlay settings.";
    case Page::Diagnostics: return "Check settings, profiles, scoring and CPU inference.";
    }
    return "";
}

imkit::StableId page_stable(Page page) { return static_cast<imkit::StableId>(static_cast<int>(page) + 1); }

imkit::StatusKind status_kind(const aimtrainer::RuntimeStatus& status) {
    if (!status.error.empty()) return imkit::StatusKind::Error;
    if (status.calibrating) return imkit::StatusKind::Active;
    if (status.running && status.paused) return imkit::StatusKind::Warning;
    if (status.running && !status.model_ready) return imkit::StatusKind::Warning;
    if (status.running) return imkit::StatusKind::Success;
    return imkit::StatusKind::Neutral;
}

imkit::FeedbackKind feedback_kind(const aimtrainer::RuntimeStatus& status) {
    if (!status.error.empty()) return imkit::FeedbackKind::Error;
    if (status.calibrating || (status.running && status.paused) || (status.running && !status.model_ready)) {
        return imkit::FeedbackKind::Warning;
    }
    if (status.running) return imkit::FeedbackKind::Success;
    return imkit::FeedbackKind::Info;
}

imkit::StatusKind tone_kind(int tone) {
    switch (tone) {
    case 1: return imkit::StatusKind::Success;
    case 2: return imkit::StatusKind::Warning;
    case 3: return imkit::StatusKind::Error;
    default: return imkit::StatusKind::Neutral;
    }
}

std::string status_text(const aimtrainer::RuntimeStatus& status) {
    if (!status.error.empty()) return "Error";
    if (status.calibrating) return "Calibrating";
    if (status.running && status.paused) return "Paused";
    if (status.running && !status.model_ready) return "Loading model";
    if (status.running) return "Running";
    return "Stopped";
}

constexpr std::array<int, 22> kKeyCodes{
    0x02, 0x01, 0x04, 0x05, 0x06, 0x70, 0x71, 0x72, 0x73, 0x74, 0x75,
    0x76, 0x77, 0x78, 0x79, 0x7a, 0x7b, 0x20, 0x10, 0x11, 0x12, 0x1b
};
const char* const kKeyNames[22]{
    "Right mouse", "Left mouse", "Middle mouse", "Mouse 4", "Mouse 5",
    "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12",
    "Space", "Shift", "Ctrl", "Alt", "Escape"
};
const char* const kColorValues[5]{"#45c3ff", "#b58aff", "#65e6b4", "#f2f6ff", "#ffbd69"};
const char* const kColorNames[6]{"Sky blue", "Violet", "Mint", "White", "Amber", "Custom colour..."};
const char* const kBackendNames[3]{"Auto (Teensy first)", "Windows mouse_event", "Windows SendInput"};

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

int color_index_for(const std::string& hex) {
    for (std::size_t index = 0; index < 5; ++index) {
        if (hex == kColorValues[index]) return static_cast<int>(index);
    }
    return 5;
}

std::string relative_time(double at) {
    const double elapsed = std::max(0.0, now_seconds() - at);
    if (elapsed < 3.0) return "just now";
    if (elapsed < 60.0) return std::to_string(static_cast<int>(elapsed)) + "s ago";
    if (elapsed < 3600.0) return std::to_string(static_cast<int>(elapsed / 60.0)) + "m ago";
    return std::to_string(static_cast<int>(elapsed / 3600.0)) + "h ago";
}

imkit::ComponentOptions opts() { return imkit::ComponentOptions{&g_ui.theme}; }

bool create_icon_atlas(ID3D11Device* device) {
    bool bound = false;
    for (int i = 0; i < static_cast<int>(imkit::IconPixelSizes.size()); ++i) {
        const int size = imkit::IconPixelSizes[static_cast<std::size_t>(i)];
        const imkit::IconAtlasPixels pixels = imkit::GetIconAtlasPixels(size);
        if (pixels.width <= 0 || pixels.height <= 0 || pixels.rgba.empty()) continue;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(pixels.width);
        desc.Height = static_cast<UINT>(pixels.height);
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{};
        data.pSysMem = pixels.rgba.data();
        data.SysMemPitch = static_cast<UINT>(pixels.width * 4);
        ID3D11Texture2D* texture = nullptr;
        if (FAILED(device->CreateTexture2D(&desc, &data, &texture)) || texture == nullptr) continue;
        ID3D11ShaderResourceView* view = nullptr;
        D3D11_SHADER_RESOURCE_VIEW_DESC view_desc{};
        view_desc.Format = desc.Format;
        view_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        view_desc.Texture2D.MipLevels = 1;
        if (FAILED(device->CreateShaderResourceView(texture, &view_desc, &view)) || view == nullptr) {
            texture->Release();
            continue;
        }
        g_ui.icon_textures.push_back(texture);
        g_ui.icon_views.push_back(view);
        g_ui.icons.SetTexture(size, ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(view))));
        bound = true;
    }
    return bound;
}

void release_icon_atlas() {
    g_ui.icons.Clear();
    for (auto* view : g_ui.icon_views) view->Release();
    for (auto* texture : g_ui.icon_textures) texture->Release();
    g_ui.icon_views.clear();
    g_ui.icon_textures.clear();
}

bool load_ui_fonts(float dpi_scale) {
    ImGuiIO& io = ImGui::GetIO();
    std::wstring fonts_dir(MAX_PATH, L'\0');
    const UINT length = GetWindowsDirectoryW(fonts_dir.data(), MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return false;
    fonts_dir.resize(length);
    fonts_dir += L"\\Fonts\\";
    auto load = [&](const wchar_t* file, float size) -> ImFont* {
        const std::wstring path = fonts_dir + file;
        std::error_code ec;
        if (!std::filesystem::exists(path, ec)) return nullptr;
        return io.Fonts->AddFontFromFileTTF(std::string(path.begin(), path.end()).c_str(), size);
    };
    g_ui.regular = load(L"segoeui.ttf", 16.0F * dpi_scale);
    g_ui.emphasis = load(L"segoeuib.ttf", 16.0F * dpi_scale);
    g_ui.display = load(L"segoeuib.ttf", 16.0F * dpi_scale);
    g_ui.mono = load(L"consola.ttf", 14.0F * dpi_scale);
    if (g_ui.regular == nullptr) return false;
    if (g_ui.emphasis == nullptr) g_ui.emphasis = g_ui.regular;
    if (g_ui.display == nullptr) g_ui.display = g_ui.emphasis;
    if (g_ui.mono == nullptr) g_ui.mono = g_ui.regular;
    return true;
}

void configure_theme() {
    imkit::BrandPalette brand;
    brand.canvas = ImVec4(0.027F, 0.031F, 0.039F, 1.0F);      // graphite foundation
    brand.surface = ImVec4(0.063F, 0.071F, 0.086F, 1.0F);
    brand.raised = ImVec4(0.086F, 0.094F, 0.114F, 1.0F);
    brand.crown = ImVec4(0.043F, 0.047F, 0.059F, 1.0F);
    brand.border = ImVec4(0.72F, 0.75F, 0.82F, 0.30F);        // subtle silver hairline
    brand.text = ImVec4(0.91F, 0.92F, 0.95F, 1.0F);           // silver white
    brand.textSecondary = ImVec4(0.68F, 0.72F, 0.79F, 1.0F);
    brand.accent = ImVec4(0.62F, 0.51F, 1.0F, 1.0F);          // violet accent
    brand.success = ImVec4(0.42F, 0.86F, 0.68F, 1.0F);
    brand.warning = ImVec4(0.96F, 0.74F, 0.40F, 1.0F);
    brand.error = ImVec4(0.97F, 0.45F, 0.50F, 1.0F);
    imkit::Theme theme = imkit::MakeBrandTheme(brand);
    imkit::SetCornerStyle(theme, imkit::CornerStyle::Soft);
    theme.surfaceStyle = imkit::SurfaceStyle::Tactile;
    theme.motion.enabled = true;
    theme.motion.reducedMotion = g_ui.reduced_motion;
    theme.fonts.regular = g_ui.regular;
    theme.fonts.emphasis = g_ui.emphasis;
    theme.fonts.display = g_ui.display;
    theme.fonts.numeric = g_ui.mono;
    imkit::ResolveTheme(theme);
    g_ui.theme = theme;
}

bool query_reduced_motion() {
    BOOL animations = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0)) return animations == FALSE;
    return false;
}

// ---------------------------------------------------------------------------
// Pages
// ---------------------------------------------------------------------------

void draw_assist_page(App& app) {
    const auto& status = app.status;
    const auto o = opts();
    if (imkit::BeginSectionCard("assist_overview", "Signal overview",
                                "Live state of detection and cursor assistance", o)) {
        imkit::StatusBadge(status_text(status).c_str(), status_kind(status), o);
        ImGui::Spacing();
        std::string headline;
        std::string detail;
        if (!status.error.empty()) {
            headline = "Detection error";
            detail = status.error;
        } else if (status.running && !status.model_ready) {
            headline = "Loading the model";
            detail = status.reason;
        } else if (status.calibrating) {
            headline = "Calibrating aim gain";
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
        imkit::TextHeading(headline.c_str(), o);
        ImGui::PushTextWrapPos(0.0F);
        ImGui::TextUnformatted(detail.c_str());
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        const char* labels[4]{"CAPTURE FPS", "INFERENCE FPS", "LATENCY MS", "DETECTIONS"};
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
            for (auto& value : values) value = "--";
        }
        if (ImGui::BeginTable("assist_metrics", 4, ImGuiTableFlags_SizingStretchSame)) {
            for (int index = 0; index < 4; ++index) {
                ImGui::TableNextColumn();
                imkit::TextTitle(values[index].c_str(), o);
                imkit::TextCaption(labels[index], o);
            }
            ImGui::EndTable();
        }
        if (status.calibrating) {
            ImGui::Spacing();
            imkit::ProgressTrackView track;
            track.fraction = std::clamp(status.calibration_progress, 0.0F, 1.0F);
            track.status = imkit::ProgressStatus::Running;
            track.label = "Measuring aim gain";
            track.supplemental = status.calibration_message.c_str();
            imkit::ProgressTrack("assist_calibration_progress", track, o);
        }
        imkit::EndSectionCard();
    }

    if (imkit::BeginSectionCard("assist_lock", "Lock-on", "Holding the key locks the closest detected target", o)) {
        const std::string movement = status.aiming ? "Tracking the target"
                                     : status.activation_held ? "Key held, no target" : "Idle";
        imkit::KeyValueRow("Activation key", key_label(app.detection_settings.activation_key).c_str(), false, o);
        imkit::KeyValueRow("Pause key", key_label(app.detection_settings.pause_key).c_str(), false, o);
        imkit::KeyValueRow("Mouse output",
                           status.running && !status.mouse_backend.empty() ? status.mouse_backend.c_str() : "--",
                           false, o);
        imkit::KeyValueRow("Cursor movement", movement.c_str(), false, o);
        std::string moves = "--";
        if (status.running) {
            moves = std::to_string(status.moves_sent);
            if (status.input_failures > 0) moves += " (" + std::to_string(status.input_failures) + " failed)";
        }
        imkit::KeyValueRow("Moves sent", moves.c_str(), true, o);
        ImGui::PushTextWrapPos(0.0F);
        imkit::TextCaption("Holding the key locks the closest detected target and moves the mouse onto it; releasing it stops movement at once.");
        ImGui::PopTextWrapPos();
        imkit::EndSectionCard();
    }

    if (imkit::BeginSectionCard("assist_capture", "Capture & model",
                                status.model_name.empty() ? app.detection_settings.model_name.c_str()
                                                          : status.model_name.c_str(), o)) {
        const auto& settings = app.detection_settings;
        const std::string region = std::to_string(settings.region_width) + " x " +
                                   std::to_string(settings.region_height) + " px";
        const std::string offset = std::to_string(settings.region_offset_x) + ", " +
                                   std::to_string(settings.region_offset_y);
        const std::string confidence = std::to_string(settings.confidence_percent) + "%";
        const std::string capture = std::to_string(settings.capture_fps) + " fps";
        const std::string overlay = std::to_string(settings.render_fps) + " fps";
        imkit::KeyValueRow("Region", region.c_str(), true, o);
        imkit::KeyValueRow("Offset", offset.c_str(), true, o);
        imkit::KeyValueRow("Confidence", confidence.c_str(), true, o);
        imkit::KeyValueRow("Capture limit", capture.c_str(), true, o);
        imkit::KeyValueRow("Overlay limit", overlay.c_str(), true, o);
        ImGui::PushTextWrapPos(0.0F);
        imkit::TextCaption("DirectX Desktop Duplication captures fullscreen games, with a GDI fallback when duplication is unavailable.");
        ImGui::PopTextWrapPos();
        imkit::EndSectionCard();
    }

    if (imkit::BeginSectionCard("assist_rules", "How assistance behaves", "Visible and interruptible", o)) {
        const char* rules[4]{
            "01  Cursor movement only happens while the activation key is held.",
            "02  Releasing the key, pressing pause or choosing Stop stops movement at once.",
            "03  DirectX capture sees fullscreen games; use the Teensy mouse bridge or run as administrator if a game ignores synthetic input.",
            "04  No automatic clicks, no hidden input methods, no anti-cheat bypass."
        };
        for (const char* rule : rules) {
            ImGui::PushTextWrapPos(0.0F);
            ImGui::TextUnformatted(rule);
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
        }
        imkit::EndSectionCard();
    }
}

void draw_settings_page(App& app) {
    auto& settings = app.detection_settings;
    const auto o = opts();
    const auto commit = [&app]() {
        mark_assist_dirty(app);
        apply_assist_settings(app);
    };

    const float footer_h = ImGui::GetFrameHeightWithSpacing() + 14.0F;
    ImGui::BeginChild("settings_scroll", ImVec2(0.0F, -footer_h), ImGuiChildFlags_None,
                      ImGuiWindowFlags_AlwaysVerticalScrollbar);

    const auto int_row = [&](const char* id, const char* label, int& value, int lo, int hi, const char* fmt) {
        if (imkit::BeginSettingRow(id, label)) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            int current = value;
            std::string widget_id = std::string("##") + id;
            if (imkit::SliderInt(widget_id.c_str(), &current, lo, hi, fmt)) {
                value = current;
                commit();
            }
            imkit::EndSettingRow();
        }
    };
    const auto percent_row = [&](const char* id, const char* label, double& value, int lo, int hi) {
        if (imkit::BeginSettingRow(id, label)) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            int current = static_cast<int>(std::lround(value * 100.0));
            std::string widget_id = std::string("##") + id;
            if (imkit::SliderInt(widget_id.c_str(), &current, lo, hi, "%d%%")) {
                current = std::clamp(current, lo, hi);
                value = static_cast<double>(current) / 100.0;
                commit();
            }
            imkit::EndSettingRow();
        }
    };
    const auto float_row = [&](const char* id, const char* label, double& value, float lo, float hi,
                               const char* fmt, double snap, float scale) {
        if (imkit::BeginSettingRow(id, label)) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            float current = static_cast<float>(value) * scale;
            std::string widget_id = std::string("##") + id;
            if (imkit::SliderFloat(widget_id.c_str(), &current, lo, hi, fmt)) {
                double next = static_cast<double>(current) / scale;
                if (snap > 0.0) next = std::round(next / snap) * snap;
                value = std::clamp(next, static_cast<double>(lo) / scale, static_cast<double>(hi) / scale);
                commit();
            }
            imkit::EndSettingRow();
        }
    };
    const auto toggle_row = [&](const char* label, bool& value, const char* hint = nullptr) {
        bool current = value;
        if (imkit::SettingToggleRow(label, &current, hint, o)) {
            value = current;
            commit();
        }
    };
    const auto combo_row = [&](const char* id, const char* label, int index,
                               std::span<const char* const> items, std::function<void(int)> on_pick) {
        if (imkit::BeginSettingRow(id, label)) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            std::string widget_id = std::string("##") + id;
            const char* preview = index >= 0 && index < static_cast<int>(items.size()) ? items[index] : "";
            if (imkit::BeginCombo(widget_id.c_str(), preview)) {
                for (int i = 0; i < static_cast<int>(items.size()); ++i) {
                    const bool selected = i == index;
                    if (imkit::Selectable(items[static_cast<std::size_t>(i)], selected)) on_pick(i);
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                imkit::EndCombo();
            }
            imkit::EndSettingRow();
        }
    };

    if (imkit::BeginSectionCard("set_capture", "Capture region", "The screen area the detector reads", o)) {
        int_row("cap_width", "Capture width", settings.region_width, 160, 1920, "%d px");
        int_row("cap_height", "Capture height", settings.region_height, 160, 1080, "%d px");
        int_row("cap_offx", "Horizontal offset", settings.region_offset_x, -960, 960, "%d px");
        int_row("cap_offy", "Vertical offset", settings.region_offset_y, -540, 540, "%d px");
        int_row("cap_fps", "Capture limit", settings.capture_fps, 5, 240, "%d fps");
        int_row("cap_overlay_fps", "Overlay limit", settings.render_fps, 1, 240, "%d fps");
        imkit::EndSectionCard();
    }

    if (imkit::BeginSectionCard("set_target", "Target selection", "Which detection is chosen and held", o)) {
        int_row("tgt_conf", "Model confidence", settings.confidence_percent, 1, 99, "%d%%");
        int_row("tgt_radius", "Aim radius (0 = off)", settings.aim_radius, 0, 1200, "%d px");
        toggle_row("Keep a stable tracked target", settings.lock_target);
        toggle_row("Include training-target classes", settings.include_training_targets);
        toggle_row("Prefer a head point when present", settings.prefer_head_point);
        toggle_row("Switch profile for the bound game in front", settings.auto_switch_profiles);
        imkit::EndSectionCard();
    }

    if (imkit::BeginSectionCard("set_cursor", "Cursor response", "Lock-on strength, smoothing and calibration", o)) {
        percent_row("cur_sens", "Lock-on strength", settings.sensitivity, 1, 200);
        percent_row("cur_smooth", "Smoothing", settings.smoothing, 5, 95);
        int fov = static_cast<int>(std::lround(settings.fov_degrees));
        if (imkit::BeginSettingRow("cur_fov", "Capture field of view")) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (imkit::SliderInt("##cur_fov", &fov, 5, 170, "%d deg")) {
                settings.fov_degrees = static_cast<double>(std::clamp(fov, 5, 170));
                commit();
            }
            imkit::EndSettingRow();
        }
        int_row("cur_dpi", "Mouse DPI", settings.mouse_dpi, 100, 3200, "%d dpi");
        float_row("cur_gamesens", "In-game sensitivity", settings.game_sensitivity, 0.1F, 10.0F, "%.2f x", 0.05, 1.0F);
        if (imkit::BeginSettingRow("cur_prediction", "Prediction")) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            int ms = static_cast<int>(std::lround(settings.prediction_seconds * 1000.0));
            if (imkit::SliderInt("##cur_prediction", &ms, 0, 500, "%d ms")) {
                settings.prediction_seconds = static_cast<double>(std::clamp(ms, 0, 500)) / 1000.0;
                commit();
            }
            imkit::EndSettingRow();
        }
        percent_row("cur_body", "Aim point from top of body", settings.body_point_offset, 0, 100);
        combo_row("cur_backend", "Mouse output", settings.mouse_backend, Span(kBackendNames),
                  [&app](int choice) {
                      app.detection_settings.mouse_backend = std::clamp(choice, 0, 2);
                      mark_assist_dirty(app);
                      apply_assist_settings(app);
                  });
        if (imkit::BeginSettingRow("cur_calibrate", "Calibration")) {
            const bool calibrating = app.status.calibrating;
            const bool running = app.status.running;
            ImGui::BeginDisabled(!calibrating && !running);
            if (imkit::ActionButton(calibrating ? "Cancel calibration" : "Calibrate aim gain",
                                    calibrating ? imkit::ActionVariant::Secondary : imkit::ActionVariant::Secondary,
                                    ImVec2(190.0F * g_ui.scale, 0.0F), o)) {
                if (calibrating) cancel_calibration_action(app);
                else start_calibration_action(app);
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            std::string note;
            if (calibrating) {
                char buffer[64]{};
                std::snprintf(buffer, sizeof(buffer), "Measuring... %d%%",
                              static_cast<int>(std::lround(app.status.calibration_progress * 100.0F)));
                note = buffer;
            } else if (!running) {
                note = "Start assistance to calibrate";
            } else if (app.status.calibration_result > 0.0) {
                char buffer[96]{};
                std::snprintf(buffer, sizeof(buffer), "Measured %.3f counts per pixel", app.status.calibration_result);
                note = buffer;
            } else if (!app.status.calibration_message.empty()) {
                note = app.status.calibration_message;
            } else {
                note = "Hold activation on a visible target";
            }
            imkit::TextCaption(note.c_str(), o);
            imkit::EndSettingRow();
        }
        if (imkit::BeginSettingRow("cur_usegain", "Measured gain")) {
            bool use_gain = settings.calibration_enabled;
            ImGui::BeginDisabled(settings.counts_per_pixel <= 0.0);
            if (imkit::Toggle("Use measured gain", &use_gain, o)) {
                settings.calibration_enabled = use_gain;
                commit();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            char gain[64]{};
            if (settings.counts_per_pixel > 0.0) {
                std::snprintf(gain, sizeof(gain), "%.3f counts per pixel", settings.counts_per_pixel);
            } else {
                std::snprintf(gain, sizeof(gain), "Not calibrated yet");
            }
            imkit::TextCaption(gain, o);
            imkit::EndSettingRow();
        }
        imkit::EndSectionCard();
    }

    if (imkit::BeginSectionCard("set_keys", "Keys", "Hold to assist, tap to pause", o)) {
        combo_row("key_activation", "Activation key", key_index(settings.activation_key), Span(kKeyNames),
                  [&app](int choice) {
                      app.detection_settings.activation_key = kKeyCodes[static_cast<std::size_t>(choice)];
                      mark_assist_dirty(app);
                      apply_assist_settings(app);
                  });
        combo_row("key_pause", "Pause key", key_index(settings.pause_key), Span(kKeyNames),
                  [&app](int choice) {
                      app.detection_settings.pause_key = kKeyCodes[static_cast<std::size_t>(choice)];
                      mark_assist_dirty(app);
                      apply_assist_settings(app);
                  });
        imkit::EndSectionCard();
    }

    if (imkit::BeginSectionCard("set_overlay", "Overlay & crosshair", "What the visible overlay draws", o)) {
        toggle_row("Show transparent overlay", settings.show_overlay);
        toggle_row("Capture-region border", settings.show_capture_border);
        toggle_row("Detection boxes", settings.show_boxes);
        toggle_row("Class labels", settings.show_labels);
        toggle_row("Confidence values", settings.show_confidence);
        toggle_row("Selected-target line", settings.show_target_line);
        toggle_row("Prediction line", settings.show_prediction_line);
        toggle_row("Aim-radius ring", settings.show_aim_radius);
        toggle_row("Center crosshair", settings.show_crosshair);
        int_row("xhair_size", "Crosshair size", settings.crosshair_size, 3, 80, "%d px");
        int_row("xhair_width", "Crosshair width", settings.crosshair_width, 1, 8, "%d px");
        float_row("xhair_period", "Spin period", settings.crosshair_period, 0.0F, 20.0F, "%.1f s", 0.1, 1.0F);
        combo_row("xhair_colour", "Crosshair colour", color_index_for(settings.crosshair_color), Span(kColorNames),
                  [&app](int choice) {
                      if (choice >= 0 && choice < 5) {
                          app.detection_settings.crosshair_color = kColorValues[choice];
                          mark_assist_dirty(app);
                          apply_assist_settings(app);
                      } else {
                          app.pending_colour = 1;
                      }
                  });
        imkit::EndSectionCard();
    }

    ImGui::EndChild();

    imkit::BottomActionBarView footer;
    footer.status = app.assist_dirty ? "Unsaved changes" : "No unsaved changes";
    footer.statusKind = app.assist_dirty ? imkit::FeedbackKind::Warning : imkit::FeedbackKind::Success;
    imkit::Command commands[]{{1, "Restore defaults"}, {2, "Save & apply"}};
    footer.actions = Span(commands);
    const imkit::StableId action = imkit::BottomActionBar("settings_footer", footer, app.toolbar, o);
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

void draw_profiles_page(App& app) {
    const auto o = opts();
    const float left_w = std::clamp(ImGui::GetContentRegionAvail().x * 0.38F, 250.0F * g_ui.scale,
                                    420.0F * g_ui.scale);
    ImGui::BeginChild("profiles_left", ImVec2(left_w, 0.0F), ImGuiChildFlags_None);
    if (imkit::BeginSectionCard("profiles_list", "Saved profiles",
                                (std::to_string(app.assist_profiles.size()) + " stored").c_str(), o)) {
        if (app.assist_profiles.empty()) {
            ImGui::PushTextWrapPos(0.0F);
            imkit::TextCaption("Name a configuration on the right and choose Save as to keep it here.", o);
            ImGui::PopTextWrapPos();
        } else {
            for (const auto& name : app.assist_profiles) {
                const auto binding = app.profile_games.find(name);
                const std::string label = binding == app.profile_games.end()
                    ? name : name + "  -  " + binding->second;
                if (imkit::Selectable(label.c_str(), name == app.assist_profile_selected)) {
                    app.assist_profile_selected = name;
                    set_buffer(app.profile_name, sizeof(app.profile_name), name);
                    set_buffer(app.profile_game, sizeof(app.profile_game),
                               binding == app.profile_games.end() ? std::string{} : binding->second);
                }
            }
        }
        imkit::EndSectionCard();
    }
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("profiles_right", ImVec2(0.0F, 0.0F), ImGuiChildFlags_None);
    if (imkit::BeginSectionCard("profiles_form", "Store or apply", "assist_profiles", o)) {
        imkit::LabeledInputText("Profile name", app.profile_name, sizeof(app.profile_name),
                                "Name this configuration", nullptr, 0, o);
        imkit::LabeledInputText("Bound game process", app.profile_game, sizeof(app.profile_game),
                                "e.g. cs2.exe", "Auto-switch loads this profile when that game is in front", 0, o);
        const bool has_selection = !app.assist_profile_selected.empty();
        ImGui::BeginDisabled(!has_selection);
        if (imkit::ActionButton("Bind", imkit::ActionVariant::Secondary, ImVec2(120.0F * g_ui.scale, 0.0F), o)) {
            assist_profile_bind(app);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (imkit::ActionButton("Save as", imkit::ActionVariant::Primary, ImVec2(150.0F * g_ui.scale, 0.0F), o)) {
            assist_profile_save_as(app);
        }
        imkit::ActionRowItem row_one[]{
            {"Load selected", imkit::ActionVariant::Secondary, has_selection, "Select a profile first"},
            {"Rename selected", imkit::ActionVariant::Secondary, has_selection, "Select a profile first"}};
        const int first = imkit::ActionButtonRow("profile_actions_one", Span(row_one), o);
        if (first == 0) assist_profile_load(app);
        else if (first == 1) assist_profile_rename(app);
        imkit::ActionRowItem row_two[]{
            {"Delete selected", imkit::ActionVariant::SubtleDestructive, has_selection, "Select a profile first"}};
        if (imkit::ActionButtonRow("profile_actions_two", Span(row_two), o) == 0) assist_profile_delete(app);
        ImGui::Spacing();
        ImGui::PushTextWrapPos(0.0F);
        imkit::TextCaption("A profile keeps capture region, target selection, cursor response, keys and overlay settings together. Enter a game process such as cs2.exe and choose Save as (or Bind) so auto-switch loads this profile when that game is in front. Loading asks before replacing unsaved edits.");
        ImGui::PopTextWrapPos();
        imkit::EndSectionCard();
    }
    ImGui::EndChild();
}

void draw_diagnostics_page(App& app) {
    const auto o = opts();
    const std::string subtitle = app.diagnostics_report.empty() ? "not run yet" : "also written to diagnostics.log";
    if (imkit::BeginSectionCard("diag_card", "Diagnostic report", subtitle.c_str(), o)) {
        if (app.diagnostics_report.empty()) {
            imkit::StateView view;
            view.heading = "No report yet";
            view.description = "Checks settings, profile storage, target scoring and CPU inference on this machine.";
            view.action = "Run diagnostics";
            view.icon = imkit::IconId::Refresh;
            view.icons = &g_ui.icons;
            view.kind = imkit::FeedbackKind::Info;
            if (imkit::EmptyState("diag_empty", view, o)) run_diagnostics_action(app);
        } else {
            ImGui::BeginChild("diag_scroll", ImVec2(0.0F, 0.0F), ImGuiChildFlags_None,
                              ImGuiWindowFlags_AlwaysVerticalScrollbar);
            std::size_t start = 0;
            const auto& semantic = g_ui.theme.semantic;
            while (start <= app.diagnostics_report.size()) {
                const std::size_t end = app.diagnostics_report.find('\n', start);
                const std::string line = app.diagnostics_report.substr(
                    start, end == std::string::npos ? std::string::npos : end - start);
                if (!line.empty() && line.back() == '\r') {
                    ImGui::TextColored(semantic.textSecondary, "%s", line.substr(0, line.size() - 1).c_str());
                } else if (!line.empty()) {
                    const char* separator = "";
                    ImVec4 color = semantic.textSecondary;
                    if (line.rfind("PASS", 0) == 0) color = semantic.success;
                    else if (line.rfind("FAIL", 0) == 0) color = semantic.error;
                    else if (line.rfind("WARN", 0) == 0) color = semantic.warning;
                    else if (line.rfind("INFO", 0) == 0) color = semantic.textSecondary;
                    else if (line.rfind("Model-backed", 0) == 0 || line.rfind("Aim Trainer diagnostics", 0) == 0 ||
                             line.rfind("Jewware diagnostics", 0) == 0) {
                        color = semantic.text;
                    }
                    ImGui::TextColored(color, "%s%s", separator, line.c_str());
                } else {
                    ImGui::Spacing();
                }
                if (end == std::string::npos) break;
                start = end + 1;
            }
            ImGui::EndChild();
        }
        imkit::EndSectionCard();
    }
}

void draw_deck(App& app) {
    const auto o = opts();
    imkit::TextCaption("OPERATION", o);
    const auto& status = app.status;
    imkit::StatusBadge(status_text(status).c_str(), status_kind(status), o);
    ImGui::PushTextWrapPos(0.0F);
    const std::string line = status.error.empty() ? app.status_line : status.error;
    ImGui::TextUnformatted(line.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    ImGui::BeginDisabled(status.running);
    if (imkit::ActionButton("Start assistance", &g_ui.icons, imkit::IconId::Play, imkit::ActionVariant::Primary,
                            ImVec2(-FLT_MIN, 0.0F), o)) {
        start_assist(app);
    }
    ImGui::EndDisabled();
    imkit::ActionRowItem operations[]{
        {status.paused ? "Resume" : "Pause", imkit::ActionVariant::Secondary, status.running, "Start assistance first"},
        {"Stop", imkit::ActionVariant::Secondary, status.running, "Start assistance first"}};
    const int action = imkit::ActionButtonRow("deck_operations", Span(operations), o);
    if (action == 0) toggle_assist_pause(app);
    else if (action == 1) stop_assist(app);
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    imkit::TextCaption("TELEMETRY", o);
    const char* metric_labels[6]{"Capture FPS", "Inference FPS", "Latency ms", "Detections", "Moves sent", "Failed input"};
    std::string values[6];
    if (status.running) {
        char buffer[32]{};
        std::snprintf(buffer, sizeof(buffer), "%.0f", status.capture_fps);
        values[0] = buffer;
        std::snprintf(buffer, sizeof(buffer), "%.0f", status.inference_fps);
        values[1] = buffer;
        std::snprintf(buffer, sizeof(buffer), "%.1f", status.inference_ms);
        values[2] = buffer;
        values[3] = std::to_string(status.detection_count);
        values[4] = std::to_string(status.moves_sent);
        values[5] = std::to_string(status.input_failures);
    } else {
        for (auto& value : values) value = "--";
    }
    for (int index = 0; index < 6; ++index) {
        imkit::KeyValueRow(metric_labels[index], values[index].c_str(), true, o);
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    imkit::TextCaption("CONTEXT", o);
    const auto& settings = app.detection_settings;
    const std::string profile = app.assist_profile_selected.empty() ? "Not selected" : app.assist_profile_selected;
    const std::string output = status.running && !status.mouse_backend.empty()
        ? status.mouse_backend : std::string("Starts with assistance");
    const std::string gain = settings.calibration_enabled && settings.counts_per_pixel > 0.0
        ? "Measured gain" : std::string("FOV / DPI model");
    imkit::KeyValueRow("Hold key", key_label(settings.activation_key).c_str(), false, o);
    imkit::KeyValueRow("Pause key", key_label(settings.pause_key).c_str(), false, o);
    imkit::KeyValueRow("Mouse output", output.c_str(), false, o);
    imkit::KeyValueRow("Profile", profile.c_str(), false, o);
    imkit::KeyValueRow("Aim gain", gain.c_str(), false, o);
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    imkit::TextCaption("SEARCH PAGES", o);
    imkit::SearchField("deck_search", app.search, sizeof(app.search), o);
}

bool matches_search(const char* label, const char* query) {
    if (query == nullptr || query[0] == '\0') return true;
    std::string hay(label == nullptr ? "" : label);
    std::string pin(query);
    std::transform(hay.begin(), hay.end(), hay.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    std::transform(pin.begin(), pin.end(), pin.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return hay.find(pin) != std::string::npos;
}

void draw_page(App& app) {
    const auto o = opts();
    imkit::WorkspaceHeaderView header;
    char eyebrow[32]{};
    std::snprintf(eyebrow, sizeof(eyebrow), "PAGE %02d / %02d", static_cast<int>(app.page) + 1, kPageCount);
    header.eyebrow = eyebrow;
    header.title = page_title(app.page);
    header.description = page_description(app.page);
    header.status = status_text(app.status).c_str();
    header.statusKind = feedback_kind(app.status);
    imkit::Command header_commands[2]{{1, "Copy report", "", app.diagnostics_report.empty(), "Run diagnostics first"},
                                       {2, "Run diagnostics"}};
    if (app.page == Page::Diagnostics) header.actions = Span(header_commands);
    const imkit::StableId command = imkit::WorkspaceHeader("page_header", header, app.toolbar, o);
    if (command == 1) {
        copy_to_clipboard(app, app.diagnostics_report);
        report(app, "Report copied to the clipboard", 1);
    } else if (command == 2) {
        run_diagnostics_action(app);
    }
    switch (app.page) {
    case Page::Assist: draw_assist_page(app); break;
    case Page::AssistSettings: draw_settings_page(app); break;
    case Page::AssistProfiles: draw_profiles_page(app); break;
    case Page::Diagnostics: draw_diagnostics_page(app); break;
    }
}

void draw_overlays(App& app) {
    const ImGuiIO& io = ImGui::GetIO();
    const float scale = g_ui.scale;
    const auto o = opts();

    if (app.notifications_open) {
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 372.0F * scale, 96.0F * scale), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(352.0F * scale, 380.0F * scale), ImGuiCond_Always);
        if (ImGui::Begin("Activity", &app.notifications_open,
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
            ImGui::BeginDisabled(app.activity.empty());
            if (imkit::ActionButton("Clear", imkit::ActionVariant::Ghost, ImVec2(90.0F * scale, 0.0F), o)) {
                app.activity.clear();
                app.unread = 0;
            }
            ImGui::EndDisabled();
            ImGui::Separator();
            if (app.activity.empty()) {
                ImGui::PushTextWrapPos(0.0F);
                imkit::TextCaption("Saved settings, profile changes and detection events appear here.", o);
                ImGui::PopTextWrapPos();
            } else {
                ImGui::BeginChild("activity_scroll", ImVec2(0.0F, 0.0F), ImGuiChildFlags_None);
                int shown = 0;
                for (const auto& entry : app.activity) {
                    if (shown >= 20) break;
                    ImGui::PushTextWrapPos(0.0F);
                    ImGui::TextUnformatted(entry.text.c_str());
                    ImGui::PopTextWrapPos();
                    imkit::TextCaption(relative_time(entry.at).c_str(), o);
                    ImGui::Spacing();
                    ++shown;
                }
                ImGui::EndChild();
            }
        }
        ImGui::End();
    }

    if (app.confirm.pending) {
        ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0.0F, 0.0F), io.DisplaySize,
                                                      ImGui::GetColorU32(ImVec4(0.0F, 0.0F, 0.0F, 0.6F)));
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5F, io.DisplaySize.y * 0.5F), ImGuiCond_Always,
                                ImVec2(0.5F, 0.5F));
        ImGui::SetNextWindowSize(ImVec2(460.0F * scale, 0.0F), ImGuiCond_Always);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize;
        if (ImGui::Begin("##confirm_modal", nullptr, flags)) {
            imkit::TextHeading(app.confirm.title.c_str(), o);
            ImGui::PushTextWrapPos(0.0F);
            ImGui::TextUnformatted(app.confirm.message.c_str());
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            imkit::ActionRowItem choices[]{
                {"Cancel", imkit::ActionVariant::Secondary, true, nullptr},
                {app.confirm.confirm_label.c_str(),
                 app.confirm.danger ? imkit::ActionVariant::Destructive : imkit::ActionVariant::Primary, true, nullptr}};
            const int choice = imkit::ActionButtonRow("confirm_choices", Span(choices), o);
            if (choice == 0 || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                app.confirm.pending = false;
                app.confirm.on_confirm = nullptr;
            } else if (choice == 1) {
                app.confirm.pending = false;
                auto action = std::move(app.confirm.on_confirm);
                app.confirm.on_confirm = nullptr;
                if (action) action();
            }
        }
        ImGui::End();
    }

    const double now = now_seconds();
    app.toasts.erase(std::remove_if(app.toasts.begin(), app.toasts.end(), [now](const Toast& toast) {
                         return now - toast.born > toast.life + 0.45;
                     }),
                     app.toasts.end());
    if (!app.toasts.empty()) {
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 16.0F * scale, io.DisplaySize.y - 16.0F * scale),
                                ImGuiCond_Always, ImVec2(1.0F, 1.0F));
        ImGui::SetNextWindowBgAlpha(0.0F);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0F, 0.0F));
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoFocusOnAppearing |
                                       ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize;
        if (ImGui::Begin("##toasts", nullptr, flags)) {
            std::vector<int> dismissed;
            char id_buffer[32]{};
            for (const auto& toast : app.toasts) {
                std::snprintf(id_buffer, sizeof(id_buffer), "toast_%d", toast.id);
                const double age = now - toast.born;
                if (age > toast.life) continue;
                imkit::Notification note{id_buffer, toast.text.c_str(), tone_kind(toast.tone), 0.0};
                if (imkit::NotificationCard(note, now, o)) dismissed.push_back(toast.id);
                ImGui::Spacing();
            }
            if (!dismissed.empty()) {
                app.toasts.erase(std::remove_if(app.toasts.begin(), app.toasts.end(), [&](const Toast& toast) {
                                     return std::find(dismissed.begin(), dismissed.end(), toast.id) != dismissed.end();
                                 }),
                                 app.toasts.end());
            }
        }
        ImGui::End();
        ImGui::PopStyleVar();
    }
}

void draw_root(App& app) {
    const ImGuiIO& io = ImGui::GetIO();
    const float scale = g_ui.scale;
    const auto o = opts();
    ImGui::SetNextWindowPos(ImVec2(0.0F, 0.0F), ImGuiCond_Always);
    ImGui::SetNextWindowSize(io.DisplaySize, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0F, 0.0F));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0F);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0F);
    ImGui::Begin("##jewware_root", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
                 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(3);

    imkit::AppBarView bar;
    bar.product = "JEWWARE";
    bar.document = "Signal Console";
    bar.context = page_title(app.page);
    bar.status = app.status_line.c_str();
    bar.statusKind = feedback_kind(app.status);
    bar.dirty = app.assist_dirty;
    std::string activity_label = app.unread > 0 ? "Activity (" + std::to_string(app.unread) + ")" : "Activity";
    imkit::Command bar_commands[]{{1, activity_label.c_str()}};
    bar.actions = Span(bar_commands);
    if (imkit::AppBar("jewware_app_bar", bar, app.toolbar, o) == 1) {
        app.notifications_open = !app.notifications_open;
        if (app.notifications_open) app.unread = 0;
    }

    std::vector<imkit::WorkspaceTab> tabs;
    tabs.reserve(kPageCount);
    const imkit::IconId tab_icons[kPageCount]{imkit::IconId::Target, imkit::IconId::Settings,
                                              imkit::IconId::Layers, imkit::IconId::Info};
    for (int index = 0; index < kPageCount; ++index) {
        const auto page = static_cast<Page>(index);
        if (!matches_search(page_title(page), app.search)) continue;
        tabs.push_back(imkit::WorkspaceTab{page_stable(page), page_title(page), "", tab_icons[index]});
    }
    if (!tabs.empty()) {
        const imkit::StableId picked = imkit::WorkspaceTabs(
            "jewware_tabs", std::span<const imkit::WorkspaceTab>(tabs), page_stable(app.page), &g_ui.icons, o);
        if (picked >= 1 && picked <= static_cast<imkit::StableId>(kPageCount)) {
            go_to(app, static_cast<Page>(picked - 1));
        }
    } else {
        imkit::TextCaption("No pages match that search.", o);
    }

    const float top = ImGui::GetCursorPosY();
    const float available_h = std::max(80.0F, io.DisplaySize.y - top);
    const float deck_w = 306.0F * scale;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, g_ui.theme.semantic.surface);
    ImGui::BeginChild("deck", ImVec2(deck_w, available_h), ImGuiChildFlags_None);
    draw_deck(app);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::SameLine(0.0F, 0.0F);
    ImGui::BeginChild("content", ImVec2(0.0F, available_h), ImGuiChildFlags_None);
    draw_page(app);
    ImGui::EndChild();
    ImGui::End();

    draw_overlays(app);
}

// ---------------------------------------------------------------------------
// Frame tick and window procedures
// ---------------------------------------------------------------------------

void tick(App& app) {
    app.status = app.runtime.status();
    if (app.pending_colour != 0) {
        app.pending_colour = 0;
        if (choose_color(app, app.detection_settings.crosshair_color)) {
            mark_assist_dirty(app);
            apply_assist_settings(app);
        }
    }
    if (app.status.calibration_finished && !app.calibration_seen) {
        app.calibration_seen = true;
        if (app.status.calibration_result > 0.0) {
            app.detection_settings.calibration_enabled = true;
            app.detection_settings.counts_per_pixel = app.status.calibration_result;
            mark_assist_dirty(app);
            apply_assist_settings(app);
            char text[128]{};
            std::snprintf(text, sizeof(text), "Calibration complete: %.3f counts per pixel. Save to keep it.",
                          app.status.calibration_result);
            report(app, text, 1);
        }
    }
    if (!app.status.calibrating && !app.status.calibration_finished &&
        !app.status.calibration_message.empty() &&
        app.status.calibration_message != app.last_calibration_message) {
        app.last_calibration_message = app.status.calibration_message;
        report(app, app.status.calibration_message, 2);
    }
    poll_foreground_profile(app);
    const auto now = Clock::now();
    const double overlay_interval = 1.0 / static_cast<double>(std::max(1, app.detection_settings.render_fps));
    if (std::chrono::duration<double>(now - app.last_overlay_refresh).count() >= overlay_interval) {
        app.last_overlay_refresh = now;
        update_overlay(&app, app.status);
    }
}

LRESULT CALLBACK MainProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (ImGui::GetCurrentContext() != nullptr && ImGui_ImplWin32_WndProcHandler(hwnd, message, wparam, lparam)) {
        return 1;
    }
    switch (message) {
    case WM_SIZE:
        if (g_app != nullptr && wparam != SIZE_MINIMIZED) {
            g_resize_pending = true;
            g_resize_width = LOWORD(lparam);
            g_resize_height = HIWORD(lparam);
        }
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
        info->ptMinTrackSize.x = static_cast<LONG>(940.0F * g_ui.scale);
        info->ptMinTrackSize.y = static_cast<LONG>(620.0F * g_ui.scale);
        return 0;
    }
    case WM_DESTROY:
        if (g_app != nullptr) {
            g_app->quit = true;
            g_app->runtime.stop();
            if (g_app->overlay_window != nullptr) {
                DestroyWindow(g_app->overlay_window);
                g_app->overlay_window = nullptr;
            }
        }
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

// ---------------------------------------------------------------------------
// Smoke test: render each page to an offscreen target and verify it
// ---------------------------------------------------------------------------

std::uint64_t hash_pixels(const std::vector<std::uint32_t>& pixels) {
    std::uint64_t hash = 1469598103934665603ULL;
    for (const auto value : pixels) {
        hash ^= value;
        hash *= 1099511628211ULL;
    }
    return hash;
}

bool write_bmp(const std::filesystem::path& path, int width, int height, const std::vector<std::uint32_t>& pixels) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    const auto pixel_bytes = static_cast<std::uint32_t>(pixels.size() * 4U);
    const std::uint32_t file_size = 54U + pixel_bytes;
    const std::uint32_t pixel_offset = 54U;
    const std::uint32_t info_size = 40U;
    const std::int32_t bitmap_width = width;
    const std::int32_t bitmap_height = -height;
    const std::uint16_t planes = 1;
    const std::uint16_t bit_count = 32;
    std::uint8_t header[54]{};
    header[0] = 'B';
    header[1] = 'M';
    std::memcpy(header + 2, &file_size, 4);
    std::memcpy(header + 10, &pixel_offset, 4);
    std::memcpy(header + 14, &info_size, 4);
    std::memcpy(header + 18, &bitmap_width, 4);
    std::memcpy(header + 22, &bitmap_height, 4);
    std::memcpy(header + 26, &planes, 2);
    std::memcpy(header + 28, &bit_count, 2);
    file.write(reinterpret_cast<const char*>(header), sizeof(header));
    file.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixel_bytes));
    return static_cast<bool>(file);
}

bool smoke_test(App& app, Graphics& gfx, const std::filesystem::path& render_directory) {
    constexpr UINT width = 1360;
    constexpr UINT height = 900;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ID3D11Texture2D* target = nullptr;
    if (FAILED(gfx.device->CreateTexture2D(&desc, nullptr, &target)) || target == nullptr) return false;
    ID3D11RenderTargetView* rtv = nullptr;
    if (FAILED(gfx.device->CreateRenderTargetView(target, nullptr, &rtv)) || rtv == nullptr) {
        target->Release();
        return false;
    }
    D3D11_TEXTURE2D_DESC staging_desc = desc;
    staging_desc.Usage = D3D11_USAGE_STAGING;
    staging_desc.BindFlags = 0;
    staging_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* staging = nullptr;
    if (FAILED(gfx.device->CreateTexture2D(&staging_desc, nullptr, &staging)) || staging == nullptr) {
        rtv->Release();
        target->Release();
        return false;
    }

    bool ok = true;
    std::vector<std::uint64_t> hashes;
    std::vector<std::vector<std::uint32_t>> frames;
    for (int index = 0; index < kPageCount && ok; ++index) {
        app.page = static_cast<Page>(index);
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
        imkit::ApplyTheme(g_ui.theme, g_ui.scale);
        ImGui::NewFrame();
        draw_root(app);
        ImGui::Render();
        const float clear[4]{0.027F, 0.031F, 0.039F, 1.0F};
        gfx.context->OMSetRenderTargets(1, &rtv, nullptr);
        D3D11_VIEWPORT viewport{0.0F, 0.0F, static_cast<float>(width), static_cast<float>(height), 0.0F, 1.0F};
        gfx.context->RSSetViewports(1, &viewport);
        gfx.context->ClearRenderTargetView(rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        gfx.context->CopyResource(staging, target);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(gfx.context->Map(staging, 0, D3D11_MAP_READ, 0, &mapped)) || mapped.pData == nullptr) {
            ok = false;
            break;
        }
        std::vector<std::uint32_t> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
        for (UINT y = 0; y < height; ++y) {
            std::memcpy(pixels.data() + static_cast<std::size_t>(y) * width,
                        static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch,
                        static_cast<std::size_t>(width) * sizeof(std::uint32_t));
        }
        gfx.context->Unmap(staging, 0);
        const std::uint32_t blank = pixels.front();
        std::size_t different = 0;
        for (const auto value : pixels) {
            if (value != blank) ++different;
        }
        if (different < pixels.size() / 20U) {
            ok = false;
            break;
        }
        hashes.push_back(hash_pixels(pixels));
        frames.push_back(std::move(pixels));
    }
    gfx.context->OMSetRenderTargets(0, nullptr, nullptr);
    staging->Release();
    target->Release();
    rtv->Release();
    if (!ok) return false;
    std::sort(hashes.begin(), hashes.end());
    if (std::adjacent_find(hashes.begin(), hashes.end()) != hashes.end()) return false;
    if (!render_directory.empty()) {
        std::error_code fs_error;
        std::filesystem::create_directories(render_directory, fs_error);
        if (fs_error) return false;
        static const char* names[kPageCount]{"assist.bmp", "assist-settings.bmp", "assist-profiles.bmp",
                                             "diagnostics.bmp"};
        for (int index = 0; index < kPageCount && index < static_cast<int>(frames.size()); ++index) {
            if (!write_bmp(render_directory / names[index], static_cast<int>(width), static_cast<int>(height),
                           frames[static_cast<std::size_t>(index)])) {
                return false;
            }
        }
    }
    return true;
}

std::filesystem::path executable_directory() {
    std::wstring buffer(32768, L'\0');
    const DWORD count = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (count == 0 || count >= buffer.size()) return std::filesystem::current_path();
    buffer.resize(count);
    return std::filesystem::path(buffer).parent_path();
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR command_line, int show_command) {
    const std::wstring_view arguments(command_line == nullptr ? L"" : command_line);
    const bool smoke_test_mode = arguments.find(L"--smoke-test") != std::wstring_view::npos;
    const bool render_pages = arguments.find(L"--render-pages") != std::wstring_view::npos;
    const auto startup_error = [smoke_test_mode](const wchar_t* message) {
        if (!smoke_test_mode) MessageBoxW(nullptr, message, L"Jewware", MB_ICONERROR | MB_OK);
        OutputDebugStringW(message);
        OutputDebugStringW(L"\n");
        return 1;
    };

    ImGui_ImplWin32_EnableDpiAwareness();
    {
        HDC screen = GetDC(nullptr);
        const float dpi_scale = screen != nullptr
            ? std::clamp(static_cast<float>(GetDeviceCaps(screen, LOGPIXELSX)) / 96.0F, 1.0F, 3.0F)
            : 1.0F;
        if (screen != nullptr) ReleaseDC(nullptr, screen);
        g_ui.scale = dpi_scale;
        g_ui.reduced_motion = query_reduced_motion();
    }

    WNDCLASSEXW overlay_class{sizeof(WNDCLASSEXW)};
    overlay_class.lpfnWndProc = OverlayProc;
    overlay_class.hInstance = instance;
    overlay_class.hbrBackground = nullptr;
    overlay_class.lpszClassName = L"JewwareOverlay";
    if (!RegisterClassExW(&overlay_class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return startup_error(L"Jewware could not register its detection overlay.");
    }
    WNDCLASSEXW window_class{sizeof(WNDCLASSEXW)};
    window_class.lpfnWndProc = MainProc;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = nullptr;
    window_class.lpszClassName = L"JewwareMainWindow";
    if (!RegisterClassExW(&window_class)) {
        return startup_error(L"Jewware could not register its main window.");
    }

    int exit_code = 0;
    {
        App app(executable_directory());
        g_app = &app;
        std::error_code ignored;
        if (!std::filesystem::exists(app.config_path, ignored)) {
            std::string error;
            static_cast<void>(aimtrainer::save_settings_atomic(app.config_path, app.settings, &error));
        }
        if (!std::filesystem::exists(app.assist_config_path, ignored)) {
            std::string error;
            static_cast<void>(aimtrainer::save_detection_settings_atomic(app.assist_config_path,
                                                                         app.detection_settings, &error));
        }
        refresh_assist_profiles(app);
        set_buffer(app.profile_game, sizeof(app.profile_game), app.detection_settings.game_process);

        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        const int work_width = std::max(640, static_cast<int>(work.right - work.left));
        const int work_height = std::max(480, static_cast<int>(work.bottom - work.top));
        const int window_width = std::max(640, std::min(static_cast<int>(std::lround(1380.0F * g_ui.scale)),
                                                        work_width - 40));
        const int window_height = std::max(480, std::min(static_cast<int>(std::lround(880.0F * g_ui.scale)),
                                                         work_height - 64));
        app.window = CreateWindowExW(0, window_class.lpszClassName, L"Jewware",
                                     WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                     work.left + std::max(0, (work_width - window_width) / 2),
                                     work.top + std::max(0, (work_height - window_height) / 2),
                                     window_width, window_height, nullptr, nullptr, instance, nullptr);
        if (app.window == nullptr) {
            g_app = nullptr;
            return startup_error(L"Jewware could not create its main window.");
        }

        Graphics gfx;
        if (!gfx.create(app.window)) {
            DestroyWindow(app.window);
            g_app = nullptr;
            return startup_error(L"Jewware could not initialize Direct3D 11.");
        }

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        ImGui_ImplWin32_Init(app.window);
        ImGui_ImplDX11_Init(gfx.device, gfx.context);
        if (!load_ui_fonts(g_ui.scale)) {
            io.Fonts->AddFontDefault();
        }
        configure_theme();
        create_icon_atlas(gfx.device);
        imkit::ApplyTheme(g_ui.theme, g_ui.scale);

        app.overlay_window = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
            L"JewwareOverlay", L"Jewware detection overlay", WS_POPUP, 0, 0,
            std::max(1, GetSystemMetrics(SM_CXSCREEN)), std::max(1, GetSystemMetrics(SM_CYSCREEN)),
            app.window, nullptr, instance, &app);
        if (app.overlay_window != nullptr) {
            SetLayeredWindowAttributes(app.overlay_window, kTransparentKey, 255, LWA_COLORKEY);
        }

        if (smoke_test_mode) {
            const std::filesystem::path render_directory = render_pages
                ? app.base_directory / L"ui-screens" : std::filesystem::path{};
            if (!smoke_test(app, gfx, render_directory)) {
                exit_code = startup_error(L"The UI render smoke test failed.");
            }
        } else {
            ShowWindow(app.window, show_command);
            UpdateWindow(app.window);
            while (!app.quit) {
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    if (message.message == WM_QUIT) app.quit = true;
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
                if (app.quit) break;
                if (g_resize_pending) {
                    g_resize_pending = false;
                    gfx.resize(g_resize_width, g_resize_height);
                }
                tick(app);
                ImGui_ImplDX11_NewFrame();
                ImGui_ImplWin32_NewFrame();
                imkit::ApplyTheme(g_ui.theme, g_ui.scale);
                ImGui::NewFrame();
                draw_root(app);
                ImGui::Render();
                const float clear[4]{0.027F, 0.031F, 0.039F, 1.0F};
                gfx.context->OMSetRenderTargets(1, &gfx.rtv, nullptr);
                gfx.context->ClearRenderTargetView(gfx.rtv, clear);
                ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
                gfx.swap_chain->Present(1, 0);
            }
            exit_code = 0;
        }

        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        release_icon_atlas();
        gfx.shutdown();
        if (app.window != nullptr && IsWindow(app.window)) DestroyWindow(app.window);
        g_app = nullptr;
    }
    return exit_code;
}
