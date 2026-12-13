#include "LuauBindings.hpp"

#include <engine/physics/Wormholes.hpp>
#include <engine/script/DateTime.hpp>
#include <engine/script/RainExposure.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/WorldQueries.hpp>

#include <lualib.h>
#include <new>
#include <string>
#include <string_view>

namespace engine::script {

	namespace {
		int RaycastParamsNew(lua_State *state) {
			void *memory = lua_newuserdatatagged(state, sizeof(RaycastParams), TAG_RAYCAST_PARAMS);
			new (memory) RaycastParams();

			luaL_getmetatable(state, "RaycastParams");
			lua_setmetatable(state, -2);
			return 1;
		}

		void DropRaycastParams(lua_State *, void *memory) {
			static_cast<RaycastParams *>(memory)->~RaycastParams();
		}

		int RaycastParamsIndex(lua_State *state) {
			const RaycastParams &params = CheckRaycastParams(state, 1);
			const std::string_view field = luaL_checkstring(state, 2);
			if (field == QUERY_FILTER_FIELD) {
				lua_createtable(state, static_cast<int>(params.Filtered.size()), 0);
				for (size_t at = 0; at < params.Filtered.size(); at++) {
					PushInstanceValue(state, params.Filtered[at]);
					lua_rawseti(state, -2, static_cast<int>(at) + 1);
				}
				return 1;
			}
			const ScriptValue value = ReadQueryField(params, field);
			if (value.Tag == ValueTag::Nil)
				luaL_errorL(state, "RaycastParams has no member '%s'", std::string(field).c_str());
			PushScriptValue(state, value);
			return 1;
		}

		int RaycastParamsNewIndex(lua_State *state) {
			RaycastParams &params = CheckRaycastParams(state, 1);
			const std::string_view field = luaL_checkstring(state, 2);
			if (field == QUERY_FILTER_FIELD) {
				luaL_checktype(state, 3, LUA_TTABLE);
				if (static_cast<size_t>(lua_objlen(state, 3)) > physics::MAXIMUM_QUERY_SET)
					luaL_errorL(state, "%s", "FilterDescendantsInstances names at most 4096 instances");
				ReadInstanceArrayArgument(state, 3, params.Filtered);
				return 0;
			}
			ScriptValue value;
			CodecStatus why = CodecStatus::Ok;
			if (!lua_isnil(state, 3) && !lua_isboolean(state, 3) && !lua_isstring(state, 3))
				luaL_errorL(state, "RaycastParams.%s cannot hold that", std::string(field).c_str());
			(void)ReadScriptValue(state, 3, value, 0, why);
			const std::string refused = WriteQueryField(*ContextOf(state).World, params, field, value);
			if (!refused.empty()) luaL_errorL(state, "%s", refused.c_str());
			return 0;
		}

		// `workspace:GetRainExposure(position)` -> number
		//
		// 1 when rain falling in this world reaches `position`, 0 under a
		// roof: one ray up against the fall. See `script::RainExposureAt`.
		int WorkspaceGetRainExposure(lua_State *state) {
			LuauContext &context = UpvalueContext(state);
			lua_pushnumber(state, script::RainExposureAt(*context.World, CheckVector3(state, 2)));
			return 1;
		}

