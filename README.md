# ESP-OS Persistent Settings

Typed, persistent JSON settings for ESP-IDF applications using native NVS or
ESP-OS FAT storage through the same API.
Values retain their types across restarts: signed and unsigned integers, floats,
booleans, UTF-8 strings, time of day, dates, timestamps and durations.

The default setters save before returning. For a batch, use `WriteMode::Deferred`
and call `commit()` once. Two checksummed snapshots keep a previous valid save
available if writing the next one is interrupted. Corrupt or unsupported data is
reported to the caller and preserved for recovery.

```cpp
#include <FatFilesystem.h>
#include <PersistentSettings.h>

namespace ps = espos::persistent_settings;

// Mount this volume through the FAT API or use an application's mounted Volume.
espos::fat::Volume volume;
ps::FatStorage files(volume, "settings", "prefs");
ps::Store settings(files);

void use_settings_after_mount() {
    const auto opened = settings.open();
    if (opened != ps::Result::Ok && opened != ps::Result::Missing) return;

    if (settings.set("volume", 75) != ps::Result::Ok) return;
    if (settings.set("alarm", ps::TimeOfDay{7, 30, 0}) != ps::Result::Ok) return;
    if (settings.set("label", "Kitchen display") != ps::Result::Ok) return;

    int volume_value = 0;
    ps::TimeOfDay alarm{};
    auto label = grasp::makeString(grasp::Placement::PreferExternal);
    if (settings.get("volume", volume_value) != ps::Result::Ok) return;
    if (settings.get("alarm", alarm) != ps::Result::Ok) return;
    if (settings.get("label", label) != ps::Result::Ok) return;
}
```

Use the [complete flash example](examples/flash/README.md) for mounting,
first-use provisioning and a boot counter that survives restarts.
The [NVS example](examples/nvs/README.md) runs the same demo without FAT:

```cpp
// Initialize NVS with nvs_flash_init() in application startup first.
ps::NvsStorage records("settings", "prefs", "nvs");
ps::Store settings(records);
// open(), get(), set(), commit(), erase() and clear() are identical.
```

- [API, file format, recovery and limits](docs/persistent-settings.md)
- [Standalone dependency and build instructions](PACKAGE.md)
- [Tests](tests/README.md)

Grasp is always required. NVS uses ESP-IDF's `nvs_flash`; FAT uses the
`fat_filesystem` peer library. `PERSISTENT_SETTINGS_BACKEND` selects `nvs`, `fat`
or `both` (default). An NVS-only build does not require FAT. JSON documents and
serialized buffers use Grasp, with bulk data preferring PSRAM and falling back
to internal RAM. The component owns its JSON implementation behind an opaque
interface, so callers do not need JSON headers. ESP-IDF's C++ exception runtime
must be enabled for safe JSON allocation/error handling; Project Creator selects
the required SDK default automatically. Public API calls return `Result` values.

Select **Persistent settings** and its backend in ESP-OS Project Creator. Grasp
is included, and FAT is included for `fat`/`both`. Initialize NVS or configure a
startup FAT mount before opening a store. The existing NVS-based RuntimeSettings library
continues to serve its existing API independently.

MIT licensed; see [LICENSE.md](LICENSE.md).
