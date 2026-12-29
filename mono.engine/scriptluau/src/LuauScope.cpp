// Native cleanup scopes for Luau.
//
// The shared ScopeTable records only lifetime and order. Registry references
// and calls into Luau stay here, which keeps the VM boundary explicit.

#include "LuauBindings.hpp"

#include <engine/core/Log.hpp>

#include <lualib.h>
#include <new>
#include <string>
#include <vector>

namespace engine::script {

	namespace {
		struct ScopePayload {
			ScopeHandle Handle;
			CallbackRef ErrorHandler = 0;
		};

		ScopePayload &CheckScope(lua_State *state, int index) {
			void *memory = lua_touserdatatagged(state, index, TAG_SCOPE);
			if (memory == nullptr) {
				luaL_typeerrorL(state, index, "Scope");
			}
			return *static_cast<ScopePayload *>(memory);
		}

		void
		ReportFailure(lua_State *state, ScopePayload &scope, const char *operation, std::string message) {
			if (scope.ErrorHandler != 0) {
				PushLuauValue(state, scope.ErrorHandler);
				lua_pushlstring(state, message.data(), message.size());
				if (CallLuauValue(state, 1, 0, 0) == LUA_OK) {
					return;
				}
				const char *handlerError = ErrorText(state, -1);
				ENGINE_WARN(
					"[script] Scope error handler failed while handling {}: {}",
					operation,
					handlerError != nullptr ? handlerError : "non-string error"
				);
				lua_pop(state, 1);
			}
			ENGINE_WARN("[script] Scope {} failed: {}", operation, message);
		}

		void RunCallback(lua_State *state, ScopePayload &scope, CallbackRef reference) {
			PushLuauValue(state, reference);
			if (CallLuauValue(state, 0, 0, 0) != LUA_OK) {
				const char *message = ErrorText(state, -1);
				ReportFailure(
					state, scope, "callback cleanup", message != nullptr ? message : "non-string error"
				);
				lua_pop(state, 1);
			}
			ReleaseLuauValue(state, reference);
		}

		void CancelThread(lua_State *state, LuauContext &context, CallbackRef reference) {
			PushLuauValue(state, reference);
			if (lua_isthread(state, -1)) {
				lua_State *thread = lua_tothread(state, -1);
				const auto found = context.Threads.find(thread);
				if (found != context.Threads.end() && context.Tasks.Cancel(found->second)) {
					context.WaitTicks.erase(thread);
					context.PendingArguments.erase(thread);
					ReleaseLuauValue(state, found->second);
					context.Threads.erase(found);
				}
			}
			lua_pop(state, 1);
			ReleaseLuauValue(state, reference);
		}

		// Puts `object[name]` on the stack for the object on top of it, or nil when
		// it has no such member. A connection, like every engine value, raises for a
		// name it does not know, and here that only means to try the next one.
		void PushMethod(lua_State *state, const char *name) {
			const int object = lua_absindex(state, -1);
			lua_pushcfunction(
				state,
				[](lua_State *inner) {
					lua_gettable(inner, 1);
					return 1;
				},
				"ScopeMethod"
			);
			lua_pushvalue(state, object);
			lua_pushstring(state, name);
			if (lua_pcall(state, 2, 1, 0) != LUA_OK) {
				lua_pop(state, 1);
				lua_pushnil(state);
			}
		}

		void RunObject(lua_State *state, ScopePayload &scope, CallbackRef reference) {
			static constexpr const char *METHODS[] = {"Destroy", "Disconnect", "Cancel"};
			if (!PushLuauValue(state, reference)) {
				lua_pop(state, 1);
				return;
			}
			for (const char *method : METHODS) {
				PushMethod(state, method);
				if (lua_isnil(state, -1)) {
					lua_pop(state, 1);
					continue;
				}
				lua_pushvalue(state, -2);
				if (CallLuauValue(state, 1, 0, 0) != LUA_OK) {
					const char *message = ErrorText(state, -1);
					ReportFailure(state, scope, method, message != nullptr ? message : "non-string error");
					lua_pop(state, 1);
				}
				lua_pop(state, 1);
				ReleaseLuauValue(state, reference);
				return;
			}
			lua_pop(state, 1);
			ReleaseLuauValue(state, reference);
			ENGINE_WARN("[script] Scope ignored an object without Destroy, Disconnect, or Cancel");
		}