		// `workspace:GetWormholeArm(origin, direction)`
		//
		// Where a camera arm from `origin` along `direction` (whose length is
		// the arm's) goes through the first wormhole mouth it enters, or nil
		// when it enters none. A table with `EntryDistance`, `Exits`, and when
		// it exits `ExitPosition`, `ExitDirection` and `ExitLength`; an arm
		// leaving into another world adds `ExitWorld` and, once that world has
		// answered, `FarDistance`. See `physics::AskWormholeArm`. A camera
		// script casts the arm in two pieces from it, so occlusion follows the
		// arm the way the eye is carried.
		int WorkspaceGetWormholeArm(lua_State *state) {
			LuauContext &context = UpvalueContext(state);
			const core::Vector3 origin = CheckVector3(state, 2);
			const core::Vector3 travel = CheckVector3(state, 3);
			const auto arm = physics::AskWormholeArm(*context.World, origin, origin + travel);
			if (!arm.has_value()) {
				lua_pushnil(state);
				return 1;
			}
			lua_newtable(state);
			lua_pushnumber(state, arm->EntryDistance);
			lua_setfield(state, -2, "EntryDistance");
			lua_pushboolean(state, arm->Exits);
			lua_setfield(state, -2, "Exits");
			if (arm->Exits) {
				*PushVector3(state) = arm->ExitPosition;
				lua_setfield(state, -2, "ExitPosition");
				*PushVector3(state) = arm->ExitDirection;
				lua_setfield(state, -2, "ExitDirection");
				lua_pushnumber(state, arm->ExitLength);
				lua_setfield(state, -2, "ExitLength");
			}
			if (arm->ExitWorld.IsValid()) {
				const std::string_view world = arm->ExitWorld.Text();
				lua_pushlstring(state, world.data(), world.size());
				lua_setfield(state, -2, "ExitWorld");
			}
			if (arm->FarDistance) {
				lua_pushnumber(state, *arm->FarDistance);
				lua_setfield(state, -2, "FarDistance");
			}
			return 1;
		}
	}

	RaycastParams &CheckRaycastParams(lua_State *state, int index) {
		void *value = lua_touserdatatagged(state, index, TAG_RAYCAST_PARAMS);
		if (value == nullptr) luaL_typeerrorL(state, index, "RaycastParams");
		return *static_cast<RaycastParams *>(value);
	}

	namespace {
		// `workspace:GetServerTimeNow()` - the authority's Unix seconds. On a
		// client that is the server's `world::ServerClock`, as replication last
		// delivered it.
		int WorkspaceGetServerTimeNow(lua_State *state) {
			const LuauContext &context = ContextOf(state);
			lua_pushnumber(state, UnixNow(*context.World, context.Clock));
			return 1;
		}
	}

	void OpenQueries(lua_State *state) {
		LuauContext &context = ContextOf(state);

		lua_setuserdatadtor(state, TAG_RAYCAST_PARAMS, DropRaycastParams);
		luaL_newmetatable(state, "RaycastParams");
		lua_pushcfunction(state, RaycastParamsIndex, "__index");
		lua_setfield(state, -2, "__index");
		lua_pushcfunction(state, RaycastParamsNewIndex, "__newindex");
		lua_setfield(state, -2, "__newindex");
		lua_pushstring(state, "RaycastParams");
		lua_setfield(state, -2, "__metatable");
		lua_pushstring(state, "RaycastParams");
		lua_setfield(state, -2, "__type");
		lua_pop(state, 1);

		lua_newtable(state);
		lua_pushcfunction(state, RaycastParamsNew, "new");
		lua_setfield(state, -2, "new");
		lua_setglobal(state, "RaycastParams");

		// On the Workspace's own method table, because `workspace:Raycast` is
		// where Roblox puts it - a query is against a scene and not against a
		// part, so it must not appear on every instance. `OpenWorkspace`
		// creates that table and `LuauBindings.hpp` states that this runs after it.
		lua_getfield(state, LUA_REGISTRYINDEX, "engine.workspace.methods");

		// One table, one row per method, one loop. Written out as a table rather
		// than copies of the same four lines so that another method is a row
		// here and cannot be the one that forgets its upvalue - which is the
		// mistake that makes a method throw "attempt to index nil" a long way
		// from this file.
		const struct {
			const char *Name;
			lua_CFunction Function;
		} methods[] = {
			{"GetWormholeArm", WorkspaceGetWormholeArm},
			{"GetRainExposure", WorkspaceGetRainExposure},
			{"GetServerTimeNow", WorkspaceGetServerTimeNow},
		};

		for (const auto &method : methods) {
			lua_pushlightuserdata(state, &context);
			lua_pushcclosure(state, method.Function, method.Name, 1);
			lua_setfield(state, -2, method.Name);
		}
		InstallLuauServiceMethods(state, WorkspaceQueryMethods());

		lua_pop(state, 1);
	}
}
