#pragma once

#include <mgpf/external/plugin.h>

struct plugin_object_header
{
    mgpf_plugin_t base;
    int payload = 7;
};

// Owned by the test library. The host resets the controls before each case
// and changes them only when no callback is in flight.
struct plugin_controls
{
    int exit_calls = 0;
    int exit_result = 0;
    bool throw_exit = false;
    bool fail_before_registration = false;
    bool skip_second_object = false;
    bool change_type = false;
    bool report_init = false;
    int init_result = 0;
    void (*on_exit)(void*) = nullptr;
    void* context = nullptr;
};
