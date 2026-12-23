// `BindableEvent`, `BindableFunction` and the callbacks of `RemoteFunction`.
//
// A callback runs on its own thread under a protected call, as a required
// module does, so it may wait. One that answers at once hands its results
// straight back. One that waits leaves an `Invocation`, and its end resumes the
// caller or sends the answer across the link.
//
// @tier L9 · shared

#include "LuauBindings.hpp"

#include <engine/core/Log.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/RemoteEvent.hpp>

#include <lualib.h>
#include <string>

namespace engine::script {
	namespace {
		// How deep a table may nest inside one bindable argument.
		constexpr uint32_t MAXIMUM_DEPTH = 64;
		// How many `Fire` calls may run inside each other's handlers.
		constexpr uint32_t MAXIMUM_NESTED_FIRES = 64;

		// Pushes a copy of a value: a table without its metatable, down every
		// level, and anything else as itself.
		bool PushCopy(lua_State *state, int index, uint32_t depth, ValueRefusal &why) {
			if (!lua_istable(state, index)) {
				lua_pushvalue(state, index);
				return true;
			}
			if (depth > MAXIMUM_DEPTH || lua_checkstack(state, 8) == 0)
				return why.Because(CodecStatus::TooDeep);
			index = lua_absindex(state, index);
			lua_newtable(state);
			lua_pushnil(state);
			while (lua_next(state, index) != 0) {
				if (!PushCopy(state, lua_gettop(state), depth + 1, why)) {
					if (lua_type(state, -2) == LUA_TSTRING)
						why.Under(std::string_view(lua_tostring(state, -2)));
					lua_pop(state, 3);
					return false;
				}
				lua_pushvalue(state, -3);
				lua_insert(state, -2);
				lua_rawset(state, -5);
				lua_pop(state, 1);
			}
			return true;
		}

		// Copies the values from `first` up onto the top, or raises.
		int PushCopies(lua_State *state, int first, const char *what) {
			const int last = lua_gettop(state);
			luaL_checkstack(state, last - first + 1 + LUA_MINSTACK, "too many values");
			for (int index = first; index <= last; index++) {
				ValueRefusal why;
				if (!PushCopy(state, index, 0, why))
					luaL_errorL(
						state, "%s %d is refused: %s", what, index - first + 1, Describe(why).c_str()
					);
			}
			return last - first + 1;
		}

		// The values above `first` as one answer, or the reason they cannot cross.
		bool ReadAnswer(lua_State *thread, int first, ScriptValue &values) {
			values = ScriptValue(ValueTag::Array);
			for (int index = first; index <= lua_gettop(thread); index++) {
				ValueRefusal why;
				ValueReadBudget budget{REMOTE_VALUE_READ_BYTES, true};
				if (ReadScriptValue(thread, index, values.Items.emplace_back(), 0, why, &budget)) continue;
				const std::string place = std::to_string(index - first + 1);
				values = ScriptValue(ValueTag::Array);
				values.Items.emplace_back(ValueTag::String).Text =
					"answer " + place + " is refused: " + Describe(why);
				return false;
			}
			return true;
		}

		// What a failed callback left at `index`, as text.
		std::string ReasonAt(lua_State *thread, int index) {
			const char *message = ErrorText(thread, index);
			return message != nullptr ? message : "the callback raised";
		}

		ScriptValue ReasonValue(const std::string &why) {
			ScriptValue values(ValueTag::Array);
			values.Items.emplace_back(ValueTag::String).Text = why;
			return values;
		}

		// Queues the caller of `Invoke` to go on with the `count` values on top of
		// `from`, or to raise the one there.
		void ResumeCaller(LuauContext &context, CallbackRef caller, lua_State *from, int count, bool ok) {
			lua_State *const state = context.State;
			const bool held = PushLuauValue(state, caller);
			lua_State *const blocked = held ? lua_tothread(state, -1) : nullptr;
			lua_pop(state, 1);
			if (blocked == nullptr) {
				lua_pop(from, count);
				return;
			}
			lua_rawcheckstack(blocked, count + 1);
			lua_xmove(from, blocked, count);
			if (!ok) context.PendingErrors.insert(blocked);
			ResumeLuauThreadLater(context, caller, count);
		}

		// Sends `(ok, results or error)` on a finished callback's thread to whoever
		// waits for it.
		void Deliver(lua_State *thread, const LuauContext::Invocation &invocation) {
			LuauContext &context = ContextOf(thread);
			const bool ok = lua_toboolean(thread, 1) != 0;
			if (invocation.Question.has_value()) {
				ScriptValue values;
				bool answered = ok;
				if (ok)
					answered = ReadAnswer(thread, 2, values);
				else {
					const std::string why = ReasonAt(thread, 2);
					ENGINE_ERROR("a RemoteFunction callback failed: {}", why);
					if (context.SpawnFailure.empty()) context.SpawnFailure = why;
					values = ReasonValue(why);
				}
				AnswerRemoteFunction(*context.World, *invocation.Question, answered, values);
				return;
			}
			if (!ok) {
				lua_pushvalue(thread, 2);
				ResumeCaller(context, invocation.Caller, thread, 1, false);
				return;
			}
			const int last = lua_gettop(thread);
			lua_rawcheckstack(thread, last + LUA_MINSTACK);
			for (int index = 2; index <= last; index++) {
				ValueRefusal why;
				if (PushCopy(thread, index, 0, why)) continue;
				lua_settop(thread, last);
				lua_pushstring(thread, ("the answer is refused: " + Describe(why)).c_str());
				ResumeCaller(context, invocation.Caller, thread, 1, false);
				return;
			}
			ResumeCaller(context, invocation.Caller, thread, last - 1, true);
		}

