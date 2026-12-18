// Copyright (c) 2026 CZUR Tech. All rights reserved.
// SPDX-License-Identifier: Apache-2.0

#include "command_application_service.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <exception>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>
#include <sys/stat.h>
#include <thread>
#include <utility>

#include "sdk_runtime_paths.h"
#include "image_enhance_workflow_store.h"
#include "online_ai_image_step.h"
#include "sdk_entitlement_policy.h"
#include "sdk_logger.h"
#include "sdk_ocr_language.h"

namespace editor {
namespace sdk {

namespace {

std::string GetOptionalStringField(const Json& obj, const char* key) {
    const auto it = obj.find(key);
    if (it != obj.end() && it->is_string()) {
        return it->get<std::string>();
    }
    return "";
}

Json GetOptionalObjectField(const Json& obj, const char* key) {
    const auto it = obj.find(key);
    if (it != obj.end() && it->is_object()) {
        return *it;
    }
    return Json::object();
}

std::vector<std::string> GetOptionalStringArrayField(const Json& obj, const char* key) {
    std::vector<std::string> values;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->is_array()) {
        return values;
    }
    for (Json::const_iterator value_it = it->begin(); value_it != it->end(); ++value_it) {
        if (value_it->is_string()) {
            values.push_back(value_it->get<std::string>());
        }
    }
    return values;
}

bool FileExists(const std::string& path) {
    struct stat st;
    return !path.empty() && ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool DirectoryExists(const std::string& path) {
    struct stat st;
    return !path.empty() && ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

uint64_t FileSize(const std::string& path) {
    struct stat st;
    if (path.empty() || ::stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        return 0;
    }
    return static_cast<uint64_t>(st.st_size);
}

std::string BuildDefaultAssetBaseUrl(const SdkConfig& config) {
    return BuildSdkAssetBaseUrl(config);
}

// 硬拍没有前端 request_id，使用设备和触发时间生成配额幂等 key；
// 同一次硬拍事件重复分发时不应重复扣减 capture.take 配额。
std::string BuildHardGrabQuotaRequestId(const SdkDeviceActionEvent& event) {
    std::ostringstream oss;
    oss << "hardgrab:" << event.device_id << ":" << event.timestamp_ms;
    return oss.str();
}

std::string NormalizeLower(std::string value) {
    for (std::string::iterator it = value.begin(); it != value.end(); ++it) {
        *it = static_cast<char>(std::tolower(static_cast<unsigned char>(*it)));
    }
    return value;
}

bool HasOnlineImageEnhanceApiKey(const AuthorizationService::SessionResult& session_result) {
    return session_result.auth_context.license_mode == "online_api_key" && !session_result.token.empty();
}

bool PipelineHasOnlineAi(const SdkImageEnhancePipeline& pipeline) {
    for (std::vector<SdkImageEnhanceStep>::const_iterator it = pipeline.steps.begin(); it != pipeline.steps.end(); ++it) {
        if (it->enabled && IsOnlineAiImageCapability(it->type)) return true;
    }
    return false;
}

SdkAccountType RequiredOpenEnhanceTier(const SdkImageEnhancePipeline& pipeline) {
    SdkImageEnhancePipeline local = pipeline;
    for (std::vector<SdkImageEnhanceStep>::iterator it = local.steps.begin(); it != local.steps.end(); ++it) {
        if (IsOnlineAiImageCapability(it->type)) it->enabled = false;
    }
    return RequiredTierForEnhancePipeline(local);
}

std::string ProviderNameOrEmpty(const Json& provider_names, const char* key) {
    if (!provider_names.is_object()) {
        return "";
    }
    Json::const_iterator it = provider_names.find(key);
    return it != provider_names.end() && it->is_string() ? it->get<std::string>() : std::string();
}

bool IsWindowsDriveOnlyPath(const std::string& path) {
#if defined(_WIN32)
    return path.size() == 2 &&
           std::isalpha(static_cast<unsigned char>(path[0])) &&
           path[1] == ':';
#else
    (void)path;
    return false;
#endif
}

bool IsWindowsDriveRootLikePath(const std::string& path) {
#if defined(_WIN32)
    if (path.size() < 3 ||
        !std::isalpha(static_cast<unsigned char>(path[0])) ||
        path[1] != ':') {
        return false;
    }
    for (std::string::size_type i = 2; i < path.size(); ++i) {
        if (path[i] != '/' && path[i] != '\\') {
            return false;
        }
    }
    return true;
#else
    (void)path;
    return false;
#endif
}

std::string NormalizeDirectoryHintPath(const std::string& path) {
#if defined(_WIN32)
    if (IsWindowsDriveOnlyPath(path) || IsWindowsDriveRootLikePath(path)) {
        return path.substr(0, 2) + "\\";
    }
    if (path.size() > 2 &&
        std::isalpha(static_cast<unsigned char>(path[0])) &&
        path[1] == ':') {
        std::string normalized = path.substr(0, 2) + "\\";
        std::string::size_type i = 2;
        while (i < path.size() && (path[i] == '/' || path[i] == '\\')) {
            ++i;
        }
        bool last_was_separator = true;
        for (; i < path.size(); ++i) {
            const char ch = path[i];
            if (ch == '/' || ch == '\\') {
                if (!last_was_separator) {
                    normalized.push_back('\\');
                    last_was_separator = true;
                }
            } else {
                normalized.push_back(ch);
                last_was_separator = false;
            }
        }
        return normalized;
    }
#endif
    return path;
}

bool IsWindowsDriveRootDirectory(const std::string& path) {
#if defined(_WIN32)
    return IsWindowsDriveOnlyPath(path) || IsWindowsDriveRootLikePath(path);
#else
    (void)path;
    return false;
#endif
}

bool IsWindowsDriveRelativePath(const std::string& path) {
#if defined(_WIN32)
    return path.size() > 2 &&
           std::isalpha(static_cast<unsigned char>(path[0])) &&
           path[1] == ':' &&
           path[2] != '/' &&
           path[2] != '\\';
#else
    (void)path;
    return false;
#endif
}

bool HasInvalidWindowsPathChar(const std::string& path) {
#if defined(_WIN32)
    for (std::string::size_type i = 0; i < path.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(path[i]);
        if (ch < 32) {
            return true;
        }
        if (path[i] == ':' && !(i == 1 && std::isalpha(static_cast<unsigned char>(path[0])))) {
            return true;
        }
        if (path[i] == '<' || path[i] == '>' || path[i] == '"' ||
            path[i] == '|' || path[i] == '?' || path[i] == '*') {
            return true;
        }
    }
#else
    (void)path;
#endif
    return false;
}

std::string LastPathSegment(const std::string& path) {
    std::string trimmed = path;
    while (!trimmed.empty() && (trimmed[trimmed.size() - 1] == '/' || trimmed[trimmed.size() - 1] == '\\')) {
        trimmed.erase(trimmed.size() - 1);
    }
    const std::string::size_type slash = trimmed.find_last_of("/\\");
    return slash == std::string::npos ? trimmed : trimmed.substr(slash + 1);
}

bool LooksLikeFilePathWithSuffix(const std::string& path) {
    const std::string leaf = LastPathSegment(path);
    if (leaf.empty() || leaf == "." || leaf == "..") {
        return false;
    }
    const std::string::size_type dot = leaf.find_last_of('.');
    return dot != std::string::npos && dot + 1 < leaf.size();
}

bool HasInvalidDirectoryLeaf(const std::string& path) {
#if defined(_WIN32)
    const std::string leaf = LastPathSegment(path);
    if (leaf.empty() || leaf == "." || leaf == ".." || IsWindowsDriveRootDirectory(path)) {
        return false;
    }
    const char last = leaf[leaf.size() - 1];
    return last == ' ' || last == '.';
#else
    (void)path;
    return false;
#endif
}

bool ValidateTwainOutputDirectoryPath(const std::string& raw_path,
                                      const std::string& field_name,
                                      std::string* normalized_dir,
                                      std::string* error) {
    if (normalized_dir != NULL) {
        normalized_dir->clear();
    }
    if (raw_path.empty()) {
        return true;
    }
    if (HasInvalidWindowsPathChar(raw_path) ||
        IsWindowsDriveRelativePath(raw_path) ||
        HasInvalidDirectoryLeaf(raw_path)) {
        if (error != NULL) {
            *error = "TWAIN output path is invalid: field=" + field_name + ", path=" + raw_path;
        }
        return false;
    }
    if (LooksLikeFilePathWithSuffix(raw_path)) {
        if (error != NULL) {
            *error = "TWAIN output path must be a directory without file extension: field=" + field_name + ", path=" + raw_path;
        }
        return false;
    }
    if (normalized_dir != NULL) {
        *normalized_dir = NormalizeDirectoryHintPath(raw_path);
    }
    return true;
}

bool LooksLikeDirectoryOutputPath(const std::string& path) {
    if (path.empty()) {
        return false;
    }
    const char last = path[path.size() - 1];
    if (last == '/' || last == '\\' || IsWindowsDriveOnlyPath(path) || IsWindowsDriveRootLikePath(path)) {
        return true;
    }
    const std::string::size_type slash = path.find_last_of("/\\");
    const std::string::size_type dot = path.find_last_of('.');
    return dot == std::string::npos || (slash != std::string::npos && dot < slash);
}

bool ApplyTwainOutputPathHint(const std::string& path,
                              const std::string& field_name,
                              SdkTwainScanRequest* request,
                              std::string* error) {
    if (request == NULL || path.empty()) {
        return true;
    }
    std::string normalized_dir;
    if (!ValidateTwainOutputDirectoryPath(path, field_name, &normalized_dir, error)) {
        return false;
    }
    // TWAIN 的“输出路径”统一解释为目录，最终文件名由扫描/转换流程生成。
    request->output_dir = normalized_dir;
    request->output_path.clear();
    return true;
}

bool EnsureTwainOutputDirectoryReady(const std::string& raw_dir, std::string* normalized_dir, std::string* error) {
    if (normalized_dir != NULL) {
        normalized_dir->clear();
    }
    if (raw_dir.empty()) {
        return true;
    }
    const std::string dir = NormalizeDirectoryHintPath(raw_dir);
    if (normalized_dir != NULL) {
        *normalized_dir = dir;
    }
#if defined(_WIN32)
    if (IsWindowsDriveRootDirectory(raw_dir) || IsWindowsDriveRootDirectory(dir)) {
        // Windows 盘符根目录只允许检查是否存在，不能尝试创建；不存在时在扫描开始前失败。
        if (!DirectoryExists(dir)) {
            if (error != NULL) {
                *error = "TWAIN output root directory does not exist: output_dir=" + dir;
            }
            return false;
        }
        return true;
    }
#endif
    // 非根目录允许递归创建，并兼容 / 与 \ 混用的子目录写法。
    if (!EnsureDirectoryRecursive(dir)) {
        if (error != NULL) {
            *error = "failed to create TWAIN output directory: output_dir=" + dir;
        }
        return false;
    }
    return true;
}


SdkAccountType RequiredTierForFileConvert(const SdkFileConvertRequest& request) {
    std::string format = NormalizeLower(request.output_format);
    if (format == "jpeg") {
        format = "jpg";
    }
    if (format == "tif") {
        format = "tiff";
    }
    if (format == "pdf" || format == "ofd") {
        const std::string export_type = NormalizeLower(request.export_type);
        if (export_type == "double-layer" || export_type == "double_layer" || export_type == "searchable" ||
            export_type == "text-layer" || export_type == "text_layer") {
            return SdkAccountType::Vip;
        }
        return SdkAccountType::Trial;
    }
    if (format == "txt") {
        return SdkAccountType::Vip;
    }
    if (format == "jpg" || format == "png" || format == "bmp" || format == "tiff") {
        return SdkAccountType::Svip;
    }
    return SdkAccountType::Trial;
}

void ApplyOnlineImageEnhanceAvailability(SdkImageEnhanceCapabilityResult* result, bool online_available) {
    if (result == NULL) {
        return;
    }
    for (std::vector<SdkImageEnhanceCapability>::iterator it = result->capabilities.begin();
         it != result->capabilities.end();
         ++it) {
        if (it->runtime != "online") {
            continue;
        }
        it->available = online_available;
        if (online_available) {
            it->unavailable_reason.clear();
            it->unavailable_reason_zh_cn.clear();
        } else {
            it->unavailable_reason = "online enhance api key is not configured";
            it->unavailable_reason_zh_cn = "在线增强 API Key 未配置";
        }
    }
}

std::string ExtensionFromFilename(const std::string& filename) {
    const std::string::size_type slash_pos = filename.find_last_of("/\\");
    const std::string leaf = slash_pos == std::string::npos ? filename : filename.substr(slash_pos + 1);
    const std::string::size_type dot_pos = leaf.find_last_of('.');
    if (dot_pos == std::string::npos || dot_pos + 1 >= leaf.size()) {
        return "";
    }
    return NormalizeLower(leaf.substr(dot_pos + 1));
}

std::string ParentPath(const std::string& path) {
#if defined(_WIN32)
    if (IsWindowsDriveOnlyPath(path) || IsWindowsDriveRootLikePath(path)) {
        return NormalizeDirectoryHintPath(path);
    }
#endif
    const std::string::size_type slash_pos = path.find_last_of("/\\");
    if (slash_pos == std::string::npos) {
        return ".";
    }
    if (slash_pos == 2 && path.size() >= 3 &&
        std::isalpha(static_cast<unsigned char>(path[0])) &&
        path[1] == ':') {
        return path.substr(0, 3);
    }
    if (slash_pos == 0) {
        return path.substr(0, 1);
    }
    return path.substr(0, slash_pos);
}

std::string ImageExtensionForContentType(const std::string& content_type, const std::string& filename) {
    const std::string type = NormalizeLower(content_type);
    const std::string extension = ExtensionFromFilename(filename);
    if (type.find("png") != std::string::npos || extension == "png") {
        return "png";
    }
    if (type.find("bmp") != std::string::npos || extension == "bmp") {
        return "bmp";
    }
    if (type.find("tiff") != std::string::npos || extension == "tif" || extension == "tiff") {
        return "tiff";
    }
    if (type.find("webp") != std::string::npos || extension == "webp") {
        return "webp";
    }
    return "jpg";
}

bool IsSupportedImageExtension(const std::string& extension) {
    const std::string value = NormalizeLower(extension);
    return value == "jpg" || value == "jpeg" || value == "png" || value == "bmp" ||
           value == "tif" || value == "tiff" || value == "webp";
}

bool IsSupportedImageMimeType(const std::string& content_type) {
    const std::string value = NormalizeLower(content_type);
    return value.find("image/") == 0 ||
           value == "application/bmp" ||
           value == "application/x-bmp" ||
           value == "application/tif" ||
           value == "application/tiff";
}

std::string ResolveImageAssetExtension(const std::string& content_type, const std::string& filename) {
    std::string extension = NormalizeLower(ExtensionFromFilename(filename));
    if (extension == "jpeg") {
        extension = "jpg";
    } else if (extension == "tif") {
        extension = "tiff";
    }
    if (!extension.empty()) {
        return extension;
    }
    extension = NormalizeLower(ImageExtensionForContentType(content_type, filename));
    if (extension == "jpeg") {
        return "jpg";
    }
    if (extension == "tif") {
        return "tiff";
    }
    return extension;
}

bool IsSupportedUploadExtension(const std::string& extension) {
    std::string value = NormalizeLower(extension);
    if (value == "jpeg") {
        value = "jpg";
    } else if (value == "tif") {
        value = "tiff";
    }
    return IsSupportedImageExtension(value) || value == "pdf" || value == "ofd";
}

std::string MaskSecret(const std::string& value) {
    if (value.empty()) {
        return "";
    }
    if (value.size() <= 12) {
        return value.substr(0, 3) + "***";
    }
    return value.substr(0, 6) + "..." + value.substr(value.size() - 4);
}

std::string ApiKeyTypeFromToken(const std::string& token) {
    if (token.find("sk-sq-v1-") == 0) {
        return "online_api_key";
    }
    if (token.find("sk-offline-") == 0 || token.find("offline") != std::string::npos) {
        return "offline_api_key";
    }
    return token.empty() ? "none" : "token";
}

std::string ContentTypeForImageExtension(const std::string& extension) {
    const std::string value = NormalizeLower(extension);
    if (value == "png") {
        return "image/png";
    }
    if (value == "bmp") {
        return "image/bmp";
    }
    if (value == "tif" || value == "tiff") {
        return "image/tiff";
    }
    if (value == "webp") {
        return "image/webp";
    }
    return "image/jpeg";
}

std::string ContentTypeForUploadExtension(const std::string& extension) {
    std::string value = NormalizeLower(extension);
    if (value == "tif") {
        value = "tiff";
    } else if (value == "jpeg") {
        value = "jpg";
    }
    if (value == "pdf") {
        return "application/pdf";
    }
    if (value == "ofd") {
        return "application/vnd.ofd";
    }
    return ContentTypeForImageExtension(value);
}

std::string UploadExtensionForContentType(const std::string& content_type, const std::string& filename) {
    const std::string type = NormalizeLower(content_type);
    std::string extension = NormalizeLower(ExtensionFromFilename(filename));
    if (extension == "jpeg") {
        extension = "jpg";
    } else if (extension == "tif") {
        extension = "tiff";
    }
    if (type.find("pdf") != std::string::npos || extension == "pdf") {
        return "pdf";
    }
    if (type.find("ofd") != std::string::npos || extension == "ofd") {
        return "ofd";
    }
    return ImageExtensionForContentType(content_type, filename);
}

std::string ContentTypeForOutputFormat(const std::string& format) {
    const std::string value = NormalizeLower(format);
    if (value == "png") {
        return "image/png";
    }
    if (value == "tif" || value == "tiff") {
        return "image/tiff";
    }
    return "image/jpeg";
}

bool WriteBinaryFile(const std::string& path, const std::string& content) {
    std::ofstream out(path.c_str(), std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    return static_cast<bool>(out);
}

int GetOptionalIntField(const Json& obj, const char* key, int default_value) {
    const auto it = obj.find(key);
    if (it != obj.end() && it->is_number_integer()) {
        return it->get<int>();
    }
    return default_value;
}

bool GetOptionalBoolField(const Json& obj, const char* key, bool default_value) {
    const auto it = obj.find(key);
    if (it != obj.end() && it->is_boolean()) {
        return it->get<bool>();
    }
    return default_value;
}

bool IsStorageWritingMethod(const std::string& method) {
    // 这些消息可能创建任务或写入 capture/tasks，必须和全局清理共用生命周期锁。
    return method == "capture.take" || method == "image.process" ||
           method == "image.process_page" || method == "image.apply_color_mode" ||
           method == "image.enhance" || method == "ocr.recognize" ||
           method == "file.convert" || method == "ocr.online_recognize" ||
           method == "ocr.online_get" || method == "ocr.online_cancel" ||
           method == "auth.create_session" || method == "auth.destroy_session" || method == "sane.scan" ||
           method == "twain.scan";
}

bool IsSaneTaskActive(const SdkSaneScanTask& task) {
    // 增强和格式转换仍会继续读取扫描中间页，不能当作已结束任务清理。
    return task.status == "queued" || task.status == "running" ||
           task.status == "enhancing" || task.status == "converting";
}

bool IsTwainTaskActiveForStorage(const SdkTwainScanTask& task) {
    // cancel_requested 只是取消请求已受理；收到终态之前仍可能有驱动或 helper 写文件。
    return task.status == "queued" || task.status == "running" ||
           task.status == "enhancing" || task.status == "converting" ||
           (task.cancel_requested && task.status != "completed" &&
            task.status != "failed" && task.status != "cancelled");
}

float GetOptionalFloatField(const Json& obj, const char* key, float default_value) {
    const auto it = obj.find(key);
    if (it != obj.end() && it->is_number()) {
        return it->get<float>();
    }
    return default_value;
}

int ClampCropMargin(int value) {
    if (value < -100) {
        return -100;
    }
    if (value > 100) {
        return 100;
    }
    return value;
}

std::string GetOptionalStringAnyField(const Json& obj,
                                      const std::vector<const char*>& keys,
                                      const std::string& default_value) {
    for (std::vector<const char*>::const_iterator it = keys.begin(); it != keys.end(); ++it) {
        const std::string value = GetOptionalStringField(obj, *it);
        if (!value.empty()) {
            return value;
        }
    }
    return default_value;
}

int GetOptionalIntAnyField(const Json& obj, const std::vector<const char*>& keys, int default_value) {
    for (std::vector<const char*>::const_iterator it = keys.begin(); it != keys.end(); ++it) {
        const auto json_it = obj.find(*it);
        if (json_it != obj.end() && json_it->is_number_integer()) {
            return json_it->get<int>();
        }
    }
    return default_value;
}

bool GetOptionalBoolAnyField(const Json& obj, const std::vector<const char*>& keys, bool default_value) {
    for (std::vector<const char*>::const_iterator it = keys.begin(); it != keys.end(); ++it) {
        const auto json_it = obj.find(*it);
        if (json_it != obj.end() && json_it->is_boolean()) {
            return json_it->get<bool>();
        }
    }
    return default_value;
}

SdkCropBorderOptions ParseCropBorderOptions(const Json& obj,
                                            bool default_enabled = false,
                                            int default_width = 0,
                                            int default_height = 0) {
    SdkCropBorderOptions options;
    options.enabled = default_enabled;
    options.width = default_width;
    options.height = default_height;
    const Json crop_json = GetOptionalObjectField(obj, "crop_border");
    if (!crop_json.empty()) {
        options.enabled = GetOptionalBoolAnyField(crop_json, {"enabled", "crop"}, options.enabled);
        options.width = GetOptionalIntAnyField(crop_json, {"width", "widthCutMargin"}, options.width);
        options.height = GetOptionalIntAnyField(crop_json, {"height", "heightCutMargin"}, options.height);
    }
    const Json crop_adjust_json = GetOptionalObjectField(obj, "cropAdjust");
    if (!crop_adjust_json.empty()) {
        options.enabled = GetOptionalBoolField(crop_adjust_json, "crop", options.enabled);
        const Json param_json = GetOptionalObjectField(crop_adjust_json, "param");
        options.width = GetOptionalIntField(param_json, "width", options.width);
        options.height = GetOptionalIntField(param_json, "height", options.height);
    }
    options.enabled = GetOptionalBoolAnyField(obj, {"cropBorder", "crop_border_enabled"}, options.enabled);
    options.width = GetOptionalIntAnyField(obj, {"cropBorderWidth", "crop_border_width"}, options.width);
    options.height = GetOptionalIntAnyField(obj, {"cropBorderHeight", "crop_border_height"}, options.height);
    options.width = ClampCropMargin(options.width);
    options.height = ClampCropMargin(options.height);
    if (!options.enabled) {
        options.width = 0;
        options.height = 0;
    }
    return options;
}

SdkCropCenterOptions ParseCropCenterOptions(const Json& obj,
                                            bool default_enabled = false,
                                            int default_margin = 0) {
    SdkCropCenterOptions options;
    options.enabled = default_enabled;
    options.margin = default_margin;
    const Json crop_json = GetOptionalObjectField(obj, "crop_center");
    if (!crop_json.empty()) {
        options.enabled = GetOptionalBoolField(crop_json, "enabled", options.enabled);
        options.margin = GetOptionalIntField(crop_json, "margin", options.margin);
    }
    options.margin = ClampCropMargin(options.margin);
    if (!options.enabled) {
        options.margin = 0;
    }
    return options;
}

SdkSinglePageOptions ParseSinglePageOptions(const Json& obj, const SdkSinglePageOptions& defaults) {
    SdkSinglePageOptions options = defaults;
    options.realtime_detect_rects =
        GetOptionalBoolField(obj, "realtime_detect_rects", options.realtime_detect_rects);
    options.crop_border = ParseCropBorderOptions(obj,
                                                 options.crop_border.enabled,
                                                 options.crop_border.width,
                                                 options.crop_border.height);
    options.id_card_round_corner =
        GetOptionalBoolAnyField(obj, {"id_card_round_corner", "idCardRoundCorner", "roundedCorner"}, options.id_card_round_corner);
    options.auto_rotate =
        GetOptionalBoolAnyField(obj, {"auto_rotate", "autoRotate", "automaticConversion"}, options.auto_rotate);
    options.smart_black_edge_optimize =
        GetOptionalBoolAnyField(obj, {"smart_black_edge_optimize", "smartBlackEdgeOptimize", "optiBlackEdges"}, options.smart_black_edge_optimize);
    options.multi_target_paging =
        GetOptionalBoolAnyField(obj, {"multi_target_paging", "multiTargetPaging", "multiTagets"}, options.multi_target_paging);
    return options;
}

SdkCurvedBookOptions ParseCurvedBookOptions(const Json& obj, const SdkCurvedBookOptions& defaults) {
    SdkCurvedBookOptions options = defaults;
    const Json remove_finger_json = GetOptionalObjectField(obj, "remove_finger");
    if (!remove_finger_json.empty()) {
        options.remove_finger = GetOptionalBoolAnyField(remove_finger_json, {"enabled", "remove"}, options.remove_finger);
        options.finger_type = GetOptionalStringAnyField(remove_finger_json, {"finger_type", "type"}, options.finger_type);
    }
    const Json legacy_remove_finger_json = GetOptionalObjectField(obj, "removeFinger");
    if (!legacy_remove_finger_json.empty()) {
        options.remove_finger = GetOptionalBoolField(legacy_remove_finger_json, "remove", options.remove_finger);
        if (legacy_remove_finger_json.find("type") != legacy_remove_finger_json.end()) {
            const int type = GetOptionalIntField(legacy_remove_finger_json, "type", options.finger_type == "with_sleeve" ? 1 : 0);
            options.finger_type = type == 0 ? "without_sleeve" : "with_sleeve";
        }
    }
    options.remove_finger = GetOptionalBoolAnyField(obj, {"removeFingerEnabled", "removeFinger"}, options.remove_finger);
    const bool with_sleeve = GetOptionalBoolField(obj, "withFingerSleeve", options.finger_type != "without_sleeve");
    options.finger_type = with_sleeve ? "with_sleeve" : "without_sleeve";
    const std::string explicit_finger_type = GetOptionalStringField(obj, "finger_type");
    if (!explicit_finger_type.empty()) {
        options.finger_type = explicit_finger_type;
    }
    options.smart_paging = GetOptionalBoolAnyField(obj, {"smart_paging", "smartPaging"}, options.smart_paging);
    const Json smart_split_json = GetOptionalObjectField(obj, "smartSplit");
    if (!smart_split_json.empty()) {
        options.smart_paging = GetOptionalBoolField(smart_split_json, "split", options.smart_paging);
    }
    options.crop_border = ParseCropBorderOptions(obj,
                                                 options.crop_border.enabled,
                                                 options.crop_border.width,
                                                 options.crop_border.height);
    options.crop_center = ParseCropCenterOptions(obj,
                                                 options.crop_center.enabled,
                                                 options.crop_center.margin);
    options.auto_complete = GetOptionalBoolAnyField(obj, {"auto_complete", "autoComplete"}, options.auto_complete);
    options.auto_deskew = GetOptionalBoolAnyField(obj, {"auto_deskew", "autoDeskew"}, options.auto_deskew);
    if (options.finger_type != "without_sleeve") {
        options.finger_type = "with_sleeve";
    }
    return options;
}

SdkPoint2f ParsePoint(const Json& obj) {
    SdkPoint2f point;
    point.x = GetOptionalFloatField(obj, "x", 0.0f);
    point.y = GetOptionalFloatField(obj, "y", 0.0f);
    return point;
}

SdkRect4P ParseRect4P(const Json& obj) {
    SdkRect4P rect;
    rect.left_top = ParsePoint(GetOptionalObjectField(obj, "left_top"));
    rect.right_top = ParsePoint(GetOptionalObjectField(obj, "right_top"));
    rect.right_down = ParsePoint(GetOptionalObjectField(obj, "right_down"));
    rect.left_down = ParsePoint(GetOptionalObjectField(obj, "left_down"));
    return rect;
}

bool IsSupportedVideoPixelFormat(const std::string& pixel_format) {
    return pixel_format.empty() || pixel_format == "mjpeg" || pixel_format == "jpeg" || pixel_format == "bgr24";
}

std::string NormalizeVideoPixelFormat(const std::string& pixel_format) {
    if (pixel_format == "bgr24") {
        return "bgr24";
    }
    return "mjpeg";
}

bool TryParseCaptureProfile(const Json& params, const std::string& device_id, SdkCaptureProfile* out_profile, std::string* error) {
    SdkCaptureProfile profile;
    profile.device_id = device_id;
    const Json profile_json = GetOptionalObjectField(params, "profile");
    if (profile_json.empty()) {
        if (out_profile != NULL) {
            *out_profile = profile;
        }
        return true;
    }
    profile.profile_version = GetOptionalStringField(profile_json, "profile_version");
    if (profile.profile_version.empty()) {
        profile.profile_version = "capture.profile.v1";
    }
    profile.revision = GetOptionalIntField(profile_json, "revision", 1);

    const Json device_json = GetOptionalObjectField(profile_json, "device");
    if (!device_json.empty()) {
        const std::string profile_device_id = GetOptionalStringField(device_json, "device_id");
        if (!profile_device_id.empty()) {
            profile.device_id = profile_device_id;
        }
        const Json resolution_json = GetOptionalObjectField(device_json, "resolution");
        profile.width = GetOptionalIntField(resolution_json, "width", 0);
        profile.height = GetOptionalIntField(resolution_json, "height", 0);
        profile.fps = GetOptionalIntField(resolution_json, "fps", 0);
    }

    const Json capture_json = GetOptionalObjectField(profile_json, "capture");
    if (!capture_json.empty()) {
        const std::string page_processing = GetOptionalStringField(capture_json, "page_processing");
        const std::string color_mode = GetOptionalStringField(capture_json, "color_mode");
        if (!page_processing.empty()) {
            profile.page_processing = page_processing;
        }
        if (!color_mode.empty()) {
            profile.color_mode = color_mode;
        }
        const Json single_page_json = GetOptionalObjectField(capture_json, "single_page");
        profile.single_page = ParseSinglePageOptions(single_page_json, profile.single_page);
        profile.single_page_realtime_detect_rects = profile.single_page.realtime_detect_rects;
        const Json curved_book_json = GetOptionalObjectField(capture_json, "curved_book");
        profile.curved_book = ParseCurvedBookOptions(curved_book_json, profile.curved_book);
        const Json selected_area_json = GetOptionalObjectField(capture_json, "selected_area");
        if (!selected_area_json.empty()) {
            profile.selected_area_rect = ParseRect4P(GetOptionalObjectField(selected_area_json, "points"));
            const Json source_json = GetOptionalObjectField(selected_area_json, "source");
            profile.selected_area_source_width = GetOptionalIntField(source_json, "width", 0);
            profile.selected_area_source_height = GetOptionalIntField(source_json, "height", 0);
        }
    }

    const Json output_json = GetOptionalObjectField(profile_json, "output");
    if (!output_json.empty()) {
        const std::string format = GetOptionalStringField(output_json, "format");
        if (!format.empty()) {
            profile.output_format = NormalizeLower(format);
        }
        const Json::const_iterator quality_it = output_json.find("quality");
        if (quality_it != output_json.end()) {
            if (!quality_it->is_number_integer()) {
                if (error != NULL) {
                    *error = "output.quality must be an integer between 1 and 100";
                }
                return false;
            }
            const int quality = quality_it->get<int>();
            if (quality < 1 || quality > 100) {
                if (error != NULL) {
                    *error = "output.quality must be between 1 and 100";
                }
                return false;
            }
            profile.output_quality = quality;
        }
        const Json::const_iterator target_size_it = output_json.find("target_size");
        if (target_size_it != output_json.end()) {
            if (!target_size_it->is_number_integer()) {
                if (error != NULL) {
                    *error = "output.target_size must be an integer pixel bucket";
                }
                return false;
            }
            const int target_size = target_size_it->get<int>();
            if (target_size <= 0) {
                if (error != NULL) {
                    *error = "output.target_size must be a positive integer pixel bucket";
                }
                return false;
            }
            profile.output_target_size = target_size;
        }
        const Json thumbnails_json = GetOptionalObjectField(output_json, "thumbnails");
        profile.thumbnail_original = GetOptionalBoolField(thumbnails_json, "original", profile.thumbnail_original);
        profile.thumbnail_page_processed = GetOptionalBoolField(thumbnails_json, "page_processed", profile.thumbnail_page_processed);
        profile.thumbnail_color_processed = GetOptionalBoolField(thumbnails_json, "color_processed", profile.thumbnail_color_processed);
        profile.thumbnail_final = GetOptionalBoolField(thumbnails_json, "final", profile.thumbnail_final);
    }
    if (out_profile != NULL) {
        *out_profile = profile;
    }
    return true;
}

Json BuildAssetJson(const SdkCaptureAsset& asset) {
    return Json{{"asset_id", asset.asset_id},
                {"kind", asset.kind},
                {"path", asset.path},
                {"url", asset.url},
                {"download_url", asset.download_url},
                {"content_type", asset.content_type},
                {"width", asset.width},
                {"height", asset.height},
                {"size", asset.size}};
}

Json BuildOutputTargetSizeJson(const SdkOutputTargetSizeOption& option) {
    Json value = Json{{"target_size", option.target_size},
                      {"width", option.width},
                      {"height", option.height}};
    if (option.is_device_default) {
        value["is_device_default"] = true;
    }
    return value;
}

Json BuildCaptureOutputCapabilitiesJson(const SdkCaptureOutputCapabilities& capabilities) {
    Json target_sizes = Json::array();
    for (std::vector<SdkOutputTargetSizeOption>::const_iterator it = capabilities.target_sizes.begin();
         it != capabilities.target_sizes.end();
         ++it) {
        target_sizes.push_back(BuildOutputTargetSizeJson(*it));
    }
    return Json{{"target_size_supported", capabilities.target_size_supported},
                {"target_sizes", target_sizes}};
}

// 仅用于 websocket 事件回传 provider 原始采集状态。
// 最终对外可下载路径仍以 capture task assets 为准。
Json BuildCaptureResultJson(const SdkCaptureResult& result) {
    return Json{{"captured", result.captured},
                {"code", result.code},
                {"message", result.message},
                {"content_type", result.content_type},
                {"path", result.output_path},
                {"output_path", result.output_path},
                {"original_path", result.original_path},
                {"laser_path", result.laser_path},
                {"width", result.width},
                {"height", result.height},
                {"dpi", result.dpi},
                {"size", result.size},
                {"scan_device_type", result.scan_device_type}};
}

Json BuildHardGrabEventCaptureJson(const SdkCaptureResult& result) {
    // Provider 临时文件路径只供内部任务转存使用，不暴露到硬拍事件，避免客户端
    // 依赖会被 storage cleanup 清理的临时文件；最终路径仍通过 task assets 返回。
    Json capture = BuildCaptureResultJson(result);
    capture["path"] = "";
    capture["output_path"] = "";
    capture["original_path"] = "";
    capture["laser_path"] = "";
    return capture;
}

Json BuildStageJson(const SdkCaptureStageResult& stage) {
    return Json{{"name", stage.name},
                {"status", stage.status},
                {"input", stage.input_assets},
                {"output", stage.output_assets},
                {"provider", stage.provider},
                {"message", stage.message}};
}

Json BuildImageProcessOutputJson(const SdkImageProcessOutput& output) {
    return Json{{"asset_id", output.asset_id},
                {"output_id", output.output_id},
                {"role", output.role},
                {"index", output.index},
                {"path", output.path},
                {"url", output.url},
                {"download_url", output.download_url},
                {"content_type", output.content_type},
                {"width", output.width},
                {"height", output.height},
                {"size", output.size}};
}

Json BuildCaptureTaskJson(const CaptureTaskSnapshot& task) {
    Json stages = Json::array();
    for (std::vector<SdkCaptureStageResult>::const_iterator it = task.stages.begin(); it != task.stages.end(); ++it) {
        stages.push_back(BuildStageJson(*it));
    }
    Json assets = Json::array();
    for (std::vector<SdkCaptureAsset>::const_iterator it = task.assets.begin(); it != task.assets.end(); ++it) {
        assets.push_back(BuildAssetJson(*it));
    }
    return Json{{"task_id", task.task_id},
                {"status", task.status},
                {"code", task.code},
                {"message", task.message},
                {"device_id", task.device_id},
                {"capture_source", task.capture_source},
                {"acquisition_status", task.acquisition_status},
                {"processing_status", task.processing_status},
                {"profile_revision", task.profile_revision},
                {"stages", stages},
                {"assets", assets},
                {"warnings", task.warnings},
                {"error", task.error}};
}

Json BuildOcrTaskJson(const SdkOcrTaskSnapshot& task) {
    Json output_paths = Json::array();
    for (std::vector<std::string>::const_iterator it = task.output_paths.begin(); it != task.output_paths.end(); ++it) {
        output_paths.push_back(*it);
    }
    Json assets = Json::array();
    for (std::vector<SdkCaptureAsset>::const_iterator it = task.assets.begin(); it != task.assets.end(); ++it) {
        assets.push_back(BuildAssetJson(*it));
    }
    return Json{{"task_id", task.task_id},
                {"status", task.status},
                {"progress", task.progress},
                {"output_path", task.output_path},
                {"output_paths", output_paths},
                {"assets", assets},
                {"format", task.format},
                {"exportType", task.export_type},
                {"message", task.message},
                {"error", task.error}};
}

void RewriteOnlineAiArtifactUrls(Json* value, const std::string& path,
                                     const std::map<std::string, SdkCaptureAsset>& assets) {
    if (value->is_object()) {
        Json::iterator access = value->find("accessUrl");
        if (access != value->end()) {
            const std::map<std::string, SdkCaptureAsset>::const_iterator asset = assets.find(path);
            if (asset != assets.end()) {
                (*value)["accessUrl"] = asset->second.url;
                (*value)["downloadUrl"] = asset->second.download_url;
            } else {
                // Never publish an unmatched cloud URL as a fallback around the
                // local connection-owned asset index.
                value->erase("accessUrl");
                value->erase("downloadUrl");
            }
            value->erase("accessUrlExpireAt");
        }
        for (Json::iterator it = value->begin(); it != value->end(); ++it) {
            RewriteOnlineAiArtifactUrls(&it.value(), path.empty() ? it.key() : path + "." + it.key(), assets);
        }
    } else if (value->is_array()) {
        for (std::size_t index = 0; index < value->size(); ++index) {
            RewriteOnlineAiArtifactUrls(&(*value)[index], path + "." + std::to_string(index), assets);
        }
    }
}

Json BuildOnlineAiTaskJson(const SdkOnlineAiTaskSnapshot& task) {
    Json payload;
    if (!TryParseJson(task.result_json, &payload) || !payload.is_object()) payload = Json::object();
    Json assets = Json::array();
    for (std::vector<SdkCaptureAsset>::const_iterator it = task.assets.begin(); it != task.assets.end(); ++it) {
        assets.push_back(BuildAssetJson(*it));
    }
    return Json{{"task_id", task.task_id}, {"client_request_id", task.client_request_id},
                {"capability", task.capability}, {"status", task.status}, {"phase", task.phase},
                {"progress", task.progress}, {"cloud_status", task.cloud_status},
                {"cloud_request_id", task.cloud_request_id}, {"result_schema_version", task.result_schema_version},
                {"result", payload}, {"point_cost", task.point_cost}, {"point_status", task.point_status},
                {"output_path", task.output_path}, {"assets", assets}, {"cancel_requested", task.cancel_requested},
                {"message", task.message}, {"error", task.code == ToCode(SdkStatusCode::Ok) ? "" : task.message}};
}

SdkOnlineAiCredentials OnlineAiCredentials(const AuthorizationService::SessionResult& session,
                                         const std::string& base_url) {
    SdkOnlineAiCredentials credentials;
    credentials.api_key = session.token;
    credentials.base_url = base_url;
    credentials.region = session.auth_context.region;
    return credentials;
}

Json BuildOcrTextBlockJson(const SdkOcrTextBlock& block) {
    return Json{{"text", block.text},
                {"x", block.x},
                {"y", block.y},
                {"width", block.width},
                {"height", block.height},
                {"confidence", block.confidence},
                {"font_size", block.font_size}};
}

Json BuildBarcodeJson(const SdkBarcodeResult& barcode) {
    Json points = Json::array();
    for (std::vector<SdkPoint2f>::const_iterator it = barcode.points.begin(); it != barcode.points.end(); ++it) {
        points.push_back(Json{{"x", it->x}, {"y", it->y}});
    }
    return Json{{"format", barcode.format},
                {"format_name", barcode.format_name},
                {"text", barcode.text},
                {"points", points}};
}

Json JsonFromEncodedValue(const std::string& value_json) {
    if (value_json.empty()) {
        return nullptr;
    }
    try {
        return Json::parse(value_json);
    } catch (...) {
        return value_json;
    }
}

std::string EncodeJsonValue(const Json& value) {
    return value.dump();
}

SdkImageEnhancePipeline ParseImageEnhancePipeline(const Json& pipeline_json) {
    SdkImageEnhancePipeline pipeline;
    if (pipeline_json.empty()) {
        return pipeline;
    }
    const std::string version = GetOptionalStringField(pipeline_json, "version");
    if (!version.empty()) {
        pipeline.version = version;
    }
    const Json target_json = GetOptionalObjectField(pipeline_json, "target");
    if (!target_json.empty()) {
        const std::string type = GetOptionalStringField(target_json, "type");
        const std::string format = GetOptionalStringField(target_json, "format");
        const std::string export_type = GetOptionalStringField(target_json, "export_type");
        if (!type.empty()) {
            pipeline.target.type = type;
        }
        if (!format.empty()) {
            pipeline.target.format = format;
        }
        if (!export_type.empty()) {
            pipeline.target.export_type = export_type;
        }
        pipeline.target.output_path = GetOptionalStringField(target_json, "path");
        if (pipeline.target.output_path.empty()) {
            pipeline.target.output_path = GetOptionalStringField(target_json, "output_path");
        }
        pipeline.target.output_dir = GetOptionalStringField(target_json, "dir");
        if (pipeline.target.output_dir.empty()) {
            pipeline.target.output_dir = GetOptionalStringField(target_json, "output_dir");
        }
        pipeline.target.quality = GetOptionalIntField(target_json, "quality", pipeline.target.quality);
        const std::string tiff_color = GetOptionalStringField(target_json, "tiff_color");
        const std::string tiff_compression = GetOptionalStringField(target_json, "tiff_compression");
        if (!tiff_color.empty()) {
            pipeline.target.tiff_color = tiff_color;
        }
        if (!tiff_compression.empty()) {
            pipeline.target.tiff_compression = tiff_compression;
        }
    }
    const Json options_json = GetOptionalObjectField(pipeline_json, "options");
    pipeline.keep_intermediate = GetOptionalBoolField(options_json, "keep_intermediate", pipeline.keep_intermediate);
    pipeline.include_metadata = GetOptionalBoolField(options_json, "include_metadata", pipeline.include_metadata);
    const Json::const_iterator steps_it = pipeline_json.find("steps");
    if (steps_it != pipeline_json.end() && steps_it->is_array()) {
        int index = 1;
        for (Json::const_iterator it = steps_it->begin(); it != steps_it->end(); ++it) {
            if (!it->is_object()) {
                continue;
            }
            SdkImageEnhanceStep step;
            step.id = GetOptionalStringField(*it, "id");
            if (step.id.empty()) {
                step.id = "step-" + std::to_string(index);
            }
            step.type = GetOptionalStringField(*it, "type");
            step.provider = GetOptionalStringField(*it, "provider");
            if (step.provider.empty()) {
                step.provider = "auto";
            }
            step.enabled = GetOptionalBoolField(*it, "enabled", true);
            step.on_error = GetOptionalStringField(*it, "on_error");
            if (step.on_error.empty()) {
                step.on_error = "fail";
            }
            const Json params_json = GetOptionalObjectField(*it, "params");
            step.params_json = params_json.empty() ? "{}" : EncodeJsonValue(params_json);
            if (!step.type.empty()) {
                pipeline.steps.push_back(step);
                ++index;
            }
        }
    }
    return pipeline;
}

Json BuildSaneStatusJson(const SdkSaneStatusResult& result, const std::string& provider) {
    return Json{{"available", result.available},
                {"platform", result.platform},
                {"supported_platforms", result.supported_platforms},
                {"sane_version", result.sane_version},
                {"sane_major", result.sane_major},
                {"sane_minor", result.sane_minor},
                {"reason", result.reason},
                {"provider", provider}};
}

Json BuildSaneDeviceJson(const SdkSaneDevice& device) {
    return Json{{"device_id", device.device_id},
                {"device_name", device.device_name},
                {"vendor", device.vendor},
                {"model", device.model},
                {"type", device.type},
                {"backend", device.backend},
                {"status", device.status},
                {"discovery_source", device.discovery_source},
                {"openable", device.openable}};
}

Json BuildSaneDevicesJson(const std::vector<SdkSaneDevice>& devices) {
    Json root = Json::array();
    for (std::vector<SdkSaneDevice>::const_iterator it = devices.begin(); it != devices.end(); ++it) {
        root.push_back(BuildSaneDeviceJson(*it));
    }
    return root;
}

Json BuildSaneDeviceEventJson(const SdkSaneDeviceEvent& event) {
    return Json{{"generation", event.generation},
                {"devices", BuildSaneDevicesJson(event.devices)},
                {"detected_devices", BuildSaneDevicesJson(event.detected_devices)},
                {"detected_count", event.detected_devices.size()},
                {"added_devices", BuildSaneDevicesJson(event.added_devices)},
                {"removed_devices", BuildSaneDevicesJson(event.removed_devices)}};
}

Json BuildSaneOptionConstraintJson(const SdkSaneOptionConstraint& constraint) {
    Json values = Json::array();
    for (std::vector<std::string>::const_iterator it = constraint.values_json.begin();
         it != constraint.values_json.end();
         ++it) {
        values.push_back(JsonFromEncodedValue(*it));
    }
    return Json{{"type", constraint.type},
                {"min", constraint.min},
                {"max", constraint.max},
                {"quant", constraint.quant},
                {"values", values}};
}

Json BuildSaneOptionJson(const SdkSaneOption& option) {
    return Json{{"index", option.index},
                {"name", option.name},
                {"title", option.title},
                {"description", option.description},
                {"group", option.group},
                {"type", option.type},
                {"unit", option.unit},
                {"value", JsonFromEncodedValue(option.value_json)},
                {"constraint", BuildSaneOptionConstraintJson(option.constraint)},
                {"readonly", option.readonly},
                {"settable", option.settable},
                {"automatic", option.automatic},
                {"inactive", option.inactive},
                {"advanced", option.advanced},
                {"requires_reload", option.requires_reload}};
}

Json BuildSaneOptionSetResultJson(const SdkSaneOptionSetResultItem& item) {
    return Json{{"key", item.key},
                {"index", item.index},
                {"status", item.status},
                {"message", item.message},
                {"value", JsonFromEncodedValue(item.value_json)},
                {"inexact", item.inexact},
                {"requires_reload", item.requires_reload}};
}

Json BuildSaneProfileJson(const SdkSaneProfile& profile) {
    Json options = Json::object();
    for (std::vector<SdkSaneOptionSetItem>::const_iterator it = profile.options.begin();
         it != profile.options.end();
         ++it) {
        const std::string key = !it->key.empty() ? it->key : std::to_string(it->index);
        options[key] = JsonFromEncodedValue(it->value_json);
    }
    return Json{{"profile_id", profile.profile_id},
                {"device_key", profile.device_key},
                {"name", profile.name},
                {"options", options},
                {"created_at", profile.created_at},
                {"updated_at", profile.updated_at}};
}

void EnsureSaneImageAssets(SdkSaneScanTask* task) {
    if (task == NULL || !task->assets.empty() || task->output_paths.empty()) {
        return;
    }
    const std::string output_type = NormalizeLower(task->output_type);
    const std::string output_format = NormalizeLower(task->output_format);
    const bool image_output = output_type == "images" ||
                              output_format == "jpg" ||
                              output_format == "jpeg" ||
                              output_format == "png" ||
                              output_format == "bmp" ||
                              output_format == "webp" ||
                              output_format == "tif" ||
                              output_format == "tiff";
    if (!image_output) {
        return;
    }
    for (std::vector<std::string>::const_iterator it = task->output_paths.begin();
         it != task->output_paths.end();
         ++it) {
        const std::string extension = ExtensionFromFilename(*it);
        if (!IsSupportedImageExtension(extension)) {
            continue;
        }
        std::ostringstream asset_id;
        asset_id << "asset-sane-page-" << std::setw(3) << std::setfill('0')
                 << static_cast<long long>(task->assets.size() + 1);
        SdkCaptureAsset asset;
        asset.asset_id = asset_id.str();
        asset.kind = "sane_scan_page";
        asset.path = *it;
        asset.content_type = ContentTypeForImageExtension(extension);
        asset.size = FileSize(*it);
        task->assets.push_back(asset);
    }
}

Json BuildSaneScanTaskJson(const SdkSaneScanTask& task) {
    Json output_paths = Json::array();
    for (std::vector<std::string>::const_iterator it = task.output_paths.begin(); it != task.output_paths.end(); ++it) {
        output_paths.push_back(*it);
    }
    Json assets = Json::array();
    for (std::vector<SdkCaptureAsset>::const_iterator it = task.assets.begin(); it != task.assets.end(); ++it) {
        assets.push_back(BuildAssetJson(*it));
    }
    return Json{{"task_id", task.task_id},
                {"connection_id", task.connection_id},
                {"session_id", task.session_id},
                {"status", task.status},
                {"phase", task.phase},
                {"progress", task.progress},
                {"page_count", task.page_count},
                {"current_page", task.current_page},
                {"output_type", task.output_type},
                {"output_format", task.output_format},
                {"output_dir", task.output_dir},
                {"export_type", task.export_type},
                {"output_path", task.output_path},
                {"output_paths", output_paths},
                {"last_page_path", task.last_page_path},
                {"assets", assets},
                {"message", task.message},
                {"error", task.error},
                {"started_at", task.started_at},
                {"updated_at", task.updated_at},
                {"cancel_requested", task.cancel_requested}};
}

std::vector<SdkSaneOptionSetItem> ParseSaneOptionSetItems(const Json& value) {
    std::vector<SdkSaneOptionSetItem> options;
    if (value.is_object()) {
        for (Json::const_iterator it = value.begin(); it != value.end(); ++it) {
            SdkSaneOptionSetItem item;
            item.key = it.key();
            item.value_json = EncodeJsonValue(*it);
            options.push_back(item);
        }
    } else if (value.is_array()) {
        for (Json::const_iterator it = value.begin(); it != value.end(); ++it) {
            if (!it->is_object()) {
                continue;
            }
            SdkSaneOptionSetItem item;
            item.key = GetOptionalStringField(*it, "key");
            if (item.key.empty()) {
                item.key = GetOptionalStringField(*it, "name");
            }
            item.index = GetOptionalIntField(*it, "index", -1);
            if (it->find("value") != it->end()) {
                item.value_json = EncodeJsonValue((*it)["value"]);
            } else if (it->find("value_json") != it->end() && (*it)["value_json"].is_string()) {
                item.value_json = (*it)["value_json"].get<std::string>();
            }
            if (!item.key.empty() || item.index >= 0) {
                options.push_back(item);
            }
        }
    }
    return options;
}

SdkSaneProfileRequest ParseSaneProfileRequest(const Json& params) {
    SdkSaneProfileRequest request;
    request.session_id = GetOptionalStringField(params, "session_id");
    request.device_id = GetOptionalStringField(params, "device_id");
    request.device_name = GetOptionalStringField(params, "device_name");
    request.device_key = GetOptionalStringField(params, "device_key");
    request.profile_id = GetOptionalStringField(params, "profile_id");
    request.name = GetOptionalStringField(params, "name");
    const Json options = params.find("options") == params.end() ? Json() : params["options"];
    request.options = ParseSaneOptionSetItems(options);
    return request;
}

Json BuildTwainStatusJson(const SdkTwainStatusResult& result, const std::string& provider) {
    return Json{{"available", result.available},
                {"platform", result.platform},
                {"supported_platforms", result.supported_platforms},
                {"dsm_loaded", result.dsm_loaded},
                {"dsm_path", result.dsm_path},
                {"twain_version", result.twain_version},
                {"reason", result.reason},
                {"provider", provider}};
}

Json BuildTwainSourceJson(const SdkTwainSource& source) {
    return Json{{"source_id", source.source_id},
                {"source_name", source.source_name},
                {"manufacturer", source.manufacturer},
                {"product_family", source.product_family},
                {"product_name", source.product_name},
                {"protocol_major", source.protocol_major},
                {"protocol_minor", source.protocol_minor},
                {"status", source.status},
                {"openable", source.openable}};
}

Json BuildTwainSourcesJson(const std::vector<SdkTwainSource>& sources) {
    Json root = Json::array();
    for (std::vector<SdkTwainSource>::const_iterator it = sources.begin(); it != sources.end(); ++it) {
        root.push_back(BuildTwainSourceJson(*it));
    }
    return root;
}

Json BuildTwainSourceEventJson(const SdkTwainSourceEvent& event) {
    return Json{{"generation", event.generation},
                {"sources", BuildTwainSourcesJson(event.sources)},
                {"added_sources", BuildTwainSourcesJson(event.added_sources)},
                {"removed_sources", BuildTwainSourcesJson(event.removed_sources)}};
}

Json BuildTwainCapabilityConstraintJson(const SdkTwainCapabilityConstraint& constraint) {
    Json values = Json::array();
    for (std::vector<std::string>::const_iterator it = constraint.values_json.begin();
         it != constraint.values_json.end();
         ++it) {
        values.push_back(JsonFromEncodedValue(*it));
    }
    return Json{{"type", constraint.type},
                {"min", constraint.min},
                {"max", constraint.max},
                {"quant", constraint.quant},
                {"values", values}};
}

Json BuildTwainCapabilityJson(const SdkTwainCapability& capability) {
    return Json{{"cap", capability.cap},
                {"cap_id", capability.cap_id},
                {"name", capability.name},
                {"title", capability.title},
                {"type", capability.type},
                {"value", JsonFromEncodedValue(capability.value_json)},
                {"constraint", BuildTwainCapabilityConstraintJson(capability.constraint)},
                {"readonly", capability.readonly},
                {"settable", capability.settable},
                {"advanced", capability.advanced}};
}

Json BuildTwainCapabilitySetResultJson(const SdkTwainCapabilitySetResultItem& item) {
    return Json{{"cap", item.cap},
                {"name", item.name},
                {"status", item.status},
                {"message", item.message},
                {"value", JsonFromEncodedValue(item.value_json)}};
}

Json BuildTwainProfileJson(const SdkTwainProfile& profile) {
    Json capabilities = Json::array();
    for (std::vector<SdkTwainCapabilitySetItem>::const_iterator it = profile.capabilities.begin();
         it != profile.capabilities.end();
         ++it) {
        capabilities.push_back(Json{{"cap", it->cap},
                                    {"name", it->name},
                                    {"value", JsonFromEncodedValue(it->value_json)}});
    }
    return Json{{"profile_id", profile.profile_id},
                {"source_key", profile.source_key},
                {"name", profile.name},
                {"capabilities", capabilities},
                {"created_at", profile.created_at},
                {"updated_at", profile.updated_at}};
}

void EnsureTwainImageAssets(SdkTwainScanTask* task) {
    if (task == NULL || !task->assets.empty() || task->output_paths.empty()) {
        return;
    }
    const std::string output_type = NormalizeLower(task->output_type);
    const std::string output_format = NormalizeLower(task->output_format);
    const bool image_output = output_type == "images" ||
                              output_format == "jpg" ||
                              output_format == "jpeg" ||
                              output_format == "png" ||
                              output_format == "bmp" ||
                              output_format == "webp" ||
                              output_format == "tif" ||
                              output_format == "tiff";
    if (!image_output) {
        return;
    }
    for (std::vector<std::string>::const_iterator it = task->output_paths.begin();
         it != task->output_paths.end();
         ++it) {
        const std::string extension = ExtensionFromFilename(*it);
        if (!IsSupportedImageExtension(extension)) {
            continue;
        }
        std::ostringstream asset_id;
        asset_id << "asset-twain-page-" << std::setw(3) << std::setfill('0')
                 << static_cast<long long>(task->assets.size() + 1);
        SdkCaptureAsset asset;
        asset.asset_id = asset_id.str();
        asset.kind = "twain_scan_page";
        asset.path = *it;
        asset.content_type = ContentTypeForImageExtension(extension);
        asset.size = FileSize(*it);
        task->assets.push_back(asset);
    }
}

bool IsTwainTaskTerminal(const SdkTwainScanTask& task) {
    return task.status == "completed" || task.status == "failed" || task.status == "cancelled";
}

Json BuildTwainScanTaskJson(const SdkTwainScanTask& task) {
    Json output_paths = Json::array();
    for (std::vector<std::string>::const_iterator it = task.output_paths.begin(); it != task.output_paths.end(); ++it) {
        output_paths.push_back(*it);
    }
    Json assets = Json::array();
    for (std::vector<SdkCaptureAsset>::const_iterator it = task.assets.begin(); it != task.assets.end(); ++it) {
        assets.push_back(BuildAssetJson(*it));
    }
    return Json{{"task_id", task.task_id},
                {"connection_id", task.connection_id},
                {"session_id", task.session_id},
                {"status", task.status},
                {"phase", task.phase},
                {"progress", task.progress},
                {"page_count", task.page_count},
                {"current_page", task.current_page},
                {"output_type", task.output_type},
                {"output_format", task.output_format},
                {"output_dir", task.output_dir},
                {"export_type", task.export_type},
                {"output_path", task.output_path},
                {"output_paths", output_paths},
                {"last_page_path", task.last_page_path},
                {"assets", assets},
                {"message", task.message},
                {"error", task.error},
                {"started_at", task.started_at},
                {"updated_at", task.updated_at},
                {"cancel_requested", task.cancel_requested},
                {"ui_required", task.ui_required},
                {"transfer_mechanism", task.transfer_mechanism}};
}

Json BuildTwainScanCancelAckJson(const SdkTwainScanResult& result, const std::string& provider) {
    const SdkTwainScanTask& task = result.task;
    const std::string task_id = !result.task_id.empty() ? result.task_id : task.task_id;
    const std::string status = !task.status.empty() ? task.status : "unknown";
    const std::string phase = task.cancel_requested && !IsTwainTaskTerminal(task) ? "cancel_requested" : task.phase;
    const std::string message = !task.message.empty() ? task.message : result.message;

    // twain.scan_cancel 只是“取消请求已受理”的 ACK，不返回完整任务快照，
    // 避免 output/progress/assets 等扫描字段干扰前端和接入方判断；完整状态继续由 scan_get/scan_changed 获取。
    return Json{{"accepted", result.accepted},
                {"task_id", task_id},
                {"cancel_requested", task.cancel_requested || result.accepted},
                {"status", status},
                {"phase", phase},
                {"message", message},
                {"provider", provider}};
}

std::vector<SdkTwainCapabilitySetItem> ParseTwainCapabilitySetItems(const Json& value) {
    std::vector<SdkTwainCapabilitySetItem> capabilities;
    if (value.is_object()) {
        for (Json::const_iterator it = value.begin(); it != value.end(); ++it) {
            SdkTwainCapabilitySetItem item;
            item.cap = it.key();
            item.value_json = EncodeJsonValue(*it);
            capabilities.push_back(item);
        }
    } else if (value.is_array()) {
        for (Json::const_iterator it = value.begin(); it != value.end(); ++it) {
            if (!it->is_object()) {
                continue;
            }
            SdkTwainCapabilitySetItem item;
            item.cap = GetOptionalStringField(*it, "cap");
            item.name = GetOptionalStringField(*it, "name");
            if (it->find("value") != it->end()) {
                item.value_json = EncodeJsonValue((*it)["value"]);
            } else if (it->find("value_json") != it->end() && (*it)["value_json"].is_string()) {
                item.value_json = (*it)["value_json"].get<std::string>();
            }
            if (!item.cap.empty() || !item.name.empty()) {
                capabilities.push_back(item);
            }
        }
    }
    return capabilities;
}

SdkTwainProfileRequest ParseTwainProfileRequest(const Json& params) {
    SdkTwainProfileRequest request;
    request.session_id = GetOptionalStringField(params, "session_id");
    request.source_id = GetOptionalStringField(params, "source_id");
    request.source_key = GetOptionalStringField(params, "source_key");
    request.profile_id = GetOptionalStringField(params, "profile_id");
    request.name = GetOptionalStringField(params, "name");
    const Json capabilities = params.find("capabilities") == params.end() ? Json() : params["capabilities"];
    request.capabilities = ParseTwainCapabilitySetItems(capabilities);
    return request;
}

CommandApplicationService::MethodDescriptor MakeMethod(const std::string& method,
                                                       bool requires_session,
                                                       const std::string& summary) {
    CommandApplicationService::MethodDescriptor descriptor;
    descriptor.method = method;
    descriptor.requires_session = requires_session;
    descriptor.summary = summary;
    return descriptor;
}

std::string InferOutputFormatFromPath(const std::string& output_path) {
    const std::string::size_type pos = output_path.find_last_of('.');
    if (pos == std::string::npos || pos + 1 >= output_path.size()) {
        return "jpg";
    }
    std::string extension = output_path.substr(pos + 1);
    for (std::string::iterator it = extension.begin(); it != extension.end(); ++it) {
        *it = static_cast<char>(std::tolower(static_cast<unsigned char>(*it)));
    }
    if (extension == "jpeg") {
        return "jpg";
    }
    if (extension == "tif") {
        return "tiff";
    }
    return extension;
}

std::string NormalizeImageFormat(const std::string& format) {
    std::string value = NormalizeLower(format);
    if (value == "jpeg") {
        return "jpg";
    }
    if (value == "tif") {
        return "tiff";
    }
    return value;
}

std::string ExtensionForImageFormat(const std::string& format) {
    const std::string value = NormalizeImageFormat(format);
    if (value == "tiff") {
        return "tiff";
    }
    if (value == "jpg") {
        return "jpg";
    }
    return value;
}

bool IsGraphicConvertFormat(const std::string& format) {
    const std::string value = NormalizeImageFormat(format);
    return value == "jpg" || value == "png" || value == "tiff";
}

bool IsFileConvertFormat(const std::string& format) {
    const std::string value = NormalizeImageFormat(format);
    return value == "jpg" || value == "png" || value == "tiff" || value == "pdf" || value == "ofd";
}

bool IsFileConvertDocumentSourceFormat(const std::string& format) {
    const std::string value = NormalizeImageFormat(format);
    return value == "pdf" || value == "ofd" || value == "tiff";
}

bool IsFileConvertSourceType(const std::string& source_type) {
    const std::string value = NormalizeImageFormat(source_type);
    return value == "image" || value == "images" || value == "base64" ||
           value == "pdf" || value == "ofd" || value == "tiff";
}

bool IsFileConvertImageSourceType(const std::string& source_type) {
    const std::string value = NormalizeImageFormat(source_type);
    return value == "image" || value == "images" || value == "base64";
}

bool IsTwainDocumentOutputFinal(const SdkTwainScanTask& task, const std::string& document_target) {
    if (task.status != "completed" || task.output_paths.empty() || NormalizeImageFormat(task.output_format) != document_target) {
        return false;
    }
    for (std::vector<std::string>::const_iterator it = task.output_paths.begin(); it != task.output_paths.end(); ++it) {
        if (NormalizeImageFormat(ExtensionFromFilename(*it)) != document_target) {
            return false;
        }
    }
    return true;
}

bool IsTwainDocumentTarget(const std::string& document_target) {
    return document_target == "pdf" || document_target == "ofd" || document_target == "tiff";
}

bool IsTwainDocumentConversionInProgress(const SdkTwainScanTask& task, const std::string& document_target) {
    return task.status == "converting" &&
           NormalizeImageFormat(task.output_type) == document_target &&
           !task.output_paths.empty();
}

bool ShouldUseCachedTwainDocumentTask(const SdkTwainScanTask& task, const std::string& document_target) {
    return IsTwainDocumentOutputFinal(task, document_target) ||
           IsTwainDocumentConversionInProgress(task, document_target);
}

bool IsTwainImageTargetFormat(const std::string& value) {
    const std::string format = NormalizeImageFormat(value);
    return format == "jpg" || format == "png" || format == "bmp" || format == "tiff";
}

bool IsTwainOutputType(const std::string& value) {
    // 这里校验的是 twain.scan 的 output.type 协议值，不是图片文件格式。
    const std::string type = NormalizeImageFormat(value);
    return type == "images" || type == "pdf" || type == "ofd" || type == "tiff";
}

bool IsTwainExportType(const std::string& value) {
    return value == "multi-page" || value == "single-page";
}

std::string FormatTwainPageIndex(std::size_t index) {
    std::ostringstream out;
    out << std::setw(3) << std::setfill('0') << static_cast<unsigned long long>(index);
    return out.str();
}

bool StringEqualsIgnoreSlashStyle(const std::string& lhs, const std::string& rhs) {
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (std::string::size_type i = 0; i < lhs.size(); ++i) {
        const char l = lhs[i] == '\\' ? '/' : lhs[i];
        const char r = rhs[i] == '\\' ? '/' : rhs[i];
        if (l != r) {
            return false;
        }
    }
    return true;
}

std::string NormalizePathSlashStyle(std::string path) {
    for (std::string::iterator it = path.begin(); it != path.end(); ++it) {
        if (*it == '\\') {
            *it = '/';
        }
    }
    while (path.size() > 1 && path[path.size() - 1] == '/') {
        path.erase(path.size() - 1);
    }
    return path;
}

bool EndsWithPathSegment(const std::string& path, const std::string& segment) {
    const std::string normalized_path = NormalizeLower(NormalizePathSlashStyle(path));
    const std::string normalized_segment = "/" + NormalizeLower(segment);
    return normalized_path.size() >= normalized_segment.size() &&
           normalized_path.compare(normalized_path.size() - normalized_segment.size(),
                                   normalized_segment.size(),
                                   normalized_segment) == 0;
}

bool ContainsPath(const std::vector<std::string>& paths, const std::string& path) {
    for (std::vector<std::string>::const_iterator it = paths.begin(); it != paths.end(); ++it) {
        if (StringEqualsIgnoreSlashStyle(*it, path)) {
            return true;
        }
    }
    return false;
}

bool IsTwainInternalPagesDir(const SdkTwainScanTask& task, const std::string& dir) {
    if (task.task_id.empty() || dir.empty()) {
        return false;
    }
    if (StringEqualsIgnoreSlashStyle(dir, GetSdkOpenTaskAssetDir("twain", task.task_id, "pages"))) {
        return true;
    }
    const std::string normalized = NormalizeLower(NormalizePathSlashStyle(dir));
    if (normalized.find("/tasks/twain/") != std::string::npos && EndsWithPathSegment(dir, "pages")) {
        return true;
    }
    for (std::vector<std::string>::const_iterator it = task.output_paths.begin(); it != task.output_paths.end(); ++it) {
        // bridge/helper 会把内部 task_id 映射成 public task_id，不能只按完整 task_id 路径比较。
        if (StringEqualsIgnoreSlashStyle(ParentPath(*it), dir) &&
            normalized.find("/tasks/twain/") != std::string::npos &&
            EndsWithPathSegment(dir, "pages")) {
            return true;
        }
    }
    return false;
}

bool IsTwainIntermediatePagePath(const SdkTwainScanTask& task, const std::string& path) {
    if (path.empty()) {
        return false;
    }
    if (ContainsPath(task.output_paths, path)) {
        return true;
    }
    const std::string extension = NormalizeImageFormat(ExtensionFromFilename(path));
    return extension == "bmp" || extension == "jpg" || extension == "png" || extension == "webp";
}

std::string ExtensionForFileConvertFormat(const std::string& format) {
    const std::string value = NormalizeImageFormat(format);
    if (value == "jpg") {
        return "jpg";
    }
    if (value == "tiff") {
        return "tiff";
    }
    return value;
}

std::string ContentTypeForFileConvertFormat(const std::string& format) {
    const std::string value = NormalizeImageFormat(format);
    if (value == "pdf") {
        return "application/pdf";
    }
    if (value == "ofd") {
        return "application/vnd.ofd";
    }
    return ContentTypeForImageExtension(value);
}

std::string ContentTypeForOcrFormat(const std::string& format) {
    const std::string value = NormalizeLower(format);
    if (value == "pdf") {
        return "application/pdf";
    }
    if (value == "ofd") {
        return "application/vnd.ofd";
    }
    if (value == "txt") {
        return "text/plain";
    }
    if (value == "docx") {
        return "application/vnd.openxmlformats-officedocument.wordprocessingml.document";
    }
    if (value == "xlsx") {
        return "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet";
    }
    if (value == "json") {
        return "application/json";
    }
    return "application/octet-stream";
}

std::vector<SdkCaptureAsset> BuildOcrAssetsFromPaths(const SdkOcrTaskSnapshot& task) {
    std::vector<std::string> paths = task.output_paths;
    if (paths.empty() && !task.output_path.empty()) {
        paths.push_back(task.output_path);
    }
    std::vector<SdkCaptureAsset> assets;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        if (paths[i].empty()) {
            continue;
        }
        SdkCaptureAsset asset;
        std::ostringstream asset_id;
        asset_id << "asset-ocr";
        if (paths.size() > 1) {
            asset_id << "-" << std::setw(3) << std::setfill('0') << (i + 1);
        }
        asset.asset_id = asset_id.str();
        asset.kind = "ocr";
        asset.path = paths[i];
        asset.content_type = ContentTypeForOcrFormat(task.format);
        asset.size = FileSize(paths[i]);
        assets.push_back(asset);
    }
    return assets;
}

std::string NormalizeExportType(std::string value) {
    value = NormalizeLower(value);
    if (value == "single_page") {
        return "single-page";
    }
    if (value == "multi_page") {
        return "multi-page";
    }
    return value;
}

std::string DefaultExportTypeForFileConvert(const std::string& output_format) {
    const std::string value = NormalizeImageFormat(output_format);
    if (value == "jpg" || value == "png") {
        return "single-page";
    }
    return "multi-page";
}

std::string DataUrlImageExtension(const std::string& value) {
    const std::string lower = NormalizeLower(value.substr(0, std::min<std::size_t>(value.size(), 64)));
    if (lower.find("data:image/png") == 0) {
        return "png";
    }
    if (lower.find("data:image/tiff") == 0 || lower.find("data:image/tif") == 0) {
        return "tiff";
    }
    if (lower.find("data:image/bmp") == 0) {
        return "bmp";
    }
    if (lower.find("data:image/webp") == 0) {
        return "webp";
    }
    return "jpg";
}

bool DecodeBase64ImagePayload(std::string value, std::string* decoded) {
    if (decoded == NULL) {
        return false;
    }
    const std::string::size_type comma_pos = value.find(',');
    if (value.find("data:") == 0 && comma_pos != std::string::npos) {
        value = value.substr(comma_pos + 1);
    }

    std::string compact;
    compact.reserve(value.size());
    for (std::string::const_iterator it = value.begin(); it != value.end(); ++it) {
        if (!std::isspace(static_cast<unsigned char>(*it))) {
            compact.push_back(*it);
        }
    }

    const std::string alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<int> table(256, -1);
    for (std::size_t i = 0; i < alphabet.size(); ++i) {
        table[static_cast<unsigned char>(alphabet[i])] = static_cast<int>(i);
    }

    int value_accumulator = 0;
    int bit_count = -8;
    decoded->clear();
    for (std::string::const_iterator it = compact.begin(); it != compact.end(); ++it) {
        const unsigned char ch = static_cast<unsigned char>(*it);
        if (ch == '=') {
            break;
        }
        if (table[ch] == -1) {
            return false;
        }
        value_accumulator = (value_accumulator << 6) + table[ch];
        bit_count += 6;
        if (bit_count >= 0) {
            decoded->push_back(static_cast<char>((value_accumulator >> bit_count) & 0xFF));
            bit_count -= 8;
        }
    }
    return !decoded->empty();
}

std::string OutputPathForIndexedAsset(const std::string& output_dir,
                                      const std::string& output_path,
                                      const std::string& prefix,
                                      int index,
                                      const std::string& extension) {
    if (index == 0 && !output_path.empty()) {
        return output_path;
    }
    std::ostringstream name;
    name << prefix;
    if (index > 0) {
        name << "-" << std::setw(3) << std::setfill('0') << (index + 1);
    }
    name << "." << extension;
    return JoinPath(output_dir, name.str());
}

} // namespace

CommandApplicationService::CommandApplicationService(const SdkConfig& config,
                                                     const ProviderBundle& providers,
                                                     std::shared_ptr<RuntimeConfigService> runtime_config)
    : config_(config),
      runtime_config_(runtime_config),
      providers_(providers),
      authorization_service_(providers_, [this]() {
          return runtime_config_ ? runtime_config_->AuthzBaseUrl() : std::string();
      }),
      device_facade_(providers_),
      graphic_facade_(providers_),
      ocr_facade_(providers_),
      ofd_facade_(providers_),
      recognition_facade_(providers_),
      sane_facade_(providers_),
      twain_facade_(providers_),
      storage_facade_(providers_),
      capture_task_service_(providers_, BuildDefaultAssetBaseUrl(config_)),
      image_enhance_task_service_(providers_, BuildDefaultAssetBaseUrl(config_)),
      next_image_task_seq_(1) {
    methods_.push_back(MakeMethod("system.ping", false, "SDK heartbeat probe"));
    methods_.push_back(MakeMethod("system.info", false, "SDK runtime status snapshot"));
    methods_.push_back(MakeMethod("system.capabilities", false, "List public methods and auth model"));
    methods_.push_back(MakeMethod("auth.create_session", false, "Create a bound session from token"));
    methods_.push_back(MakeMethod("auth.get_context", true, "Get the current bound auth context"));
    methods_.push_back(MakeMethod("auth.refresh_session", true, "Refresh the current bound session"));
    methods_.push_back(MakeMethod("auth.activate_offline", true, "Unlock one offline api key on this machine"));
    methods_.push_back(MakeMethod("auth.destroy_session", true, "Destroy the current bound session"));
    methods_.push_back(MakeMethod("device.switchTrueColorMode", true, "Switch device hardware true color mode"));
    methods_.push_back(MakeMethod("device.list", true, "List devices visible to the current session"));
    methods_.push_back(MakeMethod("device.get", true, "Get one device visible to the current session"));
    methods_.push_back(MakeMethod("device.open", true, "Open a device"));
    methods_.push_back(MakeMethod("device.close", true, "Close a device and release active preview resources"));
    methods_.push_back(MakeMethod("capture.take", true, "Capture a still image"));
    methods_.push_back(MakeMethod("capture.get", true, "Get one capture task snapshot"));
    methods_.push_back(MakeMethod("capture.session.get", true, "Get capture counts for the current command session"));
    methods_.push_back(MakeMethod("capture.set_turn_detect", true, "Enable or disable page-turn detection events"));
    methods_.push_back(MakeMethod("video.start", true, "Create one video stream session"));
    methods_.push_back(MakeMethod("video.stop", true, "Stop one video stream session"));
    methods_.push_back(MakeMethod("video.set_format", true, "Update one video stream format"));
    methods_.push_back(MakeMethod("video.set_profile", true, "Update one video stream processing profile"));
    methods_.push_back(MakeMethod("image.process", true, "Run one combined image-processing request"));
    methods_.push_back(MakeMethod("image.process_page", true, "Run page processing and keep the source image format"));
    methods_.push_back(MakeMethod("image.apply_color_mode", true, "Apply one color mode and keep the source image format"));
    methods_.push_back(MakeMethod("image.enhance_capabilities", true, "List image enhancement pipeline capabilities"));
    methods_.push_back(MakeMethod("image.enhance", true, "Submit one image enhancement pipeline task"));
    methods_.push_back(MakeMethod("image.enhance_get", true, "Get one image enhancement task snapshot"));
    methods_.push_back(MakeMethod("image.enhance_cancel", true, "Cancel one image enhancement task"));
    methods_.push_back(MakeMethod("image.enhance_workflow_list", true, "List saved image enhancement workflows"));
    methods_.push_back(MakeMethod("image.enhance_workflow_get", true, "Get one saved image enhancement workflow"));
    methods_.push_back(MakeMethod("image.enhance_workflow_save", true, "Save one image enhancement workflow"));
    methods_.push_back(MakeMethod("image.enhance_workflow_delete", true, "Delete one image enhancement workflow"));
    methods_.push_back(MakeMethod("ocr.recognize", true, "Submit one OCR request"));
    methods_.push_back(MakeMethod("ocr.get", true, "Get one OCR task snapshot"));
    methods_.push_back(MakeMethod("ocr.cancel", true, "Cancel one OCR task"));
    methods_.push_back(MakeMethod("ocr.extract_text", true, "Extract OCR text blocks from one image"));
    methods_.push_back(MakeMethod("ocr.online_capabilities", true, "List authorized online OCR capabilities"));
    methods_.push_back(MakeMethod("ocr.online_recognize", true, "Submit online OCR using Open AI points"));
    methods_.push_back(MakeMethod("ocr.online_get", true, "Get an online OCR task and results"));
    methods_.push_back(MakeMethod("ocr.online_cancel", true, "Cancel local online OCR waiting, not the cloud request"));
    methods_.push_back(MakeMethod("recognition.barcode_detect", true, "Detect barcode or QR code from one image"));
    methods_.push_back(MakeMethod("file.convert", true, "Submit one file conversion request"));
    methods_.push_back(MakeMethod("sane.status", true, "Get Linux-only SANE runtime status"));
    methods_.push_back(MakeMethod("sane.list", true, "List SANE scanner devices on Linux"));
    methods_.push_back(MakeMethod("sane.watch_start", true, "Start SANE device hotplug monitoring"));
    methods_.push_back(MakeMethod("sane.watch_stop", true, "Stop SANE device hotplug monitoring"));
    methods_.push_back(MakeMethod("sane.open", true, "Open one SANE scanner session"));
    methods_.push_back(MakeMethod("sane.close", true, "Close one SANE scanner session"));
    methods_.push_back(MakeMethod("sane.get_options", true, "Get normalized SANE scanner options"));
    methods_.push_back(MakeMethod("sane.set_options", true, "Set normalized SANE scanner options"));
    methods_.push_back(MakeMethod("sane.profile_list", true, "List saved SANE option profiles"));
    methods_.push_back(MakeMethod("sane.profile_save", true, "Save one SANE option profile"));
    methods_.push_back(MakeMethod("sane.profile_apply", true, "Apply one saved SANE option profile"));
    methods_.push_back(MakeMethod("sane.profile_delete", true, "Delete one saved SANE option profile"));
    methods_.push_back(MakeMethod("sane.scan", true, "Submit one SANE scan task"));
    methods_.push_back(MakeMethod("sane.scan_get", true, "Get one SANE scan task snapshot"));
    methods_.push_back(MakeMethod("sane.scan_cancel", true, "Cancel one SANE scan task"));
    methods_.push_back(MakeMethod("twain.status", true, "Get Windows-only TWAIN runtime status"));
    methods_.push_back(MakeMethod("twain.list", true, "List TWAIN sources on Windows"));
    methods_.push_back(MakeMethod("twain.watch_start", true, "Start TWAIN source list monitoring"));
    methods_.push_back(MakeMethod("twain.watch_stop", true, "Stop TWAIN source list monitoring"));
    methods_.push_back(MakeMethod("twain.open", true, "Open one TWAIN source session"));
    methods_.push_back(MakeMethod("twain.close", true, "Close one TWAIN source session"));
    methods_.push_back(MakeMethod("twain.get_capabilities", true, "Get normalized TWAIN source capabilities"));
    methods_.push_back(MakeMethod("twain.set_capabilities", true, "Set normalized TWAIN source capabilities"));
    methods_.push_back(MakeMethod("twain.profile_list", true, "List saved TWAIN capability profiles"));
    methods_.push_back(MakeMethod("twain.profile_save", true, "Save one TWAIN capability profile"));
    methods_.push_back(MakeMethod("twain.profile_apply", true, "Apply one saved TWAIN capability profile"));
    methods_.push_back(MakeMethod("twain.profile_delete", true, "Delete one saved TWAIN capability profile"));
    methods_.push_back(MakeMethod("twain.scan", true, "Submit one TWAIN scan task"));
    methods_.push_back(MakeMethod("twain.scan_get", true, "Get one TWAIN scan task snapshot"));
    methods_.push_back(MakeMethod("twain.scan_cancel", true, "Cancel one TWAIN scan task"));
    methods_.push_back(MakeMethod("storage.cleanup_temp", true, "Delete completed SDK Open temporary task data"));
}

void CommandApplicationService::SetProviderNames(const Json& provider_names) {
    provider_names_ = provider_names.is_object() ? provider_names : Json::object();
}

void CommandApplicationService::SetStatusSupplier(StatusSupplier supplier) {
    status_supplier_ = std::move(supplier);
}

void CommandApplicationService::SetVideoFrameSink(VideoFrameSink sink) {
    video_frame_sink_ = std::move(sink);
}

void CommandApplicationService::SetVideoStreamClosedSink(VideoStreamClosedSink sink) {
    video_stream_closed_sink_ = std::move(sink);
}

void CommandApplicationService::SetCommandEventSink(CommandEventSink sink) {
    capture_task_service_.SetEventSink(sink);
    image_enhance_task_service_.SetEventSink(sink);
    {
        std::lock_guard<std::mutex> lock(command_event_sink_mu_);
        command_event_sink_ = std::move(sink);
    }
    sane_facade_.SetDeviceEventSink([this](const SdkSaneDeviceEvent& event) {
        DispatchSaneDeviceEvent(event);
    });
    sane_facade_.SetScanTaskEventSink([this](const SdkSaneScanTaskEvent& event) {
        DispatchSaneScanTaskEvent(event);
    });
    twain_facade_.SetSourceEventSink([this](const SdkTwainSourceEvent& event) {
        DispatchTwainSourceEvent(event);
    });
    twain_facade_.SetScanTaskEventSink([this](const SdkTwainScanTaskEvent& event) {
        DispatchTwainScanTaskEvent(event);
    });
    if (providers_.device_provider) {
        providers_.device_provider->SetDeviceActionEventSink([this](const SdkDeviceActionEvent& event) {
            DispatchDeviceActionEvent(event);
        });
        providers_.device_provider->SetDeviceEventSink([this](const SdkDeviceEvent& event) {
            DispatchDeviceEvent(event);
        });
    }
}

Json CommandApplicationService::HandleRequest(const std::string& connection_id, const Json& request_json) {
    RememberCommandConnection(connection_id);
    if (!request_json.is_object()) {
        return BuildWsResponse("", SdkStatusCode::InvalidRequest, "invalid request");
    }

    Request request;
    request.request_id = GetOptionalStringField(request_json, "request_id");
    request.method = GetOptionalStringField(request_json, "method");
    request.params = GetOptionalObjectField(request_json, "params");
    request.client = GetOptionalObjectField(request_json, "client");

    if (request.request_id.empty()) {
        return BuildWsResponse("", SdkStatusCode::InvalidRequest, "request_id required");
    }
    if (request.method.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidMethod, "missing method");
    }

    SDK_OPEN_LOG_INFO("[command_application] request begin connection={} request_id={} method={}",
                      connection_id,
                      request.request_id,
                      request.method);

    const MethodDescriptor* descriptor = FindMethod(request.method);
    if (descriptor == NULL) {
        return BuildWsResponse(request.request_id, SdkStatusCode::UnsupportedMethod, "unsupported method");
    }

    // 任务注册和清理必须串行：避免“busy 检查通过后、删除前”又提交新任务。
    // 使用 recursive_mutex 是因为硬拍和异步回调可能在持锁路径中复用任务处理逻辑。
    std::unique_lock<std::recursive_mutex> storage_lifecycle_lock(storage_lifecycle_mu_, std::defer_lock);
    if (IsStorageWritingMethod(request.method)) {
        storage_lifecycle_lock.lock();
    }

    if (request.method == "system.ping") {
        return HandleSystemPing(request);
    }
    if (request.method == "system.info") {
        return HandleSystemInfo(request);
    }
    if (request.method == "system.capabilities") {
        return HandleSystemCapabilities(request);
    }
    if (request.method == "auth.create_session") {
        return HandleAuthCreateSession(connection_id, request);
    }
    if (request.method == "auth.get_context") {
        return HandleAuthGetContext(connection_id, request);
    }
    if (request.method == "auth.refresh_session") {
        return HandleAuthRefreshSession(connection_id, request);
    }
    if (request.method == "auth.activate_offline") {
        return HandleAuthActivateOffline(connection_id, request);
    }
    if (request.method == "auth.destroy_session") {
        return HandleAuthDestroySession(connection_id, request);
    }
    if (request.method == "device.switchTrueColorMode") {
        return HandleDeviceSwitchTrueColorMode(connection_id, request);
    }
    if (request.method == "device.list") {
        return HandleDeviceList(connection_id, request);
    }
    if (request.method == "device.get") {
        return HandleDeviceGet(connection_id, request);
    }
    if (request.method == "device.open") {
        return HandleDeviceOpen(connection_id, request);
    }
    if (request.method == "device.close") {
        return HandleDeviceClose(connection_id, request);
    }
    if (request.method == "capture.take") {
        return HandleCaptureTake(connection_id, request);
    }
    if (request.method == "capture.get") {
        return HandleCaptureGet(connection_id, request);
    }
    if (request.method == "capture.session.get") {
        return HandleCaptureSessionGet(connection_id, request);
    }
    if (request.method == "capture.set_turn_detect") {
        return HandleCaptureSetTurnDetect(connection_id, request);
    }
    if (request.method == "video.start") {
        return HandleVideoStart(connection_id, request);
    }
    if (request.method == "video.stop") {
        return HandleVideoStop(connection_id, request);
    }
    if (request.method == "video.set_format") {
        return HandleVideoSetFormat(connection_id, request);
    }
    if (request.method == "video.set_profile") {
        return HandleVideoSetProfile(connection_id, request);
    }
    if (request.method == "image.process") {
        return HandleImageProcess(connection_id, request);
    }
    if (request.method == "image.process_page") {
        return HandleImageProcessPage(connection_id, request);
    }
    if (request.method == "image.apply_color_mode") {
        return HandleImageApplyColorMode(connection_id, request);
    }
    if (request.method == "image.enhance_capabilities") {
        return HandleImageEnhanceCapabilities(connection_id, request);
    }
    if (request.method == "image.enhance") {
        return HandleImageEnhance(connection_id, request);
    }
    if (request.method == "image.enhance_get") {
        return HandleImageEnhanceGet(connection_id, request);
    }
    if (request.method == "image.enhance_cancel") {
        return HandleImageEnhanceCancel(connection_id, request);
    }
    if (request.method == "image.enhance_workflow_list") {
        return HandleImageEnhanceWorkflowList(connection_id, request);
    }
    if (request.method == "image.enhance_workflow_get") {
        return HandleImageEnhanceWorkflowGet(connection_id, request);
    }
    if (request.method == "image.enhance_workflow_save") {
        return HandleImageEnhanceWorkflowSave(connection_id, request);
    }
    if (request.method == "image.enhance_workflow_delete") {
        return HandleImageEnhanceWorkflowDelete(connection_id, request);
    }
    if (request.method == "ocr.recognize") {
        return HandleOcrRecognize(connection_id, request);
    }
    if (request.method == "ocr.get") {
        return HandleOcrGet(connection_id, request);
    }
    if (request.method == "ocr.cancel") {
        return HandleOcrCancel(connection_id, request);
    }
    if (request.method == "ocr.online_capabilities" || request.method == "ocr.online_recognize" ||
        request.method == "ocr.online_get" || request.method == "ocr.online_cancel") {
        return HandleOnlineOcr(connection_id, request);
    }
    if (request.method == "ocr.extract_text") {
        return HandleOcrExtractText(connection_id, request);
    }
    if (request.method == "recognition.barcode_detect") {
        return HandleBarcodeDetect(connection_id, request);
    }
    if (request.method == "file.convert") {
        return HandleFileConvert(connection_id, request);
    }
    if (request.method == "sane.status") {
        return HandleSaneStatus(connection_id, request);
    }
    if (request.method == "sane.list") {
        return HandleSaneList(connection_id, request);
    }
    if (request.method == "sane.watch_start") {
        return HandleSaneWatchStart(connection_id, request);
    }
    if (request.method == "sane.watch_stop") {
        return HandleSaneWatchStop(connection_id, request);
    }
    if (request.method == "sane.open") {
        return HandleSaneOpen(connection_id, request);
    }
    if (request.method == "sane.close") {
        return HandleSaneClose(connection_id, request);
    }
    if (request.method == "sane.get_options") {
        return HandleSaneGetOptions(connection_id, request);
    }
    if (request.method == "sane.set_options") {
        return HandleSaneSetOptions(connection_id, request);
    }
    if (request.method == "sane.profile_list") {
        return HandleSaneProfileList(connection_id, request);
    }
    if (request.method == "sane.profile_save") {
        return HandleSaneProfileSave(connection_id, request);
    }
    if (request.method == "sane.profile_apply") {
        return HandleSaneProfileApply(connection_id, request);
    }
    if (request.method == "sane.profile_delete") {
        return HandleSaneProfileDelete(connection_id, request);
    }
    if (request.method == "sane.scan") {
        return HandleSaneScan(connection_id, request);
    }
    if (request.method == "sane.scan_get") {
        return HandleSaneScanGet(connection_id, request);
    }
    if (request.method == "sane.scan_cancel") {
        return HandleSaneScanCancel(connection_id, request);
    }
    if (request.method == "twain.status") {
        return HandleTwainStatus(connection_id, request);
    }
    if (request.method == "twain.list") {
        return HandleTwainList(connection_id, request);
    }
    if (request.method == "twain.watch_start") {
        return HandleTwainWatchStart(connection_id, request);
    }
    if (request.method == "twain.watch_stop") {
        return HandleTwainWatchStop(connection_id, request);
    }
    if (request.method == "twain.open") {
        return HandleTwainOpen(connection_id, request);
    }
    if (request.method == "twain.close") {
        return HandleTwainClose(connection_id, request);
    }
    if (request.method == "twain.get_capabilities") {
        return HandleTwainGetCapabilities(connection_id, request);
    }
    if (request.method == "twain.set_capabilities") {
        return HandleTwainSetCapabilities(connection_id, request);
    }
    if (request.method == "twain.profile_list") {
        return HandleTwainProfileList(connection_id, request);
    }
    if (request.method == "twain.profile_save") {
        return HandleTwainProfileSave(connection_id, request);
    }
    if (request.method == "twain.profile_apply") {
        return HandleTwainProfileApply(connection_id, request);
    }
    if (request.method == "twain.profile_delete") {
        return HandleTwainProfileDelete(connection_id, request);
    }
    if (request.method == "twain.scan") {
        return HandleTwainScan(connection_id, request);
    }
    if (request.method == "twain.scan_get") {
        return HandleTwainScanGet(connection_id, request);
    }
    if (request.method == "twain.scan_cancel") {
        return HandleTwainScanCancel(connection_id, request);
    }
    if (request.method == "storage.cleanup_temp") {
        return HandleStorageCleanupTemp(connection_id, request);
    }

    return BuildWsResponse(request.request_id, SdkStatusCode::UnsupportedMethod, "unsupported method");
}

void CommandApplicationService::OnConnectionClosed(const std::string& connection_id) {
    CancelOnlineOcrTasks(connection_id);
    ForgetCommandConnection(connection_id);
    if (ForgetSaneWatchConnection(connection_id)) {
        SdkSaneWatchRequest sane_watch_request;
        sane_watch_request.connection_id = connection_id;
        sane_watch_request.enabled = false;
        sane_facade_.WatchStop(sane_watch_request);
    }
    if (ForgetTwainWatchConnection(connection_id)) {
        SdkTwainWatchRequest twain_watch_request;
        twain_watch_request.connection_id = connection_id;
        twain_watch_request.enabled = false;
        twain_facade_.WatchStop(twain_watch_request);
    }

    const std::vector<std::string> twain_sessions = ClearOpenedTwainSessions(connection_id);
    const std::vector<std::string> cancelled_twain_tasks = CancelActiveTwainTasksForSessions(twain_sessions);
    WaitTwainTasksTerminal(cancelled_twain_tasks);
    for (std::vector<std::string>::const_iterator it = twain_sessions.begin(); it != twain_sessions.end(); ++it) {
        SdkTwainCloseRequest close_request;
        close_request.session_id = *it;
        const SdkTwainCloseResult close_result = twain_facade_.CloseSource(close_request);
        SDK_OPEN_LOG_INFO("[command_application] connection cleanup twain.close session={} code={} closed={}",
                          close_request.session_id,
                          close_result.code,
                          close_result.closed);
        if (!close_result.closed && close_result.code != ToCode(SdkStatusCode::TwainSourceNotFound)) {
            // 扫描中的 Source 可能需要等待 cancel 在 provider worker 中生效；保留记录，避免会话残留后完全失去清理入口。
            RememberOpenedTwainSession(connection_id, close_request.session_id);
        }
    }

    authorization_service_.ClearConnection(connection_id);
    const std::vector<VideoSessionService::StreamBinding> removed = video_session_service_.ClearConnection(connection_id);
    for (std::vector<VideoSessionService::StreamBinding>::const_iterator it = removed.begin();
         it != removed.end();
         ++it) {
        // Windows private provider 的设备能力通过 DeviceFacade 转到 private C API。
        // 连接关闭时不能直接依赖 providers_.device_provider，否则 private 模式可能漏停预览。
        SdkVideoStopRequest stop_request;
        stop_request.device_id = it->device_id;
        device_facade_.StopVideo(AuthContext(), stop_request);
        if (video_stream_closed_sink_) {
            video_stream_closed_sink_(it->stream_id);
        }
    }
    const std::vector<std::string> opened_devices = ClearOpenedDevices(connection_id);
    for (std::vector<std::string>::const_iterator it = opened_devices.begin(); it != opened_devices.end(); ++it) {
        SdkDeviceCloseRequest close_request;
        close_request.device_id = *it;
        device_facade_.CloseDevice(AuthContext(), close_request);
    }
}

void CommandApplicationService::ShutdownActiveSessions() {
    CancelOnlineOcrTasks(std::string());
    // sdk_open 进程退出前的主动清理入口：先停所有预览流，再关闭所有已打开设备。
    // 这样设备不会等到底层 DeviceManager::release 兜底关闭。
    const std::vector<VideoSessionService::StreamBinding> streams = video_session_service_.ClearAll();
    SDK_OPEN_LOG_INFO("[command_application] shutdown cleanup streams={}", streams.size());
    for (std::vector<VideoSessionService::StreamBinding>::const_iterator it = streams.begin();
         it != streams.end();
         ++it) {
        SdkVideoStopRequest stop_request;
        stop_request.device_id = it->device_id;
        const SdkVideoStopResult stop_result = device_facade_.StopVideo(AuthContext(), stop_request);
        SDK_OPEN_LOG_INFO("[command_application] shutdown video.stop device={} code={} stopped={}",
                          stop_request.device_id,
                          stop_result.code,
                          stop_result.stopped);
        if (video_stream_closed_sink_) {
            video_stream_closed_sink_(it->stream_id);
        }
    }

    const std::vector<std::string> devices = ClearAllOpenedDevices();
    SDK_OPEN_LOG_INFO("[command_application] shutdown cleanup opened_devices={}", devices.size());
    for (std::vector<std::string>::const_iterator it = devices.begin(); it != devices.end(); ++it) {
        SdkDeviceCloseRequest close_request;
        close_request.device_id = *it;
        const SdkDeviceCloseResult close_result = device_facade_.CloseDevice(AuthContext(), close_request);
        SDK_OPEN_LOG_INFO("[command_application] shutdown device.close device={} code={} closed={}",
                          close_request.device_id,
                          close_result.code,
                          close_result.closed);
    }

    const std::vector<std::string> twain_sessions = ClearAllOpenedTwainSessions();
    SDK_OPEN_LOG_INFO("[command_application] shutdown cleanup twain_sessions={}", twain_sessions.size());
    const std::vector<std::string> cancelled_twain_tasks = CancelActiveTwainTasksForSessions(twain_sessions);
    WaitTwainTasksTerminal(cancelled_twain_tasks);
    for (std::vector<std::string>::const_iterator it = twain_sessions.begin(); it != twain_sessions.end(); ++it) {
        SdkTwainCloseRequest close_request;
        close_request.session_id = *it;
        const SdkTwainCloseResult close_result = twain_facade_.CloseSource(close_request);
        SDK_OPEN_LOG_INFO("[command_application] shutdown twain.close session={} code={} closed={}",
                          close_request.session_id,
                          close_result.code,
                          close_result.closed);
    }

    const std::vector<std::string> connections = ClearCommandConnections();
    for (std::vector<std::string>::const_iterator it = connections.begin(); it != connections.end(); ++it) {
        // 连接表和采集上下文已经整体清空；这里只释放连接绑定的授权和 SANE watch 状态。
        authorization_service_.ClearConnection(*it);
        if (ForgetSaneWatchConnection(*it)) {
            SdkSaneWatchRequest sane_watch_request;
            sane_watch_request.connection_id = *it;
            sane_watch_request.enabled = false;
            sane_facade_.WatchStop(sane_watch_request);
        }
        if (ForgetTwainWatchConnection(*it)) {
            SdkTwainWatchRequest twain_watch_request;
            twain_watch_request.connection_id = *it;
            twain_watch_request.enabled = false;
            twain_facade_.WatchStop(twain_watch_request);
        }
    }
}

void CommandApplicationService::DispatchSaneDeviceEvent(const SdkSaneDeviceEvent& event) {
    CommandEventSink sink;
    {
        std::lock_guard<std::mutex> lock(command_event_sink_mu_);
        sink = command_event_sink_;
    }
    if (!sink || event.connection_id.empty() || event.event_name.empty()) {
        return;
    }
    sink(event.connection_id,
         BuildWsEvent(event.event_name,
                      BuildSaneDeviceEventJson(event),
                      event.code,
                       event.message));
}

void CommandApplicationService::DispatchTwainSourceEvent(const SdkTwainSourceEvent& event) {
    CommandEventSink sink;
    {
        std::lock_guard<std::mutex> lock(command_event_sink_mu_);
        sink = command_event_sink_;
    }
    if (!sink || event.connection_id.empty() || event.event_name.empty()) {
        return;
    }
    sink(event.connection_id,
         BuildWsEvent(event.event_name,
                      BuildTwainSourceEventJson(event),
                      event.code,
                      event.message));
}

void CommandApplicationService::DispatchDeviceActionEvent(const SdkDeviceActionEvent& event) {
    std::lock_guard<std::recursive_mutex> storage_lock(storage_lifecycle_mu_);
    const bool is_hardgrab = event.type == SdkDeviceActionType::HardGrab;
    const std::string event_name = is_hardgrab ? "capture.hardgrab_detected" : "capture.turn_detected";
    CommandEventSink sink;
    {
        std::lock_guard<std::mutex> lock(command_event_sink_mu_);
        sink = command_event_sink_;
    }
    if (!sink || event.device_id.empty()) {
        SDK_OPEN_LOG_WARN("[sdk_device_action] drop event={} reason={} device={}",
                          event_name,
                          !sink ? "missing_sink" : "missing_device_id",
                          event.device_id);
        return;
    }

    std::vector<std::string> target_connections;
    {
        std::lock_guard<std::mutex> lock(opened_devices_mu_);
        for (std::map<std::string, std::set<std::string> >::const_iterator it = opened_devices_by_connection_.begin();
             it != opened_devices_by_connection_.end();
             ++it) {
            if (it->second.find(event.device_id) != it->second.end()) {
                target_connections.push_back(it->first);
            }
        }
    }
    if (target_connections.empty()) {
        SDK_OPEN_LOG_INFO("[sdk_device_action] drop event={} reason=no_open_connection device={}",
                          event_name,
                          event.device_id);
        return;
    }

    SDK_OPEN_LOG_INFO("[sdk_device_action] dispatch event={} device={} target_connections={}",
                      event_name,
                      event.device_id,
                      target_connections.size());
    for (std::vector<std::string>::const_iterator it = target_connections.begin(); it != target_connections.end(); ++it) {
        DeviceActionPayloadResult payload_result;
        if (is_hardgrab) {
            payload_result = BuildHardGrabPayload(*it, event);
        } else {
            payload_result.payload = Json{{"device_id", event.device_id},
                                          {"auto_capture", event.auto_capture},
                                          {"ts_ms", event.timestamp_ms}};
        }
        const Json ws_event = BuildWsEvent(event_name,
                                           payload_result.payload,
                                           payload_result.code,
                                           payload_result.message);
        sink(*it, ws_event);
    }
}

CommandApplicationService::DeviceActionPayloadResult
CommandApplicationService::BuildHardGrabPayload(const std::string& connection_id, const SdkDeviceActionEvent& event) {
    DeviceActionPayloadResult payload_result;
    Json& payload = payload_result.payload;
    payload = Json{{"device_id", event.device_id},
                   {"auto_capture", event.auto_capture},
                   {"ts_ms", event.timestamp_ms}};
    if (!event.capture.captured) {
        if (event.auto_capture) {
            payload["capture"] = BuildHardGrabEventCaptureJson(event.capture);
        }
        payload_result.code = event.capture.code;
        payload_result.message = event.capture.message.empty() ? "hardgrab image was not captured" : event.capture.message;
        return payload_result;
    }

    CaptureRuntimeContext capture_context;
    SdkCaptureProfile profile;
    if (GetRememberedCaptureContext(connection_id, event.device_id, &capture_context) && capture_context.has_profile) {
        profile = capture_context.profile;
    } else {
        profile = SdkCaptureProfile();
        profile.device_id = event.device_id;
    }
    profile.device_id = event.device_id;

    // 硬拍自动采集在语义上等价于 capture.take，任务创建前先复用
    // capture.take 的鉴权和配额检查；失败时不创建 task，直接在事件中回传原因。
    AuthorizationService::SessionResult session_result = RequireCapability(connection_id, "capture.take");
    if (!IsOkStatusCode(session_result.code)) {
        payload["capture"] = BuildHardGrabEventCaptureJson(event.capture);
        payload["accepted"] = false;
        payload["code"] = session_result.code;
        payload["message"] = session_result.message;
        payload["error"] = session_result.message;
        payload["warning"] = "hardgrab image was not processed: " + session_result.message;
        payload_result.code = session_result.code;
        payload_result.message = session_result.message;
        return payload_result;
    }
    std::string profile_error;
    const int output_profile_code =
        ApplyCaptureOutputCapabilities(session_result.auth_context, &profile, &profile_error);
    if (!IsOkStatusCode(output_profile_code)) {
        payload["capture"] = BuildHardGrabEventCaptureJson(event.capture);
        payload["accepted"] = false;
        payload["code"] = output_profile_code;
        payload["message"] = profile_error;
        payload["error"] = profile_error;
        payload["warning"] = "hardgrab image was not processed: " + profile_error;
        payload_result.code = output_profile_code;
        payload_result.message = profile_error;
        return payload_result;
    }
    CaptureTaskStartRequest start_request;
    start_request.connection_id = connection_id;
    start_request.session_token = session_result.session_token;
    start_request.device_id = event.device_id;
    start_request.timeout_ms = kDefaultCaptureTimeoutMs;
    start_request.auth_context = session_result.auth_context;
    start_request.profile = profile;
    if (capture_context.has_pipeline) {
        // 硬拍自动拍照与手动 capture.take 共用同一增强 workflow，避免按键触发时只输出基础处理结果。
        start_request.pipeline = capture_context.pipeline;
        // Profiles survive a session rebind; cloud credentials must not.
        start_request.online_api_key = session_result.token;
        start_request.online_region = session_result.auth_context.region;
        start_request.online_base_url = runtime_config_ ? runtime_config_->OnlineImageEnhanceBaseUrl() : "";
    }
    if (PipelineHasOnlineAi(start_request.pipeline) &&
        (!providers_.online_ai_provider || !HasOnlineImageEnhanceApiKey(session_result))) {
        payload_result.code = providers_.online_ai_provider ? ToCode(SdkStatusCode::CapabilityNotAllowed)
                                                           : ToCode(SdkStatusCode::ProviderNotReady);
        payload_result.message = "hardgrab online enhancement requires the Open AI provider and an online API Key";
        payload["accepted"] = false;
        payload["code"] = payload_result.code;
        payload["message"] = payload_result.message;
        payload["error"] = payload_result.message;
        return payload_result;
    }
    // raw_capture 只在 C++ 内部传递，最终文件由 capture task 写入自己的输出目录。
    start_request.raw_capture = event.capture;

    SDK_OPEN_LOG_INFO("[sdk_device_action] hardgrab task submit begin connection={} device={} profile_revision={} pipeline_steps={}",
                      connection_id,
                      event.device_id,
                      profile.revision,
                      start_request.pipeline.steps.size());
    CaptureTaskStartResult result = capture_task_service_.ReserveTask(start_request);
    if (!IsOkStatusCode(result.code)) {
        payload["capture"] = BuildHardGrabEventCaptureJson(event.capture);
        payload["accepted"] = false;
        payload["code"] = result.code;
        payload["message"] = result.message;
        payload["error"] = result.message;
        if (result.retry_after_ms > 0) {
            payload["retry_after_ms"] = result.retry_after_ms;
        }
        payload["warning"] = "hardgrab image was not processed: " + result.message;
        payload_result.code = result.code;
        payload_result.message = result.message;
        return payload_result;
    }

    // 只有物理采集窗口已成功占用并已登记 task 后才消耗配额；限频、
    // 设备采集中或登记失败不会扣减 capture.take quota。
    const AuthorizationService::SessionResult quota_result =
        ConsumeQuota(connection_id, "capture.take", BuildHardGrabQuotaRequestId(event));
    if (!IsOkStatusCode(quota_result.code)) {
        capture_task_service_.AbortReservedTask(result.task.task_id);
        payload["capture"] = BuildHardGrabEventCaptureJson(event.capture);
        payload["accepted"] = false;
        payload["code"] = quota_result.code;
        payload["message"] = quota_result.message;
        payload["error"] = quota_result.message;
        payload["warning"] = "hardgrab image was not processed: " + quota_result.message;
        payload_result.code = quota_result.code;
        payload_result.message = quota_result.message;
        return payload_result;
    }
    result = capture_task_service_.StartReservedTask(result.task.task_id);
    payload["capture"] = BuildHardGrabEventCaptureJson(event.capture);
    payload["accepted"] = result.accepted;
    payload["code"] = result.code;
    payload["message"] = result.message;
    payload_result.code = result.code;
    payload_result.message = result.message;
    if (result.accepted || !result.task.task_id.empty()) {
        payload["task"] = BuildCaptureTaskJson(result.task);
        payload["task_id"] = result.task.task_id;
        payload["status"] = result.task.status;
    }
    if (!IsOkStatusCode(result.code)) {
        payload["error"] = result.message;
    }
    SDK_OPEN_LOG_INFO("[sdk_device_action] hardgrab task submit end connection={} device={} task_id={} accepted={} code={} message={}",
                      connection_id,
                      event.device_id,
                      result.task.task_id,
                      result.accepted,
                      result.code,
                      result.message);
    return payload_result;
}

void CommandApplicationService::DispatchDeviceEvent(const SdkDeviceEvent& event) {
    const bool is_added = event.type == "added";
    const bool is_removed = event.type == "removed";
    const bool is_stream_error = event.type == "stream_error";
    if (!is_added && !is_removed && !is_stream_error) {
        SDK_OPEN_LOG_WARN("[sdk_device_event] drop event reason=unknown_type type={} device={}",
                          event.type,
                          event.device_id);
        return;
    }
    const std::string event_name = is_added
        ? "device.added"
        : (is_stream_error ? "device.stream_error" : "device.removed");
    CommandEventSink sink;
    {
        std::lock_guard<std::mutex> lock(command_event_sink_mu_);
        sink = command_event_sink_;
    }
    if (!sink || (!is_added && event.device_id.empty())) {
        SDK_OPEN_LOG_WARN("[sdk_device_event] drop event={} reason={} device={}",
                          event_name,
                          !sink ? "missing_sink" : "missing_device_id",
                          event.device_id);
        return;
    }

    std::vector<std::string> target_connections;
    // true 表示这是 inventory 变化通知，不携带具体 device_id；false 表示已打开/预览设备的精确移除通知。
    bool inventory_changed_payload = is_added;
    if (is_added) {
        // 新增设备没有已打开会话可反查，必须广播给当前 command 连接，初次无设备页面才能收到并刷新 device.list。
        target_connections = ListCommandConnections();
    } else {
        if (is_removed) {
            target_connections = ForgetOpenedDeviceFromAllConnections(event.device_id);
        }
        const std::vector<VideoSessionService::StreamBinding> removed_streams =
            video_session_service_.ClearDevice(event.device_id);
        for (std::vector<VideoSessionService::StreamBinding>::const_iterator it = removed_streams.begin();
             it != removed_streams.end();
             ++it) {
            if (video_stream_closed_sink_) {
                video_stream_closed_sink_(it->stream_id);
            }
            if (std::find(target_connections.begin(), target_connections.end(), it->connection_id) == target_connections.end()) {
                target_connections.push_back(it->connection_id);
            }
        }
        for (std::vector<std::string>::const_iterator it = target_connections.begin(); it != target_connections.end(); ++it) {
            ForgetCaptureProfile(*it, event.device_id);
        }
        if (target_connections.empty()) {
            if (is_removed) {
                // 未打开设备没有精确会话归属，只广播 inventory 变化；payload 不携带 device_id，避免把未授权/未打开设备信息透给 demo。
                target_connections = ListCommandConnections();
                inventory_changed_payload = true;
            } else {
                // A stream error belongs only to connections that owned the
                // failed stream. Do not broadcast a device id when the stream
                // was already cleared by an explicit stop.
                target_connections.clear();
            }
        }
    }

    if (target_connections.empty()) {
        SDK_OPEN_LOG_INFO("[sdk_device_event] drop event={} reason=no_target_connection device={}",
                          event_name,
                          event.device_id);
        return;
    }

    Json payload = inventory_changed_payload
        // inventory 变化只提示客户端重新 device.list，不透出具体 device_id。
        ? Json{{"reason", event.reason},
               {"ts_ms", event.timestamp_ms}}
        : Json{{"device_id", event.device_id},
               {"reason", event.reason},
               {"was_opened", event.was_opened},
               {"was_streaming", event.was_streaming},
               {"ts_ms", event.timestamp_ms}};
    const Json ws_event = BuildWsEvent(event_name, payload);
    SDK_OPEN_LOG_INFO("[sdk_device_event] dispatch event={} mode={} device={} target_connections={}",
                      event_name,
                      inventory_changed_payload ? "inventory_changed" : "exact_device",
                      event.device_id,
                      target_connections.size());
    for (std::vector<std::string>::const_iterator it = target_connections.begin(); it != target_connections.end(); ++it) {
        sink(*it, ws_event);
    }
}

void CommandApplicationService::DispatchSaneScanTaskEvent(const SdkSaneScanTaskEvent& event) {
    std::lock_guard<std::recursive_mutex> storage_lock(storage_lifecycle_mu_);
    SdkSaneScanTask task = event.task;
    EnsureSaneImageAssets(&task);
    for (std::vector<SdkCaptureAsset>::iterator it = task.assets.begin(); it != task.assets.end(); ++it) {
        *it = AttachImageAssetUrls(task.task_id, *it);
        RegisterImageAsset(task.connection_id, task.task_id, *it);
    }

    SdkImageEnhancePipeline sane_pipeline;
    std::string online_api_key;
    std::string online_base_url;
    {
        std::lock_guard<std::mutex> lock(sane_tasks_mu_);
        std::map<std::string, SdkImageEnhancePipeline>::const_iterator pipeline_it = sane_pipelines_by_task_.find(task.task_id);
        if (pipeline_it != sane_pipelines_by_task_.end()) {
            sane_pipeline = pipeline_it->second;
        }
        std::map<std::string, std::string>::const_iterator api_key_it = sane_online_api_keys_by_task_.find(task.task_id);
        if (api_key_it != sane_online_api_keys_by_task_.end()) {
            online_api_key = api_key_it->second;
        }
        std::map<std::string, std::string>::const_iterator base_url_it = sane_online_base_urls_by_task_.find(task.task_id);
        if (base_url_it != sane_online_base_urls_by_task_.end()) {
            online_base_url = base_url_it->second;
        }
    }
    if (task.status == "completed" && !sane_pipeline.steps.empty() && !task.output_paths.empty()) {
        task.status = "enhancing";
        task.phase = "enhancing";
        task.progress = 90;
        task.message = "enhancing scan pages";
        {
            std::lock_guard<std::mutex> lock(sane_tasks_mu_);
            sane_tasks_[task.task_id] = task;
        }
        CommandEventSink enhance_sink;
        {
            std::lock_guard<std::mutex> lock(command_event_sink_mu_);
            enhance_sink = command_event_sink_;
        }
        if (enhance_sink && !task.connection_id.empty()) {
            enhance_sink(task.connection_id,
                         BuildWsEvent("sane.scan_changed",
                                      Json{{"task_id", task.task_id},
                                           {"task", BuildSaneScanTaskJson(task)},
                                           {"provider", ProviderNameOrEmpty(provider_names_, "sane")}},
                                      ToCode(SdkStatusCode::Ok),
                                      task.message));
        }

        std::vector<SdkImageEnhancePage> pages;
        for (std::size_t i = 0; i < task.output_paths.size(); ++i) {
            SdkImageEnhancePage page;
            page.source_index = static_cast<int>(i + 1);
            page.output_index = static_cast<int>(i + 1);
            page.path = task.output_paths[i];
            pages.push_back(page);
        }
        bool enhance_failed = false;
        std::string enhance_error;
        if (!providers_.image_enhance_provider) {
            enhance_failed = true;
            enhance_error = "image enhance provider is not available";
        }
        for (std::size_t step_index = 0; !enhance_failed && step_index < sane_pipeline.steps.size(); ++step_index) {
            const SdkImageEnhanceStep& step = sane_pipeline.steps[step_index];
            if (!step.enabled) {
                continue;
            }
            SdkImageEnhanceStepRequest step_request;
            step_request.task_id = task.task_id;
            step_request.step = step;
            step_request.pages = pages;
            step_request.output_dir = JoinPath(task.output_dir.empty() ? GetSdkOpenTaskAssetDir("sane", task.task_id, "enhance")
                                                                            : task.output_dir,
                                                    "enhance-step-" + std::to_string(static_cast<long long>(step_index + 1)));
            step_request.online_api_key = online_api_key;
            step_request.online_base_url = online_base_url;
            {
                std::lock_guard<std::mutex> lock(sane_tasks_mu_);
                std::string& prefix = sane_online_request_prefixes_by_task_[task.task_id];
                if (prefix.empty()) prefix = NewOnlineAiClientRequestId();
                step_request.online_request_prefix = prefix;
                step_request.online_region = sane_online_regions_by_task_[task.task_id];
            }
            EnsureDirectoryRecursive(step_request.output_dir);
            const SdkImageEnhanceStepResult step_result = providers_.online_ai_provider && IsOnlineAiImageCapability(step.type)
                ? ExecuteOnlineAiImageStep(providers_, step_request, step_index, [this, &task]() {
                      std::lock_guard<std::mutex> lock(sane_tasks_mu_);
                      const std::map<std::string, SdkSaneScanTask>::const_iterator current = sane_tasks_.find(task.task_id);
                      return current != sane_tasks_.end() && current->second.cancel_requested;
                  })
                : providers_.image_enhance_provider->RunStep(step_request);
            if (!IsOkStatusCode(step_result.code)) {
                if (step.on_error == "skip") {
                    continue;
                }
                enhance_failed = true;
                enhance_error = step_result.message;
                break;
            }
            pages = step_result.pages;
        }

        if (enhance_failed || pages.empty()) {
            task.status = "failed";
            task.phase = "failed";
            task.progress = 100;
            task.message = enhance_failed ? enhance_error : "image enhance produced no output pages";
            task.error = task.message;
        } else {
            task.output_paths.clear();
            task.assets.clear();
            for (std::vector<SdkImageEnhancePage>::const_iterator it = pages.begin(); it != pages.end(); ++it) {
                task.output_paths.push_back(it->path);
                SdkCaptureAsset asset;
                asset.asset_id = "asset-sane-enhanced-page-" + std::to_string(static_cast<long long>(task.assets.size() + 1));
                asset.kind = "sane_scan_enhanced_page";
                asset.path = it->path;
                asset.content_type = ContentTypeForImageExtension(ExtensionFromFilename(it->path));
                asset.size = FileSize(it->path);
                asset = AttachImageAssetUrls(task.task_id, asset);
                RegisterImageAsset(task.connection_id, task.task_id, asset);
                task.assets.push_back(asset);
            }
            task.output_path = task.output_paths.empty() ? "" : task.output_paths.front();
            task.page_count = static_cast<int>(task.output_paths.size());
            task.status = "completed";
            task.phase = "enhanced";
            task.progress = 94;
            task.message = "scan pages enhanced";
        }
    }

    const std::string document_target = NormalizeImageFormat(task.output_type);
    if (task.status == "completed" &&
        (document_target == "pdf" || document_target == "ofd" || document_target == "tiff") &&
        !task.output_paths.empty()) {
        SdkSaneScanTask converting_task = task;
        converting_task.status = "converting";
        converting_task.phase = "converting";
        converting_task.progress = 95;
        converting_task.message = "converting scan pages";
        {
            std::lock_guard<std::mutex> lock(sane_tasks_mu_);
            sane_tasks_[converting_task.task_id] = converting_task;
        }

        CommandEventSink sink;
        {
            std::lock_guard<std::mutex> lock(command_event_sink_mu_);
            sink = command_event_sink_;
        }
        if (sink && !converting_task.connection_id.empty()) {
            sink(converting_task.connection_id,
                 BuildWsEvent("sane.scan_changed",
                              Json{{"task_id", converting_task.task_id},
                                   {"task", BuildSaneScanTaskJson(converting_task)},
                                   {"provider", ProviderNameOrEmpty(provider_names_, "sane")}},
                              ToCode(SdkStatusCode::Ok),
                              "converting scan pages"));
        }

        SdkFileConvertRequest convert_request;
        convert_request.input_paths = task.output_paths;
        convert_request.source_type = "images";
        convert_request.source_format = "image";
        convert_request.target_type = document_target;
        convert_request.output_format = document_target;
        convert_request.export_type = task.export_type.empty() ? "multi-page" : task.export_type;
        convert_request.output_dir = task.output_dir.empty()
                                         ? GetSdkOpenTaskAssetDir("sane", task.task_id, "outputs")
                                         : task.output_dir;
        convert_request.output_path = task.output_path;
        if (convert_request.export_type != "single-page" && convert_request.output_path.empty()) {
            convert_request.output_path = JoinPath(convert_request.output_dir, "scan." + ExtensionForFileConvertFormat(document_target));
        }

        if (!EnsureDirectoryRecursive(convert_request.output_dir)) {
            task.status = "failed";
            task.phase = "failed";
            task.progress = 100;
            task.message = "failed to create SANE conversion output directory";
            task.error = task.message;
        } else {
            const SdkFileConvertResult convert_result = ofd_facade_.Convert(convert_request);
            if (IsOkStatusCode(convert_result.code)) {
                task.output_type = document_target;
                task.output_format = document_target;
                task.output_dir = convert_request.output_dir;
                task.output_path = convert_result.output_path;
                task.output_paths = convert_result.output_paths;
                task.assets.clear();
                for (std::vector<std::string>::const_iterator it = task.output_paths.begin();
                     it != task.output_paths.end();
                     ++it) {
                    SdkCaptureAsset asset;
                    asset.asset_id = "asset-sane-output-" + std::to_string(static_cast<long long>(task.assets.size() + 1));
                    asset.kind = "sane_scan_output";
                    asset.path = *it;
                    asset.content_type = ContentTypeForFileConvertFormat(document_target);
                    asset.size = FileSize(*it);
                    asset = AttachImageAssetUrls(task.task_id, asset);
                    RegisterImageAsset(task.connection_id, task.task_id, asset);
                    task.assets.push_back(asset);
                }
                task.status = "completed";
                task.phase = "completed";
                task.progress = 100;
                task.message = "scan converted";
                task.error.clear();
            } else {
                task.status = "failed";
                task.phase = "failed";
                task.progress = 100;
                task.message = convert_result.message;
                task.error = convert_result.message;
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(sane_tasks_mu_);
        sane_tasks_[task.task_id] = task;
    }

    CommandEventSink sink;
    {
        std::lock_guard<std::mutex> lock(command_event_sink_mu_);
        sink = command_event_sink_;
    }
    if (!sink || task.connection_id.empty()) {
        return;
    }
    sink(task.connection_id,
         BuildWsEvent(event.event_name.empty() ? "sane.scan_changed" : event.event_name,
                      Json{{"task_id", task.task_id},
                           {"task", BuildSaneScanTaskJson(task)},
                           {"provider", ProviderNameOrEmpty(provider_names_, "sane")}},
                      event.code,
                      task.message.empty() ? event.message : task.message));
}

bool CommandApplicationService::FinalizeTwainScanTask(SdkTwainScanTask* task) {
    if (task == NULL || task->task_id.empty()) {
        return false;
    }
    EnsureTwainImageAssets(task);
    for (std::vector<SdkCaptureAsset>::iterator it = task->assets.begin();
         it != task->assets.end();
         ++it) {
        *it = AttachImageAssetUrls(task->task_id, *it);
        RegisterImageAsset(task->connection_id, task->task_id, *it);
    }

    const std::string document_target = NormalizeImageFormat(task->output_type);
    if (IsTwainDocumentTarget(document_target)) {
        if (IsTwainDocumentOutputFinal(*task, document_target)) {
            EnsureTwainImageAssets(task);
            for (std::vector<SdkCaptureAsset>::iterator it = task->assets.begin();
                 it != task->assets.end();
                 ++it) {
                *it = AttachImageAssetUrls(task->task_id, *it);
                RegisterImageAsset(task->connection_id, task->task_id, *it);
            }
            return false;
        }
        SdkTwainScanTask cached_task;
        bool has_cached_task = false;
        {
            std::lock_guard<std::mutex> lock(twain_tasks_mu_);
            std::map<std::string, SdkTwainScanTask>::const_iterator it = twain_tasks_.find(task->task_id);
            if (it != twain_tasks_.end() && ShouldUseCachedTwainDocumentTask(it->second, document_target)) {
                cached_task = it->second;
                has_cached_task = true;
            }
        }
        if (has_cached_task) {
            // helper/provider 可能返回原始 BMP 快照；主进程缓存已进入封装或已完成时，以缓存为准，避免 scan_get 重复转换生成 _2 文件。
            *task = cached_task;
            EnsureTwainImageAssets(task);
            for (std::vector<SdkCaptureAsset>::iterator it = task->assets.begin();
                 it != task->assets.end();
                 ++it) {
                *it = AttachImageAssetUrls(task->task_id, *it);
                RegisterImageAsset(task->connection_id, task->task_id, *it);
            }
            SDK_OPEN_LOG_INFO("[twain] finalize skip duplicate task={} status={} output_path={} output_count={}",
                              task->task_id,
                              task->status,
                              task->output_path,
                              task->output_paths.size());
            return false;
        }
    }
    const std::string requested_output_type = NormalizeImageFormat(task->output_type);
    const std::string requested_image_format = NormalizeImageFormat(task->output_format);
    if (task->status == "completed" &&
        requested_output_type == "images" &&
        !requested_image_format.empty() &&
        IsTwainImageTargetFormat(requested_image_format) &&
        !task->output_paths.empty()) {
        bool needs_image_conversion = false;
        for (std::vector<std::string>::const_iterator it = task->output_paths.begin();
             it != task->output_paths.end();
             ++it) {
            if (NormalizeImageFormat(ExtensionFromFilename(*it)) != requested_image_format) {
                needs_image_conversion = true;
                break;
            }
        }
        if (needs_image_conversion) {
            // native/memory 会先落 BMP 中间页；images 目标在 sdk_open 层逐页转成用户选择的图片格式。
            const std::string output_dir =
                (task->output_dir.empty() || IsTwainInternalPagesDir(*task, task->output_dir))
                    ? GetSdkOpenTaskAssetDir("twain", task->task_id, "outputs")
                    : task->output_dir;
            if (!EnsureDirectoryRecursive(output_dir)) {
                task->status = "failed";
                task->phase = "failed";
                task->progress = 100;
                task->message = "failed to create TWAIN image output directory: output_dir=" + output_dir;
                task->error = task->message;
                {
                    std::lock_guard<std::mutex> lock(twain_tasks_mu_);
                    twain_tasks_[task->task_id] = *task;
                }
                return true;
            }

            std::vector<std::string> converted_paths;
            std::vector<SdkCaptureAsset> converted_assets;
            for (std::size_t i = 0; i < task->output_paths.size(); ++i) {
                const std::string output_path = JoinPath(
                    output_dir,
                    "twain-page-" + FormatTwainPageIndex(i + 1) + "." + ExtensionForImageFormat(requested_image_format));
                SdkFormatConvertRequest format_request;
                format_request.input_path = task->output_paths[i];
                format_request.output_path = output_path;
                format_request.output_format = requested_image_format;
                const SdkFormatConvertResult format_result = graphic_facade_.ConvertImageFormat(format_request);
                if (!IsOkStatusCode(format_result.code)) {
                    task->status = "failed";
                    task->phase = "failed";
                    task->progress = 100;
                    task->message = format_result.message;
                    task->error = format_result.message;
                    {
                        std::lock_guard<std::mutex> lock(twain_tasks_mu_);
                        twain_tasks_[task->task_id] = *task;
                    }
                    return true;
                }
                const std::string final_path = format_result.output_path.empty() ? output_path : format_result.output_path;
                converted_paths.push_back(final_path);

                SdkCaptureAsset asset;
                asset.asset_id = "asset-twain-page-" + FormatTwainPageIndex(i + 1);
                asset.kind = "twain_scan_page";
                asset.path = final_path;
                asset.content_type = ContentTypeForImageExtension(ExtensionForImageFormat(requested_image_format));
                asset.size = FileSize(final_path);
                asset = AttachImageAssetUrls(task->task_id, asset);
                RegisterImageAsset(task->connection_id, task->task_id, asset);
                converted_assets.push_back(asset);
            }

            task->output_format = requested_image_format;
            task->output_dir = output_dir;
            task->output_paths = converted_paths;
            task->output_path = converted_paths.empty() ? "" : converted_paths.front();
            task->last_page_path = converted_paths.empty() ? "" : converted_paths.back();
            task->assets = converted_assets;
            task->export_type = "single-page";
            task->phase = "completed";
            task->progress = 100;
            task->message = "TWAIN scan image pages converted";
            task->error.clear();
            {
                std::lock_guard<std::mutex> lock(twain_tasks_mu_);
                twain_tasks_[task->task_id] = *task;
            }
        }
    }
    if (task->status != "completed" ||
        !IsTwainDocumentTarget(document_target) ||
        task->output_paths.empty()) {
        if (task->status == "completed" && document_target == "images") {
            // provider 只产出中间 BMP 页；images 目标返回实际页路径，避免把目录型 output_path 原样回传。
            task->output_path = task->output_paths.empty() ? "" : task->output_paths.front();
            task->last_page_path = task->output_paths.empty() ? "" : task->output_paths.back();
        }
        return false;
    }

    SdkFileConvertRequest convert_request;
    convert_request.input_paths = task->output_paths;
    convert_request.source_type = "images";
    convert_request.source_format = "image";
    convert_request.target_type = document_target;
    convert_request.output_format = document_target;
    convert_request.export_type = task->export_type.empty() ? "multi-page" : task->export_type;
    // TWAIN provider/helper 先落 BMP 中间页；文档输出必须写入最终 outputs 目录，
    // 不能把 pages 目录或第一页 BMP 临时路径继续当成 TIFF/PDF/OFD 的目标。
    convert_request.output_dir = (task->output_dir.empty() || IsTwainInternalPagesDir(*task, task->output_dir))
                                     ? GetSdkOpenTaskAssetDir("twain", task->task_id, "outputs")
                                     : task->output_dir;
    convert_request.output_path = (LooksLikeDirectoryOutputPath(task->output_path) ||
                                   IsTwainIntermediatePagePath(*task, task->output_path))
                                      ? ""
                                      : task->output_path;
    if (convert_request.export_type == "single-page" &&
        !task->output_path.empty() &&
        LooksLikeDirectoryOutputPath(task->output_path) &&
        !IsTwainInternalPagesDir(*task, task->output_path)) {
        convert_request.output_dir = NormalizeDirectoryHintPath(task->output_path);
    }
    if (convert_request.export_type != "single-page" && convert_request.output_path.empty()) {
        convert_request.output_path = JoinPath(convert_request.output_dir, "scan." + ExtensionForFileConvertFormat(document_target));
    }

    SDK_OPEN_LOG_INFO("[twain] finalize convert task={} target={} export={} output_dir={} output_path={} input_count={}",
                      task->task_id,
                      document_target,
                      convert_request.export_type,
                      convert_request.output_dir,
                      convert_request.output_path,
                      convert_request.input_paths.size());

    task->status = "converting";
    task->phase = "converting";
    task->progress = 95;
    task->message = "converting TWAIN scan pages";
    {
        std::lock_guard<std::mutex> lock(twain_tasks_mu_);
        twain_tasks_[task->task_id] = *task;
    }

    if (!EnsureDirectoryRecursive(convert_request.output_dir)) {
        task->status = "failed";
        task->phase = "failed";
        task->progress = 100;
        task->message = "failed to create TWAIN conversion output directory: output_dir=" + convert_request.output_dir;
        task->error = task->message;
        SDK_OPEN_LOG_ERROR("[twain] finalize create output directory failed task={} output_dir={}",
                           task->task_id,
                           convert_request.output_dir);
        return true;
    }

    const SdkFileConvertResult convert_result = ofd_facade_.Convert(convert_request);
    if (IsOkStatusCode(convert_result.code)) {
        task->output_type = document_target;
        task->output_format = document_target;
        task->output_dir = convert_request.output_dir;
        task->output_path = convert_result.output_path;
        task->output_paths = convert_result.output_paths;
        task->last_page_path = task->output_paths.empty() ? "" : task->output_paths.back();
        task->assets.clear();
        for (std::vector<std::string>::const_iterator it = task->output_paths.begin();
             it != task->output_paths.end();
             ++it) {
            SdkCaptureAsset asset;
            asset.asset_id = "asset-twain-output-" + std::to_string(static_cast<long long>(task->assets.size() + 1));
            asset.kind = "twain_scan_output";
            asset.path = *it;
            asset.content_type = ContentTypeForFileConvertFormat(document_target);
            asset.size = FileSize(*it);
            asset = AttachImageAssetUrls(task->task_id, asset);
            RegisterImageAsset(task->connection_id, task->task_id, asset);
            task->assets.push_back(asset);
        }
        task->status = "completed";
        task->phase = "completed";
        task->progress = 100;
        task->message = "TWAIN scan converted";
        task->error.clear();
        SDK_OPEN_LOG_INFO("[twain] finalize convert completed task={} output_path={} output_count={}",
                          task->task_id,
                          task->output_path,
                          task->output_paths.size());
    } else {
        task->status = "failed";
        task->phase = "failed";
        task->progress = 100;
        task->message = convert_result.message;
        task->error = convert_result.message;
        SDK_OPEN_LOG_ERROR("[twain] finalize convert failed task={} code={} message={} output_dir={} output_path={}",
                           task->task_id,
                           convert_result.code,
                           convert_result.message,
                           convert_request.output_dir,
                           convert_request.output_path);
    }
    return true;
}

void CommandApplicationService::DispatchTwainScanTaskEvent(const SdkTwainScanTaskEvent& event) {
    std::lock_guard<std::recursive_mutex> storage_lock(storage_lifecycle_mu_);
    SdkTwainScanTask task = event.task;
    if (task.task_id.empty()) {
        return;
    }
    FinalizeTwainScanTask(&task);
    {
        std::lock_guard<std::mutex> lock(twain_tasks_mu_);
        twain_tasks_[task.task_id] = task;
    }

    CommandEventSink sink;
    {
        std::lock_guard<std::mutex> lock(command_event_sink_mu_);
        sink = command_event_sink_;
    }
    if (!sink || task.connection_id.empty()) {
        return;
    }
    sink(task.connection_id,
         BuildWsEvent(event.event_name.empty() ? "twain.scan_changed" : event.event_name,
                      Json{{"task_id", task.task_id},
                           {"task", BuildTwainScanTaskJson(task)},
                           {"provider", provider_names_.value("twain", "")}},
                      event.code,
                      task.message.empty() ? event.message : task.message));
}

Json CommandApplicationService::BuildCapabilitiesJson() const {
    Json methods = Json::array();
    for (std::vector<MethodDescriptor>::const_iterator it = methods_.begin(); it != methods_.end(); ++it) {
        methods.push_back(Json{
            {"method", it->method},
            {"requires_session", it->requires_session},
            {"summary", it->summary},
        });
    }

    return Json{
        {"auth_model",
         {
             {"connection_requires_token", false},
             {"session_field", "session_token"},
             {"session_binding", "connection_bound"},
             {"video_binding", "session_token + stream_id"},
         }},
        {"methods", std::move(methods)},
        {"platform_capabilities",
          Json{{"sane",
                Json{{"supported_platforms", Json::array({"linux"})},
                     {"linux_only", true},
                     {"provider", ProviderNameOrEmpty(provider_names_, "sane")}}},
               {"twain",
                Json{{"supported_platforms", Json::array({"windows"})},
                     {"windows_only", true},
                     {"provider", provider_names_.value("twain", "")}}}}},
    };
}

Json CommandApplicationService::BuildAdminAuthJson() const {
    Json sessions = Json::array();
    const std::vector<AuthorizationService::SessionResult> snapshots = authorization_service_.SnapshotSessions();
    for (std::vector<AuthorizationService::SessionResult>::const_iterator it = snapshots.begin();
         it != snapshots.end();
         ++it) {
        sessions.push_back(BuildAdminSessionJson(*it));
    }

    return Json{
        {"providers", provider_names_},
        {"activeSessionCount", sessions.size()},
        {"sessions", sessions},
        {"capabilityCatalog", BuildCapabilitiesJson()},
    };
}

Json CommandApplicationService::ActivateOfflineForAdmin(const std::string& connection_id, const Json& request) {
    const std::string auth_code = GetOptionalStringField(request, "auth_code");
    if (auth_code.empty()) {
        return BuildErrorBody(SdkStatusCode::InvalidParams, "auth_code required", Json{{"connectionId", connection_id}});
    }

    const AuthorizationService::SessionResult session_result =
        authorization_service_.ActivateOffline(connection_id, auth_code);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildErrorBody(session_result.code, session_result.message, Json{{"connectionId", connection_id}});
    }
    return Json{{"code", ToCode(SdkStatusCode::Ok)},
                {"message", "ok"},
                {"session", BuildAdminSessionJson(session_result)}};
}

VideoSessionService::ValidationResult CommandApplicationService::ValidateVideoStream(const std::string& session_token,
                                                                                     const std::string& stream_id) const {
    return video_session_service_.Validate(session_token, stream_id);
}

CommandApplicationService::AssetAccessResult CommandApplicationService::ResolveAsset(const std::string& session_token,
                                                                                    const std::string& task_id,
                                                                                    const std::string& asset_id) const {
    AssetAccessResult result;
    AuthorizationService::SessionResult session_result = authorization_service_.RequireSessionToken(session_token);
    if (!IsOkStatusCode(session_result.code)) {
        result.code = session_result.code;
        result.message = session_result.message;
        return result;
    }

    AssetAccessResult image_asset = ResolveImageAsset(session_result.connection_id, task_id, asset_id);
    if (IsOkStatusCode(image_asset.code)) {
        const bool can_read_image_asset =
            IsOkStatusCode(authorization_service_.RequireCapability(session_result.connection_id, "image.process").code) ||
            IsOkStatusCode(authorization_service_.RequireCapability(session_result.connection_id, "image.enhance").code) ||
            IsOkStatusCode(authorization_service_.RequireCapability(session_result.connection_id, "file.convert").code) ||
            IsOkStatusCode(authorization_service_.RequireCapability(session_result.connection_id, "ocr.recognize").code) ||
            IsOkStatusCode(authorization_service_.RequireCapability(session_result.connection_id, "sane.scan").code) ||
            (providers_.online_ai_provider && session_result.auth_context.license_mode == "online_api_key");
        if (!can_read_image_asset) {
            result.code = ToCode(SdkStatusCode::CapabilityNotAllowed);
            result.message = "capability not allowed";
            return result;
        }
        return image_asset;
    }

    if (IsOkStatusCode(authorization_service_.RequireCapability(session_result.connection_id, "image.enhance").code)) {
        const SdkImageEnhanceTaskSnapshot enhance_task = image_enhance_task_service_.GetTask(session_result.connection_id, task_id);
        if (IsOkStatusCode(enhance_task.code)) {
            for (std::vector<SdkCaptureAsset>::const_iterator it = enhance_task.assets.begin(); it != enhance_task.assets.end(); ++it) {
                if (it->asset_id == asset_id) {
                    result.asset = *it;
                    return result;
                }
            }
        }
    }

    if (!IsOkStatusCode(authorization_service_.RequireCapability(session_result.connection_id, "capture.get").code)) {
        result.code = ToCode(SdkStatusCode::CapabilityNotAllowed);
        result.message = "capability not allowed";
        return result;
    }
    const CaptureAssetResult asset_result =
        capture_task_service_.GetAsset(session_result.connection_id, task_id, asset_id);
    result.code = asset_result.code;
    result.message = asset_result.message;
    result.asset = asset_result.asset;
    return result;
}

CommandApplicationService::ImageUploadResult CommandApplicationService::UploadImage(const std::string& session_token,
                                                                                   const std::string& filename,
                                                                                    const std::string& content_type,
                                                                                    const std::string& content) {
    std::lock_guard<std::recursive_mutex> storage_lock(storage_lifecycle_mu_);
    ImageUploadResult result;
    AuthorizationService::SessionResult session_result = authorization_service_.RequireSessionToken(session_token);
    if (!IsOkStatusCode(session_result.code)) {
        result.code = session_result.code;
        result.message = session_result.message;
        return result;
    }
    const bool can_upload_for_image =
        IsOkStatusCode(authorization_service_.RequireCapability(session_result.connection_id, "image.process").code);
    const bool can_upload_for_enhance =
        IsOkStatusCode(authorization_service_.RequireCapability(session_result.connection_id, "image.enhance").code);
    const bool can_upload_for_file =
        IsOkStatusCode(authorization_service_.RequireCapability(session_result.connection_id, "file.convert").code);
    if (!can_upload_for_image && !can_upload_for_enhance && !can_upload_for_file &&
        !(providers_.online_ai_provider && session_result.auth_context.license_mode == "online_api_key")) {
        result.code = ToCode(SdkStatusCode::CapabilityNotAllowed);
        result.message = "capability not allowed";
        return result;
    }
    const std::size_t max_upload_bytes = 50U * 1024U * 1024U;
    if (content.empty()) {
        result.code = ToCode(SdkStatusCode::UploadFileEmpty);
        result.message = "uploaded file is empty";
        return result;
    }
    if (content.size() > max_upload_bytes) {
        result.code = ToCode(SdkStatusCode::UploadFileTooLarge);
        result.message = "uploaded file exceeds 50MB limit";
        return result;
    }
    const std::string normalized_type = NormalizeLower(content_type);
    const std::string extension_from_name = NormalizeLower(ExtensionFromFilename(filename));
    const bool has_supported_typed_content =
        IsSupportedImageMimeType(normalized_type) ||
        normalized_type.find("pdf") != std::string::npos ||
        normalized_type.find("ofd") != std::string::npos;
    const bool has_reliable_mime = !normalized_type.empty() && normalized_type != "application/octet-stream";
    const bool has_supported_extension =
        !extension_from_name.empty() && IsSupportedUploadExtension(extension_from_name);
    const bool allow_by_extension = has_supported_extension;
    const bool allow_by_mime_without_extension =
        extension_from_name.empty() && (!has_reliable_mime || has_supported_typed_content);
    if (!allow_by_extension && !allow_by_mime_without_extension) {
        result.code = ToCode(SdkStatusCode::InvalidParams);
        result.message = "uploaded file must be an image, PDF, OFD, or TIFF";
        return result;
    }

    const std::string task_id = NextImageTaskId();
    const std::string asset_dir = GetSdkOpenTaskAssetDir("image", task_id, "assets");
    if (!EnsureDirectoryRecursive(asset_dir)) {
        result.code = ToCode(SdkStatusCode::InternalError);
        result.message = "failed to create image upload directory";
        return result;
    }
    const std::string extension = UploadExtensionForContentType(content_type, filename);
    const std::string output_path = JoinPath(asset_dir, "original." + extension);
    if (!WriteBinaryFile(output_path, content)) {
        result.code = ToCode(SdkStatusCode::InternalError);
        result.message = "failed to write uploaded file";
        return result;
    }

    SdkCaptureAsset asset;
    asset.asset_id = "asset-original";
    asset.kind = "original";
    asset.path = output_path;
    asset.content_type = content_type.empty() || content_type == "application/octet-stream" ? ContentTypeForUploadExtension(extension) : content_type;
    asset.size = FileSize(output_path);
    asset = AttachImageAssetUrls(task_id, asset);
    RegisterImageAsset(session_result.connection_id, task_id, asset);

    result.upload_id = task_id;
    result.asset = asset;
    return result;
}

std::string CommandApplicationService::NextImageTaskId() {
    const uint64_t seq = next_image_task_seq_.fetch_add(1);
    return "img-" + std::to_string(static_cast<long long>(std::time(NULL))) + "-" + std::to_string(seq);
}

SdkCaptureAsset CommandApplicationService::AttachImageAssetUrls(const std::string& task_id,
                                                                const SdkCaptureAsset& asset) const {
    SdkCaptureAsset copy = asset;
    const std::string base_url = BuildDefaultAssetBaseUrl(config_);
    copy.url = base_url + "/api/assets/" + task_id + "/" + copy.asset_id;
    copy.download_url = copy.url + "/download";
    return copy;
}

void CommandApplicationService::RegisterImageAsset(const std::string& connection_id,
                                                   const std::string& task_id,
                                                   const SdkCaptureAsset& asset) {
    std::lock_guard<std::mutex> lock(image_assets_mu_);
    image_asset_connection_by_task_[task_id] = connection_id;
    image_assets_by_task_[task_id][asset.asset_id] = asset;
}

bool CommandApplicationService::ResolveImageInputAsset(const std::string& connection_id,
                                                       const std::string& input_upload_id,
                                                       const std::string& request_id,
                                                       const char* method_name,
                                                       std::string* input_path,
                                                       std::string* source_extension,
                                                       Json* error_response) const {
    if (input_path == NULL || source_extension == NULL || error_response == NULL) {
        return false;
    }
    const AssetAccessResult input_asset = ResolveImageAsset(connection_id, input_upload_id, "asset-original");
    if (!IsOkStatusCode(input_asset.code)) {
        *error_response = BuildWsResponse(request_id, input_asset.code, input_asset.message);
        return false;
    }
    const std::string resolved_extension =
        ResolveImageAssetExtension(input_asset.asset.content_type, input_asset.asset.path);
    const bool has_extension = !ExtensionFromFilename(input_asset.asset.path).empty();
    const bool has_supported_mime = IsSupportedImageMimeType(input_asset.asset.content_type);
    if ((!has_extension && !has_supported_mime) ||
        resolved_extension.empty() ||
        !IsSupportedImageExtension(resolved_extension)) {
        *error_response =
            BuildWsResponse(request_id, SdkStatusCode::InvalidParams, std::string(method_name) + " only supports image inputs");
        return false;
    }
    *input_path = input_asset.asset.path;
    *source_extension = resolved_extension;
    return true;
}

bool CommandApplicationService::ResolveImageInputPath(const std::string& connection_id,
                                                      const std::string& input_upload_id,
                                                      const std::string& request_id,
                                                      const char* method_name,
                                                      std::string* input_path,
                                                      Json* error_response) const {
    if (input_path == NULL || error_response == NULL) {
        return false;
    }
    std::string source_extension;
    return ResolveImageInputAsset(connection_id,
                                  input_upload_id,
                                  request_id,
                                  method_name,
                                  input_path,
                                  &source_extension,
                                  error_response);
}

CommandApplicationService::AssetAccessResult CommandApplicationService::ResolveImageAsset(const std::string& connection_id,
                                                                                         const std::string& task_id,
                                                                                         const std::string& asset_id) const {
    AssetAccessResult result;
    std::lock_guard<std::mutex> lock(image_assets_mu_);
    std::map<std::string, std::string>::const_iterator owner_it = image_asset_connection_by_task_.find(task_id);
    if (owner_it == image_asset_connection_by_task_.end()) {
        result.code = ToCode(SdkStatusCode::InvalidParams);
        result.message = "image asset task not found";
        return result;
    }
    if (owner_it->second != connection_id) {
        result.code = ToCode(SdkStatusCode::CapabilityNotAllowed);
        result.message = "asset belongs to another connection";
        return result;
    }
    std::map<std::string, std::map<std::string, SdkCaptureAsset> >::const_iterator task_it = image_assets_by_task_.find(task_id);
    if (task_it == image_assets_by_task_.end()) {
        result.code = ToCode(SdkStatusCode::InvalidParams);
        result.message = "image asset task not found";
        return result;
    }
    std::map<std::string, SdkCaptureAsset>::const_iterator asset_it = task_it->second.find(asset_id);
    if (asset_it == task_it->second.end()) {
        result.code = ToCode(SdkStatusCode::InvalidParams);
        result.message = "image asset not found";
        return result;
    }
    result.asset = asset_it->second;
    return result;
}

std::size_t CommandApplicationService::ActiveSessionCount() const {
    return authorization_service_.ActiveSessionCount();
}

std::size_t CommandApplicationService::ActiveStreamCount() const {
    return video_session_service_.ActiveStreamCount();
}

Json CommandApplicationService::HandleSystemPing(const Request& request) const {
    return BuildWsResponse(request.request_id, SdkStatusCode::Ok, "ok", Json{{"pong", true}});
}

Json CommandApplicationService::HandleSystemInfo(const Request& request) const {
    return BuildWsResponse(request.request_id, SdkStatusCode::Ok, "ok", status_supplier_ ? status_supplier_() : Json::object());
}

Json CommandApplicationService::HandleSystemCapabilities(const Request& request) const {
    return BuildWsResponse(request.request_id, SdkStatusCode::Ok, "ok", BuildCapabilitiesJson());
}

Json CommandApplicationService::HandleAuthCreateSession(const std::string& connection_id, const Request& request) {
    const std::string token = GetOptionalStringField(request.params, "token");
    const AuthorizationService::SessionResult previous_session = authorization_service_.RequireSession(connection_id);
    const AuthorizationService::SessionResult session_result = authorization_service_.CreateSession(connection_id, token);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    if (previous_session.token != token) CancelOnlineOcrTasks(connection_id);
    return BuildWsResponse(request.request_id, SdkStatusCode::Ok, "ok", BuildSessionJson(session_result));
}

Json CommandApplicationService::HandleAuthGetContext(const std::string& connection_id, const Request& request) {
    SDK_OPEN_LOG_INFO("[command_application] auth.get_context begin connection={} request_id={}",
                      connection_id,
                      request.request_id);
    const AuthorizationService::ContextDataResult context_result = authorization_service_.GetContextData(connection_id);
    const Json auth_context =
        context_result.data.value("auth_context", Json::object());
    SDK_OPEN_LOG_INFO("[command_application] auth.get_context data loaded connection={} request_id={} code={} token_len={} caps={} quotas={}",
                      connection_id,
                      request.request_id,
                      context_result.code,
                      context_result.data.value("session_token", std::string()).size(),
                      auth_context.value("capability_count", 0U),
                      auth_context.value("quota_bucket_count", 0U));
    if (!IsOkStatusCode(context_result.code)) {
        return BuildWsResponse(request.request_id, context_result.code, context_result.message);
    }
    Json data = context_result.data;
    data["session_token"] = "";
    Json response = BuildWsResponse(request.request_id, SdkStatusCode::Ok, "ok", data);
    SDK_OPEN_LOG_INFO("[command_application] auth.get_context response built connection={} request_id={} data_fields={}",
                      connection_id,
                      request.request_id,
                      response["data"].size());
    return response;
}

Json CommandApplicationService::HandleAuthRefreshSession(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = authorization_service_.RefreshSession(connection_id);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    return BuildWsResponse(request.request_id, SdkStatusCode::Ok, "ok", BuildSessionJson(session_result));
}

Json CommandApplicationService::HandleAuthActivateOffline(const std::string& connection_id, const Request& request) {
    const std::string auth_code = GetOptionalStringField(request.params, "auth_code");
    if (auth_code.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "auth_code required");
    }

    const AuthorizationService::SessionResult session_result =
        authorization_service_.ActivateOffline(connection_id, auth_code);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    return BuildWsResponse(request.request_id, SdkStatusCode::Ok, "ok", BuildSessionJson(session_result));
}

Json CommandApplicationService::HandleAuthDestroySession(const std::string& connection_id, const Request& request) {
    CancelOnlineOcrTasks(connection_id);
    const std::vector<VideoSessionService::StreamBinding> removed = video_session_service_.ClearConnection(connection_id);
    for (std::vector<VideoSessionService::StreamBinding>::const_iterator it = removed.begin();
         it != removed.end();
         ++it) {
        SdkVideoStopRequest stop_request;
        stop_request.device_id = it->device_id;
        device_facade_.StopVideo(AuthContext(), stop_request);
        if (video_stream_closed_sink_) {
            video_stream_closed_sink_(it->stream_id);
        }
    }
    const std::vector<std::string> opened_devices = ClearOpenedDevices(connection_id);
    for (std::vector<std::string>::const_iterator it = opened_devices.begin(); it != opened_devices.end(); ++it) {
        SdkDeviceCloseRequest close_request;
        close_request.device_id = *it;
        device_facade_.CloseDevice(AuthContext(), close_request);
    }
    const AuthorizationService::SessionResult session_result = authorization_service_.DestroySession(connection_id);
    return BuildWsResponse(request.request_id, session_result.code, session_result.message, Json{{"destroyed", true}});
}

Json CommandApplicationService::HandleDeviceList(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }

    const DeviceListResult result = device_facade_.ListDevices(session_result.auth_context);
    if (!IsOkStatusCode(result.code)) {
        return BuildWsResponse(request.request_id, result.code, result.message);
    }

    Json devices = Json::array();
    for (std::vector<SdkDeviceDescriptor>::const_iterator it = result.devices.begin(); it != result.devices.end(); ++it) {
        devices.push_back(BuildDeviceJson(*it));
    }

    return BuildWsResponse(request.request_id, SdkStatusCode::Ok, "ok", Json{{"devices", devices}, {"count", devices.size()}});
}

Json CommandApplicationService::HandleDeviceSwitchTrueColorMode(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkTrueColorModeRequest mode_request;
    mode_request.device_id = GetOptionalStringField(request.params, "device_id");
    if (mode_request.device_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "device_id required");
    }
    const Json::const_iterator enabled = request.params.find("enabled");
    if (enabled == request.params.end() || !enabled->is_boolean()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "enabled must be a boolean");
    }
    mode_request.enabled = enabled->get<bool>();
    const SdkTrueColorModeResult result = device_facade_.SwitchTrueColorMode(session_result.auth_context, mode_request);
    if (!IsOkStatusCode(result.code)) {
        return BuildWsResponse(request.request_id, result.code, result.message);
    }
    return BuildWsResponse(request.request_id, SdkStatusCode::Ok, "ok",
                           Json{{"device_id", mode_request.device_id},
                                {"enabled", result.enabled}, {"applied", result.applied}});
}

