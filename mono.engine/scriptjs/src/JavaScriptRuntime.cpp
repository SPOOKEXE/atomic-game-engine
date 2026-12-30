#include "JavaScriptRuntime.hpp"

#include "JsBindings.hpp"
#include "SourceMap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Paths.hpp>
#include <engine/scene/AuthoredAffordance.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/characters/ToolActivation.hpp>
#include <engine/scene/environment/PhysicalParticleField.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/script/AffordanceService.hpp>
#include <engine/script/ContactSignals.hpp>
#include <engine/script/DataScriptExecutor.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/ParticleEvents.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/RequirePath.hpp>
#include <engine/script/SkinContactEvents.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/Subtree.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/script/VegetationService.hpp>
#include <engine/scriptjs/Runtime.hpp>

#include <QuickJsFrames.h>
#include <cstdint>
#include <quickjs.h>
#include <string>

namespace engine::script {

	JavaScriptRuntime::EntryGuard::EntryGuard(const JavaScriptRuntime &runtime) : Crossing(runtime) {
		// Only the outermost entry adopts the current stack; nested entries retain
		// that anchor so a callback cannot reset the recursion bound.
		if (Crossing && runtime.Depth == 1) JS_UpdateStackTop(runtime.Vm);
	}

	JavaScriptRuntime::EntryGuard::operator bool() const {
		return static_cast<bool>(Crossing);
	}

	namespace {
		// The step counter, hung off the runtime.
		//
		// `Taken` only ever goes up, and `Base` is where the call now running
		// started. The budget is the difference, so one call spends one budget
		// however many chunks, reactions or handlers it turns into, and
		// `StepsTaken` is still a figure two readings can be subtracted.
		//
		// Both are in safepoints, which is what a Luau step is.
		struct Budget {
			uint64_t Limit = 0;
			uint64_t JobLimit = 0;
			uint64_t Taken = 0;
			uint64_t Base = 0;
			// Told of large allocations, which are work no safepoint counts.
			struct Growth : MonoJsGrowth {
				Budget *Owner = nullptr;
			} Allocations;
			JSContext *Context = nullptr;

			bool Spent() const {
				return Limit != 0 && Taken - Base > Limit;
			}
		};

		// About what clearing or copying the bytes costs, as on the Luau side.
		void ChargeAllocation(MonoJsGrowth *growth, size_t bytes) {
			constexpr size_t BYTES_PER_STEP = 64;
			Budget &budget = *static_cast<Budget::Growth *>(growth)->Owner;
			budget.Taken += bytes / BYTES_PER_STEP;
			// The handler refuses, and it is up to ten thousand safepoints away.
			if (budget.Spent() && budget.Context != nullptr) mono_js_poll_soon(budget.Context);
		}

		// Called at safepoints. This is what bounds `while (true) {}`.
		//
		// Counted rather than timed, and the reason is the same one the Luau
		// side gives: a wall-clock deadline makes whether a script finished
		// depend on how busy the machine was, so a recording made on a fast
		// machine would replay differently on a slow one. That is the desync
		// rule 5 names, arriving through the one mechanism meant to prevent it.
		//
		// **Once tripped it stays tripped until the next call resets `Base`.**
		// Zeroing the counter here was two bugs at once: every queued job got a
		// fresh budget, so a script that could keep queuing work could not be
		// cut off at all; and `StepsTaken` lost exactly the script that had
		// spent the most.
		//
		// **One call stands for every safepoint since the last**, because
		// QuickJS polls this handler on a divider rather than at each one.
		// Counting calls instead made the default budget two million million
		// safepoints, which no `while (true) {}` ever spent.
		int Interrupt(JSRuntime *, void *opaque) {
			auto *budget = static_cast<Budget *>(opaque);
			budget->Taken += static_cast<uint64_t>(mono_js_safepoints_per_poll());
			return budget->Spent() ? 1 : 0;
		}

		// The own, string-keyed property names of `value`, for
		// `Runtime::Surface`.
		//
		// **Own rather than inherited**, so walking `globalThis` does not drag
		// in `Object.prototype` and offer `hasOwnProperty` beside `workspace`.
		//
		// **Enumerable and not**, which is `JS_GPN_STRING_MASK` without
		// `JS_GPN_ENUM_ONLY` and is load-bearing rather than lax: most of this
		// engine's globals arrive through `JS_SetPropertyFunctionList`, which
		// marks what it writes non-enumerable, so asking for the enumerable
		// ones alone would find almost none of the surface this exists to
		// report.
		std::vector<std::string> OwnPropertyNames(JSContext *context, JSValueConst value) {
			std::vector<std::string> names;
			if (!JS_IsObject(value)) {
				return names;
			}

			JSPropertyEnum *properties = nullptr;
			uint32_t count = 0;
			if (JS_GetOwnPropertyNames(context, &properties, &count, value, JS_GPN_STRING_MASK) != 0) {
				return names;
			}

			names.reserve(count);
			for (uint32_t index = 0; index < count; index++) {
				if (const char *text = JS_AtomToCString(context, properties[index].atom); text != nullptr) {
					names.emplace_back(text);
					JS_FreeCString(context, text);
				}
			}

			JS_FreePropertyEnum(context, properties, count);
			return names;
		}

		std::string ThrownText(JSContext *context, JSValueConst thrown);

		// The exception, with its stack when it has one.
		std::string ExceptionText(JSContext *context) {
			JSValue thrown = JS_GetException(context);
			std::string message = ThrownText(context, thrown);
			JS_FreeValue(context, thrown);
			return message;
		}

		// A thrown value as text, with its stack when it has one.
		std::string ThrownText(JSContext *context, JSValueConst thrown) {
			std::string message;
			if (const char *text = JS_ToCString(context, thrown); text != nullptr) {
				message = text;
				JS_FreeCString(context, text);
			}

			JSValue stack = JS_GetPropertyStr(context, thrown, "stack");
			if (!JS_IsUndefined(stack)) {
				if (const char *text = JS_ToCString(context, stack); text != nullptr) {
					message += "\n";
					message += text;
					JS_FreeCString(context, text);
				}
			}

			JS_FreeValue(context, stack);
			if (message.empty()) {
				return "the script failed";
			}
			// The text is the script's to choose, and it is searched for every
			// source name and then logged.
			constexpr size_t LONGEST_FAILURE = 16384;
			if (message.size() > LONGEST_FAILURE) message.resize(LONGEST_FAILURE);
			return NameJsSources(context, std::move(message));
		}

		JSValue PackageDeferred(JSContext *context, JSValueConst, int, JSValueConst *) {
			return JS_ThrowTypeError(context, "data-script packages may not schedule deferred work");
		}

		JSValue PackageSeedStream(JSContext *context, JSValueConst, int count, JSValueConst *values) {
			const auto *package = JsOf(context).Package;
			if (package == nullptr) return JS_ThrowTypeError(context, "Package is unavailable");
			if (count != 1) return JS_ThrowTypeError(context, "Package.seedStream expects one name");
			const char *name = JS_ToCString(context, values[0]);
			if (name == nullptr) return JS_EXCEPTION;
			const uint64_t seed = package->SeedStream(name);
			JS_FreeCString(context, name);
			const std::string value = std::to_string(seed);
			return JS_NewStringLen(context, value.data(), value.size());
		}

