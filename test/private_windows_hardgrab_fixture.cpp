// Copyright (c) 2026 CZUR Tech. All rights reserved.
// SPDX-License-Identifier: Apache-2.0

#include <string>

namespace {

typedef void (*DeviceActionCallback)(const char*, void*);
DeviceActionCallback action_callback = nullptr;
void* action_user_data = nullptr;
std::string capture_json;

} // namespace

extern "C" __declspec(dllexport) void czur_sdk_private_device_action_event_set_callback(
    DeviceActionCallback callback, void* user_data) {
    action_callback = callback;
    action_user_data = user_data;
}

extern "C" __declspec(dllexport) const char* czur_sdk_private_device_list_json(const char*) {
    return R"({"code":0,"devices":[{"device_id":"test-device"}]})";
}

extern "C" __declspec(dllexport) const char* czur_sdk_private_device_capture_json(const char*) {
    return capture_json.c_str();
}

extern "C" __declspec(dllexport) void czur_sdk_private_providers_free_string(const char*) {}

extern "C" __declspec(dllexport) void SetTestCaptureJson(const char* json) {
    capture_json = json;
}

extern "C" __declspec(dllexport) bool EmitTestDeviceAction(const char* json) {
    if (action_callback == nullptr) {
        return false;
    }
    action_callback(json, action_user_data);
    return true;
}