Json CommandApplicationService::HandleDeviceGet(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    const std::string device_id = GetOptionalStringField(request.params, "device_id");
    if (device_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "device_id required");
    }

    const DeviceGetResult result = device_facade_.GetDevice(session_result.auth_context, device_id);
    if (!IsOkStatusCode(result.code)) {
        return BuildWsResponse(request.request_id, result.code, result.message);
    }
    Json data = BuildDeviceJson(result.device);
    data["provider"] = ProviderNameOrEmpty(provider_names_, "device");
    return BuildWsResponse(request.request_id, SdkStatusCode::Ok, "ok", data);
}

Json CommandApplicationService::HandleDeviceOpen(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkDeviceOpenRequest open_request;
    open_request.device_id = GetOptionalStringField(request.params, "device_id");
    open_request.width = GetOptionalIntField(request.params, "width", 0);
    open_request.height = GetOptionalIntField(request.params, "height", 0);
    open_request.fps = GetOptionalIntField(request.params, "fps", 0);
    open_request.pixel_format = GetOptionalStringField(request.params, "pixel_format");
    if (open_request.pixel_format.empty()) {
        open_request.pixel_format = "mjpeg";
    }
    if (open_request.device_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "device_id required");
    }
    if (!IsSupportedVideoPixelFormat(open_request.pixel_format)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "unsupported pixel_format");
    }
    open_request.pixel_format = NormalizeVideoPixelFormat(open_request.pixel_format);
    const SdkDeviceOpenResult result = device_facade_.OpenDevice(session_result.auth_context, open_request);
    if (!IsOkStatusCode(result.code)) {
        return BuildWsResponse(request.request_id, result.code, result.message);
    }
    Json data = BuildDeviceJson(result.device, true);
    data["device_id"] = result.device.device_id.empty() ? open_request.device_id : result.device.device_id;
    data["opened"] = result.opened;
    data["provider"] = ProviderNameOrEmpty(provider_names_, "device");
    if (!result.device_sn.empty()) {
        data["device_sn"] = result.device_sn;
    }
    if (result.opened) {
        RememberOpenedDevice(connection_id, open_request.device_id);
    }
    return BuildWsResponse(request.request_id, SdkStatusCode::Ok, "ok", data);
}

