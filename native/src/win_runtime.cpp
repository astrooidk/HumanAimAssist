#include "runtime.hpp"

#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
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
#include <winternl.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <hidusage.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <setupapi.h>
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

#pragma pack(push, 1)
struct TeensyHostPacket {
    std::uint16_t magic;
    std::uint8_t version;
    std::uint8_t command;
    std::uint8_t button_mask;
    std::int16_t dx;
    std::int16_t dy;
    std::int16_t wheel;
    std::int16_t wheel_h;
    std::uint32_t sequence;
    std::uint8_t reserved[47];
};
#pragma pack(pop)
static_assert(sizeof(TeensyHostPacket) == 64, "Teensy Raw HID host packet must be 64 bytes");

// Sends relative mouse movement to the game. Automatic mode prefers the Teensy
// Raw HID bridge (a separate hardware mouse, visible to every game) and falls
// back to the standard Windows mouse_event path used by the Python project.
class MouseOutput {
public:
    MouseOutput() = default;
    MouseOutput(const MouseOutput&) = delete;
    MouseOutput& operator=(const MouseOutput&) = delete;
    ~MouseOutput() { close_device(); }

    void configure(int backend) noexcept {
        backend = std::clamp(backend, 0, 2);
        if (backend != backend_) {
            backend_ = backend;
            if (backend_ != 0) close_device();
            last_search_ = Clock::time_point{};
        }
        if (backend_ == 0 && device_ == INVALID_HANDLE_VALUE &&
            Clock::now() - last_search_ >= std::chrono::seconds(2)) {
            last_search_ = Clock::now();
            open_device();
        }
    }

    void release() noexcept { close_device(); }

    [[nodiscard]] bool move(int dx, int dy) noexcept {
        if (dx == 0 && dy == 0) return true;
        if (backend_ == 0) {
            if (device_ != INVALID_HANDLE_VALUE && write_teensy(dx, dy)) {
                ++moves_;
                return true;
            }
            if (device_ == INVALID_HANDLE_VALUE &&
                Clock::now() - last_search_ >= std::chrono::seconds(2)) {
                last_search_ = Clock::now();
                open_device();
                if (device_ != INVALID_HANDLE_VALUE && write_teensy(dx, dy)) {
                    ++moves_;
                    return true;
                }
            }
            mouse_event(MOUSEEVENTF_MOVE, static_cast<DWORD>(dx), static_cast<DWORD>(dy), 0, 0);
            ++moves_;
            return true;
        }
        if (backend_ == 2) {
            INPUT input{};
            input.type = INPUT_MOUSE;
            input.mi.dx = dx;
            input.mi.dy = dy;
            input.mi.dwFlags = MOUSEEVENTF_MOVE;
            if (SendInput(1, &input, sizeof(INPUT)) != 1) return false;
            ++moves_;
            return true;
        }
        mouse_event(MOUSEEVENTF_MOVE, static_cast<DWORD>(dx), static_cast<DWORD>(dy), 0, 0);
        ++moves_;
        return true;
    }

    [[nodiscard]] std::uint64_t moves() const noexcept { return moves_; }

    [[nodiscard]] std::string name() const {
        if (backend_ == 2) return "Windows SendInput";
        if (backend_ == 0 && device_ != INVALID_HANDLE_VALUE) return "Teensy Raw HID";
        return "Windows mouse_event";
    }

private:
    void close_device() noexcept {
        if (device_ != INVALID_HANDLE_VALUE) {
            CloseHandle(device_);
            device_ = INVALID_HANDLE_VALUE;
        }
    }

