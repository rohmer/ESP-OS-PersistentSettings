#include <FatFilesystem.h>
#include "../../common/ExampleSettings.h"

namespace ps = espos::persistent_settings;
namespace {
espos::fat::Volume volume;
ps::FatStorage files(volume, "settings", "prefs");
ps::Store settings(files);
}
extern "C" void app_main() {
    auto config = espos::fat::defaultMountConfig();
#ifdef CONFIG_SETTINGS_EXAMPLE_FORMAT_IF_MOUNT_FAILED
    // Explicit provisioning opt-in. The default preserves existing media.
    config.format_if_mount_failed = true;
#endif
    const auto mounted = volume.mountFlash("/storage", "storage", config);
    if (mounted != ESP_OK) {
        ESP_LOGE("settings_example", "FAT mount failed: %s. Provision storage before opening settings.", esp_err_to_name(mounted));
        return;
    }
    persistent_settings_example::run(settings);
}
