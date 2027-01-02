#pragma once

// What a script can hold and what it can touch, on the Luau side.
//
// Two halves, and they meet at `PropertyType`. The value types are what a
// property's bytes mean on the script side; the instance binding is what turns
// a name and one of those values into `Store::SetProperty`.
//
// **The marshalling is a switch over `PropertyType` and nothing else.** No
// per-property code, no table of special cases: a property added to `scene`
// tomorrow is reachable from Luau today, because the binding never learned any
// property's name. That is the payoff for making a property a conversion.

#include <engine/core/FrameGraph.hpp>
#include <engine/core/Random.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/NumberRange.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Rect.hpp>
#include <engine/core/types/Sequence.hpp>
#include <engine/core/types/TweenInfo.hpp>
#include <engine/core/types/UDim.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/script/Actions.hpp>
#include <engine/script/Bus.hpp>
#include <engine/script/Changes.hpp>
#include <engine/script/ChildWaiters.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/ComputeBridge.hpp>
#include <engine/script/ComputeJobs.hpp>
#include <engine/script/DataCaptureBridge.hpp>
#include <engine/script/DataLifecycleBridge.hpp>
#include <engine/script/DateTime.hpp>
#include <engine/script/Debris.hpp>
#include <engine/script/Debugger.hpp>
#include <engine/script/DepartedInstances.hpp>
#include <engine/script/EditableMeshJobs.hpp>
#include <engine/script/Host.hpp>
#include <engine/script/HttpRequests.hpp>
#include <engine/script/InputEdges.hpp>
#include <engine/script/InvokeCallbacks.hpp>
#include <engine/script/LuauTags.hpp>
#include <engine/script/NodeGraphService.hpp>
#include <engine/script/ProfileSpans.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/RenderSteps.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/Scope.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ServiceCatalogue.hpp>
#include <engine/script/ServiceSurface.hpp>
#include <engine/script/Signals.hpp>
#include <engine/script/Tasks.hpp>
#include <engine/script/Traceback.hpp>
#include <engine/script/Tweens.hpp>
#include <engine/script/WebSockets.hpp>

