# Standalone package

Repository: https://github.com/rohmer/ESP-OS-PersistentSettings

## ESP-IDF

Clone into canonically named component directories so ESP-IDF resolves their
`REQUIRES` names:

```sh
git clone https://github.com/rohmer/ESP-OS-PersistentSettings.git components/persistent_settings
git clone https://github.com/rohmer/ESP-OS-Grasp.git components/grasp
# Include this peer when using the FAT adapter or both adapters:
git clone https://github.com/rohmer/ESP-OS-FatFS.git components/fat_filesystem
```

Add `persistent_settings` to the consuming component's `REQUIRES` or
`PRIV_REQUIRES`. Set `PERSISTENT_SETTINGS_BACKEND` before component discovery:

```cmake
set(PERSISTENT_SETTINGS_BACKEND nvs CACHE STRING "Persistent settings adapters")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(PERSISTENT_SETTINGS_BACKEND "${PERSISTENT_SETTINGS_BACKEND}")
project(my_application)
```

Valid modes are `nvs`, `fat` and `both` (default). NVS-only requires Grasp and the
SDK `nvs_flash` component; FAT-capable modes additionally require ESP-OS FatFS.
Export the build property as shown even when supplying the cache setting with
`-D`: ESP-IDF's early dependency scan runs in a separate process and does not
inherit arbitrary CMake cache variables. The component checks that dependency
discovery and normal compilation use the same mode.
The public `PERSISTENT_SETTINGS_HAS_NVS` and `PERSISTENT_SETTINGS_HAS_FAT` macros
describe the selected adapters. Unsupported adapters are excluded from the API
declarations and component source list. Other build systems must select matching
sources, macros and dependencies.

Enable `CONFIG_COMPILER_CXX_EXCEPTIONS=y` and reserve an exception emergency pool
(the examples use `CONFIG_COMPILER_CXX_EXCEPTIONS_EMG_POOL_SIZE=2048`) in
`sdkconfig.defaults` or menuconfig.
The opaque implementation handles JSON errors and returns `Result`; this setting
provides the SDK's actual exception runtime rather than its abort stubs. No RTTI
setting is required by this API. ESP-OS Project Creator emits the exception
default only when the library is selected, and preserves old build settings in
its regeneration backup.

Initialize NVS or mount the FAT volume before opening a store. The adapters never
erase or format media. See [NVS](examples/nvs/README.md) and
[FAT](examples/flash/README.md) examples for complete projects.

## Native verification

The native CMake target contains the backend-independent store and links the
real Grasp implementation. Host tests provide deterministic SDK boundary fakes
for the actual adapters and use real files for the FAT adapter's file operations.
The full test suite needs both peer checkouts, including the FatFS public headers,
even when the consuming firmware selects NVS only.

```sh
python tools/test_library.py --grasp-root ../grasp --fat-root ../fat_filesystem
```

Use the runner's `--help` and the [test guide](tests/README.md) for CMake/compiler
selection, isolated output paths and the real ESP-IDF/QEMU firmware fixture.
SDK/device tests are explicit operations. Native testing does not use a serial
port, format an attached card or terminate an existing emulator.

## Peer revisions

The tested peer revisions are recorded in `DEPENDENCIES.json`. They also appear
in ESP-OS's library lockfile. Peer source is not duplicated in this repository;
Grasp includes its own pinned nlohmann/json implementation and license notices.