		void Dispose(lua_State *state, ScopePayload &scope, std::vector<ScopeItem> &items) {
			LuauContext &context = ContextOf(state);
			for (auto item = items.rbegin(); item != items.rend(); ++item) {
				switch (item->Kind) {
				case ScopeItemKind::Callback:
					RunCallback(state, scope, static_cast<CallbackRef>(item->Value));
					break;
				case ScopeItemKind::Task:
					CancelThread(state, context, static_cast<CallbackRef>(item->Value));
					break;
				case ScopeItemKind::Custom:
					RunObject(state, scope, static_cast<CallbackRef>(item->Value));
					break;
				default:
					break;
				}
			}
		}

		ScopeItem RetainItem(lua_State *state, int index) {
			ScopeItem item;
			if (lua_isfunction(state, index)) {
				item.Kind = ScopeItemKind::Callback;
			} else if (lua_isthread(state, index)) {
				item.Kind = ScopeItemKind::Task;
			} else {
				item.Kind = ScopeItemKind::Custom;
			}
			lua_pushvalue(state, index);
			item.Value = static_cast<uint64_t>(RetainLuauValue(state, -1));
			lua_pop(state, 1);
			return item;
		}

		int ScopeAdd(lua_State *state) {
			ScopePayload &scope = CheckScope(state, 1);
			if (!ContextOf(state).Scopes.IsAlive(scope.Handle)) {
				luaL_errorL(state, "Scope is destroyed");
				return 0;
			}
			luaL_checkany(state, 2);
			const ScopeItem item = RetainItem(state, 2);
			ContextOf(state).Scopes.Add(scope.Handle, item);
			lua_pushvalue(state, 1);
			return 1;
		}

		int ScopeAddBulk(lua_State *state) {
			ScopePayload &scope = CheckScope(state, 1);
			if (!ContextOf(state).Scopes.IsAlive(scope.Handle)) {
				luaL_errorL(state, "Scope is destroyed");
				return 0;
			}
			const int first = lua_istable(state, 2) ? 2 : 1;
			const int last = lua_istable(state, 2) ? lua_objlen(state, 2) : lua_gettop(state) - 1;
			for (int index = 1; index <= last; index++) {
				if (first == 2) {
					lua_rawgeti(state, 2, index);
				} else {
					lua_pushvalue(state, index + 1);
				}
				const ScopeItem item = RetainItem(state, -1);
				lua_pop(state, 1);
				ContextOf(state).Scopes.Add(scope.Handle, item);
			}
			lua_pushvalue(state, 1);
			return 1;
		}

		int ScopeRemove(lua_State *state) {
			ScopePayload &scope = CheckScope(state, 1);
			LuauContext &context = ContextOf(state);
			for (const ScopeItem item : context.Scopes.Items(scope.Handle)) {
				const bool live = PushLuauValue(state, static_cast<CallbackRef>(item.Value));
				const bool same = live && lua_rawequal(state, -1, 2) != 0;
				lua_pop(state, 1);
				if (!same) continue;
				const bool removed = context.Scopes.Remove(scope.Handle, item);
				if (removed) ReleaseLuauValue(state, static_cast<CallbackRef>(item.Value));
				lua_pushboolean(state, removed);
				return 1;
			}
			lua_pushboolean(state, 0);
			return 1;
		}

		int ScopeClean(lua_State *state) {
			ScopePayload &scope = CheckScope(state, 1);
			std::vector<ScopeItem> items;
			if (ContextOf(state).Scopes.Clean(scope.Handle, items)) {
				Dispose(state, scope, items);
			}
			lua_pushboolean(state, 1);
			return 1;
		}