		JSValue PackageAsset(JSContext *context, JSValueConst, int count, JSValueConst *values) {
			const auto *package = JsOf(context).Package;
			if (package == nullptr) return JS_ThrowTypeError(context, "Package is unavailable");
			if (count != 1) return JS_ThrowTypeError(context, "Package.asset expects one path");
			const char *path = JS_ToCString(context, values[0]);
			if (path == nullptr) return JS_EXCEPTION;
			const auto bytes = package->Asset(path);
			JS_FreeCString(context, path);
			if (!bytes) return JS_ThrowTypeError(context, "Package asset is not declared");
			return JS_NewArrayBufferCopy(
				context, reinterpret_cast<const uint8_t *>(bytes->data()), bytes->size()
			);
		}

		void SetFrozen(JSContext *context, JSValue object, const char *name, JSValue value) {
			JS_DefinePropertyValueStr(context, object, name, value, JS_PROP_ENUMERABLE);
		}

		void OpenDataPackage(JSContext *context) {
			const auto *package = JsOf(context).Package;
			if (package == nullptr) return;
			JSValue global = JS_GetGlobalObject(context);
			JSValue value = JS_NewObject(context);
			const std::string seed = std::to_string(package->Manifest().Seed);
			SetFrozen(context, value, "seed", JS_NewStringLen(context, seed.data(), seed.size()));
			JSValue parameters = JS_NewObject(context);
			for (const DataScriptParameter &parameter : package->Manifest().Parameters) {
				switch (parameter.Value.Type) {
				case DataScriptScalar::Kind::Boolean:
					SetFrozen(
						context,
						parameters,
						parameter.Name.c_str(),
						JS_NewBool(context, parameter.Value.Boolean)
					);
					break;
				case DataScriptScalar::Kind::Integer: {
					const std::string integer = std::to_string(parameter.Value.Integer);
					SetFrozen(
						context,
						parameters,
						parameter.Name.c_str(),
						JS_NewStringLen(context, integer.data(), integer.size())
					);
				} break;
				case DataScriptScalar::Kind::Number:
					SetFrozen(
						context,
						parameters,
						parameter.Name.c_str(),
						JS_NewFloat64(context, parameter.Value.Number)
					);
					break;
				case DataScriptScalar::Kind::String:
					SetFrozen(
						context,
						parameters,
						parameter.Name.c_str(),
						JS_NewStringLen(context, parameter.Value.String.data(), parameter.Value.String.size())
					);
					break;
				}
			}
			JS_FreezeObject(context, parameters);
			SetFrozen(context, value, "parameters", parameters);
			SetFrozen(
				context, value, "seedStream", JS_NewCFunction(context, PackageSeedStream, "seedStream", 1)
			);
			SetFrozen(context, value, "asset", JS_NewCFunction(context, PackageAsset, "asset", 1));
			JS_FreezeObject(context, value);
			JS_DefinePropertyValueStr(context, global, "Package", value, JS_PROP_ENUMERABLE);
			const JSAtom promise = JS_NewAtom(context, "Promise");
			JS_DeleteProperty(context, global, promise, 0);
			JS_FreeAtom(context, promise);

			JSValue task = JS_NewObject(context);
			for (const char *name : {"wait", "defer", "delay", "spawn"})
				SetFrozen(context, task, name, JS_NewCFunction(context, PackageDeferred, name, 0));
			JS_FreezeObject(context, task);
			JS_DefinePropertyValueStr(context, global, "task", task, JS_PROP_ENUMERABLE);
			JS_FreeValue(context, global);
		}

	}

	JavaScriptRuntime::JavaScriptRuntime(ecs::Store &store, const RuntimeLimits &limits)
		: Runtime(store, limits) {
		auto *budget = new Budget();
		budget->Limit = limits.StepBudget;
		budget->JobLimit = limits.JobBudget;
		budget->Allocations.Least = 4096;
		budget->Allocations.Grew = ChargeAllocation;
		budget->Allocations.Owner = budget;
		Vm = mono_js_new_runtime(&budget->Allocations);

		// A hard ceiling rather than a hope. Allocation past it fails inside
		// QuickJS, which surfaces as an ordinary script error rather than as a
		// bad_alloc somewhere in the middle of an interpreter.
		if (limits.MemoryBytes != 0) {
			JS_SetMemoryLimit(Vm, limits.MemoryBytes);
		}
		JS_SetMaxStackSize(Vm, 1u * 1024u * 1024u);

		JS_SetInterruptHandler(Vm, Interrupt, budget);
		JS_SetRuntimeOpaque(Vm, budget);

		// **Built up from nothing rather than trimmed down**, which is the same
		// stance the Luau side takes with `os` and `debug` - and it is not
		// stylistic. `JS_NewContext` adds every intrinsic including **`Date`**,
		// and a script that branches on `Date.now()` produces a run that does
		// not replay; `just replay-check` would then fail a long way from the
		// script that caused it. A test asserted `Date` was absent and found it
		// present, which is exactly why the list is written out.
		//
		// What is here is the language and the things a scene needs. What is
		// not: **`Date`**, which is a wall clock (`DateTime` and `os` read the
		// world's anchored clock instead); and **`Proxy`**, with which a
		// script could wrap an instance and intercept the property surface.
		// There is no timer, no `setTimeout`, no `fetch` and no module loader,
		// because none of those exist unless a host installs them and this one
		// does not.
		//
		// `JS_AddIntrinsicEval` is here and was not at first, which cost a run:
		// **`JS_Eval` - the C entry point that runs a script at all - needs
		// it.** Excluding it did not produce a sandbox, it produced
		// "TypeError: eval is not supported" for every script. The global
		// `eval` it also installs is deleted below.
		Context = JS_NewContextRaw(Vm);
		budget->Context = Context;
		JS_AddIntrinsicBaseObjects(Context);
		JS_AddIntrinsicEval(Context);
		JS_AddIntrinsicRegExp(Context);
		JS_AddIntrinsicJSON(Context);
		JS_AddIntrinsicMapSet(Context);
		JS_AddIntrinsicTypedArrays(Context);
		JS_AddIntrinsicPromise(Context);
		// A rejection nothing handles is reported after the jobs drain; see
		// `ReportRejections`.
		JS_SetHostPromiseRejectionTracker(
			Vm,
			[](JSContext *context, JSValueConst promise, JSValueConst reason, bool handled, void *opaque) {
				auto &runtime = *static_cast<JavaScriptRuntime *>(opaque);
				const void *const key = JS_VALUE_GET_PTR(promise);
				if (handled) {
					const auto found = runtime.RejectionAt.find(key);
					if (found == runtime.RejectionAt.end()) return;
					const Rejection gone = std::exchange(runtime.Rejections[found->second], {});
					runtime.RejectionAt.erase(found);
					JS_FreeValue(context, gone.Promise);
					JS_FreeValue(context, gone.Reason);
					return;
				}
				runtime.RejectionAt.insert_or_assign(key, runtime.Rejections.size());
				runtime.Rejections.push_back({JS_DupValue(context, promise), JS_DupValue(context, reason)});
			},
			this
		);

		// **`BigInt` is absent because it does not free cleanly on a raw
		// context**, not because it was unwanted. `JS_AddIntrinsicBigInt` over
		// `JS_NewContextRaw` leaves an object alive, and `JS_FreeRuntime`
		// asserts `list_empty(&rt->gc_obj_list)` on teardown - reproduced
		// against upstream in isolation, with every other intrinsic in this
		// list clean and `JS_NewContext` (which adds them all) clean too.
		//
		// Nothing here needs it: `PropertyType::Int64` marshals through a
		// double, because the property surface has no value wide enough to need
		// arbitrary precision. Revisit when one does, and check the teardown
		// again rather than assuming it was fixed.

		OpenJsBindings(Context, Store, limits.Role, limits.EffectiveCapabilities());
		JsOf(Context).OwnerRuntime = this;
		if (limits.Origin == ScriptOrigin::Plugin) JsOf(Context).Clock.FollowBeats();
		BindProceduralEndpoint();
		JsOf(Context).Procedural = ProceduralEndpointForWorld();
		JsOf(Context).RuntimeIdentity = Identity();
		JsOf(Context).DataCapture = limits.DataCapture;
		JsOf(Context).NodeGraphSource = limits.NodeGraphs;
		JsOf(Context).Compute = ComputeEndpoint();
		JsOf(Context).DataLifecycle = limits.DataLifecycle;
		JsOf(Context).Sockets.SetFactory(limits.WebSockets, limits.Role);
		JsOf(Context).Requests.SetFactory(limits.HttpRequests, limits.Role);
		JsOf(Context).ModuleHost = limits.Modules;
		OpenJsSurface(Context);
		OpenJsScopes(Context);

		// `eval` removed after the fact, because the intrinsic that provides
		// `JS_Eval` provides the global too and they cannot be separated at
		// registration.
		//
		// **Stated rather than overclaimed:** this closes the obvious door and
		// not every door. `new Function("...")` still compiles a string, and
		// removing `Function` would take every function expression with it. A
		// script assembling its own source is a script no manifest describes,
		// which is a reason to keep watching this rather than a hole a game can
		// be exploited through - it is the same VM, the same bindings and the
		// same refusals on the other side of it.
		{
			JSValue global = JS_GetGlobalObject(Context);
			const JSAtom name = JS_NewAtom(Context, "eval");
			JS_DeleteProperty(Context, global, name, 0);
			JS_FreeAtom(Context, name);
			JS_FreeValue(Context, global);
		}
	}

