#pragma once
#include <grasp/Buffer.h>
#include <grasp/STL.h>
#include <atomic>
#include <concepts>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <type_traits>

namespace espos::fat { class Volume; }
#ifndef PERSISTENT_SETTINGS_HAS_FAT
#define PERSISTENT_SETTINGS_HAS_FAT 1
#endif
#ifndef PERSISTENT_SETTINGS_HAS_NVS
#define PERSISTENT_SETTINGS_HAS_NVS 1
#endif
namespace espos::persistent_settings {

enum class Result : std::uint8_t {
    Ok, Missing, NotFound, TypeMismatch, InvalidArgument, InvalidValue,
    OutOfRange, LimitExceeded, Corrupt, UnsupportedVersion, IoError,
    NoSpace, ReadOnly, NoMemory, NotReady, Busy
};
[[nodiscard]] const char* resultName(Result value) noexcept;
using String = grasp::String;
struct TimeOfDay { unsigned hour{}, minute{}, second{}; bool operator==(const TimeOfDay&) const = default; };
struct Date { int year{}; unsigned month{}, day{}; bool operator==(const Date&) const = default; };
struct Timestamp { std::int64_t milliseconds{}; bool operator==(const Timestamp&) const = default; };
struct Duration { std::int64_t milliseconds{}; bool operator==(const Duration&) const = default; };
struct Limits {
    std::size_t maxBytes{32768}, maxKeys{128}, maxKeyBytes{63}, maxStringBytes{4096};
    unsigned maxDepth{8};
};
enum class WriteMode : std::uint8_t { Durable, Deferred };
struct State { bool ready{}, dirty{}; std::uint64_t generation{}; std::size_t keyCount{}; };

// Borrowed backend. Store never owns this object. Slots are exactly 0 and 1.
// read() returns Missing for an absent slot and must leave output unchanged on
// failure. write() replaces/stages only the requested slot; sync() is the
// durability barrier. A failed/torn write may alter that slot. Adapter-owned
// SDK handles remain owned by the adapter between these operations.
class Storage {
public:
    virtual ~Storage() = default;
    [[nodiscard]] virtual Result read(unsigned slot, grasp::Buffer& output, std::size_t maxBytes) noexcept = 0;
    [[nodiscard]] virtual Result write(unsigned slot, std::string_view bytes) noexcept = 0;
    [[nodiscard]] virtual Result sync(unsigned slot) noexcept = 0;
};

// Volume must outlive this adapter and remain mounted throughout I/O. Its
// lifecycle and all other users of these two files must be externally serialized.
// relativeDirectory uses safe slash-separated 8.3 directory components. prefix
// is 1..6 ASCII letters/digits/underscore; files are <prefix>0.jsn and 1.jsn.
#if PERSISTENT_SETTINGS_HAS_FAT
class FatStorage final : public Storage {
public:
    FatStorage(const fat::Volume& volume, std::string_view relativeDirectory = {},
               std::string_view prefix = "prefs") noexcept;
    [[nodiscard]] Result ready() const noexcept;
    [[nodiscard]] Result read(unsigned slot, grasp::Buffer& output, std::size_t maxBytes) noexcept override;
    [[nodiscard]] Result write(unsigned slot, std::string_view bytes) noexcept override;
    [[nodiscard]] Result sync(unsigned slot) noexcept override;
private:
    const fat::Volume& volume_;
    char directory_[192]{};
    char prefix_[7]{};
    Result configuration_{Result::Ok};
    [[nodiscard]] Result path(unsigned slot, char* output, std::size_t capacity, bool createDirectories) noexcept;
};
#endif

#if PERSISTENT_SETTINGS_HAS_NVS
// The caller initializes the selected NVS partition; this adapter never formats,
// erases, or writes unrelated keys. Construction performs no allocation or SDK
// calls. open() is optional: read/write/sync open the handle lazily. The handle
// is owned and closed by this adapter; close it before deinitializing NVS.
// Namespace/partition/prefix use portable
// ASCII letters, digits, underscore or hyphen (lengths <=15/16/14 bytes).
class NvsStorage final : public Storage {
public:
    explicit NvsStorage(std::string_view nameSpace = "settings", std::string_view prefix = "prefs",
                        std::string_view partition = "nvs") noexcept;
    ~NvsStorage() noexcept override;
    NvsStorage(const NvsStorage&) = delete;
    NvsStorage& operator=(const NvsStorage&) = delete;
    [[nodiscard]] Result open() noexcept;
    void close() noexcept;
    [[nodiscard]] Result read(unsigned slot, grasp::Buffer& output, std::size_t maxBytes) noexcept override;
    [[nodiscard]] Result write(unsigned slot, std::string_view bytes) noexcept override;
    [[nodiscard]] Result sync(unsigned slot) noexcept override;
private:
    char nameSpace_[16]{}, prefix_[15]{}, partition_[17]{};
    std::uint32_t handle_{};
    bool opened_{};
    Result configuration_{Result::Ok};
    [[nodiscard]] Result key(unsigned slot, char* output) const noexcept;
};
#endif

// Task-context API. Each operation takes a nonblocking per-Store guard; reentry
// returns Busy. Not ISR-safe. Store/Storage lifetimes and independent Store
// objects sharing a backend need external synchronization. No public JSON types.
class Store {
public:
    explicit Store(Storage& storage, Limits limits = {}) noexcept;
    ~Store() noexcept;
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;
    Store(Store&&) = delete;
    Store& operator=(Store&&) = delete;
    // Missing means a new, ready, empty store (no files written). Corrupt,
    // unsupported or unreadable snapshots are never silently reset. reload()
    // discards deferred changes only on successful load (Ok or Missing). A failed
    // durable write keeps RAM unchanged, but a complete higher generation may
    // still be recovered later if bytes reached media before the reported
    // failure (including a readback allocation failure). Reload to reconcile.
    [[nodiscard]] Result open() noexcept;
    [[nodiscard]] Result reload() noexcept;
    [[nodiscard]] Result inspect(State& output) const noexcept;
    [[nodiscard]] Result commit() noexcept;
    [[nodiscard]] Result erase(std::string_view key, WriteMode mode = WriteMode::Durable) noexcept;
    [[nodiscard]] Result clear(WriteMode mode = WriteMode::Durable) noexcept;

