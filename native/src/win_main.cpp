#include "core.hpp"
#include "runtime.hpp"

#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <objbase.h>
#include <propidl.h>
#include <wincodec.h>

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include <imkit/imkit.h>

#include <d3d11.h>
#include <dxgi.h>

#include <algorithm>
#include <array>
#include <cctype>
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
#include <unordered_map>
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

struct BgFrame {
    ID3D11Texture2D* texture{};
    ID3D11ShaderResourceView* view{};
    int delay_cs{10};
};

struct UiGlobals {
    imkit::Theme theme{};
    imkit::IconAtlas icons{};
    std::vector<ID3D11Texture2D*> icon_textures;
    std::vector<ID3D11ShaderResourceView*> icon_views;
    ImFont* regular{};
    ImFont* medium{};
    ImFont* emphasis{};
    ImFont* display{};
    ImFont* mono{};
    ImFont* blackletter{};
    float scale = 1.0F;
    bool reduced_motion = false;
    bool instant_anim = false;
    ID3D11Device* device{};
    std::vector<BgFrame> bg_frames;
    int bg_width{};
    int bg_height{};
    bool bg_builtin{};
    std::string bg_name;
    double bg_start{};
    bool bg_reload_requested = false;
    float page_anim = 1.0F;
    float alpha = 1.0F;
    float offset_y = 0.0F;
    float nav_y = 0.0F;
    float nav_h = 0.0F;
    float nav_anim = 0.0F;
    bool nav_ready = false;
    std::unordered_map<unsigned int, float> anims;
    bool drag_requested = false;
};

UiGlobals g_ui;
App* g_app = nullptr;
bool g_resize_pending = false;
UINT g_resize_width = 0;
UINT g_resize_height = 0;

// ---------------------------------------------------------------------------
// Services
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
    g_ui.page_anim = 0.0F;
    g_ui.anims.clear();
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
// Detection overlay (GDI layered window)
// ---------------------------------------------------------------------------

void draw_overlay_line(HDC dc, COLORREF color, int width, int x1, int y1, int x2, int y2) {
    HPEN pen = CreatePen(PS_SOLID, width, color);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    MoveToEx(dc, x1, y1, nullptr);
    LineTo(dc, x2, y2);
    SelectObject(dc, old_pen);
    DeleteObject(pen);
}

COLORREF rainbow_color(double hue) {
    const double wrapped = hue - std::floor(hue);
    const double h6 = wrapped * 6.0;
    const int sector = static_cast<int>(h6) % 6;
    const double f = h6 - std::floor(h6);
    const double q = 1.0 - f;
    double r = 0.0, g = 0.0, b = 0.0;
    switch (sector) {
    case 0: r = 1.0; g = f; b = 0.0; break;
    case 1: r = q; g = 1.0; b = 0.0; break;
    case 2: r = 0.0; g = 1.0; b = f; break;
    case 3: r = 0.0; g = q; b = 1.0; break;
    case 4: r = f; g = 0.0; b = 1.0; break;
    default: r = 1.0; g = 0.0; b = q; break;
    }
    return RGB(static_cast<int>(r * 255.0 + 0.5), static_cast<int>(g * 255.0 + 0.5),
               static_cast<int>(b * 255.0 + 0.5));
}

void draw_rainbow_box(HDC dc, int width, int left, int top, int right, int bottom, double time) {
    const double w = std::max(1, right - left);
    const double h = std::max(1, bottom - top);
    const double perimeter = (w + h) * 2.0;
    const int segments = std::clamp(static_cast<int>(perimeter / 10.0), 24, 320);
    const double phase = time * 0.22;
    int previous_x = left;
    int previous_y = top;
    for (int index = 1; index <= segments; ++index) {
        const double distance = perimeter * static_cast<double>(index) / static_cast<double>(segments);
        int x = left;
        int y = top;
        if (distance <= w) {
            x = left + static_cast<int>(distance);
            y = top;
        } else if (distance <= w + h) {
            x = right;
            y = top + static_cast<int>(distance - w);
        } else if (distance <= w + h + w) {
            x = right - static_cast<int>(distance - w - h);
            y = bottom;
        } else {
            x = left;
            y = bottom - static_cast<int>(distance - w - h - w);
        }
        draw_overlay_line(dc, rainbow_color(phase + static_cast<double>(index) / segments), width,
                          previous_x, previous_y, x, y);
        previous_x = x;
        previous_y = y;
    }
}

struct OverlayBox {
    int left{};
    int top{};
    int right{};
    int bottom{};
};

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
    if (settings.show_boxes) {
        // One box per detected thing: heads inside a body box are folded into that single body box,
        // and the outline is rainbow instead of a fixed colour.
        std::vector<OverlayBox> boxes;
        for (const auto& detection : status.detections) {
            OverlayBox box{status.overlay_x + static_cast<int>(std::lround(detection.left)),
                           status.overlay_y + static_cast<int>(std::lround(detection.top)),
                           status.overlay_x + static_cast<int>(std::lround(detection.right)),
                           status.overlay_y + static_cast<int>(std::lround(detection.bottom))};
            if (detection.class_id != 0) {
                const int cx = (box.left + box.right) / 2;
                const int cy = (box.top + box.bottom) / 2;
                bool contained = false;
                for (const auto& other : status.detections) {
                    if (other.class_id != 0) continue;
                    const int left = status.overlay_x + static_cast<int>(std::lround(other.left));
                    const int top = status.overlay_y + static_cast<int>(std::lround(other.top));
                    const int right = status.overlay_x + static_cast<int>(std::lround(other.right));
                    const int bottom = status.overlay_y + static_cast<int>(std::lround(other.bottom));
                    if (cx >= left - 10 && cx <= right + 10 && cy >= top - 10 && cy <= bottom + 10) {
                        contained = true;
                        break;
                    }
                }
                if (contained) continue;
            }
            boxes.push_back(box);
        }
        const double time = static_cast<double>(GetTickCount64()) / 1000.0;
        for (const auto& box : boxes) {
            draw_rainbow_box(dc, std::max(2, settings.crosshair_width + 1), box.left, box.top, box.right, box.bottom,
                             time);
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
// Presentation
// ---------------------------------------------------------------------------

const char* page_title(Page page) {
    switch (page) {
    case Page::Assist: return "Aimbot";
    case Page::AssistSettings: return "Settings";
    case Page::AssistProfiles: return "Profiles";
    case Page::Diagnostics: return "Diagnostics";
    }
    return "";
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

std::string path_to_utf8(const std::filesystem::path& path) {
    const std::wstring wide = path.wstring();
    if (wide.empty()) return {};
    const int count = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), nullptr, 0,
                                          nullptr, nullptr);
    if (count <= 0) return {};
    std::string result(static_cast<std::size_t>(count), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), result.data(), count, nullptr,
                        nullptr);
    return result;
}

struct UiFontSet {
    std::string name;
    ImFont* regular{};
    ImFont* bold{};
};

std::vector<UiFontSet> g_font_sets;

bool load_ui_fonts(float dpi_scale, const std::filesystem::path& base) {
    ImGuiIO& io = ImGui::GetIO();
    const float size = 18.0F * dpi_scale;
    auto load_file = [&](const std::filesystem::path& path, float px) -> ImFont* {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec) || ec) return nullptr;
        return io.Fonts->AddFontFromFileTTF(path_to_utf8(path).c_str(), px);
    };
    const auto fonts = base / L"fonts";
    struct FontDefinition {
        const char* name;
        const wchar_t* regular_file;
        const wchar_t* bold_file;
    };
    const FontDefinition definitions[] = {
        {"Gothic Valentine", L"GothicValentine.ttf", nullptr},
        {"Poppins", L"Poppins-Regular.ttf", L"Poppins-SemiBold.ttf"},
        {"Rajdhani", L"Rajdhani-Regular.ttf", L"Rajdhani-SemiBold.ttf"},
        {"Bebas Neue", L"BebasNeue-Regular.ttf", nullptr},
        {"Orbitron", L"Orbitron.ttf", nullptr},
        {"Space Grotesk", L"SpaceGrotesk.ttf", nullptr},
        {"Playfair Display", L"PlayfairDisplay.ttf", nullptr},
        {"Cinzel", L"Cinzel.ttf", nullptr},
        {"Creepster", L"Creepster-Regular.ttf", nullptr},
        {"Pacifico", L"Pacifico-Regular.ttf", nullptr},
        {"JetBrains Mono", L"JetBrainsMono.ttf", nullptr},
        {"Russo One", L"RussoOne-Regular.ttf", nullptr}
    };
    g_font_sets.clear();
    for (const auto& definition : definitions) {
        ImFont* regular = load_file(fonts / definition.regular_file, size);
        if (regular == nullptr) continue;
        ImFont* bold = definition.bold_file != nullptr ? load_file(fonts / definition.bold_file, size) : nullptr;
        g_font_sets.push_back(UiFontSet{definition.name, regular, bold != nullptr ? bold : regular});
    }
    g_ui.blackletter = load_file(fonts / L"UnifrakturCook-Bold.ttf", size * 4.0F);
    g_ui.mono = load_file(fonts / L"JetBrainsMono.ttf", size);

    std::wstring fonts_dir(MAX_PATH, L'\0');
    const UINT length = GetWindowsDirectoryW(fonts_dir.data(), MAX_PATH);
    if (length > 0 && length < MAX_PATH) {
        fonts_dir.resize(length);
        fonts_dir += L"\\Fonts\\";
        auto win = [&](const wchar_t* file) -> ImFont* {
            return load_file(std::filesystem::path(fonts_dir + file), size);
        };
        if (g_font_sets.empty()) {
            ImFont* fallback = win(L"segoeui.ttf");
            ImFont* bold = win(L"segoeuib.ttf");
            if (fallback != nullptr) {
                g_font_sets.push_back(UiFontSet{"Segoe UI", fallback, bold != nullptr ? bold : fallback});
            }
        }
        if (g_ui.mono == nullptr) g_ui.mono = win(L"consola.ttf");
    }
    if (g_font_sets.empty()) return false;
    if (g_ui.blackletter == nullptr) g_ui.blackletter = g_font_sets.front().bold;
    if (g_ui.mono == nullptr) g_ui.mono = g_font_sets.front().regular;
    g_ui.regular = g_font_sets.front().regular;
    g_ui.medium = g_ui.regular;
    g_ui.emphasis = g_font_sets.front().bold;
    g_ui.display = g_ui.emphasis;
    return true;
}

void apply_font_selection(const std::string& name) {
    if (g_font_sets.empty()) return;
    const UiFontSet* chosen = &g_font_sets.front();
    for (const auto& set : g_font_sets) {
        if (set.name == name) {
            chosen = &set;
            break;
        }
    }
    g_ui.regular = chosen->regular;
    g_ui.medium = chosen->regular;
    g_ui.emphasis = chosen->bold;
    g_ui.display = chosen->bold;
    g_ui.theme.fonts.regular = g_ui.regular;
    g_ui.theme.fonts.emphasis = g_ui.emphasis;
    g_ui.theme.fonts.display = g_ui.display;
    g_ui.theme.fonts.numeric = g_ui.mono;
}

void configure_theme() {
    imkit::BrandPalette brand;
    brand.canvas = ImVec4(0.031F, 0.031F, 0.043F, 1.0F);
    brand.surface = ImVec4(0.055F, 0.055F, 0.075F, 1.0F);
    brand.raised = ImVec4(0.075F, 0.073F, 0.098F, 1.0F);
    brand.crown = ImVec4(0.043F, 0.043F, 0.059F, 1.0F);
    brand.border = ImVec4(0.85F, 0.85F, 0.92F, 0.16F);
    brand.text = ImVec4(0.957F, 0.953F, 0.973F, 1.0F);
    brand.textSecondary = ImVec4(0.66F, 0.66F, 0.72F, 1.0F);
    brand.accent = ImVec4(0.706F, 0.294F, 1.0F, 1.0F);
    brand.success = ImVec4(0.42F, 0.89F, 0.68F, 1.0F);
    brand.warning = ImVec4(0.96F, 0.76F, 0.41F, 1.0F);
    brand.error = ImVec4(1.0F, 0.48F, 0.56F, 1.0F);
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
// Background: image / GIF loader, adjustments and built-in art
// ---------------------------------------------------------------------------

void blur_rgba(std::vector<std::uint8_t>& pixels, int w, int h, int radius) {
    if (radius <= 0 || w <= 0 || h <= 0) return;
    std::vector<std::uint8_t> temp(pixels.size());
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int sum[4]{};
            int samples = 0;
            for (int k = -radius; k <= radius; ++k) {
                const int sx = std::clamp(x + k, 0, w - 1);
                const auto* p = pixels.data() + (static_cast<std::size_t>(y) * w + sx) * 4U;
                for (int c = 0; c < 4; ++c) sum[c] += p[c];
                ++samples;
            }
            auto* dst = temp.data() + (static_cast<std::size_t>(y) * w + x) * 4U;
            for (int c = 0; c < 4; ++c) dst[c] = static_cast<std::uint8_t>(sum[c] / samples);
        }
    }
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int sum[4]{};
            int samples = 0;
            for (int k = -radius; k <= radius; ++k) {
                const int sy = std::clamp(y + k, 0, h - 1);
                const auto* p = temp.data() + (static_cast<std::size_t>(sy) * w + x) * 4U;
                for (int c = 0; c < 4; ++c) sum[c] += p[c];
                ++samples;
            }
            auto* dst = pixels.data() + (static_cast<std::size_t>(y) * w + x) * 4U;
            for (int c = 0; c < 4; ++c) dst[c] = static_cast<std::uint8_t>(sum[c] / samples);
        }
    }
}

struct BackgroundRng {
    std::uint32_t state;
    std::uint32_t next() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }
    float unit() { return static_cast<float>(next() & 0xFFFFFFu) / 16777216.0F; }
};

void make_builtin_leopard(int w, int h, int blur, std::vector<std::uint8_t>& pixels) {
    pixels.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U, 255);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const int noise = static_cast<int>(std::sin(x * 0.37F) * 3.0F + std::sin(y * 0.61F) * 3.0F +
                                                std::sin((x + y) * 0.19F) * 2.0F);
            const int v = std::clamp(108 + noise, 0, 255);
            auto* p = pixels.data() + (static_cast<std::size_t>(y) * w + x) * 4U;
            p[0] = p[1] = p[2] = static_cast<std::uint8_t>(v);
            p[3] = 255;
        }
    }
    BackgroundRng rng{0x1F123BB5u};
    struct Rosette {
        float cx, cy, rx, ry, rot, phase;
    };
    std::vector<Rosette> rosettes;
    for (int i = 0; i < 84; ++i) {
        Rosette spot{};
        spot.cx = rng.unit() * static_cast<float>(w);
        spot.cy = rng.unit() * static_cast<float>(h);
        spot.rx = 20.0F + rng.unit() * 22.0F;
        spot.ry = spot.rx * (0.72F + rng.unit() * 0.22F);
        spot.rot = rng.unit() * 6.2831853F;
        spot.phase = rng.unit() * 6.2831853F;
        rosettes.push_back(spot);
    }
    for (const auto& spot : rosettes) {
        const float cosr = std::cos(spot.rot), sinr = std::sin(spot.rot);
        const int reach = static_cast<int>(std::max(spot.rx, spot.ry) * 1.4F);
        const int x0 = std::max(0, static_cast<int>(spot.cx) - reach);
        const int x1 = std::min(w - 1, static_cast<int>(spot.cx) + reach);
        const int y0 = std::max(0, static_cast<int>(spot.cy) - reach);
        const int y1 = std::min(h - 1, static_cast<int>(spot.cy) + reach);
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const float dx = static_cast<float>(x) - spot.cx;
                const float dy = static_cast<float>(y) - spot.cy;
                const float lx = (dx * cosr + dy * sinr) / spot.rx;
                const float ly = (-dx * sinr + dy * cosr) / spot.ry;
                const float d = std::sqrt(lx * lx + ly * ly);
                const float band = std::fabs(d - 1.0F);
                float ring = 1.0F - std::clamp((band - 0.16F) / 0.13F, 0.0F, 1.0F);
                if (band <= 0.16F) ring = 1.0F;
                if (ring <= 0.0F) continue;
                const float angle = std::atan2(ly, lx);
                const float gap = std::sin(angle * 3.0F + spot.phase) * 0.6F + std::sin(angle * 5.0F - spot.phase) * 0.4F;
                if (gap > 0.72F) ring *= 0.25F;
                const float center = d < 0.42F ? 1.0F - d / 0.42F : 0.0F;
                auto* p = pixels.data() + (static_cast<std::size_t>(y) * w + x) * 4U;
                const float darken = std::max(ring * 0.92F, center * 0.45F);
                for (int c = 0; c < 3; ++c) {
                    const float target = c == 2 ? 16.0F : 14.0F;
                    p[c] = static_cast<std::uint8_t>(static_cast<float>(p[c]) * (1.0F - darken) + target * darken);
                }
            }
        }
    }
    for (int i = 0; i < 70; ++i) {
        const float cx = rng.unit() * static_cast<float>(w);
        const float cy = rng.unit() * static_cast<float>(h);
        const float radius = 4.0F + rng.unit() * 6.0F;
        const int x0 = std::max(0, static_cast<int>(cx - radius - 1.0F));
        const int x1 = std::min(w - 1, static_cast<int>(cx + radius + 1.0F));
        const int y0 = std::max(0, static_cast<int>(cy - radius - 1.0F));
        const int y1 = std::min(h - 1, static_cast<int>(cy + radius + 1.0F));
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const float d = std::hypot(static_cast<float>(x) - cx, static_cast<float>(y) - cy);
                const float a = 1.0F - std::clamp((d - radius) / 1.5F, 0.0F, 1.0F);
                if (a <= 0.0F) continue;
                auto* p = pixels.data() + (static_cast<std::size_t>(y) * w + x) * 4U;
                for (int c = 0; c < 3; ++c) {
                    p[c] = static_cast<std::uint8_t>(static_cast<float>(p[c]) * (1.0F - a * 0.9F) + 12.0F * a * 0.9F);
                }
            }
        }
    }
    blur_rgba(pixels, w, h, blur);
}

