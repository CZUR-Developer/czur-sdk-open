// Copyright (c) 2026 CZUR Tech. All rights reserved.
// SPDX-License-Identifier: Apache-2.0
#include "online_ai_image_step.h"

#include <chrono>
#include <atomic>
#include <iomanip>
#include <random>
#include <sstream>
#include <thread>
#include "sdk_json_utils.h"

namespace editor {
namespace sdk {

std::string NewOnlineAiClientRequestId() {
    static std::atomic<unsigned long long> sequence(0);
    std::random_device random;
    std::ostringstream id;
    id << "sdk-" << std::hex << std::setfill('0');
    for (int i = 0; i < 4; ++i) id << std::setw(8) << random();
    id << '-' << std::chrono::high_resolution_clock::now().time_since_epoch().count()
       << '-' << ++sequence;
    return id.str();
}

SdkImageEnhanceStepResult ExecuteOnlineAiImageStep(
    const ProviderBundle& providers, const SdkImageEnhanceStepRequest& request,
    std::size_t step_index, const std::function<bool()>& is_cancelled) {
    SdkImageEnhanceStepResult result;
    if (!providers.online_ai_provider) {
        result.code = ToCode(SdkStatusCode::ProviderNotReady);
        result.message = "Open AI provider is not available";
        return result;
    }
    Json metadata = Json::array();
    for (std::size_t page_index = 0; page_index < request.pages.size(); ++page_index) {
        if (is_cancelled()) {
            result.message = "cancelled locally; a submitted cloud request may still consume points";
            return result;
        }
        SdkOnlineAiRequest online;
        online.credentials.api_key = request.online_api_key;
        online.credentials.base_url = request.online_base_url;
        online.credentials.region = request.online_region;
        online.capability = NormalizeOnlineAiCapability(request.step.type);
        online.client_request_id = request.online_request_prefix + ":step:" + std::to_string(step_index + 1) +
                                   ":page:" + std::to_string(page_index + 1);
        online.input_path = request.pages[page_index].path;
        online.output_dir = request.output_dir + "/page-" + std::to_string(page_index + 1);
        online.options_json = request.step.params_json;
        SdkOnlineAiTaskSnapshot task = providers.online_ai_provider->Submit(online);
        if (!IsOkStatusCode(task.code) || task.task_id.empty()) {
            result.code = IsOkStatusCode(task.code) ? ToCode(SdkStatusCode::ProviderCallFailed) : task.code;
            result.message = task.message;
            return result;
        }
        const std::string online_task_id = task.task_id;
        struct TaskLease {
            std::shared_ptr<ISdkOnlineAiProvider> provider;
            std::string task_id;
            bool quiescent;
            TaskLease(const std::shared_ptr<ISdkOnlineAiProvider>& owner, const std::string& id)
                : provider(owner), task_id(id), quiescent(false) {}
            ~TaskLease() noexcept {
                if (quiescent) return;
                try {
                    provider->Cancel(task_id);
                    provider->WaitForQuiescence(task_id, -1);
                } catch (...) {
                    // The provider's actual active count remains the cleanup
                    // guard if its error path cannot complete the barrier.
                }
            }
        } lease(providers.online_ai_provider, online_task_id);
        while (!IsOnlineAiTaskTerminal(task)) {
            if (is_cancelled()) {
                providers.online_ai_provider->Cancel(online_task_id);
                lease.quiescent = providers.online_ai_provider->WaitForQuiescence(online_task_id, -1);
                result.message = "cancelled locally; a submitted cloud request may still consume points";
                return result;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            task = providers.online_ai_provider->Get(online_task_id);
            if (!IsOkStatusCode(task.code)) {
                providers.online_ai_provider->Cancel(online_task_id);
                break;
            }
        }
        lease.quiescent = providers.online_ai_provider->WaitForQuiescence(online_task_id, -1);
        if (!lease.quiescent) {
            result.code = ToCode(SdkStatusCode::ProviderCallFailed);
            result.message = "Open AI task did not reach the write quiescence boundary";
            return result;
        }
        if (!IsOkStatusCode(task.code) || task.status != "completed" || task.output_path.empty()) {
            result.code = IsOkStatusCode(task.code) ? ToCode(SdkStatusCode::ProviderCallFailed) : task.code;
            result.message = task.message.empty() ? "Open AI image step failed" : task.message;
            return result;
        }
        SdkImageEnhancePage page = request.pages[page_index];
        page.output_index = static_cast<int>(page_index + 1);
        page.path = task.output_path;
        Json page_metadata{{"capability", online.capability}, {"requestNo", task.cloud_request_id},
                           {"resultSchemaVersion", task.result_schema_version},
                           {"pointCost", task.point_cost}, {"pointStatus", task.point_status}};
        page.metadata_json = page_metadata.dump();
        result.pages.push_back(page);
        metadata.push_back(page_metadata);
    }
    result.processed = true;
    result.metadata_json = Json{{"runtime", "online"}, {"billing", "open_ai_points"}, {"pages", metadata}}.dump();
    return result;
}

} // namespace sdk
} // namespace editor
