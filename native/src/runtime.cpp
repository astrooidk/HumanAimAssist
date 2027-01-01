#include "runtime.hpp"

#include "core.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <type_traits>
#include <unordered_map>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace aimtrainer {
namespace {
using Clock = std::chrono::steady_clock;

constexpr float kLetterboxValue = 114.0F / 255.0F;
constexpr double kTrackRetentionSeconds = 0.35;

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

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

bool parse_bool(const std::string& value, bool fallback) {
    const auto normalized = lower(trim(value));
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
        const double parsed = std::stod(trim(value), &consumed);
        const auto normalized = trim(value);
        if (consumed != normalized.size() || !std::isfinite(parsed)) {
            return fallback;
        }
        if constexpr (std::is_integral_v<T>) {
            if (parsed < static_cast<double>(std::numeric_limits<T>::min()) ||
                parsed > static_cast<double>(std::numeric_limits<T>::max())) {
                return fallback;
            }
        }
        return static_cast<T>(parsed);
    } catch (const std::exception&) {
        return fallback;
    }
}

int parse_virtual_key(const std::string& value, int fallback) {
    const auto normalized = lower(trim(value));
    static const std::unordered_map<std::string, int> named_keys{
        {"leftmousebutton", 0x01}, {"left mouse", 0x01}, {"rightmousebutton", 0x02},
        {"right mouse", 0x02}, {"middlemousebutton", 0x04}, {"middle mouse", 0x04},
        {"x1mousebutton", 0x05}, {"x2mousebutton", 0x06}, {"backspace", 0x08},
        {"tab", 0x09}, {"enter", 0x0D}, {"shift", 0x10}, {"control", 0x11},
        {"ctrl", 0x11}, {"alt", 0x12}, {"pause", 0x13}, {"capslock", 0x14},
        {"escape", 0x1B}, {"esc", 0x1B}, {"space", 0x20}, {"pageup", 0x21},
        {"pagedown", 0x22}, {"end", 0x23}, {"home", 0x24}, {"left", 0x25},
        {"up", 0x26}, {"right", 0x27}, {"down", 0x28}, {"insert", 0x2D},
        {"delete", 0x2E}
    };
    if (const auto found = named_keys.find(normalized); found != named_keys.end()) {
        return found->second;
    }
    if (normalized.size() >= 2 && normalized.front() == 'f') {
        const int function_key = parse_number(normalized.substr(1), 0);
        if (function_key >= 1 && function_key <= 24) {
            return 0x70 + function_key - 1;
        }
    }
    if (normalized.size() == 1 && normalized.front() >= 'a' && normalized.front() <= 'z') {
        return static_cast<int>(std::toupper(static_cast<unsigned char>(normalized.front())));
    }
    if (normalized.size() == 1 && normalized.front() >= '0' && normalized.front() <= '9') {
        return static_cast<int>(normalized.front());
    }
    try {
        std::size_t consumed = 0;
        const int parsed = std::stoi(normalized, &consumed, 0);
        if (consumed == normalized.size() && parsed >= 1 && parsed <= 255) {
            return parsed;
        }
    } catch (const std::exception&) {
    }
    return fallback;
}

std::string virtual_key_text(int key) {
    if (key == 0x01) return "LeftMouseButton";
    if (key == 0x02) return "RightMouseButton";
    if (key == 0x04) return "MiddleMouseButton";
    if (key == 0x05) return "X1MouseButton";
    if (key == 0x06) return "X2MouseButton";
    if (key >= 0x70 && key <= 0x87) return "F" + std::to_string(key - 0x70 + 1);
    if (key >= 'A' && key <= 'Z') return std::string(1, static_cast<char>(key));
    if (key >= '0' && key <= '9') return std::string(1, static_cast<char>(key));
    std::ostringstream output;
    output << "0x" << std::hex << std::uppercase << key;
    return output.str();
}

std::unordered_map<std::string, std::string> read_ini(const std::filesystem::path& path, bool* loaded) {
    std::unordered_map<std::string, std::string> values;
    std::ifstream input(path);
    if (loaded != nullptr) {
        *loaded = static_cast<bool>(input);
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
        values[lower(trim(line.substr(0, separator)))] = trim(line.substr(separator + 1));
    }
    return values;
}

std::string get_value(const std::unordered_map<std::string, std::string>& values,
                      const std::string& key,
                      const std::string& fallback = {}) {
    const auto found = values.find(lower(key));
    return found == values.end() ? fallback : found->second;
}

void set_error(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
}