Json CommandApplicationService::HandleDeviceClose(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }

    SdkDeviceCloseRequest close_request;
    close_request.device_id = GetOptionalStringField(request.params, "device_id");
    if (close_request.device_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "device_id required");
    }

    bool stopped_stream = false;
    std::string stopped_stream_id;
    const VideoSessionService::StreamResult stream_result =
        video_session_service_.StopStream(connection_id, close_request.device_id);
    if (IsOkStatusCode(stream_result.code)) {
        SdkVideoStopRequest stop_request;
        stop_request.device_id = close_request.device_id;
        const SdkVideoStopResult stop_result = device_facade_.StopVideo(session_result.auth_context, stop_request);
        if (!IsOkStatusCode(stop_result.code)) {
            return BuildWsResponse(request.request_id, stop_result.code, stop_result.message);
        }
        stopped_stream = true;
        stopped_stream_id = stream_result.binding.stream_id;
        if (video_stream_closed_sink_) {
            video_stream_closed_sink_(stream_result.binding.stream_id);
        }
    } else if (stream_result.code != ToCode(SdkStatusCode::StreamNotFound)) {
        return BuildWsResponse(request.request_id, stream_result.code, stream_result.message);
    }

    const SdkDeviceCloseResult close_result = device_facade_.CloseDevice(session_result.auth_context, close_request);
    if (!IsOkStatusCode(close_result.code)) {
        return BuildWsResponse(request.request_id, close_result.code, close_result.message);
    }
    ForgetOpenedDevice(connection_id, close_request.device_id);

    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"device_id", close_request.device_id},
                                {"closed", close_result.closed},
                                {"was_opened", close_result.was_opened},
                                {"stopped_stream", stopped_stream},
                                {"stream_id", stopped_stream_id},
                                {"provider", ProviderNameOrEmpty(provider_names_, "device")}});
}

