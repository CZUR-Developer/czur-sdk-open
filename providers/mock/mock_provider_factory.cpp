// Copyright (c) 2026 CZUR Tech. All rights reserved.
// SPDX-License-Identifier: Apache-2.0

#include "mock_provider_factory.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <utility>
#include <vector>

#include "sdk_logger.h"
#include "sdk_ocr_language.h"
#include "sdk_runtime_paths.h"
#include "sdk_status_code.h"

namespace editor {
namespace sdk {
namespace mock {

namespace {

std::string MaskToken(const std::string& token) {
    if (token.empty()) {
        return "<empty>";
    }
    if (token.size() <= 16) {
        return token.substr(0, token.size() / 2) + "...(len=" + std::to_string(token.size()) + ")";
    }
    return token.substr(0, 8) + "..." + token.substr(token.size() - 6) +
           " (len=" + std::to_string(token.size()) + ")";
}

std::string BaseNameWithoutExtension(const std::string& path) {
    const std::string::size_type slash_pos = path.find_last_of("/\\");
    const std::string leaf = slash_pos == std::string::npos ? path : path.substr(slash_pos + 1);
    const std::string::size_type dot_pos = leaf.find_last_of('.');
    if (dot_pos == std::string::npos || dot_pos == 0) {
        return leaf.empty() ? "output" : leaf;
    }
    return leaf.substr(0, dot_pos);
}

std::string ExtensionForOcrFormat(const std::string& format) {
    return format.empty() ? "docx" : format;
}

std::string NormalizeMockImageFormat(std::string format) {
    for (std::string::iterator it = format.begin(); it != format.end(); ++it) {
        *it = static_cast<char>(std::tolower(static_cast<unsigned char>(*it)));
    }
    if (format == "jpeg" || format == "jfif") {
        return "jpg";
    }
    if (format == "tif") {
        return "tiff";
    }
    if (format == "bmp" || format == "jpg" || format == "png" || format == "tiff") {
        return format;
    }
    return "jpg";
}

void PushLe16(std::vector<uint8_t>* bytes, uint16_t value) {
    bytes->push_back(static_cast<uint8_t>(value & 0xff));
    bytes->push_back(static_cast<uint8_t>((value >> 8) & 0xff));
}

void PushLe32(std::vector<uint8_t>* bytes, uint32_t value) {
    bytes->push_back(static_cast<uint8_t>(value & 0xff));
    bytes->push_back(static_cast<uint8_t>((value >> 8) & 0xff));
    bytes->push_back(static_cast<uint8_t>((value >> 16) & 0xff));
    bytes->push_back(static_cast<uint8_t>((value >> 24) & 0xff));
}

struct MockRgb {
    uint8_t r;
    uint8_t g;
    uint8_t b;
};

void PaintRect(std::vector<MockRgb>* pixels,
               int width,
               int height,
               int x,
               int y,
               int rect_width,
               int rect_height,
               const MockRgb& color) {
    for (int row = y; row < y + rect_height; ++row) {
        if (row < 0 || row >= height) {
            continue;
        }
        for (int col = x; col < x + rect_width; ++col) {
            if (col < 0 || col >= width) {
                continue;
            }
            (*pixels)[static_cast<std::size_t>(row * width + col)] = color;
        }
    }
}

void PaintSevenSegmentDigit(std::vector<MockRgb>* pixels,
                            int width,
                            int height,
                            int x,
                            int y,
                            int scale,
                            int digit,
                            const MockRgb& color) {
    static const bool kSegments[10][7] = {
        {true, true, true, true, true, true, false},
        {false, true, true, false, false, false, false},
        {true, true, false, true, true, false, true},
        {true, true, true, true, false, false, true},
        {false, true, true, false, false, true, true},
        {true, false, true, true, false, true, true},
        {true, false, true, true, true, true, true},
        {true, true, true, false, false, false, false},
        {true, true, true, true, true, true, true},
        {true, true, true, true, false, true, true},
    };
    const int thickness = scale;
    const int digit_width = scale * 7;
    const int digit_height = scale * 12;
    const bool* seg = kSegments[digit % 10];
    if (seg[0]) PaintRect(pixels, width, height, x + thickness, y, digit_width - 2 * thickness, thickness, color);
    if (seg[1]) PaintRect(pixels, width, height, x + digit_width - thickness, y + thickness, thickness, digit_height / 2 - thickness, color);
    if (seg[2]) PaintRect(pixels, width, height, x + digit_width - thickness, y + digit_height / 2, thickness, digit_height / 2 - thickness, color);
    if (seg[3]) PaintRect(pixels, width, height, x + thickness, y + digit_height - thickness, digit_width - 2 * thickness, thickness, color);
    if (seg[4]) PaintRect(pixels, width, height, x, y + digit_height / 2, thickness, digit_height / 2 - thickness, color);
    if (seg[5]) PaintRect(pixels, width, height, x, y + thickness, thickness, digit_height / 2 - thickness, color);
    if (seg[6]) PaintRect(pixels, width, height, x + thickness, y + digit_height / 2 - thickness / 2, digit_width - 2 * thickness, thickness, color);
}

std::vector<uint8_t> MockTwainBmp(int page_number) {
    const int width = 320;
    const int height = 200;
    const int row_stride = ((width * 3 + 3) / 4) * 4;
    const uint32_t pixel_bytes = static_cast<uint32_t>(row_stride * height);
    const uint32_t file_bytes = 54 + pixel_bytes;
    std::vector<MockRgb> pixels(static_cast<std::size_t>(width * height));
    const MockRgb page_color = page_number % 2 == 0 ? MockRgb{36, 129, 196} : MockRgb{245, 127, 39};
    const MockRgb page_color_dark = page_number % 2 == 0 ? MockRgb{20, 78, 122} : MockRgb{160, 70, 20};
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            MockRgb color;
            color.r = static_cast<uint8_t>(240 - y / 4);
            color.g = static_cast<uint8_t>(245 - y / 5);
            color.b = static_cast<uint8_t>(250);
            if (((x / 24) + (y / 24)) % 2 == 0) {
                color.g = static_cast<uint8_t>(color.g - 18);
            }
            pixels[static_cast<std::size_t>(y * width + x)] = color;
        }
    }
    PaintRect(&pixels, width, height, 0, 0, width, 18, page_color);
    PaintRect(&pixels, width, height, 0, height - 18, width, 18, page_color_dark);
    PaintRect(&pixels, width, height, 26, 42, 268, 116, MockRgb{255, 255, 255});
    PaintRect(&pixels, width, height, 34, 50, 252, 100, MockRgb{232, 238, 246});
    PaintRect(&pixels, width, height, 48, 66, 66, 66, page_color);
    PaintRect(&pixels, width, height, 128, 68, 142, 12, MockRgb{80, 88, 98});
    PaintRect(&pixels, width, height, 128, 93, 120, 10, MockRgb{116, 124, 136});
    PaintRect(&pixels, width, height, 128, 116, 96, 10, MockRgb{148, 156, 168});
    // mock 图像需要肉眼可识别，页码用七段数码块绘制，避免依赖字体或图片库。
    PaintSevenSegmentDigit(&pixels, width, height, 66, 76, 5, page_number, MockRgb{255, 255, 255});

    std::vector<uint8_t> bytes;
    bytes.reserve(file_bytes);
    bytes.push_back('B');
    bytes.push_back('M');
    PushLe32(&bytes, file_bytes);
    PushLe16(&bytes, 0);
    PushLe16(&bytes, 0);
    PushLe32(&bytes, 54);
    PushLe32(&bytes, 40);
    PushLe32(&bytes, static_cast<uint32_t>(width));
    PushLe32(&bytes, static_cast<uint32_t>(height));
    PushLe16(&bytes, 1);
    PushLe16(&bytes, 24);
    PushLe32(&bytes, 0);
    PushLe32(&bytes, pixel_bytes);
    PushLe32(&bytes, 2835);
    PushLe32(&bytes, 2835);
    PushLe32(&bytes, 0);
    PushLe32(&bytes, 0);
    for (int y = height - 1; y >= 0; --y) {
        const std::size_t row_start = bytes.size();
        for (int x = 0; x < width; ++x) {
            const MockRgb& color = pixels[static_cast<std::size_t>(y * width + x)];
            bytes.push_back(color.b);
            bytes.push_back(color.g);
            bytes.push_back(color.r);
        }
        while (bytes.size() - row_start < static_cast<std::size_t>(row_stride)) {
            bytes.push_back(0);
        }
    }
    return bytes;
}

void CopyFile(const std::string& input_path, const std::string& output_path) {
    std::ifstream in(input_path.c_str(), std::ios::binary);
    std::ofstream out(output_path.c_str(), std::ios::binary);
    out << in.rdbuf();
}

class MockAuthProvider : public ISdkAuthProvider {
public:
    std::string ProviderName() const override { return "mock-auth-provider"; }

    AuthValidateResult ValidateToken(const AuthValidateRequest& request) override {
        AuthValidateResult result;
        SDK_OPEN_LOG_INFO("[mock_auth_provider] ValidateToken begin, token={}, now_ts={}",
                          MaskToken(request.token),
                          request.now_ts);
        if (request.token.empty()) {
            result.code = ToCode(SdkStatusCode::AuthRequired);
            result.message = "token required";
            SDK_OPEN_LOG_WARN("[mock_auth_provider] ValidateToken reject, code={}, message={}",
                              result.code,
                              result.message);
            return result;
        }
        if (request.token != "demo-token-42F8" && request.token != "mock-token") {
            result.code = ToCode(SdkStatusCode::TokenInvalid);
            result.message = "token invalid";
            SDK_OPEN_LOG_WARN("[mock_auth_provider] ValidateToken reject, code={}, message={}, note=mock provider only accepts demo-token-42F8/mock-token",
                              result.code,
                              result.message);
            return result;
        }
        result.auth_context.is_valid = true;
        result.auth_context.account_type = SdkAccountType::SvipPlus;
        result.auth_context.account_type_code = AccountTypeCode(SdkAccountType::SvipPlus);
        result.auth_context.auth_scene = "plugin";
        result.auth_context.license_mode = "offline_api_key";
        result.auth_context.entitlement_state = "offline_unlocked";
        result.auth_context.machine_code = "mock-machine-code";
        result.auth_context.device_scope.clear();
        SdkDeviceGrant first_device;
        first_device.vid = 4660;
        first_device.pid = 22136;
        result.auth_context.device_scope.push_back(first_device);
        SdkDeviceGrant second_device;
        second_device.vid = 4660;
        second_device.pid = 22137;
        result.auth_context.device_scope.push_back(second_device);
        result.auth_context.expires_at = 0;
        result.auth_context.capabilities = {
            "system.ping",
            "system.info",
            "system.capabilities",
            "auth.create_session",
            "auth.get_context",
            "auth.refresh_session",
            "auth.activate_offline",
            "auth.destroy_session",
            "device.list",
            "device.get",
            "device.open",
            "device.close",
            "device.switchTrueColorMode",
            "capture.take",
            "capture.get",
            "capture.session.get",
            "capture.set_turn_detect",
            "video.start",
            "video.stop",
            "video.set_format",
            "video.set_profile",
            "image.process",
            "image.process_page",
            "image.apply_color_mode",
            "image.enhance_capabilities",
            "image.enhance",
            "image.enhance_get",
            "image.enhance_cancel",
            "image.enhance_workflow_list",
            "image.enhance_workflow_get",
            "image.enhance_workflow_save",
            "image.enhance_workflow_delete",
            "ocr.recognize",
            "ocr.get",
            "ocr.cancel",
            "ocr.extract_text",
            "recognition.barcode_detect",
            "file.convert",
            "sane.status",
            "sane.list",
            "sane.watch_start",
            "sane.watch_stop",
            "sane.open",
            "sane.close",
            "sane.get_options",
            "sane.set_options",
            "sane.profile_list",
            "sane.profile_save",
            "sane.profile_apply",
            "sane.profile_delete",
            "sane.scan",
            "sane.scan_get",
            "sane.scan_cancel",
            "twain.status",
            "twain.list",
            "twain.watch_start",
            "twain.watch_stop",
            "twain.open",
            "twain.close",
            "twain.get_capabilities",
            "twain.set_capabilities",
            "twain.profile_list",
            "twain.profile_save",
            "twain.profile_apply",
            "twain.profile_delete",
            "twain.scan",
            "twain.scan_get",
            "twain.scan_cancel",
        };
        SDK_OPEN_LOG_INFO("[mock_auth_provider] ValidateToken success, account_type={}, auth_scene={}, device_scope_count={}",
                          ToAccountTypeString(result.auth_context.account_type),
                          result.auth_context.auth_scene,
                          result.auth_context.device_scope.size());
        return result;
    }

