
#include <catch2/catch.hpp>
#include <mgpfpp/internal/manager.h>
#include <mgpfpp/external/plugin_registrar.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <future>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace mmp = mgpfpp::internal;
namespace mmx = memepp;

namespace {

// ---------------------------------------------------------------------------
// Test plugin: static registration through a plain C init function
// ---------------------------------------------------------------------------

struct test_object_header
{
    mgpf_plugin_t base;
    int           payload = 7;
};

void* test_create_func(mgpf_obj_params* _params, mmint_t _stsize)
{
    if (_stsize < (mmint_t)sizeof(mgpf_obj_params_t))
        return nullptr;

    auto* obj = new test_object_header();
    obj->base.object = obj;

    // The plugin must fill its own header via the manager-provided preproc
    MemeInteger_t ec = _params->preproc(&obj->base, sizeof(test_object_header),
                                        (const MemeByte_t*)"test.type", 9);
    if (ec) {
        delete obj;
        return nullptr;
    }
    return obj;
}

MemeInteger_t test_destroy_func(void* _p)
{
    delete static_cast<test_object_header*>(_p);
    return 0;
}

std::string g_exit_marker;

MemeInteger_t test_exit_func()
{
    g_exit_marker = "exited";
    return 0;
}

struct test_helper
{
    static void* create_func(mgpf_obj_params* _p, mmint_t _s) { return test_create_func(_p, _s); }
    static MemeInteger_t destroy_func(void* _p) { return test_destroy_func(_p); }
};

MemeInteger_t good_plugin_init(const mgpf_init_params* _params, mmint_t _stsize, mgpf_exit_func_ptr* _out)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    auto ec = reg.init();
    if (ec) return ec;
    ec = reg.register_object<test_helper>("test.object", (const MemeByte_t*)"test.type", 9);
    if (ec) return ec;
    *_out = test_exit_func;
    return 0;
}

MemeInteger_t two_type_plugin_init(const mgpf_init_params* _params, mmint_t _stsize,
                                   mgpf_exit_func_ptr* _out)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    auto ec = reg.init();
    if (ec) return ec;
    ec = reg.register_object<test_helper>("obj.a", (const MemeByte_t*)"type.a", 6);
    if (ec) return ec;
    ec = reg.register_object<test_helper>("obj.b", (const MemeByte_t*)"type.b", 6);
    if (ec) return ec;
    *_out = test_exit_func;
    return 0;
}

MemeInteger_t failing_plugin_init(const mgpf_init_params*, mmint_t, mgpf_exit_func_ptr*)
{
    return -123;
}

MemeInteger_t no_exit_plugin_init(const mgpf_init_params* _params, mmint_t _stsize, mgpf_exit_func_ptr* _out)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    auto ec = reg.init();
    if (ec) return ec;
    ec = reg.register_object<test_helper>("test.object", (const MemeByte_t*)"test.type", 9);
    if (ec) return ec;
    *_out = nullptr;   // plugin forgets to provide the exit function
    return 0;
}

MemeInteger_t empty_plugin_init(const mgpf_init_params* _params, mmint_t _stsize, mgpf_exit_func_ptr* _out)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    auto ec = reg.init();
    if (ec) return ec;
    *_out = test_exit_func;
    return 0;   // registers no object
}

MemeInteger_t throwing_plugin_init(const mgpf_init_params*, mmint_t, mgpf_exit_func_ptr*)
{
    throw std::runtime_error("boom");
}

template<mgpf_version_t Version>
MemeInteger_t versioned_plugin_init(const mgpf_init_params* _params, mmint_t _stsize, mgpf_exit_func_ptr* _out)
{
    mgpf_build_info_t info{};
    info.ifacelang = mgpf_ifacelang_C;
    info.version = Version;
    info.build_date = (const MemeByte_t*)"2025-01-02.extra";
    info.build_date_slen = 10;
    info.build_time = (const MemeByte_t*)"12:34:56.extra";
    info.build_time_slen = 8;

    auto ec = _params->register_plugin_info(_params->manage_services->manage, &info, sizeof(info));
    if (ec) return ec;
    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    ec = reg.register_object<test_helper>("test.object", (const MemeByte_t*)"test.type", 9);
    if (ec) return ec;
    *_out = test_exit_func;
    return 0;
}

// ---------------------------------------------------------------------------
// Adapter/factory used with manager::create_object
// ---------------------------------------------------------------------------

struct test_adapter : public mmp::iplugin
{
    int payload() const { return obj_->payload; }

    MGPF_ADAPTERCLASS_MEMBER(test_adapter, test_object_header)
};

struct test_factory : public mmp::object_adapter<test_adapter, test_object_header>
{
    virtual memepp::string app_type() const override { return "test.type"; }

    static test_factory& instance()
    {
        static test_factory f;
        return f;
    }
};

struct wrong_type_factory : public mmp::object_adapter<test_adapter, test_object_header>
{
    virtual memepp::string app_type() const override { return "other.type"; }

    static wrong_type_factory& instance()
    {
        static wrong_type_factory f;
        return f;
    }
};

// A single plugin registering two objects. Distinct ids per plugin keep the
// global object bookkeeping of the two plugins apart.
MemeInteger_t two_objects_init_impl(const mgpf_init_params* _params, mmint_t _stsize,
                                    mgpf_exit_func_ptr* _out,
                                    const char* _first, const char* _second)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    auto ec = reg.init();
    if (ec) return ec;
    ec = reg.register_object<test_helper>(_first, (const MemeByte_t*)"test.type", 9);
    if (ec) return ec;
    ec = reg.register_object<test_helper>(_second, (const MemeByte_t*)"test.type", 9);
    if (ec) return ec;
    *_out = test_exit_func;
    return 0;
}

MemeInteger_t plugin_a_two_objects_init(const mgpf_init_params* _params, mmint_t _stsize,
                                        mgpf_exit_func_ptr* _out)
{
    return two_objects_init_impl(_params, _stsize, _out,
                                 "pluginA.object.1", "pluginA.object.2");
}

MemeInteger_t plugin_b_two_objects_init(const mgpf_init_params* _params, mmint_t _stsize,
                                        mgpf_exit_func_ptr* _out)
{
    return two_objects_init_impl(_params, _stsize, _out,
                                 "pluginB.object.1", "pluginB.object.2");
}

std::string parameter_key(const mmp::const_plugin_param_ptr& _pp, const mmp::const_object_param_ptr& _op)
{
    return std::string((const char*)_pp->id_.bytes(), (size_t)_pp->id_.size())
         + "/"
         + std::string((const char*)_op->id_.bytes(), (size_t)_op->id_.size());
}

// ---------------------------------------------------------------------------
// app_type fixtures. The plugin init functions are plain function pointers, so
// the type bytes and length have to live at namespace scope.
// ---------------------------------------------------------------------------

const MemeByte_t* g_app_type_bytes  = nullptr;
mmint_t           g_app_type_length = 0;

struct app_type_helper
{
    static void* create_func(mgpf_obj_params* _params, mmint_t _stsize)
    {
        if (_stsize < (mmint_t)sizeof(mgpf_obj_params_t))
            return nullptr;

        auto* obj = new test_object_header();
        obj->base.object = obj;

        MemeInteger_t ec = _params->preproc(&obj->base, sizeof(test_object_header),
                                            g_app_type_bytes, g_app_type_length);
        if (ec) {
            delete obj;
            return nullptr;
        }
        return obj;
    }

    static MemeInteger_t destroy_func(void* _p) { return test_destroy_func(_p); }
};

MemeInteger_t app_type_plugin_init(const mgpf_init_params* _params, mmint_t _stsize,
                                   mgpf_exit_func_ptr* _out)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    auto ec = reg.init();
    if (ec) return ec;

    // Called through the C API so a negative length (-1, NUL terminated) can
    // be expressed: plugin_registrar takes an unsigned length.
    mgpf_register_params_t rp{};
    rp.app_type      = g_app_type_bytes;
    rp.app_type_slen = g_app_type_length;
    rp.create_func   = &app_type_helper::create_func;
    rp.destroy_func  = &app_type_helper::destroy_func;

    ec = _params->register_object(_params->manage_services->manage,
                                  (const MemeByte_t*)"app.object", 10, &rp, sizeof(rp));
    if (ec) return ec;

    *_out = test_exit_func;
    return 0;
}

struct app_type_factory : public mmp::object_adapter<test_adapter, test_object_header>
{
    // The factory is a singleton, so tests configure the type through this
    // static value instead of constructing a new instance.
    static memepp::string& configured_type()
    {
        static memepp::string value{ memepp::string("test.type", 9) };
        return value;
    }

    virtual memepp::string app_type() const override { return configured_type(); }

    static app_type_factory& instance()
    {
        static app_type_factory f;
        return f;
    }
};

// Compile-time contract checks for the factory.
struct no_instance_factory : public mmp::object_adapter<test_adapter, test_object_header>
{
    virtual memepp::string app_type() const override { return "test.type"; }
};

static_assert(mmp::factory_instance_traits<test_factory>::value,
              "test_factory must satisfy the factory contract");
static_assert(!mmp::factory_instance_traits<no_instance_factory>::value,
              "a factory without static instance() must be rejected");

// The singleton_factory mixin supplies the required instance() member.
struct mixin_factory : public mmp::object_adapter<test_adapter, test_object_header>,
                       public mmp::singleton_factory<mixin_factory>
{
    virtual memepp::string app_type() const override { return "test.type"; }
};

static_assert(mmp::factory_instance_traits<mixin_factory>::value,
              "singleton_factory must provide the required instance()");

// ---------------------------------------------------------------------------
// create_object failure-path fixtures: count create/destroy calls so a leaked
// plugin object is visible to the tests.
// ---------------------------------------------------------------------------

int               g_object_created     = 0;
int               g_object_destroyed   = 0;
const MemeByte_t* g_object_fill_type   = (const MemeByte_t*)"test.type";
mmint_t           g_object_fill_length = 9;

void* counting_create_func(mgpf_obj_params* _params, mmint_t _stsize)
{
    if (_stsize < (mmint_t)sizeof(mgpf_obj_params_t))
        return nullptr;

    auto* obj = new test_object_header();
    obj->base.object = obj;

    MemeInteger_t ec = _params->preproc(&obj->base, sizeof(test_object_header),
                                        g_object_fill_type, g_object_fill_length);
    if (ec) {
        delete obj;
        return nullptr;
    }

    ++g_object_created;
    return obj;
}

MemeInteger_t counting_destroy_func(void* _p)
{
    ++g_object_destroyed;
    return test_destroy_func(_p);
}

struct counting_helper
{
    static void* create_func(mgpf_obj_params* _p, mmint_t _s) { return counting_create_func(_p, _s); }
    static MemeInteger_t destroy_func(void* _p) { return counting_destroy_func(_p); }
};

MemeInteger_t counting_plugin_init(const mgpf_init_params* _params, mmint_t _stsize,
                                   mgpf_exit_func_ptr* _out)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    auto ec = reg.init();
    if (ec) return ec;
    ec = reg.register_object<counting_helper>("counted.object", (const MemeByte_t*)"test.type", 9);
    if (ec) return ec;
    *_out = test_exit_func;
    return 0;
}

struct throwing_factory : public mmp::object_adapter<test_adapter, test_object_header>
{
    virtual memepp::string app_type() const override { return "test.type"; }

    virtual mmp::iplugin* create_adapt(void* _object,
                                       const std::function<mgpf_destroy_func_t>&) override
    {
        throw std::bad_alloc();
    }

    static throwing_factory& instance()
    {
        static throwing_factory f;
        return f;
    }
};

} // namespace

// ---------------------------------------------------------------------------
// default_plugin_fill_func / default_plugin_valid_func
// ---------------------------------------------------------------------------

TEST_CASE("plugin_fill/valid - application type headers match the string view ABI",
          "[plugin_valid]")
{
    const MemeByte_t bytes[] = {'a', 0, 0xfe, 0xff, 'z', 0};
    auto check = [](const MemeByte_t* data, mmint_t length, std::size_t expected_size) {
        mgpf_plugin_t object{};
        const auto view = data ? mmx::string_view(data, expected_size) : mmx::string_view{};
        REQUIRE(mmp::default_plugin_fill_func(&object, sizeof(object), data, length) == 0);
        CHECK(object.__v1 == static_cast<uint32_t>(std::hash<mmx::string_view>{}(view)));
        CHECK(object.__v2 == expected_size);
        CHECK(mmp::default_plugin_valid_func(&object, data, length) == 0);
    };
    check(nullptr, 5, 0);
    check(bytes, -7, 1);
    check(bytes, 0, 0);
    check(bytes, 5, 5);
    std::vector<MemeByte_t> long_type(513, 0xab);
    check(long_type.data(), 513, 513);
}

TEST_CASE("plugin_fill/valid - fill then valid passes", "[plugin_valid]")
{
    mgpf_plugin_t p{};
    REQUIRE(mmp::default_plugin_fill_func(&p, sizeof(mgpf_plugin_t),
                (const MemeByte_t*)"test.type", 9) == 0);
    REQUIRE(p.__v3 == 0);
    REQUIRE(p.__v2 == 9);
    REQUIRE(mmp::default_plugin_valid_func(&p, (const MemeByte_t*)"test.type", 9) == 0);
}

TEST_CASE("plugin_fill - null object or small struct returns MGEC__INVAL", "[plugin_valid]")
{
    REQUIRE(mmp::default_plugin_fill_func(nullptr, sizeof(mgpf_plugin_t),
                (const MemeByte_t*)"t", 1) == MGEC__INVAL);

    mgpf_plugin_t p{};
    REQUIRE(mmp::default_plugin_fill_func(&p, sizeof(mgpf_plugin_t) - 1,
                (const MemeByte_t*)"t", 1) == MGEC__INVAL);
}

TEST_CASE("plugin_fill - struct size boundary values", "[plugin_valid][r10]")
{
    const mmint_t full = (mmint_t)sizeof(mgpf_plugin_t);
    const MemeByte_t* type = (const MemeByte_t*)"test.type";
    mgpf_plugin_t p{};

    // -1, 0 and one byte short are rejected; the exact size and a larger
    // compatible struct are accepted.
    CHECK(mmp::default_plugin_fill_func(&p, (mmint_t)-1, type, 9) == MGEC__INVAL);
    CHECK(mmp::default_plugin_fill_func(&p, 0, type, 9) == MGEC__INVAL);
    CHECK(mmp::default_plugin_fill_func(&p, full - 1, type, 9) == MGEC__INVAL);
    CHECK(mmp::default_plugin_fill_func(&p, full, type, 9) == 0);
    CHECK(mmp::default_plugin_fill_func(&p, full + 32, type, 9) == 0);
}

TEST_CASE("plugin_valid - null object fails", "[plugin_valid]")
{
    REQUIRE(mmp::default_plugin_valid_func(nullptr, (const MemeByte_t*)"t", 1) == -1);
}