struct DecodedFrame {
    std::vector<std::uint8_t> rgba;
    int delay_cs{};
};

bool decode_image_file(const std::filesystem::path& path, std::vector<DecodedFrame>& frames, int& out_width,
                       int& out_height) {
    frames.clear();
    IWICImagingFactory* factory = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        factory == nullptr) {
        return false;
    }
    IWICBitmapDecoder* decoder = nullptr;
    const HRESULT decode_hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                                 WICDecodeMetadataCacheOnLoad, &decoder);
    if (FAILED(decode_hr) || decoder == nullptr) {
        factory->Release();
        return false;
    }
    UINT frame_count = 0;
    decoder->GetFrameCount(&frame_count);
    if (frame_count == 0) {
        decoder->Release();
        factory->Release();
        return false;
    }
    UINT canvas_w = 0, canvas_h = 0;
    {
        IWICBitmapFrameDecode* first = nullptr;
        if (SUCCEEDED(decoder->GetFrame(0, &first)) && first != nullptr) {
            first->GetSize(&canvas_w, &canvas_h);
            first->Release();
        }
    }
    if (canvas_w == 0 || canvas_h == 0 || canvas_w > 8192 || canvas_h > 8192) {
        decoder->Release();
        factory->Release();
        return false;
    }
    out_width = static_cast<int>(canvas_w);
    out_height = static_cast<int>(canvas_h);
    const std::size_t frame_bytes = static_cast<std::size_t>(canvas_w) * static_cast<std::size_t>(canvas_h) * 4U;
    UINT max_frames = std::min<UINT>(frame_count, 240U);
    const std::size_t budget = 160ULL * 1024ULL * 1024ULL;
    if (frame_bytes > 0) {
        max_frames = std::min<UINT>(max_frames,
                                    static_cast<UINT>(std::max<std::size_t>(1, budget / frame_bytes)));
    }
    std::vector<std::uint8_t> canvas(frame_bytes, 0);
    std::vector<std::uint8_t> saved;
    UINT previous_left = 0, previous_top = 0, previous_width = 0, previous_height = 0, previous_disposal = 0;
    for (UINT index = 0; index < max_frames; ++index) {
        IWICBitmapFrameDecode* frame = nullptr;
        if (FAILED(decoder->GetFrame(index, &frame)) || frame == nullptr) break;
        UINT fw = 0, fh = 0;
        frame->GetSize(&fw, &fh);
        UINT left = 0, top = 0, delay = 0, disposal = 0;
        bool transparent = false;
        IWICMetadataQueryReader* reader = nullptr;
        if (SUCCEEDED(frame->GetMetadataQueryReader(&reader)) && reader != nullptr) {
            auto read_uint = [&](const wchar_t* name, UINT fallback) -> UINT {
                PROPVARIANT value{};
                UINT result = fallback;
                if (SUCCEEDED(reader->GetMetadataByName(name, &value))) {
                    if (value.vt == VT_UI2) result = value.uiVal;
                    else if (value.vt == VT_UI4) result = value.ulVal;
                    else if (value.vt == VT_UI1) result = value.bVal;
                    else if (value.vt == VT_BOOL) result = value.boolVal != VARIANT_FALSE ? 1U : 0U;
                }
                return result;
            };
            left = read_uint(L"/imgdesc/Left", 0);
            top = read_uint(L"/imgdesc/Top", 0);
            delay = read_uint(L"/grctlext/Delay", frame_count > 1 ? 10U : 0U);
            disposal = read_uint(L"/grctlext/Disposal", 0U);
            transparent = read_uint(L"/grctlext/TransparencyFlag", 0U) != 0U;
            reader->Release();
        }
        if (index > 0 && previous_disposal == 2) {
            for (UINT py = previous_top; py < previous_top + previous_height && py < canvas_h; ++py) {
                if (previous_left >= canvas_w) break;
                const UINT count_px = std::min(previous_width, canvas_w - previous_left);
                auto* row = canvas.data() + (static_cast<std::size_t>(py) * canvas_w + previous_left) * 4U;
                std::memset(row, 0, static_cast<std::size_t>(count_px) * 4U);
            }
        } else if (index > 0 && previous_disposal == 3 && saved.size() == canvas.size()) {
            canvas = saved;
        }
        if (disposal == 3) saved = canvas;
        IWICFormatConverter* converter = nullptr;
        HRESULT hr = E_FAIL;
        std::vector<std::uint8_t> pixels;
        if (SUCCEEDED(factory->CreateFormatConverter(&converter)) && converter != nullptr) {
            hr = converter->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                       WICBitmapPaletteTypeCustom);
            if (SUCCEEDED(hr)) {
                pixels.resize(static_cast<std::size_t>(fw) * static_cast<std::size_t>(fh) * 4U);
                hr = converter->CopyPixels(nullptr, fw * 4U, static_cast<UINT>(pixels.size()), pixels.data());
            }
            converter->Release();
        }
        frame->Release();
        if (FAILED(hr)) break;
        for (UINT fy = 0; fy < fh && top + fy < canvas_h; ++fy) {
            for (UINT fx = 0; fx < fw && left + fx < canvas_w; ++fx) {
                const auto* src = pixels.data() + (static_cast<std::size_t>(fy) * fw + fx) * 4U;
                const std::uint8_t alpha = src[3];
                if (transparent && alpha == 0) continue;
                auto* dst = canvas.data() + (static_cast<std::size_t>(top + fy) * canvas_w + (left + fx)) * 4U;
                dst[0] = src[2];
                dst[1] = src[1];
                dst[2] = src[0];
                dst[3] = alpha;
            }
        }
        DecodedFrame decoded;
        decoded.rgba = canvas;
        decoded.delay_cs = static_cast<int>(delay);
        frames.push_back(std::move(decoded));
        previous_left = left;
        previous_top = top;
        previous_width = fw;
        previous_height = fh;
        previous_disposal = disposal;
    }
    decoder->Release();
    factory->Release();
    return !frames.empty();
}

void ui_release_background() {
    for (auto& frame : g_ui.bg_frames) {
        if (frame.view != nullptr) frame.view->Release();
        if (frame.texture != nullptr) frame.texture->Release();
    }
    g_ui.bg_frames.clear();
    g_ui.bg_width = 0;
    g_ui.bg_height = 0;
    g_ui.bg_builtin = false;
    g_ui.bg_name.clear();
}

bool upload_background_frame(ID3D11Device* device, const std::vector<std::uint8_t>& rgba, int w, int h, int delay_cs,
                             BgFrame& out) {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(w);
    desc.Height = static_cast<UINT>(h);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{};
    data.pSysMem = rgba.data();
    data.SysMemPitch = static_cast<UINT>(w * 4);
    ID3D11Texture2D* texture = nullptr;
    if (FAILED(device->CreateTexture2D(&desc, &data, &texture)) || texture == nullptr) return false;
    ID3D11ShaderResourceView* view = nullptr;
    D3D11_SHADER_RESOURCE_VIEW_DESC view_desc{};
    view_desc.Format = desc.Format;
    view_desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    view_desc.Texture2D.MipLevels = 1;
    if (FAILED(device->CreateShaderResourceView(texture, &view_desc, &view)) || view == nullptr) {
        texture->Release();
        return false;
    }
    out.texture = texture;
    out.view = view;
    out.delay_cs = delay_cs;
    return true;
}

std::filesystem::path detect_background_file(const App& app) {
    std::error_code ec;
    if (!app.detection_settings.background_image.empty()) {
        const auto chosen = app.base_directory / std::filesystem::path(app.detection_settings.background_image);
        if (std::filesystem::is_regular_file(chosen, ec) && !ec) return chosen;
        ec.clear();
    }
    const wchar_t* names[] = {L"background.gif", L"background.png", L"background.jpg", L"background.jpeg",
                              L"background.bmp", L"background.webp"};
    for (const auto* name : names) {
        const auto candidate = app.base_directory / name;
        if (std::filesystem::is_regular_file(candidate, ec) && !ec) return candidate;
        ec.clear();
    }
    return {};
}

std::string background_label(const App& app) {
    const auto file = detect_background_file(app);
    if (!file.empty()) return path_to_utf8(file.filename());
    return "Built-in backdrop";
}

void ui_load_background(App& app) {
    if (g_ui.device == nullptr) return;
    ui_release_background();
    g_ui.bg_start = now_seconds();
    const int blur = std::clamp(static_cast<int>(std::lround(app.detection_settings.background_blur)), 0, 30);
    const auto file = detect_background_file(app);
    if (!file.empty()) {
        std::vector<DecodedFrame> frames;
        int width = 0, height = 0;
        if (decode_image_file(file, frames, width, height)) {
            bool ok = true;
            int index = 0;
            for (auto& decoded : frames) {
                if (blur > 0) blur_rgba(decoded.rgba, width, height, blur);
                BgFrame frame;
                const int delay = frames.size() > 1 ? std::clamp(decoded.delay_cs > 0 ? decoded.delay_cs : 10, 2, 100) : 0;
                if (!upload_background_frame(g_ui.device, decoded.rgba, width, height, delay, frame)) {
                    ok = false;
                    break;
                }
                g_ui.bg_frames.push_back(frame);
                ++index;
            }
            if (ok && !g_ui.bg_frames.empty()) {
                g_ui.bg_width = width;
                g_ui.bg_height = height;
                g_ui.bg_builtin = false;
                g_ui.bg_name = path_to_utf8(file.filename());
                if (g_ui.bg_frames.size() == 1) g_ui.bg_frames[0].delay_cs = 0;
                return;
            }
            ui_release_background();
        }
    }
    constexpr int width = 1024;
    constexpr int height = 600;
    std::vector<std::uint8_t> pixels;
    make_builtin_leopard(width, height, blur, pixels);
    BgFrame frame;
    if (upload_background_frame(g_ui.device, pixels, width, height, 0, frame)) {
        g_ui.bg_frames.push_back(frame);
        g_ui.bg_width = width;
        g_ui.bg_height = height;
        g_ui.bg_builtin = true;
        g_ui.bg_name = "Built-in backdrop";
    }
}

bool choose_background_image(App& app) {
    wchar_t file[MAX_PATH]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = app.window;
    dialog.lpstrFilter = L"Images\0*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.webp\0All files\0*.*\0";
    dialog.lpstrFile = file;
    dialog.nMaxFile = MAX_PATH;
    dialog.lpstrTitle = L"Choose a background image";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&dialog)) return false;
    const std::filesystem::path source(file);
    std::string extension = source.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    bool valid_ext = extension.size() >= 2 && extension.size() <= 6 && extension.front() == '.';
    if (valid_ext) {
        for (std::size_t i = 1; i < extension.size(); ++i) {
            if (!std::isalnum(static_cast<unsigned char>(extension[i]))) { valid_ext = false; break; }
        }
    }
    if (!valid_ext) extension = ".png";
    const std::filesystem::path target = app.base_directory / (L"background_custom" + std::wstring(extension.begin(), extension.end()));
    std::error_code ec;
    std::filesystem::copy_file(source, target, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        report(app, "Could not copy the background image: " + ec.message(), 3);
        return false;
    }
    app.detection_settings.background_image = path_to_utf8(target.filename());
    mark_assist_dirty(app);
    apply_assist_settings(app);
    ui_load_background(app);
    report(app, "Background image set to " + path_to_utf8(source.filename()), 1);
    return true;
}

const BgFrame* ui_background_frame() {
    if (g_ui.bg_frames.empty()) return nullptr;
    if (g_ui.bg_frames.size() == 1) return &g_ui.bg_frames[0];
    int total = 0;
    for (const auto& frame : g_ui.bg_frames) total += std::max(2, frame.delay_cs);
    if (total <= 0) return &g_ui.bg_frames[0];
    const double elapsed = now_seconds() - g_ui.bg_start;
    int position = static_cast<int>(std::fmod(elapsed * 100.0, static_cast<double>(total)));
    for (const auto& frame : g_ui.bg_frames) {
        position -= std::max(2, frame.delay_cs);
        if (position < 0) return &frame;
    }
    return &g_ui.bg_frames.back();
}

// ---------------------------------------------------------------------------
// Drawing helpers
// ---------------------------------------------------------------------------

ImU32 c_white(float a) { return IM_COL32(255, 255, 255, static_cast<int>(std::clamp(a, 0.0F, 1.0F) * 255.0F)); }
ImU32 c_black(float a) { return IM_COL32(0, 0, 0, static_cast<int>(std::clamp(a, 0.0F, 1.0F) * 255.0F)); }
ImU32 c_accent(float a = 1.0F) { return IM_COL32(180, 75, 255, static_cast<int>(std::clamp(a, 0.0F, 1.0F) * 255.0F)); }
ImU32 c_accent2(float a = 1.0F) { return IM_COL32(197, 107, 255, static_cast<int>(std::clamp(a, 0.0F, 1.0F) * 255.0F)); }
ImU32 c_accent_deep(float a = 1.0F) { return IM_COL32(142, 44, 240, static_cast<int>(std::clamp(a, 0.0F, 1.0F) * 255.0F)); }
ImU32 c_mint(float a = 1.0F) { return IM_COL32(107, 227, 174, static_cast<int>(std::clamp(a, 0.0F, 1.0F) * 255.0F)); }
ImU32 c_amber(float a = 1.0F) { return IM_COL32(245, 193, 104, static_cast<int>(std::clamp(a, 0.0F, 1.0F) * 255.0F)); }
ImU32 c_rose(float a = 1.0F) { return IM_COL32(255, 122, 144, static_cast<int>(std::clamp(a, 0.0F, 1.0F) * 255.0F)); }

ImU32 fade_color(ImU32 color, float alpha) {
    const ImU32 current = (color >> IM_COL32_A_SHIFT) & 0xFF;
    const ImU32 next = static_cast<ImU32>(std::clamp(static_cast<float>(current) * alpha, 0.0F, 255.0F));
    return (color & ~IM_COL32_A_MASK) | (next << IM_COL32_A_SHIFT);
}
ImU32 sh(ImU32 color) { return g_ui.alpha >= 0.999F ? color : fade_color(color, g_ui.alpha); }

ImU32 mix_color(ImU32 from, ImU32 to, float t) {
    t = std::clamp(t, 0.0F, 1.0F);
    const auto channel = [&](int shift) {
        const float a = static_cast<float>((from >> shift) & 0xFF);
        const float b = static_cast<float>((to >> shift) & 0xFF);
        return static_cast<ImU32>(std::clamp(a + (b - a) * t, 0.0F, 255.0F));
    };
    return channel(0) | (channel(8) << 8) | (channel(16) << 16) | (channel(24) << 24);
}

float clamp01(float value) { return std::clamp(value, 0.0F, 1.0F); }
float ease_out(float t) {
    t = clamp01(t);
    return 1.0F - (1.0F - t) * (1.0F - t) * (1.0F - t);
}

float ui_dt() {
    if (g_ui.instant_anim) return 1.0F;
    const float dt = ImGui::GetIO().DeltaTime;
    return dt > 0.0001F ? std::min(dt, 0.05F) : 1.0F / 60.0F;
}

float anim_to(float& value, float target, float speed) {
    if (g_ui.instant_anim) {
        value = target;
        return value;
    }
    const float step = 1.0F - std::exp(-speed * ui_dt());
    value += (target - value) * std::clamp(step, 0.0F, 1.0F);
    if (std::fabs(target - value) < 0.0004F) value = target;
    return value;
}

float anim_on(const char* id, bool on, float speed = 16.0F) {
    const ImGuiID key = ImGui::GetID(id);
    float& value = g_ui.anims[key];
    return anim_to(value, on ? 1.0F : 0.0F, speed);
}

float sc(float value) { return value * g_ui.scale; }

ImVec2 text_measure(ImFont* font, float px, const std::string& value) {
    if (font == nullptr || value.empty()) return ImVec2(0.0F, 0.0F);
    return font->CalcTextSizeA(px * g_ui.scale, FLT_MAX, 0.0F, value.c_str(), value.c_str() + value.size());
}

void draw_text(ImDrawList* dl, ImFont* font, float px, ImVec2 pos, ImU32 color, const std::string& value) {
    if (font == nullptr || value.empty()) return;
    dl->AddText(font, px * g_ui.scale, ImVec2(std::floor(pos.x), std::floor(pos.y)), sh(color), value.c_str(),
                value.c_str() + value.size());
}

void draw_text_fixed(ImDrawList* dl, ImFont* font, float px, ImVec2 pos, ImU32 color, const std::string& value) {
    if (font == nullptr || value.empty()) return;
    dl->AddText(font, px, ImVec2(std::floor(pos.x), std::floor(pos.y)), color, value.c_str(),
                value.c_str() + value.size());
}

void draw_text_centered(ImDrawList* dl, ImFont* font, float px, ImVec2 center, ImU32 color, const std::string& value) {
    const ImVec2 size = text_measure(font, px, value);
    draw_text(dl, font, px, ImVec2(center.x - size.x * 0.5F, center.y - size.y * 0.5F), color, value);
}

enum class UiIcon {
    None, Bolt, Gear, Target, Sliders, Layers, Info, Keyboard, Timer, Gauge, Crosshair, Scope,
    Search, Bell, Check, Close, Folder, Trash, Copy, Refresh, Pulse, Play, Pause, Stop, Eye, Monitor, Chevron
};