    AuthRefreshResult CreateSession(const AuthValidateRequest& request) override {
        AuthRefreshResult result;
        const AuthValidateResult validate = ValidateToken(request);
        if (!IsOkStatusCode(validate.code)) {
            result.code = validate.code;
            result.message = validate.message;
            return result;
        }
        result.session_token = "mock-session-token";
        result.expires_in = 7200;
        result.auth_context = validate.auth_context;
        return result;
    }

    AuthRefreshResult RefreshSession(const AuthRefreshRequest& request) override {
        AuthRefreshResult result;
        SessionValidateRequest validate_request;
        validate_request.session_token = request.session_token;
        validate_request.now_ts = request.now_ts;
        const SessionValidateResult validate = ValidateSession(validate_request);
        if (!IsOkStatusCode(validate.code)) {
            result.code = validate.code;
            result.message = validate.message;
            return result;
        }
        result.session_token = "mock-session-token";
        result.expires_in = 7200;
        result.auth_context = validate.auth_context;
        return result;
    }

    SessionValidateResult ValidateSession(const SessionValidateRequest& request) override {
        SessionValidateResult result;
        if (request.session_token != "mock-session-token") {
            result.code = ToCode(SdkStatusCode::SessionTokenInvalid);
            result.message = "session token invalid";
            return result;
        }
        AuthValidateRequest validate_request;
        validate_request.token = "mock-token";
        validate_request.now_ts = request.now_ts;
        const AuthValidateResult validate = ValidateToken(validate_request);
        result.auth_context = validate.auth_context;
        return result;
    }

    AuthContextResult GetAuthContext(const AuthLookupRequest& request) override {
        AuthContextResult result;
        SessionValidateRequest session_request;
        session_request.session_token = request.session_token;
        session_request.now_ts = request.now_ts;
        const SessionValidateResult session = ValidateSession(session_request);
        result.code = session.code;
        result.message = session.message;
        result.via_session = IsOkStatusCode(session.code);
        result.auth_context = session.auth_context;
        return result;
    }

    OfflineActivateResult ActivateOffline(const OfflineActivateRequest& request) override {
        OfflineActivateResult result;
        if (request.auth_code.empty()) {
            result.code = ToCode(SdkStatusCode::InvalidParams);
            result.message = "auth_code required";
            return result;
        }
        AuthValidateRequest validate_request;
        validate_request.token = request.token.empty() ? "mock-token" : request.token;
        validate_request.now_ts = request.now_ts;
        const AuthRefreshResult session = CreateSession(validate_request);
        result.code = session.code;
        result.message = session.message;
        result.activated = IsOkStatusCode(session.code);
        result.session_token = session.session_token;
        result.expires_in = session.expires_in;
        result.auth_context = session.auth_context;
        return result;
    }

    QuotaConsumeResult ConsumeQuota(const QuotaConsumeRequest& request) override {
        QuotaConsumeResult result;
        AuthValidateRequest validate_request;
        validate_request.token = request.token.empty() ? "mock-token" : request.token;
        validate_request.now_ts = request.now_ts;
        const AuthValidateResult validate = ValidateToken(validate_request);
        result.code = validate.code;
        result.message = validate.message;
        result.consumed = IsOkStatusCode(validate.code);
        result.bucket = request.capability;
        result.limit = 0;
        result.remaining = 0;
        result.auth_context = validate.auth_context;
        return result;
    }
};

class MockDeviceProvider : public ISdkDeviceProvider {
public:
    ~MockDeviceProvider() override {
        StopAllStreams();
    }

    std::string ProviderName() const override { return "mock-device-provider"; }
    std::vector<SdkDeviceDescriptor> ListDevices() const override {
        std::vector<SdkDeviceDescriptor> devices;
        SdkDeviceDescriptor first;
        first.device_id = "mock-device-01";
        first.model = "ET18 Pro";
        first.display_name = "CZUR ET18 Pro";
        first.vid = 4660;
        first.pid = 22136;
        first.status = "online";
        first.authorized = true;
        first.supports_video = true;
        first.image_transfer_protocol = true;
        first.true_color_mode = true;
        first.capture_output.target_size_supported = true;
        SdkOutputTargetSizeOption first_500;
        first_500.target_size = 500;
        first_500.width = 2592;
        first_500.height = 1944;
        first.capture_output.target_sizes.push_back(first_500);
        SdkOutputTargetSizeOption first_1600;
        first_1600.target_size = 1600;
        first_1600.width = 4608;
        first_1600.height = 3456;
        first_1600.is_device_default = true;
        first.capture_output.target_sizes.push_back(first_1600);
        devices.push_back(first);

        SdkDeviceDescriptor second;
        second.device_id = "mock-device-02";
        second.model = "Aura X";
        second.display_name = "CZUR Aura X";
        second.vid = 4660;
        second.pid = 22137;
        second.status = "online";
        second.authorized = true;
        second.supports_video = true;
        second.image_transfer_protocol = false;
        devices.push_back(second);
        {
            std::lock_guard<std::mutex> lock(mu_);
            for (std::vector<SdkDeviceDescriptor>::iterator it = devices.begin(); it != devices.end();) {
                if (removed_device_ids_.find(it->device_id) != removed_device_ids_.end()) {
                    it = devices.erase(it);
                } else {
                    ++it;
                }
            }
        }
        return devices;
    }

    SdkDeviceOpenResult GetDevice(const SdkDeviceOpenRequest& request) override {
        SdkDeviceOpenResult result;
        const std::vector<SdkDeviceDescriptor> devices = ListDevices();
        for (std::vector<SdkDeviceDescriptor>::const_iterator it = devices.begin(); it != devices.end(); ++it) {
            if (it->device_id == request.device_id) {
                result.opened = IsOpened(request.device_id);
                result.device = *it;
                result.device.resolutions = DefaultResolutions();
                return result;
            }
        }
        result.code = ToCode(SdkStatusCode::DeviceNotFound);
        result.message = "device not found";
        return result;
    }

    bool IsDeviceRecentlyRemoved(const std::string& device_id) const override {
        std::lock_guard<std::mutex> lock(mu_);
        return removed_device_ids_.find(device_id) != removed_device_ids_.end();
    }

    SdkDeviceOpenResult OpenDevice(const SdkDeviceOpenRequest& request) override {
        SdkDeviceOpenResult result;
        result = GetDevice(request);
        if (!IsOkStatusCode(result.code)) {
            return result;
        }
        {
            std::lock_guard<std::mutex> lock(mu_);
            removed_device_ids_.erase(request.device_id);
            opened_devices_[request.device_id] = PickResolution(request.width, request.height, request.fps);
        }
        result.opened = true;
        return result;
    }

    SdkDeviceCloseResult CloseDevice(const SdkDeviceCloseRequest& request) override {
        SdkDeviceCloseResult result;
        SdkDeviceOpenRequest get_request;
        get_request.device_id = request.device_id;
        const SdkDeviceOpenResult device_result = GetDevice(get_request);
        if (!IsOkStatusCode(device_result.code)) {
            if (!IsDeviceRecentlyRemoved(request.device_id)) {
                result.code = device_result.code;
                result.message = device_result.message;
                return result;
            }
            SdkVideoStopRequest stop_request;
            stop_request.device_id = request.device_id;
            StopVideo(stop_request);
            result.closed = true;
            result.message = "device already removed";
            return result;
        }

        SdkVideoStopRequest stop_request;
        stop_request.device_id = request.device_id;
        StopVideo(stop_request);
        {
            std::lock_guard<std::mutex> lock(mu_);
            result.was_opened = opened_devices_.erase(request.device_id) > 0;
            turn_detect_states_.erase(request.device_id);
        }
        result.closed = true;
        return result;
    }

    void CaptureStill(const SdkCaptureRequest& request, SdkCaptureCallback callback) override {
        SdkCaptureResult result;
        if (!IsOpened(request.device_id)) {
            result.code = ToCode(SdkStatusCode::DeviceNotOpen);
            result.message = "device not open";
            if (callback) {
                callback(result);
            }
            return;
        }
        const std::string output_dir = request.output_dir.empty() ? JoinPath(GetSdkOpenCaptureDir(), "mock") : request.output_dir;
        if (!EnsureDirectoryRecursive(output_dir)) {
            result.code = ToCode(SdkStatusCode::ProviderCallFailed);
            result.message = "failed to create capture output directory";
            if (callback) {
                callback(result);
            }
            return;
        }
        const std::string output_path = JoinPath(output_dir, "mock-original-" + request.device_id + ".jpg");
        WriteBytes(output_path, TinyJpeg());
        result.captured = true;
        result.content_type = request.include_base64 ? "image/base64" : "image/file";
        result.payload = request.include_base64 ? "c2RrX29wZW5fY2FwdHVyZV9wbGFjZWhvbGRlcg==" : "";
        result.output_path = output_path;
        result.original_path = output_path;
        result.width = 1;
        result.height = 1;
        result.size = TinyJpeg().size();
        if (callback) {
            callback(result);
        }
    }

    SdkVideoStartResult StartVideo(const SdkVideoStartRequest& request, SdkVideoFrameCallback callback) override {
        SdkVideoStartResult result;
        SdkVideoResolution resolution;
        JoinStoppedStream(request.device_id);
        {
            std::lock_guard<std::mutex> lock(mu_);
            const std::map<std::string, SdkVideoResolution>::const_iterator it = opened_devices_.find(request.device_id);
            if (it == opened_devices_.end()) {
                result.code = ToCode(SdkStatusCode::DeviceNotOpen);
                result.message = "device not open";
                return result;
            }
            resolution = PickResolution(request.width > 0 ? request.width : it->second.width,
                                        request.height > 0 ? request.height : it->second.height,
                                        request.fps > 0 ? request.fps : it->second.fps);
            if (streams_.find(request.device_id) != streams_.end()) {
                result.code = ToCode(SdkStatusCode::DeviceBusy);
                result.message = "device already streaming";
                return result;
            }
            std::shared_ptr<MockStreamState> state(new MockStreamState());
            state->running.store(true);
            state->emit_hardgrab_on_preview = MockHardGrabOnPreviewEnabled();
            state->emit_removed_on_preview = MockRemoveOnPreviewEnabled();
            state->emit_added_after_remove = MockAddAfterRemoveEnabled();
            state->thread = std::thread([this, request, resolution, callback, state]() {
                while (state->running.load()) {
                    SdkVideoFrame frame;
                    frame.device_id = request.device_id;
                    frame.stream_id = request.stream_id;
                    frame.frame_seq = state->frame_seq.fetch_add(1);
                    frame.timestamp_ms = NowMs();
                    frame.width = resolution.width;
                    frame.height = resolution.height;
                    frame.pixel_format = request.pixel_format == "bgr24" ? "bgr24" : "mjpeg";
                    frame.payload = frame.pixel_format == "bgr24"
                                        ? MakeBgrFrame(resolution.width, resolution.height, frame.frame_seq)
                                        : TinyJpeg();
                    if (callback) {
                        callback(frame);
                    }
                    PublishMockHardGrabIfReady(request.device_id, state.get(), frame.frame_seq);
                    PublishMockTurnDetectIfReady(request.device_id, frame.frame_seq);
                    if (PublishMockDeviceRemovedIfReady(request.device_id, state.get(), frame.frame_seq)) {
                        state->running.store(false);
                        break;
                    }
                    const int fps = resolution.fps > 0 ? resolution.fps : 15;
                    std::this_thread::sleep_for(std::chrono::milliseconds(1000 / fps));
                }
            });
            streams_[request.device_id] = state;
        }
        result.accepted = true;
        result.pixel_format = request.pixel_format == "bgr24" ? "bgr24" : "mjpeg";
        result.width = resolution.width;
        result.height = resolution.height;
        result.fps = resolution.fps;
        return result;
    }

    SdkVideoStopResult StopVideo(const SdkVideoStopRequest& request) override {
        SdkVideoStopResult result;
        std::shared_ptr<MockStreamState> state;
        {
            std::lock_guard<std::mutex> lock(mu_);
            const std::map<std::string, std::shared_ptr<MockStreamState>>::iterator it = streams_.find(request.device_id);
            if (it != streams_.end()) {
                state = it->second;
                streams_.erase(it);
            }
        }
        if (state) {
            state->running.store(false);
            if (state->thread.joinable()) {
                state->thread.join();
            }
        }
        result.stopped = true;
        return result;
    }

