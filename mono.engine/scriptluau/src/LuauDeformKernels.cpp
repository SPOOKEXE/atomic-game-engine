// The `DeformKernels` global, in Luau. Half of a pair with
// `scriptjs/src/JsDeformKernels.cpp`; the kernels are `script/DeformKernels.hpp`.
//
// @tier L10 · shared

#include "LuauBindings.hpp"

#include <engine/core/math/Deform.hpp>

#include <cmath>
#include <iterator>
#include <lua.h>
#include <lualib.h>

namespace engine::script {

	namespace {
		namespace dk = core::math::deform;

		core::math::Bytes Stream(lua_State *state, int index) {
			size_t length = 0;
			void *data = luaL_checkbuffer(state, index, &length);
			return {static_cast<std::byte *>(data), length};
		}

		uint32_t Count(lua_State *state, int index) {
			const double value = luaL_checknumber(state, index);
			if (!(value >= 0.0) || value > 4294967295.0 || std::floor(value) != value)
				luaL_argerrorL(state, index, "expected a whole number from 0 to 2^32 - 1");
			return uint32_t(value);
		}

		int SolveLinks(lua_State *state) {
			lua_pushboolean(
				state,
				dk::SolveLinks(
					Stream(state, 1), Stream(state, 2), Stream(state, 3), Count(state, 4), Count(state, 5)
				)
			);
			return 1;
		}

		int ShapeMatch(lua_State *state) {
			lua_pushboolean(
				state,
				dk::ShapeMatch(
					Stream(state, 1),
					Stream(state, 2),
					Stream(state, 3),
					Stream(state, 4),
					Stream(state, 5),
					Count(state, 6),
					luaL_checknumber(state, 7)
				)
			);
			return 1;
		}

		int DualQuaternionSkin(lua_State *state) {
			lua_pushboolean(
				state,
				dk::DualQuaternionSkin(
					Stream(state, 1),
					Stream(state, 2),
					Stream(state, 3),
					Count(state, 4),
					Stream(state, 5),
					Stream(state, 6),
					Count(state, 7),
					luaL_checknumber(state, 8)
				)
			);
			return 1;
		}
	}

	void OpenDeformKernels(lua_State *state) {
		static const luaL_Reg kernels[] = {
			{"SolveLinks", SolveLinks},
			{"ShapeMatch", ShapeMatch},
			{"DualQuaternionSkin", DualQuaternionSkin},
		};
		lua_createtable(state, 0, int(std::size(kernels)));
		for (const luaL_Reg &kernel : kernels) {
			lua_pushcfunction(state, kernel.func, kernel.name);
			lua_setfield(state, -2, kernel.name);
		}
		lua_setreadonly(state, -1, 1);
		lua_setglobal(state, "DeformKernels");
	}
}
