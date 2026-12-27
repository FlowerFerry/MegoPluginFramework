// Regression tests for the plugin exit lifetime: a dynamically loaded plugin's
// exit function must run exactly once per unload or pause event, and resume()
// must re-initialize the plugin without invoking exit.

#include <catch2/catch.hpp>
#include <mgpfpp/internal/manager.h>
#include <megopp/os/dynamic_library.h>

#include "test_plugin_dll.h"

#include <chrono>
#include <filesystem>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace mmp = mgpfpp::internal;
namespace mm  = memepp;

namespace {

mm::string plugin_dll_path()
{
    return MGPF_TEST_PLUGIN_PATH;
}

// Keep the module mapped while the manager unloads and resumes it. On MinGW
// the last FreeLibrary during static destruction can crash the runtime.
plugin_controls& reset_plugin()
{
    mm::string err;
    static auto lib = megopp::os::dynamic_library::load(plugin_dll_path(), err, true);
    INFO(err.data());
    REQUIRE(lib != nullptr);
#ifdef __MINGW32__
    static auto* anchor = new auto(lib);
    (void)anchor;
#endif
    auto get_controls = lib->get_symbol<plugin_controls*()>("mgpf_test_controls");
    REQUIRE(get_controls != nullptr);
    auto& controls = *get_controls();
    controls = {};
    return controls;
}

struct shrink_adapter : public mmp::iplugin
{
    MGPF_ADAPTERCLASS_MEMBER(shrink_adapter, plugin_object_header)
};

struct shrink_factory : public mmp::object_adapter<shrink_adapter, plugin_object_header>
{
    virtual memepp::string app_type() const override { return "test.type"; }

    static shrink_factory& instance()
    {
        static shrink_factory f;
        return f;
    }
};

// Synchronize on the actual exit callback instead of guessing when a thread
// has entered it. Bound the wait so a failed assertion cannot strand the worker.
struct exit_gate
{
    std::promise<void> entered;
    std::promise<void> release;
    bool timed_out = false;

    static void block(void* context)
    {
        auto& gate = *static_cast<exit_gate*>(context);
        gate.entered.set_value();
        gate.timed_out = gate.release.get_future().wait_for(std::chrono::seconds(5))
                         != std::future_status::ready;
    }
};

// Replace a private copy of the C module. The C++ probe must stay mapped for
// the entire test process on MinGW, so it cannot model a real file replacement.
struct temporary_plugin
{
    std::filesystem::path path = std::filesystem::temp_directory_path() /
        ("mgpf-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())
         + std::filesystem::path(MGPF_TEST_C_PLUGIN_PATH).extension().string());

    temporary_plugin()
    {
        std::filesystem::copy_file(MGPF_TEST_C_PLUGIN_PATH, path);
    }

    ~temporary_plugin()
    {
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
    }
};

} // namespace

TEST_CASE("manager - a library without mgpf_init releases the reserved plugin id",
          "[manager][load]")
{
    auto& probe = reset_plugin();
    auto mgr = mmp::manager::create();
    std::string error;
    mgr->set_log_callback([&](mgpf_loglvl_e level, const mm::string_view& text) {
        if (level == mgpf_loglvl_error)
            error.assign(text.data(), text.size());
    });
    // MemeString is loadable, but it is not a plugin.
    CHECK(mgr->load_by_path("dynplug", MGPF_TEST_NON_PLUGIN_PATH) == -1);
    CHECK(error.find("initialization function") != std::string::npos);
    CHECK(mgr->unload("dynplug") == MGEC__NOENT);
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);
    CHECK(mgr->load_by_path("dynplug", MGPF_TEST_NON_PLUGIN_PATH) == MGEC__EXIST);
    REQUIRE(mgr->try_pause("dynplug") == 0);
    CHECK(mgr->load_by_path("dynplug", MGPF_TEST_NON_PLUGIN_PATH) == MGEC__EXIST);
    REQUIRE(mgr->resume("dynplug") == 0);
    REQUIRE(mgr->unload("dynplug") == 0);
    CHECK(probe.exit_calls == 2);
}

