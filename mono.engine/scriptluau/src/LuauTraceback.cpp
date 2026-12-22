#include "LuauBindings.hpp"

#include <engine/script/Traceback.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <lgc.h>
#include <lstate.h>
#include <lualib.h>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The one file here that reads the VM's own frames. Luau's public interface can
// describe a frame and cannot tell two calls at the same depth apart, which a
// label and an insert both need.

namespace engine::script {
	namespace {
		// A frame's mark is the high 24 bits of its `CallInfo::flags`. The VM
		// uses the low ones and sets the whole field on every call.
		constexpr unsigned int MARK_SHIFT = 8;
		static_assert(LUA_CALLINFO_PCALL < (1 << MARK_SHIFT));

		// The bytes of tracebacks one runtime may hold.
		constexpr size_t MAXIMUM_BYTES = 16 * 1024 * 1024;

		uint32_t MarkOf(const CallInfo *frame) {
			return frame->flags >> MARK_SHIFT;
		}

		uint32_t EnsureMark(LuauContext &context, CallInfo *frame) {
			if (MarkOf(frame) == 0) frame->flags |= context.Labels.NextMark() << MARK_SHIFT;
			return MarkOf(frame);
		}

		uint64_t PlaceOf(const lua_State *thread, const CallInfo *frame) {
			return static_cast<uint64_t>(frame - thread->base_ci);
		}

		// The script function that called the running engine function, or null.
		CallInfo *CallingFrame(lua_State *state) {
			for (CallInfo *frame = state->ci; frame > state->base_ci; frame--) {
				if (isLua(frame)) return frame;
			}
			return nullptr;
		}

		// A thread's script frames from `level` out. The engine's own functions
		// are left out, as Roblox leaves them out.
		//
		// @param state Where to write the thread's name.
		Traceback Capture(lua_State *state, lua_State *thread, int level) {
			LuauContext &context = ContextOf(state);
			Traceback trace;
			std::vector<int> levels;
			const int deepest = static_cast<int>(thread->ci - thread->base_ci);
			for (int index = level; index < deepest; index++) {
				if (isLua(thread->ci - index)) levels.push_back(index);
			}

			lua_rawcheckstack(thread, 1);
			lua_rawcheckstack(state, 2);
			lua_pushthread(thread);
			if (state != thread) lua_xmove(thread, state, 1);
			const std::string name = luaL_tolstring(state, -1, nullptr);
			lua_pop(state, 2);

			constexpr size_t KEPT = Traceback::INNER_FRAMES + Traceback::OUTER_FRAMES;
			for (size_t index = 0; index < levels.size(); index++) {
				if (levels.size() > KEPT && index == Traceback::INNER_FRAMES) {
					TraceStep gap;
					gap.Kind = TraceStepKind::Gap;
					gap.Name = std::to_string(levels.size() - KEPT) + " steps left out";
					gap.Thread = name;
					trace.Steps.push_back(std::move(gap));
					index = levels.size() - Traceback::OUTER_FRAMES;
				}
				lua_Debug info;
				if (lua_getinfo(thread, levels[index], "sln", &info) == 0) continue;
				CallInfo *const frame = thread->ci - levels[index];
				TraceStep step;
				step.Source = info.short_src;
				if (info.name != nullptr) step.Name = info.name;
				step.Thread = name;
				step.Line = std::max(info.currentline, 0);
				step.Mark = EnsureMark(context, frame);
				const auto *labels = context.Labels.Of(thread, PlaceOf(thread, frame), step.Mark);
				AddFrame(trace, std::move(step), labels);
			}
			return trace;
		}

		Traceback *TracebackAt(lua_State *state, int index) {
			return static_cast<Traceback *>(lua_touserdatatagged(state, index, TAG_TRACEBACK));
		}

		Traceback &CheckTraceback(lua_State *state, int index) {
			Traceback *const trace = TracebackAt(state, index);
			if (trace == nullptr) luaL_typeerrorL(state, index, "Traceback");
			return *trace;
		}

		void DropTraceback(lua_State *state, void *memory) {
			auto *const trace = static_cast<Traceback *>(memory);
			ContextOf(state).TracebackBytes -= trace->Bytes();
			trace->~Traceback();
		}

