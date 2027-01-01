#include "runtime.hpp"

#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

namespace aimtrainer {
namespace {
using Clock = std::chrono::steady_clock;

// Captures the configured screen region. Prefers DXGI Desktop Duplication so
// exclusive-fullscreen games are visible, and falls back to GDI BitBlt when
// duplication is unavailable (for example over a remote desktop session).
class DesktopCapture {
public:
    DesktopCapture(int width, int height, int offset_x, int offset_y)
        : width_(width), height_(height) {
        const int screen_width = GetSystemMetrics(SM_CXSCREEN);
        const int screen_height = GetSystemMetrics(SM_CYSCREEN);
        if (screen_width <= 0 || screen_height <= 0 || width_ > screen_width || height_ > screen_height) {
            throw std::runtime_error("The capture region must fit inside the primary display.");
        }
        left_ = std::clamp((screen_width - width_) / 2 + offset_x, 0, screen_width - width_);
        top_ = std::clamp((screen_height - height_) / 2 - offset_y, 0, screen_height - height_);
        if (!initialize_duplication()) {
            initialize_gdi();
        }
    }

    ~DesktopCapture() { release(); }

    DesktopCapture(const DesktopCapture&) = delete;
    DesktopCapture& operator=(const DesktopCapture&) = delete;

    [[nodiscard]] int left() const noexcept { return left_; }
    [[nodiscard]] int top() const noexcept { return top_; }
    [[nodiscard]] bool uses_duplication() const noexcept { return duplication_ != nullptr; }

    [[nodiscard]] Frame capture() {
        if (duplication_ != nullptr) {
            Frame frame;
            if (capture_duplication(frame)) return frame;
            if (initialize_duplication() && capture_duplication(frame)) return frame;
        }
        if (memory_dc_ == nullptr) initialize_gdi();
        return capture_gdi();
    }

private:
    bool initialize_duplication() noexcept {
        release_duplication();
        try {
            const int screen_width = GetSystemMetrics(SM_CXSCREEN);
            const int screen_height = GetSystemMetrics(SM_CYSCREEN);
            Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
            if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())))) return false;

            Microsoft::WRL::ComPtr<IDXGIAdapter1> chosen_adapter;
            Microsoft::WRL::ComPtr<IDXGIOutput> chosen_output;
            for (UINT adapter_index = 0; chosen_adapter == nullptr; ++adapter_index) {
                Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
                if (factory->EnumAdapters1(adapter_index, adapter.GetAddressOf()) == DXGI_ERROR_NOT_FOUND) break;
                for (UINT output_index = 0;; ++output_index) {
                    Microsoft::WRL::ComPtr<IDXGIOutput> output;
                    if (adapter->EnumOutputs(output_index, output.GetAddressOf()) == DXGI_ERROR_NOT_FOUND) break;
                    DXGI_OUTPUT_DESC description{};
                    if (FAILED(output->GetDesc(&description)) || description.AttachedToDesktop == FALSE) continue;
                    const RECT& bounds = description.DesktopCoordinates;
                    if (bounds.left <= 0 && bounds.top <= 0 && bounds.right >= screen_width &&
                        bounds.bottom >= screen_height) {
                        chosen_adapter = adapter;
                        chosen_output = output;
                        break;
                    }
                }
            }
            if (chosen_adapter == nullptr || chosen_output == nullptr) return false;

            D3D_FEATURE_LEVEL level{};
            if (FAILED(D3D11CreateDevice(chosen_adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                                         D3D11_SDK_VERSION, device_.GetAddressOf(), &level,
                                         context_.GetAddressOf()))) {
                return false;
            }
            Microsoft::WRL::ComPtr<IDXGIOutput1> output1;
            if (FAILED(chosen_output.As(&output1))) return false;
            if (FAILED(output1->DuplicateOutput(device_.Get(), duplication_.GetAddressOf()))) return false;