TEST_CASE("manager - resume retries the original path after a loader failure", "[manager][resume]")
{
    temporary_plugin module;
    const mm::string path(module.path.u8string().c_str());
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", path) == 0);
    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(std::filesystem::remove(module.path));
    SECTION("file missing") {}
    SECTION("replacement has no entry point")
    {
        REQUIRE(std::filesystem::copy_file(MGPF_TEST_NON_PLUGIN_PATH, module.path));
    }
    REQUIRE(mgr->resume("dynplug") == MGEC__NOENT);
    int entries = 0;
    mgr->foreach_all_object_parameter(shrink_factory::instance(), [&](const auto& plugin, const auto& object) {
        CHECK(plugin->status_ == mmp::plugin_status_t::paused);
        CHECK(plugin->path_ == path);
        CHECK(object->id() == "c.object");
        ++entries;
    });
    REQUIRE(entries == 1);
    REQUIRE(std::filesystem::copy_file(MGPF_TEST_C_PLUGIN_PATH, module.path,
                                       std::filesystem::copy_options::overwrite_existing));
    REQUIRE(mgr->resume("dynplug") == 0);
    REQUIRE(mgr->unload("dynplug") == 0);
}

TEST_CASE("manager - try_pause_idle pauses only idle dynamic plugins", "[manager][pause]")
{
    auto& probe = reset_plugin();
    auto mgr = mmp::manager::create();
    CHECK(mgr->try_pause_idle() == 0);
    REQUIRE(mgr->load_by_path("idle", plugin_dll_path()) == 0);
    REQUIRE(mgr->load_by_path("busy", plugin_dll_path()) == 0);
    mmp::app_service_adapter app;
    auto& factory = shrink_factory::instance();
    auto [held, ec] = mgr->create_object("dyn.object", "busy", app, factory);
    REQUIRE(ec == 0);
    REQUIRE(held != nullptr);
    REQUIRE(mgr->try_pause_idle() == 0);
    REQUIRE(mgr->try_pause_idle() == 0);
    CHECK(mgr->try_pause("idle") == 0);
    CHECK(mgr->try_pause("busy", std::chrono::milliseconds(0)) == MGEC__BUSY);
    CHECK(probe.exit_calls == 1);
    int entries = 0;
    mgr->foreach_all_object_parameter(factory, [&](const auto& plugin, const auto&) {
        const auto expected = plugin->id() == "busy" ? mmp::plugin_status_t::loaded
                                                     : mmp::plugin_status_t::paused;
        CHECK(plugin->status_ == expected);
        ++entries;
    });
    CHECK(entries == 4);
    held.reset();
    REQUIRE(mgr->try_pause_idle() == 0);
    CHECK(probe.exit_calls == 2);
    CHECK(mgr->unload("idle") == 0);
    CHECK(mgr->unload("busy") == 0);
    CHECK(probe.exit_calls == 2);
}

TEST_CASE("manager - unload invokes the plugin exit function once", "[manager][exit]")
{
    auto& probe = reset_plugin();

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);
    REQUIRE(mgr->unload("dynplug") == 0);

    REQUIRE(probe.exit_calls == 1);
}

TEST_CASE("manager - pause invokes the plugin exit function once", "[manager][exit]")
{
    auto& probe = reset_plugin();

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);
    REQUIRE(mgr->try_pause("dynplug") == 0);

    REQUIRE(probe.exit_calls == 1);
}

TEST_CASE("manager - resume re-initializes and the next pause exits again", "[manager][exit]")
{
    auto& probe = reset_plugin();

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);

    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(probe.exit_calls == 1);

    REQUIRE(mgr->resume("dynplug") == 0);
    REQUIRE(probe.exit_calls == 1);   // resume itself must not invoke exit

    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(probe.exit_calls == 2);
}

TEST_CASE("manager - create_object reports an error when the resumed plugin lost an object", "[manager][create]")
{
    auto& probe = reset_plugin();

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);

    REQUIRE(mgr->try_pause("dynplug") == 0);

    // The requested id exists when creation starts, but disappears during
    // the implicit resume. The failed lookup must release its reference.
    probe.skip_second_object = true;

    mmp::app_service_adapter app;
    shrink_factory& factory = shrink_factory::instance();
    auto [obj, cec] = mgr->create_object("dyn.object2", "dynplug", app, factory);
    REQUIRE(obj == nullptr);
    REQUIRE(cec == -1);
    REQUIRE(mgr->unload("dynplug") == 0);
    CHECK(probe.exit_calls == 2);
}

