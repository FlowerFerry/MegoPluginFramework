
#ifndef MGPFPP_INTERNAL_MANAGER_H_INCLUDED
#define MGPFPP_INTERNAL_MANAGER_H_INCLUDED

#include <mgpf/external/plugin.h>
#include "object_adapter.h"
#include "ref_counter.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>

#include <tuple>
#include <mutex>
#include <chrono>
#include <memory>
#include <thread>
#include <unordered_map>
#include <functional>
#include <utility>
#include <vector>

#include <meme/string_fwd.h>
#include <mego/predef/symbol/likely.h>
#include <mego/err/ec.h>
#include <mego/util/std/stddef.h>
#include <megopp/os/dynamic_library.h>
#include <megopp/util/scope_cleanup.h>
#include <memepp/string.hpp>
#include <memepp/string_view.hpp>
#include <memepp/convert/std/string.hpp>
#include <memepp/convert/common.hpp>
#include <memepp/hash/std_hash.hpp>
#include <megopp/util/template_random.h>

namespace mgpfpp {
namespace internal {

	namespace mm = memepp;
	namespace mg = megopp;

	//! @brief Builds a view over an application type given as pointer plus length.
	//! A negative length means the bytes are NUL terminated; a zero length is
	//! kept as an empty view and is rejected by the object registration path.
	inline mm::string_view __app_type_view(const MemeByte_t* _app_type, mmint_t _app_type_slen)
	{
		if (!_app_type)
			return mm::string_view();

		if (_app_type_slen >= 0)
			return mm_view(_app_type, size_t(_app_type_slen));

		return mm_view(_app_type, std::strlen(reinterpret_cast<const char*>(_app_type)));
	}

	inline MemeInteger_t default_plugin_fill_func(
                mgpf_plugin_t* _object, mmint_t _struct_size, const MemeByte_t* _app_type, mmint_t _app_type_slen)
	{
		if (MEGO_SYMBOL__UNLIKELY(!_object || _struct_size <= 0 ||
			static_cast<mmint_t>(sizeof(mgpf_plugin_t)) > _struct_size))
			return (MGEC__INVAL);

		auto app_type = __app_type_view(_app_type, _app_type_slen);

		_object->__v0 = mg::util::template_random<mg::util::template_seed(__DATE__)>::value;
		_object->__v1 = uint32_t(std::hash<mm::string_view>()(app_type));
		_object->__v2 = uint32_t(app_type.size());
		_object->__v3 = 0;
		return 0;
	}

	inline MemeInteger_t default_plugin_valid_func(
                mgpf_plugin_t* _object, const MemeByte_t* _app_type, mmint_t _app_type_slen)
	{
		if (!_object)
			return -1;

		auto app_type = __app_type_view(_app_type, _app_type_slen);

		if (_object->__v0 != mg::util::template_random<mg::util::template_seed(__DATE__)>::value)
			return -1;
		if (_object->__v1 != uint32_t(std::hash<mm::string_view>()(app_type)))
			return -1;
		if (_object->__v2 != uint32_t(app_type.size()))
			return -1;
		if (_object->__v3 != 0)
			return -1;
		return 0;
	}

	typedef MemeInteger_t plugin_valid_func_t(
                mgpf_plugin_t* _object, const MemeByte_t* _app_type, mmint_t _app_type_slen);
	typedef plugin_valid_func_t* plugin_valid_func_ptr;

	struct app_service_adapter
	{
		app_service_adapter() 
		{
			memset(&application_services_, 0, sizeof(application_services_));
			application_services_.app = reinterpret_cast<mgpf_app_ptr>(this);
			application_services_.log_func = __provide_log_callback;
			application_services_.invoke_service = __provide_invoke_callback;
		}

		virtual ~app_service_adapter() {}

		// The service table embeds a raw pointer to this adapter; copying it
		// would leave the copy's callbacks dispatching into the original.
		// A copy would also not be a distinct service context. Adapters are
		// passed by reference and never need value semantics.
		app_service_adapter(const app_service_adapter&) = delete;
		app_service_adapter& operator=(const app_service_adapter&) = delete;
		app_service_adapter(app_service_adapter&&) = delete;
		app_service_adapter& operator=(app_service_adapter&&) = delete;

		inline mgpf_app_version_t version() const
		{
			return application_services_.version;
		}

		inline void version(mgpf_app_version_t _version)
		{
			application_services_.version = _version;
		}

		inline mgpf_app_services& application_services()
		{
			return application_services_;
		}

	private:
#ifdef MGPF_ENABLE_TEST_ACCESS
		friend struct manager_test_access;
#endif

		inline void __provide_log(mgpf_loglvl_e, const mm::string_view&);
		inline MemeInteger_t __provide_invoke(const mm::string_view& _name, void *  _param);

		inline static void __provide_log_callback(
			mgpf_app_ptr, mgpf_loglvl_e, const uint8_t* _msg, mmint_t _msglen
		);
		inline static MemeInteger_t __provide_invoke_callback(
			mgpf_app_ptr, const uint8_t * _service_name, mmint_t _namelen, void * _service_params
		);

		std::function<void(mgpf_loglvl_e, const mm::string_view&)> log_fn_;
		std::function<void(const mm::string_view& _name, void* _param)> invoke_fn_;
		mgpf_app_services application_services_;
	};

	inline void app_service_adapter::__provide_log(mgpf_loglvl_e _lvl, const mm::string_view & _msg)
	{
		try {
			if (log_fn_)
				log_fn_(_lvl, _msg);
		}
		catch (...) {
			// The log handler itself threw: there is nowhere left to report it.
		}
	}

	inline MemeInteger_t app_service_adapter::__provide_invoke(const mm::string_view & _name, void * _param)
	{
		// The handler hook is reserved for a future version. Until it is wired,
		// report "invalid" instead of pretending the call succeeded.
		if (!invoke_fn_)
			return (MGEC__INVAL);

		mm::string msg;
		try {
			invoke_fn_(_name, _param);
			return 0;
		}
		catch (std::exception& ex) {
			msg = ex.what();
		}
		if (msg.size()) {
			__provide_log(mgpf_loglvl_error,
				mm::c_format(256, "(throw exception: %s)", msg.data()));
			return -1;
		}
		return 0;
	}

	inline void app_service_adapter::__provide_log_callback(
		mgpf_app_ptr _app, mgpf_loglvl_e _lvl, const uint8_t * _msg, mmint_t _msglen)
	{
		if (!_app)
			return;

		auto app = reinterpret_cast<app_service_adapter*>(_app);
		app->__provide_log(_lvl, mm_view(_msg, _msglen));
	}

	inline MemeInteger_t app_service_adapter::__provide_invoke_callback(
		mgpf_app_ptr _app, const uint8_t * _service_name, mmint_t _namelen, void * _service_params)
	{
		if (!_app || !_service_name)
			return (MGEC__INVAL);

		auto app = reinterpret_cast<app_service_adapter*>(_app);
		return app->__provide_invoke(mm_view(_service_name, _namelen), _service_params);
	}

	class manager;
	struct mgpf_manage_t
	{
		mgpf_manage_t()
		    : this_(nullptr)
		{}
		
		manager* this_;
		mm::string plugin_id_;
	};

	struct object_parameter
	{
		inline constexpr const mm::string& id() const noexcept { return id_; }
		
        std::shared_ptr<object_parameter> copy() const
        {
            auto p = std::make_shared<object_parameter>();
            p->id_       = id_;
            p->app_type_ = app_type_;
            return p;
        }

		mm::string id_;
		mm::string app_type_;
	};
    typedef std::shared_ptr<object_parameter> object_param_ptr;
    //! @brief Read-only view handed to enumeration callbacks. The pointee is
    //!        shared with the manager, so the view keeps it alive without
    //!        allowing the callback to change manager state.
    typedef std::shared_ptr<const object_parameter> const_object_param_ptr;

	struct __object_instance
	{
		__object_instance(const mm::string& id, const mgpf_register_params_t& params)
			: id_(id), cfunc_(params.create_func), dfunc_(params.destroy_func) {}

		mm::string id_;
		mgpf_create_func_ptr cfunc_;
		mgpf_destroy_func_ptr dfunc_;
	};

	enum class plugin_status_t
	{
		unknown,
		loading,
		loaded,
		pausing,
		paused,
		unloading,
		unloaded
	};

	struct plugin_parameter
	{
		typedef mm::string_view object_id_view_t;
		// Stored as const pointers: object parameters are filled before they
		// are inserted and never mutated afterwards. Const pointers keep
		// nested lookups read-only for enumeration callbacks too.
		typedef std::unordered_map<object_id_view_t, const_object_param_ptr> objects_t;

