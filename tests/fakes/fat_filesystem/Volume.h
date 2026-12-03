#pragma once
// Only the mount boundary is faked. Production FatStorage.cpp still performs
// real host stdio/flush/sync and path validation. Actual ESP-IDF Volume lifecycle
// is covered in fat_filesystem's SDK contracts and the firmware compile smoke.
#include <string>
#include <string_view>
namespace espos::fat {
enum class Backend : unsigned char { None, Flash, FlashReadOnly, Sdmmc, Sdspi };
class Volume {
    std::string path_;
    Backend backend_{Backend::None};
public:
    void testMount(std::string path, Backend backend = Backend::Flash) {
        path_ = std::move(path); backend_ = backend;
    }
    void testUnmount() noexcept { backend_ = Backend::None; }
    [[nodiscard]] bool mounted() const noexcept { return backend_ != Backend::None; }
    [[nodiscard]] Backend backend() const noexcept { return backend_; }
    [[nodiscard]] std::string_view basePath() const noexcept { return path_; }
};
} // namespace espos::fat