bool write_detection_settings(const std::filesystem::path& path,
                              const DetectionSettings& settings,
                              std::string* error) {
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
        output << "[model]\n"
               << "model_name = " << settings.model_name << "\n"
               << "confidence_percent = " << settings.confidence_percent << "\n\n"
               << "[capture]\n"
               << "region_width = " << settings.region_width << "\n"
               << "region_height = " << settings.region_height << "\n"
               << "region_offset_x = " << settings.region_offset_x << "\n"
               << "region_offset_y = " << settings.region_offset_y << "\n"
               << "capture_fps = " << settings.capture_fps << "\n\n"
               << "[assist]\n"
               << "aim_radius = " << settings.aim_radius << "\n"
               << "activation_key = " << virtual_key_text(settings.activation_key) << "\n"
               << "pause_key = " << virtual_key_text(settings.pause_key) << "\n"
               << "exit_key = " << virtual_key_text(settings.exit_key) << "\n"
               << std::fixed << std::setprecision(4)
               << "sensitivity = " << settings.sensitivity << "\n"
               << "smoothing = " << settings.smoothing << "\n"
               << "prediction_seconds = " << settings.prediction_seconds << "\n"
               << "body_point_offset = " << settings.body_point_offset << "\n"
               << "fov_degrees = " << settings.fov_degrees << "\n"
               << "mouse_dpi = " << settings.mouse_dpi << "\n"
               << "game_sensitivity = " << settings.game_sensitivity << "\n"
               << "calibration_enabled = " << (settings.calibration_enabled ? "true" : "false") << "\n"
               << "counts_per_pixel = " << settings.counts_per_pixel << "\n"
               << "auto_switch_profiles = " << (settings.auto_switch_profiles ? "true" : "false") << "\n"
               << "mouse_backend = " << settings.mouse_backend << "\n"
               << "game_process = " << settings.game_process << "\n"
               << "lock_target = " << (settings.lock_target ? "true" : "false") << "\n"
               << "include_training_targets = " << (settings.include_training_targets ? "true" : "false") << "\n"
               << "prefer_head_point = " << (settings.prefer_head_point ? "true" : "false") << "\n\n"
               << "[overlay]\n"
               << "show_overlay = " << (settings.show_overlay ? "true" : "false") << "\n"
               << "show_capture_border = " << (settings.show_capture_border ? "true" : "false") << "\n"
               << "show_boxes = " << (settings.show_boxes ? "true" : "false") << "\n"
               << "show_labels = " << (settings.show_labels ? "true" : "false") << "\n"
               << "show_confidence = " << (settings.show_confidence ? "true" : "false") << "\n"
               << "show_target_line = " << (settings.show_target_line ? "true" : "false") << "\n"
               << "show_prediction_line = " << (settings.show_prediction_line ? "true" : "false") << "\n"
               << "show_aim_radius = " << (settings.show_aim_radius ? "true" : "false") << "\n"
               << "show_crosshair = " << (settings.show_crosshair ? "true" : "false") << "\n"
               << "crosshair_size = " << settings.crosshair_size << "\n"
               << "crosshair_width = " << settings.crosshair_width << "\n"
               << "crosshair_period = " << settings.crosshair_period << "\n"
               << "crosshair_color = " << settings.crosshair_color << "\n"
               << "render_fps = " << settings.render_fps << "\n\n"
               << "[background]\n"
               << "background_image = " << settings.background_image << "\n"
               << "background_blur = " << settings.background_blur << "\n"
               << "background_brightness = " << settings.background_brightness << "\n"
               << "background_dim = " << settings.background_dim << "\n"
               << "background_zoom = " << settings.background_zoom << "\n\n"
               << "[interface]\n"
               << "ui_font = " << settings.ui_font << "\n"
               << "sidebar_open = " << (settings.sidebar_open ? "true" : "false") << '\n';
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
        std::filesystem::remove(temporary, fs_error);
        set_error(error, "Cannot replace settings file: " + fs_error.message());
        return false;
    }
#endif
    if (error != nullptr) {
        error->clear();
    }
    return true;
}

float intersection_over_union(const Detection& left, const Detection& right) noexcept {
    const float overlap_width = std::max(0.0F, std::min(left.right, right.right) - std::max(left.left, right.left));
    const float overlap_height = std::max(0.0F, std::min(left.bottom, right.bottom) - std::max(left.top, right.top));
    const float intersection = overlap_width * overlap_height;
    const float union_area = left.width() * left.height() + right.width() * right.height() - intersection;
    return union_area > 0.0F ? intersection / union_area : 0.0F;
}

float box_iou(const Detection& left, const Detection& right) noexcept {
    return intersection_over_union(left, right);
}

}  // namespace

bool Frame::valid() const noexcept {
    if (width <= 0 || height <= 0) {
        return false;
    }
    const auto pixel_count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    return pixel_count <= std::numeric_limits<std::size_t>::max() / 3U && bgr.size() == pixel_count * 3U;
}

PointF Detection::center() const noexcept {
    return {(left + right) * 0.5F, (top + bottom) * 0.5F};
}

DetectionSettings normalize_settings(DetectionSettings settings) noexcept {
    if (settings.model_name.empty() || settings.model_name.find_first_of("/\\") != std::string::npos ||
        settings.model_name.find("..") != std::string::npos) {
        settings.model_name = "sunxds_0.8.0.onnx";
    }
    settings.confidence_percent = std::clamp(settings.confidence_percent, 1, 99);
    settings.region_width = std::clamp(settings.region_width, 160, 1920);
    settings.region_height = std::clamp(settings.region_height, 160, 1080);
    settings.region_offset_x = std::clamp(settings.region_offset_x, -1920, 1920);
    settings.region_offset_y = std::clamp(settings.region_offset_y, -1080, 1080);
    settings.capture_fps = std::clamp(settings.capture_fps, 5, 240);
    settings.render_fps = std::clamp(settings.render_fps, 1, 240);
    settings.aim_radius = std::clamp(settings.aim_radius, 0, 1200);
    settings.activation_key = std::clamp(settings.activation_key, 1, 255);
    settings.pause_key = std::clamp(settings.pause_key, 1, 255);
    settings.exit_key = std::clamp(settings.exit_key, 1, 255);
    if (!std::isfinite(settings.sensitivity)) settings.sensitivity = 0.35;
    settings.sensitivity = std::clamp(settings.sensitivity, 0.01, 2.0);
    if (!std::isfinite(settings.smoothing)) settings.smoothing = 0.85;
    settings.smoothing = std::clamp(settings.smoothing, 0.05, 0.95);
    if (!std::isfinite(settings.prediction_seconds)) settings.prediction_seconds = 0.0;
    settings.prediction_seconds = std::clamp(settings.prediction_seconds, 0.0, 0.5);
    if (!std::isfinite(settings.body_point_offset)) settings.body_point_offset = 0.1;
    settings.body_point_offset = std::clamp(settings.body_point_offset, 0.0, 1.0);
    if (!std::isfinite(settings.fov_degrees)) settings.fov_degrees = 30.0;
    settings.fov_degrees = std::clamp(settings.fov_degrees, 5.0, 170.0);
    settings.mouse_dpi = std::clamp(settings.mouse_dpi, 100, 3200);
    if (!std::isfinite(settings.game_sensitivity)) settings.game_sensitivity = 1.0;
    settings.game_sensitivity = std::clamp(settings.game_sensitivity, 0.1, 10.0);
    if (!std::isfinite(settings.counts_per_pixel)) settings.counts_per_pixel = 0.0;
    settings.counts_per_pixel = std::clamp(settings.counts_per_pixel, 0.0, 50.0);
    settings.mouse_backend = std::clamp(settings.mouse_backend, 0, 2);
    settings.game_process = sanitize_process_name(settings.game_process);
    settings.crosshair_size = std::clamp(settings.crosshair_size, 3, 80);
    settings.crosshair_width = std::clamp(settings.crosshair_width, 1, 8);
    if (!std::isfinite(settings.crosshair_period)) settings.crosshair_period = 4.0;
    settings.crosshair_period = std::clamp(settings.crosshair_period, 0.0, 20.0);
    if (!valid_hex_color(settings.crosshair_color)) settings.crosshair_color = "#45c3ff";
    std::transform(settings.crosshair_color.begin(), settings.crosshair_color.end(),
                   settings.crosshair_color.begin(), [](unsigned char ch) {
                       return static_cast<char>(std::tolower(ch));
                   });
    if (!std::isfinite(settings.background_blur)) settings.background_blur = 0.0;
    settings.background_blur = std::clamp(settings.background_blur, 0.0, 30.0);
    if (!std::isfinite(settings.background_brightness)) settings.background_brightness = 1.0;
    settings.background_brightness = std::clamp(settings.background_brightness, 0.4, 1.4);
    if (!std::isfinite(settings.background_dim)) settings.background_dim = 0.0;
    settings.background_dim = std::clamp(settings.background_dim, 0.0, 0.8);
    if (!std::isfinite(settings.background_zoom)) settings.background_zoom = 1.0;
    settings.background_zoom = std::clamp(settings.background_zoom, 1.0, 1.6);
    if (settings.background_image.find_first_of("/\\") != std::string::npos ||
        settings.background_image.find("..") != std::string::npos) {
        settings.background_image.clear();
    }
    if (settings.ui_font.empty() || settings.ui_font.size() > 48 ||
        settings.ui_font.find_first_of("/\\") != std::string::npos || settings.ui_font.find("..") != std::string::npos) {
        settings.ui_font = "Poppins";
    }
    return settings;
}