        plugin_parameter() 
		    : version_(MGPF_VER_NUMBER)
			, ifacelang_(mgpf_ifacelang_C)
			, status_(plugin_status_t::unloaded)
        {}

		inline constexpr const mm::string& id() const noexcept { return id_; }
		
		std::shared_ptr<plugin_parameter> copy() const
		{
            auto p = std::make_shared<plugin_parameter>();
            *p = *this;
            return p;
		}

		mm::string id_;
		mm::string path_;
		mm::string builddate_;
		mm::string buildtime_;
		mgpf_version_t version_;
		mgpf_ifacelang_e ifacelang_;

        objects_t objects_;

		plugin_status_t status_;
	};
    typedef std::shared_ptr<plugin_parameter> plugin_param_ptr;
    //! @brief Read-only view of a plugin parameter for enumeration callbacks.
    typedef std::shared_ptr<const plugin_parameter> const_plugin_param_ptr;

	struct __plugin_instance
	{
		// All published copies of this registration share the same immutable
		// object parameters. Use their identity only within this instance.
		// The number is never converted back to a pointer: adapters may keep
		// this table alive after the metadata has been destroyed.
		static std::uintptr_t key(const object_parameter& parameter) noexcept
		{
			return reinterpret_cast<std::uintptr_t>(&parameter);
		}
		using objects_t = std::unordered_map<std::uintptr_t, __object_instance>;
		
		// New pins and the idle check run under the manager mutex. Only
		// releases can race with that check, and they can only lower the
		// count. Keep the release after the plugin callback has returned.
		void release_object() noexcept
		{
			auto count = active_objects_.load();
			// Preserve the old counter's lower bound even on an extra release.
			while (count != 0 && !active_objects_.compare_exchange_weak(count, count - 1)) {
				// A concurrent change refreshed count. Retry with that value.
			}
		}

		~__plugin_instance() 
		{
			if (exit_func_)
			{
				try {
					exit_func_();
				}
				catch (...) {
				}
			}
		}

		mm::string id_;
		std::atomic<std::size_t> active_objects_{0};
		std::shared_ptr<mg::os::dynamic_library> dylib_;
		mgpf_exit_func_ptr exit_func_ = nullptr;
		// All adapters for this instance use the same diagnostics sink.
		// Keep one non-owning reference, never a strong cycle to the host.
		std::weak_ptr<manager> owner_;

		// Entries are inserted during loading only and stay in place until
		// this instance is destroyed, before its module is released.
		objects_t objects_;
	};
    typedef std::shared_ptr<__plugin_instance> __plugin_instance_ptr;

	struct __user_handle
	{	
		typedef std::function<void(const mm::string_view& _plugin_id, 
			const mm::string_view& _object_id)> uninstall_callback;
		typedef uninstall_callback objloaded_callback;

		std::unordered_map<mm::string_view, objloaded_callback> objloaded_callbacks_;
		std::unordered_map<mm::string_view, uninstall_callback> uninstall_callbacks_;
	};
	using __user_handle_ptr = std::shared_ptr<__user_handle>;
	
	class manager : public std::enable_shared_from_this<manager>
	{
	public:
		typedef MemeInteger_t integer_t;
		typedef MemeInteger_t errno_t;
        typedef mm::string plugin_id_t;
        typedef mm::string object_id_t;
        typedef mm::string_view plugin_id_view_t;
        typedef mm::string_view object_id_view_t;
		
		typedef std::function<void(mgpf_loglvl_e, const mm::string_view&)> log_callback;
		typedef std::function<void(const mm::string_view& _plugin_id, 
			const mm::string_view& _object_id)> uninstall_callback;
		typedef uninstall_callback objloaded_callback;

		typedef std::unordered_map<plugin_id_view_t, plugin_param_ptr > plugin_params_t;

		typedef std::unordered_map<mm::string_view, __user_handle_ptr> user_handles_t;

		typedef std::unordered_map<plugin_id_view_t,
			__plugin_instance_ptr > plugin_instances_t;

		//! @brief Create a shared manager. Initialization rollback and
		//! deferred diagnostics use weak references to this owner.
		static std::shared_ptr<manager> create();

		inline void set_log_callback(log_callback _fn);
		
		errno_t init_plugin (const mm::string & _plugin_id, mgpf_init_func_ptr _func);
		errno_t load_by_path(const mm::string & _plugin_id, const mm::string & _path);
		errno_t unload(plugin_id_view_t);
		//! @brief Unloads the plugin, retrying while it is busy until the
		//! timeout elapses. A zero timeout behaves like unload(id).
		errno_t unload(plugin_id_view_t, std::chrono::milliseconds _timeout);

        errno_t resume(plugin_id_view_t);
		errno_t try_pause_idle();
		errno_t try_pause(plugin_id_view_t);
		//! @brief Pauses the plugin, retrying while it is busy until the
		//! timeout elapses. A zero timeout behaves like try_pause(id).
		errno_t try_pause(plugin_id_view_t, std::chrono::milliseconds _timeout);
		

		inline void register_uninstall_callback(mm::string_view, mm::string_view, uninstall_callback _fn);
		inline void register_objloaded_callback(mm::string_view, mm::string_view, objloaded_callback _fn);

		errno_t create_object_ptr(
			const mm::string_view & _object_id,
			const mm::string_view & _plugin_id,
			app_service_adapter & _app_service,
			iobject_adapter & _adapter,
			iplugin* & _object
		);
		
		template<typename __object_factory>
		std::tuple<std::shared_ptr<typename __object_factory::derive_adapter_t>, errno_t>
			create_object(
				const mm::string_view& _object_id,
				const mm::string_view& _plugin_id,
				app_service_adapter& _app_service,
				__object_factory& _factory);

        template<
			typename __object_factory, 
			typename __function, 
            bool __is_return_bool = 
                std::is_same<bool, 
			        typename std::result_of<__function(
						const const_plugin_param_ptr&,
						const const_object_param_ptr&)>::type>::value
		>
        inline void foreach_all_object_parameter(
			__object_factory& _factory,
			__function&& _fn) const;

	private:
#ifdef MGPF_ENABLE_TEST_ACCESS
		friend struct manager_test_access;
#endif

		//! @brief Use manager::create() so weak_from_this() has an owner.
		manager();

		static integer_t __destroy_object(void* object, mgpf_destroy_func_ptr destroy,
			const __plugin_instance_ptr& plugin,
			const mm::string& plugin_id, const mm::string& object_id);

		inline errno_t __remove_plugin(const mm::string_view& _plugin_id);

		//! @brief Publish a new plugin status under mtx_ (copy-on-write).
		//! @pre The caller owns mtx_.
		static plugin_param_ptr __set_plugin_status_locked(plugin_param_ptr& slot,
			plugin_status_t _status);

		//! @brief Roll back the bookkeeping of a failed initialization. Runs
		//!        its exit callback (when already captured) but never fires
		//!        uninstall notifications: the plugin never reached loaded, so
		//!        its objects were never published.
		//!        With _restore_objects (resume failure) the plugin parameters
		//!        return to the paused state with the pre-attempt object
		//!        snapshot and the loading path kept; otherwise the whole
		//!        registration is dropped.
		inline void __abort_plugin(const mm::string_view& _plugin_id,
			plugin_parameter::objects_t* _restore_objects);

		//! @brief Notify the uninstall callbacks of every object parameter.
		//!        mtx_ is not held across callbacks.
		inline void __notify_uninstall(const mm::string_view& _plugin_id,
			const plugin_parameter::objects_t& _objects);

		//! @brief Run the plugin initialization protocol for a plugin whose
		//!        parameter entry is already in the loading state.
		//!        Only resume supplies an empty table for rollback. It lives
		//!        until this call returns, including any cleanup on failure.
		//! @pre mtx_ is not held; the caller owns the loading state so no other
		//!      lifecycle operation can enter for this plugin.
		inline errno_t __initialize_plugin(const mm::string& _plugin_id,
			mgpf_init_func_ptr _func, plugin_parameter::objects_t* _restore_objects);

        // The caller owns the loading state and the empty rollback table.
        errno_t __resume_claimed(const plugin_param_ptr& params,
            plugin_parameter::objects_t& restore_objects);

