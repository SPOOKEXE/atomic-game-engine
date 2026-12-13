// The `RasterKernels` global, in Luau. Half of a pair with
// `scriptjs/src/JsRasterKernels.cpp`; the kernels are `script/RasterKernels.hpp`.
//
// @tier L10 · shared

#include "LuauBindings.hpp"

#include <engine/core/math/Raster.hpp>

#include <cmath>
#include <iterator>
#include <lua.h>
#include <lualib.h>

namespace engine::script {

	namespace {
		namespace rk = core::math::raster;

		core::math::Bytes RasterStream(lua_State *state, int index) {
			size_t length = 0;
			void *data = luaL_checkbuffer(state, index, &length);
			return {static_cast<std::byte *>(data), length};
		}

		uint32_t Whole(lua_State *state, double value, int index) {
			if (!(value >= 0.0) || value > 4294967295.0 || std::floor(value) != value)
				luaL_argerrorL(state, index, "expected a whole number from 0 to 2^32 - 1");
			return uint32_t(value);
		}

		uint32_t RasterCount(lua_State *state, int index) {
			return Whole(state, luaL_checknumber(state, index), index);
		}

		// `{ triangles, triangleCount, cornerVertex, cornerUV, positions }`.
		rk::SurfaceStreams Streams(lua_State *state, int index) {
			luaL_checktype(state, index, LUA_TTABLE);
			rk::SurfaceStreams streams;
			const std::pair<const char *, uint32_t *> fields[] = {
				{"triangles", &streams.Triangles},
				{"triangleCount", &streams.TriangleCount},
				{"cornerVertex", &streams.CornerVertex},
				{"cornerUV", &streams.CornerUV},
				{"positions", &streams.Positions},
			};
			for (const auto &[name, out] : fields) {
				lua_getfield(state, index, name);
				*out = Whole(state, luaL_checknumber(state, -1), index);
				lua_pop(state, 1);
			}
			return streams;
		}

		int Capsules(lua_State *state) {
			const core::math::Bytes pixels = RasterStream(state, 1);
			const uint32_t width = RasterCount(state, 2), height = RasterCount(state, 3),
						   tile = RasterCount(state, 4);
			const core::math::Bytes mesh = RasterStream(state, 5);
			const rk::SurfaceStreams streams = Streams(state, 6);
			const core::math::Bytes values = RasterStream(state, 7), capsules = RasterStream(state, 8);
			const uint32_t count = RasterCount(state, 9);
			const core::math::Bytes kinds = RasterStream(state, 10);
			const double cell = luaL_checknumber(state, 11);
			const bool channels = lua_toboolean(state, 12) != 0;
			const std::optional<bool> touched = rk::Capsules(
				pixels, width, height, tile, mesh, streams, values, capsules, count, kinds, cell, channels
			);
			if (touched)
				lua_pushboolean(state, *touched);
			else
				lua_pushnil(state);
			return 1;
		}
	}

	void OpenRasterKernels(lua_State *state) {
		static const luaL_Reg kernels[] = {
			{"Capsules", Capsules},
		};
		lua_createtable(state, 0, int(std::size(kernels)));
		for (const luaL_Reg &kernel : kernels) {
			lua_pushcfunction(state, kernel.func, kernel.name);
			lua_setfield(state, -2, kernel.name);
		}
		lua_setreadonly(state, -1, 1);
		lua_setglobal(state, "RasterKernels");
	}
}
