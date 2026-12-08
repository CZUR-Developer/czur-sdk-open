// Copyright (c) 2026 CZUR Tech. All rights reserved.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <functional>
#include "sdk_provider_bundle.h"

namespace editor {
namespace sdk {

// Generated once per parent task, then retained for every retry of its pages.
std::string NewOnlineAiClientRequestId();

SdkImageEnhanceStepResult ExecuteOnlineAiImageStep(
    const ProviderBundle& providers, const SdkImageEnhanceStepRequest& request,
    std::size_t step_index, const std::function<bool()>& is_cancelled);

} // namespace sdk
} // namespace editor
