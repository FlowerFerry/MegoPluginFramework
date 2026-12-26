
#include <catch2/catch.hpp>
#include <mgpfpp/external/plugin_registrar.h>

#include <cstring>
#include <string>

namespace {

// Captured state from the fake manager-side callbacks
struct capture_t
{
    mgpf_manage_ptr   manage{};
    mgpf_build_info_t info{};
    std::string       object_id;
    mgpf_register_params reg{};
    int info_calls   = 0;
    int object_calls = 0;
};

MemeInteger_t fake_register_info(mgpf_manage_ptr, const mgpf_build_info_t* _info, mmint_t)
{
    // intentionally copy raw pointers; strings are static literals
    return 0;
}

capture_t g_cap;

MemeInteger_t fake_register_info_capture(mgpf_manage_ptr _manage, const mgpf_build_info_t* _info, mmint_t _stsize)
{
    ++g_cap.info_calls;
    REQUIRE(_stsize >= (mmint_t)sizeof(mgpf_build_info_t));
    g_cap.manage = _manage;
    g_cap.info = *_info;
    return 0;
}

MemeInteger_t fake_register_object_capture(mgpf_manage_ptr _manage, const uint8_t* _id, mmint_t _len,
                                           const mgpf_register_params* _params, mmint_t _stsize)
{
    ++g_cap.object_calls;
    REQUIRE(_stsize >= (mmint_t)sizeof(mgpf_register_params));
    g_cap.manage = _manage;
    g_cap.object_id.assign((const char*)_id, _len);
    g_cap.reg = *_params;
    return 0;
}

// Interface helper required by plugin_registrar::register_object
struct helper_noop
{
    static void* create_func(mgpf_obj_params*, mmint_t) { return nullptr; }
    static MemeInteger_t destroy_func(void*) { return 0; }
};

mgpf_init_params_t make_params(mgpf_init_params_t& p)
{
    static mgpf_manage_services_t services{};
    services.manage = reinterpret_cast<mgpf_manage_ptr>(0x1); // non-null sentinel
    services.version = MGPF_VER_NUMBER;
    p.manage_services = &services;
    p.register_object = fake_register_object_capture;
    p.register_plugin_info = fake_register_info_capture;
    return p;
}

} // namespace

TEST_CASE("plugin_registrar - init with null params returns MGEC__INVAL", "[registrar]")
{
    mgpfpp::external::plugin_registrar reg(nullptr, sizeof(mgpf_init_params));
    REQUIRE(reg.init() == MGEC__INVAL);
}

TEST_CASE("plugin_registrar - init with too-small struct size returns MGEC__INVAL", "[registrar]")
{
    mgpf_init_params_t p{};
    make_params(p);
    mgpfpp::external::plugin_registrar reg(&p, sizeof(mgpf_init_params) - 1);
    REQUIRE(reg.init() == MGEC__INVAL);
}

TEST_CASE("plugin_registrar - init with a negative struct size returns MGEC__INVAL", "[registrar]")
{
    mgpf_init_params_t p{};
    make_params(p);
    mgpfpp::external::plugin_registrar reg(&p, (mmint_t)-1);
    REQUIRE(reg.init() == MGEC__INVAL);
}

TEST_CASE("plugin_registrar - init without register_plugin_info returns MGEC__CANCELED", "[registrar]")
{
    mgpf_init_params_t p{};
    make_params(p);
    p.register_plugin_info = nullptr;
    mgpfpp::external::plugin_registrar reg(&p, sizeof(mgpf_init_params));
    REQUIRE(reg.init() == MGEC__CANCELED);
}

TEST_CASE("plugin_registrar - init success forwards build info", "[registrar]")
{
    g_cap = capture_t{};
    mgpf_init_params_t p{};
    make_params(p);
    mgpfpp::external::plugin_registrar reg(&p, sizeof(mgpf_init_params));

    REQUIRE(reg.init() == 0);
    REQUIRE(g_cap.info_calls == 1);
    REQUIRE(g_cap.manage == p.manage_services->manage);
    REQUIRE(g_cap.info.res1 == 0);          // reserved field is zero-initialized
    REQUIRE(g_cap.info.version == MGPF_VER_NUMBER);
    REQUIRE(g_cap.info.ifacelang == mgpf_ifacelang_C);
    REQUIRE(g_cap.info.build_date_slen == (mmint_t)(sizeof(__DATE__) - 1));
    REQUIRE(g_cap.info.build_time_slen == (mmint_t)(sizeof(__TIME__) - 1));
}

TEST_CASE("plugin_registrar - register_object with null params returns MGEC__INVAL", "[registrar]")
{
    mgpfpp::external::plugin_registrar reg(nullptr, sizeof(mgpf_init_params));
    REQUIRE(reg.register_object<helper_noop>("obj", (const MemeByte_t*)"type", 4) == MGEC__INVAL);
}

TEST_CASE("plugin_registrar - register_object without callback returns MGEC__CANCELED", "[registrar]")
{
    mgpf_init_params_t p{};
    make_params(p);
    p.register_object = nullptr;
    mgpfpp::external::plugin_registrar reg(&p, sizeof(mgpf_init_params));
    REQUIRE(reg.register_object<helper_noop>("obj", (const MemeByte_t*)"type", 4) == MGEC__CANCELED);
}

