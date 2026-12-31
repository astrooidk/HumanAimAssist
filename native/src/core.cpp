#include "core.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <system_error>
#include <type_traits>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace aimtrainer {
namespace {
constexpr double kTau = 6.28318530717958647692;

std::string trim(std::string value) {
    const auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char ch) {
        return std::isspace(ch) != 0;
    });
    if (first == value.end()) {
        return {};
    }
    const auto last = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char ch) {
        return std::isspace(ch) != 0;
    }).base();
    return std::string(first, last);
}

bool parse_bool(const std::string& value, bool fallback) {
    std::string normalized;
    normalized.reserve(value.size());
    for (const unsigned char ch : value) {
        normalized.push_back(static_cast<char>(std::tolower(ch)));
    }
    if (normalized == "true" || normalized == "1" || normalized == "yes" || normalized == "on") {
        return true;
    }
    if (normalized == "false" || normalized == "0" || normalized == "no" || normalized == "off") {
        return false;
    }
    return fallback;
}

template <typename T>
T parse_number(const std::string& value, T fallback) {
    try {
        std::size_t consumed = 0;
        const double number = std::stod(value, &consumed);
        if (consumed != value.size() || !std::isfinite(number)) {
            return fallback;
        }
        if constexpr (std::is_integral_v<T>) {
            if (number < static_cast<double>(std::numeric_limits<T>::min()) ||
                number > static_cast<double>(std::numeric_limits<T>::max())) {
                return fallback;
            }
        }
        return static_cast<T>(number);
    } catch (...) {
        return fallback;
    }
}

std::filesystem::path profile_path(const std::filesystem::path& directory,
                                   const std::string& name) {
    const auto safe = sanitize_profile_name(name);
    if (safe.empty()) {
        return {};
    }
    return directory / (safe + ".ini");
}

void set_error(std::string* destination, const std::string& message) {
    if (destination != nullptr) {
        *destination = message;
    }
}
}

double Stats::accuracy_percent() const noexcept {
    return shots() == 0 ? 0.0 : 100.0 * static_cast<double>(hits) / static_cast<double>(shots());
}

Settings clamp_settings(Settings settings) noexcept {
    settings.target_radius = std::clamp(settings.target_radius, 8, 60);
    settings.target_speed = std::clamp(settings.target_speed, 20, 700);
    settings.target_count = std::clamp(settings.target_count, 1, 12);
    settings.duration_seconds = std::clamp(settings.duration_seconds, 15, 300);
    settings.aim_radius = std::clamp(settings.aim_radius, 0, 600);
    settings.fps_cap = std::clamp(settings.fps_cap, 0, 240);
    settings.crosshair_size = std::clamp(settings.crosshair_size, 4, 50);
    settings.crosshair_width = std::clamp(settings.crosshair_width, 1, 8);
    if (!std::isfinite(settings.crosshair_speed)) {
        settings.crosshair_speed = 4.0;
    }
    settings.crosshair_speed = std::clamp(settings.crosshair_speed, 0.0, 20.0);
    if (!valid_hex_color(settings.crosshair_color)) {
        settings.crosshair_color = "#45c3ff";
    }
    std::transform(settings.crosshair_color.begin(), settings.crosshair_color.end(),
                   settings.crosshair_color.begin(), [](unsigned char ch) {
                       return static_cast<char>(std::tolower(ch));
                   });
    return settings;
}

bool valid_hex_color(const std::string& color) noexcept {
    if (color.size() != 7 || color.front() != '#') {
        return false;
    }
    return std::all_of(color.begin() + 1, color.end(), [](unsigned char ch) {
        return std::isxdigit(ch) != 0;
    });
}