    SdkVideoFormatResult SetVideoFormat(const SdkVideoFormatRequest&) override {
        SdkVideoFormatResult result;
        result.applied = true;
        return result;
    }

    SdkVideoProfileResult SetVideoProfile(const SdkVideoProfileRequest& request) override {
        SdkVideoProfileResult result;
        std::lock_guard<std::mutex> lock(mu_);
        if (streams_.find(request.device_id) == streams_.end()) {
            result.code = ToCode(SdkStatusCode::StreamNotReady);
            result.message = "video stream not running";
            return result;
        }
        result.applied = true;
        result.page_processing = request.page_processing;
        result.single_page_realtime_detect_rects =
            request.page_processing == "single_page" && request.single_page_realtime_detect_rects;
        result.single_page_multi_target_paging =
            result.single_page_realtime_detect_rects && request.single_page_multi_target_paging;
        return result;
    }

    void SetDeviceActionEventSink(SdkDeviceActionEventCallback sink) override {
        std::lock_guard<std::mutex> lock(mu_);
        action_event_sink_ = std::move(sink);
    }

    void SetDeviceEventSink(SdkDeviceEventCallback sink) override {
        std::lock_guard<std::mutex> lock(mu_);
        device_event_sink_ = std::move(sink);
    }

    SdkTrueColorModeResult SwitchTrueColorMode(const SdkTrueColorModeRequest& request) override {
        SdkTrueColorModeResult result;
        SdkDeviceOpenRequest get_request;
        get_request.device_id = request.device_id;
        const SdkDeviceOpenResult device_result = GetDevice(get_request);
        if (!IsOkStatusCode(device_result.code)) {
            result.code = device_result.code;
            result.message = device_result.message;
        } else if (!device_result.device.true_color_mode) {
            result.code = ToCode(SdkStatusCode::DeviceModelUnsupported);
            result.message = "device does not support true color mode";
        } else if (!IsOpened(request.device_id)) {
            result.code = ToCode(SdkStatusCode::DeviceNotOpen);
            result.message = "device not open";
        } else {
            result.applied = true;
            result.enabled = request.enabled;
        }
        return result;
    }

    SdkTurnDetectResult SetTurnDetect(const SdkTurnDetectRequest& request) override {
        SdkTurnDetectResult result;
        SdkDeviceOpenRequest get_request;
        get_request.device_id = request.device_id;
        const SdkDeviceOpenResult device_result = GetDevice(get_request);
        if (!IsOkStatusCode(device_result.code)) {
            if (!request.enabled) {
                std::lock_guard<std::mutex> lock(mu_);
                turn_detect_states_.erase(request.device_id);
                result.applied = true;
                result.enabled = false;
                result.auto_capture = false;
                result.scan_device_type = request.scan_device_type;
                result.cooldown_ms = request.cooldown_ms;
                return result;
            }
            result.code = device_result.code;
            result.message = device_result.message;
            return result;
        }

        {
            std::lock_guard<std::mutex> lock(mu_);
            if (request.enabled) {
                // mock 翻页检测只模拟“开启后收到一次检测事件”，用于验证 command event 链路。
                MockTurnDetectState& state = turn_detect_states_[request.device_id];
                state.enabled = true;
                state.auto_capture = false;
                state.scan_device_type = request.scan_device_type;
                state.cooldown_ms = request.cooldown_ms;
                state.emitted = false;
                state.next_frame_seq = 0;
            } else {
                turn_detect_states_.erase(request.device_id);
            }
        }

        result.applied = true;
        result.enabled = request.enabled;
        result.auto_capture = false;
        result.scan_device_type = request.scan_device_type;
        result.cooldown_ms = request.cooldown_ms;
        return result;
    }

private:
    struct MockStreamState {
        std::atomic<bool> running{false};
        std::atomic<bool> hardgrab_emitted{false};
        std::atomic<bool> removed_emitted{false};
        std::atomic<bool> added_emitted{false};
        bool emit_hardgrab_on_preview = false;
        bool emit_removed_on_preview = false;
        bool emit_added_after_remove = false;
        std::atomic<uint64_t> frame_seq{1};
        std::thread thread;
    };

    struct MockTurnDetectState {
        bool enabled = false;
        bool auto_capture = false;
        int scan_device_type = -1;
        int cooldown_ms = 1000;
        bool emitted = false;
        uint64_t next_frame_seq = 0;
    };

    static bool MockHardGrabOnPreviewEnabled() {
        const char* value = std::getenv("SDK_OPEN_MOCK_HARDGRAB_ON_PREVIEW");
        return value != NULL && std::string(value) == "1";
    }

    static bool MockRemoveOnPreviewEnabled() {
        const char* value = std::getenv("SDK_OPEN_MOCK_REMOVE_ON_PREVIEW");
        return value != NULL && std::string(value) == "1";
    }

    static bool MockAddAfterRemoveEnabled() {
        const char* value = std::getenv("SDK_OPEN_MOCK_ADD_AFTER_REMOVE");
        return value != NULL && std::string(value) == "1";
    }

    static int64_t NowMs() {
        return static_cast<int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
    }

    static std::vector<uint8_t> TinyJpeg() {
        static const uint8_t kJpeg[] = {
            0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01,
            0x01, 0x01, 0x00, 0x60, 0x00, 0x60, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43,
            0x00, 0x08, 0x06, 0x06, 0x07, 0x06, 0x05, 0x08, 0x07, 0x07, 0x07, 0x09,
            0x09, 0x08, 0x0a, 0x0c, 0x14, 0x0d, 0x0c, 0x0b, 0x0b, 0x0c, 0x19, 0x12,
            0x13, 0x0f, 0x14, 0x1d, 0x1a, 0x1f, 0x1e, 0x1d, 0x1a, 0x1c, 0x1c, 0x20,
            0x24, 0x2e, 0x27, 0x20, 0x22, 0x2c, 0x23, 0x1c, 0x1c, 0x28, 0x37, 0x29,
            0x2c, 0x30, 0x31, 0x34, 0x34, 0x34, 0x1f, 0x27, 0x39, 0x3d, 0x38, 0x32,
            0x3c, 0x2e, 0x33, 0x34, 0x32, 0xff, 0xc0, 0x00, 0x11, 0x08, 0x00, 0x01,
            0x00, 0x01, 0x03, 0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01,
            0xff, 0xc4, 0x00, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0xff, 0xc4,
            0x00, 0x14, 0x10, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xda, 0x00, 0x0c,
            0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3f, 0x00, 0xb2, 0xc0,
            0x07, 0xff, 0xd9,
        };
        return std::vector<uint8_t>(kJpeg, kJpeg + sizeof(kJpeg));
    }

    static std::vector<uint8_t> MakeBgrFrame(int width, int height, uint64_t frame_seq) {
        if (width <= 0 || height <= 0) {
            return std::vector<uint8_t>();
        }
        std::vector<uint8_t> data(static_cast<size_t>(width) * static_cast<size_t>(height) * 3);
        const uint8_t phase = static_cast<uint8_t>(frame_seq % 256);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const size_t offset = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 3;
                data[offset + 0] = static_cast<uint8_t>((x + phase) % 256);
                data[offset + 1] = static_cast<uint8_t>((y + phase) % 256);
                data[offset + 2] = static_cast<uint8_t>((x + y + phase) % 256);
            }
        }
        return data;
    }

    static void WriteBytes(const std::string& path, const std::vector<uint8_t>& bytes) {
        std::ofstream out(path.c_str(), std::ios::binary);
        if (out.good() && !bytes.empty()) {
            out.write(reinterpret_cast<const char*>(&bytes[0]), static_cast<std::streamsize>(bytes.size()));
        }
    }

    static std::vector<SdkVideoResolution> DefaultResolutions() {
        std::vector<SdkVideoResolution> resolutions;
        SdkVideoResolution first;
        SdkVideoResolution capture;
        capture.width = 1536;
        capture.height = 1152;
        capture.real_width = 1536;
        capture.real_height = 1152;
        capture.fps = 15;
        capture.is_default = true;
        resolutions.push_back(capture);
        first.width = 1280;
        first.height = 720;
        first.real_width = 1280;
        first.real_height = 720;
        first.fps = 15;
        resolutions.push_back(first);
        SdkVideoResolution second;
        second.width = 640;
        second.height = 480;
        second.real_width = 640;
        second.real_height = 480;
        second.fps = 15;
        resolutions.push_back(second);
        return resolutions;
    }

    static SdkVideoResolution PickResolution(int width, int height, int fps) {
        std::vector<SdkVideoResolution> resolutions = DefaultResolutions();
        for (std::vector<SdkVideoResolution>::const_iterator it = resolutions.begin(); it != resolutions.end(); ++it) {
            if ((width <= 0 || it->width == width) && (height <= 0 || it->height == height)) {
                SdkVideoResolution resolution = *it;
                if (fps > 0) {
                    resolution.fps = fps;
                }
                return resolution;
            }
        }
        return resolutions.front();
    }

    bool IsOpened(const std::string& device_id) const {
        std::lock_guard<std::mutex> lock(mu_);
        return opened_devices_.find(device_id) != opened_devices_.end();
    }

    void PublishDeviceActionEvent(const SdkDeviceActionEvent& event) {
        SdkDeviceActionEventCallback sink;
        {
            std::lock_guard<std::mutex> lock(mu_);
            sink = action_event_sink_;
        }
        if (sink) {
            sink(event);
        }
    }

    void PublishDeviceEvent(const SdkDeviceEvent& event) {
        SdkDeviceEventCallback sink;
        {
            std::lock_guard<std::mutex> lock(mu_);
            sink = device_event_sink_;
        }
        if (sink) {
            sink(event);
        }
    }

    void PublishMockHardGrabIfReady(const std::string& device_id, MockStreamState* state, uint64_t frame_seq) {
        if (state == NULL || !state->emit_hardgrab_on_preview || frame_seq < 10) {
            return;
        }
        bool expected = false;
        if (!state->hardgrab_emitted.compare_exchange_strong(expected, true)) {
            return;
        }

        SdkDeviceActionEvent event;
        event.device_id = device_id;
        event.type = SdkDeviceActionType::HardGrab;
        event.auto_capture = true;
        event.timestamp_ms = NowMs();
        // mock 硬拍默认不自动触发；设置 SDK_OPEN_MOCK_HARDGRAB_ON_PREVIEW=1 后，
        // 在 Provider 临时目录落盘，覆盖 hardgrab -> capture task -> completed 的完整链路。
        const std::string output_dir = JoinPath(
            JoinPath(GetSdkOpenCaptureDir(), "mock-hardgrab"),
            std::to_string(static_cast<unsigned long long>(frame_seq)));
        const std::string output_path = JoinPath(output_dir, "original.jpg");
        event.capture.content_type = "image/jpeg";
        event.capture.width = 1;
        event.capture.height = 1;
        event.capture.dpi = 96;
        const std::vector<uint8_t> jpeg = TinyJpeg();
        if (!EnsureDirectoryRecursive(output_dir) || jpeg.empty()) {
            event.capture.code = ToCode(SdkStatusCode::ProviderCallFailed);
            event.capture.message = "failed to create mock hardgrab output";
        } else {
            WriteBytes(output_path, jpeg);
            event.capture.captured = true;
            event.capture.output_path = output_path;
            event.capture.original_path = output_path;
            event.capture.size = jpeg.size();
        }
        PublishDeviceActionEvent(event);
    }

