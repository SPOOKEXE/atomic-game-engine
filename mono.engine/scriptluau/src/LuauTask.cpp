#include "LuauBindings.hpp"
#include "LuauBreakpoints.hpp"

#include <engine/core/Log.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <lualib.h>
#include <string_view>

namespace engine::script {

	ecs::Entity ExecutionSource(lua_State *state) {
		const auto &sources = ContextOf(state).ThreadSources;
		const auto found = sources.find(state);
		return found != sources.end() ? found->second : ecs::NULL_ENTITY;
	}

	std::string ReportFailedThread(lua_State *thread, std::string_view fallback) {
		LuauContext &context = ContextOf(thread);
		const char *message = ErrorText(thread, -1);
		std::string failure = message != nullptr ? message : std::string(fallback);
		if (const std::string trace = ThreadTrace(thread); !trace.empty()) {
			failure += "\n";
			failure += trace;
		}
		const ecs::Entity source = ExecutionSource(thread);
		const bool named = source != ecs::NULL_ENTITY && context.World->Alive(source);
		ENGINE_ERROR(
			"script '{}': {}",
			named ? context.World->InstanceNameOf(source).Text() : std::string_view("?"),
			failure
		);
		context.LoggedFailures.insert(failure);
		return failure;
	}

	void TrackLuauThread(lua_State *parent, lua_State *thread) {
		LuauContext &context = ContextOf(parent != nullptr ? parent : thread);
		if (parent == nullptr) {
			context.ThreadSources.erase(thread);
			context.InvocationSources.erase(thread);
			context.Labels.Drop(thread);
			if (context.Breaks != nullptr) context.Breaks->ThreadDropped(thread);
		} else {
			context.ThreadSources.insert_or_assign(thread, ExecutionSource(parent));
		}
	}

	CallbackRef RetainLuauValue(lua_State *state, int index) {
		LuauContext &context = ContextOf(state);
		if (context.NextRetainedValue == std::numeric_limits<CallbackRef>::max())
			luaL_errorL(state, "too many retained script values");
		const CallbackRef handle = ++context.NextRetainedValue;
		const int registry = lua_ref(state, index);
		const ecs::Entity source = ExecutionSource(state);
		context.RetainedValues.emplace(handle, LuauContext::RetainedValue{registry, source});
		context.RetainedSources[source]++;
		return handle;
	}

	bool PushLuauValue(lua_State *state, CallbackRef reference) {
		LuauContext &context = ContextOf(state);
		const auto found = context.RetainedValues.find(reference);
		if (found == context.RetainedValues.end()) {
			lua_pushnil(state);
			return false;
		}
		const ecs::Entity source = found->second.Source;
		context.InvocationSources.insert_or_assign(state, source);
		if (source != ecs::NULL_ENTITY && !context.World->Alive(source)) {
			lua_pushnil(state);
			return false;
		}
		lua_getref(state, found->second.Registry);
		return true;
	}

	void ReleaseLuauValue(lua_State *state, CallbackRef reference) {
		LuauContext &context = ContextOf(state);
		const auto found = context.RetainedValues.find(reference);
		if (found == context.RetainedValues.end()) return;
		const int registry = found->second.Registry;
		if (const auto source = context.RetainedSources.find(found->second.Source); --source->second == 0)
			context.RetainedSources.erase(source);
		context.RetainedValues.erase(found);
		lua_unref(state, registry);
	}

	int CallLuauValue(lua_State *state, int arguments, int results, int errorFunction) {
		LuauContext &context = ContextOf(state);
		const ecs::Entity previous = ExecutionSource(state);
		const auto pending = context.InvocationSources.find(state);
		const ecs::Entity source = pending != context.InvocationSources.end() ? pending->second : previous;
		context.InvocationSources.erase(state);
		if ((source != ecs::NULL_ENTITY && !context.World->Alive(source)) ||
			lua_isnil(state, -arguments - 1)) {
			lua_pop(state, arguments + 1);
			for (int i = 0; i < results; ++i)
				lua_pushnil(state);
			return LUA_OK;
		}
		context.ThreadSources.insert_or_assign(state, source);
		const int status = lua_pcall(state, arguments, results, errorFunction);
		context.ThreadSources.insert_or_assign(state, previous);
		return status;
	}