TEST_CASE("manager - an exit callback blocks concurrent use until teardown completes",
          "[manager][create][pause][unload][r03]")
{
    const auto operation = GENERATE(as<std::string>{}, "pause", "pause_idle", "unload");
    CAPTURE(operation);
    auto& probe = reset_plugin();
    exit_gate gate;
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);
    probe.context = &gate;
    probe.on_exit = exit_gate::block;
    auto worker = std::async(std::launch::async, [&] {
        if (operation == "unload") return mgr->unload("dynplug");
        if (operation == "pause_idle") return mgr->try_pause_idle();
        return mgr->try_pause("dynplug");
    });
    REQUIRE(gate.entered.get_future().wait_for(std::chrono::seconds(5))
            == std::future_status::ready);

    mmp::app_service_adapter app;
    auto& factory = shrink_factory::instance();
    auto [object, ec] = mgr->create_object("dyn.object", "dynplug", app, factory);
    CHECK(object == nullptr);
    CHECK(ec == -1);
    CHECK(mgr->try_pause("dynplug") == MGEC__BUSY);
    CHECK(mgr->resume("dynplug") == MGEC__BUSY);
    CHECK(mgr->unload("dynplug") == MGEC__BUSY);
    CHECK(mgr->try_pause_idle() == 0);
    int visible = 0;
    mgr->foreach_all_object_parameter(factory, [&](const auto&, const auto&) { ++visible; });
    CHECK(visible == 0);

    gate.release.set_value();
    REQUIRE(worker.get() == 0);
    probe.on_exit = nullptr;
    CHECK_FALSE(gate.timed_out);
    REQUIRE(probe.exit_calls == 1);
    if (operation == "unload") {
        REQUIRE(mgr->unload("dynplug") == MGEC__NOENT);
    } else {
        auto [resumed, rc] = mgr->create_object("dyn.object", "dynplug", app, factory);
        REQUIRE(rc == 0);
        REQUIRE(resumed != nullptr);
        resumed.reset();
        REQUIRE(mgr->unload("dynplug") == 0);
        CHECK(probe.exit_calls == 2);
    }
}

TEST_CASE("manager - try_pause with timeout waits for the last object", "[manager][exit]")
{
    auto& probe = reset_plugin();

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);

    mmp::app_service_adapter app;
    shrink_factory& factory = shrink_factory::instance();

    auto [obj, ec] = mgr->create_object("dyn.object", "dynplug", app, factory);
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);

    std::shared_ptr<shrink_adapter> holder = obj;
    obj.reset();
    const auto start = std::chrono::steady_clock::now();
    std::thread releaser([o = std::move(holder)]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        o.reset();
    });

    auto rc = mgr->try_pause("dynplug", std::chrono::milliseconds(3000));
    const auto elapsed = std::chrono::steady_clock::now() - start;
    releaser.join();

    REQUIRE(rc == 0);
    REQUIRE(elapsed >= std::chrono::milliseconds(50));
    REQUIRE(probe.exit_calls == 1);
}

TEST_CASE("manager - try_pause with timeout reports busy when the object stays alive", "[manager][exit]")
{
    auto& probe = reset_plugin();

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
    REQUIRE(probe.exit_calls == 0);

    obj.reset();
    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(probe.exit_calls == 1);
}

TEST_CASE("manager - a throwing exit is caught and unload still succeeds", "[manager][exit]")
{
    auto& probe = reset_plugin();

    auto mgr = mmp::manager::create();
    std::string logs;
    mgr->set_log_callback([&](mgpf_loglvl_e, const memepp::string_view& _sv)
    {
        logs.append(reinterpret_cast<const char*>(_sv.data()), _sv.size());
        logs.push_back('\n');
    });

    probe.throw_exit = true;
    auto load_ec = mgr->load_by_path("dynplug", plugin_dll_path());
    auto unload_ec = (load_ec == 0) ? mgr->unload("dynplug") : load_ec;
    probe.throw_exit = false;

    REQUIRE(load_ec == 0);
    REQUIRE(unload_ec == 0);
    REQUIRE(probe.exit_calls == 1);
    REQUIRE(logs.find("Plugin exit callback threw") != std::string::npos);
}

TEST_CASE("manager - a nonzero exit and a throwing logger do not interrupt teardown",
          "[manager][exit][log]")
{
    auto& probe = reset_plugin();
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);
    int errors = 0;
    mgr->set_log_callback([&](mgpf_loglvl_e level, const mm::string_view& text) {
        if (level == mgpf_loglvl_error &&
            std::string(text.data(), text.size()).find("dynplug") != std::string::npos)
            ++errors;
        throw std::runtime_error("logger failed");
    });
    probe.exit_result = -42;
    REQUIRE(mgr->try_pause("dynplug") == 0);
    CHECK(errors == 1);
    REQUIRE(mgr->resume("dynplug") == 0);
    REQUIRE(mgr->unload("dynplug") == 0);
    CHECK(errors == 2);
    CHECK(probe.exit_calls == 2);
    CHECK(mgr->unload("dynplug") == MGEC__NOENT);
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

    auto& probe = reset_plugin();
    probe.fail_before_registration = true;
    auto ec = mgr->load_by_path("dynplug", plugin_dll_path());
    probe.fail_before_registration = false;

    REQUIRE(ec < 0);
    REQUIRE(logs.find("bad_function_call") == std::string::npos);
}

