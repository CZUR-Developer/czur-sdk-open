// Copyright (c) 2026 CZUR Tech. All rights reserved.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include "sdk_online_ai_types.h"

namespace editor {
namespace sdk {

class ISdkOnlineAiProvider {
public:
    virtual ~ISdkOnlineAiProvider() = default;
    virtual std::string ProviderName() const = 0;
    virtual SdkOnlineAiCapabilitiesResult ListCapabilities(const SdkOnlineAiCredentials& credentials) = 0;
    virtual SdkOnlineAiTaskSnapshot Submit(const SdkOnlineAiRequest& request) = 0;
    virtual SdkOnlineAiTaskSnapshot Get(const std::string& task_id) = 0;
    // Cancellation is local only; a submitted cloud request may still be charged.
    virtual SdkOnlineAiTaskSnapshot Cancel(const std::string& task_id) = 0;
    // True only after callbacks/network operations can no longer write task
    // files. A negative timeout waits indefinitely for that actual boundary.
    virtual bool WaitForQuiescence(const std::string& task_id, int timeout_ms) = 0;
    virtual std::size_t ActiveTaskCount() const = 0;
};

} // namespace sdk
} // namespace editor
