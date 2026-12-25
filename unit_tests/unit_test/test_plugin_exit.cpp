// Regression tests for the plugin exit lifetime: a dynamically loaded plugin's
// exit function must run exactly once per unload or pause event, and resume()
// must re-initialize the plugin without invoking exit.

#include <catch2/catch.hpp>
#include <mgpfpp/internal/manager.h>
#include <megopp/os/dynamic_library.h>

#include <windows.h>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace mmp = mgpfpp::internal;
namespace mm  = memepp;

namespace {

std::string plugin_dll_name()
{
    char exe_path[MAX_PATH] = { 0 };
    ::GetModuleFileNameA(nullptr, exe_path, MAX_PATH);

    char* last_slash = std::strrchr(exe_path, '\\');
    if (last_slash)
        last_slash[1] = 0;

    return std::string(exe_path) + "mgpf_test_plugin.dll";
}

mm::string plugin_dll_path()
{
    auto path = plugin_dll_name();
    return mm::string(path.c_str());
}

// Keeps the DLL mapped so the counters stay readable after the manager drops
// its own reference to the module. The handle is intentionally leaked: letting
// the last reference go during static destruction crashes the MinGW runtime.
std::shared_ptr<megopp::os::dynamic_library>& module_anchor()
{
    static auto* anchor = new std::shared_ptr<megopp::os::dynamic_library>();
    return *anchor;
}

struct plugin_probe
{
    std::shared_ptr<megopp::os::dynamic_library> lib;
    int (*exit_count)() = nullptr;
    int (*exit_reset)() = nullptr;

    bool open()
    {
        mm::string err;
        lib = megopp::os::dynamic_library::load(plugin_dll_path(), err, true);
        if (!lib)
            return false;

        module_anchor() = lib;

        exit_count = lib->get_symbol<int()>("mgpf_test_exit_count");
        exit_reset = lib->get_symbol<int()>("mgpf_test_exit_reset");
        return exit_count && exit_reset;
    }
};

struct shrink_object_header
{
    mgpf_plugin_t base;
    int           payload = 7;
};

struct shrink_adapter : public mmp::iplugin
{
    MGPF_ADAPTERCLASS_MEMBER(shrink_adapter, shrink_object_header)
};

struct shrink_factory : public mmp::object_adapter<shrink_adapter, shrink_object_header>
{
    virtual memepp::string app_type() const override { return "test.type"; }

    static shrink_factory& instance()
    {
        static shrink_factory f;
        return f;
    }
};

void set_skip_second_object(const char* _value)
{
    _putenv_s("MGPF_TEST_SKIP_SECOND_OBJECT", _value);
}

struct skip_env_reset
{
    ~skip_env_reset() { set_skip_second_object(""); }
};

// The plugin DLL increments its exit counter at the top of the exit callback,
// before sleeping: observing the counter proves the callback has been entered.
bool wait_until_exit_entered(plugin_probe& _probe, int _at_least)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(3000);
    while (std::chrono::steady_clock::now() < deadline)
    {
        if (_probe.exit_count() >= _at_least)
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

} // namespace

TEST_CASE("manager - unload invokes the plugin exit function once", "[manager][exit]")
{
    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);
    REQUIRE(mgr->unload("dynplug") == 0);

    REQUIRE(probe.exit_count() == 1);
}

TEST_CASE("manager - pause invokes the plugin exit function once", "[manager][exit]")
{
    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);
    REQUIRE(mgr->try_pause("dynplug") == 0);

    REQUIRE(probe.exit_count() == 1);
}

TEST_CASE("manager - resume re-initializes and the next pause exits again", "[manager][exit]")
{
    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);

    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(probe.exit_count() == 1);

    REQUIRE(mgr->resume("dynplug") == 0);
    REQUIRE(probe.exit_count() == 1);   // resume itself must not invoke exit

    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(probe.exit_count() == 2);
}