TEST_CASE("manager - create_object during uninstall callbacks is rejected",
          "[manager][unload][create][r03]")
{
    auto& probe = reset_plugin();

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
    REQUIRE(probe.exit_calls == 1);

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
    auto& probe = reset_plugin();

    auto mgr = mmp::manager::create();
    std::string logs;
    mgr->set_log_callback([&](mgpf_loglvl_e, const memepp::string_view& _sv)
    {
        logs.append(reinterpret_cast<const char*>(_sv.data()), _sv.size());
        logs.push_back('\n');
    });

    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);

    // First pause: the exit callback increments its counter and throws.
    probe.throw_exit = true;
    auto first_pause = mgr->try_pause("dynplug");
    probe.throw_exit = false;

    REQUIRE(first_pause == 0);
    REQUIRE(probe.exit_calls == 1);
    REQUIRE(logs.find("Plugin exit callback threw") != std::string::npos);

    // A throwing exit must still complete the pause: resume reloads the module
    // and re-runs plugin init (which hands out the exit callback again).
    REQUIRE(mgr->resume("dynplug") == 0);
    REQUIRE(probe.exit_calls == 1);   // resume itself does not call exit

    // The re-initialized instance reaches its exit callback on the next pause.
    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(probe.exit_calls == 2);

    // Unloading a paused plugin does not run exit a third time.
    REQUIRE(mgr->unload("dynplug") == 0);
    REQUIRE(probe.exit_calls == 2);
}

// ---------------------------------------------------------------------------
// R06: resume must publish the instance only after initialization completes,
// and a failed resume must keep the paused registration for a retry.
// ---------------------------------------------------------------------------

TEST_CASE("manager - create_object during a resuming init is rejected",
          "[manager][exit][r06]")
{
    auto& probe = reset_plugin();

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);
    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(probe.exit_calls == 1);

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

    probe.report_init = true;
    auto resume_ec = mgr->resume("dynplug");
    probe.report_init = false;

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
    auto& probe = reset_plugin();

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);
    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(probe.exit_calls == 1);

    // The failed attempt registers fewer objects. It must not publish its
    // partial set or forget the second object needed for an implicit retry.
    int published = 0;
    mgr->register_objloaded_callback("observer", "test.type",
        [&](const auto&, const auto&) { ++published; });
    mmp::app_service_adapter app;
    auto& factory = shrink_factory::instance();
    probe.skip_second_object = true;
    probe.init_result = -77;
    SECTION("explicit resume")
    {
        CHECK(mgr->resume("dynplug") == -77);
    }
    SECTION("automatic resume")
    {
        auto [failed, rc] = mgr->create_object("dyn.object2", "dynplug", app, factory);
        CHECK(rc == -77);
        CHECK(failed == nullptr);
    }
    CHECK(published == 0);
    CHECK(probe.exit_calls == 1);
    probe.skip_second_object = false;
    probe.init_result = 0;

    auto [obj, ec] = mgr->create_object("dyn.object2", "dynplug", app, factory);
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);
    CHECK(published == 2);
    obj.reset();

    REQUIRE(mgr->unload("dynplug") == 0);
    REQUIRE(probe.exit_calls == 2);   // the resumed instance exits once on unload
}

TEST_CASE("manager - reentrant changes to the requested plugin id release any pending reference",
          "[manager][create][resume]")
{
    auto& probe = reset_plugin();
    probe.skip_second_object = true;
    mm::string_view requested("dynplug");
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);
    mmp::app_service_adapter app;
    auto& factory = shrink_factory::instance();

    // Rebind only the caller's view. Both literals stay valid for the entire
    // call, and each callback runs synchronously on the calling thread.
    SECTION("loaded callback changes the selection during implicit resume")
    {
        REQUIRE(mgr->try_pause("dynplug") == 0);
        mgr->register_objloaded_callback("observer", "test.type",
            [&](const auto&, const auto&) { requested = mm::string_view("missing"); });
        auto [failed, ec] = mgr->create_object("dyn.object", requested, app, factory);
        CHECK(failed == nullptr);
        CHECK(ec < 0);
    }
    SECTION("factory changes the selection after acquiring the plugin reference")
    {
        struct selecting_factory : shrink_factory
        {
            mm::string_view& id;
            explicit selecting_factory(mm::string_view& view) : id(view) {}
            mm::string app_type() const override
            {
                id = mm::string_view("missing");
                return shrink_factory::app_type();
            }
        } selecting(requested);

        mmp::iplugin* raw = nullptr;
        auto ec = mgr->create_object_ptr("dyn.object", requested, app, selecting, raw);
        CHECK(raw == nullptr);
        CHECK(ec < 0);
        if (raw)
            selecting.destroy_adapt(raw);
    }
    CHECK(requested == "missing");
    auto [object, ec] = mgr->create_object("dyn.object", "dynplug", app, factory);
    REQUIRE(ec == 0);
    REQUIRE(object != nullptr);
    object.reset();
    REQUIRE(mgr->unload("dynplug") == 0);
}