    // Keys are nonempty UTF-8 without ASCII control/DEL characters. Spaces and
    // slashes are permitted: keys never become filenames. Signed and unsigned
    // integers are distinct types; numeric getters never coerce stored types.
    // A durable mutation commits all earlier deferred changes in the snapshot.
    [[nodiscard]] Result set(std::string_view key, std::int64_t value, WriteMode mode = WriteMode::Durable) noexcept;
    [[nodiscard]] Result set(std::string_view key, std::uint64_t value, WriteMode mode = WriteMode::Durable) noexcept;
    [[nodiscard]] Result set(std::string_view key, double value, WriteMode mode = WriteMode::Durable) noexcept;
    [[nodiscard]] Result set(std::string_view key, bool value, WriteMode mode = WriteMode::Durable) noexcept;
    [[nodiscard]] Result set(std::string_view key, std::string_view value, WriteMode mode = WriteMode::Durable) noexcept;
    [[nodiscard]] Result set(std::string_view key, const char* value, WriteMode mode = WriteMode::Durable) noexcept;
    [[nodiscard]] Result set(std::string_view key, const String& value, WriteMode mode = WriteMode::Durable) noexcept {
        return set(key, std::string_view(value.data(), value.size()), mode);
    }
    [[nodiscard]] Result set(std::string_view key, TimeOfDay value, WriteMode mode = WriteMode::Durable) noexcept;
    [[nodiscard]] Result set(std::string_view key, Date value, WriteMode mode = WriteMode::Durable) noexcept;
    [[nodiscard]] Result set(std::string_view key, Timestamp value, WriteMode mode = WriteMode::Durable) noexcept;
    [[nodiscard]] Result set(std::string_view key, Duration value, WriteMode mode = WriteMode::Durable) noexcept;
    template<std::integral T> requires (!std::same_as<T, bool>)
    [[nodiscard]] Result set(std::string_view key, T value, WriteMode mode = WriteMode::Durable) noexcept {
        static_assert(sizeof(T) <= sizeof(std::uint64_t));
        if constexpr (std::is_signed_v<T>) return set(key, static_cast<std::int64_t>(value), mode);
        else return set(key, static_cast<std::uint64_t>(value), mode);
    }

    [[nodiscard]] Result get(std::string_view key, std::int64_t& output) const noexcept;
    [[nodiscard]] Result get(std::string_view key, std::uint64_t& output) const noexcept;
    [[nodiscard]] Result get(std::string_view key, double& output) const noexcept;
    [[nodiscard]] Result get(std::string_view key, float& output) const noexcept {
        double value{};
        const auto result = get(key, value);
        if (result != Result::Ok) return result;
        const auto magnitude = std::fabs(value);
        if (!std::isfinite(value) || magnitude > std::numeric_limits<float>::max() ||
            (magnitude != 0 && magnitude < std::numeric_limits<float>::denorm_min())) return Result::OutOfRange;
        output = static_cast<float>(value);
        return Result::Ok;
    }
    [[nodiscard]] Result get(std::string_view key, bool& output) const noexcept;
    [[nodiscard]] Result get(std::string_view key, String& output) const noexcept;
    [[nodiscard]] Result get(std::string_view key, TimeOfDay& output) const noexcept;
    [[nodiscard]] Result get(std::string_view key, Date& output) const noexcept;
    [[nodiscard]] Result get(std::string_view key, Timestamp& output) const noexcept;
    [[nodiscard]] Result get(std::string_view key, Duration& output) const noexcept;
    template<std::integral T> requires (!std::same_as<T, bool>)
    [[nodiscard]] Result get(std::string_view key, T& output) const noexcept {
        static_assert(sizeof(T) <= sizeof(std::uint64_t));
        using Wide = std::conditional_t<std::is_signed_v<T>, std::int64_t, std::uint64_t>;
        Wide value{};
        const auto result = get(key, value);
        if (result != Result::Ok) return result;
        if (value < std::numeric_limits<T>::min() || value > std::numeric_limits<T>::max()) return Result::OutOfRange;
        output = static_cast<T>(value);
        return Result::Ok;
    }
    template<class T> requires (std::is_nothrow_copy_assignable_v<T>)
    [[nodiscard]] Result getOr(std::string_view key, T& output, const T& fallback) const noexcept {
        const auto result = get(key, output);
        if (result != Result::NotFound) return result;
        output = fallback;
        return Result::Ok;
    }
    [[nodiscard]] Result getOr(std::string_view key, String& output, std::string_view fallback) const noexcept;
private:
    struct Impl;
    Storage& storage_;
    Limits limits_;
    Impl* impl_{};
    mutable std::atomic_flag busy_ = ATOMIC_FLAG_INIT;
    [[nodiscard]] Result mutate(std::string_view key, unsigned kind, const void* value, WriteMode mode) noexcept;
    [[nodiscard]] Result retrieve(std::string_view key, unsigned kind, void* output) const noexcept;
};
} // namespace espos::persistent_settings