Settings load_settings(const std::filesystem::path& path, bool* loaded) {
    if (loaded != nullptr) {
        *loaded = false;
    }
    Settings settings;
    std::ifstream input(path);
    if (!input) {
        return settings;
    }
    if (loaded != nullptr) {
        *loaded = true;
    }

    std::string line;
    while (std::getline(input, line)) {
        line = trim(std::move(line));
        if (line.empty() || line.front() == '#' || line.front() == ';' || line.front() == '[') {
            continue;
        }
        const auto separator = line.find('=');
        if (separator == std::string::npos) {
            continue;
        }
        const auto key = trim(line.substr(0, separator));
        const auto value = trim(line.substr(separator + 1));
        if (key == "target_radius") settings.target_radius = parse_number(value, settings.target_radius);
        else if (key == "target_speed") settings.target_speed = parse_number(value, settings.target_speed);
        else if (key == "target_count") settings.target_count = parse_number(value, settings.target_count);
        else if (key == "duration_seconds") settings.duration_seconds = parse_number(value, settings.duration_seconds);
        else if (key == "aim_radius") settings.aim_radius = parse_number(value, settings.aim_radius);
        else if (key == "fps_cap") settings.fps_cap = parse_number(value, settings.fps_cap);
        else if (key == "crosshair_size") settings.crosshair_size = parse_number(value, settings.crosshair_size);
        else if (key == "crosshair_width") settings.crosshair_width = parse_number(value, settings.crosshair_width);
        else if (key == "crosshair_speed") settings.crosshair_speed = parse_number(value, settings.crosshair_speed);
        else if (key == "crosshair_color") settings.crosshair_color = value;
        else if (key == "show_crosshair") settings.show_crosshair = parse_bool(value, settings.show_crosshair);
        else if (key == "show_aim_radius") settings.show_aim_radius = parse_bool(value, settings.show_aim_radius);
        else if (key == "show_labels") settings.show_labels = parse_bool(value, settings.show_labels);
        else if (key == "show_trails") settings.show_trails = parse_bool(value, settings.show_trails);
    }
    return clamp_settings(std::move(settings));
}

bool save_settings_atomic(const std::filesystem::path& path,
                          const Settings& unvalidated_settings,
                          std::string* error) {
    const auto settings = clamp_settings(unvalidated_settings);
    std::error_code fs_error;
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path(), fs_error);
        if (fs_error) {
            set_error(error, "Cannot create settings folder: " + fs_error.message());
            return false;
        }
    }

    auto temporary = path;
    temporary += ".tmp";
    {
        std::ofstream output(temporary, std::ios::trunc);
        if (!output) {
            set_error(error, "Cannot write temporary settings file: " + temporary.string());
            return false;
        }
        output << "[practice]\n"
               << "target_radius = " << settings.target_radius << '\n'
               << "target_speed = " << settings.target_speed << '\n'
               << "target_count = " << settings.target_count << '\n'
               << "duration_seconds = " << settings.duration_seconds << '\n'
               << "aim_radius = " << settings.aim_radius << '\n'
               << "fps_cap = " << settings.fps_cap << "\n\n"
               << "[appearance]\n"
               << "crosshair_size = " << settings.crosshair_size << '\n'
               << "crosshair_width = " << settings.crosshair_width << '\n'
               << "crosshair_speed = " << std::fixed << std::setprecision(2)
               << settings.crosshair_speed << '\n'
               << "crosshair_color = " << settings.crosshair_color << '\n'
               << "show_crosshair = " << (settings.show_crosshair ? "true" : "false") << '\n'
               << "show_aim_radius = " << (settings.show_aim_radius ? "true" : "false") << '\n'
               << "show_labels = " << (settings.show_labels ? "true" : "false") << '\n'
               << "show_trails = " << (settings.show_trails ? "true" : "false") << '\n';
        output.flush();
        if (!output) {
            set_error(error, "Could not finish writing settings file.");
            return false;
        }
    }

#ifdef _WIN32
    if (!MoveFileExW(temporary.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const auto code = GetLastError();
        std::filesystem::remove(temporary, fs_error);
        set_error(error, "Cannot replace settings file (Windows error " + std::to_string(code) + ").");
        return false;
    }
#else
    std::filesystem::rename(temporary, path, fs_error);
    if (fs_error) {
        std::filesystem::remove(temporary);
        set_error(error, "Cannot replace settings file: " + fs_error.message());
        return false;
    }
#endif
    if (error != nullptr) {
        error->clear();
    }
    return true;
}

