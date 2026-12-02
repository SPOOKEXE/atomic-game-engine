// The `GeometryKernels` global, in Luau. Half of a pair with
// `scriptjs/src/JsGeometryKernels.cpp`; the kernels are
// `script/GeometryKernels.hpp`.
//
// @tier L10 · shared

#include "LuauBindings.hpp"

#include <engine/script/GeometryKernels.hpp>

#include <cmath>
#include <iterator>
#include <lua.h>
#include <lualib.h>

namespace engine::script {

	namespace {
		namespace gk = geometry_kernels;

		gk::Bytes B(lua_State *state, int index) {
			size_t length = 0;
			void *data = luaL_checkbuffer(state, index, &length);
			return {static_cast<std::byte *>(data), length};
		}

		uint32_t U(lua_State *state, int index) {
			const double value = luaL_checknumber(state, index);
			if (!(value >= 0.0) || value > 4294967295.0 || std::floor(value) != value)
				luaL_argerrorL(state, index, "expected a whole number from 0 to 2^32 - 1");
			return uint32_t(value);
		}

		double N(lua_State *state, int index) { return luaL_checknumber(state, index); }

		bool F(lua_State *state, int index) { return lua_toboolean(state, index) != 0; }

		int Answer(lua_State *state, bool ok) {
			lua_pushboolean(state, ok);
			return 1;
		}

		int Bands(lua_State *s) { return Answer(s, gk::Bands(B(s, 1), U(s, 2), U(s, 3), F(s, 4))); }
		int Tube(lua_State *s) { return Answer(s, gk::Tube(B(s, 1), B(s, 2), U(s, 3), N(s, 4), N(s, 5), U(s, 6), F(s, 7))); }
		int Lathe(lua_State *s) { return Answer(s, gk::Lathe(B(s, 1), B(s, 2), U(s, 3), U(s, 4), N(s, 5), N(s, 6), N(s, 7))); }
		int Cap(lua_State *s) { return Answer(s, gk::Cap(B(s, 1), B(s, 2), B(s, 3), U(s, 4), N(s, 5), U(s, 6), F(s, 7))); }
		int Stitch(lua_State *s) { return Answer(s, gk::Stitch(B(s, 1), B(s, 2), U(s, 3), B(s, 4), U(s, 5), U(s, 6))); }
		int Mirror(lua_State *s) { return Answer(s, gk::Mirror(B(s, 1), B(s, 2), B(s, 3), U(s, 4), B(s, 5), U(s, 6))); }
		// The vertex count, or false.
		int Subdivide(lua_State *s) {
			const int64_t count = gk::Subdivide(B(s, 1), B(s, 2), B(s, 3), U(s, 4), B(s, 5), U(s, 6));
			if (count < 0) return Answer(s, false);
			lua_pushnumber(s, double(count));
			return 1;
		}
		int Merge(lua_State *s) {
			return Answer(s, gk::Merge(B(s, 1), B(s, 2), B(s, 3), U(s, 4), B(s, 5), U(s, 6), B(s, 7), U(s, 8), B(s, 9), U(s, 10)));
		}
	}

	void OpenGeometryKernels(lua_State *state) {
		static const luaL_Reg kernels[] = {
			{"Bands", Bands}, {"Tube", Tube},		{"Lathe", Lathe}, {"Cap", Cap},
			{"Stitch", Stitch}, {"Mirror", Mirror}, {"Merge", Merge}, {"Subdivide", Subdivide},
		};
		lua_createtable(state, 0, int(std::size(kernels)));
		for (const luaL_Reg &kernel : kernels) {
			lua_pushcfunction(state, kernel.func, kernel.name);
			lua_setfield(state, -2, kernel.name);
		}
		lua_setreadonly(state, -1, 1);
		lua_setglobal(state, "GeometryKernels");
	}
}