PreparedInput preprocess_frame(const Frame& frame, int input_width, int input_height) {
    if (!frame.valid() || input_width <= 0 || input_height <= 0) {
        throw std::invalid_argument("Frame and model input dimensions must be valid.");
    }
    const auto input_pixels = static_cast<std::size_t>(input_width) * static_cast<std::size_t>(input_height);
    if (input_pixels > std::numeric_limits<std::size_t>::max() / 3U) {
        throw std::length_error("Model input is too large.");
    }

    const float scale = std::min(static_cast<float>(input_width) / static_cast<float>(frame.width),
                                 static_cast<float>(input_height) / static_cast<float>(frame.height));
    const int resized_width = std::clamp(static_cast<int>(std::lround(static_cast<float>(frame.width) * scale)), 1, input_width);
    const int resized_height = std::clamp(static_cast<int>(std::lround(static_cast<float>(frame.height) * scale)), 1, input_height);
    const float pad_x = static_cast<float>(input_width - resized_width) * 0.5F;
    const float pad_y = static_cast<float>(input_height - resized_height) * 0.5F;
    const int left = static_cast<int>(std::lround(pad_x - 0.1F));
    const int top = static_cast<int>(std::lround(pad_y - 0.1F));

    PreparedInput result;
    result.transform = {frame.width, frame.height, input_width, input_height, scale, pad_x, pad_y};
    result.nchw.assign(input_pixels * 3U, kLetterboxValue);

    const auto plane = input_pixels;
    for (int y = 0; y < resized_height; ++y) {
        const float source_y = (static_cast<float>(y) + 0.5F) / scale - 0.5F;
        const int y0 = std::clamp(static_cast<int>(std::floor(source_y)), 0, frame.height - 1);
        const int y1 = std::min(y0 + 1, frame.height - 1);
        const float fy = std::clamp(source_y - static_cast<float>(y0), 0.0F, 1.0F);
        const int output_y = top + y;
        if (output_y < 0 || output_y >= input_height) continue;
        for (int x = 0; x < resized_width; ++x) {
            const float source_x = (static_cast<float>(x) + 0.5F) / scale - 0.5F;
            const int x0 = std::clamp(static_cast<int>(std::floor(source_x)), 0, frame.width - 1);
            const int x1 = std::min(x0 + 1, frame.width - 1);
            const float fx = std::clamp(source_x - static_cast<float>(x0), 0.0F, 1.0F);
            const int output_x = left + x;
            if (output_x < 0 || output_x >= input_width) continue;

            const auto p00 = (static_cast<std::size_t>(y0) * static_cast<std::size_t>(frame.width) +
                              static_cast<std::size_t>(x0)) * 3U;
            const auto p01 = (static_cast<std::size_t>(y0) * static_cast<std::size_t>(frame.width) +
                              static_cast<std::size_t>(x1)) * 3U;
            const auto p10 = (static_cast<std::size_t>(y1) * static_cast<std::size_t>(frame.width) +
                              static_cast<std::size_t>(x0)) * 3U;
            const auto p11 = (static_cast<std::size_t>(y1) * static_cast<std::size_t>(frame.width) +
                              static_cast<std::size_t>(x1)) * 3U;
            for (std::size_t channel = 0; channel < 3U; ++channel) {
                const auto bgr_channel = 2U - channel;
                const float top_value = static_cast<float>(frame.bgr[p00 + bgr_channel]) * (1.0F - fx) +
                                        static_cast<float>(frame.bgr[p01 + bgr_channel]) * fx;
                const float bottom_value = static_cast<float>(frame.bgr[p10 + bgr_channel]) * (1.0F - fx) +
                                           static_cast<float>(frame.bgr[p11 + bgr_channel]) * fx;
                const float value = (top_value * (1.0F - fy) + bottom_value * fy) / 255.0F;
                result.nchw[channel * plane + static_cast<std::size_t>(output_y) * static_cast<std::size_t>(input_width) +
                            static_cast<std::size_t>(output_x)] = value;
            }
        }
    }
    return result;
}