TEST_CASE("manager - create_object reports an error when the resumed plugin lost an object", "[manager][create]")
{
    skip_env_reset reset_env;

    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    set_skip_second_object("0");

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);

    REQUIRE(mgr->try_pause("dynplug") == 0);

    // The plugin is reloaded here and registers only dyn.object, so the object
    // parameters still know dyn.object2 while the instance does not.
    set_skip_second_object("1");
    REQUIRE(mgr->resume("dynplug") == 0);

    mmp::app_service_adapter app;
    shrink_factory& factory = shrink_factory::instance();

    bool thrown = false;
    long cec = -999;
    std::shared_ptr<shrink_adapter> obj;

    try {
        auto result = mgr->create_object("dyn.object2", "dynplug", app, factory);
        obj = std::get<0>(result);
        cec = (long)std::get<1>(result);
    }
    catch (...) {
        thrown = true;
    }

    // A missing object must come back as an error code, never as an exception.
    REQUIRE_FALSE(thrown);
    REQUIRE(obj == nullptr);
    REQUIRE(cec == -1);

    mgr->unload("dynplug");
}

TEST_CASE("manager - create_object is rejected while the exit callback runs", "[manager][create]")
{
    _putenv_s("MGPF_TEST_SLOW_EXIT_MS", "600");

    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);

    std::thread pauser([&] { mgr->try_pause("dynplug"); });
    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    mmp::app_service_adapter app;
    shrink_factory& factory = shrink_factory::instance();

    bool thrown = false;
    long cec = -999;
    std::shared_ptr<shrink_adapter> obj;

    try {
        auto result = mgr->create_object("dyn.object", "dynplug", app, factory);
        obj = std::get<0>(result);
        cec = (long)std::get<1>(result);
    }
    catch (...) {
        thrown = true;
    }

    pauser.join();

    // The create gate is closed for the whole exit callback.
    REQUIRE_FALSE(thrown);
    REQUIRE(obj == nullptr);
    REQUIRE(cec == -1);

    // Once the pause finished, a create wakes the plugin again.
    _putenv_s("MGPF_TEST_SLOW_EXIT_MS", "");

    auto [obj2, cec2] = mgr->create_object("dyn.object", "dynplug", app, factory);
    REQUIRE(cec2 == 0);
    REQUIRE(obj2 != nullptr);

    obj2.reset();
    mgr->unload("dynplug");
}

TEST_CASE("manager - try_pause with timeout waits for the last object", "[manager][exit]")
{
    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);

    mmp::app_service_adapter app;
    shrink_factory& factory = shrink_factory::instance();

    auto [obj, ec] = mgr->create_object("dyn.object", "dynplug", app, factory);
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);

    std::shared_ptr<shrink_adapter> holder = obj;
    obj.reset();
    std::thread releaser([o = std::move(holder)]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        o.reset();
    });

    const auto start = std::chrono::steady_clock::now();
    auto rc = mgr->try_pause("dynplug", std::chrono::milliseconds(3000));
    const auto elapsed = std::chrono::steady_clock::now() - start;
    releaser.join();

    REQUIRE(rc == 0);
    REQUIRE(elapsed >= std::chrono::milliseconds(50));
    REQUIRE(probe.exit_count() == 1);
}

TEST_CASE("manager - try_pause with timeout reports busy when the object stays alive", "[manager][exit]")
{
    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);

    mmp::app_service_adapter app;
    shrink_factory& factory = shrink_factory::instance();

    auto [obj, ec] = mgr->create_object("dyn.object", "dynplug", app, factory);
    REQUIRE(ec == 0);

    const auto start = std::chrono::steady_clock::now();
    auto rc = mgr->try_pause("dynplug", std::chrono::milliseconds(100));
    const auto elapsed = std::chrono::steady_clock::now() - start;

    REQUIRE(rc == MGEC__BUSY);
    REQUIRE(elapsed >= std::chrono::milliseconds(50));
    REQUIRE(probe.exit_count() == 0);

    obj.reset();
    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(probe.exit_count() == 1);
}