            D3D11_TEXTURE2D_DESC staging_description{};
            staging_description.Width = static_cast<UINT>(width_);
            staging_description.Height = static_cast<UINT>(height_);
            staging_description.MipLevels = 1;
            staging_description.ArraySize = 1;
            staging_description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            staging_description.SampleDesc.Count = 1;
            staging_description.Usage = D3D11_USAGE_STAGING;
            staging_description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device_->CreateTexture2D(&staging_description, nullptr, staging_.GetAddressOf()))) {
                release_duplication();
                return false;
            }
            return true;
        } catch (...) {
            release_duplication();
            return false;
        }
    }

    bool capture_duplication(Frame& frame) noexcept {
        if (duplication_ == nullptr || staging_ == nullptr || context_ == nullptr) return false;
        DXGI_OUTDUPL_FRAME_INFO info{};
        Microsoft::WRL::ComPtr<IDXGIResource> resource;
        const HRESULT acquired = duplication_->AcquireNextFrame(0, &info, resource.GetAddressOf());
        if (acquired == DXGI_ERROR_WAIT_TIMEOUT) {
            if (!cached_valid_) return false;
            frame = cached_frame_;
            return true;
        }
        if (FAILED(acquired)) {
            return false;
        }
        Microsoft::WRL::ComPtr<ID3D11Texture2D> desktop_texture;
        const HRESULT queried = resource.As(&desktop_texture);
        bool ok = false;
        if (SUCCEEDED(queried)) {
            D3D11_TEXTURE2D_DESC desktop_description{};
            desktop_texture->GetDesc(&desktop_description);
            if (desktop_description.Width >= static_cast<UINT>(left_ + width_) &&
                desktop_description.Height >= static_cast<UINT>(top_ + height_)) {
                const D3D11_BOX source_box{static_cast<UINT>(left_), static_cast<UINT>(top_), 0U,
                                           static_cast<UINT>(left_ + width_), static_cast<UINT>(top_ + height_), 1U};
                context_->CopySubresourceRegion(staging_.Get(), 0, 0, 0, 0, desktop_texture.Get(), 0, &source_box);
                D3D11_MAPPED_SUBRESOURCE mapped{};
                if (SUCCEEDED(context_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &mapped)) && mapped.pData != nullptr) {
                    frame.width = width_;
                    frame.height = height_;
                    frame.bgr.resize(static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_) * 3U);
                    const auto* source = static_cast<const std::uint8_t*>(mapped.pData);
                    for (int y = 0; y < height_; ++y) {
                        const std::uint8_t* row = source + static_cast<std::size_t>(y) * mapped.RowPitch;
                        std::uint8_t* destination = frame.bgr.data() + static_cast<std::size_t>(y) *
                                                    static_cast<std::size_t>(width_) * 3U;
                        for (int x = 0; x < width_; ++x) {
                            destination[x * 3] = row[x * 4];
                            destination[x * 3 + 1] = row[x * 4 + 1];
                            destination[x * 3 + 2] = row[x * 4 + 2];
                        }
                    }
                    context_->Unmap(staging_.Get(), 0);
                    ok = true;
                }
            }
        }
        duplication_->ReleaseFrame();
        if (ok) {
            cached_frame_ = frame;
            cached_valid_ = true;
        }
        return ok;
    }

    void initialize_gdi() {
        if (memory_dc_ != nullptr) return;
        screen_dc_ = GetDC(nullptr);
        if (screen_dc_ == nullptr) throw std::runtime_error("Could not access the desktop capture surface.");
        memory_dc_ = CreateCompatibleDC(screen_dc_);
        if (memory_dc_ == nullptr) {
            release();
            throw std::runtime_error("Could not create the desktop capture buffer.");
        }

        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width_;
        info.bmiHeader.biHeight = -height_;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* pixel_buffer = nullptr;
        bitmap_ = CreateDIBSection(screen_dc_, &info, DIB_RGB_COLORS, &pixel_buffer, nullptr, 0);
        pixels_ = static_cast<std::uint8_t*>(pixel_buffer);
        if (bitmap_ == nullptr || pixels_ == nullptr) {
            release();
            throw std::runtime_error("Could not allocate the desktop capture buffer.");
        }
        previous_object_ = SelectObject(memory_dc_, bitmap_);
        if (previous_object_ == nullptr || previous_object_ == HGDI_ERROR) {
            previous_object_ = nullptr;
            release();
            throw std::runtime_error("Could not select the desktop capture buffer.");
        }
    }

    [[nodiscard]] Frame capture_gdi() const {
        if (memory_dc_ == nullptr) throw std::runtime_error("The screen capture surface is not available.");
        HDC source = GetDC(nullptr);
        if (source == nullptr) throw std::runtime_error("Could not access the desktop for screen capture.");
        const BOOL copied = BitBlt(memory_dc_, 0, 0, width_, height_, source, left_, top_, SRCCOPY);
        ReleaseDC(nullptr, source);
        if (!copied) throw std::runtime_error("Windows could not capture the configured screen region.");

        Frame frame;
        frame.width = width_;
        frame.height = height_;
        frame.bgr.resize(static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_) * 3U);
        const auto pixel_count = static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_);
        for (std::size_t index = 0; index < pixel_count; ++index) {
            frame.bgr[index * 3U] = pixels_[index * 4U];
            frame.bgr[index * 3U + 1U] = pixels_[index * 4U + 1U];
            frame.bgr[index * 3U + 2U] = pixels_[index * 4U + 2U];
        }
        return frame;
    }

    void release_duplication() noexcept {
        staging_.Reset();
        duplication_.Reset();
        context_.Reset();
        device_.Reset();
        cached_valid_ = false;
    }

    void release() noexcept {
        release_duplication();
        if (memory_dc_ != nullptr && previous_object_ != nullptr) {
            SelectObject(memory_dc_, previous_object_);
            previous_object_ = nullptr;
        }
        if (bitmap_ != nullptr) {
            DeleteObject(bitmap_);
            bitmap_ = nullptr;
        }
        pixels_ = nullptr;
        if (memory_dc_ != nullptr) {
            DeleteDC(memory_dc_);
            memory_dc_ = nullptr;
        }
        if (screen_dc_ != nullptr) {
            ReleaseDC(nullptr, screen_dc_);
            screen_dc_ = nullptr;
        }
    }

    int width_{};
    int height_{};
    int left_{};
    int top_{};
    HDC screen_dc_{};
    HDC memory_dc_{};
    HBITMAP bitmap_{};
    HGDIOBJ previous_object_{};
    std::uint8_t* pixels_{};
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> duplication_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_;
    Frame cached_frame_;
    bool cached_valid_{};
};

