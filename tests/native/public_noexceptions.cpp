#include <PersistentSettings.h>
#include <type_traits>
#include <utility>

namespace ps = espos::persistent_settings;
static_assert(std::is_nothrow_constructible_v<ps::Store, ps::Storage&>);
static_assert(std::is_nothrow_destructible_v<ps::Store>);
static_assert(std::is_nothrow_constructible_v<ps::FatStorage, const espos::fat::Volume&>);
static_assert(std::is_nothrow_constructible_v<ps::NvsStorage>);
static_assert(std::is_nothrow_destructible_v<ps::NvsStorage>);
static_assert(noexcept(std::declval<ps::Store&>().open()));
static_assert(noexcept(std::declval<ps::Store&>().commit()));
static_assert(noexcept(std::declval<ps::Store&>().set("key", 1)));
static_assert(noexcept(std::declval<const ps::Store&>().get("key", std::declval<int&>())));
static_assert(noexcept(std::declval<const ps::Store&>().get("date", std::declval<ps::Date&>())));

// This TU is compiled with exceptions disabled. It must not require JSON types,
// throw/catch syntax or public exception handling in application code.
ps::Result publicConsumer(ps::Storage& storage, const espos::fat::Volume& volume) noexcept {
    ps::Store store(storage);
    ps::FatStorage adapter(volume);
    (void)adapter;
    const auto opened = store.open();
    if (opened != ps::Result::Ok && opened != ps::Result::Missing) return opened;
    return store.set("counter", std::uint64_t{3});
}