#include <algorithm>
#include <exception>
#include <functional>
#include <initializer_list>
#include <lua.h>
#include <lualib.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace engine::script {
	class DataScriptPackageContext;
	struct RaycastParams;
	class LuauBreakpoints;

	// Everything one Luau runtime needs, hung off the state rather than a
	// static.
	//
	// **One runtime, one world.** Two runtimes over two worlds must not be able
	// to reach each other's storage, and a file-static would have made that
	// mistake available - the sort that works until the second world exists.
	// Every bound function reaches this through a light-userdata upvalue.
	//
	// @since v0.6
	struct LuauContext {
		const DataScriptPackageContext *Package = nullptr;
		uint64_t RuntimeIdentity = 0;
		// One C closure the runtime owns and names for binding profiling.
		//
		// A Luau function pointer has no portable conversion to data, so the
		// closure holds one pointer to this record instead of trying to smuggle a
		// function pointer through light userdata. `Bindings` owns the records,
		// which keeps the closure's upvalue valid for the VM's lifetime. Records
		// never change, so closures with the same function and name share one.
		struct Binding {
			lua_CFunction Function = nullptr;
			std::string Name;
			// Time spent in this binding since the last `FlushBindingRecords`,
			// in nanoseconds and in `BindingTicks`, and whether it is listed in
			// `PendingBindings`.
			uint64_t PendingNanoseconds = 0;
			uint64_t PendingTicks = 0;
			// Calls since the last flush, and how many of them the frame graph
			// timed: past the first few it times a sample and scales the sum.
			uint32_t PendingCalls = 0;
			uint32_t TimedCalls = 0;
			bool Pending = false;
		};

		// One record per distinct (function, name) this VM installed.
		std::vector<std::unique_ptr<Binding>> Bindings;
		// Bindings called since the last `FlushBindingRecords`, in first-call order.
		std::vector<Binding *> PendingBindings;
		// Bindings by name, so a method pushed on every `__index` reuses its record.
		std::unordered_multimap<std::string, Binding *> BindingsByName;

		// The world this VM builds into.
		ecs::Store *World = nullptr;

		// What the host is, for `RunService:IsServer()` and friends.
		HostRole Role;

		// The runtime-owned, VM-neutral source profiler. The adapter samples this
		// only while Studio enables it, so a normal script tick never enters the
		// VM's instruction callback.
		ScriptProfiler *Profiler = nullptr;

		// The services and host seams this runtime may reach.
		ScriptCapabilities Access = ScriptCapabilities::None;

		// Installed by the host, never shared through a process-global registry.
		std::shared_ptr<DataCaptureBridge> DataCapture;
		std::shared_ptr<ComputeBridge> Compute{};
		std::shared_ptr<ProceduralEndpoint> Procedural{};
		std::shared_ptr<DataLifecycleBridge> DataLifecycle;

		// The sockets this VM's scripts opened. They close with it.
		WebSockets Sockets;

		// The requests this VM's scripts wait for, and the thread behind each. They
		// are cancelled with it.
		HttpRequests Requests;
		std::unordered_map<uint64_t, lua_State *> AwaitedRequests;

		// Connections, and the ordering rules both VMs share.
		SignalTable Signals;

		// Signal kinds a capability warning was already printed for, so a
		// panel of thirty buttons warns once rather than thirty times.
		std::unordered_set<uint8_t> CapabilityWarned;

		// What the input pump last reported, so edges survive frames with no tick.
		InputEdges ReportedInput;

		// Cleanup scopes own their shared lifecycle here; Luau owns the refs.
		ScopeTable Scopes;

		// Reused by the two bulk placement methods. The runtime is single-threaded,
		// and each call consumes these before another script method can replace them.
		std::vector<ecs::Entity> PlacementInstances;
		std::vector<core::CFrame> PlacementFrames;

		// What changed since the last barrier, as property names.
		ChangeQueue Changes;

		// Suspended threads and when they may run again.
		TaskQueue Tasks;
		// What `Tasks`, `Waiters` and `Debris` deadlines count in.
		TaskClock Clock;

		// The `os.clock()` reads this VM has made.
		ClockReads Reads;

		// What `ContextActionService` has bound, highest priority first.
		//
		// **Shared machinery since v0.16, beside `Signals` and `Changes` and for
		// their reason.** The stack's rules - replace by name, stable sort by
		// priority, first claim wins - decide which handler a press reaches, and
		// two copies of that would agree until one was fixed. See `Actions.hpp`;
		// the callables stay this VM's, as registry refs inside a `CallbackRef`.
		ActionStack Actions;

		// `RunService:BindToRenderStep`'s functions. See `RenderSteps.hpp`.
		RenderStepBindings RenderSteps;

		// Who is listening to which bus topic.
		//
		// **Shared machinery beside `Actions`, and it was a registry table
		// until v0.16.** The topic-to-callbacks map is the whole of what
		// `MessagingService:SubscribeAsync` records, it names no VM, and keeping
		// it in `engine.messaging.subscriptions` was what stopped that service
		// being described once. See `Bus.hpp`.
		TopicSubscriptions Subscriptions;

		// The VM this context belongs to, so a `Connection` userdata can reach
		// the table without a second upvalue on every method.
		lua_State *State = nullptr;

		// Whether `Store::OnDescendantRemoving` already holds this VM's hook.
		//
		// The store keeps one listener, so a second install would replace the
		// first with an identical one - harmless, and still worth not doing
		// once per connection.
		bool RemovingHooked = false;

		// Whether a removal signal (`DescendantRemoving`, `PlayerRemoving` or
		// `CharacterRemoving`) is connected. The hook is also installed for
		// `ChildRemoved` and the contact signals, which only need `Departed`
		// filled.
		bool RemovingSignals = false;

		// Names of instances that left the tree, readable until delivered.
		DepartedInstances Departed;

		// How many `World:ForEachParallel` bodies are running. Above zero, every
		// binding that writes the world refuses through `RequireWorldWritable`.
		uint32_t ReadOnlyDepth = 0;

		// `debug.addlabel`'s, and the bytes of the live `Traceback` values. A
		// frame has 24 bits for its mark.
		FrameLabels Labels{0xFFFFFF};
		size_t TracebackBytes = 0;

		// The `NodeGraph` objects this VM built, made on first use. Reset before
		// the state closes, because dropping one releases its callbacks.
		// Engine graphs the host shows; handed to the library when it is made.
		std::shared_ptr<const NodeGraphHost> NodeGraphSource;
		std::unique_ptr<NodeGraphLibrary> NodeGraphs;

		// Where execution should be reported from, owned by the `Runtime`.
		//
		// A pointer rather than a copy: breakpoints are edited from the editor
		// while the world runs, and a copy taken at construction would be a
		// second answer to what is armed.
		Debugger *Breakpoints = nullptr;

		// The editor `BreakpointService` also works on, read on each call.
		BreakpointHost *const *BreakHost = nullptr;

		// The breakpoints placed in this VM's code, made with the first one.
		std::unique_ptr<LuauBreakpoints> Breaks;

		// Whether an iteration is being measured, so a binding reports its call.
		bool Measuring = false;

		// one registry value per module and execution side. a combined host must
		// keep client factories separate from callbacks compiled for the server.
		// entity ids distinguish two module instances sharing one source file.
		std::unordered_map<uint64_t, int> Modules;
		std::unordered_map<uint64_t, int> ClientModules;

		// A module whose body is waiting, and the threads waiting for its value
		// in the order they asked.
		struct WaitingModule {
			lua_State *Thread = nullptr;
			std::vector<CallbackRef> Requirers;
		};
		std::unordered_map<uint64_t, WaitingModule> WaitingModules;
		std::unordered_map<uint64_t, WaitingModule> WaitingClientModules;

		// The module a thread waits for inside `require`, which is what finds a
		// cycle among modules that wait.
		std::unordered_map<lua_State *, uint64_t> ModuleWaits;

		// compiled source keeps ownership when callbacks run after their script returns.
		struct SourceHash {
			using is_transparent = void;
			size_t operator()(std::string_view source) const {
				return std::hash<std::string_view>{}(source);
			}
		};
		std::unordered_map<std::string, HostRole, SourceHash, std::equal_to<>> SourceRoles;
		// Main chunks `Run` loaded, keyed by the chunk name (which carries the
		// execution side) and the source text, each a registry ref. A scene
		// that clones one script onto many instances compiles it once, and
		// every copy runs the same compiled functions.
		std::unordered_map<std::string, int> LoadedChunks;
		// The `SourceRoles` entry `ExecutionRole` found last, and the chunk name
		// pointer it was found for. Every instance method asks for the role, and
		// in a scene of one script cloned many times the answer repeats.
		// Checked by text as well as by pointer, since a collected name's
		// address can come back holding another.
		const char *LastRoleSource = nullptr;
		const std::pair<const std::string, HostRole> *LastRole = nullptr;

		// The `workspace` userdata, which `CheckInstance` re-resolves, and the
		// registry ref of the shared instance method table. Read on every
		// instance member access, so held here rather than looked up by name.
		const void *WorkspaceHandle = nullptr;

		// The `SoundService` global, re-resolved for the same reason. Null in a
		// data-script package, which has no such global.
		const void *SoundServiceHandle = nullptr;
		int InstanceMethodsRef = LUA_NOREF;

		// The registry ref of the weak table that holds the userdata of each
		// instance, and the class `PushInstance` saw last that is no Workspace.
		int InstanceCacheRef = LUA_NOREF;
		ecs::ClassId PlainClass;
		uint64_t PlainClassRevision = 0;

		// Instance methods by `MethodAtom`: a registry ref to each closure in
		// that table, filled as first asked for. And per class, by atom, what
		// `__index` and `__newindex` answer when it is a method or a property,
		// so they skip the signal and name lookups that come before it.
		// Cleared when `ecs::Classes::Revision` moves.
		struct InstanceRoute {
			const ecs::PropertyDescriptor *Property = nullptr;
			int Method = -1;
			uint8_t Kind = 0;
			// The one instance of the class this answers for, or null for all:
			// the Workspace has methods of its own.
			ecs::Entity Only = ecs::NULL_ENTITY;
		};
		std::vector<int> InstanceMethodRefs;
		std::vector<int> WorkspaceMethodRefs;
		std::vector<std::vector<InstanceRoute>> InstanceRoutes;
		uint64_t InstanceRoutesRevision = 0;

		// Modules part way through evaluating, innermost last.
		//
		// **Cycle detection, and it has to be by instance.** `a` requiring `b`
		// requiring `a` would otherwise recurse until the C stack ran out, which
		// surfaces as a crash with no line number rather than as a script error
		// naming the two files.
		std::vector<ecs::Entity> Loading;

		// The script instance the next chunk belongs to.
		//
		// **Set before `Run` and consumed by it**, rather than assigned as a
		// global here - `luaL_sandboxthread` gives each chunk its own global
		// table, so `script` has to be written onto the thread after it is
		// sandboxed and not onto the state before. That per-chunk scoping is the
		// point: one script's `script` is invisible to the next.
		ecs::Entity PendingScript;

		// Which registry ref holds each suspended thread.
		//
		// `TaskQueue` holds a `CallbackRef` and a script holds a thread object;
		// this is what joins the two, and it is what makes `task.cancel`
		// possible at all. Keyed on the thread's `lua_State *`, which is its
		// identity for as long as the ref keeps it alive.
		std::unordered_map<lua_State *, CallbackRef> Threads;

		// Registry slots recycle; opaque handles keep stale scope/connection values harmless.
		struct RetainedValue {
			int Registry = LUA_NOREF;
			ecs::Entity Source;
		};
		std::unordered_map<CallbackRef, RetainedValue> RetainedValues;

		// How many of them each script made. Few scripts make thousands, so a
		// stopped one is looked for here.
		std::unordered_map<ecs::Entity, size_t> RetainedSources;
		CallbackRef NextRetainedValue = 0;
		std::unordered_map<lua_State *, ecs::Entity> ThreadSources;
		// A sandboxed thread a signal connection runs on, held alive by its
		// registry ref. `IdleThreads` are the ones a connection ran to
		// completion on, for the next connection to run on. See
		// `AcquireHandlerThread`.
		struct HandlerThread {
			lua_State *Thread = nullptr;
			int Registry = LUA_NOREF;
		};
		std::vector<HandlerThread> IdleThreads;
		// Failures `ReportFailedThread` logged this beat, so the host does not
		// log the one it is handed a second time.
		std::unordered_set<std::string> LoggedFailures;
		// The first failure inside a `task.spawn` since the host last took it. The
		// spawned work ends and its spawner goes on, so this is how a host that
		// asks for one answer still hears of it.
		std::string SpawnFailure;
		std::unordered_map<lua_State *, ecs::Entity> InvocationSources;
		// The world layout the last dead-source reap saw. Destroying an
		// instance moves the layout, so a reap at the same layout finds nothing
		// and a burst of script starts does not walk every value per start.
		uint64_t ReapedIdentity = 0;
		uint64_t ReapedLayout = 0;

		// How many ticks a `task.wait` asked for, so the resume can report how
		// long it actually waited.
		std::unordered_map<lua_State *, uint64_t> WaitTicks;

		// How many arguments a `task.defer` or `task.delay` left on its
		// thread's stack, so the resume passes them on.
		std::unordered_map<lua_State *, int> PendingArguments;

		// What this program offers beyond the world, or null.
		//
		// **Null for a game script and set for a tool**, which is the whole of
		// the distinction: a game's vocabulary is the scene and an editor tool's
		// is the program running it. See `script/Host.hpp`.
		HostSurface *Host = nullptr;

		// The host's `@Class...` member names and its flat names, read once
		// by `OpenHost`, so an instance field miss is a set lookup rather than
		// a walk over `Names()`.
		//@{
		std::unordered_set<std::string> HostMembers;
		std::unordered_set<std::string> HostFlatNames;
		//@}

		// The instance the host global names, or `NULL_ENTITY`. Its field
		// misses fall back to the host's flat names.
		ecs::Entity HostGlobal;

		// String `require` and plugin chunk names. See `RuntimeLimits`.
		ModuleResolver ModuleHost;
		bool BareChunkNames = false;

		// A plugin runs every script in its runtime's role, whatever the
		// script's class, so a `Script` in a client playtest plugin stays a
		// client chunk.
		bool FixedRole = false;

		// A plugin runtime: chunks compile at level 2, with type information and
		// the `vector` builtins.
		bool PluginChunks = false;

		// Whether a chunk that asks for native code gets it (`MayRunNative`), and
		// whether one has, which made the backend.
		bool NativeCode = false;
		bool NativeStarted = false;

		// A plugin runtime: `os.clock()` reads the monotonic clock on every call.
		// A plugin never runs in a replayed world, so wall time here cannot
		// desync one.
		bool LiveClock = false;

		// How many resumes are on the C stack, and the spans
		// `debug.profilebegin` opened inside them. The resume a span was opened
		// in closes it, so spans stay nested and never cross a yield.
		uint32_t ResumeDepth = 0;
		ProfileSpans Spans;

		// Which registry ref holds each function a host was handed.
		//
		// **Keyed by a counter rather than by an address**, because an address
		// is not stable between runs and this module refuses one in an id
		// anywhere. Starting at one leaves zero meaning "no callback".
		//@{
		std::unordered_map<uint64_t, int> HostCallbacks;
		uint64_t NextHostCallback = 0;
		//@}

		// Which thread is suspended on which `world::Ticket`.
		//
		// **The first of `docs/retired/SCRIPT_CONCURRENCY.md` §1's three legal resume
		// sources**, made concrete. A `GetAsync` returns a ticket, the reply
		// lands at a later barrier applied in sorted order, and this is what
		// joins the reply back to the script waiting for it. Keyed on the
		// ticket's value, which is per world and monotonic.
		std::unordered_map<uint64_t, lua_State *> AwaitedTickets;

		// Which thread is suspended on which `RemoteFunction` question.
		std::unordered_map<uint64_t, lua_State *> AwaitedAnswers;

		// The `OnInvoke`, `OnServerInvoke` and `OnClientInvoke` in force.
		InvokeCallbacks Callbacks;

		// One of those that is waiting, by the thread it runs on, and who gets its
		// answer: a thread that called `Invoke`, or the far end of a question.
		struct Invocation {
			CallbackRef Caller = 0;
			std::optional<RemoteEventArrival> Question;
		};
		std::unordered_map<lua_State *, Invocation> Invocations;

		// Queued threads whose one pending argument is an error to raise in them.
		std::unordered_set<lua_State *> PendingErrors;

		// How many `BindableEvent:Fire` calls are running inside each other.
		uint32_t BindableDepth = 0;

		// Which thread is suspended on which `ChildWaiters` entry.
		//
		// **The second resume source, and it is a second map rather than a
		// widened first one.** A bus reply is named by a `world::Ticket` that the
		// world hands out; a `WaitForChild` is named by an id this VM's own table
		// hands out, and the two counters know nothing about each other - so one
		// map would be two number spaces sharing a key. What resumes each is
		// different too: `PumpDeliveries` pushes `(value, status, version)` and
		// `PumpChildWaiters` pushes one instance or nil.
		std::unordered_map<uint64_t, lua_State *> AwaitedChildren;

		// Complete geometry transactions and the threads waiting on their ordered
		// owner-thread commits. This is a distinct key space from tickets and child
		// waiters, so it has a distinct table.
		EditableMeshJobs EditableMeshes;
		std::unordered_map<uint64_t, lua_State *> AwaitedEditableMeshes;

		// Typed work that may outlive the submitting heartbeat. The queue owns
		// every worker and the map owns only suspended VM threads.
		ComputeJobs Computations;
		std::unordered_map<uint64_t, lua_State *> AwaitedComputations;

		// Host calls that suspended their caller, keyed by the host's token, and
		// the answers the host has given since the last heartbeat. A host token
		// is the host's own number space, so it has its own table.
		struct HostResolution {
			uint64_t Token = 0;
			bool Succeeded = false;
			HostValue Value;
			std::string Failure;
		};
		std::unordered_map<uint64_t, lua_State *> AwaitedHostCalls;
		std::vector<HostResolution> HostResolutions;

		// How many GUIDs `HttpService:GenerateGUID` has handed out.
		//
		// **A counter rather than a clock or an entropy source, and that is what
		// makes a GUID replayable.** `HttpService.cpp` carries the whole
		// argument; what it needs from here is a draw number that advances the
		// same way on every run of the same script. On the context rather than a
		// file-static for this file's own reason - two runtimes over two worlds
		// must not share one.
		uint64_t NextGuid = 0;

		// Every tween this VM has made, and what is waiting to be destroyed.
		//
		// **Beside `Signals`, `Changes` and `Tasks`, and for their reason.**
		// Both step on the fixed tick delta at the barrier and both drain in a
		// stated order, so both are shared machinery the two languages must not
		// have two copies of - see `Tweens.hpp` and `Debris.hpp`.
		//@{
		TweenTable Tweens;
		DebrisQueue Debris;
		//@}

		// Every `WaitForChild` this VM has outstanding.
		//
		// **Beside the two above and for their reason**: a wait's deadline is a
		// tick number and the order two of them are answered in is a thing a
		// recording depends on, so there is one implementation and each binding
		// supplies only the resume. See `ChildWaiters.hpp`.
		ChildWaiters Waiters;

		// The device callbacks of this VM and how far it has read the world's
		// device transitions. See `VirtualDeviceService.hpp`.
		VirtualDeviceHost Devices;

		// How many times this VM has been told that the host stopped automation.
		uint64_t AutomationStops = 0;

		// The handler thread that may not wait, while one of its kind runs. See
		// `AnswersAtOnce`.
		const lua_State *AnswersNow = nullptr;

		// The bound character controller: registry refs to its functions and
		// to the reused `ctx` tables, and the step frame `ctx`'s methods act on
		// while a `Step` runs. See `LuauCharacterController.cpp`.
		struct CharacterController {
			int Step = LUA_NOREF;
			int Animate = LUA_NOREF;
			int Context = LUA_NOREF;
			int Intent = LUA_NOREF;
			int Tuning = LUA_NOREF;
			int Water = LUA_NOREF;
			int Requests = LUA_NOREF;
			int Disabled = LUA_NOREF;
			int Graphs = LUA_NOREF;
			CharacterStepFrame *Frame = nullptr;
		} Character;
	};

	// Grants a host entry its own step budget: moves the mark, as `Run`,
	// `Heartbeat` and `Invoke` do.
	void GrantHostEntryBudget(lua_State *state);

	// Reports whether a thread has a scheduled resume.
	//
	// What tells a legal yield from an illegal one: a thread that suspended
	// through `task` is waiting for a tick boundary, which
	// `docs/retired/SCRIPT_CONCURRENCY.md` §1 permits. One that suspended any other way
	// found a route out of the sandbox and is refused.
	//
	// @param context The VM's context.
	// @param thread  The suspended thread.
	// @return `true` when something will resume it.
	bool ThreadIsScheduled(LuauContext &context, lua_State *thread);

	// A sandboxed thread for one signal connection to run on, owned by
	// `source`: an idle one a previous connection finished on, or a new one.
	// The thread is anchored by its registry ref, not by `state`'s stack.
	// Every acquire is paired with `ReleaseHandlerThread` once the resume
	// returns.
	//
	// Reused because a heartbeat runs every connection every tick, and a new
	// thread with its own sandbox table per connection was most of the cost
	// of dispatch, and of the collector's work after it.
	LuauContext::HandlerThread AcquireHandlerThread(lua_State *state, ecs::Entity source);

	// Hands a handler thread back after its resume returned `status`. One that
	// finished cleanly and is not scheduled to resume goes back to the idle
	// list; one that yielded or failed is let go, and its ref with it.
	void ReleaseHandlerThread(lua_State *state, LuauContext::HandlerThread handler, int status);

	// The context bound to a state.
	//
	// @param state The VM, or one of its threads.
	// @return The context.
	LuauContext &ContextOf(lua_State *state);
	HostRole ExecutionRole(lua_State *state);
	ecs::Entity ExecutionSource(lua_State *state);

	// The one report for a thread that failed when the engine resumed it (a
	// task wait, WaitForChild, a bus or host reply, a job, a connection): its
	// message and traceback, logged under the script the thread belongs to.
	// Returns the text for the beat's first error.
	std::string ReportFailedThread(lua_State *thread, std::string_view fallback);

	// `debug.traceback`, `debug.addlabel` and the `traceback` library. See
	// `LuauTraceback.cpp`.
	void OpenDebug(lua_State *state);

	// Puts a Traceback's text in its place on the stack. Answers `false` and
	// changes nothing for any other value.
	bool ReplaceTraceback(lua_State *state, int index);

	// A raised value as text, or null when it has none.
	const char *ErrorText(lua_State *state, int index);

	// Where a thread is or failed, with its labels, or nothing.
	std::string ThreadTrace(lua_State *thread);
	CallbackRef RetainLuauValue(lua_State *state, int index);
	bool PushLuauValue(lua_State *state, CallbackRef reference);
	void ReleaseLuauValue(lua_State *state, CallbackRef reference);
	int CallLuauValue(lua_State *state, int arguments, int results, int errorFunction);

	// Runs the callback `PushLuauValue` left under its `arguments` on a
	// coroutine of its own, so it may wait as a connection does. Takes both off
	// the stack and leaves `results` values, all nil unless it finished here.
	//
	// @return Empty unless it failed, then the message and traceback, logged.
	std::string ResumeLuauValue(lua_State *state, int arguments, int results, std::string_view fallback);

	// Raises unless `state` is a coroutine the scheduler can suspend. Called
	// before a wait is booked: a thread booked and then refused its yield would
	// be resumed while it is still running.
	void RequireSuspendable(lua_State *state);
	// Releases every retained value whose source script is destroyed, or is
	// `stopped`: connections, tasks, waiting threads and host callbacks.
	void ReapLuauSources(lua_State *state, ecs::Entity stopped = ecs::NULL_ENTITY);

	// Keeps a thread that is about to yield and remembers which reference holds
	// it, so `task.cancel` and a resume can find it.
	CallbackRef RetainLuauThread(LuauContext &context, lua_State *thread);

	// Queues a kept thread to resume at the end of the beat with the values
	// already pushed on its stack. A thread that was reaped is left alone.
	void ResumeLuauThreadLater(LuauContext &context, CallbackRef reference, int arguments);
	void TrackLuauThread(lua_State *parent, lua_State *thread);

	// The context on a bound function's first upvalue.
	//
	// @param state The VM inside a bound C function.
	// @return The context.
	LuauContext &UpvalueContext(lua_State *state);

	// Calls a binding after its profiler closure recovered the original function.
	//
	// The wrapper records only normal returns. Luau errors and coroutine yields
	// leave through non-local control flow, so a C++ scope would not be closed
	// safely on those paths. For the frame graph it adds the call's time to the
	// binding's pending total, which `FlushBindingRecords` turns into one span.
	int InvokeProfiledBinding(lua_State *state);

	// Records one frame graph span per binding called since the last flush,
	// holding all of that binding's calls, as a child of the span open now.
	//
	// A span per call cost more than most bindings it measured: a heartbeat
	// calling a few bindings from each of thousands of connections spent a
	// fifth of its time recording them. Each runtime entry flushes before it
	// returns, and `Heartbeat` after each of its steps, so a binding's time
	// lands under the step that called it.
	void FlushBindingRecords(LuauContext &context);

	// Enables a VM step callback for one resume when either the debugger or the
	// source profiler needs it, then closes the profile interval afterwards.
	void PrepareProfiledResume(lua_State *state, lua_State *from);
	void FinishProfiledResume(lua_State *state, int status);

	// The raw Luau resume call is kept above the macro below. Every adapter
	// resume goes through the two hooks, including a coroutine resumed by a
	// task, signal, delivery or compute completion.
	inline int ResumeProfiledLua(lua_State *state, lua_State *from, int arguments) {
		const ecs::Entity source = ExecutionSource(state);
		if (source != ecs::NULL_ENTITY && !ContextOf(state).World->Alive(source)) {
			lua_pop(state, arguments);
			return LUA_OK;
		}
		PrepareProfiledResume(state, from);
		const int status = lua_resume(state, from, arguments);
		FinishProfiledResume(state, status);
		return status;
	}

	// Runs work the host does on the main state, outside any protected call.
	//
	// Pushing a value allocates, and a VM a script has filled refuses that by
	// throwing. Uncaught here it would fault the world, or end a client whose
	// frame has nothing above it to catch it.
	//
	// @return What was thrown, or nothing.
	template <class Work> std::string GuardLuauHost(lua_State *state, Work &&work) {
		const int top = lua_gettop(state);
		try {
			work();
			return {};
		} catch (const std::exception &failure) {
			// Copied before the stack it may point into is put back.
			std::string message = failure.what();
			lua_settop(state, top);
			// The next entry starts with whatever this one's garbage held.
			lua_gc(state, LUA_GCCOLLECT, 0);
			return message.empty() ? "the script host call failed" : message;
		}
	}

	// Pushes a profiler wrapper around `function` while preserving its existing
	// upvalues after the wrapper's record at index one. `resumed` answers a
	// binding that yielded, when resuming it takes more than its arguments.
	inline void PushProfiledClosure(
		lua_State *state,
		lua_CFunction function,
		const char *name,
		int upvalues,
		lua_Continuation resumed = nullptr
	) {
		LuauContext &context = ContextOf(state);
		// The shared prefix keeps the bindings flame graph independent of a VM.
		// JavaScript and C# adapters can use `binding.<language>.<member>` too.
		std::string label = "binding.luau.";
		label += name != nullptr ? name : "binding";
		LuauContext::Binding *held = nullptr;
		const auto [first, last] = context.BindingsByName.equal_range(label);
		for (auto found = first; found != last && held == nullptr; ++found) {
			if (found->second->Function == function) held = found->second;
		}
		if (held == nullptr) {
			auto binding = std::make_unique<LuauContext::Binding>();
			binding->Function = function;
			binding->Name = label;
			held = binding.get();
			context.Bindings.push_back(std::move(binding));
			context.BindingsByName.emplace(std::move(label), held);
		}

		lua_pushlightuserdata(state, held);
		if (upvalues > 0) {
			lua_insert(state, -upvalues - 1);
		}
		lua_pushcclosurek(state, InvokeProfiledBinding, name, upvalues + 1, resumed);
	}

	// Pushes a profiler wrapper around a binding with no existing upvalues.
	inline void PushProfiledFunction(lua_State *state, lua_CFunction function, const char *name) {
		PushProfiledClosure(state, function, name, 0);
	}

	// Pushes `function` without the profiler wrapper, for a value type's
	// metamethods. A vector loop calls them hundreds of thousands of times a
	// frame, each in tens of nanoseconds, and timing every call cost more
	// than the call. Their time stays in the script span that made them.
	inline void PushUnprofiledFunction(lua_State *state, lua_CFunction function, const char *name) {
		lua_pushcclosurek(state, function, name, 0, nullptr);
	}

	// Pushes a metamethod or constructor of the value type `type`, with the direct
	// form `LuauDirect.cpp` has for that name, if any: the VM then runs it with no
	// call frame. `function` answers what the direct form declines, so the two have
	// to agree.
	//
	// @param profiled Whether calls of `function` are timed. A direct call never is.
	void PushValueFunction(
		lua_State *state, const char *type, lua_CFunction function, const char *name, bool profiled = false
	);

	// Fills the table on top of the stack with the constructors of a value type.
	inline void RegisterValueConstructors(lua_State *state, const char *type, const luaL_Reg *functions) {
		for (const luaL_Reg *entry = functions; entry->name != nullptr; entry++) {
			PushValueFunction(state, type, entry->func, entry->name, true);
			lua_setfield(state, -2, entry->name);
		}
	}

	// The methods and fields that have a direct form, which `MethodAtom` numbers.
	std::vector<std::string_view> DirectMemberNames();

	// Installs a `luaL_Reg` array through the profiler rather than
	// `luaL_register`, whose implementation creates raw closures inside the VM.
	// The caller has already pushed the target table.
	inline void RegisterProfiledFunctions(lua_State *state, const luaL_Reg *functions) {
		for (const luaL_Reg *entry = functions; entry->name != nullptr; entry++) {
			PushProfiledFunction(state, entry->func, entry->name);
			lua_setfield(state, -2, entry->name);
		}
	}

	// --- values ---------------------------------------------------------------

	// How wide one marshalled value can be, and therefore how big the stack
	// buffers that carry one are.
	//
	// **This was `sizeof(core::CFrame)` until v0.10 added the sequences.** A
	// `core::ColorSequence` is twenty keypoints and does not fit in twenty-eight
	// bytes, and every guard is `size > sizeof(bytes)` - so an emitter's `Color`
	// failed its read with "could not read 'Color'", naming a property that is
	// declared and readable and whose only problem was a buffer one file away.
	//
	// A named constant rather than a `sizeof` at each buffer, because there are
	// several and a getter's being narrower than the setter's is a bug with no
	// symptom on the setter.
	constexpr size_t WIDEST_PROPERTY = std::max(sizeof(core::ColorSequence), sizeof(core::NumberSequence));

	// Pushes a value of one `PropertyType`, read into a buffer of its size.
	//
	// **The type and the enum name, never a descriptor**, because the second
	// caller has no descriptor to give: an ECS component field carries exactly
	// these values and is not a property. One switch rather than two that agree
	// until somebody edits one.
	//
	// `PropertyType::String` is refused rather than handled, and the refusal is
	// the design: `bytes` is uninitialised storage and a `std::string` cannot be
	// assigned into that, so every caller takes strings down a path of its own.
	// Failing loudly is what catches a future caller that forgot the branch.
	//
	// @param state    The VM.
	// @param type     What the bytes mean.
	// @param enumName Which set an `Enum` value belongs to. Ignored otherwise.
	// @param bytes    The value.
	// @return `false` when the type has no script representation.
	// @since v0.12
	bool PushPropertyValue(lua_State *state, ecs::PropertyType type, core::Name enumName, const void *bytes);

	// Reads a Luau value into a buffer of that type's size.
	//
	// Raises a Luau type error for a value of the wrong shape, exactly as the
	// `Check*` helpers below do - so a caller checks the return for "this type
	// cannot cross" and never for "the script passed the wrong thing".
	//
	// @param state    The VM.
	// @param index    The stack index to read.
	// @param type     What to read it as.
	// @param enumName Which set an `Enum` value must belong to.
	// @param out      Where to write it. At least `Schemas::SizeOf(type)` bytes.
	// @return `false` when the type has no script representation, or when an
	//         `Enum` value belongs to a different set.
	// @since v0.12
	bool
	ReadPropertyValue(lua_State *state, int index, ecs::PropertyType type, core::Name enumName, void *out);

	// Installs `Vector3`, `Color3` and `CFrame` as globals.
	void OpenValues(lua_State *state);

	// Installs v0.6's datatypes: `Vector2`, `UDim`, `UDim2`, `Rect`, `Region3`,
	// `NumberRange`, `NumberSequence`, `ColorSequence`, `TweenInfo`, `Ray` and
	// `Random`.
	//
	// **Each is a shim over what the engine already holds**, exactly as
	// `Vector3` and `CFrame` are, and none of them is a component. `Region3` is
	// `core::AABB` and `Ray` is `core::Ray`: the engine had both, and adding a
	// second spelling of either would have been the duplicate the root
	// `AGENTS.md` calls the most expensive kind of debt.
	//
	// @param state The VM.
	void OpenDatatypes(lua_State *state);

	// The runtime's `useratom` callback. A method name of a value type, of
	// `NeutralInstanceMethods` or of `EcsInstanceMethods`, or a scriptable
	// property's name, gets a number shared by every VM; any other string gets
	// -1. The VM hands the number to a
	// method call, so a handler indexes an array instead of hashing a name.
	int16_t MethodAtom(lua_State *state, const char *text, size_t length);

	// The name `MethodAtom` gave `atom`, or empty.
	std::string_view MethodAtomName(int atom);

	// How many names have an atom: every atom is below this.
	size_t MethodAtomCount();

	// The methods of the value types held as tagged userdata, by tag. Each list
	// ends with a null name. `MethodAtom` numbers them, so all are listed here
	// and not registered as a VM opens.
	struct ValueMethods {
		int Tag;
		const luaL_Reg *Methods;
	};
	std::span<const ValueMethods> DatatypeMethods();

	// What a script's `Random` holds. The seed is the salt of `core::Random` and
	// the draw number its index, so a sequence depends only on its seed and on how
	// many values were taken.
	struct RandomStream {
		uint32_t Seed = 0;
		uint32_t Drawn = 0;

		// The next number from 0 up to 1.
		float Number() {
			return core::Random::Float(Drawn++, Seed);
		}
		float Number(float minimum, float maximum) {
			return minimum + Number() * (maximum - minimum);
		}
		// Both ends are possible, as in Roblox. `maximum` is not below `minimum`.
		int Integer(int64_t minimum, int64_t maximum) {
			// `Number` is below one, so an offset is below the span but for rounding.
			const uint64_t span = static_cast<uint64_t>(maximum - minimum) + 1;
			const auto offset =
				static_cast<uint64_t>(static_cast<double>(Number()) * static_cast<double>(span));
			return static_cast<int>(minimum + static_cast<int64_t>(offset < span ? offset : span - 1));
		}
		core::Vector2 UnitVector2();
		core::Vector3 UnitVector3();
	};
	const luaL_Reg *SplineMethods();
	const luaL_Reg *DateTimeMethods();

	// Fields of a value type the VM reads with no call at all.
	using DirectFields = std::initializer_list<std::pair<const char *, lua_UserdataDirectFieldGet>>;

	// A `DirectFields` entry for a number: a member, or a method without
	// arguments that works it out.
	template <class T, auto GET> void DirectNumber(void *data, void *result) {
		lua_userdatadirectfield_setnumber(
			result, static_cast<double>(std::invoke(GET, *static_cast<const T *>(data)))
		);
	}

	// The same for a `Vector3`.
	template <class T, auto GET> void DirectVector(void *data, void *result) {
		const core::Vector3 value = std::invoke(GET, *static_cast<const T *>(data));
		lua_userdatadirectfield_setvector(result, value.X, value.Y, value.Z);
	}

	// Gives the value type `tag`, whose metatable is registered as `name`, its
	// `__namecall` and the entries that reach methods and `fields` without
	// `__index`. **A field must answer exactly what `__index` answers for the
	// same name**, since the VM asks here first.
	void InstallDirectAccess(lua_State *state, const char *name, int tag, DirectFields fields);

	// What a value type's `__index` ends with: the method named by argument two
	// of the userdata at argument one, or an error that names `type`.
	int PushValueMethod(lua_State *state, const char *type);

	// Runs the C function on top of the stack in place of the running one:
	// it takes over this call's frame, arguments and results, so it may yield
	// as if the script had called it. Pops it, and returns what it returns.
	int ContinueAsCFunction(lua_State *state);

	// Pushes a tagged userdata carrying the metatable registered as
	// `metatable`. The registry is searched by name once per VM; later pushes
	// take the metatable Luau keeps for the tag. Returns the value's storage.
	void *NewTypedUserdata(lua_State *state, size_t bytes, int tag, const char *metatable);

	// Pushes a `Vector3`: a native Luau vector, which costs no allocation and
	// does its arithmetic in the VM. The vector metatable gives it `typeof`
	// "Vector3", its methods and the members past `X`, `Y` and `Z`.
	void PushVector3(lua_State *state, const core::Vector3 &value);

	// Pushes a fresh value of each type and returns it for filling in. The
	// instance binding uses these to hand a property's bytes back to a script.
	core::Color3 *PushColor3(lua_State *state);
	core::CFrame *PushCFrame(lua_State *state);

	// `CFrame.lookAlong`. Turned at zero, since far out `at + way` is `at`.
	core::CFrame LookingAlong(const core::Vector3 &at, const core::Vector3 &way, const core::Vector3 &up);

	// Reads a value of each type, raising a Luau type error when the argument
	// is something else. A `Vector3` is a native vector and is returned by
	// value; the others are tagged userdata, since `Vector3` and `Color3` are
	// the same three floats and a check on shape would pass.
	core::Vector3 CheckVector3(lua_State *state, int index);

	// The `RaycastParams` at a stack index. Raises for anything else.
	RaycastParams &CheckRaycastParams(lua_State *state, int index);
	core::Color3 &CheckColor3(lua_State *state, int index);
	core::CFrame &CheckCFrame(lua_State *state, int index);

	// The four `gui` is authored in. Same split as the three above: the
	// metatable is `LuauDatatypes.cpp`'s and these only carry a property's
	// bytes across.
	//
	// `CheckVector2Value` rather than `CheckVector2` because that name is
	// already taken by a file-local in `LuauDatatypes.cpp` doing exactly this;
	// merging the two is a tidy-up worth doing and not one to do inside the
	// change that adds four property types.
	core::Vector2 *PushVector2(lua_State *state);

	// A `Ray`, for a method that answers with one. `Ray.new` and its members
	// are `LuauDatatypes.cpp`'s.
	core::Ray *PushRay(lua_State *state);
	core::UDim *PushUDim(lua_State *state);
	core::UDim2 *PushUDim2(lua_State *state);
	core::Rect *PushRect(lua_State *state);

	core::Vector2 &CheckVector2Value(lua_State *state, int index);
	core::UDim &CheckUDim(lua_State *state, int index);
	core::UDim2 &CheckUDim2(lua_State *state, int index);
	core::Rect &CheckRect(lua_State *state, int index);

	// The curve a tween is authored with. Raises for anything else, exactly as
	// the four above do.
	core::TweenInfo &CheckTweenInfoValue(lua_State *state, int index);

	// --- the three a curve is authored in -------------------------------------
	//
	// The same split again: the metatables are `LuauDatatypes.cpp`'s and these
	// hand a property's bytes across. See `LuauValues.cpp` for what makes these three
	// different from the seven above - they are hundreds of bytes rather than a
	// handful of floats.

	core::NumberRange *PushNumberRange(lua_State *state);
	core::NumberSequence *PushNumberSequence(lua_State *state);
	core::ColorSequence *PushColorSequence(lua_State *state);

	core::NumberRange &CheckNumberRange(lua_State *state, int index);
	core::NumberSequence &CheckNumberSequence(lua_State *state, int index);
	core::ColorSequence &CheckColorSequence(lua_State *state, int index);

	// --- the codec bridge -----------------------------------------------------
	//
	// **One answer to "what is a Lua table", reached from two places.** These are
	// defined in `LuauBus.cpp`, beside the pump `MessagingService` was the first
	// caller from,
	// and they are declared here because they must not gain a second
	// implementation: `Codec.hpp` decides which tables are arrays, what a cycle
	// is and what a key becomes, and `HttpService:JSONEncode` has to give the
	// same answers or one value crosses a bus in one shape and lands in a JSON
	// document in another.

	// Reads a Luau value at `index` into a `ScriptValue`.
	//
	// **The sort is not here**: this walks a table in whatever order Luau offers
	// and the writer sorts, which is the arrangement `Codec.hpp` argues for - a
	// caller that had to remember to sort would be a second place the
	// determinism guarantee could be lost.
	//
	// @param state The VM.
	// @param index The stack index to read. Absolute, not relative.
	// @param out   Filled in.
	// @param depth How deep this value sits. Zero at the top.
	// @param why   Set when the answer is `false`, with the type and the place of
	//              the value that was refused.
	// @return `false` when the value has no representation.
	bool ReadScriptValue(
		lua_State *state,
		int index,
		ScriptValue &out,
		uint32_t depth,
		ValueRefusal &why,
		ValueReadBudget *budget = nullptr
	);

	// One of the datatypes in `DataValue`, to the shared tree and back. Reading
	// answers `false` for any other value.
	//@{
	bool ReadDataValue(lua_State *state, int index, ScriptValue &out);
	void PushDataValue(lua_State *state, const DataValue &value);
	//@}

	// A `DateTime` as its Unix milliseconds. Pushing one out of range raises.
	//@{
	void PushDateTime(lua_State *state, int64_t millis);
	bool ReadDateTime(lua_State *state, int index, int64_t &millis);
	//@}

	// Pushes a `ScriptValue` as the Luau value it names.
	//
	// Arrays land as **one-based** tables, because `#` and `ipairs` mean
	// one-based in Luau and a zero-based array handed to a script is a list whose
	// first element is invisible.
	//
	// @param state The VM.
	// @param value What to push.
	void PushScriptValue(lua_State *state, const ScriptValue &value);

	// --- callbacks ------------------------------------------------------------

	// Assigns `OnInvoke`, `OnServerInvoke` or `OnClientInvoke` from the stack.
	//
	// @return `false` when the name is none of them on this instance.
	bool WriteInvokeCallback(lua_State *state, ecs::Entity instance, std::string_view name, int value);

	// `event:Fire(...)`, with the arguments from stack slot 2 up.
	void FireLuauBindable(lua_State *state, ecs::Entity event);

	// `function:Invoke(...)`, with the arguments from stack slot 2 up.
	//
	// @return How many results it pushed, or -1 when the caller has to yield.
	int InvokeLuauBindable(lua_State *state, ecs::Entity function);

	// Runs the callback a `RemoteFunction` question names and sends its answer.
	void AnswerLuauQuestion(lua_State *state, const RemoteEventArrival &question);

	// Resumes whoever asked with the answer's values, or raises its reason there.
	//
	// @return The failure of the resumed thread, or empty.
	std::string ResumeLuauAnswer(lua_State *state, const RemoteEventArrival &answer);

	// Resumes whoever waits for a request with its response, or raises why there
	// is none there.
	//
	// @return The failure of the resumed thread, or empty.
	std::string ResumeLuauRequest(lua_State *state, const HttpDelivery &delivery);

	// Ends a waiting callback whose thread will not run again.
	void DropLuauInvocation(LuauContext &context, lua_State *thread);

	// --- signals --------------------------------------------------------------

	// Pushes a signal object onto the stack.
	//
	// **A handle, not a list.** The connections live in `SignalTable`, so two
	// scripts holding "the same signal" are holding the same thing rather than
	// two objects that behave alike.
	//
	// @param state    The VM.
	// @param kind     Which signal.
	// @param subject  The instance, or `NULL_ENTITY` for a world signal.
	// @param property The property to filter on, for `PropertyChanged`.
	void PushSignal(lua_State *state, SignalKind kind, ecs::Entity subject, core::Name property = {});

	// Installs the `RBXScriptSignal` and `RBXScriptConnection` metatables.
	//
	// @param state The VM.
	void OpenSignals(lua_State *state);
	void OpenScopes(lua_State *state);

	// Calls everything connected to one signal, with the arguments already on
	// the stack.
	//
	// **`property` is the same filter `Connection::Property` carries**, and it is
	// how one `SignalKind` serves a set of names told apart at fire time:
	// `PropertyChanged` does it for a property and `CrossWorldMessage` for a
	// channel. An invalid name fires every connection on the signal, which is what
	// a kind with one meaning wants and what every caller but the channel pump
	// passes.
	//
	// @param state     The VM.
	// @param kind      Which signal.
	// @param subject   The instance, or `NULL_ENTITY`.
	// @param arguments How many values on top of the stack to pass.
	// @param property  Fire only connections carrying this name, or all of them
	//        when it is invalid.
	// @param arriving  The instance whose arrival this announces, if it does:
	//        once a handler destroys it, the handlers after it are not called.
	// @return An error message when a handler raised, or empty.
	std::string FireSignal(
		lua_State *state,
		SignalKind kind,
		ecs::Entity subject,
		int arguments,
		core::Name property = {},
		ecs::Entity arriving = ecs::NULL_ENTITY
	);

	// --- services -------------------------------------------------------------
	//
	// **A surface service is a global table, and there is one way to build one.**
	// `scene/Services.hpp` states the other kind - a *container* service is an
	// instance in the tree with children, properties and a row in the save file,
	// and `scene::InstallServices` builds those ten from one table. This is the
	// half that had no such table: nine engine surfaces spread over five files,
	// each hand-rolling the same ten lines of `lua_newtable`, push-closure loop
	// and `lua_setglobal`, over two different method-array types.
	//
	// Five copies of ten lines is not a crisis on its own. What it costs is that
	// there was nowhere to state a rule about services and have it hold: every
	// method takes the context as upvalue 1 and every one of the five had to
	// remember, `game:GetService(name)` and the global must be **one** object and
	// nothing said so, and adding a tenth service meant copying a sixth.
	//
	// **What a service *is* moved out to `ServiceSurface.hpp` at v0.16**, and the
	// move is what let five services reach JavaScript: a description with no VM in
	// it is one `ServiceCatalogue.cpp` can read twice. `InstallService` and the
	// surface types are declared there.

	// Builds one surface service and sets it as a Luau global.
	//
	// **Every method gets the runtime's `LuauContext` as upvalue 1**, which is
	// how any of them reach the store, the world and the universe - see
	// `UpvalueContext`. That was the one invariant the five hand-rolled copies
	// each had to remember separately, and it is the one a further copy would
	// have been most likely to forget: a method installed with
	// `lua_pushcfunction` instead compiles, links, runs, and reads a garbage
	// pointer.
	//
	// **Must run before `luaL_sandbox`**, which freezes the global table. A
	// service installed after it is silently absent.
	//
	// **`surface` must outlive the VM**, because a property-bearing service puts
	// its address on the metamethods' upvalue rather than copying the lists. Every
	// caller hands over a `static const` built once - which is what the
	// `...Surface()` accessor shape in `LuauBindings.hpp` is for, and why a
	// `ServiceSurface` built as a local would compile and then read freed memory
	// on the first property access.
	//
	// @param state   The VM.
	// @param surface What to build. Must have static storage duration.
	void InstallService(lua_State *state, const ServiceSurface &surface);

	// The two metamethods a property-bearing service's userdata carries.
	//
	// **`LuauCall.cpp`'s, for `InstallLuauServiceMethods`' reason** - a getter and
	// a setter are `ScriptMethod`s, so reaching them means meeting the VM on the
	// neutral layer's behalf, and that file is where this module does that.
	//
	// Upvalue 1 is the `LuauContext` and upvalue 2 is a light userdata pointing at
	// the `ServiceSurface`, which is why the surface must outlive the VM.
	//
	// `__index` walks `Properties` and falls back to the method table stashed
	// under `MethodsKey`; `__newindex` walks the writable half and refuses
	// anything else by name.
	//@{
	int LuauServiceIndex(lua_State *state);
	int LuauServiceNewIndex(lua_State *state);
	//@}

	// Puts the neutral methods of one service on the Luau table at the top of
	// the stack.
	//
	// **`LuauCall.cpp`'s, because that is the file that has met the VM on the
	// neutral layer's behalf** - one trampoline, the row's address on an upvalue,
	// and the receiver deliberately unchecked because a service's is its own
	// table.
	//
	// @param state   The VM.
	// @param methods The service's rows.
	void InstallLuauServiceMethods(lua_State *state, std::span<const ServiceMethod> methods);

	// Every service this language binds, from the catalogue.
	//
	// **The list is `ServiceCatalogue.cpp`'s and not this file's**, which is what
	// makes "which services exist" one fact rather than one per VM. See
	// `ServiceCatalogue.hpp` for why it is a table naming installers rather than
	// a registrar per service file.
	//
	// **Two phases, because they install at different moments.**
	// `ServiceAvailability::Always` runs early, with the rest of the vocabulary.
	// `Studio` runs late - `BreakpointService` reads `LuauContext::Breakpoints`
	// to decide whether to install at all, so it cannot run before that pointer
	// is set, and it writes a global, so it cannot run once `luaL_sandbox` has
	// frozen the table.
	//
	// A service this language does not bind installs nothing. The refusal is in
	// `GetService`, which is the only place a script can tell the difference.
	//
	// @param state The VM.
	// @param phase Which set to install.
	// @since v0.15
	void InstallLuauServices(
		lua_State *state, ServiceAvailability phase, ScriptCapabilities access, bool packageOnly = false
	);

	// Installs the `InputObject` metatable, and pushes one.
	//
	// **The datatype before anything that produces one**, so a metatable is never
	// looked up before it is registered - which is why `LuauRuntime` calls the
	// first of these beside the other value types rather than leaving it to
	// whichever service happens to install earliest. Here rather than in
	// `LuauValues.cpp` because `LuauInput.cpp` is the only file that makes one: an
	// `InputObject` has no constructor and cannot arrive from anywhere else.
	//
	// `PushInputObject` is not file-local because `LuauCall.cpp` builds the list
	// `UserInputService:GetMouseButtonsPressed` answers with, and that method is
	// neutral since v0.16.
	//@{
	void OpenInputObject(lua_State *state);
	void PushInputObject(lua_State *state, const InputReport &report);
	//@}

	// Turns this frame's input edges into bound actions and input signals.
	//
	// Called at a barrier beside `PumpChanges`, for the same reason: a handler
	// that mutated the world would otherwise do it in the middle of a loop over
	// it.
	//
	// **Six things now and one until v0.16**: the focus edges, the device change,
	// key edges, mouse button edges, pointer motion and the wheel - in that
	// order, so a listener sees `WindowFocusReleased` before the releases losing
	// focus caused and hears which device is live before the press that proves
	// it. Every signal but the focus pair is handed an argument;
	// `LuauInput.cpp` carries what the three previous answers were.
	//
	// **The interface's events are taken as well as the input state, and that is
	// what `gameProcessedEvent` is.** A pointer press the 2D tree consumed has to
	// arrive at `InputBegan` marked rather than swallowed or passed as though
	// nobody handled it, and the only record of it having been consumed is what
	// `gui::Router` produced for this beat. See `InterfaceHasPointer`.
	//
	// @param state     The VM.
	// @param interface What the router produced for this beat, in its order. The
	//        caller still delivers these to `PumpGuiEvents` afterwards; this
	//        reads them and dispatches nothing.
	// @return An error message when a handler raised, or empty.
	std::string PumpInput(lua_State *state, std::span<const gui::GuiEvent> interface);

	// Installs `game`, whose `GetService` is how a Roblox script reaches one.
	void OpenGame(lua_State *state);

	// Installs the metatables of the device and definition handles.
	//
	// @param state The VM.
	// @since v0.28
	void OpenVirtualDeviceHandles(lua_State *state);

	// Runs this VM's share of the tick's device work, and of its emulated input. See
	// `PumpVirtualDevices` and `PumpAutomation`.
	//
	// @param state The VM.
	// @return An error message when a handler raised, or empty.
	std::string PumpLuauDevices(lua_State *state);

	// Ends the devices of a script that stopped, and lets go of the input it holds.
	void StopLuauDevices(lua_State *state, ecs::Entity script);

	// Installs the `Tween` metatable and the three methods on a tween handle.
	//
	// **The handle and not the service**, which is a `ServiceSurface` -
	// `TweenServiceSurface` says why `Play`, `Pause` and `Cancel` are the one
	// place this module deliberately did not use `ScriptCall`.
	//
	// @param state The VM.
	// @since v0.16
	void OpenTweenHandle(lua_State *state);

	// Pushes a `Tween` userdata for a tween's entity.
	//
	// @param state The VM.
	// @param tween The tween's entity, from `TweenTable::Create`.
	// @since v0.16
	void PushTween(lua_State *state, ecs::Entity tween);

	// Advances every tween by one tick and fires what completed.
	//
	// **Called at the head of the barrier, before the input pump** - see
	// `LuauRuntime::Heartbeat`, which states the whole order and why the world's
	// own timed work goes first.
	//
	// @param state The VM.
	// @param delta The **fixed tick delta**. Never wall time: a tween advanced
	//        by how long the last frame took puts the scene somewhere else on a
	//        busy machine, and the recording stops replaying.
	// @return An error message when a `Completed` handler raised, or empty.
	// @since v0.16
	std::string PumpTweens(lua_State *state, float delta);

	// Installs `require`, which is the only route to a `ModuleScript`.
	//
	// **Defined beside the compiler rather than with the other globals**, because
	// evaluating a module is loading a chunk - the same compile, the same
	// sandboxed thread and the same `script` global that a `Script` gets. A
	// second loader here would be a second answer to what running a program
	// means.
	void OpenRequire(lua_State *state);

	// Installs `task`, and the yield rule made real.
	void OpenTask(lua_State *state);

	// Installs `RaycastParams` and `workspace:Raycast`.
	//
	// **The one part of the datatype vocabulary that is a query rather than a
	// value.** Against `physics::Raycast` and the exact shapes, not
	// `spatial::Raycast` and the proxy boxes: a ray that reported the bounding
	// box of a rotated part would be plausible and wrong.
	//
	// Called after `OpenWorkspace`, because it adds to the world's method table.
	void OpenQueries(lua_State *state);

	// Installs `World`, and the component methods every instance gains.
	//
	// **The storage named directly, underneath the Roblox vocabulary the rest of
	// this file installs.** A game's own data - a health, a cooldown, an
	// inventory slot - has been an attribute or a C++ component until now, and
	// neither is a component a query can reach without a rebuild.
	//
	// Called after `OpenInstances`, because the instance half of the surface adds
	// to the method table that function creates.
	//
	// @param state The VM.
	// @since v0.12
	void OpenEcs(lua_State *state);

	// Runs the NodeGraph prelude over the installed service and sets the
	// `NodeGraph` global. After the services, before the sandbox.
	void OpenNodeGraph(lua_State *state);

	// Raises when a read-only pass (`World:ForEachParallel`) is running.
	//
	// Every Luau binding that writes the world calls this first: property
	// assignment, `Instance.new`, the ECS writes, and each method or host call
	// whose name `ReadOnlyMethodName` does not accept.
	//
	// @param state The VM.
	// @param what  The refused operation, named in the error.
	void RequireWorldWritable(lua_State *state, const char *what);

	// Installs `BreakpointService`, when this runtime is a studio's.
	//
	// **Absent outside a studio**, so `game:GetService("BreakpointService")`
	// fails the way it does for any service this engine does not provide. A
	// capture copies every local it finds, which a shipped server has no
	// business letting a game script do to another one.
	//
	// @param state The VM.
	// @since v0.12
	void OpenBreakpointService(lua_State *state);

	// Installs `host`, when the runtime has one.
	//
	// **One closure per `HostSurface::Names` entry**, so a name the host does
	// not list is not a member - which turns a typo into "attempt to call a nil
	// value" at the call site rather than a refusal from inside a program the
	// author cannot see.
	//
	// Does nothing when there is no host, which is every game script.
	//
	// @param state The VM.
	// @since v0.12
	void OpenHost(lua_State *state);

	// Calls a function a script handed the host.
	//
	// @param state     The VM.
	// @param callback  What to call.
	// @param arguments What to pass.
	// @return `false` when the callback is unknown or the handler raised.
	// @since v0.12
	bool CallHostCallback(
		lua_State *state, HostCallback callback, HostArguments arguments, HostValue *result = nullptr
	);

	// Pushes the host member `name` on `instance` - a method closure, a
	// property value or an event signal - when the host declares one for its
	// class or an ancestor class, or a flat host call when `instance` is the
	// host global.
	//
	// @return `false`, with nothing pushed, when there is no such member.
	// @since v0.26
	bool PushHostMember(lua_State *state, ecs::Entity instance, std::string_view name);

	// Writes host property `name` on `instance` from the value at `valueIndex`.
	//
	// @return `false` when the host declares no such property.
	// @since v0.26
	bool WriteHostMember(lua_State *state, ecs::Entity instance, std::string_view name, int valueIndex);

	// Fires a host event at its connections, with `arguments` as host values.
	//
	// @return The first handler error, or empty.
	// @since v0.26
	std::string
	FireHostEvent(lua_State *state, ecs::Entity subject, std::string_view event, HostArguments arguments);

	// Lets go of one, so its closure can be collected.
	//
	// @param state    The VM.
	// @param callback What to release.
	// @since v0.12
	void ReleaseHostCallback(lua_State *state, HostCallback callback);

	// Installs `Enum`, over the sets `ecs::EnumTable` holds.
	void OpenEnums(lua_State *state);

	// The value under 64 bits in the table at `table`, left on the stack as `lua_rawget` leaves it.
	// A pointer holds such a key, and where one is only 32 bits wide a string of the bytes does.
	inline int GetWideKey(lua_State *state, int table, uint64_t bits) {
		if constexpr (sizeof(void *) >= sizeof(bits)) {
			return lua_rawgetptagged(state, table, reinterpret_cast<void *>(static_cast<uintptr_t>(bits)), 0);
		} else {
			table = lua_absindex(state, table);
			lua_pushlstring(state, reinterpret_cast<const char *>(&bits), sizeof(bits));
			return lua_rawget(state, table);
		}
	}

	// Puts the value on top of the stack under such a key, and takes it off the stack.
	inline void SetWideKey(lua_State *state, int table, uint64_t bits) {
		if constexpr (sizeof(void *) >= sizeof(bits)) {
			lua_rawsetptagged(state, table, reinterpret_cast<void *>(static_cast<uintptr_t>(bits)), 0);
		} else {
			table = lua_absindex(state, table);
			lua_pushlstring(state, reinterpret_cast<const char *>(&bits), sizeof(bits));
			lua_insert(state, -2);
			lua_rawset(state, table);
		}
	}

	// Pushes one member of one enum as an `EnumItem`.
	//
	// @param state    The VM.
	// @param enumName Which set.
	// @param member   Which member.
	void PushEnumItem(lua_State *state, core::Name enumName, core::Name member);

	// Reads an `EnumItem` or a bare string as a member name.
	//
	// @param state    The VM.
	// @param index    The stack index to read.
	// @param enumName The set the value must belong to.
	// @param out      Filled in with the member's name.
	// @return `false` when the value is a member of a different enum, or is
	//         neither an `EnumItem` nor a string.
	bool ReadEnumValue(lua_State *state, int index, core::Name enumName, core::Name &out);

	// Reads an `EnumItem` of any set, for a reader that does not know which one
	// to expect.
	//
	// **What `HostSurface` needs and `ReadEnumValue` cannot give it.** A host
	// call is a generic bridge - it converts whatever a script passed without
	// knowing what the host will do with it - so it has no enum name to check
	// against. This answers "is this an EnumItem, and which member" and leaves
	// the checking to whoever asked.
	//
	// @param state    The VM.
	// @param index    The stack index to read.
	// @param enumName Filled in with the set it belongs to.
	// @param member   Filled in with the member's name.
	// @return `false` when the value is not an `EnumItem`.
	bool ReadAnyEnumValue(lua_State *state, int index, core::Name &enumName, core::Name &member);

	// --- the camera -----------------------------------------------------------

	// Pushes the world's live camera, or nil when nothing has made one.
	void PushCurrentCamera(lua_State *state);

	// Makes the instance at `index` the world's live camera.
	//
	// @param state The VM.
	// @param index The stack index holding a `Camera` instance, or nil.
	void SetCurrentCamera(lua_State *state, int index);

	// Dispatches this tick's deliveries to their subscribers.
	//
	// @return An error message when a subscriber raised, or empty.
	std::string PumpDeliveries(lua_State *state, ecs::Store &store);

	// Fires `.Changed` for everything the last barrier recorded.
	//
	// @return An error message when a handler raised, or empty.
	std::string PumpChanges(lua_State *state);

	// Delivers everything the tree recorded since the last barrier.
	//
	// **Beside `PumpChanges` and for the same reason.** A reparent cannot fire
	// a signal from inside `SetParent` - the handler would re-enter the VM with
	// the sibling list half-relinked - so the store writes it down and this
	// hands it over one tick later. See `ecs::TreeChange`.
	//
	// @param state The VM to deliver into.
	// @return The first error a handler raised, or empty.
	std::string PumpTree(lua_State *state);

	// Resumes every `WaitForChild` whose child has arrived or whose wait has run
	// out.
	//
	// **The second resume source at the barrier, and the first that is not a bus
	// reply.** `PumpDeliveries` resumes a thread with what a `Ticket` answered;
	// this one resumes it with an instance or with nil, which is a value a
	// delivery may never carry - rule 3 keeps a handle off a bus, and that is
	// exactly why `WaitForChild` could not be built on the mechanism that
	// already existed.
	//
	// **After `PumpTree` and never before it.** A `ChildAdded` handler and a
	// resumed `WaitForChild` are two scripts told about one arrival, and the
	// signal every listener shares goes first; the waiter is one script's own,
	// and it wakes into a world whose tree signals have already agreed the child
	// is there.
	//
	// @param state The VM to resume in.
	// @return The first error a resumed script raised, or empty.
	// @since v0.15
	std::string PumpChildWaiters(lua_State *state);

	// Prepares every queued editable-mesh transaction as one batch, commits in
	// ticket order on this world thread, and resumes its callers.
	std::string PumpEditableMeshJobs(lua_State *state);
	std::string PumpComputeJobs(lua_State *state);

	// Resumes callers whose suspended host calls the host has answered.
	//
	// @return An error message when a resumed caller raised, or empty.
	std::string PumpHostCalls(lua_State *state);

	// Fires `Player.CharacterAdded` and `CharacterRemoving` for everything
	// `scene` recorded since the last barrier.
	//
	// **Beside `PumpTree` and for the same reason, one layer down.** A character
	// is bound to a player by `scene::SetPlayerCharacter`, which is L7 and
	// cannot call a signal at L9; so that module writes the transitions down in
	// order and this hands them over. See `scene::CharacterChange`, which also
	// carries the one consequence a caller has to know: the model named by a
	// removal may already have been destroyed.
	//
	// @param state  The VM to deliver into.
	// @param cursor The runtime's position in the change sequence.
	// @return The first error a handler raised, or empty.
	// @since v0.17
	std::string PumpCharacters(lua_State *state, uint64_t &cursor);

	// Fires `track:GetMarkerReachedSignal(name)`, `track.DidLoop` and
	// `track.Stopped` for the track clock's reports this runtime has not seen,
	// read from `scene::AnimationEvents` through `cursor`.
	//
	// @param state  The VM to deliver into.
	// @param cursor The runtime's position in the event sequence.
	// @return The first error a handler raised, or empty.
	std::string PumpAnimationEvents(lua_State *state, uint64_t &cursor);

	// Fires `VideoFrame.Loaded`, `Played`, `Paused`, `DidLoop` and `Ended` for
	// the reports in `gui::VideoEvents` since `cursor`.
	std::string PumpVideoEvents(lua_State *state, uint64_t &cursor);

	// Fires a `Sound`'s signals for the reports in `scene::SoundEvents` since
	// `cursor`.
	std::string PumpSoundEvents(lua_State *state, uint64_t &cursor);

	// Fires `Humanoid.StateChanged` and the per-state signals beside it for
	// the character step's committed changes since `cursor`.
	std::string PumpCharacterStates(lua_State *state, scene::CharacterStateCursor &cursor);

	// Fires `WorldStreamingService`'s signals for what the last barriers did, in
	// the order they did it.
	//
	// @return The first handler's error, or empty.
	std::string PumpStreamingEvents(lua_State *state, scene::StreamingEventCursor &cursor);

	// Fires `Terrain.RegionChanged` for the regions edited since `cursor`.
	//
	// @return The first handler's error, or empty.
	std::string PumpTerrainRegions(lua_State *state, uint64_t &cursor);

	// Delivers what a pointer did to the 2D tree since the last beat.
	//
	// **Beside `PumpTree` and for the same reason one door along**: the events
	// were produced by `gui::Router` while a host walked a compiled draw list,
	// and a handler that destroys the element it was called about would pull
	// that list out from under the walk. `Runtime::DeliverGuiEvents` writes them
	// down and this hands them over at the barrier.
	//
	// **The arguments each signal gets.** `MouseEnter`, `MouseLeave` and
	// `MouseMoved` are called with `(x, y)` in canvas pixels, which is Roblox's
	// signature exactly. `InputBegan`, `InputChanged` and `InputEnded` get the
	// `InputObject` that `GuiReport` builds. `Activated` gets nothing, because a
	// key or a gamepad can activate a button with no pointer report behind it.
	//
	// @param state  The VM to deliver into.
	// @param events What the host collected since the last beat.
	// @return The first error a handler raised, or empty.
	std::string PumpGuiEvents(lua_State *state, std::span<const gui::GuiEvent> events);

	// Resumes every task due at the world's current tick.
	//
	// @return An error message when a resumed thread raised, or empty.
	std::string PumpTasks(lua_State *state);

	// Installs `workspace` - **this world's `Workspace` service**.
	//
	//     game      -> the universe
	//     workspace -> the `Workspace` instance in the world this script runs on
	//
	// **It is an instance, and until v0.7 it was not.** The old mapping made
	// `workspace` stand for the world itself, so `part.Parent = workspace` meant
	// `SetParent(part, NULL_ENTITY)` - "a root of this world" - and reading
	// `.Parent` back on a root handed `workspace` over. That was the honest
	// shape while a world had no `Workspace` in it. `scene::InstallServices`
	// changed that: a world now has a real `Workspace` instance, and keeping
	// both meant the engine held two answers to "what is in the scene" and the
	// renderer listened to neither.
	//
	// Collapsing them is what lets a null parent mean **nil**. An instance with
	// no parent is now an orphan rather than a root: nothing draws it, no walk
	// of the tree reaches it, and it becomes visible when a script says where it
	// goes. `scene/Visibility.hpp` is the other half - it is what makes
	// "under `Workspace`" the thing the renderer actually tests.
	//
	// Calls `InstallServices`, so a world that has none gets them here. That is
	// idempotent and finds before it creates.
	//
	// **Run before `OpenQueries`**, which fills in the Workspace's own method
	// table with `Raycast`.
	//
	// @param state The VM.
	// @param store The world this script runs on.
	void OpenWorkspace(lua_State *state, ecs::Store &store);

	// Pushes a member `game` has and no other instance does, or one it answers for
	// itself such as `Name`.
	//
	// @return Whether `field` is one. Nothing was pushed otherwise.
	bool PushGameMember(lua_State *state, std::string_view field);

	// Installs the `SoundService` global: the world's instance of that class,
	// followed through a replica's arrival as `workspace` is.
	void OpenSoundService(lua_State *state);

	// Calls every connected Heartbeat function with `delta`.
	//
	// @return An error message when one raised, or empty.
	std::string PumpHeartbeat(lua_State *state, float delta);
	// Fires `RunService.RenderStepped` with the frame's seconds.
	std::string PumpRenderStepped(lua_State *state, float delta);

	// Pushes an instance userdata onto the stack.
	//
	// Used by `Runtime::RunInstance` to bind `script`, which is why it is not
	// file-local to `LuauInstances.cpp`.
	//
	// @param state    The VM or one of its threads.
	// @param instance The instance to push.
	void PushInstanceValue(lua_State *state, ecs::Entity instance);

	// Reads an `Instance` argument, raising a type error when it is not one.
	//
	// **Shared rather than copied**, because the second copy is the one that
	// forgets the tag check and reads eight bytes of somebody else's userdata
	// as an entity handle. `LuauInstances.cpp` owns the tag and this is how anything
	// else asks it.
	//
	// @param state The VM.
	// @param index The stack index.
	// @return The entity the instance names.
	ecs::Entity CheckInstanceArgument(lua_State *state, int index);

	// Reads a raw Instance array, clearing output while retaining its capacity.
	// Builtin Workspace identity and remint resolution are shared only within this callback-free read.
	void ReadInstanceArrayArgument(lua_State *state, int index, std::vector<ecs::Entity> &out);

	// Installs `Instance`, and the metatable that turns `part.Size = v` into a
	// property write.
	//
	// @param state The VM.
	void OpenInstances(lua_State *state);

	// The signals `LuauInstances.cpp`'s `InstanceIndex` answers, read from the
	// `SIGNAL_MEMBERS` table that lookup searches.
	//
	// **Here rather than in `script/Signals.hpp`, which is where it was declared
	// until v0.19.** Nothing in the signature is Luau's, and that was the whole
	// argument for putting it one layer down: it let `Vocabulary.cpp` name the
	// list without being compiled against `<lua.h>`. What it also did was let an
	// L9 file call a function an L10 module defines, which the layer rule forbids
	// and which neither check could see - the tier check reads link edges and
	// this was a bare symbol. The caller is gone and the declaration follows it.
	//
	// A signal is not a member of any Lua table, so the editor cannot read it out
	// of a live VM the way it reads methods. `LuauRuntime::Surface` is the sole
	// caller; because the list and the lookup are one table, they cannot drift.
	//
	// @return `Changed` and then every row of `SIGNAL_MEMBERS`, sorted by name.
	std::vector<std::string_view> LuauInstanceSignalNames();

	// Adds every neutral instance method to the table `OpenInstances` built.
	//
	// **The Luau half of `ScriptCall.hpp`.** A method that is written once is
	// installed by both VMs from one table, so a row added in
	// `ScriptMethods.cpp` is reachable from Luau and from JavaScript in the same
	// commit - which is what the thirty-against-twenty-one drift cost when a
	// method was a `lua_CFunction` and a `JSCFunction` written separately.
	//
	// Called after `OpenInstances`, whose registry table this adds to.
	//
	// @param state The VM.
	// @since v0.16
	void InstallLuauNeutralMethods(lua_State *state);

	// Installs the world clock and the dates read from it.
	//
	// `time`, `elapsedTime` and `tick` read `store.Time()`. `os`, `DateTime`
	// and the dates read `UnixNow`, the world's anchored real time, so a run
	// still replays. **A data package gets no `os` and a refusing
	// `DateTime.now`**: its output is a function of its seed and parameters,
	// and a date would make it a function of when it ran.
	//
	// @param state   The VM.
	// @param package Whether this VM runs a data package.
	void OpenClock(lua_State *state, bool package);

	// Installs `typeof` and `warn`, and replaces the base-library gaps with
	// refusals that say why.
	//
	// @param state The VM.
	void OpenBaseExtras(lua_State *state);

	// Takes `steps` from the budget of the call now running, for native work the
	// interrupt cannot see. Raises when that spends it.
	void SpendLuauSteps(lua_State *state, uint64_t steps);

	// Makes the library functions that work through a whole table, buffer or
	// string spend steps in proportion. Before `luaL_sandbox`, which freezes them.
	void ChargeLuauBulkFunctions(lua_State *state);

	// Adds the engine's groups (`math.raycast`, `math.mesh` and the rest,
	// `script/MathLibrary.hpp`) to Luau's own `math`. Before `luaL_sandbox`,
	// which freezes it.
	//
	// @param state The VM.
	void OpenMathLibrary(lua_State *state);

	// Installs the read-only `Gltf` table: `.glb` bytes to and from a scene
	// table (`script/GltfCodec.hpp`).
	//
	// @param state The VM.
	void OpenGltf(lua_State *state);

	// Installs the read-only `Png` table: PNG bytes to and from RGBA8 pixels
	// as a buffer, a flat array or rows (`imagecodec`).
	//
	// @param state The VM.
	void OpenPng(lua_State *state);

	// Installs the `Spline` datatype and its `new` constructor
	// (`core/types/Spline.hpp`).
	//
	// @param state The VM.
	void OpenSpline(lua_State *state);
}

// Every C closure installed by this adapter passes through the binding profiler.
// The wrapper owns upvalue one, so existing adapter upvalues shift by one. The
// few direct reads of `lua_upvalueindex` are kept beside this definition and
// deliberately use the shifted indexes.
#undef lua_pushcclosure
#undef lua_pushcfunction
#undef lua_resume
#define lua_pushcclosure(state, function, name, upvalues)                                                    \
	::engine::script::PushProfiledClosure((state), (function), (name), (upvalues))
#define lua_pushcfunction(state, function, name)                                                             \
	::engine::script::PushProfiledFunction((state), (function), (name))
#define lua_resume(state, from, arguments) ::engine::script::ResumeProfiledLua((state), (from), (arguments))
