// Copyright (c) 2026 CZUR Tech. All rights reserved.
// SPDX-License-Identifier: Apache-2.0

#include <algorithm>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "command_application_service.h"
#include "mock_provider_factory.h"
#include "sdk_entitlement_policy.h"
#include "true_color_mode_result_json.h"

namespace editor {
namespace sdk {
namespace {

const char* const kMethod = "device.switchTrueColorMode";
const char* const kDevice = "mock-device-01";
const char* const kConnection = "true-color-contract";

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void RequireCode(const Json& response, SdkStatusCode code, const std::string& message) {
    Require(response.value("code", -1) == ToCode(code), message + ": " + response.dump());
}

class DelegatingDeviceProvider : public ISdkDeviceProvider {
public:
    explicit DelegatingDeviceProvider(std::shared_ptr<ISdkDeviceProvider> delegate) : delegate_(delegate) {}
    std::string ProviderName() const override { return "true-color-recording-provider"; }
    std::vector<SdkDeviceDescriptor> ListDevices() const override { return delegate_->ListDevices(); }
    SdkDeviceOpenResult GetDevice(const SdkDeviceOpenRequest& request) override { return delegate_->GetDevice(request); }
    SdkDeviceOpenResult OpenDevice(const SdkDeviceOpenRequest& request) override { return delegate_->OpenDevice(request); }
    SdkDeviceCloseResult CloseDevice(const SdkDeviceCloseRequest& request) override { return delegate_->CloseDevice(request); }
    void CaptureStill(const SdkCaptureRequest& request, SdkCaptureCallback callback) override {
        delegate_->CaptureStill(request, callback);
    }
    SdkVideoStartResult StartVideo(const SdkVideoStartRequest& request, SdkVideoFrameCallback callback) override {
        return delegate_->StartVideo(request, callback);
    }
    SdkVideoStopResult StopVideo(const SdkVideoStopRequest& request) override { return delegate_->StopVideo(request); }
    SdkVideoFormatResult SetVideoFormat(const SdkVideoFormatRequest& request) override { return delegate_->SetVideoFormat(request); }
    SdkVideoProfileResult SetVideoProfile(const SdkVideoProfileRequest& request) override { return delegate_->SetVideoProfile(request); }
    void SetDeviceActionEventSink(SdkDeviceActionEventCallback sink) override { delegate_->SetDeviceActionEventSink(sink); }
    void SetDeviceEventSink(SdkDeviceEventCallback sink) override { delegate_->SetDeviceEventSink(sink); }
protected:
    std::shared_ptr<ISdkDeviceProvider> delegate_;
};

class RecordingDeviceProvider : public DelegatingDeviceProvider {
public:
    explicit RecordingDeviceProvider(std::shared_ptr<ISdkDeviceProvider> delegate) : DelegatingDeviceProvider(delegate) {}
    SdkTrueColorModeResult SwitchTrueColorMode(const SdkTrueColorModeRequest& request) override {
        requests.push_back(request);
        if (throw_on_switch) throw std::runtime_error("injected true color error");
        if (malformed_success) {
            SdkTrueColorModeResult result;
            result.applied = report_applied;
            result.enabled = !request.enabled;
            return result;
        }
        if (failure != SdkStatusCode::Ok) {
            SdkTrueColorModeResult result;
            result.code = ToCode(failure);
            result.message = "injected true color failure";
            return result;
        }
        return delegate_->SwitchTrueColorMode(request);
    }
    std::vector<SdkTrueColorModeRequest> requests;
    SdkStatusCode failure = SdkStatusCode::Ok;
    bool throw_on_switch = false;
    bool malformed_success = false;
    bool report_applied = false;
};

class RecordingAuthProvider : public ISdkAuthProvider {
public:
    explicit RecordingAuthProvider(std::shared_ptr<ISdkAuthProvider> delegate) : delegate_(delegate) {}
    std::string ProviderName() const override { return "true-color-auth-provider"; }
    AuthValidateResult ValidateToken(const AuthValidateRequest& request) override { return Adjust(delegate_->ValidateToken(request)); }
    AuthRefreshResult CreateSession(const AuthValidateRequest& request) override { return Adjust(delegate_->CreateSession(request)); }
    AuthRefreshResult RefreshSession(const AuthRefreshRequest& request) override { return Adjust(delegate_->RefreshSession(request)); }
    SessionValidateResult ValidateSession(const SessionValidateRequest& request) override { return Adjust(delegate_->ValidateSession(request)); }
    AuthContextResult GetAuthContext(const AuthLookupRequest& request) override { return Adjust(delegate_->GetAuthContext(request)); }
    OfflineActivateResult ActivateOffline(const OfflineActivateRequest& request) override { return Adjust(delegate_->ActivateOffline(request)); }
    QuotaConsumeResult ConsumeQuota(const QuotaConsumeRequest& request) override {
        ++quota_calls;
        return delegate_->ConsumeQuota(request);
    }
    bool deny_capability = false;
    bool deny_device = false;
    int quota_calls = 0;
private:
    template <typename Result> Result Adjust(Result result) {
        if (deny_capability) {
            std::vector<std::string>& caps = result.auth_context.capabilities;
            caps.erase(std::remove(caps.begin(), caps.end(), kMethod), caps.end());
        }
        if (deny_device) {
            result.auth_context.device_scope.clear();
            SdkDeviceGrant other;
            other.vid = 1;
            other.pid = 2;
            result.auth_context.device_scope.push_back(other);
        }
        return result;
    }
    std::shared_ptr<ISdkAuthProvider> delegate_;
};

struct Fixture {
    Fixture() : providers(mock::CreateProviderBundle()),
                device(new RecordingDeviceProvider(providers.device_provider)),
                auth(new RecordingAuthProvider(providers.auth_provider)) {
        providers.device_provider = device;
        providers.auth_provider = auth;
        service.reset(new CommandApplicationService(SdkConfig(), providers));
        service->SetProviderNames(Json::object());
    }
    ~Fixture() { service->OnConnectionClosed(kConnection); }
    Json Call(const std::string& method, const Json& params = Json::object()) {
        return service->HandleRequest(kConnection, Json{{"request_id", method}, {"method", method}, {"params", params}});
    }
    void Bind() {
        RequireCode(Call("auth.create_session", Json{{"token", "mock-token"}}), SdkStatusCode::Ok, "session must bind");
    }
    void Open() {
        RequireCode(Call("device.open", Json{{"device_id", kDevice}}), SdkStatusCode::Ok, "device must open");
    }
    Json Switch(bool enabled) { return Call(kMethod, Json{{"device_id", kDevice}, {"enabled", enabled}}); }
    ProviderBundle providers;
    std::shared_ptr<RecordingDeviceProvider> device;
    std::shared_ptr<RecordingAuthProvider> auth;
    std::unique_ptr<CommandApplicationService> service;
};

void TestCapabilityDiscoveryAndEntitlement() {
    Fixture f;
    const Json response = f.Call("system.capabilities");
    RequireCode(response, SdkStatusCode::Ok, "capabilities must remain anonymous");
    bool found = false;
    for (const auto& item : response.at("data").at("methods")) {
        if (item.at("method") == kMethod) {
            found = true;
            Require(item.at("requires_session") == true, "switch must require a session");
        }
    }
    Require(found, "exact camelCase method must be discoverable");
    const SdkAccountType tiers[] = {SdkAccountType::Trial, SdkAccountType::Vip, SdkAccountType::Svip,
                                  SdkAccountType::SvipPlus, SdkAccountType::Custom};
    for (SdkAccountType tier : tiers) {
        const std::vector<std::string> caps = BuildEntitledCapabilities(tier);
        Require(std::find(caps.begin(), caps.end(), kMethod) != caps.end(), "basic device entitlement must include switch");
    }
    Require(CapabilityToEntitlementQuotaBucket(kMethod).empty(), "switch must not map to a quota bucket");
}

void TestAnonymousAndMissingCapabilityRejectedBeforeProvider() {
    Fixture anonymous;
    RequireCode(anonymous.Switch(true), SdkStatusCode::AuthRequired, "anonymous switch must fail");
    Require(anonymous.device->requests.empty(), "anonymous request must not reach provider");
    Fixture denied;
    denied.auth->deny_capability = true;
    denied.Bind();
    RequireCode(denied.Switch(true), SdkStatusCode::CapabilityNotAllowed, "missing capability must fail");
    Require(denied.device->requests.empty(), "missing capability must not reach provider");
}

void TestStrictParamsRejectedBeforeProvider() {
    Fixture f;
    f.Bind();
    const Json invalid[] = {
        Json::object(), Json{{"device_id", kDevice}}, Json{{"enabled", true}},
        Json{{"device_id", ""}, {"enabled", true}}, Json{{"device_id", 1}, {"enabled", true}},
        Json{{"device_id", nullptr}, {"enabled", true}}, Json{{"device_id", true}, {"enabled", true}},
        Json{{"device_id", kDevice}, {"enabled", nullptr}}, Json{{"device_id", kDevice}, {"enabled", "true"}},
        Json{{"device_id", kDevice}, {"enabled", 0}}, Json{{"device_id", kDevice}, {"enabled", Json::object()}},
        Json{{"device_id", kDevice}, {"enabled", Json::array()}}
    };
    for (const Json& params : invalid) {
        RequireCode(f.Call(kMethod, params), SdkStatusCode::InvalidParams, "invalid parameter types must fail");
    }
    Require(f.device->requests.empty(), "invalid params must not reach provider");
}

void TestDeviceScopeRejectedBeforeProvider() {
    Fixture f;
    f.auth->deny_device = true;
    f.Bind();
    RequireCode(f.Switch(true), SdkStatusCode::DeviceNotInAuthScope, "out-of-scope device must fail");
    Require(f.device->requests.empty(), "out-of-scope device must not reach provider");
}

void TestDeviceStateFailures() {
    Fixture f;
    f.Bind();
    RequireCode(f.Switch(true), SdkStatusCode::DeviceNotOpen, "unopened device must fail");
    const std::size_t calls_after_closed = f.device->requests.size();
    RequireCode(f.Call(kMethod, Json{{"device_id", "missing-device"}, {"enabled", true}}),
                SdkStatusCode::DeviceNotFound, "missing device must fail");
    RequireCode(f.Call("device.open", Json{{"device_id", "mock-device-02"}}), SdkStatusCode::Ok, "unsupported mock must open");
    RequireCode(f.Call(kMethod, Json{{"device_id", "mock-device-02"}, {"enabled", false}}),
                SdkStatusCode::DeviceModelUnsupported, "unsupported model must reject both directions");
    Require(f.device->requests.size() == calls_after_closed, "missing and unsupported devices must not reach switch provider");
}

void RequireFeatures(const Json& descriptor, bool image_transfer, bool true_color, const std::string& operation) {
    const Json features = descriptor.at("features");
    Require(features.at("image_transfer_protocol") == image_transfer, operation + " must preserve image transfer capability");
    Require(features.at("true_color_mode") == true_color, operation + " must report true color capability");
}

void TestFeaturesAndExplicitTargetsWithoutQuota() {
    Fixture f;
    f.Bind();
    Json response = f.Call("device.list");
    RequireCode(response, SdkStatusCode::Ok, "list must succeed");
    RequireFeatures(response.at("data").at("devices").at(0), true, true, "supported list");
    RequireFeatures(response.at("data").at("devices").at(1), false, false, "unsupported list");
    response = f.Call("device.get", Json{{"device_id", kDevice}});
    RequireCode(response, SdkStatusCode::Ok, "get must succeed");
    RequireFeatures(response.at("data"), true, true, "get");
    response = f.Call("device.open", Json{{"device_id", kDevice}});
    RequireCode(response, SdkStatusCode::Ok, "open must succeed");
    RequireFeatures(response.at("data"), true, true, "open");
    const int quota_before = f.auth->quota_calls;
    for (bool enabled : {true, false, false}) {
        response = f.Switch(enabled);
        RequireCode(response, SdkStatusCode::Ok, "explicit target must succeed");
        const Json data = response.at("data");
        Require(data.at("device_id") == kDevice && data.at("enabled") == enabled && data.at("applied") == true,
                "success must echo accepted explicit target, not toggle");
        Require(f.device->requests.back().enabled == enabled, "provider must receive exact target");
        RequireFeatures(f.Call("device.get", Json{{"device_id", kDevice}}).at("data"), true, true,
                        "switch must not mutate capability");
    }
    Require(f.auth->quota_calls == quota_before, "switch must not consume quota");
}

void TestPreviewRemainsRunningDuringSwitch() {
    Fixture f;
    f.Bind();
    f.Open();
    const Json started = f.Call("video.start", Json{{"device_id", kDevice}});
    RequireCode(started, SdkStatusCode::Ok, "preview must start");
    Require(f.service->ActiveStreamCount() == 1, "one preview must exist");
    RequireCode(f.Switch(true), SdkStatusCode::Ok, "switch during preview must succeed");
    RequireCode(f.Switch(false), SdkStatusCode::Ok, "switch off during preview must succeed");
    Require(f.service->ActiveStreamCount() == 1, "switch must not stop or recreate preview");
    const std::string stream_id = started.at("data").at("stream_id");
    const std::string token = started.at("data").at("session_token");
    Require(IsOkStatusCode(f.service->ValidateVideoStream(token, stream_id).code),
            "original preview binding must remain valid");
    RequireCode(f.Call("video.stop", Json{{"device_id", kDevice}}), SdkStatusCode::Ok, "preview must stop normally");
}

void TestProviderFailureAndExceptionSurfaceAsErrors() {
    Fixture f;
    f.Bind();
    f.Open();
    f.device->failure = SdkStatusCode::ProviderCallFailed;
    RequireCode(f.Switch(true), SdkStatusCode::ProviderCallFailed, "provider failure must not become success");
    f.device->failure = SdkStatusCode::DeviceBusy;
    RequireCode(f.Switch(false), SdkStatusCode::DeviceBusy, "active capture busy must propagate");
    f.device->failure = SdkStatusCode::Ok;
    f.device->malformed_success = true;
    RequireCode(f.Switch(true), SdkStatusCode::ProviderCallFailed, "Ok without applied must not claim success");
    f.device->report_applied = true;
    RequireCode(f.Switch(true), SdkStatusCode::ProviderCallFailed, "Ok with wrong target echo must not claim success");
    f.device->malformed_success = false;
    f.device->throw_on_switch = true;
    RequireCode(f.Switch(true), SdkStatusCode::InternalError, "provider exception must become bounded error");
}

void TestPrivateAcknowledgementRequiresExplicitFields() {
    const Json invalid[] = {
        Json(), Json::array(), Json::object(),
        Json{{"applied", true}, {"enabled", false}},
        Json{{"code", nullptr}, {"applied", true}, {"enabled", false}},
        Json{{"code", "0"}, {"applied", true}, {"enabled", false}},
        Json{{"code", false}, {"applied", true}, {"enabled", false}},
        Json{{"code", 0.0}, {"applied", true}, {"enabled", false}},
        Json{{"code", -1}, {"applied", true}, {"enabled", false}},
        Json{{"code", (std::numeric_limits<std::uint64_t>::max)()}, {"applied", true}, {"enabled", false}},
        Json{{"code", (std::numeric_limits<std::int64_t>::max)()}, {"applied", true}, {"enabled", false}},
        Json{{"code", static_cast<std::int64_t>((std::numeric_limits<int>::max)()) + 1},
             {"applied", true}, {"enabled", false}},
        Json{{"code", 0}, {"enabled", false}},
        Json{{"code", 0}, {"applied", 1}, {"enabled", false}},
        Json{{"code", 0}, {"applied", true}},
        Json{{"code", 0}, {"applied", true}, {"enabled", nullptr}},
        Json{{"code", 0}, {"applied", true}, {"enabled", 0}},
        Json{{"code", 0}, {"applied", true}, {"enabled", "false"}}
    };
    for (const Json& response : invalid) {
        const SdkTrueColorModeResult result = DecodeTrueColorModeResult(response);
        Require(result.code == ToCode(SdkStatusCode::ProviderCallFailed) && !result.applied,
                "malformed DLL acknowledgement must not implicitly acknowledge turning off: " + response.dump());
    }
    const SdkTrueColorModeResult off = DecodeTrueColorModeResult(Json{{"code", 0}, {"applied", true}, {"enabled", false}});
    Require(IsOkStatusCode(off.code) && off.applied && !off.enabled,
            "explicit successful false acknowledgement must remain valid");
    const SdkTrueColorModeResult on = DecodeTrueColorModeResult(Json{{"code", 0}, {"applied", true}, {"enabled", true}});
    Require(IsOkStatusCode(on.code) && on.applied && on.enabled,
            "explicit successful true acknowledgement must remain valid");
    const SdkTrueColorModeResult failure = DecodeTrueColorModeResult(Json{{"code", 1203}, {"message", "device not open"}});
    Require(failure.code == ToCode(SdkStatusCode::DeviceNotOpen) && !failure.applied && failure.message == "device not open",
            "valid DLL failure must propagate without success-only flags");
}

void TestProviderReadinessAndDescriptorDefaults() {
    Require(!SdkDeviceDescriptor().true_color_mode, "absent true color capability must default to false");
    DeviceFacade facade{ProviderBundle()};
    SdkTrueColorModeRequest request;
    request.device_id = kDevice;
    Require(facade.SwitchTrueColorMode(AuthContext(), request).code == ToCode(SdkStatusCode::ProviderNotReady),
            "missing provider must fail without crashing");
    request.device_id.clear();
    Require(facade.SwitchTrueColorMode(AuthContext(), request).code == ToCode(SdkStatusCode::InvalidParams),
            "direct facade call must reject empty device ID");
}

void TestDefaultProviderMethodRemainsUnsupported() {
    const ProviderBundle providers = mock::CreateProviderBundle();
    DelegatingDeviceProvider legacy(providers.device_provider);
    SdkTrueColorModeRequest request;
    request.device_id = kDevice;
    request.enabled = true;
    const SdkTrueColorModeResult result = legacy.SwitchTrueColorMode(request);
    Require(result.code == ToCode(SdkStatusCode::UnsupportedMethod) && !result.applied,
            "provider without override must explicitly reject new method");
}

} // namespace
} // namespace sdk
} // namespace editor

int main() {
    try {
        editor::sdk::TestCapabilityDiscoveryAndEntitlement();
        editor::sdk::TestAnonymousAndMissingCapabilityRejectedBeforeProvider();
        editor::sdk::TestStrictParamsRejectedBeforeProvider();
        editor::sdk::TestDeviceScopeRejectedBeforeProvider();
        editor::sdk::TestDeviceStateFailures();
        editor::sdk::TestFeaturesAndExplicitTargetsWithoutQuota();
        editor::sdk::TestPreviewRemainsRunningDuringSwitch();
        editor::sdk::TestProviderFailureAndExceptionSurfaceAsErrors();
        editor::sdk::TestPrivateAcknowledgementRequiresExplicitFields();
        editor::sdk::TestProviderReadinessAndDescriptorDefaults();
        editor::sdk::TestDefaultProviderMethodRemainsUnsupported();
        std::cout << "sdk_open_device_true_color_mode_test passed (11 scenarios)" << std::endl;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "sdk_open_device_true_color_mode_test failed: " << error.what() << std::endl;
        return 1;
    }
}
