// The `Spline` datatype, in Luau.
//
// Half of a pair with `scriptjs/src/JsSpline.cpp`. The curve is
// `core::Spline`, a fixed-size value held inline in a tagged userdata, so it
// needs no destructor. Immutable, like `NumberSequence`.
//
//   Spline.new(points: { Vector3 }, kind: Enum.SplineKind | string?, closed: boolean?)
//
// Fields Kind, Closed, Points, Length and SegmentCount; methods Position,
// Tangent, FrameAt, PositionAtDistance, ParameterAtDistance,
// DistanceAtParameter, ClosestParameter and Sample.
//
// @tier L10 · shared

#include "LuauBindings.hpp"

#include <engine/core/types/Spline.hpp>
#include <engine/script/LuauTags.hpp>

#include <algorithm>
#include <cmath>
#include <lua.h>
#include <lualib.h>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {

	namespace {
		using core::Spline;
		using core::SplineKind;
		using core::Vector3;

		constexpr const char *METATABLE = "Spline";

		Spline &CheckSpline(lua_State *state, int index) {
			void *value = lua_touserdatatagged(state, index, TAG_SPLINE);
			if (value == nullptr) luaL_typeerrorL(state, index, "Spline");
			return *static_cast<Spline *>(value);
		}

		void PushSpline(lua_State *state, const Spline &spline) {
			*static_cast<Spline *>(NewTypedUserdata(state, sizeof(Spline), TAG_SPLINE, METATABLE)) = spline;
		}

		float Parameter(lua_State *state, int index) {
			return float(luaL_checknumber(state, index));
		}

		int New(lua_State *state) {
			luaL_checktype(state, 1, LUA_TTABLE);
			std::vector<Vector3> points;
			const int count = lua_objlen(state, 1);
			for (int i = 1; i <= count; ++i) {
				lua_rawgeti(state, 1, i);
				points.push_back(CheckVector3(state, -1));
				lua_pop(state, 1);
			}
			SplineKind kind = SplineKind::CatmullRom;
			core::Name member;
			if (!lua_isnoneornil(state, 2)) {
				if (!ReadEnumValue(state, 2, core::Name("SplineKind"), member))
					luaL_argerrorL(state, 2, "expected an Enum.SplineKind or its name");
				for (size_t k = 0; k < core::SPLINE_KIND_COUNT; ++k)
					if (core::Describe(SplineKind(k)) == member.Text()) kind = SplineKind(k);
			}
			const char *failure = nullptr;
			const auto spline = Spline::Make(kind, points, luaL_optboolean(state, 3, false), failure);
			if (!spline) luaL_errorL(state, "Spline.new: %s", failure);
			PushSpline(state, *spline);
			return 1;
		}

		int PositionOf(lua_State *state) {
			*PushVector3(state) = CheckSpline(state, 1).Position(Parameter(state, 2));
			return 1;
		}

		int TangentOf(lua_State *state) {
			*PushVector3(state) = CheckSpline(state, 1).Tangent(Parameter(state, 2));
			return 1;
		}

		int FrameAt(lua_State *state) {
			const Spline &spline = CheckSpline(state, 1);
			const Vector3 up = lua_isnoneornil(state, 3) ? Vector3(0, 1, 0) : CheckVector3(state, 3);
			*PushCFrame(state) = spline.FrameAt(Parameter(state, 2), up);
			return 1;
		}

		int PositionAtDistance(lua_State *state) {
			const Spline &spline = CheckSpline(state, 1);
			*PushVector3(state) = spline.Position(spline.ParameterAtDistance(Parameter(state, 2)));
			return 1;
		}

		int ParameterAtDistance(lua_State *state) {
			lua_pushnumber(state, CheckSpline(state, 1).ParameterAtDistance(Parameter(state, 2)));
			return 1;
		}

		int DistanceAtParameter(lua_State *state) {
			lua_pushnumber(state, CheckSpline(state, 1).DistanceAtParameter(Parameter(state, 2)));
			return 1;
		}

		int ClosestParameter(lua_State *state) {
			lua_pushnumber(state, CheckSpline(state, 1).ClosestParameter(CheckVector3(state, 2)));
			return 1;
		}

		// `count` points evenly spaced by arc length, both ends included.
		int Sample(lua_State *state) {
			const Spline &spline = CheckSpline(state, 1);
			const double count = luaL_checknumber(state, 2);
			if (!(count >= 2) || count > 100000 || std::floor(count) != count)
				luaL_argerrorL(state, 2, "expected a whole number from 2 to 100000");
			lua_createtable(state, int(count), 0);
			for (int i = 0; i < int(count); ++i) {
				const float distance = spline.Length() * float(i) / float(count - 1);
				*PushVector3(state) = spline.Position(spline.ParameterAtDistance(distance));
				lua_rawseti(state, -2, i + 1);
			}
			return 1;
		}

		int Index(lua_State *state) {
			const Spline &spline = CheckSpline(state, 1);
			const std::string_view field = luaL_checkstring(state, 2);
			if (field == "Kind") {
				PushEnumItem(state, core::Name("SplineKind"), core::Name(core::Describe(spline.Kind)));
				return 1;
			}
			if (field == "Closed") {
				lua_pushboolean(state, spline.Closed);
				return 1;
			}
			if (field == "Length") {
				lua_pushnumber(state, spline.Length());
				return 1;
			}
			if (field == "SegmentCount") {
				lua_pushnumber(state, double(spline.SegmentCount()));
				return 1;
			}
			if (field == "Points") {
				lua_createtable(state, spline.Count, 0);
				for (int i = 0; i < spline.Count; ++i) {
					*PushVector3(state) = spline.Points[size_t(i)];
					lua_rawseti(state, -2, i + 1);
				}
				return 1;
			}
			static const luaL_Reg METHODS[] = {
				{"Position", PositionOf},
				{"Tangent", TangentOf},
				{"FrameAt", FrameAt},
				{"PositionAtDistance", PositionAtDistance},
				{"ParameterAtDistance", ParameterAtDistance},
				{"DistanceAtParameter", DistanceAtParameter},
				{"ClosestParameter", ClosestParameter},
				{"Sample", Sample},
			};
			for (const luaL_Reg &method : METHODS) {
				if (field == method.name) {
					lua_pushcfunction(state, method.func, method.name);
					return 1;
				}
			}
			luaL_errorL(state, "Spline has no member '%s'", std::string(field).c_str());
		}

		int Equal(lua_State *state) {
			lua_pushboolean(state, CheckSpline(state, 1) == CheckSpline(state, 2));
			return 1;
		}

		int ToString(lua_State *state) {
			const Spline &spline = CheckSpline(state, 1);
			const std::string text = "Spline(" + std::string(core::Describe(spline.Kind)) + ", " +
									 std::to_string(spline.Count) + " points" +
									 (spline.Closed ? ", closed)" : ")");
			lua_pushlstring(state, text.data(), text.size());
			return 1;
		}
	}

	void OpenSpline(lua_State *state) {
		luaL_newmetatable(state, METATABLE);
		lua_pushcfunction(state, Index, "__index");
		lua_setfield(state, -2, "__index");
		lua_pushcfunction(state, Equal, "__eq");
		lua_setfield(state, -2, "__eq");
		lua_pushcfunction(state, ToString, "__tostring");
		lua_setfield(state, -2, "__tostring");
		lua_pushstring(state, METATABLE);
		lua_setfield(state, -2, "__type");
		lua_pushstring(state, METATABLE);
		lua_setfield(state, -2, "__metatable");
		lua_pop(state, 1);

		lua_createtable(state, 0, 1);
		lua_pushcfunction(state, New, "new");
		lua_setfield(state, -2, "new");
		lua_setreadonly(state, -1, 1);
		lua_setglobal(state, "Spline");
	}
}
