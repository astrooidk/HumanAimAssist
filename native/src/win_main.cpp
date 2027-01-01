#include "core.hpp"
#include "runtime.hpp"

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <mmsystem.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <windowsx.h>

namespace {
using Clock = std::chrono::steady_clock;
constexpr int kSidebarWidth = 206;
constexpr UINT_PTR kTimerId = 1;
constexpr UINT_PTR kSplashTimerId = 2;
constexpr int kSplashDurationMs = 8500;
constexpr int kPageCount = 8;
constexpr COLORREF kTransparentKey = RGB(0, 255, 0);

enum ControlId {
    NavAssist = 1001, NavAssistSettings, NavAssistProfiles,
    NavDashboard, NavPractice, NavSettings, NavProfiles, NavDiagnostics,
    PracticeStart = 1101, PracticeStop, DashboardStart,
    SettingTargetSize = 1201, SettingTargetSpeed, SettingTargetCount,
    SettingDuration, SettingAimRadius, SettingFpsCap, SettingCrosshairSize,
    SettingCrosshairWidth, SettingCrosshairSpeed,
    SettingShowCrosshair = 1221, SettingShowRadius, SettingShowLabels, SettingShowTrails,
    SettingColor = 1225, SettingsSave, SettingsDefaults, SettingColorPicker,
    ProfileList = 1301, ProfileName, ProfileSave, ProfileLoad, ProfileRename, ProfileDelete, ProfileDuplicate,
    DiagnosticsRun = 1401, DiagnosticsCopy, DiagnosticsText,
    AssistStart = 1501, AssistStop, AssistPause, AssistStatus, AssistModel, AssistMetrics, AssistReason,
    AssistSettingsSave, AssistSettingsDefaults, AssistProfileList, AssistProfileName,
    AssistProfileSave, AssistProfileLoad, AssistProfileRename, AssistProfileDelete,
    AssistRegionWidth = 1601, AssistRegionHeight, AssistOffsetX, AssistOffsetY,
    AssistConfidence, AssistAimRadius, AssistSensitivity, AssistSmoothing,
    AssistPrediction, AssistBodyOffset, AssistCaptureFps, AssistRenderFps,
    AssistActivationKey = 1621, AssistPauseKey,
    AssistShowOverlay = 1631, AssistShowBorder, AssistShowBoxes, AssistShowLabels,
    AssistShowConfidence, AssistShowTargetLine, AssistShowPredictionLine, AssistShowAimRadius,
    AssistShowCrosshair, AssistLockTarget, AssistTrainingTargets, AssistPreferHead,
    AssistCrosshairSize = 1651, AssistCrosshairWidth, AssistCrosshairPeriod, AssistCrosshairColor,
    AssistChooseColor, SplashContinue = 1705, SplashMute
};

enum class Page { Assist, AssistSettings, AssistProfiles, Dashboard, Practice, Settings, Profiles, Diagnostics };

constexpr COLORREF kBackground = RGB(12, 17, 28);
constexpr COLORREF kSidebar = RGB(9, 13, 22);
constexpr COLORREF kCard = RGB(20, 29, 45);
constexpr COLORREF kAccent = RGB(56, 179, 255);
constexpr COLORREF kAccentDim = RGB(24, 76, 112);
constexpr COLORREF kText = RGB(231, 239, 250);
constexpr COLORREF kMuted = RGB(146, 163, 187);
constexpr std::array<int, 22> kAssistKeyCodes{
    0x02, 0x01, 0x04, 0x05, 0x06, 0x70, 0x71, 0x72, 0x73, 0x74, 0x75,
    0x76, 0x77, 0x78, 0x79, 0x7a, 0x7b, 0x20, 0x10, 0x11, 0x12, 0x1b
};
constexpr std::array<const wchar_t*, 22> kAssistKeyNames{
    L"Right mouse button", L"Left mouse button", L"Middle mouse button", L"Mouse button 4", L"Mouse button 5",
    L"F1", L"F2", L"F3", L"F4", L"F5", L"F6", L"F7", L"F8", L"F9", L"F10", L"F11", L"F12",
    L"Space", L"Shift", L"Ctrl", L"Alt", L"Escape"
};
constexpr std::array<const char*, 5> kAssistColorValues{
    "#45c3ff", "#b58aff", "#65e6b4", "#f2f6ff", "#ffbd69"
};
constexpr std::array<const wchar_t*, 5> kAssistColorNames{
    L"Sky blue", L"Violet", L"Mint", L"White", L"Amber"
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
          detection_settings(aimtrainer::load_detection_settings(assist_config_path)),
          session(settings) {}

    HWND window = nullptr;
    HWND overlay_window = nullptr;
    std::array<HWND, kPageCount> pages{};
    std::array<HWND, kPageCount> nav_buttons{};
    std::map<int, HWND> controls;
    std::map<int, HWND> value_labels;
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
    HWND assist_heading = nullptr;
    HWND assist_subtitle = nullptr;
    HWND assist_status_label = nullptr;
    HWND assist_model_label = nullptr;
    HWND assist_metrics_label = nullptr;
    HWND assist_reason_label = nullptr;
    HWND assist_footer_label = nullptr;
    HWND startup_splash = nullptr;
    HWND splash_mute = nullptr;
    std::vector<std::uint8_t> splash_pixels;
    std::vector<std::uint8_t> intro_wave;
    UINT splash_image_width = 0;
    UINT splash_image_height = 0;
    bool assist_dirty = false;
    bool skip_intro = false;
    bool intro_muted = false;
    Clock::time_point last_assist_refresh = Clock::now();
    Clock::time_point last_overlay_refresh = Clock::now();
    Page page = Page::Assist;
    HWND canvas = nullptr;
    HWND dashboard_heading = nullptr;
    HWND dashboard_subtitle = nullptr;
    HWND dashboard_hits = nullptr;
    HWND dashboard_accuracy = nullptr;
    HWND dashboard_streak = nullptr;
    HWND dashboard_status = nullptr;
    HWND dashboard_footer = nullptr;
    HWND practice_stats = nullptr;
    HWND practice_status = nullptr;
    HWND footer_status = nullptr;
    HFONT font = nullptr;
    HBRUSH background_brush = nullptr;
    HBRUSH sidebar_brush = nullptr;
    HBRUSH card_brush = nullptr;
    aimtrainer::Point cursor{400.0, 240.0};
    bool cursor_inside = false;
    bool dirty = false;
    Clock::time_point last_tick = Clock::now();
};

std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int count = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (count <= 0) return std::wstring(text.begin(), text.end());
    std::wstring result(static_cast<std::size_t>(count), L'\0');
    if (MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, result.data(), count) == 0) {
        return std::wstring(text.begin(), text.end());
    }
    result.pop_back();
    return result;
}

std::string narrow_ascii(const std::wstring& text) {
    std::string result;
    result.reserve(text.size());
    for (const wchar_t ch : text) {
        if (ch > 0x7f) return {};
        result.push_back(static_cast<char>(ch));
    }
    return result;
}

void apply_font(HWND control, App* app) {
    if (control != nullptr && app->font != nullptr) {
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(app->font), TRUE);
    }
}

