#pragma once
#include <PersistentSettings.h>
#include <esp_log.h>
#include <limits>

namespace persistent_settings_example {
namespace ps = espos::persistent_settings;
inline bool checked(const char* operation, ps::Result result) {
    if (result == ps::Result::Ok) return true;
    ESP_LOGE("settings_example", "%s: %s", operation, ps::resultName(result));
    return false;
}
inline bool run(ps::Store& settings) {
    const auto opened = settings.open();
    if (opened != ps::Result::Ok && opened != ps::Result::Missing)
        return checked("open", opened);

    // Seed once. Subsequent boots retain values changed by the application.
    if (opened == ps::Result::Missing) {
        constexpr auto deferred = ps::WriteMode::Deferred;
        if (!checked("label", settings.set("label", "ESP-OS device", deferred)) ||
            !checked("volume", settings.set("volume", 75, deferred)) ||
            !checked("gain", settings.set("gain", 0.75, deferred)) ||
            !checked("enabled", settings.set("enabled", true, deferred)) ||
            !checked("alarm", settings.set("alarm", ps::TimeOfDay{7, 30, 0}, deferred)) ||
            !checked("date", settings.set("start_date", ps::Date{2026, 12, 3}, deferred)) ||
            !checked("timestamp", settings.set("last_sync", ps::Timestamp{0}, deferred)) ||
            !checked("duration", settings.set("retry", ps::Duration{10000}, deferred)) ||
            !checked("defaults commit", settings.commit())) return false;
    }

    std::uint64_t boots = 0;
    if (!checked("read boot count", settings.getOr("boot_count", boots, std::uint64_t{0}))) return false;
    if (boots == std::numeric_limits<std::uint64_t>::max()) {
        ESP_LOGE("settings_example", "Boot counter exhausted");
        return false;
    }
    if (!checked("save boot count", settings.set("boot_count", boots + 1))) return false;

    int volume = 0;
    double gain = 0;
    ps::TimeOfDay alarm;
    auto label = grasp::makeString(grasp::Placement::PreferExternal);
    if (!checked("read volume", settings.get("volume", volume)) ||
        !checked("read gain", settings.get("gain", gain)) ||
        !checked("read alarm", settings.get("alarm", alarm)) ||
        !checked("read label", settings.get("label", label))) return false;
    ESP_LOGI("settings_example", "Boot %llu: %s, volume=%d, gain=%.3f, alarm=%02u:%02u:%02u",
             static_cast<unsigned long long>(boots + 1), label.c_str(), volume,
             gain, alarm.hour, alarm.minute, alarm.second);
    return true;
}
} // namespace persistent_settings_example