TEST_CASE("plugin_valid - tampered fields fail", "[plugin_valid]")
{
    mgpf_plugin_t p{};
    REQUIRE(mmp::default_plugin_fill_func(&p, sizeof(mgpf_plugin_t),
                (const MemeByte_t*)"test.type", 9) == 0);

    // wrong app type
    REQUIRE(mmp::default_plugin_valid_func(&p, (const MemeByte_t*)"other.typ", 9) == -1);
    CHECK(mmp::default_plugin_valid_func(&p, nullptr, -1) == -1);

    // wrong app type length
    REQUIRE(mmp::default_plugin_valid_func(&p, (const MemeByte_t*)"test.type", 8) == -1);

    // Each field must be checked independently, with the correct type.
    SECTION("signature") { p.__v0 ^= 1; }
    SECTION("type hash") { p.__v1 ^= 1; }
    SECTION("type length") { p.__v2 ^= 1; }
    SECTION("reserved") { p.__v3 ^= 1; }
    REQUIRE(mmp::default_plugin_valid_func(&p, (const MemeByte_t*)"test.type", 9) == -1);
}

// ---------------------------------------------------------------------------
// manager::init_plugin (static registration path)
// ---------------------------------------------------------------------------

TEST_CASE("manager - a C plugin can log and request an application service", "[manager][c_api]")
{
    struct adapter : mmp::iplugin
    {
        void* result() const { return obj_->object; }
        MGPF_ADAPTERCLASS_MEMBER(adapter, mgpf_plugin_object_header_t)
    };
    struct factory : mmp::object_adapter<adapter, mgpf_plugin_object_header_t>,
                     mmp::singleton_factory<factory>
    {
        mmx::string app_type() const override { return "c.type"; }
    };

    auto mgr = mmp::manager::create();
    std::vector<std::string> messages;
    mgr->set_log_callback([&](mgpf_loglvl_e level, const mmx::string_view& text) {
        if (level == mgpf_loglvl_info)
            messages.emplace_back(text.data(), text.size());
    });
    REQUIRE(mgr->load_by_path("c", MGPF_TEST_C_PLUGIN_PATH) == 0);
    REQUIRE(messages.size() == 1);
    CHECK(messages.front() == "[c] ready");

    mmp::app_service_adapter app;
    app.application_services().invoke_service = [](mgpf_app_ptr handle, const uint8_t* name,
                                                    mmint_t length, void* out) -> MemeInteger_t {
        if (!out || !name || mm_view(name, length) != "c.object")
            return -1;
        *static_cast<void**>(out) = handle;
        return 0;
    };
    auto [object, ec] = mgr->create_object("c.object", "c", app, factory::instance());
    REQUIRE(ec == 0);
    REQUIRE(object != nullptr);
    CHECK(object->result() == &app);
    object.reset();
    CHECK(mgr->unload("c") == 0);
}

TEST_CASE("manager - init_plugin success with static plugin", "[manager]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug1", good_plugin_init) == 0);
    REQUIRE(mgr->unload("plug1") == 0);
}

TEST_CASE("manager - create factory produces a shared instance", "[manager]")
{
    // A stack instance cannot work: weak_from_this() would be empty and every
    // plugin reference booked by create_object() would leak.
    static_assert(!std::is_constructible<mmp::manager>::value,
                  "manager must be created through manager::create()");

    auto mgr = mmp::manager::create();
    REQUIRE(mgr != nullptr);

    REQUIRE(mgr->init_plugin("plug1", good_plugin_init) == 0);

    mmp::app_service_adapter app;
    test_factory& factory = test_factory::instance();

    auto [obj, ec] = mgr->create_object("test.object", "plug1", app, factory);
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);
    obj.reset();

    REQUIRE(mgr->unload("plug1") == 0);
}

TEST_CASE("manager - init_plugin propagates plugin error code", "[manager]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_fail", failing_plugin_init) == -123);
    auto positive = [](const mgpf_init_params* p, mmint_t size, mgpf_exit_func_ptr* out) -> MemeInteger_t {
        auto ec = good_plugin_init(p, size, out);
        return ec ? ec : 7;
    };
    REQUIRE(mgr->init_plugin("plug_fail", positive) == 7);
    // failed init must leave no state behind
    REQUIRE(mgr->unload("plug_fail") == MGEC__NOENT);
    REQUIRE(mgr->init_plugin("plug_fail", good_plugin_init) == 0);
    REQUIRE(mgr->unload("plug_fail") == 0);
}

TEST_CASE("manager - init_plugin rejects plugin without exit function", "[manager]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_noexit", no_exit_plugin_init) == -1);
    REQUIRE(mgr->unload("plug_noexit") == MGEC__NOENT);
}

TEST_CASE("manager - init_plugin cancels when plugin registers no object", "[manager]")
{
    auto mgr = mmp::manager::create();
    g_exit_marker.clear();
    REQUIRE(mgr->init_plugin("plug_empty", empty_plugin_init) == MGEC__CANCELED);
    CHECK(g_exit_marker == "exited");
    REQUIRE(mgr->unload("plug_empty") == MGEC__NOENT);
}

TEST_CASE("manager - init_plugin catches throwing plugin", "[manager]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_throw", throwing_plugin_init) == -1);
    REQUIRE(mgr->unload("plug_throw") == MGEC__NOENT);
}

TEST_CASE("manager - a throwing exit runs once during rollback or manager destruction",
          "[manager][exit][init]")
{
    static int exits;
    static mgpf_init_func_ptr init;
    exits = 0;
    auto plugin = [](const mgpf_init_params* p, mmint_t size, mgpf_exit_func_ptr* out) {
        auto ec = init(p, size, out);
        *out = []() -> MemeInteger_t {
            ++exits;
            throw std::runtime_error("exit failed");
        };
        return ec;
    };
    std::string errors;
    auto mgr = mmp::manager::create();
    SECTION("no objects registered")
    {
        init = empty_plugin_init;
        mgr->set_log_callback([&](mgpf_loglvl_e level, const mmx::string_view& message) {
            if (level == mgpf_loglvl_error)
                errors.append(message.data(), message.size());
        });
        CHECK(mgr->init_plugin("plug", plugin) == MGEC__CANCELED);
        CHECK(exits == 1);
        CHECK(errors.find("Plugin exit callback threw") != std::string::npos);
        CHECK(mgr->unload("plug") == MGEC__NOENT);
        REQUIRE(mgr->init_plugin("plug", good_plugin_init) == 0);
    }
    SECTION("loaded plugin still owned by manager")
    {
        init = good_plugin_init;
        REQUIRE(mgr->init_plugin("plug", plugin) == 0);
        CHECK(exits == 0);
    }
    mgr.reset();
    CHECK(exits == 1);
}

TEST_CASE("manager - init_plugin rejects incompatible framework version", "[manager]")
{
    auto mgr = mmp::manager::create();
    SECTION("different major")
    {
        constexpr auto major = MEGO__MAKE_VERSION_NUMBER(MGPF_VER_MAJOR + 1, 0, 0);
        REQUIRE(mgr->init_plugin("plug_ver", versioned_plugin_init<major>) == -1);
    }
    SECTION("newer minor")
    {
        constexpr auto minor = MEGO__MAKE_VERSION_NUMBER(MGPF_VER_MAJOR, MGPF_VER_MINOR + 1, 0);
        REQUIRE(mgr->init_plugin("plug_ver", versioned_plugin_init<minor>) == -1);
    }
    REQUIRE(mgr->unload("plug_ver") == MGEC__NOENT);
}

TEST_CASE("manager - compatible plugin build information is published with explicit lengths",
          "[manager][init]")
{
    auto mgr = mmp::manager::create();
    constexpr auto patched = MEGO__MAKE_VERSION_NUMBER(MGPF_VER_MAJOR, MGPF_VER_MINOR, 99999);
    constexpr auto earlier = MEGO__MAKE_VERSION_NUMBER(MGPF_VER_MAJOR, 0, 0);
    REQUIRE(mgr->init_plugin("patch", versioned_plugin_init<patched>) == 0);
    REQUIRE(mgr->init_plugin("earlier", versioned_plugin_init<earlier>) == 0);
    int visits = 0;
    mgr->foreach_all_object_parameter(test_factory::instance(),
        [&](const mmp::const_plugin_param_ptr& plugin, const mmp::const_object_param_ptr&)
        {
            ++visits;
            CHECK(plugin->version_ == (plugin->id() == "patch" ? patched : earlier));
            CHECK(plugin->builddate_ == "2025-01-02");
            CHECK(plugin->buildtime_ == "12:34:56");
        });
    CHECK(visits == 2);
}

TEST_CASE("manager - invalid registration arguments do not reserve the object id",
          "[manager][init]")
{
    static std::vector<std::pair<const char*, MemeInteger_t>> errors;
    errors.clear();
    auto init = [](const mgpf_init_params* p, mmint_t size, mgpf_exit_func_ptr* out)
    {
        auto handle = p->manage_services->manage;
        auto id = (const MemeByte_t*)"test.object";
        mgpf_build_info_t info{};
        info.version = MGPF_VER_NUMBER;
        mgpf_register_params_t rp{ (const MemeByte_t*)"test.type", 9, test_create_func, test_destroy_func };
        auto no_create = rp;
        no_create.create_func = nullptr;
        auto no_destroy = rp;
        no_destroy.destroy_func = nullptr;
        errors = {
            { "missing service handle", p->manage_services->invoke_service(nullptr, id, 11, nullptr) },
            { "missing info handle", p->register_plugin_info(nullptr, &info, sizeof(info)) },
            { "missing build info", p->register_plugin_info(handle, nullptr, sizeof(info)) },
            { "missing object handle", p->register_object(nullptr, id, 11, &rp, sizeof(rp)) },
            { "empty id", p->register_object(handle, id, 0, &rp, sizeof(rp)) },
            { "missing params", p->register_object(handle, id, 11, nullptr, sizeof(rp)) },
            { "missing create", p->register_object(handle, id, 11, &no_create, sizeof(rp)) },
            { "missing destroy", p->register_object(handle, id, 11, &no_destroy, sizeof(rp)) }
        };
        return good_plugin_init(p, size, out);
    };
    auto mgr = mmp::manager::create();
    const auto ec = mgr->init_plugin("plugin", init);
    for (const auto& error : errors)
    {
        INFO(error.first);
        CHECK(error.second == MGEC__INVAL);
    }
    REQUIRE(ec == 0);
    REQUIRE(mgr->unload("plugin") == 0);
}

TEST_CASE("manager - unload of unknown plugin returns MGEC__NOENT", "[manager]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->unload("nope") == MGEC__NOENT);
}

TEST_CASE("manager - resume of unknown plugin returns MGEC__NOENT", "[manager]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->resume("nope") == MGEC__NOENT);
}

TEST_CASE("manager - try_pause of unknown plugin returns 0", "[manager]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->try_pause("nope") == 0);
}

TEST_CASE("manager - load_by_path with nonexistent file returns error", "[manager]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("plug_path", "Z:/definitely/not/here.dll") < 0);
    REQUIRE(mgr->unload("plug_path") == MGEC__NOENT);
}

// ---------------------------------------------------------------------------
// manager::create_object
// ---------------------------------------------------------------------------

TEST_CASE("manager - create_object success and object payload", "[manager][create]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug1", good_plugin_init) == 0);

    mmp::app_service_adapter app;
    test_factory& factory = test_factory::instance();

    auto [obj, ec] = mgr->create_object("test.object", "plug1", app, factory);
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);

    CHECK(obj->payload() == 7);
    obj.reset();
    REQUIRE(mgr->unload("plug1") == 0);
}

TEST_CASE("manager - create_object rejects a non-singleton factory", "[manager][create]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug1", good_plugin_init) == 0);

    mmp::app_service_adapter app;

    // A local factory is not Factory::instance(); the adapter would be destroyed
    // through a different object, so it must be rejected.
    test_factory local_factory;
    auto [obj, ec] = mgr->create_object("test.object", "plug1", app, local_factory);
    REQUIRE(ec == -1);
    REQUIRE(obj == nullptr);

    // The singleton works as before.
    auto [obj2, ec2] = mgr->create_object("test.object", "plug1", app, test_factory::instance());
    REQUIRE(ec2 == 0);
    REQUIRE(obj2 != nullptr);
    obj2.reset();

    REQUIRE(mgr->unload("plug1") == 0);
}

TEST_CASE("manager - create_object_ptr forwards the request and releases the plugin on failure",
          "[manager][create][app_service]")
{
    // The C callbacks cannot capture the test's locals.
    enum class outcome { success, null_object, exception };
    static outcome result;
    static int calls;
    static std::string requested_id;
    static const mgpf_app_services_t* services;
    calls = 0;
    requested_id.clear();
    services = nullptr;
    g_object_destroyed = 0;

    SECTION("valid object") { result = outcome::success; }
    SECTION("create_func returns null") { result = outcome::null_object; }
    SECTION("create_func throws") { result = outcome::exception; }

    auto init = [](const mgpf_init_params* params, mmint_t, mgpf_exit_func_ptr* out)
    {
        mgpf_register_params_t rp{};
        rp.app_type = (const MemeByte_t*)"test.type";
        rp.app_type_slen = 9;
        rp.destroy_func = counting_destroy_func;
        rp.create_func = [](mgpf_obj_params* p, mmint_t size) -> void*
        {
            ++calls;
            if (!p || size < (mmint_t)sizeof(*p) || !p->obj_id || !p->preproc)
                return nullptr;
            requested_id.assign((const char*)p->obj_id, (size_t)p->id_slen);
            services = p->app_services;
            if (result == outcome::exception)
                throw std::runtime_error("create failed");
            if (result == outcome::null_object)
                return nullptr;
            return test_create_func(p, size);
        };
        *out = test_exit_func;
        return params->register_object(params->manage_services->manage,
            (const MemeByte_t*)"probe", 5, &rp, sizeof(rp));
    };

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plugin", init) == 0);
    mmp::app_service_adapter app;
    auto& factory = test_factory::instance();
    mmp::iplugin sentinel;
    mmp::iplugin* raw = &sentinel;
    const auto ec = mgr->create_object_ptr(mmx::string_view("probe.trailing", 5),
                                           "plugin", app, factory, raw);
    CHECK(calls == 1);
    CHECK(requested_id == "probe");
    CHECK(services == &app.application_services());
    CHECK(g_object_destroyed == 0);
    if (result == outcome::success)
    {
        REQUIRE(ec == 0);
        REQUIRE(raw != nullptr);
        REQUIRE(raw != &sentinel);
        CHECK(mgr->unload("plugin") == MGEC__BUSY);
        CHECK(factory.destroy_adapt(raw) == 0);
        CHECK(g_object_destroyed == 1);
    }
    else
    {
        CHECK(ec == -1);
        CHECK(raw == nullptr);
    }
    REQUIRE(mgr->unload("plugin") == 0);
}

