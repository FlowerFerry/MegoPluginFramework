#include <catch2/catch.hpp>
#include <mgpfpp/internal/manager.h>

#include <exception>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace mgpfpp::internal {

// Only the test target grants access. Exercise the actual callbacks and
// lifecycle methods after injecting a fault, without replacing manager code.
struct manager_test_access
{
    template<class Log, class Invoke>
    static void install(app_service_adapter& app, Log log, Invoke invoke)
    {
        app.log_fn_ = std::move(log);
        app.invoke_fn_ = std::move(invoke);
    }

    template<class Edit>
    static void edit(manager& mgr, Edit fn)
    {
        std::lock_guard<std::mutex> lock(mgr.mtx_);
        fn(mgr.plugin_params_, mgr.plugin_insts_);
    }
};

} // namespace mgpfpp::internal

namespace mmp = mgpfpp::internal;
namespace mm = memepp;
using access_probe = mmp::manager_test_access;

namespace {

struct c_adapter : mmp::iplugin
{
    MGPF_ADAPTERCLASS_MEMBER(c_adapter, mgpf_plugin_object_header_t)
};

struct c_factory : mmp::object_adapter<c_adapter, mgpf_plugin_object_header_t>,
                   mmp::singleton_factory<c_factory>
{
    mm::string app_type() const override { return "c.type"; }
};

// MemeString supports caller-owned storage with a data accessor. Use that
// accessor as a synchronous, one-shot notification when the loader reads a
// path or the manager hashes an object id. The bytes themselves never change.
struct read_event
{
    std::function<void()> next;
    std::exception_ptr failure;

    mm::string observe(const char* text)
    {
        struct source { std::string bytes; read_event& event; };
        auto data = std::make_unique<source>(source{text, *this});
        mm::string::native_handle_type handle{};
        auto rc = MemeStringStack_initTakeOverUserObject(&handle, sizeof(handle), data.get(),
            [](void* p) { delete static_cast<source*>(p); },
            [](const void* p) -> const char* {
                const auto& value = *static_cast<const source*>(p);
                auto fn = std::exchange(value.event.next, nullptr);
                try {
                    if (fn) fn();
                } catch (...) {
                    value.event.failure = std::current_exception();
                }
                return value.bytes.c_str();
            },
            [](const void* p) { return static_cast<const source*>(p)->bytes.size(); });
        if (rc != 0)
            throw std::runtime_error("could not initialize observed string");
        data.release(); // MemeString now owns the source.
        return mm::string(std::move(handle));
    }
};

} // namespace

TEST_CASE("manager - resume rechecks the reservation after loading the library",
          "[manager][internal][resume]")
{
    const bool removed = GENERATE(false, true);
    read_event path_read;
    auto path = path_read.observe(MGPF_TEST_C_PLUGIN_PATH);
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("plug", path) == 0);
    REQUIRE(mgr->try_pause("plug") == 0);

    // The status has been claimed, but the lock is released for library I/O.
    bool claimed = false;
    path_read.next = [&] {
        access_probe::edit(*mgr, [&](auto& params, auto&) {
            auto& entry = params.at("plug");
            claimed = entry->status_ == mmp::plugin_status_t::loading;
            if (removed)
                params.erase("plug");
            else
                entry->status_ = mmp::plugin_status_t::paused;
        });
    };
    const auto rc = mgr->resume("plug");
    if (path_read.failure) std::rethrow_exception(path_read.failure);
    REQUIRE(claimed);
    CHECK(rc == (removed ? MGEC__NOENT : MGEC__BUSY));
    // Neither failure may have published an instance over the new state.
    if (removed)
        REQUIRE(mgr->load_by_path("plug", path) == 0);
    else
        REQUIRE(mgr->resume("plug") == 0);
    REQUIRE(mgr->unload("plug") == 0);
}