    bool PublishMockDeviceRemovedIfReady(const std::string& device_id, MockStreamState* state, uint64_t frame_seq) {
        if (state == NULL || !state->emit_removed_on_preview || frame_seq < 20) {
            return false;
        }
        bool expected = false;
        if (!state->removed_emitted.compare_exchange_strong(expected, true)) {
            return false;
        }

        {
            std::lock_guard<std::mutex> lock(mu_);
            // mock 热拔出只清理 provider 侧设备状态；stream 线程在本次回调后自行退出，
            // 由 StopVideo 或下次 StartVideo 统一 join，避免在线程内 join 自己。
            removed_device_ids_.insert(device_id);
            opened_devices_.erase(device_id);
            turn_detect_states_.erase(device_id);
        }

        SdkDeviceEvent event;
        event.device_id = device_id;
        event.type = "removed";
        event.reason = "mock_removed";
        event.was_opened = true;
        event.was_streaming = true;
        event.timestamp_ms = NowMs();
        PublishDeviceEvent(event);
        if (state->emit_added_after_remove) {
            bool expected = false;
            if (state->added_emitted.compare_exchange_strong(expected, true)) {
                {
                    std::lock_guard<std::mutex> lock(mu_);
                    removed_device_ids_.erase(device_id);
                }
                SdkDeviceEvent added_event;
                added_event.device_id = device_id;
                added_event.type = "added";
                added_event.reason = "mock_added";
                added_event.timestamp_ms = NowMs();
                PublishDeviceEvent(added_event);
            }
        }
        return true;
    }

    void PublishMockTurnDetectIfReady(const std::string& device_id, uint64_t frame_seq) {
        {
            std::lock_guard<std::mutex> lock(mu_);
            std::map<std::string, MockTurnDetectState>::iterator it = turn_detect_states_.find(device_id);
            if (it == turn_detect_states_.end() || !it->second.enabled || it->second.emitted) {
                return;
            }
            if (it->second.next_frame_seq == 0) {
                it->second.next_frame_seq = frame_seq + 5;
                return;
            }
            if (frame_seq < it->second.next_frame_seq) {
                return;
            }
            it->second.emitted = true;
        }

        SdkDeviceActionEvent event;
        event.device_id = device_id;
        event.type = SdkDeviceActionType::PageTurn;
        event.auto_capture = false;
        event.timestamp_ms = NowMs();
        PublishDeviceActionEvent(event);
    }

    void JoinStoppedStream(const std::string& device_id) {
        std::shared_ptr<MockStreamState> state;
        {
            std::lock_guard<std::mutex> lock(mu_);
            std::map<std::string, std::shared_ptr<MockStreamState>>::iterator it = streams_.find(device_id);
            if (it == streams_.end() || it->second->running.load()) {
                return;
            }
            state = it->second;
            streams_.erase(it);
        }
        if (state && state->thread.joinable()) {
            state->thread.join();
        }
    }

    void StopAllStreams() {
        std::map<std::string, std::shared_ptr<MockStreamState>> streams;
        {
            std::lock_guard<std::mutex> lock(mu_);
            streams.swap(streams_);
        }
        for (std::map<std::string, std::shared_ptr<MockStreamState>>::iterator it = streams.begin(); it != streams.end(); ++it) {
            it->second->running.store(false);
            if (it->second->thread.joinable()) {
                it->second->thread.join();
            }
        }
    }

    mutable std::mutex mu_;
    std::map<std::string, SdkVideoResolution> opened_devices_;
    std::map<std::string, std::shared_ptr<MockStreamState>> streams_;
    std::map<std::string, MockTurnDetectState> turn_detect_states_;
    std::set<std::string> removed_device_ids_;
    SdkDeviceActionEventCallback action_event_sink_;
    SdkDeviceEventCallback device_event_sink_;
};

class MockGraphicProvider : public ISdkGraphicProvider {
public:
    std::string ProviderName() const override { return "mock-graphic-provider"; }
    SdkImageProcessResult Process(const SdkImageProcessRequest& request) override {
        SdkImageProcessResult result;
        CopyFile(request.input_path, request.output_path);
        result.processed = true;
        result.output_path = request.output_path;
        SdkImageProcessOutput output;
        output.output_id = "page-001";
        output.role = "page";
        output.index = 0;
        output.path = request.output_path;
        output.content_type = request.output_format == "png" ? "image/png" : "image/jpeg";
        result.outputs.push_back(output);
        return result;
    }

    SdkPageProcessResult ProcessPage(const SdkPageProcessRequest& request) override {
        SdkPageProcessResult result;
        CopyFile(request.input_path, request.output_path);
        result.processed = true;
        result.output_path = request.output_path;
        SdkPageOutput output;
        output.output_id = "page-001";
        output.role = "page";
        output.index = 0;
        output.path = request.output_path;
        output.content_type = "image/jpeg";
        output.width = request.width;
        output.height = request.height;
        result.outputs.push_back(output);
        return result;
    }

    SdkColorModeResult ApplyColorMode(const SdkColorModeRequest& request) override {
        SdkColorModeResult result;
        CopyFile(request.input_path, request.output_path);
        result.processed = true;
        result.output_path = request.output_path;
        return result;
    }

    SdkFormatConvertResult ConvertImageFormat(const SdkFormatConvertRequest& request) override {
        SdkFormatConvertResult result;
        CopyFile(request.input_path, request.output_path);
        result.converted = true;
        result.output_path = request.output_path;
        return result;
    }

    SdkThumbnailResult GenerateThumbnail(const SdkThumbnailRequest& request) override {
        SdkThumbnailResult result;
        CopyFile(request.input_path, request.output_path);
        result.generated = true;
        result.output_path = request.output_path;
        result.width = 1;
        result.height = 1;
        return result;
    }

private:
    static void CopyFile(const std::string& input_path, const std::string& output_path) {
        std::ifstream in(input_path.c_str(), std::ios::binary);
        std::ofstream out(output_path.c_str(), std::ios::binary);
        out << in.rdbuf();
    }
};

class MockImageEnhanceProvider : public ISdkImageEnhanceProvider {
public:
    std::string ProviderName() const override { return "mock-image-enhance-provider"; }

    SdkImageEnhanceCapabilityResult ListCapabilities() override {
        SdkImageEnhanceCapabilityResult result;
        result.provider = ProviderName();
        result.kind = "mixed";
        result.available = true;
        result.capabilities.push_back(MakeCapability("crop_enhance", "Crop enhancement", "cleanup", "offline", "transform", R"({"mode":"crop","top_percent":0,"bottom_percent":0,"left_percent":0,"right_percent":0})"));
        result.capabilities.push_back(MakeCapability("normalize_spec", "Normalize specification", "normalize", "offline", "transform", R"json({"auto":true,"format":"A4-auto","width":210,"height":297,"dpi":300,"color":"rgb(255, 255, 255)","horizontal":1,"vertical":1,"fill":1,"fillValue":1.0,"useOriginalPaperScale":false,"originalWidth":0,"originalHeight":0,"quality":95})json"));
        result.capabilities.push_back(MakeCapability("rotate", "Rotate", "normalize", "offline", "transform", R"({"mode":"auto","angle":0,"deskew":true,"max_angle":20,"border_mode":1,"border_val":0,"dl_flag":0})"));
        result.capabilities.push_back(MakeCapability("blank_page_detect", "Blank page detection", "detect", "offline", "filter", R"({"action":"drop","mode":"standard"})"));
        result.capabilities.push_back(MakeCapability("red_green_head", "Red/green head enhancement", "enhance", "offline", "transform", R"({"auto_flag":true,"rois":[],"stroke_width":0,"blur_level":0,"color_thresh":50,"texture_degree":1.2,"specify_color":false,"src_color":[0,0,0],"target_color":[67,67,222]})"));
        SdkImageEnhanceCapability online = MakeCapability("doc_crop_enhance", "Document rectification enhancement", "enhance", "online", "transform", "{}");
        online.available = false;
        online.unavailable_reason = "mock online provider is not configured";
        online.unavailable_reason_zh_cn = "在线增强服务未配置";
        result.capabilities.push_back(online);
        online.type = "remove_handwriting";
        online.title = "Remove handwriting";
        online.i18n_key = "image_enhance.remove_handwriting";
        FillLocalizedCapability(&online);
        result.capabilities.push_back(online);
        online.type = "doc_repair";
        online.title = "Remove background texture";
        online.i18n_key = "image_enhance.doc_repair";
        FillLocalizedCapability(&online);
        result.capabilities.push_back(online);
        online.type = "remove_moire";
        online.title = "Remove moire";
        online.i18n_key = "image_enhance.remove_moire";
        FillLocalizedCapability(&online);
        result.capabilities.push_back(online);
        return result;
    }

    SdkImageEnhanceStepResult RunStep(const SdkImageEnhanceStepRequest& request) override {
        if (request.step.type == "doc_crop_enhance" ||
            request.step.type == "document_rectify_enhance" ||
            request.step.type == "remove_handwriting" ||
            request.step.type == "doc_repair" ||
            request.step.type == "remove_background_texture" ||
            request.step.type == "remove_moire") {
            SdkImageEnhanceStepResult result;
            result.code = ToCode(SdkStatusCode::UnsupportedMethod);
            result.message = "mock online image enhance provider is not configured";
            return result;
        }
        SdkImageEnhanceStepResult result;
        result.processed = true;
        int index = 1;
        for (std::vector<SdkImageEnhancePage>::const_iterator it = request.pages.begin(); it != request.pages.end(); ++it) {
            SdkImageEnhancePage page = *it;
            page.output_index = index;
            page.path = JoinEnhancePath(request.output_dir, request.step.type, index, it->path);
            page.metadata_json = "{\"mock\":true}";
            EnsureDirectory(request.output_dir);
            CopyFile(it->path, page.path);
            result.pages.push_back(page);
            ++index;
        }
        result.metadata_json = "{\"mock\":true}";
        return result;
    }

private:
    static void FillLocalizedCapability(SdkImageEnhanceCapability* capability) {
        if (capability == NULL) {
            return;
        }
        if (capability->type == "crop_enhance") {
            capability->description = "Crops pages by top, bottom, left, and right percentages, or keeps the original canvas and fills the outside area with white.";
            capability->title_zh_cn = "裁剪增强";
            capability->description_zh_cn = "按上下左右百分比裁剪页面，支持直接裁剪或裁剪区域外留白。";
        } else if (capability->type == "normalize_spec") {
            capability->description = "Standardizes pages to a unified paper size, DPI, background, alignment, and fill rule for consistent export.";
            capability->title_zh_cn = "统一规格";
            capability->description_zh_cn = "将页面按统一宽高、DPI 和适配方式处理，便于批量导出规格一致。";
        } else if (capability->type == "rotate") {
            capability->description = "Rotates pages manually by any angle, or automatically rotates and deskews pages by text direction.";
            capability->title_zh_cn = "旋转";
            capability->description_zh_cn = "支持任意手动角度旋转，也可按文字方向自动转正并纠偏。";
        } else if (capability->type == "blank_page_detect") {
            capability->schema_json = R"({"action":{"type":"enum","values":["mark","drop"],"default":"drop"},"mode":{"type":"enum","values":["strict","standard","loose"],"default":"standard"}})";
            capability->description = "Detects blank pages and can mark or remove them from the output sequence.";
            capability->title_zh_cn = "空白页检测";
            capability->description_zh_cn = "检测空白页，可选择标记空白页或从输出序列中移除。";
        } else if (capability->type == "red_green_head") {
            capability->description = "Enhances red or green header documents with the same offline algorithm used by the desktop client.";
            capability->title_zh_cn = "红绿头增强";
            capability->description_zh_cn = "使用客户端同款离线算法增强红头、绿头文件。";
        } else if (capability->type == "doc_crop_enhance") {
            capability->description = "Online service for document perspective correction, cleanup, and visual enhancement.";
            capability->title_zh_cn = "文档矫正增强";
            capability->description_zh_cn = "在线服务能力，用于文档透视矫正、清理和视觉增强。";
        } else if (capability->type == "remove_handwriting") {
            capability->description = "Online service for removing handwriting traces from document images.";
            capability->title_zh_cn = "文档去手写";
            capability->description_zh_cn = "在线服务能力，用于去除文档图片中的手写痕迹。";
        } else if (capability->type == "doc_repair") {
            capability->description = "Online service for reducing paper texture, watermark-like background, and patterned noise.";
            capability->title_zh_cn = "文档图片去底纹";
            capability->description_zh_cn = "在线服务能力，用于减弱纸张底纹、水印类背景和纹理噪声。";
        } else if (capability->type == "remove_moire") {
            capability->description = "Online service for removing moire patterns from photographed screens, printed textures, and similar image noise.";
            capability->title_zh_cn = "图片去摩尔纹";
            capability->description_zh_cn = "在线服务能力，用于去除屏幕翻拍、印刷纹理等摩尔纹。";
        }
        if (!capability->unavailable_reason.empty()) {
            capability->unavailable_reason_zh_cn = "在线增强服务未配置";
        }
    }