TEST_CASE("manager - plugin lookup respects the entire byte span", "[manager][create]")
{
    auto mgr = mmp::manager::create();
    const char bytes[] = {'p', 'l', 'u', 'g', '\0', 'x', '!'};
    const mmx::string_view id(bytes, 6);
    REQUIRE(mgr->init_plugin("plug", good_plugin_init) == 0);
    REQUIRE(mgr->init_plugin(id.to_string(), good_plugin_init) == 0);

    mmp::app_service_adapter app;
    auto [object, ec] = mgr->create_object("test.object", id, app, test_factory::instance());
    REQUIRE(ec == 0);
    REQUIRE(object != nullptr);
    CHECK(mgr->unload("plug") == 0);
    // With one plugin left, the short prefix must still miss.
    auto [missing, miss] = mgr->create_object("test.object", "plug", app, test_factory::instance());
    CHECK(miss == -1);
    CHECK(missing == nullptr);
    auto [again, ok] = mgr->create_object("test.object", id, app, test_factory::instance());
    REQUIRE(ok == 0);
    REQUIRE(again != nullptr);
    again.reset();
    CHECK(mgr->unload(id) == MGEC__BUSY);
    object.reset();
    CHECK(mgr->unload(id) == 0);
}

TEST_CASE("manager - create_object unknown object id returns -1", "[manager][create]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug1", good_plugin_init) == 0);

    mmp::app_service_adapter app;
    test_factory& factory = test_factory::instance();

    auto [obj, ec] = mgr->create_object("no.such.object", "plug1", app, factory);
    REQUIRE(ec < 0);
    REQUIRE(obj == nullptr);

    mgr->unload("plug1");
}

TEST_CASE("manager - create_object unknown plugin id returns -1", "[manager][create]")
{
    auto mgr = mmp::manager::create();
    mmp::app_service_adapter app;
    test_factory& factory = test_factory::instance();

    auto [obj, ec] = mgr->create_object("test.object", "no.such.plugin", app, factory);
    REQUIRE(ec < 0);
    REQUIRE(obj == nullptr);
}

TEST_CASE("manager - create_object with mismatched app_type fails", "[manager][create]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug1", good_plugin_init) == 0);

    mmp::app_service_adapter app;
    wrong_type_factory& factory = wrong_type_factory::instance();

    auto [obj, ec] = mgr->create_object("test.object", "plug1", app, factory);
    REQUIRE(ec < 0);
    REQUIRE(obj == nullptr);

    mgr->unload("plug1");
}

TEST_CASE("manager - unload busy while created object still alive", "[manager][create]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug1", good_plugin_init) == 0);

    mmp::app_service_adapter app;
    test_factory& factory = test_factory::instance();

    auto [obj, ec] = mgr->create_object("test.object", "plug1", app, factory);
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);

    // object holds a plugin reference: unload must report busy
    REQUIRE(mgr->unload("plug1") == MGEC__BUSY);

    // releasing the object drops the reference; unload then succeeds
    obj.reset();
    REQUIRE(mgr->unload("plug1") == 0);
}

// ---------------------------------------------------------------------------
// callbacks: objloaded / uninstall
// ---------------------------------------------------------------------------

TEST_CASE("manager - objloaded callback fires on init_plugin", "[manager][callback]")
{
    auto mgr = mmp::manager::create();

    int loaded = 0;
    std::string loaded_plugin, loaded_object;
    mgr->register_objloaded_callback("caller", "test.type",
        [&](const memepp::string_view& _pid, const memepp::string_view& _oid)
        {
            ++loaded;
            loaded_plugin.assign((const char*)_pid.bytes(), (size_t)_pid.size());
            loaded_object.assign((const char*)_oid.bytes(), (size_t)_oid.size());
        });

    REQUIRE(mgr->init_plugin("plug1", good_plugin_init) == 0);
    REQUIRE(loaded == 1);
    REQUIRE(loaded_plugin == "plug1");
    REQUIRE(loaded_object == "test.object");

    mgr->unload("plug1");
}

TEST_CASE("manager - uninstall callback fires on unload", "[manager][callback]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug1", good_plugin_init) == 0);

    int unloaded = 0;
    std::string unloaded_object;
    mgr->register_uninstall_callback("caller", "test.type",
        [&](const memepp::string_view& _pid, const memepp::string_view& _oid)
        {
            ++unloaded;
            unloaded_object.assign((const char*)_oid.bytes(), (size_t)_oid.size());
        });

    REQUIRE(mgr->unload("plug1") == 0);
    REQUIRE(unloaded == 1);
    REQUIRE(unloaded_object == "test.object");
}

TEST_CASE("manager - busy unload does not notify and keeps the plugin usable", "[manager][callback]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug1", good_plugin_init) == 0);

    int uninstalled = 0;
    mgr->register_uninstall_callback("caller", "test.type",
        [&](const memepp::string_view&, const memepp::string_view&) { ++uninstalled; });

    mmp::app_service_adapter app;
    test_factory& factory = test_factory::instance();

    auto [obj, ec] = mgr->create_object("test.object", "plug1", app, factory);
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);

    // Busy: nothing is torn down, so the host must not be notified.
    REQUIRE(mgr->unload("plug1") == MGEC__BUSY);
    REQUIRE(uninstalled == 0);

    // A failed unload must leave the plugin usable.
    auto [obj2, ec2] = mgr->create_object("test.object", "plug1", app, factory);
    REQUIRE(ec2 == 0);
    REQUIRE(obj2 != nullptr);
    obj2.reset();

    obj.reset();
    REQUIRE(mgr->unload("plug1") == 0);
    REQUIRE(uninstalled == 1);
}

TEST_CASE("manager - the last destroy callback must finish before unload",
          "[manager][create][callback]")
{
    static std::promise<void> entered, proceed;
    entered = std::promise<void>{};
    proceed = std::promise<void>{};
    auto ready = entered.get_future();
    auto init = [](const mgpf_init_params* params, mmint_t, mgpf_exit_func_ptr* out) {
        mgpf_register_params_t reg{(const MemeByte_t*)"test.type", 9, test_create_func,
            [](void* p) -> MemeInteger_t {
                entered.set_value();
                proceed.get_future().wait_for(std::chrono::seconds(5));
                return test_destroy_func(p);
            }};
        *out = test_exit_func;
        return params->register_object(params->manage_services->manage,
            (const MemeByte_t*)"test.object", 11, &reg, sizeof(reg));
    };

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug", init) == 0);
    mmp::app_service_adapter app;
    auto [obj, ec] = mgr->create_object("test.object", "plug", app, test_factory::instance());
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);

    std::thread worker([held = std::move(obj)]() mutable { held.reset(); });
    const auto status = ready.wait_for(std::chrono::seconds(5));
    const auto during = mgr->unload("plug");
    proceed.set_value();
    worker.join();
    REQUIRE(status == std::future_status::ready);
    CHECK(during == MGEC__BUSY);
    CHECK(mgr->unload("plug") == 0);
}

TEST_CASE("manager - unload with timeout waits for the last object", "[manager][callback]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug1", good_plugin_init) == 0);

    int uninstalled = 0;
    mgr->register_uninstall_callback("caller", "test.type",
        [&](const memepp::string_view&, const memepp::string_view&) { ++uninstalled; });

    mmp::app_service_adapter app;
    test_factory& factory = test_factory::instance();

    auto [obj, ec] = mgr->create_object("test.object", "plug1", app, factory);
    REQUIRE(ec == 0);

    std::shared_ptr<test_adapter> holder = obj;
    obj.reset();
    const auto start = std::chrono::steady_clock::now();
    std::thread releaser([o = std::move(holder)]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        o.reset();
    });

    auto rc = mgr->unload("plug1", std::chrono::milliseconds(3000));
    const auto elapsed = std::chrono::steady_clock::now() - start;

    releaser.join();

    REQUIRE(rc == 0);
    REQUIRE(elapsed >= std::chrono::milliseconds(50));
    REQUIRE(uninstalled == 1);
}

TEST_CASE("manager - unload with timeout reports busy when the object stays alive", "[manager][callback]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug1", good_plugin_init) == 0);

    int uninstalled = 0;
    mgr->register_uninstall_callback("caller", "test.type",
        [&](const memepp::string_view&, const memepp::string_view&) { ++uninstalled; });

    mmp::app_service_adapter app;
    test_factory& factory = test_factory::instance();

    auto [obj, ec] = mgr->create_object("test.object", "plug1", app, factory);
    REQUIRE(ec == 0);

    const auto start = std::chrono::steady_clock::now();
    auto rc = mgr->unload("plug1", std::chrono::milliseconds(100));
    const auto elapsed = std::chrono::steady_clock::now() - start;

    REQUIRE(rc == MGEC__BUSY);
    REQUIRE(elapsed >= std::chrono::milliseconds(50));
    REQUIRE(uninstalled == 0);

    obj.reset();
    REQUIRE(mgr->unload("plug1") == 0);
    REQUIRE(uninstalled == 1);
}

TEST_CASE("manager - objloaded callbacks skip objects without a subscriber", "[manager][callback]")
{
    int loaded_a = 0;
    int loaded_b = 0;
    std::string obj_a;
    std::string obj_b;

    // Two managers cover both container orders: whichever object is visited
    // first, the subscribed one must still be notified.
    {
        auto mgr = mmp::manager::create();
        mgr->register_objloaded_callback("caller", "type.b",
            [&](const memepp::string_view&, const memepp::string_view& _oid)
            {
                ++loaded_b;
                obj_b.assign((const char*)_oid.bytes(), (size_t)_oid.size());
            });

        REQUIRE(mgr->init_plugin("plug_two_types", two_type_plugin_init) == 0);
        REQUIRE(mgr->unload("plug_two_types") == 0);
    }

    {
        auto mgr = mmp::manager::create();
        mgr->register_objloaded_callback("caller", "type.a",
            [&](const memepp::string_view&, const memepp::string_view& _oid)
            {
                ++loaded_a;
                obj_a.assign((const char*)_oid.bytes(), (size_t)_oid.size());
            });

        REQUIRE(mgr->init_plugin("plug_two_types", two_type_plugin_init) == 0);
        REQUIRE(mgr->unload("plug_two_types") == 0);
    }

    REQUIRE(loaded_a == 1);
    REQUIRE(obj_a == "obj.a");
    REQUIRE(loaded_b == 1);
    REQUIRE(obj_b == "obj.b");
}

TEST_CASE("manager - throwing callbacks do not break init/unload", "[manager][callback]")
{
    auto mgr = mmp::manager::create();

    mgr->register_objloaded_callback("caller", "test.type",
        [](const memepp::string_view&, const memepp::string_view&)
        { throw std::runtime_error("cb boom"); });

    REQUIRE(mgr->init_plugin("plug1", good_plugin_init) == 0);

    mgr->register_uninstall_callback("caller", "test.type",
        [](const memepp::string_view&, const memepp::string_view&)
        { throw std::runtime_error("cb boom"); });

    REQUIRE(mgr->unload("plug1") == 0);
}

// ---------------------------------------------------------------------------
// app_service_adapter
// ---------------------------------------------------------------------------

TEST_CASE("app_service_adapter - version round trip and service wiring", "[app_service]")
{
    mmp::app_service_adapter app;
    REQUIRE(app.version() == 0);
    app.version(42);
    REQUIRE(app.version() == 42);

    auto& svc = app.application_services();
    REQUIRE(svc.app != nullptr);
    REQUIRE(svc.log_func != nullptr);
    REQUIRE(svc.invoke_service != nullptr);
    REQUIRE(svc.version == 42);
}

TEST_CASE("app_service_adapter - invoke callback with null args returns MGEC__INVAL", "[app_service]")
{
    mmp::app_service_adapter app;
    auto& svc = app.application_services();
    REQUIRE(svc.invoke_service(nullptr, (const uint8_t*)"s", 1, nullptr) == MGEC__INVAL);
    REQUIRE(svc.invoke_service(svc.app, nullptr, 0, nullptr) == MGEC__INVAL);
}

TEST_CASE("app_service_adapter - invoke reports not implemented when no handler", "[app_service]")
{
    mmp::app_service_adapter app;
    auto& svc = app.application_services();

    // The invoke handler hook is reserved for a future version. Until it is
    // wired, a call must report "not implemented" instead of faking success.
    REQUIRE(svc.invoke_service(svc.app, (const uint8_t*)"svc", 3, nullptr) == MGEC__INVAL);
}

TEST_CASE("app_service_adapter - logging without a handler is a no-op", "[app_service]")
{
    mmp::app_service_adapter app;
    auto& svc = app.application_services();
    const uint8_t msg[] = {'m', 's', 'g'};
    REQUIRE_NOTHROW(svc.log_func(nullptr, mgpf_loglvl_info, msg, sizeof(msg)));
    REQUIRE_NOTHROW(svc.log_func(svc.app, mgpf_loglvl_info, msg, sizeof(msg)));
}

// ---------------------------------------------------------------------------
// manager::set_log_callback
// ---------------------------------------------------------------------------

TEST_CASE("manager - log callback receives framework messages", "[manager][log]")
{
    auto mgr = mmp::manager::create();

    int logged = 0;
    mgr->set_log_callback([&](mgpf_loglvl_e, const memepp::string_view&) { ++logged; });

    // unknown plugin creation logs a warning
    mmp::app_service_adapter app;
    test_factory& factory = test_factory::instance();
    auto [obj, ec] = mgr->create_object("ghost", "ghost", app, factory);
    REQUIRE(ec < 0);
    REQUIRE(logged >= 1);
}

// ---------------------------------------------------------------------------
// plugin_parameter::copy
// ---------------------------------------------------------------------------

TEST_CASE("manager - parameter copies can be edited without changing the original", "[manager][copy]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("original", good_plugin_init) == 0);
    int visits = 0;
    mgr->foreach_all_object_parameter(test_factory::instance(), [&](const auto& plugin, const auto& object) {
        ++visits;
        auto copied = plugin->copy();
        auto item = object->copy();
        REQUIRE(copied != nullptr);
        REQUIRE(item != nullptr);
        CHECK(copied->status_ == mmp::plugin_status_t::loaded);
        CHECK(copied->id() == "original");
        CHECK(copied->objects_.at("test.object") == object);
        CHECK(item->id() == "test.object");
        CHECK(item->app_type_ == "test.type");
        copied->objects_.clear();
        item->app_type_ = "edited";
        CHECK(plugin->objects_.size() == 1);
        CHECK(object->app_type_ == "test.type");
    });
    CHECK(visits == 1);
    CHECK(mgr->unload("original") == 0);
}

// ---------------------------------------------------------------------------
// create_object failure paths
// ---------------------------------------------------------------------------

TEST_CASE("manager - a rejected plugin object is destroyed", "[manager][create]")
{
    g_object_created     = 0;
    g_object_destroyed   = 0;
    g_object_fill_type   = (const MemeByte_t*)"bad.type";
    g_object_fill_length = 8;

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_count", counting_plugin_init) == 0);

    mmp::app_service_adapter app;
    // Reports the registered type, so the plugin object is actually created and
    // then rejected by the post-creation validation.
    test_factory& factory = test_factory::instance();

    auto [obj, ec] = mgr->create_object("counted.object", "plug_count", app, factory);

    REQUIRE(ec < 0);
    REQUIRE(obj == nullptr);
    REQUIRE(g_object_created == 1);
    REQUIRE(g_object_destroyed == 1);   // must not leak on rejection

    REQUIRE(mgr->unload("plug_count") == 0);
}