	std::string ResumeLuauValue(lua_State *state, int arguments, int results, std::string_view fallback) {
		LuauContext &context = ContextOf(state);
		const auto pending = context.InvocationSources.find(state);
		const ecs::Entity source =
			pending != context.InvocationSources.end() ? pending->second : ExecutionSource(state);
		context.InvocationSources.erase(state);

		std::string failure;
		int returned = 0;
		if ((source != ecs::NULL_ENTITY && !context.World->Alive(source)) ||
			lua_isnil(state, -arguments - 1)) {
			lua_pop(state, arguments + 1);
		} else {
			const LuauContext::HandlerThread handler = AcquireHandlerThread(state, source);
			lua_xmove(state, handler.Thread, arguments + 1);
			const int status = lua_resume(handler.Thread, state, arguments);
			if (status == LUA_OK) {
				returned = std::min(results, lua_gettop(handler.Thread));
				for (int index = 1; index <= returned; index++)
					lua_xpush(handler.Thread, state, index);
			} else if (status != LUA_YIELD) {
				failure = ReportFailedThread(handler.Thread, fallback);
			} else if (!ThreadIsScheduled(context, handler.Thread)) {
				failure = "a callback yielded without a deterministic resume source";
			}
			ReleaseHandlerThread(state, handler, status);
		}
		for (; returned < results; returned++)
			lua_pushnil(state);
		return failure;
	}

	void RequireSuspendable(lua_State *state) {
		if (lua_isyieldable(state) == 0 || ContextOf(state).AnswersNow == state)
			luaL_errorL(state, "this callback has to answer at once and cannot wait; use task.spawn");
	}

	void ReapLuauSources(lua_State *state, ecs::Entity stopped) {
		LuauContext &context = ContextOf(state);
		const uint64_t identity = context.World->Identity();
		const uint64_t layout = context.World->LayoutRevision();
		if (stopped == ecs::NULL_ENTITY && context.ReapedIdentity == identity &&
			context.ReapedLayout == layout)
			return;
		context.ReapedIdentity = identity;
		context.ReapedLayout = layout;
		const auto gone = [&](ecs::Entity source) {
			return source != ecs::NULL_ENTITY && (source == stopped || !context.World->Alive(source));
		};
		context.Sockets.CloseOwned(*context.World, gone);
		context.Requests.CancelOwned(gone);
		if (std::ranges::none_of(context.RetainedSources, [&](const auto &entry) {
				return gone(entry.first);
			}))
			return;
		std::vector<CallbackRef> dead;
		for (const auto &[reference, value] : context.RetainedValues)
			if (gone(value.Source)) dead.push_back(reference);
		for (const CallbackRef reference : dead) {
			context.Signals.DropCallback(reference);
			context.Actions.DropCallback(reference);
			context.Devices.DropCallback(reference);
			context.RenderSteps.DropCallback(reference);
			context.Subscriptions.DropCallback(reference);
			context.Callbacks.DropCallback(reference);
			context.Scopes.DropCallback(reference, true);
			context.Tasks.Cancel(reference);
			std::erase_if(context.HostCallbacks, [reference](const auto &entry) {
				return entry.second == reference;
			});
			for (auto found = context.Threads.begin(); found != context.Threads.end();) {
				if (found->second != reference) {
					++found;
					continue;
				}
				lua_State *thread = found->first;
				context.WaitTicks.erase(thread);
				context.PendingArguments.erase(thread);
				context.ModuleWaits.erase(thread);
				context.PendingErrors.erase(thread);
				std::erase_if(context.AwaitedAnswers, [&](const auto &entry) {
					if (entry.second != thread) return false;
					ForgetRemoteQuestion(*context.World, entry.first);
					return true;
				});
				DropLuauInvocation(context, thread);
				std::erase_if(context.AwaitedRequests, [thread](const auto &entry) {
					return entry.second == thread;
				});
				std::erase_if(context.AwaitedTickets, [thread](const auto &entry) {
					return entry.second == thread;
				});
				std::erase_if(context.AwaitedChildren, [&](const auto &entry) {
					if (entry.second != thread) return false;
					context.Waiters.Cancel(entry.first);
					return true;
				});
				std::erase_if(context.AwaitedEditableMeshes, [thread](const auto &entry) {
					return entry.second == thread;
				});
				std::erase_if(context.AwaitedComputations, [thread](const auto &entry) {
					return entry.second == thread;
				});
				std::erase_if(context.AwaitedHostCalls, [thread](const auto &entry) {
					return entry.second == thread;
				});
				found = context.Threads.erase(found);
			}
			ReleaseLuauValue(state, reference);
		}
	}

