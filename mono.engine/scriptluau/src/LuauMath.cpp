// The engine's groups on Luau's `math` table, see `script/MathLibrary.hpp`.
//
// Half of a pair with `scriptjs/src/JsMath.cpp`: this file is only how a Luau
// argument is read and a result pushed. A wrong argument raises.
//
// @tier L10 · shared

#include "LuauBindings.hpp"

#include <engine/script/MathLibrary.hpp>

#include <cmath>
#include <lua.h>
#include <lualib.h>

namespace engine::script {

	namespace {
		class LuauMathCall {
		  public:
			LuauMathCall(lua_State *state, int arity) : State(state), Arity(arity) {}

			bool Absent(int slot) const {
				return lua_isnoneornil(State, slot + 1);
			}
			const core::Vector3 &Vector(int slot) {
				return CheckVector3(State, slot + 1);
			}
			const core::CFrame &Frame(int slot) {
				return CheckCFrame(State, slot + 1);
			}
			double Number(int slot) {
				return luaL_checknumber(State, slot + 1);
			}
			uint32_t Count(int slot) {
				uint64_t out = 0;
				if (!Whole(slot, 4294967295.0, out)) Fail(slot, "a whole number from 0 to 2^32 - 1");
				return uint32_t(out);
			}
			bool Flag(int slot, bool fallback) {
				return Absent(slot) ? fallback : lua_toboolean(State, slot + 1) != 0;
			}
			std::string Text(int slot) {
				return luaL_checkstring(State, slot + 1);
			}

			bool IsBytes(int slot) const {
				return lua_isbuffer(State, slot + 1);
			}
			bool IsTable(int slot) const {
				return lua_istable(State, slot + 1);
			}
			core::math::Bytes Stream(int slot) {
				size_t length = 0;
				void *data = luaL_checkbuffer(State, slot + 1, &length);
				return {static_cast<std::byte *>(data), length};
			}

			bool Whole(int slot, double most, uint64_t &out) const {
				return lua_type(State, slot + 1) == LUA_TNUMBER && WholeAt(slot + 1, most, out);
			}
			bool TryText(int slot, std::string &out) const {
				if (lua_type(State, slot + 1) != LUA_TSTRING) return false;
				out = lua_tostring(State, slot + 1);
				return true;
			}
			template <class T> bool List(int slot, std::vector<T> &out) {
				if (!IsTable(slot)) return false;
				const int length = lua_objlen(State, slot + 1);
				out.resize(size_t(length));
				for (int at = 0; at < length; ++at) {
					lua_rawgeti(State, slot + 1, at + 1);
					const bool read = Element(out[size_t(at)]);
					lua_pop(State, 1);
					if (!read) return false;
				}
				return true;
			}

			int Get(int slot, const char *name) {
				if (!IsTable(slot)) Fail(slot, "a record");
				luaL_checkstack(State, 4, "math");
				lua_rawgetfield(State, slot + 1, name);
				Field = name;
				return lua_gettop(State) - 1;
			}
			void Drop(int count) {
				lua_pop(State, count);
			}

			[[noreturn]] void Fail(int slot, const char *expected) {
				if (slot >= Arity) luaL_errorL(State, "%s: expected %s", Field, expected);
				luaL_argerrorL(State, slot + 1, (std::string("expected ") + expected).c_str());
			}
			[[noreturn]] void Fail(const char *message) {
				luaL_errorL(State, "%s", message);
			}

			void Push(double value) {
				lua_pushnumber(State, value);
			}
			void Push(bool value) {
				lua_pushboolean(State, value);
			}
			void Push(std::string_view value) {
				lua_pushlstring(State, value.data(), value.size());
			}
			void Push(const core::Vector3 &value) {
				*PushVector3(State) = value;
			}
			void Push(const core::CFrame &value) {
				*PushCFrame(State) = value;
			}
			void PushBytes(core::math::ConstBytes bytes) {
				void *out = lua_newbuffer(State, bytes.size());
				if (!bytes.empty()) std::memcpy(out, bytes.data(), bytes.size());
			}

			void NewList(size_t size) {
				luaL_checkstack(State, 4, "math");
				lua_createtable(State, int(size), 0);
			}
			void NewRecord(int fields) {
				luaL_checkstack(State, 4, "math");
				lua_createtable(State, 0, fields);
			}
			void SetItem(size_t index) {
				lua_rawseti(State, -2, int(index) + 1);
			}
			void SetField(const char *name) {
				lua_rawsetfield(State, -2, name);
			}

		  private:
			bool WholeAt(int index, double most, uint64_t &out) const {
				const double value = lua_tonumber(State, index);
				if (!(value >= 0.0) || value > most || std::floor(value) != value) return false;
				out = uint64_t(value);
				return true;
			}

			// One element of a list, on the top of the stack.
			bool Element(core::Vector3 &out) {
				const auto *value =
					static_cast<const core::Vector3 *>(lua_touserdatatagged(State, -1, TAG_VECTOR3));
				if (value == nullptr) return false;
				out = *value;
				return true;
			}
			bool Element(core::CFrame &out) {
				const auto *value =
					static_cast<const core::CFrame *>(lua_touserdatatagged(State, -1, TAG_CFRAME));
				if (value == nullptr) return false;
				out = *value;
				return true;
			}
			bool Element(float &out) {
				if (lua_type(State, -1) != LUA_TNUMBER) return false;
				out = float(lua_tonumber(State, -1));
				return true;
			}
			bool Element(uint32_t &out) {
				uint64_t value = 0;
				if (lua_type(State, -1) != LUA_TNUMBER || !WholeAt(-1, 4294967295.0, value)) return false;
				out = uint32_t(value);
				return true;
			}

			lua_State *State;
			int Arity;
			// The field read last, to name in an error about it.
			const char *Field = "";
		};

		// Leaves exactly `Arity` arguments, so a field read later lands past them.
		template <int (*Body)(LuauMathCall &), int Arity> int EnterMath(lua_State *state) {
			lua_settop(state, Arity);
			LuauMathCall call(state, Arity);
			return Body(call);
		}

		// Fills the `math` table on the top of the stack.
		class LuauMathHost {
		  public:
			explicit LuauMathHost(lua_State *state) : State(state) {}

			template <class Functions> void Group(const char *name, Functions &&functions) {
				lua_newtable(State);
				functions();
				lua_setreadonly(State, -1, 1);
				lua_setfield(State, -2, name);
			}
			template <int (*Body)(LuauMathCall &), int Arity> void Add(const char *name) {
				lua_pushcfunction(State, (EnterMath<Body, Arity>), name);
				lua_setfield(State, -2, name);
			}

		  private:
			lua_State *State;
		};
	}

	void OpenMathLibrary(lua_State *state) {
		lua_getglobal(state, LUA_MATHLIBNAME);
		LuauMathHost host(state);
		mathlib::Install<LuauMathCall>(host);
		lua_pop(state, 1);
	}
}