		//! @brief Tear down one instance: run its exit callback, drop its
		//!        objects and the instance itself, then finish a pause or
		//!        keep the unloading gate closed for notifications.
		//!        The in-progress status (pausing/unloading) is published
		//!        before the exit callback runs, so concurrent create, resume,
		//!        pause and unload calls observe it.
		//! @pre _locker owns mtx_; _inst is the entry stored in plugin_insts_
		//!      under _id and slot is its loaded entry in plugin_params_.
		//! @return true when the instance was idle and has been torn down. The
		//!         lock is never held when this function returns.
		inline bool __teardown_instance(std::unique_lock<std::mutex>& _locker,
			const mm::string_view& _id, const __plugin_instance_ptr& _inst,
			plugin_param_ptr& slot, plugin_status_t _final_status);

		struct object_selection
		{
			const_plugin_param_ptr version;
			const object_parameter* parameter = nullptr; // owned by version
		};

		// Pin a loaded instance and the matching immutable object metadata.
		// When a factory changes the selection, transfer the existing pin.
		errno_t __pin_object(const plugin_id_view_t& plugin_id, const object_id_view_t& object_id,
			__plugin_instance_ptr& plugin, object_selection& selected);

		template<typename... Args>
		void __logf(mgpf_loglvl_e level, const char* format, Args... args)
		{
			__log(level, mm::c_format(256, format, args...));
		}

		void __warn_ids(const char* format, const mm::string_view& first,
			const mm::string_view& second)
		{
			__logf(mgpf_loglvl_warning, format,
				first.to_string().data(), second.to_string().data());
		}

		inline void __log(mgpf_loglvl_e, const mm::string_view&);
		
		inline void __provide_log(
			const mm::string_view& _plugin_id, mgpf_loglvl_e, const mm::string_view&);
		inline integer_t __provide_invoke(
			const mm::string_view& _plugin_id, const mm::string_view& _service_name, void * _service_params
		);
		inline integer_t __provide_register_plugin_info(
			const mm::string_view& _plugin_id, const mgpf_build_info_t *, mmint_t _struct_size
		);
		inline integer_t __provide_register_object(
			const mm::string_view& _plugin_id, const mm::string_view& _object_id,
			const mgpf_register_params * _params, mmint_t _struct_size
		);

		inline static void __provide_log_callback(
                        mgpf_manage_ptr, mgpf_loglvl_e, const uint8_t* _msg, mmint_t _msglen
		);
		inline static integer_t __provide_invoke_callback(
			mgpf_manage_ptr, const uint8_t * _service_name, mmint_t _namelen, void * _service_params
		);
		inline static integer_t __provide_register_object_callback(
                        mgpf_manage_ptr, const uint8_t * _object_id, mmint_t _id_strlen,
                        const mgpf_register_params * _params, mmint_t _struct_size
		);
		inline static integer_t __provide_register_plugin_info_callback(
                        mgpf_manage_ptr, const mgpf_build_info_t *, mmint_t _struct_size
		);

		mm::string init_func_name_;
		mgpf_obj_preproc_func_ptr plugin_fill_fn_;
		plugin_valid_func_ptr plugin_valid_fn_;
		log_callback log_fn_;
		// Protects log_fn_ only. Never held while the callback runs, so a log
		// handler may call back into the manager.
		std::mutex log_mtx_;

		mutable std::mutex mtx_;
		plugin_params_t plugin_params_;
		plugin_instances_t plugin_insts_;

		user_handles_t user_handles_;
	};

	inline manager::manager():
		init_func_name_("mgpf_init"),
		plugin_fill_fn_ (default_plugin_fill_func),
		plugin_valid_fn_(default_plugin_valid_func)
	{
	}

	inline std::shared_ptr<manager> manager::create()
	{
		return std::shared_ptr<manager>(new manager());
	}

	inline void manager::set_log_callback(log_callback _fn)
	{
		std::lock_guard<std::mutex> lock(log_mtx_);
		log_fn_.swap(_fn);
	}

	inline manager::errno_t manager::init_plugin(const mm::string & _plugin_id, mgpf_init_func_ptr _func)
	{
		// Public init_plugin is first-time static registration only. While the
		// entry is loading, create/pause/unload treat the plugin as not yet
		// available or busy. An id that is already registered (loaded, paused
		// or unloading) is rejected without touching the existing plugin;
		// resuming a paused plugin goes through resume()/create_object().
		plugin_param_ptr reservation;
		{
			std::lock_guard<std::mutex> lock(mtx_);
			if (plugin_params_.find(_plugin_id) != plugin_params_.end())
				return (MGEC__EXIST);

			reservation = std::make_shared<plugin_parameter>();
			reservation->status_ = plugin_status_t::loading;
			reservation->id_ = _plugin_id;
			plugin_params_.emplace(_plugin_id.to_large(), reservation);
		}
		return __initialize_plugin(reservation->id_, _func, nullptr);
	}

	inline manager::errno_t manager::__initialize_plugin(const mm::string & _plugin_id,
		mgpf_init_func_ptr _func, plugin_parameter::objects_t* _restore_objects)
	{
		// The caller pins the reservation or instance owning this ID.
		// Cover even a failed copy into the callback context with rollback.
		auto errorCleanup = mg::util::scope_cleanup__create(
			[w = weak_from_this(), &_plugin_id, _restore_objects] {
				// Do not touch this if the manager was released by a callback.
				if (auto self = w.lock())
					self->__abort_plugin(_plugin_id, _restore_objects);
			});
		
		do {
			std::unique_lock<std::mutex> locker(mtx_);
			if (_restore_objects) {
				// Resume has already detached this loading version from the
				// published paused version. Save its table without copying it.
				auto pit = plugin_params_.find(_plugin_id);
				if (pit != plugin_params_.end())
					_restore_objects->swap(pit->second->objects_);
			}
			if (plugin_insts_.find(_plugin_id) == plugin_insts_.end()) {
				// Static registration.
				auto pi = std::make_shared<__plugin_instance>();
				pi->id_ = _plugin_id;
				plugin_insts_.emplace(pi->id_, pi);
			}
		} while (0);

		mgpf_manage_t provide_manage_object;
		provide_manage_object.this_ = this;
		provide_manage_object.plugin_id_ = _plugin_id;

		mgpf_manage_services_t provide_manage_services;
		mgpf_init_params_t provide_init_params;

		provide_manage_services.manage = reinterpret_cast<mgpf_manage_ptr>(&provide_manage_object);
		provide_manage_services.version = MGPF_VER_NUMBER;
		provide_manage_services.log_func = __provide_log_callback;
		provide_manage_services.invoke_service = __provide_invoke_callback;

		provide_init_params.manage_services = &provide_manage_services;
		provide_init_params.register_object = __provide_register_object_callback;
		provide_init_params.register_plugin_info = __provide_register_plugin_info_callback;

		mgpf_exit_func_ptr efunc = NULL;
		MemeInteger_t ret = 0;
		try {
			ret = _func(&provide_init_params, sizeof(provide_init_params), &efunc);
		}
		catch (...) {
			__logf(mgpf_loglvl_error,
				"plugin initialization function throws an unknown exception and plugin id(%s)", _plugin_id.data());
			return -1;
		}
		if (ret != 0) {
			__logf(mgpf_loglvl_error,
				"plugin initialization function failed and plugin id(%s), errcode(%d)", _plugin_id.data(), int(ret));
			return ret;
		}
		if (!efunc) {
			__logf(mgpf_loglvl_error,
				"the plugin initialization process did not find the exit function and plugin id(%s)", _plugin_id.data());
			return -1;
		}
		
		const_plugin_param_ptr notifications;
		plugin_param_ptr publishing;
		do {
			std::unique_lock<std::mutex> locker(mtx_);
			auto piit = plugin_insts_.find(_plugin_id);
			if (piit == plugin_insts_.end()) {
                locker.unlock();
                __logf(mgpf_loglvl_error,
                    "the plugin initialization process did not find the plugin instance and plugin id(%s)", _plugin_id.data());
                return -1;
			}
			piit->second->exit_func_ = efunc;
			piit->second->owner_ = weak_from_this();

            auto ppit = plugin_params_.find(_plugin_id);
            if (ppit == plugin_params_.end()) {
                locker.unlock();
                __logf(mgpf_loglvl_error,
                    "the plugin initialization process did not find the plugin parameter and plugin id(%s)", _plugin_id.data());
                return -1;
            }

			if (!ppit->second->objects_.empty()) {
				// Build the published table just once, with its final size.
				// Keep the staging version for stable notification iterators
				// even if a callback registers another object while loading.
				notifications = ppit->second;
				publishing = notifications->copy();
				ppit->second = publishing;
				// No subscriber can observe a partial notification pass. Commit
				// under the same lock as the empty-table check.
				if (user_handles_.empty()) {
					publishing->status_ = plugin_status_t::loaded;
					errorCleanup.cancel();
					return 0;
				}
				break;
			}
			
			locker.unlock();
			__logf(mgpf_loglvl_warning,
				"The plugin(%s) has not successfully registered any objects", _plugin_id.data());
			return (MGEC__CANCELED);
		} while (0);
		// Host loaded notifications run while the plugin is still `loading`:
		// re-entrant create/unload see the closing gate. Callback failures
		// are isolated. If reporting one fails, the guard still rolls back.
		for (const auto& entry : notifications->objects_) {
			__user_handle_ptr uh;
			do {
				std::unique_lock<std::mutex> locker(mtx_);
				auto hit = user_handles_.find(entry.second->app_type_);
				if (hit == user_handles_.end())
					continue;
				uh = hit->second;
			} while (0);

			if (!uh)
				continue;

			for (auto& cb_it : uh->objloaded_callbacks_) {
				try {
					if (cb_it.second)
						cb_it.second(_plugin_id, entry.first);
				}
				catch (std::exception & ex) {
					__logf(mgpf_loglvl_warning,
						"Throw an exception when executing a loaded callback. desc(%s), callback name(%s)",
						ex.what(), cb_it.second.target_type().name());
				}
				catch (...) {
					__logf(mgpf_loglvl_warning,
						"Throw an unknown exception when executing a loaded callback. callback name(%s)",
						cb_it.second.target_type().name());
				}
			}
			
		}

		{
			std::lock_guard<std::mutex> locker(mtx_);
			auto pit = plugin_params_.find(_plugin_id);
			if (pit != plugin_params_.end() && pit->second == publishing &&
				pit->second->status_ == plugin_status_t::loading)
				pit->second->status_ = plugin_status_t::loaded;
		}
		errorCleanup.cancel();
		return 0;
	}