		// Whether the runtime may hold `bytes` more, after a collection if need be.
		bool MakeRoom(lua_State *state, size_t bytes) {
			LuauContext &context = ContextOf(state);
			if (context.TracebackBytes + bytes <= MAXIMUM_BYTES) return true;
			lua_gc(state, LUA_GCCOLLECT, 0);
			return context.TracebackBytes + bytes <= MAXIMUM_BYTES;
		}

		void PushTraceback(lua_State *state, Traceback &&trace) {
			void *const memory = lua_newuserdatatagged(state, sizeof(Traceback), TAG_TRACEBACK);
			const auto *const held = new (memory) Traceback(std::move(trace));
			ContextOf(state).TracebackBytes += held->Bytes();
			luaL_getmetatable(state, "Traceback");
			lua_setmetatable(state, -2);
		}

		// `debug.traceback([thread], [message], [level])`.
		//
		// **No C++ object may be alive where a Luau call raises**, so the work is
		// in a scope of its own and the raise is after it.
		int DebugTraceback(lua_State *state) {
			lua_State *const other = lua_tothread(state, 1);
			lua_State *const thread = other != nullptr ? other : state;
			const int first = other != nullptr ? 1 : 0;
			(void)ReplaceTraceback(state, first + 1);
			size_t length = 0;
			const char *const message = luaL_optlstring(state, first + 1, nullptr, &length);
			const int level = luaL_optinteger(state, first + 2, thread == state ? 1 : 0);
			luaL_argcheck(state, level >= 0, first + 2, "level can't be negative");
			bool fits = false;
			{
				Traceback trace = Capture(state, thread, level);
				if (message != nullptr) trace.Say({message, length});
				fits = MakeRoom(state, trace.Bytes());
				if (fits) PushTraceback(state, std::move(trace));
			}
			if (!fits) luaL_errorL(state, "too many tracebacks are held");
			return 1;
		}

		// `debug.addlabel(name)`.
		int DebugAddLabel(lua_State *state) {
			size_t length = 0;
			const char *const name = luaL_checklstring(state, 1, &length);
			luaL_argcheck(state, length > 0, 1, "a label needs a name");
			CallInfo *const frame = CallingFrame(state);
			if (frame == nullptr) return 0;
			LuauContext &context = ContextOf(state);
			lua_Debug info;
			info.currentline = 0;
			lua_getinfo(state, static_cast<int>(state->ci - frame), "l", &info);
			context.Labels.Add(
				state,
				PlaceOf(state, frame),
				EnsureMark(context, frame),
				{name, length},
				std::max(info.currentline, 0)
			);
			return 0;
		}

		std::optional<std::string> OptionalText(lua_State *state, int index) {
			size_t length = 0;
			const char *const text = lua_tolstring(state, index, &length);
			return text != nullptr ? std::optional<std::string>(std::in_place, text, length) : std::nullopt;
		}

		// `traceback.insert(target, other, [at], [start], [stop])`, and `insert`
		// as a method.
		int TracebackInsert(lua_State *state) {
			Traceback &target = CheckTraceback(state, 1);
			const Traceback &other = CheckTraceback(state, 2);
			if (!lua_isnoneornil(state, 3) && lua_type(state, 3) != LUA_TNUMBER) luaL_checkstring(state, 3);
			(void)luaL_optstring(state, 4, nullptr);
			(void)luaL_optstring(state, 5, nullptr);
			lua_settop(state, 5);
			{
				std::optional<TracePlace> at;
				if (lua_type(state, 3) == LUA_TNUMBER) {
					const double number = lua_tonumber(state, 3);
					at = number >= 1 && number <= Traceback::MAXIMUM_STEPS && number == std::floor(number)
							 ? static_cast<size_t>(number)
							 : size_t{0};
				} else if (std::optional<std::string> name = OptionalText(state, 3); name.has_value()) {
					at = std::move(*name);
				}
				const CallInfo *const frame = CallingFrame(state);
				const size_t before = target.Bytes();
				std::string refusal;
				if (!MakeRoom(state, other.Bytes())) {
					refusal = "too many tracebacks are held";
				} else {
					refusal = target.Insert(
						other,
						frame != nullptr ? MarkOf(frame) : 0,
						at,
						OptionalText(state, 4),
						OptionalText(state, 5)
					);
					ContextOf(state).TracebackBytes += target.Bytes() - before;
				}
				if (refusal.empty()) {
					lua_settop(state, 1);
				} else {
					lua_pushlstring(state, refusal.data(), refusal.size());
				}
			}
			if (lua_gettop(state) == 1) return 1;
			luaL_errorL(state, "%s", lua_tostring(state, -1));
		}

