#include "PersistentSettings.h"
#include <grasp/Allocation.h>
#include <grasp/json/Json.h>
#include <algorithm>
#include <cstring>
#include <new>
#include <utility>

namespace espos::persistent_settings {
namespace {
using J = grasp::json::Document<grasp::Placement::PreferExternal>;
using Text = J::string_t;
enum Kind : unsigned {
    Clear,
    Signed,
    Unsigned,
    Real,
    Boolean,
    TextValue,
    Time,
    CalendarDate,
    Stamp,
    Span,
    Erase
};
constexpr const char *tags[]{"",       "s64",  "u64",  "f64",       "bool",
                             "string", "time", "date", "timestamp", "duration"};
struct Guard {
    std::atomic_flag &flag;
    bool held;
    explicit Guard(std::atomic_flag &value) noexcept
        : flag(value), held(!flag.test_and_set(std::memory_order_acquire)) {
    }
    ~Guard() {
        if (held)
            flag.clear(std::memory_order_release);
    }
};
bool utf8(std::string_view text) noexcept {
    for (std::size_t i = 0; i < text.size();) {
        const auto first = static_cast<unsigned char>(text[i++]);
        if (first < 0x80)
            continue;
        unsigned extra{}, code{}, minimum{};
        if (first >= 0xc2 && first <= 0xdf) {
            extra = 1;
            code = first & 31;
            minimum = 0x80;
        } else if (first >= 0xe0 && first <= 0xef) {
            extra = 2;
            code = first & 15;
            minimum = 0x800;
        } else if (first >= 0xf0 && first <= 0xf4) {
            extra = 3;
            code = first & 7;
            minimum = 0x10000;
        } else
            return false;
        if (extra > text.size() - i)
            return false;
        while (extra--) {
            const auto c = static_cast<unsigned char>(text[i++]);
            if ((c & 0xc0) != 0x80)
                return false;
            code = (code << 6) | (c & 63);
        }
        if (code < minimum || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
            return false;
    }
    return true;
}
Result keyResult(std::string_view key, const Limits &limits) noexcept {
    if (key.empty() || !utf8(key))
        return Result::InvalidArgument;
    if (key.size() > limits.maxKeyBytes)
        return Result::LimitExceeded;
    for (unsigned char c : key)
        if (c < 32 || c == 127)
            return Result::InvalidArgument;
    return Result::Ok;
}
bool validLimits(const Limits &l) noexcept {
    return l.maxBytes >= 128 && l.maxBytes <= 1048576 && l.maxKeys && l.maxKeys <= 4096 && l.maxKeyBytes &&
           l.maxKeyBytes <= 255 && l.maxStringBytes <= l.maxBytes && l.maxDepth && l.maxDepth <= 32;
}
bool valid(TimeOfDay t) noexcept {
    return t.hour < 24 && t.minute < 60 && t.second < 60;
}
bool valid(Date d) noexcept {
    if (d.year < 1 || d.year > 9999 || d.month < 1 || d.month > 12 || d.day < 1)
        return false;
    constexpr unsigned days[]{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = d.year % 4 == 0 && (d.year % 100 != 0 || d.year % 400 == 0);
    return d.day <= days[d.month - 1] + (d.month == 2 && leap ? 1u : 0u);
}
bool signedNumber(const J &j, std::int64_t &out) {
    if (j.is_number_unsigned()) {
        const auto v = j.get<std::uint64_t>();
        if (v > INT64_MAX)
            return false;
        out = static_cast<std::int64_t>(v);
        return true;
    }
    if (!j.is_number_integer())
        return false;
    out = j.get<std::int64_t>();
    return true;
}
bool unsignedNumber(const J &j, std::uint64_t &out) {
    if (j.is_number_unsigned()) {
        out = j.get<std::uint64_t>();
        return true;
    }
    if (!j.is_number_integer())
        return false;
    const auto v = j.get<std::int64_t>();
    if (v < 0)
        return false;
    out = static_cast<std::uint64_t>(v);
    return true;
}
std::string_view view(const J &j) {
    const auto &s = j.get_ref<const Text &>();
    return {s.data(), s.size()};
}
bool validEntry(const J &entry, const Limits &limits) {
    if (!entry.is_object() || entry.size() != 2 || !entry.contains("t") || !entry.contains("v") ||
        !entry["t"].is_string())
        return false;
    const auto tag = view(entry["t"]);
    const auto &v = entry["v"];
    std::int64_t s{};
    std::uint64_t u{};
    if (tag == "s64" || tag == "timestamp" || tag == "duration")
        return signedNumber(v, s);
    if (tag == "u64")
        return unsignedNumber(v, u);
    if (tag == "f64")
        return v.is_number_float() && std::isfinite(v.get<double>());
    if (tag == "bool")
        return v.is_boolean();
    if (tag == "string")
        return v.is_string() && view(v).size() <= limits.maxStringBytes && utf8(view(v));
    if (!v.is_array() || v.size() != 3)
        return false;
    std::uint64_t a{}, b{}, c{};
    if (tag == "time")
        return unsignedNumber(v[0], a) && unsignedNumber(v[1], b) && unsignedNumber(v[2], c) && a < 24 &&
               b < 60 && c < 60;
    if (tag == "date")
        return signedNumber(v[0], s) && s >= 1 && s <= 9999 && unsignedNumber(v[1], b) && b <= 12 &&
               unsignedNumber(v[2], c) && c <= 31 &&
               valid(Date{static_cast<int>(s), static_cast<unsigned>(b), static_cast<unsigned>(c)});
    return false;
}
Result valuesResult(const J &values, const Limits &limits) {
    if (!values.is_object())
        return Result::Corrupt;
    if (values.size() > limits.maxKeys)
        return Result::LimitExceeded;
    for (auto it = values.begin(); it != values.end(); ++it) {
        const auto key = keyResult({it.key().data(), it.key().size()}, limits);
        if (key != Result::Ok)
            return key == Result::LimitExceeded ? key : Result::Corrupt;
        const auto &item = it.value();
        if (item.is_object() && item.contains("t") && item["t"].is_string() && view(item["t"]) == "string" &&
            item.contains("v") && item["v"].is_string() && view(item["v"]).size() > limits.maxStringBytes)
            return Result::LimitExceeded;
        if (!validEntry(item, limits))
            return Result::Corrupt;
    }
    return Result::Ok;
}
bool boundedDepth(const J &value, unsigned depth, unsigned maximum) {
    if (!value.is_structured())
        return true;
    if (depth > maximum)
        return false;
    for (const auto &child : value)
        if (!boundedDepth(child, depth + 1, maximum))
            return false;
    return true;
}
std::uint32_t crc32(std::string_view bytes) noexcept {
    std::uint32_t crc = 0xffffffffu;
    for (unsigned char byte : bytes) {
        crc ^= byte;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return crc ^ 0xffffffffu;
}
// The SAX builder bounds nesting before constructing nested DOM values and
// checks object membership BEFORE insertion so duplicate keys cannot disappear.
struct Sax final : nlohmann::json_sax<J> {
    struct Frame {
        J *value;
        Text key{};
        bool pending{};
    };
    J root;
    grasp::Vector<Frame> stack{grasp::Allocator<Frame>{grasp::Placement::PreferExternal}};
    const Limits &limits;
    bool hasRoot{};
    Result error{Result::Corrupt};
    explicit Sax(const Limits &l) : limits(l) {
    }
    J *append(J value) {
        if (stack.empty()) {
            if (hasRoot)
                return nullptr;
            root = std::move(value);
            hasRoot = true;
            return &root;
        }
        auto &f = stack.back();
        if (f.value->size() >= std::max<std::size_t>(limits.maxKeys, 8)) {
            error = Result::LimitExceeded;
            return nullptr;
        }
        if (f.value->is_array()) {
            f.value->push_back(std::move(value));
            return &f.value->back();
        }
        if (!f.pending)
            return nullptr;
        auto &node = (*f.value)[f.key];
        node = std::move(value);
        f.pending = false;
        return &node;
    }
    bool null() override {
        return append(nullptr) != nullptr;
    }
    bool boolean(bool v) override {
        return append(v) != nullptr;
    }
    bool number_integer(number_integer_t v) override {
        return append(v) != nullptr;
    }
    bool number_unsigned(number_unsigned_t v) override {
        return append(v) != nullptr;
    }
    bool number_float(number_float_t v, const string_t &) override {
        return std::isfinite(v) && append(v) != nullptr;
    }
    // nlohmann also instantiates its binary-reader dispatch, whose diagnostic
    // token uses std::string even for a Grasp-allocated JSON specialization.
    bool number_float(number_float_t v, const std::string &) {
        return std::isfinite(v) && append(v) != nullptr;
    }
    bool number_float(number_float_t v, const char *) {
        return std::isfinite(v) && append(v) != nullptr;
    }
    bool string(string_t &v) override {
        if (v.size() > std::max<std::size_t>(limits.maxStringBytes, 32)) {
            error = Result::LimitExceeded;
            return false;
        }
        return append(J(std::move(v))) != nullptr;
    }
    bool binary(binary_t &) override {
        return false;
    }
    bool start(bool object) {
        if (stack.size() >= limits.maxDepth) {
            error = Result::LimitExceeded;
            return false;
        }
        auto *node = append(object ? J::object() : J::array());
        if (!node)
            return false;
        stack.push_back(Frame{node});
        return true;
    }
    bool start_object(std::size_t) override {
        return start(true);
    }
    bool key(string_t &name) override {
        if (name.size() > std::max<std::size_t>(limits.maxKeyBytes, 32)) {
            error = Result::LimitExceeded;
            return false;
        }
        if (stack.empty() || !stack.back().value->is_object() || stack.back().pending ||
            stack.back().value->contains(name))
            return false;
        stack.back().key = std::move(name);
        stack.back().pending = true;
        return true;
    }
    bool end_object() override {
        if (stack.empty() || stack.back().pending)
            return false;
        stack.pop_back();
        return true;
    }
    bool start_array(std::size_t) override {
        return start(false);
    }
    bool end_array() override {
        if (stack.empty())
            return false;
        stack.pop_back();
        return true;
    }
    bool parse_error(std::size_t, const std::string &, const nlohmann::detail::exception &) override {
        return false;
    }
};
struct Loaded {
    J values;
    std::uint64_t generation{};
    Result result{Result::Missing};
};
// On a bounded DOM rejection, recognize a syntactically valid future format
// without constructing its unknown/deeper value tree. Otherwise an older valid
// slot could cause a future-version snapshot to be overwritten as "corrupt".
struct VersionSax final : nlohmann::json_sax<J> {
    unsigned depth{};
    bool rootObject{}, pending{}, seen{};
    std::uint64_t version{};
    bool scalar() {
        if (depth == 1 && pending) {
            pending = false;
            return false;
        }
        return true;
    }
    bool null() override {
        return scalar();
    }
    bool boolean(bool) override {
        return scalar();
    }
    bool number_integer(number_integer_t value) override {
        if (depth == 1 && pending) {
            pending = false;
            if (value < 0)
                return false;
            version = static_cast<std::uint64_t>(value);
            seen = true;
        }
        return true;
    }
    bool number_unsigned(number_unsigned_t value) override {
        if (depth == 1 && pending) {
            pending = false;
            version = value;
            seen = true;
        }
        return true;
    }
    bool number_float(number_float_t, const string_t &) override {
        return scalar();
    }
    bool number_float(number_float_t, const std::string &) {
        return scalar();
    }
    bool number_float(number_float_t, const char *) {
        return scalar();
    }
    bool string(string_t &) override {
        return scalar();
    }
    bool binary(binary_t &) override {
        return false;
    }
    bool start_object(std::size_t) override {
        if (!depth)
            rootObject = true;
        if (!scalar())
            return false;
        ++depth;
        return true;
    }
    bool key(string_t &name) override {
        if (depth == 1 && name == "version") {
            if (seen || pending)
                return false;
            pending = true;
        }
        return true;
    }
    bool end_object() override {
        if (!depth)
            return false;
        --depth;
        return true;
    }
    bool start_array(std::size_t) override {
        if (!scalar())
            return false;
        ++depth;
        return true;
    }
    bool end_array() override {
        if (!depth)
            return false;
        --depth;
        return true;
    }
    bool parse_error(std::size_t, const std::string &, const nlohmann::detail::exception &) override {
        return false;
    }
};
Result decode(std::string_view text, const Limits &limits, Loaded &output) {
    if (text.empty() || text.size() > limits.maxBytes)
        return text.empty() ? Result::Corrupt : Result::LimitExceeded;
    Sax sax(limits);
    if (!J::sax_parse(text.begin(), text.end(), &sax) || !sax.hasRoot || !sax.stack.empty()) {
        VersionSax version;
        if (J::sax_parse(text.begin(), text.end(), &version) && version.rootObject && version.seen &&
            version.version != 1)
            return Result::UnsupportedVersion;
        return sax.error;
    }
    auto &doc = sax.root;
    std::uint64_t version{}, generation{}, checksum{};
    if (!doc.is_object() || !doc.contains("version") || !unsignedNumber(doc["version"], version))
        return Result::Corrupt;
    if (version != 1)
        return Result::UnsupportedVersion;
    if (doc.size() != 4 || !doc.contains("generation") || !doc.contains("values") || !doc.contains("crc32") ||
        !unsignedNumber(doc["generation"], generation) || !generation ||
        !unsignedNumber(doc["crc32"], checksum) || checksum > UINT32_MAX)
        return Result::Corrupt;
    const auto checked = valuesResult(doc["values"], limits);
    if (checked != Result::Ok)
        return checked;
    doc.erase("crc32");
    const auto canonical = doc.dump();
    if (crc32({canonical.data(), canonical.size()}) != checksum)
        return Result::Corrupt;
    output.values = std::move(doc["values"]);
    output.generation = generation;
    return Result::Ok;
}
Loaded readSlot(Storage &storage, unsigned slot, const Limits &limits) {
    Loaded loaded;
    grasp::Buffer buffer;
    loaded.result = storage.read(slot, buffer, limits.maxBytes);
    if (loaded.result == Result::Ok)
        loaded.result = decode({static_cast<const char *>(buffer.data()), buffer.size()}, limits, loaded);
    return loaded;
}
Result encode(const J &values, std::uint64_t generation, const Limits &limits, Text &output) {
    J doc = J::object();
    doc["version"] = 1u;
    doc["generation"] = generation;
    doc["values"] = values;
    if (!boundedDepth(doc, 1, limits.maxDepth))
        return Result::LimitExceeded;
    auto body = doc.dump();
    doc["crc32"] = crc32({body.data(), body.size()});
    auto bytes = doc.dump();
    if (bytes.size() > limits.maxBytes)
        return Result::LimitExceeded;
    output = std::move(bytes);
    return Result::Ok;
}
Result save(Storage &storage, const Limits &limits, const J &values, std::uint64_t generation, int active,
            unsigned &slot) {
    if (generation == UINT64_MAX)
        return Result::OutOfRange;
    Text bytes;
    auto result = encode(values, generation + 1, limits, bytes);
    if (result != Result::Ok)
        return result;
    slot = active == 0 ? 1u : 0u;
    result = storage.write(slot, {bytes.data(), bytes.size()});
    if (result != Result::Ok)
        return result;
    result = storage.sync(slot);
    if (result != Result::Ok)
        return result;
    // Exact readback also verifies the encoded generation and CRC, without
    // allocating another DOM after the durability barrier.
    grasp::Buffer verified;
    result = storage.read(slot, verified, limits.maxBytes);
    if (result != Result::Ok)
        return result == Result::Missing ? Result::IoError : result;
    if (verified.size() != bytes.size() || std::memcmp(verified.data(), bytes.data(), bytes.size()) != 0)
        return Result::Corrupt;
    return Result::Ok;
}
J entry(unsigned kind, const void *value, const Limits &limits, Result &result) {
    result = Result::Ok;
    if (!value) {
        result = Result::InvalidValue;
        return {};
    }
    J v;
    switch (kind) {
    case Signed:
        v = *static_cast<const std::int64_t *>(value);
        break;
    case Unsigned:
        v = *static_cast<const std::uint64_t *>(value);
        break;
    case Real: {
        const auto d = *static_cast<const double *>(value);
        if (!std::isfinite(d)) {
            result = Result::InvalidValue;
            return {};
        }
        v = d;
        break;
    }
    case Boolean:
        v = *static_cast<const bool *>(value);
        break;
    case TextValue: {
        const auto s = *static_cast<const std::string_view *>(value);
        if (s.size() > limits.maxStringBytes) {
            result = Result::LimitExceeded;
            return {};
        }
        if (!utf8(s)) {
            result = Result::InvalidValue;
            return {};
        }
        v = s.empty() ? Text{} : Text(s.begin(), s.end());
        break;
    }
    case Time: {
        const auto t = *static_cast<const TimeOfDay *>(value);
        if (!valid(t)) {
            result = Result::InvalidValue;
            return {};
        }
        v = J::array({t.hour, t.minute, t.second});
        break;
    }
    case CalendarDate: {
        const auto d = *static_cast<const Date *>(value);
        if (!valid(d)) {
            result = Result::InvalidValue;
            return {};
        }
        v = J::array({d.year, d.month, d.day});
        break;
    }
    case Stamp:
        v = static_cast<const Timestamp *>(value)->milliseconds;
        break;
    case Span:
        v = static_cast<const Duration *>(value)->milliseconds;
        break;
    default:
        result = Result::InvalidArgument;
        return {};
    }
    J item = J::object();
    item["t"] = tags[kind];
    item["v"] = std::move(v);
    return item;
}
} // namespace
struct Store::Impl {
    J values;
    std::uint64_t generation{};
    int active{-1};
    bool dirty{};
};
Store::Store(Storage &storage, Limits limits) noexcept : storage_(storage), limits_(limits) {
}
Store::~Store() noexcept {
    if (impl_) {
        impl_->~Impl();
        grasp::free(impl_);
    }
}
Result Store::open() noexcept {
    return reload();
}
Result Store::reload() noexcept {
    Guard guard(busy_);
    if (!guard.held)
        return Result::Busy;
    if (!validLimits(limits_))
        return Result::InvalidArgument;
    try {
        auto a = readSlot(storage_, 0, limits_);
        auto b = readSlot(storage_, 1, limits_);
        // Do not overwrite a future format or hide an unreadable/newer file.
        for (auto result : {a.result, b.result})
            if (result == Result::UnsupportedVersion)
                return result;
        for (auto result : {a.result, b.result})
            if (result != Result::Ok && result != Result::Missing && result != Result::Corrupt)
                return result;
        Loaded *selected{};
        int active = -1;
        if (a.result == Result::Ok && b.result == Result::Ok) {
            if (a.generation == b.generation && a.values != b.values)
                return Result::Corrupt;
            active = a.generation >= b.generation ? 0 : 1;
            selected = active == 0 ? &a : &b;
        } else if (a.result == Result::Ok) {
            active = 0;
            selected = &a;
        } else if (b.result == Result::Ok) {
            active = 1;
            selected = &b;
        } else if (a.result != Result::Missing || b.result != Result::Missing)
            return Result::Corrupt;
        J replacement = selected ? std::move(selected->values) : J::object();
        if (!impl_) {
            auto *memory = grasp::allocate(grasp::AllocationRequest{.sizeBytes = sizeof(Impl),
                                                                    .placement = grasp::Placement::Internal,
                                                                    .alignment = alignof(Impl)});
            if (!memory)
                return Result::NoMemory;
            try {
                impl_ = new (memory) Impl;
            } catch (...) {
                grasp::free(memory);
                throw;
            }
        }
        impl_->values.swap(replacement);
        impl_->generation = selected ? selected->generation : 0;
        impl_->active = active;
        impl_->dirty = false;
        return selected ? Result::Ok : Result::Missing;
    } catch (const std::bad_alloc &) {
        return Result::NoMemory;
    } catch (...) {
        return Result::Corrupt;
    }
}
Result Store::inspect(State &output) const noexcept {
    Guard guard(busy_);
    if (!guard.held)
        return Result::Busy;
    output = impl_ ? State{true, impl_->dirty, impl_->generation, impl_->values.size()} : State{};
    return Result::Ok;
}
Result Store::commit() noexcept {
    Guard guard(busy_);
    if (!guard.held)
        return Result::Busy;
    if (!impl_)
        return Result::NotReady;
    if (!impl_->dirty)
        return Result::Ok;
    try {
        unsigned slot{};
        const auto result = save(storage_, limits_, impl_->values, impl_->generation, impl_->active, slot);
        if (result == Result::Ok) {
            ++impl_->generation;
            impl_->active = static_cast<int>(slot);
            impl_->dirty = false;
        }
        return result;
    } catch (const std::bad_alloc &) {
        return Result::NoMemory;
    } catch (...) {
        return Result::InvalidValue;
    }
}
Result Store::mutate(std::string_view key, unsigned kind, const void *value, WriteMode mode) noexcept {
    Guard guard(busy_);
    if (!guard.held)
        return Result::Busy;
    if (!impl_)
        return Result::NotReady;
    if (mode != WriteMode::Durable && mode != WriteMode::Deferred)
        return Result::InvalidArgument;
    if (kind != Clear) {
        const auto result = keyResult(key, limits_);
        if (result != Result::Ok)
            return result;
    }
    try {
        Result result{};
        J item;
        if (kind != Clear && kind != Erase) {
            item = entry(kind, value, limits_, result);
            if (result != Result::Ok)
                return result;
        }
        if (kind == Erase && !impl_->values.contains(key))
            return Result::NotFound;
        J candidate = kind == Clear ? J::object() : impl_->values;
        if (kind == Erase) {
            auto it = candidate.find(key);
            candidate.erase(it);
        } else if (kind != Clear) {
            if (!candidate.contains(key) && candidate.size() >= limits_.maxKeys)
                return Result::LimitExceeded;
            candidate[Text(key.begin(), key.end())] = std::move(item);
        }
        if (mode == WriteMode::Deferred) {
            if (impl_->generation == UINT64_MAX)
                return Result::OutOfRange;
            Text bytes;
            result = encode(candidate, impl_->generation + 1, limits_, bytes);
            if (result != Result::Ok)
                return result;
            impl_->values.swap(candidate);
            impl_->dirty = true;
            return Result::Ok;
        }
        unsigned slot{};
        result = save(storage_, limits_, candidate, impl_->generation, impl_->active, slot);
        if (result != Result::Ok)
            return result;
        impl_->values.swap(candidate);
        ++impl_->generation;
        impl_->active = static_cast<int>(slot);
        impl_->dirty = false;
        return Result::Ok;
    } catch (const std::bad_alloc &) {
        return Result::NoMemory;
    } catch (...) {
        return Result::InvalidValue;
    }
}
Result Store::retrieve(std::string_view key, unsigned kind, void *output) const noexcept {
    Guard guard(busy_);
    if (!guard.held)
        return Result::Busy;
    if (!impl_)
        return Result::NotReady;
    const auto checked = keyResult(key, limits_);
    if (checked != Result::Ok)
        return checked;
    try {
        const auto it = impl_->values.find(key);
        if (it == impl_->values.end())
            return Result::NotFound;
        if (view((*it)["t"]) != tags[kind])
            return Result::TypeMismatch;
        const auto &v = (*it)["v"];
        std::int64_t s{};
        std::uint64_t u{};
        switch (kind) {
        case Signed:
            signedNumber(v, s);
            *static_cast<std::int64_t *>(output) = s;
            break;
        case Unsigned:
            unsignedNumber(v, u);
            *static_cast<std::uint64_t *>(output) = u;
            break;
        case Real:
            *static_cast<double *>(output) = v.get<double>();
            break;
        case Boolean:
            *static_cast<bool *>(output) = v.get<bool>();
            break;
        case TextValue: {
            auto &out = *static_cast<String *>(output);
            String staged(out.get_allocator());
            const auto textValue = view(v);
            staged.assign(textValue.data(), textValue.size());
            out.swap(staged);
            break;
        }
        case Time:
            *static_cast<TimeOfDay *>(output) =
                TimeOfDay{v[0].get<unsigned>(), v[1].get<unsigned>(), v[2].get<unsigned>()};
            break;
        case CalendarDate:
            *static_cast<Date *>(output) = Date{v[0].get<int>(), v[1].get<unsigned>(), v[2].get<unsigned>()};
            break;
        case Stamp:
            signedNumber(v, s);
            *static_cast<Timestamp *>(output) = Timestamp{s};
            break;
        case Span:
            signedNumber(v, s);
            *static_cast<Duration *>(output) = Duration{s};
            break;
        default:
            return Result::InvalidArgument;
        }
        return Result::Ok;
    } catch (const std::bad_alloc &) {
        return Result::NoMemory;
    } catch (...) {
        return Result::Corrupt;
    }
}
Result Store::clear(WriteMode m) noexcept {
    return mutate({}, Clear, nullptr, m);
}
Result Store::erase(std::string_view k, WriteMode m) noexcept {
    return mutate(k, Erase, nullptr, m);
}
#define ESPOS_SETTING_TYPE(TYPE, KIND)                                                                       \
    Result Store::set(std::string_view k, TYPE v, WriteMode m) noexcept {                                    \
        return mutate(k, KIND, &v, m);                                                                       \
    }                                                                                                        \
    Result Store::get(std::string_view k, TYPE &v) const noexcept {                                          \
        return retrieve(k, KIND, &v);                                                                        \
    }
ESPOS_SETTING_TYPE(std::int64_t, Signed)
ESPOS_SETTING_TYPE(std::uint64_t, Unsigned)
ESPOS_SETTING_TYPE(double, Real)
ESPOS_SETTING_TYPE(bool, Boolean)
ESPOS_SETTING_TYPE(TimeOfDay, Time)
ESPOS_SETTING_TYPE(Date, CalendarDate)
ESPOS_SETTING_TYPE(Timestamp, Stamp)
ESPOS_SETTING_TYPE(Duration, Span)
#undef ESPOS_SETTING_TYPE
Result Store::set(std::string_view k, std::string_view v, WriteMode m) noexcept {
    return mutate(k, TextValue, &v, m);
}
Result Store::set(std::string_view k, const char *v, WriteMode m) noexcept {
    if (!v)
        return mutate(k, TextValue, nullptr, m);
    return set(k, std::string_view(v), m);
}
Result Store::get(std::string_view k, String &v) const noexcept {
    return retrieve(k, TextValue, &v);
}
Result Store::getOr(std::string_view key, String &output, std::string_view fallback) const noexcept {
    const auto result = get(key, output);
    if (result != Result::NotFound)
        return result;
    if (fallback.size() > limits_.maxStringBytes)
        return Result::LimitExceeded;
    if (!utf8(fallback))
        return Result::InvalidValue;
    try {
        String staged(output.get_allocator());
        if (!fallback.empty())
            staged.assign(fallback.data(), fallback.size());
        output.swap(staged);
        return Result::Ok;
    } catch (const std::bad_alloc &) {
        return Result::NoMemory;
    } catch (...) {
        return Result::InvalidValue;
    }
}
const char *resultName(Result value) noexcept {
    switch (value) {
#define ESPOS_RESULT(NAME)                                                                                   \
    case Result::NAME:                                                                                       \
        return #NAME;
    ESPOS_RESULT(Ok)
    ESPOS_RESULT(Missing)
    ESPOS_RESULT(NotFound)
    ESPOS_RESULT(TypeMismatch)
    ESPOS_RESULT(InvalidArgument)
    ESPOS_RESULT(InvalidValue)
    ESPOS_RESULT(OutOfRange)
    ESPOS_RESULT(LimitExceeded)
    ESPOS_RESULT(Corrupt)
    ESPOS_RESULT(UnsupportedVersion)
    ESPOS_RESULT(IoError)
    ESPOS_RESULT(NoSpace)
    ESPOS_RESULT(ReadOnly)
    ESPOS_RESULT(NoMemory)
    ESPOS_RESULT(NotReady)
    ESPOS_RESULT(Busy)
#undef ESPOS_RESULT
    }
    return "Unknown";
}
} // namespace espos::persistent_settings
