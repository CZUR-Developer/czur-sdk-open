// Copyright (c) 2026 CZUR Tech. All rights reserved.
// SPDX-License-Identifier: Apache-2.0
#include <chrono>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>

#include "command_application_service.h"
#include "mock_provider_factory.h"
#include "online_ai_image_step.h"
#include "sdk_entitlement_policy.h"
#include "sdk_runtime_paths.h"

namespace editor {
namespace sdk {
namespace {

void Require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

Json Request(const std::string& id, const std::string& method, const Json& params = Json::object()) {
    return Json{{"request_id", id}, {"method", method}, {"params", params}};
}

class TestAuthProvider : public ISdkAuthProvider {
public:
    std::string ProviderName() const override { return "online-ai-test-auth"; }
    AuthContext Context(const std::string& key) const {
        AuthContext context;
        context.is_valid = true;
        context.account_type = SdkAccountType::Trial;
        context.account_type_code = AccountTypeCode(context.account_type);
        context.license_mode = key == "offline" ? "offline_api_key" : "online_api_key";
        context.capabilities = BuildEntitledCapabilities(context.account_type);
        return context;
    }
    AuthValidateResult ValidateToken(const AuthValidateRequest& request) override {
        AuthValidateResult result;
        result.auth_context = Context(request.token);
        return result;
    }
    AuthRefreshResult CreateSession(const AuthValidateRequest& request) override {
        AuthRefreshResult result;
        result.auth_context = Context(request.token);
        result.session_token = "session:" + request.token;
        return result;
    }
    AuthRefreshResult RefreshSession(const AuthRefreshRequest&) override { return AuthRefreshResult(); }
    SessionValidateResult ValidateSession(const SessionValidateRequest&) override { return SessionValidateResult(); }
    AuthContextResult GetAuthContext(const AuthLookupRequest&) override { return AuthContextResult(); }
    OfflineActivateResult ActivateOffline(const OfflineActivateRequest&) override { return OfflineActivateResult(); }
    QuotaConsumeResult ConsumeQuota(const QuotaConsumeRequest&) override { ++consume_count; return QuotaConsumeResult(); }
    int consume_count = 0;
};

class TestOnlineProvider : public ISdkOnlineAiProvider {
public:
    std::string ProviderName() const override { return "online-ai-test"; }
    SdkOnlineAiCapabilitiesResult ListCapabilities(const SdkOnlineAiCredentials&) override {
        SdkOnlineAiCapabilitiesResult result;
        result.result_schema_versions_json = "[\"legacy\",\"1.0\"]";
        result.capabilities_json = "[{\"capability\":\"text_extract\",\"resultKind\":\"STRUCTURED\",\"pointCost\":1},"
                                   "{\"capability\":\"doc_crop_enhance\",\"resultKind\":\"IMAGE\",\"pointCost\":1},"
                                   "{\"capability\":\"hd_enhance\",\"resultKind\":\"IMAGE\",\"pointCost\":1},"
                                   "{\"capability\":\"document_denoise\",\"resultKind\":\"IMAGE\",\"pointCost\":1},"
                                   "{\"capability\":\"exam_enhance\",\"resultKind\":\"IMAGE\",\"pointCost\":1},"
                                   "{\"capability\":\"document_parse\",\"resultKind\":\"STRUCTURED\",\"pointCost\":1},"
                                   "{\"capability\":\"medical_report_recognition\",\"resultKind\":\"STRUCTURED\",\"pointCost\":1},"
                                   "{\"capability\":\"pharmaceutical_inspection_report_recognition\",\"resultKind\":\"STRUCTURED\",\"pointCost\":1},"
                                   "{\"capability\":\"overseas_receipt_recognition\",\"resultKind\":\"STRUCTURED\",\"pointCost\":1},"
                                   "{\"capability\":\"vat_invoice_recognition\",\"resultKind\":\"STRUCTURED\",\"pointCost\":1},"
                                   "{\"capability\":\"generate_id_photo\",\"resultKind\":\"IMAGE\",\"pointCost\":1}]";
        return result;
    }
    SdkOnlineAiTaskSnapshot Submit(const SdkOnlineAiRequest& request) override {
        std::lock_guard<std::mutex> lock(mu);
        requests.push_back(request);
        const std::string key = request.credentials.api_key + ":" + request.client_request_id;
        if (by_request.count(key)) return tasks[by_request[key]];
        SdkOnlineAiTaskSnapshot task;
        task.task_id = "online-test-" + std::to_string(tasks.size() + 1);
        task.client_request_id = request.client_request_id;
        task.capability = request.capability;
        task.status = hold ? "running" : "completed";
        task.cloud_status = hold ? "RUNNING" : "SUCCESS";
        task.result_schema_version = "1.0";
        task.point_cost = 1;
        task.point_status = "RESERVED"; // Business success must not be rejected during settlement.
        task.result_json = "{\"fullText\":\"sample\",\"blocks\":[{\"text\":\"sample\",\"region\":{\"x\":1,\"y\":2,\"width\":3,\"height\":4}}]}";
        EnsureDirectoryRecursive(request.output_dir);
        task.output_path = JoinPath(request.output_dir, IsOnlineAiImageCapability(request.capability) ? "output.jpg" : "output.json");
        std::ofstream output(task.output_path.c_str(), std::ios::binary);
        if (IsOnlineAiImageCapability(request.capability)) {
            std::ifstream input(request.input_path.c_str(), std::ios::binary);
            output << input.rdbuf();
        } else output << task.result_json;
        SdkCaptureAsset asset;
        asset.asset_id = "result";
        asset.kind = "online_result";
        asset.path = task.output_path;
        asset.content_type = IsOnlineAiImageCapability(request.capability) ? "image/jpeg" : "application/json";
        task.assets.push_back(asset);
        if (!IsOnlineAiImageCapability(request.capability)) {
            Json payload = Json::parse(task.result_json);
            payload["translatedImage"] = Json{{"objectId", "1234567890123456789"}, {"accessUrl", "https://cloud.invalid/signed"}, {"accessUrlExpireAt", 1}};
            payload["missingArtifact"] = Json{{"accessUrl", "https://cloud.invalid/missing"}};
            task.result_json = payload.dump();
            asset.asset_id = "translated";
            asset.kind = "translatedImage";
            asset.path = request.input_path;
            asset.content_type = "image/jpeg";
            task.assets.push_back(asset);
        }
        tasks[task.task_id] = task;
        by_request[key] = task.task_id;
        return task;
    }
    SdkOnlineAiTaskSnapshot Get(const std::string& task_id) override {
        std::lock_guard<std::mutex> lock(mu);
        ++get_count;
        return tasks.at(task_id);
    }
    SdkOnlineAiTaskSnapshot Cancel(const std::string& task_id) override {
        std::lock_guard<std::mutex> lock(mu);
        SdkOnlineAiTaskSnapshot& task = tasks.at(task_id);
        if (task.status != "completed") {
            task.status = "cancelled";
            task.cancel_requested = true;
            task.assets.clear();
        }
        return task;
    }
    bool WaitForQuiescence(const std::string&, int) override { return true; }
    std::size_t ActiveTaskCount() const override {
        std::lock_guard<std::mutex> lock(mu);
        return writer_active ? 1 : 0;
    }
    mutable std::mutex mu;
    std::vector<SdkOnlineAiRequest> requests;
    std::map<std::string, SdkOnlineAiTaskSnapshot> tasks;
    std::map<std::string, std::string> by_request;
    bool hold = false;
    bool writer_active = false;
    int get_count = 0;
};

void TestCommands(const std::string& input) {
    ProviderBundle providers = mock::CreateProviderBundle();
    std::shared_ptr<TestAuthProvider> auth(new TestAuthProvider());
    std::shared_ptr<TestOnlineProvider> online(new TestOnlineProvider());
    providers.auth_provider = auth;
    providers.online_ai_provider = online;
    CommandApplicationService service(SdkConfig(), providers);
    Require(service.HandleRequest("a", Request("auth", "auth.create_session", Json{{"token", "key-a"}}))["code"] == 0, "online session");
    const Json catalog = service.HandleRequest("a", Request("catalog", "ocr.online_capabilities"));
    Require(catalog["code"] == 0 && catalog["data"]["capabilities"].size() == 6, "only supported and cloud-authorized OCR is listed");
    const Json image_catalog = service.HandleRequest("a", Request("images", "image.enhance_capabilities"));
    int online_count = 0;
    int available_count = 0;
    for (Json::const_iterator it = image_catalog["data"]["providers"][0]["capabilities"].begin(); it != image_catalog["data"]["providers"][0]["capabilities"].end(); ++it) {
        if (it->value("runtime", std::string()) == "online") { ++online_count; if (it->value("available", false)) ++available_count; }
    }
    Require(online_count == 6 && available_count == 3, "six image capabilities use actual scope discovery");
    Require(!IsOnlineAiImageCapability("hd_enhance") && !IsOnlineAiImageCapability("remove_watermark"),
            "removed online image capabilities are rejected by the SDK catalog");
    for (Json::const_iterator it = image_catalog["data"]["providers"][0]["capabilities"].begin();
         it != image_catalog["data"]["providers"][0]["capabilities"].end(); ++it) {
        Require(it->value("type", std::string()) != "hd_enhance" &&
                    it->value("type", std::string()) != "remove_watermark",
                "removed online image capabilities are not exposed");
    }
    const Json submit = service.HandleRequest("a", Request("submit", "ocr.online_recognize", Json{{"input_path", input}, {"options", Json{{"languageType", "AUTO_DETECT"}}}}));
    Require(submit["code"] == 0 && submit["data"]["task"]["status"] == "completed", "online OCR works for Trial without local VIP gate");
    Require(submit["data"]["task"]["point_status"] == "RESERVED", "success is independent of delayed point settlement");
    Require(submit["data"]["task"]["result"]["translatedImage"]["accessUrl"] == submit["data"]["task"]["assets"][1]["url"], "cloud artifact URLs become local authenticated asset URLs");
    Require(submit["data"]["task"]["result"]["missingArtifact"].find("accessUrl") == submit["data"]["task"]["result"]["missingArtifact"].end(), "missing local artifacts never fall back to cloud URLs");
    const std::string task_id = submit["data"]["task_id"];
    Require(service.ResolveAsset("session:key-a", task_id, "result").code == 0, "completed asset accessible by owner");
    const Json second = service.HandleRequest("a", Request("submit", "ocr.online_recognize", Json{{"input_path", input}}));
    Require(second["code"] == 0 && online->requests[0].client_request_id != online->requests[1].client_request_id, "omitted client ids are globally unique even for repeated command request id");
    for (const char* capability : {"medical_report_recognition", "pharmaceutical_inspection_report_recognition",
                                   "overseas_receipt_recognition", "vat_invoice_recognition", "document_parse"}) {
        const Json recognized = service.HandleRequest("a", Request(capability, "ocr.online_recognize",
            Json{{"input_path", input}, {"capability", capability}}));
        Require(recognized["code"] == 0 && recognized["data"]["task"]["capability"] == capability &&
                recognized["data"]["task"]["status"] == "completed" &&
                online->requests.back().capability == capability,
                std::string("structured capability dispatches unchanged: ") + capability);
    }
    Require(service.HandleRequest("a", Request("wrong-kind", "ocr.online_recognize",
        Json{{"input_path", input}, {"capability", "exam_enhance"}}))["code"] == ToCode(SdkStatusCode::InvalidParams),
        "new image capability is not accepted as OCR");
    Require(service.HandleRequest("a", Request("bad", "ocr.online_recognize", Json{{"input_path", input}, {"capability", "generate_id_photo"}}))["code"] == ToCode(SdkStatusCode::InvalidParams), "excluded capability rejected");
    Require(service.HandleRequest("a", Request("bad-options", "ocr.online_recognize", Json{{"input_path", input}, {"options", "bad"}}))["code"] == ToCode(SdkStatusCode::InvalidParams), "nonobject options rejected");
    service.HandleRequest("b", Request("auth-b", "auth.create_session", Json{{"token", "key-b"}}));
    Require(service.HandleRequest("b", Request("steal", "ocr.online_get", Json{{"task_id", task_id}}))["code"] == ToCode(SdkStatusCode::CapabilityNotAllowed), "cross-connection get denied");
    service.HandleRequest("a", Request("rebind", "auth.create_session", Json{{"token", "key-b"}}));
    Require(service.ResolveAsset("session:key-b", task_id, "result").code != 0, "key rebind revokes old online asset index");
    Require(service.HandleRequest("a", Request("old-task", "ocr.online_get", Json{{"task_id", task_id}}))["code"] != 0, "key rebind revokes old task ownership");
    service.HandleRequest("offline", Request("offline-auth", "auth.create_session", Json{{"token", "offline"}}));
    Require(service.HandleRequest("offline", Request("offline-run", "ocr.online_recognize", Json{{"input_path", input}}))["code"] == ToCode(SdkStatusCode::CapabilityNotAllowed), "offline key never reaches Open AI");
    Require(auth->consume_count == 0, "online OCR never confirms legacy quota");
    online->hold = true;
    online->writer_active = true;
    const Json running = service.HandleRequest("a", Request("hold", "ocr.online_recognize", Json{{"input_path", input}}));
    const Json cancel = service.HandleRequest("a", Request("cancel", "ocr.online_cancel", Json{{"task_id", running["data"]["task_id"]}}));
    Require(cancel["data"]["cancellation_scope"] == "local", "cancel explicitly local");
    Require(service.HandleRequest("a", Request("cleanup", "storage.cleanup_temp"))["code"] == ToCode(SdkStatusCode::StorageBusy), "cancelled snapshot does not permit cleanup while actual writer active");
    online->writer_active = false;
    service.ShutdownActiveSessions();
}

void TestImageTasks(const std::string& input, const std::string& output) {
    ProviderBundle providers = mock::CreateProviderBundle();
    std::shared_ptr<TestAuthProvider> auth(new TestAuthProvider());
    std::shared_ptr<TestOnlineProvider> online(new TestOnlineProvider());
    providers.auth_provider = auth;
    providers.online_ai_provider = online;
    std::string previous;
    const char* requested[] = {"document_rectify_enhance", "document_rectify_enhance",
                              "document_denoise", "exam_enhance"};
    const char* canonical[] = {"doc_crop_enhance", "doc_crop_enhance",
                              "document_denoise", "exam_enhance"};
    for (std::size_t instance = 0; instance < sizeof(requested) / sizeof(requested[0]); ++instance) {
        ImageEnhanceTaskService service(providers);
        SdkImageEnhanceTaskRequest request;
        request.connection_id = "image";
        request.online_api_key = "key-a";
        request.online_region = "global";
        request.confirm_online_enhance_quota = false;
        request.input_paths.push_back(input);
        request.output_dir = JoinPath(output, "image-" + std::to_string(instance));
        SdkImageEnhanceStep step;
        step.type = requested[instance];
        request.pipeline.steps.push_back(step);
        const SdkImageEnhanceTaskResult start = service.StartTask(request);
        Require(start.code == 0, "online image task accepted");
        SdkImageEnhanceTaskSnapshot task;
        for (int n = 0; n < 100; ++n) {
            task = service.GetTask("image", start.task_id);
            if (task.status == "completed" || task.status == "failed") break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        Require(task.status == "completed", "online image task completes: " + task.error);
        service.CancelAndWait();
        const std::string id = online->requests.back().client_request_id;
        Require(id != previous, "different task-service instances cannot collide on cloud idempotency");
        previous = id;
        Require(online->requests.back().capability == canonical[instance],
                "legacy aliases normalize and new capabilities reach Open AI unchanged");
        Require(online->requests.back().credentials.region == "global", "verified region reaches online image provider");
    }
    {
        CaptureTaskService capture(providers);
        CaptureTaskStartRequest request;
        request.connection_id = "capture-online";
        request.device_id = "test-online-device";
        request.online_api_key = "key-a";
        request.online_region = "global";
        request.confirm_online_enhance_quota = false;
        request.output_dir = JoinPath(output, "capture-online");
        request.profile.page_processing = "keep_original";
        request.profile.color_mode = "no_optimize";
        request.profile.output_format = "jpg";
        request.raw_capture.captured = true;
        request.raw_capture.original_path = input;
        request.raw_capture.output_path = input;
        request.raw_capture.content_type = "image/jpeg";
        request.raw_capture.width = 10;
        request.raw_capture.height = 10;
        request.auth_context = auth->Context("key-a");
        SdkImageEnhanceStep step;
        step.type = "doc_crop_enhance";
        request.pipeline.steps.push_back(step);
        const std::size_t before = online->requests.size();
        const CaptureTaskStartResult reserved = capture.ReserveTask(request);
        Require(reserved.code == 0, "capture with Open AI pipeline reserves");
        Require(capture.StartReservedTask(reserved.task.task_id).code == 0, "capture task starts");
        CaptureTaskSnapshot task;
        for (int n = 0; n < 200; ++n) {
            task = capture.GetTask(request.connection_id, reserved.task.task_id);
            if (task.status == "completed" || task.status == "succeeded" || task.status == "failed") break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        capture.CancelAndWait();
        Require(task.status == "completed" || task.status == "succeeded", "capture Open AI pipeline succeeds: " + task.message);
        Require(online->requests.size() == before + 1 && online->requests.back().capability == "doc_crop_enhance", "capture enhancement uses online provider");
        Require(online->requests.back().credentials.region == "global", "verified region reaches capture enhancement provider");
    }
    Require(auth->consume_count == 0, "Open image tasks do not consume legacy quotas");
    Require(NewOnlineAiClientRequestId() != NewOnlineAiClientRequestId(), "request namespaces unique");
}

} // namespace
} // namespace sdk
} // namespace editor

int main(int argc, char** argv) {
    try {
        using namespace editor::sdk;
        const std::string directory = argc > 1 ? argv[1] : "/tmp/czur-online-ai-contract";
        Require(EnsureDirectoryRecursive(directory), "create test directory");
        const std::string input = JoinPath(directory, "input.jpg");
        std::ofstream(input.c_str(), std::ios::binary) << "fake-jpeg-test-payload";
        TestCommands(input);
        TestImageTasks(input, directory);
        std::cout << "online AI command and image task contract checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
