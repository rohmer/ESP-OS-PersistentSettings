# Persistent settings API

Include `<PersistentSettings.h>` and use `espos::persistent_settings`.
The ESP-IDF component name is `persistent_settings`; it exports a C++20 interface
and always requires `grasp`. NVS uses the SDK's `nvs_flash`; the FAT adapter
requires the `fat_filesystem` peer library.

## Storage and lifetime

Both adapters implement `Storage`; the typed `Store` API and JSON format stay
the same. Applications can use separate store instances for NVS and FAT.
`PERSISTENT_SETTINGS_BACKEND` selects compiled adapters and dependencies:

| Mode | Included adapters | FAT dependency |
| --- | --- | --- |
| `nvs` | `NvsStorage` | None |
| `fat` | `FatStorage` | `fat_filesystem` |
| `both` (default) | Both | `fat_filesystem` |

Pass this CMake cache setting before ESP-IDF component discovery, then export it
with `idf_build_set_property(PERSISTENT_SETTINGS_BACKEND "${PERSISTENT_SETTINGS_BACKEND}")`
after including the SDK's `project.cmake` and before `project()`. This carries the
selection into ESP-IDF's separate early dependency scan; a cache variable alone
is insufficient. ESP-OS generated projects do this automatically. ESP-OS YAML
uses `persistent_settings: {backend: nvs}`, `fat` or `both` together with
`libraries.persistent_settings: true`. Store instances choose an adapter at
construction; changing a backend does not automatically migrate data.

### NVS

```cpp
// First check nvs_flash_init(), or initialize a selected partition explicitly.
ps::NvsStorage records("settings", "prefs", "nvs");
ps::Store settings(records);
auto result = settings.open();
```

The arguments are namespace, key prefix and partition label. They are copied
into bounded adapter metadata. Namespace length is 1–15 bytes, prefix length
1–14, and partition label length 1–16; use portable ASCII letters, digits,
underscores or hyphens. Snapshot keys are `<prefix>0` and `<prefix>1`.

The application initializes NVS. The adapter lazily opens its own handle and
closes it on destruction or `close()`. It uses `nvs_get_blob`, `nvs_set_blob` and
`nvs_commit`. It does not initialize, erase or format a partition, clear an NVS
namespace, or modify unrelated keys. The SDK may create namespace metadata when
opening a new namespace for writing. A missing store has no JSON snapshot values.

Keep NVS initialized until the adapter is closed and all users have stopped.
Allocate space for both snapshots plus NVS overhead and other namespace users.
A dedicated partition is useful for larger settings collections. NVS encryption
is governed by the application's native SDK partition initialization.

### FAT

Create a `FatStorage` from an existing writable `espos::fat::Volume`. The volume
must already be mounted before the first operation. The library checks mount
state and read-only backends; it does not mount, format or unmount the volume.

```cpp
espos::fat::Volume volume;
// Check volume.mountFlash(), mountSdmmc() or mountSdspi() here.
ps::FatStorage files(volume, "settings", "prefs");
ps::Store settings(files);
auto result = settings.open();
```

`Result::Ok` means a valid snapshot was loaded. `Result::Missing` means both
snapshot files are absent and the store is ready and empty. Opening an empty
store does not write JSON snapshot values. Other results leave settings unavailable or preserve
the previously loaded state; handle the result before accessing values.

The volume outlives `FatStorage`, and the storage adapter outlives `Store`.
Stop all file operations before formatting, unmounting or destroying the volume.
Serialize volume lifecycle operations according to the FAT library's contract.

The optional relative directory must use portable short-name components without
absolute paths or traversal. A prefix of 1–6 ASCII letters, digits or underscores
produces two files, `<prefix>0.jsn` and `<prefix>1.jsn`. The default prefix is
`prefs`. These are ordinary UTF-8 JSON files with FAT 8.3-compatible names, so
long-filename support is unnecessary. The adapter creates directories when saving.

One storage pair has one writer. Separate Store instances or processes using the
same files need application-level synchronization. Independent prefixes provide
separate stores on one volume.

For a Project Creator configured startup mount, use its borrowed volume directly:

```cpp
#include <espos_fat_storage.h>
ps::FatStorage files(espos::fat::configured::volume(), "settings", "prefs");
ps::Store settings(files);
// Call open() in application startup after FAT has mounted successfully.
```

