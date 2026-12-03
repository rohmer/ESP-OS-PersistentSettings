#include "PersistentSettings.h"
#include <fat_filesystem/Volume.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace espos::persistent_settings {
namespace {
Result ioResult() noexcept {
    if (errno == ENOSPC)
        return Result::NoSpace;
#ifdef EDQUOT
    if (errno == EDQUOT)
        return Result::NoSpace;
#endif
#ifdef EROFS
    if (errno == EROFS)
        return Result::ReadOnly;
#endif
    return Result::IoError;
}
bool nameChar(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}
bool component(std::string_view name) noexcept {
    if (name.empty())
        return false;
    const auto dot = name.find('.');
    if (dot == std::string_view::npos) {
        if (name.size() > 8)
            return false;
    } else if (!dot || dot > 8 || dot + 1 == name.size() || name.size() - dot - 1 > 3 ||
               name.find('.', dot + 1) != std::string_view::npos)
        return false;
    for (char c : name)
        if (c != '.' && !nameChar(c))
            return false;
    const auto stem = name.substr(0, dot);
    char lower[9]{};
    for (std::size_t i = 0; i < stem.size(); ++i)
        lower[i] = stem[i] >= 'A' && stem[i] <= 'Z' ? static_cast<char>(stem[i] + ('a' - 'A')) : stem[i];
    if (!std::strcmp(lower, "con") || !std::strcmp(lower, "prn") || !std::strcmp(lower, "aux") ||
        !std::strcmp(lower, "nul"))
        return false;
    return !(stem.size() == 4 && ((!std::strncmp(lower, "com", 3)) || (!std::strncmp(lower, "lpt", 3))) &&
             lower[3] >= '1' && lower[3] <= '9');
}
Result existing(const char *path, bool directory) noexcept {
#ifdef _WIN32
    const auto attrs = GetFileAttributesA(path);
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
        return Result::InvalidArgument;
    struct _stat info{};
    const int result = _stat(path, &info);
    if (result != 0)
        return errno == ENOENT ? Result::Missing : ioResult();
    if (directory)
        return (info.st_mode & _S_IFDIR) ? Result::Ok : Result::IoError;
    return (info.st_mode & _S_IFREG) ? Result::Ok : Result::IoError;
#else
    struct stat info{};
#if defined(ESP_PLATFORM)
    const int result = stat(path, &info); // FAT itself cannot contain symlinks.
#else
    const int result = lstat(path, &info);
    if (result == 0 && S_ISLNK(info.st_mode))
        return Result::InvalidArgument;
#endif
    if (result != 0)
        return errno == ENOENT ? Result::Missing : ioResult();
    return (directory ? S_ISDIR(info.st_mode) : S_ISREG(info.st_mode)) ? Result::Ok : Result::IoError;
#endif
}
Result makeDirectory(const char *path) noexcept {
    auto checked = existing(path, true);
    if (checked != Result::Missing)
        return checked;
#ifdef _WIN32
    const int result = _mkdir(path);
#else
    const int result = mkdir(path, 0770);
#endif
    if (result == 0)
        return Result::Ok;
    if (errno == EEXIST)
        return existing(path, true);
    return ioResult();
}
int descriptor(std::FILE *file) noexcept {
#ifdef _WIN32
    return _fileno(file);
#else
    return fileno(file);
#endif
}
} // namespace
FatStorage::FatStorage(const fat::Volume &volume, std::string_view directory,
                       std::string_view prefix) noexcept
    : volume_(volume) {
    if (prefix.empty() || prefix.size() > 6 || directory.size() >= sizeof(directory_)) {
        configuration_ = Result::InvalidArgument;
        return;
    }
    for (char c : prefix)
        if (!nameChar(c) || c == '-') {
            configuration_ = Result::InvalidArgument;
            return;
        }
    if (!directory.empty()) {
        std::size_t begin{};
        while (begin < directory.size()) {
            const auto slash = directory.find('/', begin);
            const auto end = slash == std::string_view::npos ? directory.size() : slash;
            if (!component(directory.substr(begin, end - begin))) {
                configuration_ = Result::InvalidArgument;
                return;
            }
            if (end == directory.size())
                break;
            begin = end + 1;
            if (begin == directory.size()) {
                configuration_ = Result::InvalidArgument;
                return;
            }
        }
    }
    if (!directory.empty())
        std::memcpy(directory_, directory.data(), directory.size());
    std::memcpy(prefix_, prefix.data(), prefix.size());
}
Result FatStorage::ready() const noexcept {
    if (configuration_ != Result::Ok)
        return configuration_;
    if (!volume_.mounted())
        return Result::NotReady;
    if (volume_.backend() == fat::Backend::FlashReadOnly)
        return Result::ReadOnly;
    return Result::Ok;
}
Result FatStorage::path(unsigned slot, char *output, std::size_t capacity, bool createDirectories) noexcept {
    const auto status = ready();
    if (status != Result::Ok)
        return status;
    if (slot > 1)
        return Result::InvalidArgument;
    auto base = volume_.basePath();
    while (base.size() > 1 && (base.back() == '/' || base.back() == '\\'))
        base.remove_suffix(1);
    if (base.empty() || base.find('\0') != std::string_view::npos)
        return Result::InvalidArgument;
    const std::size_t directoryBytes = std::strlen(directory_), prefixBytes = std::strlen(prefix_);
    if (base.size() + 1 + directoryBytes + (directoryBytes ? 1 : 0) + prefixBytes + 5 + 1 > capacity)
        return Result::LimitExceeded;
    std::memcpy(output, base.data(), base.size());
    std::size_t used = base.size();
    output[used] = '\0';
    if (directoryBytes) {
        output[used++] = '/';
        for (std::size_t i = 0; i <= directoryBytes; ++i) {
            if (directory_[i] == '/' || directory_[i] == '\0') {
                output[used] = '\0';
                const auto result = createDirectories ? makeDirectory(output) : existing(output, true);
                if (result != Result::Ok)
                    return result;
            }
            if (directory_[i])
                output[used++] = directory_[i];
        }
    }
    output[used++] = '/';
    std::memcpy(output + used, prefix_, prefixBytes);
    used += prefixBytes;
    output[used++] = static_cast<char>('0' + slot);
    std::memcpy(output + used, ".jsn", 5);
    const auto result = existing(output, false);
    return result == Result::Missing ? Result::Ok : result;
}
Result FatStorage::read(unsigned slot, grasp::Buffer &output, std::size_t maximum) noexcept {
    if (maximum > 1048576)
        return Result::InvalidArgument;
    char filename[512];
    auto result = path(slot, filename, sizeof(filename), false);
    if (result != Result::Ok)
        return result;
    auto *file = std::fopen(filename, "rb");
    if (!file)
        return errno == ENOENT ? Result::Missing : ioResult();
    if (std::fseek(file, 0, SEEK_END) != 0) {
        result = ioResult();
        std::fclose(file);
        return result;
    }
    const auto length = std::ftell(file);
    if (length < 0) {
        result = ioResult();
        std::fclose(file);
        return result;
    }
    if (static_cast<unsigned long long>(length) > maximum) {
        std::fclose(file);
        return Result::LimitExceeded;
    }
    if (std::fseek(file, 0, SEEK_SET) != 0) {
        result = ioResult();
        std::fclose(file);
        return result;
    }
    const auto size = static_cast<std::size_t>(length);
    grasp::Buffer staged(size, grasp::Placement::PreferExternal);
    if (size && !staged.data()) {
        std::fclose(file);
        return Result::NoMemory;
    }
    if ((size && std::fread(staged.data(), 1, size, file) != size) || std::fgetc(file) != EOF ||
        std::ferror(file)) {
        std::fclose(file);
        return Result::IoError;
    }
    if (std::fclose(file) != 0)
        return ioResult();
    output = std::move(staged);
    return Result::Ok;
}
Result FatStorage::write(unsigned slot, std::string_view bytes) noexcept {
    if (bytes.size() > 1048576)
        return Result::LimitExceeded;
    char filename[512];
    auto result = path(slot, filename, sizeof(filename), true);
    if (result != Result::Ok)
        return result;
    auto *file = std::fopen(filename, "wb");
    if (!file)
        return ioResult();
    if ((!bytes.empty() && std::fwrite(bytes.data(), 1, bytes.size(), file) != bytes.size()) ||
        std::fflush(file) != 0) {
        result = ioResult();
        std::fclose(file);
        return result;
    }
    if (std::fclose(file) != 0)
        return ioResult();
    return Result::Ok;
}
Result FatStorage::sync(unsigned slot) noexcept {
    char filename[512];
    auto result = path(slot, filename, sizeof(filename), false);
    if (result != Result::Ok)
        return result;
    auto *file = std::fopen(filename, "rb+");
    if (!file)
        return ioResult();
    const int fd = descriptor(file);
#ifdef _WIN32
    const int synchronized = fd < 0 ? -1 : _commit(fd);
#else
    const int synchronized = fd < 0 ? -1 : fsync(fd);
#endif
    if (synchronized != 0) {
        result = ioResult();
        std::fclose(file);
        return result;
    }
    if (std::fclose(file) != 0)
        return ioResult();
    return Result::Ok;
}
} // namespace espos::persistent_settings
