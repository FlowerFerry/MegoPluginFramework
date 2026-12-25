// Test-only plugin DLL. Its exit function counts invocations so that the unit
// tests can assert the manager calls it exactly once per unload/pause event.
//
// The host keeps its own dynamic_library handle on this module, which keeps it
// mapped after the manager drops its reference and makes the counters readable
// through mgpf_test_exit_count()/mgpf_test_exit_reset().

#include <mgpfpp/external/plugin_registrar.h>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <thread>

namespace {

int g_exit_calls = 0;

struct plugin_object_header
{
    mgpf_plugin_t base;
    int           payload = 7;
};

void* plugin_object_create(mgpf_obj_params* _params, mmint_t _stsize)
{
    if (_stsize < (mmint_t)sizeof(mgpf_obj_params_t))
        return nullptr;

    auto* obj = new plugin_object_header();
    obj->base.object = obj;

    MemeInteger_t ec = _params->preproc(&obj->base, sizeof(plugin_object_header),
                                        (const MemeByte_t*)"test.type", 9);
    if (ec) {
        delete obj;
        return nullptr;
    }
    return obj;
}

MemeInteger_t plugin_object_destroy(void* _p)
{
    delete static_cast<plugin_object_header*>(_p);
    return 0;
}

MemeInteger_t plugin_exit()
{
    ++g_exit_calls;

    const char* throw_exit = std::getenv("MGPF_TEST_EXIT_THROW");
    if (throw_exit && std::strcmp(throw_exit, "1") == 0)
        throw std::runtime_error("exit boom");

    const char* slow_ms = std::getenv("MGPF_TEST_SLOW_EXIT_MS");
    if (slow_ms && *slow_ms) {
        int ms = std::atoi(slow_ms);
        if (ms > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }

    return 0;
}

struct plugin_helper
{
    static void* create_func(mgpf_obj_params* _p, mmint_t _s) { return plugin_object_create(_p, _s); }
    static MemeInteger_t destroy_func(void* _p) { return plugin_object_destroy(_p); }
};

} // namespace

extern "C" __declspec(dllexport)
MemeInteger_t mgpf_init(const mgpf_init_params_t* _params, mmint_t _stsize,
                        mgpf_exit_func_ptr* _out)
{
    // Test hook: fail the init before providing an exit function, so the
    // manager's error cleanup runs with an empty exit_func_.
    const char* fail_init = std::getenv("MGPF_TEST_INIT_FAIL");
    if (fail_init && std::strcmp(fail_init, "1") == 0)
        return -1;

    mgpfpp::external::plugin_registrar reg(_params, (rsize_t)_stsize);
    auto ec = reg.init();
    if (ec) return ec;
    ec = reg.register_object<plugin_helper>("dyn.object", (const MemeByte_t*)"test.type", 9);
    if (ec) return ec;

    // The test for the "object set shrinks after resume" path sets this
    // variable before reloading the plugin.
    const char* skip_second = std::getenv("MGPF_TEST_SKIP_SECOND_OBJECT");
    if (!skip_second || std::strcmp(skip_second, "1") != 0) {
        ec = reg.register_object<plugin_helper>("dyn.object2", (const MemeByte_t*)"test.type", 9);
        if (ec) return ec;
    }

    // Test hook: report through the manager log callback after the objects are
    // registered but before init returns, so the host can observe (and re-enter
    // the manager during) the mid-initialization window. With
    // MGPF_TEST_INIT_FAIL_LATE=1 the init then fails.
    const char* init_hook = std::getenv("MGPF_TEST_INIT_HOOK");
    if (init_hook && std::strcmp(init_hook, "1") == 0 &&
        _params && _params->manage_services && _params->manage_services->log_func) {
        const char hook_msg[] = "mgpf-test-init-hook";
        _params->manage_services->log_func(_params->manage_services->manage,
            mgpf_loglvl_info, (const MemeByte_t*)hook_msg,
            (mmint_t)(sizeof(hook_msg) - 1));

        const char* late_fail = std::getenv("MGPF_TEST_INIT_FAIL_LATE");
        if (late_fail && std::strcmp(late_fail, "1") == 0)
            return -77;
    }

    // Test hook: return a caller-chosen non-zero result code after registering
    // the objects, to exercise the non-zero (including positive) init results.
    // "0" falls through to the normal success path.
    const char* init_result = std::getenv("MGPF_TEST_INIT_RESULT");
    if (init_result && *init_result) {
        int value = std::atoi(init_result);
        if (value != 0)
            return (MemeInteger_t)value;
    }

    *_out = plugin_exit;
    return 0;
}

extern "C" __declspec(dllexport) int mgpf_test_exit_count()
{
    return g_exit_calls;
}

extern "C" __declspec(dllexport) int mgpf_test_exit_reset()
{
    g_exit_calls = 0;
    return 0;
}