HWND add_static(HWND parent, App* app, const wchar_t* text, int id = 0,
                DWORD extra_style = 0) {
    HWND control = CreateWindowExW(0, L"STATIC", text,
        WS_CHILD | WS_VISIBLE | SS_LEFT | extra_style,
        0, 0, 10, 10, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
    apply_font(control, app);
    if (id != 0) app->controls[id] = control;
    return control;
}

HWND add_button(HWND parent, App* app, int id, const wchar_t* text) {
    HWND control = CreateWindowExW(0, L"BUTTON", text,
        WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
        0, 0, 10, 10, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
    apply_font(control, app);
    app->controls[id] = control;
    return control;
}

HWND add_checkbox(HWND parent, App* app, int id, const wchar_t* text) {
    HWND control = CreateWindowExW(0, L"BUTTON", text,
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | BS_LEFT | BS_VCENTER,
        0, 0, 10, 10, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
    apply_font(control, app);
    app->controls[id] = control;
    return control;
}

HWND add_trackbar(HWND parent, App* app, int id, int minimum, int maximum) {
    HWND control = CreateWindowExW(0, TRACKBAR_CLASSW, L"",
        WS_CHILD | WS_VISIBLE | TBS_HORZ,
        0, 0, 10, 30, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
    SendMessageW(control, TBM_SETRANGEMIN, FALSE, minimum);
    SendMessageW(control, TBM_SETRANGEMAX, TRUE, maximum);
    SendMessageW(control, TBM_SETPAGESIZE, 0, 10);
    apply_font(control, app);
    app->controls[id] = control;
    return control;
}

void set_text(HWND control, const std::wstring& text) {
    if (control == nullptr) return;
    const int length = GetWindowTextLengthW(control);
    std::wstring current(static_cast<std::size_t>(std::max(0, length)) + 1U, L'\0');
    GetWindowTextW(control, current.data(), length + 1);
    current.resize(static_cast<std::size_t>(std::max(0, length)));
    if (current != text) SetWindowTextW(control, text.c_str());
}

std::wstring format_number(int value) {
    return std::to_wstring(value);
}

std::wstring format_accuracy(double value) {
    wchar_t buffer[32]{};
    swprintf_s(buffer, std::size(buffer), L"%.0f%%", value);
    return buffer;
}

void set_page(App* app, Page page);
void update_value_labels(App* app);
void read_settings_from_controls(App* app);
void write_settings_to_controls(App* app);
void read_assist_settings_from_controls(App* app);
void refresh_profiles(App* app);
void refresh_assist_profiles(App* app);
void write_assist_settings_to_controls(App* app);
void update_stats(App* app);
void update_assist_ui(App* app);
void update_overlay(App* app, const aimtrainer::RuntimeStatus& status);
void dismiss_splash(App* app);
void layout(App* app, int width, int height);
COLORREF parse_color(const std::string& hex);
void show_error(App* app, const std::string& message, const wchar_t* title = L"Aim Trainer");

void add_assist_slider(HWND parent, App* app, int id, const wchar_t* label, int minimum, int maximum) {
    add_static(parent, app, label, id + 500);
    add_static(parent, app, L"0", id + 600);
    add_trackbar(parent, app, id, minimum, maximum);
    app->value_labels[id] = app->controls[id + 600];
}

void create_page_windows(App* app) {
    for (int index = 0; index < kPageCount; ++index) {
        app->pages[static_cast<std::size_t>(index)] = CreateWindowExW(0, L"AimTrainerPage", L"",
            WS_CHILD | WS_CLIPCHILDREN | (index == 0 ? WS_VISIBLE : 0), 0, 0, 100, 100,
            app->window, nullptr, GetModuleHandleW(nullptr), app);
    }

    HWND dashboard = app->pages[static_cast<std::size_t>(Page::Dashboard)];
    app->dashboard_heading = add_static(dashboard, app, L"TRAINING OVERVIEW");
    app->dashboard_subtitle = add_static(dashboard, app, L"Build consistency with focused, local practice.");
    app->dashboard_hits = add_static(dashboard, app, L"HITS\n0");
    app->dashboard_accuracy = add_static(dashboard, app, L"ACCURACY\n0%");
    app->dashboard_streak = add_static(dashboard, app, L"BEST STREAK\n0");
    app->dashboard_status = add_static(dashboard, app, L"Ready when you are.");
    add_button(dashboard, app, DashboardStart, L"Start a practice session");
    app->dashboard_footer = add_static(dashboard, app, L"Click moving targets in the practice area. Your cursor stays under your control.");

    HWND practice = app->pages[static_cast<std::size_t>(Page::Practice)];
    app->practice_status = add_static(practice, app, L"Practice is stopped.");
    app->practice_stats = add_static(practice, app, L"Hits 0    Misses 0    Accuracy 0%    Best streak 0");
    add_button(practice, app, PracticeStart, L"Start / restart");
    add_button(practice, app, PracticeStop, L"Stop");
    app->canvas = CreateWindowExW(0, L"AimTrainerCanvas", L"",
        WS_CHILD | WS_VISIBLE | WS_BORDER, 0, 0, 10, 10, practice, nullptr,
        GetModuleHandleW(nullptr), app);
    apply_font(app->canvas, app);

    HWND settings_page = app->pages[static_cast<std::size_t>(Page::Settings)];
    const struct { int id; const wchar_t* label; int low; int high; } sliders[] = {
        {SettingTargetSize, L"Target size (px)", 8, 60},
        {SettingTargetSpeed, L"Target speed (px/s)", 20, 700},
        {SettingTargetCount, L"Targets at once", 1, 12},
        {SettingDuration, L"Session length (sec)", 15, 300},
        {SettingAimRadius, L"Aim-radius highlight (0 = off)", 0, 600},
        {SettingFpsCap, L"Render cap (0 = uncapped)", 0, 240},
        {SettingCrosshairSize, L"Star size (px)", 4, 50},
        {SettingCrosshairWidth, L"Star line width", 1, 8},
        {SettingCrosshairSpeed, L"Spin period (sec; 0 = still)", 0, 20}
    };
    for (const auto& slider : sliders) {
        add_static(settings_page, app, slider.label, slider.id + 300);
        add_static(settings_page, app, L"0", slider.id + 400);
        add_trackbar(settings_page, app, slider.id, slider.low, slider.high);
        app->value_labels[slider.id] = app->controls[slider.id + 400];
    }
    add_static(settings_page, app, L"Star colour", 1700);
    HWND color = CreateWindowExW(0, L"COMBOBOX", L"", 
        WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 150, 180, settings_page,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(SettingColor)),
        GetModuleHandleW(nullptr), nullptr);
    const wchar_t* colors[] = {L"Sky blue", L"Violet", L"Mint", L"White", L"Amber", L"Current custom colour"};
    for (const auto* item : colors) SendMessageW(color, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
    apply_font(color, app);
    app->controls[SettingColor] = color;
    add_button(settings_page, app, SettingColorPicker, L"Choose colour");
    add_checkbox(settings_page, app, SettingShowCrosshair, L"Show spinning star crosshair");
    add_checkbox(settings_page, app, SettingShowRadius, L"Show aim-radius ring around pointer");
    add_checkbox(settings_page, app, SettingShowLabels, L"Show target labels");
    add_checkbox(settings_page, app, SettingShowTrails, L"Show target motion trails");
    add_button(settings_page, app, SettingsSave, L"Save settings");
    add_button(settings_page, app, SettingsDefaults, L"Restore defaults");

    HWND profiles = app->pages[static_cast<std::size_t>(Page::Profiles)];
    add_static(profiles, app, L"Profiles", 0);
    add_static(profiles, app, L"Save and switch local practice presets. Loading an edited profile asks before discarding changes.");
    HWND list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
        WS_CHILD | WS_VISIBLE | LBS_NOTIFY | WS_VSCROLL | LBS_NOINTEGRALHEIGHT,
        0, 0, 10, 10, profiles,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ProfileList)), GetModuleHandleW(nullptr), nullptr);
    apply_font(list, app);
    app->controls[ProfileList] = list;
    HWND name = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        0, 0, 10, 10, profiles,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(ProfileName)), GetModuleHandleW(nullptr), nullptr);
    apply_font(name, app);
    app->controls[ProfileName] = name;
    add_button(profiles, app, ProfileSave, L"Save as");
    add_button(profiles, app, ProfileLoad, L"Load selected");
    add_button(profiles, app, ProfileRename, L"Rename");
    add_button(profiles, app, ProfileDelete, L"Delete");
    add_button(profiles, app, ProfileDuplicate, L"Duplicate selected");

    HWND diagnostics = app->pages[static_cast<std::size_t>(Page::Diagnostics)];
    add_static(diagnostics, app, L"Local checks for settings, profiles, practice scoring, and model startup.");
    add_button(diagnostics, app, DiagnosticsRun, L"Run diagnostics");
    add_button(diagnostics, app, DiagnosticsCopy, L"Copy report");
    HWND report = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"Run diagnostics to create a report.",
        WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL,
        0, 0, 10, 10, diagnostics,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(DiagnosticsText)), GetModuleHandleW(nullptr), nullptr);
    apply_font(report, app);
    app->controls[DiagnosticsText] = report;

    HWND assist = app->pages[static_cast<std::size_t>(Page::Assist)];
    app->assist_heading = add_static(assist, app, L"MODEL-BACKED SCREEN ASSISTANCE");
    app->assist_subtitle = add_static(assist, app,
        L"CPU ONNX detection · standard Windows screen capture · visible overlay · no automatic clicks");
    app->assist_status_label = add_static(assist, app, L"STOPPED — start detection when you're ready", AssistStatus);
    app->assist_model_label = add_static(assist, app, L"Model: sunxds_0.8.0.onnx", AssistModel);
    app->assist_metrics_label = add_static(assist, app, L"Capture 0 FPS    Inference 0 FPS    Detections 0", AssistMetrics);
    app->assist_reason_label = add_static(assist, app, L"Cursor movement is off until you hold the activation key.", AssistReason);
    add_button(assist, app, AssistStart, L"Start assistance");
    add_button(assist, app, AssistStop, L"Stop");
    add_button(assist, app, AssistPause, L"Pause");
    app->assist_footer_label = add_static(assist, app,
        L"Hold the configured activation key to assist. Release it to interrupt; press the pause key to pause.");

    HWND assist_settings = app->pages[static_cast<std::size_t>(Page::AssistSettings)];
    add_static(assist_settings, app, L"Capture, target selection, and cursor response");
    const struct { int id; const wchar_t* label; int minimum; int maximum; } assist_sliders[] = {
        {AssistRegionWidth, L"Capture width (px)", 160, 1920},
        {AssistRegionHeight, L"Capture height (px)", 160, 1080},
        {AssistOffsetX, L"Horizontal offset (px)", -960, 960},
        {AssistOffsetY, L"Vertical offset (px)", -540, 540},
        {AssistConfidence, L"Confidence (%)", 1, 99},
        {AssistAimRadius, L"Aim radius (0 = off)", 0, 1200},
        {AssistCaptureFps, L"Capture limit (FPS)", 5, 240},
        {AssistRenderFps, L"Overlay limit (FPS)", 1, 240},
        {AssistSensitivity, L"Cursor response (%)", 1, 200},
        {AssistSmoothing, L"Smoothing (%)", 5, 100},
        {AssistPrediction, L"Prediction (ms)", 0, 500},
        {AssistBodyOffset, L"Body point offset (%)", 0, 100},
        {AssistCrosshairSize, L"Crosshair size (px)", 3, 80},
        {AssistCrosshairWidth, L"Crosshair width", 1, 8},
        {AssistCrosshairPeriod, L"Crosshair period (0 = still)", 0, 200}
    };
    for (const auto& slider : assist_sliders) {
        add_assist_slider(assist_settings, app, slider.id, slider.label, slider.minimum, slider.maximum);
    }
    add_static(assist_settings, app, L"Activation key", 1701);
    add_static(assist_settings, app, L"Pause key", 1702);
    add_static(assist_settings, app, L"Crosshair colour", 1703);
    const auto create_key_combo = [assist_settings, app](int id) {
        HWND combo = CreateWindowExW(0, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            0, 0, 180, 240, assist_settings,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        for (const auto* name : kAssistKeyNames) SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
        apply_font(combo, app);
        app->controls[id] = combo;
    };
    create_key_combo(AssistActivationKey);
    create_key_combo(AssistPauseKey);
    HWND assist_color = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        0, 0, 150, 160, assist_settings,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(AssistCrosshairColor)), GetModuleHandleW(nullptr), nullptr);
    for (const auto* name : kAssistColorNames) SendMessageW(assist_color, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
    SendMessageW(assist_color, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Custom colour"));
    apply_font(assist_color, app);
    app->controls[AssistCrosshairColor] = assist_color;
    add_button(assist_settings, app, AssistChooseColor, L"Choose colour");

    const struct { int id; const wchar_t* label; } assist_checks[] = {
        {AssistShowOverlay, L"Show transparent overlay"},
        {AssistShowBorder, L"Show capture-region border"},
        {AssistShowBoxes, L"Show detection boxes"},
        {AssistShowLabels, L"Show class labels"},
        {AssistShowConfidence, L"Show confidence values"},
        {AssistShowTargetLine, L"Show selected-target line"},
        {AssistShowPredictionLine, L"Show prediction line"},
        {AssistShowAimRadius, L"Show aim-radius ring"},
        {AssistShowCrosshair, L"Show center crosshair"},
        {AssistLockTarget, L"Prefer a stable tracked target"},
        {AssistTrainingTargets, L"Include training-target classes"},
        {AssistPreferHead, L"Prefer a head point when present"}
    };
    for (const auto& item : assist_checks) add_checkbox(assist_settings, app, item.id, item.label);
    add_button(assist_settings, app, AssistSettingsSave, L"Save and apply");
    add_button(assist_settings, app, AssistSettingsDefaults, L"Restore defaults");

    HWND assist_profiles = app->pages[static_cast<std::size_t>(Page::AssistProfiles)];
    add_static(assist_profiles, app, L"Assist profiles", 0);
    add_static(assist_profiles, app, L"Save named capture, targeting, and overlay presets in assist_profiles.");
    HWND assist_list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
        WS_CHILD | WS_VISIBLE | LBS_NOTIFY | WS_VSCROLL | LBS_NOINTEGRALHEIGHT,
        0, 0, 10, 10, assist_profiles,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(AssistProfileList)), GetModuleHandleW(nullptr), nullptr);
    apply_font(assist_list, app);
    app->controls[AssistProfileList] = assist_list;
    HWND assist_name = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        0, 0, 10, 10, assist_profiles,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(AssistProfileName)), GetModuleHandleW(nullptr), nullptr);
    apply_font(assist_name, app);
    app->controls[AssistProfileName] = assist_name;
    add_button(assist_profiles, app, AssistProfileSave, L"Save as");
    add_button(assist_profiles, app, AssistProfileLoad, L"Load selected");
    add_button(assist_profiles, app, AssistProfileRename, L"Rename");
    add_button(assist_profiles, app, AssistProfileDelete, L"Delete");

    refresh_profiles(app);
    refresh_assist_profiles(app);
    write_settings_to_controls(app);
    write_assist_settings_to_controls(app);
    layout(app, 1100, 720);
    set_page(app, Page::Assist);
}

void set_page(App* app, Page page) {
    app->page = page;
    for (int index = 0; index < kPageCount; ++index) {
        ShowWindow(app->pages[static_cast<std::size_t>(index)],
                   index == static_cast<int>(page) ? SW_SHOW : SW_HIDE);
        if (app->nav_buttons[static_cast<std::size_t>(index)] != nullptr) {
            InvalidateRect(app->nav_buttons[static_cast<std::size_t>(index)], nullptr, TRUE);
        }
    }
    InvalidateRect(app->window, nullptr, TRUE);
}

void update_value_labels(App* app) {
    const std::pair<int, int> ids[] = {
        {SettingTargetSize, app->settings.target_radius},
        {SettingTargetSpeed, app->settings.target_speed},
        {SettingTargetCount, app->settings.target_count},
        {SettingDuration, app->settings.duration_seconds},
        {SettingAimRadius, app->settings.aim_radius},
        {SettingFpsCap, app->settings.fps_cap},
        {SettingCrosshairSize, app->settings.crosshair_size},
        {SettingCrosshairWidth, app->settings.crosshair_width},
        {SettingCrosshairSpeed, static_cast<int>(std::lround(app->settings.crosshair_speed))}
    };
    for (const auto& [id, value] : ids) {
        const auto found = app->value_labels.find(id);
        if (found == app->value_labels.end()) continue;
        std::wstring text = format_number(value);
        if (id == SettingAimRadius && value == 0) text = L"Off";
        if (id == SettingFpsCap && value == 0) text = L"Uncapped";
        if (id == SettingCrosshairSpeed && value == 0) text = L"Still";
        set_text(found->second, text);
    }
}

void read_settings_from_controls(App* app) {
    const auto get_position = [app](int id) {
        return static_cast<int>(SendMessageW(app->controls[id], TBM_GETPOS, 0, 0));
    };
    app->settings.target_radius = get_position(SettingTargetSize);
    app->settings.target_speed = get_position(SettingTargetSpeed);
    app->settings.target_count = get_position(SettingTargetCount);
    app->settings.duration_seconds = get_position(SettingDuration);
    app->settings.aim_radius = get_position(SettingAimRadius);
    app->settings.fps_cap = get_position(SettingFpsCap);
    app->settings.crosshair_size = get_position(SettingCrosshairSize);
    app->settings.crosshair_width = get_position(SettingCrosshairWidth);
    app->settings.crosshair_speed = static_cast<double>(get_position(SettingCrosshairSpeed));
    app->settings.show_crosshair = Button_GetCheck(app->controls[SettingShowCrosshair]) == BST_CHECKED;
    app->settings.show_aim_radius = Button_GetCheck(app->controls[SettingShowRadius]) == BST_CHECKED;
    app->settings.show_labels = Button_GetCheck(app->controls[SettingShowLabels]) == BST_CHECKED;
    app->settings.show_trails = Button_GetCheck(app->controls[SettingShowTrails]) == BST_CHECKED;
    const LRESULT color_index = SendMessageW(app->controls[SettingColor], CB_GETCURSEL, 0, 0);
    constexpr const char* color_values[] = {"#45c3ff", "#b58aff", "#65e6b4", "#f2f6ff", "#ffbd69"};
    if (color_index >= 0 && color_index < 5) {
        app->settings.crosshair_color = color_values[color_index];
    }
    app->settings = aimtrainer::clamp_settings(app->settings);
    app->session.set_settings(app->settings);
    update_value_labels(app);
}