PracticeSession::PracticeSession(Settings settings, std::uint32_t seed)
    : settings_(clamp_settings(std::move(settings))), random_(seed) {}

void PracticeSession::set_settings(Settings settings) {
    settings_ = clamp_settings(std::move(settings));
    for (auto& target : targets_) {
        target.radius = static_cast<double>(settings_.target_radius);
    }
    if (targets_.size() > static_cast<std::size_t>(settings_.target_count)) {
        targets_.resize(static_cast<std::size_t>(settings_.target_count));
    }
}

void PracticeSession::start(double width, double height) {
    stats_ = {};
    targets_.clear();
    next_id_ = 1;
    stats_.active = true;
    for (int index = 0; index < settings_.target_count; ++index) {
        spawn_target(width, height);
    }
}

void PracticeSession::stop() noexcept {
    stats_.active = false;
    targets_.clear();
}

void PracticeSession::spawn_target(double width, double height) {
    const double radius = static_cast<double>(settings_.target_radius);
    const double inset = radius + 8.0;
    const double min_x = std::min(inset, std::max(0.0, width / 2.0));
    const double max_x = std::max(min_x, width - inset);
    const double min_y = std::min(inset, std::max(0.0, height / 2.0));
    const double max_y = std::max(min_y, height - inset);
    std::uniform_real_distribution<double> x_distribution(min_x, max_x);
    std::uniform_real_distribution<double> y_distribution(min_y, max_y);
    std::uniform_real_distribution<double> angle_distribution(0.0, kTau);
    const double angle = angle_distribution(random_);
    const double speed = static_cast<double>(settings_.target_speed);
    targets_.push_back(Target{next_id_++,
                              {x_distribution(random_), y_distribution(random_)},
                              {std::cos(angle) * speed, std::sin(angle) * speed},
                              radius});
}

void PracticeSession::advance(double dt_seconds, double width, double height) {
    if (!stats_.active) {
        return;
    }
    const double dt = std::clamp(std::isfinite(dt_seconds) ? dt_seconds : 0.0, 0.0, 0.25);
    stats_.elapsed_seconds += dt;
    if (stats_.elapsed_seconds >= static_cast<double>(settings_.duration_seconds)) {
        stats_.elapsed_seconds = static_cast<double>(settings_.duration_seconds);
        stop();
        return;
    }

    for (auto& target : targets_) {
        target.position.x += target.velocity.x * dt;
        target.position.y += target.velocity.y * dt;
        const double radius = target.radius;
        const double max_x = std::max(radius, width - radius);
        const double max_y = std::max(radius, height - radius);
        if (target.position.x < radius) {
            target.position.x = radius;
            target.velocity.x = std::abs(target.velocity.x);
        } else if (target.position.x > max_x) {
            target.position.x = max_x;
            target.velocity.x = -std::abs(target.velocity.x);
        }
        if (target.position.y < radius) {
            target.position.y = radius;
            target.velocity.y = std::abs(target.velocity.y);
        } else if (target.position.y > max_y) {
            target.position.y = max_y;
            target.velocity.y = -std::abs(target.velocity.y);
        }
    }

    while (targets_.size() < static_cast<std::size_t>(settings_.target_count)) {
        spawn_target(width, height);
    }
}

ClickResult PracticeSession::click(Point position) {
    if (!stats_.active) {
        return ClickResult::Inactive;
    }
    std::optional<std::size_t> hit_index;
    double best_distance_squared = 0.0;
    for (std::size_t index = 0; index < targets_.size(); ++index) {
        const double dx = targets_[index].position.x - position.x;
        const double dy = targets_[index].position.y - position.y;
        const double distance_squared = dx * dx + dy * dy;
        const double radius = targets_[index].radius;
        if (distance_squared <= radius * radius &&
            (!hit_index.has_value() || distance_squared < best_distance_squared)) {
            hit_index = index;
            best_distance_squared = distance_squared;
        }
    }
    if (!hit_index.has_value()) {
        ++stats_.misses;
        stats_.streak = 0;
        return ClickResult::Miss;
    }
    targets_.erase(targets_.begin() + static_cast<std::ptrdiff_t>(*hit_index));
    ++stats_.hits;
    ++stats_.streak;
    stats_.best_streak = std::max(stats_.best_streak, stats_.streak);
    return ClickResult::Hit;
}