	namespace {
		// What a module is called in an error and a traceback: the host's
		// chunk name when it supplies one, else its program path.
		std::string ModuleLabel(JsContext &bound, ecs::Entity module, std::string_view fallback) {
			if (bound.ModuleHost.ChunkName) {
				std::string named = bound.ModuleHost.ChunkName(module);
				if (!named.empty()) return named;
			}
			return std::string(fallback);
		}

		// `require(moduleScript)` or `require("./a")`. The
		// JavaScript twin of the Luau `Require`: one value per module, shared by
		// every caller, and a module is its chunk's `return` value.
		JSValue
		Require(JSContext *context, JSValueConst, int count, JSValueConst *values, int, JSValueConst *data) {
			JsContext &bound = JsOf(context);
			ecs::Store &store = *bound.World;
			const ecs::Entity requirer = JsEntityOf(context, data[0]);

			ecs::Entity module;
			if (count > 0 && JS_IsString(values[0])) {
				const char *path = JS_ToCString(context, values[0]);
				if (path == nullptr) return JS_EXCEPTION;
				const std::string text(path);
				JS_FreeCString(context, path);
				std::string error;
				const bool resolved = bound.ModuleHost.Resolve
										  ? bound.ModuleHost.Resolve(requirer, text, module, error)
										  : ResolveGameRequire(store, requirer, text, module, error);
				if (!resolved) {
					return JS_ThrowPlainError(context, "%s", error.c_str());
				}
			} else if (count > 0) {
				module = JsEntityOf(context, values[0]);
			}
			if (!InstanceAlive(store, module) || !InstanceIsA(store, module, ModuleScriptClass())) {
				return JS_ThrowTypeError(context, "require expects a ModuleScript");
			}

			const HostRole &role = JsExecutionRole(context);
			const bool client = role.Client && !role.Server;
			auto &modules = client ? bound.ClientModules : bound.Modules;
			if (const auto found = modules.find(module.Id); found != modules.end()) {
				return JS_DupValue(context, Held(context, found->second));
			}

			core::Name path;
			std::string program;
			std::string error;
			if (!ReadProgram(store, module, path, program, error)) {
				return JS_ThrowPlainError(context, "%s", error.c_str());
			}
			const std::string label = ModuleLabel(bound, module, path.Text());
			for (const ecs::Entity loading : bound.LoadingModules) {
				if (loading != module) continue;
				const std::string from = ModuleLabel(
					bound,
					bound.LoadingModules.back(),
					InstanceNameOf(store, bound.LoadingModules.back()).Text()
				);
				return JS_ThrowPlainError(
					context,
					"require cycle: '%s' requires '%s', which is already being required",
					from.c_str(),
					label.c_str()
				);
			}

			const std::string chunk = RegisterJsSource(context, label, role, module);
			const std::string source = "(function(Instance,script,require){" + program + "\n})";
			JSValue function = JS_Eval(
				context,
				source.data(),
				source.size(),
				chunk.c_str(),
				JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_STRICT
			);
			if (JS_IsException(function)) return function;

			bound.LoadingModules.push_back(module);
			JSValue arguments[]{
				MakeJsInstanceConstructor(context, client),
				MakeJsInstance(context, module),
				MakeJsRequire(context, module),
			};
			JSValue value = JS_Call(context, function, JS_UNDEFINED, 3, arguments);
			for (JSValue &argument : arguments)
				JS_FreeValue(context, argument);
			JS_FreeValue(context, function);
			bound.LoadingModules.pop_back();
			if (JS_IsException(value)) return value;
			if (JS_IsUndefined(value)) {
				return JS_ThrowTypeError(context, "module '%s' did not return a value", label.c_str());
			}

			modules.insert_or_assign(module.Id, Retain(context, value));
			return value;
		}
	}

	JSValue MakeJsRequire(JSContext *context, ecs::Entity requirer) {
		JSValue self = MakeJsInstance(context, requirer);
		JSValue function = JS_NewCFunctionData2(context, Require, "require", 1, 0, 1, &self);
		JS_FreeValue(context, self);
		return function;
	}

	bool
	JavaScriptRuntime::FireHostEvent(ecs::Entity subject, std::string_view event, HostArguments arguments) {
		MarkWorldSwapUsed();
		EntryGuard guard(*this);
		if (!guard) {
			return false;
		}
		Error.clear();
		if (auto *budget = static_cast<Budget *>(JS_GetRuntimeOpaque(Vm)); budget != nullptr) {
			budget->Base = budget->Taken;
		}

		std::vector<JSValue> values;
		values.reserve(arguments.size());
		for (const HostValue &argument : arguments) {
			values.push_back(PushJsHostValue(Context, argument));
		}
		Error = FireJsSignal(
			Context,
			SignalKind::HostEvent,
			subject,
			static_cast<int>(values.size()),
			values.empty() ? nullptr : values.data(),
			core::Name(event)
		);
		for (JSValue value : values)
			JS_FreeValue(Context, value);
		if (!Error.empty()) return false;
		return DrainJobs();
	}