// ---------------------------------------------------------------------------
// R07: a resume that registers fewer objects must drop the stale ones from the
// parameter set, the loaded notifications and the enumeration.
// ---------------------------------------------------------------------------

TEST_CASE("manager - resume drops objects that are no longer registered",
          "[manager][exit][r07]")
{
    auto& probe = reset_plugin();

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
    probe.skip_second_object = true;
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

TEST_CASE("manager - resume routes creation and notifications to the updated application type",
          "[manager][resume][apptype]")
{
    struct updated_factory : mmp::object_adapter<shrink_adapter, plugin_object_header>,
                             mmp::singleton_factory<updated_factory>
    {
        mm::string app_type() const override { return "next.type"; }
    };

    auto& probe = reset_plugin();
    probe.skip_second_object = true;
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);
    REQUIRE(mgr->try_pause("dynplug") == 0);

    int stale = 0, loaded = 0, removed = 0;
    auto old = [&](const auto&, const auto&) { ++stale; };
    mgr->register_objloaded_callback("observer", "test.type", old);
    mgr->register_uninstall_callback("observer", "test.type", old);
    mgr->register_objloaded_callback("observer", "next.type", [&](const auto&, const auto&) { ++loaded; });
    mgr->register_uninstall_callback("observer", "next.type", [&](const auto&, const auto&) { ++removed; });
    probe.change_type = true;
    REQUIRE(mgr->resume("dynplug") == 0);
    CHECK(loaded == 1);
    mmp::app_service_adapter app;
    auto [wrong, error] = mgr->create_object("dyn.object", "dynplug", app, shrink_factory::instance());
    CHECK(error != 0);
    CHECK(wrong == nullptr);
    auto [object, ec] = mgr->create_object("dyn.object", "dynplug", app, updated_factory::instance());
    REQUIRE(ec == 0);
    REQUIRE(object != nullptr);
    object.reset();
    REQUIRE(mgr->unload("dynplug") == 0);
    CHECK(removed == 1);
    CHECK(stale == 0);
}

// ---------------------------------------------------------------------------
// R08: unloading a paused plugin must notify and release its parameters exactly
// once, without running the exit callback again.
// ---------------------------------------------------------------------------

TEST_CASE("manager - unloading a paused plugin notifies once and releases its parameters",
          "[manager][unload][r08]")
{
    auto& probe = reset_plugin();

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);

    int uninstall_calls = 0;
    mgr->register_uninstall_callback("caller", "test.type",
        [&](const memepp::string_view&, const memepp::string_view&) { ++uninstall_calls; });

    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(probe.exit_calls == 1);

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
    CHECK(probe.exit_calls == 1);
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
    auto& probe = reset_plugin();

    auto mgr = mmp::manager::create();

    for (const int result : {-1, 7, 0})
    {
        CAPTURE(result);
        probe.init_result = result;
        auto ec = mgr->load_by_path("dynplug", plugin_dll_path());
        CHECK(ec == result);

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
    auto& probe = reset_plugin();

    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("dynplug", plugin_dll_path()) == 0);
    REQUIRE(mgr->try_pause("dynplug") == 0);
    REQUIRE(probe.exit_calls == 1);

    mmp::app_service_adapter app;
    shrink_factory& factory = shrink_factory::instance();
    probe.init_result = 7;
    SECTION("explicit resume preserves the original error")
    {
        CHECK(mgr->resume("dynplug") == 7);
        probe.init_result = 0;
        REQUIRE(mgr->resume("dynplug") == 0);
    }
    SECTION("implicit resume cannot report success without an object")
    {
        auto [failed, rc] = mgr->create_object("dyn.object", "dynplug", app, factory);
        CHECK(failed == nullptr);
        CHECK(rc < 0);
        probe.init_result = 0;
    }
    CHECK(probe.exit_calls == 1);
    auto [obj, ec] = mgr->create_object("dyn.object", "dynplug", app, factory);
    REQUIRE(ec == 0);
    REQUIRE(obj != nullptr);
    obj.reset();

    REQUIRE(mgr->unload("dynplug") == 0);
    REQUIRE(probe.exit_calls == 2);
}
