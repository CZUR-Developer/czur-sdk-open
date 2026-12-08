// Copyright (c) 2026 CZUR Tech. All rights reserved.
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <limits>

#include "sdk_json_utils.h"
#include "sdk_provider_types.h"

namespace editor {
namespace sdk {

// Decode the Windows DLL acknowledgement strictly. In particular, an absent
// enabled field must never be interpreted as a successful request to turn off.
inline SdkTrueColorModeResult DecodeTrueColorModeResult(const Json& response) {
    SdkTrueColorModeResult result;
    result.code = ToCode(SdkStatusCode::ProviderCallFailed);
    result.message = "private true color mode response invalid";
    if (!response.is_object()) {
        return result;
    }
    const Json::const_iterator code = response.find("code");
    if (code == response.end() || !code->is_number_integer() ||
        *code < 0 || *code > (std::numeric_limits<int>::max)()) {
        return result;
    }
    const int status = code->get<int>();
    const Json::const_iterator applied = response.find("applied");
    const Json::const_iterator enabled = response.find("enabled");
    if (IsOkStatusCode(status) &&
        (applied == response.end() || !applied->is_boolean() ||
         enabled == response.end() || !enabled->is_boolean())) {
        return result;
    }
    result.code = status;
    const Json::const_iterator message = response.find("message");
    result.message = message != response.end() && message->is_string()
        ? message->get<std::string>() : (IsOkStatusCode(status) ? "ok" : "private device failed");
    if (IsOkStatusCode(status)) {
        result.applied = applied->get<bool>();
        result.enabled = enabled->get<bool>();
    }
    return result;
}

} // namespace sdk
} // namespace editor