	JavaScriptRuntime::~JavaScriptRuntime() {
		// **The store's listeners go before the VM does.** The removal hook
		// captures this `JSContext *`, and a store that outlived the runtime
		// would call into a freed context the next time anything in the world
		// was destroyed - which is the ordinary case, because a world is
		// destroyed after the scripts that built it. `CloseJsBindings` takes
		// the change subscriptions back for the same reason.
		if (Context != nullptr) {
			const JsContext *bound = &JsOf(Context);
			Store.ClearDescendantRemoving(bound);
			Store.StopObservingTree(bound);
			for (const Rejection &rejection : std::exchange(Rejections, {})) {
				JS_FreeValue(Context, rejection.Promise);
				JS_FreeValue(Context, rejection.Reason);
			}
			RejectionAt.clear();
			// Node graph objects hold retained values in this context.
			JsOf(Context).NodeGraphs.reset();
			CloseJsBindings(Context);
			JS_FreeContext(Context);
		}
		if (Vm != nullptr) {
			auto *budget = static_cast<Budget *>(JS_GetRuntimeOpaque(Vm));
			JS_FreeRuntime(Vm);
			delete budget;
		}
	}

	bool JavaScriptRuntime::DrainJobs() {
		// **The host drives the microtask queue, and this loop is the whole
		// reason a JavaScript VM can live under `world::Driver` at all.**
		//
		// A runtime that owned its own event loop would resolve promise
		// reactions whenever it liked - mid-tick, in an order nothing chose -
		// and that is the desync rule 5 names. `JS_ExecutePendingJob` hands
		// that decision to us, so reactions run at a point the engine picks and
		// in the order the queue holds them. An embeddable JS engine without
		// this API would have had to be rejected on rule 5 alone, whatever else
		// it offered.
		//
		// **Bounded, because a reaction may queue a reaction.** A `then` on a
		// resolved promise, called from the reaction that promise runs, never
		// empties the queue - and an unbounded loop here is a tick that never
		// ends, which is rule 5's boundary gone. The step budget reaches it late:
		// a job is a call or two, and what one costs around those is not counted.
		//
		// **A count and not a deadline**, so two runs of one recording drain
		// the same number of jobs whatever else the machine was doing. A
		// wall-clock cut-off would make `just determinism` and `just
		// replay-check` machine-dependent, which is the failure the bound
		// exists to prevent.
		//
		// **The refusal belongs to the script**, so it arrives as an ordinary
		// script error a caller reports and not as a host that stopped. The
		// jobs already queued stay queued; the next call drains at most another
		// `JobLimit` of them and refuses again, which is what keeps the cost
		// per tick bounded rather than pretending the queue can be emptied.
		auto *budget = static_cast<Budget *>(JS_GetRuntimeOpaque(Vm));
		const uint64_t jobLimit = budget != nullptr ? budget->JobLimit : 0;

		// Every way out closes what the chunk and its reactions left open.
		const struct SpanCloser {
			ProfileSpans &Spans;
			~SpanCloser() {
				Spans.CloseFrom(0);
			}
		} closer{JsOf(Context).Spans};

		for (uint64_t drained = 0;; drained++) {
			if (jobLimit != 0 && drained >= jobLimit) {
				Error = "script exceeded its microtask budget: " + std::to_string(jobLimit) +
						" queued jobs ran and the queue was still not empty";
				return false;
			}

			JSContext *pending = nullptr;
			const int status = JS_ExecutePendingJob(JS_GetRuntime(Context), &pending);
			if (status == 0) {
				ReportRejections();
				return true;
			}
			if (status < 0) {
				Error = ExceptionText(pending != nullptr ? pending : Context);
				ReportRejections();
				return false;
			}
		}
	}

	std::string ReportJsFailure(JSContext *context, JSValueConst thrown, std::string_view prefix) {
		JsContext &bound = JsOf(context);
		const std::string failure = ThrownText(context, thrown);
		// The script is the one whose source the first stack frame names.
		std::string name = "?";
		if (const size_t open = failure.find('('); open != std::string::npos && bound.World != nullptr) {
			const size_t colon = failure.find(':', open);
			if (colon != std::string::npos) {
				// Among the sources this VM ran and not the whole world: a script
				// can fail a thousand times in a beat.
				const std::string_view file = std::string_view(failure).substr(open + 1, colon - open - 1);
				ecs::Entity source;
				for (const auto &[atom, origin] : bound.SourceOrigins) {
					if (origin.OriginalName != file || origin.Source == ecs::NULL_ENTITY) continue;
					if (source == ecs::NULL_ENTITY || origin.Source.Id < source.Id) source = origin.Source;
				}
				if (bound.World->Alive(source))
					name = std::string(bound.World->InstanceNameOf(source).Text());
			}
		}
		ENGINE_ERROR("script '{}': {}{}", name, prefix, failure);
		bound.LoggedFailures.insert(failure);
		return failure;
	}

	void JavaScriptRuntime::ReportRejections() {
		constexpr size_t MOST_REPORTED = 16;
		// Taken first: naming a reason runs its `toString`, which can reject more.
		RejectionAt.clear();
		size_t reported = 0, unreported = 0;
		for (const Rejection &rejection : std::exchange(Rejections, {})) {
			if (JS_IsUndefined(rejection.Promise)) continue;
			if (reported < MOST_REPORTED) {
				(void)ReportJsFailure(Context, rejection.Reason, "unhandled rejection: ");
				reported++;
			} else {
				unreported++;
			}
			JS_FreeValue(Context, rejection.Promise);
			JS_FreeValue(Context, rejection.Reason);
		}
		if (unreported != 0) ENGINE_ERROR("{} more unhandled rejections", unreported);
	}

	uint64_t JavaScriptRuntime::StepsTaken() const {
		const auto *budget = Vm != nullptr ? static_cast<const Budget *>(JS_GetRuntimeOpaque(Vm)) : nullptr;
		return budget != nullptr ? budget->Taken : 0;
	}

	VmMemorySnapshot JavaScriptRuntime::MemorySnapshot() const {
		if (Vm == nullptr) {
			return {};
		}
		JSMemoryUsage usage{};
		JS_ComputeMemoryUsage(Vm, &usage);
		if (usage.malloc_size < 0 || usage.malloc_count < 0) {
			return {};
		}
		VmMemorySnapshot snapshot;
		snapshot.Basis = VmMemoryBasis::QuickJsChargedBytes;
		snapshot.LiveBytes = static_cast<uint64_t>(usage.malloc_size);
		snapshot.LiveBlocks = static_cast<uint64_t>(usage.malloc_count);
		return snapshot;
	}

	void JavaScriptRuntime::SetHost(HostSurface *host) {
		if (host != nullptr && !Can(ScriptCapabilities::PluginHost)) {
			Error = "script runtime lacks the 'plugin-host' capability";
			return;
		}

		JsOf(Context).Host = host;
		OpenJsHost(Context);
	}

	bool JavaScriptRuntime::Invoke(HostCallback callback, HostArguments arguments) {
		HostValue ignored;
		return Invoke(callback, arguments, ignored);
	}

	bool
	JavaScriptRuntime::ResolveHostCall(uint64_t token, bool succeeded, HostValue value, std::string failure) {
		if (Context == nullptr) return false;
		JsContext &bound = JsOf(Context);
		if (!bound.AwaitedHostCalls.contains(token)) return false;
		bound.HostResolutions.push_back(
			JsContext::HostResolution{token, succeeded, std::move(value), std::move(failure)}
		);
		return true;
	}

