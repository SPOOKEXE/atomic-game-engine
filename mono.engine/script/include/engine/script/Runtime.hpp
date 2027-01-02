#pragma once

// Running a script against a world, in either language.
//
// Scripts reach the world through the property surface `scene` declares and
// `ecs::Classes` holds - `Instance.new`, then properties by name - so this
// module adds a **calling convention and not a second mechanism**.
//
// **An instance is an entity. A class is a set of components. A property is a
// projection of one or more of them. Nothing else exists.** There is no
// instance object, no per-instance allocation and no scripting-only view of a
// row: what a script holds is an `ecs::Entity`, and every operation on it
// resolves against the same storage a C++ system iterates.
//
// **Two languages, two VMs, one binding surface.** Luau and JavaScript are
// independent choices rather than one transpiled into the other, and both come
// through this interface. What is shared is everything that matters - one class
// table, one property surface, one marshalling rule (switch on `PropertyType`,
// never on a name). What differs is a file each.
//
// **What a script may not do is the design, not a hardening pass.** Neither VM
// gets a wall clock, both are bounded in memory and in steps, and both freeze
// what a script could otherwise rewrite. A game loads scripts it did not write.
//
// **A script may yield, and only from something that will resume it.**
// `docs/retired/SCRIPT_CONCURRENCY.md` §1 settles what a yield must mean - a script may
// only resume from something the barrier delivers in a deterministic order -
// and v0.6 built the three sources it names: a `Ticket` reply, a `Deliveries()`
// entry, and a tick boundary through `task`. So a suspended thread with a
// scheduled resume is legal, and one without is refused. That is a lookup rather
// than a judgement, which is what makes it enforceable.
//
// Luau suspends with a coroutine and JavaScript with a promise. Both resume at a
// point the *host* chose, which is the property that matters.
//
// @tier L9 · shared