TEST_CASE("manager - an object is destroyed when the adapter throws", "[manager][create]")
{
    g_object_created     = 0;
    g_object_destroyed   = 0;
    g_object_fill_type   = (const MemeByte_t*)"test.type";
    g_object_fill_length = 9;

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_count", counting_plugin_init) == 0);

    mmp::app_service_adapter app;
    throwing_factory& factory = throwing_factory::instance();

    bool thrown = false;
    try {
        mgr->create_object("counted.object", "plug_count", app, factory);
    }
    catch (const std::bad_alloc&) {
        thrown = true;
    }

    REQUIRE(thrown);
    REQUIRE(g_object_created == 1);
    REQUIRE(g_object_destroyed == 1);   // must not leak when create_adapt throws

    REQUIRE(mgr->unload("plug_count") == 0);
}

// ---------------------------------------------------------------------------
// app_type length semantics
// ---------------------------------------------------------------------------

TEST_CASE("manager - app_type with an embedded NUL keeps every byte", "[manager][apptype]")
{
    static const MemeByte_t type_bytes[5] = { 'a', 'b', 0, 'c', 'd' };
    g_app_type_bytes  = type_bytes;
    g_app_type_length = 5;

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_nul", app_type_plugin_init) == 0);

    mmp::app_service_adapter app;
    app_type_factory::configured_type() = memepp::string(type_bytes, 5);
    app_type_factory& factory = app_type_factory::instance();
    auto [obj, ec] = mgr->create_object("app.object", "plug_nul", app, factory);
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);

    obj.reset();
    REQUIRE(mgr->unload("plug_nul") == 0);
}

TEST_CASE("manager - a negative app_type length means NUL terminated", "[manager][apptype]")
{
    static const MemeByte_t type_bytes[10] = { 't', 'e', 's', 't', '.', 't', 'y', 'p', 'e', 0 };
    g_app_type_bytes  = type_bytes;
    g_app_type_length = -1;

    auto mgr = mmp::manager::create();

    int uninstall_fired = 0;
    mgr->register_uninstall_callback(
        memepp::string_view((const MemeByte_t*)"case", 4),
        memepp::string_view(type_bytes, 9),
        [&](const memepp::string_view&, const memepp::string_view&) { ++uninstall_fired; });

    REQUIRE(mgr->init_plugin("plug_neg", app_type_plugin_init) == 0);

    mmp::app_service_adapter app;
    app_type_factory::configured_type() = memepp::string(type_bytes, 9);
    app_type_factory& factory = app_type_factory::instance();
    auto [obj, ec] = mgr->create_object("app.object", "plug_neg", app, factory);
    REQUIRE(ec == 0);
    obj.reset();

    REQUIRE(mgr->unload("plug_neg") == 0);
    // the stored value is the 9 declared bytes, not a bogus length
    REQUIRE(uninstall_fired == 1);
}

TEST_CASE("manager - an invalid app_type is rejected at registration", "[manager][apptype]")
{
    g_app_type_bytes  = (const MemeByte_t*)"test.type";
    g_app_type_length = 0;

    {
        auto mgr = mmp::manager::create();
        REQUIRE(mgr->init_plugin("plug_zero", app_type_plugin_init) == MGEC__INVAL);
        REQUIRE(mgr->unload("plug_zero") == MGEC__NOENT);
    }

    g_app_type_bytes  = nullptr;
    g_app_type_length = 9;

    {
        auto mgr = mmp::manager::create();
        REQUIRE(mgr->init_plugin("plug_null", app_type_plugin_init) == MGEC__INVAL);
        REQUIRE(mgr->unload("plug_null") == MGEC__NOENT);
    }
}

// ---------------------------------------------------------------------------
// foreach_all_object_parameter
// ---------------------------------------------------------------------------

TEST_CASE("manager - foreach_all_object_parameter visits every plugin/object pair", "[manager][foreach]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plugA", plugin_a_two_objects_init) == 0);
    REQUIRE(mgr->init_plugin("plugB", plugin_b_two_objects_init) == 0);

    test_factory& factory = test_factory::instance();
    std::vector<std::string> seen;
    mgr->foreach_all_object_parameter(factory,
        [&](const mmp::const_plugin_param_ptr& _pp, const mmp::const_object_param_ptr& _op)
        {
            seen.push_back(parameter_key(_pp, _op));
        });

    // the containers are unordered: compare the visited set, not the order
    std::sort(seen.begin(), seen.end());
    REQUIRE(seen.size() == 4);
    REQUIRE(seen[0] == "plugA/pluginA.object.1");
    REQUIRE(seen[1] == "plugA/pluginA.object.2");
    REQUIRE(seen[2] == "plugB/pluginB.object.1");
    REQUIRE(seen[3] == "plugB/pluginB.object.2");

    REQUIRE(mgr->unload("plugA") == 0);
    REQUIRE(mgr->unload("plugB") == 0);
}

TEST_CASE("manager - foreach_all_object_parameter continues while the bool callback returns true", "[manager][foreach]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plugA", plugin_a_two_objects_init) == 0);

    test_factory& factory = test_factory::instance();
    std::vector<std::string> seen;
    mgr->foreach_all_object_parameter(factory,
        [&](const mmp::const_plugin_param_ptr& _pp, const mmp::const_object_param_ptr& _op) -> bool
        {
            seen.push_back(parameter_key(_pp, _op));
            return true;
        });

    std::sort(seen.begin(), seen.end());
    REQUIRE(seen.size() == 2);
    REQUIRE(seen[0] == "plugA/pluginA.object.1");
    REQUIRE(seen[1] == "plugA/pluginA.object.2");

    REQUIRE(mgr->unload("plugA") == 0);
}

TEST_CASE("manager - foreach_all_object_parameter stops when the bool callback returns false", "[manager][foreach]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plugA", plugin_a_two_objects_init) == 0);

    test_factory& factory = test_factory::instance();
    std::vector<std::string> seen;
    mgr->foreach_all_object_parameter(factory,
        [&](const mmp::const_plugin_param_ptr& _pp, const mmp::const_object_param_ptr& _op) -> bool
        {
            seen.push_back(parameter_key(_pp, _op));
            return seen.size() < 2;
        });

    REQUIRE(seen.size() == 2);
    // two distinct objects: the old implementation visited the first one twice
    REQUIRE(seen[0] != seen[1]);

    REQUIRE(mgr->unload("plugA") == 0);
}

// ---------------------------------------------------------------------------
// Cross-module exception handling
// ---------------------------------------------------------------------------

namespace {

struct throwing_destroy_object
{
    mgpf_plugin_t base;
};

int g_throwing_destroy_calls = 0;

// manager copies its logger before dispatch. A copy can fail even when the
// callable itself never throws. Disarm first so reporting the failure works.
struct log_copy_state
{
    enum fault { none, standard, unknown } next = none;
    bool wait_for_destroy = false;
    std::string messages;
};

struct copy_failing_logger
{
    log_copy_state& state;
    explicit copy_failing_logger(log_copy_state& s) : state(s) {}
    copy_failing_logger(const copy_failing_logger& other) : state(other.state)
    {
        if (state.wait_for_destroy && !g_throwing_destroy_calls)
            return;
        const auto fault = std::exchange(state.next, log_copy_state::none);
        if (fault == log_copy_state::standard)
            throw std::runtime_error("logger copy failed");
        if (fault == log_copy_state::unknown)
            throw 42;
    }

    void operator()(mgpf_loglvl_e, const mmx::string_view& message) const
    {
        state.messages.append(message.data(), message.size());
    }
};

void* throwing_destroy_create(mgpf_obj_params* _params, mmint_t _stsize)
{
    if (!_params || _stsize < (mmint_t)sizeof(mgpf_obj_params_t))
        return nullptr;

    auto* obj = new throwing_destroy_object();
    obj->base.object = obj;

    MemeInteger_t ec = _params->preproc(&obj->base, sizeof(throwing_destroy_object),
                                        (const MemeByte_t*)"throw.type", 10);
    if (ec) {
        delete obj;
        return nullptr;
    }
    return obj;
}

MemeInteger_t throwing_destroy_destroy(void* _p)
{
    ++g_throwing_destroy_calls;
    delete static_cast<throwing_destroy_object*>(_p);
    throw std::runtime_error("destroy boom");
}

struct throwing_destroy_helper
{
    static void* create_func(mgpf_obj_params* _p, mmint_t _s) { return throwing_destroy_create(_p, _s); }
    static MemeInteger_t destroy_func(void* _p) { return throwing_destroy_destroy(_p); }
};

MemeInteger_t throwing_destroy_plugin_init(const mgpf_init_params* _params, mmint_t _stsize,
                                           mgpf_exit_func_ptr* _out)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    auto ec = reg.init();
    if (ec) return ec;
    ec = reg.register_object<throwing_destroy_helper>("td.object",
                                                      (const MemeByte_t*)"throw.type", 10);
    if (ec) return ec;
    *_out = test_exit_func;
    return 0;
}

struct throwing_destroy_adapter : public mmp::iplugin
{
    MGPF_ADAPTERCLASS_MEMBER(throwing_destroy_adapter, throwing_destroy_object)
};

struct throwing_destroy_factory
    : public mmp::object_adapter<throwing_destroy_adapter, throwing_destroy_object>
{
    memepp::string app_type() const override { return "throw.type"; }

    static throwing_destroy_factory& instance()
    {
        static throwing_destroy_factory factory;
        return factory;
    }
};

} // namespace

TEST_CASE("manager - a throwing destroy callback can outlive its diagnostics owner",
          "[manager][create][callback]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_td", throwing_destroy_plugin_init) == 0);
    mmp::app_service_adapter app;
    auto [obj, ec] = mgr->create_object("td.object", "plug_td", app,
                                        throwing_destroy_factory::instance());
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);

    std::weak_ptr<mmp::manager> owner = mgr;
    mgr.reset();
    REQUIRE(owner.expired());
    g_throwing_destroy_calls = 0;
    obj.reset();
    CHECK(g_throwing_destroy_calls == 1);
}

TEST_CASE("manager - destroy callback throwing is caught", "[manager][create]")
{
    auto mgr = mmp::manager::create();
    std::string logs;
    mgr->set_log_callback([&](mgpf_loglvl_e, const memepp::string_view& _sv)
    {
        logs.append(reinterpret_cast<const char*>(_sv.data()), _sv.size());
        logs.push_back('\n');
    });

    REQUIRE(mgr->init_plugin("plug_td", throwing_destroy_plugin_init) == 0);

    mmp::app_service_adapter app;
    auto [obj, ec] = mgr->create_object("td.object", "plug_td", app,
                                        throwing_destroy_factory::instance());
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);

    g_throwing_destroy_calls = 0;
    obj.reset();   // adapter dtor calls the plugin destroy callback, which throws
    REQUIRE(g_throwing_destroy_calls == 1);
    REQUIRE(logs.find("Plugin destroy callback threw") != std::string::npos);

    REQUIRE(mgr->unload("plug_td") == 0);
}

TEST_CASE("manager - reselecting an object resolves the matching factory and releases metadata",
          "[manager][create][callback]")
{
    auto init = [](const mgpf_init_params* params, mmint_t size, mgpf_exit_func_ptr* out) {
        mgpfpp::external::plugin_registrar reg(params, size);
        auto ec = reg.init();
        if (ec) return ec;
        auto type = reinterpret_cast<const MemeByte_t*>("test.type");
        ec = reg.register_object<test_helper>("first", type, 9);
        if (ec) return ec;
        *out = test_exit_func;
        return reg.register_object<counting_helper>("second", type, 9);
    };
    mmx::string_view id("first");
    struct selecting_factory : test_factory
    {
        mmx::string_view& id;
        explicit selecting_factory(mmx::string_view& target) : id(target) {}
        mmx::string app_type() const override
        {
            id = mmx::string_view("second");
            return test_factory::app_type();
        }
    } factory(id);

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug", init) == 0);
    std::weak_ptr<const mmp::object_parameter> selected;
    mgr->foreach_all_object_parameter(factory, [&](const auto&, const auto& object) {
        if (object->id() == "second")
            selected = object;
    });
    REQUIRE_FALSE(selected.expired());
    mmp::app_service_adapter app;
    mmp::iplugin* raw = nullptr;
    g_object_created = g_object_destroyed = 0;
    g_object_fill_type = reinterpret_cast<const MemeByte_t*>("test.type");
    g_object_fill_length = 9;
    REQUIRE(mgr->create_object_ptr(id, "plug", app, factory, raw) == 0);
    REQUIRE(raw != nullptr);
    CHECK(g_object_created == 1);
    CHECK(mgr->unload("plug") == MGEC__BUSY);
    mgr.reset();
    CHECK(selected.expired());
    CHECK(g_object_destroyed == 0);
    CHECK(factory.destroy_adapt(raw) == 0);
    CHECK(g_object_destroyed == 1);
}

TEST_CASE("manager - a factory changing plugins pins the selected instance",
          "[manager][create][callback]")
{
    mmx::string_view plugin("first");
    struct selecting_factory : test_factory
    {
        mmx::string_view& id;
        explicit selecting_factory(mmx::string_view& target) : id(target) {}
        mmx::string app_type() const override
        {
            id = mmx::string_view("second");
            return test_factory::app_type();
        }
    } factory(plugin);

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("first", good_plugin_init) == 0);
    REQUIRE(mgr->init_plugin("second", good_plugin_init) == 0);
    mmp::app_service_adapter app;
    mmp::iplugin* raw = nullptr;
    REQUIRE(mgr->create_object_ptr("test.object", plugin, app, factory, raw) == 0);
    REQUIRE(raw != nullptr);
    CHECK(mgr->unload("first") == 0);
    CHECK(mgr->unload("second") == MGEC__BUSY);
    REQUIRE(factory.destroy_adapt(raw) == 0);
    CHECK(mgr->unload("second") == 0);
}

TEST_CASE("manager - deferred destroy logs the request IDs seen after validation",
          "[manager][create][log]")
{
    const bool change_plugin = GENERATE(false, true);
    mmx::string_view plugin("plug_td"), object("td.object");
    auto& requested = change_plugin ? plugin : object;
    struct rebinding_factory : throwing_destroy_factory
    {
        mmx::string_view& id;
        std::string bytes = "validated";
        mutable int calls = 0;

        explicit rebinding_factory(mmx::string_view& target) : id(target) {}
        mmx::string app_type() const override
        {
            // The first call checks the registered type before object lookup.
            if (++calls == 2)
                id = mmx::string_view(bytes.data(), bytes.size());
            return throwing_destroy_factory::app_type();
        }
    } factory(requested);

    std::string error;
    auto mgr = mmp::manager::create();
    mgr->set_log_callback([&](mgpf_loglvl_e level, const mmx::string_view& text) {
        if (level == mgpf_loglvl_error)
            error.assign(text.data(), text.size());
    });
    REQUIRE(mgr->init_plugin("plug_td", throwing_destroy_plugin_init) == 0);
    mmp::app_service_adapter app;
    mmp::iplugin* raw = nullptr;
    g_throwing_destroy_calls = 0;
    REQUIRE(mgr->create_object_ptr(object, plugin, app, factory, raw) == 0);
    REQUIRE(raw != nullptr);
    CHECK(requested == "validated");

    // Neither the caller's view nor its backing bytes survive unchanged.
    requested = mmx::string_view("later");
    factory.bytes[0] = 'X';
    CHECK(factory.destroy_adapt(raw) == 0);
    CHECK(g_throwing_destroy_calls == 1);
    const char* expected = change_plugin ? "plugin(validated) object(td.object)"
                                         : "plugin(plug_td) object(validated)";
    CHECK(error.find(expected) != std::string::npos);
    REQUIRE(mgr->unload("plug_td") == 0);
}

