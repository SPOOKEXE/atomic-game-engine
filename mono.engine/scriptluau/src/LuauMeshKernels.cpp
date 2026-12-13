// The `MeshKernels` global, in Luau.
//
// Half of a pair with `scriptjs/src/JsMeshKernels.cpp`. The kernels are in
// `script/MeshKernels.hpp`; this file turns `buffer` arguments into byte spans
// and the kernel's `bool` back into a Luau boolean. A wrong argument type
// raises; a stream too short for the count returns false and writes nothing.
//
// @tier L10 · shared

#include "LuauBindings.hpp"

#include <engine/core/math/MeshBuffers.hpp>
#include <engine/core/math/Streams.hpp>

#include <cmath>
#include <lua.h>
#include <lualib.h>
#include <string_view>

namespace engine::script {

	namespace {
		namespace mk = core::math::streams;
		namespace mb = core::math::mesh;

		core::math::Bytes Stream(lua_State *state, int index) {
			size_t length = 0;
			void *data = luaL_checkbuffer(state, index, &length);
			return {static_cast<std::byte *>(data), length};
		}

		// An absent or nil stream is `nullopt`; anything else must be a buffer.
		std::optional<core::math::ConstBytes> OptionalStream(lua_State *state, int index) {
			if (lua_isnoneornil(state, index)) return std::nullopt;
			return Stream(state, index);
		}

		// A count, stride or width: a whole number in u32 range.
		uint32_t Count(lua_State *state, int index) {
			const double value = luaL_checknumber(state, index);
			if (!(value >= 0.0) || value > 4294967295.0 || std::floor(value) != value) {
				luaL_argerrorL(state, index, "expected a whole number from 0 to 2^32 - 1");
			}
			return static_cast<uint32_t>(value);
		}

		int Answer(lua_State *state, bool ok) {
			lua_pushboolean(state, ok);
			return 1;
		}

		int Axpy(lua_State *state) {
			return Answer(
				state,
				mk::Axpy(
					Stream(state, 1), float(luaL_checknumber(state, 2)), Stream(state, 3), Count(state, 4)
				)
			);
		}

		int WeightedAxpy(lua_State *state) {
			return Answer(
				state,
				mk::WeightedAxpy(
					Stream(state, 1), Stream(state, 2), Stream(state, 3), Count(state, 4), Count(state, 5)
				)
			);
		}

		int Transform(lua_State *state) {
			return Answer(
				state,
				mb::Skin(
					Stream(state, 1),
					Stream(state, 2),
					Stream(state, 3),
					Stream(state, 4),
					Stream(state, 5),
					Count(state, 6)
				)
			);
		}

		int Normals(lua_State *state) {
			return Answer(
				state,
				mb::Normals(
					Stream(state, 1),
					Stream(state, 2),
					Stream(state, 3),
					OptionalStream(state, 4),
					Count(state, 5)
				)
			);
		}

		// `adjacency` is `{offsets, neighbours}`, or the same two named.
		int Laplacian(lua_State *state) {
			const core::math::Bytes out = Stream(state, 1);
			const core::math::Bytes positions = Stream(state, 2);
			luaL_checktype(state, 3, LUA_TTABLE);
			lua_rawgeti(state, 3, 1);
			if (lua_isnil(state, -1)) {
				lua_pop(state, 1);
				lua_getfield(state, 3, "offsets");
			}
			lua_rawgeti(state, 3, 2);
			if (lua_isnil(state, -1)) {
				lua_pop(state, 1);
				lua_getfield(state, 3, "neighbours");
			}
			if (!lua_isbuffer(state, -2) || !lua_isbuffer(state, -1)) {
				luaL_argerrorL(state, 3, "expected {offsets: buffer, neighbours: buffer}");
			}
			const core::math::Bytes offsets = Stream(state, -2);
			const core::math::Bytes neighbours = Stream(state, -1);
			const std::optional<core::math::ConstBytes> mask = OptionalStream(state, 4);
			const uint32_t iterations = Count(state, 5);
			const float amount = float(luaL_checknumber(state, 6));
			return Answer(state, mb::Smooth(out, positions, offsets, neighbours, mask, iterations, amount));
		}