TEST_CASE("manager - a throwing exit is caught and unload still succeeds", "[manager][exit]")
{
    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    auto mgr = mmp::manager::create();
    std::string logs;
    mgr->set_log_callback([&](mgpf_loglvl_e, const memepp::string_view& _sv)
    {
        logs.append(reinterpret_cast<const char*>(_sv.data()), _sv.size());
        logs.push_back('\n');
    });

    _putenv(const_cast<char*>("MGPF_TEST_EXIT_THROW=1"));
    auto load_ec = mgr->load_by_path("dynplug", plugin_dll_path());
    auto unload_ec = (load_ec == 0) ? mgr->unload("dynplug") : load_ec;
    _putenv(const_cast<char*>("MGPF_TEST_EXIT_THROW="));

    REQUIRE(load_ec == 0);
    REQUIRE(unload_ec == 0);
    REQUIRE(probe.exit_count() == 1);
    REQUIRE(logs.find("Plugin exit callback threw") != std::string::npos);
}

TEST_CASE("manager - failing dynamic init does not log bad_function_call", "[manager][exit]")
{
    auto mgr = mmp::manager::create();
    std::string logs;
    mgr->set_log_callback([&](mgpf_loglvl_e, const memepp::string_view& _sv)
    {
        logs.append(reinterpret_cast<const char*>(_sv.data()), _sv.size());
        logs.push_back('\n');
    });

    _putenv(const_cast<char*>("MGPF_TEST_INIT_FAIL=1"));
    auto ec = mgr->load_by_path("dynplug", plugin_dll_path());
    _putenv(const_cast<char*>("MGPF_TEST_INIT_FAIL="));

    REQUIRE(ec < 0);
    REQUIRE(logs.find("bad_function_call") == std::string::npos);
}

// ---------------------------------------------------------------------------
// R03: pause / unload / resume lifecycle mutual exclusion
// ---------------------------------------------------------------------------

TEST_CASE("manager - a second try_pause reports busy while the exit callback runs",
          "[manager][pause][unload][r03]")
{
    _putenv_s("MGPF_TEST_SLOW_EXIT_MS", "600");

    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);

    mmp::manager::errno_t first_ec = -999;
    std::thread pauser([&] { first_ec = mgr->try_pause("dynplug"); });

    const bool entered = wait_until_exit_entered(probe, 1);
    auto second_ec = entered ? mgr->try_pause("dynplug") : mmp::manager::errno_t(-999);

    pauser.join();
    _putenv_s("MGPF_TEST_SLOW_EXIT_MS", "");

    REQUIRE(entered);
    REQUIRE(first_ec == 0);
    // The first pause is still tearing the instance down: a concurrent pause
    // must report BUSY and the exit callback must have run exactly once.
    CHECK(second_ec == MGEC__BUSY);
    CHECK(probe.exit_count() == 1);

    // Once the pause has finished, the paused plugin resumes and unloads.
    REQUIRE(mgr->resume("dynplug") == 0);
    REQUIRE(mgr->unload("dynplug") == 0);
    REQUIRE(probe.exit_count() == 2);
}

TEST_CASE("manager - resume and unload report busy while the exit callback runs",
          "[manager][pause][unload][r03]")
{
    _putenv_s("MGPF_TEST_SLOW_EXIT_MS", "600");

    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);

    mmp::manager::errno_t pause_ec = -999;
    std::thread pauser([&] { pause_ec = mgr->try_pause("dynplug"); });

    const bool entered = wait_until_exit_entered(probe, 1);

    auto resume_ec = entered ? mgr->resume("dynplug") : mmp::manager::errno_t(-999);
    auto unload_ec = entered ? mgr->unload("dynplug") : mmp::manager::errno_t(-999);

    mmp::app_service_adapter app;
    shrink_factory& factory = shrink_factory::instance();
    long create_ec = -999;
    if (entered) {
        auto [obj, ec] = mgr->create_object("dyn.object", "dynplug", app, factory);
        create_ec = (long)ec;
    }

    pauser.join();
    _putenv_s("MGPF_TEST_SLOW_EXIT_MS", "");

    REQUIRE(entered);
    REQUIRE(pause_ec == 0);
    // While the exit callback runs the plugin is pausing: resume, unload and
    // create must all be rejected or report busy.
    CHECK(resume_ec == MGEC__BUSY);
    CHECK(unload_ec == MGEC__BUSY);
    CHECK(create_ec < 0);
    CHECK(probe.exit_count() == 1);

    // The concurrent calls changed nothing: the paused plugin still unloads.
    REQUIRE(mgr->unload("dynplug") == 0);
    REQUIRE(mgr->unload("dynplug") == MGEC__NOENT);
}

