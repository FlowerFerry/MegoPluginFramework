/* Compile the public plugin API as C and exercise it from the C++ host. */
#include <mgpf/external/plugin.h>
#include <stdlib.h>

static const MemeByte_t app_type[] = "c.type";

static void* create_object(mgpf_obj_params_t* params, mmint_t size)
{
    const mgpf_app_services_t* app;
    mgpf_plugin_object_header_t* object;
    if (!params || size < (mmint_t)sizeof(*params) || !params->preproc)
        return NULL;
    app = params->app_services;
    if (!app || !app->invoke_service)
        return NULL;

    object = (mgpf_plugin_object_header_t*)calloc(1, sizeof(*object));
    if (!object)
        return NULL;
    if (params->preproc(object, sizeof(*object), app_type, sizeof(app_type) - 1) ||
        app->invoke_service(app->app, params->obj_id, params->id_slen, &object->object)) {
        free(object);
        return NULL;
    }
    return object;
}

static MemeInteger_t destroy_object(void* object)
{
    free(object);
    return 0;
}

static MemeInteger_t plugin_exit(void)
{
    return 0;
}

MemeInteger_t mgpf_init(const mgpf_init_params_t* params, mmint_t size, mgpf_exit_func_ptr* out)
{
    const mgpf_manage_services_t* host;
    mgpf_register_params_t reg = { app_type, sizeof(app_type) - 1, create_object, destroy_object };
    static const MemeByte_t id[] = "c.object";
    if (!params || size < (mmint_t)sizeof(*params) || !params->register_object || !out)
        return -1;
    host = params->manage_services;
    if (!host || host->version != MGPF_VER_NUMBER || !host->log_func || !host->invoke_service)
        return -1;
    host->log_func(NULL, mgpf_loglvl_info, (const MemeByte_t*)"ignored", 7);
    host->log_func(host->manage, mgpf_loglvl_info, (const MemeByte_t*)"ready!", 5);
    *out = plugin_exit;
    return params->register_object(host->manage, id, sizeof(id) - 1, &reg, sizeof(reg));
}