int count_model_classes(const std::string& names) {
    int count = 0;
    for (std::size_t index = 0; index < names.size();) {
        while (index < names.size() && !(names[index] >= '0' && names[index] <= '9')) ++index;
        if (index == names.size()) break;
        while (index < names.size() && names[index] >= '0' && names[index] <= '9') ++index;
        while (index < names.size() && (names[index] == ' ' || names[index] == '\t' || names[index] == '\'' || names[index] == '"')) ++index;
        if (index < names.size() && names[index] == ':') ++count;
        while (index < names.size() && names[index] != ',' && names[index] != '}') ++index;
        if (index < names.size()) ++index;
    }
    return count;
}

class OnnxModel {
public:
    explicit OnnxModel(const std::filesystem::path& path)
        : environment_(ORT_LOGGING_LEVEL_WARNING, "AimTrainer"),
          memory_info_(Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault)) {
        Ort::SessionOptions options;
        options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        options.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
        options.SetInterOpNumThreads(1);
        options.SetIntraOpNumThreads(std::max(1, std::min(4, static_cast<int>(std::thread::hardware_concurrency()))));
        options.EnableCpuMemArena();
        options.EnableMemPattern();
        session_ = std::make_unique<Ort::Session>(environment_, path.c_str(), options);

        Ort::AllocatorWithDefaultOptions allocator;
        auto input_name = session_->GetInputNameAllocated(0, allocator);
        auto output_name = session_->GetOutputNameAllocated(0, allocator);
        input_name_ = input_name.get();
        output_name_ = output_name.get();
        const auto input_info = session_->GetInputTypeInfo(0).GetTensorTypeAndShapeInfo();
        const auto input_shape = input_info.GetShape();
        if (input_shape.size() != 4U || (input_shape[1] > 0 && input_shape[1] != 3)) {
            throw std::runtime_error("The ONNX model must accept a single RGB NCHW image.");
        }
        input_height_ = input_shape[2] > 0 ? static_cast<int>(input_shape[2]) : 640;
        input_width_ = input_shape[3] > 0 ? static_cast<int>(input_shape[3]) : 640;
        if (input_width_ <= 0 || input_height_ <= 0) {
            throw std::runtime_error("The ONNX model has invalid image input dimensions.");
        }

        const auto metadata = session_->GetModelMetadata();
        auto names = metadata.LookupCustomMetadataMapAllocated("names", allocator);
        if (names) class_count_ = count_model_classes(names.get());
    }

    [[nodiscard]] std::vector<Detection> infer(const Frame& frame, int confidence_percent) {
        const auto prepared = preprocess_frame(frame, input_width_, input_height_);
        const std::array<std::int64_t, 4> input_shape{1, 3, input_height_, input_width_};
        auto tensor = Ort::Value::CreateTensor<float>(memory_info_,
            const_cast<float*>(prepared.nchw.data()), prepared.nchw.size(),
            input_shape.data(), input_shape.size());
        const char* input_names[]{input_name_.c_str()};
        const char* output_names[]{output_name_.c_str()};
        const auto outputs = session_->Run(Ort::RunOptions{nullptr}, input_names, &tensor, 1,
                                           output_names, 1);
        if (outputs.empty() || !outputs.front().IsTensor()) {
            throw std::runtime_error("The ONNX model returned no tensor output.");
        }
        const auto tensor_info = outputs.front().GetTensorTypeAndShapeInfo();
        if (tensor_info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
            throw std::runtime_error("The ONNX model output must use 32-bit floating-point values.");
        }
        const auto shape = tensor_info.GetShape();
        const auto values = outputs.front().GetTensorData<float>();
        const auto count = tensor_info.GetElementCount();
        return decode_yolo_output(std::span<const float>(values, count), shape, prepared.transform,
                                  static_cast<float>(confidence_percent) / 100.0F,
                                  0.50F, 100U, class_count_);
    }

    [[nodiscard]] int input_width() const noexcept { return input_width_; }
    [[nodiscard]] int input_height() const noexcept { return input_height_; }
    [[nodiscard]] int class_count() const noexcept { return class_count_; }