	CallbackRef RetainLuauThread(LuauContext &context, lua_State *thread) {
		lua_pushthread(thread);
		const CallbackRef reference = RetainLuauValue(thread, -1);
		lua_pop(thread, 1);

		// `insert_or_assign` for the reason `LuauBus.cpp` gives: a thread
		// that suspends twice must not leave the first reference behind.
		context.Threads.insert_or_assign(thread, reference);
		return reference;
	}

	void ResumeLuauThreadLater(LuauContext &context, CallbackRef reference, int arguments) {
		lua_State *const thread = [&] {
			PushLuauValue(context.State, reference);
			lua_State *held = lua_isthread(context.State, -1) ? lua_tothread(context.State, -1) : nullptr;
			lua_pop(context.State, 1);
			return held;
		}();
		if (thread == nullptr) return;
		context.Tasks.Defer(reference);
		context.PendingArguments.insert_or_assign(thread, arguments);
	}

	namespace {
		// Takes a ref to a thread and remembers which ref it is.
		//
		// The map is what makes `task.cancel` possible: `TaskQueue` holds a
		// `CallbackRef`, a script holds a thread object, and something has to
		// join the two. Keyed on the `lua_State *`, which is a thread's identity
		// for as long as the ref keeps it alive.
		CallbackRef RetainThread(LuauContext &context, lua_State *thread) {
			return RetainLuauThread(context, thread);
		}

		void ReleaseThread(LuauContext &context, lua_State *thread, CallbackRef reference) {
			const auto found = context.Threads.find(thread);
			if (found != context.Threads.end() && found->second == reference) context.Threads.erase(found);
			ReleaseLuauValue(context.State, reference);
		}

		// `task.wait(seconds)` - resumes at a tick boundary.
		//
		// **Seconds in, ticks underneath**, which `docs/retired/SCRIPT_CONCURRENCY.md`
		// §2 settled. Seconds because that is what an author means and what
		// Roblox takes; ticks because a wall-clock sleep resumes after a
		// different amount of *simulation* on a busy machine than on an idle
		// one - the desync rule 5 names, arriving through the call an author
		// writes first.
		int TaskWait(lua_State *state) {
			LuauContext &context = UpvalueContext(state);
			const double seconds = luaL_optnumber(state, 1, 0.0);
			RequireSuspendable(state);

			const uint64_t ticks = context.Clock.CountFor(*context.World, seconds);
			const CallbackRef reference = RetainThread(context, state);

			context.Tasks.Delay(reference, context.Clock.Now(*context.World) + ticks);

			// The number of ticks, so `PumpTasks` can hand back how long the
			// wait actually was. Roblox's `task.wait` returns that, and a script
			// integrating against it would otherwise have to guess.
			context.WaitTicks.insert_or_assign(state, ticks);
			return lua_yield(state, 0);
		}

		// Runs a function on a fresh thread, starting it now.
		int TaskSpawn(lua_State *state) {
			LuauContext &context = UpvalueContext(state);
			luaL_checktype(state, 1, LUA_TFUNCTION);

			const int arguments = lua_gettop(state) - 1;

			lua_State *thread = lua_newthread(state);
			luaL_sandboxthread(thread);

			// The function and its arguments move to the new thread. `lua_xmove`
			// rather than a copy, because a closure is a reference and copying
			// the stack slot is what moving one means here.
			lua_pushvalue(state, 1);
			for (int index = 1; index <= arguments; index++) {
				lua_pushvalue(state, 1 + index);
			}
			lua_xmove(state, thread, arguments + 1);

			// Retained before it runs: the thread may yield on its first
			// statement, and a thread nothing holds a ref to is collectable
			// between the yield and the resume.
			const CallbackRef reference = RetainThread(context, thread);

			const int status = lua_resume(thread, state, arguments);
			if (status == LUA_OK) {
				// Finished inside the call, so nothing is owed. Roblox's
				// `task.spawn` is synchronous up to the first yield and this is
				// the same shape.
				ReleaseThread(context, thread, reference);
			} else if (status == LUA_YIELD) {
				const auto found = context.Threads.find(thread);
				if (found != context.Threads.end() && found->second != reference)
					ReleaseThread(context, thread, reference);
			} else {
				// A failure ends the spawned thread and not the one that spawned
				// it, the same as it does for a deferred or delayed one.
				std::string failure = ReportFailedThread(thread, "a spawned task failed");
				if (context.SpawnFailure.empty()) context.SpawnFailure = std::move(failure);
				ReleaseThread(context, thread, reference);
			}

			// The thread object, so a script can `task.cancel` it.
			return 1;
		}