	bool JavaScriptRuntime::Invoke(HostCallback callback, HostArguments arguments, HostValue &result) {
		MarkWorldSwapUsed();
		EntryGuard guard(*this);
		if (!guard) {
			return false;
		}

		Error.clear();
		ReapJsScripts(Context);
		if (auto *budget = static_cast<Budget *>(JS_GetRuntimeOpaque(Vm)); budget != nullptr) {
			budget->Base = budget->Taken;
		}

		if (!CallJsHostCallback(Context, callback, arguments, Error, &result)) {
			return false;
		}
		return DrainJobs();
	}

	void JavaScriptRuntime::Release(HostCallback callback) {
		ReleaseJsHostCallback(Context, callback);
	}

	bool JavaScriptRuntime::Run(std::string_view source, std::string_view name) {
		return RunSource(source, name, Role(), ecs::NULL_ENTITY);
	}

	bool JavaScriptRuntime::RunSource(
		std::string_view source, std::string_view name, const HostRole &execution, ecs::Entity instance
	) {
		MarkWorldSwapUsed();
		EntryGuard guard(*this);
		if (!guard) {
			return false;
		}

		Error.clear();
		OpenDataPackage(Context);

		// A fresh budget for this chunk, and the counter keeps running. The
		// chunk and every reaction it queues share what is set here, which is
		// what makes `DrainJobs` spend a budget rather than hand one out.
		if (auto *budget = static_cast<Budget *>(JS_GetRuntimeOpaque(Vm)); budget != nullptr) {
			budget->Base = budget->Taken;
		}

		ReapJsScripts(Context);
		const std::string chunkName = RegisterJsSource(Context, name, execution, instance);
		std::string scoped;
		if (instance != ecs::NULL_ENTITY) {
			// Function parameters become lexical bindings retained by callbacks and async continuations.
			scoped = "(function(Instance,script,require){";
			scoped.append(source);
			scoped += "\n})";
			source = scoped;
		}
		JsOf(Context).SpawnFailure.clear();
		// **Strict mode, and it is load-bearing rather than tidy.** An instance
		// is made non-extensible so a script cannot bolt a field onto it, and
		// in sloppy mode assigning to a non-extensible object *silently does
		// nothing* - so `part.Transparency = 0.5` would look like it worked and
		// read back as undefined. Strict mode turns that into the TypeError a
		// Luau script already gets from `__newindex`.
		JSValue result = JS_Eval(
			Context,
			source.data(),
			source.size(),
			chunkName.c_str(),
			JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_STRICT
		);
		if (!JS_IsException(result) && instance != ecs::NULL_ENTITY) {
			JSValue arguments[]{
				MakeJsInstanceConstructor(Context, execution.Client && !execution.Server),
				MakeJsInstance(Context, instance),
				MakeJsRequire(Context, instance)
			};
			JSValue invoked = JS_Call(Context, result, JS_UNDEFINED, 3, arguments);
			for (JSValue &argument : arguments)
				JS_FreeValue(Context, argument);
			JS_FreeValue(Context, result);
			result = invoked;
		}

		if (JS_IsException(result)) {
			JsOf(Context).Spans.CloseFrom(0);
			Error = ExceptionText(Context);
			JS_FreeValue(Context, result);
			return false;
		}
		JS_FreeValue(Context, result);

		// Drained here rather than left for later. Nothing in this version gives
		// a script anything to await, so a pending job at this point is work the
		// script started and did not finish - and finishing the tick with one
		// outstanding is exactly the tick-crossing v0.6 has to decide about
		// deliberately.
		if (!DrainJobs()) {
			return false;
		}

		// Collection placed rather than left to happen. `JS_RunGC` here means
		// the collector runs at a point the host chose, so its timing cannot
		// differ between two runs of one recording.
		JS_RunGC(Vm);
		// As `LuauRuntime::Run` answers: host text hears of a spawned failure, and
		// a script in the world keeps running.
		if (instance == ecs::NULL_ENTITY && !JsOf(Context).SpawnFailure.empty()) {
			Error = std::exchange(JsOf(Context).SpawnFailure, {});
			return false;
		}
		return true;
	}

	DataScriptPackageRunResult JavaScriptRuntime::RunDataScriptPackage(
		const DataScriptPackageContext &context, std::string_view source, std::string_view entry
	) {
		MarkWorldSwapUsed();
		(void)context;
		(void)source;
		(void)entry;
		return {
			.Terminal = DataScriptPackageRunResult::State::Failed,
			.Error = "javascript data-script packages are unsupported"
		};
	}

	bool JavaScriptRuntime::RunInstance(ecs::Entity instance) {
		EntryGuard guard(*this);
		if (!guard) {
			return false;
		}

		Error.clear();

		// **The active container, not a component of its own.** An instance
		// may hold a program per language and `ActiveSourceOf` is the one place
		// that says which one runs - see `script::CodeSourceContainerSelector`.
		if (!ActiveSourceOf(Store, instance).IsValid()) {
			return true;
		}

		// The world's `SourceCache`, then the replicated row, then the
		// filesystem, through the same one function the Luau side uses. Two
		// resolvers is two places to forget one of the three, and both VMs load
		// the same game file and run in the same replica.
		core::Name path;
		std::string program;
		if (!ReadProgram(Store, instance, path, program, Error)) {
			return false;
		}

		const bool client = Store.IsA(instance, LocalScriptClass());
		const HostRole execution{!client, client, Role().Studio};
		const JsContext &bound = JsOf(Context);
		const std::string named =
			bound.ModuleHost.ChunkName ? bound.ModuleHost.ChunkName(instance) : std::string();
		return RunSource(program, named.empty() ? std::string(path.Text()) : named, execution, instance);
	}

	void JavaScriptRuntime::StopScript(ecs::Entity instance) {
		if (instance == ecs::NULL_ENTITY) return;
		StopJsDevices(Context, instance);
		ReapJsScripts(Context, instance);
	}

	bool JavaScriptRuntime::RenderStepped(float delta) {
		DeliverOriginMove();
		EntryGuard guard(*this);
		if (!guard) {
			return false;
		}
		// Its own budget: a frame's handlers are not the tick's.
		if (auto *budget = static_cast<Budget *>(JS_GetRuntimeOpaque(Vm)); budget != nullptr) {
			budget->Base = budget->Taken;
		}
		const scene::PlacingForPicture placing;
		Error = PumpJsRenderStepped(Context, delta);
		// A handler may have queued promise reactions; settled now, not a frame late.
		if (!DrainJobs()) {
			return false;
		}
		return Error.empty();
	}

	void JavaScriptRuntime::FireOriginMoved(const core::Vector3 &shift) {
		EntryGuard guard(*this);
		const ecs::Entity service = scene::WorldStreamingServiceOf(Store);
		if (!guard || !JsOf(Context).Signals.Connected(SignalKind::OriginMoved, service)) return;
		// Its own budget: a move is nobody's beat.
		if (auto *budget = static_cast<Budget *>(JS_GetRuntimeOpaque(Vm)); budget != nullptr)
			budget->Base = budget->Taken;
		JSValue argument = MakeVector3(Context, shift);
		Error = FireJsSignal(Context, SignalKind::OriginMoved, service, 1, &argument);
		JS_FreeValue(Context, argument);
		(void)DrainJobs();
	}