Json CommandApplicationService::HandleCaptureTake(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    const std::string device_id = GetOptionalStringField(request.params, "device_id");
    if (device_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "device_id required");
    }
    const Json profile_json = GetOptionalObjectField(request.params, "profile");
    if (profile_json.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "profile required");
    }

    const Json pipeline_json = GetOptionalObjectField(request.params, "pipeline");
    const std::size_t pipeline_steps =
        pipeline_json.is_object() && pipeline_json.find("steps") != pipeline_json.end() && pipeline_json["steps"].is_array()
            ? pipeline_json["steps"].size()
            : 0;
    SDK_OPEN_LOG_INFO("[command_application] capture.take prepare connection={} request_id={} profile_fields={} pipeline_steps={} include_base64={} timeout_ms={}",
                      connection_id,
                      request.request_id,
                      profile_json.size(),
                      pipeline_steps,
                      GetOptionalBoolField(request.params, "include_base64", false),
                      GetOptionalIntField(request.params, "timeout_ms", kDefaultCaptureTimeoutMs));

    CaptureTaskStartRequest start_request;
    try {
        start_request.connection_id = connection_id;
        start_request.session_token = session_result.session_token;
        start_request.device_id = device_id;
        start_request.output_dir = GetOptionalStringField(request.params, "output_dir");
        start_request.include_base64 = GetOptionalBoolField(request.params, "include_base64", false);
        start_request.timeout_ms = GetOptionalIntField(request.params, "timeout_ms", kDefaultCaptureTimeoutMs);
        start_request.auth_context = session_result.auth_context;
        std::string profile_error;
        if (!TryParseCaptureProfile(request.params, device_id, &start_request.profile, &profile_error)) {
            return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, profile_error);
        }
        start_request.profile.device_id = start_request.device_id;
        const int output_profile_code =
            ApplyCaptureOutputCapabilities(session_result.auth_context, &start_request.profile, &profile_error);
        if (!IsOkStatusCode(output_profile_code)) {
            return BuildWsResponse(request.request_id, output_profile_code, profile_error);
        }
        start_request.pipeline = ParseImageEnhancePipeline(pipeline_json);
        if (PipelineHasOnlineAi(start_request.pipeline)) {
            if (!providers_.online_ai_provider) {
                return BuildWsResponse(request.request_id, SdkStatusCode::ProviderNotReady, "Open AI provider is not available");
            }
            if (!HasOnlineImageEnhanceApiKey(session_result)) {
                return BuildWsResponse(request.request_id, SdkStatusCode::CapabilityNotAllowed, "online enhancement requires an online API Key");
            }
        }
        start_request.online_api_key = session_result.token;
        start_request.online_region = session_result.auth_context.region;
        start_request.online_base_url = runtime_config_ ? runtime_config_->OnlineImageEnhanceBaseUrl() : "";
    } catch (const std::exception& e) {
        SDK_OPEN_LOG_ERROR("[command_application] capture.take parse failed connection={} request_id={} err={}",
                           connection_id,
                           request.request_id,
                           e.what());
        return BuildWsResponse(request.request_id, SdkStatusCode::InternalError, e.what());
    } catch (...) {
        SDK_OPEN_LOG_ERROR("[command_application] capture.take parse failed connection={} request_id={} err=<unknown>",
                           connection_id,
                           request.request_id);
        return BuildWsResponse(request.request_id, SdkStatusCode::InternalError, "capture.take parse failed");
    }

    CaptureTaskStartResult result;
    try {
        SDK_OPEN_LOG_INFO("[command_application] capture.take reserve_task connection={} request_id={} profile_revision={} pipeline_steps={} quotas={}",
                          connection_id,
                          request.request_id,
                          start_request.profile.revision,
                          start_request.pipeline.steps.size(),
                          start_request.auth_context.quota_buckets.size());
        result = capture_task_service_.ReserveTask(start_request);
    } catch (const std::exception& e) {
        SDK_OPEN_LOG_ERROR("[command_application] capture.take reserve_task failed connection={} request_id={} err={}",
                           connection_id,
                           request.request_id,
                           e.what());
        return BuildWsResponse(request.request_id, SdkStatusCode::InternalError, e.what());
    } catch (...) {
        SDK_OPEN_LOG_ERROR("[command_application] capture.take reserve_task failed connection={} request_id={} err=<unknown>",
                           connection_id,
                           request.request_id);
        return BuildWsResponse(request.request_id, SdkStatusCode::InternalError, "capture.take reserve_task failed");
    }
    if (!IsOkStatusCode(result.code)) {
        Json error_data = Json::object();
        if (result.retry_after_ms > 0) {
            error_data["retry_after_ms"] = result.retry_after_ms;
        }
        return BuildWsResponse(request.request_id, result.code, result.message, error_data);
    }
    const AuthorizationService::SessionResult quota_result = ConsumeQuota(connection_id, request.method, request.request_id);
    if (!IsOkStatusCode(quota_result.code)) {
        capture_task_service_.AbortReservedTask(result.task.task_id);
        return BuildWsResponse(request.request_id, quota_result.code, quota_result.message);
    }
    result = capture_task_service_.StartReservedTask(result.task.task_id);
    if (!IsOkStatusCode(result.code)) {
        return BuildWsResponse(request.request_id, result.code, result.message);
    }
    RememberCaptureProfile(connection_id, start_request.device_id, start_request.profile);
    RememberCapturePipeline(connection_id,
                            start_request.device_id,
                            start_request.pipeline,
                            start_request.online_api_key,
                            start_request.online_base_url);
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"accepted", result.accepted},
                                {"task_id", result.task.task_id},
                                {"status", result.task.status}});
}

Json CommandApplicationService::HandleCaptureGet(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    const std::string task_id = GetOptionalStringField(request.params, "task_id");
    if (task_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "task_id required");
    }
    const CaptureTaskSnapshot task = capture_task_service_.GetTask(connection_id, task_id);
    if (!IsOkStatusCode(task.code)) {
        return BuildWsResponse(request.request_id, task.code, task.message);
    }
    const Json task_json = BuildCaptureTaskJson(task);
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"task", task_json},
                                {"task_id", task.task_id},
                                {"status", task.status},
                                {"code", task.code},
                                {"message", task.message},
                                {"device_id", task.device_id},
                                {"capture_source", task.capture_source},
                                {"acquisition_status", task.acquisition_status},
                                {"processing_status", task.processing_status},
                                {"profile_revision", task.profile_revision},
                                {"stages", task_json.value("stages", Json::array())},
                                {"assets", task_json.value("assets", Json::array())},
                                {"warnings", task.warnings},
                                {"error", task.error}});
}

Json CommandApplicationService::HandleCaptureSessionGet(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"summary", BuildCaptureSessionSummaryJson(capture_task_service_.GetSessionSummary(connection_id))}});
}

Json CommandApplicationService::HandleCaptureSetTurnDetect(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }

    SdkTurnDetectRequest turn_request;
    turn_request.device_id = GetOptionalStringField(request.params, "device_id");
    turn_request.enabled = GetOptionalBoolField(request.params, "enabled", false);
    turn_request.auto_capture = GetOptionalBoolField(request.params, "auto_capture", false);
    turn_request.scan_device_type = GetOptionalIntField(request.params, "scan_device_type", -1);
    turn_request.cooldown_ms = GetOptionalIntField(request.params, "cooldown_ms", 1000);
    if (turn_request.device_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "device_id required");
    }
    if (turn_request.cooldown_ms < 0) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "cooldown_ms must be non-negative");
    }

    const SdkTurnDetectResult turn_result = device_facade_.SetTurnDetect(session_result.auth_context, turn_request);
    if (!IsOkStatusCode(turn_result.code)) {
        return BuildWsResponse(request.request_id, turn_result.code, turn_result.message);
    }
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"device_id", turn_request.device_id},
                                {"enabled", turn_result.enabled},
                                {"auto_capture", turn_result.auto_capture},
                                {"scan_device_type", turn_result.scan_device_type},
                                {"cooldown_ms", turn_result.cooldown_ms},
                                {"applied", turn_result.applied}});
}

Json CommandApplicationService::HandleVideoStart(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }

    SdkVideoStartRequest start_request;
    start_request.device_id = GetOptionalStringField(request.params, "device_id");
    start_request.width = GetOptionalIntField(request.params, "width", 0);
    start_request.height = GetOptionalIntField(request.params, "height", 0);
    start_request.fps = GetOptionalIntField(request.params, "fps", 0);
    start_request.pixel_format = GetOptionalStringField(request.params, "pixel_format");
    if (start_request.pixel_format.empty()) {
        start_request.pixel_format = "mjpeg";
    }
    if (start_request.device_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "device_id required");
    }
    if (!IsSupportedVideoPixelFormat(start_request.pixel_format)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "unsupported pixel_format");
    }
    start_request.pixel_format = NormalizeVideoPixelFormat(start_request.pixel_format);
    SdkCaptureProfile remembered_profile;
    remembered_profile.device_id = start_request.device_id;
    const Json profile_json = GetOptionalObjectField(request.params, "profile");
    if (!profile_json.empty()) {
        std::string profile_error;
        if (!TryParseCaptureProfile(request.params, start_request.device_id, &remembered_profile, &profile_error)) {
            return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, profile_error);
        }
        remembered_profile.device_id = start_request.device_id;
        const int output_profile_code =
            ApplyCaptureOutputCapabilities(session_result.auth_context, &remembered_profile, &profile_error);
        if (!IsOkStatusCode(output_profile_code)) {
            return BuildWsResponse(request.request_id, output_profile_code, profile_error);
        }
        start_request.page_processing = remembered_profile.page_processing;
        start_request.single_page_realtime_detect_rects = remembered_profile.single_page_realtime_detect_rects;
        start_request.single_page_multi_target_paging = remembered_profile.single_page.multi_target_paging;
    }
    const bool has_pipeline_param = request.params.find("pipeline") != request.params.end();
    const SdkImageEnhancePipeline remembered_pipeline =
        has_pipeline_param ? ParseImageEnhancePipeline(GetOptionalObjectField(request.params, "pipeline")) : SdkImageEnhancePipeline();

    const VideoSessionService::StreamResult stream_result =
        video_session_service_.RegisterStream(connection_id,
                                              session_result.session_token,
                                              start_request.device_id,
                                              start_request.pixel_format,
                                              start_request.width > 0 ? start_request.width : 1280,
                                              start_request.height > 0 ? start_request.height : 720,
                                              start_request.fps > 0 ? start_request.fps : 15);
    start_request.stream_id = stream_result.binding.stream_id;

    const SdkVideoStartResult start_result =
        device_facade_.StartVideo(session_result.auth_context,
                                  start_request,
                                  [this](const SdkVideoFrame& frame) {
                                      if (video_frame_sink_) {
                                          video_frame_sink_(frame);
                                      }
                                  });
    if (!IsOkStatusCode(start_result.code)) {
        video_session_service_.StopStreamById(stream_result.binding.stream_id);
        return BuildWsResponse(request.request_id, start_result.code, start_result.message);
    }

    const VideoSessionService::StreamResult updated_stream_result =
        video_session_service_.UpdateStreamFormat(connection_id,
                                                  start_request.device_id,
                                                  start_result.pixel_format,
                                                  start_result.width,
                                                  start_result.height,
                                                  start_result.fps);
    if (!IsOkStatusCode(updated_stream_result.code)) {
        return BuildWsResponse(request.request_id, updated_stream_result.code, updated_stream_result.message);
    }
    RememberCaptureProfile(connection_id, start_request.device_id, remembered_profile);
    if (has_pipeline_param) {
        // demo 可在开启预览时同步增强 workflow；旧客户端不传 pipeline 时不改变既有缓存语义。
        RememberCapturePipeline(connection_id,
                                start_request.device_id,
                                remembered_pipeline,
                                session_result.token,
                                runtime_config_ ? runtime_config_->OnlineImageEnhanceBaseUrl() : "");
    }
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"device_id", start_request.device_id},
                                {"stream_id", updated_stream_result.binding.stream_id},
                                {"session_token", updated_stream_result.binding.session_token},
                                {"pixel_format", updated_stream_result.binding.pixel_format},
                                {"width", updated_stream_result.binding.width},
                                {"height", updated_stream_result.binding.height},
                                {"fps", updated_stream_result.binding.fps}});
}

Json CommandApplicationService::HandleVideoStop(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }

    SdkVideoStopRequest stop_request;
    stop_request.device_id = GetOptionalStringField(request.params, "device_id");
    if (stop_request.device_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "device_id required");
    }

    const SdkVideoStopResult stop_result = device_facade_.StopVideo(session_result.auth_context, stop_request);
    if (!IsOkStatusCode(stop_result.code)) {
        return BuildWsResponse(request.request_id, stop_result.code, stop_result.message);
    }
    const VideoSessionService::StreamResult stream_result = video_session_service_.StopStream(connection_id, stop_request.device_id);
    if (!IsOkStatusCode(stream_result.code)) {
        return BuildWsResponse(request.request_id, stream_result.code, stream_result.message);
    }
    if (video_stream_closed_sink_) {
        video_stream_closed_sink_(stream_result.binding.stream_id);
    }
    ForgetCaptureProfile(connection_id, stop_request.device_id);
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"device_id", stop_request.device_id},
                                {"stream_id", stream_result.binding.stream_id},
                                {"stopped", true}});
}

Json CommandApplicationService::HandleVideoSetFormat(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }

    SdkVideoFormatRequest format_request;
    format_request.device_id = GetOptionalStringField(request.params, "device_id");
    format_request.pixel_format = GetOptionalStringField(request.params, "pixel_format");
    format_request.width = GetOptionalIntField(request.params, "width", 1280);
    format_request.height = GetOptionalIntField(request.params, "height", 720);
    format_request.fps = GetOptionalIntField(request.params, "fps", 15);
    if (format_request.device_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "device_id required");
    }
    if (format_request.pixel_format.empty()) {
        format_request.pixel_format = "mjpeg";
    }
    if (!IsSupportedVideoPixelFormat(format_request.pixel_format)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "unsupported pixel_format");
    }
    format_request.pixel_format = NormalizeVideoPixelFormat(format_request.pixel_format);

    const SdkVideoFormatResult format_result = device_facade_.SetVideoFormat(session_result.auth_context, format_request);
    if (!IsOkStatusCode(format_result.code)) {
        return BuildWsResponse(request.request_id, format_result.code, format_result.message);
    }
    const VideoSessionService::StreamResult stream_result =
        video_session_service_.UpdateStreamFormat(connection_id,
                                                  format_request.device_id,
                                                  format_request.pixel_format,
                                                  format_request.width,
                                                  format_request.height,
                                                  format_request.fps);
    if (!IsOkStatusCode(stream_result.code)) {
        return BuildWsResponse(request.request_id, stream_result.code, stream_result.message);
    }

    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"device_id", format_request.device_id},
                                {"stream_id", stream_result.binding.stream_id},
                                {"pixel_format", stream_result.binding.pixel_format},
                                {"width", stream_result.binding.width},
                                {"height", stream_result.binding.height},
                                {"fps", stream_result.binding.fps}});
}

Json CommandApplicationService::HandleVideoSetProfile(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }

    SdkVideoProfileRequest profile_request;
    profile_request.device_id = GetOptionalStringField(request.params, "device_id");
    if (profile_request.device_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "device_id required");
    }
    Json profile_params = request.params;
    const Json profile_json = GetOptionalObjectField(profile_params, "profile");
    if (profile_json.empty()) {
        const bool has_inline_profile =
            profile_params.find("capture") != profile_params.end() ||
            profile_params.find("device") != profile_params.end() ||
            profile_params.find("output") != profile_params.end() ||
            profile_params.find("page_processing") != profile_params.end() ||
            profile_params.find("single_page") != profile_params.end();
        if (!has_inline_profile) {
            return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "profile required");
        }
        profile_params = Json{{"profile", request.params}};
    }

    SdkCaptureProfile profile;
    std::string profile_error;
    if (!TryParseCaptureProfile(profile_params, profile_request.device_id, &profile, &profile_error)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, profile_error);
    }
    profile.device_id = profile_request.device_id;
    const int output_profile_code =
        ApplyCaptureOutputCapabilities(session_result.auth_context, &profile, &profile_error);
    if (!IsOkStatusCode(output_profile_code)) {
        return BuildWsResponse(request.request_id, output_profile_code, profile_error);
    }
    const bool has_pipeline_param = request.params.find("pipeline") != request.params.end();
    const SdkImageEnhancePipeline pipeline =
        has_pipeline_param ? ParseImageEnhancePipeline(GetOptionalObjectField(request.params, "pipeline")) : SdkImageEnhancePipeline();
    profile_request.page_processing = profile.page_processing;
    profile_request.single_page_realtime_detect_rects = profile.single_page_realtime_detect_rects;
    profile_request.single_page_multi_target_paging = profile.single_page.multi_target_paging;

    const SdkVideoProfileResult profile_result = device_facade_.SetVideoProfile(session_result.auth_context, profile_request);
    if (!IsOkStatusCode(profile_result.code)) {
        return BuildWsResponse(request.request_id, profile_result.code, profile_result.message);
    }
    RememberCaptureProfile(connection_id, profile_request.device_id, profile);
    if (has_pipeline_param) {
        // profile 更新和增强 workflow 选择都属于采集上下文；硬拍按键触发时复用这里的最新值。
        RememberCapturePipeline(connection_id,
                                profile_request.device_id,
                                pipeline,
                                session_result.token,
                                runtime_config_ ? runtime_config_->OnlineImageEnhanceBaseUrl() : "");
    }

    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"device_id", profile_request.device_id},
                                {"page_processing", profile_result.page_processing},
                                {"single_page",
                                 Json{{"realtime_detect_rects", profile_result.single_page_realtime_detect_rects},
                                      {"multi_target_paging", profile_result.single_page_multi_target_paging}}},
                                {"applied", profile_result.applied}});
}

Json CommandApplicationService::HandleImageProcess(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkImageProcessRequest process_request;
    process_request.input_upload_id = GetOptionalStringField(request.params, "input_upload_id");
    process_request.input_path = GetOptionalStringField(request.params, "input_path");
    process_request.output_path = GetOptionalStringField(request.params, "output_path");
    process_request.output_dir = GetOptionalStringField(request.params, "output_dir");

    const Json profile_json = GetOptionalObjectField(request.params, "profile");
    if (!profile_json.empty()) {
        SdkCaptureProfile profile;
        std::string profile_error;
        if (!TryParseCaptureProfile(request.params, "", &profile, &profile_error)) {
            return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, profile_error);
        }
        process_request.page_processing = profile.page_processing;
        process_request.color_mode = profile.color_mode;
        process_request.output_format = profile.output_format;
        process_request.single_page = profile.single_page;
        process_request.curved_book = profile.curved_book;
        process_request.selected_area_rect = profile.selected_area_rect;
        process_request.selected_area_source_width = profile.selected_area_source_width;
        process_request.selected_area_source_height = profile.selected_area_source_height;
    }

    const std::string page_processing = GetOptionalStringField(request.params, "page_processing");
    if (!page_processing.empty()) {
        process_request.page_processing = page_processing;
    }
    const std::string color_mode = GetOptionalStringField(request.params, "color_mode");
    if (!color_mode.empty()) {
        process_request.color_mode = color_mode;
    }
    const std::string output_format = GetOptionalStringField(request.params, "output_format");
    if (!output_format.empty()) {
        process_request.output_format = output_format;
    } else if (process_request.output_format.empty() && !process_request.output_path.empty()) {
        process_request.output_format = InferOutputFormatFromPath(process_request.output_path);
    } else if (process_request.output_format.empty()) {
        process_request.output_format = "jpg";
    }
    process_request.dpi = GetOptionalIntField(request.params, "dpi", process_request.dpi);
    process_request.scan_device_type = GetOptionalIntField(request.params, "scan_device_type", process_request.scan_device_type);

    const Json single_page_json = GetOptionalObjectField(request.params, "single_page");
    if (!single_page_json.empty()) {
        process_request.single_page = ParseSinglePageOptions(single_page_json, process_request.single_page);
    }
    const Json curved_book_json = GetOptionalObjectField(request.params, "curved_book");
    if (!curved_book_json.empty()) {
        process_request.curved_book = ParseCurvedBookOptions(curved_book_json, process_request.curved_book);
    }
    const Json selected_area_json = GetOptionalObjectField(request.params, "selected_area");
    if (!selected_area_json.empty()) {
        process_request.page_processing = "selected_area";
        process_request.selected_area_rect = ParseRect4P(GetOptionalObjectField(selected_area_json, "points"));
        const Json source_json = GetOptionalObjectField(selected_area_json, "source");
        process_request.selected_area_source_width = GetOptionalIntField(source_json, "width", 0);
        process_request.selected_area_source_height = GetOptionalIntField(source_json, "height", 0);
    }

    const SdkAccountType required_tier = RequiredTierForImageProcess(process_request.page_processing,
                                                                     process_request.color_mode,
                                                                     process_request.single_page,
                                                                     process_request.curved_book);
    const AuthorizationService::SessionResult entitlement_result =
        RequireFeatureEntitlement(connection_id, request.method, request.method, required_tier, request.request_id);
    if (!IsOkStatusCode(entitlement_result.code)) {
        return BuildWsResponse(request.request_id, entitlement_result.code, entitlement_result.message);
    }

    std::string image_task_id = process_request.input_upload_id;
    if (!process_request.input_upload_id.empty()) {
        std::string ignored_source_extension;
        Json error_response;
        if (!ResolveImageInputAsset(connection_id,
                                    process_request.input_upload_id,
                                    request.request_id,
                                    "image.process",
                                    &process_request.input_path,
                                    &ignored_source_extension,
                                    &error_response)) {
            return error_response;
        }
    }
    if (process_request.input_path.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "input_path or input_upload_id required");
    }
    if (!FileExists(process_request.input_path)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "input image does not exist");
    }
    if (image_task_id.empty()) {
        image_task_id = NextImageTaskId();
    }
    if (process_request.output_dir.empty()) {
        process_request.output_dir = GetSdkOpenTaskAssetDir("image", image_task_id, "assets");
    }
    if (!EnsureDirectoryRecursive(process_request.output_dir)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InternalError, "failed to create image process output directory");
    }
    if (process_request.output_path.empty()) {
        process_request.output_path = JoinPath(process_request.output_dir, "final." + (process_request.output_format == "tiff" ? "tiff" : process_request.output_format));
    }

    const SdkImageProcessResult result = graphic_facade_.Process(process_request);
    if (!IsOkStatusCode(result.code)) {
        return BuildWsResponse(request.request_id, result.code, result.message);
    }
    Json outputs = Json::array();
    std::vector<SdkCaptureAsset> assets;
    for (std::vector<SdkImageProcessOutput>::const_iterator it = result.outputs.begin(); it != result.outputs.end(); ++it) {
        SdkImageProcessOutput output = *it;
        output.asset_id = output.index == 0 ? "asset-final" : ("asset-final-" + (output.output_id.empty() ? std::to_string(output.index + 1) : output.output_id));
        output.content_type = ContentTypeForOutputFormat(process_request.output_format);

        SdkCaptureAsset asset;
        asset.asset_id = output.asset_id;
        asset.kind = output.index == 0 ? "final" : ("final_" + (output.output_id.empty() ? std::to_string(output.index + 1) : output.output_id));
        asset.path = output.path;
        asset.content_type = output.content_type;
        asset.width = output.width;
        asset.height = output.height;
        asset.size = output.size > 0 ? output.size : FileSize(output.path);
        asset = AttachImageAssetUrls(image_task_id, asset);
        RegisterImageAsset(connection_id, image_task_id, asset);
        assets.push_back(asset);

        output.url = asset.url;
        output.download_url = asset.download_url;
        output.size = asset.size;
        outputs.push_back(BuildImageProcessOutputJson(output));
    }
    Json assets_json = Json::array();
    for (std::vector<SdkCaptureAsset>::const_iterator it = assets.begin(); it != assets.end(); ++it) {
        assets_json.push_back(BuildAssetJson(*it));
    }
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"task_id", image_task_id},
                                {"input_upload_id", process_request.input_upload_id},
                                {"input_path", process_request.input_path},
                                {"output_path", result.output_path.empty() ? process_request.output_path : result.output_path},
                                {"outputs", outputs},
                                {"assets", assets_json},
                                {"page_processing", process_request.page_processing},
                                {"color_mode", process_request.color_mode},
                                {"output_format", process_request.output_format},
                                {"processed", result.processed},
                                {"provider", ProviderNameOrEmpty(provider_names_, "graphic")}});
}