TEST_CASE("manager - failing plugin init logs a reason, not bad_function_call", "[manager][log]")
{
    auto mgr = mmp::manager::create();
    std::string logs;
    mgr->set_log_callback([&](mgpf_loglvl_e, const memepp::string_view& _sv)
    {
        logs.append(reinterpret_cast<const char*>(_sv.data()), _sv.size());
        logs.push_back('\n');
    });

    REQUIRE(mgr->init_plugin("plug_throw", throwing_plugin_init) == -1);
    REQUIRE(logs.find("unknown exception") != std::string::npos);
    REQUIRE(logs.find("bad_function_call") == std::string::npos);
}

TEST_CASE("manager - log callback may re-enter the manager", "[manager][log]")
{
    auto mgr = mmp::manager::create();
    int calls = 0;
    mgr->set_log_callback([&](mgpf_loglvl_e, const memepp::string_view&)
    {
        ++calls;
        // Both calls take the manager lock; they must not deadlock here.
        (void)mgr->try_pause("no.such.plugin");
        (void)mgr->try_pause_idle();
    });

    REQUIRE(mgr->init_plugin("plug_throw", throwing_plugin_init) == -1);

    mmp::app_service_adapter app;
    auto [obj, ec] = mgr->create_object("ghost", "ghost", app, test_factory::instance());
    REQUIRE(ec < 0);
    REQUIRE(calls >= 2);
}

// ---------------------------------------------------------------------------
// Destroy callback throwing while the manager cleans up a rejected object
// ---------------------------------------------------------------------------

namespace {

struct throwing_cleanup_object
{
    mgpf_plugin_t base;
};

void* throwing_cleanup_create(mgpf_obj_params* _params, mmint_t _stsize)
{
    if (!_params || _stsize < (mmint_t)sizeof(mgpf_obj_params_t))
        return nullptr;

    auto* obj = new throwing_cleanup_object();
    obj->base.object = obj;

    // Deliberately report a different app_type: the manager rejects the object
    // after creation and runs its cleanup path, where destroy throws.
    MemeInteger_t ec = _params->preproc(&obj->base, sizeof(throwing_cleanup_object),
                                        (const MemeByte_t*)"wrong.type", 10);
    if (ec) {
        delete obj;
        return nullptr;
    }
    return obj;
}

MemeInteger_t throwing_cleanup_destroy(void* _p)
{
    ++g_throwing_destroy_calls;
    delete static_cast<throwing_cleanup_object*>(_p);
    throw std::runtime_error("cleanup destroy boom");
}

struct throwing_cleanup_helper
{
    static void* create_func(mgpf_obj_params* _p, mmint_t _s) { return throwing_cleanup_create(_p, _s); }
    static MemeInteger_t destroy_func(void* _p) { return throwing_cleanup_destroy(_p); }
};

MemeInteger_t throwing_cleanup_plugin_init(const mgpf_init_params* _params, mmint_t _stsize,
                                           mgpf_exit_func_ptr* _out)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    auto ec = reg.init();
    if (ec) return ec;
    ec = reg.register_object<throwing_cleanup_helper>("tc.object",
                                                      (const MemeByte_t*)"throw.type", 10);
    if (ec) return ec;
    *_out = test_exit_func;
    return 0;
}

struct throwing_cleanup_adapter : public mmp::iplugin
{
    MGPF_ADAPTERCLASS_MEMBER(throwing_cleanup_adapter, throwing_cleanup_object)
};

struct throwing_cleanup_factory
    : public mmp::object_adapter<throwing_cleanup_adapter, throwing_cleanup_object>
{
    memepp::string app_type() const override { return "throw.type"; }

    static throwing_cleanup_factory& instance()
    {
        static throwing_cleanup_factory factory;
        return factory;
    }
};

} // namespace

TEST_CASE("manager - destroy callback throwing during create cleanup is caught", "[manager][create]")
{
    auto mgr = mmp::manager::create();
    std::string logs;
    mgr->set_log_callback([&](mgpf_loglvl_e, const memepp::string_view& _sv)
    {
        logs.append(reinterpret_cast<const char*>(_sv.data()), _sv.size());
        logs.push_back('\n');
    });

    REQUIRE(mgr->init_plugin("plug_tc", throwing_cleanup_plugin_init) == 0);

    mmp::app_service_adapter app;
    g_throwing_destroy_calls = 0;
    auto [obj, ec] = mgr->create_object("tc.object", "plug_tc", app,
                                        throwing_cleanup_factory::instance());
    REQUIRE(ec != 0);
    REQUIRE(obj == nullptr);
    REQUIRE(g_throwing_destroy_calls == 1);
    REQUIRE(logs.find("Plugin destroy callback threw") != std::string::npos);

    REQUIRE(mgr->unload("plug_tc") == 0);
}

TEST_CASE("manager - a second exception while reporting a destroy failure releases the plugin",
          "[manager][create][log]")
{
    log_copy_state log;
    auto mgr = mmp::manager::create();
    mgr->set_log_callback(copy_failing_logger(log));
    g_throwing_destroy_calls = 0;
    // A rejected object emits a verification warning before cleanup starts.
    log.wait_for_destroy = true;
    log.next = log_copy_state::standard;
    mmp::app_service_adapter app;
    SECTION("adapter releases an accepted object")
    {
        REQUIRE(mgr->init_plugin("plug", throwing_destroy_plugin_init) == 0);
        auto [obj, ec] = mgr->create_object("td.object", "plug", app,
                                            throwing_destroy_factory::instance());
        REQUIRE(ec == 0);
        REQUIRE(obj != nullptr);
        obj.reset();
    }
    SECTION("manager cleans up a rejected object")
    {
        REQUIRE(mgr->init_plugin("plug", throwing_cleanup_plugin_init) == 0);
        auto [obj, ec] = mgr->create_object("tc.object", "plug", app,
                                            throwing_cleanup_factory::instance());
        CHECK(ec == -1);
        CHECK(obj == nullptr);
    }
    CHECK(g_throwing_destroy_calls == 1);
    CHECK(log.next == log_copy_state::none);
    CHECK(mgr->unload("plug") == 0);
}

TEST_CASE("manager - a failed copy of an existing subscriber preserves both callback lists",
          "[manager][callback]")
{
    struct observer
    {
        bool& fail;
        int& calls;
        observer(bool& flag, int& count) : fail(flag), calls(count) {}
        observer(const observer& other) : fail(other.fail), calls(other.calls)
        {
            if (fail) throw std::runtime_error("subscriber copy");
        }
        void operator()(const mmx::string_view&, const mmx::string_view&) const { ++calls; }
    };

    bool fail = false;
    int loaded = 0, removed = 0;
    auto mgr = mmp::manager::create();
    mgr->register_objloaded_callback("first", "test.type", observer(fail, loaded));
    mgr->register_uninstall_callback("first", "test.type", [&](const auto&, const auto&) { ++removed; });
    fail = true;
    REQUIRE_THROWS_AS(mgr->register_uninstall_callback("second", "test.type",
        [&](const auto&, const auto&) { ++removed; }), std::runtime_error);
    fail = false;
    REQUIRE(mgr->init_plugin("plug", good_plugin_init) == 0);
    REQUIRE(mgr->unload("plug") == 0);
    CHECK(loaded == 1);
    CHECK(removed == 1);
}

TEST_CASE("manager - failed callback replacement preserves the previous subscriptions",
          "[manager][callback]")
{
    struct failing_copy
    {
        failing_copy() = default;
        failing_copy(failing_copy&&) = default;
        failing_copy(const failing_copy&) { throw std::runtime_error("copy failed"); }
        void operator()(const mmx::string_view&, const mmx::string_view&) const {}
    };
    auto mgr = mmp::manager::create();
    int loaded = 0, removed = 0;
    mgr->register_objloaded_callback("host", "test.type", [&](const auto&, const auto&) { ++loaded; });
    mgr->register_uninstall_callback("host", "test.type", [&](const auto&, const auto&) { ++removed; });
    REQUIRE_THROWS_AS(mgr->register_objloaded_callback("host", "test.type", failing_copy{}),
                      std::runtime_error);
    REQUIRE_THROWS_AS(mgr->register_uninstall_callback("host", "test.type", failing_copy{}),
                      std::runtime_error);
    REQUIRE(mgr->init_plugin("plug", good_plugin_init) == 0);
    REQUIRE(mgr->unload("plug") == 0);
    CHECK(loaded == 1);
    CHECK(removed == 1);
}

TEST_CASE("manager - changing the caller's ID cannot redirect a load", "[manager][callback][load]")
{
    const bool builtin = GENERATE(false, true);
    const bool longer = GENERATE(false, true);
    auto mgr = mmp::manager::create();
    const std::string original = longer ? std::string(64, 'p') : "original";
    mmx::string id = longer
        ? mmx::string(original.data(), original.size(), mmx::string_storage_t::medium)
        : mmx::string(original.c_str());
    mgr->register_objloaded_callback("host", builtin ? "test.type" : "c.type",
        [&](const auto&, const auto&) { id = "changed"; });
    const auto rc = builtin ? mgr->init_plugin(id, good_plugin_init)
                            : mgr->load_by_path(id, MGPF_TEST_C_PLUGIN_PATH);
    REQUIRE(rc == 0);
    REQUIRE(id == "changed");
    CHECK(mgr->unload(id) == MGEC__NOENT);
    CHECK(mgr->unload(original.c_str()) == 0);
}

TEST_CASE("manager - rollback survives an exit failure even when its logger also fails",
          "[manager][callback][load][log]")
{
    static log_copy_state log;
    static int exits;
    exits = 0;
    auto init = [](const mgpf_init_params* p, mmint_t size, mgpf_exit_func_ptr* out) {
        auto rc = good_plugin_init(p, size, out);
        *out = []() -> MemeInteger_t {
            ++exits;
            log.next = log_copy_state::unknown;
            throw 42;
        };
        return rc;
    };
    auto mgr = mmp::manager::create();
    mgr->set_log_callback(copy_failing_logger(log));
    mgr->register_objloaded_callback("host", "test.type", [](const auto&, const auto&) {
        log.next = log_copy_state::standard;
        throw 42;
    });
    REQUIRE_THROWS_WITH(mgr->init_plugin("plug", init), "logger copy failed");
    CHECK(exits == 1);
    CHECK(log.next == log_copy_state::none);
    CHECK(mgr->unload("plug") == MGEC__NOENT);
    mgr->register_objloaded_callback("host", "test.type", {});
    REQUIRE(mgr->init_plugin("plug", good_plugin_init) == 0);
    REQUIRE(mgr->unload("plug") == 0);
}

TEST_CASE("manager - load releases its reservation if reporting a loaded callback failure throws",
          "[manager][callback][load][log]")
{
    const bool builtin = GENERATE(false, true);
    const auto type = builtin ? "test.type" : "c.type";
    log_copy_state log;
    auto mgr = mmp::manager::create();
    mgr->set_log_callback(copy_failing_logger(log));
    auto load = [&] {
        return builtin ? mgr->init_plugin("plug", good_plugin_init)
                       : mgr->load_by_path("plug", MGPF_TEST_C_PLUGIN_PATH);
    };
    mgr->register_objloaded_callback("host", type, [&](const auto&, const auto&) {
        log.next = log_copy_state::standard;
        throw 42;
    });
    REQUIRE_THROWS_WITH(load(), "logger copy failed");
    CHECK(mgr->unload("plug") == MGEC__NOENT);
    mgr->register_objloaded_callback("host", type, {});
    REQUIRE(load() == 0);
    REQUIRE(mgr->unload("plug") == 0);
}

// ---------------------------------------------------------------------------
// R02: a shared_ptr construction failure (control block allocation) must not
// destroy the adapter twice. Every failure path below must destroy the source
// object exactly once.
// ---------------------------------------------------------------------------

namespace {

int         g_r02_created         = 0;
int         g_r02_destroyed       = 0;
int         g_r02_adapt_created   = 0;
int         g_r02_adapt_destroyed = 0;
const void* g_r02_deleted         = nullptr;

struct r02_object
{
    mgpf_plugin_t base;
};

void* r02_create_func(mgpf_obj_params* _params, mmint_t _stsize)
{
    if (!_params || _stsize < (mmint_t)sizeof(mgpf_obj_params_t))
        return nullptr;

    auto* obj = new r02_object();
    obj->base.object = obj;

    MemeInteger_t ec = _params->preproc(&obj->base, sizeof(r02_object),
                                        (const MemeByte_t*)"test.type", 9);
    if (ec) {
        delete obj;
        return nullptr;
    }

    ++g_r02_created;
    return obj;
}

MemeInteger_t r02_destroy_func(void* _p)
{
    ++g_r02_destroyed;
    delete static_cast<r02_object*>(_p);
    return 0;
}

struct r02_helper
{
    static void* create_func(mgpf_obj_params* _p, mmint_t _s) { return r02_create_func(_p, _s); }
    static MemeInteger_t destroy_func(void* _p) { return r02_destroy_func(_p); }
};

MemeInteger_t r02_plugin_init(const mgpf_init_params* _params, mmint_t _stsize,
                              mgpf_exit_func_ptr* _out)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    auto ec = reg.init();
    if (ec) return ec;
    ec = reg.register_object<r02_helper>("r02.object", (const MemeByte_t*)"test.type", 9);
    if (ec) return ec;
    *_out = test_exit_func;
    return 0;
}

struct r02_adapter : public mmp::iplugin
{
    MGPF_ADAPTERCLASS_MEMBER(r02_adapter, r02_object)
};

// destroy_adapt() frees each adapter at most once per test step. The R02 defect
// destroys the same adapter twice; a real second delete would corrupt the heap
// before the count could be checked.
struct r02_factory : public mmp::object_adapter<r02_adapter, r02_object>
{
    memepp::string app_type() const override { return "test.type"; }

    mmp::iplugin* create_adapt(void* _object,
                               const std::function<mgpf_destroy_func_t>& _dfp) override
    {
        auto* adapter = new r02_adapter(static_cast<r02_object*>(_object), _dfp);
        ++g_r02_adapt_created;
        return adapter;
    }

