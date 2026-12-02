// Copyright (c) 2026 CZUR Tech. All rights reserved.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

#include "sdk_provider_types.h"

namespace editor {
namespace sdk {

struct SdkOnlineAiCredentials {
    std::string api_key;
    std::string base_url;
    std::string region;
};

struct SdkOnlineAiRequest {
    SdkOnlineAiCredentials credentials;
    std::string client_request_id;
    std::string capability;
    std::string input_path;
    std::string output_dir;
    std::string options_json = "{}";
};

struct SdkOnlineAiTaskSnapshot {
    int code = ToCode(SdkStatusCode::Ok);
    std::string message = "ok";
    std::string task_id;
    std::string client_request_id;
    std::string capability;
    std::string status = "queued";
    std::string phase;
    int progress = 0;
    std::string cloud_status;
    std::string cloud_request_id;
    std::string result_schema_version;
    std::string result_json = "{}";
    std::int64_t point_cost = 0;
    std::string point_status;
    std::string output_path;
    std::vector<SdkCaptureAsset> assets;
    bool cancel_requested = false;
};

struct SdkOnlineAiCapabilitiesResult {
    int code = ToCode(SdkStatusCode::Ok);
    std::string message = "ok";
    // Cloud-authorized entries: capability, resultKind, pointCost, maxInputBytes.
    std::string capabilities_json = "[]";
    std::string result_schema_versions_json = "[]";
};

inline std::string NormalizeOnlineAiCapability(const std::string& capability) {
    if (capability == "document_rectify_enhance") return "doc_crop_enhance";
    if (capability == "remove_background_texture") return "doc_repair";
    return capability;
}

struct SdkOnlineAiCapabilityInfo {
    const char* capability;
    bool image;
    const char* title;
    const char* title_zh_cn;
};

static const SdkOnlineAiCapabilityInfo kSdkOnlineAiCapabilities[] = {
    {"doc_crop_enhance", true, "Document crop enhancement", "文档裁边/矫正增强"},
    {"remove_handwriting", true, "Remove handwriting", "去手写"},
    {"doc_repair", true, "Document repair", "文档修复"},
    {"remove_moire", true, "Remove moire", "去摩尔纹"},
    {"hd_enhance", true, "HD enhancement", "变清晰"},
    {"remove_watermark", true, "Remove watermark", "去水印"},
    {"document_denoise", true, "Document cleanup", "文档去污"},
    {"exam_enhance", true, "Exam paper enhancement", "试卷增强"},
    {"text_extract", false, "Text extraction", "文字提取"},
    {"handwriting_recognition", false, "Handwriting recognition", "手写识别"},
    {"picture_translation", false, "Picture translation", "图片翻译"},
    {"formula_recognition", false, "Formula recognition", "公式识别"},
    {"question_recognition", false, "Question recognition", "题目识别"},
    {"document_parse", false, "Document analysis", "文档分析"},
    {"id_card_recognition", false, "ID card recognition", "身份证识别"},
    {"social_security_card_recognition", false, "Social security card recognition", "社保卡识别"},
    {"hk_macau_travel_permit_recognition", false, "HK/Macau travel permit recognition", "港澳通行证识别"},
    {"degree_certificate_recognition", false, "Degree certificate recognition", "学位证识别"},
    {"vehicle_license_recognition", false, "Vehicle license recognition", "行驶证识别"},
    {"driver_license_recognition", false, "Driver license recognition", "驾驶证识别"},
    {"medical_report_recognition", false, "Medical report recognition", "医疗报告识别"},
    {"pharmaceutical_inspection_report_recognition", false, "Pharmaceutical inspection report recognition", "药品检验报告识别"},
    {"overseas_receipt_recognition", false, "Overseas receipt recognition", "海外票据识别"},
    {"vat_invoice_recognition", false, "VAT invoice recognition", "增值税发票识别"}
};

inline const SdkOnlineAiCapabilityInfo* FindOnlineAiCapability(const std::string& value) {
    const std::string capability = NormalizeOnlineAiCapability(value);
    for (std::size_t i = 0; i < sizeof(kSdkOnlineAiCapabilities) / sizeof(kSdkOnlineAiCapabilities[0]); ++i) {
        if (capability == kSdkOnlineAiCapabilities[i].capability) return &kSdkOnlineAiCapabilities[i];
    }
    return NULL;
}

inline bool IsOnlineAiImageCapability(const std::string& value) {
    const SdkOnlineAiCapabilityInfo* capability = FindOnlineAiCapability(value);
    return capability != NULL && capability->image;
}

inline bool IsOnlineAiOcrCapability(const std::string& value) {
    const SdkOnlineAiCapabilityInfo* capability = FindOnlineAiCapability(value);
    return capability != NULL && !capability->image;
}

inline bool IsOnlineAiTaskTerminal(const SdkOnlineAiTaskSnapshot& task) {
    return task.status == "completed" || task.status == "failed" || task.status == "cancelled";
}

} // namespace sdk
} // namespace editor
