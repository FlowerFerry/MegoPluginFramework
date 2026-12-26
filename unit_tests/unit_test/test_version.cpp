
#include <catch2/catch.hpp>
#include <mgpf/external/plugin.h>

#include <cstddef>
#include <string>
#include <type_traits>

static_assert(std::is_same<mgpf_manager_ptr, mgpf_manage_ptr>::value,
              "the manager handle alias must preserve the C API type");
static_assert(std::is_same<decltype(&mgpf_init), mgpf_init_func_ptr>::value,
              "the exported entry point must match the manager's init callback");

TEST_CASE("plugin.h - version macros are consistent", "[version]")
{
    REQUIRE(MGPF_VER_MAJOR == 0);
    REQUIRE(MGPF_VER_MINOR == 1);
    REQUIRE(MGPF_VER_PATCH == 0);

    // Decimal packing: major * 10000000 + minor * 100000 + patch.
    REQUIRE(MGPF_VER_NUMBER == 100000);
    REQUIRE(MEGO__MAKE_VERSION_NUMBER(0, 1, 0) == 100000);
    REQUIRE(MEGO__MAKE_VERSION_NUMBER(1, 2, 3) == 10200003);
    REQUIRE(MEGO__MAKE_VERSION_NUMBER(99, 99, 99999) == 999999999);

    REQUIRE(std::string(MGPF_VER_STRING) == "0.1.0");

    REQUIRE(MEGO__GET_VERSION_MAJOR(MGPF_VER_NUMBER) == MGPF_VER_MAJOR);
    REQUIRE(MEGO__GET_VERSION_MINOR(MGPF_VER_NUMBER) == MGPF_VER_MINOR);
    REQUIRE(MEGO__GET_VERSION_PATCH(MGPF_VER_NUMBER) == MGPF_VER_PATCH);

    REQUIRE(MEGO__GET_VERSION_MAJOR(999999999) == 99);
    REQUIRE(MEGO__GET_VERSION_MINOR(999999999) == 99);
    REQUIRE(MEGO__GET_VERSION_PATCH(999999999) == 99999);
}

TEST_CASE("plugin.h - log level enum ordering", "[version]")
{
    REQUIRE(mgpf_loglvl_trace == 0);
    REQUIRE(mgpf_loglvl_debug > mgpf_loglvl_trace);
    REQUIRE(mgpf_loglvl_info  > mgpf_loglvl_debug);
    REQUIRE(mgpf_loglvl_warning > mgpf_loglvl_info);
    REQUIRE(mgpf_loglvl_error  > mgpf_loglvl_warning);
    REQUIRE(mgpf_loglvl_fatal  > mgpf_loglvl_error);
}

TEST_CASE("plugin.h - mgpf_plugin_t layout", "[version]")
{
    // The manager writes __v0..__v3 and 'object' must be the last member.
    static_assert(std::is_standard_layout<mgpf_plugin_t>::value,
                  "mgpf_plugin_t must have standard layout");
    static_assert(std::is_trivially_copyable<mgpf_plugin_t>::value,
                  "mgpf_plugin_t must be trivially copyable");
    static_assert(std::is_same<mgpf_plugin_object_header_t, mgpf_plugin_t>::value,
                  "the object-header alias must denote the same type");

    static_assert(offsetof(mgpf_plugin_t, __v0) == 0,
                  "__v0 must be the first member");
    static_assert(offsetof(mgpf_plugin_t, __v1) == sizeof(uint32_t),
                  "__v1 must immediately follow __v0");
    static_assert(offsetof(mgpf_plugin_t, __v2) == sizeof(uint32_t) * 2,
                  "__v2 must immediately follow __v1");
    static_assert(offsetof(mgpf_plugin_t, __v3) == sizeof(uint32_t) * 3,
                  "__v3 must immediately follow __v2");
    static_assert(offsetof(mgpf_plugin_t, object) == sizeof(uint32_t) * 4,
                  "object must immediately follow the four reserved words");

    mgpf_plugin_t p{};
    REQUIRE(p.__v0 == 0);
    REQUIRE(p.__v1 == 0);
    REQUIRE(p.__v2 == 0);
    REQUIRE(p.__v3 == 0);
    REQUIRE(p.object == nullptr);

    REQUIRE(offsetof(mgpf_plugin_t, __v0) == 0);
    REQUIRE(offsetof(mgpf_plugin_t, __v1) == sizeof(uint32_t));
    REQUIRE(offsetof(mgpf_plugin_t, __v2) == sizeof(uint32_t) * 2);
    REQUIRE(offsetof(mgpf_plugin_t, __v3) == sizeof(uint32_t) * 3);
    REQUIRE(offsetof(mgpf_plugin_t, object) == sizeof(uint32_t) * 4);
    REQUIRE(sizeof(mgpf_plugin_t) >=
            offsetof(mgpf_plugin_t, object) + sizeof(void*));
}