Json CommandApplicationService::HandleImageProcessPage(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkPageProcessRequest page_request;
    const std::string input_upload_id = GetOptionalStringField(request.params, "input_upload_id");
    page_request.input_path = GetOptionalStringField(request.params, "input_path");
    page_request.output_dir = GetOptionalStringField(request.params, "output_dir");
    page_request.output_path = GetOptionalStringField(request.params, "output_path");
    page_request.page_processing = GetOptionalStringField(request.params, "page_processing");
    if (page_request.page_processing.empty()) {
        page_request.page_processing = "single_page";
    }
    page_request.scan_device_type = GetOptionalIntField(request.params, "scan_device_type", page_request.scan_device_type);

    const Json profile_json = GetOptionalObjectField(request.params, "profile");
    if (!profile_json.empty()) {
        SdkCaptureProfile profile;
        std::string profile_error;
        if (!TryParseCaptureProfile(request.params, "", &profile, &profile_error)) {
            return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, profile_error);
        }
        page_request.page_processing = profile.page_processing;
        page_request.single_page = profile.single_page;
        page_request.curved_book = profile.curved_book;
        page_request.selected_area_rect = profile.selected_area_rect;
        page_request.selected_area_source_width = profile.selected_area_source_width;
        page_request.selected_area_source_height = profile.selected_area_source_height;
    }
    const Json single_page_json = GetOptionalObjectField(request.params, "single_page");
    if (!single_page_json.empty()) {
        page_request.single_page = ParseSinglePageOptions(single_page_json, page_request.single_page);
    }
    const Json curved_book_json = GetOptionalObjectField(request.params, "curved_book");
    if (!curved_book_json.empty()) {
        page_request.curved_book = ParseCurvedBookOptions(curved_book_json, page_request.curved_book);
    }
    const Json selected_area_json = GetOptionalObjectField(request.params, "selected_area");
    if (!selected_area_json.empty()) {
        page_request.page_processing = "selected_area";
        page_request.selected_area_rect = ParseRect4P(GetOptionalObjectField(selected_area_json, "points"));
        const Json source_json = GetOptionalObjectField(selected_area_json, "source");
        page_request.selected_area_source_width = GetOptionalIntField(source_json, "width", 0);
        page_request.selected_area_source_height = GetOptionalIntField(source_json, "height", 0);
    }

    const SdkAccountType required_tier = RequiredTierForImageProcess(page_request.page_processing,
                                                                     "no_optimize",
                                                                     page_request.single_page,
                                                                     page_request.curved_book);
    const AuthorizationService::SessionResult entitlement_result =
        RequireFeatureEntitlement(connection_id, request.method, request.method, required_tier, request.request_id);
    if (!IsOkStatusCode(entitlement_result.code)) {
        return BuildWsResponse(request.request_id, entitlement_result.code, entitlement_result.message);
    }

    std::string image_task_id = input_upload_id;
    std::string source_extension;
    if (!input_upload_id.empty()) {
        Json error_response;
        if (!ResolveImageInputAsset(connection_id,
                                    input_upload_id,
                                    request.request_id,
                                    "image.process_page",
                                    &page_request.input_path,
                                    &source_extension,
                                    &error_response)) {
            return error_response;
        }
    }
    if (page_request.input_path.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "input_path or input_upload_id required");
    }
    if (!FileExists(page_request.input_path)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "input image does not exist");
    }
    if (source_extension.empty()) {
        source_extension = ExtensionFromFilename(page_request.input_path);
    }
    if (source_extension.empty() || !IsSupportedImageExtension(source_extension)) {
        source_extension = "jpg";
    }
    const std::string source_format = NormalizeImageFormat(source_extension);
    const std::string source_output_extension = ExtensionForImageFormat(source_format);
    if (!page_request.output_path.empty()) {
        const std::string output_format = NormalizeImageFormat(InferOutputFormatFromPath(page_request.output_path));
        if (!output_format.empty() && output_format != source_format) {
            return BuildWsResponse(request.request_id,
                                   SdkStatusCode::InvalidParams,
                                   "image.process_page output_path must keep the input image format");
        }
    }
    if (image_task_id.empty()) {
        image_task_id = NextImageTaskId();
    }
    if (page_request.output_dir.empty()) {
        page_request.output_dir = GetSdkOpenTaskAssetDir("image", image_task_id, "assets");
    }
    if (!EnsureDirectoryRecursive(page_request.output_dir)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InternalError, "failed to create image process output directory");
    }
    if (page_request.output_path.empty()) {
        page_request.output_path = JoinPath(page_request.output_dir, "page_processed." + source_output_extension);
    }

    const SdkPageProcessResult page_result = graphic_facade_.ProcessPage(page_request);
    if (!IsOkStatusCode(page_result.code)) {
        return BuildWsResponse(request.request_id, page_result.code, page_result.message);
    }

    Json outputs = Json::array();
    Json assets_json = Json::array();
    std::string first_output_path;
    for (std::vector<SdkPageOutput>::const_iterator it = page_result.outputs.begin(); it != page_result.outputs.end(); ++it) {
        SdkPageOutput page_output = *it;
        std::string final_path = page_output.path;
        const std::string output_format = NormalizeImageFormat(ExtensionFromFilename(page_output.path));
        if (output_format != source_format) {
            final_path = OutputPathForIndexedAsset(page_request.output_dir,
                                                   it->index == 0 ? page_request.output_path : "",
                                                   "page_processed",
                                                   it->index,
                                                   source_output_extension);
            if (IsGraphicConvertFormat(source_format)) {
                SdkFormatConvertRequest format_request;
                format_request.input_path = page_output.path;
                format_request.output_path = final_path;
                format_request.output_format = source_format;
                const SdkFormatConvertResult format_result = graphic_facade_.ConvertImageFormat(format_request);
                if (!IsOkStatusCode(format_result.code)) {
                    return BuildWsResponse(request.request_id, format_result.code, format_result.message);
                }
                final_path = format_result.output_path.empty() ? final_path : format_result.output_path;
            } else {
                return BuildWsResponse(request.request_id,
                                       SdkStatusCode::UnsupportedMethod,
                                       "input image format cannot be preserved for this page processing result");
            }
        }

        SdkImageProcessOutput output;
        output.asset_id = page_output.index == 0 ? "asset-page" : ("asset-page-" + page_output.output_id);
        output.output_id = page_output.output_id;
        output.role = page_output.role.empty() ? "page" : page_output.role;
        output.index = page_output.index;
        output.path = final_path;
        output.content_type = ContentTypeForImageExtension(source_output_extension);
        output.width = page_output.width;
        output.height = page_output.height;
        output.size = FileSize(final_path);

        SdkCaptureAsset asset;
        asset.asset_id = output.asset_id;
        asset.kind = output.index == 0 ? "page_processed" : ("page_processed_" + output.output_id);
        asset.path = output.path;
        asset.content_type = output.content_type;
        asset.width = output.width;
        asset.height = output.height;
        asset.size = output.size;
        asset = AttachImageAssetUrls(image_task_id, asset);
        RegisterImageAsset(connection_id, image_task_id, asset);
        output.url = asset.url;
        output.download_url = asset.download_url;
        assets_json.push_back(BuildAssetJson(asset));
        outputs.push_back(BuildImageProcessOutputJson(output));
        if (first_output_path.empty()) {
            first_output_path = output.path;
        }
        if (page_output.path != final_path && page_output.path != page_request.input_path) {
            std::remove(page_output.path.c_str());
        }
    }

    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"task_id", image_task_id},
                                {"input_upload_id", input_upload_id},
                                {"input_path", page_request.input_path},
                                {"output_path", first_output_path.empty() ? page_result.output_path : first_output_path},
                                {"outputs", outputs},
                                {"assets", assets_json},
                                {"page_processing", page_request.page_processing},
                                {"output_format", source_format},
                                {"processed", page_result.processed},
                                {"provider", ProviderNameOrEmpty(provider_names_, "graphic")}});
}

Json CommandApplicationService::HandleImageApplyColorMode(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkColorModeRequest color_request;
    const std::string input_upload_id = GetOptionalStringField(request.params, "input_upload_id");
    color_request.input_path = GetOptionalStringField(request.params, "input_path");
    color_request.output_path = GetOptionalStringField(request.params, "output_path");
    color_request.color_mode = GetOptionalStringField(request.params, "color_mode");
    if (color_request.color_mode.empty()) {
        SdkCaptureProfile profile;
        std::string profile_error;
        if (!TryParseCaptureProfile(request.params, "", &profile, &profile_error)) {
            return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, profile_error);
        }
        color_request.color_mode = profile.color_mode.empty() ? "no_optimize" : profile.color_mode;
    }

    const SdkAccountType required_tier = RequiredTierForColorMode(color_request.color_mode);
    const AuthorizationService::SessionResult entitlement_result =
        RequireFeatureEntitlement(connection_id, request.method, request.method, required_tier, request.request_id);
    if (!IsOkStatusCode(entitlement_result.code)) {
        return BuildWsResponse(request.request_id, entitlement_result.code, entitlement_result.message);
    }

    std::string image_task_id = input_upload_id;
    std::string source_extension;
    if (!input_upload_id.empty()) {
        Json error_response;
        if (!ResolveImageInputAsset(connection_id,
                                    input_upload_id,
                                    request.request_id,
                                    "image.apply_color_mode",
                                    &color_request.input_path,
                                    &source_extension,
                                    &error_response)) {
            return error_response;
        }
    }
    if (color_request.input_path.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "input_path or input_upload_id required");
    }
    if (!FileExists(color_request.input_path)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "input image does not exist");
    }
    if (source_extension.empty()) {
        source_extension = ExtensionFromFilename(color_request.input_path);
    }
    if (source_extension.empty() || !IsSupportedImageExtension(source_extension)) {
        source_extension = "jpg";
    }
    const std::string source_format = NormalizeImageFormat(source_extension);
    const std::string source_output_extension = ExtensionForImageFormat(source_format);
    if (!color_request.output_path.empty()) {
        const std::string output_format = NormalizeImageFormat(InferOutputFormatFromPath(color_request.output_path));
        if (!output_format.empty() && output_format != source_format) {
            return BuildWsResponse(request.request_id,
                                   SdkStatusCode::InvalidParams,
                                   "image.apply_color_mode output_path must keep the input image format");
        }
    }
    if (image_task_id.empty()) {
        image_task_id = NextImageTaskId();
    }
    const std::string output_dir = GetOptionalStringField(request.params, "output_dir").empty()
                                       ? GetSdkOpenTaskAssetDir("image", image_task_id, "assets")
                                       : GetOptionalStringField(request.params, "output_dir");
    if (!EnsureDirectoryRecursive(output_dir)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InternalError, "failed to create image process output directory");
    }
    if (color_request.output_path.empty()) {
        color_request.output_path = JoinPath(output_dir, "color_processed." + source_output_extension);
    }

    const SdkColorModeResult color_result = graphic_facade_.ApplyColorMode(color_request);
    if (!IsOkStatusCode(color_result.code)) {
        return BuildWsResponse(request.request_id, color_result.code, color_result.message);
    }
    const std::string final_path = color_result.output_path.empty() ? color_request.output_path : color_result.output_path;

    SdkImageProcessOutput output;
    output.asset_id = "asset-color";
    output.output_id = "color-001";
    output.role = "color";
    output.index = 0;
    output.path = final_path;
    output.content_type = ContentTypeForImageExtension(source_output_extension);
    output.width = color_result.width;
    output.height = color_result.height;
    output.size = color_result.size > 0 ? color_result.size : FileSize(final_path);

    SdkCaptureAsset asset;
    asset.asset_id = output.asset_id;
    asset.kind = "color_processed";
    asset.path = output.path;
    asset.content_type = output.content_type;
    asset.width = output.width;
    asset.height = output.height;
    asset.size = output.size;
    asset = AttachImageAssetUrls(image_task_id, asset);
    RegisterImageAsset(connection_id, image_task_id, asset);
    output.url = asset.url;
    output.download_url = asset.download_url;

    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"task_id", image_task_id},
                                {"input_upload_id", input_upload_id},
                                {"input_path", color_request.input_path},
                                {"output_path", final_path},
                                {"outputs", Json::array({BuildImageProcessOutputJson(output)})},
                                {"assets", Json::array({BuildAssetJson(asset)})},
                                {"color_mode", color_request.color_mode},
                                {"output_format", source_format},
                                {"processed", color_result.processed},
                                {"provider", ProviderNameOrEmpty(provider_names_, "graphic")}});
}

Json CommandApplicationService::HandleImageEnhanceCapabilities(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, "image.enhance");
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    Json providers = Json::array();
    if (providers_.image_enhance_provider) {
        SdkImageEnhanceCapabilityResult result = providers_.image_enhance_provider->ListCapabilities();
        if (!IsOkStatusCode(result.code)) {
            return BuildWsResponse(request.request_id, result.code, result.message);
        }
        ApplyOnlineImageEnhanceAvailability(&result, false);
        std::set<std::string> allowed;
        std::string unavailable_reason = "an online API Key and Open AI provider are required";
        if (providers_.online_ai_provider && HasOnlineImageEnhanceApiKey(session_result)) {
            const SdkOnlineAiCapabilitiesResult online = providers_.online_ai_provider->ListCapabilities(
                OnlineAiCredentials(session_result, runtime_config_ ? runtime_config_->OnlineImageEnhanceBaseUrl() : ""));
            Json entries;
            Json versions;
            if (IsOkStatusCode(online.code) && TryParseJson(online.capabilities_json, &entries) && entries.is_array() &&
                TryParseJson(online.result_schema_versions_json, &versions) && versions.is_array() &&
                std::find(versions.begin(), versions.end(), Json("1.0")) != versions.end()) {
                for (Json::const_iterator it = entries.begin(); it != entries.end(); ++it) {
                    if (it->is_object()) allowed.insert(it->value("capability", std::string()));
                }
                unavailable_reason = "capability is not enabled for this App/API Key";
            } else unavailable_reason = "Open AI capability discovery or result schema 1.0 is unavailable";
        }
        for (std::size_t i = 0; i < sizeof(kSdkOnlineAiCapabilities) / sizeof(kSdkOnlineAiCapabilities[0]); ++i) {
            const SdkOnlineAiCapabilityInfo& info = kSdkOnlineAiCapabilities[i];
            if (!info.image) continue;
            std::vector<SdkImageEnhanceCapability>::iterator entry = result.capabilities.begin();
            for (; entry != result.capabilities.end(); ++entry) if (entry->type == info.capability) break;
            if (entry == result.capabilities.end()) {
                SdkImageEnhanceCapability capability;
                capability.type = info.capability;
                capability.title = info.title;
                capability.title_zh_cn = info.title_zh_cn;
                capability.category = "online";
                capability.runtime = "online";
                capability.requires_capability = "image.enhance";
                capability.source_types.push_back("image");
                capability.source_types.push_back("images");
                result.capabilities.push_back(capability);
                entry = result.capabilities.end() - 1;
            }
            entry->available = allowed.find(info.capability) != allowed.end();
            entry->quota_unit = "points";
            entry->unavailable_reason = entry->available ? "" : unavailable_reason;
            entry->unavailable_reason_zh_cn = entry->available ? "" : "当前 App/API Key 未开通该能力或在线服务不可用";
        }
        providers.push_back(BuildImageEnhanceCapabilityProviderJson(result));
    }
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"providers", providers},
                                {"pipeline_version", "image.enhance.pipeline.v1"}});
}

Json CommandApplicationService::HandleImageEnhance(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }

    SdkImageEnhanceTaskRequest enhance_request;
    enhance_request.connection_id = connection_id;
    enhance_request.output_dir = GetOptionalStringField(request.params, "output_dir");
    enhance_request.online_api_key = session_result.token;
    enhance_request.online_region = session_result.auth_context.region;
    enhance_request.online_session_token = session_result.session_token;
    enhance_request.online_base_url = runtime_config_ ? runtime_config_->OnlineImageEnhanceBaseUrl() : "";
    enhance_request.authz_base_url = runtime_config_ ? runtime_config_->AuthzBaseUrl() : "";
    enhance_request.confirm_online_enhance_quota = false;
    Json source_json = GetOptionalObjectField(request.params, "source");
    if (source_json.empty()) {
        source_json = request.params;
    }

    std::vector<std::string> upload_ids = GetOptionalStringArrayField(source_json, "input_upload_ids");
    const std::string single_upload_id = GetOptionalStringField(source_json, "input_upload_id");
    if (!single_upload_id.empty()) {
        upload_ids.push_back(single_upload_id);
    }
    enhance_request.input_paths = GetOptionalStringArrayField(source_json, "input_paths");
    const std::string single_input_path = GetOptionalStringField(source_json, "input_path");
    if (!single_input_path.empty()) {
        enhance_request.input_paths.push_back(single_input_path);
    }

    for (std::vector<std::string>::const_iterator it = upload_ids.begin(); it != upload_ids.end(); ++it) {
        Json error_response;
        std::string input_path;
        if (!ResolveImageInputPath(connection_id, *it, request.request_id, "image.enhance", &input_path, &error_response)) {
            return error_response;
        }
        enhance_request.input_paths.push_back(input_path);
    }
    if (enhance_request.input_paths.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "image.enhance source is empty");
    }

    enhance_request.pipeline = ParseImageEnhancePipeline(GetOptionalObjectField(request.params, "pipeline"));
    if (PipelineHasOnlineAi(enhance_request.pipeline)) {
        if (!providers_.online_ai_provider) {
            return BuildWsResponse(request.request_id, SdkStatusCode::ProviderNotReady, "Open AI provider is not available");
        }
        if (!HasOnlineImageEnhanceApiKey(session_result)) {
            return BuildWsResponse(request.request_id, SdkStatusCode::CapabilityNotAllowed, "online enhancement requires an online API Key");
        }
    }
    const SdkAccountType required_tier = RequiredOpenEnhanceTier(enhance_request.pipeline);
    const AuthorizationService::SessionResult entitlement_result =
        RequireFeatureEntitlement(connection_id, request.method, request.method, required_tier, request.request_id);
    if (!IsOkStatusCode(entitlement_result.code)) {
        return BuildWsResponse(request.request_id, entitlement_result.code, entitlement_result.message);
    }

    const SdkImageEnhanceTaskResult result = image_enhance_task_service_.StartTask(enhance_request);
    if (!IsOkStatusCode(result.code)) {
        return BuildWsResponse(request.request_id, result.code, result.message);
    }
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"accepted", result.accepted},
                                {"task_id", result.task_id},
                                {"status", result.task.status},
                                {"task", BuildImageEnhanceTaskJson(result.task)}});
}

Json CommandApplicationService::HandleImageEnhanceGet(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    const std::string task_id = GetOptionalStringField(request.params, "task_id");
    if (task_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "task_id required");
    }
    const SdkImageEnhanceTaskSnapshot task = image_enhance_task_service_.GetTask(connection_id, task_id);
    if (!IsOkStatusCode(task.code)) {
        return BuildWsResponse(request.request_id, task.code, task.message);
    }
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"task_id", task_id},
                                {"task", BuildImageEnhanceTaskJson(task)}});
}

Json CommandApplicationService::HandleImageEnhanceCancel(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkImageEnhanceCancelRequest cancel_request;
    cancel_request.task_id = GetOptionalStringField(request.params, "task_id");
    if (cancel_request.task_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "task_id required");
    }
    const SdkImageEnhanceTaskResult result = image_enhance_task_service_.CancelTask(connection_id, cancel_request);
    if (!IsOkStatusCode(result.code)) {
        return BuildWsResponse(request.request_id, result.code, result.message);
    }
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"accepted", result.accepted},
                                {"task_id", result.task_id},
                                {"task", BuildImageEnhanceTaskJson(result.task)}});
}

Json CommandApplicationService::HandleImageEnhanceWorkflowList(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, "image.enhance");
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    ImageEnhanceWorkflowResult result = ListImageEnhanceWorkflows();
    if (!IsOkStatusCode(result.code)) {
        return BuildWsResponse(request.request_id, result.code, result.message, result.data);
    }
    result.data["provider"] = ProviderNameOrEmpty(provider_names_, "imageEnhance");
    return BuildWsResponse(request.request_id, result.code, result.message, result.data);
}

Json CommandApplicationService::HandleImageEnhanceWorkflowGet(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, "image.enhance");
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    const ImageEnhanceWorkflowResult result = GetImageEnhanceWorkflow(GetOptionalStringField(request.params, "workflow_id"));
    return BuildWsResponse(request.request_id, result.code, result.message, result.data);
}

Json CommandApplicationService::HandleImageEnhanceWorkflowSave(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, "image.enhance");
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    Json workflow = GetOptionalObjectField(request.params, "workflow");
    if (workflow.empty()) {
        workflow = request.params;
    }
    const ImageEnhanceWorkflowResult result = SaveImageEnhanceWorkflow(workflow);
    return BuildWsResponse(request.request_id, result.code, result.message, result.data);
}

Json CommandApplicationService::HandleImageEnhanceWorkflowDelete(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, "image.enhance");
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    const ImageEnhanceWorkflowResult result = DeleteImageEnhanceWorkflow(GetOptionalStringField(request.params, "workflow_id"));
    return BuildWsResponse(request.request_id, result.code, result.message, result.data);
}

Json CommandApplicationService::HandleOcrRecognize(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    const AuthorizationService::SessionResult entitlement_result =
        RequireFeatureEntitlement(connection_id, request.method, request.method, SdkAccountType::Vip, request.request_id);
    if (!IsOkStatusCode(entitlement_result.code)) {
        return BuildWsResponse(request.request_id, entitlement_result.code, entitlement_result.message);
    }

    SdkOcrRecognizeRequest ocr_request;
    std::string language_error;
    if (!ReadSdkOcrLanguage(request.params, &ocr_request.language, &language_error)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, language_error);
    }
    ocr_request.input_upload_ids = GetOptionalStringArrayField(request.params, "input_upload_ids");
    const std::string single_upload_id = GetOptionalStringField(request.params, "input_upload_id");
    if (!single_upload_id.empty()) {
        ocr_request.input_upload_ids.push_back(single_upload_id);
    }
    ocr_request.input_files = GetOptionalStringArrayField(request.params, "input_files");
    const std::string single_input_path = GetOptionalStringField(request.params, "input_path");
    if (!single_input_path.empty()) {
        ocr_request.input_files.push_back(single_input_path);
    }
    ocr_request.output_path = GetOptionalStringField(request.params, "output_path");
    ocr_request.output_dir = GetOptionalStringField(request.params, "output_dir");
    ocr_request.format = NormalizeLower(GetOptionalStringField(request.params, "format"));
    if (ocr_request.format.empty()) {
        ocr_request.format = NormalizeLower(GetOptionalStringField(request.params, "output_format"));
    }
    if (ocr_request.format.empty() && !ocr_request.output_path.empty()) {
        ocr_request.format = NormalizeLower(InferOutputFormatFromPath(ocr_request.output_path));
    }
    if (ocr_request.format.empty()) {
        ocr_request.format = "docx";
    }
    if (ocr_request.format == "jpeg" || ocr_request.format == "jpg") {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "ocr format must be txt/pdf/docx/xlsx/ofd/json");
    }
    if (ocr_request.format != "txt" && ocr_request.format != "pdf" &&
        ocr_request.format != "docx" && ocr_request.format != "xlsx" && ocr_request.format != "ofd" &&
        ocr_request.format != "json") {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "unsupported ocr format");
    }
    ocr_request.export_type = GetOptionalStringField(request.params, "exportType");
    if (ocr_request.export_type.empty()) {
        ocr_request.export_type = GetOptionalStringField(request.params, "export_type");
    }
    ocr_request.export_type = NormalizeLower(ocr_request.export_type);
    if (ocr_request.export_type == "single_page") {
        ocr_request.export_type = "single-page";
    } else if (ocr_request.export_type == "multi_page") {
        ocr_request.export_type = "multi-page";
    }
    if (ocr_request.export_type.empty()) {
        ocr_request.export_type = "multi-page";
    }
    if (ocr_request.export_type != "multi-page" && ocr_request.export_type != "single-page") {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "exportType must be multi-page or single-page");
    }

    Json ext_params = Json::object();
    const Json params_json = GetOptionalObjectField(request.params, "params");
    if (!params_json.empty()) {
        ext_params = params_json;
    }
    const Json ext_params_json = GetOptionalObjectField(request.params, "ext_params");
    if (!ext_params_json.empty()) {
        for (Json::const_iterator it = ext_params_json.begin(); it != ext_params_json.end(); ++it) {
            ext_params[it.key()] = it.value();
        }
    }
    // The validated public field is authoritative. Nested extension objects
    // cannot select an unvalidated language.
    ext_params.erase("language");
    const std::vector<const char*> ext_keys = {"encoding", "paperSize", "exportType", "ocrPreference", "quality", "exportFormat"};
    for (std::vector<const char*>::const_iterator it = ext_keys.begin(); it != ext_keys.end(); ++it) {
        const auto json_it = request.params.find(*it);
        if (json_it != request.params.end()) {
            ext_params[*it] = *json_it;
        }
    }
    ext_params["format"] = ocr_request.format;
    ext_params["exportType"] = ocr_request.export_type;

    for (std::vector<std::string>::const_iterator it = ocr_request.input_upload_ids.begin();
         it != ocr_request.input_upload_ids.end();
         ++it) {
        AssetAccessResult input_asset = ResolveImageAsset(connection_id, *it, "asset-original");
        if (!IsOkStatusCode(input_asset.code)) {
            return BuildWsResponse(request.request_id, input_asset.code, input_asset.message);
        }
        ocr_request.input_files.push_back(input_asset.asset.path);
    }

    if (ocr_request.input_files.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "input required");
    }
    std::string ocr_asset_task_id = NextImageTaskId();
    if (ocr_request.output_dir.empty()) {
        ocr_request.output_dir = GetSdkOpenTaskAssetDir("ocr", ocr_asset_task_id, "assets");
    }
    if (ocr_request.export_type == "multi-page" && ocr_request.output_path.empty()) {
        ocr_request.output_path = JoinPath(ocr_request.output_dir, "recognized." + ocr_request.format);
    }
    if (!ocr_request.output_dir.empty() && !EnsureDirectoryRecursive(ocr_request.output_dir)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InternalError, "failed to create ocr output directory");
    }
    if (ocr_request.export_type == "single-page") {
        if (ocr_request.output_dir.empty() && !ocr_request.output_path.empty()) {
            ocr_request.output_dir = ExtensionFromFilename(ocr_request.output_path).empty()
                                         ? ocr_request.output_path
                                         : ParentPath(ocr_request.output_path);
        }
        if (ocr_request.output_dir.empty()) {
            return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "output_dir or output_path required");
        }
        if (!EnsureDirectoryRecursive(ocr_request.output_dir)) {
            return BuildWsResponse(request.request_id, SdkStatusCode::InternalError, "failed to create ocr output directory");
        }
        if (ocr_request.output_path.empty()) {
            ocr_request.output_path = ocr_request.output_dir;
        }
    }
    if ((ocr_request.format == "pdf" || ocr_request.format == "ofd") && ext_params.contains("quality")) {
        const std::string ocr_tmp_dir = GetSdkOpenTaskAssetDir("ocr", ocr_asset_task_id, "tmp");
        if (!EnsureDirectoryRecursive(ocr_tmp_dir)) {
            return BuildWsResponse(request.request_id, SdkStatusCode::InternalError, "failed to create ocr temp directory");
        }
        ext_params["tmp_dir"] = ocr_tmp_dir;
    }
    ocr_request.ext_params_json = ext_params.dump();
    for (std::vector<std::string>::const_iterator it = ocr_request.input_files.begin();
         it != ocr_request.input_files.end();
         ++it) {
        if (!FileExists(*it)) {
            return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "input file not found: " + *it);
        }
    }

    SdkOcrRecognizeResult result;
    try {
        result = ocr_facade_.Recognize(ocr_request);
    } catch (const std::exception& e) {
        SDK_OPEN_LOG_ERROR("[command_application] ocr.recognize provider threw connection={} request_id={} err={}",
                           connection_id,
                           request.request_id,
                           e.what());
        return BuildWsResponse(request.request_id, SdkStatusCode::InternalError, e.what());
    } catch (...) {
        SDK_OPEN_LOG_ERROR("[command_application] ocr.recognize provider threw connection={} request_id={} err=<unknown>",
                           connection_id,
                           request.request_id);
        return BuildWsResponse(request.request_id, SdkStatusCode::InternalError, "ocr.recognize provider failed");
    }
    if (!IsOkStatusCode(result.code)) {
        return BuildWsResponse(request.request_id, result.code, result.message);
    }
    SdkOcrTaskSnapshot task = result.task;
    if (task.task_id.empty()) {
        task.task_id = result.task_id.empty() ? ocr_asset_task_id : result.task_id;
    }
    if (task.output_path.empty()) {
        task.output_path = ocr_request.output_path;
    }
    if (task.output_paths.empty() && !task.output_path.empty()) {
        task.output_paths.push_back(task.output_path);
    }
    if (task.format.empty()) {
        task.format = ocr_request.format;
    }
    if (task.export_type.empty()) {
        task.export_type = ocr_request.export_type;
    }
    if (task.assets.empty()) {
        task.assets = BuildOcrAssetsFromPaths(task);
    }
    for (std::vector<SdkCaptureAsset>::iterator it = task.assets.begin(); it != task.assets.end(); ++it) {
        *it = AttachImageAssetUrls(task.task_id, *it);
        RegisterImageAsset(connection_id, task.task_id, *it);
    }
    Json output_paths = Json::array();
    for (std::vector<std::string>::const_iterator it = task.output_paths.begin(); it != task.output_paths.end(); ++it) {
        output_paths.push_back(*it);
    }
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"task_id", task.task_id},
                                {"task", BuildOcrTaskJson(task)},
                                {"input_count", ocr_request.input_files.size()},
                                {"output_path", ocr_request.output_path},
                                {"output_dir", ocr_request.output_dir},
                                {"output_paths", output_paths},
                                {"format", ocr_request.format},
                                {"exportType", ocr_request.export_type},
                                {"provider", ProviderNameOrEmpty(provider_names_, "ocr")}});
}

Json CommandApplicationService::HandleOcrGet(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkOcrGetRequest get_request;
    get_request.task_id = GetOptionalStringField(request.params, "task_id");
    if (get_request.task_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "task_id required");
    }
    const SdkOcrGetResult result = ocr_facade_.GetTask(get_request);
    if (!IsOkStatusCode(result.code)) {
        return BuildWsResponse(request.request_id, result.code, result.message);
    }
    SdkOcrTaskSnapshot task = result.task;
    if (task.task_id.empty()) {
        task.task_id = get_request.task_id;
    }
    if (task.assets.empty()) {
        task.assets = BuildOcrAssetsFromPaths(task);
    }
    for (std::vector<SdkCaptureAsset>::iterator it = task.assets.begin(); it != task.assets.end(); ++it) {
        *it = AttachImageAssetUrls(task.task_id, *it);
        RegisterImageAsset(connection_id, task.task_id, *it);
    }
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"task", BuildOcrTaskJson(task)},
                                {"provider", ProviderNameOrEmpty(provider_names_, "ocr")}});
}

Json CommandApplicationService::HandleOcrCancel(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkOcrCancelRequest cancel_request;
    cancel_request.task_id = GetOptionalStringField(request.params, "task_id");
    if (cancel_request.task_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "task_id required");
    }
    const SdkOcrCancelResult result = ocr_facade_.Cancel(cancel_request);
    if (!IsOkStatusCode(result.code)) {
        return BuildWsResponse(request.request_id, result.code, result.message);
    }
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"cancelled", result.cancelled},
                                {"task", BuildOcrTaskJson(result.task)},
                                {"provider", ProviderNameOrEmpty(provider_names_, "ocr")}});
}

Json CommandApplicationService::HandleOcrExtractText(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    const AuthorizationService::SessionResult entitlement_result =
        RequireFeatureEntitlement(connection_id, request.method, request.method, SdkAccountType::Vip, request.request_id);
    if (!IsOkStatusCode(entitlement_result.code)) {
        return BuildWsResponse(request.request_id, entitlement_result.code, entitlement_result.message);
    }

    SdkOcrExtractTextRequest extract_request;
    std::string language_error;
    if (!ReadSdkOcrLanguage(request.params, &extract_request.language, &language_error)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, language_error);
    }
    extract_request.input_upload_id = GetOptionalStringField(request.params, "input_upload_id");
    extract_request.input_path = GetOptionalStringField(request.params, "input_path");
    if (!extract_request.input_upload_id.empty()) {
        Json error_response;
        if (!ResolveImageInputPath(connection_id,
                                   extract_request.input_upload_id,
                                   request.request_id,
                                   "ocr.extract_text",
                                   &extract_request.input_path,
                                   &error_response)) {
            return error_response;
        }
    }
    if (extract_request.input_path.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "input_upload_id or input_path required");
    }
    if (!FileExists(extract_request.input_path)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "input file not found");
    }

    const SdkOcrExtractTextResult result = ocr_facade_.ExtractText(extract_request);
    if (!IsOkStatusCode(result.code)) {
        return BuildWsResponse(request.request_id, result.code, result.message);
    }
    Json blocks = Json::array();
    for (std::vector<SdkOcrTextBlock>::const_iterator it = result.blocks.begin(); it != result.blocks.end(); ++it) {
        blocks.push_back(BuildOcrTextBlockJson(*it));
    }
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"recognized", result.recognized},
                                {"input_path", result.input_path},
                                {"width", result.width},
                                {"height", result.height},
                                {"blocks", blocks},
                                {"provider", ProviderNameOrEmpty(provider_names_, "ocr")}});
}

void CommandApplicationService::FinalizeOnlineAiAssets(const std::string& connection_id,
                                                      SdkOnlineAiTaskSnapshot* task) {
    if (task == NULL || task->status != "completed") return;
    std::lock_guard<std::mutex> owner_lock(online_ai_tasks_mu_);
    const std::map<std::string, std::string>::const_iterator owner = online_ai_task_connections_.find(task->task_id);
    if (owner == online_ai_task_connections_.end() || owner->second != connection_id) return;
    if (task->assets.empty() && !task->output_path.empty()) {
        SdkCaptureAsset asset;
        asset.asset_id = "asset-online-result";
        asset.kind = "online_ocr_result";
        asset.path = task->output_path;
        asset.content_type = "application/json";
        asset.size = FileSize(asset.path);
        task->assets.push_back(asset);
    }
    std::map<std::string, SdkCaptureAsset> local_artifacts;
    for (std::vector<SdkCaptureAsset>::iterator it = task->assets.begin(); it != task->assets.end(); ++it) {
        *it = AttachImageAssetUrls(task->task_id, *it);
        RegisterImageAsset(connection_id, task->task_id, *it);
        local_artifacts[it->kind] = *it;
    }
    Json payload;
    if (TryParseJson(task->result_json, &payload) && payload.is_object()) {
        RewriteOnlineAiArtifactUrls(&payload, "", local_artifacts);
        task->result_json = payload.dump();
    }
}

void CommandApplicationService::CancelOnlineOcrTasks(const std::string& connection_id) {
    std::lock_guard<std::recursive_mutex> lifecycle_lock(storage_lifecycle_mu_);
    std::vector<std::string> task_ids;
    {
        std::lock_guard<std::mutex> lock(online_ai_tasks_mu_);
        for (std::map<std::string, std::string>::iterator it = online_ai_task_connections_.begin();
             it != online_ai_task_connections_.end();) {
            if (connection_id.empty() || it->second == connection_id) {
                task_ids.push_back(it->first);
                online_ai_task_connections_.erase(it++);
            } else ++it;
        }
    }
    {
        std::lock_guard<std::mutex> asset_lock(image_assets_mu_);
        for (std::vector<std::string>::const_iterator it = task_ids.begin(); it != task_ids.end(); ++it) {
            image_assets_by_task_.erase(*it);
            image_asset_connection_by_task_.erase(*it);
        }
    }
    if (!providers_.online_ai_provider) return;
    for (std::vector<std::string>::const_iterator it = task_ids.begin(); it != task_ids.end(); ++it) {
        providers_.online_ai_provider->Cancel(*it);
    }
    for (std::vector<std::string>::const_iterator it = task_ids.begin(); it != task_ids.end(); ++it) {
        providers_.online_ai_provider->WaitForQuiescence(*it, -1);
    }
}

