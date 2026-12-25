
// Minimal host example: create a manager, register a built-in plugin, create
// one of its objects, then release the object and unload the plugin.

#include <mgpfpp/external/plugin_registrar.h>
#include <mgpfpp/internal/manager.h>

#include <cstdio>

namespace {

// ---------------------------------------------------------------------------
// Plugin side: object factory callbacks and the plugin entry point.
// ---------------------------------------------------------------------------

struct demo_object
{
    mgpf_plugin_t base;   // filled by the manager through preproc()
    int           value = 42;
};

struct demo_helper
{
    static void* create_func(mgpf_obj_params* _params, mmint_t _stsize)
    {
        if (!_params || _stsize < (mmint_t)sizeof(mgpf_obj_params_t))
            return nullptr;

        auto* obj = new demo_object();
        obj->base.object = obj;

        // The plugin must fill its own header through the manager callback.
        MemeInteger_t ec = _params->preproc(&obj->base, sizeof(demo_object),
                                            (const MemeByte_t*)"demo.type", 9);
        if (ec) {
            delete obj;
            return nullptr;
        }
        return obj;
    }

    static MemeInteger_t destroy_func(void* _p)
    {
        delete static_cast<demo_object*>(_p);
        return 0;
    }
};

MemeInteger_t demo_exit()
{
    std::printf("plugin exit\n");
    return 0;
}

MemeInteger_t demo_plugin_init(const mgpf_init_params* _params, mmint_t _stsize,
                               mgpf_exit_func_ptr* _out)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);

    auto ec = reg.init();
    if (ec)
        return ec;

    // app_type is a pointer plus its length; it does not have to be NUL
    // terminated. "demo.type" is 9 bytes long.
    ec = reg.register_object<demo_helper>("demo.object",
                                          (const MemeByte_t*)"demo.type", 9);
    if (ec)
        return ec;

    *_out = demo_exit;
    return 0;
}

// ---------------------------------------------------------------------------
// Host side: a typed adapter and its factory.
// ---------------------------------------------------------------------------

struct demo_adapter : public mgpfpp::internal::iplugin
{
    MGPF_ADAPTERCLASS_MEMBER(demo_adapter, demo_object)

public:
    int value() const { return obj_->value; }
};

struct demo_factory : public mgpfpp::internal::object_adapter<demo_adapter, demo_object>
{
    memepp::string app_type() const override { return "demo.type"; }

    static demo_factory& instance()
    {
        static demo_factory factory;
        return factory;
    }
};

} // namespace

int main()
{
    // The manager relies on shared ownership (weak_from_this), so it must be
    // created through the factory.
    auto manager = mgpfpp::internal::manager::create();
    if (!manager) {
        std::printf("failed to create the manager\n");
        return 1;
    }

    if (manager->init_plugin("demo", demo_plugin_init) != 0) {
        std::printf("failed to initialize the plugin\n");
        return 1;
    }

    mgpfpp::internal::app_service_adapter services;
    auto [object, ec] = manager->create_object("demo.object", "demo", services,
                                               demo_factory::instance());
    if (ec != 0 || !object) {
        std::printf("failed to create the object, ec=%ld\n", (long)ec);
        return 1;
    }

    std::printf("object value = %d\n", object->value());

    // Releasing the object lets the plugin be unloaded.
    object.reset();

    if (manager->unload("demo") != 0) {
        std::printf("failed to unload the plugin\n");
        return 1;
    }

    std::printf("done\n");
    return 0;
}