void draw_ui_icon(ImDrawList* dl, UiIcon icon, ImVec2 center, float size, ImU32 color, float thickness = 1.8F) {
    const float u = size / 24.0F;
    const float x = center.x - size * 0.5F;
    const float y = center.y - size * 0.5F;
    const auto P = [&](float px, float py) { return ImVec2(x + px * u, y + py * u); };
    const ImU32 c = sh(color);
    const float th = std::max(1.0F, thickness * u);
    switch (icon) {
    case UiIcon::Bolt: {
        const ImVec2 pts[] = {P(13.7F, 2.2F), P(4.8F, 13.6F), P(10.9F, 13.6F), P(9.3F, 21.8F), P(19.2F, 9.6F), P(13.1F, 9.6F)};
        dl->AddConvexPolyFilled(pts, 6, c);
        break;
    }
    case UiIcon::Gear:
        dl->AddCircle(center, 3.1F * u, c, 16, th);
        for (int i = 0; i < 8; ++i) {
            const float angle = static_cast<float>(i) * 0.785398F;
            dl->AddLine(P(12.0F + std::cos(angle) * 6.2F, 12.0F + std::sin(angle) * 6.2F),
                        P(12.0F + std::cos(angle) * 9.0F, 12.0F + std::sin(angle) * 9.0F), c, th);
        }
        break;
    case UiIcon::Target:
        dl->AddCircle(center, 8.4F * u, c, 28, th);
        dl->AddCircle(center, 4.2F * u, c, 20, th);
        dl->AddCircleFilled(center, 1.3F * u, c);
        break;
    case UiIcon::Sliders:
        dl->AddLine(P(3.0F, 6.5F), P(21.0F, 6.5F), c, th);
        dl->AddLine(P(3.0F, 12.0F), P(21.0F, 12.0F), c, th);
        dl->AddLine(P(3.0F, 17.5F), P(21.0F, 17.5F), c, th);
        dl->AddCircleFilled(P(9.0F, 6.5F), 2.2F * u, c);
        dl->AddCircleFilled(P(15.5F, 12.0F), 2.2F * u, c);
        dl->AddCircleFilled(P(7.0F, 17.5F), 2.2F * u, c);
        break;
    case UiIcon::Layers: {
        const ImVec2 a[] = {P(12.0F, 3.2F), P(21.0F, 7.6F), P(12.0F, 12.0F), P(3.0F, 7.6F)};
        dl->AddPolyline(a, 4, c, th, ImDrawFlags_Closed);
        const ImVec2 b[] = {P(3.4F, 12.2F), P(12.0F, 16.4F), P(20.6F, 12.2F)};
        dl->AddPolyline(b, 3, c, th, 0);
        const ImVec2 d[] = {P(3.4F, 16.2F), P(12.0F, 20.4F), P(20.6F, 16.2F)};
        dl->AddPolyline(d, 3, c, th, 0);
        break;
    }
    case UiIcon::Info:
        dl->AddCircle(center, 8.8F * u, c, 28, th);
        dl->AddLine(P(12.0F, 11.0F), P(12.0F, 16.2F), c, th);
        dl->AddCircleFilled(P(12.0F, 7.8F), 1.15F * u, c);
        break;
    case UiIcon::Keyboard:
        dl->AddRect(P(2.4F, 5.8F), P(21.6F, 18.2F), c, 2.2F * u, th);
        dl->AddLine(P(8.2F, 14.6F), P(15.8F, 14.6F), c, th);
        for (int i = 0; i < 4; ++i) dl->AddCircleFilled(P(6.6F + i * 3.6F, 10.0F), 1.0F * u, c);
        break;
    case UiIcon::Timer:
        dl->AddCircle(center, 7.4F * u, c, 26, th);
        dl->AddLine(P(12.0F, 9.4F), P(12.0F, 13.2F), c, th);
        dl->AddLine(P(12.0F, 13.2F), P(14.6F, 14.8F), c, th);
        dl->AddLine(P(9.4F, 3.0F), P(14.6F, 3.0F), c, th);
        break;
    case UiIcon::Gauge:
        dl->PathArcTo(center, 8.5F * u, 3.14159F, 6.28318F, 20);
        dl->PathStroke(c, th);
        dl->AddLine(P(12.0F, 15.5F), P(16.2F, 10.6F), c, th);
        dl->AddCircleFilled(P(12.0F, 16.0F), 1.3F * u, c);
        break;
    case UiIcon::Crosshair:
        dl->AddCircle(center, 6.6F * u, c, 24, th);
        dl->AddLine(P(12.0F, 2.8F), P(12.0F, 7.4F), c, th);
        dl->AddLine(P(12.0F, 16.6F), P(12.0F, 21.2F), c, th);
        dl->AddLine(P(2.8F, 12.0F), P(7.4F, 12.0F), c, th);
        dl->AddLine(P(16.6F, 12.0F), P(21.2F, 12.0F), c, th);
        break;
    case UiIcon::Scope:
        dl->AddRect(P(3.6F, 3.6F), P(20.4F, 20.4F), c, 2.4F * u, th);
        dl->AddCircle(center, 4.4F * u, c, 22, th);
        dl->AddCircleFilled(center, 1.2F * u, c);
        break;
    case UiIcon::Search:
        dl->AddCircle(P(10.6F, 10.6F), 6.0F * u, c, 22, th);
        dl->AddLine(P(15.2F, 15.2F), P(20.6F, 20.6F), c, th);
        break;
    case UiIcon::Bell:
        dl->AddLine(P(6.4F, 16.8F), P(6.4F, 10.1F), c, th);
        dl->AddLine(P(17.6F, 16.8F), P(17.6F, 10.1F), c, th);
        dl->AddLine(P(4.6F, 16.8F), P(19.4F, 16.8F), c, th);
        dl->AddLine(P(9.6F, 19.0F), P(14.4F, 19.0F), c, th);
        break;
    case UiIcon::Check: {
        const ImVec2 pts[] = {P(5.0F, 12.6F), P(10.0F, 17.4F), P(19.0F, 7.0F)};
        dl->AddPolyline(pts, 3, c, th, 0);
        break;
    }
    case UiIcon::Close:
        dl->AddLine(P(6.4F, 6.4F), P(17.6F, 17.6F), c, th);
        dl->AddLine(P(17.6F, 6.4F), P(6.4F, 17.6F), c, th);
        break;
    case UiIcon::Folder:
        dl->AddLine(P(3.2F, 19.0F), P(3.2F, 6.2F), c, th);
        dl->AddLine(P(3.2F, 6.2F), P(9.8F, 6.2F), c, th);
        dl->AddLine(P(9.8F, 6.2F), P(12.0F, 9.0F), c, th);
        dl->AddLine(P(12.0F, 9.0F), P(20.8F, 9.0F), c, th);
        dl->AddLine(P(20.8F, 9.0F), P(20.8F, 19.0F), c, th);
        dl->AddLine(P(20.8F, 19.0F), P(3.2F, 19.0F), c, th);
        break;
    case UiIcon::Trash:
        dl->AddLine(P(4.0F, 6.8F), P(20.0F, 6.8F), c, th);
        dl->AddLine(P(9.0F, 6.8F), P(9.4F, 4.4F), c, th);
        dl->AddLine(P(9.4F, 4.4F), P(14.6F, 4.4F), c, th);
        dl->AddLine(P(14.6F, 4.4F), P(15.0F, 6.8F), c, th);
        dl->AddRect(P(6.4F, 6.8F), P(17.6F, 19.6F), c, 1.6F * u, th);
        dl->AddLine(P(10.4F, 10.2F), P(10.4F, 16.2F), c, th);
        dl->AddLine(P(13.6F, 10.2F), P(13.6F, 16.2F), c, th);
        break;
    case UiIcon::Copy:
        dl->AddRect(P(8.6F, 8.6F), P(20.2F, 20.2F), c, 2.0F * u, th);
        dl->AddLine(P(15.4F, 5.4F), P(5.8F, 5.4F), c, th);
        dl->AddLine(P(5.8F, 5.4F), P(4.4F, 6.8F), c, th);
        dl->AddLine(P(4.4F, 6.8F), P(4.4F, 15.6F), c, th);
        break;
    case UiIcon::Refresh:
        dl->PathArcTo(center, 8.0F * u, 0.7F, 5.6F, 24);
        dl->PathStroke(c, th);
        dl->AddLine(P(6.6F, 5.4F), P(6.0F, 9.8F), c, th);
        dl->AddLine(P(6.0F, 9.8F), P(10.2F, 9.0F), c, th);
        break;
    case UiIcon::Pulse: {
        const ImVec2 pts[] = {P(2.4F, 12.6F), P(7.2F, 12.6F), P(9.7F, 6.4F), P(13.6F, 18.0F), P(16.0F, 10.2F),
                              P(17.9F, 12.6F), P(21.6F, 12.6F)};
        dl->AddPolyline(pts, 7, c, th, 0);
        break;
    }
    case UiIcon::Play: {
        const ImVec2 pts[] = {P(8.0F, 5.2F), P(18.6F, 12.0F), P(8.0F, 18.8F)};
        dl->AddConvexPolyFilled(pts, 3, c);
        break;
    }
    case UiIcon::Pause:
        dl->AddRectFilled(P(6.8F, 5.2F), P(10.4F, 18.8F), c, 1.4F * u);
        dl->AddRectFilled(P(13.6F, 5.2F), P(17.2F, 18.8F), c, 1.4F * u);
        break;
    case UiIcon::Stop:
        dl->AddRectFilled(P(6.4F, 6.4F), P(17.6F, 17.6F), c, 2.0F * u);
        break;
    case UiIcon::Eye:
        dl->AddCircle(center, 8.4F * u, c, 24, th);
        dl->AddCircleFilled(center, 2.7F * u, c);
        break;
    case UiIcon::Monitor:
        dl->AddRect(P(2.6F, 4.2F), P(21.4F, 16.6F), c, 2.2F * u, th);
        dl->AddLine(P(12.0F, 16.6F), P(12.0F, 20.0F), c, th);
        dl->AddLine(P(8.0F, 20.0F), P(16.0F, 20.0F), c, th);
        break;
    case UiIcon::Chevron:
        dl->AddLine(P(7.0F, 9.6F), P(12.0F, 14.6F), c, th);
        dl->AddLine(P(12.0F, 14.6F), P(17.0F, 9.6F), c, th);
        break;
    case UiIcon::None:
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// Layout widgets
// ---------------------------------------------------------------------------

struct PageCanvas {
    ImDrawList* dl{};
    struct CardRect {
        ImVec2 min;
        ImVec2 max;
    };
    std::vector<CardRect> cards;
};

float card_begin(PageCanvas& pc, float x, float y, float w, UiIcon icon, const char* title, const char* hint) {
    (void)w;
    const float pad = sc(20.0F);
    const float cy = y + sc(17.0F);
    draw_ui_icon(pc.dl, icon, ImVec2(x + pad + sc(8.0F), cy + sc(10.0F)), sc(16.0F), c_white(0.72F), 1.8F);
    draw_text(pc.dl, g_ui.emphasis, 15.0F, ImVec2(x + pad + sc(24.0F), cy - sc(2.0F)), c_white(0.95F), title);
    const float tw = text_measure(g_ui.emphasis, 15.0F, title).x;
    const ImVec2 hint_pos(x + pad + sc(24.0F) + tw + sc(7.0F), cy + sc(0.0F));
    draw_text(pc.dl, g_ui.medium, 12.5F, hint_pos, c_white(0.42F), "(?)");
    if (hint != nullptr && hint[0] != '\0') {
        const ImVec2 hs = text_measure(g_ui.medium, 12.5F, "(?)");
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        if (mouse.x >= hint_pos.x - sc(4.0F) && mouse.x <= hint_pos.x + hs.x + sc(4.0F) &&
            mouse.y >= hint_pos.y - sc(4.0F) && mouse.y <= hint_pos.y + hs.y + sc(4.0F)) {
            ImGui::SetTooltip("%s", hint);
        }
    }
    return cy + sc(26.0F);
}

void card_end(PageCanvas& pc, float x, float top, float w, float content_bottom) {
    pc.cards.push_back(PageCanvas::CardRect{ImVec2(x, top), ImVec2(x + w, content_bottom + sc(17.0F))});
}

void card_paint(PageCanvas& pc) {
    for (const auto& card : pc.cards) {
        const ImVec2 min = card.min;
        const ImVec2 max = card.max;
        for (int layer = 3; layer >= 1; --layer) {
            const float grow = static_cast<float>(layer) * sc(3.0F);
            pc.dl->AddRectFilled(ImVec2(min.x - grow, min.y - grow * 0.3F), ImVec2(max.x + grow, max.y + grow),
                                 c_black(0.045F), sc(9.0F) + grow);
        }
        pc.dl->AddRectFilled(min, max, c_black(0.50F), sc(9.0F));
        pc.dl->AddRect(min, max, c_white(0.065F), sc(9.0F), std::max(1.0F, sc(1.0F)));
    }
}

bool ui_checkbox_row(PageCanvas& pc, float x, float& y, float w, const char* id, const char* label, bool value,
                     bool enabled, const std::function<void()>& on_change) {
    const float row_h = sc(40.0F);
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::PushID(id);
    const bool clicked = ImGui::InvisibleButton("##row", ImVec2(w, row_h)) && enabled;
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    ImGui::PopID();
    const float hot = anim_on((std::string(id) + "_hover").c_str(), hovered && enabled, 16.0F);
    const float press = anim_on((std::string(id) + "_press").c_str(), active && enabled, 30.0F);
    if (hot > 0.001F) pc.dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + row_h), c_white(0.035F * hot), sc(5.0F));
    const ImVec2 label_size = text_measure(g_ui.medium, 13.5F, label);
    draw_text(pc.dl, g_ui.medium, 13.5F, ImVec2(x + sc(2.0F), y + (row_h - label_size.y) * 0.5F),
              c_white(enabled ? 0.88F : 0.40F), label);
    const float t = anim_on(id, value, 18.0F);
    const float box = sc(22.0F) * (1.0F - 0.06F * press + 0.02F * std::sin(t * 3.14159F));
    const ImVec2 center(x + w - sc(11.0F), y + row_h * 0.5F);
    const ImVec2 bmin(center.x - box * 0.5F, center.y - box * 0.5F);
    const ImVec2 bmax(center.x + box * 0.5F, center.y + box * 0.5F);
    if (t > 0.01F) {
        pc.dl->AddRectFilled(ImVec2(bmin.x - sc(6.0F), bmin.y - sc(6.0F)), ImVec2(bmax.x + sc(6.0F), bmax.y + sc(6.0F)),
                             c_accent(0.16F * t), sc(10.0F));
    }
    pc.dl->AddRectFilled(bmin, bmax, mix_color(c_white(0.05F), c_accent(0.95F), t), sc(5.0F));
    pc.dl->AddRect(bmin, bmax, mix_color(c_white(enabled ? 0.55F : 0.3F), c_white(0.36F), t), sc(5.0F),
                   std::max(1.0F, sc(1.5F)));
    if (t > 0.02F) {
        const ImVec2 pts[] = {ImVec2(center.x - box * 0.24F, center.y + box * 0.02F),
                              ImVec2(center.x - box * 0.05F, center.y + box * 0.2F),
                              ImVec2(center.x + box * 0.26F, center.y - box * 0.19F)};
        pc.dl->AddPolyline(pts, 3, c_white(t), std::max(1.6F, sc(2.4F)), 0);
    }
    y += row_h;
    if (clicked && on_change) on_change();
    return clicked;
}

std::string format_value(double v, int decimals, const char* unit, const char* zero_text) {
    if (zero_text != nullptr && zero_text[0] != '\0' && std::fabs(v) < 1e-9) return zero_text;
    char buffer[64]{};
    if (decimals <= 0) std::snprintf(buffer, sizeof(buffer), "%.0f%s", v, unit ? unit : "");
    else if (decimals == 1) std::snprintf(buffer, sizeof(buffer), "%.1f%s", v, unit ? unit : "");
    else std::snprintf(buffer, sizeof(buffer), "%.2f%s", v, unit ? unit : "");
    return buffer;
}

