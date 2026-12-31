#include "core.hpp"

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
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
constexpr int kPageCount = 5;

enum ControlId {
    NavDashboard = 1001, NavPractice, NavSettings, NavProfiles, NavDiagnostics,
    PracticeStart = 1101, PracticeStop, DashboardStart,
    SettingTargetSize = 1201, SettingTargetSpeed, SettingTargetCount,
    SettingDuration, SettingAimRadius, SettingFpsCap, SettingCrosshairSize,
    SettingCrosshairWidth, SettingCrosshairSpeed,
    SettingShowCrosshair = 1221, SettingShowRadius, SettingShowLabels, SettingShowTrails,
    SettingColor = 1225, SettingsSave, SettingsDefaults, SettingColorPicker,
    ProfileList = 1301, ProfileName, ProfileSave, ProfileLoad, ProfileRename, ProfileDelete, ProfileDuplicate,
    DiagnosticsRun = 1401, DiagnosticsCopy, DiagnosticsText
};

enum class Page { Dashboard, Practice, Settings, Profiles, Diagnostics };

constexpr COLORREF kBackground = RGB(12, 17, 28);
constexpr COLORREF kSidebar = RGB(9, 13, 22);
constexpr COLORREF kCard = RGB(20, 29, 45);
constexpr COLORREF kAccent = RGB(56, 179, 255);
constexpr COLORREF kAccentDim = RGB(24, 76, 112);
constexpr COLORREF kText = RGB(231, 239, 250);
constexpr COLORREF kMuted = RGB(146, 163, 187);

struct App {
    explicit App(std::filesystem::path base)
        : base_directory(std::move(base)),
          config_path(base_directory / L"config.ini"),
          profile_directory(base_directory / L"profiles"),
          diagnostics_path(base_directory / L"diagnostics.log"),
          settings(aimtrainer::load_settings(config_path)),
          session(settings) {}

    HWND window = nullptr;
    std::array<HWND, kPageCount> pages{};
    std::array<HWND, kPageCount> nav_buttons{};
    std::map<int, HWND> controls;
    std::map<int, HWND> value_labels;
    std::filesystem::path base_directory;
    std::filesystem::path config_path;
    std::filesystem::path profile_directory;
    std::filesystem::path diagnostics_path;
    aimtrainer::Settings settings;
    aimtrainer::PracticeSession session;
    Page page = Page::Dashboard;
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
    if (control != nullptr) SetWindowTextW(control, text.c_str());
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
void refresh_profiles(App* app);
void update_stats(App* app);
void layout(App* app, int width, int height);

void create_page_windows(App* app) {
    for (int index = 0; index < kPageCount; ++index) {
        app->pages[static_cast<std::size_t>(index)] = CreateWindowExW(0, L"AimTrainerPage", L"",
            WS_CHILD | WS_CLIPCHILDREN | (index == 0 ? WS_VISIBLE : 0), 0, 0, 100, 100,
            app->window, nullptr, GetModuleHandleW(nullptr), app);
    }

    HWND dashboard = app->pages[0];
    app->dashboard_heading = add_static(dashboard, app, L"TRAINING OVERVIEW");
    app->dashboard_subtitle = add_static(dashboard, app, L"Build consistency with focused, local practice.");
    app->dashboard_hits = add_static(dashboard, app, L"HITS\n0");
    app->dashboard_accuracy = add_static(dashboard, app, L"ACCURACY\n0%");
    app->dashboard_streak = add_static(dashboard, app, L"BEST STREAK\n0");
    app->dashboard_status = add_static(dashboard, app, L"Ready when you are.");
    add_button(dashboard, app, DashboardStart, L"Start a practice session");
    app->dashboard_footer = add_static(dashboard, app, L"Click moving targets in the practice area. Your cursor stays under your control.");

    HWND practice = app->pages[1];
    app->practice_status = add_static(practice, app, L"Practice is stopped.");
    app->practice_stats = add_static(practice, app, L"Hits 0    Misses 0    Accuracy 0%    Best streak 0");
    add_button(practice, app, PracticeStart, L"Start / restart");
    add_button(practice, app, PracticeStop, L"Stop");
    app->canvas = CreateWindowExW(0, L"AimTrainerCanvas", L"",
        WS_CHILD | WS_VISIBLE | WS_BORDER, 0, 0, 10, 10, practice, nullptr,
        GetModuleHandleW(nullptr), app);
    apply_font(app->canvas, app);

    HWND settings_page = app->pages[2];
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

    HWND profiles = app->pages[3];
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

    HWND diagnostics = app->pages[4];
    add_static(diagnostics, app, L"Local checks only: settings, profiles, and the built-in practice scoring path.");
    add_button(diagnostics, app, DiagnosticsRun, L"Run diagnostics");
    add_button(diagnostics, app, DiagnosticsCopy, L"Copy report");
    HWND report = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"Run diagnostics to create a report.",
        WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL,
        0, 0, 10, 10, diagnostics,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(DiagnosticsText)), GetModuleHandleW(nullptr), nullptr);
    apply_font(report, app);
    app->controls[DiagnosticsText] = report;

    refresh_profiles(app);
    write_settings_to_controls(app);
    layout(app, 1100, 720);
    set_page(app, Page::Dashboard);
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

