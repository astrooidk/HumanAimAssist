#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace aimtrainer {

struct DetectionSettings {
    std::string model_name{"sunxds_0.8.0.onnx"};
    int confidence_percent{20};
    int region_width{320};
    int region_height{320};
    int region_offset_x{0};
    int region_offset_y{0};
    int capture_fps{60};
    int render_fps{60};
    int aim_radius{0};
    int activation_key{0x02};
    int pause_key{0x72};
    int exit_key{0x71};
    double sensitivity{0.35};
    double smoothing{0.85};
    double prediction_seconds{0.0};
    double body_point_offset{0.10};
    double fov_degrees{30.0};
    int mouse_dpi{800};
    double game_sensitivity{1.0};
    bool calibration_enabled{false};
    double counts_per_pixel{0.0};
    bool lock_target{true};
    bool include_training_targets{false};
    bool prefer_head_point{true};
    bool auto_switch_profiles{false};
    int mouse_backend{0};
    std::string game_process;
    bool show_overlay{true};
    bool show_capture_border{false};
    bool show_boxes{true};
    bool show_labels{true};
    bool show_confidence{true};
    bool show_target_line{true};
    bool show_prediction_line{false};
    bool show_aim_radius{true};
    bool show_crosshair{true};
    int crosshair_size{15};
    int crosshair_width{2};
    double crosshair_period{4.0};
    std::string crosshair_color{"#45c3ff"};
    double background_blur{0.0};
    double background_brightness{1.0};
    double background_dim{0.0};
    double background_zoom{1.0};
    std::string background_image;
    std::string ui_font{"Poppins"};
    bool sidebar_open{true};
};

struct Frame {
    int width{};
    int height{};
    std::vector<std::uint8_t> bgr;

    [[nodiscard]] bool valid() const noexcept;
};

struct PointF {
    float x{};
    float y{};
};

struct Detection {
    float left{};
    float top{};
    float right{};
    float bottom{};
    float confidence{};
    int class_id{};
    std::int64_t track_id{-1};
    float velocity_x{};
    float velocity_y{};

    [[nodiscard]] float width() const noexcept { return right - left; }
    [[nodiscard]] float height() const noexcept { return bottom - top; }
    [[nodiscard]] PointF center() const noexcept;
};

struct LetterboxTransform {
    int source_width{};
    int source_height{};
    int input_width{};
    int input_height{};
    float scale{};
    float pad_x{};
    float pad_y{};
};

struct PreparedInput {
    std::vector<float> nchw;
    LetterboxTransform transform;
};

struct TargetSelection {
    std::size_t detection_index{};
    PointF aim_point;
    PointF predicted_point;
};

struct RuntimeStatus {
    bool running{};
    bool model_ready{};
    bool paused{};
    bool activation_held{};
    bool aiming{};
    int detection_count{};
    std::uint64_t inference_frames{};
    double capture_fps{};
    double inference_fps{};
    double inference_ms{};
    std::string model_name;
    std::string reason{"Stopped"};
    std::string error;
    int overlay_x{};
    int overlay_y{};
    std::uint64_t moves_sent{};
    std::uint64_t input_failures{};
    std::string mouse_backend;
    bool calibrating{};
    float calibration_progress{};
    double calibration_result{};
    bool calibration_finished{};
    std::string calibration_message;
    std::vector<Detection> detections;
    std::optional<TargetSelection> selected_target;
};

struct AimState {
    float delta_x{};
    float delta_y{};
};

[[nodiscard]] DetectionSettings normalize_settings(DetectionSettings settings) noexcept;
[[nodiscard]] PreparedInput preprocess_frame(const Frame& frame, int input_width, int input_height);
[[nodiscard]] std::vector<Detection> decode_yolo_output(
    std::span<const float> values,
    std::span<const std::int64_t> shape,
    const LetterboxTransform& transform,
    float confidence_threshold,
    float iou_threshold = 0.50F,
    std::size_t max_detections = 100,
    int class_count = -1);

class DetectionTracker {
public:
    [[nodiscard]] std::vector<Detection> update(std::vector<Detection> detections);
    void reset() noexcept;

private:
    struct Track {
        std::int64_t id{};
        int class_id{};
        Detection detection;
        double timestamp{};
    };

    std::vector<Track> tracks_;
    std::int64_t next_id_{1};
};

