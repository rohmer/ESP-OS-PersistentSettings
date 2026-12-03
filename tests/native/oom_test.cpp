#include "TestSupport.h"
#include <esp_heap_caps.h>

using namespace test;
using namespace ps;

void emptyHeap() {
    check(fake_heap_caps_allocations.empty() && fake_heap_caps_sizes.empty(), "production Grasp allocations leaked");
}
void restoreHeap() {
    fake_heap_caps_fail_external = false;
    fake_heap_caps_fail_internal = false;
    fake_heap_caps_fail_at_attempt = 0;
}
MemoryStorage seed() {
    MemoryStorage media;
    { Store store(media); expect(store.open(), Result::Missing, "seed open"); expect(store.set("answer", 42), Result::Ok, "seed commit"); }
    emptyHeap();
    return media;
}

void mutationAllocationFailures() {
    auto baseline = seed();
    const std::string message(384, 'm');
    std::size_t attempts{};
    {
        auto media = baseline;
        Store store(media); expect(store.open(), Result::Ok, "measure setter open");
        fake_heap_caps_reset();
        expect(store.set("long-key-which-requires-a-separate-allocation", std::string_view(message)), Result::Ok, "measure setter");
        attempts = fake_heap_caps_attempts;
        check(fake_heap_caps_external_attempts > 0, "JSON never attempted PSRAM through actual Grasp");
    }
    emptyHeap();
    check(attempts > 5 && attempts < 2048, "unexpected setter allocation workload");
    std::size_t failures{};
    for (std::size_t index = 1; index <= attempts; ++index) {
        auto media = baseline;
        {
            Store store(media); expect(store.open(), Result::Ok, "failpoint setter open");
            const auto previous = state(store);
            fake_heap_caps_reset();
            // Failing one preferred-external request must also exhaust its
            // internal fallback to exercise recoverable allocation errors.
            fake_heap_caps_fail_internal = true;
            fake_heap_caps_fail_at_attempt = index;
            const auto result = store.set("long-key-which-requires-a-separate-allocation", std::string_view(message));
            restoreHeap();
            check(result == Result::NoMemory || result == Result::Ok, "allocation failure escaped its public Result contract");
            if (result == Result::NoMemory) {
                ++failures;
                const auto after = state(store);
                check(after.generation == previous.generation && after.keyCount == previous.keyCount && after.dirty == previous.dirty,
                      "NoMemory setter changed prior state");
                int answer{}; expect(store.get("answer", answer), Result::Ok, "read old value after OOM"); check(answer == 42, "OOM changed old value");
                // Verification can fail after write+sync. The old RAM state
                // remains intact, but a reopened store may see the complete
                // unacknowledged candidate. Neither corrupt nor partial data
                // is acceptable in either case.
                Store reopened(media); expect(reopened.open(), Result::Ok, "reopen after uncertain OOM commit");
                String output;
                const auto found = reopened.get("long-key-which-requires-a-separate-allocation", output);
                check(found == Result::NotFound || found == Result::Ok, "uncertain OOM commit broke snapshot types");
                if (found == Result::Ok) check(text(output) == message && state(reopened).keyCount == 2, "uncertain commit persisted partial values");
                else check(state(reopened).keyCount == 1, "failed candidate partially appeared");
            } else {
                String output; expect(store.get("long-key-which-requires-a-separate-allocation", output), Result::Ok, "fallback success value"); check(text(output) == message, "fallback success corrupted data");
            }
        }
        emptyHeap();
    }
    check(failures > 5, "late mutation allocation failures were not exercised");
    std::cout << "setter_allocation_failpoints=" << attempts << " recoverable_failures=" << failures << '\n';
}

void reloadAndGetterFailures() {
    auto baseline = seed();
    {
        Store added(baseline); expect(added.open(), Result::Ok, "add long persisted text");
        expect(added.set("text", std::string_view(std::string(512, 'x'))), Result::Ok, "persist long text");
    }
    emptyHeap();
    std::size_t attempts{};
    {
        Store measured(baseline); expect(measured.open(), Result::Ok, "load measure");
        fake_heap_caps_reset(); expect(measured.reload(), Result::Ok, "measure reload"); attempts = fake_heap_caps_attempts;
    }
    emptyHeap();
    check(attempts > 5 && attempts < 4096, "unexpected parser allocation workload");
    std::size_t failures{};
    for (std::size_t index = 1; index <= attempts; ++index) {
        {
            Store reader(baseline); expect(reader.open(), Result::Ok, "OOM reader initial load");
            expect(reader.set("answer", 99, WriteMode::Deferred), Result::Ok, "retained pending edit");
            fake_heap_caps_reset(); fake_heap_caps_fail_internal = true; fake_heap_caps_fail_at_attempt = index;
            const auto result = reader.reload(); restoreHeap();
            check(result == Result::NoMemory || result == Result::Ok, "parser OOM returned wrong category");
            int value{}; expect(reader.get("answer", value), Result::Ok, "read after reload allocation failure");
            if (result == Result::NoMemory) {
                ++failures; check(value == 99 && state(reader).dirty, "failed reload lost pending state");
            } else check(value == 42 && !state(reader).dirty, "successful reload did not restore disk");
        }
        emptyHeap();
    }
    check(failures > 5, "late parser allocation failures not exercised");
    {
        Store reader(baseline); expect(reader.open(), Result::Ok, "getter reader");
        String output("original output");
        fake_heap_caps_reset(); fake_heap_caps_fail_at_attempt = 1;
        expect(reader.get("text", output), Result::NoMemory, "string getter allocation failure"); restoreHeap();
        check(text(output) == "original output", "failed getter changed caller-owned output");
    }
    emptyHeap();
    std::cout << "reload_allocation_failpoints=" << attempts << " recoverable_failures=" << failures << '\n';
}

void unavailableHeapsAndFallback() {
    MemoryStorage media;
    {
        Store unavailable(media);
        fake_heap_caps_reset(); fake_heap_caps_fail_external = true; fake_heap_caps_fail_internal = true;
        expect(unavailable.open(), Result::NoMemory, "initial allocation exhaustion"); restoreHeap();
        check(!state(unavailable).ready && media.writes == 0, "failed initialization reset data or became ready");
    }
    emptyHeap();
    {
        fake_heap_caps_reset(); fake_heap_caps_fail_external = true;
        Store fallback(media); expect(fallback.open(), Result::Missing, "internal fallback initialization");
        expect(fallback.set("message", std::string_view(std::string(256, 'f'))), Result::Ok, "internal fallback mutation");
        check(fake_heap_caps_external_attempts > 0 && fake_heap_caps_internal_attempts > 0, "expected PSRAM-to-internal fallback not observed");
        restoreHeap();
    }
    emptyHeap();
}

int main() {
    try {
        emptyHeap(); fake_heap_caps_reset();
        mutationAllocationFailures(); reloadAndGetterFailures(); unavailableHeapsAndFallback();
        std::cout << "PERSISTENT_REAL_GRASP_OOM_OK checks=" << checks << '\n'; return 0;
    } catch (const std::exception& error) { restoreHeap(); std::cerr << "oom: " << error.what() << '\n'; return 1; }
}
