#include "TestSupport.h"
#include <nvs.h>

using namespace test;
using namespace ps;

void reopenAndIsolation() {
    fake_nvs::reset();
    fake_nvs::committed["nvs:main"]["unrelated"] = "keep this native key";
    {
        NvsStorage adapter("main");
        check(fake_nvs::opens == 0 && fake_nvs::sets == 0, "NVS constructor performed SDK calls");
        Store store(adapter); expect(store.open(), Result::Missing, "new NVS snapshots absent");
        check(fake_nvs::sets == 0 && fake_nvs::commits == 0, "missing Store wrote defaults to NVS");
        expect(store.set("answer", 42, WriteMode::Deferred), Result::Ok, "NVS deferred integer");
        expect(store.set("word", "hello", WriteMode::Deferred), Result::Ok, "NVS deferred text");
        check(fake_nvs::sets == 0, "deferred NVS set touched SDK");
        expect(store.commit(), Result::Ok, "NVS batch commit");
        check(fake_nvs::sets == 1 && fake_nvs::commits == 1, "NVS batch did not use one blob and commit");
    }
    check(fake_nvs::handles.empty() && fake_nvs::opens == fake_nvs::closes, "NVS adapter leaked a handle");
    {
        NvsStorage adapter("main"); Store reopened(adapter); expect(reopened.open(), Result::Ok, "NVS reopen on a fresh native handle");
        int answer{}; String word;
        expect(reopened.get("answer", answer), Result::Ok, "NVS integer"); check(answer == 42, "NVS integer changed");
        expect(reopened.get("word", word), Result::Ok, "NVS text"); check(text(word) == "hello", "NVS text changed");
        expect(reopened.clear(), Result::Ok, "NVS JSON clear");
    }
    check(fake_nvs::committed["nvs:main"]["unrelated"] == "keep this native key", "clear erased unrelated NVS key");
    {
        NvsStorage other("other"); Store store(other); expect(store.open(), Result::Missing, "different namespace is isolated");
        expect(store.set("answer", 9), Result::Ok, "different namespace value");
        NvsStorage partition("main", "prefs", "alternate"); Store isolated(partition);
        expect(isolated.open(), Result::Missing, "different partition is isolated");
        expect(isolated.set("answer", 81), Result::Ok, "alternate partition value");
    }
    check(fake_nvs::handles.empty(), "namespace handles leaked");
}