		int Gather(lua_State *state) {
			return Answer(
				state, mk::Gather(Stream(state, 1), Stream(state, 2), Stream(state, 3), Count(state, 4))
			);
		}

		// `{ offset, stride, type }`, type one of "u8", "u16", "u32", "f32".
		mk::Field FieldArgument(lua_State *state, int index) {
			luaL_checktype(state, index, LUA_TTABLE);
			mk::Field field;
			auto whole = [&](const char *name, uint64_t &out) {
				lua_getfield(state, index, name);
				const double value = luaL_checknumber(state, -1);
				if (!(value >= 0.0) || value > 9007199254740992.0 || std::floor(value) != value)
					luaL_argerrorL(state, index, "offset and stride must be whole numbers from 0");
				out = uint64_t(value);
				lua_pop(state, 1);
			};
			whole("offset", field.Offset);
			whole("stride", field.Stride);
			lua_getfield(state, index, "type");
			const std::string_view type = luaL_checkstring(state, -1);
			if (type == "u8")
				field.Type = mk::FieldType::U8;
			else if (type == "u16")
				field.Type = mk::FieldType::U16;
			else if (type == "u32")
				field.Type = mk::FieldType::U32;
			else if (type == "f32")
				field.Type = mk::FieldType::F32;
			else
				luaL_argerrorL(state, index, "type must be \"u8\", \"u16\", \"u32\" or \"f32\"");
			lua_pop(state, 1);
			return field;
		}

		int Interleave(lua_State *state) {
			const core::math::Bytes out = Stream(state, 1);
			const mk::Field to = FieldArgument(state, 2);
			const core::math::Bytes input = Stream(state, 3);
			const mk::Field from = FieldArgument(state, 4);
			const uint32_t components = Count(state, 5), count = Count(state, 6);
			const std::optional<core::math::ConstBytes> indices = OptionalStream(state, 7);
			const uint32_t indexOffset = lua_isnoneornil(state, 8) ? 0 : Count(state, 8);
			const double multiply = luaL_optnumber(state, 9, 1.0), divide = luaL_optnumber(state, 10, 1.0);
			return Answer(
				state,
				mk::Interleave(
					out, to, input, from, components, count, indices, indexOffset, multiply, divide
				)
			);
		}

		int InnerDepth(lua_State *state) {
			return Answer(
				state,
				mb::Depth(
					Stream(state, 1),
					Stream(state, 2),
					Stream(state, 3),
					Stream(state, 4),
					Count(state, 5),
					Count(state, 6),
					Stream(state, 7),
					luaL_checknumber(state, 8),
					luaL_checknumber(state, 9),
					luaL_checknumber(state, 10)
				)
			);
		}

		int Scatter(lua_State *state) {
			return Answer(
				state, mk::Scatter(Stream(state, 1), Stream(state, 2), Stream(state, 3), Count(state, 4))
			);
		}
	}

	void OpenMeshKernels(lua_State *state) {
		static const luaL_Reg kernels[] = {
			{"Axpy", Axpy},
			{"WeightedAxpy", WeightedAxpy},
			{"Transform", Transform},
			{"Normals", Normals},
			{"Laplacian", Laplacian},
			{"Gather", Gather},
			{"Scatter", Scatter},
			{"Interleave", Interleave},
			{"InnerDepth", InnerDepth},
		};
		lua_createtable(state, 0, std::size(kernels));
		for (const luaL_Reg &kernel : kernels) {
			lua_pushcfunction(state, kernel.func, kernel.name);
			lua_setfield(state, -2, kernel.name);
		}
		lua_setreadonly(state, -1, 1);
		lua_setglobal(state, "MeshKernels");
	}
}