    static SdkImageEnhanceCapability MakeCapability(const std::string& type,
                                                    const std::string& title,
                                                    const std::string& category,
                                                    const std::string& runtime,
                                                    const std::string& page_effect,
                                                    const std::string& defaults_json) {
        SdkImageEnhanceCapability capability;
        capability.type = type;
        capability.title = title;
        capability.description = title;
        capability.i18n_key = "image_enhance." + type;
        capability.category = category;
        capability.runtime = runtime;
        capability.page_effect = page_effect;
        capability.metadata = page_effect != "transform";
        capability.requires_capability = runtime == "online" ? "image.enhance.online" : "image.enhance";
        capability.source_types.push_back("image");
        capability.source_types.push_back("images");
        capability.defaults_json = defaults_json;
        capability.schema_json = "{}";
        FillLocalizedCapability(&capability);
        return capability;
    }

    static std::string ExtensionFromPath(const std::string& path) {
        const std::string::size_type pos = path.find_last_of('.');
        if (pos == std::string::npos || pos + 1 >= path.size()) {
            return "jpg";
        }
        return path.substr(pos + 1);
    }

    static std::string JoinEnhancePath(const std::string& dir, const std::string& step, int index, const std::string& input_path) {
        std::ostringstream name;
        name << step << "-" << index << "." << ExtensionFromPath(input_path);
        if (dir.empty() || dir == ".") {
            return name.str();
        }
        return dir[dir.size() - 1] == '/' ? dir + name.str() : dir + "/" + name.str();
    }

    static void EnsureDirectory(const std::string&) {}
};

class MockOcrProvider : public ISdkOcrProvider {
public:
    std::string ProviderName() const override { return "mock-ocr-provider"; }
    SdkOcrRecognizeResult Recognize(const SdkOcrRecognizeRequest& request) override {
        SdkOcrRecognizeResult result;
        if (!IsSupportedSdkOcrLanguage(request.language)) {
            result.code = ToCode(SdkStatusCode::InvalidParams);
            result.message = "unsupported ocr language";
            return result;
        }
        result.task_id = "mock-ocr-task-" + std::to_string(next_task_id_++);
        result.task.task_id = result.task_id;
        result.task.status = "completed";
        result.task.progress = 100;
        result.task.output_path = request.output_path;
        result.task.export_type = request.export_type;
        result.task.format = request.format;
        result.task.message = "mock ocr completed";
        if (request.export_type == "single-page") {
            const std::string output_dir = request.output_dir.empty() ? request.output_path : request.output_dir;
            for (std::vector<std::string>::const_iterator it = request.input_files.begin(); it != request.input_files.end(); ++it) {
                result.task.output_paths.push_back(JoinPath(output_dir, BaseNameWithoutExtension(*it) + "." + ExtensionForOcrFormat(request.format)));
            }
            result.task.output_path = output_dir;
        } else {
            result.task.output_paths.push_back(request.output_path);
        }
        {
            std::lock_guard<std::mutex> lock(mu_);
            tasks_[result.task_id] = result.task;
        }
        return result;
    }
    SdkOcrGetResult GetTask(const SdkOcrGetRequest& request) override {
        SdkOcrGetResult result;
        std::lock_guard<std::mutex> lock(mu_);
        const std::map<std::string, SdkOcrTaskSnapshot>::const_iterator it = tasks_.find(request.task_id);
        if (it == tasks_.end()) {
            result.code = ToCode(SdkStatusCode::InvalidParams);
            result.message = "ocr task not found";
            return result;
        }
        result.task = it->second;
        return result;
    }
    SdkOcrCancelResult Cancel(const SdkOcrCancelRequest& request) override {
        SdkOcrCancelResult result;
        std::lock_guard<std::mutex> lock(mu_);
        std::map<std::string, SdkOcrTaskSnapshot>::iterator it = tasks_.find(request.task_id);
        if (it == tasks_.end()) {
            result.code = ToCode(SdkStatusCode::InvalidParams);
            result.message = "ocr task not found";
            return result;
        }
        it->second.status = "cancelled";
        it->second.message = "mock ocr cancelled";
        result.cancelled = true;
        result.task = it->second;
        return result;
    }
    SdkOcrExtractTextResult ExtractText(const SdkOcrExtractTextRequest& request) override {
        SdkOcrExtractTextResult result;
        if (!IsSupportedSdkOcrLanguage(request.language)) {
            result.code = ToCode(SdkStatusCode::InvalidParams);
            result.message = "unsupported ocr language";
            return result;
        }
        result.recognized = true;
        result.input_path = request.input_path;
        result.width = 1200;
        result.height = 800;
        SdkOcrTextBlock block;
        block.text = "SDK OCR demo text";
        block.x = 80.0f;
        block.y = 96.0f;
        block.width = 420.0f;
        block.height = 48.0f;
        block.confidence = 0.98f;
        block.font_size = 18.0f;
        result.blocks.push_back(block);
        return result;
    }

private:
    std::mutex mu_;
    std::map<std::string, SdkOcrTaskSnapshot> tasks_;
    int next_task_id_ = 1;
};

class MockRecognitionProvider : public ISdkRecognitionProvider {
public:
    std::string ProviderName() const override { return "mock-recognition-provider"; }
    SdkBarcodeDetectResult DetectBarcode(const SdkBarcodeDetectRequest& request) override {
        SdkBarcodeDetectResult result;
        result.detected = true;
        result.input_path = request.input_path;
        result.width = 1200;
        result.height = 800;
        SdkBarcodeResult barcode;
        barcode.format_name = "QR_CODE";
        barcode.text = "https://www.czur.com";
        SdkPoint2f point;
        point.x = 120.0f;
        point.y = 120.0f;
        barcode.points.push_back(point);
        point.x = 280.0f;
        point.y = 120.0f;
        barcode.points.push_back(point);
        point.x = 280.0f;
        point.y = 280.0f;
        barcode.points.push_back(point);
        point.x = 120.0f;
        point.y = 280.0f;
        barcode.points.push_back(point);
        result.barcodes.push_back(barcode);
        return result;
    }
};

class MockOfdProvider : public ISdkOfdProvider {
public:
    std::string ProviderName() const override { return "mock-ofd-provider"; }
    SdkFileConvertResult Convert(const SdkFileConvertRequest& request) override {
        SdkFileConvertResult result;
        result.accepted = true;
        result.output_path = request.output_path;
        if (request.export_type == "single-page") {
            const std::string output_dir = request.output_dir.empty() ? "." : request.output_dir;
            const std::string extension = request.output_format.empty() ? "pdf" : request.output_format;
            for (std::vector<std::string>::const_iterator it = request.input_paths.begin(); it != request.input_paths.end(); ++it) {
                result.output_paths.push_back(JoinPath(output_dir, BaseNameWithoutExtension(*it) + "." + extension));
            }
            if (!result.output_paths.empty()) {
                result.output_path = result.output_paths.front();
            }
        } else if (!request.output_path.empty()) {
            result.output_paths.push_back(request.output_path);
        }
        return result;
    }
};

class MockSaneProviderDuplicate : public ISdkSaneProvider {
public:
    std::string ProviderName() const override { return "mock-sane-provider"; }

    void SetDeviceEventSink(SdkSaneDeviceEventCallback sink) override {
        event_sink_ = std::move(sink);
    }

    void SetScanTaskEventSink(SdkSaneScanTaskEventCallback sink) override {
        scan_task_event_sink_ = std::move(sink);
    }

    SdkSaneStatusResult GetStatus() override {
        SdkSaneStatusResult result;
        result.available = true;
        result.platform = "mock";
        result.supported_platforms.push_back("linux");
        result.sane_major = 1;
        result.sane_minor = 2;
        result.sane_version = "1.2 mock";
        result.reason = "mock provider; real SANE is Linux-only";
        return result;
    }

    SdkSaneListResult ListDevices(const SdkSaneListRequest& request) override {
        SdkSaneListResult result;
        result.generation = generation_;
        result.devices.push_back(DefaultDevice());
        if (request.include_detected) {
            result.detected_devices.push_back(DefaultDetectedDevice());
        }
        return result;
    }

    SdkSaneWatchResult WatchStart(const SdkSaneWatchRequest& request) override {
        SdkSaneWatchResult result;
        result.watching = true;
        result.generation = generation_;
        if (event_sink_ && !request.connection_id.empty()) {
            SdkSaneDeviceEvent event;
            event.connection_id = request.connection_id;
            event.event_name = "sane.device_snapshot";
            event.generation = generation_;
            event.devices.push_back(DefaultDevice());
            event.detected_devices.push_back(DefaultDetectedDevice());
            event.added_devices.push_back(DefaultDevice());
            event_sink_(event);
        }
        return result;
    }

    SdkSaneWatchResult WatchStop(const SdkSaneWatchRequest&) override {
        SdkSaneWatchResult result;
        result.watching = false;
        result.generation = generation_;
        return result;
    }

    SdkSaneOpenResult OpenDevice(const SdkSaneOpenRequest& request) override {
        SdkSaneOpenResult result;
        result.opened = true;
        result.session_id = "sane-session-mock";
        result.device = DefaultDevice();
        if (!request.device_id.empty()) {
            result.device.device_id = request.device_id;
        }
        return result;
    }

    SdkSaneCloseResult CloseDevice(const SdkSaneCloseRequest&) override {
        SdkSaneCloseResult result;
        result.closed = true;
        result.was_opened = true;
        return result;
    }

    SdkSaneGetOptionsResult GetOptions(const SdkSaneGetOptionsRequest&) override {
        SdkSaneGetOptionsResult result;
        result.options.push_back(MakeStringOption(1, "mode", "Scan Mode", "General", "\"Color\"", {"\"Color\"", "\"Gray\"", "\"Lineart\""}));
        result.options.push_back(MakeNumberOption(2, "resolution", "Scan Resolution", "General", "300", 75, 600, 75));
        result.options.push_back(MakeStringOption(3, "source", "Scan Source", "General", "\"Flatbed\"", {"\"Flatbed\"", "\"ADF Front\"", "\"ADF Duplex\""}));
        result.options.push_back(MakeNumberOption(4, "brightness", "Brightness", "Image", "0", -100, 100, 1));
        return result;
    }

    SdkSaneSetOptionsResult SetOptions(const SdkSaneSetOptionsRequest& request) override {
        SdkSaneSetOptionsResult result;
        result.applied = true;
        for (std::vector<SdkSaneOptionSetItem>::const_iterator it = request.options.begin(); it != request.options.end(); ++it) {
            SdkSaneOptionSetResultItem item;
            item.key = it->key;
            item.index = it->index;
            item.status = "applied";
            item.message = "ok";
            item.value_json = it->value_json;
            result.results.push_back(item);
        }
        return result;
    }