Json CommandApplicationService::HandleOnlineOcr(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session = authorization_service_.RequireSession(connection_id);
    if (!IsOkStatusCode(session.code)) return BuildWsResponse(request.request_id, session.code, session.message);
    if (session.auth_context.license_mode != "online_api_key" || session.token.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::CapabilityNotAllowed,
                               "online OCR requires an online API Key; local OCR remains available");
    }
    if (!providers_.online_ai_provider) {
        return BuildWsResponse(request.request_id, SdkStatusCode::ProviderNotReady, "Open AI provider is not available");
    }
    try {
        const SdkOnlineAiCredentials credentials = OnlineAiCredentials(
            session, runtime_config_ ? runtime_config_->OnlineImageEnhanceBaseUrl() : "");
        if (request.method == "ocr.online_capabilities") {
            const SdkOnlineAiCapabilitiesResult catalog = providers_.online_ai_provider->ListCapabilities(credentials);
            if (!IsOkStatusCode(catalog.code)) return BuildWsResponse(request.request_id, catalog.code, catalog.message);
            Json entries;
            Json versions;
            if (!TryParseJson(catalog.capabilities_json, &entries) || !entries.is_array() ||
                !TryParseJson(catalog.result_schema_versions_json, &versions) || !versions.is_array()) {
                return BuildWsResponse(request.request_id, SdkStatusCode::ProviderCallFailed, "invalid Open AI capability catalog");
            }
            Json allowed = Json::array();
            for (Json::const_iterator it = entries.begin(); it != entries.end(); ++it) {
                if (it->is_object() && IsOnlineAiOcrCapability(it->value("capability", std::string()))) allowed.push_back(*it);
            }
            return BuildWsResponse(request.request_id, SdkStatusCode::Ok, "ok",
                                   Json{{"capabilities", allowed}, {"result_schema_versions", versions}});
        }
        SdkOnlineAiTaskSnapshot task;
        if (request.method == "ocr.online_recognize") {
            SdkOnlineAiRequest online;
            online.credentials = credentials;
            online.capability = GetOptionalStringField(request.params, "capability");
            if (online.capability.empty()) online.capability = "text_extract";
            if (!IsOnlineAiOcrCapability(online.capability)) {
                return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "unsupported online OCR capability");
            }
            const Json::const_iterator options = request.params.find("options");
            if (options != request.params.end() && !options->is_object()) {
                return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "options must be an object");
            }
            online.options_json = GetOptionalObjectField(request.params, "options").dump();
            online.client_request_id = GetOptionalStringField(request.params, "client_request_id");
            if (online.client_request_id.empty()) online.client_request_id = NewOnlineAiClientRequestId();
            if (online.client_request_id.size() > 128) {
                return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "client_request_id exceeds 128 characters");
            }
            online.input_path = GetOptionalStringField(request.params, "input_path");
            const std::string upload = GetOptionalStringField(request.params, "input_upload_id");
            if (!upload.empty()) {
                Json error;
                if (!ResolveImageInputPath(connection_id, upload, request.request_id, "ocr.online_recognize", &online.input_path, &error)) return error;
            }
            if (!FileExists(online.input_path)) {
                return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "input image file not found");
            }
            online.output_dir = GetSdkOpenTaskAssetDir("online-ocr", NextImageTaskId(), "assets");
            task = providers_.online_ai_provider->Submit(online);
            if (!IsOkStatusCode(task.code) || task.task_id.empty()) {
                return BuildWsResponse(request.request_id, IsOkStatusCode(task.code) ? ToCode(SdkStatusCode::ProviderCallFailed) : task.code,
                                       task.message.empty() ? "online OCR submission failed" : task.message);
            }
            {
                std::lock_guard<std::mutex> lock(online_ai_tasks_mu_);
                const std::map<std::string, std::string>::const_iterator owner = online_ai_task_connections_.find(task.task_id);
                if (owner != online_ai_task_connections_.end() && owner->second != connection_id) {
                    return BuildWsResponse(request.request_id, SdkStatusCode::CapabilityNotAllowed, "task belongs to another connection");
                }
                online_ai_task_connections_[task.task_id] = connection_id;
            }
        } else {
            const std::string task_id = GetOptionalStringField(request.params, "task_id");
            if (task_id.empty()) return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "task_id required");
            {
                std::lock_guard<std::mutex> lock(online_ai_tasks_mu_);
                const std::map<std::string, std::string>::const_iterator owner = online_ai_task_connections_.find(task_id);
                if (owner == online_ai_task_connections_.end() || owner->second != connection_id) {
                    return BuildWsResponse(request.request_id, SdkStatusCode::CapabilityNotAllowed, "online OCR task is not owned by this connection");
                }
            }
            task = request.method == "ocr.online_cancel" ? providers_.online_ai_provider->Cancel(task_id)
                                                        : providers_.online_ai_provider->Get(task_id);
            if (!IsOkStatusCode(task.code)) return BuildWsResponse(request.request_id, task.code, task.message, Json{{"task", BuildOnlineAiTaskJson(task)}});
        }
        FinalizeOnlineAiAssets(connection_id, &task);
        Json data{{"task_id", task.task_id}, {"task", BuildOnlineAiTaskJson(task)}};
        if (request.method == "ocr.online_recognize") data["accepted"] = true;
        if (request.method == "ocr.online_cancel") {
            data["cancelled"] = task.cancel_requested || task.status == "cancelled";
            data["cancellation_scope"] = "local";
            data["warning"] = "A submitted cloud request may still finish and consume points.";
        }
        return BuildWsResponse(request.request_id, SdkStatusCode::Ok, "ok", data);
    } catch (...) {
        return BuildWsResponse(request.request_id, SdkStatusCode::ProviderCallFailed, "online OCR provider failed");
    }
}

Json CommandApplicationService::HandleBarcodeDetect(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }

    SdkBarcodeDetectRequest detect_request;
    detect_request.input_upload_id = GetOptionalStringField(request.params, "input_upload_id");
    detect_request.input_path = GetOptionalStringField(request.params, "input_path");
    detect_request.formats = GetOptionalStringArrayField(request.params, "formats");
    if (detect_request.formats.empty()) {
        detect_request.formats = GetOptionalStringArrayField(request.params, "detect_type");
    }
    if (!detect_request.input_upload_id.empty()) {
        Json error_response;
        if (!ResolveImageInputPath(connection_id,
                                   detect_request.input_upload_id,
                                   request.request_id,
                                   "recognition.barcode_detect",
                                   &detect_request.input_path,
                                   &error_response)) {
            return error_response;
        }
    }
    if (detect_request.input_path.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "input_upload_id or input_path required");
    }
    if (!FileExists(detect_request.input_path)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "input file not found");
    }

    const SdkBarcodeDetectResult result = recognition_facade_.DetectBarcode(detect_request);
    if (!IsOkStatusCode(result.code)) {
        return BuildWsResponse(request.request_id, result.code, result.message);
    }
    Json barcodes = Json::array();
    for (std::vector<SdkBarcodeResult>::const_iterator it = result.barcodes.begin(); it != result.barcodes.end(); ++it) {
        barcodes.push_back(BuildBarcodeJson(*it));
    }
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"detected", result.detected},
                                {"count", result.barcodes.size()},
                                {"input_path", result.input_path},
                                {"width", result.width},
                                {"height", result.height},
                                {"barcodes", barcodes},
                                {"provider", ProviderNameOrEmpty(provider_names_, "recognition")}});
}

Json CommandApplicationService::HandleSaneStatus(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    const SdkSaneStatusResult result = sane_facade_.GetStatus();
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           BuildSaneStatusJson(result, ProviderNameOrEmpty(provider_names_, "sane")));
}

Json CommandApplicationService::HandleSaneList(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkSaneListRequest list_request;
    list_request.refresh = GetOptionalBoolField(request.params, "refresh", true);
    list_request.include_detected = GetOptionalBoolField(request.params, "include_detected", false);
    const SdkSaneListResult result = sane_facade_.ListDevices(list_request);
    Json payload{{"devices", BuildSaneDevicesJson(result.devices)},
                 {"count", result.devices.size()},
                 {"generation", result.generation},
                 {"provider", ProviderNameOrEmpty(provider_names_, "sane")}};
    if (list_request.include_detected) {
        payload["detected_devices"] = BuildSaneDevicesJson(result.detected_devices);
        payload["detected_count"] = result.detected_devices.size();
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           payload);
}

Json CommandApplicationService::HandleSaneWatchStart(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkSaneWatchRequest watch_request;
    watch_request.connection_id = connection_id;
    watch_request.enabled = true;
    const SdkSaneWatchResult result = sane_facade_.WatchStart(watch_request);
    if (IsOkStatusCode(result.code) && result.watching) {
        RememberSaneWatchConnection(connection_id);
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"watching", result.watching},
                                {"generation", result.generation},
                                {"provider", ProviderNameOrEmpty(provider_names_, "sane")}});
}

Json CommandApplicationService::HandleSaneWatchStop(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkSaneWatchRequest watch_request;
    watch_request.connection_id = connection_id;
    watch_request.enabled = false;
    const SdkSaneWatchResult result = sane_facade_.WatchStop(watch_request);
    if (IsOkStatusCode(result.code)) {
        ForgetSaneWatchConnection(connection_id);
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"watching", result.watching},
                                {"generation", result.generation},
                                {"provider", ProviderNameOrEmpty(provider_names_, "sane")}});
}

Json CommandApplicationService::HandleSaneOpen(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkSaneOpenRequest open_request;
    open_request.device_id = GetOptionalStringField(request.params, "device_id");
    open_request.device_name = GetOptionalStringField(request.params, "device_name");
    open_request.profile_id = GetOptionalStringField(request.params, "profile_id");
    const Json options = request.params.find("options") == request.params.end() ? Json() : request.params["options"];
    const std::vector<SdkSaneOptionSetItem> items = ParseSaneOptionSetItems(options);
    for (std::vector<SdkSaneOptionSetItem>::const_iterator it = items.begin(); it != items.end(); ++it) {
        open_request.option_keys.push_back(!it->key.empty() ? it->key : std::to_string(it->index));
        open_request.option_values_json.push_back(it->value_json);
    }
    if (open_request.device_id.empty() && open_request.device_name.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "device_id or device_name required");
    }
    const SdkSaneOpenResult result = sane_facade_.OpenDevice(open_request);
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"opened", result.opened},
                                {"session_id", result.session_id},
                                {"device", BuildSaneDeviceJson(result.device)},
                                {"provider", ProviderNameOrEmpty(provider_names_, "sane")}});
}

Json CommandApplicationService::HandleSaneClose(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkSaneCloseRequest close_request;
    close_request.session_id = GetOptionalStringField(request.params, "session_id");
    if (close_request.session_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "session_id required");
    }
    const SdkSaneCloseResult result = sane_facade_.CloseDevice(close_request);
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"closed", result.closed}, {"was_opened", result.was_opened}});
}

Json CommandApplicationService::HandleSaneGetOptions(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkSaneGetOptionsRequest options_request;
    options_request.session_id = GetOptionalStringField(request.params, "session_id");
    if (options_request.session_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "session_id required");
    }
    const SdkSaneGetOptionsResult result = sane_facade_.GetOptions(options_request);
    Json options = Json::array();
    for (std::vector<SdkSaneOption>::const_iterator it = result.options.begin(); it != result.options.end(); ++it) {
        options.push_back(BuildSaneOptionJson(*it));
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"options", options},
                                {"count", result.options.size()},
                                {"provider", ProviderNameOrEmpty(provider_names_, "sane")}});
}

Json CommandApplicationService::HandleSaneSetOptions(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    const SdkSaneStatusResult status_result = sane_facade_.GetStatus();
    if (status_result.code == ToCode(SdkStatusCode::SaneNotAvailable)) {
        return BuildWsResponse(request.request_id,
                               status_result.code,
                               status_result.message,
                               BuildSaneStatusJson(status_result, ProviderNameOrEmpty(provider_names_, "sane")));
    }
    SdkSaneSetOptionsRequest set_request;
    set_request.session_id = GetOptionalStringField(request.params, "session_id");
    const Json options = request.params.find("options") == request.params.end() ? Json() : request.params["options"];
    set_request.options = ParseSaneOptionSetItems(options);
    if (set_request.session_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "session_id required");
    }
    if (set_request.options.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "options required");
    }
    const SdkSaneSetOptionsResult result = sane_facade_.SetOptions(set_request);
    Json results = Json::array();
    for (std::vector<SdkSaneOptionSetResultItem>::const_iterator it = result.results.begin(); it != result.results.end(); ++it) {
        results.push_back(BuildSaneOptionSetResultJson(*it));
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"applied", result.applied},
                                {"requires_reload", result.requires_reload},
                                {"results", results},
                                {"provider", ProviderNameOrEmpty(provider_names_, "sane")}});
}

Json CommandApplicationService::HandleSaneProfileList(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    const SdkSaneProfileListResult result = sane_facade_.ListProfiles(ParseSaneProfileRequest(request.params));
    Json profiles = Json::array();
    for (std::vector<SdkSaneProfile>::const_iterator it = result.profiles.begin(); it != result.profiles.end(); ++it) {
        profiles.push_back(BuildSaneProfileJson(*it));
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"profiles", profiles},
                                {"count", result.profiles.size()},
                                {"provider", ProviderNameOrEmpty(provider_names_, "sane")}});
}

Json CommandApplicationService::HandleSaneProfileSave(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkSaneProfileRequest profile_request = ParseSaneProfileRequest(request.params);
    if (profile_request.name.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "name required");
    }
    const SdkSaneProfileResult result = sane_facade_.SaveProfile(profile_request);
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"saved", result.saved},
                                {"profile", BuildSaneProfileJson(result.profile)},
                                {"provider", ProviderNameOrEmpty(provider_names_, "sane")}});
}

Json CommandApplicationService::HandleSaneProfileApply(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkSaneProfileRequest profile_request = ParseSaneProfileRequest(request.params);
    if (profile_request.profile_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "profile_id required");
    }
    const SdkSaneProfileResult result = sane_facade_.ApplyProfile(profile_request);
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"applied", result.applied},
                                {"profile", BuildSaneProfileJson(result.profile)},
                                {"provider", ProviderNameOrEmpty(provider_names_, "sane")}});
}

Json CommandApplicationService::HandleSaneProfileDelete(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkSaneProfileRequest profile_request = ParseSaneProfileRequest(request.params);
    if (profile_request.profile_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "profile_id required");
    }
    const SdkSaneProfileResult result = sane_facade_.DeleteProfile(profile_request);
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"deleted", result.deleted},
                                {"profile", BuildSaneProfileJson(result.profile)},
                                {"provider", ProviderNameOrEmpty(provider_names_, "sane")}});
}

Json CommandApplicationService::HandleSaneScan(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = ConsumeQuota(connection_id, request.method, request.request_id);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkSaneScanRequest scan_request;
    scan_request.connection_id = connection_id;
    scan_request.session_id = GetOptionalStringField(request.params, "session_id");
    scan_request.output_type = GetOptionalStringField(request.params, "output_type");
    scan_request.output_format = GetOptionalStringField(request.params, "output_format");
    scan_request.output_path = GetOptionalStringField(request.params, "output_path");
    scan_request.output_dir = GetOptionalStringField(request.params, "output_dir");
    scan_request.export_type = NormalizeExportType(GetOptionalStringField(request.params, "export_type"));
    const Json pipeline_json = GetOptionalObjectField(request.params, "pipeline");
    const SdkImageEnhancePipeline scan_pipeline = ParseImageEnhancePipeline(pipeline_json);
    if (PipelineHasOnlineAi(scan_pipeline)) {
        if (!providers_.online_ai_provider) {
            return BuildWsResponse(request.request_id, SdkStatusCode::ProviderNotReady, "Open AI provider is not available");
        }
        if (!HasOnlineImageEnhanceApiKey(session_result)) {
            return BuildWsResponse(request.request_id, SdkStatusCode::CapabilityNotAllowed, "online enhancement requires an online API Key");
        }
    }
    const Json output = GetOptionalObjectField(request.params, "output");
    if (!output.empty()) {
        const std::string output_type = GetOptionalStringField(output, "type");
        const std::string output_format = GetOptionalStringField(output, "format");
        const std::string output_path = GetOptionalStringField(output, "path");
        const std::string output_dir = GetOptionalStringField(output, "dir");
        const std::string export_type = GetOptionalStringField(output, "export_type");
        if (!output_type.empty()) scan_request.output_type = output_type;
        if (!output_format.empty()) scan_request.output_format = output_format;
        if (!output_path.empty()) scan_request.output_path = output_path;
        if (!output_dir.empty()) scan_request.output_dir = output_dir;
        if (!export_type.empty()) scan_request.export_type = NormalizeExportType(export_type);
    }
    if (scan_request.output_type.empty()) {
        scan_request.output_type = "images";
    }
    if (scan_request.output_format.empty()) {
        scan_request.output_format = scan_request.output_type == "images" ? "jpg" : scan_request.output_type;
    }
    if (scan_request.export_type.empty()) {
        scan_request.export_type = "multi-page";
    }
    const Json pipeline_target_json = GetOptionalObjectField(pipeline_json, "target");
    if (!scan_pipeline.steps.empty() && !GetOptionalStringField(pipeline_target_json, "type").empty()) {
        if (scan_pipeline.target.type == "pdf" ||
            scan_pipeline.target.type == "ofd" ||
            scan_pipeline.target.type == "tiff" ||
            scan_pipeline.target.type == "images" ||
            scan_pipeline.target.type == "jpg" ||
            scan_pipeline.target.type == "png") {
            scan_request.output_type = scan_pipeline.target.type == "jpg" || scan_pipeline.target.type == "png"
                                           ? "images"
                                           : scan_pipeline.target.type;
            scan_request.output_format = scan_pipeline.target.type == "images"
                                             ? scan_pipeline.target.format
                                             : scan_request.output_type;
            if (!scan_pipeline.target.export_type.empty()) {
                scan_request.export_type = NormalizeExportType(scan_pipeline.target.export_type);
            }
            if (!scan_pipeline.target.output_path.empty()) {
                scan_request.output_path = scan_pipeline.target.output_path;
            }
            if (!scan_pipeline.target.output_dir.empty()) {
                scan_request.output_dir = scan_pipeline.target.output_dir;
            }
        }
    }
    const Json options = request.params.find("options") == request.params.end() ? Json() : request.params["options"];
    scan_request.options = ParseSaneOptionSetItems(options);
    if (scan_request.session_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "session_id required");
    }
    SdkSaneScanResult result = sane_facade_.Scan(scan_request);
    if (!result.task_id.empty()) {
        EnsureSaneImageAssets(&result.task);
        for (std::vector<SdkCaptureAsset>::iterator it = result.task.assets.begin();
             it != result.task.assets.end();
             ++it) {
            *it = AttachImageAssetUrls(result.task_id, *it);
            RegisterImageAsset(connection_id, result.task_id, *it);
        }
        std::lock_guard<std::mutex> lock(sane_tasks_mu_);
        sane_tasks_[result.task_id] = result.task;
        if (!scan_pipeline.steps.empty()) {
            sane_pipelines_by_task_[result.task_id] = scan_pipeline;
            sane_online_api_keys_by_task_[result.task_id] = session_result.token;
            sane_online_regions_by_task_[result.task_id] = session_result.auth_context.region;
            sane_online_base_urls_by_task_[result.task_id] = runtime_config_ ? runtime_config_->OnlineImageEnhanceBaseUrl() : "";
        }
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"accepted", result.accepted},
                                {"task_id", result.task_id},
                                {"task", BuildSaneScanTaskJson(result.task)},
                                {"provider", ProviderNameOrEmpty(provider_names_, "sane")}});
}

Json CommandApplicationService::HandleSaneScanGet(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkSaneScanGetRequest get_request;
    get_request.task_id = GetOptionalStringField(request.params, "task_id");
    if (get_request.task_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "task_id required");
    }
    {
        std::lock_guard<std::mutex> lock(sane_tasks_mu_);
        std::map<std::string, SdkSaneScanTask>::iterator it = sane_tasks_.find(get_request.task_id);
        if (it != sane_tasks_.end()) {
            EnsureSaneImageAssets(&it->second);
            for (std::vector<SdkCaptureAsset>::iterator asset_it = it->second.assets.begin();
                 asset_it != it->second.assets.end();
                 ++asset_it) {
                *asset_it = AttachImageAssetUrls(get_request.task_id, *asset_it);
                RegisterImageAsset(connection_id, get_request.task_id, *asset_it);
            }
            return BuildWsResponse(request.request_id,
                                   SdkStatusCode::Ok,
                                   "ok",
                                   Json{{"task_id", get_request.task_id},
                                        {"accepted", true},
                                        {"task", BuildSaneScanTaskJson(it->second)},
                                        {"provider", ProviderNameOrEmpty(provider_names_, "sane")}});
        }
    }
    SdkSaneScanResult result = sane_facade_.GetScan(get_request);
    EnsureSaneImageAssets(&result.task);
    for (std::vector<SdkCaptureAsset>::iterator it = result.task.assets.begin();
         it != result.task.assets.end();
         ++it) {
        *it = AttachImageAssetUrls(result.task_id, *it);
        RegisterImageAsset(connection_id, result.task_id, *it);
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"accepted", result.accepted},
                                {"task_id", result.task_id},
                                {"task", BuildSaneScanTaskJson(result.task)},
                                {"provider", ProviderNameOrEmpty(provider_names_, "sane")}});
}

Json CommandApplicationService::HandleSaneScanCancel(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkSaneScanCancelRequest cancel_request;
    cancel_request.task_id = GetOptionalStringField(request.params, "task_id");
    if (cancel_request.task_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "task_id required");
    }
    const SdkSaneScanResult result = sane_facade_.CancelScan(cancel_request);
    {
        std::lock_guard<std::mutex> lock(sane_tasks_mu_);
        std::map<std::string, SdkSaneScanTask>::iterator it = sane_tasks_.find(cancel_request.task_id);
        if (it != sane_tasks_.end()) {
            it->second.status = "cancelled";
            it->second.message = "cancelled";
        }
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"accepted", result.accepted},
                                {"task_id", result.task_id},
                                 {"task", BuildSaneScanTaskJson(result.task)},
                                 {"provider", ProviderNameOrEmpty(provider_names_, "sane")}});
}

Json CommandApplicationService::HandleTwainStatus(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    const SdkTwainStatusResult result = twain_facade_.GetStatus();
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           BuildTwainStatusJson(result, provider_names_.value("twain", "")));
}

Json CommandApplicationService::HandleTwainList(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkTwainListRequest list_request;
    list_request.refresh = GetOptionalBoolField(request.params, "refresh", true);
    const SdkTwainListResult result = twain_facade_.ListSources(list_request);
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"sources", BuildTwainSourcesJson(result.sources)},
                                {"count", result.sources.size()},
                                {"generation", result.generation},
                                {"provider", provider_names_.value("twain", "")}});
}

Json CommandApplicationService::HandleTwainWatchStart(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkTwainWatchRequest watch_request;
    watch_request.connection_id = connection_id;
    watch_request.enabled = true;
    const SdkTwainWatchResult result = twain_facade_.WatchStart(watch_request);
    if (IsOkStatusCode(result.code) && result.watching) {
        RememberTwainWatchConnection(connection_id);
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"watching", result.watching},
                                {"generation", result.generation},
                                {"provider", provider_names_.value("twain", "")}});
}

Json CommandApplicationService::HandleTwainWatchStop(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkTwainWatchRequest watch_request;
    watch_request.connection_id = connection_id;
    watch_request.enabled = false;
    const SdkTwainWatchResult result = twain_facade_.WatchStop(watch_request);
    if (IsOkStatusCode(result.code)) {
        ForgetTwainWatchConnection(connection_id);
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"watching", result.watching},
                                {"generation", result.generation},
                                {"provider", provider_names_.value("twain", "")}});
}

Json CommandApplicationService::HandleTwainOpen(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkTwainOpenRequest open_request;
    open_request.source_id = GetOptionalStringField(request.params, "source_id");
    if (open_request.source_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "source_id required");
    }
    const SdkTwainOpenResult result = twain_facade_.OpenSource(open_request);
    if (IsOkStatusCode(result.code) && result.opened && !result.session_id.empty()) {
        RememberOpenedTwainSession(connection_id, result.session_id);
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"opened", result.opened},
                                {"session_id", result.session_id},
                                {"source", BuildTwainSourceJson(result.source)},
                                {"provider", provider_names_.value("twain", "")}});
}

Json CommandApplicationService::HandleTwainClose(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkTwainCloseRequest close_request;
    close_request.session_id = GetOptionalStringField(request.params, "session_id");
    if (close_request.session_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "session_id required");
    }
    const SdkTwainCloseResult result = twain_facade_.CloseSource(close_request);
    if (result.closed || result.code == ToCode(SdkStatusCode::TwainSourceNotFound)) {
        ForgetOpenedTwainSession(connection_id, close_request.session_id);
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"closed", result.closed}, {"was_opened", result.was_opened}});
}

Json CommandApplicationService::HandleTwainGetCapabilities(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkTwainGetCapabilitiesRequest capabilities_request;
    capabilities_request.session_id = GetOptionalStringField(request.params, "session_id");
    if (capabilities_request.session_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "session_id required");
    }
    const SdkTwainGetCapabilitiesResult result = twain_facade_.GetCapabilities(capabilities_request);
    Json capabilities = Json::array();
    for (std::vector<SdkTwainCapability>::const_iterator it = result.capabilities.begin();
         it != result.capabilities.end();
         ++it) {
        capabilities.push_back(BuildTwainCapabilityJson(*it));
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"capabilities", capabilities},
                                {"count", result.capabilities.size()},
                                {"provider", provider_names_.value("twain", "")}});
}

Json CommandApplicationService::HandleTwainSetCapabilities(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkTwainSetCapabilitiesRequest set_request;
    set_request.session_id = GetOptionalStringField(request.params, "session_id");
    const Json capabilities_json = request.params.find("capabilities") == request.params.end() ? Json() : request.params["capabilities"];
    const Json items_json = request.params.find("items") == request.params.end() ? Json() : request.params["items"];
    set_request.capabilities = ParseTwainCapabilitySetItems(capabilities_json.is_null() ? items_json : capabilities_json);
    if (set_request.capabilities.empty() && !items_json.is_null()) {
        set_request.capabilities = ParseTwainCapabilitySetItems(items_json);
    }
    if (set_request.session_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "session_id required");
    }
    if (set_request.capabilities.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "capabilities required");
    }
    const SdkTwainSetCapabilitiesResult result = twain_facade_.SetCapabilities(set_request);
    Json results = Json::array();
    for (std::vector<SdkTwainCapabilitySetResultItem>::const_iterator it = result.results.begin();
         it != result.results.end();
         ++it) {
        results.push_back(BuildTwainCapabilitySetResultJson(*it));
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"applied", result.applied},
                                {"requires_reload", result.requires_reload},
                                {"results", results},
                                {"provider", provider_names_.value("twain", "")}});
}

Json CommandApplicationService::HandleTwainProfileList(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    const SdkTwainProfileListResult result = twain_facade_.ListProfiles(ParseTwainProfileRequest(request.params));
    Json profiles = Json::array();
    for (std::vector<SdkTwainProfile>::const_iterator it = result.profiles.begin(); it != result.profiles.end(); ++it) {
        profiles.push_back(BuildTwainProfileJson(*it));
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"profiles", profiles},
                                {"count", result.profiles.size()},
                                {"provider", provider_names_.value("twain", "")}});
}

Json CommandApplicationService::HandleTwainProfileSave(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkTwainProfileRequest profile_request = ParseTwainProfileRequest(request.params);
    if (profile_request.name.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "name required");
    }
    const SdkTwainProfileResult result = twain_facade_.SaveProfile(profile_request);
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"saved", result.saved},
                                {"profile", BuildTwainProfileJson(result.profile)},
                                {"provider", provider_names_.value("twain", "")}});
}

Json CommandApplicationService::HandleTwainProfileApply(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkTwainProfileRequest profile_request = ParseTwainProfileRequest(request.params);
    if (profile_request.profile_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "profile_id required");
    }
    const SdkTwainProfileResult result = twain_facade_.ApplyProfile(profile_request);
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"applied", result.applied},
                                {"profile", BuildTwainProfileJson(result.profile)},
                                {"provider", provider_names_.value("twain", "")}});
}

Json CommandApplicationService::HandleTwainProfileDelete(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkTwainProfileRequest profile_request = ParseTwainProfileRequest(request.params);
    if (profile_request.profile_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "profile_id required");
    }
    const SdkTwainProfileResult result = twain_facade_.DeleteProfile(profile_request);
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"deleted", result.deleted},
                                {"profile", BuildTwainProfileJson(result.profile)},
                                {"provider", provider_names_.value("twain", "")}});
}

Json CommandApplicationService::HandleTwainScan(const std::string& connection_id, const Request& request) {
    // TWAIN 是独立扫描域：这里只处理 command 协议和 task/asset 补全，DSM/Source 状态机下沉到 provider。
    const AuthorizationService::SessionResult session_result = ConsumeQuota(connection_id, request.method, request.request_id);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkTwainScanRequest scan_request;
    scan_request.connection_id = connection_id;
    scan_request.session_id = GetOptionalStringField(request.params, "session_id");
    scan_request.show_ui = GetOptionalBoolField(request.params, "show_ui", false);
    scan_request.output_type = GetOptionalStringField(request.params, "output_type");
    // TWAIN 的页格式由 ICAP_IMAGEFILEFORMAT/ICAP_XFERMECH 决定，清掉 DTO 默认 jpg，避免旧默认值泄漏到 task。
    scan_request.output_format.clear();
    const std::string top_output_path = GetOptionalStringField(request.params, "output_path");
    const std::string top_output_dir = GetOptionalStringField(request.params, "output_dir");
    if (!top_output_path.empty()) {
        std::string output_path_error;
        if (!ApplyTwainOutputPathHint(top_output_path, "output_path", &scan_request, &output_path_error)) {
            return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, output_path_error);
        }
    }
    if (!top_output_dir.empty()) {
        std::string normalized_output_dir;
        std::string output_dir_error;
        if (!ValidateTwainOutputDirectoryPath(top_output_dir, "output_dir", &normalized_output_dir, &output_dir_error)) {
            return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, output_dir_error);
        }
        scan_request.output_dir = normalized_output_dir;
    }
    scan_request.export_type = NormalizeExportType(GetOptionalStringField(request.params, "export_type"));
    const Json output = GetOptionalObjectField(request.params, "output");
    if (!output.empty()) {
        const std::string output_type = GetOptionalStringField(output, "type");
        const std::string output_path = GetOptionalStringField(output, "path");
        const std::string output_dir = GetOptionalStringField(output, "dir");
        const std::string export_type = GetOptionalStringField(output, "export_type");
        if (!output_type.empty()) scan_request.output_type = output_type;
        if (!output_path.empty()) {
            std::string output_path_error;
            if (!ApplyTwainOutputPathHint(output_path, "output.path", &scan_request, &output_path_error)) {
                return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, output_path_error);
            }
        }
        if (!output_dir.empty()) {
            std::string normalized_output_dir;
            std::string output_dir_error;
            if (!ValidateTwainOutputDirectoryPath(output_dir, "output.dir", &normalized_output_dir, &output_dir_error)) {
                return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, output_dir_error);
            }
            scan_request.output_dir = normalized_output_dir;
        }
        if (!export_type.empty()) scan_request.export_type = NormalizeExportType(export_type);
    }
    if (scan_request.output_type.empty()) {
        scan_request.output_type = "images";
    }
    scan_request.output_type = NormalizeImageFormat(scan_request.output_type);
    if (!IsTwainOutputType(scan_request.output_type)) {
        return BuildWsResponse(request.request_id,
                               SdkStatusCode::InvalidParams,
                               "TWAIN output type must be images, pdf, ofd, or tiff");
    }
    if (!scan_request.output_dir.empty()) {
        std::string normalized_output_dir;
        std::string output_dir_error;
        if (!EnsureTwainOutputDirectoryReady(scan_request.output_dir, &normalized_output_dir, &output_dir_error)) {
            return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, output_dir_error);
        }
        scan_request.output_dir = normalized_output_dir;
    }
    if (scan_request.export_type.empty()) {
        scan_request.export_type = "multi-page";
    }
    if (!IsTwainExportType(scan_request.export_type)) {
        return BuildWsResponse(request.request_id,
                               SdkStatusCode::InvalidParams,
                               "TWAIN export_type must be multi-page or single-page");
    }
    // output.type 是 command 层协议语义，先在这里收口；驱动层格式/传输方式统一由 TWAIN capability 决定。
    if (scan_request.output_type == "images") {
        scan_request.export_type = "single-page";
    }
    // 传给 provider 的 output_format 仅表示 TWAIN 页传输格式，不承载 PDF/OFD/TIFF 这类后处理目标。
    scan_request.output_format.clear();
    if (scan_request.session_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "session_id required");
    }
    SdkTwainScanResult result = twain_facade_.Scan(scan_request);
    if (!result.task_id.empty()) {
        FinalizeTwainScanTask(&result.task);
        std::lock_guard<std::mutex> lock(twain_tasks_mu_);
        twain_tasks_[result.task_id] = result.task;
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"accepted", result.accepted},
                                {"task_id", result.task_id},
                                {"task", BuildTwainScanTaskJson(result.task)},
                                {"provider", provider_names_.value("twain", "")}});
}

Json CommandApplicationService::HandleTwainScanGet(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkTwainScanGetRequest get_request;
    get_request.task_id = GetOptionalStringField(request.params, "task_id");
    if (get_request.task_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "task_id required");
    }
    SdkTwainScanTask cached_terminal_task;
    bool has_cached_terminal_task = false;
    {
        std::lock_guard<std::mutex> lock(twain_tasks_mu_);
        std::map<std::string, SdkTwainScanTask>::iterator it = twain_tasks_.find(get_request.task_id);
        // bridge/helper 扫描的完成态产生在独立进程内；pending 缓存必须继续下探 provider，
        // 否则 demo 轮询会一直拿到主进程里的旧 running 快照。
        if (it != twain_tasks_.end() && IsTwainTaskTerminal(it->second)) {
            cached_terminal_task = it->second;
            has_cached_terminal_task = true;
        }
    }
    if (has_cached_terminal_task) {
        FinalizeTwainScanTask(&cached_terminal_task);
        {
            std::lock_guard<std::mutex> lock(twain_tasks_mu_);
            twain_tasks_[get_request.task_id] = cached_terminal_task;
        }
        return BuildWsResponse(request.request_id,
                               SdkStatusCode::Ok,
                               "ok",
                               Json{{"task_id", get_request.task_id},
                                    {"accepted", true},
                                    {"task", BuildTwainScanTaskJson(cached_terminal_task)},
                                    {"provider", provider_names_.value("twain", "")}});
    }
    SdkTwainScanResult result = twain_facade_.GetScan(get_request);
    FinalizeTwainScanTask(&result.task);
    if (!result.task_id.empty()) {
        std::lock_guard<std::mutex> lock(twain_tasks_mu_);
        twain_tasks_[result.task_id] = result.task;
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           Json{{"accepted", result.accepted},
                                {"task_id", result.task_id},
                                {"task", BuildTwainScanTaskJson(result.task)},
                                {"provider", provider_names_.value("twain", "")}});
}

Json CommandApplicationService::HandleTwainScanCancel(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkTwainScanCancelRequest cancel_request;
    cancel_request.task_id = GetOptionalStringField(request.params, "task_id");
    if (cancel_request.task_id.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "task_id required");
    }
    const SdkTwainScanResult result = twain_facade_.CancelScan(cancel_request);
    {
        std::lock_guard<std::mutex> lock(twain_tasks_mu_);
        std::map<std::string, SdkTwainScanTask>::iterator it = twain_tasks_.find(cancel_request.task_id);
        if (it != twain_tasks_.end()) {
            it->second.message = "cancel requested";
            it->second.cancel_requested = true;
        }
    }
    return BuildWsResponse(request.request_id,
                           result.code,
                           result.message,
                           BuildTwainScanCancelAckJson(result, provider_names_.value("twain", "")));
}

Json CommandApplicationService::HandleStorageCleanupTemp(const std::string& connection_id, const Request& request) {
    // 清理属于运行时维护消息，只要求有效绑定会话，不校验业务 capability，也不消耗额度。
    const AuthorizationService::SessionResult session_result = authorization_service_.RequireSession(connection_id);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }

    // 清理不等待正在写盘的命令；普通写入命令仍保持原有阻塞语义。
    std::unique_lock<std::recursive_mutex> storage_lifecycle_lock(storage_lifecycle_mu_, std::try_to_lock);
    if (!storage_lifecycle_lock.owns_lock()) {
        return BuildWsResponse(request.request_id,
                               SdkStatusCode::StorageBusy,
                               "temporary storage is busy");
    }

    SdkStorageActiveTasks active;
    active.capture = capture_task_service_.ActiveTaskCount();
    active.image_enhance = image_enhance_task_service_.ActiveTaskCount();
    active.ocr = providers_.online_ai_provider ? providers_.online_ai_provider->ActiveTaskCount() : 0;
    {
        std::lock_guard<std::mutex> lock(sane_tasks_mu_);
        for (std::map<std::string, SdkSaneScanTask>::const_iterator it = sane_tasks_.begin(); it != sane_tasks_.end(); ++it) {
            if (IsSaneTaskActive(it->second)) {
                ++active.sane;
            }
        }
    }
    {
        std::lock_guard<std::mutex> lock(twain_tasks_mu_);
        for (std::map<std::string, SdkTwainScanTask>::const_iterator it = twain_tasks_.begin(); it != twain_tasks_.end(); ++it) {
            if (IsTwainTaskActiveForStorage(it->second)) {
                ++active.twain;
            }
        }
    }
    const Json active_json = Json{{"capture", active.capture},
                                  {"image_enhance", active.image_enhance},
                                  {"ocr", active.ocr},
                                  {"sane", active.sane},
                                  {"twain", active.twain}};
    if (active.Total() != 0) {
        // 全局清理不等待、不取消任务；发现任一活跃任务立即返回 busy。
        return BuildWsResponse(request.request_id,
                               SdkStatusCode::StorageBusy,
                               "temporary storage is busy",
                               Json{{"active", active_json}});
    }

    SdkStorageCleanupRequest cleanup_request;
    cleanup_request.work_dir = GetSdkOpenWorkDir();
    // private 层会再次检查真实 OCR/TWAIN 任务，防止仅依赖 Open 层缓存造成误删。
    SdkStorageCleanupResult result = storage_facade_.CleanupTemp(cleanup_request);
    if (!IsOkStatusCode(result.code)) {
        const Json private_active = Json{{"capture", active.capture},
                                         {"image_enhance", active.image_enhance},
                                         {"ocr", result.active.ocr},
                                         {"sane", result.active.sane},
                                         {"twain", result.active.twain}};
        return BuildWsResponse(request.request_id,
                               result.code,
                               result.message,
                               Json{{"active", private_active}});
    }

    // TWAIN 同一任务在 Open/private 两层均有快照，因此总数以 Open 快照为准，不重复累计 private TWAIN 数量。
    std::size_t cleared = result.cleared_ocr_task_count;
    cleared += capture_task_service_.ClearFinishedTasks();
    cleared += image_enhance_task_service_.ClearFinishedTasks();
    {
        std::lock_guard<std::mutex> lock(online_ai_tasks_mu_);
        cleared += online_ai_task_connections_.size();
        online_ai_task_connections_.clear();
    }
    {
        std::lock_guard<std::mutex> lock(image_assets_mu_);
        // 资产索引是任务附属状态，只清空引用，不重复增加 cleared_task_count。
        image_assets_by_task_.clear();
        image_asset_connection_by_task_.clear();
    }
    {
        std::lock_guard<std::mutex> lock(sane_tasks_mu_);
        cleared += sane_tasks_.size();
        sane_tasks_.clear();
        sane_pipelines_by_task_.clear();
        sane_online_api_keys_by_task_.clear();
        sane_online_base_urls_by_task_.clear();
        sane_online_request_prefixes_by_task_.clear();
        sane_online_regions_by_task_.clear();
    }
    {
        std::lock_guard<std::mutex> lock(twain_tasks_mu_);
        cleared += twain_tasks_.size();
        twain_tasks_.clear();
    }
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"capture_removed", result.capture_removed},
                                {"tasks_removed", result.tasks_removed},
                                {"cleared_task_count", cleared}});
}