		int RunCallback(lua_State *thread) {
			return lua_pcallyieldable(thread, lua_gettop(thread) - 1, LUA_MULTRET, 0);
		}

		// Leaves `(ok, results or error)`, which a caller that did not wait reads.
		int CallbackEnded(lua_State *thread, int status) {
			if (status != LUA_OK) {
				lua_insert(thread, 1);
				lua_settop(thread, 1);
			}
			lua_pushboolean(thread, status == LUA_OK);
			lua_insert(thread, 1);
			LuauContext &context = ContextOf(thread);
			if (const auto held = context.Invocations.find(thread); held != context.Invocations.end()) {
				const LuauContext::Invocation invocation = std::move(held->second);
				context.Invocations.erase(held);
				Deliver(thread, invocation);
			}
			return lua_gettop(thread);
		}

		// Runs a callback with the `count` values on top of `state`, which it takes.
		// Its thread is left there, finished or waiting.
		//
		// @return `LUA_OK` with `(ok, results or error)` on the thread, or
		//         `LUA_YIELD` when it waits for something that will resume it.
		int StartCallback(lua_State *state, CallbackRef callback, int count, lua_State *&thread) {
			LuauContext &context = ContextOf(state);
			const int base = lua_gettop(state) - count;
			lua_rawcheckstack(state, 2);
			thread = lua_newthread(state);
			luaL_sandboxthread(thread);
			const auto held = context.RetainedValues.find(callback);
			context.ThreadSources.insert_or_assign(thread, held->second.Source);
			lua_rawcheckstack(thread, count + LUA_MINSTACK);
			lua_pushcclosurek(thread, RunCallback, "invoke", 0, CallbackEnded);
			lua_getref(thread, held->second.Registry);
			for (int index = 1; index <= count; index++)
				lua_xpush(state, thread, base + index);
			lua_insert(state, base + 1);
			lua_settop(state, base + 1);

			const int status = lua_resume(thread, state, count + 1);
			if (status == LUA_OK) return LUA_OK;
			if (status == LUA_YIELD && ThreadIsScheduled(context, thread)) return LUA_YIELD;
			const std::string why =
				status == LUA_YIELD ? "the callback yielded with nothing to resume it" : ReasonAt(thread, -1);
			// A thread that ended this way runs nothing more, so its answer is put
			// on a fresh one.
			lua_settop(state, base);
			thread = lua_newthread(state);
			lua_pushboolean(thread, 0);
			lua_pushstring(thread, why.c_str());
			return LUA_OK;
		}
	}

	bool WriteInvokeCallback(lua_State *state, ecs::Entity instance, std::string_view name, int value) {
		LuauContext &context = ContextOf(state);
		const std::optional<InvokeKind> kind = InvokeKindNamed(*context.World, instance, name);
		if (!kind.has_value()) return false;
		if (const char *why = WhyNotAssignable(*kind, ExecutionRole(state))) luaL_errorL(state, "%s", why);
		if (!lua_isnil(state, value)) luaL_checktype(state, value, LUA_TFUNCTION);
		const auto release = [&](CallbackRef held) { ReleaseLuauValue(state, held); };
		context.Callbacks.Sweep(*context.World, release);
		std::optional<CallbackRef> callback;
		if (!lua_isnil(state, value)) callback = RetainLuauValue(state, value);
		if (const auto previous = context.Callbacks.Set(instance, *kind, callback)) release(*previous);
		return true;
	}

	void FireLuauBindable(lua_State *state, ecs::Entity event) {
		LuauContext &context = ContextOf(state);
		if (context.BindableDepth >= MAXIMUM_NESTED_FIRES)
			luaL_errorL(state, "Fire: %d events are already firing inside each other", MAXIMUM_NESTED_FIRES);
		const int count = PushCopies(state, 2, "Fire: argument");
		context.BindableDepth++;
		const std::string failure = FireSignal(state, SignalKind::BindableEvent, event, count);
		context.BindableDepth--;
		if (!failure.empty() && context.SpawnFailure.empty()) context.SpawnFailure = failure;
	}