std::optional<std::size_t> PracticeSession::nearest_target(Point position) const noexcept {
    if (targets_.empty()) {
        return std::nullopt;
    }
    const double max_distance_squared = settings_.aim_radius > 0
        ? static_cast<double>(settings_.aim_radius) * static_cast<double>(settings_.aim_radius)
        : std::numeric_limits<double>::infinity();
    std::optional<std::size_t> best;
    double best_distance_squared = max_distance_squared;
    for (std::size_t index = 0; index < targets_.size(); ++index) {
        const double dx = targets_[index].position.x - position.x;
        const double dy = targets_[index].position.y - position.y;
        const double distance_squared = dx * dx + dy * dy;
        if (distance_squared <= best_distance_squared) {
            best = index;
            best_distance_squared = distance_squared;
        }
    }
    return best;
}

std::array<std::array<Point, 3>, 2> star_geometry(Point center,
                                                   double seconds,
                                                   const Settings& unvalidated_settings) noexcept {
    const auto settings = clamp_settings(unvalidated_settings);
    const double period = settings.crosshair_speed;
    const double rotation = period <= 0.0 || !std::isfinite(seconds) ? 0.0 : seconds / period;
    std::array<std::array<Point, 3>, 2> result{};
    for (int side = 0; side < 2; ++side) {
        for (int vertex = 0; vertex < 3; ++vertex) {
            const double angle = kTau * (rotation + static_cast<double>(vertex) / 3.0 +
                                         static_cast<double>(side) / 2.0) - kTau / 4.0;
            result[static_cast<std::size_t>(side)][static_cast<std::size_t>(vertex)] = {
                center.x + settings.crosshair_size * std::cos(angle),
                center.y + settings.crosshair_size * std::sin(angle)
            };
        }
    }
    return result;
}

std::string sanitize_profile_name(const std::string& name) {
    if (name.empty() || name.size() > 32) {
        return {};
    }
    if (!std::all_of(name.begin(), name.end(), [](unsigned char ch) {
            return std::isalnum(ch) != 0 || ch == ' ' || ch == '-' || ch == '_';
        })) {
        return {};
    }
    auto result = trim(name);
    if (result.empty() || result == "." || result == "..") {
        return {};
    }
    return result;
}

std::vector<std::string> list_profiles(const std::filesystem::path& directory) {
    std::vector<std::string> result;
    std::error_code error;
    if (!std::filesystem::exists(directory, error) || error) {
        return result;
    }
    for (std::filesystem::directory_iterator iterator(directory, error), end;
         !error && iterator != end; iterator.increment(error)) {
        if (!iterator->is_regular_file(error) || error || iterator->path().extension() != ".ini") {
            continue;
        }
        const auto name = iterator->path().stem().string();
        if (!sanitize_profile_name(name).empty()) {
            result.push_back(name);
        }
    }
    std::sort(result.begin(), result.end());
    return result;
}

bool save_profile(const std::filesystem::path& directory,
                  const std::string& name,
                  const Settings& settings,
                  std::string* error) {
    const auto path = profile_path(directory, name);
    if (path.empty()) {
        set_error(error, "Use a profile name with up to 32 letters, numbers, spaces, hyphens or underscores.");
        return false;
    }
    return save_settings_atomic(path, settings, error);
}

std::optional<Settings> load_profile(const std::filesystem::path& directory,
                                     const std::string& name,
                                     std::string* error) {
    const auto path = profile_path(directory, name);
    if (path.empty()) {
        set_error(error, "Invalid profile name.");
        return std::nullopt;
    }
    bool loaded = false;
    const auto settings = load_settings(path, &loaded);
    if (!loaded) {
        set_error(error, "Profile not found: " + name);
        return std::nullopt;
    }
    if (error != nullptr) error->clear();
    return settings;
}

