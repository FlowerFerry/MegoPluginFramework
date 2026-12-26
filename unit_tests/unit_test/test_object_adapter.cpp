
#include <catch2/catch.hpp>
#include <mgpfpp/internal/object_adapter.h>
#include <megopp/os/dynamic_library.h>

#include <cstring>
#include <functional>
#include <memory>
#include <type_traits>

namespace {

struct dummy_src
{
    int value = 42;
};

struct dummy_adapter : public mgpfpp::internal::iplugin
{
    MGPF_ADAPTERCLASS_MEMBER(dummy_adapter, dummy_src)
};

struct dummy_factory : public mgpfpp::internal::object_adapter<dummy_adapter, dummy_src>
{
    virtual memepp::string app_type() const override { return "dummy.type"; }

    static dummy_factory& instance()
    {
        static dummy_factory f;
        return f;
    }
};

struct by_value_factory { static by_value_factory instance(); };
struct const_ref_factory { static const const_ref_factory& instance(); };
struct automatic_factory : mgpfpp::internal::singleton_factory<automatic_factory> {};

static_assert(!mgpfpp::internal::factory_instance_traits<by_value_factory>::value,
              "an instance returned by value cannot identify a singleton");
static_assert(!mgpfpp::internal::factory_instance_traits<const_ref_factory>::value,
              "a factory must return a mutable reference");

// Compile-time contract of the adapter: ownership of the source object is
// unique, so duplicating the adapter would run the destroy callback twice.
// The probe bodies below are guarded with `if constexpr` so this file still
// compiles when the copy operations are deleted.
struct copy_probe_result
{
    int src_calls = 0;
    int other_calls = 0;
};

template<typename Adapter, typename Factory, typename Src>
copy_probe_result probe_copy_construct(Factory& _factory, Src& _src)
{
    copy_probe_result result;
    std::function<mgpf_destroy_func_t> destroy_fn =
        [&result, &_src](void* _p) -> MemeInteger_t
        {
            if (_p == &_src)
                ++result.src_calls;
            else
                ++result.other_calls;
            return 0;
        };

    auto* adapted = _factory.create_adapt(&_src, destroy_fn);
    REQUIRE(adapted != nullptr);
    auto* typed = dynamic_cast<Adapter*>(adapted);
    REQUIRE(typed != nullptr);

    {
        Adapter copy(*typed);
        (void)copy;
    }

    _factory.destroy_adapt(adapted);
    return result;
}

template<typename Adapter, typename Factory>
copy_probe_result probe_copy_assign(Factory& _factory, dummy_src& _first, dummy_src& _second)
{
    copy_probe_result result;
    std::function<mgpf_destroy_func_t> destroy_fn =
        [&](void* _p) -> MemeInteger_t
        {
            if (_p == &_first)
                ++result.src_calls;
            else if (_p == &_second)
                ++result.other_calls;
            return 0;
        };

    auto* first = _factory.create_adapt(&_first, destroy_fn);
    auto* second = _factory.create_adapt(&_second, destroy_fn);
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    auto* typed_first = dynamic_cast<Adapter*>(first);
    auto* typed_second = dynamic_cast<Adapter*>(second);
    REQUIRE(typed_first != nullptr);
    REQUIRE(typed_second != nullptr);

    *typed_second = *typed_first;

    _factory.destroy_adapt(first);
    _factory.destroy_adapt(second);
    return result;
}

} // namespace

TEST_CASE("object_adapter - singleton_factory always returns the same instance", "[object_adapter]")
{
    auto& first = automatic_factory::instance();
    auto& second = automatic_factory::instance();
    REQUIRE(&first == &second);
}

TEST_CASE("object_adapter - adapter is neither copyable nor movable", "[object_adapter]")
{
    // R01: an implicitly generated copy duplicates obj_ and func_, so both
    // copies invoke the destroy callback. Ownership must be unique.
    REQUIRE_FALSE(std::is_copy_constructible<dummy_adapter>::value);
    REQUIRE_FALSE(std::is_copy_assignable<dummy_adapter>::value);
    REQUIRE_FALSE(std::is_move_constructible<dummy_adapter>::value);
    REQUIRE_FALSE(std::is_move_assignable<dummy_adapter>::value);
}

