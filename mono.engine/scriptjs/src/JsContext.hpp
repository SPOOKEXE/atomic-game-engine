#pragma once

// What one JavaScript runtime holds, shared by the two files that build it.
//
// **Its own header rather than a struct inside `JsBindings.cpp`**, because
// v0.6's surface is a second file: the property surface and everything an
// author reaches for *after* it are reviewed differently, and one four-thousand
// line translation unit would have made that impossible. Both files need the
// same state, so the state moved out and neither owns it.
//
// This is the JavaScript twin of `LuauBindings.hpp`'s `LuauContext`, and the
// shared members are deliberately the same types. `SignalTable`, `ChangeQueue`
// and `TaskQueue` decide **ordering**, and ordering is what a recording depends
// on - so the two languages cannot disagree about it, because there is one
// implementation and each binding only supplies the callables.
//
// @tier L9 · shared

#include <engine/ecs/Store.hpp>
#include <engine/script/Actions.hpp>
#include <engine/script/Bus.hpp>
#include <engine/script/Changes.hpp>
#include <engine/script/ChildWaiters.hpp>
#include <engine/script/ComputeBridge.hpp>
#include <engine/script/ComputeJobs.hpp>
#include <engine/script/DataCaptureBridge.hpp>
#include <engine/script/DataLifecycleBridge.hpp>
#include <engine/script/DateTime.hpp>
#include <engine/script/Debris.hpp>
#include <engine/script/DepartedInstances.hpp>
#include <engine/script/EditableMeshJobs.hpp>
#include <engine/script/HttpRequests.hpp>
#include <engine/script/InputEdges.hpp>
#include <engine/script/InvokeCallbacks.hpp>
#include <engine/script/NodeGraphService.hpp>
#include <engine/script/ProfileSpans.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/RenderSteps.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/Scope.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/Signals.hpp>
#include <engine/script/Tasks.hpp>
#include <engine/script/Traceback.hpp>
#include <engine/script/Tweens.hpp>
#include <engine/script/WebSockets.hpp>