The generated `espos_fat_storage` component already participates in main's
dependencies when configured FAT is enabled. Handle a failed mount: `open()`
will report `NotReady` instead of formatting or starting with invented settings.

## Supported values

| Type | C++ value | Persisted tag | Meaning |
| --- | --- | --- | --- |
| Signed integer | `int`, `std::int64_t` and other signed integral types | `s64` | Exact signed 64-bit integer |
| Unsigned integer | `unsigned`, `std::uint64_t` and other unsigned integral types | `u64` | Exact unsigned 64-bit integer |
| Floating point | `float`, `double` | `f64` | Finite double; float reads check range |
| Boolean | `bool` | `bool` | JSON `true` or `false` |
| String | `std::string_view`, C string, `ps::String` | `string` | Valid UTF-8, including empty strings |
| Time of day | `TimeOfDay{hour, minute, second}` | `time` | Local wall-clock fields: 00:00:00 through 23:59:59 |
| Date | `Date{year, month, day}` | `date` | Gregorian year 1..9999, with leap-year checks |
| Timestamp | `Timestamp{milliseconds}` | `timestamp` | Signed milliseconds since the Unix epoch, UTC |
| Duration | `Duration{milliseconds}` | `duration` | Signed millisecond interval |

The type is part of each stored value. Reading a signed integer as a float or an
unsigned integer returns `TypeMismatch`. Reading into a narrower integer checks
its range. Errors leave output arguments unchanged. Setters reject invalid times,
dates, non-finite floats and invalid UTF-8 before committing them.

`String` is a Grasp string. An output string retains its caller-selected allocator
placement. For example, `grasp::makeString(grasp::Placement::PreferExternal)`
allows a large returned value to use PSRAM.

## Reading and defaults

```cpp
int brightness = 0;
auto result = settings.get("brightness", brightness);

bool enabled = false;
result = settings.getOr("enabled", enabled, true);

auto label = grasp::makeString(grasp::Placement::PreferExternal);
result = settings.getOr("label", label, std::string_view("Unnamed device"));
```

`get()` returns `NotFound` for an absent key. `getOr()` supplies a fallback only
for `NotFound`; it propagates type, storage and other errors. Defaults are not
automatically written. Save a default explicitly if it must survive a future
firmware change.

## Saving and batching

```cpp
auto result = settings.set("brightness", 60); // Save immediately.

result = settings.set("enabled", true, ps::WriteMode::Deferred);
if (result != ps::Result::Ok) return;
result = settings.set("alarm", ps::TimeOfDay{6, 45, 0}, ps::WriteMode::Deferred);
if (result != ps::Result::Ok) return;
result = settings.commit(); // Save the batch as one snapshot.
```

Every default `set()`, `erase()` or `clear()` is durable: success is returned only
after the backend write, synchronization and snapshot verification succeed.
Deferred operations change RAM and mark it dirty. `commit()` saves pending
changes; destruction does not commit them. Batch related changes to reduce flash
wear and avoid saving a whole document for every UI event.

A durable mutation also commits any earlier deferred changes. A clean `commit()`
or unchanged value can skip writing another snapshot.

```cpp
result = settings.erase("obsolete_option");
result = settings.clear(); // Persist an empty settings collection.

ps::State state;
result = settings.inspect(state); // ready, dirty, generation and keyCount
result = settings.reload();       // Discard deferred changes on successful load.
```

`clear()` updates only this store's snapshot pair. It does not format a volume or
erase another store. Reload errors preserve the current in-memory state.
Deleting a key or clearing a collection changes the logical current snapshot;
the older recovery snapshot can retain previous values until it is reused. These
operations are not secure media erasure. Recovery of an older valid snapshot
can restore its earlier values.

## JSON format and recovery

Format version 1 has exactly four root fields:

- `version`: `1`.
- `generation`: an unsigned snapshot generation, starting at `1` on the first save.
- `values`: a map of keys to `{ "t": "type tag", "v": value }` records.
- `crc32`: the unsigned IEEE CRC-32 of the canonical payload.

The canonical payload is compact, sorted-key UTF-8 JSON containing `version`,
`generation` and `values`, without `crc32`. CRC uses polynomial `0xedb88320` and
initial/final XOR `0xffffffff`. Time and date values are three-element integer
arrays; timestamps and durations are signed millisecond integers. Integers remain
JSON integers rather than passing through a double.