		// Queues a function to run at the end of this beat.
		int TaskDefer(lua_State *state) {
			LuauContext &context = UpvalueContext(state);
			luaL_checktype(state, 1, LUA_TFUNCTION);

			const int arguments = lua_gettop(state) - 1;

			lua_State *thread = lua_newthread(state);
			luaL_sandboxthread(thread);

			lua_pushvalue(state, 1);
			for (int index = 1; index <= arguments; index++) {
				lua_pushvalue(state, 1 + index);
			}
			lua_xmove(state, thread, arguments + 1);

			const CallbackRef reference = RetainThread(context, thread);
			context.Tasks.Defer(reference);
			context.PendingArguments.insert_or_assign(thread, arguments);
			return 1;
		}

		// Queues a function to run after a delay.
		int TaskDelay(lua_State *state) {
			LuauContext &context = UpvalueContext(state);
			const double seconds = luaL_checknumber(state, 1);
			luaL_checktype(state, 2, LUA_TFUNCTION);

			const int arguments = lua_gettop(state) - 2;

			lua_State *thread = lua_newthread(state);
			luaL_sandboxthread(thread);

			lua_pushvalue(state, 2);
			for (int index = 1; index <= arguments; index++) {
				lua_pushvalue(state, 2 + index);
			}
			lua_xmove(state, thread, arguments + 1);

			const CallbackRef reference = RetainThread(context, thread);
			context.Tasks.Delay(
				reference, context.Clock.Now(*context.World) + context.Clock.CountFor(*context.World, seconds)
			);
			context.PendingArguments.insert_or_assign(thread, arguments);
			return 1;
		}

		// `task.cancel(thread)` - forgets a scheduled resume.
		int TaskCancel(lua_State *state) {
			LuauContext &context = UpvalueContext(state);
			luaL_checktype(state, 1, LUA_TTHREAD);

			lua_State *thread = lua_tothread(state, 1);
			const auto found = context.Threads.find(thread);
			if (found == context.Threads.end()) {
				// Not scheduled. Not an error, for the reason
				// `:Disconnect` twice is not: a cleanup path runs whether or not
				// something else already ran.
				lua_pushboolean(state, false);
				return 1;
			}

			const CallbackRef reference = found->second;
			const bool cancelled = context.Tasks.Cancel(reference);
			if (cancelled) {
				context.WaitTicks.erase(thread);
				context.PendingArguments.erase(thread);
				context.PendingErrors.erase(thread);
				DropLuauInvocation(context, thread);
				ReleaseThread(context, thread, reference);
			}

			lua_pushboolean(state, cancelled);
			return 1;
		}

		// `wait(n)`, which does not exist.
		//
		// **A refusal that names its replacement**, which is
		// `docs/retired/SCRIPT_CONCURRENCY.md` §2's recommendation and the reason it is
		// worth a bound function rather than an absence. A missing global reads
		// as "this engine forgot `wait`"; this reads as "this engine renamed it,
		// and here is why". A familiar name with different semantics would cost
		// a debugging session instead, and cost it later.
		int RefuseWait(lua_State *state) {
			luaL_errorL(
				state,
				"wait() does not exist here. Use task.wait(seconds), which resumes at a tick boundary "
				"- a wait measured against a wall clock resumes after a different amount of simulation "
				"on a busy machine, and the recording stops replaying"
			);
		}

		int RefuseSpawn(lua_State *state) {
			luaL_errorL(state, "spawn() does not exist here. Use task.spawn(fn), which starts it now");
		}

		int RefuseDelay(lua_State *state) {
			luaL_errorL(
				state, "delay() does not exist here. Use task.delay(seconds, fn), which counts in ticks"
			);
		}
	}

	void OpenTask(lua_State *state) {
		LuauContext &context = ContextOf(state);

		static const struct {
			const char *Name;
			lua_CFunction Function;
		} FUNCTIONS[] = {
			{"wait", TaskWait},
			{"spawn", TaskSpawn},
			{"defer", TaskDefer},
			{"delay", TaskDelay},
			{"cancel", TaskCancel},
		};

		lua_newtable(state);
		for (const auto &entry : FUNCTIONS) {
			lua_pushlightuserdata(state, &context);
			lua_pushcclosure(state, entry.Function, entry.Name, 1);
			lua_setfield(state, -2, entry.Name);
		}
		lua_setglobal(state, "task");

		// The three globals Roblox deprecated, present only to say what to use.
		lua_pushcfunction(state, RefuseWait, "wait");
		lua_setglobal(state, "wait");
		lua_pushcfunction(state, RefuseSpawn, "spawn");
		lua_setglobal(state, "spawn");
		lua_pushcfunction(state, RefuseDelay, "delay");
		lua_setglobal(state, "delay");
	}