std::vector<Detection> decode_yolo_output(std::span<const float> values,
                                          std::span<const std::int64_t> shape,
                                          const LetterboxTransform& transform,
                                          float confidence_threshold,
                                          float iou_threshold,
                                          std::size_t max_detections,
                                          int class_count) {
    if (!std::isfinite(confidence_threshold) || confidence_threshold < 0.0F || confidence_threshold > 1.0F ||
        !std::isfinite(iou_threshold) || iou_threshold < 0.0F || iou_threshold > 1.0F || max_detections == 0 ||
        !std::isfinite(transform.scale) || transform.scale <= 0.0F || transform.input_width <= 0 ||
        transform.input_height <= 0 || transform.source_width <= 0 || transform.source_height <= 0) {
        throw std::invalid_argument("Invalid YOLO decoding parameters.");
    }
    if (shape.size() < 2U || shape.size() > 3U) {
        throw std::invalid_argument("Expected a two-dimensional YOLO output, optionally with a batch dimension.");
    }
    std::size_t rows = 0;
    std::size_t columns = 0;
    if (shape.size() == 3U) {
        if (shape[0] != 1) throw std::invalid_argument("Only single-image YOLO inference output is supported.");
        rows = static_cast<std::size_t>(shape[1]);
        columns = static_cast<std::size_t>(shape[2]);
    } else {
        rows = static_cast<std::size_t>(shape[0]);
        columns = static_cast<std::size_t>(shape[1]);
    }
    if (rows == 0 || columns == 0 || rows > std::numeric_limits<std::size_t>::max() / columns ||
        rows * columns != values.size()) {
        throw std::invalid_argument("YOLO output dimensions do not match its tensor data.");
    }

    const bool end_to_end_rows = columns == 6U && rows <= 300U;
    if (!end_to_end_rows && rows <= 512U && rows < columns) {
        std::swap(rows, columns);
    }
    const bool end_to_end = columns == 6U && rows <= 300U;
    const bool has_objectness = !end_to_end && class_count > 0 && columns == static_cast<std::size_t>(class_count + 5);
    const std::size_t class_offset = has_objectness ? 5U : 4U;
    if (!end_to_end && columns <= class_offset) {
        throw std::invalid_argument("YOLO output has too few feature values.");
    }
    if (!end_to_end && class_count > 0 && columns != static_cast<std::size_t>(class_count + 4) && !has_objectness) {
        throw std::invalid_argument("YOLO output features do not match the model class metadata.");
    }

    const auto value_at = [&](std::size_t row, std::size_t column) {
        return rows == static_cast<std::size_t>(shape.size() == 3U ? shape[1] : shape[0])
            ? values[row * columns + column]
            : values[column * rows + row];
    };
    std::vector<Detection> candidates;
    candidates.reserve(std::min(rows, max_detections * 8U));
    for (std::size_t row = 0; row < rows; ++row) {
        Detection detection;
        float score = 0.0F;
        int class_id = -1;
        if (end_to_end) {
            detection.left = value_at(row, 0U);
            detection.top = value_at(row, 1U);
            detection.right = value_at(row, 2U);
            detection.bottom = value_at(row, 3U);
            score = value_at(row, 4U);
            const float raw_class = value_at(row, 5U);
            if (!std::isfinite(raw_class) || raw_class < 0.0F ||
                std::floor(raw_class) != raw_class || raw_class > static_cast<float>(std::numeric_limits<int>::max())) {
                continue;
            }
            class_id = static_cast<int>(raw_class);
        } else {
            const float center_x = value_at(row, 0U);
            const float center_y = value_at(row, 1U);
            const float width = value_at(row, 2U);
            const float height = value_at(row, 3U);
            const std::size_t first_class = class_offset;
            const std::size_t feature_count = columns - first_class;
            float best_class_score = -std::numeric_limits<float>::infinity();
            for (std::size_t class_index = 0; class_index < feature_count; ++class_index) {
                const float class_score = value_at(row, first_class + class_index);
                if (std::isfinite(class_score) && class_score > best_class_score) {
                    best_class_score = class_score;
                    class_id = static_cast<int>(class_index);
                }
            }
            score = best_class_score;
            if (has_objectness) score *= value_at(row, 4U);
            detection.left = center_x - width * 0.5F;
            detection.top = center_y - height * 0.5F;
            detection.right = center_x + width * 0.5F;
            detection.bottom = center_y + height * 0.5F;
            if (std::max({std::abs(detection.left), std::abs(detection.top),
                          std::abs(detection.right), std::abs(detection.bottom)}) <= 2.0F) {
                detection.left *= static_cast<float>(transform.input_width);
                detection.right *= static_cast<float>(transform.input_width);
                detection.top *= static_cast<float>(transform.input_height);
                detection.bottom *= static_cast<float>(transform.input_height);
            }
        }
        if (class_id < 0 || (class_count > 0 && class_id >= class_count) || !std::isfinite(score) ||
            score < confidence_threshold || score > 1.0F || !std::isfinite(detection.left) ||
            !std::isfinite(detection.top) || !std::isfinite(detection.right) || !std::isfinite(detection.bottom)) {
            continue;
        }
        detection.left = std::clamp((detection.left - transform.pad_x) / transform.scale,
                                    0.0F, static_cast<float>(transform.source_width));
        detection.right = std::clamp((detection.right - transform.pad_x) / transform.scale,
                                     0.0F, static_cast<float>(transform.source_width));
        detection.top = std::clamp((detection.top - transform.pad_y) / transform.scale,
                                   0.0F, static_cast<float>(transform.source_height));
        detection.bottom = std::clamp((detection.bottom - transform.pad_y) / transform.scale,
                                      0.0F, static_cast<float>(transform.source_height));
        if (detection.right <= detection.left || detection.bottom <= detection.top) continue;
        detection.confidence = score;
        detection.class_id = class_id;
        candidates.push_back(detection);
    }

    std::stable_sort(candidates.begin(), candidates.end(), [](const Detection& left, const Detection& right) {
        return left.confidence > right.confidence;
    });
    std::vector<Detection> kept;
    kept.reserve(std::min(max_detections, candidates.size()));
    for (const auto& candidate : candidates) {
        const bool suppressed = std::any_of(kept.begin(), kept.end(), [&](const Detection& previous) {
            return previous.class_id == candidate.class_id && box_iou(previous, candidate) > iou_threshold;
        });
        if (!suppressed) {
            kept.push_back(candidate);
            if (kept.size() >= max_detections) break;
        }
    }
    return kept;
}

