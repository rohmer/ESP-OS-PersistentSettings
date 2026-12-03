#include "TestSupport.h"
#include <grasp/json/Json.h>

using namespace test;
using namespace ps;
using Json = nlohmann::json;

// Independent table-driven IEEE CRC32, checked against the standard test vector.
std::uint32_t crc(std::string_view bytes) {
    std::array<std::uint32_t, 256> table{};
    for (unsigned index = 0; index < table.size(); ++index) {
        std::uint32_t value = index;
        for (unsigned bit = 0; bit < 8; ++bit) value = (value >> 1) ^ ((value & 1U) ? 0xedb88320U : 0U);
        table[index] = value;
    }
    std::uint32_t value = 0xffffffffU;
    for (unsigned char byte : bytes) value = table[(value ^ byte) & 255U] ^ (value >> 8);
    return value ^ 0xffffffffU;
}
std::string snapshot(Json body) {
    body.erase("crc32");
    body["crc32"] = crc(body.dump());
    return body.dump();
}
Json body(std::uint64_t generation = 1) {
    return {{"version", 1}, {"generation", generation}, {"values", {{"answer", {{"t", "s64"}, {"v", 42}}}}}};
}
void replaceOne(std::string& value, std::string_view old, std::string_view replacement) {
    const auto at = value.find(old);
    check(at != std::string::npos, "corruption fixture insertion anchor missing");
    value.replace(at, old.size(), replacement);
}

void recoveryAndTornMedia() {
    check(crc("123456789") == 0xcbf43926U, "CRC fixture disagrees with IEEE test vector");
    MemoryStorage media;
    {
        Store writer(media); expect(writer.open(), Result::Missing, "new media");
        expect(writer.set("answer", 10), Result::Ok, "first snapshot");
        expect(writer.set("answer", 20), Result::Ok, "second snapshot");
    }
    const auto newest = media.lastWrite;
    const auto newestBytes = *media.files[newest];
    check(media.files[0] && media.files[1], "snapshots do not alternate slots");
    for (std::size_t length = 0; length < newestBytes.size(); ++length) {
        auto broken = media;
        broken.damage(newest, newestBytes.substr(0, length));
        Store reader(broken); expect(reader.open(), Result::Ok, "recover every truncated newer snapshot");
        int value = -1; expect(reader.get("answer", value), Result::Ok, "recovered key");
        check(value == 10 && state(reader).generation == 1, "torn newest snapshot hid last durable snapshot");
    }
    const auto versionPosition = newestBytes.find("\"version\":1") + std::string_view("\"version\":").size();
    for (std::size_t offset = 0; offset < newestBytes.size(); ++offset) {
        if (offset == versionPosition) continue; // Future versions intentionally fail closed.
        auto bytes = newestBytes; bytes[offset] = static_cast<char>(static_cast<unsigned char>(bytes[offset]) ^ 1U);
        auto broken = media; broken.damage(newest, bytes);
        Store reader(broken); expect(reader.open(), Result::Ok, "recover byte-corrupted newer snapshot");
        int value{}; expect(reader.get("answer", value), Result::Ok, "recovered checksum key");
        check(value == 10, "checksum corruption was accepted as newer data");
    }

    MemoryStorage baseline;
    { Store seed(baseline); expect(seed.open(), Result::Missing, "seed missing"); expect(seed.set("answer", 10), Result::Ok, "seed durable"); }
    auto probe = baseline;
    { Store writer(probe); expect(writer.open(), Result::Ok, "probe open"); expect(writer.set("answer", 77), Result::Ok, "probe next snapshot"); }
    const auto nextLength = probe.files[probe.lastWrite]->size();
    for (std::size_t prefix = 0; prefix < nextLength; ++prefix) {
        auto cut = baseline; cut.writeBudget = prefix;
        {
            Store writer(cut); expect(writer.open(), Result::Ok, "fault writer open");
            expect(writer.set("answer", 77, WriteMode::Deferred), Result::Ok, "pending edit");
            expect(writer.commit(), Result::IoError, "torn write reports I/O failure");
            check(cut.syncs == baseline.syncs, "failed write attempted a durability barrier");
        }
        cut.crash();
        Store reopened(cut); expect(reopened.open(), Result::Ok, "post-crash open");
        int value{}; expect(reopened.get("answer", value), Result::Ok, "post-crash value"); check(value == 10, "failed write lost old durable value");
    }
}

