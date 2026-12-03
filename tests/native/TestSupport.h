#pragma once
#include <PersistentSettings.h>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace test {
namespace ps = espos::persistent_settings;
using ps::Result;
inline std::size_t checks{};
inline void check(bool condition, std::string_view message) {
    ++checks;
    if (!condition) throw std::runtime_error(std::string(message));
}
inline void expect(Result actual, Result expected, std::string_view message) {
    ++checks;
    if (actual != expected) throw std::runtime_error(std::string(message) + ": expected " + ps::resultName(expected) + ", got " + ps::resultName(actual));
}
inline ps::State state(const ps::Store& store) {
    ps::State result{};
    expect(store.inspect(result), Result::Ok, "inspect state");
    return result;
}
inline std::string text(const ps::String& value) { return {value.data(), value.size()}; }

// Buffered media: write changes the volatile slot, sync makes it durable.
// crash() models loss of unsynchronized writes, rather than pretending a failed
// fsync guarantees the host's page cache has already disappeared.
struct MemoryStorage final : ps::Storage {
    std::array<std::optional<std::string>, 2> files{}, durable{};
    Result readFailure{Result::Ok}, writeFailure{Result::Ok}, syncFailure{Result::Ok};
    std::optional<unsigned> unreadableSlot{};
    std::size_t writeBudget{std::numeric_limits<std::size_t>::max()};
    unsigned reads{}, writes{}, syncs{}, lastWrite{};
    std::function<void()> onRead{}, onWrite{}, onSync{};

    Result read(unsigned slot, grasp::Buffer& output, std::size_t maximum) noexcept override {
        ++reads;
        if (slot > 1) return Result::InvalidArgument;
        if (onRead) onRead();
        if (readFailure != Result::Ok && (!unreadableSlot || *unreadableSlot == slot)) return readFailure;
        if (!files[slot]) return Result::Missing;
        if (files[slot]->size() > maximum) return Result::LimitExceeded;
        grasp::Buffer candidate(files[slot]->size(), grasp::Placement::PreferExternal);
        if (!files[slot]->empty() && candidate.empty()) return Result::NoMemory;
        if (!candidate.empty()) std::memcpy(candidate.data(), files[slot]->data(), candidate.size());
        output = std::move(candidate);
        return Result::Ok;
    }
    Result write(unsigned slot, std::string_view bytes) noexcept override {
        ++writes; lastWrite = slot;
        if (slot > 1) return Result::InvalidArgument;
        if (onWrite) onWrite();
        try {
            if (writeFailure != Result::Ok) return writeFailure;
            files[slot] = std::string(bytes.substr(0, std::min(writeBudget, bytes.size())));
            if (writeBudget < bytes.size()) return Result::IoError;
            return Result::Ok;
        } catch (...) { return Result::NoMemory; }
    }
    Result sync(unsigned slot) noexcept override {
        ++syncs;
        if (slot > 1) return Result::InvalidArgument;
        if (onSync) onSync();
        if (syncFailure != Result::Ok) return syncFailure;
        try { durable[slot] = files[slot]; return Result::Ok; }
        catch (...) { return Result::NoMemory; }
    }
    void crash() { files = durable; }
    void damage(unsigned slot, std::string bytes) { files.at(slot) = std::move(bytes); durable = files; }
};

struct Directory {
    std::filesystem::path base, path;
    explicit Directory(const std::filesystem::path& parent) {
        std::filesystem::create_directories(parent);
        base = std::filesystem::canonical(parent);
        const auto token = std::chrono::steady_clock::now().time_since_epoch().count();
        for (unsigned attempt = 0; attempt < 100; ++attempt) {
            path = base / ("persistent-test-" + std::to_string(token) + "-" + std::to_string(attempt));
            if (std::filesystem::create_directory(path)) return;
        }
        throw std::runtime_error("Cannot create an exclusively owned test directory");
    }
    ~Directory() {
        std::error_code error;
        const auto resolved = std::filesystem::weakly_canonical(path, error);
        if (!error && resolved.parent_path() == base && resolved.filename().string().starts_with("persistent-test-"))
            std::filesystem::remove_all(resolved, error);
    }
    Directory(const Directory&) = delete;
    Directory& operator=(const Directory&) = delete;
};
inline std::string readFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot read test file " + path.string());
    return {std::istreambuf_iterator<char>(input), {}};
}
inline void writeFile(const std::filesystem::path& path, std::string_view bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!output) throw std::runtime_error("Cannot write test file " + path.string());
}
} // namespace test