    MemeInteger_t destroy_adapt(mmp::iplugin* _p) override
    {
        if (!_p)
            return 0;

        ++g_r02_adapt_destroyed;
        if ((const void*)_p == g_r02_deleted)
            return 0;   // duplicate destroy: count it, but never free twice

        g_r02_deleted = (const void*)_p;
        return mmp::iobject_adapter::destroy_adapt(_p);
    }

    static r02_factory& instance()
    {
        static r02_factory f;
        return f;
    }
};

// create_adapt() fails while the plugin object already exists.
struct r02_throwing_factory : public mmp::object_adapter<r02_adapter, r02_object>
{
    memepp::string app_type() const override { return "test.type"; }

    mmp::iplugin* create_adapt(void*, const std::function<mgpf_destroy_func_t>&) override
    {
        throw std::bad_alloc();
    }

    static r02_throwing_factory& instance()
    {
        static r02_throwing_factory f;
        return f;
    }
};

// Returns a plugin object that is not an r02_adapter, so the manager's
// dynamic_cast fails after create_adapt() succeeded.
struct r02_foreign_plugin : public mmp::iplugin
{
    r02_foreign_plugin(void* _obj, const std::function<mgpf_destroy_func_t>& _fn)
        : obj_(_obj), fn_(_fn)
    {
    }

    ~r02_foreign_plugin() override
    {
        if (fn_)
            fn_(obj_);
    }

    void* obj_;
    std::function<mgpf_destroy_func_t> fn_;
};

struct r02_mismatch_factory : public mmp::object_adapter<r02_adapter, r02_object>
{
    memepp::string app_type() const override { return "test.type"; }

    mmp::iplugin* create_adapt(void* _object,
                               const std::function<mgpf_destroy_func_t>& _dfp) override
    {
        return new r02_foreign_plugin(_object, _dfp);
    }

    static r02_mismatch_factory& instance()
    {
        static r02_mismatch_factory f;
        return f;
    }
};

void r02_reset_counters()
{
    g_r02_created         = 0;
    g_r02_destroyed       = 0;
    g_r02_adapt_created   = 0;
    g_r02_adapt_destroyed = 0;
    g_r02_deleted         = nullptr;
}

// Single-shot allocation failure injector: while armed, the N-th allocation
// throws std::bad_alloc and the injector disarms itself.
int  g_alloc_counter = 0;
int  g_alloc_fail_at = -1;
bool g_alloc_armed   = false;

struct scoped_allocation_failure
{
    explicit scoped_allocation_failure(int index)
    {
        g_alloc_counter = 0;
        g_alloc_fail_at = index;
        g_alloc_armed = true;
    }
    ~scoped_allocation_failure() { g_alloc_armed = false; }
};

void* r02_inject_alloc(std::size_t _size)
{
    if (g_alloc_armed && g_alloc_counter++ == g_alloc_fail_at)
    {
        g_alloc_armed = false;
        throw std::bad_alloc();
    }

    if (void* p = std::malloc(_size ? _size : 1))
        return p;

    throw std::bad_alloc();
}

} // namespace

void* operator new(std::size_t _size) { return r02_inject_alloc(_size); }
void* operator new[](std::size_t _size) { return r02_inject_alloc(_size); }
void  operator delete(void* _p) noexcept { std::free(_p); }
void  operator delete[](void* _p) noexcept { std::free(_p); }
void  operator delete(void* _p, std::size_t) noexcept { std::free(_p); }
void  operator delete[](void* _p, std::size_t) noexcept { std::free(_p); }

TEST_CASE("manager - allocation failures during a first load leave the ID reusable",
          "[manager][init]")
{
    int allocations = 0;
    for (int fail_at = -1; fail_at < allocations; ++fail_at) {
        CAPTURE(fail_at);
        auto mgr = mmp::manager::create();
        mmp::manager::errno_t rc = -1;
        try {
            scoped_allocation_failure inject(fail_at);
            rc = mgr->init_plugin("plug", good_plugin_init);
        }
        catch (const std::bad_alloc&) {
            // Setup can throw. Registration reports errors through its C API.
        }
        if (fail_at < 0) {
            REQUIRE(rc == 0);
            allocations = g_alloc_counter;
            REQUIRE(allocations > 0);
        } else {
            REQUIRE(rc != 0);
            REQUIRE(mgr->unload("plug") == MGEC__NOENT);
            REQUIRE(mgr->init_plugin("plug", good_plugin_init) == 0);
        }
        REQUIRE(mgr->unload("plug") == 0);
    }
}

TEST_CASE("manager - idle scan of static plugins needs no snapshot", "[manager][pause]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug", plugin_a_two_objects_init) == 0);
    REQUIRE(mgr->init_plugin("other", good_plugin_init) == 0);
    auto& factory = test_factory::instance();
    mmp::const_plugin_param_ptr retained;
    mgr->foreach_all_object_parameter(factory, [&](const auto& plugin, const auto&) {
        if (plugin->id() == "plug")
            retained = plugin;
    });
    REQUIRE(retained != nullptr);
    mmp::manager::errno_t result;
    {
        scoped_allocation_failure fail_first(0);
        result = mgr->try_pause_idle();
    }
    CHECK(result == 0);
    CHECK(g_alloc_counter == 0);

    mmp::app_service_adapter app;
    auto [object, ec] = mgr->create_object("pluginA.object.1", "plug", app, factory);
    REQUIRE(ec == 0);
    REQUIRE(object != nullptr);
    object.reset();
    REQUIRE(mgr->unload("plug") == 0);
    CHECK(retained->status_ == mmp::plugin_status_t::loaded);
    CHECK(retained->objects_.size() == 2);
    REQUIRE(mgr->unload("other") == 0);
}

TEST_CASE("manager - creating from a loaded plugin survives unrelated growth and rollback",
          "[manager][create][thread]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("fixed", good_plugin_init) == 0);

    std::promise<void> ready;
    auto started = ready.get_future();
    auto worker = std::async(std::launch::async, [&] {
        mmp::app_service_adapter app;
        ready.set_value();
        for (int i = 0; i < 12000; ++i) {
            auto [object, ec] = mgr->create_object("test.object", "fixed", app,
                                                    test_factory::instance());
            if (ec || !object || mgr->unload("fixed") != MGEC__BUSY)
                return false;
        }
        return true;
    });
    started.get();
    // Grow both maps, including failed reservations, while the worker pins
    // objects in an unrelated slot. Only this thread runs successful exits.
    for (int i = 0; i < 256; ++i) {
        auto id = std::to_string(i);
        REQUIRE(mgr->init_plugin(id.c_str(), failing_plugin_init) == -123);
        REQUIRE(mgr->init_plugin(id.c_str(), good_plugin_init) == 0);
    }
    for (int i = 0; i < 256; ++i)
        REQUIRE(mgr->unload(std::to_string(i).c_str()) == 0);
    REQUIRE(worker.get());
    CHECK(mgr->unload("fixed") == 0);
}

TEST_CASE("manager - a busy unload needs no allocation", "[manager][unload]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug", plugin_a_two_objects_init) == 0);
    mmp::app_service_adapter app;
    const mmx::string_view id("plug");
    auto [object, ec] = mgr->create_object("pluginA.object.1", id, app, test_factory::instance());
    REQUIRE(ec == 0);
    REQUIRE(object != nullptr);

    mmp::manager::errno_t result;
    {
        // Only the operation under test runs with the injector armed.
        scoped_allocation_failure fail_first(0);
        result = mgr->unload(id);
    }
    CHECK(result == MGEC__BUSY);
    CHECK(g_alloc_counter == 0);
    object.reset();
    REQUIRE(mgr->unload(id) == 0);
}

TEST_CASE("manager - registration exceptions roll back without publishing the object",
          "[manager][init][log]")
{
    log_copy_state log;
    auto mgr = mmp::manager::create();
    mgr->set_log_callback(copy_failing_logger(log));
    int notifications = 0;
    auto notify = [&](const auto&, const auto&) { ++notifications; };
    mgr->register_objloaded_callback("observer", "test.type", notify);
    mgr->register_uninstall_callback("observer", "test.type", notify);

    mgpf_init_func_ptr init = nullptr;
    SECTION("allocation failure while recording a valid object")
    {
        init = [](const mgpf_init_params* p, mmint_t, mgpf_exit_func_ptr* out) {
            *out = test_exit_func;
            mgpf_register_params_t rp{ (const MemeByte_t*)"test.type", 9, test_create_func, test_destroy_func };
            scoped_allocation_failure fail_first(0);
            return p->register_object(p->manage_services->manage, (const MemeByte_t*)"test.object",
                                      11, &rp, sizeof(rp));
        };
    }
    SECTION("logger copy fails while reporting a missing factory")
    {
        log.next = GENERATE(log_copy_state::standard, log_copy_state::unknown);
        init = [](const mgpf_init_params* p, mmint_t, mgpf_exit_func_ptr* out) {
            *out = test_exit_func;
            mgpf_register_params_t rp{ (const MemeByte_t*)"test.type", 9, nullptr, test_destroy_func };
            return p->register_object(p->manage_services->manage, (const MemeByte_t*)"test.object",
                                      11, &rp, sizeof(rp));
        };
    }
    const auto fault = log.next;
    REQUIRE(init != nullptr);
    REQUIRE(mgr->init_plugin("plug", init) == -1);
    CHECK(log.next == log_copy_state::none);
    CHECK(log.messages.find("Object registration bookkeeping failed") != std::string::npos);
    CHECK(log.messages.find("test.object") != std::string::npos);
    if (fault == log_copy_state::standard)
        CHECK(log.messages.find("logger copy failed") != std::string::npos);
    if (fault == log_copy_state::unknown)
        CHECK(log.messages.find("desc(") == std::string::npos);
    CHECK(notifications == 0);
    CHECK(mgr->unload("plug") == MGEC__NOENT);
    REQUIRE(mgr->init_plugin("plug", good_plugin_init) == 0);
    REQUIRE(mgr->unload("plug") == 0);
    CHECK(notifications == 2);
}

TEST_CASE("manager - reentrant registration leaves the current notification batch intact",
          "[manager][init][callback]")
{
    static const mgpf_init_params* pending;
    auto init = [](const mgpf_init_params* p, mmint_t size, mgpf_exit_func_ptr* out) {
        pending = p;
        return good_plugin_init(p, size, out);
    };
    auto mgr = mmp::manager::create();
    std::vector<std::string> notified;
    MemeInteger_t result = -1;
    mgr->register_objloaded_callback("host", "test.type", [&](const auto&, const auto& id) {
        notified.emplace_back(id.data(), id.size());
        mgpfpp::external::plugin_registrar reg(pending, sizeof(*pending));
        result = reg.register_object<test_helper>("late", (const MemeByte_t*)"test.type", 9);
    });
    REQUIRE(mgr->init_plugin("plug", init) == 0);
    pending = nullptr;
    CHECK(result == 0);
    REQUIRE(notified.size() == 1);
    CHECK(notified.front() == "test.object");
    mmp::app_service_adapter app;
    auto [object, ec] = mgr->create_object("late", "plug", app, test_factory::instance());
    REQUIRE(ec == 0);
    REQUIRE(object != nullptr);
    object.reset();
    CHECK(mgr->unload("plug") == 0);
}

TEST_CASE("manager - large registrations retain transient IDs across metadata updates",
          "[manager][init][foreach]")
{
    auto init = [](const mgpf_init_params* p, mmint_t size, mgpf_exit_func_ptr* out) {
        mgpfpp::external::plugin_registrar reg(p, size);
        for (int i = 0; i < 1024; ++i) {
            auto id = std::to_string(i);
            if (i == 512)
                id.append(96, 'x');
            auto ec = reg.register_object<test_helper>(id.c_str(), (const MemeByte_t*)"test.type", 9);
            if (ec) return ec;
        }
        *out = test_exit_func;
        return reg.init();
    };
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("many", init) == 0);
    auto& factory = test_factory::instance();
    mmp::app_service_adapter app;
    int visits = 0;
    mgr->foreach_all_object_parameter(factory, [&](const auto& plugin, const auto& object) {
        auto [value, ec] = mgr->create_object(object->id(), plugin->id(), app, factory);
        REQUIRE(ec == 0);
        REQUIRE(value != nullptr);
        ++visits;
    });
    CHECK(visits == 1024);
    REQUIRE(mgr->unload("many") == 0);
}

TEST_CASE("manager - a failed second registration can be retried in the same init",
          "[manager][init][create]")
{
    static int fail_at;
    static MemeInteger_t first_result;
    auto init = [](const mgpf_init_params* p, mmint_t size, mgpf_exit_func_ptr* out) {
        auto ec = good_plugin_init(p, size, out);
        if (ec) return ec;

        mgpf_register_params_t rp{ (const MemeByte_t*)"test.type", 9, test_create_func, test_destroy_func };
        auto add_second = [&] {
            return p->register_object(p->manage_services->manage, (const MemeByte_t*)"second",
                                      6, &rp, sizeof(rp));
        };
        // A stale factory from a failed attempt would make the retried object unusable.
        if (fail_at >= 0)
            rp.create_func = [](mgpf_obj_params_t*, mmint_t) -> void* { return nullptr; };
        {
            scoped_allocation_failure inject(fail_at);
            first_result = add_second();
        }
        if (first_result == 0) return first_result;
        rp.create_func = test_create_func;
        return add_second();
    };

    // Count the successful path first, then fail each allocation in turn.
    int allocations = 0;
    const std::vector<std::string> expected{ "test.object", "second" };
    for (fail_at = -1; fail_at < allocations; ++fail_at) {
        CAPTURE(fail_at);
        std::vector<std::string> loaded, removed;
        auto mgr = mmp::manager::create();
        mgr->register_objloaded_callback("host", "test.type",
            [&](const auto&, const auto& id) { loaded.emplace_back(id.data(), id.size()); });
        mgr->register_uninstall_callback("host", "test.type",
            [&](const auto&, const auto& id) { removed.emplace_back(id.data(), id.size()); });
        REQUIRE(mgr->init_plugin("plug", init) == 0);
        if (fail_at < 0) {
            REQUIRE(first_result == 0);
            allocations = g_alloc_counter;
            REQUIRE(allocations > 0);
        } else {
            REQUIRE(first_result != 0);
        }
        CHECK_THAT(loaded, Catch::Matchers::UnorderedEquals(expected));
        CHECK(removed.empty());
        mmp::app_service_adapter app;
        for (const auto& id : expected) {
            auto [object, ec] = mgr->create_object(id.c_str(), "plug", app, test_factory::instance());
            REQUIRE(ec == 0);
            REQUIRE(object != nullptr);
        }
        REQUIRE(mgr->unload("plug") == 0);
        CHECK_THAT(removed, Catch::Matchers::UnorderedEquals(expected));
    }
}

TEST_CASE("manager - an exception from create_adapt destroys the object once", "[manager][create]")
{
    r02_reset_counters();

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_r02", r02_plugin_init) == 0);

    mmp::app_service_adapter app;

    bool thrown = false;
    try {
        mgr->create_object("r02.object", "plug_r02", app, r02_throwing_factory::instance());
    }
    catch (const std::bad_alloc&) {
        thrown = true;
    }

    REQUIRE(thrown);
    REQUIRE(g_r02_created == 1);
    REQUIRE(g_r02_destroyed == 1);
    REQUIRE(g_r02_adapt_destroyed == 0);

    REQUIRE(mgr->unload("plug_r02") == 0);
}