	std::string PumpTasks(lua_State *state) {
		LuauContext &context = ContextOf(state);
		std::string firstError;

		const auto resume = [&](CallbackRef reference) {
			PushLuauValue(state, reference);
			if (!lua_isthread(state, -1)) {
				lua_pop(state, 1);
				return;
			}

			lua_State *thread = lua_tothread(state, -1);
			lua_pop(state, 1);

			// A `task.wait` resumes with how long it waited; a `task.defer` or a
			// `task.delay` resumes with the arguments it was queued with, which
			// are already on its own stack.
			int arguments = 0;
			if (const auto waited = context.WaitTicks.find(thread); waited != context.WaitTicks.end()) {
				lua_pushnumber(thread, context.Clock.SecondsOf(*context.World, waited->second));
				arguments = 1;
				context.WaitTicks.erase(waited);
			} else if (const auto queued = context.PendingArguments.find(thread);
					   queued != context.PendingArguments.end()) {
				arguments = queued->second;
				context.PendingArguments.erase(queued);
				// A script holds the thread too, and `coroutine.close` or an early
				// `coroutine.resume` takes those arguments off it. Resuming with
				// more than it has reads below its stack.
				if (lua_gettop(thread) < arguments) {
					context.PendingErrors.erase(thread);
					ReleaseThread(context, thread, reference);
					return;
				}
			}

			const int status = context.PendingErrors.erase(thread) != 0
								   ? lua_resumeerror(thread, nullptr)
								   : lua_resume(thread, nullptr, arguments);
			if (status == LUA_YIELD) {
				// Yielded again, and `TaskWait` has already re-registered it
				// under a fresh ref. The old one is released here rather than
				// there, because the thread is still running at that point.
				ReleaseThread(context, thread, reference);
				return;
			}

			if (status != LUA_OK) {
				std::string failure = ReportFailedThread(thread, "a resumed task failed");
				if (firstError.empty()) firstError = std::move(failure);
			}

			ReleaseThread(context, thread, reference);
		};

		// **Delayed work first, then deferred.** A `task.delay` due this tick
		// belongs to the tick, and a `task.defer` belongs to the end of the
		// beat - so the deferred pass sees everything the delayed one did. The
		// other order would make `task.defer` mean "before some of this tick"
		// depending on what else was scheduled.
		if (context.Tasks.Holds() || scene::AnythingRests(*context.World))
			context.Tasks.Hold(context.Clock.Now(*context.World), [&](CallbackRef reference) {
				const auto found = context.RetainedValues.find(reference);
				return found != context.RetainedValues.end() &&
					   context.World->Has<scene::Suspended>(found->second.Source);
			});
		context.Tasks.Advance(context.Clock.Now(*context.World), resume);
		context.Tasks.DrainDeferred(resume);
		return firstError;
	}

	bool ThreadIsScheduled(LuauContext &context, lua_State *thread) {
		return context.Threads.find(thread) != context.Threads.end();
	}

	LuauContext::HandlerThread AcquireHandlerThread(lua_State *state, ecs::Entity source) {
		LuauContext &context = ContextOf(state);
		LuauContext::HandlerThread handler;
		if (!context.IdleThreads.empty()) {
			handler = context.IdleThreads.back();
			context.IdleThreads.pop_back();
		} else {
			handler.Thread = lua_newthread(state);
			luaL_sandboxthread(handler.Thread);
			handler.Registry = lua_ref(state, -1);
			lua_pop(state, 1);
		}
		context.ThreadSources.insert_or_assign(handler.Thread, source);
		return handler;
	}

	void ReleaseHandlerThread(lua_State *state, LuauContext::HandlerThread handler, int status) {
		// Enough for handlers that fire signals from inside handlers; past it a
		// thread is let go rather than kept.
		constexpr size_t MAXIMUM_IDLE = 16;
		LuauContext &context = ContextOf(state);

		// A clean finish leaves the thread at its base with only its results
		// on the stack, which is the state a new thread starts in. A thread a
		// task queued is still someone's continuation, and a yielded or failed
		// one is not at its base.
		const bool reusable = status == LUA_OK && lua_status(handler.Thread) == LUA_OK &&
							  context.IdleThreads.size() < MAXIMUM_IDLE &&
							  !ThreadIsScheduled(context, handler.Thread);
		if (reusable) {
			lua_settop(handler.Thread, 0);
			context.IdleThreads.push_back(handler);
			return;
		}
		lua_unref(state, handler.Registry);
	}
}
