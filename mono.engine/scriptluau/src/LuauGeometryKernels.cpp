// The `GeometryKernels` global, in Luau. Half of a pair with
// `scriptjs/src/JsGeometryKernels.cpp`; the kernels are
// `script/GeometryKernels.hpp`.
//
// @tier L10 · shared

#include "LuauBindings.hpp"

#include <engine/core/math/MeshBuffers.hpp>

#include <cmath>
#include <cstring>
#include <iterator>
#include <lua.h>
#include <lualib.h>

namespace engine::script {

	namespace {
		namespace gk = core::math::mesh;

		core::math::Bytes B(lua_State *state, int index) {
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

		double N(lua_State *state, int index) {
			return luaL_checknumber(state, index);
		}

		bool F(lua_State *state, int index) {
			return lua_toboolean(state, index) != 0;
		}

		int Answer(lua_State *state, bool ok) {
			lua_pushboolean(state, ok);
			return 1;
		}

		int Bands(lua_State *s) {
			return Answer(s, gk::BandsInto(B(s, 1), U(s, 2), U(s, 3), F(s, 4)));
		}
		int Tube(lua_State *s) {
			return Answer(s, gk::TubeInto(B(s, 1), B(s, 2), U(s, 3), N(s, 4), N(s, 5), U(s, 6), F(s, 7)));
		}
		int Lathe(lua_State *s) {
			return Answer(s, gk::LatheInto(B(s, 1), B(s, 2), U(s, 3), U(s, 4), N(s, 5), N(s, 6), N(s, 7)));
		}
		int Cap(lua_State *s) {
			return Answer(s, gk::CapInto(B(s, 1), B(s, 2), B(s, 3), U(s, 4), N(s, 5), U(s, 6), F(s, 7)));
		}
		int Stitch(lua_State *s) {
			return Answer(s, gk::StitchInto(B(s, 1), B(s, 2), U(s, 3), B(s, 4), U(s, 5), U(s, 6)));
		}
		int Mirror(lua_State *s) {
			return Answer(s, gk::MirrorInto(B(s, 1), B(s, 2), B(s, 3), U(s, 4), B(s, 5), U(s, 6)));
		}
		// The vertex count, or false.
		// x, y, z and the value, or nil.
		int NearestOnTriangles(lua_State *s) {
			const auto found = core::math::triangles::NearestInRows(
				B(s, 1), U(s, 2), U(s, 3), N(s, 4), N(s, 5), N(s, 6), N(s, 7)
			);
			if (!found) {
				lua_pushnil(s);
				return 1;
			}
			for (const double v : *found)
				lua_pushnumber(s, v);
			return 4;
		}

		// A new buffer of 11 f64 per kept triangle, or nil.
		int FacingTriangles(lua_State *s) {
			luaL_checktype(s, 2, LUA_TTABLE);
			core::math::triangles::GroupedMesh streams;
			const std::pair<const char *, uint32_t *> fields[] = {
				{"positions", &streams.Positions},
				{"triangles", &streams.Triangles},
				{"triangleCount", &streams.TriangleCount},
				{"groups", &streams.Groups},
			};
			for (const auto &[name, out] : fields) {
				lua_getfield(s, 2, name);
				*out = U(s, -1);
				lua_pop(s, 1);
			}
			const auto kept = core::math::triangles::Facing(
				B(s, 1), streams, B(s, 3), B(s, 4), N(s, 5), N(s, 6), N(s, 7), N(s, 8)
			);
			if (!kept) {
				lua_pushnil(s);
				return 1;
			}
			void *data = lua_newbuffer(s, kept->size() * 8);
			if (!kept->empty()) std::memcpy(data, kept->data(), kept->size() * 8);
			return 1;
		}

		int Subdivide(lua_State *s) {
			const int64_t count = gk::SubdivideInto(B(s, 1), B(s, 2), B(s, 3), U(s, 4), B(s, 5), U(s, 6));
			if (count < 0) return Answer(s, false);
			lua_pushnumber(s, double(count));
			return 1;
		}
		int Merge(lua_State *s) {
			return Answer(
				s,
				gk::MergeInto(
					B(s, 1), B(s, 2), B(s, 3), U(s, 4), B(s, 5), U(s, 6), B(s, 7), U(s, 8), B(s, 9), U(s, 10)
				)
			);
		}
	}

	void OpenGeometryKernels(lua_State *state) {
		static const luaL_Reg kernels[] = {
			{"Bands", Bands},
			{"Tube", Tube},
			{"Lathe", Lathe},
			{"Cap", Cap},
			{"Stitch", Stitch},
			{"Mirror", Mirror},
			{"Merge", Merge},
			{"Subdivide", Subdivide},
			{"NearestOnTriangles", NearestOnTriangles},
			{"FacingTriangles", FacingTriangles},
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