    SdkSaneProfileListResult ListProfiles(const SdkSaneProfileRequest&) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkSaneProfileListResult result;
        for (std::map<std::string, SdkSaneProfile>::const_iterator it = profiles_.begin(); it != profiles_.end(); ++it) {
            result.profiles.push_back(it->second);
        }
        return result;
    }

    SdkSaneProfileResult SaveProfile(const SdkSaneProfileRequest& request) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkSaneProfileResult result;
        result.saved = true;
        SdkSaneProfile profile;
        profile.profile_id = request.profile_id.empty() ? "sane-profile-" + std::to_string(next_profile_id_++) : request.profile_id;
        profile.device_key = request.device_key.empty() ? "mock:sane0" : request.device_key;
        profile.name = request.name;
        profile.options = request.options;
        profile.created_at = "mock";
        profile.updated_at = "mock";
        profiles_[profile.profile_id] = profile;
        result.profile = profile;
        return result;
    }

    SdkSaneProfileResult ApplyProfile(const SdkSaneProfileRequest& request) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkSaneProfileResult result;
        std::map<std::string, SdkSaneProfile>::const_iterator it = profiles_.find(request.profile_id);
        if (it == profiles_.end()) {
            result.code = ToCode(SdkStatusCode::SaneProfileNotFound);
            result.message = "SANE profile not found";
            return result;
        }
        result.applied = true;
        result.profile = it->second;
        return result;
    }

    SdkSaneProfileResult DeleteProfile(const SdkSaneProfileRequest& request) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkSaneProfileResult result;
        std::map<std::string, SdkSaneProfile>::iterator it = profiles_.find(request.profile_id);
        if (it == profiles_.end()) {
            result.code = ToCode(SdkStatusCode::SaneProfileNotFound);
            result.message = "SANE profile not found";
            return result;
        }
        result.deleted = true;
        result.profile = it->second;
        profiles_.erase(it);
        return result;
    }

    SdkSaneScanResult Scan(const SdkSaneScanRequest& request) override {
        SdkSaneScanResult result;
        {
            std::lock_guard<std::mutex> lock(mu_);
            result.task_id = "sane-scan-" + std::to_string(next_task_id_++);
            result.accepted = true;
            result.task.task_id = result.task_id;
            result.task.connection_id = request.connection_id;
            result.task.session_id = request.session_id;
            result.task.status = "queued";
            result.task.phase = "queued";
            result.task.progress = 0;
            result.task.output_type = request.output_type.empty() ? "images" : request.output_type;
            result.task.output_format = request.output_format.empty() ? "jpg" : request.output_format;
            result.task.output_dir = request.output_dir.empty() ? "/tmp" : request.output_dir;
            result.task.export_type = request.export_type.empty() ? "multi-page" : request.export_type;
            result.task.output_path = request.output_path;
            result.task.message = "mock scan queued";
            tasks_[result.task_id] = result.task;
        }
        EmitScanTask(result.task);
        const std::string task_id = result.task_id;
        std::thread([this, request, task_id]() {
            SdkSaneScanTask task;
            {
                std::lock_guard<std::mutex> lock(mu_);
                task = tasks_[task_id];
                task.status = "running";
                task.phase = "scanning";
                task.message = "mock scan running";
                tasks_[task_id] = task;
            }
            EmitScanTask(task);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            {
                std::lock_guard<std::mutex> lock(mu_);
                task = tasks_[task_id];
                if (task.cancel_requested) {
                    task.status = "cancelled";
                    task.phase = "cancelled";
                    task.progress = 100;
                    task.message = "cancelled";
                    tasks_[task_id] = task;
                    EmitScanTask(task);
                    return;
                }
                const int page_count = 3;
                for (int page = 1; page <= page_count; ++page) {
                    std::ostringstream path;
                    if (!request.output_path.empty() && task.output_type == "images" && page == 1) {
                        path << request.output_path;
                    } else if (!request.output_path.empty() && task.output_type == "images") {
                        path << request.output_path << "_page" << page;
                    } else {
                        path << "/tmp/czur-sdk-mock-sane-page-" << page << ".jpg";
                    }
                    task.output_paths.push_back(path.str());
                    task.last_page_path = path.str();
                    if (task.output_type == "images" && task.output_path.empty()) {
                        task.output_path = path.str();
                    }
                }
                task.status = "completed";
                task.phase = "completed";
                task.progress = 100;
                task.page_count = page_count;
                task.current_page = page_count;
                task.message = "mock scan completed";
                tasks_[task_id] = task;
            }
            EmitScanTask(task);
        }).detach();
        return result;
    }

    SdkSaneScanResult GetScan(const SdkSaneScanGetRequest& request) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkSaneScanResult result;
        std::map<std::string, SdkSaneScanTask>::const_iterator it = tasks_.find(request.task_id);
        if (it == tasks_.end()) {
            result.code = ToCode(SdkStatusCode::InvalidParams);
            result.message = "SANE scan task not found";
            return result;
        }
        result.task_id = request.task_id;
        result.task = it->second;
        result.accepted = true;
        return result;
    }

    SdkSaneScanResult CancelScan(const SdkSaneScanCancelRequest& request) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkSaneScanResult result;
        result.task_id = request.task_id;
        std::map<std::string, SdkSaneScanTask>::iterator it = tasks_.find(request.task_id);
        if (it == tasks_.end()) {
            result.code = ToCode(SdkStatusCode::InvalidParams);
            result.message = "SANE scan task not found";
            return result;
        }
        it->second.cancel_requested = true;
        it->second.message = "cancel requested";
        result.task = it->second;
        result.accepted = true;
        EmitScanTask(result.task);
        return result;
    }

private:
    void EmitScanTask(const SdkSaneScanTask& task) {
        SdkSaneScanTaskEventCallback sink = scan_task_event_sink_;
        if (!sink || task.connection_id.empty()) {
            return;
        }
        SdkSaneScanTaskEvent event;
        event.connection_id = task.connection_id;
        event.event_name = "sane.scan_changed";
        event.task = task;
        event.message = task.message;
        sink(event);
    }

    SdkSaneDevice DefaultDevice() const {
        SdkSaneDevice device;
        device.device_id = "sane-mock-0";
        device.device_name = "test:0";
        device.vendor = "CZUR";
        device.model = "SANE Mock Scanner";
        device.type = "flatbed";
        device.backend = "test";
        device.status = "online";
        device.discovery_source = "mock";
        device.openable = true;
        return device;
    }

    SdkSaneDevice DefaultDetectedDevice() const {
        SdkSaneDevice device;
        device.device_id = "sane-finder-mock-0";
        device.device_name = "USB Scanner";
        device.vendor = "CZUR";
        device.model = "SANE Mock Scanner";
        device.type = "Document Scanner";
        device.backend = "finder";
        device.status = "detected";
        device.discovery_source = "finder";
        device.openable = false;
        return device;
    }

    SdkSaneOption MakeStringOption(int index,
                                   const std::string& name,
                                   const std::string& title,
                                   const std::string& group,
                                   const std::string& value_json,
                                   const std::vector<std::string>& values_json) const {
        SdkSaneOption option;
        option.index = index;
        option.name = name;
        option.title = title;
        option.group = group;
        option.type = "string";
        option.value_json = value_json;
        option.constraint.type = "string_list";
        option.constraint.values_json = values_json;
        return option;
    }

    SdkSaneOption MakeNumberOption(int index,
                                   const std::string& name,
                                   const std::string& title,
                                   const std::string& group,
                                   const std::string& value_json,
                                   double min,
                                   double max,
                                   double quant) const {
        SdkSaneOption option;
        option.index = index;
        option.name = name;
        option.title = title;
        option.group = group;
        option.type = "int";
        option.value_json = value_json;
        option.constraint.type = "range";
        option.constraint.min = min;
        option.constraint.max = max;
        option.constraint.quant = quant;
        return option;
    }

    int generation_ = 1;
    SdkSaneDeviceEventCallback event_sink_;
    SdkSaneScanTaskEventCallback scan_task_event_sink_;
    std::mutex mu_;
    std::map<std::string, SdkSaneProfile> profiles_;
    std::map<std::string, SdkSaneScanTask> tasks_;
    int next_profile_id_ = 1;
    int next_task_id_ = 1;
};

class MockSaneProvider : public ISdkSaneProvider {
public:
    std::string ProviderName() const override { return "mock-sane-provider"; }

    void SetDeviceEventSink(SdkSaneDeviceEventCallback sink) override {
        event_sink_ = std::move(sink);
    }

    void SetScanTaskEventSink(SdkSaneScanTaskEventCallback sink) override {
        scan_task_event_sink_ = std::move(sink);
    }

    SdkSaneStatusResult GetStatus() override {
        SdkSaneStatusResult result;
        result.available = true;
        result.platform = "mock";
        result.supported_platforms.push_back("linux");
        result.sane_major = 1;
        result.sane_minor = 2;
        result.sane_version = "1.2 mock";
        result.reason = "mock provider; real SANE is Linux-only";
        return result;
    }

    SdkSaneListResult ListDevices(const SdkSaneListRequest& request) override {
        SdkSaneListResult result;
        result.generation = generation_;
        result.devices.push_back(DefaultDevice());
        if (request.include_detected) {
            result.detected_devices.push_back(DefaultDetectedDevice());
        }
        return result;
    }

    SdkSaneWatchResult WatchStart(const SdkSaneWatchRequest& request) override {
        SdkSaneWatchResult result;
        result.watching = true;
        result.generation = generation_;
        if (event_sink_ && !request.connection_id.empty()) {
            SdkSaneDeviceEvent event;
            event.connection_id = request.connection_id;
            event.event_name = "sane.device_snapshot";
            event.generation = generation_;
            event.devices.push_back(DefaultDevice());
            event.detected_devices.push_back(DefaultDetectedDevice());
            event.added_devices.push_back(DefaultDevice());
            event_sink_(event);
        }
        return result;
    }

    SdkSaneWatchResult WatchStop(const SdkSaneWatchRequest&) override {
        SdkSaneWatchResult result;
        result.watching = false;
        result.generation = generation_;
        return result;
    }

    SdkSaneOpenResult OpenDevice(const SdkSaneOpenRequest& request) override {
        SdkSaneOpenResult result;
        result.opened = true;
        result.session_id = "sane-session-mock";
        result.device = DefaultDevice();
        if (!request.device_id.empty()) {
            result.device.device_id = request.device_id;
        }
        return result;
    }

    SdkSaneCloseResult CloseDevice(const SdkSaneCloseRequest&) override {
        SdkSaneCloseResult result;
        result.closed = true;
        result.was_opened = true;
        return result;
    }

    SdkSaneGetOptionsResult GetOptions(const SdkSaneGetOptionsRequest&) override {
        SdkSaneGetOptionsResult result;
        result.options.push_back(MakeStringOption(1, "mode", "Scan Mode", "General", "\"Color\"", {"\"Color\"", "\"Gray\"", "\"Lineart\""}));
        result.options.push_back(MakeNumberOption(2, "resolution", "Scan Resolution", "General", "300", 75, 600, 75));
        result.options.push_back(MakeStringOption(3, "source", "Scan Source", "General", "\"Flatbed\"", {"\"Flatbed\"", "\"ADF Front\"", "\"ADF Duplex\""}));
        result.options.push_back(MakeNumberOption(4, "brightness", "Brightness", "Image", "0", -100, 100, 1));
        return result;
    }

    SdkSaneSetOptionsResult SetOptions(const SdkSaneSetOptionsRequest& request) override {
        SdkSaneSetOptionsResult result;
        result.applied = true;
        for (std::vector<SdkSaneOptionSetItem>::const_iterator it = request.options.begin(); it != request.options.end(); ++it) {
            SdkSaneOptionSetResultItem item;
            item.key = it->key;
            item.index = it->index;
            item.status = "applied";
            item.message = "ok";
            item.value_json = it->value_json;
            result.results.push_back(item);
        }
        return result;
    }

