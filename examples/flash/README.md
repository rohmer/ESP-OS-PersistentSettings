# FAT settings example

This ESP-IDF application mounts the `storage` partition, initializes typed
defaults once, then increments and saves a boot counter. Resetting the device
reopens the same settings. The shared demo exercises integers, float, boolean,
UTF-8 string, date, time of day, timestamp and duration values.

In an ESP-OS checkout:

```sh
idf.py -C components/persistent_settings/examples/flash -B build/settings-flash set-target esp32s3
idf.py -C components/persistent_settings/examples/flash -B build/settings-flash build
```

For a standalone checkout, place it in `components/persistent_settings` alongside
the `grasp` and `fat_filesystem` peer repositories. `ESPOS_COMPONENTS_DIR` can
select another directory containing those canonically named peers. Use a separate
build directory for each example and target.

The example compiles the FAT adapter (`PERSISTENT_SETTINGS_BACKEND=fat`) and
enables the ESP-IDF C++ exception runtime needed by the JSON implementation.
Snapshots are `settings/prefs0.jsn` and `settings/prefs1.jsn` under `/storage`.
They work with FAT short filenames; no long-filename buffers are required.

Formatting is off by default. Provision an empty FAT partition using an explicit
host image or enable **Persistent settings example → Allow formatting ...** in
`menuconfig` for first provisioning. That option can erase the selected partition
on any mount failure; disable it for normal operation and recovery. The library
itself never formats storage. Build commands do not flash a device.

After choosing a device explicitly, use the usual `idf.py flash monitor` commands.
Only use `erase-flash` as a deliberate maintenance operation; a normal application
upgrade must preserve its settings partitions.