	bool JavaScriptRuntime::Heartbeat(float delta) {
		DeliverOriginMove();
		EntryGuard guard(*this);
		if (!guard) {
			return false;
		}

		// **One budget for the whole beat.** Every connection, every resumed
		// task and every reaction they queue spends the same one, because a
		// budget refreshed per handler bounds no tick: a script gets as many of
		// them as it can arrange to be called.
		if (auto *budget = static_cast<Budget *>(JS_GetRuntimeOpaque(Vm)); budget != nullptr) {
			budget->Base = budget->Taken;
		}
		JsOf(Context).Clock.Beat(delta);

		// **The same four steps in the same order as the Luau side**, because a
		// world scripted in either language must see one sequence: the
		// barrier's deliveries, then what changed, then the resumes due, then
		// the beat. Each of the first three is one of
		// `docs/retired/SCRIPT_CONCURRENCY.md` §1's legal resume sources.
		//
		// **The source mirror comes before all four, exactly where the Luau side
		// puts it** - `LuauRuntime::Heartbeat` carries the argument: the rows it
		// writes are read by `replication::Authority::Publish` after the tick is
		// over, so mirroring at the end would put every client a tick behind
		// every save.
		MirrorSourcePrograms(Store, Mirrored);
		ReapJsScripts(Context);
		JsOf(Context).LoggedFailures.clear();
		ErrorLogged = false;

		Error = PumpJsComputeJobs(Context);
		const std::string editableMeshError = PumpJsEditableMeshJobs(Context);
		if (Error.empty()) {
			Error = editableMeshError;
		}

		const auto note = [&](std::string message) {
			if (Error.empty()) {
				Error = std::move(message);
			}
		};
		note(PumpJsDeliveries(Context, Store));
		// A host reply settles beside the bus replies, for the Luau side's reason.
		note(PumpJsHostCalls(Context));

		{
			std::vector<TeleportResult> results;
			results.swap(PendingTeleportResults);
			for (const TeleportResult &result : results) {
				JSValue arguments[3];
				arguments[0] = JS_NewFloat64(Context, static_cast<double>(result.Id));
				arguments[1] = MakeJsEnumItem(
					Context,
					core::Name("TeleportRequestDecision"),
					core::Name(TeleportRequestDecisionName(result.Decision))
				);
				arguments[2] = JS_NewStringLen(Context, result.Message.data(), result.Message.size());
				note(FireJsSignal(Context, SignalKind::TeleportResult, ecs::NULL_ENTITY, 3, arguments));
				for (JSValue &argument : arguments) {
					JS_FreeValue(Context, argument);
				}
			}
			const auto fire = [&](SignalKind kind, ecs::Entity subject, std::span<JSValue> arguments) {
				note(
					FireJsSignal(Context, kind, subject, static_cast<int>(arguments.size()), arguments.data())
				);
				for (JSValue &argument : arguments)
					JS_FreeValue(Context, argument);
			};
			const auto text = [&](const std::string &value) {
				return JS_NewStringLen(Context, value.data(), value.size());
			};
			const auto *viewer = Store.Resource<scene::LocalPlayer>();
			const SignalTable &signals = JsOf(Context).Signals;
			const bool listening =
				signals.Count(SignalKind::TeleportInitFailed, ecs::NULL_ENTITY) != 0 ||
				(viewer != nullptr && signals.Count(SignalKind::PlayerTeleport, viewer->Instance) != 0);
			for (const TeleportNotice &notice : TakeTeleportSteps(listening)) {
				JSValue step[] = {
					MakeJsEnumItem(
						Context, core::Name("TeleportState"), core::Name(TeleportStateName(notice.State))
					),
					text(notice.Place),
					text(notice.Spawn),
				};
				fire(SignalKind::PlayerTeleport, notice.Player, step);
				if (notice.State != TeleportState::Failed) continue;
				JSValue failure[] = {
					MakeJsInstance(Context, notice.Player),
					MakeJsEnumItem(
						Context, core::Name("TeleportResult"), core::Name(TeleportOutcomeName(notice.Outcome))
					),
					text(notice.Message),
					text(notice.Place),
					MakeJsInstance(Context, Store.Alive(notice.Options) ? notice.Options : ecs::NULL_ENTITY),
				};
				fire(SignalKind::TeleportInitFailed, ecs::NULL_ENTITY, failure);
			}
			const bool awaited =
				JsOf(Context).Signals.Count(SignalKind::LocalPlayerArrivedFromTeleport, ecs::NULL_ENTITY) !=
				0;
			if (const auto join = TakeTeleportArrival(awaited); join.has_value()) {
				const auto *baggage = Store.Resource<TeleportBaggage>();
				const ecs::Entity gui = baggage == nullptr ? ecs::NULL_ENTITY : baggage->ArrivedGui;
				JSValue arrival[] = {
					MakeJsInstance(Context, Store.Alive(gui) ? gui : ecs::NULL_ENTITY),
					FromScriptValue(Context, join->Data),
				};
				fire(SignalKind::LocalPlayerArrivedFromTeleport, ecs::NULL_ENTITY, arrival);
			}
		}

		// **The world's own timed work first, exactly where the Luau side puts
		// it** - see `LuauRuntime::Heartbeat`, which carries the whole argument:
		// a tween and a deadline are not resumes, and everything the rest of the
		// barrier delivers should see the world they already moved.
		note(PumpJsTweens(Context, delta));
		PumpDebris(Store, JsOf(Context).Debris, JsOf(Context).Clock);

		// Device samples first, where the Luau side takes them.
		note(PumpJsDevices(Context));

		// **Input first, and that ordering is the useful one** - the same place
		// `LuauRuntime::Heartbeat` puts it, and for its reason: a bound action's
		// handler writes properties, and those writes should reach their
		// listeners on *this* barrier rather than the next.
		//
		// **It is handed this beat's interface events even though it dispatches
		// none of them**, which is what `gameProcessedEvent` is: a click the 2D
		// tree consumed has to arrive at `InputBegan` marked. The presses go out
		// before it, as the Luau side sends them, and the rest below.
		std::vector<gui::GuiEvent> interfaceEvents;
		interfaceEvents.swap(PendingGuiEvents);
		const std::span<const gui::GuiEvent> interfaceSpan(interfaceEvents);
		const size_t presses = PressesBeforeInput(interfaceSpan);
		note(PumpJsGuiEvents(Context, interfaceSpan.first(presses)));
		note(PumpJsInput(Context, interfaceEvents));

		for (const InputActionNews &news : TakeInputActionNews(Store, JsOf(Context).Signals, InputCursor)) {
			std::vector<JSValue> arguments;
			for (const ScriptValue &argument : news.Arguments)
				arguments.push_back(FromScriptValue(Context, argument));
			note(FireJsSignal(
				Context,
				SignalKind::InputAction,
				ecs::NULL_ENTITY,
				static_cast<int>(arguments.size()),
				arguments.data(),
				news.Signal
			));
			for (const JSValue argument : arguments)
				JS_FreeValue(Context, argument);
		}

		{
			std::vector<core::Name> actions;
			actions.swap(PendingSettingsMenuActions);
			for (const core::Name &action : actions) {
				const std::string_view name = action.Text();
				JSValue argument = JS_NewStringLen(Context, name.data(), name.size());
				note(FireJsSignal(
					Context, SignalKind::SettingsMenuAction, ecs::NULL_ENTITY, 1, &argument, action
				));
				JS_FreeValue(Context, argument);
			}
		}

		// Collisions the particle step logged, then everything else the previous
		// tick recorded, in the order the Luau side delivers it.
		for (const scene::ParticleCollision &collision :
			 TakeParticleCollisions(Store, ParticleCollisionCursor)) {
			JSValue payload = FromScriptValue(Context, ParticleCollisionPayload(collision));
			if (Store.Alive(collision.Hit))
				DefineJsField(Context, payload, "Instance", MakeJsInstance(Context, collision.Hit));
			DefineJsField(Context, payload, "Field", MakeJsInstance(Context, collision.Field));
			note(FireJsSignal(Context, SignalKind::ParticleCollision, collision.Field, 1, &payload));
			JS_FreeValue(Context, payload);
		}

		// Contactors that began pressing a SkinContact, beside the particle collisions.
		for (const scene::SkinContactTouch &touch : TakeSkinContactTouches(Store, SkinContactCursor)) {
			JSValue contactor = MakeJsInstance(Context, touch.Contactor);
			note(FireJsSignal(Context, SignalKind::Touched, touch.Contact, 1, &contactor));
			JS_FreeValue(Context, contactor);
		}

		// What the physics step published, as the Luau side delivers it.
		const SignalTable &signals = JsOf(Context).Signals;
		for (const physics::ContactReport &report : TakeContactReports(Store, signals, ContactReportCursor)) {
			if (const SignalKind kind = TouchSignal(report.Kind); kind != SignalKind::PhysicsContact) {
				for (const auto &[part, other] : {std::pair{report.A, report.B}, {report.B, report.A}}) {
					if (!signals.Connected(kind, part)) continue;
					JSValue argument = MakeJsInstance(Context, other);
					note(FireJsSignal(Context, kind, part, 1, &argument));
					JS_FreeValue(Context, argument);
				}
			}
			if (!signals.Connected(SignalKind::PhysicsContact, ecs::NULL_ENTITY)) continue;
			JSValue payload = FromScriptValue(Context, ContactReportPayload(report));
			DefineJsField(Context, payload, "Part0", MakeJsInstance(Context, report.A));
			DefineJsField(Context, payload, "Part1", MakeJsInstance(Context, report.B));
			note(FireJsSignal(
				Context,
				SignalKind::PhysicsContact,
				ecs::NULL_ENTITY,
				1,
				&payload,
				ContactSignalName(report.Kind)
			));
			JS_FreeValue(Context, payload);
		}
		for (const BreakNews &news : TakeBreakNews(Store, signals, BreakCursor)) {
			JSValue payload = FromScriptValue(Context, news.Record);
			for (const auto &[name, instance] : news.Instances)
				if (name != nullptr && Store.Alive(instance))
					DefineJsField(Context, payload, name, MakeJsInstance(Context, instance));
			note(
				FireJsSignal(Context, SignalKind::PhysicsContact, ecs::NULL_ENTITY, 1, &payload, news.Signal)
			);
			JS_FreeValue(Context, payload);
		}

		// Accepted affordance interactions, beside the particle collisions.
		for (const scene::AffordanceInteraction &interaction :
			 TakeAffordanceInteractions(Store, AffordanceInteractionCursor)) {
			JSValue payload = FromScriptValue(Context, AffordanceInteractionPayload(interaction));
			if (Store.Alive(interaction.Character))
				DefineJsField(Context, payload, "Character", MakeJsInstance(Context, interaction.Character));
			note(FireJsSignal(Context, SignalKind::AffordanceInteracted, interaction.Part, 1, &payload));
			JS_FreeValue(Context, payload);
		}

		// Plants cleared, put back and grown, beside the interactions.
		for (const vegetation::VegetationEvent &event :
			 vegetation::TakeVegetationEvents(Store, VegetationEventCursor)) {
			if (!Store.Alive(event.Layer)) continue;
			JSValue payload = FromScriptValue(Context, VegetationEventPayload(event));
			DefineJsField(Context, payload, "Layer", MakeJsInstance(Context, event.Layer));
			note(FireJsSignal(
				Context,
				SignalKind::Vegetation,
				ecs::NULL_ENTITY,
				1,
				&payload,
				VegetationSignalName(event.What)
			));
			JS_FreeValue(Context, payload);
		}

		// Uses of held tools, beside the interactions.
		for (const scene::ToolActivation &use : scene::TakeToolActivations(Store, ToolActivationCursor)) {
			const SignalKind kind = use.Active ? SignalKind::GuiActivated : SignalKind::ToolDeactivated;
			note(FireJsSignal(Context, kind, use.Tool, 0, nullptr));
		}

		// Chat entries, beside the interactions, as the Luau side delivers them.
		const ecs::Entity chat = scene::ChatServiceOf(Store);
		for (const TextChatMessage &message : TakeTextChatRecords(Store, TextChatCursor)) {
			if (chat == ecs::NULL_ENTITY) continue;
			JSValue payload = FromScriptValue(Context, TextChatMessagePayload(message));
			const SignalKind kind = message.Status == TextChatStatus::Sending
										? SignalKind::TextChatSendingMessage
										: SignalKind::TextChatMessageReceived;
			note(FireJsSignal(Context, kind, chat, 1, &payload));
			JS_FreeValue(Context, payload);
		}

		note(PumpJsChanges(Context));

		// **After the property changes and before the tasks**, exactly as the
		// Luau side orders it: both are "what the previous barrier recorded",
		// and a handler watching a part's position and its ancestry should see
		// one world rather than two.
		note(PumpJsTree(Context));

		// **The tree's other listener, second within this step and never before
		// it** - the same place and the same reason the Luau side puts it: a
		// `ChildAdded` handler and a resumed `WaitForChild` are two scripts told
		// about one arrival, and the signal every listener shares goes first.
		note(PumpJsChildWaiters(Context));

		// After the tree, exactly as the Luau side orders it: a respawn is a
		// model parented into `Workspace` *and* a link written onto the
		// `Player`, and a `CharacterAdded` handler should find a world whose
		// tree signals have already agreed the model is there.
		note(PumpJsCharacters(Context, CharacterCursor));

		// The track clock's reports, where the Luau side delivers them.
		note(PumpJsAnimationEvents(Context, AnimationEventCursor));
		note(PumpJsVideoEvents(Context, VideoEventCursor));
		note(PumpJsSoundEvents(Context, SoundEventCursor));

		// The character step's state changes, where the Luau side delivers them.
		note(PumpJsCharacterStates(Context, StateCursor));

		// Streaming cells that came and went, where the Luau side delivers them.
		note(PumpJsStreamingEvents(Context, StreamingCursor));
		note(PumpJsTerrainRegions(Context, TerrainRegionCursor));

		// Painted masks, where the Luau side delivers them.
		for (const scene::MaskChange &change : scene::TakeMaskChanges(Store, MaskChangeCursor)) {
			const bool there = change.Surface != ecs::NULL_ENTITY && Store.Alive(change.Surface);
			JSValue argument = there ? MakeJsInstance(Context, change.Surface) : JS_NULL;
			note(FireJsSignal(
				Context, SignalKind::SurfaceMaskChanged, ecs::NULL_ENTITY, 1, &argument, change.Mask
			));
			JS_FreeValue(Context, argument);
		}

		// `CollectionService`'s tag edges, where the Luau side delivers them.
		for (const scene::TagChange &change : scene::TakeTagChanges(Store, TagChangeCursor)) {
			const std::string_view tag = change.Tag.Text();
			switch (change.Kind) {
			case scene::TagChangeKind::InstanceAdded:
			case scene::TagChangeKind::InstanceRemoved: {
				if (!Store.Alive(change.Instance)) break;
				JSValue argument = MakeJsInstance(Context, change.Instance);
				note(FireJsSignal(
					Context,
					change.Kind == scene::TagChangeKind::InstanceAdded
						? SignalKind::CollectionInstanceAdded
						: SignalKind::CollectionInstanceRemoved,
					ecs::NULL_ENTITY,
					1,
					&argument,
					change.Tag
				));
				JS_FreeValue(Context, argument);
				break;
			}
			case scene::TagChangeKind::TagRegistered:
			case scene::TagChangeKind::TagReleased: {
				JSValue argument = JS_NewStringLen(Context, tag.data(), tag.size());
				note(FireJsSignal(
					Context,
					change.Kind == scene::TagChangeKind::TagRegistered ? SignalKind::CollectionTagAdded
																	   : SignalKind::CollectionTagRemoved,
					ecs::NULL_ENTITY,
					1,
					&argument
				));
				JS_FreeValue(Context, argument);
				break;
			}
			}
		}

		// Last within step 2 and before the tasks, exactly as the Luau side
		// orders it - see `LuauRuntime::Heartbeat`.
		note(PumpJsGuiEvents(Context, interfaceSpan.subspan(presses)));

		// RemoteEvent calls from the other end of the link, as the Luau side delivers them.
		const auto remoteKind = [](bool toServer) {
			return toServer ? SignalKind::RemoteEvent : SignalKind::RemoteClientEvent;
		};
		const InvokeCallbacks &callbacks = JsOf(Context).InvokeHandlers;
		for (const RemoteEventArrival &call :
			 TakeRemoteEvents(Store, Role(), [&](ecs::Entity event, bool toServer) {
				 return signals.Connected(remoteKind(toServer), event) ||
						callbacks.Find(event, toServer ? InvokeKind::Server : InvokeKind::Client).has_value();
			 })) {
			if (auto *budget = static_cast<Budget *>(JS_GetRuntimeOpaque(Vm)); budget != nullptr)
				budget->Base = budget->Taken;
			if (call.Kind == RemoteCallKind::Ask) {
				AnswerJsQuestion(Context, call);
				continue;
			}
			if (call.Kind != RemoteCallKind::Fire) {
				ResumeJsAnswer(Context, call);
				continue;
			}
			std::vector<JSValue> arguments;
			arguments.reserve(call.Arguments.Items.size() + 1);
			if (call.ToServer) arguments.push_back(MakeJsInstance(Context, call.Sender));
			for (const ScriptValue &argument : call.Arguments.Items)
				arguments.push_back(FromScriptValue(Context, argument));
			note(FireJsSignal(
				Context,
				remoteKind(call.ToServer),
				call.Event,
				static_cast<int>(arguments.size()),
				arguments.data()
			));
			for (JSValue &argument : arguments)
				JS_FreeValue(Context, argument);
		}

		// What the sockets heard, where the Luau side delivers it.
		WebSockets &sockets = JsOf(Context).Sockets;
		sockets.Begin(Store);
		WebSocketDelivery event;
		while (sockets.Next(Store, event)) {
			if (auto *budget = static_cast<Budget *>(JS_GetRuntimeOpaque(Vm)); budget != nullptr)
				budget->Base = budget->Taken;
			std::vector<JSValue> arguments;
			arguments.reserve(event.Arguments.size());
			for (const ScriptValue &argument : event.Arguments)
				arguments.push_back(FromScriptValue(Context, argument));
			note(FireJsSignal(
				Context, event.Kind, event.Subject, static_cast<int>(arguments.size()), arguments.data()
			));
			for (JSValue &argument : arguments)
				JS_FreeValue(Context, argument);
		}
		for (const ecs::Entity retired : sockets.TakeRetired(Store)) {
			ForgetSubtree(
				Store, JsOf(Context).Signals, JsOf(Context).Changes, retired, [this](CallbackRef reference) {
					script::Release(Context, reference);
				}
			);
			Store.DestroyInstance(retired);
		}

		// The requests that ended, where the Luau side resumes them.
		HttpDelivery delivery;
		while (JsOf(Context).Requests.Next(delivery)) {
			if (auto *budget = static_cast<Budget *>(JS_GetRuntimeOpaque(Vm)); budget != nullptr)
				budget->Base = budget->Taken;
			ResumeJsRequest(Context, delivery);
		}

		note(PumpJsTasks(Context));
		note(PumpJsHeartbeat(Context, delta));

		// A connection may have created a promise. Drained here for the same
		// reason `Run` drains: a reaction left outstanding is work crossing a
		// tick boundary at a point nobody chose.
		if (!DrainJobs()) {
			return false;
		}
		if (std::string spawned = std::exchange(JsOf(Context).SpawnFailure, {}); Error.empty())
			Error = std::move(spawned);
		ErrorLogged = !Error.empty() && JsOf(Context).LoggedFailures.contains(Error);
		return Error.empty();
	}