TEST_CASE("manager - changing the requested plugin during object lookup rejects the stale match",
          "[manager][create][callback]")
{
    static const char id[] = "object.with.an.externally.stored.identifier";
    static int creates;
    creates = 0;
    auto init = [](const mgpf_init_params_t* p, mmint_t, mgpf_exit_func_ptr* out) {
        mgpf_register_params_t reg{(const MemeByte_t*)"c.type", 6,
            [](mgpf_obj_params_t*, mmint_t) -> void* { ++creates; return nullptr; },
            [](void*) -> MemeInteger_t { return 0; }};
        *out = []() -> MemeInteger_t { return 0; };
        return p->register_object(p->manage_services->manage, (const MemeByte_t*)id,
                                  sizeof(id) - 1, &reg, sizeof(reg));
    };
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin("plug", init) == 0);
    read_event lookup;
    const mm::string_view object_id(lookup.observe(id));
    mm::string_view requested("plug");
    // Rebind only the caller's view. No manager state or map key is changed
    // while the lookup holds the lock.
    lookup.next = [&] { requested = mm::string_view("missing"); };
    mmp::app_service_adapter app;
    auto [object, rc] = mgr->create_object(object_id, requested, app, c_factory::instance());
    if (lookup.failure) std::rethrow_exception(lookup.failure);
    REQUIRE(requested == "missing");
    CHECK(rc == -1);
    CHECK(object == nullptr);
    CHECK(creates == 0);
    CHECK(mgr->unload("plug") == 0);
}

TEST_CASE("manager - changing id storage during factory reselection resolves the final object",
          "[manager][create][callback]")
{
    static const char alternate[] = "object.with.an.externally.stored.identifier";
    static const char plugin_name[] = "plugin.with.an.externally.stored.identifier";
    static int creates;
    creates = 0;
    auto init = [](const mgpf_init_params_t* p, mmint_t, mgpf_exit_func_ptr* out) {
        mgpf_register_params_t reg{(const MemeByte_t*)"c.type", 6,
            [](mgpf_obj_params_t*, mmint_t) -> void* { ++creates; return nullptr; },
            [](void*) -> MemeInteger_t { return 0; }};
        *out = []() -> MemeInteger_t { return 0; };
        auto add = [&](const char* id, mmint_t size) {
            return p->register_object(p->manage_services->manage, (const MemeByte_t*)id,
                                      size, &reg, sizeof(reg));
        };
        auto ec = add("one", 3);
        return ec ? ec : add(alternate, sizeof(alternate) - 1);
    };
    struct changing_factory : c_factory
    {
        mutable std::function<void()> first;
        mm::string app_type() const override {
            if (auto fn = std::exchange(first, nullptr))
                fn();
            return "c.type";
        }
    } factory;
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->init_plugin(plugin_name, init) == 0);
    read_event plugin_read, object_read;
    mm::string_view plugin(plugin_name);
    mm::string_view object("one");
    bool same_bytes = false;
    SECTION("a plugin accessor changes the object again after reselection")
    {
        plugin = mm::string_view(plugin_read.observe(plugin_name));
        factory.first = [&] {
            object = mm::string_view(object_read.observe(alternate));
            // The next plugin lookup follows the lookup of the alternate object.
            object_read.next = [&] {
                plugin_read.next = [&] { object = mm::string_view("missing"); };
            };
        };
    }
    SECTION("the factory changes only the storage of the same object id")
    {
        same_bytes = true;
        object = mm::string_view(alternate);
        factory.first = [&] { object = mm::string_view(object_read.observe(alternate)); };
    }
    mmp::app_service_adapter app;
    mmp::iplugin* result = nullptr;
    auto rc = mgr->create_object_ptr(object, plugin, app, factory, result);
    if (object_read.failure) std::rethrow_exception(object_read.failure);
    if (plugin_read.failure) std::rethrow_exception(plugin_read.failure);
    REQUIRE(object == (same_bytes ? alternate : "missing"));
    CHECK(rc == -1); // the probe's create function always returns null
    CHECK(result == nullptr);
    CHECK(creates == (same_bytes ? 1 : 0));
    CHECK(mgr->unload(plugin_name) == 0);
}