private:
    Ort::Env environment_;
    Ort::MemoryInfo memory_info_;
    std::unique_ptr<Ort::Session> session_;
    std::string input_name_;
    std::string output_name_;
    int input_width_{640};
    int input_height_{640};
    int class_count_{-1};
};

}  // namespace

bool run_model_inference_smoke_test(const std::filesystem::path& model_path, std::string* error) noexcept {
    try {
        OnnxModel model(model_path);
        Frame frame;
        frame.width = model.input_width();
        frame.height = model.input_height();
        frame.bgr.assign(static_cast<std::size_t>(frame.width) * static_cast<std::size_t>(frame.height) * 3U, 0);
        static_cast<void>(model.infer(frame, 20));
        if (error != nullptr) error->clear();
        return true;
    } catch (const std::exception& exception) {
        if (error != nullptr) *error = exception.what();
        return false;
    } catch (...) {
        if (error != nullptr) *error = "The model inference smoke test failed for an unknown reason.";
        return false;
    }
}

class DetectionRuntime::Impl {
public:
    ~Impl() { stop(); }

    bool start(const std::filesystem::path& model_path,
               DetectionSettings initial_settings,
               std::string* error) {
        stop();
        std::error_code file_error;
        if (!std::filesystem::is_regular_file(model_path, file_error) || file_error) {
            const std::string message = "The ONNX model was not found: " + model_path.string();
            set_status_error(message);
            if (error != nullptr) *error = message;
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            settings_ = normalize_settings(std::move(initial_settings));
            paused_ = false;
            status_ = {};
            status_.running = true;
            status_.model_name = settings_.model_name;
            status_.reason = "Loading CPU ONNX model";
        }
        try {
            worker_ = std::jthread([this, path = model_path](std::stop_token stop_token) {
                run(stop_token, path);
            });
        } catch (const std::exception& exception) {
            const std::string message = std::string("Could not start the detection worker: ") + exception.what();
            set_status_error(message);
            if (error != nullptr) *error = message;
            return false;
        }
        if (error != nullptr) error->clear();
        return true;
    }

