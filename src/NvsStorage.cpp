#include "PersistentSettings.h"
#include <nvs.h>
#include <cstring>

namespace espos::persistent_settings {
namespace {
Result nvsResult(esp_err_t result) noexcept {
    if (result == ESP_OK)
        return Result::Ok;
    if (result == ESP_ERR_NO_MEM)
        return Result::NoMemory;
    if (result == ESP_ERR_INVALID_ARG)
        return Result::InvalidArgument;
#ifdef ESP_ERR_NVS_NOT_FOUND
    if (result == ESP_ERR_NVS_NOT_FOUND)
        return Result::Missing;
#endif
#ifdef ESP_ERR_NVS_TYPE_MISMATCH
    if (result == ESP_ERR_NVS_TYPE_MISMATCH)
        return Result::Corrupt;
#endif
#ifdef ESP_ERR_NVS_READ_ONLY
    if (result == ESP_ERR_NVS_READ_ONLY)
        return Result::ReadOnly;
#endif
#ifdef ESP_ERR_NOT_ALLOWED
    // ESP-IDF 6.1 uses the generic code when opening a read-only partition
    // with NVS_READWRITE, rather than the read-only-handle NVS-specific code.
    if (result == ESP_ERR_NOT_ALLOWED)
        return Result::ReadOnly;
#endif
#ifdef ESP_ERR_NVS_NOT_INITIALIZED
    if (result == ESP_ERR_NVS_NOT_INITIALIZED)
        return Result::NotReady;
#endif
#ifdef ESP_ERR_NVS_INVALID_HANDLE
    if (result == ESP_ERR_NVS_INVALID_HANDLE)
        return Result::NotReady;
#endif
#ifdef ESP_ERR_NVS_PART_NOT_FOUND
    if (result == ESP_ERR_NVS_PART_NOT_FOUND)
        return Result::NotReady;
#endif
#ifdef ESP_ERR_NVS_NOT_ENOUGH_SPACE
    if (result == ESP_ERR_NVS_NOT_ENOUGH_SPACE)
        return Result::NoSpace;
#endif
#ifdef ESP_ERR_NVS_NO_FREE_PAGES
    if (result == ESP_ERR_NVS_NO_FREE_PAGES)
        return Result::NoSpace;
#endif
#ifdef ESP_ERR_NVS_VALUE_TOO_LONG
    if (result == ESP_ERR_NVS_VALUE_TOO_LONG)
        return Result::LimitExceeded;
#endif
#ifdef ESP_ERR_NVS_INVALID_NAME
    if (result == ESP_ERR_NVS_INVALID_NAME)
        return Result::InvalidArgument;
#endif
#ifdef ESP_ERR_NVS_KEY_TOO_LONG
    if (result == ESP_ERR_NVS_KEY_TOO_LONG)
        return Result::InvalidArgument;
#endif
#ifdef ESP_ERR_NVS_NEW_VERSION_FOUND
    if (result == ESP_ERR_NVS_NEW_VERSION_FOUND)
        return Result::UnsupportedVersion;
#endif
    return Result::IoError;
}
bool portable(std::string_view name, std::size_t maximum) noexcept {
    if (name.empty() || name.size() > maximum)
        return false;
    for (char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
              c == '-'))
            return false;
    return true;
}
} // namespace
NvsStorage::NvsStorage(std::string_view nameSpace, std::string_view prefix,
                       std::string_view partition) noexcept {
    if (!portable(nameSpace, 15) || !portable(prefix, 14) || !portable(partition, 16)) {
        configuration_ = Result::InvalidArgument;
        return;
    }
    std::memcpy(nameSpace_, nameSpace.data(), nameSpace.size());
    std::memcpy(prefix_, prefix.data(), prefix.size());
    std::memcpy(partition_, partition.data(), partition.size());
}
NvsStorage::~NvsStorage() noexcept {
    close();
}
Result NvsStorage::open() noexcept {
    if (configuration_ != Result::Ok)
        return configuration_;
    if (opened_)
        return Result::Ok;
    static_assert(sizeof(nvs_handle_t) <= sizeof(handle_));
    nvs_handle_t handle{};
    const auto result = nvs_open_from_partition(partition_, nameSpace_, NVS_READWRITE, &handle);
    if (result != ESP_OK) {
        const auto mapped = nvsResult(result);
        return mapped == Result::Missing ? Result::NotReady : mapped;
    }
    handle_ = static_cast<std::uint32_t>(handle);
    opened_ = true;
    return Result::Ok;
}
void NvsStorage::close() noexcept {
    if (opened_)
        nvs_close(static_cast<nvs_handle_t>(handle_));
    opened_ = false;
    handle_ = 0;
}
Result NvsStorage::key(unsigned slot, char *output) const noexcept {
    if (configuration_ != Result::Ok)
        return configuration_;
    if (slot > 1)
        return Result::InvalidArgument;
    const auto length = std::strlen(prefix_);
    std::memcpy(output, prefix_, length);
    output[length] = static_cast<char>('0' + slot);
    output[length + 1] = '\0';
    return Result::Ok;
}
Result NvsStorage::read(unsigned slot, grasp::Buffer &output, std::size_t maximum) noexcept {
    if (maximum > 1048576)
        return Result::InvalidArgument;
    char name[16];
    auto result = key(slot, name);
    if (result != Result::Ok)
        return result;
    result = open();
    if (result != Result::Ok)
        return result;
    std::size_t length{};
    auto error = nvs_get_blob(static_cast<nvs_handle_t>(handle_), name, nullptr, &length);
    if (error != ESP_OK)
        return nvsResult(error);
    if (length > maximum)
        return Result::LimitExceeded;
    grasp::Buffer staged(length, grasp::Placement::PreferExternal);
    if (length && !staged.data())
        return Result::NoMemory;
    auto actual = length;
    error = nvs_get_blob(static_cast<nvs_handle_t>(handle_), name, staged.data(), &actual);
    if (error != ESP_OK)
        return nvsResult(error);
    if (actual != length)
        return Result::IoError;
    output = std::move(staged);
    return Result::Ok;
}
Result NvsStorage::write(unsigned slot, std::string_view bytes) noexcept {
    if (bytes.size() > 1048576)
        return Result::LimitExceeded;
    char name[16];
    auto result = key(slot, name);
    if (result != Result::Ok)
        return result;
    result = open();
    if (result != Result::Ok)
        return result;
    static constexpr char empty{};
    result = nvsResult(nvs_set_blob(static_cast<nvs_handle_t>(handle_), name,
                                    bytes.empty() ? &empty : bytes.data(), bytes.size()));
    return result == Result::Missing ? Result::IoError : result;
}
Result NvsStorage::sync(unsigned slot) noexcept {
    char name[16];
    auto result = key(slot, name);
    if (result != Result::Ok)
        return result;
    result = open();
    if (result != Result::Ok)
        return result;
    result = nvsResult(nvs_commit(static_cast<nvs_handle_t>(handle_)));
    return result == Result::Missing ? Result::IoError : result;
}
} // namespace espos::persistent_settings