bool ui_slider(PageCanvas& pc, float x, float& y, float w, const char* id, const char* label, double& value,
               double minimum, double maximum, double step, int decimals, const char* unit, const char* zero_text,
               bool enabled) {
    const float top_h = sc(26.0F);
    const float track_h = sc(20.0F);
    const ImVec2 label_size = text_measure(g_ui.medium, 13.5F, label);
    draw_text(pc.dl, g_ui.medium, 13.5F, ImVec2(x + sc(2.0F), y + (top_h - label_size.y) * 0.5F),
              c_white(enabled ? 0.88F : 0.42F), label);
    const std::string value_text = format_value(value, decimals, unit, zero_text);
    const ImVec2 vs = text_measure(g_ui.mono, 12.0F, value_text);
    const float box_w = std::max(sc(58.0F), vs.x + sc(18.0F));
    const float box_h = sc(24.0F);
    const ImVec2 bmin(x + w - box_w, y + (top_h - box_h) * 0.5F);
    const ImVec2 bmax(x + w, bmin.y + box_h);
    pc.dl->AddRectFilled(bmin, bmax, c_white(0.06F), sc(4.0F));
    pc.dl->AddRect(bmin, bmax, c_white(0.07F), sc(4.0F), std::max(1.0F, sc(1.0F)));
    draw_text_centered(pc.dl, g_ui.mono, 12.0F, ImVec2((bmin.x + bmax.x) * 0.5F, (bmin.y + bmax.y) * 0.5F),
                       c_white(enabled ? 0.86F : 0.45F), value_text);
    const float track_y = y + top_h + sc(7.0F);
    ImGui::SetCursorScreenPos(ImVec2(x, track_y - sc(5.0F)));
    ImGui::PushID(id);
    ImGui::InvisibleButton("##track", ImVec2(w, track_h + sc(10.0F)));
    const bool active = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    bool changed = false;
    if (enabled && active) {
        const float fraction = std::clamp((ImGui::GetIO().MousePos.x - x) / std::max(1.0F, w), 0.0F, 1.0F);
        double raw = minimum + static_cast<double>(fraction) * (maximum - minimum);
        if (step > 0.0) raw = std::round((raw - minimum) / step) * step + minimum;
        raw = std::clamp(raw, minimum, maximum);
        if (std::fabs(raw - value) > 1e-9) {
            value = raw;
            changed = true;
        }
    }
    const float fraction = static_cast<float>((value - minimum) / std::max(1e-9, maximum - minimum));
    const float center_y = track_y + sc(5.0F);
    pc.dl->AddRectFilled(ImVec2(x, center_y - sc(1.5F)), ImVec2(x + w, center_y + sc(1.5F)), c_white(0.15F), sc(2.0F));
    const float fill_x = x + w * clamp01(fraction);
    if (fill_x > x + sc(1.0F)) {
        pc.dl->AddRectFilled(ImVec2(x, center_y - sc(1.5F)), ImVec2(fill_x, center_y + sc(1.5F)), c_accent2(0.95F),
                             sc(2.0F));
    }
    const float hot = anim_on((std::string(id) + "_thumb").c_str(), (hovered || active) && enabled, 18.0F);
    const float thumb_r = sc(7.0F) * (1.0F + 0.16F * hot + 0.05F * (active ? 1.0F : 0.0F));
    pc.dl->AddCircleFilled(ImVec2(fill_x, center_y), thumb_r + sc(6.0F), c_accent(0.14F + 0.08F * hot), 24);
    pc.dl->AddCircleFilled(ImVec2(fill_x, center_y), thumb_r, c_accent2(enabled ? 1.0F : 0.5F), 24);
    y += top_h + sc(7.0F) + track_h + sc(8.0F);
    return changed;
}

bool ui_pick_row(PageCanvas& pc, float x, float& y, float w, const char* id, const char* label,
                 const std::string& preview, const char* const* items, int item_count, int& index, bool enabled) {
    const float row_h = sc(42.0F);
    const float box_h = sc(32.0F);
    const float box_w = std::min(sc(196.0F), w * 0.64F);
    const ImVec2 label_size = text_measure(g_ui.medium, 13.5F, label);
    draw_text(pc.dl, g_ui.medium, 13.5F, ImVec2(x + sc(2.0F), y + (row_h - label_size.y) * 0.5F),
              c_white(enabled ? 0.88F : 0.42F), label);
    const ImVec2 bmin(x + w - box_w, y + (row_h - box_h) * 0.5F);
    const ImVec2 bmax(x + w, bmin.y + box_h);
    ImGui::SetCursorScreenPos(bmin);
    ImGui::PushID(id);
    const bool clicked = ImGui::InvisibleButton("##pick", ImVec2(box_w, box_h)) && enabled;
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    const float hot = anim_on((std::string(id) + "_pick").c_str(), hovered && enabled, 16.0F);
    pc.dl->AddRectFilled(bmin, bmax, c_black(0.36F + 0.08F * hot), sc(4.0F));
    pc.dl->AddRect(bmin, bmax, mix_color(c_white(0.06F), c_accent(0.55F), hot), sc(4.0F), std::max(1.0F, sc(1.0F)));
    draw_text_centered(pc.dl, g_ui.medium, 12.5F,
                       ImVec2((bmin.x + bmax.x) * 0.5F - sc(6.0F), (bmin.y + bmax.y) * 0.5F),
                       c_white(enabled ? 0.86F : 0.45F), preview);
    const ImVec2 chevron(bmax.x - sc(13.0F), (bmin.y + bmax.y) * 0.5F);
    pc.dl->AddLine(ImVec2(chevron.x - sc(4.0F), chevron.y - sc(2.0F)), ImVec2(chevron.x, chevron.y + sc(2.0F)),
                   c_white(0.45F), std::max(1.0F, sc(1.5F)));
    pc.dl->AddLine(ImVec2(chevron.x, chevron.y + sc(2.0F)), ImVec2(chevron.x + sc(4.0F), chevron.y - sc(2.0F)),
                   c_white(0.45F), std::max(1.0F, sc(1.5F)));
    const std::string popup_name = std::string("pop_") + id;
    if (clicked) ImGui::OpenPopup(popup_name.c_str());
    bool changed = false;
    if (ImGui::BeginPopup(popup_name.c_str())) {
        ImGui::PushFont(g_ui.regular, 0.0F);
        ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.07F, 0.07F, 0.095F, 0.98F));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0F, 1.0F, 1.0F, 0.11F));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(sc(6.0F), sc(6.0F)));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(sc(4.0F), sc(2.0F)));
        for (int i = 0; i < item_count; ++i) {
            const bool selected = i == index;
            ImGui::PushStyleColor(ImGuiCol_Text, selected ? ImVec4(0.77F, 0.42F, 1.0F, 1.0F)
                                                          : ImVec4(0.86F, 0.86F, 0.90F, 1.0F));
            ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(1.0F, 1.0F, 1.0F, 0.07F));
            ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(1.0F, 1.0F, 1.0F, 0.05F));
            if (ImGui::Selectable(items[i], selected, 0, ImVec2(sc(170.0F), sc(28.0F)))) {
                if (!selected) {
                    index = i;
                    changed = true;
                }
                ImGui::CloseCurrentPopup();
            }
            ImGui::PopStyleColor(3);
        }
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
        ImGui::PopFont();
        ImGui::EndPopup();
    }
    y += row_h;
    return changed;
}

bool ui_button_at(PageCanvas& pc, float x, float y, float w, float h, const char* id, const char* label, int kind,
                  bool enabled, UiIcon icon = UiIcon::None) {
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::PushID(id);
    const bool clicked = ImGui::InvisibleButton("##button", ImVec2(w, h)) && enabled;
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    ImGui::PopID();
    const float hot = anim_on((std::string(id) + "_btn_hover").c_str(), hovered && enabled, 18.0F);
    const float press = anim_on((std::string(id) + "_btn_press").c_str(), active && enabled, 30.0F);
    const ImVec2 offset(0.0F, press * sc(1.0F));
    const ImVec2 bmin(x, y + offset.y);
    const ImVec2 bmax(x + w, y + h + offset.y);
    ImU32 bg = c_white(0.075F);
    ImU32 border = c_white(0.10F);
    ImU32 text_color = c_white(enabled ? 0.95F : 0.40F);
    if (kind == 1) {
        bg = mix_color(c_accent_deep(0.95F), c_accent2(1.0F), 0.55F + 0.25F * hot);
        if (press > 0.01F) bg = mix_color(bg, c_accent_deep(1.0F), press * 0.5F);
        border = c_white(0.22F);
        text_color = c_white(enabled ? 1.0F : 0.5F);
    } else if (kind == 2) {
        bg = mix_color(c_rose(0.10F), c_rose(0.18F), hot);
        border = c_rose(0.42F);
        text_color = c_rose(0.95F);
    } else {
        bg = mix_color(c_white(0.075F), c_white(0.13F), hot);
        border = mix_color(c_white(0.10F), c_white(0.20F), hot);
    }
    if (!enabled) {
        bg = fade_color(bg, 0.45F);
        border = fade_color(border, 0.45F);
    }
    if (kind == 1 && enabled) {
        pc.dl->AddRectFilled(ImVec2(bmin.x, bmin.y + sc(3.0F)), ImVec2(bmax.x, bmax.y + sc(4.0F)),
                             c_accent(0.20F + 0.10F * hot), sc(5.0F));
    }
    pc.dl->AddRectFilled(bmin, bmax, bg, sc(5.0F));
    pc.dl->AddRect(bmin, bmax, border, sc(5.0F), std::max(1.0F, sc(1.0F)));
    const ImVec2 ts = text_measure(g_ui.medium, 12.5F, label);
    const float icon_w = icon != UiIcon::None ? sc(19.0F) : 0.0F;
    const float total_w = ts.x + icon_w;
    const float start_x = (bmin.x + bmax.x) * 0.5F - total_w * 0.5F;
    if (icon != UiIcon::None) {
        draw_ui_icon(pc.dl, icon, ImVec2(start_x + sc(7.0F), (bmin.y + bmax.y) * 0.5F), sc(13.0F), text_color, 1.9F);
    }
    draw_text(pc.dl, g_ui.medium, 12.5F,
              ImVec2(start_x + icon_w, (bmin.y + bmax.y) * 0.5F - ts.y * 0.5F), text_color, label);
    return clicked;
}

bool ui_button_row_item(PageCanvas& pc, float x, float& y, float w, const char* id, const char* label, int kind,
                        bool enabled, UiIcon icon = UiIcon::None) {
    const float h = sc(34.0F);
    const bool clicked = ui_button_at(pc, x, y, w, h, id, label, kind, enabled, icon);
    y += h;
    return clicked;
}

void ui_value_row(PageCanvas& pc, float x, float& y, float w, const char* label, const std::string& value,
                  int tone) {
    const float row_h = sc(38.0F);
    const ImVec2 label_size = text_measure(g_ui.medium, 13.5F, label);
    draw_text(pc.dl, g_ui.medium, 13.5F, ImVec2(x + sc(2.0F), y + (row_h - label_size.y) * 0.5F), c_white(0.86F),
              label);
    const ImVec2 vs = text_measure(g_ui.mono, 12.0F, value);
    const float box_w = std::max(sc(58.0F), vs.x + sc(18.0F));
    const float box_h = sc(24.0F);
    const ImVec2 bmin(x + w - box_w, y + (row_h - box_h) * 0.5F);
    const ImVec2 bmax(x + w, bmin.y + box_h);
    const ImU32 border = tone == 1 ? c_accent(0.5F) : c_white(0.07F);
    pc.dl->AddRectFilled(bmin, bmax, c_white(0.06F), sc(4.0F));
    pc.dl->AddRect(bmin, bmax, border, sc(4.0F), std::max(1.0F, sc(1.0F)));
    const ImU32 text_color = tone == 0 ? c_white(0.40F) : tone == 1 ? c_accent2(0.95F) : c_white(0.86F);
    draw_text_centered(pc.dl, g_ui.mono, 12.0F, ImVec2((bmin.x + bmax.x) * 0.5F, (bmin.y + bmax.y) * 0.5F),
                       text_color, value);
    y += row_h;
}

void ui_wrapped_text(PageCanvas& pc, float x, float& y, float w, const std::string& text, float px, ImU32 color) {
    const float line_h = px * g_ui.scale * 1.5F;
    std::string line;
    const auto flush = [&]() {
        if (!line.empty()) {
            draw_text(pc.dl, g_ui.regular, px, ImVec2(x, y), color, line);
            y += line_h;
            line.clear();
        }
    };
    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t next = text.find_first_of(" \n", pos);
        if (next == std::string::npos) next = text.size();
        const std::string word = text.substr(pos, next - pos);
        if (word == "\n") {
            flush();
        } else if (!word.empty()) {
            const std::string candidate = line.empty() ? word : line + " " + word;
            if (text_measure(g_ui.regular, px, candidate).x > w && !line.empty()) {
                flush();
                line = word;
            } else {
                line = candidate;
            }
        }
        if (next >= text.size()) break;
        pos = next + 1;
    }
    flush();
    y += sc(6.0F);
}

bool ui_text_input(PageCanvas& pc, float x, float& y, float w, const char* id, const char* label, char* buffer,
                   std::size_t capacity, const char* hint) {
    const ImVec2 label_size = text_measure(g_ui.medium, 11.5F, label);
    draw_text(pc.dl, g_ui.medium, 11.5F, ImVec2(x + sc(1.0F), y), c_white(0.42F), label);
    y += label_size.y + sc(5.0F);
    ImGui::SetCursorScreenPos(ImVec2(x, y));
    ImGui::PushID(id);
    ImGui::SetNextItemWidth(w);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.0F, 0.0F, 0.0F, 0.38F));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.0F, 0.0F, 0.0F, 0.46F));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.0F, 0.0F, 0.0F, 0.50F));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0F, 1.0F, 1.0F, 0.08F));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95F, 0.95F, 0.97F, 1.0F));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(sc(11.0F), sc(9.0F)));
    ImGui::PushFont(g_ui.regular, 0.0F);
    const bool changed = ImGui::InputTextWithHint("##field", hint, buffer, capacity);
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(5);
    ImGui::PopID();
    y += sc(37.0F) + sc(9.0F);
    return changed;
}

// ---------------------------------------------------------------------------
// Pages
// ---------------------------------------------------------------------------

