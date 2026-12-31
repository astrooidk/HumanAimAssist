#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace aimtrainer {

struct Point {
    double x = 0.0;
    double y = 0.0;
};

struct Settings {
    int target_radius = 22;
    int target_speed = 150;
    int target_count = 3;
    int duration_seconds = 60;
    int aim_radius = 180;
    int fps_cap = 120;
    int crosshair_size = 14;
    int crosshair_width = 2;
    double crosshair_speed = 4.0;
    std::string crosshair_color = "#45c3ff";
    bool show_crosshair = true;
    bool show_aim_radius = true;
    bool show_labels = true;
    bool show_trails = false;
};

struct Target {
    std::uint64_t id = 0;
    Point position;
    Point velocity;
    double radius = 22.0;
};

struct Stats {
    bool active = false;
    double elapsed_seconds = 0.0;
    int hits = 0;
    int misses = 0;
    int streak = 0;
    int best_streak = 0;

    [[nodiscard]] int shots() const noexcept { return hits + misses; }
    [[nodiscard]] double accuracy_percent() const noexcept;
};

enum class ClickResult { Inactive, Hit, Miss };

[[nodiscard]] Settings clamp_settings(Settings settings) noexcept;
[[nodiscard]] bool valid_hex_color(const std::string& color) noexcept;
[[nodiscard]] Settings load_settings(const std::filesystem::path& path, bool* loaded = nullptr);
[[nodiscard]] bool save_settings_atomic(const std::filesystem::path& path,
                                        const Settings& settings,
                                        std::string* error = nullptr);

class PracticeSession {
public:
    explicit PracticeSession(Settings settings = {}, std::uint32_t seed = std::random_device{}());

    void set_settings(Settings settings);
    void start(double width, double height);
    void stop() noexcept;
    void advance(double dt_seconds, double width, double height);
    [[nodiscard]] ClickResult click(Point position);
    [[nodiscard]] std::optional<std::size_t> nearest_target(Point position) const noexcept;

    [[nodiscard]] const Settings& settings() const noexcept { return settings_; }
    [[nodiscard]] const Stats& stats() const noexcept { return stats_; }
    [[nodiscard]] const std::vector<Target>& targets() const noexcept { return targets_; }

private:
    void spawn_target(double width, double height);
    Settings settings_;
    Stats stats_;
    std::vector<Target> targets_;
    std::mt19937 random_;
    std::uint64_t next_id_ = 1;
};

[[nodiscard]] std::array<std::array<Point, 3>, 2> star_geometry(
    Point center, double seconds, const Settings& settings) noexcept;

[[nodiscard]] std::string sanitize_profile_name(const std::string& name);
[[nodiscard]] std::vector<std::string> list_profiles(const std::filesystem::path& directory);
[[nodiscard]] bool save_profile(const std::filesystem::path& directory,
                                const std::string& name,
                                const Settings& settings,
                                std::string* error = nullptr);
[[nodiscard]] std::optional<Settings> load_profile(const std::filesystem::path& directory,
                                                   const std::string& name,
                                                   std::string* error = nullptr);
[[nodiscard]] bool rename_profile(const std::filesystem::path& directory,
                                  const std::string& old_name,
                                  const std::string& new_name,
                                  std::string* error = nullptr);
[[nodiscard]] bool delete_profile(const std::filesystem::path& directory,
                                  const std::string& name,
                                  std::string* error = nullptr);

[[nodiscard]] std::string run_diagnostics(const std::filesystem::path& config_path,
                                          const std::filesystem::path& profile_directory);

} // namespace aimtrainer
