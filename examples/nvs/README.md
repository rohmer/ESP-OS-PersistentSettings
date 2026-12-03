# NVS settings example

The same typed API and shared demo run over native ESP-IDF NVS instead of FAT.
The application initializes the NVS partition and opens namespace `prefs_demo`.
Its two checksummed JSON blobs use keys `prefs0` and `prefs1`. Other namespaces
and keys are preserved. Restarting the application increments its saved counter.

```sh
idf.py -C components/persistent_settings/examples/nvs -B build/settings-nvs set-target esp32s3
idf.py -C components/persistent_settings/examples/nvs -B build/settings-nvs build
```

This example uses `PERSISTENT_SETTINGS_BACKEND=nvs`, so FAT is not a dependency.
It needs only the canonically named `persistent_settings` and `grasp` component
directories. See [package instructions](../../PACKAGE.md) for standalone clones.

ESP-IDF C++ exception runtime support is enabled for the private JSON code. NVS
initialization failures are reported; the application does not erase the partition
to repair them. Allocate enough NVS capacity for both snapshots and any other
users. The small example fits the default NVS partition, but the maximum default
32 KiB document needs a larger partition when both copies and NVS metadata are
included. A dedicated partition and namespace can isolate a larger settings store.

Building does not upload firmware. Choose a device and run `flash monitor`
explicitly when ready. A normal firmware update should retain its NVS partition.