TEST_CASE("manager - create_object during uninstall callbacks is rejected",
          "[manager][unload][create][r03]")
{
    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);

    mmp::app_service_adapter app;
    shrink_factory& factory = shrink_factory::instance();

    int callback_calls = 0;
    int reentry_created = 0;
    int reentry_rejected = 0;
    std::shared_ptr<shrink_adapter> held;

    mgr->register_uninstall_callback("caller", "test.type",
        [&](const memepp::string_view&, const memepp::string_view&)
        {
            ++callback_calls;

            auto [obj, ec] = mgr->create_object("dyn.object", "dynplug", app, factory);
            if (ec == 0) {
                ++reentry_created;
                if (obj)
                    held = obj;
            }
            else {
                ++reentry_rejected;
            }
        });

    REQUIRE(mgr->unload("dynplug") == 0);

    // One notification per object, both attempted creates are refused: the
    // plugin is unloading for the whole unload call.
    REQUIRE(callback_calls == 2);
    REQUIRE(reentry_created == 0);
    REQUIRE(reentry_rejected == 2);
    REQUIRE(held == nullptr);
    REQUIRE(probe.exit_count() == 1);

    // The unload is complete: no instance survives and the plugin is gone.
    REQUIRE(mgr->unload("dynplug") == MGEC__NOENT);

    auto [late_obj, late_ec] = mgr->create_object("dyn.object", "dynplug", app, factory);
    REQUIRE(late_ec < 0);
    REQUIRE(late_obj == nullptr);
}

// ---------------------------------------------------------------------------
// R04: a throwing exit callback must still complete the pause so the next
// resume re-initializes and the next pause invokes exit again.
// ---------------------------------------------------------------------------

TEST_CASE("manager - resume re-initializes after a throwing exit and the next pause exits again",
          "[manager][exit][r04]")
{
    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    auto mgr = mmp::manager::create();
    std::string logs;
    mgr->set_log_callback([&](mgpf_loglvl_e, const memepp::string_view& _sv)
    {
        logs.append(reinterpret_cast<const char*>(_sv.data()), _sv.size());
        logs.push_back('\n');
    });

    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);

    // First pause: the exit callback increments its counter and throws.
    _putenv(const_cast<char*>("MGPF_TEST_EXIT_THROW=1"));
    auto first_pause = mgr->try_pause("dynplug");
    _putenv(const_cast<char*>("MGPF_TEST_EXIT_THROW="));

    REQUIRE(first_pause == 0);
    REQUIRE(probe.exit_count() == 1);
    REQUIRE(logs.find("Plugin exit callback threw") != std::string::npos);

    // A throwing exit must still complete the pause: resume reloads the module
    // and re-runs plugin init (which hands out the exit callback again).
    REQUIRE(mgr->resume("dynplug") == 0);
    REQUIRE(probe.exit_count() == 1);   // resume itself does not call exit

    // The re-initialized instance reaches its exit callback on the next pause.
    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(probe.exit_count() == 2);

    // Unloading a paused plugin does not run exit a third time.
    REQUIRE(mgr->unload("dynplug") == 0);
    REQUIRE(probe.exit_count() == 2);
}

// ---------------------------------------------------------------------------
// R06: resume must publish the instance only after initialization completes,
// and a failed resume must keep the paused registration for a retry.
// ---------------------------------------------------------------------------