TEST_CASE("app_service_adapter - the C service table preserves byte spans and the caller's context",
          "[manager][app_service][internal]")
{
    mmp::app_service_adapter app;
    mgpf_loglvl_e level = mgpf_loglvl_trace;
    std::string received, service;
    int value = 0;
    void* argument = nullptr;
    access_probe::install(app,
        [&](mgpf_loglvl_e severity, const mm::string_view& text) {
            level = severity;
            received.assign(text.data(), text.size());
            throw std::runtime_error("log sink unavailable");
        },
        [&](const mm::string_view& name, void* param) {
            service.assign(name.data(), name.size());
            argument = param;
        });

    const auto& table = app.application_services();
    const uint8_t bytes[] = {'a', 0, 'b', 'c'};
    REQUIRE_NOTHROW(table.log_func(table.app, mgpf_loglvl_warning, bytes, 3));
    CHECK(level == mgpf_loglvl_warning);
    CHECK(received == std::string("a\0b", 3));
    REQUIRE(table.invoke_service(table.app, bytes, 4, &value) == 0);
    CHECK(service == std::string("a\0bc", 4));
    CHECK(argument == &value);
}

TEST_CASE("app_service_adapter - service exceptions are contained even if logging fails",
          "[manager][app_service][internal]")
{
    const bool empty = GENERATE(false, true);
    mmp::app_service_adapter app;
    std::string error;
    int calls = 0;
    access_probe::install(app,
        [&](mgpf_loglvl_e level, const mm::string_view& text) {
            if (level == mgpf_loglvl_error)
                error.assign(text.data(), text.size());
            throw 42;
        },
        [&](const mm::string_view&, void*) {
            if (++calls == 1)
                throw std::runtime_error(empty ? "" : "service failed");
        });
    const auto& table = app.application_services();
    auto invoke = [&] { return table.invoke_service(table.app, (const uint8_t*)"svc", 3, nullptr); };
    if (empty) {
        // There is no diagnostic text to forward in this case.
        REQUIRE_NOTHROW(invoke());
        CHECK(error.empty());
    } else {
        CHECK(invoke() == -1);
        CHECK(error.find("service failed") != std::string::npos);
    }
    CHECK(invoke() == 0);
    CHECK(calls == 2);
}

TEST_CASE("manager - service callbacks reject detached handles and unknown registrations",
          "[manager][app_service][init]")
{
    auto mgr = mmp::manager::create();
    int ignored_logs = 0;
    mgr->set_log_callback([&](mgpf_loglvl_e level, const mm::string_view&) {
        if (level == mgpf_loglvl_info)
            ++ignored_logs;
    });
    // The manage handle is only valid during initialization. Exercise all
    // callbacks here and assert their results outside the exception boundary.
    struct results {
        MemeInteger_t detached_invoke, detached_info, detached_object, unknown_info, live_invoke;
    };
    static results observed;
    observed = {};
    auto init = [](const mgpf_init_params_t* p, mmint_t, mgpf_exit_func_ptr* out) -> MemeInteger_t {
        const auto& services = *p->manage_services;
        mmp::mgpf_manage_t detached;
        auto handle = reinterpret_cast<mgpf_manage_ptr>(&detached);
        const uint8_t name[] = "probe";
        mgpf_build_info_t info{};
        info.version = MGPF_VER_NUMBER;
        mgpf_register_params_t reg{};
        services.log_func(handle, mgpf_loglvl_info, name, 5);
        observed.detached_invoke = services.invoke_service(handle, name, 5, nullptr);
        observed.detached_info = p->register_plugin_info(handle, &info, sizeof(info));
        observed.detached_object = p->register_object(handle, name, 5, &reg, sizeof(reg));
        detached.this_ = reinterpret_cast<mmp::mgpf_manage_t*>(services.manage)->this_;
        detached.plugin_id_ = "unknown";
        observed.unknown_info = p->register_plugin_info(handle, &info, sizeof(info));
        observed.live_invoke = services.invoke_service(services.manage, name, 5, nullptr);
        *out = []() -> MemeInteger_t { return 0; };
        return 0;
    };
    REQUIRE(mgr->init_plugin("valid", init) == MGEC__CANCELED);
    CHECK(ignored_logs == 0);
    CHECK(observed.detached_invoke == MGEC__INVAL);
    CHECK(observed.detached_info == MGEC__INVAL);
    CHECK(observed.detached_object == MGEC__INVAL);
    CHECK(observed.unknown_info == MGEC__NOENT);
    CHECK(observed.live_invoke == 0);
    CHECK(mgr->unload("unknown") == MGEC__NOENT);
}