#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/gui/Event.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/streaming/StreamingEventCursor.hpp>
#include <engine/script/BreakSignals.hpp>
#include <engine/script/ComputeBridgeFwd.hpp>
#include <engine/script/DataCaptureBridge.hpp>
#include <engine/script/DataLifecycleBridge.hpp>
#include <engine/script/Debugger.hpp>
#include <engine/script/Host.hpp>
#include <engine/script/HttpRequestBridge.hpp>
#include <engine/script/InputActionSignals.hpp>
#include <engine/script/Language.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/Teleport.hpp>
#include <engine/script/TeleportRequest.hpp>
#include <engine/script/Vocabulary.hpp>
#include <engine/script/WebSocketBridge.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {
	class ProceduralEndpoint;
	class DataScriptPackageContext;
	struct DataScriptPackageRunResult;
	struct CharacterStepFrame;
	struct CharacterAnimateFrame;
	class CharacterControllerBinding;

	// Where a script is standing.
	//
	// **`RunService:IsServer()` is a question about the host, not about the
	// world**, and the two are genuinely different: `mono.unified_tests`
	// hosts a server in the same process as a client, so a world can be
	// authoritative while the process it runs in also draws. A script asking
	// which it is on is asking about the program, so the program is what says.
	//
	// **Both true is a legal answer and not a bug.** A single-player host is a
	// server and a client, and a script written for one that refuses to run
	// because the other is also true would be wrong exactly where it matters.
	//
	// @since v0.6
	struct HostRole {
		// Whether this host simulates authoritatively.
		bool Server = true;

		// Whether this host presents a client view.
		bool Client = false;

		// Whether this host is the Studio editor and may expose editor-only services.
		//
		// **Defaults to false, deliberately.** v0.6's roadmap line says so in
		// as many words, and the reason is that a script guarding editor-only
		// behaviour behind `IsStudio()` must not have that behaviour appear in
		// a shipped game because a default was optimistic. `mono.studio` is
		// v0.7, and it is the only thing that will ever set this.
		bool Studio = false;

		// The role a headless authoritative host has.
		static constexpr HostRole OfServer() {
			return HostRole{true, false, false};
		}

		// The role a presenting host connected to a server has.
		static constexpr HostRole OfClient() {
			return HostRole{false, true, false};
		}

		// The role a host that is both has - single-player, and
		// `mono.unified_tests`.
		static constexpr HostRole OfBoth() {
			return HostRole{true, true, false};
		}
	};

	// Who supplied the source running in a VM.
	//
	// A Studio game run and a plugin can share the same host role while having
	// different authority. Keeping origin separate prevents editor placement
	// from granting a game script the plugin host surface, or granting a plugin
	// the server services of the world it edits.
	enum class ScriptOrigin : uint8_t {
		Game,
		Plugin,
		// The engine's own interface, such as the Escape menu. Only a host that compiled the
		// source in names it, and only for a world that no game and no plugin has a handle to.
		//
		// @since v0.29
		Engine,
	};

	// Independently grantable pieces of the scripting surface.
	//
	// The default runtime profile derives these from `HostRole` and
	// `ScriptOrigin`. A host may provide an explicit set for a narrower sandbox,
	// which is useful for tools that should only inspect a world.
	enum class ScriptCapabilities : uint16_t {
		None = 0,
		World = 1u << 0,
		Messaging = 1u << 1,
		Persistence = 1u << 2,
		Teleport = 1u << 3,
		Input = 1u << 4,
		Audio = 1u << 5,
		StudioDebug = 1u << 6,
		PluginHost = 1u << 7,
		// Playing the game through the player's own input. See `AutomationService.hpp`.
		Automation = 1u << 8,
		// A host surface for the engine's own interface. `RuntimeLimits` drops it from every set
		// whose origin is not `ScriptOrigin::Engine`, and no manifest can ask for it.
		//
		// @since v0.29
		Engine = 1u << 9,

		// Ask `RuntimeLimits` to derive the profile. This bit is never present in
		// the effective set exposed by a runtime.
		Automatic = 1u << 15,
	};

	// Combines two capability masks without changing either input.
	constexpr ScriptCapabilities operator|(ScriptCapabilities left, ScriptCapabilities right) {
		return static_cast<ScriptCapabilities>(static_cast<uint16_t>(left) | static_cast<uint16_t>(right));
	}

	// Adds capabilities to an existing set.
	constexpr ScriptCapabilities &operator|=(ScriptCapabilities &left, ScriptCapabilities right) {
		left = left | right;
		return left;
	}

	// Reports whether every required capability is granted.
	constexpr bool HasCapabilities(ScriptCapabilities granted, ScriptCapabilities required) {
		return (static_cast<uint16_t>(granted) & static_cast<uint16_t>(required)) ==
			   static_cast<uint16_t>(required);
	}

	// Returns the stable diagnostic name of one capability.
	constexpr std::string_view CapabilityName(ScriptCapabilities capability) {
		switch (capability) {
		case ScriptCapabilities::World:
			return "world";
		case ScriptCapabilities::Messaging:
			return "messaging";
		case ScriptCapabilities::Persistence:
			return "persistence";
		case ScriptCapabilities::Teleport:
			return "teleport";
		case ScriptCapabilities::Input:
			return "input";
		case ScriptCapabilities::Audio:
			return "audio";
		case ScriptCapabilities::StudioDebug:
			return "studio-debug";
		case ScriptCapabilities::PluginHost:
			return "plugin-host";
		case ScriptCapabilities::Automation:
			return "automation";
		case ScriptCapabilities::Engine:
			return "engine";
		case ScriptCapabilities::None:
			return "none";
		case ScriptCapabilities::Automatic:
			return "automatic";
		}
		return "unknown";
	}

	constexpr ScriptCapabilities CapabilitiesFor(const HostRole &role, ScriptOrigin origin) {
		// The same wherever it stands: its own world, what its person presses, and its host.
		// Nothing that leaves that world.
		if (origin == ScriptOrigin::Engine)
			return ScriptCapabilities::World | ScriptCapabilities::Input | ScriptCapabilities::Engine;
		// Input and audio are safe service surfaces on every host. A headless
		// world answers an empty input state and runs no mixer, which lets one
		// shared script query them on both halves of a game. Explicit capability
		// sets can still remove either surface from a narrower sandbox.
		ScriptCapabilities granted =
			ScriptCapabilities::World | ScriptCapabilities::Input | ScriptCapabilities::Audio;
		if (role.Server || role.Client) {
			granted |= ScriptCapabilities::Teleport;
		}
		// A game's own client scripts. A plugin works beside the editor's input, and a
		// server has no player to be.
		if (role.Client && origin == ScriptOrigin::Game) {
			granted |= ScriptCapabilities::Automation;
		}
		if (role.Server) {
			granted |= ScriptCapabilities::Messaging;
			granted |= ScriptCapabilities::Persistence;
		}
		if (role.Studio) {
			granted |= ScriptCapabilities::StudioDebug;
		}
		if (origin == ScriptOrigin::Plugin) {
			granted |= ScriptCapabilities::PluginHost;
		}
		return granted;
	}

	// How a runtime answers `require` with a string, and what its chunks are
	// called.
	//
	// **Empty by default, and an empty resolver is the game's rule:**
	// `ResolveGameRequire` walks the instance tree from the calling script. A
	// Studio plugin is a folder of files mirrored as instances, so its host
	// supplies both halves and keeps paths inside the plugin. Either way a
	// string resolves to an instance, so `require("./a")` and
	// `require(script.Parent.a)` share one cached value.
	//
	// @since v0.26
	struct ModuleResolver {
		// Finds the module `path` names, relative to the requiring instance.
		// Fills `error` in the words a script author should read.
		std::function<
			bool(ecs::Entity requirer, std::string_view path, ecs::Entity &module, std::string &error)>
			Resolve;

		// The chunk name for a module instance, or empty for the default.
		// Plugins answer the file's path relative to their own folder, so a
		// traceback reads `core/Genome.luau:120`.
		std::function<std::string(ecs::Entity module)> ChunkName;
	};

	struct NodeGraphHost;
	class BreakpointHost;

	// What bounds a script, and what a host may change about it.
	//
	// Both limits are refusals rather than throttles: past either one the script
	// stops with an error a caller can report. A budget that slowed a script
	// down instead would turn a bug into a frame-rate mystery.
	//
	// @since v0.5
	struct RuntimeLimits {
		// The language a world-script runtime uses when its world holds no
		// scripts yet. A Play replica starts empty and receives the authority's
		// scripts later, so its host passes the authority's language here.
		Language EmptyLanguage = Language::Luau;
		// Host-owned, runtime-scoped adapters. They are never process globals and
		// service calls may only enqueue work for their owning host thread.
		std::shared_ptr<DataCaptureBridge> DataCapture{};
		// Host-owned lifecycle adapter for copied package and world state.
		std::shared_ptr<DataLifecycleBridge> DataLifecycle{};
		// Engine graphs `NodeGraph` can open here. Empty on hosts that show none.
		std::shared_ptr<const NodeGraphHost> NodeGraphs{};
		// Host-bound typed GPU work. Empty on hosts without a renderer.
		ComputeBridgeFactory Compute{};
		// Opens sockets for `WebSocketService`, within what the host allows. Empty
		// on a host that allows none and in every replay, and unused unless `Role`
		// is a server alone.
		WebSocketBridgeFactory WebSockets{};
		// Makes `HttpService`'s requests, under the same rule.
		HttpRequestBridgeFactory HttpRequests{};
		// The most memory one VM may hold, in bytes.
		//
		// Allocation past this fails inside the VM, which surfaces as an
		// ordinary script error rather than as a bad_alloc in the host. A
		// ceiling and not a reservation: a game that keeps a table for each of
		// fifty thousand tagged parts holds well over 64 MiB.
		size_t MemoryBytes = 256u * 1024u * 1024u;

		// How many interpreter safepoints one call may pass before it is cut
		// off. Loop back-edges and calls are safepoints, so this bounds
		// `while true do end` without bounding ordinary work. A library call that
		// works through a whole array or string, and a large allocation, count
		// as the safepoints their work stands for.
		//
		// Zero disables the check, which is for a host that has some other way
		// to bound a script and knows it.
		//
		// **Spent across everything one call runs, not reset per job.** A
		// budget handed out again to each queued reaction or each `pcall` is
		// not a budget: a script gets as many of them as it can arrange to
		// start, which is a script running forever one job at a time.
		uint64_t StepBudget = 200u * 1000u * 1000u;

		// How many queued jobs one call may drain before the drain is refused.
		//
		// **JavaScript's microtask queue is what `StepBudget` bounds badly.** A
		// reaction that queues another reaction never empties the queue, and a
		// tiny job is a safepoint or two however much the VM does around it, so
		// a storm of them runs for minutes on one step budget. That is a tick
		// that never ends, which is the boundary rule 5 rests on.
		//
		// Counted rather than timed, for `StepBudget`'s reason exactly: a
		// wall-clock deadline would make whether a script finished depend on
		// how busy the machine was, so `just determinism` and `just
		// replay-check` would stop being byte-identical between machines.
		//
		// Luau has no queue of its own and ignores this. Zero disables the
		// Zero disables the queue bound for hosts with another job limit.
		//
		// @since v0.19
		uint64_t JobBudget = 100u * 1000u;

		// Where scripts running under this runtime are standing.
		HostRole Role;

		// Whether the source belongs to the game, to an editor plugin or to the engine.
		ScriptOrigin Origin = ScriptOrigin::Game;

		// The exact API grants, or `Automatic` for the profile derived from the
		// role and origin above. Supplying an explicit set never adds implicit
		// grants, so a host can construct a genuinely narrower sandbox.
		ScriptCapabilities Capabilities = ScriptCapabilities::Automatic;
		// Whether this runtime may execute package code without world scripts.
		bool PackageOnly = false;

		// String `require` and chunk naming. See `ModuleResolver`.
		ModuleResolver Modules{};

		// Leaves the `[server]`/`[client]` suffix off chunk names. A plugin's
		// role never varies, so its tracebacks read as plain file paths.
		bool BareChunkNames = false;

		// Starts source sampling before the first script. Switching it on later
		// with `SetScriptProfiling` misses every top level that already ran.
		//
		// @since v0.28
		bool ProfileSources = false;

		// Resolves an automatic profile or returns the explicitly granted set, without `Engine`
		// unless that is the origin.
		constexpr ScriptCapabilities EffectiveCapabilities() const {
			if (HasCapabilities(Capabilities, ScriptCapabilities::Automatic))
				return CapabilitiesFor(Role, Origin);
			if (Origin == ScriptOrigin::Engine) return Capabilities;
			return static_cast<ScriptCapabilities>(
				static_cast<uint16_t>(Capabilities) & ~static_cast<uint16_t>(ScriptCapabilities::Engine)
			);
		}
	};

	// What one script cost the last time it ran.
	//
	// @since v0.10
	struct ScriptCost {
		// Which script. A handle, so the panel can name it from the store
		// rather than holding a copy of a name that a rename would stale.
		ecs::Entity Instance;

		// VM steps spent inside its top level.
		uint64_t Steps = 0;

		// Whether it ran without raising. A script that failed half way through
		// has a step count and it is not comparable to one that finished.
		bool Completed = true;
	};

	// VM-owned allocator accounting. The bases describe different byte measures
	// and must not be compared across languages or with process RSS.
	enum class VmMemoryBasis : uint8_t {
		Unavailable,
		RequestedBytes,
		QuickJsChargedBytes,
	};

	// Snapshot of VM allocator usage using the adapter's declared accounting basis.
	struct VmMemorySnapshot {
		// Accounting basis used for the byte and block values below.
		VmMemoryBasis Basis = VmMemoryBasis::Unavailable;
		// Currently live VM allocator bytes, when the adapter can report them.
		uint64_t LiveBytes = 0;
		// Currently live allocator blocks, when the adapter can report them.
		uint64_t LiveBlocks = 0;
		// Peak is since BeginMemoryWindow; growth totals are since VM creation.
		// An empty field means the adapter has no exact counter for that measure.
		std::optional<uint64_t> PeakLiveBytes;
		// Cumulative successful positive allocation growth since VM creation.
		std::optional<uint64_t> GrowthBytes;
		// Count of successful positive allocation-size changes since VM creation.
		std::optional<uint64_t> GrowthOps;
	};

	// One source location in a script stack sample.
	//
	// A VM reports these as views during its instruction callback. The profiler
	// copies text only when a new bounded node is needed, so sampling a hot loop
	// does not allocate per instruction.
	//
	// @since v0.22
	struct ScriptProfileFrame {
		// Source file or chunk name retained for this sampled frame.
		std::string_view Source;
		// Function name at the sampled instruction.
		std::string_view Function;
		// One-based source line, or zero when the VM has no line.
		int Line = 0;
	};

	// One node in a sampled script call tree.
	//
	// `Line` is nonzero only for a leaf. Parents identify a function regardless
	// of which line was executing beneath it, which keeps a loop from becoming a
	// new hierarchy for every instruction it reaches.
	//
	// @since v0.22
	struct ScriptProfileNode {
		// Index of the parent node in `Tree`, or UINT32_MAX for the root.
		uint32_t Parent = UINT32_MAX;
		// Owned source name copied into the bounded profile tree.
		std::string Source;
		// Owned function name represented by this call tree node.
		std::string Function;
		// One-based leaf line, or zero for a function-level parent node.
		int Line = 0;
		// Number of times this node became the active call path.
		uint64_t Calls = 0;
		// Number of instruction samples attributed to this node.
		uint64_t Samples = 0;
		// Inclusive self time charged to this node, in nanoseconds.
		uint64_t SelfNanoseconds = 0;
		// Allocation bytes charged to this node while it was active.
		uint64_t AllocatedBytes = 0;
		// Number of yields observed while this node was active.
		uint64_t Yields = 0;

		// Native calls made while this source leaf was current. A binding that
		// returned a coroutine yield is kept apart here so the folds view can
		// show what parked the script without guessing from a later resume.
		struct Binding {
			// Script-visible name.
			std::string Name;
			// Number of native calls made through this binding.
			uint64_t Calls = 0;
			// Total native time for this binding, in nanoseconds.
			uint64_t Nanoseconds = 0;
			// Number of those calls that yielded back to the host.
			uint64_t Yields = 0;
		};
		// Native bindings called while this node's source leaf was active.
		std::vector<Binding> Bindings;
	};

	// A bounded, opt-in source profiler shared by scripting adapters.
	//
	// The host owns this rather than a VM. A future JavaScript or C# adapter can
	// submit the same frames without making Studio learn a second profile shape.
	// Time is charged to the previous sampled leaf, and allocation deltas are
	// charged to the currently running leaf.
	//
	// @since v0.22
	class ScriptProfiler {
	  public:
		// Hard cap on retained call tree nodes per profiling session.
		static constexpr size_t MAXIMUM_NODES = 4096;

		// Enables collection when true and stops new samples when false.
		void SetEnabled(bool enabled);
		// Reports whether new VM samples are currently retained.
		bool Enabled() const {
			return Collecting;
		}

		// Starts tracking one VM execution on `thread` at the supplied timestamp.
		void Begin(const void *thread, uint64_t nanoseconds, const void *parentThread = nullptr);
		// Attributes one VM stack sample and timestamp to the active execution.
		void Sample(const void *thread, std::span<const ScriptProfileFrame> stack, uint64_t nanoseconds);
		// Ends the execution and records whether it yielded at the boundary.
		void End(const void *thread, uint64_t nanoseconds, bool yielded);
		// Charges an allocation delta in bytes to the active source leaf.
		void RecordAllocation(size_t bytes);
		// Records native binding time and yield state for the active source leaf.
		void RecordBinding(const void *thread, std::string_view name, uint64_t nanoseconds, bool yielded);
		// Drops all retained nodes, counters, and active execution state.
		void Clear();

		// Returns the retained call tree until the next `Clear` or profile update.
		std::span<const ScriptProfileNode> Nodes() const {
			return Tree;
		}

		// Returns how many nodes were refused after `MAXIMUM_NODES` was reached.
		size_t DroppedNodes() const {
			return Dropped;
		}

	  private:
		struct ActiveExecution {
			const void *Thread = nullptr;
			uint32_t Parent = UINT32_MAX;
			uint32_t Leaf = UINT32_MAX;
			uint64_t LastNanoseconds = 0;
		};

		uint32_t FindOrAdd(uint32_t parent, std::string_view source, std::string_view function, int line);
		uint32_t FindLeaf(uint32_t parent, std::span<const ScriptProfileFrame> stack);
		ActiveExecution *FindActive(const void *thread);
		void Charge(ActiveExecution &execution, uint64_t nanoseconds);

		bool Collecting = false;
		std::vector<ScriptProfileNode> Tree;
		// The children of each node as a chain, so finding one compares against
		// its siblings and not against the whole tree. Same length as `Tree`.
		struct Links {
			uint32_t FirstChild = UINT32_MAX;
			uint32_t NextSibling = UINT32_MAX;
		};
		std::vector<Links> Chains;
		uint32_t FirstRoot = UINT32_MAX;
		std::vector<ActiveExecution> Active;
		std::vector<const void *> Running;
		size_t Dropped = 0;
	};

	// One VM, bound to one world.
	//
	// @since v0.5
	class Runtime {
	  private:
		const uint64_t IdentityValue;

	  public:
		virtual ~Runtime();

		// Process-local lifetime nonce, never a saved script or world identity.
		uint64_t Identity() const {
			return IdentityValue;
		}

		// Runs one verified package with its package-only global installed by
		// the adapter. Ordinary Run never gains this extra host surface.
		virtual DataScriptPackageRunResult RunDataScriptPackage(
			const DataScriptPackageContext &context, std::string_view source, std::string_view entry
		);

		Runtime(const Runtime &) = delete;
		Runtime &operator=(const Runtime &) = delete;
		Runtime(Runtime &&) = delete;
		Runtime &operator=(Runtime &&) = delete;

		// Compiles and runs a chunk of source.
		//
		// @param source The script text.
		// @param name   What errors call it - a path, usually.
		// @return `true` when it compiled and ran without error.
		virtual bool Run(std::string_view source, std::string_view name = "script") = 0;

		// Runs one script **instance**, with `script` naming it.
		//
		// **The difference from `Run` is the global.** A chunk run this way
		// knows which instance it is, so it can reach its own parent, its own
		// siblings and its own properties - which is what makes a game of many
		// scripts possible rather than one file that happens to build a world.
		//
		// The program is read from `script::Source::Path`, relative to the
		// assets root. A script with no path is a no-op rather than an error: an
		// author makes the instance before choosing the file, and that is a
		// legal state rather than a mistake.
		//
		// @param instance The script instance.
		// @return `false` when the file could not be read, compiled or run.
		virtual bool RunInstance(ecs::Entity instance) = 0;

		// Runs every script instance in the world this host should run.
		//
		// **This is what makes a world own its scripts.** `--script PATH` runs
		// one file; a game has many, each parented somewhere, and this is the
		// call that starts them - in creation order, skipping disabled ones, and
		// filtered by `RuntimeLimits::Role` so a `LocalScript` does not run on a
		// dedicated server. In a replica the selection is `ClientScriptsIn`, as
		// it is for `UpdateScripts`.
		//
		// Every script runs even when one fails, for the reason every heartbeat
		// connection does: a game where half the scripts silently did not start
		// is a bug report with nothing in it. The first failure is in
		// `LastError`.
		//
		// @return How many ran without error.
		size_t RunWorldScripts();

		// Runs the scripts in `wanted` this runtime has not already run.
		//
		// **What a world that gains scripts after it started needs, and a
		// replica is the world that does.** `RunWorldScripts` is a host saying
		// "start this game": it is called once, over a world that is already
		// built, and calling it twice starts every script twice. A client's
		// replica is empty when its VM opens and fills from the wire afterwards,
		// so the question there is not "what does this world hold" but "what has
		// arrived since last time".
		//
		// **The selection is the caller's**, because a replica's is not a host's:
		// `ClientScriptsIn` adds Roblox's container rule to the class rule
		// `RunWorldScripts` applies through `RuntimeLimits::Role`, and a runtime
		// that decided for itself would have to know it was in a replica.
		//
		// Every script runs even when one fails, and the first failure is in
		// `LastError` - `RunWorldScripts`' reason exactly.
		//
		// Hosts call `UpdateScripts` each tick, which selects and calls this;
		// calling it directly starts one known instance now.
		//
		// @param wanted The instances to consider, in the order to run them.
		// @return How many started on this call.
		// @since v0.15
		size_t RunNewScripts(std::span<const ecs::Entity> wanted);

		// Starts the scripts this world gained and stops the ones it lost.
		//
		// **The one per-tick discovery pass, for every role.** A server whose
		// script clones a `Script` into `Workspace`, a single-player host, a
		// Studio Play authority and a replica the wire is filling all ask the
		// same question here: which scripts should be running now that are
		// not, and which are running that should not be. Each host's
		// `script-heartbeat` calls it right before `Heartbeat`, so a script
		// added on one tick connects in time for the next beat.
		//
		// **The selection is `ScriptsIn` for a world this host owns and
		// `ClientScriptsIn` for a replica** (`ecs::Store::AdoptOnly`), the same
		// one `RunWorldScripts` makes, so the start-up pass and this one never
		// disagree about what belongs.
		//
		// **A started script that left the selection is stopped**: disabled,
		// moved somewhere scripts do not run, or destroyed. Its connections,
		// tasks and waits are released through `StopScript`; enabling it or
		// moving it back starts it again from the top, once. A script that
		// failed at its top level is `Disabled`, so it is stopped the same way.
		//
		// **Cheap when nothing moved.** The walk only happens when the layout,
		// a parent, a class, a name, the local player or the replica's join
		// state changed since the last call; a value write leaves all of those
		// still, so a steady tick costs a handful of compares. Changing a
		// script's source path does not restart it.
		//
		// @return How many started on this call.
		size_t UpdateScripts();

		// Fires `WorldStreamingService.OriginMoved` when the world's origin has
		// moved since the last call, with what to add to a position kept from
		// before.
		//
		// `UpdateScripts`, `Heartbeat`, `RenderStepped` and a remote event each
		// call it first, so no script runs with positions of the new origin
		// before it has been told. A script that starts after a move starts with
		// the new origin and is not told of it.
		void DeliverOriginMove();

		// Releases everything one script instance left running in this VM.
		//
		// Its signal connections, scheduled tasks, waiting threads and retained
		// callbacks go, exactly as they do when the instance is destroyed. The
		// default releases nothing, for a runtime that never runs instances.
		//
		// @param instance The script instance to stop.
		virtual void StopScript(ecs::Entity instance) {
			(void)instance;
		}

		// Calls everything connected to `RunService.Heartbeat`.
		//
		// **This is what makes a script the simulation rather than a setup
		// step.** A Roblox author writes behaviour by connecting to a signal
		// and moving instances on each beat; without it, the only thing a
		// script can do is describe a world and hand it to a C++ system to
		// animate - which is a scene format, not a scripting layer.
		//
		// `delta` is the world's **fixed tick delta**, never wall time. A
		// script that integrated against a real clock would put the scene in a
		// different place on a busy machine, and the recording would stop
		// replaying - the desync rule 5 names, arriving through the one call a
		// script uses most.
		//
		// @param delta Seconds of simulated time since the last beat.
		// @return `false` when a connected function raised, with `LastError`
		//         filled in. Remaining connections still run.
		virtual bool Heartbeat(float delta) = 0;

		// Calls everything connected to `RunService.RenderStepped`, once per
		// presented frame of a client world, with the frame's wall seconds.
		// Presentation only: what a handler writes is drawn this frame and is
		// not part of the simulation. A runtime without the signal does nothing.
		//
		// @param delta Wall seconds the frame took.
		// @return `false` when a connected function raised, with `LastError`
		//         filled in. Remaining connections still run.
		virtual bool RenderStepped(float delta) {
			(void)delta;
			return true;
		}

		// Hands this VM what a pointer did to the 2D tree.
		//
		// **The one way gui input reaches a script, and the reason it is here
		// rather than in whoever owns the pointer.** `gui` is L7 and produces
		// events; this module is L9 and owns every path into a VM. A host that
		// turned a `gui::GuiEvent` into a call itself would be the second such
		// path, and the two would disagree about ordering the first time one was
		// fixed - which is the same argument `Signals.hpp` makes about two
		// hand-written copies of the connection rules.
		//
		// **Queued, not dispatched.** The events are held until the next
		// `Heartbeat`, where they are delivered alongside the tree signals and
		// the property changes. Firing them on arrival would call a script from
		// inside the caller's walk of its own compiled draw list - and a handler
		// that destroys the element it was called about would then invalidate
		// the list the caller is still reading. The barrier is where every other
		// resume happens and this is not worth making an exception of.
		//
		// **A copy, because the router's span is not the caller's to keep.**
		// `Router::Update` returns a view into a vector it reuses every frame,
		// so anything held past the call has to own its bytes.
		//
		// Safe to call with an empty span, which is most frames.
		//
		// @param events What the router produced this frame.
		void DeliverGuiEvents(std::span<const gui::GuiEvent> events);

		// Queues one script-authored ESC menu action for the next heartbeat.
		// The name is copied so no presentation-owned storage crosses the world
		// boundary.
		void DeliverSettingsMenuAction(core::Name action);

		// Reserves space for a complete host action batch without queuing it.
		// The paired commit is then allocation-free at the fixed-tick boundary.
		bool PrepareSettingsMenuActions(std::span<const core::Name> actions);

		// Queues a batch for the next heartbeat after PrepareSettingsMenuActions
		// reserved its full capacity. This is noexcept so a boundary commit cannot
		// leave a manual step half-open.
		void CommitSettingsMenuActions(std::span<const core::Name> actions) noexcept;

		// Queues one correlated authority reply for the next script barrier. The
		// client calls this only after matching the id to a request it sent.
		void DeliverTeleportResult(TeleportResult result);

		// How many gui events are waiting for the next beat.
		//
		// For a test and for a panel. A number that only grows is a host
		// delivering events to a runtime whose `Heartbeat` nothing calls, which
		// is a wiring mistake that otherwise reads as "the buttons do nothing".
		size_t PendingGuiEventCount() const {
			return PendingGuiEvents.size();
		}

		// Identifies the language adapter hosting this runtime.
		//
		// @return The language.
		virtual Language Which() const = 0;

		// Restricts this runtime to the engine's default scripts
		// (`IsEngineDefaultScript`) in its own language. A companion runtime is
		// one: `game::StartWorldScripts` opens a Luau one beside a JavaScript
		// world's runtime so the Luau defaults still run there. Call before
		// `RunWorldScripts`.
		void SelectEngineDefaultsOnly() {
			EngineDefaultsOnly = true;
		}

		// The runtime that runs this world's Luau engine defaults beside this
		// one, or null. Owned here, so it lives as long as this runtime.
		Runtime *Companion() const {
			return CompanionRuntime.get();
		}

		// Attaches `companion`; see `Companion`.
		void SetCompanion(std::shared_ptr<Runtime> companion) {
			CompanionRuntime = std::move(companion);
		}

		// The world's Luau runtime: this one when it is Luau, else its
		// companion, else null. What engine code binding a Luau module from C++
		// (`StarterPlayer.CharacterController`) calls on the runtime a host's
		// `game::StartWorldScripts` returned.
		Runtime *Luau() {
			return Which() == Language::Luau ? this : CompanionRuntime.get();
		}

		// The `StarterPlayer.CharacterController` binding over `Luau()`, made
		// on first use. Kept here so it lives exactly as long as the functions
		// it binds; `InstallCharacterController` steps a world through it.
		CharacterControllerBinding &CharacterController();

		// Whether this runtime runs opted-in chunks as native code.
		//
		// True for Luau on a machine the native backend supports, but for a client
		// that joined a server and for a data package. A script answers the same
		// either way. Studio names it in a plugin's start line, so a machine
		// without the backend is visible.
		//
		// @return True when native code generation is on.
		virtual bool NativeCode() const {
			return false;
		}

		// What a script running here may name.
		//
		// **Asked of the runtime rather than kept in a table**, because there is
		// no table: a global is one of about fifty `lua_setglobal` and
		// `JS_SetPropertyStr` calls spread across fifteen files, and a list of
		// them written anywhere else is a copy that goes stale silently. The
		// editor's completion is built from this, so a global added anywhere in
		// this module is offered without a second edit. `Vocabulary.hpp` carries
		// the argument and the two bugs that paid for it.
		//
		// **Call it on a runtime that has not run anything.** JavaScript's
		// chunks share one global object - `JavaScriptRuntime` says why - so a
		// script that had assigned a global would appear in the answer as though
		// the engine installed it.
		//
		// The default is empty rather than pure virtual: a runtime that cannot
		// describe itself is a completion list with no engine names in it, which
		// is a degraded editor and not a broken one.
		//
		// @return The globals and the instance members.
		// @since v0.14
		virtual ScriptSurface Surface() const {
			return {};
		}

		// The error from the last `Run` that returned false.
		//
		// @return The message, or empty when nothing has failed.
		const std::string &LastError() const {
			return Error;
		}

		// Whether `LastError` was already logged under its script's name, so a
		// host reporting a failed beat need not log it again.
		bool LastErrorLogged() const {
			return ErrorLogged;
		}

		// Stack guard to prevent infinite recursion across the host/script boundary.
		//
		// A script may call a host function which calls back into the runtime via
		// `Invoke` or `Run`, which may call another host function, and so on.
		// Without a bound this can exhaust the C stack. The guard is per-runtime
		// so two runtimes over two worlds are independent.
		//
		// @since v0.20
		class StackGuard {
		  public:
			// Maximum nested crossings through one runtime.
			static constexpr unsigned MAX_DEPTH = 64;

			// Enters one host/script boundary for a mutable runtime.
			StackGuard(Runtime &runtime) : RuntimeRef(runtime) {
				if (RuntimeRef.Depth >= MAX_DEPTH) {
					RuntimeRef.Error = "script recursion limit exceeded";
					Allowed = false;
					return;
				}
				RuntimeRef.Depth++;
				Allowed = true;
			}

			// Enters one host/script boundary for a logically const call.
			StackGuard(const Runtime &runtime) : RuntimeRef(const_cast<Runtime &>(runtime)) {
				if (RuntimeRef.Depth >= MAX_DEPTH) {
					RuntimeRef.Error = "script recursion limit exceeded";
					Allowed = false;
					return;
				}
				RuntimeRef.Depth++;
				Allowed = true;
			}

			~StackGuard() {
				if (Allowed) {
					RuntimeRef.Depth--;
				}
			}

			// Reports whether the recursion limit permitted this entry.
			operator bool() const {
				return Allowed;
			}

		  private:
			Runtime &RuntimeRef;
			bool Allowed = false;
		};

		// Which host this runtime's scripts believe they are on.
		//
		// @return The role given at construction.
		const HostRole &Role() const {
			return HostRoleValue;
		}

		// Who supplied this runtime's source.
		ScriptOrigin Origin() const {
			return ScriptOriginValue;
		}

		// Reports whether this runtime grants every required capability.
		bool Can(ScriptCapabilities required) const {
			return HasCapabilities(ScriptCapabilitiesValue, required);
		}

		// Reports whether `SetHost` takes a surface here.
		bool TakesHost() const {
			return Can(ScriptCapabilities::PluginHost) || Can(ScriptCapabilities::Engine);
		}

		// Reports whether this runtime is restricted to package execution.
		bool IsPackageOnly() const {
			return PackageOnly;
		}

		// Reports whether queued work allows this runtime to be discarded.
		bool CanDiscardForWorldSwap() const {
			return WorldSwapDiscardable && PendingGuiEvents.empty() && PendingSettingsMenuActions.empty() &&
				   PendingTeleportResults.empty();
		}

		// The world this runtime builds into.
		//
		// @return The store passed at construction.
		ecs::Store &World() const {
			return Store;
		}

		// --- the host seam ---------------------------------------------------
		//
		// What a *program* offers this script beyond the world. See `Host.hpp`
		// for why it is one method over a value tree rather than a growing
		// interface, and for the two things a host call can carry that a bus
		// message cannot.

		// Installs the host, replacing any previous one.
		//
		// **Before the first `Run`, because the global is built from
		// `HostSurface::Names`.** A host installed afterwards is a `host` table
		// a chunk already captured, and `luaL_sandbox` makes that capture
		// permanent.
		//
		// The surface must outlive this runtime. A null one removes the global.
		//
		// @param host What answers a script's calls, or null.
		// @since v0.12
		virtual void SetHost(HostSurface *host) {
			(void)host;
		}

		// Calls a function a script handed the host.
		//
		// **The other direction of the seam.** A button's handler lives in the
		// script's VM and the press happens in the host's frame, so this is what
		// joins the two - and it is a method here rather than a callable the
		// host holds, because the reference behind a `HostCallback` is a VM
		// concept that does not leave this module.
		//
		// Runs the handler immediately rather than at a barrier, which is the
		// one place this differs from every signal in the engine and is
		// deliberate: a host calls this from its own frame in response to a
		// person, not from inside a tick over a world somebody is iterating.
		//
		// The handler runs as its own coroutine, as a signal connection does, so
		// it may wait on a legal resume source - `task.wait`, or a host call the
		// host suspended. It returns here at its first wait and resumes at a
		// later heartbeat.
		//
		// @param callback  What to call.
		// @param arguments What to pass, in order.
		// @return `false` when the handler raised or the callback is unknown;
		//         `LastError` says which.
		// @since v0.12
		virtual bool Invoke(HostCallback callback, HostArguments arguments) {
			(void)callback;
			(void)arguments;
			return false;
		}

		// Calls a script callback and keeps its one return value in the shared
		// host-value tree. A request handler needs an authority decision, unlike
		// a button callback whose return is intentionally ignored. The answer is
		// needed now, so in Luau this handler cannot wait.
		virtual bool Invoke(HostCallback callback, HostArguments arguments, HostValue &result) {
			(void)result;
			return Invoke(callback, arguments);
		}

		// Answers a host call that suspended its caller.
		//
		// **Delivered at the next `Heartbeat`, not here.** A host resolves from
		// its own frame, and resuming a script from inside it would run plugin
		// code under whatever the host was doing. The reply waits for the barrier
		// like a bus reply does, and the caller resumes with `value`, or raises
		// `failure` when `succeeded` is false.
		//
		// @param token     The token the host passed to `HostSurface::SuspendCaller`.
		// @param succeeded Whether the call succeeded.
		// @param value     The call's answer when it succeeded.
		// @param failure   The script error to raise when it did not.
		// @return `false` when no caller in this runtime waits on `token`.
		virtual bool ResolveHostCall(uint64_t token, bool succeeded, HostValue value, std::string failure) {
			(void)token;
			(void)succeeded;
			(void)value;
			(void)failure;
			return false;
		}

		// Fires a host-declared instance event (`@Class!Event`) at every
		// connection on `subject`. Each handler runs as its own coroutine.
		//
		// @return `false` when a handler raised, with `LastError` set, or when
		//         this runtime has no host events.
		// @since v0.26
		virtual bool FireHostEvent(ecs::Entity subject, std::string_view event, HostArguments arguments) {
			(void)subject;
			(void)event;
			(void)arguments;
			return false;
		}

		// Lets go of a function a script handed the host.
		//
		// **Called when whatever held it goes away** - a button removed, a panel
		// closed. A host that never releases holds a closure for the life of the
		// runtime, which is survivable and still wrong for a panel somebody
		// opens and closes a hundred times.
		//
		// @param callback What to release. An invalid one is ignored.
		// @since v0.12
		virtual void Release(HostCallback callback) {
			(void)callback;
		}

		// --- the character controller (`CharacterController.hpp`) -------------

		// Requires `module` and caches the `Step` and `Animate` it returns.
		// Modules in `reload` are dropped from the require cache first, so an
		// edited source is required again. The default refuses: only a Luau
		// runtime binds a controller.
		//
		// @return Whether a `Step` function is bound, with `error` filled when not.
		virtual bool
		BindCharacterController(ecs::Entity module, std::span<const ecs::Entity> reload, std::string &error) {
			(void)module;
			(void)reload;
			error = "this runtime cannot run a character controller";
			return false;
		}

		// Drops the bound `Step` and `Animate`.
		virtual void UnbindCharacterController() {}

		// Runs the bound `Step` with `frame` as `ctx`. A raise or a yield
		// fails it, with `error` filled.
		virtual bool StepCharacter(CharacterStepFrame &frame, std::string &error) {
			(void)frame;
			error = "this runtime cannot run a character controller";
			return false;
		}

		// Runs the bound `Animate`, when the module returned one, with the
		// character's persistent `ctx.Graph` table.
		virtual bool AnimateCharacter(const CharacterAnimateFrame &frame, std::string &error) {
			(void)frame;
			(void)error;
			return true;
		}

		// Releases what this runtime keeps for one character (its `ctx.Graph`).
		virtual void ReleaseCharacter(ecs::Entity humanoid) {
			(void)humanoid;
		}

		// How many VM steps this runtime has spent since it was made.
		//
		// **Steps rather than seconds, for the reason the budget is counted in
		// them**: a wall-clock figure makes what a script cost depend on how
		// busy the machine was, and two runs of one recording would then
		// disagree about it. A step is the same on every machine.
		//
		// **Cumulative and never reset, which is what makes a difference of two
		// readings mean something.** `RunWorldScripts` brackets each script
		// with a pair of them, so a counter that went back to zero anywhere -
		// per chunk, or on a budget trip - reported nothing for whichever
		// script had just spent the most.
		//
		// **Only roughly comparable between languages.** Both count safepoints,
		// but the two compile one loop to different ones, and QuickJS reports
		// them ten thousand at a time. Both are stable on every machine, which
		// is the property this is for.
		//
		// Zero from a VM with no equivalent counter, which is honest rather than
		// approximate - a fabricated number here would be compared against a
		// real one in the same table.
		//
		// @return The cumulative step count.
		virtual uint64_t StepsTaken() const {
			return 0;
		}

		// Read at diagnostic boundaries, outside timed script execution. Growth
		// counts only successful positive requested-size changes, not all calls.
		virtual VmMemorySnapshot MemorySnapshot() const {
			return {};
		}

		// Start a new peak window without changing limits or cumulative totals.
		virtual void BeginMemoryWindow() {}

		// What each script cost when it last ran, in the order they ran.
		//
		// **Filled where a script's top level runs** (`RunWorldScripts`, and
		// `RunNewScripts` for one that arrives later, which is every script of a
		// replica), so it does not measure the heartbeat work a script went on
		// to connect. That distinction is worth keeping rather than blurring: the
		// connections are held by `SignalTable` as opaque callables and nothing
		// records which script made one, so attributing beat time to a script
		// would be a guess wearing a number's clothes.
		//
		// @return One entry per script that ran, valid until the next run.
		std::span<const ScriptCost> Costs() const {
			return ScriptCosts;
		}

		// Enables source-level profiling for this runtime. Disabled runtimes do
		// not ask their VM to single-step, so the ordinary script tick is free of
		// the profiler's instruction callback.
		void SetScriptProfiling(bool enabled) {
			ScriptProfile.SetEnabled(enabled);
		}

		// Returns mutable profiling state for host-side presentation or reset.
		ScriptProfiler &Profile() {
			return ScriptProfile;
		}

		// Returns the current profiling snapshot without permitting mutation.
		const ScriptProfiler &Profile() const {
			return ScriptProfile;
		}

		// This runtime's breakpoints, and what they caught.
		//
		// **One per runtime rather than a global**, for the reason the store is:
		// two runtimes over two worlds must not share them, and a file-static
		// would have made that mistake available.
		//
		// A VM that cannot honour a breakpoint still hands one back - the
		// breakpoints are then a list nothing consults, which is visible in the
		// panel rather than silently ignored.
		//
		// @return The debugger.
		Debugger &Debug() {
			return Breakpoints;
		}

		// This runtime's breakpoints, for a reader.
		//
		// @return The debugger.
		const Debugger &Debug() const {
			return Breakpoints;
		}

		// Ends every open measurement and hands the debugger over, so what it saw
		// can be read after this runtime is gone. The runtime keeps an empty one
		// and never breaks again.
		//
		// @since v0.28
		virtual Debugger TakeDebugger();

		// Gives `BreakpointService` here an editor's list and runs to work on,
		// beside this runtime's own. For a plugin's runtime.
		//
		// @param host Borrowed, and null to take it back. Must outlive its use.
		// @since v0.28
		void SetBreakpointHost(BreakpointHost *host) {
			BreakHost = host;
		}

		// Returns the typed compute endpoint bound to this VM and storage incarnation.
		const std::shared_ptr<ComputeBridge> &ComputeEndpoint() const {
			return Compute;
		}

		// Shared CPU procedural endpoint, bound after ordinary world bindings open.
		const std::shared_ptr<ProceduralEndpoint> &ProceduralEndpointForWorld() const {
			return Procedural;
		}

	  protected:
		// Calls every `OriginMoved` handler. The default has none.
		virtual void FireOriginMoved(const core::Vector3 &shift) {
			(void)shift;
		}

		// Compiles programs before something runs them, on the job pool. A
		// runtime that keeps no compiled programs has nothing to do here.
		//
		// @param programs Texts in this runtime's language. A text that does not
		//                 compile is skipped: whoever runs it reports it.
		virtual void CompileAhead(std::span<const std::string_view> programs) {
			(void)programs;
		}

		// Binds a runtime to the world it builds into and the role it believes
		// it is on.
		//
		// @param store The world. Outlives the runtime.
		// @param limits Where the scripts stand and what they may access.
		Runtime(ecs::Store &store, const RuntimeLimits &limits);

		// The world this runtime builds into. A reference rather than a handle,
		// because a VM is created for one world and dies with it.
		ecs::Store &Store;

		// Where scripts under this runtime believe they are standing.
		HostRole HostRoleValue;

		// Source ownership is separate from where its host is standing.
		ScriptOrigin ScriptOriginValue = ScriptOrigin::Game;

		// The resolved grants. `Automatic` never survives construction.
		ScriptCapabilities ScriptCapabilitiesValue = ScriptCapabilities::None;
		// Host-owned adapter used for bounded renderer capture requests.
		std::shared_ptr<DataCaptureBridge> DataCapture;
		// Host-owned adapter used for copied package lifecycle operations.
		std::shared_ptr<DataLifecycleBridge> DataLifecycle;
		// Host-owned typed compute adapter, empty when compute is unavailable.
		std::shared_ptr<ComputeBridge> Compute{};
		// Revocable CPU procedural endpoint bound to this runtime and world.
		std::shared_ptr<ProceduralEndpoint> Procedural{};
		// Called by each adapter after class/component registration is complete.
		void BindProceduralEndpoint();
		// True when this runtime is restricted to package execution.
		bool PackageOnly = false;
		// Prevents discard after work has crossed the world-swap boundary.
		void MarkWorldSwapUsed() {
			WorldSwapDiscardable = false;
		}

		// The last failure, or empty. Read through `LastError`.
		std::string Error;
		// See `LastErrorLogged`. Set by a runtime that names its failures.
		bool ErrorLogged = false;

		// What each script cost, rebuilt by every `RunWorldScripts` and added
		// to by `RunNewScripts`. Read through `Costs`.
		std::vector<ScriptCost> ScriptCosts;

		// Hands every program the world holds in memory to `CompileAhead`, once
		// per runtime. A server script still on disk is left for whoever runs it.
		void CompileHeldPrograms();
		bool HeldProgramsCompiled = false;

		// Keeps one entry per instance. A game that makes and destroys scripts
		// all day holds at most `MAXIMUM_COSTS`: the dead go first.
		static constexpr size_t MAXIMUM_COSTS = 4096;
		void RecordCost(const ScriptCost &cost);

		// Source-level profile data. The concrete VM records samples into this
		// neutral tree only while the editor asks for it.
		ScriptProfiler ScriptProfile;

		// Gui events waiting for the next beat, in the order the router
		// produced them.
		//
		// **In the base rather than in either VM's context, because it holds
		// nothing either VM owns** - a kind, an entity and two points. Both
		// runtimes drain it from their own `Heartbeat`, which is the same split
		// `SignalTable` uses: the ordering lives once, the calling lives twice.
		//
		// Order is the router's and is never sorted. `MouseLeave` before
		// `MouseEnter` is a rule `gui::Router` already decided, and re-deriving
		// it here would be a second answer to it.
		std::vector<gui::GuiEvent> PendingGuiEvents;

		// Host menu presses waiting for the next script barrier, in input order.
		std::vector<core::Name> PendingSettingsMenuActions;

		// Authority answers waiting for the next script barrier, in network order.
		// The client admits only ids in its bounded outbox before adding one here.
		std::vector<TeleportResult> PendingTeleportResults;
		// The next `TeleportNoticeLog` sequence this runtime has not delivered.
		// Starts at the log's end when the runtime is made.
		uint64_t TeleportNoticeCursor = 1;
		// Whether a script has been given any notice.
		bool TeleportNoticesHeard = false;
		// The notices to deliver this beat. On a client the first ones wait for a
		// handler, because a client that a failed teleport brought back is told
		// why before its scripts have started.
		//
		// @param connected Whether any teleport signal has a live handler.
		std::vector<TeleportNotice> TakeTeleportSteps(bool connected);
		// Whether `LocalPlayerArrivedFromTeleport` has fired.
		bool TeleportArrivalTaken = false;
		// The local player's join record, once, for
		// `LocalPlayerArrivedFromTeleport`. Nothing until a handler is connected
		// and the player and its record have both replicated.
		//
		// @param connected Whether the signal has a live handler.
		std::optional<TeleportJoin> TakeTeleportArrival(bool connected);
		// The next `scene::ParticleCollisionLog` sequence this runtime has not
		// delivered. Zero until the first pump, which starts at the log's end
		// so a runtime never replays collisions from before it existed.
		uint64_t ParticleCollisionCursor = 0;
		// The next `scene::SkinContactLog` sequence this runtime has not
		// delivered, started at the log's end like the collision cursor.
		uint64_t SkinContactCursor = 0;
		// The next `scene::AffordanceInteractionLog` sequence this runtime has
		// not delivered. Starts at the log's end when the runtime is made.
		uint64_t AffordanceInteractionCursor = 1;
		// The next vegetation event this runtime has not delivered. Starts at the
		// log's end when the runtime is made.
		uint64_t VegetationEventCursor = 1;
		// The next `TextChatState::Log` sequence this runtime has not
		// delivered. Starts at the log's end when the runtime is made.
		uint64_t TextChatCursor = 1;
		// The next `scene::ToolActivationState::Log` sequence this runtime has
		// not delivered. Starts at the log's end when the runtime is made.
		uint64_t ToolActivationCursor = 1;
		// The next `physics::PhysicsWorld::Reports` sequence this runtime has
		// not delivered. Starts at the stream's end when the runtime is made.
		uint64_t ContactReportCursor = 0;
		// The next `scene::AnimationEvents` sequence this runtime has not
		// delivered. The log holds one tick, so a new runtime sees at most that.
		uint64_t AnimationEventCursor = 0;
		// How far this runtime has heard the world's named input actions.
		InputActionCursor InputCursor;
		// The next `scene::CharacterChanges` sequence this runtime has not
		// delivered. Starts at the log's end when the runtime is made.
		uint64_t CharacterCursor = 1;
		// The next `gui::VideoEvents` sequence this runtime has not delivered.
		// Starts at the log's end when the runtime is made.
		uint64_t VideoEventCursor = 1;
		// The same for `scene::SoundEvents`.
		uint64_t SoundEventCursor = 1;
		// What this runtime has heard of the character state changes. The log
		// holds one tick, as the animation log does.
		scene::CharacterStateCursor StateCursor;
		// What this runtime has heard of the breaks.
		BreakNewsCursor BreakCursor;
		// What this runtime has heard of `scene::StreamingEvents`.
		scene::StreamingEventCursor StreamingCursor;
		// The next change of `scene::TakeTerrainRegionChanges` this runtime has not delivered.
		// Starts at the log's end when the runtime is made.
		uint64_t TerrainRegionCursor = 1;
		// Where the world's zero was when scripts last heard of it.
		world::WorldPoint HeardOrigin = world::WorldPointOf(Store, {});
		// What this runtime has heard of the world's tags. Starts at now when
		// the runtime is made.
		scene::TagCursor TagChangeCursor;
		// What this runtime has heard of painted surface masks.
		scene::MaskCursor MaskChangeCursor;
		// True until a world swap makes this runtime's state non-discardable.
		bool WorldSwapDiscardable = true;

		// Where execution should be reported from. Read through `Debug`.
		Debugger Breakpoints;

		// The editor `BreakpointService` speaks for, or null.
		BreakpointHost *BreakHost = nullptr;

		// What `MirrorSourcePrograms` remembered, for the beat to hand back.
		//
		// Here rather than in each VM because both beats run the same pass over
		// the same world, and a second copy of "which generation have I
		// mirrored" is a second answer to it.
		SourceMirror Mirrored;

		// Current re-entrancy depth for the stack guard. Zero when no script is
		// executing. Incremented on every entry to Run/RunInstance/Heartbeat/
		// Invoke/Surface. Mutable because Surface is const but still counts.
		mutable unsigned Depth = 0;

	  private:
		// Records `instance` as started here, answering whether it is new.
		//
		// @param instance The script instance.
		// @return `true` the first time this runtime is asked about it.
		bool RememberStarted(ecs::Entity instance);

		// The scripts this host should be running in its world right now:
		// `ClientScriptsIn` for a replica, `ScriptsIn` by role otherwise. An
		// engine default in another language is left to the companion; a
		// companion keeps only engine defaults in its own language.
		std::vector<ecs::Entity> WantedScripts();

		// What `UpdateScripts` last walked against. A repeat means nothing it
		// reads can have changed, so the walk would find what it found then.
		struct DiscoveryKey {
			uint64_t Identity = 0;
			// Every component that a script or its place carries, in one sum.
			uint64_t Scripts = 0;
			uint64_t Classes = 0;
			uint64_t Parents = 0;
			uint64_t Names = 0;
			uint64_t Projections = 0;
			uint64_t ClassRevision = 0;
			ecs::Entity LocalPlayer;
			bool Joining = false;
			bool Sharded = false;
			bool operator==(const DiscoveryKey &) const = default;
		};
		std::optional<DiscoveryKey> LastDiscovery;

		// Set by `SelectEngineDefaultsOnly`.
		bool EngineDefaultsOnly = false;

		// Set by `SetCompanion`.
		std::shared_ptr<Runtime> CompanionRuntime;

		// Made by `CharacterController`.
		std::unique_ptr<CharacterControllerBinding> ControllerBinding;

		// Which script instances this runtime has already run, by entity id.
		//
		// **The VM's own record and not a fact about the world**, which is why
		// it is here rather than a tag on the row: "has this program been given
		// to this interpreter" is a property of the interpreter, and two VMs over
		// one world would each have to answer it separately. Rule 2 asks that two
		// modules not keep two copies of one fact; nothing else keeps this one.
		//
		// Sorted by id, so a lookup is a binary search and the order never
		// depends on a hash.
		std::vector<ecs::Entity> StartedScripts;
	};

	// **`MakeRuntime` is not here, and that is the module boundary.** Opening a
	// VM means naming one, so the factory lives in `engine/scripthost/Runtime.hpp`
	// one layer above the two adapters. Nothing in this module links a VM at all.

	// Takes in everybody a teleport has sent to this world.
	//
	// **A world that is not running scripts still has to accept people.** This
	// used to happen inside the Luau runtime's own delivery pump, which meant a
	// teleport was only ever admitted by a world with a *Luau* script actually
	// executing - so a destination the studio was not playing, a world whose
	// scripts are JavaScript, or a scene furnished entirely by C++ took the
	// payload into its inbox and left it there. The player was destroyed in the
	// world they left, never built in the world they went to, and the host that
	// followed them searched every world and found nobody.
	//
	// That is what an immersive cross-world portal looks like when it goes
	// wrong: the far room draws, live, through the pane - because a picture is a
	// draw list and needs no runtime - and walking into it deletes you.
	//
	// **Here rather than in `world`, because admitting is a `scene` act.** What
	// arrives is a name and a payload; what is built is a `Player`, a character
	// and a `StringValue` of teleport data, all from *this* world's own class
	// definitions. `world` may not name any of those, and that is the rule that
	// keeps two worlds from having to agree on class versions.
	//
	// **Idempotent within a tick and safe to call beside a runtime.** It reads
	// the same delivery list the pump reads and admits only `BusKind::Teleport`;
	// the pump no longer touches those, so there is exactly one admitter however
	// many runtimes a world has.
	//
	// @param store The destination world.
	// @return How many players were admitted. Zero on nearly every tick.
	// @since v0.15
	size_t AdmitTeleports(ecs::Store &store);

	// Installs `AdmitTeleports` as a system on a world.
	//
	// **`PreSimulation`, so somebody who arrived this tick is simulated this
	// tick** rather than standing still for one - which at sixty ticks is
	// invisible and at a low tick rate is a body that appears already falling.
	//
	// **Every world, whether or not it runs scripts.** A destination is chosen
	// by a script in *another* world, so a world can be a destination without
	// containing a single line of code - which is exactly the case that was
	// broken.
	//
	// @param scheduler The world's scheduler.
	// @since v0.15
	void RegisterTeleportAdmission(ecs::Scheduler &scheduler);

	// Opens `TELEPORT_HANDOFF_CHANNEL` on a world holding `TeleportHandoffs` and
	// keeps what arrived on it this tick. Runs inside `RegisterTeleportAdmission`'s
	// system; a world without the resource is untouched.
	void CollectTeleportHandoffAnswers(ecs::Store &store);
}