TEST_CASE("manager - create_object during a resuming init is rejected",
          "[manager][exit][r06]")
{
    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);
    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(probe.exit_count() == 1);

    mmp::app_service_adapter app;
    shrink_factory& factory = shrink_factory::instance();

    int hook_calls = 0;
    int reentry_created = 0;
    long reentry_ec = 0;
    bool in_hook = false;

    // The plugin DLL reports "mgpf-test-init-hook" through the manager log
    // callback after registering its objects and before init returns.
    mgr->set_log_callback([&](mgpf_loglvl_e, const memepp::string_view& _sv)
    {
        if (in_hook)
            return;   // ignore the log lines emitted by the create attempt itself

        std::string text(reinterpret_cast<const char*>(_sv.data()), _sv.size());
        if (text.find("mgpf-test-init-hook") == std::string::npos)
            return;

        ++hook_calls;
        in_hook = true;
        auto [obj, ec] = mgr->create_object("dyn.object", "dynplug", app, factory);
        reentry_ec = (long)ec;
        if (obj)
            ++reentry_created;
        in_hook = false;
    });

    _putenv(const_cast<char*>("MGPF_TEST_INIT_HOOK=1"));
    auto resume_ec = mgr->resume("dynplug");
    _putenv(const_cast<char*>("MGPF_TEST_INIT_HOOK="));

    REQUIRE(resume_ec == 0);
    REQUIRE(hook_calls == 1);
    // The resumed instance must not be visible while init is still running.
    CHECK(reentry_ec < 0);
    CHECK(reentry_created == 0);

    // Once resume returned, the plugin serves objects again.
    auto [obj, ec] = mgr->create_object("dyn.object", "dynplug", app, factory);
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);
    obj.reset();

    REQUIRE(mgr->unload("dynplug") == 0);
}

TEST_CASE("manager - a failed resume keeps the paused plugin registered for a retry",
          "[manager][exit][r06]")
{
    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);
    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(probe.exit_count() == 1);

    // Resume initialization fails after registering its objects.
    _putenv(const_cast<char*>("MGPF_TEST_INIT_HOOK=1"));
    _putenv(const_cast<char*>("MGPF_TEST_INIT_FAIL_LATE=1"));
    auto first = mgr->resume("dynplug");
    _putenv(const_cast<char*>("MGPF_TEST_INIT_HOOK="));
    _putenv(const_cast<char*>("MGPF_TEST_INIT_FAIL_LATE="));

    REQUIRE(first == -77);

    // The failed resume must leave the plugin paused and still registered: the
    // next resume retries and succeeds.
    auto second = mgr->resume("dynplug");
    REQUIRE(second == 0);

    mmp::app_service_adapter app;
    shrink_factory& factory = shrink_factory::instance();
    auto [obj, ec] = mgr->create_object("dyn.object", "dynplug", app, factory);
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);
    obj.reset();

    REQUIRE(mgr->unload("dynplug") == 0);
    REQUIRE(probe.exit_count() == 2);   // the resumed instance exits once on unload
}

// ---------------------------------------------------------------------------
// R07: a resume that registers fewer objects must drop the stale ones from the
// parameter set, the loaded notifications and the enumeration.
// ---------------------------------------------------------------------------

TEST_CASE("manager - resume drops objects that are no longer registered",
          "[manager][exit][r07]")
{
    skip_env_reset reset_env;

    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    set_skip_second_object("0");

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);

    // Observe only the notifications produced by the resume below.
    int loaded_events = 0;
    std::string loaded_id;
    mgr->register_objloaded_callback("caller", "test.type",
        [&](const memepp::string_view&, const memepp::string_view& _oid)
        {
            ++loaded_events;
            loaded_id.assign((const char*)_oid.data(), (size_t)_oid.size());
        });

    REQUIRE(mgr->try_pause("dynplug") == 0);

    // The resumed plugin registers only dyn.object; dyn.object2 is gone.
    set_skip_second_object("1");
    REQUIRE(mgr->resume("dynplug") == 0);

    REQUIRE(loaded_id == "dyn.object");
    CHECK(loaded_events == 1);

    shrink_factory& factory = shrink_factory::instance();
    int enumerated = 0;
    std::string enumerated_id;
    mgr->foreach_all_object_parameter(factory,
        [&](const mmp::const_plugin_param_ptr&, const mmp::const_object_param_ptr& _op)
        {
            ++enumerated;
            enumerated_id.assign((const char*)_op->id_.data(), (size_t)_op->id_.size());
        });
    REQUIRE(enumerated_id == "dyn.object");
    CHECK(enumerated == 1);

    mmp::app_service_adapter app;
    auto [obj1, ec1] = mgr->create_object("dyn.object", "dynplug", app, factory);
    REQUIRE(ec1 == 0);
    REQUIRE(obj1 != nullptr);
    obj1.reset();

    auto [obj2, ec2] = mgr->create_object("dyn.object2", "dynplug", app, factory);
    REQUIRE(ec2 < 0);
    REQUIRE(obj2 == nullptr);

    REQUIRE(mgr->unload("dynplug") == 0);
}