bool matches_search(const char* label, const char* query) {
    if (query == nullptr || query[0] == '\0') return true;
    std::string hay(label == nullptr ? "" : label);
    std::string pin(query);
    std::transform(hay.begin(), hay.end(), hay.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    std::transform(pin.begin(), pin.end(), pin.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return hay.find(pin) != std::string::npos;
}

std::string calibration_note(const App& app) {
    char buffer[128]{};
    if (app.status.calibrating) {
        std::snprintf(buffer, sizeof(buffer), "Measuring... %d%%",
                      static_cast<int>(std::lround(app.status.calibration_progress * 100.0F)));
        return buffer;
    }
    if (app.status.calibration_result > 0.0) {
        std::snprintf(buffer, sizeof(buffer), "Measured %.3f counts per pixel", app.status.calibration_result);
        return buffer;
    }
    if (!app.status.calibration_message.empty()) return app.status.calibration_message;
    return app.status.running ? "Hold activation on a visible target" : "Start assistance to calibrate";
}

void commit_assist(App& app) {
    mark_assist_dirty(app);
    apply_assist_settings(app);
}

void draw_assist_page(App& app, PageCanvas& pc, float left_x, float& left_y, float right_x, float& right_y,
                      float col_w) {
    auto& settings = app.detection_settings;
    const auto& status = app.status;
    const float padx = sc(20.0F);
    const float inner_w = col_w - padx * 2.0F;

    // ---- Left: General
    {
        float y = left_y;
        float cy = card_begin(pc, left_x, y, col_w, UiIcon::Gear, "General",
                              "Start and stop detection, and set the core aim height and confidence.");
        bool enabled = status.running;
        ui_checkbox_row(pc, left_x + padx, cy, inner_w, "assist_enabled", "Enabled", enabled, true, [&app, &status]() {
            if (status.running) stop_assist(app);
            else start_assist(app);
        });
        double aim_height = 1.0 - std::clamp(settings.body_point_offset, 0.0, 1.0);
        if (ui_slider(pc, left_x + padx, cy, inner_w, "assist_aim_height", "Aim height", aim_height, 0.0, 1.0, 0.01, 2,
                      "", "", true)) {
            settings.body_point_offset = std::clamp(1.0 - aim_height, 0.0, 1.0);
            commit_assist(app);
        }
        double confidence = settings.confidence_percent;
        if (ui_slider(pc, left_x + padx, cy, inner_w, "assist_confidence", "Model confidence", confidence, 1.0, 99.0,
                      1.0, 0, "%", "", true)) {
            settings.confidence_percent = static_cast<int>(std::lround(confidence));
            commit_assist(app);
        }
        cy += sc(8.0F);
        const float gap = sc(8.0F);
        const float bw = (inner_w - gap) * 0.5F;
        const bool pause_enabled = status.running;
        if (ui_button_at(pc, left_x + padx, cy, bw, sc(34.0F), "assist_pause", status.paused ? "Resume" : "Pause", 0,
                         pause_enabled, status.paused ? UiIcon::Play : UiIcon::Pause)) {
            toggle_assist_pause(app);
        }
        if (ui_button_at(pc, left_x + padx + bw + gap, cy, bw, sc(34.0F), "assist_stop", "Stop", 0, status.running,
                         UiIcon::Stop)) {
            stop_assist(app);
        }
        cy += sc(34.0F);
        card_end(pc, left_x, y, col_w, cy);
        left_y = y + (cy + sc(17.0F) - y) + sc(14.0F);
    }

    // ---- Left: Activation
    {
        float y = left_y;
        float cy = card_begin(pc, left_x, y, col_w, UiIcon::Keyboard, "Activation",
                              "Hold the activation key to move the cursor onto the closest detected target; the pause key interrupts at once.");
        int activation = key_index(settings.activation_key);
        std::string activation_preview = key_label(settings.activation_key) + " - hold";
        if (ui_pick_row(pc, left_x + padx, cy, inner_w, "assist_key_activation", "Key 1", activation_preview,
                        kKeyNames, 22, activation, true)) {
            settings.activation_key = kKeyCodes[static_cast<std::size_t>(activation)];
            commit_assist(app);
        }
        int pause = key_index(settings.pause_key);
        std::string pause_preview = key_label(settings.pause_key) + " - pause";
        if (ui_pick_row(pc, left_x + padx, cy, inner_w, "assist_key_pause", "Key 2", pause_preview, kKeyNames, 22,
                        pause, true)) {
            settings.pause_key = kKeyCodes[static_cast<std::size_t>(pause)];
            commit_assist(app);
        }
        int backend = std::clamp(settings.mouse_backend, 0, 2);
        if (ui_pick_row(pc, left_x + padx, cy, inner_w, "assist_backend", "Mouse output", kBackendNames[backend],
                        kBackendNames, 3, backend, true)) {
            settings.mouse_backend = std::clamp(backend, 0, 2);
            commit_assist(app);
        }
        card_end(pc, left_x, y, col_w, cy);
        left_y = cy + sc(17.0F) + sc(14.0F);
    }

    // ---- Left: Prediction
    {
        static double last_prediction = 0.12;
        float y = left_y;
        float cy = card_begin(pc, left_x, y, col_w, UiIcon::Timer, "Prediction",
                              "Lead the cursor ahead of a moving target using its tracked velocity.");
        const bool prediction_on = settings.prediction_seconds > 0.0005;
        ui_checkbox_row(pc, left_x + padx, cy, inner_w, "assist_prediction_enabled", "Enabled", prediction_on, true,
                        [&app, &settings, prediction_on]() {
                            if (prediction_on) {
                                last_prediction = settings.prediction_seconds;
                                settings.prediction_seconds = 0.0;
                            } else {
                                settings.prediction_seconds = std::clamp(last_prediction > 0.0005 ? last_prediction : 0.12, 0.0, 0.5);
                            }
                            commit_assist(app);
                        });
        double prediction_ms = settings.prediction_seconds * 1000.0;
        if (ui_slider(pc, left_x + padx, cy, inner_w, "assist_prediction", "Prediction", prediction_ms, 0.0, 500.0, 1.0,
                      0, " ms", "", true)) {
            settings.prediction_seconds = prediction_ms / 1000.0;
            if (settings.prediction_seconds > 0.0005) last_prediction = settings.prediction_seconds;
            commit_assist(app);
        }
        card_end(pc, left_x, y, col_w, cy);
        left_y = cy + sc(17.0F) + sc(14.0F);
    }

    // ---- Left: Telemetry
    {
        float y = left_y;
        float cy = card_begin(pc, left_x, y, col_w, UiIcon::Gauge, "Telemetry", "Live values while assistance runs.");
        const std::string state_text = status_text(status);
        ui_value_row(pc, left_x + padx, cy, inner_w, "Status", state_text,
                     status.error.empty() && status.running ? 1 : 0);
        char buffer[32]{};
        auto metric = [&](const char* label, const std::string& value) {
            ui_value_row(pc, left_x + padx, cy, inner_w, label, value, status.running ? 2 : 0);
        };
        if (status.running) {
            std::snprintf(buffer, sizeof(buffer), "%.0f", status.capture_fps);
            metric("Capture FPS", buffer);
            std::snprintf(buffer, sizeof(buffer), "%.0f", status.inference_fps);
            metric("Inference FPS", buffer);
            std::snprintf(buffer, sizeof(buffer), "%.1f", status.inference_ms);
            metric("Latency ms", buffer);
            metric("Detections", std::to_string(status.detection_count));
            metric("Moves sent", std::to_string(status.moves_sent));
            metric("Failed input", std::to_string(status.input_failures));
        } else {
            metric("Capture FPS", "--");
            metric("Inference FPS", "--");
            metric("Latency ms", "--");
            metric("Detections", "--");
            metric("Moves sent", "--");
            metric("Failed input", "--");
        }
        const std::string movement = status.aiming ? "Tracking the target"
                                     : status.activation_held ? "Key held, no target" : "Idle";
        ui_value_row(pc, left_x + padx, cy, inner_w, "Cursor movement", movement, status.aiming ? 1 : 0);
        cy += sc(6.0F);
        ui_wrapped_text(pc, left_x + padx, cy, inner_w,
                        "Cursor movement only happens while the activation key is held. Releasing the key, pressing pause or choosing Stop stops movement at once. DirectX capture sees fullscreen games; use the Teensy mouse bridge or run as administrator if a game ignores synthetic input. No automatic clicks, no hidden input methods, no anti-cheat bypass.",
                        11.5F, c_white(0.42F));
        card_end(pc, left_x, y, col_w, cy);
        left_y = cy + sc(17.0F) + sc(14.0F);
    }

    // ---- Right: FOV / Aim range
    {
        float y = right_y;
        float cy = card_begin(pc, right_x, y, col_w, UiIcon::Scope, "FOV / Aim range",
                              "The capture range and what the visible overlay draws.");
        double fov = settings.fov_degrees;
        if (ui_slider(pc, right_x + padx, cy, inner_w, "assist_fov", "Capture field of view", fov, 5.0, 170.0, 1.0, 0,
                      " deg", "", true)) {
            settings.fov_degrees = fov;
            commit_assist(app);
        }
        double radius = settings.aim_radius;
        if (ui_slider(pc, right_x + padx, cy, inner_w, "assist_radius", "Aim radius", radius, 0.0, 1200.0, 1.0, 0,
                      " px", "Off", true)) {
            settings.aim_radius = static_cast<int>(std::lround(radius));
            commit_assist(app);
        }
        ui_checkbox_row(pc, right_x + padx, cy, inner_w, "assist_show_radius", "Show aim radius",
                        settings.show_aim_radius, true, [&app, &settings]() {
                            settings.show_aim_radius = !settings.show_aim_radius;
                            commit_assist(app);
                        });
        ui_checkbox_row(pc, right_x + padx, cy, inner_w, "assist_show_border", "Show capture border",
                        settings.show_capture_border, true, [&app, &settings]() {
                            settings.show_capture_border = !settings.show_capture_border;
                            commit_assist(app);
                        });
        double line_width = settings.crosshair_width;
        if (ui_slider(pc, right_x + padx, cy, inner_w, "assist_line_width", "Line thickness", line_width, 1.0, 8.0,
                      1.0, 0, " px", "", true)) {
            settings.crosshair_width = static_cast<int>(std::lround(line_width));
            commit_assist(app);
        }
        card_end(pc, right_x, y, col_w, cy);
        right_y = cy + sc(17.0F) + sc(14.0F);
    }

    // ---- Right: Accuracy
    {
        float y = right_y;
        float cy = card_begin(pc, right_x, y, col_w, UiIcon::Crosshair, "Accuracy",
                              "How quickly and smoothly the cursor closes the gap to the target.");
        double smooth = settings.smoothing * 100.0;
        if (ui_slider(pc, right_x + padx, cy, inner_w, "assist_smooth", "Smoothness", smooth, 5.0, 95.0, 1.0, 0, "%",
                      "", true)) {
            settings.smoothing = smooth / 100.0;
            commit_assist(app);
        }
        double strength = settings.sensitivity * 100.0;
        if (ui_slider(pc, right_x + padx, cy, inner_w, "assist_strength", "Lock-on strength", strength, 1.0, 200.0,
                      1.0, 0, "%", "", true)) {
            settings.sensitivity = strength / 100.0;
            commit_assist(app);
        }
        double dpi = settings.mouse_dpi;
        if (ui_slider(pc, right_x + padx, cy, inner_w, "assist_dpi", "Mouse DPI", dpi, 100.0, 3200.0, 50.0, 0, " dpi",
                      "", true)) {
            settings.mouse_dpi = static_cast<int>(std::lround(dpi));
            commit_assist(app);
        }
        double game_sens = settings.game_sensitivity;
        if (ui_slider(pc, right_x + padx, cy, inner_w, "assist_gamesens", "In-game sensitivity", game_sens, 0.1, 10.0,
                      0.05, 2, "x", "", true)) {
            settings.game_sensitivity = game_sens;
            commit_assist(app);
        }
        ui_checkbox_row(pc, right_x + padx, cy, inner_w, "assist_usegain", "Use measured gain",
                        settings.calibration_enabled, settings.counts_per_pixel > 0.0, [&app, &settings]() {
                            settings.calibration_enabled = !settings.calibration_enabled;
                            commit_assist(app);
                        });
        const bool calibrating = status.calibrating;
        if (ui_button_row_item(pc, right_x + padx, cy, inner_w, "assist_calibrate",
                               calibrating ? "Cancel calibration" : "Calibrate aim gain", 0,
                               status.running, UiIcon::Pulse)) {
            if (calibrating) cancel_calibration_action(app);
            else start_calibration_action(app);
        }
        cy += sc(6.0F);
        const std::string note = calibration_note(app);
        ui_wrapped_text(pc, right_x + padx, cy, inner_w, note, 11.5F, c_white(0.42F));
        card_end(pc, right_x, y, col_w, cy);
        right_y = cy + sc(17.0F) + sc(14.0F);
    }

    // ---- Right: Target selection
    {
        float y = right_y;
        float cy = card_begin(pc, right_x, y, col_w, UiIcon::Eye, "Target selection",
                              "Which detection is chosen and held while the key is down.");
        ui_checkbox_row(pc, right_x + padx, cy, inner_w, "assist_lock", "Keep a stable tracked target",
                        settings.lock_target, true, [&app, &settings]() {
                            settings.lock_target = !settings.lock_target;
                            commit_assist(app);
                        });
        ui_checkbox_row(pc, right_x + padx, cy, inner_w, "assist_training", "Include training-target classes",
                        settings.include_training_targets, true, [&app, &settings]() {
                            settings.include_training_targets = !settings.include_training_targets;
                            commit_assist(app);
                        });
        ui_checkbox_row(pc, right_x + padx, cy, inner_w, "assist_head", "Prefer a head point when present",
                        settings.prefer_head_point, true, [&app, &settings]() {
                            settings.prefer_head_point = !settings.prefer_head_point;
                            commit_assist(app);
                        });
        ui_checkbox_row(pc, right_x + padx, cy, inner_w, "assist_autoswitch", "Switch profile for the bound game in front",
                        settings.auto_switch_profiles, true, [&app, &settings]() {
                            settings.auto_switch_profiles = !settings.auto_switch_profiles;
                            commit_assist(app);
                        });
        cy += sc(4.0F);
        ui_wrapped_text(pc, right_x + padx, cy, inner_w,
                        "Holding the activation key locks the closest detected target and moves the mouse onto it; releasing it stops movement at once.",
                        11.5F, c_white(0.42F));
        card_end(pc, right_x, y, col_w, cy);
        right_y = cy + sc(17.0F) + sc(14.0F);
    }
}

void draw_settings_page(App& app, PageCanvas& pc, float left_x, float& left_y, float right_x, float& right_y,
                        float col_w) {
    auto& settings = app.detection_settings;
    const float padx = sc(20.0F);
    const float inner_w = col_w - padx * 2.0F;

    // ---- Left: Capture region
    {
        float y = left_y;
        float cy = card_begin(pc, left_x, y, col_w, UiIcon::Monitor, "Capture region", "The screen area the detector reads.");
        struct IntSpec { const char* id; const char* label; int* target; double lo; double hi; const char* unit; };
        const IntSpec specs[] = {
            {"set_cap_width", "Capture width", &settings.region_width, 160.0, 1920.0, " px"},
            {"set_cap_height", "Capture height", &settings.region_height, 160.0, 1080.0, " px"},
            {"set_cap_offx", "Horizontal offset", &settings.region_offset_x, -960.0, 960.0, " px"},
            {"set_cap_offy", "Vertical offset", &settings.region_offset_y, -540.0, 540.0, " px"},
            {"set_cap_fps", "Capture limit", &settings.capture_fps, 5.0, 240.0, " fps"},
            {"set_overlay_fps", "Overlay limit", &settings.render_fps, 1.0, 240.0, " fps"}
        };
        for (const auto& item : specs) {
            double value = static_cast<double>(*item.target);
            if (ui_slider(pc, left_x + padx, cy, inner_w, item.id, item.label, value, item.lo, item.hi, 1.0, 0, item.unit, "", true)) {
                *item.target = static_cast<int>(std::lround(value));
                commit_assist(app);
            }
        }
        card_end(pc, left_x, y, col_w, cy);
        left_y = cy + sc(17.0F) + sc(14.0F);
    }

    // ---- Left: Cursor response
    {
        float y = left_y;
        float cy = card_begin(pc, left_x, y, col_w, UiIcon::Crosshair, "Cursor response",
                              "Lock-on strength, smoothing and calibration.");
        double value = settings.sensitivity * 100.0;
        if (ui_slider(pc, left_x + padx, cy, inner_w, "set_sens", "Lock-on strength", value, 1.0, 200.0, 1.0, 0, "%", "", true)) {
            settings.sensitivity = value / 100.0;
            commit_assist(app);
        }
        value = settings.smoothing * 100.0;
        if (ui_slider(pc, left_x + padx, cy, inner_w, "set_smooth", "Smoothing", value, 5.0, 95.0, 1.0, 0, "%", "", true)) {
            settings.smoothing = value / 100.0;
            commit_assist(app);
        }
        value = settings.fov_degrees;
        if (ui_slider(pc, left_x + padx, cy, inner_w, "set_fov", "Capture field of view", value, 5.0, 170.0, 1.0, 0, " deg", "", true)) {
            settings.fov_degrees = value;
            commit_assist(app);
        }
        value = settings.mouse_dpi;
        if (ui_slider(pc, left_x + padx, cy, inner_w, "set_dpi", "Mouse DPI", value, 100.0, 3200.0, 50.0, 0, " dpi", "", true)) {
            settings.mouse_dpi = static_cast<int>(std::lround(value));
            commit_assist(app);
        }
        value = settings.game_sensitivity;
        if (ui_slider(pc, left_x + padx, cy, inner_w, "set_gamesens", "In-game sensitivity", value, 0.1, 10.0, 0.05, 2, "x", "", true)) {
            settings.game_sensitivity = value;
            commit_assist(app);
        }
        value = settings.prediction_seconds * 1000.0;
        if (ui_slider(pc, left_x + padx, cy, inner_w, "set_prediction", "Prediction", value, 0.0, 500.0, 1.0, 0, " ms", "", true)) {
            settings.prediction_seconds = value / 1000.0;
            commit_assist(app);
        }
        value = settings.body_point_offset * 100.0;
        if (ui_slider(pc, left_x + padx, cy, inner_w, "set_body", "Aim point from top of body", value, 0.0, 100.0, 1.0, 0, "%", "", true)) {
            settings.body_point_offset = value / 100.0;
            commit_assist(app);
        }
        int backend = std::clamp(settings.mouse_backend, 0, 2);
        if (ui_pick_row(pc, left_x + padx, cy, inner_w, "set_backend", "Mouse output", kBackendNames[backend],
                        kBackendNames, 3, backend, true)) {
            settings.mouse_backend = std::clamp(backend, 0, 2);
            commit_assist(app);
        }
        const bool calibrating = app.status.calibrating;
        if (ui_button_row_item(pc, left_x + padx, cy, inner_w, "set_calibrate",
                               calibrating ? "Cancel calibration" : "Calibrate aim gain", 0, app.status.running,
                               UiIcon::Pulse)) {
            if (calibrating) cancel_calibration_action(app);
            else start_calibration_action(app);
        }
        cy += sc(4.0F);
        ui_wrapped_text(pc, left_x + padx, cy, inner_w, calibration_note(app), 11.5F, c_white(0.42F));
        ui_checkbox_row(pc, left_x + padx, cy, inner_w, "set_usegain", "Use measured gain",
                        settings.calibration_enabled, settings.counts_per_pixel > 0.0, [&app, &settings]() {
                            settings.calibration_enabled = !settings.calibration_enabled;
                            commit_assist(app);
                        });
        char gain[96]{};
        if (settings.counts_per_pixel > 0.0) {
            std::snprintf(gain, sizeof(gain), "Measured gain: %.3f counts per pixel", settings.counts_per_pixel);
        } else {
            std::snprintf(gain, sizeof(gain), "Measured gain: not calibrated yet");
        }
        ui_wrapped_text(pc, left_x + padx, cy, inner_w, gain, 11.5F, c_white(0.42F));
        card_end(pc, left_x, y, col_w, cy);
        left_y = cy + sc(17.0F) + sc(14.0F);
    }

    // ---- Left: Keys
    {
        float y = left_y;
        float cy = card_begin(pc, left_x, y, col_w, UiIcon::Keyboard, "Keys", "Hold to assist, tap to pause.");
        int activation = key_index(settings.activation_key);
        if (ui_pick_row(pc, left_x + padx, cy, inner_w, "set_key_activation", "Activation key",
                        key_label(settings.activation_key) + " - hold", kKeyNames, 22, activation, true)) {
            settings.activation_key = kKeyCodes[static_cast<std::size_t>(activation)];
            commit_assist(app);
        }
        int pause = key_index(settings.pause_key);
        if (ui_pick_row(pc, left_x + padx, cy, inner_w, "set_key_pause", "Pause key",
                        key_label(settings.pause_key) + " - pause", kKeyNames, 22, pause, true)) {
            settings.pause_key = kKeyCodes[static_cast<std::size_t>(pause)];
            commit_assist(app);
        }
        card_end(pc, left_x, y, col_w, cy);
        left_y = cy + sc(17.0F) + sc(14.0F);
    }

    // ---- Right: Font
    {
        float y = right_y;
        float cy = card_begin(pc, right_x, y, col_w, UiIcon::Info, "Font",
                              "The typeface used across the whole interface. Gothic Valentine is the default.");
        std::vector<const char*> names;
        names.reserve(g_font_sets.size());
        for (const auto& set : g_font_sets) names.push_back(set.name.c_str());
        int selected = 0;
        for (std::size_t i = 0; i < g_font_sets.size(); ++i) {
            if (g_font_sets[i].name == settings.ui_font) {
                selected = static_cast<int>(i);
                break;
            }
        }
        const std::string preview = g_font_sets.empty() ? std::string("Built-in font")
                                                        : g_font_sets[static_cast<std::size_t>(selected)].name;
        if (!names.empty() && ui_pick_row(pc, right_x + padx, cy, inner_w, "set_ui_font", "Interface font",
                                          preview, names.data(), static_cast<int>(names.size()), selected, true)) {
            settings.ui_font = g_font_sets[static_cast<std::size_t>(selected)].name;
            apply_font_selection(settings.ui_font);
            commit_assist(app);
        }
        cy += sc(4.0F);
        ui_wrapped_text(pc, right_x + padx, cy, inner_w,
                        std::to_string(g_font_sets.size()) + " fonts are ready to use. The choice is saved with your settings.",
                        11.5F, c_white(0.42F));
        card_end(pc, right_x, y, col_w, cy);
        right_y = cy + sc(17.0F) + sc(14.0F);
    }

    // ---- Right: Background
    {
        float y = right_y;
        float cy = card_begin(pc, right_x, y, col_w, UiIcon::Monitor, "Background",
                              "The image behind the interface. Choose any image or GIF and adjust its blur and tone.");
        const float tear = sc(34.0F);
        const std::string label = background_label(app);
        draw_text(pc.dl, g_ui.medium, 12.0F, ImVec2(right_x + padx + sc(2.0F), cy + sc(9.0F)), c_white(0.5F), "Image");
        const std::string shown = label.size() > 28 ? label.substr(0, 25) + "..." : label;
        if (ui_button_at(pc, right_x + padx + inner_w - sc(200.0F), cy, sc(200.0F), tear, "set_bg_choose", shown.c_str(),
                         0, true, UiIcon::Folder)) {
            choose_background_image(app);
        }
        cy += tear + sc(6.0F);
        double blur = settings.background_blur;
        if (ui_slider(pc, right_x + padx, cy, inner_w, "set_bg_blur", "Blur", blur, 0.0, 30.0, 1.0, 0, " px", "", true)) {
            settings.background_blur = blur;
            g_ui.bg_reload_requested = true;
            mark_assist_dirty(app);
        }
        double brightness = settings.background_brightness * 100.0;
        if (ui_slider(pc, right_x + padx, cy, inner_w, "set_bg_brightness", "Brightness", brightness, 40.0, 130.0, 1.0, 0, "%", "", true)) {
            settings.background_brightness = brightness / 100.0;
            mark_assist_dirty(app);
        }
        double dim = settings.background_dim * 100.0;
        if (ui_slider(pc, right_x + padx, cy, inner_w, "set_bg_dim", "Dim", dim, 0.0, 80.0, 1.0, 0, "%", "", true)) {
            settings.background_dim = dim / 100.0;
            mark_assist_dirty(app);
        }
        double zoom = settings.background_zoom * 100.0;
        if (ui_slider(pc, right_x + padx, cy, inner_w, "set_bg_zoom", "Zoom", zoom, 100.0, 160.0, 1.0, 0, "%", "", true)) {
            settings.background_zoom = zoom / 100.0;
            mark_assist_dirty(app);
        }
        if (ui_button_row_item(pc, right_x + padx, cy, inner_w, "set_bg_builtin", "Use built-in backdrop", 0, true,
                               UiIcon::Refresh)) {
            settings.background_image.clear();
            mark_assist_dirty(app);
            apply_assist_settings(app);
            ui_load_background(app);
            report(app, "Using the built-in backdrop", 0);
        }
        cy += sc(6.0F);
        ui_wrapped_text(pc, right_x + padx, cy, inner_w,
                        "Choose a PNG, JPG, GIF or WebP from this device. A file named background placed beside AimTrainer.exe is used automatically until one is chosen.",
                        11.5F, c_white(0.42F));
        card_end(pc, right_x, y, col_w, cy);
        right_y = cy + sc(17.0F) + sc(14.0F);
    }

    // ---- Right: Target selection
    {
        float y = right_y;
        float cy = card_begin(pc, right_x, y, col_w, UiIcon::Target, "Target selection",
                              "Which detection is chosen and held.");
        double confidence = settings.confidence_percent;
        if (ui_slider(pc, right_x + padx, cy, inner_w, "set_confidence", "Model confidence", confidence, 1.0, 99.0, 1.0, 0, "%", "", true)) {
            settings.confidence_percent = static_cast<int>(std::lround(confidence));
            commit_assist(app);
        }
        double radius = settings.aim_radius;
        if (ui_slider(pc, right_x + padx, cy, inner_w, "set_radius", "Aim radius (0 = off)", radius, 0.0, 1200.0, 1.0, 0, " px", "Off", true)) {
            settings.aim_radius = static_cast<int>(std::lround(radius));
            commit_assist(app);
        }
        ui_checkbox_row(pc, right_x + padx, cy, inner_w, "set_lock", "Keep a stable tracked target", settings.lock_target, true, [&app, &settings]() {
            settings.lock_target = !settings.lock_target;
            commit_assist(app);
        });
        ui_checkbox_row(pc, right_x + padx, cy, inner_w, "set_training", "Include training-target classes", settings.include_training_targets, true, [&app, &settings]() {
            settings.include_training_targets = !settings.include_training_targets;
            commit_assist(app);
        });
        ui_checkbox_row(pc, right_x + padx, cy, inner_w, "set_head", "Prefer a head point when present", settings.prefer_head_point, true, [&app, &settings]() {
            settings.prefer_head_point = !settings.prefer_head_point;
            commit_assist(app);
        });
        ui_checkbox_row(pc, right_x + padx, cy, inner_w, "set_autoswitch", "Switch profile for the bound game in front", settings.auto_switch_profiles, true, [&app, &settings]() {
            settings.auto_switch_profiles = !settings.auto_switch_profiles;
            commit_assist(app);
        });
        card_end(pc, right_x, y, col_w, cy);
        right_y = cy + sc(17.0F) + sc(14.0F);
    }

    // ---- Right: Overlay & crosshair
    {
        float y = right_y;
        float cy = card_begin(pc, right_x, y, col_w, UiIcon::Eye, "Overlay & crosshair", "What the visible overlay draws.");
        struct Toggle { const char* id; const char* label; bool* value; };
        const Toggle toggles[] = {
            {"set_show_overlay", "Show transparent overlay", &settings.show_overlay},
            {"set_show_border", "Capture-region border", &settings.show_capture_border},
            {"set_show_boxes", "Detection boxes (one rainbow outline each)", &settings.show_boxes},
            {"set_show_targetline", "Selected-target line", &settings.show_target_line},
            {"set_show_predictionline", "Prediction line", &settings.show_prediction_line},
            {"set_show_aimring", "Aim-radius ring", &settings.show_aim_radius},
            {"set_show_crosshair", "Center crosshair", &settings.show_crosshair}
        };
        for (const auto& toggle : toggles) {
            bool value = *toggle.value;
            ui_checkbox_row(pc, right_x + padx, cy, inner_w, toggle.id, toggle.label, value, true, [&app, &settings, &toggle]() {
                *toggle.value = !*toggle.value;
                commit_assist(app);
            });
        }
        double size = settings.crosshair_size;
        if (ui_slider(pc, right_x + padx, cy, inner_w, "set_xhair_size", "Crosshair size", size, 3.0, 80.0, 1.0, 0, " px", "", true)) {
            settings.crosshair_size = static_cast<int>(std::lround(size));
            commit_assist(app);
        }
        double width = settings.crosshair_width;
        if (ui_slider(pc, right_x + padx, cy, inner_w, "set_xhair_width", "Crosshair width", width, 1.0, 8.0, 1.0, 0, " px", "", true)) {
            settings.crosshair_width = static_cast<int>(std::lround(width));
            commit_assist(app);
        }
        double period = settings.crosshair_period;
        if (ui_slider(pc, right_x + padx, cy, inner_w, "set_xhair_period", "Spin period", period, 0.0, 20.0, 0.1, 1, " s", "Still", true)) {
            settings.crosshair_period = period;
            commit_assist(app);
        }
        int colour = color_index_for(settings.crosshair_color);
        if (ui_pick_row(pc, right_x + padx, cy, inner_w, "set_xhair_colour", "Crosshair colour", kColorNames[colour],
                        kColorNames, 6, colour, true)) {
            if (colour >= 0 && colour < 5) {
                settings.crosshair_color = kColorValues[colour];
                commit_assist(app);
            } else {
                app.pending_colour = 1;
            }
        }
        card_end(pc, right_x, y, col_w, cy);
        right_y = cy + sc(17.0F) + sc(14.0F);
    }
}

void draw_profiles_page(App& app, PageCanvas& pc, float left_x, float& left_y, float right_x, float& right_y,
                        float col_w) {
    const float padx = sc(20.0F);
    const float inner_w = col_w - padx * 2.0F;

    // ---- Left: saved profiles
    {
        float y = left_y;
        std::string subtitle = std::to_string(app.assist_profiles.size()) + " stored";
        float cy = card_begin(pc, left_x, y, col_w, UiIcon::Layers, "Saved profiles", "Named presets stored beside the application.");
        ui_wrapped_text(pc, left_x + padx, cy, inner_w, subtitle, 11.5F, c_white(0.42F));
        if (app.assist_profiles.empty()) {
            ui_wrapped_text(pc, left_x + padx, cy, inner_w,
                            "Name a configuration on the right and choose Save as to keep it here.", 11.5F,
                            c_white(0.42F));
        } else {
            for (const auto& name : app.assist_profiles) {
                const auto binding = app.profile_games.find(name);
                const std::string label = binding == app.profile_games.end() ? name : name + "  -  " + binding->second;
                const bool selected = name == app.assist_profile_selected;
                const float row_h = sc(40.0F);
                ImGui::SetCursorScreenPos(ImVec2(left_x + padx, cy));
                ImGui::PushID(name.c_str());
                const bool clicked = ImGui::InvisibleButton("##profile", ImVec2(inner_w, row_h));
                const bool hovered = ImGui::IsItemHovered();
                ImGui::PopID();
                const float hot = anim_on((name + "_row").c_str(), hovered, 16.0F);
                if (selected) {
                    pc.dl->AddRectFilled(ImVec2(left_x + padx, cy), ImVec2(left_x + padx + inner_w, cy + row_h),
                                         c_accent(0.16F), sc(5.0F));
                    pc.dl->AddRect(ImVec2(left_x + padx, cy), ImVec2(left_x + padx + inner_w, cy + row_h),
                                   c_accent(0.34F), sc(5.0F), std::max(1.0F, sc(1.0F)));
                } else if (hot > 0.001F) {
                    pc.dl->AddRectFilled(ImVec2(left_x + padx, cy), ImVec2(left_x + padx + inner_w, cy + row_h),
                                         c_white(0.05F * hot), sc(5.0F));
                }
                draw_ui_icon(pc.dl, selected ? UiIcon::Layers : UiIcon::Folder,
                             ImVec2(left_x + padx + sc(20.0F), cy + row_h * 0.5F), sc(15.0F),
                             selected ? c_white(0.95F) : c_white(0.55F));
                const ImVec2 ts = text_measure(g_ui.medium, 13.0F, label);
                draw_text(pc.dl, g_ui.medium, 13.0F, ImVec2(left_x + padx + sc(40.0F), cy + (row_h - ts.y) * 0.5F),
                          selected ? c_white(0.97F) : c_white(0.65F + 0.25F * hot), label);
                cy += row_h + sc(3.0F);
                if (clicked) {
                    app.assist_profile_selected = name;
                    set_buffer(app.profile_name, sizeof(app.profile_name), name);
                    set_buffer(app.profile_game, sizeof(app.profile_game),
                               binding == app.profile_games.end() ? std::string{} : binding->second);
                }
            }
            cy -= sc(3.0F);
        }
        card_end(pc, left_x, y, col_w, cy);
        left_y = cy + sc(17.0F) + sc(14.0F);
    }

    // ---- Right: store or apply
    {
        float y = right_y;
        float cy = card_begin(pc, right_x, y, col_w, UiIcon::Folder, "Store or apply", "assist_profiles");
        ui_text_input(pc, right_x + padx, cy, inner_w, "profile_name", "Profile name", app.profile_name,
                      sizeof(app.profile_name), "Name this configuration");
        ui_text_input(pc, right_x + padx, cy, inner_w, "profile_game", "Bound game process", app.profile_game,
                      sizeof(app.profile_game), "e.g. cs2.exe");
        const float gap = sc(8.0F);
        const float half = (inner_w - gap) * 0.5F;
        const float h = sc(34.0F);
        const bool has_selection = !app.assist_profile_selected.empty();
        if (ui_button_at(pc, right_x + padx, cy, half, h, "profile_bind", "Bind", 0, has_selection)) {
            assist_profile_bind(app);
        }
        if (ui_button_at(pc, right_x + padx + half + gap, cy, half, h, "profile_save", "Save as", 1, true)) {
            assist_profile_save_as(app);
        }
        cy += h + gap;
        if (ui_button_at(pc, right_x + padx, cy, half, h, "profile_load", "Load selected", 0, has_selection)) {
            assist_profile_load(app);
        }
        if (ui_button_at(pc, right_x + padx + half + gap, cy, half, h, "profile_rename", "Rename selected", 0, has_selection)) {
            assist_profile_rename(app);
        }
        cy += h + gap;
        if (ui_button_at(pc, right_x + padx, cy, inner_w, h, "profile_delete", "Delete selected", 2, has_selection, UiIcon::Trash)) {
            assist_profile_delete(app);
        }
        cy += h + sc(8.0F);
        ui_wrapped_text(pc, right_x + padx, cy, inner_w,
                        "A profile keeps capture region, target selection, cursor response, keys and overlay settings together. Enter a game process such as cs2.exe and choose Save as (or Bind) so auto-switch loads this profile when that game is in front. Loading asks before replacing unsaved edits.",
                        11.5F, c_white(0.42F));
        card_end(pc, right_x, y, col_w, cy);
        right_y = cy + sc(17.0F) + sc(14.0F);
    }
}

void draw_diagnostics_page(App& app, PageCanvas& pc, float left_x, float& left_y, float right_x, float& right_y,
                           float col_w) {
    (void)right_x;
    (void)right_y;
    const float width = col_w * 2.0F + sc(14.0F);
    const float padx = sc(20.0F);
    const float inner_w = width - padx * 2.0F;
    float y = left_y;
    float cy = card_begin(pc, left_x, y, width, UiIcon::Info, "Diagnostic report",
                          "Saved beside the application as diagnostics.log.");
    const bool has_report = !app.diagnostics_report.empty();
    const float gap = sc(8.0F);
    const float bw = sc(150.0F);
    if (ui_button_at(pc, left_x + width - padx - bw * 2.0F - gap, y + sc(2.0F), bw, sc(30.0F), "diag_copy", "Copy report", 0,
                     has_report, UiIcon::Copy)) {
        copy_to_clipboard(app, app.diagnostics_report);
        report(app, "Report copied to the clipboard", 1);
    }
    if (ui_button_at(pc, left_x + width - padx - bw, y + sc(2.0F), bw, sc(30.0F), "diag_run", "Run diagnostics", 1, true,
                     UiIcon::Pulse)) {
        run_diagnostics_action(app);
    }
    if (!has_report) {
        cy += sc(6.0F);
        ui_wrapped_text(pc, left_x + padx, cy, inner_w,
                        "Checks settings, profile storage, target scoring and CPU inference on this machine. Choose Run diagnostics to create the report.",
                        12.0F, c_white(0.5F));
        cy += sc(8.0F);
        if (ui_button_at(pc, left_x + width * 0.5F - sc(95.0F), cy, sc(190.0F), sc(34.0F), "diag_run_empty",
                         "Run diagnostics", 1, true, UiIcon::Pulse)) {
            run_diagnostics_action(app);
        }
        cy += sc(34.0F);
    } else {
        struct Line {
            std::string text;
            ImU32 color;
            bool blank;
        };
        std::vector<Line> lines;
        std::size_t start = 0;
        while (start <= app.diagnostics_report.size()) {
            const std::size_t end = app.diagnostics_report.find('\n', start);
            std::string line = app.diagnostics_report.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            ImU32 color = c_white(0.55F);
            if (line.rfind("PASS", 0) == 0) color = c_mint(0.9F);
            else if (line.rfind("FAIL", 0) == 0) color = c_rose(0.95F);
            else if (line.rfind("WARN", 0) == 0) color = c_amber(0.95F);
            else if (line.rfind("INFO", 0) == 0) color = c_white(0.5F);
            else if (line.rfind("Model-backed", 0) == 0 || line.rfind("Grief diagnostics", 0) == 0) color = c_white(0.95F);
            lines.push_back(Line{line, color, line.empty()});
            if (end == std::string::npos) break;
            start = end + 1;
        }
        const float line_h = sc(17.5F);
        float box_h = sc(24.0F);
        for (const auto& line : lines) box_h += line.blank ? sc(8.0F) : line_h;
        const ImVec2 box_min(left_x + padx, cy);
        const ImVec2 box_max(left_x + padx + inner_w, cy + box_h);
        pc.dl->AddRectFilled(box_min, box_max, c_black(0.35F), sc(6.0F));
        pc.dl->AddRect(box_min, box_max, c_white(0.065F), sc(6.0F), std::max(1.0F, sc(1.0F)));
        float ly = cy + sc(12.0F);
        for (const auto& line : lines) {
            if (line.blank) {
                ly += sc(8.0F);
                continue;
            }
            draw_text(pc.dl, g_ui.mono, 11.5F, ImVec2(box_min.x + sc(14.0F), ly), line.color, line.text);
            ly += line_h;
        }
        cy += box_h;
    }
    card_end(pc, left_x, y, width, cy);
    left_y = cy + sc(17.0F) + sc(14.0F);
    right_y = left_y;
}

// ---------------------------------------------------------------------------
// Root, sidebar, header and overlays
// ---------------------------------------------------------------------------

void draw_background(App& app, ImDrawList* dl, ImVec2 size) {
    dl->AddRectFilled(ImVec2(0.0F, 0.0F), size, IM_COL32(8, 8, 11, 255));
    const BgFrame* frame = ui_background_frame();
    if (frame == nullptr || frame->view == nullptr || g_ui.bg_width <= 0 || g_ui.bg_height <= 0) return;
    const auto& s = app.detection_settings;
    const float brightness = static_cast<float>(std::clamp(s.background_brightness, 0.4, 1.4));
    const float zoom = static_cast<float>(std::max(1.03, std::clamp(s.background_zoom, 1.0, 1.6)));
    const float fit = std::max(size.x / static_cast<float>(g_ui.bg_width), size.y / static_cast<float>(g_ui.bg_height)) * zoom;
    const ImVec2 drawn(static_cast<float>(g_ui.bg_width) * fit, static_cast<float>(g_ui.bg_height) * fit);
    const ImVec2 origin((size.x - drawn.x) * 0.5F, (size.y - drawn.y) * 0.5F);
    const int level = static_cast<int>(std::clamp(brightness, 0.0F, 1.0F) * 255.0F);
    const ImU32 tint = IM_COL32(level, level, level, 255);
    dl->AddImage(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<intptr_t>(frame->view))), origin,
                 ImVec2(origin.x + drawn.x, origin.y + drawn.y), ImVec2(0.0F, 0.0F), ImVec2(1.0F, 1.0F), tint);
    if (g_ui.bg_builtin) {
        const auto T = [&](float tx, float ty) {
            return ImVec2(origin.x + tx / static_cast<float>(g_ui.bg_width) * drawn.x,
                          origin.y + ty / static_cast<float>(g_ui.bg_height) * drawn.y);
        };
        const float b = std::clamp(brightness, 0.0F, 1.0F);
        const auto grey = [&](float value, float alpha) {
            const int v = static_cast<int>(std::clamp(value * b, 0.0F, 1.0F) * 255.0F);
            return IM_COL32(v, v, v, static_cast<int>(alpha * 255.0F));
        };
        const ImVec2 panel[] = {T(297.0F, 84.0F), T(691.0F, 72.0F), T(773.0F, 600.0F), T(271.0F, 600.0F)};
        dl->AddConvexPolyFilled(panel, 4, grey(0.60F, 0.86F));
        const ImVec2 shade[] = {T(620.0F, 78.0F), T(691.0F, 72.0F), T(773.0F, 600.0F), T(654.0F, 600.0F)};
        dl->AddConvexPolyFilled(shade, 4, c_black(0.16F));
        dl->AddLine(T(520.0F, 86.0F), T(500.0F, 600.0F), c_black(0.10F), sc(2.0F));
        dl->AddLine(T(780.0F, 100.0F), T(820.0F, 600.0F), c_white(0.05F), sc(2.0F));
        const ImVec2 blob[] = {T(394.0F, 600.0F), T(430.0F, 530.0F), T(522.0F, 506.0F), T(643.0F, 494.0F), T(732.0F, 600.0F)};
        dl->AddConvexPolyFilled(blob, 5, c_black(0.86F));
        ImFont* black = g_ui.blackletter;
        const float gsize = drawn.x * 0.183F;
        if (black != nullptr) {
            const ImVec2 gsize_text = black->CalcTextSizeA(gsize, FLT_MAX, 0.0F, "grief");
            const ImVec2 center = T(512.0F, 330.0F);
            dl->AddText(black, gsize, ImVec2(center.x - gsize_text.x * 0.5F, center.y - gsize_text.y * 0.5F),
                        grey(0.95F, 0.94F), "grief");
        }
        const ImVec2 rage = T(352.0F, 452.0F);
        dl->AddText(g_ui.medium, drawn.x * 0.024F, rage, grey(0.92F, 0.72F), "rage w");
    }
    if (brightness > 1.0001F) dl->AddRectFilled(ImVec2(0.0F, 0.0F), size, c_white((brightness - 1.0F) * 0.55F));
    const float dim = static_cast<float>(std::clamp(s.background_dim, 0.0, 0.8));
    if (dim > 0.001F) dl->AddRectFilled(ImVec2(0.0F, 0.0F), size, c_black(dim));
}