	ScriptSurface JavaScriptRuntime::Surface() const {
		EntryGuard guard(*this);
		if (!guard) {
			return {};
		}

		ScriptSurface surface;
		if (Context == nullptr) {
			return surface;
		}

		// **A host entry, so it gets its own budget** - the same grant `Run` and
		// `Heartbeat` make, and for the reason `LuauRuntime::Surface` gives: the
		// walk below passes safepoints, and a runtime whose last script blew its
		// budget stays tripped until something moves the mark.
		if (auto *budget = static_cast<Budget *>(JS_GetRuntimeOpaque(Vm)); budget != nullptr) {
			budget->Base = budget->Taken;
		}

		JSValue global = JS_GetGlobalObject(Context);

		for (std::string &name : OwnPropertyNames(Context, global)) {
			JSValue value = JS_GetPropertyStr(Context, global, name.c_str());

			VocabularyEntry entry;
			entry.Name = std::move(name);

			if (JS_IsFunction(Context, value)) {
				// **A constructor is a function and is still worth its
				// members.** `Vector3` is callable *and* carries `zero` and
				// `one`, and a walk that stopped at the first fact would offer
				// neither.
				entry.Kind = NameKind::Function;
				entry.Members = OwnPropertyNames(Context, value);
			} else if (JS_IsObject(value)) {
				entry.Kind = NameKind::Container;
				entry.Members = OwnPropertyNames(Context, value);
			} else {
				entry.Kind = NameKind::Value;
			}

			surface.Globals.push_back(std::move(entry));
			JS_FreeValue(Context, value);
		}

		// **The object `InstallJsInstanceMethods` built**, which already holds
		// the signals as accessors - so unlike Luau there is no second list to
		// keep, and the five `JsEcs` appends arrive with the rest.
		JSValue methods = JS_GetPropertyStr(Context, global, "__instanceMethods");
		surface.InstanceMembers = OwnPropertyNames(Context, methods);
		JS_FreeValue(Context, methods);

		JS_FreeValue(Context, global);
		return surface;
	}

	std::unique_ptr<Runtime> MakeJavaScriptRuntime(ecs::Store &store, const RuntimeLimits &limits) {
		return std::make_unique<JavaScriptRuntime>(store, limits);
	}
}
