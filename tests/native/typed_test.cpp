#include "TestSupport.h"
#include <cmath>

using namespace test;
using namespace ps;

void typedRoundTrip() {
    MemoryStorage media;
    {
        Store store(media);
        std::int64_t untouched = 71;
        expect(store.get("signed", untouched), Result::NotReady, "get before open");
        check(untouched == 71, "not-ready getter changed its output");
        expect(store.set("signed", -1), Result::NotReady, "set before open");
        expect(store.open(), Result::Missing, "new store reports Missing");
        check(media.writes == 0 && media.syncs == 0, "opening missing storage wrote defaults");
        expect(store.set("minimum", std::numeric_limits<std::int64_t>::min(), WriteMode::Deferred), Result::Ok, "signed minimum");
        expect(store.set("maximum", std::numeric_limits<std::int64_t>::max(), WriteMode::Deferred), Result::Ok, "signed maximum");
        expect(store.set("unsigned", std::numeric_limits<std::uint64_t>::max(), WriteMode::Deferred), Result::Ok, "unsigned maximum");
        expect(store.set("positive-signed", std::int64_t{42}, WriteMode::Deferred), Result::Ok, "positive signed tag");
        expect(store.set("real", 1.23456789012345, WriteMode::Deferred), Result::Ok, "double value");
        expect(store.set("largest-real", std::numeric_limits<double>::max(), WriteMode::Deferred), Result::Ok, "maximum finite double");
        expect(store.set("flag", true, WriteMode::Deferred), Result::Ok, "boolean");
        expect(store.set("message", "caf\xc3\xa9 \xe6\x97\xa5\xe6\x9c\xac \xf0\x9f\x98\x80", WriteMode::Deferred), Result::Ok, "valid multilingual UTF-8");
        expect(store.set("empty", "", WriteMode::Deferred), Result::Ok, "empty string");
        expect(store.set("time", TimeOfDay{23, 59, 59}, WriteMode::Deferred), Result::Ok, "time of day");
        expect(store.set("date", Date{2000, 2, 29}, WriteMode::Deferred), Result::Ok, "Gregorian leap date");
        expect(store.set("timestamp", Timestamp{std::numeric_limits<std::int64_t>::min()}, WriteMode::Deferred), Result::Ok, "signed epoch milliseconds");
        expect(store.set("duration", Duration{std::numeric_limits<std::int64_t>::max()}, WriteMode::Deferred), Result::Ok, "duration milliseconds");
        check(media.writes == 0, "deferred setters performed I/O");
        auto pending = state(store);
        check(pending.ready && pending.dirty && pending.keyCount == 13, "deferred state lost keys");
        expect(store.commit(), Result::Ok, "batch commit");
        check(media.writes == 1 && media.syncs == 1, "batch was not one snapshot and durability barrier");
        check(!state(store).dirty && state(store).generation == 1, "committed state incorrect");
        expect(store.commit(), Result::Ok, "idempotent clean commit");
        check(media.writes == 1, "clean commit needlessly rewrote flash");
    }
    media.crash();
    Store reopened(media);
    expect(reopened.open(), Result::Ok, "reopen committed data");
    std::int64_t signedValue{};
    std::uint64_t unsignedValue{};
    double real{};
    bool flag{};
    String string;
    TimeOfDay time;
    Date date;
    Timestamp timestamp;
    Duration duration;
    expect(reopened.get("minimum", signedValue), Result::Ok, "read signed minimum");
    check(signedValue == std::numeric_limits<std::int64_t>::min(), "signed minimum changed");
    expect(reopened.get("maximum", signedValue), Result::Ok, "read signed maximum");
    check(signedValue == std::numeric_limits<std::int64_t>::max(), "signed maximum changed");
    expect(reopened.get("unsigned", unsignedValue), Result::Ok, "read unsigned maximum");
    check(unsignedValue == std::numeric_limits<std::uint64_t>::max(), "unsigned maximum lost precision");
    expect(reopened.get("real", real), Result::Ok, "read real");
    check(real == 1.23456789012345, "double round trip lost precision");
    expect(reopened.get("largest-real", real), Result::Ok, "read largest real");
    check(real == std::numeric_limits<double>::max(), "largest finite double changed");
    float narrowReal = 12.5F;
    expect(reopened.get("largest-real", narrowReal), Result::OutOfRange, "double-to-float overflow");
    check(narrowReal == 12.5F, "float overflow changed caller output");
    expect(reopened.get("real", narrowReal), Result::Ok, "finite float conversion");
    check(narrowReal == static_cast<float>(1.23456789012345), "finite float conversion changed value");
    expect(reopened.get("flag", flag), Result::Ok, "read boolean"); check(flag, "boolean changed");
    expect(reopened.get("message", string), Result::Ok, "read UTF-8");
    check(text(string) == "caf\xc3\xa9 \xe6\x97\xa5\xe6\x9c\xac \xf0\x9f\x98\x80", "UTF-8 changed");
    expect(reopened.get("empty", string), Result::Ok, "read empty string"); check(string.empty(), "empty string changed");
    expect(reopened.get("time", time), Result::Ok, "read time"); check(time == TimeOfDay{23,59,59}, "time changed");
    expect(reopened.get("date", date), Result::Ok, "read date"); check(date == Date{2000,2,29}, "date changed");
    expect(reopened.get("timestamp", timestamp), Result::Ok, "read timestamp");
    check(timestamp.milliseconds == std::numeric_limits<std::int64_t>::min(), "timestamp changed");
    expect(reopened.get("duration", duration), Result::Ok, "read duration");
    check(duration.milliseconds == std::numeric_limits<std::int64_t>::max(), "duration changed");

    signedValue = 812; unsignedValue = 913; real = 7.5; flag = false;
    expect(reopened.get("unsigned", signedValue), Result::TypeMismatch, "unsigned not silently signed"); check(signedValue == 812, "type mismatch changed signed output");
    expect(reopened.get("positive-signed", unsignedValue), Result::TypeMismatch, "signed not silently unsigned"); check(unsignedValue == 913, "signed tag was lost after JSON reload");
    expect(reopened.get("flag", real), Result::TypeMismatch, "boolean not a number"); check(real == 7.5, "type mismatch changed double");
    expect(reopened.get("minimum", flag), Result::TypeMismatch, "integer not boolean"); check(!flag, "type mismatch changed bool");
    std::int8_t narrow = 11;
    expect(reopened.get("maximum", narrow), Result::OutOfRange, "narrow signed overflow"); check(narrow == 11, "overflow changed narrow output");
    std::uint8_t byte = 12;
    expect(reopened.get("unsigned", byte), Result::OutOfRange, "narrow unsigned overflow"); check(byte == 12, "overflow changed byte output");
    expect(reopened.getOr("absent", signedValue, std::int64_t{-9}), Result::Ok, "missing fallback"); check(signedValue == -9, "default was not returned");
    signedValue = 18;
    expect(reopened.getOr("flag", signedValue, std::int64_t{-9}), Result::TypeMismatch, "fallback must not hide type mismatch"); check(signedValue == 18, "type mismatch defaulted");
    expect(reopened.getOr("absent-string", string, "fallback UTF-8"), Result::Ok, "string fallback"); check(text(string) == "fallback UTF-8", "string fallback changed");
}

