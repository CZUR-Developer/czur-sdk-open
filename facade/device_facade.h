// Copyright (c) 2026 CZUR Tech. All rights reserved.
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <string>
#include <vector>

#include "sdk_auth_types.h"
#include "sdk_provider_bundle.h"
#include "sdk_provider_types.h"

namespace editor {
namespace sdk {

struct DeviceListResult {
    int code = ToCode(SdkStatusCode::Ok);
    std::string message = "ok";
    std::vector<SdkDeviceDescriptor> devices;
};

struct DeviceGetResult {
    int code = ToCode(SdkStatusCode::Ok);
    std::string message = "ok";
    SdkDeviceDescriptor device;
};

class DeviceFacade {
public:
    explicit DeviceFacade(const ProviderBundle& providers);

    DeviceListResult ListDevices(const AuthContext& auth_context) const;
    DeviceGetResult GetDevice(const AuthContext& auth_context, const std::string& device_id) const;
    // Scope-only preflight for in-process cleanup; never opens/queries resolutions.
    DeviceGetResult CheckDeviceAccess(const AuthContext& auth_context, const std::string& device_id) const;
    // Normalize advertised output sizes before task admission. Unsupported devices
    // ignore target sizing; invalid advertised choices retain the Open diagnostics.
    int ApplyCaptureOutputCapabilities(const AuthContext& auth_context,
                                       SdkCaptureProfile* profile,
                                       std::string* message) const;
    SdkDeviceOpenResult OpenDevice(const AuthContext& auth_context, const SdkDeviceOpenRequest& request) const;
    SdkDeviceCloseResult CloseDevice(const AuthContext& auth_context, const SdkDeviceCloseRequest& request) const;
    SdkTrueColorModeResult SwitchTrueColorMode(const AuthContext& auth_context, const SdkTrueColorModeRequest& request) const;
    void CaptureStill(const AuthContext& auth_context, const SdkCaptureRequest& request, SdkCaptureCallback callback) const;
    SdkVideoStartResult StartVideo(const AuthContext& auth_context,
                                   const SdkVideoStartRequest& request,
                                   SdkVideoFrameCallback callback) const;
    SdkVideoStopResult StopVideo(const AuthContext& auth_context, const SdkVideoStopRequest& request) const;
    SdkVideoFormatResult SetVideoFormat(const AuthContext& auth_context, const SdkVideoFormatRequest& request) const;
    SdkVideoProfileResult SetVideoProfile(const AuthContext& auth_context, const SdkVideoProfileRequest& request) const;
    SdkTurnDetectResult SetTurnDetect(const AuthContext& auth_context, const SdkTurnDetectRequest& request) const;

private:
    bool IsDeviceAuthorized(const AuthContext& auth_context, const SdkDeviceDescriptor& device) const;
    DeviceGetResult LookupDevice(const AuthContext& auth_context, const std::string& device_id) const;

    ProviderBundle providers_;
};

} // namespace sdk
} // namespace editor