void write_settings_to_controls(App* app) {
    app->settings = aimtrainer::clamp_settings(app->settings);
    const std::pair<int, int> values[] = {
        {SettingTargetSize, app->settings.target_radius},
        {SettingTargetSpeed, app->settings.target_speed},
        {SettingTargetCount, app->settings.target_count},
        {SettingDuration, app->settings.duration_seconds},
        {SettingAimRadius, app->settings.aim_radius},
        {SettingFpsCap, app->settings.fps_cap},
        {SettingCrosshairSize, app->settings.crosshair_size},
        {SettingCrosshairWidth, app->settings.crosshair_width},
        {SettingCrosshairSpeed, static_cast<int>(std::lround(app->settings.crosshair_speed))}
    };
    for (const auto& [id, value] : values) {
        SendMessageW(app->controls[id], TBM_SETPOS, TRUE, value);
    }
    Button_SetCheck(app->controls[SettingShowCrosshair], app->settings.show_crosshair ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(app->controls[SettingShowRadius], app->settings.show_aim_radius ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(app->controls[SettingShowLabels], app->settings.show_labels ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(app->controls[SettingShowTrails], app->settings.show_trails ? BST_CHECKED : BST_UNCHECKED);
    constexpr const char* color_values[] = {"#45c3ff", "#b58aff", "#65e6b4", "#f2f6ff", "#ffbd69"};
    int selected = 5;
    for (int index = 0; index < 5; ++index) {
        if (app->settings.crosshair_color == color_values[index]) selected = index;
    }
    SendMessageW(app->controls[SettingColor], CB_SETCURSEL, selected, 0);
    app->session.set_settings(app->settings);
    update_value_labels(app);
    if (app->canvas != nullptr) InvalidateRect(app->canvas, nullptr, FALSE);
}

void select_key_combo(HWND combo, int key_code) {
    for (std::size_t index = 0; index < kAssistKeyCodes.size(); ++index) {
        if (kAssistKeyCodes[index] == key_code) {
            SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(index), 0);
            return;
        }
    }
    SendMessageW(combo, CB_SETCURSEL, 0, 0);
}

int read_key_combo(HWND combo, int fallback) {
    const LRESULT selected = SendMessageW(combo, CB_GETCURSEL, 0, 0);
    if (selected < 0 || static_cast<std::size_t>(selected) >= kAssistKeyCodes.size()) return fallback;
    return kAssistKeyCodes[static_cast<std::size_t>(selected)];
}

std::wstring format_assist_value(int id, int value) {
    std::wstring result = std::to_wstring(value);
    if (id == AssistConfidence || id == AssistSensitivity || id == AssistSmoothing || id == AssistBodyOffset) {
        result += L"%";
    } else if (id == AssistPrediction) {
        result += L" ms";
    } else if (id == AssistOffsetX || id == AssistOffsetY || id == AssistRegionWidth || id == AssistRegionHeight ||
               id == AssistAimRadius || id == AssistCrosshairSize) {
        result += L" px";
    } else if (id == AssistCrosshairPeriod) {
        if (value == 0) return L"Still";
        wchar_t buffer[32]{};
        swprintf_s(buffer, std::size(buffer), L"%.1f s", static_cast<double>(value) / 10.0);
        return buffer;
    }
    if (id == AssistAimRadius && value == 0) return L"Off";
    return result;
}

void update_assist_value_labels(App* app) {
    const auto& settings = app->detection_settings;
    const std::pair<int, int> values[] = {
        {AssistRegionWidth, settings.region_width}, {AssistRegionHeight, settings.region_height},
        {AssistOffsetX, settings.region_offset_x}, {AssistOffsetY, settings.region_offset_y},
        {AssistConfidence, settings.confidence_percent}, {AssistAimRadius, settings.aim_radius},
        {AssistCaptureFps, settings.capture_fps}, {AssistRenderFps, settings.render_fps},
        {AssistSensitivity, static_cast<int>(std::lround(settings.sensitivity * 100.0))},
        {AssistSmoothing, static_cast<int>(std::lround(settings.smoothing * 100.0))},
        {AssistPrediction, static_cast<int>(std::lround(settings.prediction_seconds * 1000.0))},
        {AssistBodyOffset, static_cast<int>(std::lround(settings.body_point_offset * 100.0))},
        {AssistCrosshairSize, settings.crosshair_size}, {AssistCrosshairWidth, settings.crosshair_width},
        {AssistCrosshairPeriod, static_cast<int>(std::lround(settings.crosshair_period * 10.0))}
    };
    for (const auto& [id, value] : values) {
        const auto found = app->value_labels.find(id);
        if (found != app->value_labels.end()) set_text(found->second, format_assist_value(id, value));
    }
}

void read_assist_settings_from_controls(App* app) {
    const auto position = [app](int id) {
        return static_cast<int>(SendMessageW(app->controls[id], TBM_GETPOS, 0, 0));
    };
    auto& settings = app->detection_settings;
    settings.region_width = position(AssistRegionWidth);
    settings.region_height = position(AssistRegionHeight);
    settings.region_offset_x = position(AssistOffsetX);
    settings.region_offset_y = position(AssistOffsetY);
    settings.confidence_percent = position(AssistConfidence);
    settings.aim_radius = position(AssistAimRadius);
    settings.capture_fps = position(AssistCaptureFps);
    settings.render_fps = position(AssistRenderFps);
    settings.sensitivity = static_cast<double>(position(AssistSensitivity)) / 100.0;
    settings.smoothing = static_cast<double>(position(AssistSmoothing)) / 100.0;
    settings.prediction_seconds = static_cast<double>(position(AssistPrediction)) / 1000.0;
    settings.body_point_offset = static_cast<double>(position(AssistBodyOffset)) / 100.0;
    settings.crosshair_size = position(AssistCrosshairSize);
    settings.crosshair_width = position(AssistCrosshairWidth);
    settings.crosshair_period = static_cast<double>(position(AssistCrosshairPeriod)) / 10.0;
    settings.activation_key = read_key_combo(app->controls[AssistActivationKey], settings.activation_key);
    settings.pause_key = read_key_combo(app->controls[AssistPauseKey], settings.pause_key);
    settings.show_overlay = Button_GetCheck(app->controls[AssistShowOverlay]) == BST_CHECKED;
    settings.show_capture_border = Button_GetCheck(app->controls[AssistShowBorder]) == BST_CHECKED;
    settings.show_boxes = Button_GetCheck(app->controls[AssistShowBoxes]) == BST_CHECKED;
    settings.show_labels = Button_GetCheck(app->controls[AssistShowLabels]) == BST_CHECKED;
    settings.show_confidence = Button_GetCheck(app->controls[AssistShowConfidence]) == BST_CHECKED;
    settings.show_target_line = Button_GetCheck(app->controls[AssistShowTargetLine]) == BST_CHECKED;
    settings.show_prediction_line = Button_GetCheck(app->controls[AssistShowPredictionLine]) == BST_CHECKED;
    settings.show_aim_radius = Button_GetCheck(app->controls[AssistShowAimRadius]) == BST_CHECKED;
    settings.show_crosshair = Button_GetCheck(app->controls[AssistShowCrosshair]) == BST_CHECKED;
    settings.lock_target = Button_GetCheck(app->controls[AssistLockTarget]) == BST_CHECKED;
    settings.include_training_targets = Button_GetCheck(app->controls[AssistTrainingTargets]) == BST_CHECKED;
    settings.prefer_head_point = Button_GetCheck(app->controls[AssistPreferHead]) == BST_CHECKED;
    const LRESULT color_index = SendMessageW(app->controls[AssistCrosshairColor], CB_GETCURSEL, 0, 0);
    if (color_index >= 0 && static_cast<std::size_t>(color_index) < kAssistColorValues.size()) {
        settings.crosshair_color = kAssistColorValues[static_cast<std::size_t>(color_index)];
    }
    settings = aimtrainer::normalize_settings(std::move(settings));
    update_assist_value_labels(app);
    app->runtime.update_settings(settings);
}

void write_assist_settings_to_controls(App* app) {
    app->detection_settings = aimtrainer::normalize_settings(std::move(app->detection_settings));
    const auto& settings = app->detection_settings;
    const std::pair<int, int> values[] = {
        {AssistRegionWidth, settings.region_width}, {AssistRegionHeight, settings.region_height},
        {AssistOffsetX, settings.region_offset_x}, {AssistOffsetY, settings.region_offset_y},
        {AssistConfidence, settings.confidence_percent}, {AssistAimRadius, settings.aim_radius},
        {AssistCaptureFps, settings.capture_fps}, {AssistRenderFps, settings.render_fps},
        {AssistSensitivity, static_cast<int>(std::lround(settings.sensitivity * 100.0))},
        {AssistSmoothing, static_cast<int>(std::lround(settings.smoothing * 100.0))},
        {AssistPrediction, static_cast<int>(std::lround(settings.prediction_seconds * 1000.0))},
        {AssistBodyOffset, static_cast<int>(std::lround(settings.body_point_offset * 100.0))},
        {AssistCrosshairSize, settings.crosshair_size}, {AssistCrosshairWidth, settings.crosshair_width},
        {AssistCrosshairPeriod, static_cast<int>(std::lround(settings.crosshair_period * 10.0))}
    };
    for (const auto& [id, value] : values) {
        SendMessageW(app->controls[id], TBM_SETPOS, TRUE, value);
    }
    const std::pair<int, bool> checks[] = {
        {AssistShowOverlay, settings.show_overlay}, {AssistShowBorder, settings.show_capture_border},
        {AssistShowBoxes, settings.show_boxes}, {AssistShowLabels, settings.show_labels},
        {AssistShowConfidence, settings.show_confidence}, {AssistShowTargetLine, settings.show_target_line},
        {AssistShowPredictionLine, settings.show_prediction_line}, {AssistShowAimRadius, settings.show_aim_radius},
        {AssistShowCrosshair, settings.show_crosshair}, {AssistLockTarget, settings.lock_target},
        {AssistTrainingTargets, settings.include_training_targets}, {AssistPreferHead, settings.prefer_head_point}
    };
    for (const auto& [id, enabled] : checks) {
        Button_SetCheck(app->controls[id], enabled ? BST_CHECKED : BST_UNCHECKED);
    }
    select_key_combo(app->controls[AssistActivationKey], settings.activation_key);
    select_key_combo(app->controls[AssistPauseKey], settings.pause_key);
    LRESULT color_index = 5;
    for (std::size_t index = 0; index < kAssistColorValues.size(); ++index) {
        if (settings.crosshair_color == kAssistColorValues[index]) color_index = static_cast<LRESULT>(index);
    }
    SendMessageW(app->controls[AssistCrosshairColor], CB_SETCURSEL, color_index, 0);
    update_assist_value_labels(app);
    app->runtime.update_settings(settings);
    if (app->overlay_window != nullptr) InvalidateRect(app->overlay_window, nullptr, FALSE);
}

void mark_assist_dirty(App* app) {
    app->assist_dirty = true;
    set_text(app->footer_status, L"Unsaved assist settings");
}

bool save_assist_settings(App* app) {
    read_assist_settings_from_controls(app);
    std::string error;
    if (!aimtrainer::save_detection_settings_atomic(app->assist_config_path, app->detection_settings, &error)) {
        show_error(app, error, L"Save assist settings");
        set_text(app->footer_status, L"Assist settings save failed");
        return false;
    }
    app->assist_dirty = false;
    app->runtime.update_settings(app->detection_settings);
    set_text(app->footer_status, L"Assist settings saved and applied");
    if (app->overlay_window != nullptr) InvalidateRect(app->overlay_window, nullptr, FALSE);
    return true;
}

std::string selected_assist_profile(App* app) {
    HWND list = app->controls[AssistProfileList];
    const LRESULT index = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (index == LB_ERR) return {};
    const LRESULT length = SendMessageW(list, LB_GETTEXTLEN, static_cast<WPARAM>(index), 0);
    if (length == LB_ERR || length > 128) return {};
    std::wstring buffer(static_cast<std::size_t>(length) + 1, L'\0');
    SendMessageW(list, LB_GETTEXT, static_cast<WPARAM>(index), reinterpret_cast<LPARAM>(buffer.data()));
    buffer.resize(static_cast<std::size_t>(length));
    return narrow_ascii(buffer);
}

std::string assist_profile_name_from_edit(App* app) {
    const int length = GetWindowTextLengthW(app->controls[AssistProfileName]);
    if (length <= 0 || length > 128) return {};
    std::wstring buffer(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(app->controls[AssistProfileName], buffer.data(), length + 1);
    buffer.resize(static_cast<std::size_t>(length));
    return narrow_ascii(buffer);
}

void refresh_assist_profiles(App* app) {
    HWND list = app->controls[AssistProfileList];
    if (list == nullptr) return;
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (const auto& name : aimtrainer::list_detection_profiles(app->assist_profile_directory)) {
        const auto wide = widen(name);
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wide.c_str()));
    }
}

void handle_assist_profile_action(App* app, int id) {
    read_assist_settings_from_controls(app);
    std::string error;
    if (id == AssistProfileSave) {
        const auto name = assist_profile_name_from_edit(app);
        if (!aimtrainer::save_detection_profile(app->assist_profile_directory, name, app->detection_settings, &error)) {
            show_error(app, error, L"Save assist profile");
            return;
        }
        refresh_assist_profiles(app);
        set_text(app->footer_status, L"Assist profile saved");
    } else if (id == AssistProfileLoad) {
        if (app->assist_dirty && MessageBoxW(app->window, L"Discard unsaved assist settings and load this profile?",
                                             L"Unsaved changes", MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2) != IDYES) return;
        const auto loaded = aimtrainer::load_detection_profile(
            app->assist_profile_directory, selected_assist_profile(app), &error);
        if (!loaded) {
            show_error(app, error, L"Load assist profile");
            return;
        }
        app->detection_settings = *loaded;
        app->assist_dirty = false;
        write_assist_settings_to_controls(app);
        app->runtime.update_settings(app->detection_settings);
        set_text(app->footer_status, L"Assist profile loaded");
    } else if (id == AssistProfileRename) {
        if (!aimtrainer::rename_detection_profile(app->assist_profile_directory,
                selected_assist_profile(app), assist_profile_name_from_edit(app), &error)) {
            show_error(app, error, L"Rename assist profile");
            return;
        }
        refresh_assist_profiles(app);
        set_text(app->footer_status, L"Assist profile renamed");
    } else if (id == AssistProfileDelete) {
        const auto name = selected_assist_profile(app);
        if (name.empty()) return;
        const auto question = L"Delete assist profile '" + widen(name) + L"'?";
        if (MessageBoxW(app->window, question.c_str(), L"Delete profile",
                        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
        if (!aimtrainer::delete_detection_profile(app->assist_profile_directory, name, &error)) {
            show_error(app, error, L"Delete assist profile");
            return;
        }
        refresh_assist_profiles(app);
        set_text(app->footer_status, L"Assist profile deleted");
    }
}

void mark_dirty(App* app) {
    app->dirty = true;
    set_text(app->footer_status, L"Unsaved settings");
}

void save_settings(App* app) {
    read_settings_from_controls(app);
    std::string error;
    if (!aimtrainer::save_settings_atomic(app->config_path, app->settings, &error)) {
        MessageBoxW(app->window, widen(error).c_str(), L"Could not save settings", MB_ICONERROR | MB_OK);
        set_text(app->footer_status, L"Save failed");
        return;
    }
    app->dirty = false;
    set_text(app->footer_status, L"Settings saved");
    const UINT interval = app->settings.fps_cap == 0 ? 1U : std::max(4U, 1000U / static_cast<UINT>(app->settings.fps_cap));
    SetTimer(app->window, kTimerId, interval, nullptr);
    InvalidateRect(app->canvas, nullptr, FALSE);
}

std::string selected_profile(App* app) {
    HWND list = app->controls[ProfileList];
    const LRESULT index = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (index == LB_ERR) return {};
    const LRESULT length = SendMessageW(list, LB_GETTEXTLEN, static_cast<WPARAM>(index), 0);
    if (length == LB_ERR || length > 128) return {};
    std::wstring buffer(static_cast<std::size_t>(length) + 1, L'\0');
    SendMessageW(list, LB_GETTEXT, static_cast<WPARAM>(index), reinterpret_cast<LPARAM>(buffer.data()));
    buffer.resize(static_cast<std::size_t>(length));
    return narrow_ascii(buffer);
}

std::string profile_name_from_edit(App* app) {
    const int length = GetWindowTextLengthW(app->controls[ProfileName]);
    if (length < 0 || length > 128) return {};
    std::wstring buffer(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(app->controls[ProfileName], buffer.data(), length + 1);
    buffer.resize(static_cast<std::size_t>(length));
    return narrow_ascii(buffer);
}

void refresh_profiles(App* app) {
    HWND list = app->controls[ProfileList];
    if (list == nullptr) return;
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (const auto& name : aimtrainer::list_profiles(app->profile_directory)) {
        const auto wide = widen(name);
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wide.c_str()));
    }
}

bool confirm_discard(App* app) {
    if (!app->dirty) return true;
    return MessageBoxW(app->window, L"Discard unsaved settings and load this profile?",
                       L"Unsaved changes", MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2) == IDYES;
}

void show_error(App* app, const std::string& message, const wchar_t* title) {
    MessageBoxW(app->window, widen(message).c_str(), title, MB_ICONERROR | MB_OK);
}

void run_session(App* app) {
    read_settings_from_controls(app);
    const UINT interval = app->settings.fps_cap == 0 ? 1U : std::max(4U, 1000U / static_cast<UINT>(app->settings.fps_cap));
    SetTimer(app->window, kTimerId, interval, nullptr);
    RECT rect{};
    GetClientRect(app->canvas, &rect);
    const int width = std::max(1L, rect.right - rect.left);
    const int height = std::max(1L, rect.bottom - rect.top);
    app->cursor = {width / 2.0, height / 2.0};
    app->session.start(static_cast<double>(width), static_cast<double>(height));
    app->last_tick = Clock::now();
    set_text(app->practice_status, L"Session running — click targets with the normal mouse.");
    set_page(app, Page::Practice);
    InvalidateRect(app->canvas, nullptr, FALSE);
    update_stats(app);
}

void stop_session(App* app) {
    app->session.stop();
    set_text(app->practice_status, L"Practice stopped.");
    update_stats(app);
    if (app->canvas != nullptr) InvalidateRect(app->canvas, nullptr, FALSE);
}

void update_stats(App* app) {
    const auto& stats = app->session.stats();
    if (app->dashboard_hits != nullptr) {
        set_text(app->dashboard_hits, L"HITS\n" + format_number(stats.hits));
        set_text(app->dashboard_accuracy, L"ACCURACY\n" + format_accuracy(stats.accuracy_percent()));
        set_text(app->dashboard_streak, L"BEST STREAK\n" + format_number(stats.best_streak));
        set_text(app->dashboard_status, stats.active ? L"Practice session in progress." : L"Ready when you are.");
    }
    if (app->practice_stats != nullptr) {
        const auto text = L"Hits " + format_number(stats.hits) + L"    Misses " + format_number(stats.misses) +
            L"    Accuracy " + format_accuracy(stats.accuracy_percent()) +
            L"    Best streak " + format_number(stats.best_streak);
        set_text(app->practice_stats, text);
        if (stats.active) {
            const int remaining = std::max(0, app->settings.duration_seconds - static_cast<int>(stats.elapsed_seconds));
            set_text(app->practice_status, L"Session running  ·  " + format_number(remaining) + L" sec left");
        } else if (stats.shots() > 0) {
            set_text(app->practice_status, L"Session complete. Start again when you're ready.");
        }
    }
}

void layout(App* app, int width, int height) {
    constexpr int content_x = kSidebarWidth + 22;
    constexpr int content_y = 106;
    const int content_width = std::max(260, width - content_x - 26);
    const int content_height = std::max(240, height - content_y - 42);
    const auto move = [](HWND control, int x, int y, int w, int h) {
        if (control != nullptr) MoveWindow(control, x, y, std::max(1, w), std::max(1, h), TRUE);
    };

    for (auto page : app->pages) {
        if (page != nullptr) move(page, content_x, content_y, content_width, content_height);
    }
    for (int index = 0; index < kPageCount; ++index) {
        move(app->nav_buttons[static_cast<std::size_t>(index)], 18, 112 + index * 43, kSidebarWidth - 36, 36);
    }

    RECT page_rect{};
    for (int index = 0; index < kPageCount; ++index) {
        const HWND page = app->pages[static_cast<std::size_t>(index)];
        if (page == nullptr) continue;
        GetClientRect(page, &page_rect);
        const int page_width = page_rect.right;
        const int page_height = page_rect.bottom;
        if (index == static_cast<int>(Page::Assist)) {
            move(app->assist_heading, 18, 22, page_width - 36, 34);
            move(app->assist_subtitle, 18, 62, page_width - 36, 30);
            move(app->assist_status_label, 18, 132, page_width - 36, 38);
            move(app->assist_model_label, 18, 190, page_width - 36, 28);
            move(app->assist_metrics_label, 18, 230, page_width - 36, 28);
            move(app->assist_reason_label, 18, 282, page_width - 36, 54);
            move(app->controls[AssistStart], 18, 362, 190, 44);
            move(app->controls[AssistStop], 222, 362, 110, 44);
            move(app->controls[AssistPause], 346, 362, 130, 44);
            move(app->assist_footer_label, 18, 440, page_width - 36, 48);
        } else if (index == static_cast<int>(Page::AssistSettings)) {
            HWND title = GetWindow(page, GW_CHILD);
            move(title, 18, 14, page_width - 36, 28);
            const int column_width = std::max(300, (page_width - 48) / 2);
            const int column_x[] = {18, 30 + column_width};
            const int slider_ids[] = {AssistRegionWidth, AssistRegionHeight, AssistOffsetX, AssistOffsetY,
                AssistConfidence, AssistAimRadius, AssistCaptureFps, AssistRenderFps, AssistSensitivity,
                AssistSmoothing, AssistPrediction, AssistBodyOffset, AssistCrosshairSize,
                AssistCrosshairWidth, AssistCrosshairPeriod};
            for (int row = 0; row < 8; ++row) {
                for (int column = 0; column < 2; ++column) {
                    const int item = row * 2 + column;
                    if (item >= static_cast<int>(std::size(slider_ids))) continue;
                    const int id = slider_ids[item];
                    const int x = column_x[column];
                    const int y = 50 + row * 35;
                    move(app->controls[id + 500], x, y + 5, 166, 24);
                    move(app->controls[id + 600], x + 168, y + 5, 66, 24);
                    move(app->controls[id], x + 236, y, column_width - 246, 32);
                }
            }
            move(app->controls[1701], 18, 333, 88, 26);
            move(app->controls[AssistActivationKey], 106, 331, 126, 30);
            move(app->controls[1702], 242, 333, 66, 26);
            move(app->controls[AssistPauseKey], 308, 331, 120, 30);
            move(app->controls[1703], 438, 333, 90, 26);
            move(app->controls[AssistCrosshairColor], 528, 331, 120, 30);
            move(app->controls[AssistChooseColor], 654, 331, 116, 30);
            const int check_ids[] = {AssistShowOverlay, AssistShowBorder, AssistShowBoxes, AssistShowLabels,
                AssistShowConfidence, AssistShowTargetLine, AssistShowPredictionLine, AssistShowAimRadius,
                AssistShowCrosshair, AssistLockTarget, AssistTrainingTargets, AssistPreferHead};
            for (int row = 0; row < 6; ++row) {
                for (int column = 0; column < 2; ++column) {
                    const int item = row * 2 + column;
                    move(app->controls[check_ids[item]], 18 + column * (page_width / 2), 374 + row * 26,
                         page_width / 2 - 32, 25);
                }
            }
            move(app->controls[AssistSettingsSave], 18, 540, 170, 42);
            move(app->controls[AssistSettingsDefaults], 202, 540, 190, 42);
        } else if (index == static_cast<int>(Page::AssistProfiles)) {
            HWND title = GetWindow(page, GW_CHILD);
            HWND intro = title != nullptr ? GetWindow(title, GW_HWNDNEXT) : nullptr;
            move(title, 18, 18, page_width - 36, 30);
            move(intro, 18, 54, page_width - 36, 44);
            const int list_width = std::min(390, page_width - 36);
            const int action_x = list_width + 44;
            move(app->controls[AssistProfileList], 18, 116, list_width, std::max(180, page_height - 138));
            move(app->controls[AssistProfileName], action_x, 116, std::max(150, page_width - action_x - 18), 30);
            move(app->controls[AssistProfileSave], action_x, 164, 150, 38);
            move(app->controls[AssistProfileLoad], action_x, 212, 150, 38);
            move(app->controls[AssistProfileRename], action_x, 260, 150, 38);
            move(app->controls[AssistProfileDelete], action_x, 308, 150, 38);
        } else if (index == static_cast<int>(Page::Dashboard)) {
            move(app->dashboard_heading, 18, 24, page_width - 36, 32);
            move(app->dashboard_subtitle, 18, 62, page_width - 36, 28);
            const int card_width = std::max(140, (page_width - 72) / 3);
            move(app->dashboard_hits, 18, 132, card_width, 86);
            move(app->dashboard_accuracy, 30 + card_width, 132, card_width, 86);
            move(app->dashboard_streak, 42 + card_width * 2, 132, card_width, 86);
            move(app->dashboard_status, 18, 250, page_width - 36, 28);
            move(app->controls[DashboardStart], 18, 298, 250, 46);
            move(app->dashboard_footer, 18, 366, page_width - 36, 48);
        } else if (index == static_cast<int>(Page::Practice)) {
            move(app->practice_status, 18, 10, page_width - 40, 26);
            move(app->practice_stats, 18, 40, page_width - 40, 26);
            move(app->controls[PracticeStart], 18, 72, 160, 38);
            move(app->controls[PracticeStop], 190, 72, 110, 38);
            move(app->canvas, 18, 122, page_width - 36, std::max(180, page_height - 140));
        } else if (index == static_cast<int>(Page::Settings)) {
            const int slider_ids[] = {SettingTargetSize, SettingTargetSpeed, SettingTargetCount,
                SettingDuration, SettingAimRadius, SettingFpsCap, SettingCrosshairSize,
                SettingCrosshairWidth, SettingCrosshairSpeed};
            for (int row = 0; row < 9; ++row) {
                const int id = slider_ids[row];
                const int y = 18 + row * 46;
                move(app->controls[id + 300], 18, y + 7, 218, 24);
                move(app->controls[id + 400], 238, y + 7, 78, 24);
                move(app->controls[id], 318, y, std::max(160, page_width - 350), 34);
            }
            move(app->controls[1700], 18, 438, 218, 28);
            move(app->controls[SettingColor], 318, 438, 160, 28);
            move(app->controls[SettingColorPicker], 490, 438, 150, 28);
            move(app->controls[SettingShowCrosshair], 18, 474, 280, 28);
            move(app->controls[SettingShowRadius], 318, 474, 330, 28);
            move(app->controls[SettingShowLabels], 18, 508, 280, 28);
            move(app->controls[SettingShowTrails], 318, 508, 330, 28);
            move(app->controls[SettingsSave], 18, 552, 150, 40);
            move(app->controls[SettingsDefaults], 180, 552, 160, 40);
        } else if (index == static_cast<int>(Page::Profiles)) {
            HWND title = GetWindow(page, GW_CHILD);
            HWND intro = title != nullptr ? GetWindow(title, GW_HWNDNEXT) : nullptr;
            move(title, 18, 18, page_width - 36, 32);
            move(intro, 18, 54, page_width - 36, 44);
            const int list_width = std::min(400, page_width - 36);
            const int action_x = list_width + 40;
            move(app->controls[ProfileList], 18, 116, list_width, std::max(180, page_height - 138));
            move(app->controls[ProfileName], action_x, 116, std::max(140, page_width - action_x - 18), 30);
            move(app->controls[ProfileSave], action_x, 164, 150, 38);
            move(app->controls[ProfileLoad], action_x, 212, 150, 38);
            move(app->controls[ProfileRename], action_x, 260, 150, 38);
            move(app->controls[ProfileDelete], action_x, 308, 150, 38);
            move(app->controls[ProfileDuplicate], action_x, 356, 170, 38);
        } else if (index == static_cast<int>(Page::Diagnostics)) {
            HWND intro = GetWindow(page, GW_CHILD);
            move(intro, 18, 18, page_width - 36, 30);
            move(app->controls[DiagnosticsRun], 18, 58, 170, 38);
            move(app->controls[DiagnosticsCopy], 198, 58, 140, 38);
            move(app->controls[DiagnosticsText], 18, 112, page_width - 36, std::max(220, page_height - 130));
        }
    }
    move(app->footer_status, kSidebarWidth + 24, height - 30, width - kSidebarWidth - 48, 22);
    move(app->startup_splash, 0, 0, width, height);
}

COLORREF parse_color(const std::string& hex) {
    if (!aimtrainer::valid_hex_color(hex)) return kAccent;
    const auto value = static_cast<unsigned long>(std::stoul(hex.substr(1), nullptr, 16));
    return RGB((value >> 16) & 0xff, (value >> 8) & 0xff, value & 0xff);
}

void draw_canvas(App* app, HDC dc, const RECT& rect) {
    HBRUSH bg = CreateSolidBrush(RGB(8, 13, 22));
    FillRect(dc, &rect, bg);
    DeleteObject(bg);
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    HPEN grid_pen = CreatePen(PS_SOLID, 1, RGB(17, 27, 42));
    HGDIOBJ old_pen = SelectObject(dc, grid_pen);
    for (int x = 30; x < width; x += 40) {
        MoveToEx(dc, x, 0, nullptr);
        LineTo(dc, x, height);
    }
    for (int y = 30; y < height; y += 40) {
        MoveToEx(dc, 0, y, nullptr);
        LineTo(dc, width, y);
    }
    SelectObject(dc, old_pen);
    DeleteObject(grid_pen);

    const auto candidate = app->session.nearest_target(app->cursor);
    const auto& targets = app->session.targets();
    SetBkMode(dc, TRANSPARENT);
    for (std::size_t index = 0; index < targets.size(); ++index) {
        const auto& target = targets[index];
        const int x = static_cast<int>(std::lround(target.position.x));
        const int y = static_cast<int>(std::lround(target.position.y));
        const int radius = static_cast<int>(std::lround(target.radius));
        if (app->settings.show_trails) {
            HPEN trail_pen = CreatePen(PS_SOLID, 2, RGB(44, 92, 126));
            HGDIOBJ previous = SelectObject(dc, trail_pen);
            MoveToEx(dc, x, y, nullptr);
            LineTo(dc, x - static_cast<int>(target.velocity.x * 0.12),
                   y - static_cast<int>(target.velocity.y * 0.12));
            SelectObject(dc, previous);
            DeleteObject(trail_pen);
        }
        const bool highlighted = candidate.has_value() && *candidate == index;
        HBRUSH target_brush = CreateSolidBrush(highlighted ? RGB(38, 103, 151) : RGB(29, 57, 83));
        HPEN target_pen = CreatePen(PS_SOLID, highlighted ? 3 : 2,
                                    highlighted ? kAccent : RGB(76, 157, 214));
        HGDIOBJ old_brush = SelectObject(dc, target_brush);
        HGDIOBJ old_target_pen = SelectObject(dc, target_pen);
        Ellipse(dc, x - radius, y - radius, x + radius, y + radius);
        SelectObject(dc, old_brush);
        SelectObject(dc, old_target_pen);
        DeleteObject(target_brush);
        DeleteObject(target_pen);
        HBRUSH center_brush = CreateSolidBrush(kText);
        HGDIOBJ old_center = SelectObject(dc, center_brush);
        Ellipse(dc, x - 3, y - 3, x + 3, y + 3);
        SelectObject(dc, old_center);
        DeleteObject(center_brush);
        if (app->settings.show_labels) {
            wchar_t label[32]{};
            swprintf_s(label, std::size(label), L"TARGET %llu", static_cast<unsigned long long>(target.id));
            RECT label_rect{x - 54, y + radius + 5, x + 54, y + radius + 24};
            SetTextColor(dc, kMuted);
            DrawTextW(dc, label, -1, &label_rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }

    if (!app->cursor_inside && !app->session.stats().active) {
        app->cursor = {width / 2.0, height / 2.0};
    }
    const int cx = static_cast<int>(std::lround(app->cursor.x));
    const int cy = static_cast<int>(std::lround(app->cursor.y));
    if (app->settings.show_aim_radius && app->settings.aim_radius > 0) {
        const int radius = app->settings.aim_radius;
        HPEN ring_pen = CreatePen(PS_DOT, 1, RGB(48, 89, 122));
        HGDIOBJ old_ring_pen = SelectObject(dc, ring_pen);
        HGDIOBJ old_ring_brush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
        Ellipse(dc, cx - radius, cy - radius, cx + radius, cy + radius);
        SelectObject(dc, old_ring_brush);
        SelectObject(dc, old_ring_pen);
        DeleteObject(ring_pen);
    }
    if (app->settings.show_crosshair) {
        const double seconds = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
        const auto triangles = aimtrainer::star_geometry(app->cursor, seconds, app->settings);
        const COLORREF color = parse_color(app->settings.crosshair_color);
        HPEN star_pen = CreatePen(PS_SOLID, app->settings.crosshair_width, color);
        HGDIOBJ old_star_pen = SelectObject(dc, star_pen);
        HGDIOBJ old_star_brush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
        for (const auto& triangle : triangles) {
            POINT points[3]{};
            for (int index = 0; index < 3; ++index) {
                points[index].x = static_cast<LONG>(std::lround(triangle[static_cast<std::size_t>(index)].x));
                points[index].y = static_cast<LONG>(std::lround(triangle[static_cast<std::size_t>(index)].y));
            }
            Polygon(dc, points, 3);
        }
        SelectObject(dc, old_star_brush);
        SelectObject(dc, old_star_pen);
        DeleteObject(star_pen);
    }
}

LRESULT CALLBACK PageProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        app = static_cast<App*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rect{};
        GetClientRect(hwnd, &rect);
        if (app != nullptr && app->background_brush != nullptr) FillRect(dc, &rect, app->background_brush);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_COMMAND:
    case WM_HSCROLL:
    case WM_DRAWITEM:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN:
        return SendMessageW(GetParent(hwnd), message, wparam, lparam);
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT CALLBACK CanvasProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        app = static_cast<App*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rect{};
        GetClientRect(hwnd, &rect);
        if (app != nullptr) draw_canvas(app, dc, rect);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (app != nullptr) {
            app->cursor_inside = true;
            app->cursor = {static_cast<double>(GET_X_LPARAM(lparam)), static_cast<double>(GET_Y_LPARAM(lparam))};
            TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tracking);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSELEAVE:
        if (app != nullptr) {
            app->cursor_inside = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (app != nullptr && app->session.stats().active) {
            const auto result = app->session.click({static_cast<double>(GET_X_LPARAM(lparam)),
                                                    static_cast<double>(GET_Y_LPARAM(lparam))});
            set_text(app->practice_status, result == aimtrainer::ClickResult::Hit ? L"Hit — nice shot." : L"Miss — keep going.");
            update_stats(app);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, IDC_CROSS));
            return TRUE;
        }
        break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

void draw_owner_button(const DRAWITEMSTRUCT* item, App* app) {
    const int id = static_cast<int>(item->CtlID);
    const bool navigation = id >= NavAssist && id <= NavDiagnostics;
    const bool selected = navigation && static_cast<int>(app->page) == (id - NavAssist);
    const bool primary = id == AssistStart || id == AssistSettingsSave || id == DashboardStart ||
                         id == PracticeStart || id == SettingsSave || id == DiagnosticsRun;
    const COLORREF fill = selected ? kAccentDim : primary ? RGB(24, 104, 153) : kCard;
    HBRUSH brush = CreateSolidBrush(fill);
    FillRect(item->hDC, &item->rcItem, brush);
    DeleteObject(brush);
    if (selected) {
        HBRUSH mark = CreateSolidBrush(kAccent);
        RECT marker{item->rcItem.left, item->rcItem.top + 7, item->rcItem.left + 3, item->rcItem.bottom - 7};
        FillRect(item->hDC, &marker, mark);
        DeleteObject(mark);
    }
    SetBkMode(item->hDC, TRANSPARENT);
    SetTextColor(item->hDC, primary || selected ? kText : kMuted);
    wchar_t text[128]{};
    GetWindowTextW(item->hwndItem, text, static_cast<int>(std::size(text)));
    RECT rect = item->rcItem;
    if (navigation) rect.left += 16;
    DrawTextW(item->hDC, text, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

bool load_splash_portrait(App* app) {
    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
    HRESULT result = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(factory.GetAddressOf()));
    if (FAILED(result)) return false;

    Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
    const auto path = app->base_directory / L"assets" / L"netanyahu.jpg";
    result = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                WICDecodeMetadataCacheOnLoad, decoder.GetAddressOf());
    if (FAILED(result)) return false;

    Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
    result = decoder->GetFrame(0, frame.GetAddressOf());
    if (FAILED(result)) return false;
    UINT width = 0;
    UINT height = 0;
    result = frame->GetSize(&width, &height);
    if (FAILED(result) || width == 0 || height == 0 || width > std::numeric_limits<UINT>::max() / 4U) return false;

    const auto pixels = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (pixels > std::numeric_limits<UINT>::max() / 4U) return false;
    Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
    result = factory->CreateFormatConverter(converter.GetAddressOf());
    if (FAILED(result)) return false;
    result = converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA,
                                   WICBitmapDitherTypeNone, nullptr, 0.0,
                                   WICBitmapPaletteTypeCustom);
    if (FAILED(result)) return false;

    app->splash_pixels.resize(pixels * 4U);
    result = converter->CopyPixels(nullptr, width * 4U, static_cast<UINT>(pixels * 4U),
                                   app->splash_pixels.data());
    if (FAILED(result)) {
        app->splash_pixels.clear();
        return false;
    }
    app->splash_image_width = width;
    app->splash_image_height = height;
    return true;
}

void append_u16(std::vector<std::uint8_t>& destination, std::uint16_t value) {
    destination.push_back(static_cast<std::uint8_t>(value & 0xffU));
    destination.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xffU));
}