void malformedSnapshotsAndVersions() {
    for (auto future : {2, 999}) {
        MemoryStorage media;
        media.damage(0, snapshot(body()));
        auto newer = body(2); newer["version"] = future;
        media.damage(1, snapshot(newer));
        Store reader(media); expect(reader.open(), Result::UnsupportedVersion, "future version must not downgrade to stale slot");
        check(media.writes == 0, "future version silently reset snapshots");
    }
    {
        auto future = body(2); future["version"] = 2;
        Json nested = Json::array();
        for (unsigned depth = 0; depth < 40; ++depth) nested = Json::array({nested});
        future["values"] = nested;
        MemoryStorage media; media.damage(0, snapshot(body())); media.damage(1, snapshot(future));
        Store reader(media); expect(reader.open(), Result::UnsupportedVersion, "deep future schema must not fall back to old data");
    }
    std::vector<Json> invalid;
    auto add = [&](Json value) { invalid.push_back(std::move(value)); };
    auto changed = body(); changed["extra"] = 1; add(changed);
    changed = body(); changed["generation"] = 0; add(changed);
    changed = body(); changed["generation"] = -1; add(changed);
    changed = body(); changed["values"] = Json::array(); add(changed);
    changed = body(); changed["values"]["answer"]["t"] = "unknown-type"; add(changed);
    changed = body(); changed["values"]["answer"]["v"] = "forty-two"; add(changed);
    changed = body(); changed["values"]["answer"]["extra"] = true; add(changed);
    changed = body(); changed["values"]["answer"] = {{"t", "time"}, {"v", {24, 0, 0}}}; add(changed);
    changed = body(); changed["values"]["answer"] = {{"t", "date"}, {"v", {1900, 2, 29}}}; add(changed);
    changed = body(); changed["values"]["answer"] = {{"t", "s64"}, {"v", std::numeric_limits<std::uint64_t>::max()}}; add(changed);
    for (const auto& document : invalid) {
        MemoryStorage media; media.damage(0, snapshot(document));
        Store reader(media); expect(reader.open(), Result::Corrupt, "CRC-valid but structurally invalid snapshot");
        check(media.writes == 0, "invalid snapshot was automatically replaced");
    }
    for (auto raw : {std::string("not json"), std::string("{}"), std::string("[]"), std::string("null"), std::string("{\"version\":1")}) {
        MemoryStorage media; media.damage(0, raw);
        Store reader(media); expect(reader.open(), Result::Corrupt, "malformed snapshot rejected");
    }
    // Checksums match the collapsed DOM, so these fail only when duplicate
    // properties themselves are rejected instead of silently keeping the last.
    for (unsigned level = 0; level < 3; ++level) {
        auto duplicate = snapshot(body());
        if (level == 0) replaceOne(duplicate, "\"version\":1", "\"version\":1,\"version\":1");
        if (level == 1) replaceOne(duplicate, "\"answer\":{\"t\":\"s64\",\"v\":42}", "\"answer\":{\"t\":\"s64\",\"v\":42},\"answer\":{\"t\":\"s64\",\"v\":42}");
        if (level == 2) replaceOne(duplicate, "\"t\":\"s64\"", "\"t\":\"s64\",\"t\":\"s64\"");
        MemoryStorage media; media.damage(0, duplicate);
        Store reader(media); expect(reader.open(), Result::Corrupt, "duplicate JSON properties rejected at every object level");
    }
    MemoryStorage conflict; conflict.damage(0, snapshot(body(8)));
    auto other = body(8); other["values"]["answer"]["v"] = 99; conflict.damage(1, snapshot(other));
    Store ambiguous(conflict); expect(ambiguous.open(), Result::Corrupt, "same generation conflicting snapshots rejected");
    MemoryStorage identical; identical.damage(0, snapshot(body(8))); identical.damage(1, snapshot(body(8)));
    Store duplicates(identical); expect(duplicates.open(), Result::Ok, "identical same-generation redundant slots");
}

