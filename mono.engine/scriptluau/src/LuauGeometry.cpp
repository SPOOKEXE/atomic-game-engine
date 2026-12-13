// The `Triangle` global, in Luau.
//
// Half of a pair with `scriptjs/src/JsGeometry.cpp`. The math is in
// `script/Geometry.hpp`; this file reads `Vector3` and `buffer` arguments and
// pushes the answers. A tree is a plain `buffer`; a buffer that is not one
// raises rather than reading out of range.
//
// @tier L10 · shared

#include "LuauBindings.hpp"

#include <engine/core/math/Raycast.hpp>
#include <engine/core/math/TriangleTree.hpp>
#include <engine/core/math/Triangles.hpp>

#include <cmath>
#include <cstring>
#include <iterator>
#include <lua.h>
#include <lualib.h>

namespace engine::script {

	namespace {
		namespace geo = core::math::tree;
		using core::Vector3;

		core::math::ConstBytes Stream(lua_State *state, int index) {
			size_t length = 0;
			const void *data = luaL_checkbuffer(state, index, &length);
			return {static_cast<const std::byte *>(data), length};
		}

		core::math::ConstBytes Tree(lua_State *state, int index) {
			const core::math::ConstBytes tree = Stream(state, index);
			if (!geo::IsTree(tree)) luaL_argerrorL(state, index, "expected a tree from Triangle.BuildTree");
			return tree;
		}

		float Limit(lua_State *state, int index) {
			return float(luaL_optnumber(state, index, HUGE_VAL));
		}

		Vector3 Vec(lua_State *state, int index) {
			return CheckVector3(state, index);
		}

		void PushVector(lua_State *state, const Vector3 &value) {
			*PushVector3(state) = value;
		}

		// { Triangle, Distance, Position, A, B, C }; Triangle counts from 0,
		// like the index stream.
		void PushHit(lua_State *state, const geo::Hit &hit) {
			lua_createtable(state, 0, 6);
			lua_pushnumber(state, hit.Triangle);
			lua_setfield(state, -2, "Triangle");
			lua_pushnumber(state, hit.Distance);
			lua_setfield(state, -2, "Distance");
			PushVector(state, hit.Position);
			lua_setfield(state, -2, "Position");
			lua_pushnumber(state, hit.Weights.A);
			lua_setfield(state, -2, "A");
			lua_pushnumber(state, hit.Weights.B);
			lua_setfield(state, -2, "B");
			lua_pushnumber(state, hit.Weights.C);
			lua_setfield(state, -2, "C");
		}

		int ClosestBarycentric(lua_State *state) {
			const core::math::Barycentric w =
				core::math::triangles::Closest(Vec(state, 1), {Vec(state, 2), Vec(state, 3), Vec(state, 4)})
					.Weights;
			lua_pushnumber(state, w.A);
			lua_pushnumber(state, w.B);
			lua_pushnumber(state, w.C);
			return 3;
		}

		int Closest(lua_State *state) {
			const Vector3 p = Vec(state, 1), a = Vec(state, 2), b = Vec(state, 3), c = Vec(state, 4);
			const core::math::Barycentric w = core::math::triangles::Closest(p, {a, b, c}).Weights;
			const Vector3 q = core::math::triangles::Evaluate({a, b, c}, w);
			PushVector(state, q);
			lua_pushnumber(state, w.A);
			lua_pushnumber(state, w.B);
			lua_pushnumber(state, w.C);
			lua_pushnumber(state, (q - p).MagnitudeSquared());
			return 5;
		}

		int Evaluate(lua_State *state) {
			const core::math::Barycentric w{
				float(luaL_checknumber(state, 4)),
				float(luaL_checknumber(state, 5)),
				float(luaL_checknumber(state, 6))
			};
			PushVector(
				state, core::math::triangles::Evaluate({Vec(state, 1), Vec(state, 2), Vec(state, 3)}, w)
			);
			return 1;
		}

		int Normal(lua_State *state) {
			PushVector(state, core::math::triangles::Normal({Vec(state, 1), Vec(state, 2), Vec(state, 3)}));
			return 1;
		}

		int Area(lua_State *state) {
			lua_pushnumber(state, core::math::triangles::Area({Vec(state, 1), Vec(state, 2), Vec(state, 3)}));
			return 1;
		}

		int Raycast(lua_State *state) {
			const auto hit = core::math::raycast::Triangle(
				{Vec(state, 1), Vec(state, 2)},
				{Vec(state, 3), Vec(state, 4), Vec(state, 5)},
				Limit(state, 6),
				luaL_optboolean(state, 7, true)
			);
			if (!hit) return 0;
			lua_pushnumber(state, hit->Distance);
			lua_pushnumber(state, hit->Weights.A);
			lua_pushnumber(state, hit->Weights.B);
			lua_pushnumber(state, hit->Weights.C);
			return 4;
		}

		int BuildTree(lua_State *state) {
			const double count = luaL_checknumber(state, 3);
			if (!(count >= 0.0) || count > 4294967295.0 || std::floor(count) != count)
				luaL_argerrorL(state, 3, "expected a whole number from 0 to 2^32 - 1");
			const auto tree = geo::Build(Stream(state, 1), Stream(state, 2), uint32_t(count));
			if (!tree) return 0;
			void *out = lua_newbuffer(state, tree->size());
			std::memcpy(out, tree->data(), tree->size());
			return 1;
		}

		int TreeTriangleCount(lua_State *state) {
			lua_pushnumber(state, geo::TriangleCount(Tree(state, 1)));
			return 1;
		}

		int CastTree(lua_State *state) {
			const auto hit = geo::Cast(
				Tree(state, 1), Vec(state, 2), Vec(state, 3), Limit(state, 4), luaL_optboolean(state, 5, true)
			);
			if (!hit) return 0;
			PushHit(state, *hit);
			return 1;
		}

		int CastTreeAll(lua_State *state) {
			const auto hits = geo::CastAll(
				Tree(state, 1), Vec(state, 2), Vec(state, 3), Limit(state, 4), luaL_optboolean(state, 5, true)
			);
			lua_createtable(state, int(hits.size()), 0);
			for (size_t i = 0; i < hits.size(); ++i) {
				PushHit(state, hits[i]);
				lua_rawseti(state, -2, int(i + 1));
			}
			return 1;
		}

		int NearestInTree(lua_State *state) {
			const auto hit = geo::Closest(Tree(state, 1), Vec(state, 2), Limit(state, 3));
			if (!hit) return 0;
			PushHit(state, *hit);
			return 1;
		}
	}

	void OpenGeometry(lua_State *state) {
		static const luaL_Reg functions[] = {
			{"ClosestBarycentric", ClosestBarycentric},
			{"Closest", Closest},
			{"Evaluate", Evaluate},
			{"Normal", Normal},
			{"Area", Area},
			{"Raycast", Raycast},
			{"BuildTree", BuildTree},
			{"TreeTriangleCount", TreeTriangleCount},
			{"CastTree", CastTree},
			{"CastTreeAll", CastTreeAll},
			{"NearestInTree", NearestInTree},
		};
		lua_createtable(state, 0, int(std::size(functions)));
		for (const luaL_Reg &function : functions) {
			lua_pushcfunction(state, function.func, function.name);
			lua_setfield(state, -2, function.name);
		}
		lua_setreadonly(state, -1, 1);
		lua_setglobal(state, "Triangle");
	}
}