void draw_sidebar(App& app, ImDrawList* dl, ImVec2 size) {
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float side_w = sc(268.0F);
    const float step = sc(6.0F);
    const ImU32 left_color = IM_COL32(9, 9, 12, 226);
    for (float y = 0.0F; y < size.y; y += step) {
        const float edge = side_w - sc(9.0F) + sc(6.0F) * (std::sin(y * 0.031F / std::max(0.5F, g_ui.scale)) +
                                                            0.55F * std::sin(y * 0.11F / std::max(0.5F, g_ui.scale) + 1.7F) +
                                                            0.3F * std::sin(y * 0.27F / std::max(0.5F, g_ui.scale) + 0.4F));
        const float width = std::clamp(edge, side_w * 0.86F, side_w);
        dl->AddRectFilledMultiColor(ImVec2(0.0F, y), ImVec2(width, y + step), left_color, IM_COL32(14, 14, 19, 154),
                                    IM_COL32(14, 14, 19, 154), left_color);
    }
    // Brand
    draw_text(dl, g_ui.emphasis, 21.0F, ImVec2(sc(21.0F), sc(20.0F)), c_white(0.97F), "Grief");
    draw_text(dl, g_ui.medium, 10.5F, ImVec2(sc(22.0F), sc(47.0F)), c_white(0.42F), "Beta");
    // Gear button
    {
        const ImVec2 gmin(sc(268.0F - 44.0F), sc(20.0F));
        ImGui::SetCursorScreenPos(gmin);
        ImGui::InvisibleButton("sidebar_gear", ImVec2(sc(30.0F), sc(30.0F)));
        const bool hovered = ImGui::IsItemHovered();
        const bool clicked = ImGui::IsItemClicked();
        const float hot = anim_on("sidebar_gear_hover", hovered, 16.0F);
        if (hot > 0.001F) dl->AddRectFilled(gmin, ImVec2(gmin.x + sc(30.0F), gmin.y + sc(30.0F)), c_white(0.08F * hot), sc(5.0F));
        draw_ui_icon(dl, UiIcon::Gear, ImVec2(gmin.x + sc(15.0F), gmin.y + sc(15.0F)), sc(17.0F), c_white(0.72F + 0.25F * hot));
        if (clicked) go_to(app, Page::AssistSettings);
    }
    draw_text(dl, g_ui.medium, 11.0F, ImVec2(sc(21.0F), sc(88.0F)), c_white(0.40F), "Category");

    // Navigation
    const UiIcon icons[kPageCount]{UiIcon::Target, UiIcon::Sliders, UiIcon::Layers, UiIcon::Info};
    float item_y = sc(110.0F);
    const float item_h = sc(42.0F);
    const float item_x = sc(8.0F);
    const float item_w = side_w - sc(20.0F);
    float active_y = item_y;
    float active_h = item_h;
    bool has_active = false;
    float cursor = item_y;
    bool any_match = false;
    for (int index = 0; index < kPageCount; ++index) {
        const auto page = static_cast<Page>(index);
        const char* label = page_title(page);
        if (!matches_search(label, app.search)) continue;
        any_match = true;
        if (page == app.page) {
            active_y = cursor;
            active_h = item_h;
            has_active = true;
        }
        cursor += item_h + sc(3.0F);
    }
    if (!g_ui.instant_anim) {
        if (!g_ui.nav_ready) {
            g_ui.nav_y = active_y;
            g_ui.nav_h = active_h;
            g_ui.nav_ready = true;
        }
    } else {
        g_ui.nav_y = active_y;
        g_ui.nav_h = active_h;
        g_ui.nav_ready = true;
    }
    anim_to(g_ui.nav_y, active_y, 18.0F);
    anim_to(g_ui.nav_h, active_h, 18.0F);
    if (has_active) {
        dl->AddRectFilled(ImVec2(item_x, g_ui.nav_y), ImVec2(item_x + item_w, g_ui.nav_y + g_ui.nav_h), c_white(0.11F), sc(5.0F));
        dl->AddRect(ImVec2(item_x, g_ui.nav_y), ImVec2(item_x + item_w, g_ui.nav_y + g_ui.nav_h), c_white(0.07F), sc(5.0F), std::max(1.0F, sc(1.0F)));
        dl->AddRectFilled(ImVec2(item_x, g_ui.nav_y + sc(9.0F)), ImVec2(item_x + sc(2.5F), g_ui.nav_y + g_ui.nav_h - sc(9.0F)), c_accent2(0.95F), sc(2.0F));
    }
    float cy = item_y;
    for (int index = 0; index < kPageCount; ++index) {
        const auto page = static_cast<Page>(index);
        const char* label = page_title(page);
        if (!matches_search(label, app.search)) continue;
        const bool selected = page == app.page;
        ImGui::SetCursorScreenPos(ImVec2(item_x, cy));
        ImGui::PushID(static_cast<int>(page) + 400);
        ImGui::InvisibleButton("##nav", ImVec2(item_w, item_h));
        const bool hovered = ImGui::IsItemHovered();
        const bool clicked = ImGui::IsItemClicked();
        ImGui::PopID();
        const float hot = anim_on((std::string("nav_") + label).c_str(), hovered, 16.0F);
        if (!selected && hot > 0.001F) {
            dl->AddRectFilled(ImVec2(item_x, cy), ImVec2(item_x + item_w, cy + item_h), c_white(0.05F * hot), sc(5.0F));
        }
        draw_ui_icon(dl, icons[index], ImVec2(item_x + sc(22.0F), cy + item_h * 0.5F), sc(17.0F),
                     selected ? c_white(0.97F) : c_white(0.56F + 0.3F * hot));
        const ImVec2 ts = text_measure(g_ui.medium, 14.5F, label);
        draw_text(dl, selected ? g_ui.emphasis : g_ui.medium, 14.5F,
                  ImVec2(item_x + sc(44.0F), cy + (item_h - ts.y) * 0.5F),
                  selected ? c_white(1.0F) : c_white(0.56F + 0.34F * hot), label);
        cy += item_h + sc(3.0F);
        if (clicked) go_to(app, page);
    }
    if (!any_match) {
        draw_text(dl, g_ui.medium, 12.0F, ImVec2(sc(20.0F), item_y + sc(6.0F)), c_white(0.42F), "No pages match that search.");
    }

    // Bottom: search + status + activity
    const float search_y = size.y - sc(92.0F);
    ImGui::SetCursorScreenPos(ImVec2(sc(18.0F), search_y));
    ImGui::PushID("sidebar_search");
    ImGui::SetNextItemWidth(sc(216.0F));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.0F, 0.0F, 0.0F, 0.30F));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.0F, 0.0F, 0.0F, 0.36F));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.0F, 0.0F, 0.0F, 0.40F));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0F, 1.0F, 1.0F, 0.07F));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, ImVec4(1.0F, 1.0F, 1.0F, 0.24F));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(sc(9.0F), sc(7.0F)));
    ImGui::InputTextWithHint("##search", "Search pages", app.search, sizeof(app.search));
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(5);
    ImGui::PopID();

    const float status_y = size.y - sc(42.0F);
    const auto& status = app.status;
    const ImU32 dot_color = !status.error.empty() ? c_rose() : status.calibrating ? c_accent2()
                            : status.running && (status.paused || !status.model_ready) ? c_amber()
                            : status.running ? c_mint() : IM_COL32(142, 142, 156, 255);
    const float pulse = status.running && !status.paused ? (0.5F + 0.5F * std::sin(static_cast<float>(now_seconds()) * 4.0F)) : 0.0F;
    if (pulse > 0.0F) {
        dl->AddCircleFilled(ImVec2(sc(24.0F), status_y + sc(14.0F)), sc(6.0F + pulse * 2.0F), fade_color(dot_color, 0.22F * pulse), 16);
    }
    dl->AddCircleFilled(ImVec2(sc(24.0F), status_y + sc(14.0F)), sc(3.5F), dot_color, 16);
    draw_text(dl, g_ui.medium, 11.5F, ImVec2(sc(36.0F), status_y + sc(5.0F)), c_white(0.58F), status_text(status));
    {
        const ImVec2 bell_min(sc(268.0F - 44.0F), status_y);
        ImGui::SetCursorScreenPos(bell_min);
        ImGui::InvisibleButton("sidebar_bell", ImVec2(sc(26.0F), sc(26.0F)));
        const bool hovered = ImGui::IsItemHovered();
        const bool clicked = ImGui::IsItemClicked();
        const float hot = anim_on("sidebar_bell_hover", hovered, 16.0F);
        if (hot > 0.001F) dl->AddRectFilled(bell_min, ImVec2(bell_min.x + sc(26.0F), bell_min.y + sc(26.0F)), c_white(0.08F * hot), sc(4.0F));
        draw_ui_icon(dl, UiIcon::Bell, ImVec2(bell_min.x + sc(13.0F), bell_min.y + sc(13.0F)), sc(16.0F), c_white(0.68F + 0.25F * hot));
        if (app.unread > 0 && !app.notifications_open) {
            dl->AddCircleFilled(ImVec2(bell_min.x + sc(20.0F), bell_min.y + sc(6.0F)), sc(3.0F), c_accent2(), 12);
        }
        if (clicked) {
            app.notifications_open = !app.notifications_open;
            if (app.notifications_open) app.unread = 0;
        }
    }
    (void)mouse;
}