void configuredBoundsAndGenerationExhaustion() {
    std::vector<Limits> invalid;
    Limits limits;
    limits.maxBytes = 127; invalid.push_back(limits);
    limits = {}; limits.maxBytes = 1048577; invalid.push_back(limits);
    limits = {}; limits.maxKeys = 0; invalid.push_back(limits);
    limits = {}; limits.maxKeys = 4097; invalid.push_back(limits);
    limits = {}; limits.maxKeyBytes = 0; invalid.push_back(limits);
    limits = {}; limits.maxKeyBytes = 256; invalid.push_back(limits);
    limits = {}; limits.maxStringBytes = limits.maxBytes + 1; invalid.push_back(limits);
    limits = {}; limits.maxDepth = 0; invalid.push_back(limits);
    limits = {}; limits.maxDepth = 33; invalid.push_back(limits);
    for (const auto& bad : invalid) {
        MemoryStorage media; Store reader(media, bad);
        expect(reader.open(), Result::InvalidArgument, "invalid limits rejected before I/O");
        check(media.reads == 0 && media.writes == 0, "invalid limits touched storage");
    }
    limits = {}; limits.maxBytes = 128; limits.maxStringBytes = 128;
    MemoryStorage boundedMedia; Store bounded(boundedMedia, limits);
    expect(bounded.open(), Result::Missing, "small valid byte budget");
    expect(bounded.set("large", std::string_view(std::string(100, 'x'))), Result::LimitExceeded, "encoded envelope byte limit");
    check(boundedMedia.writes == 0 && state(bounded).keyCount == 0, "oversized serialized mutation changed state");
    boundedMedia.damage(0, std::string(129, 'x'));
    expect(bounded.reload(), Result::LimitExceeded, "over-limit read fails closed");
    MemoryStorage deepMedia; auto deep = body(); Json nested = 0;
    for (unsigned depth = 0; depth < 100; ++depth) nested = Json::array({nested});
    deep["values"]["answer"]["v"] = nested; deepMedia.damage(0, snapshot(deep));
    Store deepReader(deepMedia); expect(deepReader.open(), Result::LimitExceeded, "deep document rejected without stack exhaustion");
    for (unsigned cap = 0; cap < 4; ++cap) {
        Limits lowered;
        Json old = {{"version",1},{"generation",1},{"values",{{"a",{{"t","s64"},{"v",1}}}}}};
        Json newer = old; newer["generation"] = 2;
        if (cap == 0) { lowered.maxKeys = 1; newer["values"]["b"] = {{"t","s64"},{"v",2}}; }
        if (cap == 1) { lowered.maxKeyBytes = 3; newer["values"]["longer"] = {{"t","s64"},{"v",2}}; }
        if (cap == 2) { lowered.maxStringBytes = 3; newer["values"]["a"] = {{"t","string"},{"v","longer string"}}; }
        if (cap == 3) { lowered.maxDepth = 3; newer["values"]["a"] = {{"t","time"},{"v",{12,30,0}}}; }
        MemoryStorage media; media.damage(0, snapshot(old)); media.damage(1, snapshot(newer));
        Store reader(media, lowered);
        expect(reader.open(), Result::LimitExceeded, "lowered caps must not silently recover stale smaller snapshot");
        check(media.writes == 0 && !state(reader).ready, "limit breach initialized or overwrote unreadable data");
    }
    MemoryStorage finalMedia; finalMedia.damage(0, snapshot(body(std::numeric_limits<std::uint64_t>::max())));
    Store final(finalMedia); expect(final.open(), Result::Ok, "last representable generation readable");
    expect(final.set("answer", 123), Result::OutOfRange, "generation cannot wrap");
    check(finalMedia.writes == 0 && state(final).generation == std::numeric_limits<std::uint64_t>::max(), "generation exhaustion changed durable state");
}

void ioFailuresAndReload() {
    MemoryStorage media;
    Store store(media); expect(store.open(), Result::Missing, "new fault store");
    expect(store.set("answer", 10), Result::Ok, "fault seed");
    for (Result failure : {Result::IoError, Result::NoSpace, Result::ReadOnly}) {
        media.writeFailure = failure;
        const auto previous = media.durable;
        expect(store.set("answer", 20), failure, "durable failure propagated");
        check(media.durable == previous, "failed write modified durable slots");
    }
    media.writeFailure = Result::Ok;
    media.writeFailure = Result::IoError;
    expect(store.erase("answer"), Result::IoError, "failed erase reports storage failure");
    expect(store.clear(), Result::IoError, "failed clear reports storage failure");
    check(state(store).keyCount == 1, "failed erase/clear changed live state");
    media.writeFailure = Result::Ok;
    media.syncFailure = Result::IoError;
    expect(store.set("answer", 30), Result::IoError, "flush barrier error propagated");
    media.crash(); media.syncFailure = Result::Ok;
    expect(store.reload(), Result::Ok, "reload after failed durability barrier");
    int value{}; expect(store.get("answer", value), Result::Ok, "old value after barrier failure"); check(value == 10, "failed sync falsely became durable");
    expect(store.set("answer", 88, WriteMode::Deferred), Result::Ok, "reload pending edit");
    media.readFailure = Result::IoError;
    expect(store.reload(), Result::IoError, "failed reload reports I/O");
    expect(store.get("answer", value), Result::Ok, "pending data survives failed reload"); check(value == 88 && state(store).dirty, "failed reload discarded pending edit");
    media.readFailure = Result::Ok;
    expect(store.reload(), Result::Ok, "successful reload discards deferred edit");
    expect(store.get("answer", value), Result::Ok, "reloaded durable value"); check(value == 10 && !state(store).dirty, "reload did not restore durable state");
    for (Result failure : {Result::IoError, Result::NoMemory, Result::LimitExceeded}) {
        auto unreadable = media; unreadable.readFailure = failure; unreadable.unreadableSlot = 1;
        Store reader(unreadable); expect(reader.open(), failure, "unreadable peer slot must fail closed rather than assume stale data");
    }
    Result reentry = Result::Ok;
    media.onWrite = [&] { int ignored{}; reentry = store.get("answer", ignored); };
    expect(store.set("answer", 91), Result::Ok, "outer commit with reentry");
    expect(reentry, Result::Busy, "same-store backend reentry rejected");
}

int main() {
    try { recoveryAndTornMedia(); malformedSnapshotsAndVersions(); configuredBoundsAndGenerationExhaustion(); ioFailuresAndReload(); std::cout << "PERSISTENT_RECOVERY_OK checks=" << checks << '\n'; return 0; }
    catch (const std::exception& error) { std::cerr << "recovery: " << error.what() << '\n'; return 1; }
}
