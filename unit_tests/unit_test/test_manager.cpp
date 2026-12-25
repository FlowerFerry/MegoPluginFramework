
#include <catch2/catch.hpp>
#include <mgpfpp/internal/manager.h>
#include <mgpfpp/external/plugin_registrar.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <tuple>
#include <type_traits>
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

MemeInteger_t bad_version_plugin_init(const mgpf_init_params* _params, mmint_t _stsize, mgpf_exit_func_ptr* _out)
{
    // report a framework version with a higher minor than the manager supports
    mgpf_build_info_t info{};
    info.ifacelang = mgpf_ifacelang_C;
    info.version = MEGO__MAKE_VERSION_NUMBER(MGPF_VER_MAJOR, MGPF_VER_MINOR + 1, 0);
    info.build_date = (const MemeByte_t*)__DATE__;
    info.build_date_slen = sizeof(__DATE__) - 1;
    info.build_time = (const MemeByte_t*)__TIME__;
    info.build_time_slen = sizeof(__TIME__) - 1;

    auto ec = _params->register_plugin_info(_params->manage_services->manage, &info, sizeof(info));
    if (ec) return ec;
    *_out = test_exit_func;
    return 0;
}

// ---------------------------------------------------------------------------
// Adapter/factory used with manager::create_object
// ---------------------------------------------------------------------------

struct test_adapter : public mmp::iplugin
{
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

    // wrong app type length
    REQUIRE(mmp::default_plugin_valid_func(&p, (const MemeByte_t*)"test.type", 8) == -1);

    // restore, then tamper __v1 and __v3
    REQUIRE(mmp::default_plugin_fill_func(&p, sizeof(mgpf_plugin_t),
                (const MemeByte_t*)"test.type", 9) == 0);
    p.__v1 ^= 0xFF;
    REQUIRE(mmp::default_plugin_valid_func(&p, (const MemeByte_t*)"test.type", 9) == -1);

    REQUIRE(mmp::default_plugin_fill_func(&p, sizeof(mgpf_plugin_t),
                (const MemeByte_t*)"test.type", 9) == 0);
    p.__v3 = 1;
    REQUIRE(mmp::default_plugin_valid_func(&p, (const MemeByte_t*)"test.type", 9) == -1);
}

// ---------------------------------------------------------------------------
// manager::init_plugin (static registration path)
// ---------------------------------------------------------------------------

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
    // failed init must leave no state behind
    REQUIRE(mgr->unload("plug_fail") == MGEC__NOENT);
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
    REQUIRE(mgr->init_plugin("plug_empty", empty_plugin_init) == MGEC__CANCELED);
    REQUIRE(mgr->unload("plug_empty") == MGEC__NOENT);
}

TEST_CASE("manager - init_plugin catches throwing plugin", "[manager]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_throw", throwing_plugin_init) == -1);
    REQUIRE(mgr->unload("plug_throw") == MGEC__NOENT);
}

TEST_CASE("manager - init_plugin rejects incompatible framework version", "[manager]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug_ver", bad_version_plugin_init) != 0);
    REQUIRE(mgr->unload("plug_ver") == MGEC__NOENT);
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

    // the adapter must expose the plugin-created object
    auto* header = dynamic_cast<mmp::iplugin*>(obj.get());
    REQUIRE(header != nullptr);

    mgr->unload("plug1");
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
    std::thread releaser([o = std::move(holder)]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        o.reset();
    });

    const auto start = std::chrono::steady_clock::now();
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