void draw_header(App& app, ImDrawList* dl, ImVec2 size) {
    const float side_w = sc(268.0F);
    const float left = side_w + sc(30.0F);
    draw_text(dl, g_ui.medium, 11.5F, ImVec2(left, sc(15.0F)), c_white(0.40F), "Grief");
    draw_ui_icon(dl, UiIcon::Target, ImVec2(left + sc(42.0F), sc(22.0F)), 1.0F, c_white(0.0F));
    dl->AddLine(ImVec2(left + sc(39.0F), sc(18.0F)), ImVec2(left + sc(45.0F), sc(22.0F)), c_white(0.35F), std::max(1.0F, sc(1.4F)));
    dl->AddLine(ImVec2(left + sc(45.0F), sc(22.0F)), ImVec2(left + sc(39.0F), sc(26.0F)), c_white(0.35F), std::max(1.0F, sc(1.4F)));
    draw_text(dl, g_ui.medium, 11.5F, ImVec2(left + sc(51.0F), sc(15.0F)), c_white(0.68F), page_title(app.page));

    draw_text(dl, g_ui.emphasis, 26.0F, ImVec2(left, sc(36.0F)), c_white(0.97F), page_title(app.page));
    const char* meta = app.page == Page::Assist ? "Target: closest"
                       : app.page == Page::AssistSettings ? "Tune with care"
                       : app.page == Page::AssistProfiles ? "Local profiles"
                       : "Local checks";
    const ImVec2 ms = text_measure(g_ui.medium, 14.0F, meta);
    draw_text(dl, g_ui.medium, 14.0F, ImVec2(size.x - sc(24.0F) - ms.x, sc(46.0F)), c_white(0.88F), meta);

    // Close button
    {
        const ImVec2 cmin(size.x - sc(44.0F), sc(10.0F));
        ImGui::SetCursorScreenPos(cmin);
        ImGui::InvisibleButton("window_close", ImVec2(sc(32.0F), sc(32.0F)));
        const bool hovered = ImGui::IsItemHovered();
        const bool clicked = ImGui::IsItemClicked();
        const float hot = anim_on("window_close_hover", hovered, 18.0F);
        if (hot > 0.001F) dl->AddRectFilled(cmin, ImVec2(cmin.x + sc(32.0F), cmin.y + sc(32.0F)), c_white(0.08F * hot), sc(5.0F));
        draw_ui_icon(dl, UiIcon::Close, ImVec2(cmin.x + sc(16.0F), cmin.y + sc(16.0F)), sc(16.0F), c_white(0.72F + 0.26F * hot));
        if (clicked && app.window != nullptr) PostMessageW(app.window, WM_CLOSE, 0, 0);
    }
    // Drag handle across the header (left of the close button)
    {
        const ImVec2 dmin(side_w + sc(10.0F), sc(6.0F));
        const ImVec2 dsize(std::max(sc(10.0F), size.x - side_w - sc(80.0F)), sc(30.0F));
        ImGui::SetCursorScreenPos(dmin);
        ImGui::InvisibleButton("title_drag", dsize);
        if (ImGui::IsItemClicked()) g_ui.drag_requested = true;
    }
}

void draw_settings_footer(App& app, ImVec2 size) {
    const float side_w = sc(268.0F);
    const float bar_h = sc(56.0F);
    const float bar_x = side_w + sc(30.0F);
    const float bar_w = size.x - bar_x - sc(22.0F);
    const float bar_y = size.y - bar_h - sc(16.0F);
    ImGui::SetNextWindowPos(ImVec2(bar_x, bar_y), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(bar_w, bar_h), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0F, 0.0F));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0F);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0F, 0.0F, 0.0F, 0.0F));
    ImGui::Begin("##settings_footer", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                 ImGuiWindowFlags_NoNav);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetWindowPos();
    PageCanvas pc;
    pc.dl = dl;
    dl->AddRectFilled(origin, ImVec2(origin.x + bar_w, origin.y + bar_h), c_black(0.55F), sc(9.0F));
    dl->AddRect(origin, ImVec2(origin.x + bar_w, origin.y + bar_h), c_white(0.10F), sc(9.0F), std::max(1.0F, sc(1.0F)));
    const ImU32 dot = app.assist_dirty ? c_amber() : c_mint();
    dl->AddCircleFilled(ImVec2(origin.x + sc(20.0F), origin.y + bar_h * 0.5F), sc(4.0F), dot, 14);
    draw_text(pc.dl, g_ui.medium, 12.0F, ImVec2(origin.x + sc(32.0F), origin.y + bar_h * 0.5F - sc(9.0F)),
              app.assist_dirty ? c_amber(0.95F) : c_white(0.58F), app.assist_dirty ? "Unsaved changes" : "No unsaved changes");
    const float btn_h = sc(34.0F);
    const float btn_y = origin.y + (bar_h - btn_h) * 0.5F;
    const float save_w = sc(132.0F);
    const float defaults_w = sc(150.0F);
    if (ui_button_at(pc, origin.x + bar_w - save_w - sc(14.0F), btn_y, save_w, btn_h, "footer_save", "Save & apply", 1, true)) {
        save_assist(app);
    }
    if (ui_button_at(pc, origin.x + bar_w - save_w - defaults_w - sc(22.0F), btn_y, defaults_w, btn_h, "footer_defaults",
                     "Restore defaults", 0, true)) {
        ask_confirm(app, "Restore assist defaults?",
                    "Every assist setting returns to its built-in default. Current edits are replaced.",
                    "Restore defaults", app.assist_dirty, [&app]() {
                        app.detection_settings = aimtrainer::DetectionSettings{};
                        apply_assist_settings(app);
                        mark_assist_dirty(app);
                        ui_load_background(app);
                        report(app, "Assist settings restored to defaults. Save to keep them.", 2);
                    });
    }
    ImGui::End();
}