[[nodiscard]] std::optional<TargetSelection> select_target(
    const std::vector<Detection>& detections,
    int frame_width,
    int frame_height,
    const DetectionSettings& settings,
    std::optional<std::int64_t> locked_track_id = std::nullopt);

[[nodiscard]] PointF cursor_delta(
    const std::optional<TargetSelection>& target,
    int frame_width,
    int frame_height,
    const DetectionSettings& settings,
    bool activation_held,
    bool paused,
    AimState& state) noexcept;

[[nodiscard]] double estimate_counts_per_pixel(
    double sent_counts,
    double observed_shift_pixels,
    double previous = 0.0) noexcept;

// Refines the counts-per-pixel gain from one closed-loop step: `sent_counts`
// were sent while the target error was `error_before_px`, and the error is now
// `error_after_px`. Only movements that reduced the error update the estimate.
[[nodiscard]] double adapt_counts_per_pixel(
    double current_counts_per_pixel,
    double sent_counts,
    double error_before_px,
    double error_after_px) noexcept;

// Refines the counts-per-pixel gain from a window of held movement. `sent_x`/
// `sent_y` are the mouse counts sent and `progress_x`/`progress_y` the target
// error change (error before minus error after) in pixels. Works on both axes,
// needs at least three counts sent and ignores samples that did not move the
// target toward the cursor. Returns the gain unchanged for unusable samples.
[[nodiscard]] double adapt_counts_per_pixel_window(
    double current_counts_per_pixel,
    double sent_x,
    double sent_y,
    double progress_x,
    double progress_y) noexcept;

[[nodiscard]] std::string sanitize_process_name(const std::string& value);

// Reads the class count from an ONNX model's "names" metadata string, e.g.
// "{0: 'player', 1: 'head', ...}". Returns the highest class id plus one so
// non-contiguous class ids stay valid; -1 when no classes can be parsed.
[[nodiscard]] int model_class_count_from_names(const std::string& names) noexcept;

[[nodiscard]] DetectionSettings load_detection_settings(
    const std::filesystem::path& path,
    bool* loaded = nullptr);
[[nodiscard]] bool save_detection_settings_atomic(
    const std::filesystem::path& path,
    const DetectionSettings& settings,
    std::string* error = nullptr);

[[nodiscard]] std::string sanitize_profile_name(const std::string& name);
[[nodiscard]] std::vector<std::string> list_detection_profiles(const std::filesystem::path& directory);
[[nodiscard]] bool save_detection_profile(
    const std::filesystem::path& directory,
    const std::string& name,
    const DetectionSettings& settings,
    std::string* error = nullptr);
[[nodiscard]] std::optional<DetectionSettings> load_detection_profile(
    const std::filesystem::path& directory,
    const std::string& name,
    std::string* error = nullptr);
[[nodiscard]] bool rename_detection_profile(
    const std::filesystem::path& directory,
    const std::string& old_name,
    const std::string& new_name,
    std::string* error = nullptr);
[[nodiscard]] bool delete_detection_profile(
    const std::filesystem::path& directory,
    const std::string& name,
    std::string* error = nullptr);

[[nodiscard]] bool run_model_inference_smoke_test(
    const std::filesystem::path& model_path,
    std::string* error = nullptr) noexcept;

// Windows-only end-to-end self-test: loads real image frames through the ONNX
// model, checks detections feed target selection and cursor movement, captures
// the desktop, verifies the mouse output backends and runs the detection worker.
[[nodiscard]] bool run_windows_self_test(
    const std::filesystem::path& model_path,
    const std::filesystem::path& frames_directory,
    std::string* report = nullptr) noexcept;

class DetectionRuntime {
public:
    DetectionRuntime();
    ~DetectionRuntime();

    DetectionRuntime(const DetectionRuntime&) = delete;
    DetectionRuntime& operator=(const DetectionRuntime&) = delete;
    DetectionRuntime(DetectionRuntime&&) = delete;
    DetectionRuntime& operator=(DetectionRuntime&&) = delete;

    [[nodiscard]] bool start(
        const std::filesystem::path& model_path,
        DetectionSettings settings,
        std::string* error = nullptr);
    void stop() noexcept;
    void update_settings(DetectionSettings settings);
    void set_paused(bool paused) noexcept;
    void start_calibration() noexcept;
    void cancel_calibration() noexcept;
    [[nodiscard]] RuntimeStatus status() const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace aimtrainer