std::vector<Detection> DetectionTracker::update(std::vector<Detection> detections) {
    const double now = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    std::vector<bool> matched(tracks_.size(), false);
    std::vector<Track> next_tracks;
    next_tracks.reserve(detections.size() + tracks_.size());

    for (auto& detection : detections) {
        std::optional<std::size_t> best_track;
        float best_score = -std::numeric_limits<float>::infinity();
        for (std::size_t index = 0; index < tracks_.size(); ++index) {
            const auto& track = tracks_[index];
            if (matched[index] || track.class_id != detection.class_id || now - track.timestamp > kTrackRetentionSeconds) {
                continue;
            }
            const auto old_center = track.detection.center();
            const auto new_center = detection.center();
            const float dx = new_center.x - old_center.x;
            const float dy = new_center.y - old_center.y;
            const float distance = std::sqrt(dx * dx + dy * dy);
            const float scale = std::max(24.0F, std::sqrt(std::max(1.0F, detection.width() * detection.height())));
            const float overlap = box_iou(track.detection, detection);
            if (overlap < 0.02F && distance > scale * 1.75F) continue;
            const float score = overlap - distance / (scale * 2.0F);
            if (score > best_score) {
                best_score = score;
                best_track = index;
            }
        }

        if (best_track) {
            const auto& previous = tracks_[*best_track];
            const double elapsed = std::max(1.0e-3, now - previous.timestamp);
            const auto old_center = previous.detection.center();
            const auto new_center = detection.center();
            detection.track_id = previous.id;
            detection.velocity_x = std::clamp(static_cast<float>((new_center.x - old_center.x) / elapsed), -5000.0F, 5000.0F);
            detection.velocity_y = std::clamp(static_cast<float>((new_center.y - old_center.y) / elapsed), -5000.0F, 5000.0F);
            matched[*best_track] = true;
        } else {
            detection.track_id = next_id_++;
            detection.velocity_x = 0.0F;
            detection.velocity_y = 0.0F;
        }
        next_tracks.push_back({detection.track_id, detection.class_id, detection, now});
    }

    for (std::size_t index = 0; index < tracks_.size(); ++index) {
        if (!matched[index] && now - tracks_[index].timestamp <= kTrackRetentionSeconds) {
            next_tracks.push_back(tracks_[index]);
        }
    }
    tracks_ = std::move(next_tracks);
    return detections;
}

void DetectionTracker::reset() noexcept {
    tracks_.clear();
    next_id_ = 1;
}

std::optional<TargetSelection> select_target(const std::vector<Detection>& detections,
                                             int frame_width,
                                             int frame_height,
                                             const DetectionSettings& unvalidated_settings,
                                             std::optional<std::int64_t> locked_track_id) {
    if (frame_width <= 0 || frame_height <= 0 || detections.empty()) return std::nullopt;
    const auto settings = normalize_settings(unvalidated_settings);
    const PointF center{static_cast<float>(frame_width) * 0.5F, static_cast<float>(frame_height) * 0.5F};
    const float radius_squared = settings.aim_radius > 0
        ? static_cast<float>(settings.aim_radius) * static_cast<float>(settings.aim_radius)
        : std::numeric_limits<float>::infinity();
    const float seconds = static_cast<float>(settings.prediction_seconds);

    std::vector<TargetSelection> candidates;
    candidates.reserve(detections.size());
    const auto collect = [&](bool accept_any_class) {
        for (std::size_t index = 0; index < detections.size(); ++index) {
            const auto& detection = detections[index];
            const bool is_head = detection.class_id == 1;
            const bool is_person = detection.class_id == 0;
            const bool is_training_target = detection.class_id == 5 || detection.class_id == 6;
            const bool allowed = accept_any_class || is_person ||
                                 (is_head && settings.prefer_head_point) ||
                                 (settings.include_training_targets && is_training_target);
            if (!allowed) continue;

            PointF aim_point = detection.center();
            if (is_person) {
                // Aim near the top of the body box, where the head is.
                aim_point.y = detection.top + static_cast<float>(settings.body_point_offset) * detection.height();
            }
            float distance_x = aim_point.x - center.x;
            float distance_y = aim_point.y - center.y;
            float distance_squared = distance_x * distance_x + distance_y * distance_y;
            if (distance_squared > radius_squared) continue;

            if (is_person && settings.prefer_head_point) {
                std::optional<std::size_t> closest_head;
                float closest_head_distance = std::numeric_limits<float>::infinity();
                for (std::size_t head_index = 0; head_index < detections.size(); ++head_index) {
                    const auto& head = detections[head_index];
                    if (head.class_id != 1) continue;
                    const auto head_center = head.center();
                    if (head_center.x < detection.left || head_center.x > detection.right ||
                        head_center.y < detection.top || head_center.y > detection.bottom) continue;
                    const float dx = head_center.x - center.x;
                    const float dy = head_center.y - center.y;
                    const float head_distance = dx * dx + dy * dy;
                    if (head_distance < closest_head_distance) {
                        closest_head_distance = head_distance;
                        closest_head = head_index;
                    }
                }
                if (closest_head) {
                    const auto& head = detections[*closest_head];
                    const PointF head_point = head.center();
                    const float hx = head_point.x - center.x;
                    const float hy = head_point.y - center.y;
                    if (hx * hx + hy * hy > radius_squared) continue;
                    candidates.push_back({*closest_head, head_point,
                        {head_point.x + head.velocity_x * seconds, head_point.y + head.velocity_y * seconds}});
                    continue;
                }
            }
            candidates.push_back({index, aim_point,
                {aim_point.x + detection.velocity_x * seconds, aim_point.y + detection.velocity_y * seconds}});
        }
    };
    collect(false);
    if (candidates.empty()) collect(true);
    if (candidates.empty()) return std::nullopt;

    const auto distance_to_center = [center](const TargetSelection& candidate) {
        const float dx = candidate.aim_point.x - center.x;
        const float dy = candidate.aim_point.y - center.y;
        return dx * dx + dy * dy;
    };
    if (settings.lock_target && locked_track_id) {
        const auto locked = std::find_if(candidates.begin(), candidates.end(), [&](const TargetSelection& candidate) {
            return candidate.detection_index < detections.size() &&
                   detections[candidate.detection_index].track_id == *locked_track_id;
        });
        if (locked != candidates.end()) return *locked;
    }
    return *std::min_element(candidates.begin(), candidates.end(), [&](const TargetSelection& left, const TargetSelection& right) {
        return distance_to_center(left) < distance_to_center(right);
    });
}