void invalidValuesAndLimits() {
    MemoryStorage media;
    Store store(media);
    expect(store.open(), Result::Missing, "new empty store");
    expect(store.set("stable", 7), Result::Ok, "seed stable value");
    const auto before = media.durable;
    for (double value : {std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()})
        expect(store.set("invalid", value), Result::InvalidValue, "nonfinite double rejected");
    for (auto value : {TimeOfDay{24,0,0}, TimeOfDay{0,60,0}, TimeOfDay{0,0,60}})
        expect(store.set("invalid", value), Result::InvalidValue, "invalid time rejected");
    for (auto value : {Date{1900,2,29}, Date{2023,2,29}, Date{2024,4,31}, Date{2024,0,1}, Date{2024,13,1}, Date{2024,1,0}, Date{0,1,1}, Date{10000,1,1}})
        expect(store.set("invalid", value), Result::InvalidValue, "invalid Gregorian date rejected");
    expect(store.set("invalid", static_cast<const char*>(nullptr)), Result::InvalidValue, "null string rejected");
    for (std::string value : {std::string("\xc0\xaf",2), std::string("\xed\xa0\x80",3), std::string("\xf4\x90\x80\x80",4), std::string("\xe2\x82",2)})
        expect(store.set("invalid", std::string_view(value)), Result::InvalidValue, "malformed UTF-8 rejected");
    check(media.durable == before, "rejected values modified durable data");
    expect(store.set("leap", Date{2024,2,29}), Result::Ok, "ordinary leap year accepted");
    for (std::string_view key : {"", "bad\nkey", "bad\x7fkey"})
        expect(store.set(key, 1), Result::InvalidArgument, "unsafe key rejected");
    for (std::string_view key : {"../escape", "a/b", "a\\b", "has space"})
        expect(store.set(key, 1), Result::Ok, "JSON keys are data and never storage paths");
    expect(store.set(std::string_view("\xc0\xaf", 2), 1), Result::InvalidArgument, "invalid UTF-8 key rejected");
    expect(store.set("embedded", std::string_view("a\0b", 3)), Result::Ok, "embedded NUL is valid string data");
    String embedded; expect(store.get("embedded", embedded), Result::Ok, "read embedded NUL string");
    check(embedded.size() == 3 && embedded[1] == '\0', "JSON string data was truncated at NUL");

    MemoryStorage boundedMedia;
    Limits limits; limits.maxKeys = 2; limits.maxKeyBytes = 4; limits.maxStringBytes = 4;
    Store bounded(boundedMedia, limits);
    expect(bounded.open(), Result::Missing, "bounded store opens");
    expect(bounded.set("abcd", "1234", WriteMode::Deferred), Result::Ok, "exact key/string boundary");
    expect(bounded.set("abcde", 1), Result::LimitExceeded, "long key rejected");
    expect(bounded.set("b", "12345"), Result::LimitExceeded, "long string rejected");
    expect(bounded.set("b", 1, WriteMode::Deferred), Result::Ok, "second key");
    expect(bounded.set("c", 2), Result::LimitExceeded, "excess key rejected");
    expect(bounded.set("b", 3, WriteMode::Deferred), Result::Ok, "replacement at capacity");
    check(state(bounded).keyCount == 2, "limit rejection changed key count");
    expect(bounded.commit(), Result::Ok, "bounded commit");
    expect(bounded.erase("abcd"), Result::Ok, "durable erase");
    String missing("unchanged"); expect(bounded.get("abcd", missing), Result::NotFound, "erased key missing"); check(text(missing) == "unchanged", "missing getter changed output");
    expect(bounded.erase("none"), Result::NotFound, "erase absent key");
    expect(bounded.clear(WriteMode::Deferred), Result::Ok, "deferred clear"); check(state(bounded).dirty, "clear not dirty");
    expect(bounded.commit(), Result::Ok, "clear persisted");
    Store reopened(boundedMedia, limits); expect(reopened.open(), Result::Ok, "reopen empty snapshot"); check(state(reopened).keyCount == 0, "cleared keys returned");
}

int main() {
    try { typedRoundTrip(); invalidValuesAndLimits(); std::cout << "PERSISTENT_TYPED_OK checks=" << checks << '\n'; return 0; }
    catch (const std::exception& error) { std::cerr << "typed: " << error.what() << '\n'; return 1; }
}