// ---------------------------------------------------------------------------
// R08: unloading a paused plugin must notify and release its parameters exactly
// once, without running the exit callback again.
// ---------------------------------------------------------------------------

TEST_CASE("manager - unloading a paused plugin notifies once and releases its parameters",
          "[manager][unload][r08]")
{
    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);

    int uninstall_calls = 0;
    mgr->register_uninstall_callback("caller", "test.type",
        [&](const memepp::string_view&, const memepp::string_view&) { ++uninstall_calls; });

    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(probe.exit_count() == 1);

    shrink_factory& factory = shrink_factory::instance();
    std::vector<std::weak_ptr<const mmp::object_parameter>> weak_params;
    mgr->foreach_all_object_parameter(factory,
        [&](const mmp::const_plugin_param_ptr&, const mmp::const_object_param_ptr& _op)
        {
            weak_params.emplace_back(_op);
        });
    REQUIRE(weak_params.size() == 2);

    REQUIRE(mgr->unload("dynplug") == 0);

    // One notification per object although no instance exists any more.
    CHECK(uninstall_calls == 2);
    // The exit callback already ran at pause time: unload must not run it again.
    CHECK(probe.exit_count() == 1);
    // Every object parameter is released.
    for (auto& w : weak_params)
        CHECK(w.expired());

    REQUIRE(mgr->unload("dynplug") == MGEC__NOENT);
}

// ---------------------------------------------------------------------------
// R09: load_by_path / resume must treat any non-zero init result as failure and
// propagate the original code; only 0 enters the success path.
// ---------------------------------------------------------------------------

TEST_CASE("manager - load_by_path accepts only a zero init result",
          "[manager][exit][r09]")
{
    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    auto mgr = mmp::manager::create();

    struct init_result_case
    {
        const char*          value;
        mmp::manager::errno_t expected;
    };

    const init_result_case cases[] = {
        { "0",  0 },
        { "-1", -1 },
        { "7",  7 },
    };

    for (const auto& c : cases)
    {
        _putenv_s("MGPF_TEST_INIT_RESULT", c.value);
        auto ec = mgr->load_by_path("dynplug", plugin_dll_path());
        _putenv_s("MGPF_TEST_INIT_RESULT", "");

        CHECK(ec == c.expected);

        if (ec == 0)
        {
            REQUIRE(mgr->unload("dynplug") == 0);
        }
        else
        {
            // A failed init publishes nothing: the id is free again.
            REQUIRE(mgr->unload("dynplug") == MGEC__NOENT);
        }
    }
}

TEST_CASE("manager - resume accepts only a zero init result",
          "[manager][exit][r09]")
{
    plugin_probe probe;
    REQUIRE(probe.open());
    REQUIRE(probe.exit_reset() == 0);

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);
    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(probe.exit_count() == 1);

    _putenv_s("MGPF_TEST_INIT_RESULT", "7");
    auto first = mgr->resume("dynplug");
    _putenv_s("MGPF_TEST_INIT_RESULT", "");

    // The positive result is a failure and the code is preserved.
    CHECK(first == 7);

    // The plugin is still paused and registered: a later resume retries.
    auto second = mgr->resume("dynplug");
    REQUIRE(second == 0);

    mmp::app_service_adapter app;
    shrink_factory& factory = shrink_factory::instance();
    auto [obj, ec] = mgr->create_object("dyn.object", "dynplug", app, factory);
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);
    obj.reset();

    REQUIRE(mgr->unload("dynplug") == 0);
    REQUIRE(probe.exit_count() == 2);
}