double estimate_counts_per_pixel(double sent_counts, double observed_shift_pixels, double previous) noexcept {
    if (!std::isfinite(sent_counts) || !std::isfinite(observed_shift_pixels) || sent_counts <= 0.0) return previous;
    const double shift = std::abs(observed_shift_pixels);
    if (!std::isfinite(shift) || shift < 1.0e-3) return previous;
    double estimate = sent_counts / shift;
    if (!std::isfinite(estimate) || estimate < 0.002 || estimate > 50.0) return previous;
    if (previous > 0.0 && std::isfinite(previous)) {
        estimate = (previous + estimate) * 0.5;
    }
    return std::clamp(estimate, 0.002, 50.0);
}

double adapt_counts_per_pixel(double current_counts_per_pixel,
                              double sent_counts,
                              double error_before_px,
                              double error_after_px) noexcept {
    if (!std::isfinite(current_counts_per_pixel) || current_counts_per_pixel <= 0.0) return current_counts_per_pixel;
    if (!std::isfinite(sent_counts) || !std::isfinite(error_before_px) || !std::isfinite(error_after_px)) {
        return current_counts_per_pixel;
    }
    if (std::abs(sent_counts) < 3.0 || std::abs(error_before_px) < 6.0) return current_counts_per_pixel;
    // Only learn from a step that moved the cursor toward the target.
    if ((sent_counts > 0.0) != (error_before_px > 0.0)) return current_counts_per_pixel;
    const double progress = error_before_px - error_after_px;
    if (progress * sent_counts <= 0.0) return current_counts_per_pixel;
    const double measured = std::abs(sent_counts / progress);
    if (!std::isfinite(measured) || measured <= 0.0) return current_counts_per_pixel;
    // Limit a single frame's change so a noisy detection cannot throw the loop.
    const double bounded = std::clamp(measured, current_counts_per_pixel * 0.2, current_counts_per_pixel * 5.0);
    const double blended = current_counts_per_pixel * 0.88 + bounded * 0.12;
    return std::clamp(blended, 0.002, 50.0);
}

double adapt_counts_per_pixel_window(double current_counts_per_pixel,
                                     double sent_x,
                                     double sent_y,
                                     double progress_x,
                                     double progress_y) noexcept {
    if (!std::isfinite(current_counts_per_pixel) || current_counts_per_pixel <= 0.0) {
        return current_counts_per_pixel;
    }
    if (!std::isfinite(sent_x) || !std::isfinite(sent_y) || !std::isfinite(progress_x) ||
        !std::isfinite(progress_y)) {
        return current_counts_per_pixel;
    }
    const double sent_squared = sent_x * sent_x + sent_y * sent_y;
    if (sent_squared < 9.0) return current_counts_per_pixel;
    if (std::hypot(progress_x, progress_y) < 1.5) return current_counts_per_pixel;
    const double dot = sent_x * progress_x + sent_y * progress_y;
    if (dot <= 0.0) return current_counts_per_pixel;
    const double measured = sent_squared / dot;
    if (!std::isfinite(measured) || measured <= 0.0) return current_counts_per_pixel;
    const double bounded = std::clamp(measured, current_counts_per_pixel * 0.25, current_counts_per_pixel * 8.0);
    const double blended = current_counts_per_pixel * 0.75 + bounded * 0.25;
    return std::clamp(blended, 0.002, 50.0);
}

int model_class_count_from_names(const std::string& names) noexcept {
    try {
        int entries = 0;
        int highest_id = -1;
        for (std::size_t index = 0; index < names.size();) {
            while (index < names.size() && !(names[index] >= '0' && names[index] <= '9')) ++index;
            if (index >= names.size()) break;
            long long id = 0;
            bool overflow = false;
            while (index < names.size() && names[index] >= '0' && names[index] <= '9') {
                id = id * 10 + (names[index] - '0');
                if (id > 1000000) overflow = true;
                ++index;
            }
            while (index < names.size() &&
                   (names[index] == ' ' || names[index] == '\t' || names[index] == '\'' || names[index] == '"')) {
                ++index;
            }
            if (index < names.size() && names[index] == ':') {
                ++entries;
                if (!overflow && id > highest_id) highest_id = static_cast<int>(id);
            }
            while (index < names.size() && names[index] != ',' && names[index] != '}') ++index;
            if (index < names.size()) ++index;
        }
        if (entries == 0) return -1;
        const long long span = static_cast<long long>(highest_id) + 1;
        if (highest_id >= 0 && span > 0 && span <= 4096) return static_cast<int>(span);
        return entries;
    } catch (...) {
        return -1;
    }
}