#include <cstdint>
#include <memory>
#include <optional>
#include <quickjs.h>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace engine::script {
	class DataScriptPackageContext;
	class JavaScriptRuntime;

	// One neutral service property installed in this VM, and the service it is
	// on.
	//
	// **The service's name rides beside the row because a refusal needs it.**
	// `UserInputService.MouseIcon = 1` has to say which service is refusing, and
	// a `ServiceProperty` carries only its own name - the same sentence the Luau
	// half builds from `ServiceSurface::Name`.
	//
	// @since v0.16
	struct JsServiceProperty {
		const ServiceProperty *Row;
		const char *Service;
	};

	// Everything one JS runtime needs to reach the world, hung off the context
	// rather than a static - two runtimes over two worlds must not be able to
	// reach each other's storage.
	//
	// @since v0.5
	struct JsContext {
		const DataScriptPackageContext *Package = nullptr;
		uint64_t RuntimeIdentity = 0;
		ecs::Store *World = nullptr;
		// Non-owning bridge for native callbacks that enter this VM outside a runtime method.
		JavaScriptRuntime *OwnerRuntime = nullptr;

		// What the host is, for `RunService.IsServer()` and friends.
		HostRole Role;

		// Bytecode filenames identify immutable script side even after a callback resumes.
		struct SourceOrigin {
			HostRole Role;
			std::string OriginalName;
			std::string CompiledName;
			ecs::Entity Source;
		};
		std::unordered_map<JSAtom, SourceOrigin> SourceOrigins;
		// Failures `ReportJsFailure` logged this beat, so the host does not log
		// the one it is handed a second time.
		std::unordered_set<std::string> LoggedFailures;
		// The first failure inside a `task.spawn` since the host last took it. The
		// spawned work ends and its spawner goes on, so this is how a host that
		// asks for one answer still hears of it.
		std::string SpawnFailure;
		// The world layout the last dead-source reap saw; see `ReapJsScripts`.
		uint64_t ReapedIdentity = 0;
		uint64_t ReapedLayout = 0;
		HostRole ClientFallback{false, true, false};
		bool HasClientSource = false;
		// Host result marshalling retains returned functions after their JS frame has unwound.
		ecs::Entity RetainingSource;

		// The services this runtime may reach.
		ScriptCapabilities Access = ScriptCapabilities::None;

		// Installed by the host after bindings exist, one bridge per runtime.
		std::shared_ptr<DataCaptureBridge> DataCapture;
		std::shared_ptr<ComputeBridge> Compute{};
		std::shared_ptr<ProceduralEndpoint> Procedural{};
		std::shared_ptr<DataLifecycleBridge> DataLifecycle;

		// The sockets this VM's scripts opened. They close with it.
		WebSockets Sockets;

		// The requests this VM's scripts wait for. They are cancelled with it.
		HttpRequests Requests;

		// The program surface installed for plugin runtimes.
		HostSurface *Host = nullptr;

		// Stable host callback ids over the callable table below. The callable
		// table owns the QuickJS values and recycles its slots; these ids never
		// expose those implementation details to the host.
		uint64_t NextHostCallback = 0;
		std::unordered_map<uint64_t, CallbackRef> HostCallbacks;

		// What the last host installation added to the global. Kept so replacing
		// or removing a host does not leave stale service objects behind.
		std::string HostGlobal;
		std::vector<std::string> HostServices;

		// The host's `@Class` member names, installed on class prototypes by
		// `InstallJsHostMembers`, and the instance standing for the host global.
		std::vector<std::string> HostMembers;
		ecs::Entity HostInstance;

		// `require`: how a string resolves, each module's value by instance id
		// (one map per execution side, as on the Luau side), and the modules
		// being evaluated, for cycle errors.
		ModuleResolver ModuleHost;
		std::unordered_map<uint64_t, CallbackRef> Modules;
		std::unordered_map<uint64_t, CallbackRef> ClientModules;
		std::vector<ecs::Entity> LoadingModules;

		// The shared machinery.
		SignalTable Signals;

		// Signal kinds a capability warning was already printed for, so a
		// panel of thirty buttons warns once rather than thirty times.
		std::unordered_set<uint8_t> CapabilityWarned;

		// What the input pump last reported, so edges survive frames with no tick.
		InputEdges ReportedInput;
		ScopeTable Scopes;

		// Reused by the two bulk placement methods. The runtime is single-threaded,
		// and each call consumes these before another script method can replace them.
		std::vector<ecs::Entity> PlacementInstances;
		std::vector<core::CFrame> PlacementFrames;

		ChangeQueue Changes;
		TaskQueue Tasks;
		// What `Tasks`, `Waiters` and `Debris` deadlines count in.
		TaskClock Clock;

		// The `os.clock()` reads this VM has made.
		ClockReads Reads;

		// What `ContextActionService` has bound, highest priority first.
		//
		// **Shared with the Luau side and for the three above's reason.** Which
		// handler a press reaches is an ordering rule, and this language could
		// not bind the service at all until the rule had one implementation -
		// see `Actions.hpp`.
		ActionStack Actions;

		// `RunService:BindToRenderStep`'s functions. See `RenderSteps.hpp`.
		RenderStepBindings RenderSteps;

		// How many host callbacks are on the C stack, and the spans
		// `debug.profilebegin` opened inside them. The callback a span was opened
		// in closes it; one opened by a chunk or a reaction closes with the drain.
		uint32_t CallDepth = 0;
		ProfileSpans Spans;

		// How many GUIDs `HttpService.GenerateGUID` has handed out.
		//
		// **A counter rather than a clock or an entropy source, which is what
		// makes a GUID replayable** - `HttpService.cpp` carries the argument.
		// On the context rather than a file-static for this struct's own reason:
		// two runtimes over two worlds must not share one stream.
		uint64_t NextGuid = 0;

		// How many numbers `Math.random` has drawn.
		uint32_t RandomDraws = 0;

		// Every neutral service method installed in this VM, flattened.
		//
		// **What a magic number indexes**, because `JS_NewCFunctionMagic` takes
		// one integer where `lua_pushcclosure` takes the row's address on an
		// upvalue. Appended to as each service is installed and never reordered:
		// a function already built holds its index.
		std::vector<ScriptMethod> ServiceMethods;

		// The script-visible name of each `ServiceMethods` row, at the same index,
		// so a read-only pass can decide by name which calls it allows.
		std::vector<const char *> ServiceMethodNames;
		// Whether each row reads only (`ServiceMethod::ReadsOnly`), same index.
		std::vector<bool> ServiceMethodReadsOnly;

		// How many `World.ForEachParallel` bodies are running. Above zero, every
		// binding that writes the world refuses through `JsWorldWritable`.
		uint32_t ReadOnlyDepth = 0;

		// The `NodeGraph` objects this context built, made on first use. Reset
		// before the context is freed, because dropping one releases values.
		// Engine graphs the host shows; handed to the library when it is made.
		std::shared_ptr<const NodeGraphHost> NodeGraphSource;
		std::unique_ptr<NodeGraphLibrary> NodeGraphs;

		// Every neutral service property installed in this VM, flattened.
		//
		// **A second list beside `ServiceMethods` rather than one**, because a
		// getter and a setter are reached through a different trampoline than a
		// call and merging the two would make a magic number mean two things.
		// Appended to as each service is installed and never reordered.
		std::vector<JsServiceProperty> ServiceProperties;

		// The two queues that step on the fixed tick delta, which are shared for
		// the reason the three above are: what a tween or a deadline *is* names
		// no VM, and the order two of them are drained in is a thing a recording
		// depends on. See `Tweens.hpp` and `Debris.hpp`.
		//@{
		TweenTable Tweens;
		DebrisQueue Debris;
		//@}

		// Every `WaitForChild` this VM has outstanding.
		//
		// **The same type the Luau context holds and for the three above's
		// reason**: a wait's deadline is a tick number and the order two of them
		// are answered in is a thing a recording depends on, so there is one
		// implementation and this binding supplies only the resume. See
		// `ChildWaiters.hpp`.
		ChildWaiters Waiters;

		// The device callbacks of this VM and how far it has read the world's
		// device transitions. See `VirtualDeviceService.hpp`.
		VirtualDeviceHost Devices;

		// How many times this VM has been told that the host stopped automation.
		uint64_t AutomationStops = 0;

		// The context itself, so a callback holding only this can reach the VM.
		JSContext *Js = nullptr;

		// Whether `Store::OnDescendantRemoving` already holds this VM's hook.
		//
		// The store keeps one listener, so this is about not reinstalling an
		// identical one per connection rather than about correctness.
		bool RemovingHooked = false;

		// Whether a removal signal (`DescendantRemoving`, `PlayerRemoving` or
		// `CharacterRemoving`) is connected. The hook is also installed for
		// `ChildRemoved` and the contact signals, which only need `Departed`
		// filled.
		bool RemovingSignals = false;

		// Names of instances that left the tree, readable until delivered.
		DepartedInstances Departed;

		JSClassID InstanceClass = 0;
		JSClassID EnumItemClass = 0;

		// Every `EnumItem` handed out, by enum and member name id, so a member
		// is one object and works as a `Map` key and with `===`.
		std::unordered_map<uint64_t, JSValue> EnumItems;
		JSClassID Vector3Class = 0;
		JSClassID Color3Class = 0;
		JSClassID CFrameClass = 0;

		// v0.6's datatype vocabulary. `Region3` is a `core::AABB` and `Ray` a
		// `core::Ray`, exactly as on the Luau side - the engine had both, and a
		// second spelling of either would be a duplicate.
		JSClassID Vector2Class = 0;
		JSClassID UDimClass = 0;
		JSClassID UDim2Class = 0;
		JSClassID RectClass = 0;
		JSClassID Region3Class = 0;
		JSClassID NumberRangeClass = 0;
		JSClassID NumberSequenceClass = 0;
		JSClassID ColorSequenceClass = 0;
		JSClassID NumberKeypointClass = 0;
		JSClassID ColorKeypointClass = 0;
		JSClassID TweenInfoClass = 0;
		JSClassID RayClass = 0;
		JSClassID RandomClass = 0;
		JSClassID SplineClass = 0;
		JSClassID SignalClass = 0;
		JSClassID ConnectionClass = 0;
		JSClassID ScopeClass = 0;
		JSClassID RaycastParamsClass = 0;
		// `DateTime`, an `int64_t` of Unix milliseconds.
		JSClassID DateTimeClass = 0;
		// What `debug.traceback` returns, with the bytes the live ones hold. The
		// runtime frees the last of them after this is gone, so the count is
		// shared.
		JSClassID TracebackClass = 0;
		std::shared_ptr<size_t> TracebackBytes = std::make_shared<size_t>(0);
		// `debug.addlabel`'s, by frame.
		FrameLabels Labels{UINT32_MAX - 1};

		// What `TweenService.Create` hands back. A class of its own rather than
		// an instance object, for the reason `TAG_TWEEN` gives on the Luau side:
		// the shared instance methods are installed on every instance, and
		// `Play` is not a name a tween may take from every part in the world.
		JSClassID TweenClass = 0;

		// The two device handles, whose payload is a `VirtualDeviceHandle`. Indexed
		// by its kind, and the first is not used.
		JSClassID DeviceClasses[3] = {};

		// What a bound action's handler is handed as its third argument.
		//
		// **A class rather than a plain object**, which is what makes
		// `typeOf(input)` answer `"InputObject"` and what stops a handler being
		// passed something that merely looks like one. Roblox offers no
		// constructor and neither does this: an input report is produced by the
		// pump or not at all.
		JSClassID InputObjectClass = 0;

		// **What a `CallbackRef` means on this side.** The Luau binding puts a
		// registry ref in that integer; this one puts an index into this
		// vector. Nothing shared may interpret either.
		//
		// Slots are recycled through `FreeRefs` rather than the vector growing
		// without bound: a game that connects and disconnects every frame would
		// otherwise leak an index per frame for the life of the world.
		struct Callable {
			JSValue Value = JS_UNDEFINED;
			ecs::Entity Source;
			uint64_t Generation = 1;
		};
		std::vector<Callable> Callables;
		std::vector<CallbackRef> FreeRefs;

		// One prototype per ECS class, built the first time an instance of it
		// is made. **Accessors live on the prototype, not the object**: a scene
		// of five hundred parts would otherwise define five thousand
		// properties, and every one of them would be the same closure over the
		// same name.
		std::unordered_map<uint32_t, JSValue> Prototypes;

		// Each finger's `InputObject` by `InputReport::Contact`, owned.
		std::unordered_map<uint32_t, JSValue> TouchObjects;

		// Kept so the prototypes can be freed with the context.
		std::vector<JSValue> Owned;

		// The world object, kept so `Parent` hands back the same value a script
		// assigned rather than a second object that behaves alike.
		JSValue Workspace = JS_UNDEFINED;

		// The `SoundService` global and `game`, held for the same comparison.
		JSValue SoundService = JS_UNDEFINED;
		JSValue Game = JS_UNDEFINED;

		// Who is listening to which bus topic.
		//
		// **The same type the Luau context holds since v0.16**, which is what let
		// `MessagingService` be described once: this was an `unordered_map` here
		// and a registry table there, and neither half did anything a language
		// decides. See `Bus.hpp`.
		TopicSubscriptions Subscriptions;

		// Which promise resolver is waiting on which `world::Ticket`.
		//
		// **§1's first legal resume source, made concrete.** A `GetAsync`
		// returns a ticket, the reply lands at a later barrier applied in
		// sorted order, and this joins the reply to the promise waiting on it.
		std::unordered_map<uint64_t, CallbackRef> AwaitedTickets;

		// Which promise resolver is waiting on which `ChildWaiters` entry.
		//
		// **The second resume source, and a second map rather than a widened
		// first one** - the Luau twin carries the argument: a ticket and a waiter
		// id come from two counters that know nothing about each other, and what
		// each resolves *with* is different.
		std::unordered_map<uint64_t, CallbackRef> AwaitedChildren;

		// Which promise waits on which suspended host call, keyed by the host's
		// token, and the host's answers since the last heartbeat. A rejection
		// carries the host's refusal, so both settlers are kept.
		struct HostAwait {
			CallbackRef Resolve = 0;
			CallbackRef Reject = 0;
		};
		struct HostResolution {
			uint64_t Token = 0;
			bool Succeeded = false;
			HostValue Value;
			std::string Failure;
		};
		std::unordered_map<uint64_t, HostAwait> AwaitedHostCalls;

		// The promise each open `RemoteFunction` question settles.
		std::unordered_map<uint64_t, HostAwait> AwaitedAnswers;

		// The promise each of `Requests` settles.
		std::unordered_map<uint64_t, HostAwait> AwaitedRequests;

		// The `OnInvoke`, `OnServerInvoke` and `OnClientInvoke` in force.
		InvokeCallbacks InvokeHandlers;

		// One of those that has not settled, and who gets its answer: the promise
		// an `Invoke` returned, or the far end of a question.
		struct Invocation {
			ecs::Entity Source = ecs::NULL_ENTITY;
			HostAwait Caller;
			std::optional<RemoteEventArrival> Question;
		};
		std::unordered_map<uint64_t, Invocation> Invocations;
		uint64_t LastInvocation = 0;

		// How many `BindableEvent.Fire` calls are running inside each other.
		uint32_t BindableDepth = 0;
		std::vector<HostResolution> HostResolutions;

		EditableMeshJobs EditableMeshes;
		std::unordered_map<uint64_t, CallbackRef> AwaitedEditableMeshes;

		ComputeJobs Computations;
		std::unordered_map<uint64_t, CallbackRef> AwaitedComputations;

		// How many ticks a `task.wait` asked for, so its resolution can report
		// how long it actually waited. Keyed by the resolver's ref.
		std::unordered_map<CallbackRef, uint64_t> WaitTicks;
	};

	// The context bound to a JS context.
	JsContext &JsOf(JSContext *context);

	// Retains a value and hands back the integer the shared machinery uses.
	//
	// @param context The JS context.
	// @param value   The value to keep. Duplicated; the caller keeps its own.
	// @return The reference.
	CallbackRef Retain(JSContext *context, JSValueConst value);

	// Releases a reference and frees what it held.
	void Release(JSContext *context, CallbackRef reference);

	// The value a reference names, without transferring ownership.
	JSValueConst Held(JSContext *context, CallbackRef reference);
}