	inline manager::errno_t manager::load_by_path(const mm::string & _plugin_id, const mm::string & _path)
	{
		// Reserve the plugin id atomically: the loading entry blocks
		// create/pause/unload/resume while the module is being loaded.
		plugin_param_ptr reservation;
		{
			std::lock_guard<std::mutex> lock(mtx_);
			auto it = plugin_params_.find(_plugin_id);
			if (it != plugin_params_.end()) {
				__logf(mgpf_loglvl_warning,
					"Register the same ID(%s) repeatedly", _plugin_id.data());
				return (MGEC__EXIST);
			}

			reservation = std::make_shared<plugin_parameter>();
			reservation->status_ = plugin_status_t::loading;
			reservation->id_ = _plugin_id;
			reservation->path_ = _path;
			plugin_params_.emplace(_plugin_id.to_large(), reservation);
		}

		auto reserveCleanup = mg::util::scope_cleanup__create([&] {
			// Drop only the reservation made above: a successful init publishes
			// loaded, and a failed init already removed the entry itself.
			std::lock_guard<std::mutex> lock(mtx_);
			auto it = plugin_params_.find(reservation->id_);
			if (it != plugin_params_.end() && it->second == reservation &&
				it->second->status_ == plugin_status_t::loading)
				plugin_params_.erase(it);
		});

		mm::string err;
		auto dylib = mg::os::dynamic_library::load(_path, err, true);
		if (!dylib) {
			__logf(mgpf_loglvl_error,
				"Load dynamic library failed, msg(%s), file path(%s)",
				err.data(), _path.data());
			return -1;
		}

		auto func = (dylib->get_symbol<mgpf_init_func_t>(init_func_name_.data()));
		if (!func) {
			__logf(mgpf_loglvl_error,
				"Dynamic library without the necessary initialization function 'plugin initialize'"
				"file(%s)", _path.data());
			return -1;
		}

		auto pi = std::make_shared<__plugin_instance>();
		pi->id_    = reservation->id_;
		pi->dylib_ = dylib;
		{
			std::lock_guard<std::mutex> lock(mtx_);
			if (!plugin_insts_.emplace(pi->id_, pi).second)
				return (MGEC__EXIST);
		}

		auto pluginInstCleanup = mg::util::scope_cleanup__create([&] {
			// Remove only the instance created here.
			std::lock_guard<std::mutex> lock(mtx_);
			auto inst_it = plugin_insts_.find(pi->id_);
			if (inst_it != plugin_insts_.end() && inst_it->second == pi)
				plugin_insts_.erase(inst_it);
		});

		auto ret = __initialize_plugin(pi->id_, func, nullptr);
		if (ret != 0) {
			__logf(mgpf_loglvl_error,
				"Initialize plugin error. file(%s)", _path.data());
			return ret;
		}

		pluginInstCleanup.cancel();
		reserveCleanup.cancel();
		return 0;
	}
	
	inline manager::errno_t manager::unload(plugin_id_view_t _id)
	{
        // A busy plugin is not an error: report it and let the host decide when
        // to retry. Retrying here would run the uninstall callbacks again.
        return __remove_plugin(_id);
	}