std::string sanitize_process_name(const std::string& value) {
    std::string text = trim(value);
    const auto slash = text.find_last_of("/\\");
    if (slash != std::string::npos) text = text.substr(slash + 1);
    std::string result;
    result.reserve(text.size());
    for (const char raw : text) {
        const auto ch = static_cast<unsigned char>(raw);
        if (ch < 32 || ch == '"' || ch == '\'') continue;
        if (ch == ' ' || ch == '\t') {
            if (!result.empty() && result.back() != ' ') result.push_back(' ');
            continue;
        }
        result.push_back(static_cast<char>(std::tolower(ch)));
    }
    while (!result.empty() && result.back() == ' ') result.pop_back();
    if (result.size() > 64) result.resize(64);
    return result;
}

PointF cursor_delta(const std::optional<TargetSelection>& target,
                    int frame_width,
                    int frame_height,
                    const DetectionSettings& unvalidated_settings,
                    bool activation_held,
                    bool paused,
                    AimState& state) noexcept {
    if (!activation_held || paused || !target || frame_width <= 0 || frame_height <= 0) {
        state = {};
        return {};
    }
    const auto settings = normalize_settings(unvalidated_settings);
    const float error_x = target->predicted_point.x - static_cast<float>(frame_width) * 0.5F;
    const float error_y = target->predicted_point.y - static_cast<float>(frame_height) * 0.5F;
    // Fraction of the remaining error converted per frame. Clamped so the
    // closed loop stays stable at any capture rate.
    const float strength = std::clamp(static_cast<float>(settings.sensitivity) * 2.0F, 0.02F, 1.0F);
    float desired_x = 0.0F;
    float desired_y = 0.0F;
    if (settings.calibration_enabled && settings.counts_per_pixel > 0.0) {
        const float counts_per_pixel = static_cast<float>(settings.counts_per_pixel);
        desired_x = error_x * counts_per_pixel * strength;
        desired_y = error_y * counts_per_pixel * strength;
    } else {
        // Angular error inside the captured field of view, converted to mouse
        // counts with the user's DPI and in-game sensitivity.
        const float counts_per_degree = static_cast<float>(settings.mouse_dpi) *
                                        static_cast<float>(settings.game_sensitivity) / 360.0F;
        desired_x = error_x * (static_cast<float>(settings.fov_degrees) / static_cast<float>(frame_width)) *
                    counts_per_degree * strength;
        desired_y = error_y * (static_cast<float>(settings.fov_degrees) / static_cast<float>(frame_height)) *
                    counts_per_degree * strength;
    }
    // Smoothing weights the fresh correction: 0.85 follows closely, low values glide.
    const float alpha = std::clamp(static_cast<float>(settings.smoothing), 0.05F, 0.95F);
    state.delta_x = state.delta_x * (1.0F - alpha) + desired_x * alpha;
    state.delta_y = state.delta_y * (1.0F - alpha) + desired_y * alpha;
    if (!std::isfinite(state.delta_x) || !std::isfinite(state.delta_y)) {
        state = {};
        return {};
    }
    return {state.delta_x, state.delta_y};
}

