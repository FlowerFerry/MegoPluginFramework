
#ifndef MGPFPP_PLUGINFRAMEWORK_OUTSIDE_PLUGIN_REGISTRAR_H_INCLUDED
#define MGPFPP_PLUGINFRAMEWORK_OUTSIDE_PLUGIN_REGISTRAR_H_INCLUDED

#include "mgpf/external/plugin.h"
#include "memepp/string_view.hpp"
#include <mego/err/ec.h>
#include <mego/util/std/stddef.h>

#include <cstring>

namespace mgpfpp {
namespace external {

	struct plugin_registrar
	{
		plugin_registrar(const struct mgpf_init_params * _params, mmint_t _stsize)
			: params_(_params), params_struct_size_(_stsize)
		{
		}

		inline MemeInteger_t init()
		{
			if (!params_ || params_struct_size_ <= 0 ||
				static_cast<mmint_t>(sizeof(mgpf_init_params)) > params_struct_size_)
				return (MGEC__INVAL);

			mgpf_build_info_t info;
			std::memset(&info, 0, sizeof(info));
			info.ifacelang = mgpf_ifacelang_C;
			info.build_time = reinterpret_cast<const uint8_t*>(__TIME__);
			info.build_time_slen = sizeof(__TIME__)-1;
			info.build_date = reinterpret_cast<const uint8_t*>(__DATE__);
			info.build_date_slen = sizeof(__DATE__)-1;
			info.version = MGPF_VER_NUMBER;

			if (!params_->register_plugin_info || !params_->manage_services)
				return (MGEC__CANCELED);

			return params_->register_plugin_info(params_->manage_services->manage, &info, sizeof(info));
		}

		// _InterfaceHelper must have <static void * create_func(mgpf_obj_params *, mmint_t _stsize)>
		// _InterfaceHelper must have <static MemeInteger_t destroy_func(void *)>
		template<typename _InterfaceHelper>
		inline MemeInteger_t register_object(const memepp::string_view& _name, const MemeByte_t* _apptype, mmint_t _apptype_slen)
		{
			if (!params_ || params_struct_size_ <= 0 ||
				static_cast<mmint_t>(sizeof(mgpf_init_params)) > params_struct_size_)
				return (MGEC__INVAL);

			mgpf_register_params rp;
			rp.app_type = _apptype;
			rp.app_type_slen = _apptype_slen;
			rp.create_func  = _InterfaceHelper::create_func;
			rp.destroy_func = _InterfaceHelper::destroy_func;

			if (!params_->register_object || !params_->manage_services)
				return (MGEC__CANCELED);

			return params_->register_object(params_->manage_services->manage, 
				reinterpret_cast<const uint8_t*>(_name.data()), _name.size(), &rp, sizeof(rp));
		}

	private:
		const struct mgpf_init_params * params_;
		mmint_t params_struct_size_;
	};

} // namespace external
} // namespace mgpfpp

#endif // !MGPFPP_PLUGINFRAMEWORK_OUTSIDE_PLUGIN_REGISTRAR_H_INCLUDED
