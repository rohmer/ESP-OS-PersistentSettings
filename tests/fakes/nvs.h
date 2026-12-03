#pragma once
// SDK boundary only: production NvsStorage.cpp performs all naming, bounded
// reads and error mapping. The fake models committed namespaces plus handle-
// local pending writes, so close/reopen and commit failures are meaningful.
#include "esp_err.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <string>

using nvs_handle_t = std::uint32_t;
enum nvs_open_mode_t { NVS_READONLY, NVS_READWRITE };
namespace fake_nvs {
using Blobs = std::map<std::string, std::string>;
struct Handle { std::string name; Blobs pending; };
inline std::map<std::string, Blobs> committed;
inline std::map<nvs_handle_t, Handle> handles;
inline nvs_handle_t nextHandle{1};
inline bool initialized{}, readOnly{}, shortRead{};
inline unsigned opens{}, closes{}, queries{}, reads{}, sets{}, commits{};
inline esp_err_t openError{}, queryError{}, readError{}, setError{}, commitError{};
inline std::optional<std::size_t> tornWrite{};
inline std::string lastPartition, lastNamespace, lastKey;
inline void reset(bool init = true) {
    committed.clear(); handles.clear(); nextHandle = 1; initialized = init;
    readOnly = false; shortRead = false; opens = closes = queries = reads = sets = commits = 0;
    openError = queryError = readError = setError = commitError = ESP_OK;
    tornWrite.reset(); lastPartition.clear(); lastNamespace.clear(); lastKey.clear();
}
}
extern "C" inline esp_err_t nvs_open_from_partition(const char* partition, const char* name,
                                                     nvs_open_mode_t mode, nvs_handle_t* output) {
    ++fake_nvs::opens;
    if (!partition || !name || !output || mode != NVS_READWRITE) return ESP_ERR_INVALID_ARG;
    if (!fake_nvs::initialized) return ESP_ERR_NVS_NOT_INITIALIZED;
    if (fake_nvs::openError != ESP_OK) return fake_nvs::openError;
    if (fake_nvs::readOnly) return ESP_ERR_NOT_ALLOWED;
    fake_nvs::lastPartition = partition; fake_nvs::lastNamespace = name;
    const auto handle = fake_nvs::nextHandle++;
    fake_nvs::handles.emplace(handle, fake_nvs::Handle{std::string(partition) + ":" + name, {}});
    *output = handle;
    return ESP_OK;
}
extern "C" inline void nvs_close(nvs_handle_t handle) {
    if (fake_nvs::handles.erase(handle)) ++fake_nvs::closes;
}
extern "C" inline esp_err_t nvs_get_blob(nvs_handle_t handle, const char* key, void* output, std::size_t* length) {
    if (!key || !length) return ESP_ERR_INVALID_ARG;
    const auto found = fake_nvs::handles.find(handle);
    if (found == fake_nvs::handles.end()) return ESP_ERR_NVS_INVALID_HANDLE;
    if (output) { ++fake_nvs::reads; if (fake_nvs::readError != ESP_OK) return fake_nvs::readError; }
    else { ++fake_nvs::queries; if (fake_nvs::queryError != ESP_OK) return fake_nvs::queryError; }
    const std::string* value{};
    const auto pending = found->second.pending.find(key);
    if (pending != found->second.pending.end()) value = &pending->second;
    else {
        const auto name = fake_nvs::committed.find(found->second.name);
        if (name != fake_nvs::committed.end()) {
            const auto item = name->second.find(key);
            if (item != name->second.end()) value = &item->second;
        }
    }
    if (!value) return ESP_ERR_NVS_NOT_FOUND;
    if (!output) { *length = value->size(); return ESP_OK; }
    if (*length < value->size()) { *length = value->size(); return ESP_ERR_NVS_INVALID_LENGTH; }
    const auto copied = fake_nvs::shortRead && !value->empty() ? value->size() - 1 : value->size();
    if (copied) std::memcpy(output, value->data(), copied);
    *length = copied;
    return ESP_OK;
}
extern "C" inline esp_err_t nvs_set_blob(nvs_handle_t handle, const char* key, const void* input, std::size_t length) {
    ++fake_nvs::sets;
    const auto found = fake_nvs::handles.find(handle);
    if (found == fake_nvs::handles.end()) return ESP_ERR_NVS_INVALID_HANDLE;
    if (!key || (!input && length)) return ESP_ERR_INVALID_ARG;
    if (fake_nvs::readOnly) return ESP_ERR_NVS_READ_ONLY;
    if (fake_nvs::setError != ESP_OK) return fake_nvs::setError;
    fake_nvs::lastKey = key;
    const auto bytes = fake_nvs::tornWrite ? std::min(length, *fake_nvs::tornWrite) : length;
    found->second.pending[key] = std::string(static_cast<const char*>(input), bytes);
    return ESP_OK;
}
extern "C" inline esp_err_t nvs_commit(nvs_handle_t handle) {
    ++fake_nvs::commits;
    const auto found = fake_nvs::handles.find(handle);
    if (found == fake_nvs::handles.end()) return ESP_ERR_NVS_INVALID_HANDLE;
    if (fake_nvs::readOnly) return ESP_ERR_NVS_READ_ONLY;
    if (fake_nvs::commitError != ESP_OK) return fake_nvs::commitError;
    auto& destination = fake_nvs::committed[found->second.name];
    for (const auto& item : found->second.pending) destination[item.first] = item.second;
    found->second.pending.clear();
    return ESP_OK;
}