		int ScopeDestroy(lua_State *state) {
			ScopePayload &scope = CheckScope(state, 1);
			std::vector<ScopeItem> items;
			if (ContextOf(state).Scopes.Destroy(scope.Handle, items)) {
				Dispose(state, scope, items);
			}
			lua_pushboolean(state, 1);
			return 1;
		}

		int ScopeIsAlive(lua_State *state) {
			const ScopePayload &scope = CheckScope(state, 1);
			lua_pushboolean(state, ContextOf(state).Scopes.IsAlive(scope.Handle));
			return 1;
		}

		int ScopeCount(lua_State *state) {
			const ScopePayload &scope = CheckScope(state, 1);
			lua_pushinteger(state, static_cast<int>(ContextOf(state).Scopes.Count(scope.Handle)));
			return 1;
		}

		int ScopeSetErrorHandler(lua_State *state) {
			ScopePayload &scope = CheckScope(state, 1);
			luaL_checktype(state, 2, LUA_TFUNCTION);
			if (scope.ErrorHandler != 0) {
				ReleaseLuauValue(state, scope.ErrorHandler);
			}
			lua_pushvalue(state, 2);
			scope.ErrorHandler = RetainLuauValue(state, -1);
			lua_pop(state, 1);
			lua_pushvalue(state, 1);
			return 1;
		}

		int ScopeGc(lua_State *state) {
			ScopePayload &scope = CheckScope(state, 1);
			std::vector<ScopeItem> items;
			if (ContextOf(state).Scopes.Destroy(scope.Handle, items)) {
				Dispose(state, scope, items);
			}
			if (scope.ErrorHandler != 0) {
				ReleaseLuauValue(state, scope.ErrorHandler);
				scope.ErrorHandler = 0;
			}
			scope.~ScopePayload();
			return 0;
		}

		int ScopeNew(lua_State *state) {
			LuauContext &context = UpvalueContext(state);
			void *memory = lua_newuserdatatagged(state, sizeof(ScopePayload), TAG_SCOPE);
			auto *scope = new (memory) ScopePayload{};
			scope->Handle = context.Scopes.Create();
			luaL_getmetatable(state, "Scope");
			lua_setmetatable(state, -2);
			return 1;
		}
	}

	void OpenScopes(lua_State *state) {
		LuauContext &context = ContextOf(state);
		static constexpr LuauServiceMethod METHODS[] = {
			{"Add", ScopeAdd},
			{"AddBulk", ScopeAddBulk},
			{"Remove", ScopeRemove},
			{"Clean", ScopeClean},
			{"Destroy", ScopeDestroy},
			{"IsAlive", ScopeIsAlive},
			{"Count", ScopeCount},
			{"SetErrorHandler", ScopeSetErrorHandler},
		};

		lua_newtable(state);
		for (const LuauServiceMethod &method : METHODS) {
			lua_pushlightuserdata(state, &context);
			lua_pushcclosure(state, method.Function, method.Name, 1);
			lua_setfield(state, -2, method.Name);
		}
		lua_setfield(state, LUA_REGISTRYINDEX, "engine.scope.methods");

		luaL_newmetatable(state, "Scope");
		lua_pushlightuserdata(state, &context);
		lua_pushcclosure(
			state,
			[](lua_State *inner) {
				lua_getfield(inner, LUA_REGISTRYINDEX, "engine.scope.methods");
				lua_pushvalue(inner, 2);
				lua_rawget(inner, -2);
				return 1;
			},
			"__index",
			1
		);
		lua_setfield(state, -2, "__index");
		lua_pushcfunction(state, ScopeGc, "__gc");
		lua_setfield(state, -2, "__gc");
		lua_pop(state, 1);

		lua_newtable(state);
		lua_pushlightuserdata(state, &context);
		lua_pushcclosure(state, ScopeNew, "new", 1);
		lua_setfield(state, -2, "new");
		lua_setglobal(state, "Scope");
	}
}