TEST_CASE("app_service_adapter - log callback with null app is a no-op", "[app_service]")
{
    mmp::app_service_adapter app;
    auto& svc = app.application_services();
    svc.log_func(nullptr, mgpf_loglvl_info, (const uint8_t*)"msg", 3);
    // must not crash; also verify the manager-side log callback tolerates null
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

TEST_CASE("manager - plugin_parameter copy preserves the plugin status", "[manager][copy]")
{
    mmp::plugin_parameter pp;
    pp.status_ = mmp::plugin_status_t::loaded;

    auto copied = pp.copy();
    REQUIRE(copied != nullptr);
    REQUIRE(copied->status_ == mmp::plugin_status_t::loaded);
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

        g_alloc_counter = 0;
        g_alloc_fail_at = fail_at;
        g_alloc_armed   = true;

        std::shared_ptr<r02_adapter> obj;
        mmp::manager::errno_t ec = 0;
        bool threw = false;

        try {
            std::tie(obj, ec) = mgr->create_object("r02.object", "plug_r02", app,
                                                   r02_factory::instance());
        }
        catch (const std::bad_alloc&) {
            threw = true;
        }
        g_alloc_armed = false;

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

    if (g_r07_second_ec == MGEC__EXIST)
    {
        // A duplicate id inside one init is rejected: the first registration
        // stays authoritative in both the stored parameter and the factory.
        CHECK(stored_type == "old.type");
        CHECK(try_create("old.type", 8) == 0);
        CHECK(try_create("demo.type", 9) < 0);
    }
    else
    {
        // Overriding is allowed only when the stored parameter follows the
        // latest registration as well.
        CHECK(g_r07_second_ec == 0);
        CHECK(stored_type == "demo.type");
        CHECK(try_create("demo.type", 9) == 0);
        CHECK(try_create("old.type", 8) < 0);
    }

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
// R16: the default app handle of an app_service_adapter must always point at
// the adapter itself. Either the adapter is non-copyable, or a copy rebinds
// the handle to the new object.
// ---------------------------------------------------------------------------

namespace {

template<typename Adapter>
void r16_check_copy_construct()
{
    if constexpr (std::is_copy_constructible<Adapter>::value)
    {
        Adapter original;
        original.version(42);

        Adapter copy(original);
        CHECK(copy.application_services().app == reinterpret_cast<mgpf_app_ptr>(&copy));
        CHECK(copy.application_services().app != reinterpret_cast<mgpf_app_ptr>(&original));
        CHECK(copy.version() == 42);
        CHECK(original.application_services().app == reinterpret_cast<mgpf_app_ptr>(&original));
    }
    else
    {
        SUCCEED("app_service_adapter is not copy constructible");
    }
}

template<typename Adapter>
void r16_check_copy_assign()
{
    if constexpr (std::is_copy_assignable<Adapter>::value)
    {
        Adapter original;
        original.version(42);

        Adapter assigned;
        assigned = original;
        CHECK(assigned.application_services().app == reinterpret_cast<mgpf_app_ptr>(&assigned));
        CHECK(assigned.application_services().app != reinterpret_cast<mgpf_app_ptr>(&original));
        CHECK(assigned.version() == 42);
        CHECK(original.application_services().app == reinterpret_cast<mgpf_app_ptr>(&original));
    }
    else
    {
        SUCCEED("app_service_adapter is not copy assignable");
    }
}

} // namespace

TEST_CASE("app_service_adapter - copies rebind the default callback handle to themselves",
          "[app_service][r16]")
{
    mmp::app_service_adapter self;
    CHECK(self.application_services().app == reinterpret_cast<mgpf_app_ptr>(&self));

    r16_check_copy_construct<mmp::app_service_adapter>();
    r16_check_copy_assign<mmp::app_service_adapter>();
}

// ---------------------------------------------------------------------------
// R15: the enumeration callback must not be able to mutate manager state
// through the returned parameters, while re-entering the manager stays allowed.
// ---------------------------------------------------------------------------

namespace {

template<typename Manager, typename Factory>
void r15_probe(Manager& _mgr, Factory& _factory, int& _reentry_ec)
{
    _mgr.foreach_all_object_parameter(_factory,
        [&](const auto& _pp, const auto& _op)
        {
            using pointee_t = std::remove_reference_t<decltype(*_op)>;
            if constexpr (!std::is_const<pointee_t>::value)
            {
                // Mutable view: try to change the stored application type.
                _op->app_type_ = memepp::string("other.type", 10);
            }

            // Re-entering the manager from the callback must stay allowed.
            _reentry_ec = (int)_mgr.unload("no.such.plugin");
        });
}

} // namespace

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

    int reentry_ec = 0;
    r15_probe(*mgr, factory, reentry_ec);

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