    void stop() noexcept {
        if (worker_.joinable()) {
            worker_.request_stop();
            worker_.join();
        }
        std::lock_guard<std::mutex> lock(mutex_);
        paused_ = false;
        status_.running = false;
        status_.paused = false;
        status_.aiming = false;
        status_.activation_held = false;
        if (status_.error.empty()) status_.reason = "Stopped";
    }

    void update_settings(DetectionSettings settings) {
        std::lock_guard<std::mutex> lock(mutex_);
        settings_ = normalize_settings(std::move(settings));
        status_.model_name = settings_.model_name;
    }

    void set_paused(bool paused) noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        paused_ = paused;
        status_.paused = paused_;
        status_.aiming = false;
        status_.reason = paused_ ? "Paused — press the pause key or Resume to continue" :
                                  "Resumed — hold the activation key to enable cursor assistance";
    }

    [[nodiscard]] RuntimeStatus status() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return status_;
    }

private:
    void set_status_error(const std::string& message) noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        paused_ = false;
        status_.running = false;
        status_.model_ready = false;
        status_.paused = false;
        status_.aiming = false;
        status_.activation_held = false;
        status_.error = message;
        status_.reason = "Could not start";
    }

    void update_status(const RuntimeStatus& status) {
        std::lock_guard<std::mutex> lock(mutex_);
        status_ = status;
    }

    void run(std::stop_token stop_token, const std::filesystem::path& model_path) noexcept {
        try {
            OnnxModel model(model_path);
            DetectionSettings settings;
            bool paused = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                settings = settings_;
                paused = paused_;
                status_.model_ready = true;
                status_.model_name = settings.model_name;
                status_.reason = "Model ready — waiting for the first screen frame";
            }

            std::unique_ptr<DesktopCapture> capture;
            int capture_width = 0;
            int capture_height = 0;
            int capture_offset_x = 0;
            int capture_offset_y = 0;
            DetectionTracker tracker;
            std::optional<std::int64_t> locked_track_id;
            AimState aim_state;
            double residual_x = 0.0;
            double residual_y = 0.0;
            bool pause_key_was_down = false;
            bool exit_key_was_down = false;
            auto last_frame_at = Clock::now();
            auto metrics_at = last_frame_at;
            std::uint64_t capture_frames = 0;
            std::uint64_t inference_frames = 0;
            std::uint64_t total_inference_frames = 0;
            double capture_fps = 0.0;
            double inference_fps = 0.0;

            while (!stop_token.stop_requested()) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    settings = settings_;
                    paused = paused_;
                }
                if ((GetAsyncKeyState(settings.pause_key) & 0x8000) != 0) {
                    if (!pause_key_was_down) {
                        paused = !paused;
                        {
                            std::lock_guard<std::mutex> lock(mutex_);
                            paused_ = paused;
                        }
                        tracker.reset();
                        locked_track_id.reset();
                        aim_state = {};
                        residual_x = 0.0;
                        residual_y = 0.0;
                    }
                    pause_key_was_down = true;
                } else {
                    pause_key_was_down = false;
                }
                if ((GetAsyncKeyState(settings.exit_key) & 0x8000) != 0) {
                    if (!exit_key_was_down) break;
                    exit_key_was_down = true;
                } else {
                    exit_key_was_down = false;
                }

                if (!capture || capture_width != settings.region_width || capture_height != settings.region_height ||
                    capture_offset_x != settings.region_offset_x || capture_offset_y != settings.region_offset_y) {
                    capture = std::make_unique<DesktopCapture>(settings.region_width, settings.region_height,
                                                               settings.region_offset_x, settings.region_offset_y);
                    capture_width = settings.region_width;
                    capture_height = settings.region_height;
                    capture_offset_x = settings.region_offset_x;
                    capture_offset_y = settings.region_offset_y;
                }

                const auto frame_start = Clock::now();
                const Frame frame = capture->capture();
                ++capture_frames;
                std::vector<Detection> detections;
                std::optional<TargetSelection> selected_target;
                double inference_ms = 0.0;
                if (!paused) {
                    const auto inference_start = Clock::now();
                    detections = model.infer(frame, settings.confidence_percent);
                    detections = tracker.update(std::move(detections));
                    inference_ms = std::chrono::duration<double, std::milli>(Clock::now() - inference_start).count();
                    ++inference_frames;
                    ++total_inference_frames;
                } else {
                    tracker.reset();
                    locked_track_id.reset();
                }

                bool pause_key_down = (GetAsyncKeyState(settings.pause_key) & 0x8000) != 0;
                if (pause_key_down && !pause_key_was_down) {
                    paused = !paused;
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        paused_ = paused;
                    }
                    tracker.reset();
                    locked_track_id.reset();
                    aim_state = {};
                    residual_x = 0.0;
                    residual_y = 0.0;
                }
                pause_key_was_down = pause_key_down;
                if ((GetAsyncKeyState(settings.exit_key) & 0x8000) != 0 && !exit_key_was_down) break;

                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    settings = settings_;
                    paused = paused_;
                }
                if (paused) {
                    selected_target.reset();
                    locked_track_id.reset();
                } else {
                    selected_target = select_target(detections, frame.width, frame.height, settings,
                                                    settings.lock_target ? locked_track_id : std::nullopt);
                    if (selected_target && selected_target->detection_index < detections.size()) {
                        const auto track_id = detections[selected_target->detection_index].track_id;
                        locked_track_id = settings.lock_target && track_id >= 0
                            ? std::optional<std::int64_t>(track_id) : std::nullopt;
                    } else {
                        locked_track_id.reset();
                    }
                }
                const bool activation_held = !stop_token.stop_requested() &&
                    (GetAsyncKeyState(settings.activation_key) & 0x8000) != 0;
                const auto movement = cursor_delta(selected_target, frame.width, frame.height,
                                                   settings, activation_held, paused, aim_state);
                if (!stop_token.stop_requested() && activation_held && !paused && selected_target) {
                    residual_x += movement.x;
                    residual_y += movement.y;
                    const int move_x = static_cast<int>(std::trunc(residual_x));
                    const int move_y = static_cast<int>(std::trunc(residual_y));
                    residual_x -= move_x;
                    residual_y -= move_y;
                    if (move_x != 0 || move_y != 0) {
                        INPUT input{};
                        input.type = INPUT_MOUSE;
                        input.mi.dx = move_x;
                        input.mi.dy = move_y;
                        input.mi.dwFlags = MOUSEEVENTF_MOVE;
                        if (SendInput(1, &input, sizeof(INPUT)) != 1) {
                            residual_x = 0.0;
                            residual_y = 0.0;
                        }
                    }
                } else {
                    residual_x = 0.0;
                    residual_y = 0.0;
                }

                const auto now = Clock::now();
                const double frame_seconds = std::chrono::duration<double>(now - last_frame_at).count();
                last_frame_at = now;
                if (frame_seconds > 0.0) inference_fps = inference_fps * 0.8 + (1.0 / frame_seconds) * 0.2;
                if (std::chrono::duration<double>(now - metrics_at).count() >= 1.0) {
                    const double metric_seconds = std::chrono::duration<double>(now - metrics_at).count();
                    capture_fps = static_cast<double>(capture_frames) / metric_seconds;
                    inference_fps = static_cast<double>(inference_frames) / metric_seconds;
                    capture_frames = 0;
                    inference_frames = 0;
                    metrics_at = now;
                }

                RuntimeStatus status;
                status.running = true;
                status.model_ready = true;
                status.paused = paused;
                status.activation_held = activation_held;
                status.aiming = activation_held && selected_target.has_value() && !paused;
                status.detection_count = static_cast<int>(detections.size());
                status.inference_frames = total_inference_frames;
                status.capture_fps = capture_fps;
                status.inference_fps = inference_fps;
                status.inference_ms = inference_ms;
                status.model_name = settings.model_name;
                status.overlay_x = capture->left();
                status.overlay_y = capture->top();
                status.detections = paused ? std::vector<Detection>{} : std::move(detections);
                status.selected_target = paused ? std::optional<TargetSelection>{} : selected_target;
                if (paused) {
                    status.reason = "Paused — cursor assistance is off; press the pause key or Resume to continue";
                    status.detection_count = 0;
                } else if (status.aiming) {
                    status.reason = "ASSIST ACTIVE — holding the target; release the activation key to stop";
                } else if (activation_held) {
                    status.reason = "Activation held — waiting for an eligible detection inside the aim radius";
                } else {
                    status.reason = "IDLE — hold the activation key to enable cursor assistance";
                }
                update_status(status);

                const auto frame_duration = std::chrono::duration<double>(Clock::now() - frame_start).count();
                const double target_interval = 1.0 / static_cast<double>(settings.capture_fps);
                const auto remaining = target_interval - frame_duration;
                if (remaining > 0.0) {
                    const auto sleep_deadline = Clock::now() + std::chrono::duration_cast<Clock::duration>(
                        std::chrono::duration<double>(remaining));
                    while (!stop_token.stop_requested() && Clock::now() < sleep_deadline) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    }
                }
            }
            std::lock_guard<std::mutex> lock(mutex_);
            paused_ = false;
            status_.running = false;
            status_.paused = false;
            status_.aiming = false;
            status_.activation_held = false;
            if (status_.error.empty()) status_.reason = "Stopped";
        } catch (const std::exception& exception) {
            set_status_error(std::string("Detection stopped: ") + exception.what());
        } catch (...) {
            set_status_error("Detection stopped after an unknown runtime error.");
        }
    }

    mutable std::mutex mutex_;
    DetectionSettings settings_;
    RuntimeStatus status_;
    bool paused_{};
    std::jthread worker_;
};

DetectionRuntime::DetectionRuntime() : impl_(std::make_unique<Impl>()) {}
DetectionRuntime::~DetectionRuntime() = default;

bool DetectionRuntime::start(const std::filesystem::path& model_path,
                             DetectionSettings settings,
                             std::string* error) {
    return impl_->start(model_path, std::move(settings), error);
}

void DetectionRuntime::stop() noexcept { impl_->stop(); }
void DetectionRuntime::update_settings(DetectionSettings settings) { impl_->update_settings(std::move(settings)); }
void DetectionRuntime::set_paused(bool paused) noexcept { impl_->set_paused(paused); }
RuntimeStatus DetectionRuntime::status() const { return impl_->status(); }

}  // namespace aimtrainer