		// The steps as a frozen list of frozen records.
		void PushSteps(lua_State *state, const Traceback &trace) {
			lua_createtable(state, static_cast<int>(trace.Steps.size()), 0);
			for (size_t index = 0; index < trace.Steps.size(); index++) {
				const TraceStep &step = trace.Steps[index];
				lua_createtable(state, 0, 6);
				const auto text = [&](const char *key, std::string_view value) {
					lua_pushlstring(state, value.data(), value.size());
					lua_setfield(state, -2, key);
				};
				text("Kind", Describe(step.Kind));
				text("Source", step.Source);
				text("Name", step.Name);
				text("Thread", step.Thread);
				lua_pushinteger(state, step.Line);
				lua_setfield(state, -2, "Line");
				lua_pushinteger(state, static_cast<int>(step.Depth));
				lua_setfield(state, -2, "Depth");
				lua_setreadonly(state, -1, true);
				lua_rawseti(state, -2, static_cast<int>(index) + 1);
			}
			lua_setreadonly(state, -1, true);
		}

		void PushText(lua_State *state, const Traceback &trace) {
			const std::string text = trace.Text();
			lua_pushlstring(state, text.data(), text.size());
		}

		int TracebackIndex(lua_State *state) {
			const Traceback &trace = CheckTraceback(state, 1);
			const char *const field = luaL_checkstring(state, 2);
			const std::string_view name(field);
			if (name == "Message") {
				if (trace.Message.has_value())
					lua_pushlstring(state, trace.Message->data(), trace.Message->size());
				else
					lua_pushnil(state);
				return 1;
			}
			if (name == "Steps") {
				PushSteps(state, trace);
				return 1;
			}
			// Upvalues after the profiler's: `insert`, and the string library for
			// everything a string can do.
			if (name == "insert") {
				lua_pushvalue(state, lua_upvalueindex(2));
				return 1;
			}
			lua_pushvalue(state, 2);
			lua_rawget(state, lua_upvalueindex(3));
			if (lua_isnil(state, -1)) luaL_errorL(state, "'%s' is not a valid member of Traceback", field);
			return 1;
		}

		int TracebackToString(lua_State *state) {
			PushText(state, CheckTraceback(state, 1));
			return 1;
		}

		int TracebackLength(lua_State *state) {
			lua_pushinteger(state, static_cast<int>(CheckTraceback(state, 1).Text().size()));
			return 1;
		}

		int TracebackConcat(lua_State *state) {
			for (const int side : {1, 2}) {
				if (!ReplaceTraceback(state, side) && lua_isstring(state, side) == 0)
					luaL_errorL(
						state, "attempt to concatenate Traceback with %s", luaL_typename(state, side)
					);
			}
			lua_settop(state, 2);
			lua_concat(state, 2);
			return 1;
		}

		// `for index, step in trace do`, over a copy of the steps.
		int TracebackNext(lua_State *state) {
			const int index = luaL_checkinteger(state, 2) + 1;
			lua_pushinteger(state, index);
			lua_rawgeti(state, 1, index);
			if (!lua_isnil(state, -1)) return 2;
			lua_pushnil(state);
			return 1;
		}

		int TracebackIterate(lua_State *state) {
			const Traceback &trace = CheckTraceback(state, 1);
			lua_pushcfunction(state, TracebackNext, "next");
			PushSteps(state, trace);
			lua_pushinteger(state, 0);
			return 3;
		}

		// A string library function that reads a Traceback as its text. The first
		// upvalue holds the library's own.
		int StringFunction(lua_State *state) {
			const int count = lua_gettop(state);
			for (int index = 1; index <= count; index++)
				(void)ReplaceTraceback(state, index);
			return (*static_cast<const lua_CFunction *>(lua_touserdata(state, lua_upvalueindex(1))))(state);
		}
	}