The writer updates the inactive slot and leaves the last valid slot intact.
After a restart, the reader validates both files and selects the newest valid
generation. A torn or corrupt newer file can therefore fall back to a valid
older file. Duplicate JSON keys, invalid types, excessive nesting, bad checksums
and invalid calendar fields are rejected.

Unknown future versions return `UnsupportedVersion` rather than replacing data
with an older representation. When no valid snapshot remains, opening reports
corruption and preserves the files. Recovery is an explicit application or
maintenance decision; the library never silently resets or formats storage.

An error keeps the old in-memory state for a durable operation. A complete
new snapshot might still have reached the medium before a synchronization or
verification error, including a readback allocation failure (`NoMemory`), so a
later reload can recover it. Handle failed saves and
inspect/reload before deciding what the device should display.

Dual snapshots improve recovery from interrupted file writes. FAT metadata,
wear leveling, SD-card controllers and the underlying medium still determine
power-loss durability. The library cannot guarantee recovery from damage to the
whole filesystem. Files contain plaintext; CRC32 detects accidental corruption.

## Limits, memory and concurrency

Default limits are a 32 KiB snapshot, 128 keys, 63 bytes per key, 4096 bytes per
string and eight JSON nesting levels. Supply a `Limits` value to the constructor
to adjust supported limits before opening. Lengths count bytes, not characters.
Supported ranges are 128 bytes to 1 MiB per snapshot, 1..4096 keys, 1..255 bytes
per key, 0..`maxBytes` bytes per string, and 1..32 nesting levels. Keys are
nonempty UTF-8 text without ASCII control characters; they are data rather than
filesystem paths.
An operation exceeding a configured bound returns `LimitExceeded`. If newly
lowered limits cannot load an existing valid snapshot, opening fails closed
instead of selecting older, smaller data and overwriting it. Raise the limits or
perform an explicit migration.

The private document and serialization buffers use Grasp with
`PreferExternal`, permitting PSRAM with an internal-RAM fallback. Small control
state uses internal allocation. No global allocator is replaced. The private
JSON translation unit handles parsing/allocation errors. ESP-IDF must have
`CONFIG_COMPILER_CXX_EXCEPTIONS=y`: its disabled-exception runtime replaces
throw/unwind functions with abort stubs, so a private compiler flag alone is
insufficient. The component rejects that unsupported configuration at CMake
configure time. Project Creator emits the required selected-only SDK default.
Its defaults and the examples reserve a 2048-byte C++ exception emergency pool
(`CONFIG_COMPILER_CXX_EXCEPTIONS_EMG_POOL_SIZE`) so allocation errors can be
reported when ordinary heap allocation fails. The SDK still needs space in
that finite pool; exhausting the exception runtime itself can terminate the
application. Configure the reserve for the application's concurrent workloads.
Applications use `Result` statuses; individual caller translation units can
still be compiled without exceptions, as covered by the public-header test.

The API runs in task context. A per-store nonblocking guard returns `Busy` for
overlapping or reentrant operations. It does not spin while another task writes
flash. It is not an ISR API. Keep Store, Storage and Volume objects alive while
operations run, and use external coordination for multiple store objects sharing
one backend or for volume lifecycle changes.

The borrowed `Storage` interface supports host applications and deterministic
failure-injection tests. Its write/sync contract must be honored by a custom
backend. ESP-IDF applications use `NvsStorage` or `FatStorage`.

## ESP-OS selection

Enable `libraries.persistent_settings` in YAML or use the Project Creator checkbox,
then select `persistent_settings.backend` (`both`, `nvs` or `fat`). Grasp is always
included; FAT is selected for the FAT-capable modes. Initialize NVS or mount the
chosen FAT volume, then call `open()`. The API does not start a background task
or create global settings instances at boot.

The existing `runtime_settings` API stores NVS records and remains independently
configurable. This library provides a separate typed JSON store over either backend.

## SDK reference

The adapter uses the standard VFS/POSIX file operations exposed after mounting a
FAT volume. ESP-IDF documents mount ownership, short filenames and synchronization
options in its [FAT filesystem guide](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/storage/fatfs.html).
