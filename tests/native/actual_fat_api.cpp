// Compile against the actual production Volume header, independently of the
// permissive host mount fake used by real-file adapter execution tests.
#include <fat_filesystem/Volume.h>
#include <PersistentSettings.h>
#include <type_traits>
static_assert(std::is_nothrow_constructible_v<espos::persistent_settings::FatStorage, const espos::fat::Volume&>);
espos::persistent_settings::Result actualVolumeApi(const espos::fat::Volume& volume) noexcept {
    espos::persistent_settings::FatStorage storage(volume, "SETTINGS", "prefs");
    return volume.mounted() ? storage.ready() : espos::persistent_settings::Result::NotReady;
}
