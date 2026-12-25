# MemePluginFramework

A header-only C++17 plugin framework. The host creates one `manager`, loads
plugins into it (built in or from a shared library), and receives plugin
objects through typed C++ adapters.

## Features

- Plugin registration from a static initializer or from a shared library.
- Object factories with a compile-time contract (`Factory::instance()`).
- Pause / resume with reference counting; unloading waits until every object
  handed to the host has been released.
- Host callbacks for "object loaded" and "object uninstalled".
- Cross-platform: Windows, Linux (x86, x64, ARM), Android.

## Requirements

- CMake 3.14 or newer.
- A C++17 compiler (MSVC, GCC, Clang).
- Network access on the first configure: the build downloads MemeString
  (pinned revision) and utf-cpp. Catch2 v2.13.9 is vendored. A local
  `deps/MemeString` checkout can be used instead by opting in explicitly with
  `-DMGPF_USE_LOCAL_MEMESTRING=ON`.

## Build and test

The library itself is header-only. The only CMake entry point in this
repository is the unit test project:

```sh
cmake -B build -S unit_tests/unit_test -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

On Windows with Visual Studio:

```sh
cmake -B build -S unit_tests/unit_test -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The default configure always fetches the pinned MemeString revision, so the
verification environment is reproducible. To build against the sibling
working copy at `deps/MemeString` while developing both repositories, enable
the local dependency mode explicitly:

```sh
cmake -B build -S unit_tests/unit_test -DCMAKE_BUILD_TYPE=Release \
      -DMGPF_USE_LOCAL_MEMESTRING=ON
```

Both dependency modes keep the documented `ctest --test-dir build` command
limited to the framework's own `mgpf_*` tests. During framework development the
test executable can also be run on its own:

```sh
ctest --test-dir build -C Release -R '^mgpf_unittest$' --no-tests=error --output-on-failure
```

## Project layout

```
include/mgpf/external/     public C / plugin-author headers
include/mgpfpp/internal/   manager, object adapters (host side)
include/mgpfpp/external/   plugin_registrar (plugin side)
examples/manager/          minimal host example
unit_tests/unit_test/      CMake entry point and tests
```

## Host quick start

```cpp
#include <mgpfpp/internal/manager.h>
#include <mgpfpp/external/plugin_registrar.h>

// 1. The manager must be shared: it relies on weak_from_this().
auto manager = mgpfpp::internal::manager::create();

// 2. Register a built-in plugin (or use load_by_path for a DLL/SO).
manager->init_plugin("demo", demo_plugin_init);

// 3. Create a plugin object through a factory.
mgpfpp::internal::app_service_adapter services;
auto [object, ec] = manager->create_object(
    "demo.object", "demo", services, demo_factory::instance());

// 4. Releasing the object lets the plugin be paused or unloaded.
object.reset();
manager->unload("demo");
```

`examples/manager/main.cpp` is a complete, runnable version of this flow.

### Manager notes

- `unload(id)` returns `MGEC__BUSY` while the host still holds objects. Use
  `unload(id, timeout)` to wait, or release the objects first.
- `try_pause(id)` / `try_pause(id, timeout)` pause one plugin;
  `try_pause_idle()` pauses every idle plugin. A paused dynamic plugin is
  resumed by the next `create_object`, or explicitly with `resume(id)`.
- `manager::create()` is the only way to construct the manager. Stack
  instances are rejected at compile time.
- `create_object` requires a factory that exposes
  `static Factory& instance()` returning `Factory&`.
- `app_service_adapter` is non-copyable and non-movable: the embedded
  `mgpf_app_services` table stores a pointer to the adapter itself, so a copy
  would dispatch callbacks into the original. Pass adapters by reference and
  keep one adapter alive per service context.

## Writing a plugin

### Entry point

A plugin implements `mgpf_init` exactly once:

```cpp
#include <mgpf/external/plugin.h>
#include <mgpfpp/external/plugin_registrar.h>

static MemeInteger_t demo_exit()
{
    // called once when the plugin is paused or unloaded
    return 0;
}

MemeInteger_t demo_plugin_init(const mgpf_init_params* _params,
                               mmint_t _stsize, mgpf_exit_func_ptr* _out)
{
    mgpfpp::external::plugin_registrar reg(_params, _stsize);

    auto ec = reg.init();                    // reports build info
    if (ec) return ec;

    // demo_helper is defined under "Object registration" below.
    ec = reg.register_object<demo_helper>("demo.object",
                                          (const MemeByte_t*)"demo.type", 9);
    if (ec) return ec;

    *_out = demo_exit;
    return 0;
}
```

The exported symbol is declared in `mgpf/external/plugin.h`; no extra export
macro is required in the plugin project.

### Object registration

`register_object<Helper>(object_id, app_type, app_type_length)` is a template.
It does not take function pointers as arguments: it reads the two required
statics from `Helper` and stores them in the `mgpf_register_params` it passes
to the manager (`plugin_registrar.h`):

```cpp
rp.create_func  = Helper::create_func;
rp.destroy_func = Helper::destroy_func;
```

The helper therefore owns the plugin's real object factory:

```cpp
// The plugin's own object type. The manager requires its header at offset 0.
struct demo_object
{
    mgpf_plugin_t base;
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

        // The manager fills the object header through the preproc callback.
        // Pass the same app_type string that was used at registration.
        if (_params->preproc(&obj->base, sizeof(demo_object),
                             (const MemeByte_t*)"demo.type", 9) != 0) {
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
```

The host connects to objects through `object_adapter<Adapter, Object>`; the
adapter's `app_type()` must match the string passed at registration.

The adapter uniquely owns the adapted object: `MGPF_ADAPTERCLASS_MEMBER` deletes
its copy and move operations, because duplicating an adapter would invoke the
object's `destroy_func` more than once. Share ownership of the adapter through a
pointer or `std::shared_ptr` instead of copying the adapter itself.

### app_type rules

`app_type` is a byte string plus an explicit length:

- a negative length means "NUL-terminated";
- a length of zero, or a null pointer, is rejected at registration;
- embedded NUL bytes are preserved and compared byte for byte.

Do not pass a NUL-terminated literal without its length unless the type really
is NUL-terminated.

### Lifecycle rules

- `exit` is called exactly once per teardown (unload or pause). Make it safe to
  run after a partially initialized `mgpf_init`.
- Throwing from `exit` is caught by the framework; the plugin is still
  considered paused.
- Object `destroy_func` is invoked exactly once, including when object
  creation is rejected or the adapter throws. Do not free the object yourself.
- Exceptions thrown by `mgpf_init`, the object `create_func` / `destroy_func`
  or the `exit` callback are caught by the framework, but their text cannot be
  inspected across the DLL boundary: the log only reports that the callback
  threw. A plugin that wants to report details should catch its own exceptions
  and send them through `log_func`.
- Host-registered callbacks are isolated per callback: `std::exception` is
  logged with `what()`, and any other exception is logged as an unknown
  exception. A throwing loaded/uninstall callback never skips the remaining
  callbacks or the plugin's final lifecycle transition (a throwing loaded
  callback still ends with the plugin in `loaded`).
- Registration and object creation may be called from different threads; the
  manager serializes them internally.

`create_object`, `resume`, `try_pause` and `unload` observe a per-plugin
lifecycle state:

| State | `create_object` | `resume` | `unload` |
| --- | --- | --- | --- |
| `loading` | rejected | `MGEC__BUSY` | `MGEC__BUSY` |
| `loaded` | allowed | 0 (already loaded) | allowed |
| `pausing` | rejected | `MGEC__BUSY` | `MGEC__BUSY` |
| `paused` | triggers `resume` | allowed | allowed |
| `unloading` | rejected | `MGEC__BUSY` | `MGEC__BUSY` |