TEST_CASE("manager - initialization cannot publish a plugin whose reservation was lost",
          "[manager][internal][init][resume]")
{
    const bool resuming = GENERATE(false, true);
    const bool lose_instance = GENERATE(false, true);
    CAPTURE(resuming, lose_instance);
    auto mgr = mmp::manager::create();
    if (resuming) {
        REQUIRE(mgr->load_by_path("plug", MGPF_TEST_C_PLUGIN_PATH) == 0);
        REQUIRE(mgr->try_pause("plug") == 0);
    }

    int notifications = 0;
    auto notify = [&](const auto&, const auto&) { ++notifications; };
    mgr->register_objloaded_callback("observer", "c.type", notify);
    mgr->register_uninstall_callback("observer", "c.type", notify);
    std::string errors;
    // The C plugin logs just before registering its object. Simulate losing
    // either half of the reservation while the manager lock is released.
    mgr->set_log_callback([&](mgpf_loglvl_e level, const mm::string_view& text) {
        if (level == mgpf_loglvl_error)
            errors.append(text.data(), text.size());
        if (level == mgpf_loglvl_info)
            access_probe::edit(*mgr, [&](auto& params, auto& instances) {
                if (lose_instance)
                    instances.erase("plug");
                else
                    params.erase("plug");
            });
    });
    const auto rc = resuming ? mgr->resume("plug") : mgr->load_by_path("plug", MGPF_TEST_C_PLUGIN_PATH);
    REQUIRE(rc == -1);
    CHECK(errors.find(lose_instance ? "plugin instance" : "plugin parameter") != std::string::npos);
    CHECK(notifications == 0);

    mgr->set_log_callback({});
    if (resuming && lose_instance) {
        // Only a surviving paused registration can be resumed.
        REQUIRE(mgr->resume("plug") == 0);
    } else {
        REQUIRE(mgr->unload("plug") == MGEC__NOENT);
        REQUIRE(mgr->load_by_path("plug", MGPF_TEST_C_PLUGIN_PATH) == 0);
    }
    REQUIRE(mgr->unload("plug") == 0);
    CHECK(notifications == 2);
}

TEST_CASE("manager - stale instances are never overwritten by a new load or resume",
          "[manager][internal][load][resume]")
{
    const bool resuming = GENERATE(false, true);
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("plug", MGPF_TEST_C_PLUGIN_PATH) == 0);
    auto stale = std::make_shared<mmp::__plugin_instance>();
    stale->id_ = "plug";
    REQUIRE(mgr->try_pause("plug") == 0);
    access_probe::edit(*mgr, [&](auto& params, auto& instances) {
        if (!resuming)
            params.erase("plug");
        instances.emplace(stale->id_, stale);
    });
    auto load = [&] {
        return resuming ? mgr->resume("plug") : mgr->load_by_path("plug", MGPF_TEST_C_PLUGIN_PATH);
    };
    REQUIRE(load() == (resuming ? MGEC__BUSY : MGEC__EXIST));
    access_probe::edit(*mgr, [&](auto&, auto& instances) {
        CHECK(instances.at("plug") == stale);
        instances.erase("plug");
    });
    // The failed attempt must have released its claim.
    REQUIRE(load() == 0);
    REQUIRE(mgr->unload("plug") == 0);
}