    void open_device() noexcept {
        close_device();
        try {
            GUID hid_guid{};
            HidD_GetHidGuid(&hid_guid);
            HDEVINFO info = SetupDiGetClassDevsW(&hid_guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
            if (info == INVALID_HANDLE_VALUE) return;
            SP_DEVICE_INTERFACE_DATA interface_data{};
            interface_data.cbSize = sizeof(interface_data);
            for (DWORD index = 0; SetupDiEnumDeviceInterfaces(info, nullptr, &hid_guid, index, &interface_data); ++index) {
                DWORD needed = 0;
                SetupDiGetDeviceInterfaceDetailW(info, &interface_data, nullptr, 0, &needed, nullptr);
                if (needed == 0) continue;
                std::vector<std::uint8_t> buffer(needed);
                auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buffer.data());
                detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
                if (!SetupDiGetDeviceInterfaceDetailW(info, &interface_data, detail, needed, nullptr, nullptr)) continue;
                HANDLE handle = CreateFileW(detail->DevicePath, GENERIC_WRITE | GENERIC_READ,
                                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
                if (handle == INVALID_HANDLE_VALUE) continue;
                HIDD_ATTRIBUTES attributes{};
                attributes.Size = sizeof(attributes);
                bool match = false;
                if (HidD_GetAttributes(handle, &attributes)) {
                    // PJRC Teensy RawHID (0x0486) and the Serial+HID USB type (0x0487).
                    if (attributes.VendorID == 0x16C0 &&
                        (attributes.ProductID == 0x0486 || attributes.ProductID == 0x0487)) {
                        match = true;
                    }
                }
                if (!match) {
                    PHIDP_PREPARSED_DATA preparsed = nullptr;
                    if (HidD_GetPreparsedData(handle, &preparsed) && preparsed != nullptr) {
                        HIDP_CAPS caps{};
                        if (HidP_GetCaps(preparsed, &caps) == HIDP_STATUS_SUCCESS &&
                            caps.UsagePage == 0xFFAB && caps.Usage == 0x0200) {
                            match = true;
                        }
                        HidD_FreePreparsedData(preparsed);
                    }
                }
                if (match) {
                    device_ = handle;
                    sequence_ = 1;
                    break;
                }
                CloseHandle(handle);
            }
            SetupDiDestroyDeviceInfoList(info);
        } catch (...) {
            close_device();
        }
    }

    bool write_teensy(int dx, int dy) noexcept {
        if (device_ == INVALID_HANDLE_VALUE) return false;
        TeensyHostPacket packet{};
        packet.magic = 0x3448;
        packet.version = 1;
        packet.command = 1;  // COMMAND_MOVE
        packet.button_mask = 0;
        packet.dx = static_cast<std::int16_t>(std::clamp(dx, -32768, 32767));
        packet.dy = static_cast<std::int16_t>(std::clamp(dy, -32768, 32767));
        packet.sequence = sequence_++;
        std::uint8_t report[1 + sizeof(TeensyHostPacket)]{};
        report[0] = 0;  // HID report ID for devices without numbered reports
        std::memcpy(report + 1, &packet, sizeof(packet));
        DWORD written = 0;
        if (WriteFile(device_, report, static_cast<DWORD>(sizeof(report)), &written, nullptr) &&
            written == sizeof(report)) {
            return true;
        }
        written = 0;
        if (WriteFile(device_, &packet, static_cast<DWORD>(sizeof(packet)), &written, nullptr) &&
            written == sizeof(packet)) {
            return true;
        }
        close_device();
        return false;
    }

    int backend_{0};
    HANDLE device_{INVALID_HANDLE_VALUE};
    Clock::time_point last_search_{};
    std::uint32_t sequence_{1};
    std::uint64_t moves_{0};
};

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
            calibration_command_ = 0;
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