	// Here rather than beside the role table because it reads the frames
	// directly. `lua_getinfo(..., "s")` formats a short source name for every
	// frame it describes, and every instance member access asks for the role.
	int ContinueAsCFunction(lua_State *state) {
		const TValue *top = state->top - 1;
		LUAU_ASSERT(ttisfunction(top) && clvalue(top)->isC);
		// The frame's function slot is what the call's results replace and
		// what a yield resumes through, so it has to be the function that runs.
		setobj2s(state, state->ci->func, top);
		state->top--;
		return clvalue(state->ci->func)->c.f(state);
	}

	HostRole ExecutionRole(lua_State *state) {
		LuauContext &context = ContextOf(state);
		for (const CallInfo *frame = state->ci; frame > state->base_ci; frame--) {
			if (!isLua(frame)) continue;
			const TString *named = clvalue(frame->func)->l.p->source;
			if (named == nullptr) continue;
			const char *source = getstr(named);
			if (source == context.LastRoleSource && std::strcmp(source, context.LastRole->first.c_str()) == 0)
				return context.LastRole->second;
			const auto found = context.SourceRoles.find(std::string_view(source, named->len));
			if (found != context.SourceRoles.end()) {
				context.LastRoleSource = source;
				context.LastRole = &*found;
				return found->second;
			}
		}
		return context.Role;
	}

	bool ReplaceTraceback(lua_State *state, int index) {
		const Traceback *const trace = TracebackAt(state, index);
		if (trace == nullptr) return false;
		const int slot = lua_absindex(state, index);
		lua_rawcheckstack(state, 1);
		PushText(state, *trace);
		lua_replace(state, slot);
		return true;
	}

	const char *ErrorText(lua_State *state, int index) {
		(void)ReplaceTraceback(state, index);
		return lua_tostring(state, index);
	}

	std::string ThreadTrace(lua_State *thread) {
		if (ContextOf(thread).Labels.Empty()) {
			const char *const trace = lua_debugtrace(thread);
			return trace != nullptr ? trace : "";
		}
		return Capture(ContextOf(thread).State, thread, 0).Text();
	}

	void OpenDebug(lua_State *state) {
		// Luau's own `debug` holds `info` and `traceback` and nothing that reaches
		// a local, an upvalue or an environment.
		luaopen_debug(state);
		lua_pushcfunction(state, DebugTraceback, "traceback");
		lua_setfield(state, -2, "traceback");
		lua_pushcfunction(state, DebugAddLabel, "addlabel");
		lua_setfield(state, -2, "addlabel");
		lua_pop(state, 1);

		lua_getglobal(state, LUA_STRLIBNAME);
		for (const char *const name :
			 {"byte",
			  "find",
			  "format",
			  "gmatch",
			  "gsub",
			  "len",
			  "lower",
			  "match",
			  "rep",
			  "reverse",
			  "split",
			  "sub",
			  "upper"}) {
			lua_getfield(state, -1, name);
			const lua_CFunction function = lua_tocfunction(state, -1);
			lua_pop(state, 1);
			*static_cast<lua_CFunction *>(lua_newuserdata(state, sizeof(lua_CFunction))) = function;
			// Raw, so the string library costs no more to call than before and the
			// profiler does not list it.
			lua_pushcclosurek(state, StringFunction, name, 1, nullptr);
			lua_setfield(state, -2, name);
		}

		lua_setuserdatadtor(state, TAG_TRACEBACK, DropTraceback);
		luaL_newmetatable(state, "Traceback");
		lua_pushcfunction(state, TracebackInsert, "insert");
		lua_pushvalue(state, -3);
		lua_pushcclosure(state, TracebackIndex, "__index", 2);
		lua_setfield(state, -2, "__index");
		const luaL_Reg METAMETHODS[] = {
			{"__tostring", TracebackToString},
			{"__len", TracebackLength},
			{"__concat", TracebackConcat},
			{"__iter", TracebackIterate},
		};
		for (const luaL_Reg &entry : METAMETHODS) {
			lua_pushcfunction(state, entry.func, entry.name);
			lua_setfield(state, -2, entry.name);
		}
		lua_pushstring(state, "Traceback");
		lua_setfield(state, -2, "__type");
		lua_pushstring(state, "This metatable is locked");
		lua_setfield(state, -2, "__metatable");
		lua_setreadonly(state, -1, true);
		lua_pop(state, 2);

		lua_newtable(state);
		lua_pushcfunction(state, TracebackInsert, "insert");
		lua_setfield(state, -2, "insert");
		lua_setglobal(state, "traceback");
	}
}
