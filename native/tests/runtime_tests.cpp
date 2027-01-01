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

        const auto temp = std::filesystem::temp_directory_path() / "aimtrainer-runtime-tests";
        std::error_code file_error;
        std::filesystem::remove_all(temp, file_error);
        std::filesystem::create_directories(temp, file_error);
        check(!file_error, "temporary directory is available");
        settings.region_width = 640;
        settings.region_height = 480;
        settings.crosshair_color = "#b58aff";
        std::string error;
        const auto settings_path = temp / "assist.ini";
        check(save_detection_settings_atomic(settings_path, settings, &error), "assist settings save atomically");
        bool loaded = false;
        const auto roundtrip = load_detection_settings(settings_path, &loaded);
        check(loaded && roundtrip.region_width == 640 && roundtrip.crosshair_color == "#b58aff",
              "assist settings round-trip");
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