void append_u32(std::vector<std::uint8_t>& destination, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        destination.push_back(static_cast<std::uint8_t>((value >> shift) & 0xffU));
    }
}

std::vector<std::uint8_t> make_hava_nagila_wave() {
    constexpr std::uint32_t sample_rate = 22050;
    constexpr double pi = 3.14159265358979323846;
    constexpr std::array<int, 34> melody{
        64, 64, 64, 69, 69, 69, 71, 71, 71, 72, 71, 69,
        64, 64, 64, 69, 71, 72, 71, 69, 68, 69,
        69, 69, 69, 74, 74, 74, 76, 76, 76, 77, 76, 74
    };
    constexpr int repetitions = 2;
    constexpr std::size_t note_samples = sample_rate * 150U / 1000U;
    constexpr std::size_t gap_samples = sample_rate * 22U / 1000U;
    const std::size_t sample_count = melody.size() * static_cast<std::size_t>(repetitions) *
                                     (note_samples + gap_samples);
    const std::size_t byte_count = sample_count * sizeof(std::int16_t);
    if (byte_count > std::numeric_limits<std::uint32_t>::max() - 36U) return {};

    std::vector<std::uint8_t> wave;
    wave.reserve(44U + byte_count);
    wave.insert(wave.end(), {'R', 'I', 'F', 'F'});
    append_u32(wave, static_cast<std::uint32_t>(36U + byte_count));
    wave.insert(wave.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
    append_u32(wave, 16U);
    append_u16(wave, 1U);
    append_u16(wave, 1U);
    append_u32(wave, sample_rate);
    append_u32(wave, sample_rate * 2U);
    append_u16(wave, 2U);
    append_u16(wave, 16U);
    wave.insert(wave.end(), {'d', 'a', 't', 'a'});
    append_u32(wave, static_cast<std::uint32_t>(byte_count));

    for (int repetition = 0; repetition < repetitions; ++repetition) {
        for (const int midi_note : melody) {
            const double frequency = 440.0 * std::pow(2.0, static_cast<double>(midi_note - 69) / 12.0);
            for (std::size_t sample = 0; sample < note_samples; ++sample) {
                const double time = static_cast<double>(sample) / sample_rate;
                const double edge = std::min(1.0, std::min(static_cast<double>(sample) / 220.0,
                    static_cast<double>(note_samples - sample) / 440.0));
                const double fundamental = std::sin(2.0 * pi * frequency * time);
                const double overtone = std::sin(4.0 * pi * frequency * time);
                const double bass = std::sin(pi * frequency * time);
                const double sound = std::clamp((fundamental * 0.58 + overtone * 0.14 + bass * 0.12) * edge,
                                                -0.90, 0.90);
                const auto pcm = static_cast<std::int16_t>(std::lround(sound * 32767.0));
                append_u16(wave, static_cast<std::uint16_t>(pcm));
            }
            for (std::size_t sample = 0; sample < gap_samples; ++sample) append_u16(wave, 0U);
        }
    }
    return wave;
}

void play_intro_music(App* app) {
    if (app->intro_muted || app->intro_wave.empty()) return;
    PlaySoundW(reinterpret_cast<LPCWSTR>(app->intro_wave.data()), nullptr,
               SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}

void dismiss_splash(App* app) {
    if (app == nullptr || app->startup_splash == nullptr) return;
    KillTimer(app->window, kSplashTimerId);
    PlaySoundW(nullptr, nullptr, 0);
    DestroyWindow(app->startup_splash);
    app->startup_splash = nullptr;
    app->splash_mute = nullptr;
    app->intro_wave.clear();
    SetFocus(app->window);
}

void layout_splash_controls(App* app) {
    if (app->startup_splash == nullptr) return;
    RECT rect{};
    GetClientRect(app->startup_splash, &rect);
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    const int panel_x = std::min(410, std::max(300, width * 38 / 100));
    if (app->splash_mute != nullptr) {
        MoveWindow(app->splash_mute, panel_x + 42, height - 104, 190, 30, TRUE);
    }
    if (const HWND enter = GetDlgItem(app->startup_splash, SplashContinue); enter != nullptr) {
        MoveWindow(enter, std::max(panel_x + 42, width - 270), height - 112, 226, 44, TRUE);
    }
}

void draw_splash(HWND hwnd, App* app) {
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(hwnd, &paint);
    RECT rect{};
    GetClientRect(hwnd, &rect);
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    HBRUSH background = CreateSolidBrush(RGB(9, 14, 23));
    FillRect(dc, &rect, background);
    DeleteObject(background);

    const int panel_width = std::min(410, std::max(300, width * 38 / 100));
    RECT portrait_panel{0, 0, panel_width, height};
    HBRUSH photo_background = CreateSolidBrush(RGB(18, 28, 42));
    FillRect(dc, &portrait_panel, photo_background);
    DeleteObject(photo_background);
    if (!app->splash_pixels.empty() && app->splash_image_width > 0 && app->splash_image_height > 0) {
        const double scale = std::min(static_cast<double>(panel_width) / app->splash_image_width,
                                      static_cast<double>(height) / app->splash_image_height);
        const int image_width = static_cast<int>(std::lround(app->splash_image_width * scale));
        const int image_height = static_cast<int>(std::lround(app->splash_image_height * scale));
        const int image_x = (panel_width - image_width) / 2;
        const int image_y = (height - image_height) / 2;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = static_cast<LONG>(app->splash_image_width);
        info.bmiHeader.biHeight = -static_cast<LONG>(app->splash_image_height);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(dc, HALFTONE);
        StretchDIBits(dc, image_x, image_y, image_width, image_height, 0, 0,
                      static_cast<int>(app->splash_image_width), static_cast<int>(app->splash_image_height),
                      app->splash_pixels.data(), &info, DIB_RGB_COLORS, SRCCOPY);
    }

    RECT content{panel_width + 42, 56, width - 40, height - 138};
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, kAccent);
    HFONT heading = CreateFontW(-36, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HGDIOBJ old_font = SelectObject(dc, heading);
    RECT title{content.left, content.top, content.right, content.top + 62};
    DrawTextW(dc, L"HAVA NAGILA", -1, &title, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, app->font);
    SetTextColor(dc, kText);
    RECT subtitle{content.left, content.top + 74, content.right, content.top + 122};
    DrawTextW(dc, L"A lively traditional melody for the startup screen", -1, &subtitle,
              DT_LEFT | DT_VCENTER | DT_WORDBREAK);
    SetTextColor(dc, kMuted);
    RECT person{content.left, content.top + 160, content.right, content.top + 207};
    DrawTextW(dc, L"Benjamin Netanyahu", -1, &person, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    RECT description{content.left, content.top + 208, content.right, content.top + 260};
    DrawTextW(dc, L"The portrait is credited and licensed in the included asset notes.", -1,
              &description, DT_LEFT | DT_TOP | DT_WORDBREAK);
    RECT safety{content.left, content.top + 300, content.right, content.top + 372};
    DrawTextW(dc, L"Screen detection and cursor assistance stay off until you start them.\n"
                    L"Cursor movement requires your held activation key and can be stopped at any time.",
              -1, &safety, DT_LEFT | DT_TOP | DT_WORDBREAK);
    RECT instruction{content.left, height - 154, content.right, height - 122};
    SetTextColor(dc, RGB(138, 164, 194));
    DrawTextW(dc, L"Mute the music or skip the intro whenever you like.", -1, &instruction,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, old_font);
    DeleteObject(heading);
    EndPaint(hwnd, &paint);
}

LRESULT CALLBACK SplashProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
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
        if (app != nullptr) draw_splash(hwnd, app);
        return 0;
    case WM_SIZE:
        if (app != nullptr) layout_splash_controls(app);
        return 0;
    case WM_KEYDOWN:
        if (wparam == VK_ESCAPE || wparam == VK_RETURN) {
            if (app != nullptr) dismiss_splash(app);
            return 0;
        }
        break;
    case WM_COMMAND:
        return SendMessageW(GetParent(hwnd), message, wparam, lparam);
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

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
        HPEN border_pen = CreatePen(PS_DOT, 1, RGB(80, 170, 220));
        HGDIOBJ old_pen = SelectObject(dc, border_pen);
        HGDIOBJ old_brush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
        Rectangle(dc, status.overlay_x, status.overlay_y,
                  status.overlay_x + settings.region_width, status.overlay_y + settings.region_height);
        SelectObject(dc, old_brush);
        SelectObject(dc, old_pen);
        DeleteObject(border_pen);
    }
    if (settings.show_aim_radius && settings.aim_radius > 0) {
        HPEN ring_pen = CreatePen(PS_DOT, 1, RGB(63, 134, 177));
        HGDIOBJ old_pen = SelectObject(dc, ring_pen);
        HGDIOBJ old_brush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
        Ellipse(dc, center_x - settings.aim_radius, center_y - settings.aim_radius,
                center_x + settings.aim_radius, center_y + settings.aim_radius);
        SelectObject(dc, old_brush);
        SelectObject(dc, old_pen);
        DeleteObject(ring_pen);
    }
    if (settings.show_crosshair) {
        const COLORREF color = parse_color(settings.crosshair_color);
        draw_overlay_line(dc, color, settings.crosshair_width,
                          center_x - settings.crosshair_size, center_y,
                          center_x + settings.crosshair_size, center_y);
        draw_overlay_line(dc, color, settings.crosshair_width,
                          center_x, center_y - settings.crosshair_size,
                          center_x, center_y + settings.crosshair_size);
        Ellipse(dc, center_x - 2, center_y - 2, center_x + 3, center_y + 3);
    }
    if (settings.show_boxes || settings.show_labels || settings.show_confidence) {
        const COLORREF box_color = parse_color(settings.crosshair_color);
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
                SetTextColor(dc, kText);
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

void update_overlay(App* app, const aimtrainer::RuntimeStatus& status) {
    if (app->overlay_window == nullptr) return;
    const bool visible = status.running && app->detection_settings.show_overlay;
    if (!visible) {
        ShowWindow(app->overlay_window, SW_HIDE);
        return;
    }
    const int width = std::max(1, GetSystemMetrics(SM_CXSCREEN));
    const int height = std::max(1, GetSystemMetrics(SM_CYSCREEN));
    SetWindowPos(app->overlay_window, HWND_TOPMOST, 0, 0, width, height,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(app->overlay_window, nullptr, FALSE);
}

void update_assist_ui(App* app) {
    const auto status = app->runtime.status();
    const auto now = Clock::now();
    if (now - app->last_assist_refresh >= std::chrono::milliseconds(150)) {
        app->last_assist_refresh = now;
        const std::wstring state = status.error.empty()
            ? widen(status.running ? (status.model_ready ? "RUNNING" : "LOADING MODEL") : "STOPPED")
            : L"ERROR — detection stopped";
        set_text(app->assist_status_label, state);
        set_text(app->assist_model_label, L"Model: " + widen(status.model_name.empty()
            ? app->detection_settings.model_name : status.model_name));
        wchar_t metrics[160]{};
        swprintf_s(metrics, std::size(metrics), L"Capture %.0f FPS    Inference %.0f FPS    %.1f ms    Detections %d",
                   status.capture_fps, status.inference_fps, status.inference_ms, status.detection_count);
        set_text(app->assist_metrics_label, metrics);
        set_text(app->assist_reason_label, status.error.empty() ? widen(status.reason) : widen(status.error));
        if (app->page == Page::Assist || app->page == Page::AssistSettings ||
            app->page == Page::AssistProfiles || status.running || !status.error.empty()) {
            if (status.error.empty()) {
                set_text(app->footer_status, app->assist_dirty ? L"Unsaved assist settings" :
                    status.running ? (status.paused ? L"Detection paused" : L"Detection running") :
                    L"Model-backed detection is stopped");
            } else {
                set_text(app->footer_status, L"Detection error — see the Assist page");
            }
        }
        EnableWindow(app->controls[AssistStart], status.running ? FALSE : TRUE);
        EnableWindow(app->controls[AssistStop], status.running ? TRUE : FALSE);
        EnableWindow(app->controls[AssistPause], status.running ? TRUE : FALSE);
        set_text(app->controls[AssistPause], status.paused ? L"Resume" : L"Pause");
    }
    const double render_interval = 1.0 / static_cast<double>(app->detection_settings.render_fps);
    if (std::chrono::duration<double>(now - app->last_overlay_refresh).count() >= render_interval) {
        app->last_overlay_refresh = now;
        update_overlay(app, status);
    }
}

void build_ui(App* app) {
    app->font = CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    app->background_brush = CreateSolidBrush(kBackground);
    app->sidebar_brush = CreateSolidBrush(kSidebar);
    app->card_brush = CreateSolidBrush(kCard);

    const int ids[] = {NavAssist, NavAssistSettings, NavAssistProfiles, NavDashboard,
                       NavPractice, NavSettings, NavProfiles, NavDiagnostics};
    const wchar_t* labels[] = {L"Assist", L"Assist settings", L"Assist profiles", L"Dashboard",
                               L"Practice", L"Practice settings", L"Practice profiles", L"Diagnostics"};
    for (int index = 0; index < kPageCount; ++index) {
        app->nav_buttons[static_cast<std::size_t>(index)] = add_button(app->window, app, ids[index], labels[index]);
    }
    create_page_windows(app);
    app->footer_status = add_static(app->window, app,
        L"Model-backed screen detection · cursor movement is hold-gated and manually interruptible");
    if (!std::filesystem::exists(app->config_path)) {
        std::string ignored;
        aimtrainer::save_settings_atomic(app->config_path, app->settings, &ignored);
    }
    if (!std::filesystem::exists(app->assist_config_path)) {
        std::string ignored;
        aimtrainer::save_detection_settings_atomic(app->assist_config_path, app->detection_settings, &ignored);
    }
    const UINT interval = app->settings.fps_cap == 0 ? 1U : std::max(4U, 1000U / static_cast<UINT>(app->settings.fps_cap));
    SetTimer(app->window, kTimerId, interval, nullptr);
    RECT client{};
    GetClientRect(app->window, &client);
    layout(app, client.right, client.bottom);

    app->overlay_window = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
        L"AimTrainerOverlay", L"Aim Trainer detection overlay", WS_POPUP,
        0, 0, std::max(1, GetSystemMetrics(SM_CXSCREEN)),
        std::max(1, GetSystemMetrics(SM_CYSCREEN)), app->window, nullptr,
        GetModuleHandleW(nullptr), app);
    if (app->overlay_window != nullptr) {
        SetLayeredWindowAttributes(app->overlay_window, kTransparentKey, 255, LWA_COLORKEY);
    } else {
        set_text(app->footer_status, L"Visible overlay initialization failed; cursor assistance is unavailable");
    }

    if (!app->skip_intro) {
        static_cast<void>(load_splash_portrait(app));
        app->intro_wave = make_hava_nagila_wave();
        app->startup_splash = CreateWindowExW(WS_EX_CONTROLPARENT, L"AimTrainerSplash", L"Aim Trainer startup",
            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN,
            0, 0, client.right, client.bottom, app->window, nullptr, GetModuleHandleW(nullptr), app);
        if (app->startup_splash != nullptr) {
            app->splash_mute = CreateWindowExW(0, L"BUTTON", L"Mute Hava Nagila",
                WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP,
                0, 0, 10, 10, app->startup_splash,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(SplashMute)), GetModuleHandleW(nullptr), nullptr);
            HWND enter = CreateWindowExW(0, L"BUTTON", L"Skip intro · Enter Aim Trainer",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP,
                0, 0, 10, 10, app->startup_splash,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(SplashContinue)), GetModuleHandleW(nullptr), nullptr);
            apply_font(app->splash_mute, app);
            apply_font(enter, app);
            layout_splash_controls(app);
            SetTimer(app->window, kSplashTimerId, kSplashDurationMs, nullptr);
            play_intro_music(app);
            SetFocus(app->startup_splash);
        }
    }
}

void handle_profile_action(App* app, int id) {
    read_settings_from_controls(app);
    std::string error;
    if (id == ProfileSave) {
        const auto name = profile_name_from_edit(app);
        if (!aimtrainer::save_profile(app->profile_directory, name, app->settings, &error)) {
            show_error(app, error, L"Save profile");
            return;
        }
        refresh_profiles(app);
        set_text(app->footer_status, L"Profile saved");
    } else if (id == ProfileDuplicate) {
        const auto source = selected_profile(app);
        const auto destination = profile_name_from_edit(app);
        if (source.empty() || destination.empty() || source == destination) {
            show_error(app, "Select a profile and enter a different name for its copy.", L"Duplicate profile");
            return;
        }
        const auto source_settings = aimtrainer::load_profile(app->profile_directory, source, &error);
        if (!source_settings || !aimtrainer::save_profile(app->profile_directory, destination, *source_settings, &error)) {
            show_error(app, error, L"Duplicate profile");
            return;
        }
        refresh_profiles(app);
        set_text(app->footer_status, L"Profile duplicated");
    } else if (id == ProfileLoad) {
        if (!confirm_discard(app)) return;
        const auto name = selected_profile(app);
        const auto loaded = aimtrainer::load_profile(app->profile_directory, name, &error);
        if (!loaded) {
            show_error(app, error, L"Load profile");
            return;
        }
        app->settings = *loaded;
        app->dirty = false;
        write_settings_to_controls(app);
        set_text(app->footer_status, L"Profile loaded — save settings to apply as default");
        InvalidateRect(app->canvas, nullptr, FALSE);
    } else if (id == ProfileRename) {
        const auto old_name = selected_profile(app);
        const auto new_name = profile_name_from_edit(app);
        if (!aimtrainer::rename_profile(app->profile_directory, old_name, new_name, &error)) {
            show_error(app, error, L"Rename profile");
            return;
        }
        refresh_profiles(app);
        set_text(app->footer_status, L"Profile renamed");
    } else if (id == ProfileDelete) {
        const auto name = selected_profile(app);
        if (name.empty()) return;
        const auto question = L"Delete profile '" + widen(name) + L"'?";
        if (MessageBoxW(app->window, question.c_str(), L"Delete profile", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
        if (!aimtrainer::delete_profile(app->profile_directory, name, &error)) {
            show_error(app, error, L"Delete profile");
            return;
        }
        refresh_profiles(app);
        set_text(app->footer_status, L"Profile deleted");
    }
}

void copy_report(App* app) {
    HWND report = app->controls[DiagnosticsText];
    const int length = GetWindowTextLengthW(report);
    std::wstring text(static_cast<std::size_t>(std::max(0, length)) + 1, L'\0');
    GetWindowTextW(report, text.data(), length + 1);
    if (!OpenClipboard(app->window)) return;
    EmptyClipboard();
    const SIZE_T bytes = (text.size()) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (memory != nullptr) {
        auto* destination = static_cast<wchar_t*>(GlobalLock(memory));
        if (destination != nullptr) {
            std::copy(text.begin(), text.end(), destination);
            GlobalUnlock(memory);
            SetClipboardData(CF_UNICODETEXT, memory);
        } else {
            GlobalFree(memory);
        }
    }
    CloseClipboard();
}

void start_assist(App* app) {
    if (app->overlay_window == nullptr) {
        show_error(app, "The transparent visible overlay could not be created. Cursor assistance was not started.",
                   L"Start assistance");
        return;
    }
    read_assist_settings_from_controls(app);
    const auto model_path = app->base_directory / L"models" /
                            std::filesystem::path(app->detection_settings.model_name);
    std::error_code file_error;
    if (!std::filesystem::is_regular_file(model_path, file_error) || file_error) {
        show_error(app, "The ONNX model is missing beside the application: " + model_path.string(),
                   L"Model not found");
        return;
    }
    std::string error;
    if (!app->runtime.start(model_path, app->detection_settings, &error)) {
        show_error(app, error, L"Start assistance");
        return;
    }
    app->last_assist_refresh = Clock::now() - std::chrono::seconds(1);
    update_assist_ui(app);
}

void stop_assist(App* app) {
    app->runtime.stop();
    update_assist_ui(app);
}

void toggle_assist_pause(App* app) {
    const auto status = app->runtime.status();
    if (!status.running) return;
    app->runtime.set_paused(!status.paused);
    app->last_assist_refresh = Clock::now() - std::chrono::seconds(1);
    update_assist_ui(app);
}

void choose_assist_color(App* app) {
    read_assist_settings_from_controls(app);
    static COLORREF custom_colors[16]{};
    CHOOSECOLORW chooser{};
    chooser.lStructSize = sizeof(chooser);
    chooser.hwndOwner = app->window;
    chooser.rgbResult = parse_color(app->detection_settings.crosshair_color);
    chooser.lpCustColors = custom_colors;
    chooser.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (!ChooseColorW(&chooser)) return;

    char color[8]{};
    sprintf_s(color, sizeof(color), "#%02x%02x%02x",
              static_cast<unsigned>(GetRValue(chooser.rgbResult)),
              static_cast<unsigned>(GetGValue(chooser.rgbResult)),
              static_cast<unsigned>(GetBValue(chooser.rgbResult)));
    app->detection_settings.crosshair_color = color;
    SendMessageW(app->controls[AssistCrosshairColor], CB_SETCURSEL, 5, 0);
    write_assist_settings_to_controls(app);
    mark_assist_dirty(app);
    if (app->overlay_window != nullptr) InvalidateRect(app->overlay_window, nullptr, FALSE);
}

std::string run_app_diagnostics(App* app) {
    std::string report = aimtrainer::run_diagnostics(app->config_path, app->profile_directory);
    report += "\nModel-backed detection\n";
    const auto model_path = app->base_directory / L"models" /
                            std::filesystem::path(app->detection_settings.model_name);
    std::error_code file_error;
    if (!std::filesystem::is_regular_file(model_path, file_error) || file_error) {
        report += "FAIL  ONNX model is unavailable: " + model_path.string() + "\n";
        return report;
    }
    report += "PASS  ONNX model file found\n";
    std::string error;
    if (aimtrainer::run_model_inference_smoke_test(model_path, &error)) {
        report += "PASS  CPU ONNX inference completed\n";
    } else {
        report += "FAIL  CPU ONNX inference: " + error + "\n";
    }
    return report;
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
        build_ui(app);
        return 0;
    case WM_GETMINMAXINFO: {
        auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
        limits->ptMinTrackSize.x = 960;
        limits->ptMinTrackSize.y = 780;
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rect{};
        GetClientRect(hwnd, &rect);
        FillRect(dc, &rect, app->background_brush);
        RECT sidebar{0, 0, kSidebarWidth, rect.bottom};
        FillRect(dc, &sidebar, app->sidebar_brush);
        SetBkMode(dc, TRANSPARENT);
        SelectObject(dc, app->font);
        SetTextColor(dc, kAccent);
        RECT brand{22, 25, kSidebarWidth - 18, 54};
        DrawTextW(dc, L"AIM TRAINER", -1, &brand, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SetTextColor(dc, kMuted);
        RECT sub{22, 55, kSidebarWidth - 18, 78};
        DrawTextW(dc, L"C++20  ·  OFFLINE", -1, &sub, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        const wchar_t* page_titles[] = {L"Screen assistance", L"Assist settings", L"Assist profiles",
            L"Dashboard", L"Practice range", L"Practice settings", L"Practice profiles", L"Diagnostics"};
        const wchar_t* page_subtitles[] = {
            L"Visible model-backed detection · activation-key gated cursor response",
            L"Capture region, cursor response, overlay, and activation keys",
            L"Save and switch model-backed detection presets",
            L"Build consistency with focused local practice",
            L"Practice with moving targets and your normal mouse",
            L"Tune the local practice range and crosshair",
            L"Save and switch local practice presets",
            L"Check settings, model loading, and CPU inference"
        };
        SetTextColor(dc, kText);
        RECT title{kSidebarWidth + 22, 24, rect.right - 24, 58};
        DrawTextW(dc, page_titles[static_cast<int>(app->page)], -1, &title, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SetTextColor(dc, kMuted);
        RECT subtitle{kSidebarWidth + 22, 59, rect.right - 24, 82};
        DrawTextW(dc, page_subtitles[static_cast<int>(app->page)], -1,
                  &subtitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        if (app != nullptr) layout(app, LOWORD(lparam), HIWORD(lparam));
        return 0;
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wparam);
        SetTextColor(dc, kText);
        SetBkColor(dc, kBackground);
        return reinterpret_cast<LRESULT>(app->background_brush);
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC dc = reinterpret_cast<HDC>(wparam);
        SetTextColor(dc, kText);
        SetBkColor(dc, kCard);
        return reinterpret_cast<LRESULT>(app->card_brush);
    }
    case WM_CTLCOLORBTN: {
        HDC dc = reinterpret_cast<HDC>(wparam);
        SetTextColor(dc, kText);
        SetBkColor(dc, kBackground);
        return reinterpret_cast<LRESULT>(app->background_brush);
    }
    case WM_DRAWITEM:
        draw_owner_button(reinterpret_cast<const DRAWITEMSTRUCT*>(lparam), app);
        return TRUE;
    case WM_HSCROLL: {
        const int control_id = GetDlgCtrlID(reinterpret_cast<HWND>(lparam));
        if (control_id >= AssistRegionWidth && control_id <= AssistCrosshairPeriod) {
            read_assist_settings_from_controls(app);
            mark_assist_dirty(app);
            update_assist_ui(app);
        } else {
            read_settings_from_controls(app);
            mark_dirty(app);
            if (app->canvas != nullptr) InvalidateRect(app->canvas, nullptr, FALSE);
        }
        return 0;
    }
    case WM_COMMAND: {
        const int id = LOWORD(wparam);
        const int notification = HIWORD(wparam);
        if (id >= NavAssist && id <= NavDiagnostics) {
            set_page(app, static_cast<Page>(id - NavAssist));
        } else if (id == SplashContinue) {
            dismiss_splash(app);
        } else if (id == SplashMute && notification == BN_CLICKED) {
            app->intro_muted = Button_GetCheck(app->splash_mute) == BST_CHECKED;
            if (app->intro_muted) PlaySoundW(nullptr, nullptr, 0);
            else play_intro_music(app);
        } else if (id == AssistStart) {
            start_assist(app);
        } else if (id == AssistStop) {
            stop_assist(app);
        } else if (id == AssistPause) {
            toggle_assist_pause(app);
        } else if (id == AssistSettingsSave) {
            save_assist_settings(app);
        } else if (id == AssistSettingsDefaults) {
            if (app->assist_dirty && MessageBoxW(hwnd,
                    L"Discard current assist edits and restore the built-in defaults?",
                    L"Restore defaults", MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2) != IDYES) return 0;
            app->detection_settings = aimtrainer::DetectionSettings{};
            write_assist_settings_to_controls(app);
            mark_assist_dirty(app);
        } else if (id == AssistChooseColor) {
            choose_assist_color(app);
        } else if (id == AssistCrosshairColor && notification == CBN_SELCHANGE) {
            read_assist_settings_from_controls(app);
            mark_assist_dirty(app);
            update_assist_ui(app);
        } else if (id >= AssistShowOverlay && id <= AssistPreferHead && notification == BN_CLICKED) {
            read_assist_settings_from_controls(app);
            mark_assist_dirty(app);
            update_assist_ui(app);
        } else if (id >= AssistProfileSave && id <= AssistProfileDelete) {
            handle_assist_profile_action(app, id);
        } else if (id == AssistProfileList && notification == LBN_SELCHANGE) {
            const auto name = widen(selected_assist_profile(app));
            if (!name.empty()) SetWindowTextW(app->controls[AssistProfileName], name.c_str());
        } else if (id == DashboardStart || id == PracticeStart) {
            run_session(app);
        } else if (id == PracticeStop) {
            stop_session(app);
        } else if (id == SettingsSave) {
            save_settings(app);
        } else if (id == SettingsDefaults) {
            if (app->dirty && MessageBoxW(hwnd, L"Discard current edits and restore built-in defaults?",
                                         L"Restore defaults", MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2) != IDYES) return 0;
            app->settings = aimtrainer::Settings{};
            write_settings_to_controls(app);
            mark_dirty(app);
        } else if (id == SettingColorPicker) {
            read_settings_from_controls(app);
            static COLORREF custom_colors[16]{};
            CHOOSECOLORW chooser{};
            chooser.lStructSize = sizeof(chooser);
            chooser.hwndOwner = hwnd;
            chooser.rgbResult = parse_color(app->settings.crosshair_color);
            chooser.lpCustColors = custom_colors;
            chooser.Flags = CC_FULLOPEN | CC_RGBINIT;
            if (ChooseColorW(&chooser)) {
                char color[8]{};
                sprintf_s(color, sizeof(color), "#%02x%02x%02x",
                          static_cast<unsigned>(GetRValue(chooser.rgbResult)),
                          static_cast<unsigned>(GetGValue(chooser.rgbResult)),
                          static_cast<unsigned>(GetBValue(chooser.rgbResult)));
                app->settings.crosshair_color = color;
                write_settings_to_controls(app);
                mark_dirty(app);
                InvalidateRect(app->canvas, nullptr, FALSE);
            }
        } else if (id == SettingColor && notification == CBN_SELCHANGE) {
            read_settings_from_controls(app);
            mark_dirty(app);
            InvalidateRect(app->canvas, nullptr, FALSE);
        } else if (id == SettingShowCrosshair || id == SettingShowRadius ||
                   id == SettingShowLabels || id == SettingShowTrails) {
            read_settings_from_controls(app);
            mark_dirty(app);
            InvalidateRect(app->canvas, nullptr, FALSE);
        } else if (id >= ProfileSave && id <= ProfileDuplicate) {
            handle_profile_action(app, id);
        } else if (id == ProfileList && notification == LBN_SELCHANGE) {
            const auto name = widen(selected_profile(app));
            if (!name.empty()) SetWindowTextW(app->controls[ProfileName], name.c_str());
        } else if (id == DiagnosticsRun) {
            const auto report = run_app_diagnostics(app);
            const auto wide_report = widen(report);
            SetWindowTextW(app->controls[DiagnosticsText], wide_report.c_str());
            std::ofstream log(app->diagnostics_path, std::ios::trunc);
            if (log) log << report;
            set_text(app->footer_status, L"Diagnostics complete — report saved beside the app");
        } else if (id == DiagnosticsCopy) {
            copy_report(app);
            set_text(app->footer_status, L"Report copied");
        }
        return 0;
    }
    case WM_TIMER:
        if (wparam == kSplashTimerId) {
            dismiss_splash(app);
            return 0;
        }
        if (wparam == kTimerId) {
            const auto now = Clock::now();
            const double dt = std::chrono::duration<double>(now - app->last_tick).count();
            app->last_tick = now;
            if (app->session.stats().active) {
                RECT rect{};
                GetClientRect(app->canvas, &rect);
                app->session.advance(dt, rect.right - rect.left, rect.bottom - rect.top);
                InvalidateRect(app->canvas, nullptr, FALSE);
                update_stats(app);
            } else if (app->page == Page::Practice && app->settings.show_crosshair &&
                       app->settings.crosshair_speed > 0.0) {
                InvalidateRect(app->canvas, nullptr, FALSE);
            }
            update_assist_ui(app);
        }
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kTimerId);
        KillTimer(hwnd, kSplashTimerId);
        PlaySoundW(nullptr, nullptr, 0);
        app->runtime.stop();
        if (app->overlay_window != nullptr) DestroyWindow(app->overlay_window);
        if (app->font) DeleteObject(app->font);
        if (app->background_brush) DeleteObject(app->background_brush);
        if (app->sidebar_brush) DeleteObject(app->sidebar_brush);
        if (app->card_brush) DeleteObject(app->card_brush);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

std::filesystem::path executable_directory() {
    std::wstring buffer(32768, L'\0');
    const DWORD count = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (count == 0 || count >= buffer.size()) return std::filesystem::current_path();
    buffer.resize(count);
    return std::filesystem::path(buffer).parent_path();
}

bool smoke_test_windows_ready(const App& app) {
    const bool pages_ready = std::all_of(app.pages.begin(), app.pages.end(), [](HWND page) {
        return page != nullptr && IsWindow(page);
    });
    const bool controls_ready = std::all_of(app.controls.begin(), app.controls.end(), [](const auto& control) {
        return control.second != nullptr && IsWindow(control.second);
    });
    const bool splash_ready = app.skip_intro ||
        (app.startup_splash != nullptr && IsWindow(app.startup_splash) &&
         app.splash_mute != nullptr && !app.splash_pixels.empty() && !app.intro_wave.empty());
    return app.window != nullptr && IsWindow(app.window) && pages_ready && controls_ready &&
           app.canvas != nullptr && IsWindow(app.canvas) &&
           app.overlay_window != nullptr && IsWindow(app.overlay_window) &&
           app.assist_status_label != nullptr && app.assist_model_label != nullptr &&
           app.assist_metrics_label != nullptr && splash_ready;
}

class ComApartment {
public:
    ComApartment() noexcept : initialized_(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {}
    ~ComApartment() { if (initialized_) CoUninitialize(); }

    ComApartment(const ComApartment&) = delete;
    ComApartment& operator=(const ComApartment&) = delete;

private:
    bool initialized_{};
};

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR command_line, int show_command) {
    const std::wstring_view arguments(command_line == nullptr ? L"" : command_line);
    const bool smoke_test = arguments.find(L"--smoke-test") != std::wstring_view::npos;
    const auto startup_error = [smoke_test](const wchar_t* message) {
        if (!smoke_test) {
            MessageBoxW(nullptr, message, L"Aim Trainer", MB_ICONERROR | MB_OK);
        }
        OutputDebugStringW(message);
        OutputDebugStringW(L"\n");
        return 1;
    };
    const ComApartment com_apartment;
    SetProcessDPIAware();
    INITCOMMONCONTROLSEX controls{sizeof(INITCOMMONCONTROLSEX), ICC_BAR_CLASSES};
    if (!InitCommonControlsEx(&controls)) {
        return startup_error(L"Could not initialize the Windows common controls.");
    }
    WNDCLASSEXW canvas_class{sizeof(WNDCLASSEXW)};
    canvas_class.lpfnWndProc = CanvasProc;
    canvas_class.hInstance = instance;
    canvas_class.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    canvas_class.hbrBackground = nullptr;
    canvas_class.lpszClassName = L"AimTrainerCanvas";
    if (!RegisterClassExW(&canvas_class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return startup_error(L"Could not register the practice canvas.");
    }
    WNDCLASSEXW page_class{sizeof(WNDCLASSEXW)};
    page_class.lpfnWndProc = PageProc;
    page_class.hInstance = instance;
    page_class.hbrBackground = nullptr;
    page_class.lpszClassName = L"AimTrainerPage";
    if (!RegisterClassExW(&page_class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return startup_error(L"Could not register the application pages.");
    }
    WNDCLASSEXW splash_class{sizeof(WNDCLASSEXW)};
    splash_class.lpfnWndProc = SplashProc;
    splash_class.hInstance = instance;
    splash_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    splash_class.hbrBackground = nullptr;
    splash_class.lpszClassName = L"AimTrainerSplash";
    if (!RegisterClassExW(&splash_class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return startup_error(L"Could not register the startup screen.");
    }
    WNDCLASSEXW overlay_class{sizeof(WNDCLASSEXW)};
    overlay_class.lpfnWndProc = OverlayProc;
    overlay_class.hInstance = instance;
    overlay_class.hbrBackground = nullptr;
    overlay_class.lpszClassName = L"AimTrainerOverlay";
    if (!RegisterClassExW(&overlay_class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return startup_error(L"Could not register the visible detection overlay.");
    }

    WNDCLASSEXW window_class{sizeof(WNDCLASSEXW)};
    window_class.lpfnWndProc = MainProc;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = nullptr;
    window_class.lpszClassName = L"AimTrainerMainWindow";
    if (!RegisterClassExW(&window_class)) {
        return startup_error(L"Could not register the main window.");
    }

    App app(executable_directory());
    app.skip_intro = arguments.find(L"--no-intro") != std::wstring_view::npos;
    app.intro_muted = smoke_test;
    if (smoke_test) {
        const auto model_path = app.base_directory / L"models" /
                                std::filesystem::path(app.detection_settings.model_name);
        const auto portrait_path = app.base_directory / L"assets" / L"netanyahu.jpg";
        const auto license_path = app.base_directory / L"assets" / L"IMAGE-LICENSE.txt";
        if (!std::filesystem::is_regular_file(app.assist_config_path) ||
            !std::filesystem::is_regular_file(portrait_path) ||
            !std::filesystem::is_regular_file(license_path)) {
            return startup_error(L"The assist settings or credited splash assets are missing from the package.");
        }
        std::string inference_error;
        if (!aimtrainer::run_model_inference_smoke_test(model_path, &inference_error)) {
            const std::wstring message = L"CPU ONNX inference smoke test failed: " + widen(inference_error);
            return startup_error(message.c_str());
        }
    }
    HWND window = CreateWindowExW(0, window_class.lpszClassName, L"Aim Trainer",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 1120, 780,
        nullptr, nullptr, instance, &app);
    if (window == nullptr) {
        return startup_error(L"Could not create the Aim Trainer window.");
    }
    if (smoke_test && !smoke_test_windows_ready(app)) {
        DestroyWindow(window);
        return startup_error(L"The Aim Trainer window did not create all of its controls.");
    }
    ShowWindow(window, smoke_test ? SW_HIDE : show_command);
    UpdateWindow(window);
    if (app.startup_splash != nullptr && !smoke_test) SetFocus(app.startup_splash);
    if (smoke_test) {
        PostMessageW(window, WM_CLOSE, 0, 0);
    }
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}
