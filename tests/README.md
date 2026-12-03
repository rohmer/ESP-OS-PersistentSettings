# Persistent settings contracts

The native suites compile the production `Store.cpp`, `FatStorage.cpp` and
`NvsStorage.cpp`. They link the real Grasp implementation and bundled
nlohmann/json. Assertions in these tests stay active in Release builds.

From a C++20 compiler developer shell:

```sh
python tools/test_library.py --build-dir build/native-tests \
  --grasp-root ../grasp --fat-root ../fat_filesystem
```

Use `--cmake` and `--ctest` for explicit tool locations, `--jobs` to bound build
parallelism, and `--sanitizers` with GCC/Clang for address and undefined-behavior
instrumentation. The runner downloads nothing and refuses another project's
existing CMake build directory. Results are written to `results.xml` there.

The suites cover:

| Suite | Contract |
| --- | --- |
| Typed values | Signed/unsigned limits and distinct tags; finite double/float conversion; UTF-8 and empty strings; Gregorian dates and time bounds; timestamps/durations; defaults; unchanged outputs on failure; deferred batches; erase/clear; limits |
| Recovery | Every prefix truncation and byte corruption of a newer snapshot; every partial-write prefix; IEEE CRC32 interoperability; duplicate keys at all object levels; malformed/type-invalid snapshots; future versions; conflicting generations; exhausted generations; lowered limits fail closed; I/O, sync, no-space and read-only errors; safe reload; reentry |
| NVS adapter | Actual production adapter over a fake SDK boundary; initialization ownership; new-handle reopen; namespace/partition isolation; unrelated keys; exact blob/commit batching; mapped open/query/read/set/commit failures; bounded and changing-length reads; torn-blob recovery; handle cleanup |
| FAT adapter | Actual host files, stdio and sync; new-adapter reopen; durable erase/clear; fixed 8.3 names; const borrowed volume; path/prefix rejection; unrelated files; writable-mount requirement; output preservation |
| Allocation failures | Actual Grasp ESP32 backend over Grasp's existing SDK heap fake; late mutation/parser/getter failure points; prior RAM state retained; whole old-or-new snapshots after uncertain writes; no leaked Grasp allocations; PSRAM preference/internal fallback |
| Backend build configuration | Actual component CMake executed in separate early/full SDK passes; NVS/FAT/both source and dependency closure; exported backend agreement; invalid or mismatched modes rejected |

The public header also compiles in a consumer translation unit with exceptions
disabled. ESP-IDF's global C++ exception **runtime** must still be enabled for
the library implementation; these are separate requirements.

The native FAT mount object and NVS SDK boundary are explicit test fakes.
Native tests do not emulate wear levelling, NAND/flash physics or an ESP-IDF
mount. Those boundaries are exercised separately with the firmware fixture.
No Grasp allocator replacement is introduced.

## Real ESP-IDF fixture

`firmware/` is a self-contained test application for both native NVS and FAT.
Its defaults enable the SDK exception runtime and a single-core scheduler for
the ESP32-S3 emulator. The contract tests persistence, rather than multicore
scheduling.

The fixture also selects UART0 with no secondary USB Serial/JTAG console,
matching ESP-OS's QEMU preparation. The emulator does not implement the USB PHY
calibration used by the SDK connection monitor.

Build using ESP-IDF 6.1.x:

```sh
idf.py -C tests/firmware -B build/firmware -DIDF_TARGET=esp32s3 \
  -DPERSISTENT_SETTINGS_GRASP_ROOT=/absolute/path/to/grasp \
  -DPERSISTENT_SETTINGS_FAT_ROOT=/absolute/path/to/fat_filesystem build
```

Run only against a **fresh, isolated QEMU flash image**. The fixture's custom
partition table and explicit blank-FAT formatting belong to that image; do not
upload it over a physical device or an existing image containing user data.

After a successful SDK build, run the existing local emulator explicitly:

```sh
python tests/run_firmware.py --build-dir build/firmware \
  --qemu /absolute/path/to/qemu-system-xtensa
```

On Windows, pass `qemu-system-xtensa.exe`. `--qemu-data` selects a nonstandard
ROM-directory location. Each invocation creates fresh flash/eFuse files inside
a new private directory in the selected build, opens no network ports and stops
only its own QEMU child. It runs the reset fixture, then starts a second emulator
process against that same private image to verify a power cycle. UART logs and
`validation.json` stay there. Existing emulators, user images and devices are
never touched. Rebuild first if a production or fixture source changed.

The first boot initializes NVS without erasing it, persists values using both
backends and prints `PERSISTENT_SETTINGS_RESET_PHASE1`, then calls
`esp_restart()`. The next boot checks that both values survived the reset,
injects checksum corruption and a future-schema snapshot through each real
adapter, verifies recovery/fail-closed behavior, checks typed batch writes and
unrelated NVS key preservation, and throws/catches an exception to verify the
actual SDK runtime. Success prints:

```text
PERSISTENT_SETTINGS_FIRMWARE_PASS ... backends=NVS+FAT reboot=verified exceptions=verified
```

The fixture reserves the SDK's 2 KiB emergency exception pool and verifies it is
nonzero at compile time. The pool is finite; it cannot guarantee recovery from
arbitrary total-heap exhaustion or unlimited simultaneous exceptions. Controlled
Grasp allocation failures are exercised without starving the exception runtime.

A reported post-write failure can occur after bytes became durable. Recovery
tests allow reopening the complete old or complete new snapshot in that case;
they reject partial values and require the failed operation to preserve the
current in-memory state. Call `reload()` to reconcile that uncertainty.