TEST_CASE("object_adapter - copied adapter must not destroy the source twice", "[object_adapter]")
{
    if constexpr (std::is_copy_constructible<dummy_adapter>::value)
    {
        dummy_factory factory;
        dummy_src src;

        auto result = probe_copy_construct<dummy_adapter>(factory, src);

        // One owner, one destroy callback.
        REQUIRE(result.src_calls == 1);
        REQUIRE(result.other_calls == 0);
    }
    else
    {
        SUCCEED("adapter is not copy constructible");
    }
}

TEST_CASE("object_adapter - copy-assigned adapter must not destroy the source twice", "[object_adapter]")
{
    if constexpr (std::is_copy_assignable<dummy_adapter>::value)
    {
        dummy_factory factory;
        dummy_src first;
        dummy_src second;

        auto result = probe_copy_assign<dummy_adapter>(factory, first, second);

        // Each source object is destroyed exactly once; the assignment used to
        // overwrite obj_/func_ without releasing the previous source.
        REQUIRE(result.src_calls == 1);
        REQUIRE(result.other_calls == 1);
    }
    else
    {
        SUCCEED("adapter is not copy assignable");
    }
}

TEST_CASE("object_adapter - shared_ptr copies destroy the source once", "[object_adapter]")
{
    dummy_factory factory;
    dummy_src src;
    int destroy_calls = 0;
    void* destroyed = nullptr;

    std::function<mgpf_destroy_func_t> destroy_fn =
        [&](void* _p) -> MemeInteger_t
        {
            ++destroy_calls;
            destroyed = _p;
            return 0;
        };

    auto* adapted = factory.create_adapt(&src, destroy_fn);
    REQUIRE(adapted != nullptr);
    auto* typed = dynamic_cast<dummy_adapter*>(adapted);
    REQUIRE(typed != nullptr);

    auto owner = std::shared_ptr<dummy_adapter>(
        typed, [&factory](dummy_adapter* _p) { factory.destroy_adapt(_p); });

    {
        auto second = owner;
        auto third = second;
        REQUIRE(owner.use_count() == 3);
        REQUIRE(destroy_calls == 0);
    }
    REQUIRE(owner.use_count() == 1);
    REQUIRE(destroy_calls == 0);

    owner.reset();
    REQUIRE(destroy_calls == 1);
    REQUIRE(destroyed == &src);
}

TEST_CASE("object_adapter - create_adapt constructs adapter over source object", "[object_adapter]")
{
    dummy_factory factory;
    dummy_src src;

    bool destroy_called = false;
    auto destroy_fn = [&](void* _p) -> MemeInteger_t
    {
        destroy_called = true;
        REQUIRE(_p == &src);
        return 0;
    };

    auto* adapted = factory.create_adapt(&src, destroy_fn);
    REQUIRE(adapted != nullptr);

    auto* typed = dynamic_cast<dummy_adapter*>(adapted);
    REQUIRE(typed != nullptr);

    // Destroying the adapter must invoke the destroy callback with the source pointer
    factory.destroy_adapt(adapted);
    REQUIRE(destroy_called);
}

TEST_CASE("object_adapter - destroy_adapt(nullptr) is a no-op returning 0", "[object_adapter]")
{
    dummy_factory factory;
    REQUIRE(factory.destroy_adapt(nullptr) == 0);
}

TEST_CASE("object_adapter - app_type round trip", "[object_adapter]")
{
    dummy_factory factory;
    REQUIRE(factory.app_type() == memepp::string("dummy.type"));
}

TEST_CASE("object_adapter - adapter without destroy function does not crash", "[object_adapter]")
{
    dummy_factory factory;
    dummy_src src;

    auto* adapted = factory.create_adapt(&src, std::function<mgpf_destroy_func_t>());
    REQUIRE(adapted != nullptr);
    factory.destroy_adapt(adapted);   // func_ empty: destructor skips call
}

TEST_CASE("iplugin - dylib name suffix matches the library", "[iplugin][platform]")
{
    auto ours = mgpfpp::internal::dylib_name_suffix();
    auto& lib = mgpp::os::dynamic_library::file_name_suffix();

    // Both must agree on the platform suffix: a wrong one makes the host look
    // for "plugin.dll" on Linux and never find the module.
    REQUIRE(ours.size() == lib.size());
    REQUIRE(std::memcmp(ours.data(), lib.data(), ours.size()) == 0);

#if MEGO_OS__WINDOWS__AVAILABLE
    REQUIRE(ours.size() == 3);   // "dll"
#endif
}