TEST_CASE("plugin_registrar - register_object success forwards name, app_type and funcs", "[registrar]")
{
    g_cap = capture_t{};
    mgpf_init_params_t p{};
    make_params(p);
    mgpfpp::external::plugin_registrar reg(&p, sizeof(mgpf_init_params));

    static const char kType[] = "my.app.type";
    REQUIRE(reg.register_object<helper_noop>("my.object",
        (const MemeByte_t*)kType, sizeof(kType) - 1) == 0);

    REQUIRE(g_cap.object_calls == 1);
    REQUIRE(g_cap.manage == p.manage_services->manage);
    REQUIRE(g_cap.object_id == "my.object");
    REQUIRE(g_cap.reg.app_type_slen == (mmint_t)(sizeof(kType) - 1));
    REQUIRE(std::memcmp(g_cap.reg.app_type, kType, sizeof(kType) - 1) == 0);
    REQUIRE(g_cap.reg.create_func == helper_noop::create_func);
    REQUIRE(g_cap.reg.destroy_func == helper_noop::destroy_func);
}

TEST_CASE("plugin_registrar - missing manager services cancel both registrations", "[registrar]")
{
    g_cap = capture_t{};
    mgpf_init_params_t p{};
    make_params(p);
    p.manage_services = nullptr;
    mgpfpp::external::plugin_registrar reg(&p, sizeof(p));

    CHECK(reg.init() == MGEC__CANCELED);
    CHECK(reg.register_object<helper_noop>("obj", (const MemeByte_t*)"type", 4) == MGEC__CANCELED);
    CHECK(g_cap.info_calls == 0);
    CHECK(g_cap.object_calls == 0);
}

TEST_CASE("plugin_registrar - registration errors are returned unchanged", "[registrar]")
{
    mgpf_init_params_t p{};
    make_params(p);
    p.register_plugin_info = [](mgpf_manage_ptr, const mgpf_build_info_t*, mmint_t) -> MemeInteger_t {
        return 17;
    };
    p.register_object = [](mgpf_manage_ptr, const MemeByte_t*, mmint_t,
                           const mgpf_register_params_t*, mmint_t) -> MemeInteger_t {
        return -23;
    };
    mgpfpp::external::plugin_registrar reg(&p, sizeof(p));

    CHECK(reg.init() == 17);
    CHECK(reg.register_object<helper_noop>("obj", (const MemeByte_t*)"type", 4) == -23);
}

TEST_CASE("plugin_registrar - embedded NUL bytes survive registration", "[registrar]")
{
    g_cap = capture_t{};
    mgpf_init_params_t p{};
    make_params(p);
    mgpfpp::external::plugin_registrar reg(&p, sizeof(p));
    const memepp::string_view id("a\0b", 3);
    static const MemeByte_t type[] = {'x', 0, 'y'};

    REQUIRE(reg.register_object<helper_noop>(id, type, sizeof(type)) == 0);
    REQUIRE(g_cap.object_calls == 1);
    CHECK(g_cap.object_id == std::string("a\0b", 3));
    REQUIRE(g_cap.reg.app_type != nullptr);
    REQUIRE(g_cap.reg.app_type_slen == 3);
    CHECK(std::memcmp(g_cap.reg.app_type, type, sizeof(type)) == 0);
}

TEST_CASE("plugin_registrar - init rejects zero struct size", "[registrar][r10]")
{
    mgpf_init_params_t p{};
    make_params(p);
    mgpfpp::external::plugin_registrar reg(&p, 0);
    REQUIRE(reg.init() == MGEC__INVAL);
}

TEST_CASE("plugin_registrar - init accepts a larger compatible struct size", "[registrar][r10]")
{
    g_cap = capture_t{};
    mgpf_init_params_t p{};
    make_params(p);
    mgpfpp::external::plugin_registrar reg(&p, (mmint_t)sizeof(mgpf_init_params) + 32);
    REQUIRE(reg.init() == 0);
    REQUIRE(g_cap.info_calls == 1);
}

TEST_CASE("plugin_registrar - register_object rejects invalid struct sizes",
          "[registrar][r10]")
{
    g_cap = capture_t{};
    mgpf_init_params_t p{};
    make_params(p);

    const mmint_t full = (mmint_t)sizeof(mgpf_init_params);

    // -1, 0 and a too-small struct are rejected before any callback runs.
    {
        mgpfpp::external::plugin_registrar reg(&p, (mmint_t)-1);
        CHECK(reg.register_object<helper_noop>("obj", (const MemeByte_t*)"type", 4) == MGEC__INVAL);
    }
    {
        mgpfpp::external::plugin_registrar reg(&p, 0);
        CHECK(reg.register_object<helper_noop>("obj", (const MemeByte_t*)"type", 4) == MGEC__INVAL);
    }
    {
        mgpfpp::external::plugin_registrar reg(&p, full - 1);
        CHECK(reg.register_object<helper_noop>("obj", (const MemeByte_t*)"type", 4) == MGEC__INVAL);
    }
    CHECK(g_cap.object_calls == 0);

    // The exact struct size and a larger compatible struct are accepted.
    {
        mgpfpp::external::plugin_registrar reg(&p, full);
        REQUIRE(reg.register_object<helper_noop>("obj", (const MemeByte_t*)"type", 4) == 0);
    }
    {
        mgpfpp::external::plugin_registrar reg(&p, full + 32);
        REQUIRE(reg.register_object<helper_noop>("obj", (const MemeByte_t*)"type", 4) == 0);
    }
    REQUIRE(g_cap.object_calls == 2);
}
