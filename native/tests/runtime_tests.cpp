#include "runtime.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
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

        // ---- Model class metadata parsing
        check(model_class_count_from_names("{0: 'player', 1: 'head', 2: 'weapon'}") == 3,
              "class names with contiguous ids report their count");
        check(model_class_count_from_names("{0: 'player', 1: 'head', 10: 'smoke'}") == 11,
              "class names with a gap keep the highest class id selectable");
        check(model_class_count_from_names("{\"0\": \"player\", \"1\": \"head\"}") == 2,
              "JSON-style class names are parsed");
        check(model_class_count_from_names("person, head") == -1,
              "names without class ids are reported as unknown");
        check(model_class_count_from_names("") == -1, "empty class metadata is reported as unknown");

        // ---- Full YOLO output layout used by the bundled model: (1, 4 + classes, anchors)
        {
            constexpr int classes = 10;
            constexpr int anchors = 16;
            const int columns = 4 + classes;
            std::vector<float> output(static_cast<std::size_t>(columns) * anchors, 0.0F);
            auto set = [&](int feature, int anchor, float value) {
                output[static_cast<std::size_t>(feature) * anchors + anchor] = value;
            };
            set(0, 0, 340.0F); set(1, 0, 220.0F); set(2, 0, 40.0F); set(3, 0, 80.0F);
            set(4 + 0, 0, 0.9F);  // person, higher confidence
            set(0, 1, 341.0F); set(1, 1, 220.0F); set(2, 1, 40.0F); set(3, 1, 80.0F);
            set(4 + 0, 1, 0.7F);  // duplicate person, lower confidence
            set(0, 2, 340.0F); set(1, 2, 190.0F); set(2, 2, 16.0F); set(3, 2, 14.0F);
            set(4 + 1, 2, 0.8F);  // head
            const LetterboxTransform model_transform{320, 320, 640, 640, 2.0F, 0.0F, 0.0F};
            const std::vector<std::int64_t> shape{1, columns, anchors};
            const auto boxes = decode_yolo_output(output, shape, model_transform, 0.2F, 0.5F, 100, classes);
            check(boxes.size() == 2, "channel-major model output decodes and suppresses duplicate boxes");
            check(boxes.front().class_id == 0 && std::abs(boxes.front().confidence - 0.9F) < 1.0e-4F,
                  "highest-confidence detection is kept after NMS");
            check(near(boxes.front().center().x, 170.0F, 0.01F) && near(boxes.front().center().y, 110.0F, 0.01F),
                  "model-space boxes map back to capture-region pixels");
            check(boxes[1].class_id == 1, "other classes survive NMS alongside the person box");
            const auto high_conf = decode_yolo_output(output, shape, model_transform, 0.85F, 0.5F, 100, classes);
            check(high_conf.size() == 1 && high_conf.front().class_id == 0,
                  "confidence threshold filters lower-scoring boxes");
            constexpr int normalized_anchors = 10;
            std::vector<float> normalized(5 * normalized_anchors, 0.0F);
            auto set_normalized = [&](int feature, int anchor, float value) {
                normalized[static_cast<std::size_t>(feature) * normalized_anchors + anchor] = value;
            };
            set_normalized(0, 0, 0.5F); set_normalized(1, 0, 0.5F); set_normalized(2, 0, 0.1F);
            set_normalized(3, 0, 0.2F); set_normalized(4, 0, 0.9F);
            const std::vector<std::int64_t> normalized_shape{1, 5, normalized_anchors};
            const LetterboxTransform letterbox_transform{640, 480, 640, 640, 1.0F, 0.0F, 80.0F};
            const auto from_normalized = decode_yolo_output(normalized, normalized_shape, letterbox_transform, 0.2F,
                                                            0.5F, 100, 1);
            check(from_normalized.size() == 1 && near(from_normalized.front().center().x, 320.0F, 0.01F) &&
                  near(from_normalized.front().center().y, 240.0F, 0.01F),
                  "normalized model coordinates are scaled and letterbox padding is removed");
        }

        // ---- Tracker velocity feeds target prediction
        {
            auto make_box = [](float cx, float cy, float half_w, float half_h, int class_id = 0) {
                Detection d;
                d.left = cx - half_w;
                d.top = cy - half_h;
                d.right = cx + half_w;
                d.bottom = cy + half_h;
                d.confidence = 0.9F;
                d.class_id = class_id;
                return d;
            };
            DetectionTracker moving_tracker;
            auto first = moving_tracker.update({make_box(300.0F, 240.0F, 20.0F, 40.0F)});
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            auto second = moving_tracker.update({make_box(320.0F, 240.0F, 20.0F, 40.0F)});
            check(first.front().track_id == second.front().track_id, "moving detection keeps its track id");
            check(second.front().velocity_x > 0.0F, "tracker measures a rightward target velocity");
            DetectionSettings predict_on;
            predict_on.prediction_seconds = 0.1;
            predict_on.lock_target = false;
            const auto predicted = select_target(second, 640, 480, predict_on);
            check(predicted.has_value() && predicted->predicted_point.x > predicted->aim_point.x,
                  "prediction leads the aim point ahead of a moving target");
            DetectionSettings predict_off = predict_on;
            predict_off.prediction_seconds = 0.0;
            const auto unpredicted = select_target(second, 640, 480, predict_off);
            check(unpredicted.has_value() && near(unpredicted->predicted_point.x, unpredicted->aim_point.x),
                  "zero prediction keeps the predicted point on the target");

            // ---- Target lock
            Detection closer = make_box(350.0F, 240.0F, 20.0F, 40.0F);
            closer.track_id = 11;
            Detection farther = make_box(420.0F, 240.0F, 20.0F, 40.0F);
            farther.track_id = 22;
            DetectionSettings lock_settings;
            lock_settings.lock_target = true;
            lock_settings.aim_radius = 0;
            lock_settings.body_point_offset = 0.5;
            const auto nearest = select_target({closer, farther}, 640, 480, lock_settings);
            check(nearest.has_value() && nearest->detection_index == 0, "the closest target is selected without a lock");
            const auto held = select_target({closer, farther}, 640, 480, lock_settings, 22);
            check(held.has_value() && held->detection_index == 1, "a locked track stays selected when a closer target appears");
            const auto lost = select_target({closer, farther}, 640, 480, lock_settings, 99);
            check(lost.has_value() && lost->detection_index == 0, "a missing lock falls back to the closest target");
            DetectionSettings unlocked = lock_settings;
            unlocked.lock_target = false;
            const auto no_lock = select_target({closer, farther}, 640, 480, unlocked, 22);
            check(no_lock.has_value() && no_lock->detection_index == 0, "kept target locks are ignored when locking is off");
        }

        // ---- Windowed gain adaptation survives a badly scaled starting model
        {
            check(near(static_cast<float>(adapt_counts_per_pixel_window(0.2, 20.0, 0.0, 100.0, 0.0)), 0.2F, 1.0e-6F),
                  "windowed gain keeps a gain that matches the observed movement");
            check(adapt_counts_per_pixel_window(0.2, 20.0, 0.0, 5.0, 0.0) > 0.5,
                  "windowed gain rises when the target moves far less than the sent counts");
            check(near(static_cast<float>(adapt_counts_per_pixel_window(0.2, 1.0, 1.0, 5.0, 0.0)), 0.2F, 1.0e-6F),
                  "windowed gain ignores windows with fewer than three counts sent");
            check(near(static_cast<float>(adapt_counts_per_pixel_window(0.2, 20.0, 0.0, 0.4, 0.0)), 0.2F, 1.0e-6F),
                  "windowed gain ignores movement below detection noise");
            check(near(static_cast<float>(adapt_counts_per_pixel_window(0.2, 20.0, 0.0, -5.0, 0.0)), 0.2F, 1.0e-6F),
                  "windowed gain ignores samples that moved away from the target");
            check(adapt_counts_per_pixel_window(0.2, 0.0, -12.0, 0.0, -3.0) > 0.5,
                  "windowed gain adapts on the vertical axis");

            DetectionSettings auto_loop;
            auto_loop.sensitivity = 0.35;
            auto_loop.smoothing = 0.85;
            auto_loop.body_point_offset = 0.5;
            auto_loop.aim_radius = 0;
            auto_loop.lock_target = true;
            const double true_counts_per_pixel = 4.0;  // a game far off the geometric model
            double gain = 0.2;
            double error_x = 60.0;
            double residual = 0.0;
            double sent_window = 0.0;
            double window_start_error = error_x;
            int window_frames = 0;
            bool window_open = false;
            AimState auto_state;
            int auto_moves = 0;
            for (int frame = 0; frame < 600; ++frame) {
                DetectionSettings effective = auto_loop;
                effective.calibration_enabled = true;
                effective.counts_per_pixel = gain;
                Detection box;
                box.class_id = 0;
                box.track_id = 7;
                box.left = static_cast<float>(320.0 + error_x - 15.0);
                box.right = static_cast<float>(320.0 + error_x + 15.0);
                box.top = 225.0F;
                box.bottom = 255.0F;
                const auto selection = select_target({box}, 640, 480, effective, 7);
                check(selection.has_value(), "adaptive closed-loop keeps its target");
                if (window_open) {
                    ++window_frames;
                    if (window_frames >= 8 || std::abs(sent_window) >= 12.0) {
                        gain = adapt_counts_per_pixel_window(gain, sent_window, 0.0,
                                                             window_start_error - error_x, 0.0);
                        window_open = false;
                    }
                }
                if (!window_open) {
                    window_open = true;
                    window_start_error = error_x;
                    sent_window = 0.0;
                    window_frames = 0;
                }
                const auto movement = cursor_delta(selection, 640, 480, effective, true, false, auto_state);
                residual += movement.x;
                const int move_x = static_cast<int>(std::trunc(residual));
                if (move_x != 0) {
                    residual -= move_x;
                    error_x -= static_cast<double>(move_x) / true_counts_per_pixel;
                    sent_window += static_cast<double>(move_x);
                    ++auto_moves;
                }
            }
            check(auto_moves >= 10 && std::abs(error_x) < 3.0 && gain > 2.0 && gain < 8.0,
                  "adaptive gain converges when the game scale differs from the geometric model");
        }

        // ---- Closed-loop cursor movement from detections converges on the target
        {
            auto make_box = [](float cx, float cy, float half_w, float half_h) {
                Detection d;
                d.left = cx - half_w;
                d.top = cy - half_h;
                d.right = cx + half_w;
                d.bottom = cy + half_h;
                d.confidence = 0.9F;
                d.class_id = 0;
                d.track_id = 7;
                return d;
            };
            DetectionSettings loop;
            loop.sensitivity = 0.5;
            loop.smoothing = 0.85;
            loop.body_point_offset = 0.5;
            loop.calibration_enabled = true;
            loop.counts_per_pixel = 0.25;
            loop.aim_radius = 0;
            loop.lock_target = true;
            AimState state;
            double residual_x = 0.0;
            double residual_y = 0.0;
            double error_x = 110.0;
            double error_y = -80.0;
            int moved_frames = 0;
            bool moved_right = false;
            bool moved_up = false;
            for (int frame = 0; frame < 240; ++frame) {
                const Detection box = make_box(320.0F + static_cast<float>(error_x),
                                               240.0F + static_cast<float>(error_y), 20.0F, 40.0F);
                const auto selection_now = select_target({box}, 640, 480, loop, 7);
                check(selection_now.has_value(), "closed-loop target stays selected");
                const auto movement = cursor_delta(selection_now, 640, 480, loop, true, false, state);
                residual_x += movement.x;
                residual_y += movement.y;
                const int move_x = static_cast<int>(std::trunc(residual_x));
                const int move_y = static_cast<int>(std::trunc(residual_y));
                if (move_x != 0 || move_y != 0) {
                    residual_x -= move_x;
                    residual_y -= move_y;
                    error_x -= static_cast<double>(move_x) / loop.counts_per_pixel;
                    error_y -= static_cast<double>(move_y) / loop.counts_per_pixel;
                    ++moved_frames;
                    if (move_x > 0) moved_right = true;
                    if (move_y < 0) moved_up = true;
                }
            }
            check(moved_frames >= 5, "mouse movement is sent across frames while the key is held");
            check(moved_right && moved_up, "movement points toward the detected target on both axes");
            check(std::abs(error_x) < 5.0 && std::abs(error_y) < 5.0,
                  "closed-loop aim converges on the detected target from a detection box");
            check(std::abs(residual_x) < 1.0 && std::abs(residual_y) < 1.0,
                  "fractional mouse counts are kept in the residual between frames");

            DetectionSettings stronger = loop;
            stronger.sensitivity = 1.0;
            stronger.counts_per_pixel = 0.25;
            stronger.smoothing = 0.5;
            DetectionSettings weaker = stronger;
            weaker.sensitivity = 0.1;
            const Detection try_box = make_box(430.0F, 150.0F, 20.0F, 40.0F);
            const auto try_selection = select_target({try_box}, 640, 480, stronger, 7);
            AimState strong_state{};
            AimState weak_state{};
            const auto strong_move = cursor_delta(try_selection, 640, 480, stronger, true, false, strong_state);
            const auto weak_move = cursor_delta(try_selection, 640, 480, weaker, true, false, weak_state);
            check(std::abs(strong_move.x) > std::abs(weak_move.x),
                  "lock-on strength scales the generated movement");
            DetectionSettings smooth_low = stronger;
            smooth_low.smoothing = 0.1;
            AimState slow_state{};
            const auto slow_move = cursor_delta(try_selection, 640, 480, smooth_low, true, false, slow_state);
            check(std::abs(slow_move.x) < std::abs(strong_move.x),
                  "lower smoothing spreads the correction over more frames");
        }

        // ---- Every setting round-trips, including interface fields
        {
            DetectionSettings full = settings;
            full.confidence_percent = 37;
            full.region_width = 512;
            full.region_height = 288;
            full.region_offset_x = -120;
            full.region_offset_y = 45;
            full.capture_fps = 144;
            full.render_fps = 90;
            full.aim_radius = 210;
            full.activation_key = 0x02;
            full.pause_key = 0x72;
            full.exit_key = 0x1B;
            full.sensitivity = 0.62;
            full.smoothing = 0.72;
            full.prediction_seconds = 0.08;
            full.body_point_offset = 0.33;
            full.fov_degrees = 54.5;
            full.mouse_dpi = 1600;
            full.game_sensitivity = 1.35;
            full.calibration_enabled = true;
            full.counts_per_pixel = 0.3125;
            full.lock_target = false;
            full.include_training_targets = true;
            full.prefer_head_point = false;
            full.auto_switch_profiles = true;
            full.mouse_backend = 1;
            full.game_process = "Valorant.EXE";
            full.show_overlay = false;
            full.show_capture_border = true;
            full.show_boxes = false;
            full.show_target_line = false;
            full.show_prediction_line = true;
            full.show_aim_radius = false;
            full.show_crosshair = false;
            full.crosshair_size = 31;
            full.crosshair_width = 5;
            full.crosshair_period = 7.5;
            full.crosshair_color = "#65e6b4";
            full.background_blur = 12.0;
            full.background_brightness = 1.12;
            full.background_dim = 0.2;
            full.background_zoom = 1.25;
            full.ui_font = "Rajdhani";
            full.sidebar_open = false;
            const auto full_path = temp / "full.ini";
            check(save_detection_settings_atomic(full_path, full, &error), "every setting saves");
            bool full_loaded = false;
            const auto saved = load_detection_settings(full_path, &full_loaded);
            check(full_loaded, "every setting loads");
            check(saved.confidence_percent == 37 && saved.region_width == 512 && saved.region_height == 288 &&
                  saved.region_offset_x == -120 && saved.region_offset_y == 45 && saved.capture_fps == 144 &&
                  saved.render_fps == 90 && saved.aim_radius == 210 && saved.activation_key == 0x02 &&
                  saved.pause_key == 0x72 && saved.exit_key == 0x1B, "model, capture and assist settings round-trip");
            check(near(static_cast<float>(saved.sensitivity), 0.62F, 1.0e-3F) &&
                  near(static_cast<float>(saved.smoothing), 0.72F, 1.0e-3F) &&
                  near(static_cast<float>(saved.prediction_seconds), 0.08F, 1.0e-4F) &&
                  near(static_cast<float>(saved.body_point_offset), 0.33F, 1.0e-3F) &&
                  near(static_cast<float>(saved.fov_degrees), 54.5F, 1.0e-2F) &&
                  saved.mouse_dpi == 1600 && near(static_cast<float>(saved.game_sensitivity), 1.35F, 1.0e-3F) &&
                  saved.calibration_enabled && near(static_cast<float>(saved.counts_per_pixel), 0.3125F, 1.0e-3F),
                  "cursor response settings round-trip");
            check(!saved.lock_target && saved.include_training_targets && !saved.prefer_head_point &&
                  saved.auto_switch_profiles && saved.mouse_backend == 1 && saved.game_process == "valorant.exe",
                  "target selection settings round-trip");
            check(!saved.show_overlay && saved.show_capture_border && !saved.show_boxes &&
                  !saved.show_target_line && saved.show_prediction_line && !saved.show_aim_radius &&
                  !saved.show_crosshair && saved.crosshair_size == 31 && saved.crosshair_width == 5 &&
                  near(static_cast<float>(saved.crosshair_period), 7.5F, 1.0e-2F) && saved.crosshair_color == "#65e6b4",
                  "overlay and crosshair settings round-trip");
            check(near(static_cast<float>(saved.background_blur), 12.0F, 1.0e-3F) &&
                  near(static_cast<float>(saved.background_brightness), 1.12F, 1.0e-3F) &&
                  near(static_cast<float>(saved.background_dim), 0.2F, 1.0e-3F) &&
                  near(static_cast<float>(saved.background_zoom), 1.25F, 1.0e-3F),
                  "background settings round-trip");
            check(saved.ui_font == "Rajdhani" && !saved.sidebar_open, "interface settings round-trip");

            DetectionSettings wild;
            wild.confidence_percent = 500;
            wild.capture_fps = -10;
            wild.render_fps = 9999;
            wild.sensitivity = 99.0;
            wild.smoothing = 0.0;
            wild.prediction_seconds = 5.0;
            wild.body_point_offset = 2.0;
            wild.fov_degrees = 500.0;
            wild.mouse_dpi = 10;
            wild.game_sensitivity = 0.0;
            wild.counts_per_pixel = -4.0;
            wild.crosshair_size = 900;
            wild.crosshair_width = 0;
            wild.crosshair_period = 100.0;
            wild.crosshair_color = "bad";
            wild.background_blur = 999.0;
            wild.background_brightness = 9.0;
            wild.background_dim = -3.0;
            wild.background_zoom = 0.2;
            wild.ui_font = "../bad";
            const auto fixed = normalize_settings(wild);
            check(fixed.confidence_percent == 99 && fixed.capture_fps == 5 && fixed.render_fps == 240 &&
                  fixed.mouse_dpi == 100 && fixed.crosshair_size == 80 && fixed.crosshair_width == 1 &&
                  fixed.crosshair_color == "#45c3ff", "out-of-range integer settings clamp");
            check(std::abs(fixed.sensitivity - 2.0) < 1.0e-9 && std::abs(fixed.smoothing - 0.05) < 1.0e-9 &&
                  std::abs(fixed.prediction_seconds - 0.5) < 1.0e-9 &&
                  std::abs(fixed.body_point_offset - 1.0) < 1.0e-9 && std::abs(fixed.fov_degrees - 170.0) < 1.0e-9 &&
                  std::abs(fixed.game_sensitivity - 0.1) < 1.0e-9 && std::abs(fixed.counts_per_pixel) < 1.0e-9 &&
                  std::abs(fixed.crosshair_period - 20.0) < 1.0e-9, "out-of-range double settings clamp");
            check(std::abs(fixed.background_blur - 30.0) < 1.0e-9 &&
                  std::abs(fixed.background_brightness - 1.4) < 1.0e-9 &&
                  std::abs(fixed.background_dim) < 1.0e-9 && std::abs(fixed.background_zoom - 1.0) < 1.0e-9 &&
                  fixed.ui_font == "Poppins", "out-of-range interface settings clamp");

            DetectionSettings bound = full;
            bound.game_process = "CS2.EXE";
            check(save_detection_profile(temp / "profiles", "Bound", bound, &error), "bound profile saves");
            const auto bound_loaded = load_detection_profile(temp / "profiles", "Bound", &error);
            check(bound_loaded && bound_loaded->game_process == "cs2.exe" && bound_loaded->auto_switch_profiles &&
                  std::abs(bound_loaded->counts_per_pixel - 0.3125) < 1.0e-3 && bound_loaded->ui_font == "Rajdhani",
                  "a profile keeps its game binding and full settings");
        }

        // ---- Older configuration keys still migrate
        {
            const auto legacy_path = temp / "legacy.ini";
            {
                std::ofstream legacy(legacy_path, std::ios::trunc);
                legacy << "ai_conf = 0.45\n"
                       << "detection_window_width = 400\n"
                       << "detection_window_height = 300\n"
                       << "hotkey_targeting = RightMouseButton\n"
                       << "hotkey_pause = F3\n"
                       << "mouse_sensitivity = 0.5\n"
                       << "mouse_fov_width = 40\n";
            }
            bool legacy_loaded = false;
            const auto legacy = load_detection_settings(legacy_path, &legacy_loaded);
            check(legacy_loaded && legacy.confidence_percent == 45 && legacy.region_width == 400 &&
                  legacy.region_height == 300 && legacy.activation_key == 0x02 && legacy.pause_key == 0x72 &&
                  near(static_cast<float>(legacy.fov_degrees), 40.0F, 1.0e-3F),
                  "older configuration keys migrate into the new settings");
            check(std::abs(legacy.sensitivity - 2.0) < 1.0e-6 &&
                  std::abs(legacy.game_sensitivity - 0.5) < 1.0e-6,
                  "older mouse sensitivity maps onto the new movement settings");
        }
        std::filesystem::remove_all(temp, file_error);

        std::cout << "Passed " << checks << " detection runtime checks.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAILED after " << checks << " checks: " << error.what() << '\n';
        return 1;
    }
}