bool rename_profile(const std::filesystem::path& directory,
                    const std::string& old_name,
                    const std::string& new_name,
                    std::string* error) {
    const auto old_path = profile_path(directory, old_name);
    const auto new_path = profile_path(directory, new_name);
    if (old_path.empty() || new_path.empty()) {
        set_error(error, "Invalid profile name.");
        return false;
    }
    std::error_code fs_error;
    if (!std::filesystem::exists(old_path, fs_error) || fs_error) {
        set_error(error, "The selected profile does not exist.");
        return false;
    }
    if (std::filesystem::exists(new_path, fs_error)) {
        set_error(error, "A profile with that name already exists.");
        return false;
    }
    std::filesystem::rename(old_path, new_path, fs_error);
    if (fs_error) {
        set_error(error, "Could not rename profile: " + fs_error.message());
        return false;
    }
    if (error != nullptr) error->clear();
    return true;
}

bool delete_profile(const std::filesystem::path& directory,
                    const std::string& name,
                    std::string* error) {
    const auto path = profile_path(directory, name);
    if (path.empty()) {
        set_error(error, "Invalid profile name.");
        return false;
    }
    std::error_code fs_error;
    const bool removed = std::filesystem::remove(path, fs_error);
    if (fs_error || !removed) {
        set_error(error, fs_error ? "Could not delete profile: " + fs_error.message()
                                  : "The selected profile does not exist.");
        return false;
    }
    if (error != nullptr) error->clear();
    return true;
}

std::string run_diagnostics(const std::filesystem::path& config_path,
                            const std::filesystem::path& profile_directory) {
    std::ostringstream report;
    report << "Aim Trainer diagnostics\n"
           << "Build: C++20 standalone practice app\n"
           << "External game capture: not used\n"
           << "Global mouse input / injection: not used\n\n";
    bool all_passed = true;
    std::error_code config_error;
    const bool config_exists = std::filesystem::exists(config_path, config_error);
    if (config_error) {
        all_passed = false;
        report << "FAIL  Settings file cannot be checked: " << config_error.message() << "\n";
    } else {
        report << (config_exists ? "PASS" : "WARN") << "  Settings file "
               << (config_exists ? "found" : "missing; built-in defaults are active") << "\n";
    }
    bool parsed = false;
    const auto loaded_settings = load_settings(config_path, &parsed);
    report << (parsed ? "PASS" : "INFO") << "  Settings "
           << (parsed ? "loaded and range-checked" : "using built-in defaults") << "\n";

    std::error_code fs_error;
    std::filesystem::create_directories(profile_directory, fs_error);
    if (!fs_error) {
        const auto probe = profile_directory /
            (".aimtrainer-diagnostic-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp");
        std::ofstream output(probe, std::ios::binary | std::ios::trunc);
        if (output) {
            output << "write check";
            output.flush();
        }
        const bool writable = static_cast<bool>(output);
        output.close();
        std::error_code remove_error;
        std::filesystem::remove(probe, remove_error);
        if (!writable || remove_error) {
            fs_error = writable ? remove_error : std::make_error_code(std::errc::permission_denied);
        }
    }
    if (fs_error) {
        all_passed = false;
        report << "FAIL  Profile folder is not writable: " << fs_error.message() << "\n";
    } else {
        report << "PASS  Profile folder can be written\n";
    }

    PracticeSession session(loaded_settings, 0xA17E);
    session.start(800.0, 480.0);
    const bool target_created = !session.targets().empty();
    report << (target_created ? "PASS" : "FAIL") << "  Local target generation\n";
    if (target_created) {
        const auto target = session.targets().front();
        const bool selected = session.nearest_target(target.position).has_value();
        const bool hit = session.click(target.position) == ClickResult::Hit;
        const bool counted = session.stats().hits == 1;
        const bool local_pipeline = selected && hit && counted;
        report << (local_pipeline ? "PASS" : "FAIL")
               << "  Target selection and click-scoring pipeline\n";
        all_passed = all_passed && local_pipeline;
    } else {
        all_passed = false;
    }
    session.stop();
    report << "\n" << (all_passed ? "All available local diagnostics passed."
                                  : "One or more local diagnostics failed; review the lines above.")
           << '\n';
    return report.str();
}

} // namespace aimtrainer