The `exit` callback runs with the manager lock released while the state is
`pausing` or `unloading`. `unloading` is kept until every cleanup step,
including the uninstall callbacks, has finished: a re-entrant `unload` from an
uninstall callback reports `MGEC__BUSY` and the notifications are delivered
once. A `paused` plugin keeps its registration and reloads on `resume` or on
the next `create_object`.

`init_plugin` is first-time registration only: repeating an id that is already
registered returns `MGEC__EXIST` and leaves the existing plugin untouched (use
`resume` or `create_object` for a paused plugin). If a first initialization
fails after registering objects, the registration is rolled back without
uninstall notifications because those objects were never published.

`resume` runs in the `loading` state: the new instance and any object
registrations are not visible to other threads (`create_object` is rejected and
`foreach_all_object_parameter` skips loading plugins) until initialization
completes. If resume initialization fails, the plugin returns to `paused` with
its previous object parameters and loading path preserved, so a later `resume`
can retry.

Every initialization builds a fresh object registration set. Registering the
same object id twice inside one initialization returns `MGEC__EXIST` and keeps
the first registration. A successful resume replaces the previous set: objects
the resumed plugin no longer registers are removed from enumeration, loaded and
uninstall notifications, and object creation, while re-registered ids always
store the latest application type.

Unloading a `paused` plugin still delivers one uninstall notification per
registered object, releases the object parameters, and does not call `exit`
again. Object-parameter cleanup does not depend on whether an uninstall
subscriber is registered for the application type.

`foreach_all_object_parameter` snapshots the published (plugin, object) pairs
under the lock and invokes the callback with the lock released, so callbacks
may re-enter the manager. The callback receives read-only views
(`const_plugin_param_ptr` / `const_object_param_ptr`, i.e.
`std::shared_ptr<const T>`); `plugin_parameter::objects_` stores const
object-parameter pointers as well, so neither the plugin parameter nor nested
objects can be mutated through the enumeration result. The snapshot keeps an
entry alive if the callback unloads its plugin, but such an entry is a stale
view.

The plugin initialization function must return `0` for success; any non-zero
result (negative or positive) is a failure. `init_plugin`, `load_by_path` and
`resume` preserve and return the original code, roll the registration back
first-time or to `paused` on resume, and only `0` enters the success path.

## Version macros

Defined in `mgpf/external/plugin.h`:

| Macro | Value | Meaning |
| --- | --- | --- |
| `MGPF_VER_MAJOR` | `0` | major version number |
| `MGPF_VER_MINOR` | `1` | minor version number |
| `MGPF_VER_PATCH` | `0` | patch version number |
| `MGPF_VER_NUMBER` | `100000` | packed `(major << 16) | (minor << 8) | patch` |
| `MGPF_VER_STRING` | `"0.1.0"` | human-readable version |

`MEGO__MAKE_VERSION_NUMBER`, `MEGO__GET_VERSION_MAJOR`,
`MEGO__GET_VERSION_MINOR` and `MEGO__GET_VERSION_PATCH` are available for
comparisons.

## Platform support

Continuous integration covers:

| Platform | Toolchain | Architectures |
| --- | --- | --- |
| Windows | MSVC | x64, x86 |
| Linux | GCC | x64, x86, aarch64, armv7 |
| Android | NDK | arm64-v8a, armeabi-v7a |

macOS is not part of the CI matrix. `dynamic_library` has a `dylib` branch, but
it is not exercised here.

## Dependencies

- [MemeString](https://github.com/FlowerFerry/MemeString) - strings,
  `string_view`, error codes, scope utilities, dynamic library loader. The
  build fetches a pinned revision unless a local `deps/MemeString` working
  copy is present.
- [utf-cpp](https://github.com/ww898/utf-cpp) v2.2.4 - UTF conversion used by
  the error message formatter.
- [Catch2](https://github.com/catchorg/Catch2) v2.13.9 - tests only.