void draw_page(App& app, ImVec2 size) {
    const float side_w = sc(268.0F);
    const float header_h = sc(82.0F);
    const bool settings_page = app.page == Page::AssistSettings;
    const float footer_space = settings_page ? sc(74.0F) : 0.0F;
    const float page_w = size.x - side_w;
    const float page_h = size.y - header_h;
    ImGui::SetCursorScreenPos(ImVec2(side_w, header_h));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0F, 0.0F, 0.0F, 0.0F));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(sc(30.0F), sc(4.0F)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0F, 0.0F));
    ImGui::BeginChild("page_scroll", ImVec2(page_w, std::max(sc(40.0F), page_h - footer_space)),
                      ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 base = ImGui::GetCursorScreenPos();
    const float content_w = ImGui::GetContentRegionAvail().x;
    const float gap = sc(14.0F);
    const float col_w = (content_w - gap) * 0.5F;
    const float eased = ease_out(clamp01(g_ui.page_anim));
    g_ui.alpha = g_ui.instant_anim ? 1.0F : eased;
    g_ui.offset_y = g_ui.instant_anim ? 0.0F : (1.0F - eased) * sc(10.0F);
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);
    PageCanvas pc;
    pc.dl = dl;
    float left_y = base.y + g_ui.offset_y;
    float right_y = base.y + g_ui.offset_y;
    const float left_x = base.x;
    const float right_x = base.x + col_w + gap;
    switch (app.page) {
    case Page::Assist: draw_assist_page(app, pc, left_x, left_y, right_x, right_y, col_w); break;
    case Page::AssistSettings: draw_settings_page(app, pc, left_x, left_y, right_x, right_y, col_w); break;
    case Page::AssistProfiles: draw_profiles_page(app, pc, left_x, left_y, right_x, right_y, col_w); break;
    case Page::Diagnostics: draw_diagnostics_page(app, pc, left_x, left_y, right_x, right_y, col_w); break;
    }
    const float bottom = std::max(left_y, right_y);
    dl->ChannelsSetCurrent(0);
    card_paint(pc);
    dl->ChannelsMerge();
    ImGui::SetCursorScreenPos(base);
    ImGui::Dummy(ImVec2(std::max(sc(1.0F), content_w), std::max(sc(1.0F), bottom - base.y)));
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    g_ui.alpha = 1.0F;
    g_ui.offset_y = 0.0F;
}

void draw_overlays(App& app, ImVec2 size) {
    const ImGuiIO& io = ImGui::GetIO();
    const float scale = g_ui.scale;

    if (app.notifications_open) {
        ImGui::SetNextWindowPos(ImVec2(size.x - sc(372.0F), sc(16.0F)), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(sc(352.0F), sc(380.0F)), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.065F, 0.063F, 0.09F, 0.97F));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0F, 1.0F, 1.0F, 0.11F));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, sc(9.0F));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(sc(14.0F), sc(12.0F)));
        if (ImGui::Begin("Activity", &app.notifications_open,
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize)) {
            ImGui::BeginDisabled(app.activity.empty());
            if (ImGui::Button("Clear", ImVec2(sc(84.0F), sc(28.0F)))) {
                app.activity.clear();
                app.unread = 0;
            }
            ImGui::EndDisabled();
            ImGui::Separator();
            if (app.activity.empty()) {
                ImGui::PushTextWrapPos(0.0F);
                ImGui::TextUnformatted("Saved settings, profile changes and detection events appear here.");
                ImGui::PopTextWrapPos();
            } else {
                ImGui::BeginChild("activity_scroll", ImVec2(0.0F, 0.0F), ImGuiChildFlags_None);
                int shown = 0;
                for (const auto& entry : app.activity) {
                    if (shown >= 24) break;
                    const ImVec4 tone = entry.tone == 1 ? ImVec4(0.42F, 0.89F, 0.68F, 1.0F)
                                      : entry.tone == 2 ? ImVec4(0.96F, 0.76F, 0.41F, 1.0F)
                                      : entry.tone == 3 ? ImVec4(1.0F, 0.48F, 0.56F, 1.0F)
                                                        : ImVec4(0.706F, 0.294F, 1.0F, 1.0F);
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.93F, 0.93F, 0.96F, 1.0F));
                    ImGui::PushTextWrapPos(0.0F);
                    ImGui::TextUnformatted(entry.text.c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::PopStyleColor();
                    ImGui::PushStyleColor(ImGuiCol_Text, tone);
                    ImGui::TextUnformatted(relative_time(entry.at).c_str());
                    ImGui::PopStyleColor();
                    ImGui::Spacing();
                    ++shown;
                }
                ImGui::EndChild();
            }
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
    }

    if (app.confirm.pending) {
        const float alpha = anim_to(g_ui.anims[0x51A7u], 1.0F, 18.0F);
        ImGui::GetForegroundDrawList()->AddRectFilled(ImVec2(0.0F, 0.0F), io.DisplaySize, c_black(0.58F * alpha));
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5F, io.DisplaySize.y * 0.5F), ImGuiCond_Always, ImVec2(0.5F, 0.5F));
        ImGui::SetNextWindowSize(ImVec2(sc(460.0F), 0.0F), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.07F, 0.068F, 0.095F, 0.98F));
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0F, 1.0F, 1.0F, 0.12F));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, sc(10.0F));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(sc(20.0F), sc(18.0F)));
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize;
        if (ImGui::Begin("##confirm_modal", nullptr, flags)) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.97F, 0.97F, 0.99F, 1.0F));
            ImGui::TextUnformatted(app.confirm.title.c_str());
            ImGui::PopStyleColor();
            ImGui::PushTextWrapPos(0.0F);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.72F, 0.72F, 0.78F, 1.0F));
            ImGui::TextUnformatted(app.confirm.message.c_str());
            ImGui::PopStyleColor();
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            const float bw = sc(120.0F);
            const bool cancel = ImGui::Button("Cancel", ImVec2(bw, sc(34.0F)));
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Button, app.confirm.danger ? ImVec4(0.97F, 0.45F, 0.52F, 0.22F) : ImVec4(0.71F, 0.29F, 1.0F, 0.85F));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, app.confirm.danger ? ImVec4(0.97F, 0.45F, 0.52F, 0.34F) : ImVec4(0.76F, 0.36F, 1.0F, 0.95F));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, app.confirm.danger ? ImVec4(0.97F, 0.45F, 0.52F, 0.42F) : ImVec4(0.65F, 0.24F, 0.95F, 0.95F));
            const bool accept = ImGui::Button(app.confirm.confirm_label.c_str(), ImVec2(sc(160.0F), sc(34.0F)));
            ImGui::PopStyleColor(3);
            if (cancel || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                app.confirm.pending = false;
                app.confirm.on_confirm = nullptr;
                g_ui.anims[0x51A7u] = 0.0F;
            } else if (accept) {
                app.confirm.pending = false;
                auto action = std::move(app.confirm.on_confirm);
                app.confirm.on_confirm = nullptr;
                g_ui.anims[0x51A7u] = 0.0F;
                if (action) action();
            }
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor(2);
    }

    const double now = now_seconds();
    app.toasts.erase(std::remove_if(app.toasts.begin(), app.toasts.end(), [now](const Toast& toast) {
                         return now - toast.born > toast.life + 0.45;
                     }),
                     app.toasts.end());
    if (!app.toasts.empty()) {
        ImGui::SetNextWindowPos(ImVec2(size.x - sc(16.0F), size.y - sc(16.0F)), ImGuiCond_Always, ImVec2(1.0F, 1.0F));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0F, 0.0F));
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoFocusOnAppearing |
                                       ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize |
                                       ImGuiWindowFlags_NoBackground;
        if (ImGui::Begin("##toasts", nullptr, flags)) {
            ImDrawList* fg = ImGui::GetWindowDrawList();
            float ty = ImGui::GetCursorScreenPos().y;
            const float toast_w = sc(320.0F);
            for (const auto& toast : app.toasts) {
                const double age = now - toast.born;
                if (age > toast.life) continue;
                float enter = 1.0F;
                if (!g_ui.instant_anim) enter = ease_out(clamp01(static_cast<float>(age / 0.22)));
                const float exit = toast.life - age < 0.3 ? static_cast<float>(clamp01((toast.life - age) / 0.3)) : 1.0F;
                const float alpha = enter * exit;
                const float slide = (1.0F - enter) * sc(18.0F);
                const ImU32 tone = toast.tone == 1 ? c_mint() : toast.tone == 2 ? c_amber() : toast.tone == 3 ? c_rose() : c_accent2();
                const float line_h = sc(18.0F);
                const float wrap = toast_w - sc(52.0F);
                std::vector<std::string> lines;
                std::string line;
                std::size_t pos = 0;
                while (pos <= toast.text.size()) {
                    std::size_t next = toast.text.find(' ', pos);
                    if (next == std::string::npos) next = toast.text.size();
                    const std::string word = toast.text.substr(pos, next - pos);
                    const std::string candidate = line.empty() ? word : line + " " + word;
                    if (text_measure(g_ui.medium, 12.0F, candidate).x > wrap && !line.empty()) {
                        lines.push_back(line);
                        line = word;
                    } else {
                        line = candidate;
                    }
                    if (next >= toast.text.size()) break;
                    pos = next + 1;
                }
                if (!line.empty()) lines.push_back(line);
                const float toast_h = std::max(sc(46.0F), sc(20.0F) + static_cast<float>(lines.size()) * line_h);
                const ImVec2 tmin(size.x - sc(16.0F) - toast_w + slide, ty);
                const ImVec2 tmax(tmin.x + toast_w, ty + toast_h);
                fg->AddRectFilled(tmin, tmax, fade_color(IM_COL32(17, 16, 24, 245), alpha), sc(7.0F));
                fg->AddRect(tmin, tmax, fade_color(c_white(0.11F), alpha), sc(7.0F), std::max(1.0F, sc(1.0F)));
                fg->AddRectFilled(ImVec2(tmin.x, tmin.y + sc(6.0F)), ImVec2(tmin.x + sc(2.0F), tmax.y - sc(6.0F)),
                                  fade_color(tone, alpha), sc(2.0F));
                draw_text(fg, g_ui.medium, 12.0F, ImVec2(tmin.x + sc(16.0F), tmin.y + sc(11.0F)), fade_color(tone, alpha),
                          toast.tone == 1 ? "OK" : toast.tone == 2 ? "!" : toast.tone == 3 ? "X" : "*");
                float ly = tmin.y + (toast_h - static_cast<float>(lines.size()) * line_h) * 0.5F;
                for (const auto& text_line : lines) {
                    draw_text(fg, g_ui.medium, 12.0F, ImVec2(tmin.x + sc(38.0F), ly), fade_color(c_white(0.95F), alpha), text_line);
                    ly += line_h;
                }
                ty += toast_h + sc(8.0F);
            }
            ImGui::Dummy(ImVec2(toast_w, std::max(sc(1.0F), ty - ImGui::GetCursorScreenPos().y)));
        }
        ImGui::End();
        ImGui::PopStyleVar();
    }
}

void draw_root(App& app) {
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 size = io.DisplaySize;
    g_ui.alpha = 1.0F;
    ImGui::SetNextWindowPos(ImVec2(0.0F, 0.0F), ImGuiCond_Always);
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0F, 0.0F));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0F);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0F);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0F, 0.0F, 0.0F, 0.0F));
    ImGui::Begin("##grief_root", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus |
                 ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();

    g_ui.page_anim = anim_to(g_ui.page_anim, 1.0F, 14.0F);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    draw_background(app, dl, size);
    draw_sidebar(app, dl, size);
    draw_header(app, dl, size);
    draw_page(app, size);
    if (app.page == Page::AssistSettings) draw_settings_footer(app, size);
    ImGui::End();

    draw_overlays(app, size);
}

// ---------------------------------------------------------------------------
// Frame tick and window procedures
// ---------------------------------------------------------------------------

void tick(App& app) {
    app.status = app.runtime.status();
    static std::string applied_font;
    if (!g_font_sets.empty() && applied_font != app.detection_settings.ui_font) {
        applied_font = app.detection_settings.ui_font;
        apply_font_selection(applied_font);
    }
    if (g_ui.bg_reload_requested && !ImGui::IsMouseDown(0)) {
        g_ui.bg_reload_requested = false;
        apply_assist_settings(app);
        ui_load_background(app);
    }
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
    case WM_NCCALCSIZE:
        if (wparam == TRUE) {
            if (IsZoomed(hwnd)) {
                auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lparam);
                const int frame = GetSystemMetrics(SM_CXSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
                params->rgrc[0].left += frame;
                params->rgrc[0].right -= frame;
                params->rgrc[0].top += frame;
                params->rgrc[0].bottom -= frame;
            }
            return 0;
        }
        break;
    case WM_NCHITTEST: {
        if (IsZoomed(hwnd)) return HTCLIENT;
        POINT pt{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        RECT wr{};
        GetWindowRect(hwnd, &wr);
        const int border = std::max(4, static_cast<int>(std::lround(6.0F * g_ui.scale)));
        const bool left = pt.x < wr.left + border;
        const bool right = pt.x >= wr.right - border;
        const bool top = pt.y < wr.top + border;
        const bool bottom = pt.y >= wr.bottom - border;
        if (top && left) return HTTOPLEFT;
        if (top && right) return HTTOPRIGHT;
        if (bottom && left) return HTBOTTOMLEFT;
        if (bottom && right) return HTBOTTOMRIGHT;
        if (left) return HTLEFT;
        if (right) return HTRIGHT;
        if (top) return HTTOP;
        if (bottom) return HTBOTTOM;
        return HTCLIENT;
    }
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

    g_ui.instant_anim = true;
    bool ok = true;
    std::vector<std::uint64_t> hashes;
    std::vector<std::vector<std::uint32_t>> frames;
    for (int index = 0; index < kPageCount && ok; ++index) {
        app.page = static_cast<Page>(index);
        g_ui.page_anim = 1.0F;
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
        io.DeltaTime = 1.0F / 60.0F;
        imkit::ApplyTheme(g_ui.theme, g_ui.scale);
        ImGui::NewFrame();
        draw_root(app);
        ImGui::Render();
        const float clear[4]{0.031F, 0.031F, 0.043F, 1.0F};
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
    g_ui.instant_anim = false;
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
        if (!smoke_test_mode) MessageBoxW(nullptr, message, L"Grief", MB_ICONERROR | MB_OK);
        OutputDebugStringW(message);
        OutputDebugStringW(L"\n");
        return 1;
    };

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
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
    overlay_class.lpszClassName = L"GriefOverlay";
    if (!RegisterClassExW(&overlay_class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return startup_error(L"Grief could not register its detection overlay.");
    }
    WNDCLASSEXW window_class{sizeof(WNDCLASSEXW)};
    window_class.lpfnWndProc = MainProc;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = nullptr;
    window_class.lpszClassName = L"GriefMainWindow";
    if (!RegisterClassExW(&window_class)) {
        return startup_error(L"Grief could not register its main window.");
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
        app.window = CreateWindowExW(0, window_class.lpszClassName, L"Grief",
                                     WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                     work.left + std::max(0, (work_width - window_width) / 2),
                                     work.top + std::max(0, (work_height - window_height) / 2),
                                     window_width, window_height, nullptr, nullptr, instance, nullptr);
        if (app.window == nullptr) {
            g_app = nullptr;
            return startup_error(L"Grief could not create its main window.");
        }
        {
            const int corner = 2;
            DwmSetWindowAttribute(app.window, 33, &corner, sizeof(corner));
        }

        Graphics gfx;
        if (!gfx.create(app.window)) {
            DestroyWindow(app.window);
            g_app = nullptr;
            return startup_error(L"Grief could not initialize Direct3D 11.");
        }
        g_ui.device = gfx.device;

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        ImGui_ImplWin32_Init(app.window);
        ImGui_ImplDX11_Init(gfx.device, gfx.context);
        if (!load_ui_fonts(g_ui.scale, app.base_directory)) {
            io.Fonts->AddFontDefault();
        }
        configure_theme();
        apply_font_selection(app.detection_settings.ui_font);
        imkit::ApplyTheme(g_ui.theme, g_ui.scale);
        ui_load_background(app);

        app.overlay_window = CreateWindowExW(
            WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
            L"GriefOverlay", L"Grief detection overlay", WS_POPUP, 0, 0,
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
                const float clear[4]{0.031F, 0.031F, 0.043F, 1.0F};
                gfx.context->OMSetRenderTargets(1, &gfx.rtv, nullptr);
                gfx.context->ClearRenderTargetView(gfx.rtv, clear);
                ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
                gfx.swap_chain->Present(1, 0);
                if (g_ui.drag_requested) {
                    g_ui.drag_requested = false;
                    ReleaseCapture();
                    SendMessageW(app.window, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                }
            }
            exit_code = 0;
        }

        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        ui_release_background();
        g_ui.device = nullptr;
        gfx.shutdown();
        if (app.window != nullptr && IsWindow(app.window)) DestroyWindow(app.window);
        g_app = nullptr;
    }
    CoUninitialize();
    return exit_code;
}