TEST_CASE("manager - a failed adapter dynamic_cast destroys the object once", "[manager][create]")
{
    r02_reset_counters();

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_r02", r02_plugin_init) == 0);

    mmp::app_service_adapter app;

    auto [obj, ec] = mgr->create_object("r02.object", "plug_r02", app,
                                        r02_mismatch_factory::instance());

    REQUIRE(ec < 0);
    REQUIRE(obj == nullptr);
    REQUIRE(g_r02_created == 1);
    REQUIRE(g_r02_destroyed == 1);

    REQUIRE(mgr->unload("plug_r02") == 0);
}

TEST_CASE("manager - a normally released object is destroyed once", "[manager][create]")
{
    r02_reset_counters();

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_r02", r02_plugin_init) == 0);

    mmp::app_service_adapter app;

    auto [obj, ec] = mgr->create_object("r02.object", "plug_r02", app, r02_factory::instance());
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);
    REQUIRE(g_r02_created == 1);
    REQUIRE(g_r02_destroyed == 0);
    REQUIRE(g_r02_adapt_destroyed == 0);

    obj.reset();

    REQUIRE(g_r02_destroyed == 1);
    REQUIRE(g_r02_adapt_destroyed == 1);

    REQUIRE(mgr->unload("plug_r02") == 0);
}

TEST_CASE("manager - every allocation failure during create_object destroys the object once",
          "[manager][create]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_r02", r02_plugin_init) == 0);

    mmp::app_service_adapter app;

    int seen_before_object  = 0;   // allocation failed before the plugin object existed
    int seen_before_adapter = 0;   // plugin object existed, adapter not yet built
    int seen_after_adapter  = 0;   // adapter built; the shared_ptr control block was next
    int seen_success        = 0;

    for (int fail_at = 0; fail_at < 64; ++fail_at)
    {
        r02_reset_counters();

        std::shared_ptr<r02_adapter> obj;
        mmp::manager::errno_t ec = 0;
        bool threw = false;

        try {
            scoped_allocation_failure fail(fail_at);
            std::tie(obj, ec) = mgr->create_object("r02.object", "plug_r02", app,
                                                   r02_factory::instance());
        }
        catch (const std::bad_alloc&) {
            threw = true;
        }
        const bool handed_out = (obj != nullptr);
        if (obj)
            obj.reset();   // include the release of a handed out object in the counts

        // R02: no matter where the allocation failed, the source object is
        // destroyed exactly once and the adapter is destroyed exactly once.
        REQUIRE(g_r02_destroyed == g_r02_created);
        REQUIRE(g_r02_adapt_destroyed == g_r02_adapt_created);

        if (!threw && ec == 0)
        {
            REQUIRE(handed_out);
            ++seen_success;
            break;
        }

        REQUIRE_FALSE(handed_out);

        if (g_r02_created == 0)
            ++seen_before_object;
        else if (g_r02_adapt_created == 0)
            ++seen_before_adapter;
        else
            ++seen_after_adapter;
    }

    // The sweep must reach every phase, otherwise the injector is not wired
    // into the allocator the manager uses.
    REQUIRE(seen_before_object  > 0);
    REQUIRE(seen_before_adapter > 0);
    REQUIRE(seen_after_adapter  > 0);
    REQUIRE(seen_success == 1);

    REQUIRE(mgr->unload("plug_r02") == 0);
}

// ---------------------------------------------------------------------------
// R03: a re-entrant unload from an uninstall callback must be rejected, the
// unload notification must be delivered exactly once.
// ---------------------------------------------------------------------------

TEST_CASE("manager - a re-entrant unload from an uninstall callback is rejected",
          "[manager][unload][callback][r03]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_re", good_plugin_init) == 0);

    int callback_calls = 0;
    int reentry_guard = 0;
    mmp::manager::errno_t inner_ec = 0;

    mgr->register_uninstall_callback("caller", "test.type",
        [&](const memepp::string_view&, const memepp::string_view&)
        {
            ++callback_calls;
            if (reentry_guard++ == 0)
                inner_ec = mgr->unload("plug_re");
        });

    REQUIRE(mgr->unload("plug_re") == 0);
    REQUIRE(callback_calls == 1);
    REQUIRE(inner_ec == MGEC__BUSY);
    REQUIRE(mgr->unload("plug_re") == MGEC__NOENT);
}

// ---------------------------------------------------------------------------
// R05: repeat registration must not tear down the loaded plugin, and a failed
// first-time init must not deliver uninstall notifications for objects that
// were never published.
// ---------------------------------------------------------------------------

namespace {

int g_r05_exit_calls = 0;

MemeInteger_t r05_exit_func()
{
    ++g_r05_exit_calls;
    return 0;
}

MemeInteger_t r05_plugin_init(const mgpf_init_params* _params, mmint_t _stsize,
                              mgpf_exit_func_ptr* _out)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    auto ec = reg.init();
    if (ec) return ec;
    ec = reg.register_object<test_helper>("r05.object", (const MemeByte_t*)"test.type", 9);
    if (ec) return ec;
    *_out = r05_exit_func;
    return 0;
}

// Second init of an existing id that fails right after registrar init.
MemeInteger_t r05_failing_init(const mgpf_init_params* _params, mmint_t _stsize,
                               mgpf_exit_func_ptr*)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    auto ec = reg.init();
    if (ec) return ec;
    return -123;
}

// First-time init: registers one object and then reports failure.
MemeInteger_t r05_partial_init(const mgpf_init_params* _params, mmint_t _stsize,
                               mgpf_exit_func_ptr*)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    auto ec = reg.init();
    if (ec) return ec;
    ec = reg.register_object<test_helper>("r05.partial", (const MemeByte_t*)"test.type", 9);
    if (ec) return ec;
    return -123;
}

} // namespace

TEST_CASE("manager - a failing duplicate init_plugin keeps the loaded plugin working",
          "[manager][init][r05]")
{
    g_r05_exit_calls = 0;

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_r05", r05_plugin_init) == 0);

    int uninstall_calls = 0;
    mgr->register_uninstall_callback("caller", "test.type",
        [&](const memepp::string_view&, const memepp::string_view&) { ++uninstall_calls; });

    // Re-initializing an already loaded id must be rejected instead of tearing
    // down the plugin that is working.
    auto second = mgr->init_plugin("plug_r05", r05_failing_init);
    REQUIRE(second == MGEC__EXIST);

    REQUIRE(uninstall_calls == 0);
    REQUIRE(g_r05_exit_calls == 0);

    // The original plugin still serves objects.
    mmp::app_service_adapter app;
    auto [obj, ec] = mgr->create_object("r05.object", "plug_r05", app, test_factory::instance());
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);
    obj.reset();

    REQUIRE(mgr->unload("plug_r05") == 0);
    REQUIRE(uninstall_calls == 1);
    REQUIRE(g_r05_exit_calls == 1);
}

TEST_CASE("manager - a first init that fails after registering an object leaves no notification",
          "[manager][init][r05]")
{
    auto mgr = mmp::manager::create();

    int loaded_calls = 0;
    int uninstall_calls = 0;
    mgr->register_objloaded_callback("caller", "test.type",
        [&](const memepp::string_view&, const memepp::string_view&) { ++loaded_calls; });
    mgr->register_uninstall_callback("caller", "test.type",
        [&](const memepp::string_view&, const memepp::string_view&) { ++uninstall_calls; });

    auto ec = mgr->init_plugin("plug_r05p", r05_partial_init);
    REQUIRE(ec < 0);

    // The plugin was never published: the object registered by the failing init
    // must not produce a loaded or uninstall notification.
    REQUIRE(loaded_calls == 0);
    REQUIRE(uninstall_calls == 0);

    REQUIRE(mgr->unload("plug_r05p") == MGEC__NOENT);
}

// ---------------------------------------------------------------------------
// R07: re-registering the same object id must keep the stored parameter and
// the creatable factory type consistent.
// ---------------------------------------------------------------------------

namespace {

int g_r07_second_ec = 0;

// Registers the same object id twice: first with "old.type", then "demo.type".
MemeInteger_t r07_dup_init(const mgpf_init_params* _params, mmint_t _stsize,
                           mgpf_exit_func_ptr* _out)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    auto ec = reg.init();
    if (ec) return ec;

    mgpf_register_params_t rp{};
    rp.app_type      = (const MemeByte_t*)"old.type";
    rp.app_type_slen = 8;
    rp.create_func   = &app_type_helper::create_func;
    rp.destroy_func  = &app_type_helper::destroy_func;

    ec = _params->register_object(_params->manage_services->manage,
                                  (const MemeByte_t*)"r07.object", 10, &rp, sizeof(rp));
    if (ec) return ec;

    rp.app_type      = (const MemeByte_t*)"demo.type";
    rp.app_type_slen = 9;
    g_r07_second_ec = _params->register_object(_params->manage_services->manage,
                                               (const MemeByte_t*)"r07.object", 10, &rp, sizeof(rp));

    *_out = test_exit_func;
    return 0;
}

} // namespace

TEST_CASE("manager - re-registering an object id keeps parameter and factory consistent",
          "[manager][init][r07]")
{
    g_r07_second_ec = 0;

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_r07", r07_dup_init) == 0);

    std::string stored_type;
    mgr->foreach_all_object_parameter(app_type_factory::instance(),
        [&](const mmp::const_plugin_param_ptr&, const mmp::const_object_param_ptr& _op)
        {
            stored_type.assign((const char*)_op->app_type_.data(), (size_t)_op->app_type_.size());
        });
    REQUIRE_FALSE(stored_type.empty());

    mmp::app_service_adapter app;
    auto try_create = [&](const char* _type, size_t _len) -> mmp::manager::errno_t
    {
        g_app_type_bytes  = (const MemeByte_t*)_type;
        g_app_type_length = (mmint_t)_len;
        app_type_factory::configured_type() = memepp::string(_type, _len);

        auto [obj, ec] = mgr->create_object("r07.object", "plug_r07", app,
                                            app_type_factory::instance());
        if (obj)
            obj.reset();
        return ec;
    };

    // The first registration stays authoritative for both metadata and creation.
    CHECK(g_r07_second_ec == MGEC__EXIST);
    CHECK(stored_type == "old.type");
    CHECK(try_create("old.type", 8) == 0);
    CHECK(try_create("demo.type", 9) < 0);

    REQUIRE(mgr->unload("plug_r07") == 0);
}

// ---------------------------------------------------------------------------
// R08: unload must release the object parameters whether or not a subscriber
// exists for their application type.
// ---------------------------------------------------------------------------

TEST_CASE("manager - unload releases object parameters without subscribers",
          "[manager][unload][r08]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_r08", good_plugin_init) == 0);

    std::weak_ptr<const mmp::object_parameter> weak;
    int enumerated = 0;
    mgr->foreach_all_object_parameter(test_factory::instance(),
        [&](const mmp::const_plugin_param_ptr&, const mmp::const_object_param_ptr& _op)
        {
            ++enumerated;
            weak = _op;
        });
    REQUIRE(enumerated == 1);
    REQUIRE_FALSE(weak.expired());

    REQUIRE(mgr->unload("plug_r08") == 0);
    // No subscriber exists for "test.type": the parameter must still be freed.
    REQUIRE(weak.expired());
    REQUIRE(mgr->unload("plug_r08") == MGEC__NOENT);
}

TEST_CASE("manager - unload releases object parameters with subscribers",
          "[manager][unload][r08]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_r08s", good_plugin_init) == 0);

    int uninstall_calls = 0;
    mgr->register_uninstall_callback("caller", "test.type",
        [&](const memepp::string_view&, const memepp::string_view&) { ++uninstall_calls; });

    std::weak_ptr<const mmp::object_parameter> weak;
    mgr->foreach_all_object_parameter(test_factory::instance(),
        [&](const mmp::const_plugin_param_ptr&, const mmp::const_object_param_ptr& _op)
        {
            weak = _op;
        });
    REQUIRE_FALSE(weak.expired());

    REQUIRE(mgr->unload("plug_r08s") == 0);
    REQUIRE(uninstall_calls == 1);
    REQUIRE(weak.expired());
}

// ---------------------------------------------------------------------------
// R10: every entry point that receives a structure size must reject negative,
// zero and too-small sizes; the exact size and larger compatible structs pass.
// ---------------------------------------------------------------------------

namespace {

MemeInteger_t g_r10_reg_neg   = 0;
MemeInteger_t g_r10_reg_zero  = 0;
MemeInteger_t g_r10_reg_short = 0;
MemeInteger_t g_r10_reg_full  = 0;
MemeInteger_t g_r10_reg_big   = 0;

MemeInteger_t g_r10_info_neg   = 0;
MemeInteger_t g_r10_info_zero  = 0;
MemeInteger_t g_r10_info_short = 0;
MemeInteger_t g_r10_info_full  = 0;
MemeInteger_t g_r10_info_big   = 0;

// Exercises the manager-side register callbacks while the init window gives
// us a live manage handle.
MemeInteger_t r10_probe_init(const mgpf_init_params* _params, mmint_t _stsize,
                             mgpf_exit_func_ptr* _out)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    auto ec = reg.init();
    if (ec) return ec;

    ec = reg.register_object<test_helper>("r10.object", (const MemeByte_t*)"test.type", 9);
    if (ec) return ec;

    auto manage = _params->manage_services->manage;

    mgpf_register_params_t rp{};
    rp.app_type      = (const MemeByte_t*)"test.type";
    rp.app_type_slen = 9;
    rp.create_func   = &test_helper::create_func;
    rp.destroy_func  = &test_helper::destroy_func;

    const MemeByte_t* extra_id = (const MemeByte_t*)"r10.extra";
    const MemeByte_t* full_id  = (const MemeByte_t*)"r10.full";
    const MemeByte_t* big_id   = (const MemeByte_t*)"r10.big";
    const mmint_t full = (mmint_t)sizeof(mgpf_register_params_t);

    g_r10_reg_neg   = _params->register_object(manage, extra_id, 9, &rp, (mmint_t)-1);
    g_r10_reg_zero  = _params->register_object(manage, extra_id, 9, &rp, 0);
    g_r10_reg_short = _params->register_object(manage, extra_id, 9, &rp, full - 1);
    g_r10_reg_full  = _params->register_object(manage, full_id, 8, &rp, full);
    g_r10_reg_big   = _params->register_object(manage, big_id, 7, &rp, full + 32);

    mgpf_build_info_t info{};
    info.ifacelang       = mgpf_ifacelang_C;
    info.version         = MGPF_VER_NUMBER;
    info.build_date      = (const MemeByte_t*)__DATE__;
    info.build_date_slen = (mmint_t)(sizeof(__DATE__) - 1);
    info.build_time      = (const MemeByte_t*)__TIME__;
    info.build_time_slen = (mmint_t)(sizeof(__TIME__) - 1);

    const mmint_t info_full = (mmint_t)sizeof(mgpf_build_info_t);

