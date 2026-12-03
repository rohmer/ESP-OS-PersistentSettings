#include "TestSupport.h"
#include <fat_filesystem/Volume.h>

using namespace test;
using namespace ps;

void actualDiskReopen(const std::filesystem::path& base) {
    Directory directory(base);
    espos::fat::Volume volume;
    volume.testMount(directory.path.string());
    const auto unrelated = directory.path / "user.txt";
    writeFile(unrelated, "application-owned file must survive\n");
    {
        const auto& borrowed = volume;
        FatStorage adapter(borrowed, "SETTINGS/APP", "prefs");
        expect(adapter.ready(), Result::Ok, "FAT adapter ready");
        Store store(adapter);
        expect(store.open(), Result::Missing, "no existing FAT files");
        check(!std::filesystem::exists(directory.path / "SETTINGS"), "opening missing data created directories");
        expect(store.set("answer", 42), Result::Ok, "durable real-file write");
        expect(store.set("../outside", "JSON keys do not form paths"), Result::Ok, "key containing path-like data");
        expect(store.set("greeting", "caf\xc3\xa9", WriteMode::Deferred), Result::Ok, "deferred UTF-8");
        expect(store.set("leap", Date{2024,2,29}, WriteMode::Deferred), Result::Ok, "deferred date");
        expect(store.commit(), Result::Ok, "batch saved to host files");
    }
    check(std::filesystem::is_regular_file(directory.path / "SETTINGS/APP/prefs0.jsn") &&
          std::filesystem::is_regular_file(directory.path / "SETTINGS/APP/prefs1.jsn"), "8.3 dual-slot files absent");
    {
        FatStorage adapter(volume, "SETTINGS/APP", "prefs");
        Store reopened(adapter);
        expect(reopened.open(), Result::Ok, "new adapter/Store reopens actual disk");
        int answer{}; String greeting; Date date;
        expect(reopened.get("answer", answer), Result::Ok, "disk integer"); check(answer == 42, "disk integer changed");
        expect(reopened.get("greeting", greeting), Result::Ok, "disk UTF-8"); check(text(greeting) == "caf\xc3\xa9", "disk UTF-8 changed");
        expect(reopened.get("leap", date), Result::Ok, "disk date"); check(date == Date{2024,2,29}, "disk date changed");
        expect(reopened.erase("greeting"), Result::Ok, "disk erase");
    }
    {
        FatStorage adapter(volume, "SETTINGS/APP", "prefs");
        Store reopened(adapter); expect(reopened.open(), Result::Ok, "disk reopen after erase");
        String value("retained"); expect(reopened.get("greeting", value), Result::NotFound, "disk erase persisted"); check(text(value) == "retained", "absent disk value changed output");
        expect(reopened.clear(), Result::Ok, "disk clear");
    }
    {
        FatStorage adapter(volume, "SETTINGS/APP", "prefs");
        Store reopened(adapter); expect(reopened.open(), Result::Ok, "disk empty snapshot reopens"); check(state(reopened).keyCount == 0, "disk clear not durable");
    }
    check(readFile(unrelated) == "application-owned file must survive\n", "settings operations touched unrelated file");
}

void mediaStateAndPaths(const std::filesystem::path& base) {
    Directory directory(base);
    espos::fat::Volume volume;
    FatStorage unavailable(volume);
    expect(unavailable.ready(), Result::NotReady, "unmounted volume rejected");
    expect(unavailable.write(0, "x"), Result::NotReady, "write on unmounted volume rejected");
    volume.testMount(directory.path.string());
    FatStorage adapter(volume);
    expect(adapter.write(0, "raw file bytes"), Result::Ok, "raw adapter write");
    expect(adapter.sync(0), Result::Ok, "real host durability barrier");
    grasp::Buffer output(4);
    check(!output.empty(), "buffer fixture allocation");
    std::memcpy(output.data(), "keep", 4);
    expect(adapter.read(0, output, 3), Result::LimitExceeded, "adapter maximum read bound");
    check(output.size() == 4 && std::memcmp(output.data(), "keep", 4) == 0, "limited read changed output");
    expect(adapter.read(1, output, 128), Result::Missing, "missing file status");
    check(output.size() == 4 && std::memcmp(output.data(), "keep", 4) == 0, "missing read changed output");
    expect(adapter.read(2, output, 128), Result::InvalidArgument, "slot bound read");
    expect(adapter.write(2, "x"), Result::InvalidArgument, "slot bound write");
    expect(adapter.sync(2), Result::InvalidArgument, "slot bound sync");
    const auto before = readFile(directory.path / "prefs0.jsn");
    volume.testMount(directory.path.string(), espos::fat::Backend::FlashReadOnly);
    expect(adapter.ready(), Result::ReadOnly, "adapter requires a writable mounted volume");
    expect(adapter.read(0, output, 128), Result::ReadOnly, "read-only adapter is rejected consistently");
    check(output.size() == 4 && std::memcmp(output.data(), "keep", 4) == 0, "rejected read-only access changed output");
    expect(adapter.write(0, "replacement"), Result::ReadOnly, "read-only write rejected");
    expect(adapter.sync(0), Result::ReadOnly, "read-only sync rejected");
    check(readFile(directory.path / "prefs0.jsn") == before, "read-only write altered data");
    volume.testUnmount();
    expect(adapter.read(0, output, 128), Result::NotReady, "adapter observes later unmount");
    volume.testMount(directory.path.string());
    for (std::string_view path : {"..", "../outside", "A/../B", "/absolute", "A//B", "A\\B", "A:", "TOOLONGDIR", "a.1234", "A/"}) {
        FatStorage unsafe(volume, path);
        expect(unsafe.ready(), Result::InvalidArgument, "unsafe relative FAT directory rejected");
        expect(unsafe.write(0, "must not escape"), Result::InvalidArgument, "unsafe directory cannot write");
    }
    for (std::string_view prefix : {"", "1234567", ".", "..", "a/b", "a\\b", "a b", "caf\xc3\xa9"}) {
        FatStorage unsafe(volume, {}, prefix);
        expect(unsafe.ready(), Result::InvalidArgument, "unsafe FAT prefix rejected");
        expect(unsafe.write(0, "must not escape"), Result::InvalidArgument, "unsafe prefix cannot write");
    }
    FatStorage obstruction(volume, "BLOCK");
    writeFile(directory.path / "BLOCK", "existing file");
    expect(obstruction.write(0, "x"), Result::IoError, "directory obstructed by file reports I/O error");
    check(readFile(directory.path / "BLOCK") == "existing file", "directory creation replaced user file");
}

int main(int argc, char** argv) {
    try {
        check(argc == 2, "pass an owned test-fixture parent directory");
        actualDiskReopen(argv[1]); mediaStateAndPaths(argv[1]);
        std::cout << "PERSISTENT_FAT_HOST_DISK_OK checks=" << checks << '\n'; return 0;
    } catch (const std::exception& error) { std::cerr << "fat: " << error.what() << '\n'; return 1; }
}