TEST_CASE("manager - absent instance and empty entries do not hide a valid object or block cleanup",
          "[manager][internal][foreach][unload]")
{
    auto mgr = mmp::manager::create();
    REQUIRE(mgr->load_by_path("plug", MGPF_TEST_C_PLUGIN_PATH) == 0);
    const bool null_slot = GENERATE(false, true);
    mmp::__plugin_instance_ptr removed;
    access_probe::edit(*mgr, [&](auto& params, auto& instances) {
        params.emplace("empty", nullptr);
        params.at("plug")->objects_.emplace("empty", nullptr);
        removed = std::move(instances.at("plug"));
        if (!null_slot)
            instances.erase("plug");
    });
    removed.reset();
    if (!null_slot)
        CHECK(mgr->try_pause("plug") == 0);

    int visits = 0, uninstalls = 0;
    auto& factory = c_factory::instance();
    mmp::app_service_adapter app;
    auto [result, ec] = mgr->create_object("c.object", "plug", app, factory);
    CHECK(result == nullptr);
    CHECK(ec != 0);
    mgr->foreach_all_object_parameter(factory, [&](const auto& plugin, const auto& object) {
        REQUIRE(plugin != nullptr);
        REQUIRE(object != nullptr);
        CHECK(plugin->id() == "plug");
        CHECK(object->id() == "c.object");
        ++visits;
    });
    REQUIRE(visits == 1);
    mgr->register_uninstall_callback("observer", "c.type", [&](const auto&, const auto&) { ++uninstalls; });
    REQUIRE(mgr->unload("plug") == 0);
    CHECK(uninstalls == 1);
    REQUIRE(mgr->load_by_path("plug", MGPF_TEST_C_PLUGIN_PATH) == 0);
    CHECK(mgr->unload("plug") == 0);
}

TEST_CASE("manager - a terminal status cannot start another unload",
          "[manager][internal][unload]")
{
    auto mgr = mmp::manager::create();
    const auto status = GENERATE(mmp::plugin_status_t::unknown, mmp::plugin_status_t::unloaded);
    access_probe::edit(*mgr, [&](auto& params, auto&) {
        auto entry = std::make_shared<mmp::plugin_parameter>();
        entry->id_ = "plug";
        entry->status_ = status;
        params.emplace(entry->id_, entry);
    });
    CHECK(mgr->unload("plug") == MGEC__NOENT);
}

TEST_CASE("manager - late lifecycle updates do not recreate removed registrations",
          "[manager][internal][callback]")
{
    auto mgr = mmp::manager::create();
    size_t erased = 0;
    auto forget = [&] {
        access_probe::edit(*mgr, [&](auto& params, auto&) { erased += params.erase("plug"); });
    };
    SECTION("registration withdrawn during loaded notification")
    {
        mgr->register_objloaded_callback("withdraw", "c.type", [&](const auto&, const auto&) {
            forget();
            access_probe::edit(*mgr, [](auto&, auto& instances) { instances.erase("plug"); });
        });
        REQUIRE_NOTHROW(mgr->load_by_path("plug", MGPF_TEST_C_PLUGIN_PATH));
        mgr->register_objloaded_callback("withdraw", "c.type", {});
    }
    SECTION("registration withdrawn while exiting")
    {
        REQUIRE(mgr->load_by_path("plug", MGPF_TEST_C_PLUGIN_PATH) == 0);
        // Bridge this test's captured state into the plugin's C exit callback.
        static thread_local std::function<mgpf_exit_func_t> on_exit;
        auto clear = megopp::util::scope_cleanup__create([] { on_exit = nullptr; });
        access_probe::edit(*mgr, [&](auto&, auto& instances) {
            auto& exit = instances.at("plug")->exit_func_;
            on_exit = [&, original = exit] {
                forget();
                return original();
            };
            exit = [] { return on_exit(); };
        });
        REQUIRE(mgr->unload("plug") == 0);
    }
    SECTION("registration withdrawn while reporting a rollback failure")
    {
        mgr->set_log_callback([&](mgpf_loglvl_e level, const mm::string_view&) {
            if (level == mgpf_loglvl_error)
                forget();
        });
        auto empty = [](const mgpf_init_params_t*, mmint_t, mgpf_exit_func_ptr* out) -> MemeInteger_t {
            *out = []() -> MemeInteger_t { throw 42; };
            return 0;
        };
        REQUIRE(mgr->init_plugin("plug", empty) == MGEC__CANCELED);
        mgr->set_log_callback({});
    }
    CHECK(erased == 1);
    CHECK(mgr->unload("plug") == MGEC__NOENT);
    REQUIRE(mgr->load_by_path("plug", MGPF_TEST_C_PLUGIN_PATH) == 0);
    CHECK(mgr->unload("plug") == 0);
}
