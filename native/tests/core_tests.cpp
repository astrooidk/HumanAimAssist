#include "core.hpp"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
int checks = 0;

void check(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool near(double a, double b, double tolerance = 1e-6) {
    return std::abs(a - b) <= tolerance;
}
}

int main() {
    using namespace aimtrainer;
    try {
        Settings settings;
        settings.target_radius = -100;
        settings.target_speed = 9000;
        settings.target_count = 99;
        settings.aim_radius = -1;
        settings.fps_cap = -5;
        settings.crosshair_color = "not-a-color";
        const auto clamped = clamp_settings(settings);
        check(clamped.target_radius == 8, "target radius lower bound");
        check(clamped.target_speed == 700, "target speed upper bound");
        check(clamped.target_count == 12, "target count upper bound");
        check(clamped.aim_radius == 0, "aim radius lower bound");
        check(clamped.fps_cap == 0, "zero fps means uncapped");
        check(clamped.crosshair_color == "#45c3ff", "invalid color falls back");
        check(valid_hex_color("#Ab09fF"), "valid hex color accepted");
        check(!valid_hex_color("blue"), "named color rejected");

        const auto ring_settings = Settings{};
        PracticeSession session(ring_settings, 12345);
        session.start(800.0, 500.0);
        check(session.stats().active, "session starts");
        check(session.targets().size() == static_cast<std::size_t>(ring_settings.target_count),
              "session creates configured target count");
        const auto target = session.targets().front();
        check(session.nearest_target(target.position).has_value(), "target can be selected near pointer");
        check(session.click(target.position) == ClickResult::Hit, "normal click hits target");
        check(session.stats().hits == 1 && session.stats().streak == 1, "hit updates score and streak");
        check(session.click({-10000.0, -10000.0}) == ClickResult::Miss, "miss is recorded");
        check(session.stats().misses == 1 && session.stats().streak == 0, "miss resets streak");
        check(near(session.stats().accuracy_percent(), 50.0), "accuracy calculated from hits and misses");

        auto bounded = Settings{};
        bounded.target_radius = 20;
        bounded.target_count = 1;
        bounded.aim_radius = 10;
        PracticeSession radius_session(bounded, 12);
        radius_session.start(640.0, 480.0);
        const auto radius_target = radius_session.targets().front();
        check(!radius_session.nearest_target({radius_target.position.x + 11.0, radius_target.position.y}),
              "aim radius excludes distant candidate");
        bounded.aim_radius = 0;
        radius_session.set_settings(bounded);
        check(radius_session.nearest_target({radius_target.position.x + 100.0, radius_target.position.y}).has_value(),
              "zero aim radius disables the selection gate");
        radius_session.advance(0.05, 640.0, 480.0);
        for (const auto& moving : radius_session.targets()) {
            check(moving.position.x >= moving.radius && moving.position.x <= 640.0 - moving.radius,
                  "target stays inside horizontal play bounds");
            check(moving.position.y >= moving.radius && moving.position.y <= 480.0 - moving.radius,
                  "target stays inside vertical play bounds");
        }

        auto stationary_settings = Settings{};
        stationary_settings.crosshair_speed = 0.0;
        const auto stationary = star_geometry({100.0, 100.0}, 0.0, stationary_settings);
        const auto still_later = star_geometry({100.0, 100.0}, 5.0, stationary_settings);
        check(near(stationary[0][0].x, still_later[0][0].x) &&
              near(stationary[0][0].y, still_later[0][0].y), "zero spin speed is stationary");
        auto spinning_settings = Settings{};
        spinning_settings.crosshair_speed = 4.0;
        const auto spun = star_geometry({100.0, 100.0}, 0.5, spinning_settings);
        check(!near(stationary[0][0].x, spun[0][0].x) || !near(stationary[0][0].y, spun[0][0].y),
              "positive spin speed rotates the reticle");

        const auto temp = std::filesystem::temp_directory_path() / "aimtrainer-core-tests";
        std::error_code ec;
        std::filesystem::remove_all(temp, ec);
        std::filesystem::create_directories(temp, ec);
        check(!ec, "temporary test directory created");
        const auto config_path = temp / "config.ini";
        settings = Settings{};
        settings.target_speed = 333;
        settings.show_trails = true;
        std::string error;
        check(save_settings_atomic(config_path, settings, &error), "config saves atomically");
        bool loaded = false;
        const auto roundtrip = load_settings(config_path, &loaded);
        check(loaded, "config loads");
        check(roundtrip.target_speed == 333 && roundtrip.show_trails, "settings round-trip");
        const auto diagnostic_report = run_diagnostics(config_path, temp / "diagnostic-profiles");
        check(diagnostic_report.find("All available local diagnostics passed") != std::string::npos,
              "local diagnostics cover config, storage and scoring");

        check(sanitize_profile_name("Daily Practice") == "Daily Practice", "profile name accepted");
        check(sanitize_profile_name("../escape").empty(), "profile traversal rejected");
        check(save_profile(temp / "profiles", "Daily Practice", settings, &error), "profile saved");
        check(list_profiles(temp / "profiles").size() == 1, "profile listed");
        const auto loaded_profile = load_profile(temp / "profiles", "Daily Practice", &error);
        check(loaded_profile && loaded_profile->target_speed == 333, "profile loads with its settings");
        check(rename_profile(temp / "profiles", "Daily Practice", "Quiet", &error), "profile renamed");
        check(list_profiles(temp / "profiles").front() == "Quiet", "renamed profile listed");
        check(delete_profile(temp / "profiles", "Quiet", &error), "profile deleted");
        check(list_profiles(temp / "profiles").empty(), "deleted profile is absent");
        std::filesystem::remove_all(temp, ec);

        std::cout << "Passed " << checks << " core checks.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAILED after " << checks << " checks: " << error.what() << '\n';
        return 1;
    }
}