void SDKFailuresAndBounds() {
    fake_nvs::reset(false);
    NvsStorage unopened("main");
    expect(unopened.open(), Result::NotReady, "caller must initialize NVS");
    check(fake_nvs::sets == 0 && fake_nvs::commits == 0, "adapter initialized or erased NVS behind caller");
    fake_nvs::initialized = true;
    const std::pair<esp_err_t, Result> errors[]{
        {ESP_ERR_NO_MEM, Result::NoMemory}, {ESP_ERR_NVS_READ_ONLY, Result::ReadOnly},
        {ESP_ERR_NOT_ALLOWED, Result::ReadOnly}, {ESP_ERR_NVS_REMOVE_FAILED, Result::IoError},
        {ESP_ERR_NVS_TYPE_MISMATCH, Result::Corrupt},
        {ESP_ERR_NVS_NOT_ENOUGH_SPACE, Result::NoSpace}, {ESP_ERR_NVS_NO_FREE_PAGES, Result::NoSpace},
        {ESP_ERR_NVS_PART_NOT_FOUND, Result::NotReady}, {ESP_ERR_NVS_NEW_VERSION_FOUND, Result::UnsupportedVersion},
        {ESP_ERR_NVS_INVALID_NAME, Result::InvalidArgument}, {ESP_FAIL, Result::IoError},
    };
    for (const auto& [error, expectedResult] : errors) {
        fake_nvs::openError = error;
        expect(unopened.open(), expectedResult, "NVS open status mapping");
    }
    fake_nvs::openError = ESP_OK;
    expect(unopened.open(), Result::Ok, "retry successful open");
    expect(unopened.write(0, "existing blob"), Result::Ok, "raw NVS write");
    expect(unopened.sync(0), Result::Ok, "raw NVS commit");
    grasp::Buffer output(4); check(!output.empty(), "NVS output allocation"); std::memcpy(output.data(), "keep", 4);
    expect(unopened.read(0, output, 2), Result::LimitExceeded, "query bound checked before blob allocation");
    check(output.size() == 4 && std::memcmp(output.data(), "keep", 4) == 0, "bound failure changed NVS output");
    for (const auto& [error, expectedResult] : errors) {
        fake_nvs::queryError = error;
        expect(unopened.read(0, output, 1024), expectedResult, "NVS query failure mapping");
        check(output.size() == 4 && std::memcmp(output.data(), "keep", 4) == 0, "query failure changed NVS output");
    }
    fake_nvs::queryError = ESP_OK; fake_nvs::readError = ESP_FAIL;
    expect(unopened.read(0, output, 1024), Result::IoError, "second blob read failure");
    check(output.size() == 4 && std::memcmp(output.data(), "keep", 4) == 0, "second read failure changed output");
    fake_nvs::readError = ESP_OK; fake_nvs::shortRead = true;
    expect(unopened.read(0, output, 1024), Result::IoError, "blob changed between size query and read");
    check(output.size() == 4 && std::memcmp(output.data(), "keep", 4) == 0, "short read changed output");
    fake_nvs::shortRead = false;
    expect(unopened.read(2, output, 1024), Result::InvalidArgument, "NVS read slot bound");
    expect(unopened.write(2, "x"), Result::InvalidArgument, "NVS write slot bound");
    expect(unopened.sync(2), Result::InvalidArgument, "NVS sync slot bound");
    for (const auto& [error, expectedResult] : errors) {
        fake_nvs::setError = error; expect(unopened.write(1, "x"), expectedResult, "NVS setter failure mapping");
        fake_nvs::setError = ESP_OK; fake_nvs::commitError = error; expect(unopened.sync(0), expectedResult, "NVS commit failure mapping");
    }
    fake_nvs::commitError = ESP_OK;
    fake_nvs::openError = ESP_OK;
    fake_nvs::queryError = ESP_ERR_NVS_NOT_FOUND;
    expect(unopened.read(0, output, 1024), Result::Missing, "only missing read keys become Missing");
    fake_nvs::queryError = ESP_OK;
    fake_nvs::setError = ESP_ERR_NVS_NOT_FOUND;
    expect(unopened.write(0, "x"), Result::IoError, "unexpected setter missing status is not an empty store");
    fake_nvs::setError = ESP_OK;
    fake_nvs::commitError = ESP_ERR_NVS_NOT_FOUND;
    expect(unopened.sync(0), Result::IoError, "unexpected commit missing status is I/O failure");
    fake_nvs::commitError = ESP_OK;
    unopened.close(); check(fake_nvs::handles.empty(), "explicit NVS close leaked handle");
    fake_nvs::openError = ESP_ERR_NVS_NOT_FOUND;
    expect(unopened.open(), Result::NotReady, "cannot open namespace must not be treated as empty store");
    fake_nvs::openError = ESP_OK;
    for (std::string_view name : {"", "name/escape", "../path", "has space", "abcdefghijklmnop"}) {
        const auto calls = fake_nvs::opens;
        NvsStorage invalid(name); expect(invalid.open(), Result::InvalidArgument, "invalid NVS namespace rejected");
        check(fake_nvs::opens == calls, "invalid namespace reached SDK");
    }
    for (std::string_view prefix : {"", "../escape", "has space", "123456789012345"}) {
        NvsStorage invalid("valid", prefix);
        expect(invalid.open(), Result::InvalidArgument, "invalid NVS prefix rejected");
    }
    for (std::string_view partition : {"", "../escape", "has space", "12345678901234567"}) {
        NvsStorage invalid("valid", "prefs", partition);
        expect(invalid.open(), Result::InvalidArgument, "invalid NVS partition rejected");
    }
    {
        NvsStorage boundary("123456789012345", "12345678901234", "1234567890123456");
        expect(boundary.write(1, "boundary"), Result::Ok, "maximum portable NVS name lengths");
        check(fake_nvs::lastKey == "123456789012341", "longest blob key exceeded or changed 15-byte SDK limit");
        expect(boundary.sync(1), Result::Ok, "boundary blob commit");
    }
    {
        fake_nvs::readOnly = true;
        NvsStorage readonly("readonly");
        expect(readonly.open(), Result::ReadOnly, "read-only NVS cannot be opened as writable");
        fake_nvs::readOnly = false;
    }
}

void committedFailureAndTornBlob() {
    fake_nvs::reset();
    {
        NvsStorage adapter("fault"); Store store(adapter);
        expect(store.open(), Result::Missing, "new NVS fault store"); expect(store.set("answer", 10), Result::Ok, "NVS old generation");
        fake_nvs::commitError = ESP_FAIL;
        expect(store.set("answer", 20), Result::IoError, "NVS commit failure surfaced");
        int old{}; expect(store.get("answer", old), Result::Ok, "in-memory value after failed NVS commit"); check(old == 10, "failed commit changed live value");
    }
    fake_nvs::commitError = ESP_OK;
    {
        NvsStorage adapter("fault"); Store reopened(adapter); expect(reopened.open(), Result::Ok, "reopen after uncommitted NVS handle closes");
        int old{}; expect(reopened.get("answer", old), Result::Ok, "old committed blob"); check(old == 10, "uncommitted NVS blob survived handle close");
        fake_nvs::tornWrite = 11;
        expect(reopened.set("answer", 30), Result::Corrupt, "acknowledged torn blob rejected by exact readback");
    }
    fake_nvs::tornWrite.reset();
    {
        NvsStorage adapter("fault"); Store reopened(adapter); expect(reopened.open(), Result::Ok, "older NVS slot recovers torn newer blob");
        int old{}; expect(reopened.get("answer", old), Result::Ok, "old NVS recovery value"); check(old == 10, "torn NVS blob replaced valid snapshot");
    }
    check(fake_nvs::handles.empty(), "fault paths leaked NVS handles");
}

int main() {
    try { reopenAndIsolation(); SDKFailuresAndBounds(); committedFailureAndTornBlob(); std::cout << "PERSISTENT_NVS_SDK_OK checks=" << checks << '\n'; return 0; }
    catch (const std::exception& error) { std::cerr << "nvs: " << error.what() << '\n'; return 1; }
}
