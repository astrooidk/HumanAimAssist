#include "runtime.hpp"

#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
int checks = 0;

void check(bool condition, const char* message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

bool near(float left, float right, float tolerance = 1.0e-4F) {
    return std::abs(left - right) <= tolerance;
}
}  // namespace

int main() {
    using namespace aimtrainer;
    try {
        Frame frame;
        frame.width = 2;
        frame.height = 2;
        frame.bgr = {3, 2, 1, 6, 5, 4, 9, 8, 7, 12, 11, 10};
        const auto prepared = preprocess_frame(frame, 2, 2);
        check(prepared.nchw.size() == 12, "preprocessing creates RGB NCHW tensor");
        check(near(prepared.nchw[0], 1.0F / 255.0F), "BGR source is converted to RGB");
        check(near(prepared.nchw[4], 2.0F / 255.0F), "green channel stays in the middle plane");
        check(near(prepared.nchw[8], 3.0F / 255.0F), "blue channel is placed in the last plane");

        const LetterboxTransform transform{640, 480, 640, 640, 1.0F, 0.0F, 80.0F};
        const std::vector<float> end_to_end{280.0F, 180.0F, 360.0F, 300.0F, 0.9F, 0.0F};
        const std::vector<std::int64_t> end_to_end_shape{1, 6};
        const auto decoded = decode_yolo_output(end_to_end, end_to_end_shape, transform, 0.2F);
        check(decoded.size() == 1, "end-to-end YOLO row decodes");
        check(near(decoded.front().left, 280.0F) && near(decoded.front().top, 100.0F) &&
              near(decoded.front().right, 360.0F) && near(decoded.front().bottom, 220.0F),
              "letterbox padding is removed from output boxes");

        const std::vector<float> channel_major{
            320.0F, 100.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F,
            240.0F, 100.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F,
            40.0F, 20.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F,
            40.0F, 20.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F,
            0.9F, 0.8F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F
        };
        const std::vector<std::int64_t> channel_major_shape{1, 5, 7};
        const auto decoded_channel_major = decode_yolo_output(
            channel_major, channel_major_shape, transform, 0.2F, 0.5F, 100, 1);
        check(decoded_channel_major.size() == 2, "channel-major YOLO output is transposed and decoded");
        check(decoded_channel_major.front().class_id == 0, "class id is retained");
        check(near(decoded_channel_major.front().center().x, 320.0F), "decoded box center is preserved");

        Detection detection;
        detection.left = 380.0F;
        detection.top = 180.0F;
        detection.right = 420.0F;
        detection.bottom = 220.0F;
        detection.confidence = 0.9F;
        detection.class_id = 0;
        DetectionTracker tracker;
        const auto first_tracks = tracker.update({detection});
        const auto second_tracks = tracker.update({detection});
        check(first_tracks.front().track_id == second_tracks.front().track_id,
              "tracker preserves an id for a stable detection");

        DetectionSettings settings;
        settings.aim_radius = 180;
        settings.sensitivity = 0.5;
        settings.smoothing = 0.05;
        settings.body_point_offset = 0.0;
        const auto selection = select_target({detection}, 640, 480, settings);
        check(selection.has_value(), "eligible person detection is selected");
        check(near(selection->aim_point.y, 180.0F), "body aim point sits at the configured height from the top of the box");
        AimState aim_state;
        const auto gated = cursor_delta(selection, 640, 480, settings, false, false, aim_state);
        check(near(gated.x, 0.0F) && near(gated.y, 0.0F), "cursor movement is gated when activation is released");
        const auto active = cursor_delta(selection, 640, 480, settings, true, false, aim_state);
        check(active.x > 0.0F && active.y < 0.0F, "held activation moves toward the target");
        check(active.x < 5.0F && active.y > -5.0F, "movement is calibrated in mouse counts, not raw pixels");
        settings.show_overlay = false;
        AimState hidden_state;
        const auto hidden_overlay = cursor_delta(selection, 640, 480, settings, true, false, hidden_state);
        check(hidden_overlay.x > 0.0F && hidden_overlay.y < 0.0F, "hiding the overlay does not stop cursor movement");
        settings.show_overlay = true;
        const auto paused = cursor_delta(selection, 640, 480, settings, true, true, aim_state);
        check(near(paused.x, 0.0F) && near(paused.y, 0.0F), "pause interrupts cursor assistance");

        Detection head;
        head.left = 392.0F;
        head.top = 172.0F;
        head.right = 408.0F;
        head.bottom = 190.0F;
        head.confidence = 0.8F;
        head.class_id = 1;
        const auto head_selection = select_target({detection, head}, 640, 480, settings);
        check(head_selection.has_value() && near(head_selection->aim_point.x, 400.0F) &&
              near(head_selection->aim_point.y, 181.0F), "head detections are preferred as the aim point");

        DetectionSettings tuned;
        tuned.sensitivity = 0.5;
        tuned.smoothing = 0.05;
        tuned.body_point_offset = 0.0;
        tuned.calibration_enabled = true;
        tuned.counts_per_pixel = 0.5;
        AimState tuned_state;
        const auto tuned_move = cursor_delta(selection, 640, 480, tuned, true, false, tuned_state);
        check(near(tuned_move.x, 2.0F, 2.0e-3F) && near(tuned_move.y, -1.5F, 2.0e-3F),
              "calibrated gain converts pixel error to mouse counts");
        DetectionSettings uncalibrated = tuned;
        uncalibrated.calibration_enabled = false;
        AimState uncalibrated_state;
        const auto model_move = cursor_delta(selection, 640, 480, uncalibrated, true, false, uncalibrated_state);
        check(!near(model_move.x, tuned_move.x, 0.01F), "calibration changes the movement scale");
        check(near(static_cast<float>(estimate_counts_per_pixel(30.0, 60.0, 0.0)), 0.5F, 1.0e-4F),
              "counts per pixel is sent counts divided by observed shift");
        check(near(static_cast<float>(estimate_counts_per_pixel(30.0, -60.0, 0.0)), 0.5F, 1.0e-4F),
              "counts per pixel uses the shift magnitude");
        check(near(static_cast<float>(estimate_counts_per_pixel(30.0, 0.0, 0.25)), 0.25F, 1.0e-4F),
              "zero observed shift keeps the previous gain");
        check(near(static_cast<float>(estimate_counts_per_pixel(40.0, 40.0, 0.5)), 0.75F, 1.0e-4F),
              "calibration estimates blend with the previous value");
        check(near(static_cast<float>(adapt_counts_per_pixel(0.5, 20.0, 100.0, 60.0)), 0.5F, 1.0e-4F),
              "adaptive gain keeps a gain that already matches the observed response");
        check(std::abs(adapt_counts_per_pixel(0.5, 20.0, 100.0, 95.0) - 0.5F) > 0.05F,
              "adaptive gain rises when the target barely moves for the sent counts");
        check(near(static_cast<float>(adapt_counts_per_pixel(0.5, 20.0, 100.0, 130.0)), 0.5F, 1.0e-4F),
              "adaptive gain ignores movement that did not reduce the error");
        check(near(static_cast<float>(adapt_counts_per_pixel(0.5, 2.0, 100.0, 20.0)), 0.5F, 1.0e-4F),
              "adaptive gain ignores steps too small to measure");

        DetectionSettings wide;
        wide.aim_radius = 0;
        Detection ball;
        ball.left = 600.0F;
        ball.top = 100.0F;
        ball.right = 630.0F;
        ball.bottom = 130.0F;
        ball.confidence = 0.7F;
        ball.class_id = 6;
        const auto ball_selection = select_target({ball}, 640, 480, wide);
        check(ball_selection.has_value() && near(ball_selection->aim_point.x, 615.0F) &&
              near(ball_selection->aim_point.y, 115.0F),
              "a detected box of any class is selected when no player or head is present");
        DetectionSettings narrow;
        narrow.aim_radius = 40;
        Detection far_target = detection;
        far_target.left = 60.0F;
        far_target.right = 100.0F;
        far_target.top = 20.0F;
        far_target.bottom = 60.0F;
        check(!select_target({far_target}, 640, 480, narrow).has_value(),
              "aim radius still limits selection when set");
        check(select_target({far_target}, 640, 480, wide).has_value(),
              "aim radius zero accepts detections across the capture region");
        check(sanitize_process_name("C:\\Games\\CS2.EXE") == "cs2.exe",
              "process names are reduced to a lowercase exe name");

        const auto temp = std::filesystem::temp_directory_path() / "aimtrainer-runtime-tests";
        std::error_code file_error;
        std::filesystem::remove_all(temp, file_error);
        std::filesystem::create_directories(temp, file_error);
        check(!file_error, "temporary directory is available");
        settings.region_width = 640;
        settings.region_height = 480;
        settings.crosshair_color = "#b58aff";
        settings.auto_switch_profiles = true;
        settings.mouse_backend = 2;
        settings.calibration_enabled = true;
        settings.counts_per_pixel = 0.125;
        settings.game_process = "CS2.EXE";
        std::string error;
        const auto settings_path = temp / "assist.ini";
        check(save_detection_settings_atomic(settings_path, settings, &error), "assist settings save atomically");
        bool loaded = false;
        const auto roundtrip = load_detection_settings(settings_path, &loaded);
        check(loaded && roundtrip.region_width == 640 && roundtrip.crosshair_color == "#b58aff",
              "assist settings round-trip");
        check(roundtrip.auto_switch_profiles && roundtrip.mouse_backend == 2 && roundtrip.calibration_enabled &&
              near(static_cast<float>(roundtrip.counts_per_pixel), 0.125F, 1.0e-3F) &&
              roundtrip.game_process == "cs2.exe", "new assist settings round-trip");
        check(save_detection_profile(temp / "profiles", "Desktop", settings, &error), "assist profile saves");
        const auto profile = load_detection_profile(temp / "profiles", "Desktop", &error);
        check(profile && profile->sensitivity == settings.sensitivity, "assist profile loads");
        check(rename_detection_profile(temp / "profiles", "Desktop", "Quiet", &error), "assist profile renames");
        check(delete_detection_profile(temp / "profiles", "Quiet", &error), "assist profile deletes");
        std::filesystem::remove_all(temp, file_error);

        std::cout << "Passed " << checks << " detection runtime checks.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAILED after " << checks << " checks: " << error.what() << '\n';
        return 1;
    }
}