    void start_calibration() noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        calibration_command_ = 1;
    }

    void cancel_calibration() noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        calibration_command_ = 2;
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
        status_.calibrating = false;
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
            MouseOutput mouse_output;
            int configured_backend = -1;
            std::uint64_t input_failures = 0;
            bool calibration_active = false;
            int calibration_stage = 0;  // 0 waiting for a target, 1 probe sent, 2 settling
            int calibration_probes = 0;
            double calibration_sent = 0.0;
            double calibration_pending_sent = 0.0;
            double calibration_observed = 0.0;
            std::int64_t calibration_track = -1;
            float calibration_start_x = 0.0F;
            std::string calibration_message;
            double last_calibration_result = 0.0;
            bool calibration_finished = false;
            auto calibration_started_at = Clock::now();
            auto calibration_wait_until = Clock::now();
            double adaptive_gain = 0.0;
            std::int64_t adaptive_track = -1;
            float adaptive_prev_error_x = 0.0F;
            int adaptive_prev_move_x = 0;
            bool adaptive_pending = false;
            bool aiming_was_held = false;

            while (!stop_token.stop_requested()) {
                int calibration_command = 0;
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    settings = settings_;
                    paused = paused_;
                    calibration_command = calibration_command_;
                    calibration_command_ = 0;
                }
                if (settings.mouse_backend != configured_backend) {
                    configured_backend = settings.mouse_backend;
                    mouse_output.configure(configured_backend);
                }
                if (calibration_command == 1 && !calibration_active) {
                    calibration_active = true;
                    calibration_stage = 0;
                    calibration_probes = 0;
                    calibration_sent = 0.0;
                    calibration_pending_sent = 0.0;
                    calibration_observed = 0.0;
                    calibration_track = -1;
                    last_calibration_result = 0.0;
                    calibration_finished = false;
                    calibration_message = "Hold the activation key while a target is visible";
                    calibration_started_at = Clock::now();
                } else if (calibration_command == 2 && calibration_active) {
                    calibration_active = false;
                    calibration_message = "Calibration cancelled";
                }
                if (calibration_active && (paused || stop_token.stop_requested())) {
                    calibration_active = false;
                    calibration_message = "Calibration stopped";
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

                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    settings = settings_;
                    paused = paused_;
                }
                const bool activation_held = !stop_token.stop_requested() &&
                    (GetAsyncKeyState(settings.activation_key) & 0x8000) != 0;
                if (paused) {
                    selected_target.reset();
                    locked_track_id.reset();
                } else {
                    // While the button is held the closest target is locked; between holds the
                    // nearest detection is shown but nothing is latched.
                    const std::optional<std::int64_t> locked = (settings.lock_target && activation_held)
                        ? locked_track_id : std::nullopt;
                    selected_target = select_target(detections, frame.width, frame.height, settings, locked);
                    if (selected_target && selected_target->detection_index < detections.size()) {
                        const auto track_id = detections[selected_target->detection_index].track_id;
                        locked_track_id = (settings.lock_target && activation_held && track_id >= 0)
                            ? std::optional<std::int64_t>(track_id) : std::nullopt;
                    } else {
                        locked_track_id.reset();
                    }
                }
                mouse_output.configure(settings.mouse_backend);
                if (calibration_active) {
                    const auto cal_now = Clock::now();
                    const double elapsed = std::chrono::duration<double>(cal_now - calibration_started_at).count();
                    if (calibration_stage == 0) {
                        if (activation_held && selected_target &&
                            selected_target->detection_index < detections.size()) {
                            calibration_track = detections[selected_target->detection_index].track_id;
                            calibration_start_x = selected_target->aim_point.x;
                            const int probe_counts = 24;
                            if (mouse_output.move(probe_counts, 0)) {
                                calibration_pending_sent = static_cast<double>(probe_counts);
                                calibration_stage = 1;
                                calibration_wait_until = cal_now + std::chrono::milliseconds(110);
                                calibration_message = "Measuring target movement";
                            } else {
                                ++input_failures;
                                calibration_message = "Windows refused synthetic mouse input";
                            }
                        } else if (!activation_held) {
                            calibration_message = "Hold the activation key while a target is visible";
                        }
                        if (calibration_active && elapsed > 20.0) {
                            calibration_active = false;
                            calibration_message = "Calibration timed out — no stable target was seen";
                        }
                    } else if (calibration_stage == 1) {
                        if (cal_now >= calibration_wait_until) calibration_stage = 2;
                    } else {
                        std::optional<float> moved_x;
                        for (const auto& detection : detections) {
                            if (calibration_track >= 0 && detection.track_id == calibration_track) {
                                moved_x = detection.center().x;
                                break;
                            }
                        }
                        if (!moved_x) {
                            calibration_pending_sent = 0.0;
                            calibration_stage = 0;
                            calibration_message = "Target lost — hold the activation key on a visible target";
                        } else {
                            const double shift = std::abs(static_cast<double>(calibration_start_x - *moved_x));
                            calibration_sent += calibration_pending_sent;
                            calibration_pending_sent = 0.0;
                            calibration_observed += shift;
                            ++calibration_probes;
                            if (calibration_probes >= 3) {
                                const double estimate = estimate_counts_per_pixel(calibration_sent, calibration_observed, 0.0);
                                calibration_active = false;
                                if (estimate > 0.0) {
                                    calibration_message = "Calibration complete";
                                    last_calibration_result = estimate;
                                    calibration_finished = true;
                                    calibration_probes = 3;
                                    {
                                        std::lock_guard<std::mutex> lock(mutex_);
                                        settings_.calibration_enabled = true;
                                        settings_.counts_per_pixel = estimate;
                                    }
                                    settings.calibration_enabled = true;
                                    settings.counts_per_pixel = estimate;
                                } else {
                                    calibration_message = "Calibration saw no consistent target movement — check the mouse output";
                                }
                            } else {
                                calibration_stage = 0;
                                calibration_message = "Hold steady — measuring (" + std::to_string(calibration_probes) + "/3)";
                            }
                        }
                        if (calibration_active && elapsed > 20.0) {
                            calibration_active = false;
                            calibration_message = "Calibration timed out — try again with the target in view";
                        }
                    }
                    residual_x = 0.0;
                    residual_y = 0.0;
                    aim_state = {};
                    aiming_was_held = false;
                    adaptive_pending = false;
                } else if (!stop_token.stop_requested() && activation_held && !paused && selected_target) {
                    const std::int64_t track_id = selected_target->detection_index < detections.size()
                        ? detections[selected_target->detection_index].track_id : -1;
                    const float error_x_now = selected_target->predicted_point.x -
                                              static_cast<float>(frame.width) * 0.5F;
                    if (!aiming_was_held || adaptive_track != track_id) {
                        // New hold or new target: seed the gain from the settings and forget old motion.
                        if (settings.calibration_enabled && settings.counts_per_pixel > 0.0) {
                            adaptive_gain = settings.counts_per_pixel;
                        } else {
                            const double deg_per_pixel = settings.fov_degrees /
                                                         static_cast<double>(std::max(1, frame.width));
                            adaptive_gain = deg_per_pixel *
                                (static_cast<double>(settings.mouse_dpi) * settings.game_sensitivity / 360.0);
                        }
                        adaptive_gain = std::clamp(adaptive_gain, 0.002, 50.0);
                        adaptive_track = track_id;
                        adaptive_pending = false;
                        residual_x = 0.0;
                        residual_y = 0.0;
                        aim_state = {};
                    } else if (adaptive_pending) {
                        adaptive_gain = adapt_counts_per_pixel(adaptive_gain,
                                                               static_cast<double>(adaptive_prev_move_x),
                                                               static_cast<double>(adaptive_prev_error_x),
                                                               static_cast<double>(error_x_now));
                        adaptive_pending = false;
                    }
                    aiming_was_held = true;
                    DetectionSettings effective = settings;
                    effective.calibration_enabled = true;
                    effective.counts_per_pixel = adaptive_gain;
                    const auto movement = cursor_delta(selected_target, frame.width, frame.height,
                                                       effective, activation_held, paused, aim_state);
                    residual_x += movement.x;
                    residual_y += movement.y;
                    const int move_x = static_cast<int>(std::trunc(residual_x));
                    const int move_y = static_cast<int>(std::trunc(residual_y));
                    if (move_x != 0 || move_y != 0) {
                        if (mouse_output.move(move_x, move_y)) {
                            residual_x -= move_x;
                            residual_y -= move_y;
                            adaptive_prev_error_x = error_x_now;
                            adaptive_prev_move_x = move_x;
                            adaptive_pending = move_x != 0;
                        } else {
                            ++input_failures;
                            residual_x = 0.0;
                            residual_y = 0.0;
                            adaptive_pending = false;
                        }
                    } else {
                        adaptive_pending = false;
                    }
                } else {
                    residual_x = 0.0;
                    residual_y = 0.0;
                    aim_state = {};
                    aiming_was_held = false;
                    adaptive_pending = false;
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
                status.aiming = !calibration_active && activation_held && selected_target.has_value() && !paused;
                status.calibrating = calibration_active;
                status.calibration_progress = calibration_active
                    ? static_cast<float>(std::clamp(static_cast<double>(calibration_probes) / 3.0, 0.0, 1.0))
                    : (calibration_finished ? 1.0F : 0.0F);
                status.calibration_message = calibration_message;
                status.calibration_result = last_calibration_result;
                status.calibration_finished = calibration_finished;
                status.moves_sent = mouse_output.moves();
                status.input_failures = input_failures;
                status.mouse_backend = mouse_output.name();
                status.detection_count = static_cast<int>(detections.size());
                status.inference_frames = total_inference_frames;
                status.capture_fps = capture_fps;
                status.inference_fps = inference_fps;
                status.inference_ms = inference_ms;
                status.model_name = settings.model_name;
                status.overlay_x = capture->left();
                status.overlay_y = capture->top();
                status.detections = paused ? std::vector<Detection>{} : std::move(detections);
                status.selected_target = paused || calibration_active
                    ? std::optional<TargetSelection>{} : selected_target;
                if (paused) {
                    status.reason = "Paused — cursor assistance is off; press the pause key or Resume to continue";
                    status.detection_count = 0;
                } else if (calibration_active) {
                    status.reason = calibration_message.empty()
                        ? std::string("Calibrating — hold the activation key on a visible target")
                        : calibration_message;
                } else if (status.aiming) {
                    if (input_failures > 0 && mouse_output.moves() == 0) {
                        status.reason = "Assistance active — Windows refused synthetic mouse input; try the Teensy bridge or run as administrator";
                    } else {
                        status.reason = "ASSIST ACTIVE — tracking the target; release the activation key to stop";
                    }
                } else if (activation_held) {
                    status.reason = "Activation held — waiting for a detection";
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
            mouse_output.release();
            std::lock_guard<std::mutex> lock(mutex_);
            paused_ = false;
            status_.running = false;
            status_.paused = false;
            status_.aiming = false;
            status_.activation_held = false;
            status_.calibrating = false;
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
    int calibration_command_{};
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
void DetectionRuntime::start_calibration() noexcept { impl_->start_calibration(); }
void DetectionRuntime::cancel_calibration() noexcept { impl_->cancel_calibration(); }
RuntimeStatus DetectionRuntime::status() const { return impl_->status(); }

}  // namespace aimtrainer
