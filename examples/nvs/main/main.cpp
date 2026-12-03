#include <nvs_flash.h>
#include "../../common/ExampleSettings.h"

namespace ps = espos::persistent_settings;
namespace {
ps::NvsStorage records("prefs_demo", "prefs", "nvs");
ps::Store settings(records);
}
extern "C" void app_main() {
    const auto initialized = nvs_flash_init();
    if (initialized != ESP_OK) {
        // Never erase NVS automatically: it can contain unrelated credentials.
        ESP_LOGE("settings_example", "NVS initialization failed: %s", esp_err_to_name(initialized));
        return;
    }
    persistent_settings_example::run(settings);
}