	int InvokeLuauBindable(lua_State *state, ecs::Entity function) {
		LuauContext &context = ContextOf(state);
		const auto callback = context.Callbacks.Find(function, InvokeKind::Bindable);
		if (!callback.has_value())
			luaL_errorL(
				state, "Invoke: '%s' has no OnInvoke callback", context.World->GetFullName(function).c_str()
			);
		lua_State *thread = nullptr;
		const int count = PushCopies(state, 2, "Invoke: argument");
		if (StartCallback(state, *callback, count, thread) == LUA_YIELD) {
			RequireSuspendable(state);
			context.Invocations.insert_or_assign(
				thread, LuauContext::Invocation{RetainLuauThread(context, state), {}}
			);
			return -1;
		}
		const int results = lua_gettop(thread) - 1;
		const bool ok = lua_toboolean(thread, 1) != 0;
		luaL_checkstack(state, results + LUA_MINSTACK, "too many results");
		lua_xmove(thread, state, results);
		if (!ok) lua_error(state);
		return PushCopies(state, lua_gettop(state) - results + 1, "Invoke: result");
	}

	void AnswerLuauQuestion(lua_State *state, const RemoteEventArrival &question) {
		LuauContext &context = ContextOf(state);
		const InvokeKind kind = question.ToServer ? InvokeKind::Server : InvokeKind::Client;
		const auto callback = context.Callbacks.Find(question.Event, kind);
		if (!callback.has_value()) return;
		const int count = static_cast<int>(question.Arguments.Items.size()) + (question.ToServer ? 1 : 0);
		if (lua_checkstack(state, count + LUA_MINSTACK) == 0) return;
		if (question.ToServer) PushInstanceValue(state, question.Sender);
		for (const ScriptValue &argument : question.Arguments.Items)
			PushScriptValue(state, argument);
		lua_State *thread = nullptr;
		LuauContext::Invocation invocation;
		invocation.Question = question;
		invocation.Question->Arguments = {};
		if (StartCallback(state, *callback, count, thread) == LUA_YIELD)
			context.Invocations.insert_or_assign(thread, std::move(invocation));
		else
			Deliver(thread, invocation);
		lua_pop(state, 1);
	}

	namespace {
		// Resumes the thread that waits under `key`, with `values` or by raising the
		// last of them.
		//
		// @param nothing What it raises when there is no value to raise.
		// @param failed  What the log calls a thread that failed after this.
		std::string ResumeWaiting(
			lua_State *state,
			std::unordered_map<uint64_t, lua_State *> &waiters,
			uint64_t key,
			std::span<const ScriptValue> values,
			bool ok,
			const char *nothing,
			const char *failed
		) {
			LuauContext &context = ContextOf(state);
			const auto waiting = waiters.find(key);
			if (waiting == waiters.end()) return {};
			lua_State *const thread = waiting->second;
			waiters.erase(waiting);
			const auto held = context.Threads.find(thread);
			if (held == context.Threads.end()) return {};
			const CallbackRef reference = held->second;
			context.Threads.erase(held);

			const int count = static_cast<int>(values.size());
			std::string failure;
			int status = LUA_OK;
			const bool room = lua_checkstack(thread, count + LUA_MINSTACK) != 0;
			if (!room) lua_settop(thread, 0);
			for (int index = 0; index < count && room; index++)
				PushScriptValue(thread, values[static_cast<size_t>(index)]);
			if (ok && room) {
				status = lua_resume(thread, nullptr, count);
			} else {
				if (count == 0 || !room) lua_pushstring(thread, nothing);
				status = lua_resumeerror(thread, nullptr);
			}
			if (status != LUA_OK && status != LUA_YIELD) failure = ReportFailedThread(thread, failed);
			ReleaseLuauValue(state, reference);
			return failure;
		}
	}

	std::string ResumeLuauAnswer(lua_State *state, const RemoteEventArrival &answer) {
		return ResumeWaiting(
			state,
			ContextOf(state).AwaitedAnswers,
			answer.Question,
			answer.Arguments.Items,
			answer.Kind == RemoteCallKind::Answer,
			"the RemoteFunction gave no answer",
			"a resumed RemoteFunction call failed"
		);
	}

	std::string ResumeLuauRequest(lua_State *state, const HttpDelivery &delivery) {
		const bool ok = delivery.Failure.empty();
		ScriptValue reason(ValueTag::String);
		reason.Text = delivery.Failure;
		return ResumeWaiting(
			state,
			ContextOf(state).AwaitedRequests,
			delivery.Request,
			std::span(ok ? &delivery.Value : &reason, 1),
			ok,
			"the request gave no response",
			"a script failed after its HTTP request"
		);
	}

	void DropLuauInvocation(LuauContext &context, lua_State *thread) {
		const auto held = context.Invocations.find(thread);
		if (held == context.Invocations.end()) return;
		const LuauContext::Invocation invocation = std::move(held->second);
		context.Invocations.erase(held);
		const char *why = "the script that was answering stopped";
		if (invocation.Question.has_value()) {
			ScriptValue values = ReasonValue(why);
			AnswerRemoteFunction(*context.World, *invocation.Question, false, values);
			return;
		}
		lua_pushstring(context.State, why);
		ResumeCaller(context, invocation.Caller, context.State, 1, false);
	}
}
