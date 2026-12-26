#include "test_plugin_dll.h"
#include <mgpfpp/external/plugin_registrar.h>

#include <stdexcept>

namespace {

plugin_controls controls;

const MemeByte_t* app_type()
{
    return reinterpret_cast<const MemeByte_t*>(controls.change_type ? "next.type" : "test.type");
}

void* plugin_object_create(mgpf_obj_params* _params, mmint_t _stsize)
{
    if (_stsize < (mmint_t)sizeof(mgpf_obj_params_t))
        return nullptr;

    auto* obj = new plugin_object_header();
    obj->base.object = obj;

    MemeInteger_t ec = _params->preproc(&obj->base, sizeof(plugin_object_header),
                                        app_type(), 9);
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
    ++controls.exit_calls;
    if (controls.on_exit)
        controls.on_exit(controls.context);
    if (controls.throw_exit)
        throw std::runtime_error("exit boom");
    return controls.exit_result;
}

struct plugin_helper
{
    static void* create_func(mgpf_obj_params* _p, mmint_t _s) { return plugin_object_create(_p, _s); }
    static MemeInteger_t destroy_func(void* _p) { return plugin_object_destroy(_p); }
};

} // namespace

MGPF_PLUGIN_API
MemeInteger_t mgpf_init(const mgpf_init_params_t* _params, mmint_t _stsize,
                        mgpf_exit_func_ptr* _out)
{
    // Test hook: fail the init before providing an exit function, so the
    // manager's error cleanup runs with an empty exit_func_.
    if (controls.fail_before_registration)
        return -1;

    mgpfpp::external::plugin_registrar reg(_params, _stsize);
    auto ec = reg.init();
    if (ec) return ec;
    ec = reg.register_object<plugin_helper>("dyn.object", app_type(), 9);
    if (ec) return ec;

    if (!controls.skip_second_object) {
        ec = reg.register_object<plugin_helper>("dyn.object2", app_type(), 9);
        if (ec) return ec;
    }

    // Test hook: report through the manager log callback after the objects are
    // registered but before init returns, so the host can observe (and re-enter
    // the manager during) the mid-initialization window.
    if (controls.report_init && _params->manage_services->log_func) {
        const char hook_msg[] = "mgpf-test-init-hook";
        _params->manage_services->log_func(_params->manage_services->manage,
            mgpf_loglvl_info, (const MemeByte_t*)hook_msg,
            (mmint_t)(sizeof(hook_msg) - 1));
    }

    if (controls.init_result != 0)
        return controls.init_result;

    *_out = plugin_exit;
    return 0;
}

MGPF_PLUGIN_API plugin_controls* mgpf_test_controls()
{
    return &controls;
}
