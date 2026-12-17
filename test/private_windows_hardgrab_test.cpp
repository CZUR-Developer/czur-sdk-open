// Copyright (c) 2026 CZUR Tech. All rights reserved.
// SPDX-License-Identifier: Apache-2.0

#include <iostream>
#include <stdexcept>

#include "device_facade.h"
#include "private_windows_provider_factory.h"
#include "sdk_json_utils.h"

extern "C" __declspec(dllimport) void SetTestCaptureJson(const char* json);
extern "C" __declspec(dllimport) bool EmitTestDeviceAction(const char* json);

namespace editor {
namespace sdk {
namespace {

void Require(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void CheckRect(const SdkRect4P& rect, const SdkRect4P& expected) {
    Require(rect.left_top.x == expected.left_top.x && rect.left_top.y == expected.left_top.y &&
            rect.right_top.x == expected.right_top.x && rect.right_top.y == expected.right_top.y &&
            rect.right_down.x == expected.right_down.x && rect.right_down.y == expected.right_down.y &&
            rect.left_down.x == expected.left_down.x && rect.left_down.y == expected.left_down.y,
            "hardgrab rectangle should match the four software capture points in order");
}

void CheckCapture(const Json& capture, size_t expected_count, int source_width, int source_height) {
    SdkDeviceActionEvent hardgrab;
    int event_count = 0;
    const ProviderBundle providers = private_windows::CreateProviderBundle();
    providers.device_provider->SetDeviceActionEventSink([&](const SdkDeviceActionEvent& event) {
        hardgrab = event;
        ++event_count;
    });

    const Json event{{"device_id", "test-device"}, {"type", "hardgrab"}, {"auto_capture", true},
                     {"timestamp_ms", 1234}, {"capture", capture}};
    Require(EmitTestDeviceAction(event.dump().c_str()), "provider should register the device action callback");
    Require(event_count == 1 && hardgrab.type == SdkDeviceActionType::HardGrab &&
            hardgrab.device_id == "test-device" && hardgrab.auto_capture && hardgrab.capture.captured,
            "provider should deliver the hardgrab capture");
    Require(hardgrab.capture.detected_rects_source_width == source_width &&
            hardgrab.capture.detected_rects_source_height == source_height,
            "hardgrab should preserve the preview source dimensions");

    SetTestCaptureJson(capture.dump().c_str());
    SdkCaptureRequest request;
    request.device_id = "test-device";
    SdkCaptureResult soft_capture;
    DeviceFacade(providers).CaptureStill(AuthContext(), request, [&](const SdkCaptureResult& result) {
        soft_capture = result;
    });
    Require(soft_capture.captured && soft_capture.detected_rects.size() == expected_count,
            "software capture should parse the fixture");
    Require(hardgrab.capture.detected_rects.size() == expected_count,
            "hardgrab should preserve the number of preview rectangles");
    for (size_t index = 0; index < expected_count; ++index) {
        CheckRect(hardgrab.capture.detected_rects[index], soft_capture.detected_rects[index]);
    }
}

void TestHardGrabPreviewRectangles() {
    Json capture{{"code", 0}, {"captured", true}, {"width", 4000}, {"height", 3000}};
    CheckCapture(capture, 0, 0, 0);

    capture["detected_rects_source_width"] = 1280;
    capture["detected_rects_source_height"] = 720;
    capture["detected_rects"] = Json::array();
    CheckCapture(capture, 0, 1280, 720);

    capture["detected_rects"] = Json::parse(R"([{"left_top":{"x":3,"y":4}}])");
    CheckCapture(capture, 1, 1280, 720);

    capture["detected_rects"] = Json::parse(R"([
        {"left_top":{"x":12.5,"y":20},"right_top":{"x":365,"y":24.25},
         "right_down":{"x":352.75,"y":642},"left_down":{"x":17,"y":651.5}},
        {"left_top":{"x":443,"y":38.25},"right_top":{"x":1122.5,"y":44},
         "right_down":{"x":1117,"y":619.25},"left_down":{"x":437.5,"y":622}}
    ])");
    CheckCapture(capture, 2, 1280, 720);
}

} // namespace
} // namespace sdk
} // namespace editor

int main() {
    try {
        editor::sdk::TestHardGrabPreviewRectangles();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