    SdkSaneProfileListResult ListProfiles(const SdkSaneProfileRequest&) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkSaneProfileListResult result;
        for (std::map<std::string, SdkSaneProfile>::const_iterator it = profiles_.begin(); it != profiles_.end(); ++it) {
            result.profiles.push_back(it->second);
        }
        return result;
    }

    SdkSaneProfileResult SaveProfile(const SdkSaneProfileRequest& request) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkSaneProfileResult result;
        result.saved = true;
        SdkSaneProfile profile;
        profile.profile_id = request.profile_id.empty() ? "sane-profile-" + std::to_string(next_profile_id_++) : request.profile_id;
        profile.device_key = request.device_key.empty() ? "mock:sane0" : request.device_key;
        profile.name = request.name;
        profile.options = request.options;
        profile.created_at = "mock";
        profile.updated_at = "mock";
        profiles_[profile.profile_id] = profile;
        result.profile = profile;
        return result;
    }

    SdkSaneProfileResult ApplyProfile(const SdkSaneProfileRequest& request) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkSaneProfileResult result;
        std::map<std::string, SdkSaneProfile>::const_iterator it = profiles_.find(request.profile_id);
        if (it == profiles_.end()) {
            result.code = ToCode(SdkStatusCode::SaneProfileNotFound);
            result.message = "SANE profile not found";
            return result;
        }
        result.applied = true;
        result.profile = it->second;
        return result;
    }

    SdkSaneProfileResult DeleteProfile(const SdkSaneProfileRequest& request) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkSaneProfileResult result;
        std::map<std::string, SdkSaneProfile>::iterator it = profiles_.find(request.profile_id);
        if (it == profiles_.end()) {
            result.code = ToCode(SdkStatusCode::SaneProfileNotFound);
            result.message = "SANE profile not found";
            return result;
        }
        result.deleted = true;
        result.profile = it->second;
        profiles_.erase(it);
        return result;
    }

    SdkSaneScanResult Scan(const SdkSaneScanRequest& request) override {
        SdkSaneScanResult result;
        {
            std::lock_guard<std::mutex> lock(mu_);
            result.task_id = "sane-scan-" + std::to_string(next_task_id_++);
            result.accepted = true;
            result.task.task_id = result.task_id;
            result.task.connection_id = request.connection_id;
            result.task.session_id = request.session_id;
            result.task.status = "queued";
            result.task.phase = "queued";
            result.task.progress = 0;
            result.task.output_type = request.output_type.empty() ? "images" : request.output_type;
            result.task.output_format = request.output_format.empty() ? "jpg" : request.output_format;
            result.task.output_dir = request.output_dir.empty() ? "/tmp" : request.output_dir;
            result.task.export_type = request.export_type.empty() ? "multi-page" : request.export_type;
            result.task.output_path = request.output_path;
            result.task.message = "mock scan queued";
            tasks_[result.task_id] = result.task;
        }
        EmitScanTask(result.task);
        const std::string task_id = result.task_id;
        std::thread([this, request, task_id]() {
            SdkSaneScanTask task;
            {
                std::lock_guard<std::mutex> lock(mu_);
                task = tasks_[task_id];
                task.status = "running";
                task.phase = "scanning";
                task.message = "mock scan running";
                tasks_[task_id] = task;
            }
            EmitScanTask(task);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            {
                std::lock_guard<std::mutex> lock(mu_);
                task = tasks_[task_id];
                if (task.cancel_requested) {
                    task.status = "cancelled";
                    task.phase = "cancelled";
                    task.progress = 100;
                    task.message = "cancelled";
                    tasks_[task_id] = task;
                    EmitScanTask(task);
                    return;
                }
                const int page_count = 3;
                for (int page = 1; page <= page_count; ++page) {
                    std::ostringstream path;
                    if (!request.output_path.empty() && task.output_type == "images" && page == 1) {
                        path << request.output_path;
                    } else if (!request.output_path.empty() && task.output_type == "images") {
                        path << request.output_path << "_page" << page;
                    } else {
                        path << "/tmp/czur-sdk-mock-sane-page-" << page << ".jpg";
                    }
                    task.output_paths.push_back(path.str());
                    task.last_page_path = path.str();
                    if (task.output_type == "images" && task.output_path.empty()) {
                        task.output_path = path.str();
                    }
                }
                task.status = "completed";
                task.phase = "completed";
                task.progress = 100;
                task.page_count = page_count;
                task.current_page = page_count;
                task.message = "mock scan completed";
                tasks_[task_id] = task;
            }
            EmitScanTask(task);
        }).detach();
        return result;
    }

    SdkSaneScanResult GetScan(const SdkSaneScanGetRequest& request) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkSaneScanResult result;
        std::map<std::string, SdkSaneScanTask>::const_iterator it = tasks_.find(request.task_id);
        if (it == tasks_.end()) {
            result.code = ToCode(SdkStatusCode::InvalidParams);
            result.message = "SANE scan task not found";
            return result;
        }
        result.task_id = request.task_id;
        result.task = it->second;
        result.accepted = true;
        return result;
    }

    SdkSaneScanResult CancelScan(const SdkSaneScanCancelRequest& request) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkSaneScanResult result;
        result.task_id = request.task_id;
        std::map<std::string, SdkSaneScanTask>::iterator it = tasks_.find(request.task_id);
        if (it == tasks_.end()) {
            result.code = ToCode(SdkStatusCode::InvalidParams);
            result.message = "SANE scan task not found";
            return result;
        }
        it->second.cancel_requested = true;
        it->second.message = "cancel requested";
        result.task = it->second;
        result.accepted = true;
        EmitScanTask(result.task);
        return result;
    }

private:
    void EmitScanTask(const SdkSaneScanTask& task) {
        SdkSaneScanTaskEventCallback sink = scan_task_event_sink_;
        if (!sink || task.connection_id.empty()) {
            return;
        }
        SdkSaneScanTaskEvent event;
        event.connection_id = task.connection_id;
        event.event_name = "sane.scan_changed";
        event.task = task;
        event.message = task.message;
        sink(event);
    }

    SdkSaneDevice DefaultDevice() const {
        SdkSaneDevice device;
        device.device_id = "sane-mock-0";
        device.device_name = "test:0";
        device.vendor = "CZUR";
        device.model = "SANE Mock Scanner";
        device.type = "flatbed";
        device.backend = "test";
        device.status = "online";
        device.discovery_source = "mock";
        device.openable = true;
        return device;
    }

    SdkSaneDevice DefaultDetectedDevice() const {
        SdkSaneDevice device;
        device.device_id = "sane-finder-mock-0";
        device.device_name = "USB Scanner";
        device.vendor = "CZUR";
        device.model = "SANE Mock Scanner";
        device.type = "Document Scanner";
        device.backend = "finder";
        device.status = "detected";
        device.discovery_source = "finder";
        device.openable = false;
        return device;
    }

    SdkSaneOption MakeStringOption(int index,
                                   const std::string& name,
                                   const std::string& title,
                                   const std::string& group,
                                   const std::string& value_json,
                                   const std::vector<std::string>& values_json) const {
        SdkSaneOption option;
        option.index = index;
        option.name = name;
        option.title = title;
        option.group = group;
        option.type = "string";
        option.value_json = value_json;
        option.constraint.type = "string_list";
        option.constraint.values_json = values_json;
        return option;
    }

    SdkSaneOption MakeNumberOption(int index,
                                   const std::string& name,
                                   const std::string& title,
                                   const std::string& group,
                                   const std::string& value_json,
                                   double min,
                                   double max,
                                   double quant) const {
        SdkSaneOption option;
        option.index = index;
        option.name = name;
        option.title = title;
        option.group = group;
        option.type = "int";
        option.value_json = value_json;
        option.constraint.type = "range";
        option.constraint.min = min;
        option.constraint.max = max;
        option.constraint.quant = quant;
        return option;
    }

    int generation_ = 1;
    SdkSaneDeviceEventCallback event_sink_;
    SdkSaneScanTaskEventCallback scan_task_event_sink_;
    std::mutex mu_;
    std::map<std::string, SdkSaneProfile> profiles_;
    std::map<std::string, SdkSaneScanTask> tasks_;
    int next_profile_id_ = 1;
    int next_task_id_ = 1;
};

class MockTwainProvider : public ISdkTwainProvider {
public:
    std::string ProviderName() const override { return "mock-twain-provider"; }

    void SetSourceEventSink(SdkTwainSourceEventCallback sink) override {
        source_event_sink_ = std::move(sink);
    }

    void SetScanTaskEventSink(SdkTwainScanTaskEventCallback sink) override {
        scan_task_event_sink_ = std::move(sink);
    }

    SdkTwainStatusResult GetStatus() override {
        SdkTwainStatusResult result;
        result.available = true;
        result.platform = "mock";
        result.supported_platforms.push_back("windows");
        result.dsm_loaded = true;
        result.twain_version = "2.4 mock";
        result.reason = "mock provider; real TWAIN is Windows-only";
        return result;
    }

    SdkTwainListResult ListSources(const SdkTwainListRequest&) override {
        SdkTwainListResult result;
        result.generation = generation_;
        result.sources.push_back(DefaultSource());
        return result;
    }

    SdkTwainWatchResult WatchStart(const SdkTwainWatchRequest& request) override {
        SdkTwainWatchResult result;
        result.watching = true;
        result.generation = generation_;
        if (source_event_sink_ && !request.connection_id.empty()) {
            SdkTwainSourceEvent event;
            event.connection_id = request.connection_id;
            event.event_name = "twain.source_snapshot";
            event.generation = generation_;
            event.sources.push_back(DefaultSource());
            event.added_sources.push_back(DefaultSource());
            source_event_sink_(event);
        }
        return result;
    }

    SdkTwainWatchResult WatchStop(const SdkTwainWatchRequest&) override {
        SdkTwainWatchResult result;
        result.watching = false;
        result.generation = generation_;
        return result;
    }

    SdkTwainOpenResult OpenSource(const SdkTwainOpenRequest& request) override {
        SdkTwainOpenResult result;
        const SdkTwainSource source = DefaultSource();
        if (!request.source_id.empty() && request.source_id != source.source_id) {
            result.code = ToCode(SdkStatusCode::TwainSourceNotFound);
            result.message = "TWAIN source not found";
            return result;
        }
        result.opened = true;
        result.session_id = "twain-session-mock";
        result.source = source;
        return result;
    }

    SdkTwainCloseResult CloseSource(const SdkTwainCloseRequest&) override {
        SdkTwainCloseResult result;
        result.closed = true;
        result.was_opened = true;
        return result;
    }