void show_error(App* app, const std::string& message, const wchar_t* title = L"Aim Trainer") {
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
    for (int index = 0; index < kPageCount; ++index) {
        const int x = kSidebarWidth + 22;
        const int y = 106;
        const int w = std::max(260, width - x - 26);
        const int h = std::max(240, height - y - 28);
        if (app->pages[static_cast<std::size_t>(index)] != nullptr) {
            MoveWindow(app->pages[static_cast<std::size_t>(index)], x, y, w, h, TRUE);
        }
    }
    const int nav_y[] = {134, 184, 234, 284, 334};
    for (int index = 0; index < kPageCount; ++index) {
        if (app->nav_buttons[static_cast<std::size_t>(index)] != nullptr) {
            MoveWindow(app->nav_buttons[static_cast<std::size_t>(index)], 18, nav_y[index], kSidebarWidth - 36, 40, TRUE);
        }
    }

    RECT page_rect{};
    for (int index = 0; index < kPageCount; ++index) {
        HWND page = app->pages[static_cast<std::size_t>(index)];
        if (page == nullptr) continue;
        GetClientRect(page, &page_rect);
        const int page_width = page_rect.right;
        const int page_height = page_rect.bottom;
        if (index == 0) {
            MoveWindow(app->dashboard_heading, 18, 24, page_width - 36, 32, TRUE);
            MoveWindow(app->dashboard_subtitle, 18, 62, page_width - 36, 28, TRUE);
            const int card_width = std::max(140, (page_width - 72) / 3);
            MoveWindow(app->dashboard_hits, 18, 132, card_width, 86, TRUE);
            MoveWindow(app->dashboard_accuracy, 30 + card_width, 132, card_width, 86, TRUE);
            MoveWindow(app->dashboard_streak, 42 + card_width * 2, 132, card_width, 86, TRUE);
            MoveWindow(app->dashboard_status, 18, 250, page_width - 36, 28, TRUE);
            MoveWindow(app->controls[DashboardStart], 18, 298, 250, 46, TRUE);
            MoveWindow(app->dashboard_footer, 18, 366, page_width - 36, 38, TRUE);
        } else if (index == 1) {
            if (app->practice_status) MoveWindow(app->practice_status, 18, 10, page_width - 40, 26, TRUE);
            if (app->practice_stats) MoveWindow(app->practice_stats, 18, 40, page_width - 40, 26, TRUE);
            if (app->controls[PracticeStart]) MoveWindow(app->controls[PracticeStart], 18, 72, 160, 38, TRUE);
            if (app->controls[PracticeStop]) MoveWindow(app->controls[PracticeStop], 190, 72, 110, 38, TRUE);
            if (app->canvas) MoveWindow(app->canvas, 18, 122, page_width - 36, std::max(180, page_height - 140), TRUE);
        } else if (index == 2) {
            const int row_y[] = {18, 66, 114, 162, 210, 258, 306, 354, 402};
            const int slider_ids[] = {SettingTargetSize, SettingTargetSpeed, SettingTargetCount,
                SettingDuration, SettingAimRadius, SettingFpsCap, SettingCrosshairSize,
                SettingCrosshairWidth, SettingCrosshairSpeed};
            for (int row = 0; row < 9; ++row) {
                const int id = slider_ids[row];
                MoveWindow(app->controls[id + 300], 18, row_y[row] + 7, 218, 24, TRUE);
                MoveWindow(app->controls[id + 400], 238, row_y[row] + 7, 78, 24, TRUE);
                MoveWindow(app->controls[id], 318, row_y[row], std::max(160, page_width - 350), 34, TRUE);
            }
            MoveWindow(app->controls[1700], 18, 448, 218, 28, TRUE);
            MoveWindow(app->controls[SettingColor], 318, 448, 160, 28, TRUE);
            MoveWindow(app->controls[SettingColorPicker], 490, 448, 150, 28, TRUE);
            MoveWindow(app->controls[SettingShowCrosshair], 18, 484, 280, 28, TRUE);
            MoveWindow(app->controls[SettingShowRadius], 318, 484, 330, 28, TRUE);
            MoveWindow(app->controls[SettingShowLabels], 18, 518, 280, 28, TRUE);
            MoveWindow(app->controls[SettingShowTrails], 318, 518, 330, 28, TRUE);
            MoveWindow(app->controls[SettingsSave], 18, 566, 150, 40, TRUE);
            MoveWindow(app->controls[SettingsDefaults], 180, 566, 160, 40, TRUE);
        } else if (index == 3) {
            HWND title = GetWindow(page, GW_CHILD);
            if (title) MoveWindow(title, 18, 18, page_width - 36, 32, TRUE);
            HWND intro = title ? GetWindow(title, GW_HWNDNEXT) : nullptr;
            if (intro) MoveWindow(intro, 18, 54, page_width - 36, 44, TRUE);
            MoveWindow(app->controls[ProfileList], 18, 116, std::min(400, page_width - 36), std::max(200, page_height - 210), TRUE);
            MoveWindow(app->controls[ProfileName], 440, 116, std::max(100, std::min(330, page_width - 460)), 30, TRUE);
            const int bx = 440;
            const int by = 164;
            MoveWindow(app->controls[ProfileSave], bx, by, 150, 38, TRUE);
            MoveWindow(app->controls[ProfileLoad], bx, by + 50, 150, 38, TRUE);
            MoveWindow(app->controls[ProfileRename], bx, by + 100, 150, 38, TRUE);
            MoveWindow(app->controls[ProfileDelete], bx, by + 150, 150, 38, TRUE);
            MoveWindow(app->controls[ProfileDuplicate], bx, by + 200, 170, 38, TRUE);
        } else {
            HWND intro = GetWindow(page, GW_CHILD);
            if (intro) MoveWindow(intro, 18, 18, page_width - 36, 30, TRUE);
            MoveWindow(app->controls[DiagnosticsRun], 18, 58, 170, 38, TRUE);
            MoveWindow(app->controls[DiagnosticsCopy], 198, 58, 140, 38, TRUE);
            MoveWindow(app->controls[DiagnosticsText], 18, 112, page_width - 36, std::max(220, page_height - 130), TRUE);
        }
    }
    if (app->footer_status != nullptr) {
        MoveWindow(app->footer_status, kSidebarWidth + 24, height - 30,
                   std::max(220, width - kSidebarWidth - 48), 22, TRUE);
    }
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
    const bool navigation = id >= NavDashboard && id <= NavDiagnostics;
    const bool selected = navigation && static_cast<int>(app->page) == (id - NavDashboard);
    const bool primary = id == DashboardStart || id == PracticeStart || id == SettingsSave || id == DiagnosticsRun;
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

void build_ui(App* app) {
    app->font = CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    app->background_brush = CreateSolidBrush(kBackground);
    app->sidebar_brush = CreateSolidBrush(kSidebar);
    app->card_brush = CreateSolidBrush(kCard);

    const int ids[] = {NavDashboard, NavPractice, NavSettings, NavProfiles, NavDiagnostics};
    const wchar_t* labels[] = {L"Dashboard", L"Practice", L"Settings", L"Profiles", L"Diagnostics"};
    for (int index = 0; index < kPageCount; ++index) {
        app->nav_buttons[static_cast<std::size_t>(index)] = add_button(app->window, app, ids[index], labels[index]);
    }
    create_page_windows(app);
    app->footer_status = add_static(app->window, app, L"Standalone practice mode · local targets only");
    if (!std::filesystem::exists(app->config_path)) {
        std::string ignored;
        aimtrainer::save_settings_atomic(app->config_path, app->settings, &ignored);
    }
    const UINT interval = app->settings.fps_cap == 0 ? 1U : std::max(4U, 1000U / static_cast<UINT>(app->settings.fps_cap));
    SetTimer(app->window, kTimerId, interval, nullptr);
    RECT client{};
    GetClientRect(app->window, &client);
    layout(app, client.right, client.bottom);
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
        const wchar_t* page_titles[] = {L"Dashboard", L"Practice range", L"Settings", L"Profiles", L"Diagnostics"};
        SetTextColor(dc, kText);
        RECT title{ kSidebarWidth + 22, 24, rect.right - 24, 58};
        DrawTextW(dc, page_titles[static_cast<int>(app->page)], -1, &title, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        SetTextColor(dc, kMuted);
        RECT subtitle{ kSidebarWidth + 22, 59, rect.right - 24, 82};
        DrawTextW(dc, L"Practice with local targets — no game capture or automated input", -1,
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
    case WM_HSCROLL:
        read_settings_from_controls(app);
        mark_dirty(app);
        if (app->canvas != nullptr) InvalidateRect(app->canvas, nullptr, FALSE);
        return 0;
    case WM_COMMAND: {
        const int id = LOWORD(wparam);
        const int notification = HIWORD(wparam);
        if (id >= NavDashboard && id <= NavDiagnostics) {
            set_page(app, static_cast<Page>(id - NavDashboard));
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
            const auto report = aimtrainer::run_diagnostics(app->config_path, app->profile_directory);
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
        }
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kTimerId);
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
    return app.window != nullptr && IsWindow(app.window) && pages_ready && controls_ready &&
           app.canvas != nullptr && IsWindow(app.canvas);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR command_line, int show_command) {
    const std::wstring_view arguments(command_line == nullptr ? L"" : command_line);
    const bool smoke_test = arguments == L"--smoke-test";
    const auto startup_error = [smoke_test](const wchar_t* message) {
        if (!smoke_test) {
            MessageBoxW(nullptr, message, L"Aim Trainer", MB_ICONERROR | MB_OK);
        }
        return 1;
    };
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
