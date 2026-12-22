// What a library call that works through a whole table or string costs.
//
// Luau's interrupt runs at calls and loop back-edges, so one `table.sort` of
// sixteen million elements was one step, and a `string.find` whose needle
// nearly matches everywhere was one step that ran for days. Each function here
// is Luau's own, called after its work has been taken from the step budget.
// Work that allocates is charged by the allocator and is not listed.

#include "LuauBindings.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <iterator>
#include <lua.h>
#include <lualib.h>
#include <string_view>

namespace engine::script {

	namespace {
		// A numeric argument as a count, however wrong it is: the library
		// function reports a bad argument itself.
		uint64_t Count(lua_State *state, int index, uint64_t otherwise) {
			if (lua_isnoneornil(state, index)) return otherwise;
			const double value = lua_tonumber(state, index);
			return value > 0.0 ? uint64_t(std::min(value, 4294967296.0)) : 0;
		}

		uint64_t Length(lua_State *state, int index) {
			return lua_istable(state, index) || lua_isbuffer(state, index) || lua_isstring(state, index)
					   ? uint64_t(lua_objlen(state, index))
					   : 0;
		}

		uint64_t Past(uint64_t length, uint64_t position) {
			return length > position ? length - position : 0;
		}

		uint64_t InsertCost(lua_State *state) {
			return lua_gettop(state) < 3 ? 0 : Past(Length(state, 1), Count(state, 2, 0)) / 4;
		}

		uint64_t RemoveCost(lua_State *state) {
			return lua_gettop(state) < 2 ? 0 : Past(Length(state, 1), Count(state, 2, 0)) / 4;
		}

		uint64_t SortCost(lua_State *state) {
			const uint64_t length = Length(state, 1);
			// A comparison function is a call, which is a step of its own.
			if (length < 2 || !lua_istable(state, 1) || !lua_isnoneornil(state, 2)) return length;
			uint64_t work = length;
			for (int item = 1; item <= int(length); item++) {
				const int type = lua_rawgeti(state, 1, item);
				if (type == LUA_TSTRING) work += Length(state, -1) / 32;
				lua_pop(state, 1);
				// The default order refuses a mix, so one look settles it.
				if (type != LUA_TSTRING) break;
			}
			return work * uint64_t(std::bit_width(length));
		}

		uint64_t MoveCost(lua_State *state) {
			return (Past(Count(state, 3, 0), Count(state, 2, 0)) + 1) / 2;
		}

		uint64_t FindInTableCost(lua_State *state) {
			return Past(Length(state, 1), Count(state, 3, 0)) / 2;
		}

		uint64_t WholeTableCost(lua_State *state) {
			return Length(state, 1) / 4;
		}

		uint64_t FillCost(lua_State *state) {
			return Count(state, 4, Length(state, 1)) / 64;
		}

		uint64_t CopyCost(lua_State *state) {
			return Count(state, 5, Length(state, 3)) / 64;
		}

		uint64_t TextCost(lua_State *state) {
			return Length(state, 1) / 8;
		}

		// A long needle can almost match at every position, and `%b` walks to the
		// end from every position. Short patterns are counted by the matcher.
		uint64_t SearchCost(lua_State *state) {
			constexpr uint64_t LONG_NEEDLE = 256, LONG_TEXT = 65536;
			if (lua_type(state, 1) != LUA_TSTRING || lua_type(state, 2) != LUA_TSTRING) return 0;
			size_t needleLength = 0;
			const char *needle = lua_tolstring(state, 2, &needleLength);
			const uint64_t text = Length(state, 1);
			uint64_t cost = needleLength < LONG_NEEDLE ? 0 : text * needleLength / 256;
			if (text >= LONG_TEXT &&
				std::string_view(needle, needleLength).find("%b") != std::string_view::npos)
				cost += text * text / 1024;
			return cost;
		}

		struct BulkFunction {
			const char *Library;
			const char *Name;
			uint64_t (*Cost)(lua_State *state);
		};

		constexpr BulkFunction FUNCTIONS[] = {
			{LUA_TABLIBNAME, "insert", InsertCost},
			{LUA_TABLIBNAME, "remove", RemoveCost},
			{LUA_TABLIBNAME, "sort", SortCost},
			{LUA_TABLIBNAME, "move", MoveCost},
			{LUA_TABLIBNAME, "find", FindInTableCost},
			{LUA_TABLIBNAME, "clear", WholeTableCost},
			{LUA_TABLIBNAME, "concat", WholeTableCost},
			{LUA_TABLIBNAME, "maxn", WholeTableCost},
			{LUA_BUFFERLIBNAME, "fill", FillCost},
			{LUA_BUFFERLIBNAME, "copy", CopyCost},
			{LUA_UTF8LIBNAME, "len", TextCost},
			{LUA_UTF8LIBNAME, "offset", TextCost},
			{LUA_STRLIBNAME, "find", SearchCost},
			{LUA_STRLIBNAME, "match", SearchCost},
			{LUA_STRLIBNAME, "gmatch", SearchCost},
			{LUA_STRLIBNAME, "gsub", SearchCost},
			{LUA_STRLIBNAME, "split", SearchCost},
		};

		// Same frame, same arguments: Luau's function cannot tell it was reached
		// through this one.
		int Charged(lua_State *state) {
			const auto &function = FUNCTIONS[lua_tointeger(state, lua_upvalueindex(1))];
			SpendLuauSteps(state, function.Cost(state));
			lua_pushvalue(state, lua_upvalueindex(2));
			return ContinueAsCFunction(state);
		}
	}

	void ChargeLuauBulkFunctions(lua_State *state) {
		for (int index = 0; index < int(std::size(FUNCTIONS)); index++) {
			const BulkFunction &function = FUNCTIONS[index];
			lua_getglobal(state, function.Library);
			lua_getfield(state, -1, function.Name);
			lua_pushinteger(state, index);
			lua_insert(state, -2);
			// Not a binding, so not one the profiler lists.
			lua_pushcclosurek(state, Charged, function.Name, 2, nullptr);
			lua_setfield(state, -2, function.Name);
			lua_pop(state, 1);
		}
	}
}