    g_r10_info_neg   = _params->register_plugin_info(manage, &info, (mmint_t)-1);
    g_r10_info_zero  = _params->register_plugin_info(manage, &info, 0);
    g_r10_info_short = _params->register_plugin_info(manage, &info, info_full - 1);
    g_r10_info_full  = _params->register_plugin_info(manage, &info, info_full);
    g_r10_info_big   = _params->register_plugin_info(manage, &info, info_full + 32);

    *_out = test_exit_func;
    return 0;
}

} // namespace

TEST_CASE("manager - register callbacks reject invalid struct sizes", "[manager][r10]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_r10", r10_probe_init) == 0);

    CHECK(g_r10_reg_neg == MGEC__INVAL);
    CHECK(g_r10_reg_zero == MGEC__INVAL);
    CHECK(g_r10_reg_short == MGEC__INVAL);
    CHECK(g_r10_reg_full == 0);
    CHECK(g_r10_reg_big == 0);

    CHECK(g_r10_info_neg == MGEC__INVAL);
    CHECK(g_r10_info_zero == MGEC__INVAL);
    CHECK(g_r10_info_short == MGEC__INVAL);
    CHECK(g_r10_info_full == 0);
    CHECK(g_r10_info_big == 0);

    REQUIRE(mgr->unload("plug_r10") == 0);
}

// ---------------------------------------------------------------------------
// R11: an objloaded callback throwing a non-std exception must be isolated:
// the other callbacks still run and the plugin still reaches the loaded state.
// ---------------------------------------------------------------------------

namespace {

int g_r11_std_throws  = 0;
int g_r11_int_throws  = 0;
int g_r11_normal_calls = 0;

} // namespace

TEST_CASE("manager - objloaded callbacks throwing unknown exceptions do not break init",
          "[manager][callback][r11]")
{
    g_r11_std_throws   = 0;
    g_r11_int_throws   = 0;
    g_r11_normal_calls = 0;

    auto mgr = mmp::manager::create();

    mgr->register_objloaded_callback("caller.std", "test.type",
        [&](const memepp::string_view&, const memepp::string_view&)
        {
            ++g_r11_std_throws;
            throw std::runtime_error("objloaded boom");
        });
    mgr->register_objloaded_callback("caller.int", "test.type",
        [&](const memepp::string_view&, const memepp::string_view&)
        {
            ++g_r11_int_throws;
            throw 7;
        });
    mgr->register_objloaded_callback("caller.ok", "test.type",
        [&](const memepp::string_view&, const memepp::string_view&)
        {
            ++g_r11_normal_calls;
        });

    int init_ec = -999;
    bool escaped = false;
    try {
        init_ec = mgr->init_plugin("plug_r11", good_plugin_init);
    }
    catch (...) {
        escaped = true;
    }

    // No exception escapes and the init reports success.
    CHECK_FALSE(escaped);
    CHECK(init_ec == 0);

    // Every callback ran independently, including the one after the throwing ones.
    CHECK(g_r11_std_throws == 1);
    CHECK(g_r11_int_throws == 1);
    CHECK(g_r11_normal_calls == 1);

    // The plugin reached the loaded state: create and unload both work.
    mmp::app_service_adapter app;
    auto [obj, ec] = mgr->create_object("test.object", "plug_r11", app, test_factory::instance());
    CHECK(ec == 0);
    CHECK(obj != nullptr);
    if (obj)
        obj.reset();

    CHECK(mgr->unload("plug_r11") == 0);
}

// ---------------------------------------------------------------------------
// R12: create_object_ptr must report failure when the adapter factory returns
// a null adapter, and the plugin object must still be released exactly once.
// ---------------------------------------------------------------------------

namespace {

struct null_adapter_factory : public mmp::object_adapter<test_adapter, test_object_header>
{
    memepp::string app_type() const override { return "test.type"; }

    mmp::iplugin* create_adapt(void*, const std::function<mgpf_destroy_func_t>&) override
    {
        return nullptr;
    }

    static null_adapter_factory& instance()
    {
        static null_adapter_factory f;
        return f;
    }
};

} // namespace

TEST_CASE("manager - create_object_ptr reports failure when the adapter is null",
          "[manager][create][r12]")
{
    g_object_created     = 0;
    g_object_destroyed   = 0;
    g_object_fill_type   = (const MemeByte_t*)"test.type";
    g_object_fill_length = 9;

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_r12", counting_plugin_init) == 0);

    mmp::app_service_adapter app;

    // Direct low-level call: a null adapter is a failure, not a success.
    mmp::iplugin* raw = nullptr;
    auto ec = mgr->create_object_ptr("counted.object", "plug_r12", app,
                                     null_adapter_factory::instance(), raw);
    CHECK(ec != 0);
    CHECK(raw == nullptr);
    CHECK(g_object_created == 1);
    CHECK(g_object_destroyed == 1);   // released exactly once

    // The template wrapper reports failure as well.
    auto [obj, tec] = mgr->create_object("counted.object", "plug_r12", app,
                                         null_adapter_factory::instance());
    CHECK(tec != 0);
    CHECK(obj == nullptr);
    CHECK(g_object_created == 2);
    CHECK(g_object_destroyed == 2);

    // The plugin reference was released: the plugin unloads cleanly.
    REQUIRE(mgr->unload("plug_r12") == 0);
}

// ---------------------------------------------------------------------------
// R16: copying or moving would invalidate the embedded service handle.
// ---------------------------------------------------------------------------

TEST_CASE("app_service_adapter - the service handle has a stable owner", "[app_service][r16]")
{
    using adapter = mmp::app_service_adapter;
    STATIC_REQUIRE_FALSE(std::is_copy_constructible_v<adapter>);
    STATIC_REQUIRE_FALSE(std::is_copy_assignable_v<adapter>);
    STATIC_REQUIRE_FALSE(std::is_move_constructible_v<adapter>);
    STATIC_REQUIRE_FALSE(std::is_move_assignable_v<adapter>);

    adapter self;
    CHECK(self.application_services().app == reinterpret_cast<mgpf_app_ptr>(&self));
}

TEST_CASE("manager - enumeration does not expose mutable manager state",
          "[manager][foreach][r15]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_r15", good_plugin_init) == 0);

    mmp::app_service_adapter app;
    test_factory& factory = test_factory::instance();

    // Sanity: creation works before the enumeration.
    {
        auto [obj, ec] = mgr->create_object("test.object", "plug_r15", app, factory);
        REQUIRE(ec == 0);
        REQUIRE(obj != nullptr);
        obj.reset();
    }

    mmp::manager::errno_t reentry_ec = 0;
    mgr->foreach_all_object_parameter(factory, [&](const auto& plugin, const auto& object) {
        STATIC_REQUIRE(std::is_const_v<std::remove_reference_t<decltype(*plugin)>>);
        STATIC_REQUIRE(std::is_const_v<std::remove_reference_t<decltype(*object)>>);
        using nested = decltype(*plugin->objects_.at(object->id()));
        STATIC_REQUIRE(std::is_const_v<std::remove_reference_t<nested>>);
        reentry_ec = mgr->unload("no.such.plugin");
    });

    // The callback could re-enter the manager.
    CHECK(reentry_ec == MGEC__NOENT);

    // The manager state must be unaffected by the enumeration: creating with
    // the original application type still succeeds.
    auto [obj, ec] = mgr->create_object("test.object", "plug_r15", app, factory);
    CHECK(ec == 0);
    CHECK(obj != nullptr);
    if (obj)
        obj.reset();

    REQUIRE(mgr->unload("plug_r15") == 0);
}

TEST_CASE("manager - a callback can release the only entry of each plugin during enumeration",
          "[manager][foreach][unload]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("first", good_plugin_init) == 0);
    REQUIRE(mgr->init_plugin("second", good_plugin_init) == 0);
    int visits = 0;
    mgr->foreach_all_object_parameter(test_factory::instance(),
        [&](auto& plugin, auto& object) -> bool {
            CHECK(mgr->unload(plugin->id()) == 0);
            plugin.reset();
            object.reset();
            ++visits;
            return true;
        });
    CHECK(visits == 2);
}

TEST_CASE("manager - enumeration keeps the original snapshot when a plugin is replaced",
          "[manager][foreach]")
{
    auto mgr = mmp::manager::create();
    auto& factory = test_factory::instance();
    REQUIRE(mgr->init_plugin("plug", plugin_a_two_objects_init) == 0);

    std::vector<std::string> seen;
    std::weak_ptr<const mmp::object_parameter> original;
    mgr->foreach_all_object_parameter(factory, [&](auto& plugin, auto& object) -> void {
        REQUIRE(plugin != nullptr);
        REQUIRE(object != nullptr);
        if (seen.empty()) {
            original = object;
            REQUIRE(mgr->unload("plug") == 0);
            REQUIRE(mgr->init_plugin("plug", good_plugin_init) == 0);
        }
        // Both old entries must still be readable, even after reusing the id.
        CHECK(plugin->status_ == mmp::plugin_status_t::loaded);
        seen.push_back(parameter_key(plugin, object));
        // Rebinding this entry's pointers must leave the rest of the snapshot intact.
        object.reset();
        plugin.reset();
    });
    std::sort(seen.begin(), seen.end());
    REQUIRE(seen.size() == 2);
    CHECK(seen[0] == "plug/pluginA.object.1");
    CHECK(seen[1] == "plug/pluginA.object.2");
    CHECK(original.expired());

    seen.clear();
    mgr->foreach_all_object_parameter(factory, [&](const auto& plugin, const auto& object) {
        seen.push_back(parameter_key(plugin, object));
    });
    REQUIRE(seen.size() == 1);
    CHECK(seen.front() == "plug/test.object");
    REQUIRE(mgr->unload("plug") == 0);
}

TEST_CASE("manager - lifecycle callbacks cannot use or republish a plugin in transition",
          "[manager][callback]")
{
    auto mgr = mmp::manager::create();
    auto& factory = test_factory::instance();
    mmp::app_service_adapter app;
    int calls = 0, visible = 0;
    mmp::manager::errno_t init = 0, resume = 0, pause = 0, unload = 0, create = 0;
    std::shared_ptr<test_adapter> created;

    // Record outcomes for assertions outside the manager's callback exception handler.
    auto inspect = [&](const mmx::string_view& plugin, const mmx::string_view& object) {
        if (++calls != 1) return;
        mgr->foreach_all_object_parameter(factory, [&](const auto&, const auto&) { ++visible; });
        std::tie(created, create) = mgr->create_object(object, plugin, app, factory);
        resume = mgr->resume(plugin);
        pause = mgr->try_pause(plugin);
        unload = mgr->unload(plugin);
        init = mgr->init_plugin("plug", good_plugin_init);
    };

    SECTION("loaded notification precedes publication")
    {
        mgr->register_objloaded_callback("observer", "test.type", inspect);
        REQUIRE(mgr->init_plugin("plug", good_plugin_init) == 0);
        auto [object, ec] = mgr->create_object("test.object", "plug", app, factory);
        REQUIRE(ec == 0);
        REQUIRE(object != nullptr);
        object.reset();
        REQUIRE(mgr->unload("plug") == 0);
    }
    SECTION("uninstall notification precedes removal")
    {
        REQUIRE(mgr->init_plugin("plug", good_plugin_init) == 0);
        mgr->register_uninstall_callback("observer", "test.type", inspect);
        REQUIRE(mgr->unload("plug") == 0);
        REQUIRE(mgr->resume("plug") == MGEC__NOENT);
    }

    REQUIRE(calls == 1);
    CHECK(visible == 0);
    CHECK(created == nullptr);
    CHECK(create != 0);
    CHECK(resume == MGEC__BUSY);
    CHECK(pause == MGEC__BUSY);
    CHECK(unload == MGEC__BUSY);
    CHECK(init == MGEC__EXIST);
}

TEST_CASE("manager - a throwing uninstall callback can replace itself for the next unload",
          "[manager][callback]")
{
    auto mgr = mmp::manager::create();
    int original = 0, replacement = 0, observer = 0;
    mgr->register_uninstall_callback("observer", "test.type",
        [&](const auto&, const auto&) { ++observer; });
    mgr->register_uninstall_callback("subscriber", "test.type", [&](const auto&, const auto&) {
        ++original;
        mgr->register_uninstall_callback("subscriber", "test.type",
            [&](const auto&, const auto&) { ++replacement; });
        throw 7;
    });

    REQUIRE(mgr->init_plugin("plug", good_plugin_init) == 0);
    REQUIRE(mgr->unload("plug") == 0);
    CHECK(original == 1);
    CHECK(replacement == 0);
    CHECK(observer == 1);

    REQUIRE(mgr->init_plugin("plug", good_plugin_init) == 0);
    REQUIRE(mgr->unload("plug") == 0);
    CHECK(original == 1);
    CHECK(replacement == 1);
    CHECK(observer == 2);
}

TEST_CASE("manager - static plugins sharing an object id keep independent lifetimes",
          "[manager][unload]")
{
    g_r05_exit_calls = 0;
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("first", r05_plugin_init) == 0);
    REQUIRE(mgr->init_plugin("second", r05_plugin_init) == 0);
    REQUIRE(mgr->try_pause("first") == 0);
    REQUIRE(mgr->try_pause_idle() == 0);
    REQUIRE(mgr->resume("first") == 0);
    REQUIRE(g_r05_exit_calls == 0);

    mmp::app_service_adapter app;
    auto& factory = test_factory::instance();
    auto [first, ec1] = mgr->create_object("r05.object", "first", app, factory);
    auto [second, ec2] = mgr->create_object("r05.object", "second", app, factory);
    REQUIRE(ec1 == 0);
    REQUIRE(ec2 == 0);
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    second.reset();
    REQUIRE(mgr->unload("second") == 0);
    CHECK(g_r05_exit_calls == 1);
    REQUIRE(mgr->unload("first", std::chrono::milliseconds(0)) == MGEC__BUSY);

    auto [another, ec3] = mgr->create_object("r05.object", "first", app, factory);
    REQUIRE(ec3 == 0);
    REQUIRE(another != nullptr);
    first.reset();
    REQUIRE(mgr->unload("first") == MGEC__BUSY);
    another.reset();
    REQUIRE(mgr->unload("first") == 0);
    CHECK(g_r05_exit_calls == 2);
}

TEST_CASE("manager - the last adapter keeps its plugin alive after manager destruction",
          "[manager][create][exit]")
{
    g_r05_exit_calls = 0;
    auto mgr = mmp::manager::create();
    std::weak_ptr<mmp::manager> owner = mgr;
    REQUIRE(mgr->init_plugin("plug", r05_plugin_init) == 0);
    mmp::app_service_adapter app;
    auto [object, ec] = mgr->create_object("r05.object", "plug", app, test_factory::instance());
    REQUIRE(ec == 0);
    REQUIRE(object != nullptr);

    mgr.reset();
    REQUIRE(owner.expired());
    REQUIRE(g_r05_exit_calls == 0);
    CHECK(object->payload() == 7);
    object.reset();
    CHECK(g_r05_exit_calls == 1);
}