	inline manager::errno_t manager::unload(plugin_id_view_t _id, std::chrono::milliseconds _timeout)
	{
        const auto deadline = std::chrono::steady_clock::now() + _timeout;
        for (;;)
        {
            auto ec = __remove_plugin(_id);
            if (ec != (MGEC__BUSY))
                return ec;

            if (std::chrono::steady_clock::now() >= deadline)
                return ec;

            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
	}
	
	inline manager::errno_t manager::resume(plugin_id_view_t _id)
	{
        std::unique_lock<std::mutex> locker(mtx_);
        auto pit = plugin_params_.find(_id);
        if (pit == plugin_params_.end())
            return (MGEC__NOENT);

        const auto status = pit->second->status_;
        if (status == plugin_status_t::loaded)
            return 0;   // already loaded
        if (status != plugin_status_t::paused)
            return (MGEC__BUSY);   // loading / pausing / unloading

        // Construct rollback storage before changing any state. Even an
        // empty unordered_map can allocate on some standard libraries.
        plugin_parameter::objects_t restore_objects;
        // Claim the resume before releasing the lock: concurrent resume, pause,
        // unload and create_object now observe `loading` (busy / rejected).
        auto params = __set_plugin_status_locked(pit->second, plugin_status_t::loading);
        locker.unlock();

        return __resume_claimed(params, restore_objects);
	}

    inline manager::errno_t manager::__resume_claimed(const plugin_param_ptr& params,
        plugin_parameter::objects_t& restore_objects)
    {
        // Until initialization takes over, this private version still owns
        // the paused table. Release the claim even if setup throws.
        auto restorePaused = mg::util::scope_cleanup__create([&] {
            std::lock_guard<std::mutex> lock(mtx_);
            auto pit2 = plugin_params_.find(params->id_);
            if (pit2 != plugin_params_.end() && pit2->second == params &&
                params->status_ == plugin_status_t::loading)
                params->status_ = plugin_status_t::paused;
        });
		
        mm::string err;
        auto dylib = mg::os::dynamic_library::load(params->path_, err, true);
        if (!dylib) {
            __logf(mgpf_loglvl_error,
                "Load dynamic library failed, msg(%s), file path(%s)",
                err.data(), params->path_.data());
            return (MGEC__NOENT);
        }
		
        auto func = (dylib->get_symbol<mgpf_init_func_t>(init_func_name_.data()));
        if (!func) {
            __logf(mgpf_loglvl_error,
                "Dynamic library without the necessary initialization function; "
                "file(%s)", params->path_.data());
            return (MGEC__NOENT);
        }
		
        auto pi = std::make_shared<__plugin_instance>();
        pi->id_ = params->id_;
        pi->dylib_ = dylib;

        {
            // The instance table is read and erased by other threads under the
            // same mutex, so publishing the new instance must hold it too.
            std::lock_guard<std::mutex> lock(mtx_);

            auto pit2 = plugin_params_.find(pi->id_);
            if (pit2 == plugin_params_.end()) {
                // The plugin was unloaded while the library was loading.
                return (MGEC__NOENT);
            }
            if (pit2->second->status_ != plugin_status_t::loading) {
                // Defensive: another lifecycle state change cannot happen while
                // loading is owned, but never publish over it if it does.
                return (MGEC__BUSY);
            }
            if (plugin_insts_.find(pi->id_) != plugin_insts_.end()) {
                // Stale instance: do not replace it, release the claim.
                return (MGEC__BUSY);
            }

            plugin_insts_.emplace(pi->id_, pi);
        }

        auto pluginInstCleanup = mg::util::scope_cleanup__create([&]
        {
            // Remove only the instance created here: init cleanup may already
            // have erased it.
            std::lock_guard<std::mutex> lock(mtx_);
            auto inst_it = plugin_insts_.find(pi->id_);
            if (inst_it != plugin_insts_.end() && inst_it->second == pi)
                plugin_insts_.erase(inst_it);
        });

        restorePaused.cancel();
        auto ret = __initialize_plugin(pi->id_, func, &restore_objects);
        if (ret != 0) {
            __logf(mgpf_loglvl_error,
                "Initialize plugin error. file(%s)", params->path_.data());
            return ret;
        }
		
        pluginInstCleanup.cancel();
        return 0;
	}
	
	inline bool manager::__teardown_instance(std::unique_lock<std::mutex>& _locker,
		const mm::string_view& _id, const __plugin_instance_ptr& _inst,
		plugin_param_ptr& slot, plugin_status_t _final_status)
	{
		// The idle decision and the create gate share one lock acquisition:
		// create_object_ptr checks the status and increments the ref count
		// under this mutex.
		const bool idle = _inst->active_objects_.load() == 0;
		if (!idle) {
			_locker.unlock();
			return false;
		}

		// Close the create gate for the whole teardown: pausing blocks
		// create/resume/unload until the final state is published; unloading
		// keeps blocking create/resume/unload until the unload completes.
		auto transition = __set_plugin_status_locked(slot,
			_final_status == plugin_status_t::paused
				? plugin_status_t::pausing
				: plugin_status_t::unloading);

		// Move the exit function out first: the instance destructor must not
		// invoke it a second time when the last reference goes away.
		auto exit_func = std::exchange(_inst->exit_func_, nullptr);

		_locker.unlock();

		// Run the exit callback outside the lock. Success, a non-zero return
		// code and a thrown exception all fall through to the same cleanup
		// below; only the log message differs. Plugin-module exceptions are
		// never inspected (what()/typeid stays across the DLL boundary).
		MemeInteger_t exit_ret = 0;
		try {
			exit_ret = exit_func ? exit_func() : 0;
		}
		catch (...) {
			__logf(mgpf_loglvl_error,
				"Plugin exit callback threw an exception; plugin id(%s)", _id.data());
		}
		if (exit_ret) {
			__logf(mgpf_loglvl_error,
				"Plugin exit failed; plugin id(%s)", _id.data());
		}

		_locker.lock();

		// Re-lock and verify both the plugin id and the instance pointer: only
		// the instance this call started with may be erased. The instance owns
		// its object instances, so erasing it releases them as well.
		auto iit = plugin_insts_.find(_id);
		if (iit != plugin_insts_.end() && iit->second == _inst)
			plugin_insts_.erase(iit);

		// The pausing copy has never been visible to enumeration. Publish
		// that exact version without allocating after the exit callback.
		if (transition->status_ == plugin_status_t::pausing)
			transition->status_ = plugin_status_t::paused;
		_locker.unlock();
		return true;
	}

	inline manager::errno_t manager::try_pause_idle()
	{
        std::unique_lock<std::mutex> locker(mtx_);
        // A static-only manager has no pausable instances. Skip the
        // snapshot, but preserve its order and lifetimes for mixed hosts.
        if (std::none_of(plugin_insts_.begin(), plugin_insts_.end(),
                [](const auto& entry) { return entry.second && entry.second->dylib_; }))
            return 0;
        auto instances = plugin_insts_;
        locker.unlock();
        for (auto& it : instances) {
			if (!it.second || !it.second->dylib_) {
                // static inline plugin
				continue;
			}

			// Re-check under the lock: the snapshot may be stale (paused or
			// unloaded meanwhile) or the plugin may be in another lifecycle
			// operation. A non-idle plugin is skipped, never reported busy.
			locker.lock();
			auto current = plugin_insts_.find(it.first);
			auto pit = plugin_params_.find(it.first);
			if (current == plugin_insts_.end() || current->second != it.second ||
				pit == plugin_params_.end() ||
				pit->second->status_ != plugin_status_t::loaded) {
				locker.unlock();
				continue;
			}

			// The helper leaves the lock released in both the idle and the
			// busy case.
			__teardown_instance(locker, it.first, it.second, pit->second,
				plugin_status_t::paused);
        }
		return 0;
	}

	inline manager::errno_t manager::try_pause(plugin_id_view_t _id)
	{
        std::unique_lock<std::mutex> locker(mtx_);
        auto pit = plugin_params_.find(_id);
        if (pit == plugin_params_.end())
            return 0;   // unknown plugin: pause is a no-op

        const auto status = pit->second->status_;
        if (status == plugin_status_t::paused)
            return 0;
        if (status != plugin_status_t::loaded)
            return (MGEC__BUSY);   // loading / pausing / unloading

        // Both checks must refer to the same registration, even if reading
        // the caller's ID has side effects.
        auto it = plugin_insts_.find(pit->first);
        if (it == plugin_insts_.end() || !it->second)
            return 0;
        auto pi = it->second;

		if (!pi->dylib_) {
            // static inline plugin
            return 0;
        }
		
		if (!__teardown_instance(locker, pi->id_, pi, pit->second, plugin_status_t::paused))
			return (MGEC__BUSY);
		return 0;
	}

	inline manager::errno_t manager::try_pause(plugin_id_view_t _id, std::chrono::milliseconds _timeout)
	{
        const auto deadline = std::chrono::steady_clock::now() + _timeout;
        for (;;)
        {
            auto ec = try_pause(_id);
            if (ec != (MGEC__BUSY))
                return ec;

            if (std::chrono::steady_clock::now() >= deadline)
                return ec;

            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
	}

	inline void manager::register_uninstall_callback(mm::string_view _caller, mm::string_view _type, uninstall_callback _fn)
	{
		std::lock_guard<std::mutex> lock(mtx_);
		auto it = user_handles_.find(_type);
		__user_handle_ptr uh;
		if (it == user_handles_.end()) {
			uh = std::make_shared<__user_handle>();
		}
		else {
			uh = std::make_shared<__user_handle>(*it->second);
		}
		uh->uninstall_callbacks_[mm::string{ _caller.data(), _caller.size(), mm::string_storage_t::large }] = _fn;
		user_handles_[mm::string{ _type.data(), _type.size(), mm::string_storage_t::large }] = uh;
	}

	inline void manager::register_objloaded_callback(mm::string_view _caller, mm::string_view _type, objloaded_callback _fn)
	{
		std::lock_guard<std::mutex> lock(mtx_);
		auto it = user_handles_.find(_type);
		__user_handle_ptr uh;
		if (it == user_handles_.end()) {
			uh = std::make_shared<__user_handle>();
		}
		else {
			uh = std::make_shared<__user_handle>(*it->second);
		}
		uh->objloaded_callbacks_[mm::string{ _caller.data(), _caller.size(), mm::string_storage_t::large }] = _fn;
		user_handles_[mm::string{ _type.data(), _type.size(), mm::string_storage_t::large }] = uh;
	}

	inline manager::errno_t manager::__pin_object(const plugin_id_view_t& plugin_id,
		const object_id_view_t& object_id, __plugin_instance_ptr& plugin,
		object_selection& selected)
	{
		std::unique_lock<std::mutex> locker(mtx_);
		auto missing = [&](errno_t code = -1) {
			if (locker.owns_lock())
				locker.unlock();
			__warn_ids("The plugin(%s) object(%s) was not found", plugin_id, object_id);
			return code;
		};
		// A one-entry table needs only the byte comparison. Keep the map's
		// normal lookup for user storage with observable data accessors.
		auto find_plugin = [](const auto& table, const plugin_id_view_t& id) {
			if (table.size() == 1 && id.storage_type() != mm::string_storage_t::user) {
				auto only = table.begin();
				if (only->first.storage_type() != mm::string_storage_t::user)
					return only->first == id ? only : table.end();
			}
			return table.find(id);
		};
		bool resumed = false;
		for (;;) {
			const bool observable = object_id.storage_type() == mm::string_storage_t::user ||
				plugin_id.storage_type() == mm::string_storage_t::user;
			auto pit = find_plugin(plugin_params_, plugin_id);
			if (pit == plugin_params_.end() || !pit->second)
				return missing();

			const auto& objects = pit->second->objects_;
			auto entry = objects.find(object_id);
			if (entry == objects.end() || !entry->second)
				return missing();

			// Reading user-backed bytes can synchronously rebind the caller's
			// plugin view. Ordinary views need no second lookup under this lock.
			const auto& params = pit->second;
			if (observable && plugin_params_.find(plugin_id) != pit)
				return missing();

			if (params->status_ == plugin_status_t::paused && !resumed && !plugin) {
				// Check membership before loading. Initialization may replace
				// the registration, so resolve both IDs again afterwards.
				locker.unlock();
				auto ec = resume(plugin_id);
				if (ec)
					return missing(ec);
				locker.lock();
				resumed = true;
				continue;
			}
			if (params->status_ != plugin_status_t::loaded)
				return missing();

			// Use the table's stable key. A user data accessor can rebind the
			// caller's view even while the preceding lookup is completing.
			auto it = find_plugin(plugin_insts_, pit->first);
			if (it == plugin_insts_.end() || !it->second) {
				locker.unlock();
				__logf(mgpf_loglvl_warning, "The plugin(%s) was not found",
					plugin_id.to_string().data());
				return -1;
			}

			// A reentrant selection must still match the type already checked.
			if (selected.parameter && selected.parameter->app_type_ != entry->second->app_type_)
				return missing();
			// Reserve the instance under the lifecycle lock. While pinned, its
			// loaded slots cannot be replaced or erased. Rehashing other keys
			// preserves references to the mapped values, but not iterators.
			const auto& instance = it->second;
			const bool transfer = plugin != instance;
			if (transfer)
				++instance->active_objects_;
			const auto* parameter = entry->second.get();
			locker.unlock();

			// These shared_ptr copies cannot throw. Finish taking ownership
			// before a previous plugin can be released or any user code runs.
			selected.version = params;
			selected.parameter = parameter;
			if (transfer) {
				auto previous = std::move(plugin);
				plugin = instance;
				if (previous)
					previous->release_object();
			}
			return 0;
		}
	}

	inline manager::errno_t manager::create_object_ptr(
		const mm::string_view & _object_id,
		const mm::string_view & _plugin_id,
		app_service_adapter & _app_service,
		iobject_adapter & _adapter, iplugin* & _object
	)
	{
		_object = nullptr;
		__plugin_instance_ptr pluinst;
		object_selection selected;
		auto ec = __pin_object(_plugin_id, _object_id, pluinst, selected);
		if (ec)
			return ec;
		auto decrementCleanup = megopp::util::scope_cleanup__create([&] {
			pluinst->release_object();
		});

		if (_adapter.app_type() != selected.parameter->app_type_)
		{
			__log(mgpf_loglvl_warning, "The requested application type is inconsistent");
			return -1;
		}

		// The virtual call may have rebound either view. A successful pin
		// prevents teardown and registration is closed while loaded, so the
		// selected instance's table can be read without the manager lock.
		// Either user accessor can rebind the other view. Remember this
		// before the comparisons, even if the new view uses plain storage.
		bool recheck = _plugin_id.storage_type() == mm::string_storage_t::user ||
			_object_id.storage_type() == mm::string_storage_t::user;
		if (_plugin_id != pluinst->id_ || _object_id != selected.parameter->id_) {
			if (__pin_object(_plugin_id, _object_id, pluinst, selected) != 0)
				return -1;
			recheck = true;
		}

		const auto& objects = pluinst->objects_;
		auto parameter = selected.parameter;
		if (recheck) {
			const auto& params = selected.version->objects_;
			auto match = params.find(_object_id);
			parameter = match == params.end() ? nullptr : match->second.get();
			if (parameter && parameter->app_type_ != selected.parameter->app_type_)
				parameter = nullptr;
		}
		auto it = parameter ? objects.find(__plugin_instance::key(*parameter)) : objects.end();
		if (it == objects.end()) {
			__warn_ids("The plugin(%s) object(%s) was not found", _plugin_id, _object_id);
			return -1;
		}
		const auto* objinst = &it->second;

		mgpf_obj_params_t object_params;

		object_params.obj_id  = _object_id.bytes();
		object_params.id_slen = _object_id.size();
		object_params.preproc = plugin_fill_fn_;
		object_params.app_services = &(_app_service.application_services());

		void * object = nullptr;
		// Release the object on every failure path below. The adapter owns it
		// once create_adapt() succeeds, so the guard is cancelled then.
		auto objectCleanup = megopp::util::scope_cleanup__create([&] {
			if (object) {
				try {
					objinst->dfunc_(object);
				}
				catch (...) {
					// Plugin-module exception: report host-owned identifiers only.
					try {
						__warn_ids(
							"Plugin destroy callback threw an exception; plugin(%s) object(%s)",
							_plugin_id, _object_id);
					}
					catch (...) {
					}
				}
			}
		});
		try {
			object = objinst->cfunc_(&object_params, sizeof(mgpf_obj_params_t));
		}
		catch (...) {
			__warn_ids(
				"Throw an exception when creating an plugin(%s) object(%s)",
				_plugin_id, _object_id);
			return -1;
		}
		if (!object) {
			__warn_ids(
				"The plugin(%s) object(%s) creation failed",
				_plugin_id, _object_id);
			return -1;
		}
		auto pointer = reinterpret_cast<mgpf_plugin_t*>(object);

		if (plugin_valid_fn_(pointer, _adapter.app_type().bytes(), _adapter.app_type().size()) != 0)
		{
			__warn_ids(
				"Plugin(%s) object(%s) verification failed",
				_plugin_id, _object_id);
			return -1;
		}

		// The callback can outlive the manager and the caller's buffers.
		// Reuse immutable IDs only when they still match after all callbacks.
		// User storage may have observable accessors and lifetime hooks.
		auto make_destroy = [&]() -> std::function<mgpf_destroy_func_t> {
			if (_plugin_id.storage_type() != mm::string_storage_t::user &&
				_object_id.storage_type() != mm::string_storage_t::user &&
				pluinst->id_.storage_type() != mm::string_storage_t::user &&
				_plugin_id == pluinst->id_ && _object_id == objinst->id_) {
				// The captured plugin owns the immutable entry, including its ID.
				return [pluinst, objinst](void* p) {
					return __destroy_object(p, objinst->dfunc_, pluinst,
						pluinst->id_, objinst->id_);
				};
			}
			return [destroy = objinst->dfunc_, pluinst,
				plugin_id = _plugin_id.to_string(), object_id = _object_id.to_string()](void* p) {
				return __destroy_object(p, destroy, pluinst, plugin_id, object_id);
			};
		};

		auto destroy_catch_func = make_destroy();
		_object = _adapter.create_adapt(object, destroy_catch_func);
		if (!_object) {
			// The adapter factory failed: report an error and let the cleanup
			// guards release the plugin object and the plugin reference.
			__warn_ids(
				"The plugin(%s) object(%s) adapter creation failed",
				_plugin_id, _object_id);
			return -1;
		}

		objectCleanup.cancel();
		decrementCleanup.cancel();
		return 0;
	}

	template<typename __object_factory>
	inline std::tuple<std::shared_ptr<typename __object_factory::derive_adapter_t>, manager::errno_t>
		manager::create_object(
			const mm::string_view& _object_id,
			const mm::string_view& _plugin_id,
			app_service_adapter& _app_service,
            __object_factory& _factory)
	{
        static_assert(factory_instance_traits<__object_factory>::value,
                      "factory must provide: static Factory& instance()");

        if constexpr (factory_instance_traits<__object_factory>::value)
        {
            // The adapter is destroyed through Factory::instance(), so the
            // factory passed in must be that very singleton.
            if (&_factory != &__object_factory::instance())
            {
                __log(mgpf_loglvl_error,
                    "create_object: the factory instance must be Factory::instance()");
                return std::make_tuple(
                    std::shared_ptr<typename __object_factory::derive_adapter_t>{}, errno_t(-1));
            }
        }

        iplugin* plug_ptr = nullptr;
        auto result = create_object_ptr(_object_id, _plugin_id, _app_service, _factory, plug_ptr);
        if (result < 0)
			return std::make_tuple( 
				std::shared_ptr<typename __object_factory::derive_adapter_t>{}, result);
		
        if (!plug_ptr)
            return std::make_tuple(
				std::shared_ptr<typename __object_factory::derive_adapter_t>{}, errno_t(-1));
		
        auto object_cleanup = megopp::util::scope_cleanup__create([&] {
            _factory.destroy_adapt(plug_ptr);
        });
		
        auto object = dynamic_cast<typename __object_factory::derive_adapter_t*>(plug_ptr);
        if (!object)
            return std::make_tuple(
				std::shared_ptr<typename __object_factory::derive_adapter_t>{}, errno_t(-1));

        // Take ownership with a unique_ptr before handing it to shared_ptr.
        // If the control block allocation throws, the unique_ptr deleter
        // releases the adapter; otherwise the shared_ptr owns it.
        auto adapter_deleter = [](typename __object_factory::derive_adapter_t* _p) {
            __object_factory::instance().destroy_adapt(_p);
        };
        std::unique_ptr<typename __object_factory::derive_adapter_t,
                        decltype(adapter_deleter)> holder(object, adapter_deleter);
        object_cleanup.cancel();

        std::shared_ptr<typename __object_factory::derive_adapter_t> sp(std::move(holder));
        return std::make_tuple(std::move(sp), errno_t(0));
	}

	template<typename __object_factory, typename __function, bool __is_return_bool>
	inline void manager::foreach_all_object_parameter(
		__object_factory& _factory, __function&& _fn) const
	{
        // A published version owns an immutable object table. Pin the versions
        // under the lock so callbacks can unload or replace a plugin without
        // changing the traversal, even when they stop at the first object.
        // Keep the first version inline: a single plugin needs no allocation.
        std::unique_lock<std::mutex> locker(mtx_);
        if (plugin_params_.empty())
            return;

        const_plugin_param_ptr first;
        std::vector<const_plugin_param_ptr> others;
        auto visible = [](const plugin_param_ptr& pp) {
            return pp && (pp->status_ == plugin_status_t::loaded ||
                pp->status_ == plugin_status_t::paused) && !pp->objects_.empty();
        };
        // Count only visible versions. Reserve once without allocating
        // space for plugins still loading or already being torn down.
        if (plugin_params_.size() > 1) {
            std::size_t count = 0;
            for (const auto& item : plugin_params_)
                if (visible(item.second))
                    ++count;
            if (count > 1)
                others.reserve(count - 1);
        }

        for (const auto& item : plugin_params_) {
            const auto& pp = item.second;
            if (!visible(pp))
                continue;

            if (!first)
                first = pp;
            else
                others.emplace_back(pp);
        }
        locker.unlock();

        auto visit = [&_fn](const const_plugin_param_ptr& version) {
            for (const auto& entry : version->objects_) {
                if (!entry.second)
                    continue;

                // Keep the snapshot intact if a callback rebinds either pointer.
                auto plugin = version;
                auto object = entry.second;
                if constexpr (__is_return_bool) {
                    if (!_fn(plugin, object))
                        return false;
                }
                else {
                    _fn(plugin, object);
                }
            }
            return true;
        };

        if (first && !visit(first))
            return;
        for (const auto& version : others) {
            if (!visit(version))
                return;
        }
	}

	inline manager::integer_t manager::__destroy_object(void* object, mgpf_destroy_func_ptr destroy,
		const __plugin_instance_ptr& plugin,
		const mm::string& plugin_id, const mm::string& object_id)
	{
		MEGOPP_UTIL__ON_SCOPE_CLEANUP([&]
		{
			plugin->release_object();
		});

		try {
			return destroy(object);
		}
		catch (...) {
			// Plugin-module exception: never inspect what()/typeid here.
			if (auto m = plugin->owner_.lock()) {
				try {
					m->__logf(mgpf_loglvl_error,
						"Plugin destroy callback threw an exception; plugin(%s) object(%s)",
						plugin_id.data(), object_id.data());
				}
				catch (...) {
				}
			}
			return -1;
		}
	}

	inline plugin_param_ptr manager::__set_plugin_status_locked(plugin_param_ptr& slot,
		plugin_status_t _status)
	{
		auto pp = slot->copy();
		pp->status_ = _status;
		slot = pp;
		return pp;
	}

	inline void manager::__notify_uninstall(const mm::string_view& _plugin_id,
		const plugin_parameter::objects_t& _objects)
	{
		for (auto& o : _objects) {
			const auto& objparam = o.second;
			if (!objparam)
				continue;

			__user_handle_ptr uh;
			{
				std::lock_guard<std::mutex> uh_locker(mtx_);
				if (user_handles_.empty())
					return;
				auto hit = user_handles_.find(objparam->app_type_);
				if (hit != user_handles_.end())
					uh = hit->second;
			}

			if (uh) {
				for (auto it : uh->uninstall_callbacks_) {
					try {
						it.second(_plugin_id, o.first);
					}
					catch (std::exception& ex) {
						__logf(mgpf_loglvl_warning,
							"Uninstall callback threw an exception; desc(%s), plugin(%s) object(%s)",
							ex.what(), _plugin_id.data(), o.first.data());
					}
					catch (...) {
						__logf(mgpf_loglvl_warning,
							"Uninstall callback threw an unknown exception; plugin(%s) object(%s)",
							_plugin_id.data(), o.first.data());
					}
				}
			}
		}
	}

	inline void manager::__abort_plugin(const mm::string_view& _plugin_id,
		plugin_parameter::objects_t* _restore_objects)
	{
		mgpf_exit_func_ptr exit_func = nullptr;
		plugin_param_ptr loading;

		{
			std::lock_guard<std::mutex> lock(mtx_);
			auto pit = plugin_params_.find(_plugin_id);
			if (pit == plugin_params_.end() || pit->second->status_ != plugin_status_t::loading)
				return;

			loading = pit->second;
			if (!_restore_objects)
				loading->status_ = plugin_status_t::unloading;

			// Drop the instance created by this failed attempt. Its object
			// instances are owned through the instance and are released with
			// it; the staging object parameters live in plugin_params_.
			auto iit = plugin_insts_.find(_plugin_id);
			if (iit != plugin_insts_.end()) {
				exit_func = std::exchange(iit->second->exit_func_, nullptr);
				plugin_insts_.erase(iit);
			}
		}

		if (exit_func) {
			try {
				exit_func();
			}
			catch (...) {
				try {
					__logf(mgpf_loglvl_error,
						"Plugin exit callback threw an exception; plugin id(%s)", _plugin_id.data());
				}
				catch (...) {
					// Logging may itself have triggered this scope cleanup.
					// Complete rollback without masking the original error.
				}
			}
		}

		std::lock_guard<std::mutex> lock(mtx_);
		auto pit = plugin_params_.find(_plugin_id);
		if (pit == plugin_params_.end() || pit->second != loading)
			return;

		if (_restore_objects) {
			// Resume failed: restore the paused registration with the
			// pre-attempt object parameters; the failed staging set is dropped.
			loading->objects_.swap(*_restore_objects);
			loading->status_ = plugin_status_t::paused;
		}
		else {
			// First-time init failed: drop the whole registration. No uninstall
			// notifications: the objects were never published.
			plugin_params_.erase(pit);
		}
	}

	inline manager::errno_t manager::__remove_plugin(const plugin_id_view_t & _id)
	{
		std::unique_lock<std::mutex> locker(mtx_);
		auto pit = plugin_params_.find(_id);
		if (pit == plugin_params_.end()) {
            return (MGEC__NOENT);
		}

		const auto status = pit->second->status_;
		if (status == plugin_status_t::loading ||
			status == plugin_status_t::pausing ||
			status == plugin_status_t::unloading) {
			// A lifecycle operation already owns this plugin (including a
			// re-entrant unload from an uninstall callback): nothing is torn
			// down and no notification is delivered.
			return (MGEC__BUSY);
		}
		if (status == plugin_status_t::unloaded ||
			status == plugin_status_t::unknown) {
			return (MGEC__NOENT);
		}

		// Published parameters are immutable. Pin the old version across
		// teardown and callbacks without copying the table on every retry.
		const_plugin_param_ptr pluparam = pit->second;

		// Match the reservation checked above, not a second reading of
		// caller-owned bytes. A pin must always prevent its own removal.
		auto iit = status == plugin_status_t::loaded
			? plugin_insts_.find(pit->first) : plugin_insts_.end();
		if (iit != plugin_insts_.end() && iit->second) {
			if (!__teardown_instance(locker, _id, iit->second, pit->second,
					plugin_status_t::unloading))
				return (MGEC__BUSY);
		}
		else {
			// Paused or already missing its instance. Never run exit twice.
			if (iit != plugin_insts_.end())
				plugin_insts_.erase(iit);
			__set_plugin_status_locked(pit->second, plugin_status_t::unloading);
			locker.unlock();
		}

		// The teardown is committed (status `unloading`, instance gone). Notify
		// the host exactly once; while this runs create/resume are rejected and
		// a re-entrant unload reports busy.
		__notify_uninstall(_id, pluparam->objects_);

		{
			std::lock_guard<std::mutex> lock(mtx_);
			auto pit2 = plugin_params_.find(_id);
			// Erasure is the final transition; no reader can observe an
			// intermediate 'unloaded' version while the lock is held.
			if (pit2 != plugin_params_.end() && pit2->second->status_ == plugin_status_t::unloading)
				plugin_params_.erase(pit2);
		}
        return 0;
	}

	inline void manager::__log(mgpf_loglvl_e _lvl, const mm::string_view & _sv)
	{
		// Copy the handler under the lock and invoke the copy without it: the
		// handler may call back into the manager.
		log_callback fn;
		{
			std::lock_guard<std::mutex> lock(log_mtx_);
			fn = log_fn_;
		}

		try {
			if (fn)
				fn(_lvl, _sv);
		}
		catch (...) {
		}
	}

	inline void manager::__provide_log(
		const mm::string_view & _plugin_id, mgpf_loglvl_e _lvl, const mm::string_view & _sv)
	{
		__logf(_lvl, "[%s] %s",
			_plugin_id.to_string().data(), _sv.to_string().data());
	}

	inline manager::integer_t manager::__provide_invoke(
		const mm::string_view & _plugin_id, const mm::string_view & _service_name, void * _service_params)
	{
		return 0;
	}

	inline void manager::__provide_log_callback(
                mgpf_manage_ptr _manage, mgpf_loglvl_e _lvl, const uint8_t * _msg, mmint_t _msglen)
	{
		if (!_manage)
			return;
		auto manage = reinterpret_cast<mgpf_manage_t*>(_manage);
		if (!manage->this_)
			return;
		manage->this_->__provide_log(manage->plugin_id_, _lvl, mm_view(_msg , _msglen));
	}

	inline manager::integer_t manager::__provide_invoke_callback(
		mgpf_manage_ptr _manage, const uint8_t * _service_name, mmint_t _namelen, void * _service_params)
	{
		if (!_manage)
			return (MGEC__INVAL);
		auto manage = reinterpret_cast<mgpf_manage_t*>(_manage);
		if (!manage->this_)
			return (MGEC__INVAL);

		return manage->this_->__provide_invoke(
			manage->plugin_id_, mm_view(_service_name, _namelen), _service_params);
	}

	inline manager::integer_t manager::__provide_register_object_callback(
                mgpf_manage_ptr _manage, const uint8_t * _object_id, mmint_t _id_strlen,
                const mgpf_register_params_t * _params, mmint_t _struct_size
	)
	{
		if (!_manage)
			return (MGEC__INVAL);
		auto manage = reinterpret_cast<mgpf_manage_t*>(_manage);
		if (!manage->this_)
			return (MGEC__INVAL);

		return manage->this_->__provide_register_object(
			manage->plugin_id_, mm_view(_object_id, _id_strlen), _params, _struct_size
		);
	}

	inline manager::integer_t manager::__provide_register_plugin_info_callback(
                mgpf_manage_ptr _manage, const mgpf_build_info_t * _info, mmint_t _struct_size)
	{
		if (!_manage)
			return (MGEC__INVAL);
		auto manage = reinterpret_cast<mgpf_manage_t*>(_manage);
		if (!manage->this_)
			return (MGEC__INVAL);

		return manage->this_->__provide_register_plugin_info(
			manage->plugin_id_, _info, _struct_size);
	}

	inline manager::integer_t manager::__provide_register_plugin_info(
		const mm::string_view & _plugin_id, const mgpf_build_info_t* _info, mmint_t _struct_size)
	{
		if (_plugin_id.empty() || !_info)
			return (MGEC__INVAL);
		if (_struct_size <= 0 || static_cast<mmint_t>(sizeof(mgpf_build_info_t)) > _struct_size)
			return (MGEC__INVAL);

        mgpf_version_t version = MGPF_VER_NUMBER;
		if (MEGO__GET_VERSION_MAJOR(_info->version) != MEGO__GET_VERSION_MAJOR(version)
			|| MEGO__GET_VERSION_MINOR(_info->version) > MEGO__GET_VERSION_MINOR(version))
		{
			__logf(mgpf_loglvl_error,
				"Plugin uses framework version incompatibility, "
				"plugin use framework version(%lld), current framework version(%lld), plugin id(%s)",
				int64_t(_info->version), int64_t(version), _plugin_id.to_string().data()
			);
			return -1;
		}

		std::lock_guard<std::mutex> locker(mtx_);
		auto pit = plugin_params_.find(_plugin_id);
		if (pit == plugin_params_.end() || !pit->second)
			return (MGEC__NOENT);

		auto& pp = *pit->second;
		if (pp.status_ != plugin_status_t::loading)
			return (MGEC__BUSY);

		// Prepare both strings before committing the metadata. The private
		// loading table may already contain objects registered by this init.
		mm::string date = _info->build_date ? mm_from(_info->build_date, _info->build_date_slen) : "";
		mm::string time = _info->build_time ? mm_from(_info->build_time, _info->build_time_slen) : "";
		pp.ifacelang_ = _info->ifacelang;
		pp.builddate_ = std::move(date);
		pp.buildtime_ = std::move(time);
		pp.version_ = _info->version;
		return 0;
	}
	
	inline manager::integer_t manager::__provide_register_object(
		const mm::string_view & _plugin_id, const mm::string_view & _object_id, 
		const mgpf_register_params_t * _params, mmint_t _struct_size
	)
	{
		if (_plugin_id.empty() || _object_id.empty())
			return (MGEC__INVAL);
		if (!_params || _struct_size <= 0 ||
			static_cast<mmint_t>(sizeof(mgpf_register_params_t)) > _struct_size)
			return (MGEC__INVAL);
		if (!_params->app_type || _params->app_type_slen == 0)
		{
			__warn_ids(
				"The object(%s) registered by the plugin(%s) has an invalid application type",
				_object_id, _plugin_id);
			return (MGEC__INVAL);
		}

		try {
			if (!_params->create_func || !_params->destroy_func)
			{
				__warn_ids(
					"The object(%s) creation function or destruction function registered by the plugin(%s) is empty",
					_object_id, _plugin_id);
				return (MGEC__INVAL);
			}

			// Normalize once so the stored value uses the same bytes and length
			// that the fill/valid functions hash.
			auto app_type = __app_type_view(_params->app_type, _params->app_type_slen).to_string();

			std::unique_lock<std::mutex> locker(mtx_);

			auto ppit = plugin_params_.find(_plugin_id);
			auto piit = plugin_insts_.find(_plugin_id);
			const bool missing_params = ppit == plugin_params_.end() || !ppit->second;
			if (missing_params || piit == plugin_insts_.end() || !piit->second) {
				locker.unlock();
				__logf(mgpf_loglvl_error,
					"Missing %s during registration for plugin(%s)",
					missing_params ? "plugin parameter" : "plugin instance", _plugin_id.to_string().data());
				return -1;
			}

			auto& params = *ppit->second;
			auto& instance = *piit->second;
			if (params.status_ != plugin_status_t::loading)
				return (MGEC__BUSY);

			if (params.objects_.find(_object_id) != params.objects_.end()) {
				locker.unlock();
				__warn_ids(
					"The object(%s) registered by the plugin(%s) is duplicated in this initialization",
					_object_id, _plugin_id);
				return (MGEC__EXIST);
			}

			auto objparam = std::make_shared<object_parameter>();
			objparam->id_ = _object_id.to_string();
			objparam->app_type_ = std::move(app_type);

			// The metadata owns the ID and supplies the instance key. If insertion
			// fails, the plugin can retry the same id during this init.
			auto inserted = params.objects_.try_emplace(objparam->id_, objparam);
			if (!inserted.second)
				return (MGEC__EXIST);
			auto rollback = mg::util::scope_cleanup__create([&] {
				params.objects_.erase(inserted.first);
			});
			if (!instance.objects_.try_emplace(__plugin_instance::key(*objparam), objparam->id_, *_params).second)
				return (MGEC__EXIST);
			rollback.cancel();
		}
		catch (std::exception & ex) {
			// Host-side bookkeeping only: what() is safe here.
			__logf(mgpf_loglvl_error,
				"Object registration bookkeeping failed; plugin(%s) object(%s), desc(%s)",
				_plugin_id.to_string().data(), _object_id.to_string().data(), ex.what());
			return -1;
		}
		catch (...) {
			__logf(mgpf_loglvl_error,
				"Object registration bookkeeping failed; plugin(%s) object(%s)",
				_plugin_id.to_string().data(), _object_id.to_string().data());
			return -1;
		}
		return 0;
	}

}; // namespace internal
}; // namespace mgpfpp

#endif // !MGPFPP_INTERNAL_MANAGER_H_INCLUDED