Json CommandApplicationService::HandleFileConvert(const std::string& connection_id, const Request& request) {
    const AuthorizationService::SessionResult session_result = RequireCapability(connection_id, request.method);
    if (!IsOkStatusCode(session_result.code)) {
        return BuildWsResponse(request.request_id, session_result.code, session_result.message);
    }
    SdkFileConvertRequest convert_request;
    bool export_type_set = false;
    const Json source_json = GetOptionalObjectField(request.params, "source");
    const Json target_json = GetOptionalObjectField(request.params, "target");
    const Json options_json = GetOptionalObjectField(request.params, "options");

    convert_request.input_upload_id = GetOptionalStringField(request.params, "input_upload_id");
    convert_request.input_upload_ids = GetOptionalStringArrayField(request.params, "input_upload_ids");
    convert_request.input_path = GetOptionalStringField(request.params, "input_path");
    convert_request.input_paths = GetOptionalStringArrayField(request.params, "input_paths");
    convert_request.output_path = GetOptionalStringField(request.params, "output_path");
    convert_request.output_dir = GetOptionalStringAnyField(request.params, {"output_dir", "target_dir"}, "");
    convert_request.output_format = NormalizeImageFormat(GetOptionalStringField(request.params, "output_format"));
    const std::string flat_export_type = GetOptionalStringAnyField(request.params, {"export_type", "exportType"}, "");
    if (!flat_export_type.empty()) {
        convert_request.export_type = NormalizeExportType(flat_export_type);
        export_type_set = true;
    }
    const std::string flat_pages = GetOptionalStringField(request.params, "pages");
    if (!flat_pages.empty()) {
        convert_request.pages = flat_pages;
    }

    if (!source_json.empty()) {
        convert_request.source_type = NormalizeImageFormat(GetOptionalStringField(source_json, "type"));
        convert_request.source_format = NormalizeImageFormat(GetOptionalStringField(source_json, "format"));
        if (!GetOptionalStringField(source_json, "input_upload_id").empty()) {
            convert_request.input_upload_id = GetOptionalStringField(source_json, "input_upload_id");
        }
        const std::vector<std::string> upload_ids = GetOptionalStringArrayField(source_json, "input_upload_ids");
        if (!upload_ids.empty()) {
            convert_request.input_upload_ids = upload_ids;
        }
        if (!GetOptionalStringField(source_json, "input_path").empty()) {
            convert_request.input_path = GetOptionalStringField(source_json, "input_path");
        }
        const std::vector<std::string> input_paths = GetOptionalStringArrayField(source_json, "input_paths");
        if (!input_paths.empty()) {
            convert_request.input_paths = input_paths;
        }
        const std::string source_pages = GetOptionalStringField(source_json, "pages");
        if (!source_pages.empty()) {
            convert_request.pages = source_pages;
        }
    }
    if (convert_request.source_type.empty()) {
        convert_request.source_type = "image";
    }

    if (!target_json.empty()) {
        convert_request.target_type = NormalizeImageFormat(GetOptionalStringField(target_json, "type"));
        if (!GetOptionalStringField(target_json, "path").empty()) {
            convert_request.output_path = GetOptionalStringField(target_json, "path");
        }
        if (!GetOptionalStringField(target_json, "dir").empty()) {
            convert_request.output_dir = GetOptionalStringField(target_json, "dir");
        }
    }
    if (!options_json.empty()) {
        const std::string export_type = GetOptionalStringField(options_json, "export_type");
        if (!export_type.empty()) {
            convert_request.export_type = NormalizeExportType(export_type);
            export_type_set = true;
        }
        convert_request.quality = GetOptionalIntField(options_json, "quality", convert_request.quality);
        convert_request.render_dpi = GetOptionalIntField(options_json, "render_dpi", convert_request.render_dpi);
        const std::string option_pages = GetOptionalStringField(options_json, "pages");
        if (!option_pages.empty()) {
            convert_request.pages = option_pages;
        }
        const std::string tiff_color = GetOptionalStringField(options_json, "tiff_color");
        if (!tiff_color.empty()) {
            convert_request.tiff_color = NormalizeLower(tiff_color);
        }
        const std::string tiff_compression = GetOptionalStringField(options_json, "tiff_compression");
        if (!tiff_compression.empty()) {
            convert_request.tiff_compression = NormalizeLower(tiff_compression);
        }
    }

    if (convert_request.output_format.empty() && !convert_request.target_type.empty()) {
        convert_request.output_format = convert_request.target_type;
    }
    if (convert_request.output_format.empty() && !convert_request.output_path.empty()) {
        convert_request.output_format = NormalizeImageFormat(InferOutputFormatFromPath(convert_request.output_path));
    }
    convert_request.target_type = convert_request.output_format;

    if (!export_type_set) {
        convert_request.export_type = DefaultExportTypeForFileConvert(convert_request.output_format);
    }
    if (convert_request.export_type != "multi-page" && convert_request.export_type != "single-page") {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "export_type must be multi-page or single-page");
    }
    if (convert_request.output_format.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "target.type, output_format, or output_path required");
    }
    if (!IsFileConvertFormat(convert_request.output_format)) {
        return BuildWsResponse(request.request_id,
                               SdkStatusCode::UnsupportedMethod,
                               "unsupported output format: " + convert_request.output_format);
    }
    const SdkAccountType required_tier = RequiredTierForFileConvert(convert_request);
    const AuthorizationService::SessionResult entitlement_result =
        RequireFeatureEntitlement(connection_id, request.method, request.method, required_tier, request.request_id);
    if (!IsOkStatusCode(entitlement_result.code)) {
        return BuildWsResponse(request.request_id, entitlement_result.code, entitlement_result.message);
    }

    std::string image_task_id = convert_request.input_upload_id;
    if (image_task_id.empty()) {
        image_task_id = NextImageTaskId();
    }
    if (!convert_request.input_upload_id.empty()) {
        if (std::find(convert_request.input_upload_ids.begin(),
                      convert_request.input_upload_ids.end(),
                      convert_request.input_upload_id) == convert_request.input_upload_ids.end()) {
            convert_request.input_upload_ids.insert(convert_request.input_upload_ids.begin(), convert_request.input_upload_id);
        }
    }
    for (std::vector<std::string>::const_iterator it = convert_request.input_upload_ids.begin();
         it != convert_request.input_upload_ids.end();
         ++it) {
        AssetAccessResult input_asset = ResolveImageAsset(connection_id, *it, "asset-original");
        if (!IsOkStatusCode(input_asset.code)) {
            return BuildWsResponse(request.request_id, input_asset.code, input_asset.message);
        }
        convert_request.input_paths.push_back(input_asset.asset.path);
    }

    if (!source_json.empty() || request.params.find("base64") != request.params.end()) {
        const std::string base64_payload =
            !GetOptionalStringField(source_json, "base64").empty()
                ? GetOptionalStringField(source_json, "base64")
                : GetOptionalStringField(request.params, "base64");
        if (!base64_payload.empty()) {
            std::string decoded;
            if (!DecodeBase64ImagePayload(base64_payload, &decoded)) {
                return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "invalid base64 image");
            }
            const std::string input_dir = GetSdkOpenTaskAssetDir("file", image_task_id, "input");
            if (!EnsureDirectoryRecursive(input_dir)) {
                return BuildWsResponse(request.request_id, SdkStatusCode::InternalError, "failed to create file convert input directory");
            }
            const std::string base64_input_path = JoinPath(input_dir, "base64." + DataUrlImageExtension(base64_payload));
            if (!WriteBinaryFile(base64_input_path, decoded)) {
                return BuildWsResponse(request.request_id, SdkStatusCode::InternalError, "failed to write base64 image");
            }
            convert_request.source_type = "base64";
            convert_request.input_paths.push_back(base64_input_path);
        }
    }

    if (!convert_request.input_path.empty() &&
        std::find(convert_request.input_paths.begin(), convert_request.input_paths.end(), convert_request.input_path) == convert_request.input_paths.end()) {
        convert_request.input_paths.insert(convert_request.input_paths.begin(), convert_request.input_path);
    }
    if (convert_request.input_paths.empty()) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "input_path, input_paths, input_upload_id, input_upload_ids, or source.base64 required");
    }
    convert_request.input_path = convert_request.input_paths.front();

    if (convert_request.source_format.empty()) {
        convert_request.source_format = IsFileConvertDocumentSourceFormat(convert_request.source_type)
                                            ? convert_request.source_type
                                            : NormalizeImageFormat(ExtensionFromFilename(convert_request.input_path));
    }
    if (IsFileConvertDocumentSourceFormat(convert_request.source_format) &&
        IsFileConvertImageSourceType(convert_request.source_type) &&
        convert_request.input_upload_ids.empty() &&
        convert_request.input_upload_id.empty()) {
        convert_request.source_type = convert_request.source_format;
    }

    if (!IsFileConvertSourceType(convert_request.source_type)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "source.type must be image, images, base64, pdf, ofd, or tiff");
    }
    if (IsFileConvertDocumentSourceFormat(convert_request.source_type) && convert_request.input_paths.size() > 1) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "pdf, ofd, and tiff document sources accept one input file");
    }

    for (std::vector<std::string>::const_iterator it = convert_request.input_paths.begin();
         it != convert_request.input_paths.end();
         ++it) {
        if (!FileExists(*it)) {
            return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "input file does not exist: " + *it);
        }
        const std::string input_extension = NormalizeImageFormat(ExtensionFromFilename(*it));
        if (IsFileConvertImageSourceType(convert_request.source_type)) {
            if (!IsSupportedImageExtension(input_extension)) {
                return BuildWsResponse(request.request_id, SdkStatusCode::UnsupportedMethod, "unsupported image input format: " + input_extension);
            }
        } else if (input_extension != convert_request.source_type) {
            return BuildWsResponse(request.request_id,
                                   SdkStatusCode::UnsupportedMethod,
                                   "source.type does not match input extension: " + input_extension);
        }
    }
    if ((convert_request.output_format == "jpg" || convert_request.output_format == "png") &&
        convert_request.export_type == "multi-page") {
        return BuildWsResponse(request.request_id, SdkStatusCode::InvalidParams, "jpg and png targets only support export_type=single-page");
    }
    if (convert_request.output_dir.empty()) {
        convert_request.output_dir = GetSdkOpenTaskAssetDir("file", image_task_id, "assets");
    }
    if (!EnsureDirectoryRecursive(convert_request.output_dir)) {
        return BuildWsResponse(request.request_id, SdkStatusCode::InternalError, "failed to create file convert output directory");
    }
    if (convert_request.output_path.empty() && convert_request.export_type == "multi-page") {
        convert_request.output_path =
            JoinPath(convert_request.output_dir,
                          "converted." + ExtensionForFileConvertFormat(convert_request.output_format));
    }

    const bool use_graphic_convert =
        IsFileConvertImageSourceType(convert_request.source_type) &&
        convert_request.input_paths.size() == 1 &&
        IsGraphicConvertFormat(convert_request.output_format) &&
        convert_request.export_type == "single-page";
    if (use_graphic_convert) {
        if (convert_request.output_path.empty()) {
            convert_request.output_path =
                JoinPath(convert_request.output_dir, "converted." + ExtensionForImageFormat(convert_request.output_format));
        }

        SdkFormatConvertRequest format_request;
        format_request.input_path = convert_request.input_path;
        format_request.output_path = convert_request.output_path;
        format_request.output_format = convert_request.output_format;
        format_request.quality = convert_request.quality;
        const SdkFormatConvertResult result = graphic_facade_.ConvertImageFormat(format_request);
        if (!IsOkStatusCode(result.code)) {
            return BuildWsResponse(request.request_id, result.code, result.message);
        }
        const std::string final_path = result.output_path.empty() ? convert_request.output_path : result.output_path;

        SdkCaptureAsset asset;
        asset.asset_id = "asset-converted";
        asset.kind = "converted";
        asset.path = final_path;
        asset.content_type = ContentTypeForImageExtension(ExtensionForImageFormat(convert_request.output_format));
        asset.size = FileSize(final_path);
        asset = AttachImageAssetUrls(image_task_id, asset);
        RegisterImageAsset(connection_id, image_task_id, asset);

        return BuildWsResponse(request.request_id,
                               SdkStatusCode::Ok,
                               "ok",
                               Json{{"task_id", image_task_id},
                                    {"input_upload_id", convert_request.input_upload_id},
                                    {"input_upload_ids", convert_request.input_upload_ids},
                                    {"input_path", convert_request.input_path},
                                    {"input_paths", convert_request.input_paths},
                                    {"output_path", final_path},
                                    {"output_paths", Json::array({final_path})},
                                    {"output_format", convert_request.output_format},
                                    {"export_type", convert_request.export_type},
                                    {"source_format", convert_request.source_format},
                                    {"source_page_count", 1},
                                    {"selected_page_count", 1},
                                    {"accepted", 1},
                                    {"converted", result.converted ? 1 : 0},
                                    {"asset", BuildAssetJson(asset)},
                                    {"assets", Json::array({BuildAssetJson(asset)})},
                                    {"outputs", Json::array({Json{{"path", final_path},
                                                                  {"format", convert_request.output_format},
                                                                  {"asset", BuildAssetJson(asset)}}})},
                                    {"provider", ProviderNameOrEmpty(provider_names_, "graphic")}});
    }

    const SdkFileConvertResult result = ofd_facade_.Convert(convert_request);
    if (!IsOkStatusCode(result.code)) {
        return BuildWsResponse(request.request_id, result.code, result.message);
    }
    std::vector<std::string> output_paths = result.output_paths;
    if (output_paths.empty() && !result.output_path.empty()) {
        output_paths.push_back(result.output_path);
    }
    if (output_paths.empty() && !convert_request.output_path.empty()) {
        output_paths.push_back(convert_request.output_path);
    }
    Json output_paths_json = Json::array();
    Json assets_json = Json::array();
    Json outputs_json = Json::array();
    for (std::size_t i = 0; i < output_paths.size(); ++i) {
        output_paths_json.push_back(output_paths[i]);
        SdkCaptureAsset asset;
        std::ostringstream asset_id;
        asset_id << "asset-converted";
        if (output_paths.size() > 1) {
            asset_id << "-" << std::setw(3) << std::setfill('0') << (i + 1);
        }
        asset.asset_id = asset_id.str();
        asset.kind = "converted";
        asset.path = output_paths[i];
        asset.content_type = ContentTypeForFileConvertFormat(convert_request.output_format);
        asset.size = FileSize(output_paths[i]);
        asset = AttachImageAssetUrls(image_task_id, asset);
        RegisterImageAsset(connection_id, image_task_id, asset);
        const Json asset_json = BuildAssetJson(asset);
        assets_json.push_back(asset_json);
        outputs_json.push_back(Json{{"path", output_paths[i]},
                                    {"format", convert_request.output_format},
                                    {"asset", asset_json}});
    }
    const std::string final_output_path =
        !result.output_path.empty() ? result.output_path : (!output_paths.empty() ? output_paths.front() : convert_request.output_path);
    return BuildWsResponse(request.request_id,
                           SdkStatusCode::Ok,
                           "ok",
                           Json{{"input_path", convert_request.input_path},
                                {"input_paths", convert_request.input_paths},
                                {"output_path", final_output_path},
                                {"output_paths", output_paths_json},
                                {"output_format", convert_request.output_format},
                                {"export_type", convert_request.export_type},
                                {"source_format", result.source_format.empty() ? convert_request.source_format : result.source_format},
                                {"source_page_count", result.source_page_count},
                                {"selected_page_count", result.selected_page_count},
                                {"accepted", result.accepted},
                                {"converted", result.converted},
                                {"asset", assets_json.empty() ? Json::object() : assets_json.front()},
                                {"assets", assets_json},
                                {"outputs", outputs_json},
                                {"provider", ProviderNameOrEmpty(provider_names_, "ofd")}});
}

AuthorizationService::SessionResult CommandApplicationService::RequireCapability(const std::string& connection_id,
                                                                                 const std::string& capability) const {
    AuthorizationService::SessionResult result = authorization_service_.RequireCapability(connection_id, capability);
    if (IsOkStatusCode(result.code) || (capability != "image.process_page" && capability != "image.apply_color_mode")) {
        return result;
    }
    return authorization_service_.RequireCapability(connection_id, "image.process");
}

AuthorizationService::SessionResult CommandApplicationService::ConsumeQuota(const std::string& connection_id,
                                                                            const std::string& capability,
                                                                            const std::string& request_id,
                                                                            int units) {
    AuthorizationService::SessionResult result =
        authorization_service_.ConsumeQuota(connection_id, capability, request_id, units);
    if (IsOkStatusCode(result.code) || (capability != "image.process_page" && capability != "image.apply_color_mode")) {
        return result;
    }
    return authorization_service_.ConsumeQuota(connection_id, "image.process", request_id, units);
}

AuthorizationService::SessionResult CommandApplicationService::RequireFeatureEntitlement(
    const std::string& connection_id,
    const std::string& method,
    const std::string& feature,
    SdkAccountType required_account_type,
    const std::string& request_id) {
    AuthorizationService::SessionResult result = authorization_service_.RequireSession(connection_id);
    if (!IsOkStatusCode(result.code)) {
        return result;
    }
    const EntitlementCheckResult check =
        CheckFeatureEntitlement(result.auth_context, feature, required_account_type);
    if (!IsOkStatusCode(check.code)) {
        result.code = check.code;
        result.message = check.message;
        return result;
    }
    if (!check.requires_trial_quota) {
        return result;
    }
    return ConsumeQuota(connection_id, TrialQuotaCapabilityFor(method, required_account_type), request_id);
}

Json CommandApplicationService::BuildSessionJson(const AuthorizationService::SessionResult& session_result) const {
    return Json{
        {"session_token", session_result.session_token},
        {"expires_in", session_result.expires_in},
        {"auth_context", BuildAuthContextJson(session_result.auth_context)},
    };
}

Json CommandApplicationService::BuildAdminSessionJson(const AuthorizationService::SessionResult& session_result) const {
    const AuthContext& context = session_result.auth_context;
    Json capabilities = Json::array();
    for (std::vector<std::string>::const_iterator cap_it = context.capabilities.begin();
         cap_it != context.capabilities.end();
         ++cap_it) {
        capabilities.push_back(*cap_it);
    }
    Json quotas = Json::array();
    for (std::vector<AuthQuotaBucket>::const_iterator quota_it = context.quota_buckets.begin();
         quota_it != context.quota_buckets.end();
         ++quota_it) {
        quotas.push_back(Json{{"bucket", quota_it->bucket},
                              {"limit", quota_it->limit},
                              {"remaining", quota_it->remaining},
                              {"enforcement", quota_it->enforcement}});
    }

    const bool offline_mode = context.license_mode == "offline_api_key" || context.host_auth_mode == "offline";
    const bool activated = context.entitlement_state == "offline_unlocked" ||
                           context.entitlement_state == "active" ||
                           context.entitlement_state == "valid";
    return Json{
        {"connectionId", session_result.connection_id},
        {"apiKeyType", context.license_mode.empty() ? ApiKeyTypeFromToken(session_result.token) : context.license_mode},
        {"maskedToken", MaskSecret(session_result.token)},
        {"maskedSessionToken", MaskSecret(session_result.session_token)},
        {"licenseMode", context.license_mode},
        {"region", context.region},
        {"hostAuthMode", context.host_auth_mode},
        {"accountType", ToAccountTypeString(context.account_type)},
        {"accountTypeCode", context.account_type_code},
        {"licensedAccountType", ToAccountTypeString(context.licensed_account_type)},
        {"licensedAccountTypeCode", context.licensed_account_type_code},
        {"entitlementState", context.entitlement_state},
        {"commercialAuthorized", context.commercial_authorized},
        {"machineCode", context.machine_code},
        {"offlineActivationRequired", offline_mode && !activated},
        {"activationPayload", offline_mode && !activated ? context.machine_code : ""},
        {"createdAt", session_result.created_at},
        {"lastSeenAt", session_result.last_seen_at},
        {"expiresAt", context.expires_at},
        {"expiresIn", session_result.expires_in},
        {"capabilities", capabilities},
        {"capabilityCount", capabilities.size()},
        {"deviceScopeCount", context.device_scope.size()},
        {"quotaBuckets", quotas},
    };
}

Json CommandApplicationService::BuildAuthContextJson(const AuthContext& auth_context) const {
    SDK_OPEN_LOG_INFO("[command_application] build_auth_context begin valid={} account={} caps={} quotas={} device_scope={}",
                      auth_context.is_valid,
                      ToAccountTypeString(auth_context.account_type),
                      auth_context.capabilities.size(),
                      auth_context.quota_buckets.size(),
                      auth_context.device_scope.size());
    Json device_scope = Json::array();
    for (std::vector<SdkDeviceGrant>::const_iterator it = auth_context.device_scope.begin();
         it != auth_context.device_scope.end();
         ++it) {
        device_scope.push_back(Json{
            {"vid", it->vid},
            {"pid", it->pid},
        });
    }

    Json result = Json{
        {"is_valid", auth_context.is_valid},
        {"account_type", ToAccountTypeString(auth_context.account_type)},
        {"account_type_code", auth_context.account_type_code},
        {"licensed_account_type", ToAccountTypeString(auth_context.licensed_account_type)},
        {"licensed_account_type_code", auth_context.licensed_account_type_code},
        {"auth_scene", auth_context.auth_scene},
        {"license_mode", auth_context.license_mode},
        {"region", auth_context.region},
        {"host_auth_mode", auth_context.host_auth_mode},
        {"entitlement_state", auth_context.entitlement_state},
        {"commercial_authorized", auth_context.commercial_authorized},
        {"machine_code", auth_context.machine_code},
        {"device_scope", device_scope},
        {"expires_at", auth_context.expires_at},
        {"capability_count", auth_context.capabilities.size()},
        {"quota_bucket_count", auth_context.quota_buckets.size()},
    };
    SDK_OPEN_LOG_INFO("[command_application] build_auth_context end fields={}", result.size());
    return result;
}

int CommandApplicationService::ApplyCaptureOutputCapabilities(const AuthContext& auth_context,
                                                              SdkCaptureProfile* profile,
                                                              std::string* message) const {
    return device_facade_.ApplyCaptureOutputCapabilities(auth_context, profile, message);
}

Json CommandApplicationService::BuildDeviceJson(const SdkDeviceDescriptor& device, bool include_capture_output) const {
    Json resolutions = Json::array();
    for (std::vector<SdkVideoResolution>::const_iterator it = device.resolutions.begin();
         it != device.resolutions.end();
         ++it) {
        resolutions.push_back(Json{
            {"width", it->width},
            {"height", it->height},
            {"real_width", it->real_width},
            {"real_height", it->real_height},
            {"fps", it->fps},
            {"pixel_format", it->pixel_format},
            {"is_default", it->is_default},
        });
    }

    Json value = Json{
        {"device_id", device.device_id},
        {"model", device.model},
        {"display_name", device.display_name},
        {"vid", device.vid},
        {"pid", device.pid},
        {"status", device.status},
        {"authorized", device.authorized},
        {"supports_video", device.supports_video},
        {"features", Json{{"image_transfer_protocol", device.image_transfer_protocol},
                          {"true_color_mode", device.true_color_mode}}},
        {"resolutions", resolutions},
    };
    if (include_capture_output) {
        value["capture_output"] = BuildCaptureOutputCapabilitiesJson(device.capture_output);
    }
    return value;
}

const CommandApplicationService::MethodDescriptor* CommandApplicationService::FindMethod(const std::string& method) const {
    for (std::vector<MethodDescriptor>::const_iterator it = methods_.begin(); it != methods_.end(); ++it) {
        if (it->method == method) {
            return &(*it);
        }
    }
    return NULL;
}

void CommandApplicationService::RememberSaneWatchConnection(const std::string& connection_id) {
    if (connection_id.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(sane_watch_connections_mu_);
    sane_watch_connections_.insert(connection_id);
}

bool CommandApplicationService::ForgetSaneWatchConnection(const std::string& connection_id) {
    if (connection_id.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(sane_watch_connections_mu_);
    return sane_watch_connections_.erase(connection_id) > 0;
}

void CommandApplicationService::RememberTwainWatchConnection(const std::string& connection_id) {
    if (connection_id.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(twain_watch_connections_mu_);
    twain_watch_connections_.insert(connection_id);
}

bool CommandApplicationService::ForgetTwainWatchConnection(const std::string& connection_id) {
    if (connection_id.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(twain_watch_connections_mu_);
    return twain_watch_connections_.erase(connection_id) > 0;
}

void CommandApplicationService::RememberOpenedTwainSession(const std::string& connection_id, const std::string& session_id) {
    if (connection_id.empty() || session_id.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(opened_twain_sessions_mu_);
    opened_twain_sessions_by_connection_[connection_id].insert(session_id);
}

void CommandApplicationService::ForgetOpenedTwainSession(const std::string& connection_id, const std::string& session_id) {
    if (connection_id.empty() || session_id.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(opened_twain_sessions_mu_);
    std::map<std::string, std::set<std::string> >::iterator it =
        opened_twain_sessions_by_connection_.find(connection_id);
    if (it == opened_twain_sessions_by_connection_.end()) {
        return;
    }
    it->second.erase(session_id);
    if (it->second.empty()) {
        opened_twain_sessions_by_connection_.erase(it);
    }
}

std::vector<std::string> CommandApplicationService::ClearOpenedTwainSessions(const std::string& connection_id) {
    std::vector<std::string> sessions;
    std::lock_guard<std::mutex> lock(opened_twain_sessions_mu_);
    std::map<std::string, std::set<std::string> >::iterator it =
        opened_twain_sessions_by_connection_.find(connection_id);
    if (it == opened_twain_sessions_by_connection_.end()) {
        return sessions;
    }
    sessions.assign(it->second.begin(), it->second.end());
    opened_twain_sessions_by_connection_.erase(it);
    return sessions;
}

std::vector<std::string> CommandApplicationService::ClearAllOpenedTwainSessions() {
    std::set<std::string> unique_sessions;
    std::lock_guard<std::mutex> lock(opened_twain_sessions_mu_);
    for (std::map<std::string, std::set<std::string> >::const_iterator it = opened_twain_sessions_by_connection_.begin();
         it != opened_twain_sessions_by_connection_.end();
         ++it) {
        unique_sessions.insert(it->second.begin(), it->second.end());
    }
    opened_twain_sessions_by_connection_.clear();
    return std::vector<std::string>(unique_sessions.begin(), unique_sessions.end());
}

std::vector<std::string> CommandApplicationService::CancelActiveTwainTasksForSessions(const std::vector<std::string>& session_ids) {
    std::vector<std::string> task_ids;
    if (session_ids.empty()) {
        return task_ids;
    }
    const std::set<std::string> session_set(session_ids.begin(), session_ids.end());
    {
        std::lock_guard<std::mutex> lock(twain_tasks_mu_);
        for (std::map<std::string, SdkTwainScanTask>::const_iterator it = twain_tasks_.begin();
             it != twain_tasks_.end();
             ++it) {
            if (session_set.find(it->second.session_id) != session_set.end() &&
                !IsTwainTaskTerminal(it->second)) {
                task_ids.push_back(it->first);
            }
        }
    }
    for (std::vector<std::string>::const_iterator it = task_ids.begin(); it != task_ids.end(); ++it) {
        SdkTwainScanCancelRequest cancel_request;
        cancel_request.task_id = *it;
        const SdkTwainScanResult cancel_result = twain_facade_.CancelScan(cancel_request);
        SDK_OPEN_LOG_INFO("[command_application] cleanup twain.scan_cancel task={} code={} accepted={}",
                          cancel_request.task_id,
                          cancel_result.code,
                          cancel_result.accepted);
        if (!cancel_result.task_id.empty()) {
            std::lock_guard<std::mutex> lock(twain_tasks_mu_);
            twain_tasks_[cancel_result.task_id] = cancel_result.task;
        }
    }
    return task_ids;
}

void CommandApplicationService::WaitTwainTasksTerminal(const std::vector<std::string>& task_ids) {
    if (task_ids.empty()) {
        return;
    }
    // TWAIN cancel 在 provider 的 STA 线程内异步落地；关闭 Source 前短暂等待，避免 close 立即撞上 active scan。
    for (int attempt = 0; attempt < 20; ++attempt) {
        bool all_terminal = true;
        {
            std::lock_guard<std::mutex> lock(twain_tasks_mu_);
            for (std::vector<std::string>::const_iterator it = task_ids.begin(); it != task_ids.end(); ++it) {
                const std::map<std::string, SdkTwainScanTask>::const_iterator task_it = twain_tasks_.find(*it);
                if (task_it != twain_tasks_.end() && !IsTwainTaskTerminal(task_it->second)) {
                    all_terminal = false;
                    break;
                }
            }
        }
        if (all_terminal) {
            return;
        }
        for (std::vector<std::string>::const_iterator it = task_ids.begin(); it != task_ids.end(); ++it) {
            SdkTwainScanGetRequest get_request;
            get_request.task_id = *it;
            const SdkTwainScanResult get_result = twain_facade_.GetScan(get_request);
            if (!get_result.task_id.empty()) {
                std::lock_guard<std::mutex> lock(twain_tasks_mu_);
                twain_tasks_[get_result.task_id] = get_result.task;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

void CommandApplicationService::RememberCommandConnection(const std::string& connection_id) {
    if (connection_id.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(command_connections_mu_);
    command_connections_.insert(connection_id);
}

void CommandApplicationService::ForgetCommandConnection(const std::string& connection_id) {
    if (connection_id.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(command_connections_mu_);
    command_connections_.erase(connection_id);
}

std::vector<std::string> CommandApplicationService::ListCommandConnections() const {
    std::lock_guard<std::mutex> lock(command_connections_mu_);
    return std::vector<std::string>(command_connections_.begin(), command_connections_.end());
}

std::vector<std::string> CommandApplicationService::ClearCommandConnections() {
    std::lock_guard<std::mutex> lock(command_connections_mu_);
    std::vector<std::string> connections(command_connections_.begin(), command_connections_.end());
    command_connections_.clear();
    return connections;
}

void CommandApplicationService::RememberOpenedDevice(const std::string& connection_id, const std::string& device_id) {
    if (connection_id.empty() || device_id.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(opened_devices_mu_);
    opened_devices_by_connection_[connection_id].insert(device_id);
}

void CommandApplicationService::ForgetOpenedDevice(const std::string& connection_id, const std::string& device_id) {
    {
        std::lock_guard<std::mutex> lock(opened_devices_mu_);
        std::map<std::string, std::set<std::string> >::iterator it = opened_devices_by_connection_.find(connection_id);
        if (it == opened_devices_by_connection_.end()) {
            ForgetCaptureProfile(connection_id, device_id);
            return;
        }
        it->second.erase(device_id);
        if (it->second.empty()) {
            opened_devices_by_connection_.erase(it);
        }
    }
    ForgetCaptureProfile(connection_id, device_id);
}

std::vector<std::string> CommandApplicationService::ForgetOpenedDeviceFromAllConnections(const std::string& device_id) {
    std::vector<std::string> connections;
    if (device_id.empty()) {
        return connections;
    }

    std::lock_guard<std::mutex> lock(opened_devices_mu_);
    for (std::map<std::string, std::set<std::string> >::iterator it = opened_devices_by_connection_.begin();
         it != opened_devices_by_connection_.end();) {
        if (it->second.erase(device_id) > 0) {
            connections.push_back(it->first);
        }
        if (it->second.empty()) {
            it = opened_devices_by_connection_.erase(it);
        } else {
            ++it;
        }
    }
    return connections;
}

std::vector<std::string> CommandApplicationService::ClearOpenedDevices(const std::string& connection_id) {
    std::vector<std::string> devices;
    std::lock_guard<std::mutex> lock(opened_devices_mu_);
    std::map<std::string, std::set<std::string> >::iterator it = opened_devices_by_connection_.find(connection_id);
    if (it == opened_devices_by_connection_.end()) {
        return devices;
    }
    for (std::set<std::string>::const_iterator device_it = it->second.begin(); device_it != it->second.end(); ++device_it) {
        devices.push_back(*device_it);
    }
    opened_devices_by_connection_.erase(it);
    ClearCaptureProfiles(connection_id);
    return devices;
}

std::vector<std::string> CommandApplicationService::ClearAllOpenedDevices() {
    std::set<std::string> unique_devices;
    {
        std::lock_guard<std::mutex> lock(opened_devices_mu_);
        for (std::map<std::string, std::set<std::string> >::const_iterator it = opened_devices_by_connection_.begin();
             it != opened_devices_by_connection_.end();
             ++it) {
            unique_devices.insert(it->second.begin(), it->second.end());
        }
        opened_devices_by_connection_.clear();
    }
    {
        std::lock_guard<std::mutex> lock(capture_contexts_mu_);
        capture_contexts_by_connection_.clear();
    }
    return std::vector<std::string>(unique_devices.begin(), unique_devices.end());
}

void CommandApplicationService::RememberCaptureProfile(const std::string& connection_id,
                                                       const std::string& device_id,
                                                       const SdkCaptureProfile& profile) {
    if (connection_id.empty() || device_id.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(capture_contexts_mu_);
    CaptureRuntimeContext& context = capture_contexts_by_connection_[connection_id][device_id];
    context.profile = profile;
    context.has_profile = true;
}

void CommandApplicationService::RememberCapturePipeline(const std::string& connection_id,
                                                        const std::string& device_id,
                                                        const SdkImageEnhancePipeline& pipeline,
                                                        const std::string& online_api_key,
                                                        const std::string& online_base_url) {
    if (connection_id.empty() || device_id.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(capture_contexts_mu_);
    CaptureRuntimeContext& context = capture_contexts_by_connection_[connection_id][device_id];
    context.pipeline = pipeline;
    context.has_pipeline = !pipeline.steps.empty();
    context.online_api_key = context.has_pipeline ? online_api_key : "";
    context.online_base_url = context.has_pipeline ? online_base_url : "";
}

// 硬拍事件来自 provider 异步回调，没有当前请求参数；
// 因此使用最近一次 video.start/video.set_profile/capture.take 缓存的采集上下文。
bool CommandApplicationService::GetRememberedCaptureContext(const std::string& connection_id,
                                                            const std::string& device_id,
                                                            CaptureRuntimeContext* context) const {
    if (context == NULL || connection_id.empty() || device_id.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(capture_contexts_mu_);
    const std::map<std::string, std::map<std::string, CaptureRuntimeContext> >::const_iterator connection_it =
        capture_contexts_by_connection_.find(connection_id);
    if (connection_it == capture_contexts_by_connection_.end()) {
        return false;
    }
    const std::map<std::string, CaptureRuntimeContext>::const_iterator context_it = connection_it->second.find(device_id);
    if (context_it == connection_it->second.end()) {
        return false;
    }
    *context = context_it->second;
    return true;
}

// 设备关闭、视频停止或热拔出后必须清理采集上下文缓存，
// 避免后续同 connection 下误用旧设备的采集参数。
void CommandApplicationService::ForgetCaptureProfile(const std::string& connection_id, const std::string& device_id) {
    std::lock_guard<std::mutex> lock(capture_contexts_mu_);
    std::map<std::string, std::map<std::string, CaptureRuntimeContext> >::iterator connection_it =
        capture_contexts_by_connection_.find(connection_id);
    if (connection_it == capture_contexts_by_connection_.end()) {
        return;
    }
    connection_it->second.erase(device_id);
    if (connection_it->second.empty()) {
        capture_contexts_by_connection_.erase(connection_it);
    }
}

void CommandApplicationService::ClearCaptureProfiles(const std::string& connection_id) {
    std::lock_guard<std::mutex> lock(capture_contexts_mu_);
    capture_contexts_by_connection_.erase(connection_id);
}

} // namespace sdk
} // namespace editor