DetectionSettings load_detection_settings(const std::filesystem::path& path, bool* loaded) {
    const auto values = read_ini(path, loaded);
    DetectionSettings settings;
    settings.model_name = get_value(values, "model_name", settings.model_name);
    settings.confidence_percent = parse_number(get_value(values, "confidence_percent"), settings.confidence_percent);
    if (const auto old_confidence = values.find("ai_conf"); old_confidence != values.end()) {
        const double confidence = parse_number(old_confidence->second, 0.2);
        settings.confidence_percent = static_cast<int>(std::lround(confidence <= 1.0 ? confidence * 100.0 : confidence));
    }
    settings.region_width = parse_number(get_value(values, "region_width", get_value(values, "detection_window_width")), settings.region_width);
    settings.region_height = parse_number(get_value(values, "region_height", get_value(values, "detection_window_height")), settings.region_height);
    settings.region_offset_x = parse_number(get_value(values, "region_offset_x", get_value(values, "detection_window_x_offset")), settings.region_offset_x);
    settings.region_offset_y = parse_number(get_value(values, "region_offset_y", get_value(values, "detection_window_y_offset")), settings.region_offset_y);
    settings.capture_fps = parse_number(get_value(values, "capture_fps"), settings.capture_fps);
    settings.render_fps = parse_number(get_value(values, "render_fps", get_value(values, "overlay_fps")), settings.render_fps);
    settings.aim_radius = parse_number(get_value(values, "aim_radius"), settings.aim_radius);
    settings.activation_key = parse_virtual_key(get_value(values, "activation_key", get_value(values, "hotkey_targeting")), settings.activation_key);
    settings.pause_key = parse_virtual_key(get_value(values, "pause_key", get_value(values, "hotkey_pause")), settings.pause_key);
    settings.exit_key = parse_virtual_key(get_value(values, "exit_key", get_value(values, "hotkey_exit")), settings.exit_key);
    settings.sensitivity = parse_number(get_value(values, "sensitivity"), settings.sensitivity);
    if (values.contains("mouse_sensitivity") && !values.contains("sensitivity")) {
        const double mouse_sensitivity = parse_number(get_value(values, "mouse_sensitivity"), 1.0);
        if (mouse_sensitivity > 0.0) settings.sensitivity = 1.0 / mouse_sensitivity;
    }
    settings.smoothing = parse_number(get_value(values, "smoothing", get_value(values, "aim_smoothing")), settings.smoothing);
    settings.prediction_seconds = parse_number(get_value(values, "prediction_seconds", get_value(values, "prediction_interval")), settings.prediction_seconds);
    settings.body_point_offset = parse_number(get_value(values, "body_point_offset", get_value(values, "body_y_offset")), settings.body_point_offset);
    settings.fov_degrees = parse_number(get_value(values, "fov_degrees", get_value(values, "mouse_fov_width")), settings.fov_degrees);
    settings.mouse_dpi = parse_number(get_value(values, "mouse_dpi"), settings.mouse_dpi);
    settings.game_sensitivity = parse_number(get_value(values, "game_sensitivity", get_value(values, "mouse_sensitivity")), settings.game_sensitivity);
    settings.calibration_enabled = parse_bool(get_value(values, "calibration_enabled"), settings.calibration_enabled);
    settings.counts_per_pixel = parse_number(get_value(values, "counts_per_pixel"), settings.counts_per_pixel);
    settings.auto_switch_profiles = parse_bool(get_value(values, "auto_switch_profiles"), settings.auto_switch_profiles);
    settings.mouse_backend = parse_number(get_value(values, "mouse_backend"), settings.mouse_backend);
    settings.game_process = get_value(values, "game_process", settings.game_process);
    settings.lock_target = parse_bool(get_value(values, "lock_target", get_value(values, "mouse_lock_target")), settings.lock_target);
    settings.include_training_targets = parse_bool(get_value(values, "include_training_targets", get_value(values, "hideout_targets")), settings.include_training_targets);
    settings.prefer_head_point = parse_bool(get_value(values, "prefer_head_point"), settings.prefer_head_point);
    if (values.contains("disable_headshot")) settings.prefer_head_point = !parse_bool(get_value(values, "disable_headshot"), false);
    settings.show_overlay = parse_bool(get_value(values, "show_overlay"), settings.show_overlay);
    settings.show_capture_border = parse_bool(get_value(values, "show_capture_border", get_value(values, "overlay_show_borders")), settings.show_capture_border);
    settings.show_boxes = parse_bool(get_value(values, "show_boxes", get_value(values, "overlay_show_boxes")), settings.show_boxes);
    settings.show_labels = parse_bool(get_value(values, "show_labels", get_value(values, "overlay_show_labels")), settings.show_labels);
    settings.show_confidence = parse_bool(get_value(values, "show_confidence", get_value(values, "overlay_show_conf")), settings.show_confidence);
    settings.show_target_line = parse_bool(get_value(values, "show_target_line", get_value(values, "overlay_show_target_line")), settings.show_target_line);
    settings.show_prediction_line = parse_bool(get_value(values, "show_prediction_line", get_value(values, "overlay_show_target_prediction_line")), settings.show_prediction_line);
    settings.show_aim_radius = parse_bool(get_value(values, "show_aim_radius", get_value(values, "overlay_show_radius")), settings.show_aim_radius);
    settings.show_crosshair = parse_bool(get_value(values, "show_crosshair"), settings.show_crosshair);
    settings.crosshair_size = parse_number(get_value(values, "crosshair_size", get_value(values, "star_radius")), settings.crosshair_size);
    settings.crosshair_width = parse_number(get_value(values, "crosshair_width", get_value(values, "star_width")), settings.crosshair_width);
    settings.crosshair_period = parse_number(get_value(values, "crosshair_period", get_value(values, "star_speed")), settings.crosshair_period);
    settings.crosshair_color = get_value(values, "crosshair_color", get_value(values, "star_color", settings.crosshair_color));
    settings.background_image = get_value(values, "background_image", settings.background_image);
    settings.background_blur = parse_number(get_value(values, "background_blur"), settings.background_blur);
    settings.background_brightness = parse_number(get_value(values, "background_brightness"), settings.background_brightness);
    settings.background_dim = parse_number(get_value(values, "background_dim"), settings.background_dim);
    settings.background_zoom = parse_number(get_value(values, "background_zoom"), settings.background_zoom);
    settings.ui_font = get_value(values, "ui_font", settings.ui_font);
    settings.sidebar_open = parse_bool(get_value(values, "sidebar_open"), settings.sidebar_open);
    return normalize_settings(std::move(settings));
}

bool save_detection_settings_atomic(const std::filesystem::path& path,
                                    const DetectionSettings& settings,
                                    std::string* error) {
    return write_detection_settings(path, normalize_settings(settings), error);
}

std::vector<std::string> list_detection_profiles(const std::filesystem::path& directory) {
    return aimtrainer::list_profiles(directory);
}

bool save_detection_profile(const std::filesystem::path& directory,
                            const std::string& name,
                            const DetectionSettings& settings,
                            std::string* error) {
    const auto safe = sanitize_profile_name(name);
    if (safe.empty()) {
        set_error(error, "Use a profile name with up to 32 letters, numbers, spaces, hyphens or underscores.");
        return false;
    }
    return save_detection_settings_atomic(directory / (safe + ".ini"), settings, error);
}

std::optional<DetectionSettings> load_detection_profile(const std::filesystem::path& directory,
                                                        const std::string& name,
                                                        std::string* error) {
    const auto safe = sanitize_profile_name(name);
    if (safe.empty()) {
        set_error(error, "Invalid profile name.");
        return std::nullopt;
    }
    bool loaded = false;
    const auto settings = load_detection_settings(directory / (safe + ".ini"), &loaded);
    if (!loaded) {
        set_error(error, "Profile not found: " + safe);
        return std::nullopt;
    }
    if (error != nullptr) error->clear();
    return settings;
}

bool rename_detection_profile(const std::filesystem::path& directory,
                              const std::string& old_name,
                              const std::string& new_name,
                              std::string* error) {
    const auto old_safe = sanitize_profile_name(old_name);
    const auto new_safe = sanitize_profile_name(new_name);
    if (old_safe.empty() || new_safe.empty()) {
        set_error(error, "Invalid profile name.");
        return false;
    }
    std::error_code fs_error;
    const auto old_path = directory / (old_safe + ".ini");
    const auto new_path = directory / (new_safe + ".ini");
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

bool delete_detection_profile(const std::filesystem::path& directory,
                              const std::string& name,
                              std::string* error) {
    const auto safe = sanitize_profile_name(name);
    if (safe.empty()) {
        set_error(error, "Invalid profile name.");
        return false;
    }
    std::error_code fs_error;
    const bool removed = std::filesystem::remove(directory / (safe + ".ini"), fs_error);
    if (fs_error || !removed) {
        set_error(error, fs_error ? "Could not delete profile: " + fs_error.message()
                                  : "The selected profile does not exist.");
        return false;
    }
    if (error != nullptr) error->clear();
    return true;
}

}  // namespace aimtrainer