    SdkTwainGetCapabilitiesResult GetCapabilities(const SdkTwainGetCapabilitiesRequest&) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkTwainGetCapabilitiesResult result;
        result.capabilities.push_back(MakeNumberCapability("ICAP_XRESOLUTION", 4376, "resolution_x", "X Resolution", TwainCapabilityValue("ICAP_XRESOLUTION", "300"), 75, 600, 75));
        result.capabilities.push_back(MakeNumberCapability("ICAP_YRESOLUTION", 4377, "resolution_y", "Y Resolution", TwainCapabilityValue("ICAP_YRESOLUTION", "300"), 75, 600, 75));
        result.capabilities.push_back(MakeEnumCapability("ICAP_PIXELTYPE", 257, "pixel_type", "Pixel Type", TwainCapabilityValue("ICAP_PIXELTYPE", "\"rgb\""), {"\"bw\"", "\"gray\"", "\"rgb\""}));
        result.capabilities.push_back(MakeEnumCapability("ICAP_BITDEPTH", 258, "bit_depth", "Bit Depth", TwainCapabilityValue("ICAP_BITDEPTH", "24"), {"1", "8", "24"}));
        result.capabilities.push_back(MakeNumberCapability("CAP_XFERCOUNT", 1, "xfer_count", "Transfer Count", TwainCapabilityValue("CAP_XFERCOUNT", "-1"), -1, 100, 1));
        result.capabilities.push_back(MakeEnumCapability("CAP_FEEDERENABLED", 4098, "feeder_enabled", "Feeder Enabled", TwainCapabilityValue("CAP_FEEDERENABLED", "false"), {"false", "true"}));
        result.capabilities.push_back(MakeEnumCapability("ICAP_IMAGEFILEFORMAT", 4364, "image_file_format", "Image File Format", TwainCapabilityValue("ICAP_IMAGEFILEFORMAT", "\"bmp\""), {"\"bmp\"", "\"jpg\"", "\"png\"", "\"tiff\""}));
        result.capabilities.push_back(MakeEnumCapability("ICAP_XFERMECH", 259, "xfer_mech", "Transfer Mechanism", TwainCapabilityValue("ICAP_XFERMECH", "\"native\""), {"\"native\"", "\"file\"", "\"memory\""}));
        return result;
    }

    SdkTwainSetCapabilitiesResult SetCapabilities(const SdkTwainSetCapabilitiesRequest& request) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkTwainSetCapabilitiesResult result;
        result.applied = true;
        result.requires_reload = true;
        for (std::vector<SdkTwainCapabilitySetItem>::const_iterator it = request.capabilities.begin();
             it != request.capabilities.end();
             ++it) {
            const std::string key = !it->cap.empty() ? it->cap : it->name;
            if (!key.empty()) {
                twain_capability_values_[key] = it->value_json;
            }
            SdkTwainCapabilitySetResultItem item;
            item.cap = it->cap;
            item.name = it->name;
            item.status = "applied";
            item.message = "ok";
            item.value_json = it->value_json;
            result.results.push_back(item);
        }
        return result;
    }

    SdkTwainProfileListResult ListProfiles(const SdkTwainProfileRequest&) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkTwainProfileListResult result;
        for (std::map<std::string, SdkTwainProfile>::const_iterator it = profiles_.begin();
             it != profiles_.end();
             ++it) {
            result.profiles.push_back(it->second);
        }
        return result;
    }

    SdkTwainProfileResult SaveProfile(const SdkTwainProfileRequest& request) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkTwainProfileResult result;
        result.saved = true;
        SdkTwainProfile profile;
        profile.profile_id = request.profile_id.empty() ? "twain-profile-" + std::to_string(next_profile_id_++) : request.profile_id;
        profile.source_key = request.source_key.empty() ? DefaultSource().source_id : request.source_key;
        profile.name = request.name;
        profile.capabilities = request.capabilities;
        profile.created_at = "mock";
        profile.updated_at = "mock";
        profiles_[profile.profile_id] = profile;
        result.profile = profile;
        return result;
    }

    SdkTwainProfileResult ApplyProfile(const SdkTwainProfileRequest& request) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkTwainProfileResult result;
        std::map<std::string, SdkTwainProfile>::const_iterator it = profiles_.find(request.profile_id);
        if (it == profiles_.end()) {
            result.code = ToCode(SdkStatusCode::TwainProfileNotFound);
            result.message = "TWAIN profile not found";
            return result;
        }
        for (std::vector<SdkTwainCapabilitySetItem>::const_iterator cap_it = it->second.capabilities.begin();
             cap_it != it->second.capabilities.end();
             ++cap_it) {
            const std::string key = !cap_it->cap.empty() ? cap_it->cap : cap_it->name;
            if (!key.empty()) {
                twain_capability_values_[key] = cap_it->value_json;
            }
        }
        result.applied = true;
        result.profile = it->second;
        return result;
    }

    SdkTwainProfileResult DeleteProfile(const SdkTwainProfileRequest& request) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkTwainProfileResult result;
        std::map<std::string, SdkTwainProfile>::iterator it = profiles_.find(request.profile_id);
        if (it == profiles_.end()) {
            result.code = ToCode(SdkStatusCode::TwainProfileNotFound);
            result.message = "TWAIN profile not found";
            return result;
        }
        result.deleted = true;
        result.profile = it->second;
        profiles_.erase(it);
        return result;
    }

    SdkTwainScanResult Scan(const SdkTwainScanRequest& request) override {
        SdkTwainScanResult result;
        {
            std::lock_guard<std::mutex> lock(mu_);
            result.task_id = "twain-scan-" + std::to_string(next_task_id_++);
            result.accepted = true;
            result.task.task_id = result.task_id;
            result.task.connection_id = request.connection_id;
            result.task.session_id = request.session_id;
            result.task.status = "queued";
            result.task.phase = "queued";
            result.task.progress = 0;
            result.task.output_type = request.output_type.empty() ? "images" : request.output_type;
            const std::string source_image_format = NormalizeMockImageFormat(MockTwainStringCapability("ICAP_IMAGEFILEFORMAT", "bmp"));
            const bool has_requested_image_format = !request.output_format.empty();
            result.task.output_format = result.task.output_type == "images"
                                            ? NormalizeMockImageFormat(has_requested_image_format ? request.output_format : source_image_format)
                                            : (request.output_format.empty() ? result.task.output_type : request.output_format);
            result.task.output_dir = request.output_dir.empty() ? GetSdkOpenTaskAssetDir("twain", result.task_id, "pages")
                                                                : request.output_dir;
            result.task.export_type = result.task.output_type == "images"
                                          ? "single-page"
                                          : (request.export_type.empty() ? "multi-page" : request.export_type);
            result.task.output_path = request.output_path;
            result.task.transfer_mechanism = MockTwainStringCapability("ICAP_XFERMECH", request.transfer_mechanism.empty() ? "native" : request.transfer_mechanism);
            result.task.message = "mock TWAIN scan queued";
            tasks_[result.task_id] = result.task;
        }
        EmitScanTask(result.task);
        const std::string task_id = result.task_id;
        std::thread([this, request, task_id]() {
            SdkTwainScanTask task;
            {
                std::lock_guard<std::mutex> lock(mu_);
                task = tasks_[task_id];
                task.status = "running";
                task.phase = "transferring";
                task.progress = 20;
                task.message = "mock TWAIN scan running";
                tasks_[task_id] = task;
            }
            EmitScanTask(task);
            std::this_thread::sleep_for(std::chrono::milliseconds(120));
            {
                std::lock_guard<std::mutex> lock(mu_);
                task = tasks_[task_id];
                if (task.cancel_requested) {
                    task.status = "cancelled";
                    task.phase = "cancelled";
                    task.progress = 100;
                    task.message = "cancelled";
                    tasks_[task_id] = task;
                    EmitScanTask(task);
                    return;
                }
                const int page_count = 2;
                EnsureDirectoryRecursive(task.output_dir);
                const bool direct_bmp = task.output_type == "images" && NormalizeMockImageFormat(task.output_format) == "bmp";
                // mock 只直接产出真实 BMP/JPEG；png/tiff 继续走 sdk_open finalize 转换，
                // 避免生成“扩展名是 png/tiff、内容却是 JPEG”的假成功结果。
                const bool can_write_requested_directly = direct_bmp || NormalizeMockImageFormat(task.output_format) == "jpg";
                const std::string extension = direct_bmp ? "bmp" : "jpg";
                if (task.output_type == "images" && request.output_format.empty() && !can_write_requested_directly) {
                    task.output_format = "jpg";
                }
                for (int page = 1; page <= page_count; ++page) {
                    std::ostringstream path;
                    if (!request.output_path.empty() && task.output_type == "images" && page == 1) {
                        path << request.output_path;
                    } else if (!request.output_path.empty() && task.output_type == "images") {
                        path << request.output_path << "_page" << page;
                    } else {
                        path << JoinPath(task.output_dir, "mock-twain-page-" + std::to_string(page) + "." + extension);
                    }
                    WriteBytes(path.str(), direct_bmp ? MockTwainBmp(page) : TinyJpeg());
                    task.output_paths.push_back(path.str());
                    task.last_page_path = path.str();
                    if (task.output_type == "images" && task.output_path.empty()) {
                        task.output_path = path.str();
                    }
                }
                task.status = "completed";
                task.phase = "completed";
                task.progress = 100;
                task.page_count = page_count;
                task.current_page = page_count;
                task.message = "mock TWAIN scan completed";
                tasks_[task_id] = task;
            }
            EmitScanTask(task);
        }).detach();
        return result;
    }

    SdkTwainScanResult GetScan(const SdkTwainScanGetRequest& request) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkTwainScanResult result;
        std::map<std::string, SdkTwainScanTask>::const_iterator it = tasks_.find(request.task_id);
        if (it == tasks_.end()) {
            result.code = ToCode(SdkStatusCode::InvalidParams);
            result.message = "TWAIN scan task not found";
            return result;
        }
        result.task_id = request.task_id;
        result.task = it->second;
        result.accepted = true;
        return result;
    }

    SdkTwainScanResult CancelScan(const SdkTwainScanCancelRequest& request) override {
        std::lock_guard<std::mutex> lock(mu_);
        SdkTwainScanResult result;
        result.task_id = request.task_id;
        std::map<std::string, SdkTwainScanTask>::iterator it = tasks_.find(request.task_id);
        if (it == tasks_.end()) {
            result.code = ToCode(SdkStatusCode::InvalidParams);
            result.message = "TWAIN scan task not found";
            return result;
        }
        it->second.cancel_requested = true;
        it->second.message = "cancel requested";
        result.task = it->second;
        result.accepted = true;
        EmitScanTask(result.task);
        return result;
    }

private:
    void EmitScanTask(const SdkTwainScanTask& task) {
        SdkTwainScanTaskEventCallback sink = scan_task_event_sink_;
        if (!sink || task.connection_id.empty()) {
            return;
        }
        SdkTwainScanTaskEvent event;
        event.connection_id = task.connection_id;
        event.event_name = "twain.scan_changed";
        event.task = task;
        event.message = task.message;
        sink(event);
    }

    SdkTwainSource DefaultSource() const {
        SdkTwainSource source;
        source.source_id = "twain:mock-source-0";
        source.source_name = "CZUR TWAIN Mock Source";
        source.manufacturer = "CZUR";
        source.product_family = "Scanner";
        source.product_name = "CZUR Mock TWAIN";
        source.protocol_major = 2;
        source.protocol_minor = 4;
        source.status = "online";
        source.openable = true;
        return source;
    }

    SdkTwainCapability MakeEnumCapability(const std::string& cap,
                                          int cap_id,
                                          const std::string& name,
                                          const std::string& title,
                                          const std::string& value_json,
                                          const std::vector<std::string>& values_json) const {
        SdkTwainCapability capability;
        capability.cap = cap;
        capability.cap_id = cap_id;
        capability.name = name;
        capability.title = title;
        capability.type = "enum";
        capability.value_json = value_json;
        capability.constraint.type = "list";
        capability.constraint.values_json = values_json;
        return capability;
    }

    SdkTwainCapability MakeNumberCapability(const std::string& cap,
                                            int cap_id,
                                            const std::string& name,
                                            const std::string& title,
                                            const std::string& value_json,
                                            double min,
                                            double max,
                                            double quant) const {
        SdkTwainCapability capability;
        capability.cap = cap;
        capability.cap_id = cap_id;
        capability.name = name;
        capability.title = title;
        capability.type = "fixed";
        capability.value_json = value_json;
        capability.constraint.type = "range";
        capability.constraint.min = min;
        capability.constraint.max = max;
        capability.constraint.quant = quant;
        return capability;
    }

    std::string TwainCapabilityValue(const std::string& cap, const std::string& fallback) const {
        std::map<std::string, std::string>::const_iterator it = twain_capability_values_.find(cap);
        return it == twain_capability_values_.end() ? fallback : it->second;
    }

    std::string MockTwainStringCapability(const std::string& cap, const std::string& fallback) const {
        std::map<std::string, std::string>::const_iterator it = twain_capability_values_.find(cap);
        if (it == twain_capability_values_.end()) {
            return fallback;
        }
        const std::string value = it->second;
        return value.size() >= 2 && value.front() == '"' && value.back() == '"'
                   ? value.substr(1, value.size() - 2)
                   : value;
    }

    static std::vector<uint8_t> TinyJpeg() {
        static const uint8_t kJpeg[] = {
            0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01,
            0x01, 0x01, 0x00, 0x60, 0x00, 0x60, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43,
            0x00, 0x08, 0x06, 0x06, 0x07, 0x06, 0x05, 0x08, 0x07, 0x07, 0x07, 0x09,
            0x09, 0x08, 0x0a, 0x0c, 0x14, 0x0d, 0x0c, 0x0b, 0x0b, 0x0c, 0x19, 0x12,
            0x13, 0x0f, 0x14, 0x1d, 0x1a, 0x1f, 0x1e, 0x1d, 0x1a, 0x1c, 0x1c, 0x20,
            0x24, 0x2e, 0x27, 0x20, 0x22, 0x2c, 0x23, 0x1c, 0x1c, 0x28, 0x37, 0x29,
            0x2c, 0x30, 0x31, 0x34, 0x34, 0x34, 0x1f, 0x27, 0x39, 0x3d, 0x38, 0x32,
            0x3c, 0x2e, 0x33, 0x34, 0x32, 0xff, 0xc0, 0x00, 0x11, 0x08, 0x00, 0x01,
            0x00, 0x01, 0x03, 0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01,
            0xff, 0xc4, 0x00, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0xff, 0xc4,
            0x00, 0x14, 0x10, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xda, 0x00, 0x0c,
            0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3f, 0x00, 0xb2, 0xc0,
            0x07, 0xff, 0xd9,
        };
        return std::vector<uint8_t>(kJpeg, kJpeg + sizeof(kJpeg));
    }

    static void WriteBytes(const std::string& path, const std::vector<uint8_t>& bytes) {
        std::ofstream out(path.c_str(), std::ios::binary);
        if (out.good() && !bytes.empty()) {
            out.write(reinterpret_cast<const char*>(&bytes[0]), static_cast<std::streamsize>(bytes.size()));
        }
    }

    int generation_ = 1;
    SdkTwainSourceEventCallback source_event_sink_;
    SdkTwainScanTaskEventCallback scan_task_event_sink_;
    std::mutex mu_;
    std::map<std::string, SdkTwainProfile> profiles_;
    std::map<std::string, std::string> twain_capability_values_;
    std::map<std::string, SdkTwainScanTask> tasks_;
    int next_profile_id_ = 1;
    int next_task_id_ = 1;
};

} // namespace

ProviderBundle CreateProviderBundle() {
    ProviderBundle bundle;
    bundle.auth_provider = std::make_shared<MockAuthProvider>();
    bundle.device_provider = std::make_shared<MockDeviceProvider>();
    bundle.graphic_provider = std::make_shared<MockGraphicProvider>();
    bundle.image_enhance_provider = std::make_shared<MockImageEnhanceProvider>();
    bundle.ocr_provider = std::make_shared<MockOcrProvider>();
    bundle.ofd_provider = std::make_shared<MockOfdProvider>();
    bundle.recognition_provider = std::make_shared<MockRecognitionProvider>();
    bundle.sane_provider = std::make_shared<MockSaneProvider>();
    bundle.twain_provider = std::make_shared<MockTwainProvider>();
    return bundle;
}

} // namespace mock
} // namespace sdk
} // namespace editor
