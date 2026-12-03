#include <PersistentSettings.h>
#include <fat_filesystem/Volume.h>
#include <esp_log.h>
#include <esp_system.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <grasp/json/Json.h>
#include <sdkconfig.h>
#include <cstdio>
#include <cstring>
#include <new>
#include <string_view>

namespace ps = espos::persistent_settings;
static_assert(CONFIG_COMPILER_CXX_EXCEPTIONS_EMG_POOL_SIZE > 0, "Recovery needs the SDK's finite emergency exception pool");
namespace {
unsigned checks{};
bool check(bool condition, const char* message) {
    ++checks;
    if (!condition) ESP_LOGE("settings_contract", "FAIL: %s", message);
    return condition;
}
bool expected(ps::Result result, ps::Result wanted, const char* message) {
    ++checks;
    if (result == wanted) return true;
    ESP_LOGE("settings_contract", "FAIL: %s expected=%s actual=%s", message, ps::resultName(wanted), ps::resultName(result));
    return false;
}
struct Recording final : ps::Storage {
    ps::Storage& storage;
    unsigned recent{};
    explicit Recording(ps::Storage& value) : storage(value) {}
    ps::Result read(unsigned slot, grasp::Buffer& out, std::size_t maximum) noexcept override { return storage.read(slot, out, maximum); }
    ps::Result write(unsigned slot, std::string_view data) noexcept override { recent = slot; return storage.write(slot, data); }
    ps::Result sync(unsigned slot) noexcept override { return storage.sync(slot); }
};
bool prime(ps::Storage& media, int value) {
    ps::Store store(media);
    const auto opened = store.open();
    if (!check(opened == ps::Result::Missing || opened == ps::Result::Ok, "prime opens only new/valid data")) return false;
    return expected(store.set("reboot", value), ps::Result::Ok, "prime durable reboot value");
}
bool verifyReboot(ps::Storage& media, int wanted) {
    ps::Store store(media);
    if (!expected(store.open(), ps::Result::Ok, "reopen after actual esp_restart")) return false;
    int value = -1;
    return expected(store.get("reboot", value), ps::Result::Ok, "reboot value exists") && check(value == wanted, "value persisted across actual reset");
}
bool exercise(ps::Storage& raw) {
    Recording media(raw);
    {
        ps::Store writer(media);
        const auto opened = writer.open();
        if (!check(opened == ps::Result::Missing || opened == ps::Result::Ok, "fault test opens valid storage")) return false;
        if (!expected(writer.set("answer", 10), ps::Result::Ok, "older generation") ||
            !expected(writer.set("answer", 20), ps::Result::Ok, "newer generation")) return false;
    }
    grasp::Buffer original;
    if (!expected(raw.read(media.recent, original, 32768), ps::Result::Ok, "read exact native snapshot")) return false;
    const std::string_view saved(static_cast<const char*>(original.data()), original.size());
    // Syntactically valid changed value, stale checksum: the previous slot wins.
    auto* bytes = static_cast<char*>(original.data());
    const auto at = saved.find("\"v\":20");
    if (!check(at != std::string_view::npos, "native snapshot contains expected value")) return false;
    bytes[at + 4] = '3';
    if (!expected(raw.write(media.recent, saved), ps::Result::Ok, "inject checksum corruption") ||
        !expected(raw.sync(media.recent), ps::Result::Ok, "sync injected corruption")) return false;
    {
        ps::Store recovered(raw);
        int value{};
        if (!expected(recovered.open(), ps::Result::Ok, "recover older real SDK snapshot") ||
            !expected(recovered.get("answer", value), ps::Result::Ok, "recover value") ||
            !check(value == 10, "checksum-corrupted newest slot was rejected")) return false;
    }
    bytes[at + 4] = '2';
    if (!expected(raw.write(media.recent, saved), ps::Result::Ok, "restore valid fixture") ||
        !expected(raw.sync(media.recent), ps::Result::Ok, "sync restored fixture")) return false;
    constexpr std::string_view future = "{\"version\":2,\"futureSchema\":[1,2,3]}";
    if (!expected(raw.write(media.recent, future), ps::Result::Ok, "write future schema") ||
        !expected(raw.sync(media.recent), ps::Result::Ok, "sync future schema")) return false;
    {
        ps::Store reader(raw);
        if (!expected(reader.open(), ps::Result::UnsupportedVersion, "future version fails closed on real SDK")) return false;
    }
    if (!expected(raw.write(media.recent, saved), ps::Result::Ok, "restore after future test") ||
        !expected(raw.sync(media.recent), ps::Result::Ok, "sync restore")) return false;
    ps::Store reopened(raw);
    if (!expected(reopened.open(), ps::Result::Ok, "final reopen") ||
        !expected(reopened.set("date", ps::Date{2024,2,29}, ps::WriteMode::Deferred), ps::Result::Ok, "native date") ||
        !expected(reopened.set("time", ps::TimeOfDay{23,59,59}, ps::WriteMode::Deferred), ps::Result::Ok, "native time") ||
        !expected(reopened.commit(), ps::Result::Ok, "native batch commit")) return false;
    return expected(reopened.clear(), ps::Result::Ok, "clear own JSON values only");
}
bool run() {
    // The library must not initialize or erase NVS itself.
    ps::NvsStorage beforeInit("pst_pre");
    if (!expected(beforeInit.open(), ps::Result::NotReady, "caller owns NVS initialization")) return false;
    if (!check(nvs_flash_init() == ESP_OK, "initialize fresh test-image NVS without erase")) return false;
    nvs_handle_t control{};
    if (!check(nvs_open("pst_control", NVS_READWRITE, &control) == ESP_OK, "open test control namespace")) return false;
    std::uint8_t phase{};
    const auto phaseResult = nvs_get_u8(control, "phase", &phase);
    if (!check(phaseResult == ESP_OK || phaseResult == ESP_ERR_NVS_NOT_FOUND, "read test phase")) { nvs_close(control); return false; }
    espos::fat::Volume volume;
    auto mount = espos::fat::defaultMountConfig();
    mount.format_if_mount_failed = true; // Explicitly isolated test image only.
    if (!check(volume.mountFlash("/pstore", "settings", mount) == ESP_OK, "mount dedicated writable FAT test partition")) { nvs_close(control); return false; }
    {
        ps::NvsStorage nvsReboot("pst_main");
        ps::FatStorage fatReboot(volume, {}, "reboot");
        if (!phase) {
            if (!prime(nvsReboot, 12345) || !prime(fatReboot, 54321) ||
                !check(nvs_set_u8(control, "phase", 1) == ESP_OK && nvs_commit(control) == ESP_OK, "persist reset phase")) { nvs_close(control); return false; }
            nvs_close(control);
            ESP_LOGI("settings_contract", "PERSISTENT_SETTINGS_RESET_PHASE1");
            std::fflush(stdout);
            esp_restart();
        }
        if (!verifyReboot(nvsReboot, 12345) || !verifyReboot(fatReboot, 54321)) { nvs_close(control); return false; }
    }
    nvs_handle_t unrelated{};
    if (!check(nvs_open("pst_fault", NVS_READWRITE, &unrelated) == ESP_OK, "open unrelated-key fixture")) { nvs_close(control); return false; }
    if (!check(nvs_set_u32(unrelated, "unrelated", 0x12345678U) == ESP_OK && nvs_commit(unrelated) == ESP_OK, "seed unrelated native NVS key")) { nvs_close(unrelated); nvs_close(control); return false; }
    {
        ps::NvsStorage nativeNvs("pst_fault");
        const auto& borrowedVolume = volume;
        ps::FatStorage nativeFat(borrowedVolume, "TESTS", "fault");
        if (!exercise(nativeNvs) || !exercise(nativeFat)) { nvs_close(unrelated); nvs_close(control); return false; }
    }
    std::uint32_t sentinel{};
    const bool kept = nvs_get_u32(unrelated, "unrelated", &sentinel) == ESP_OK && sentinel == 0x12345678U;
    nvs_close(unrelated);
    if (!check(kept, "settings clear preserved unrelated SDK key")) { nvs_close(control); return false; }
    bool caught{};
    try { throw std::bad_alloc(); } catch (const std::bad_alloc&) { caught = true; }
    if (!check(caught, "actual SDK exception runtime unwinds rather than aborting")) { nvs_close(control); return false; }
    if (!grasp::supports(grasp::Placement::RequireExternal)) {
        bool allocationCaught{};
        try { auto strict = grasp::json::Document<grasp::Placement::RequireExternal>::object(); (void)strict; }
        catch (const std::bad_alloc&) { allocationCaught = true; }
        if (!check(allocationCaught, "real Grasp JSON allocation failure unwinds through SDK runtime")) { nvs_close(control); return false; }
    }
    if (!check(nvs_set_u8(control, "phase", 2) == ESP_OK && nvs_commit(control) == ESP_OK, "persist completed test phase")) { nvs_close(control); return false; }
    nvs_close(control);
    return check(volume.unmount() == ESP_OK, "unmount after all adapter handles/files are closed");
}
} // namespace

extern "C" void app_main() {
    if (run()) ESP_LOGI("settings_contract", "PERSISTENT_SETTINGS_FIRMWARE_PASS checks=%u backends=NVS+FAT reboot=verified exceptions=verified", checks);
    else ESP_LOGE("settings_contract", "PERSISTENT_SETTINGS_FIRMWARE_FAIL checks=%u", checks);
}
