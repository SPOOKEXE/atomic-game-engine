#pragma once

// The overarching simulation: every world, and when each one ticks.
//
// A universe owns worlds. It does not own game state - a world's storage is the
// world's - and it never hands a world's store to anybody: it hands out
// identifiers, never stores.
//
// **The driver tick is a barrier and one parallel step:**
//
//     Universe::Tick(frameSeconds)
//       1. Drain the control queue   create / destroy / suspend / recover  [driver]
//       2. Build the active list     worlds owing >= 1 tick, longest first [driver]
//       3. Tick worlds               --------------------------- PARALLEL ---
//       4. Collect diagnostics                                            [driver]
//
// Only step 3 runs on more than one thread, and during it no world touches
// another world or anything the universe holds. Everything structural happens
// at the barrier, on one thread, which is why creating a world from inside a
// tick queues rather than mutating the world list underneath the batch.
//
// **Worlds keep assigned execution lanes.** Step 3 is one `Jobs::ForWorkers`
// over the active worlds. Every lane belongs to a worker pinned to one physical
// core. A world keeps its lane while that pinned worker set is unchanged;
// excess worlds share lanes and execute serially there. A world tick must never
// block because its lane may have other worlds waiting behind it.
//
// @tier L4 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/StoreFwd.hpp>
#include <engine/world/Bus.hpp>
#include <engine/world/Enums.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/PresentationBus.hpp>
#include <engine/world/SharedStores.hpp>
#include <engine/world/TickExchange.hpp>
#include <engine/world/World.hpp>

#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <thread>
#include <vector>

namespace engine::world {

	// `UniverseSettings::CatchUpShare` for a host that must keep presenting.
	//
	// A world whose tick is cheap keeps real time below 60 frames a second, and
	// one whose tick is dear cannot stretch a slow frame into a slower one.
	inline constexpr float INTERACTIVE_CATCH_UP_SHARE = 1.0f / 3.0f;

	// How a universe spends its host's workers.
	//
	// @since v0.2
	struct UniverseSettings {
		// How the worker pool is spent. See ExecutionMode - the switch changes
		// no result, only where the parallelism is taken.
		ExecutionMode Mode = ExecutionMode::WorldParallel;

		// The largest number of ticks one world may catch up in a single driver
		// tick. Beyond this the excess is dropped and counted, because a world
		// that fell far behind will not recover by trying to run a hundred
		// ticks in one frame - it will only fall further behind.
		int MaximumCatchUpTicks = 8;

		// The part of a driver tick's elapsed time that catching up may spend,
		// judged by what the last tick of every world on the same worker cost.
		// An overdue world always gets one tick; the rest are dropped when they
		// would cost more than this. Zero spends whatever the ticks take, which
		// suits a host with no frame to present. Host policy, so never saved.
		float CatchUpShare = 0.0f;

		// Estimated handover cost of one lane. Active worlds take ownership of
		// the worker pool only when overlapping them saves at least this much
		// per lane woken. A world's estimate is its previous measured tick cost
		// multiplied by ticks owed, and lanes finish no sooner than the heaviest
		// world or an even share of the total. Below the floor the driver runs the
		// batch directly and leaves the pool available to systems inside each
		// world. Joined tick-exchange stages use their own previous body cost
		// instead of charging each bookkeeping dispatch for the entire world's
		// simulation.
		//
		// `Jobs::ForWorkers` wakes only the lanes it names.
		// `engine.world.bench.barrier` puts the crossover between three and five
		// microseconds a lane: two worlds of 100k, which estimate about 13 us
		// each, tick faster on two lanes than in turn, while fifty small worlds
		// over twelve lanes, or one world of 100k beside seven of 1k, tick faster
		// on the driver. Zero forces every multi-world batch onto its assigned
		// lanes.
		//
		// @since v0.20
		float WorldParallelFloorMilliseconds = 0.004f;

		// Whether the buses live in another process.
		//
		// A supervised host holds worlds and nothing else: the MessagingService
		// topics, the MemoryStore map and the DataStore records are the
		// driver's, because two processes each holding a copy would be two
		// answers to the same key. So a federated universe collects what its
		// worlds posted, hands it up the link, and delivers back whatever the
		// driver decided - it never applies an envelope itself.
		//
		// The default is a universe that owns its buses, which is a driver, a
		// single-process server, and a client. A host says so explicitly.
		bool Federated = false;

		// Pins real time, for a run that must be byte-identical to another.
		//
		// Negative is the live clock: each world anchors to the machine's Unix
		// time when it is created, and each driver tick samples a real timer for
		// `os.clock()`. Zero or more pins every world's anchor to this Unix
		// time with a UTC offset of zero, and `os.clock()` reads the sum of the
		// frame seconds the driver was handed, so two runs given the same
		// frames agree. `just determinism` pins it.
		double WallClockEpoch = -1.0;

		// How many bus operations one world may issue per tick.
		//
		// A world in a loop would otherwise fill the barrier with its own
		// traffic and starve every other world in the universe. Roblox has
		// request budgets because they turned out to be necessary; there is no
		// reason to rediscover that.
		uint32_t BusBudgetPerTick = 64;

		// How many channel deliveries one world may have queued for it in one
		// barrier, before the senders are told `BusStatus::Overflow`.
		//
		// **The bound on the queue between two worlds, and it needs one.**
		// `BusBudgetPerTick` bounds what a *sender* emits; nothing bounded what a
		// *destination* accumulates, so a thousand worlds each spending their
		// allowance on one victim queued sixty-four thousand payloads into one
		// inbox in one barrier. That is a memory leak with extra steps, and the
		// version of it that silently discards the tail is worse - a game that
		// works until the day it is busy.
		//
		// Four times the default budget, so four worlds may each spend their whole
		// allowance on one destination before the fifth is refused. Past that the
		// destination is the bottleneck and the sender is the only one that can do
		// anything about it, which is why it is told rather than absorbed.
		//
		// Channel deliveries only. A reply is bounded by the sender's own budget -
		// one per request - a publish needs the destination to have subscribed,
		// and a teleport moves a player, which nothing can do in a loop.
		//
		// @since v0.17
		uint32_t ChannelQueueLimit = 256;

		// How many channels one world may hold open, before an open is answered
		// `BusStatus::TooManyChannels`.
		//
		// **The bound on the channel *table*, where `ChannelQueueLimit` bounds
		// the queue.** A channel costs one bus operation to open and one entry in
		// the router's table for ever after, and `BusBudgetPerTick` bounds the
		// rate rather than the total: a world opening a distinct channel every
		// tick for an hour leaves two hundred thousand live entries that every
		// snapshot then carries. Nothing in the engine does that today because a
		// channel name is written in a script, and the first game that names
		// channels from data - one per player, one per match - is the one that
		// would.
		//
		// **256, and it is `ChannelQueueLimit`'s number on purpose rather than by
		// coincidence.** The honest range is wide: a channel is either a
		// subsystem, of which a world has a handful, or a conversation, of which
		// it has one per player. The upper reading is what has to fit, so the cap
		// is set where a world stops being able to *hear* from what it has
		// opened - past 256 channels a world could not take one delivery on each
		// in a single barrier, because 256 is exactly what its inbox accepts.
		// Below that the two bounds agree; above it, opening another channel buys
		// a name and no more traffic.
		//
		// A setting rather than a constant for `ChannelQueueLimit`'s reason: the
		// number is defensible and not derivable, so the deployment that finds it
		// wrong should be able to say so without a rebuild.
		//
		// @since v0.17
		uint32_t ChannelsPerWorld = 256;
	};

	// One delivery for a world that lives in another process.
	//
	// Carries the host as well as the world, because the driver's directory is
	// the only thing that knows which host holds which world and the link does
	// not - a host is told about its own worlds and nothing else.
	//
	// @since v0.2
	struct RemoteDelivery {
		// The host holding the destination.
		core::Name Host;

		// The world the delivery is for.
		core::Name World;

		// What arrived for it.
		Delivery Message;
	};

	// Diagnostics for one driver tick.
	//
	// @since v0.2
	struct UniverseStatistics {
		// Worlds that ran at least one tick in the most recent driver tick.
		size_t ActiveWorlds = 0;

		// Worlds currently suspended - not ticking, and expected back.
		size_t Suspended = 0;

		// Worlds held by a supervised host rather than by this process.
		size_t Remote = 0;

		// Worlds currently quarantined by a soft fault. Distinct from
		// Suspended: one is a decision and the other is a symptom, and a count
		// that climbs here is the crash loop the cap exists to bound.
		size_t Faulted = 0;

		// Wall milliseconds the most recent driver tick took, end to end.
		float LastTickMilliseconds = 0.0f;

		// Every world's `WorldStatistics::Ticks` summed: the ticks each world
		// has run since it was created, read at the most recent driver tick.
		// A running total rather than a per-tick count, so a rate is the
		// difference between two readings of one set of worlds.
		uint64_t SimulationTicks = 0;

		// Bus operations applied at the most recent barrier.
		uint64_t BusOperations = 0;

		// Deliveries handed to worlds at the most recent barrier.
		uint64_t Deliveries = 0;
	};

	// One request to prepare a world's frame-rate presentation data.
	//
	// The request is a value so a host can gather several visible worlds, leave
	// every store, and then dispatch them together. No store reference or pointer
	// crosses the lane boundary.
	//
	// @since v0.17
	struct Presentation {
		// Which world to prepare. An id rather than a store, which is what lets
		// this cross the lane boundary as a value.
		WorldId World;

		// How long the presented frame is, in seconds.
		float FrameSeconds = 0.0f;

		// Where between the last two simulation ticks this frame falls, 0 to 1.
		// What interpolation reads, so a world simulated at a fixed rate can be
		// drawn at any rate.
		float Alpha = 0.0f;
	};

	// Owns worlds and drives them.
	//
	// @since v0.2
	class Universe {
	  public:
		// Creates an empty universe bound to the calling thread.
		//
		// That thread is the driver: the only one allowed to create, destroy or
		// enter a world.
		//
		// @param settings How this universe spends its workers.
		explicit Universe(const UniverseSettings &settings = {});

		// Destroys every world.
		~Universe();

		// A universe owns worlds and is never copied.
		Universe(const Universe &) = delete;

		// A universe owns worlds and is never copy-assigned.
		Universe &operator=(const Universe &) = delete;

		// Creates a world, or returns the one already holding that name.
		//
		// Applied immediately when called from the driver thread outside a
		// tick, and queued to the next barrier when called from inside one -
		// because a world list that grew underneath a running batch would move
		// the very worlds the batch is iterating.
		//
		// @param settings What the world is created with.
		// @param status   Set to why, when the handle comes back invalid.
		// @return The world's handle, or an invalid handle.
		WorldId Create(const WorldSettings &settings, WorldStatus *status = nullptr);

		// Takes over a world that was built outside any universe.
		//
		// **For content too large to build on the driver thread.** A worker
		// constructs a `World` of its own, fills its storage, and hands it over
		// whole, so the driver neither waits for the build nor copies the
		// result. The worker must be finished with it. The world gets the
		// handle and the name given here, whatever it was built with.
		//
		// Refused while a tick is in flight: unlike `Create`, there is an
		// answer the caller needs, and it can try again after the barrier.
		//
		// @param world  Moved from on success only.
		// @param name   What the universe calls it.
		// @param status Set to why, when the handle comes back invalid.
		// @return The world's handle, or an invalid handle.
		// @since v0.28
		WorldId Install(std::unique_ptr<World> &&world, core::Name name, WorldStatus *status = nullptr);

		// Registers a world held by a supervised host.
		//
		// The driver keeps a record of it - a name, a state of `Remote`, and
		// the host holding it - so that everything a world is addressed *by*
		// keeps working: a topic it subscribed to, a teleport sent to it, a
		// reply owed to it. What the driver does not have is its storage, so
		// the world is never ticked here and its store is never read.
		//
		// This is what lets one barrier hold local and remote worlds together.
		// Without it the driver would need a second routing path, and two
		// routing paths agree until the day one of them does not.
		//
		// @param settings What the world was created with, in its host.
		// @param host     The host holding it.
		// @param status   Set to why, when the handle comes back invalid.
		// @return The world's handle, or an invalid handle.
		WorldId CreateRemote(const WorldSettings &settings, core::Name host, WorldStatus *status = nullptr);

		// The host holding a world.
		//
		// @param id The world to ask about.
		// @return The host's name, or an invalid Name for a local or unknown
		//         world.
		core::Name HostOf(WorldId id) const;

		// Whether a world lives in another process.
		//
		// @param id The world to ask about.
		// @return `true` when it is held by a host.
		bool IsRemote(WorldId id) const;

		// Records that another host holds a remote world now.
		//
		// The world keeps its handle, its subscriptions and its name, so nothing
		// that addresses it has to learn it moved. Refused while ticking, because
		// the barrier in progress has already decided which host to send to.
		//
		// @param id   A remote world.
		// @param host The host that holds it from now on.
		// @return `Busy` while ticking, `NoSuchWorld` for a world held here.
		WorldStatus MoveRemote(WorldId id, core::Name host);

		// Destroys a world and everything in it.
		//
		// Queued to the barrier when called from inside a tick.
		//
		// @param id The world to destroy.
		// @return Whether it was destroyed or queued for destruction.
		WorldStatus Destroy(WorldId id);

		// The world registered under a name.
		//
		// The lookup everything crossing a boundary uses, because a name is
		// what crosses and an index is not.
		//
		// @param name The world's stable name.
		// @return The handle, or an invalid handle.
		WorldId Find(core::Name name) const;

		// The number of worlds this universe holds.
		//
		// @return The world count, including suspended and faulted ones.
		size_t Count() const;

		// The number of worlds in one state.
		//
		// **Exists because `Count` answers the wrong question for a lifecycle
		// decision.** `world::DecideLifecycle` refuses to suspend the last
		// world, and a host feeding that refusal a total - which includes the
		// worlds already suspended - suspends a whole universe one world at a
		// time, each of them the last only after the rest had gone. Counting
		// what is still `Active` is the fact that refusal is about, and it lives
		// here so both hosts cannot answer it differently.
		//
		// @param state The state to count.
		// @return How many worlds are in it.
		// @since v0.13
		size_t CountInState(WorldState state) const;

		// Every world's handle, in creation order.
		//
		// @return The handles, copied.
		std::vector<WorldId> Worlds() const;

		// Every world's handle, without building a vector to hold them.
		//
		// **The same answer as `Worlds`, for the callers that only walk it.**
		// `Worlds` returns by value, so a panel or a content pump that iterates
		// it once a frame pays a heap allocation a frame for a list it discards
		// - and the editor's draw path calls it several times over between the
		// explorer, the worlds panel, the statistics rows and the content pump.
		//
		// Creating or destroying a world inside the body is not supported: the
		// registry is walked in place, exactly as `Worlds` walks it.
		//
		// @param body Called once per live world, in creation order.
		void EachWorld(const std::function<void(WorldId)> &body) const;

		// What a world is called.
		//
		// @param id The world to ask about.
		// @return The name, or an invalid Name for an unknown world.
		core::Name NameOf(WorldId id) const;

		// What a world was configured with.
		//
		// **A copy, and `Reconfigure` below is the way back.** This exists
		// because a save file has to write what a world actually is:
		// `game::WriteGame` wrote the defaults for every world before it, so a
		// scene authored at 30Hz saved as 60 and nothing said so.
		//
		// It said there was no setter until v0.17, on the grounds that changing
		// a rate underneath a running simulation is a different operation with
		// different answers about the ticks already in flight. That reasoning
		// survives in what `Reconfigure` will not do - it will not rename a
		// world, and it does not rebuild the timestep - rather than in refusing
		// the whole thing.
		//
		// @param id The world to ask about.
		// @return The settings, or a default-constructed set for an unknown
		//         world.
		WorldSettings SettingsOf(WorldId id) const;

		// Re-applies a world's settings, keeping its name.
		//
		// **The setter the paragraph above used to say did not exist.** The
		// argument it made still holds for what this refuses: a *name* is what
		// the registry is keyed on and what crosses every boundary, so renaming
		// is a different operation and this ignores `settings.Name`. What it no
		// longer refuses is the rates, and the reason is that they turned out to
		// be the numbers somebody most needs to change and had no way to: the
		// three tick rates reach a `.agame` file and a server command line, and
		// until v0.17 they reached no editor at all - so a world of a hundred
		// thousand bodies could be made affordable everywhere except in the
		// program somebody builds it in.
		//
		// **Applied at once rather than queued to the barrier.** `Create` and
		// `Destroy` queue because they move the world list underneath a running
		// batch; this writes one world's own settings and moves nothing, which
		// is the same ground `SetRenderingProfile` stands on. `World::Owed`
		// re-reads the rate every frame, so a change is in force on the next
		// frame with the accumulator intact.
		//
		// **`PhysicsTickRate` is stored and not pushed.** This module is at L4
		// and `physics` at L8, so a caller that changes it must also call
		// `physics::SetPhysicsTickRate` on the world's store - `World::
		// Reconfigure` carries the whole of that argument.
		//
		// @param id       The world to re-configure.
		// @param settings What to become. `Name` is ignored.
		// @return `Ok`, or `NoSuchWorld`.
		WorldStatus Reconfigure(WorldId id, const WorldSettings &settings);

		// Renames a local world in place while routing is quiescent. Existing
		// entities and name-independent subscriptions retain their identities.
		// The caller must stop external activity and update references to the old
		// name. A world state alone does not say whether a host will tick again.
		//
		// @param id The world to rename.
		// @param name Its new nonempty, unique name.
		// @return Busy if traffic, endpoints, remote worlds or exchange are active.
		WorldStatus Rename(WorldId id, core::Name name);

		// As above, retiring exactly these locally owned presentation endpoints as
		// part of the rename. Any other endpoint or queued presentation is Busy.
		//
		// @param id The world to rename.
		// @param name Its new nonempty, unique name.
		// @param retiring Exact endpoint receipts the caller owns and will forget.
		// @return The rename status.
		WorldStatus Rename(WorldId id, core::Name name, std::span<const PresentationAddress> retiring);

		// Whether a world has ticked past its replication clock since this was
		// last asked, clearing the answer.
		//
		// The host calls it once per frame per world it publishes; `World::
		// TakeReplicationTick` carries what the answer means and why asking is
		// what clears it. A remote or unknown world answers `false`, because
		// this process is not the one that would publish it.
		//
		// @param id The world to ask about.
		// @return `true` when the world should publish now.
		bool TakeReplicationTick(WorldId id);

		// Selects one universe-owned rendering profile for a world.
		//
		// The name is stored with the world and resolved by a client. An invalid
		// name deliberately selects no authored profile, which lets the renderer
		// use its built-in fallback.
		//
		// @param id      The world whose presentation changes.
		// @param profile The stable profile name.
		// @return `NoSuchWorld`, or `Ok`.
		WorldStatus SetRenderingProfile(WorldId id, core::Name profile);

		// What state a world is in.
		//
		// @param id The world to ask about.
		// @return The state, or Suspended for an unknown world.
		WorldState StateOf(WorldId id) const;

		// How far a world's next frame sits between its last two ticks.
		//
		// @param id The world to ask about.
		// @return The interpolation position, or zero for an unknown world.
		float AlphaOf(WorldId id) const;

		// One world's diagnostics.
		//
		// @param id The world to ask about.
		// @return The statistics, or an empty record for an unknown world.
		WorldStatistics StatisticsOf(WorldId id) const;

		// Frame seconds until the next `Tick` would run a world: the least
		// `World::SecondsUntilTick` across the worlds held here, idle ones at
		// their idle rate. Zero when one is owed now; infinity when none would
		// tick. A loop that calls `Tick` sleeps until then instead of polling.
		// It counts the frame time `Tick` accumulates, so the deadline is this
		// long after the moment the last `frameSeconds` was measured, not
		// after the tick returned.
		//
		// @return Seconds, zero or more.
		// @since v0.26
		double SecondsUntilNextTick() const;

		// Moves a world between Active, Idle and Suspended.
		//
		// Queued to the barrier when called from inside a tick.
		//
		// @param id    The world to move.
		// @param state The state to move it to.
		// @return Whether it was applied or queued.
		WorldStatus SetState(WorldId id, WorldState state);

		// Appends a local observer for requested state transitions after tick workers have joined.
		// The borrowed store is bound to the driver thread, as with Enter. Observers
		// cannot re-enter or retain it; structural requests wait for the next barrier.
		// Up to sixteen observers
		// coexist; callbacks remain local and never enter snapshots or messages.
		bool OnState(std::function<void(WorldId, ecs::Store &, WorldState)> observer);

		// Clears a world's fault so it ticks again.
		//
		// @param id The world to recover.
		// @return `NoSuchWorld`, or `Ok` even when the world is being held down
		//         for faulting too often - the caller reads `StateOf` to see.
		WorldStatus Recover(WorldId id);

		// Runs one driver tick: the barrier, then the worlds.
		//
		// @param frameSeconds Wall seconds since the previous driver tick.
		// @tick
		void Tick(float frameSeconds);

		// `Tick`, with the real timer sample handed in rather than read. What a
		// replay uses, so every world sees the `os.clock()` value it saw live.
		//
		// @param frameSeconds Wall seconds since the previous driver tick.
		// @param clockSeconds The timer sample this tick's worlds read.
		// @tick
		void Tick(float frameSeconds, double clockSeconds);

		// The timer sample the latest driver tick handed its worlds. What a
		// recording keeps per barrier.
		double ClockSample() const {
			return LastClockSample;
		}

		// Whether a driver tick or paused manual tick is currently running.
		// Control adapters use this to refuse work that cannot reach a new
		// boundary without running host validation inside a world tick.
		bool TickInFlight() const {
			return Ticking;
		}

		// Runs one normal same-universe barrier, then advances one suspended local
		// world by one completed simulation tick.
		//
		// This is the control-plane counterpart to `Tick`: a paused episode must
		// not depend on a frame-duration accumulator to reach its next boundary.
		// It deliberately leaves the world suspended afterwards. The barrier still
		// applies traffic for every world in this universe, so bus effects remain
		// causal and its diagnostics describe the actual boundary.
		//
		// `boundary` runs after controls have drained and the target has been
		// revalidated as suspended, immediately before its tick. It is for
		// infallible host commits that must not leak when that barrier removed or
		// resumed the target.
		//
		// @param id The paused local world to advance.
		// @param boundary An optional infallible commit at the tick boundary.
		// @return `Ok`, `NoSuchWorld`, or `WrongThread` when it is not suspended.
		WorldStatus StepPaused(WorldId id, const std::function<void()> &boundary = {});

		// Runs one world's presentation phase on its stable execution lane.
		//
		// Separate from Tick because a client renders one world while the rest
		// keep simulating, and because presentation advances at the frame rate
		// rather than the tick rate.
		//
		// In WorldParallel mode the call blocks while the world's pinned worker
		// runs PreRender. SceneParallel mode and unavailable affinity use the
		// driver-thread fallback, preserving the same result with different
		// placement.
		//
		// @param id           The world to present.
		// @param frameSeconds Wall seconds the frame took.
		// @param alpha        Interpolation position between the last two ticks.
		// @return Whether the world exists.
		WorldStatus Present(WorldId id, float frameSeconds, float alpha);

		// Runs several worlds' presentation phases on their stable lanes.
		//
		// A client or editor should submit exactly the worlds demanded by visible
		// viewports and cross-world captures. Distinct lanes run concurrently;
		// worlds sharing a lane remain serial. The call joins before returning, so
		// copied draw packets can be collected immediately and no work crosses a
		// frame boundary.
		//
		// Unknown and remote worlds are ignored. Repeated world ids are refused by
		// omission after the first request because one PreRender pass is one frame
		// of derived world state.
		//
		// @param requests Value-only presentation requests.
		// @param collect Called on each world's presentation lane after PreRender.
		//                It must copy only that world's data and must not call
		//                back into the universe.
		// @return The number of local worlds presented.
		// @tick
		size_t PresentMany(
			std::span<const Presentation> requests,
			const std::function<void(WorldId, ecs::Store &)> &collect = {}
		);

		// Runs `body` against a world's storage, on the driver thread.
		//
		// **The only way to reach a store, and deliberately a scoped one.** A
		// long-lived `Store &` is what makes thread-per-world and
		// process-per-world different designs; a reference that exists for the
		// length of a call does not. When a world lives in another process this
		// becomes a request, and nothing above this line changes.
		//
		// Aborts if called while a tick batch is in flight, because the world
		// may be mid-tick on a worker and the affinity check would be the only
		// thing standing between that and a data race.
		//
		// @param id   The world to enter.
		// @param body Called as `body(Store &, Scheduler &)`.
		// @return Whether the world exists.
		WorldStatus Enter(WorldId id, const std::function<void(ecs::Store &, ecs::Scheduler &)> &body);

		// Runs `body` against a world's storage, without the scheduler.
		//
		// The same door as the overload above - there is deliberately no
		// read-only variant. `Store::Each` is not const, because iterating
		// caches a query plan, so a `const Store &` could not be iterated and a
		// view that cannot be walked is not a view. A caller that only reads
		// takes this overload and reads.
		//
		// @param id   The world to enter.
		// @param body Called as `body(Store &)`.
		// @return Whether the world exists.
		WorldStatus Enter(WorldId id, const std::function<void(ecs::Store &)> &body);

		// Reports whether the driver is inside an Enter callback for this universe.
		//
		// @return True until the outermost Enter callback returns or throws.
		bool IsEntering() const;

		// Diagnostics for the most recent driver tick.
		//
		// @return The statistics, copied.
		UniverseStatistics Statistics() const {
			return Stats;
		}

		// How this universe spends its workers.
		//
		// @return The settings.
		const UniverseSettings &Settings() const {
			return Settings_;
		}

		// Changes the execution mode.
		//
		// A tuning knob rather than a semantic: the switch changes where
		// parallelism is taken and not what is computed.
		//
		// @param mode The mode to run in.
		void SetMode(ExecutionMode mode);

		// Changes how many overdue ticks one world may run at once.
		//
		// Like `SetMode`, this is universe tuning and may be changed between
		// driver ticks. Values below one are clamped to one so an overdue world
		// can always make progress.
		//
		// @param ticks The new catch-up limit.
		void SetMaximumCatchUpTicks(int ticks);

		// Changes the per-lane cost floor for dispatching a multi-world batch.
		//
		// @param milliseconds Non-negative wall milliseconds. Zero always dispatches.
		void SetWorldParallelFloorMilliseconds(float milliseconds);

		// Changes how many bus operations one world may issue per tick.
		//
		// Applied when the router refreshes each world's budget at the next
		// barrier. Zero deliberately disables bus operations.
		//
		// @param budget The new per-world budget.
		void SetBusBudgetPerTick(uint32_t budget);

		// Changes how many channel deliveries one world may have queued per
		// barrier.
		//
		// The router reads the settings at every barrier, so the new bound
		// applies from the next one. Zero refuses every channel delivery,
		// which is the same deliberate reading `SetBusBudgetPerTick` gives
		// zero.
		//
		// @param limit The new per-destination queue bound.
		// @since v0.17
		void SetChannelQueueLimit(uint32_t limit);

		// Changes how many channels one world may hold open.
		//
		// Applies to *opens* from the next barrier; channels already held stay
		// held, because closing one on the world's behalf is the refusal
		// `world/AGENTS.md` argues against.
		//
		// @param channels The new per-world channel table bound.
		// @since v0.17
		void SetChannelsPerWorld(uint32_t channels);

		// The number of worlds subscribed to a topic.
		//
		// A diagnostic rather than a routing primitive: nothing needs this to
		// deliver a message, and a world asking who is listening would be a
		// world learning about other worlds.
		//
		// @param topic The topic to count.
		// @return The subscriber count.
		size_t SubscriberCount(core::Name topic) const;

		// Reads a bus value directly, on the driver thread.
		//
		// The escape hatch: for persistence, an
		// admin console, a stats scrape - consumers genuinely outside the
		// simulation. **A system may never call this.** Anything read through
		// it is non-replayable by definition, so nothing the simulation depends
		// on may live behind it.
		//
		// @param bus   The bus to read.
		// @param key   The key to read.
		// @param value Filled with the value when one is present.
		// @return `Ok`, or `NotFound`.
		BusStatus Peek(BusKind bus, core::Name key, std::vector<std::byte> *value) const;

		// Copies every value in a shared store, sorted by key text.
		//
		// MemoryStore queues are operational traffic and are deliberately absent.
		// This view is for persistence and administration, not for consuming a
		// queue on a world's behalf.
		std::vector<SharedStoreEntry> SharedStoreEntries(BusKind store) const;

		// Creates or replaces one value from outside the simulation.
		//
		// A DataStore edit advances the record version exactly as a bus write does.
		BusStatus SetSharedStoreValue(BusKind store, core::Name key, std::span<const std::byte> value);

		// Removes one value from outside the simulation.
		BusStatus RemoveSharedStoreValue(BusKind store, core::Name key);

		// Replaces a shared key/value store from a validated persistence image.
		//
		// The replacement is all-or-nothing. Every row must name `store`, every
		// key must be valid, keys must be unique, and DataStore versions must be
		// non-zero. A refusal leaves the current table untouched.
		BusStatus ReplaceSharedStoreEntries(BusKind store, std::span<const SharedStoreEntry> entries);

		// --- snapshots and replay ------------------------------------------

		// Writes every world, every bus, and the settings behind them.
		//
		// Worlds are recorded by **name**, and so are bus subscribers and keys,
		// so a universe written by one process restores into another that
		// numbered its worlds differently. That is what a crash restart and a
		// recording replayed by a later build both need.
		//
		// @param writer The writer to append to.
		// @return `false` when a world holds a component with no serialisation.
		bool Save(core::ByteWriter &writer) const;

		// Writes the same for comparing two runs, never for loading.
		//
		// @param writer  The writer to append to.
		// @param leftOut Gains the name of each component some world holds that
		//                has no serialisation, whose values are left out.
		// @return `false` when the universe cannot be read now.
		// @sa ecs::Store::SaveForComparison
		bool SaveForComparison(core::ByteWriter &writer, std::vector<core::Name> &leftOut) const;

		// Replaces everything with a saved universe.
		//
		// On any failure the universe is left **empty** rather than half
		// restored, for the same reason a store is: a universe that is partly
		// one snapshot and partly another looks like it works.
		//
		// @param reader The reader to consume.
		// @return `false` on a corrupt, truncated or wrong-version snapshot.
		bool Load(core::ByteReader &reader);

		// Writes one world this process holds, with its settings and its clock.
		//
		// What a host sends its driver so the world can be brought back somewhere
		// else. The buses are not in it: the driver owns them, and they outlive
		// the host.
		//
		// @param id     The world to write.
		// @param writer The writer to append to.
		// @return `false` while ticking, for a world held elsewhere, or when it
		//         holds a component with no serialisation.
		bool SaveWorld(WorldId id, core::ByteWriter &writer) const;

		// Brings back a world `SaveWorld` wrote, beside the ones already here.
		//
		// The world comes back without systems, as `Load` leaves one.
		//
		// @param reader   The reader to consume.
		// @param expected The name it must carry. Free in this universe.
		// @return The world's handle, or an invalid handle with nothing added.
		WorldId LoadWorld(core::ByteReader &reader, core::Name expected);

		// Saves and loads a replacement while witnessing source mutations.
		// The source must outlive the candidate until transfer or discard.
		// @param live Universe whose unaffected worlds will be retained.
		// @param affected Stable name of the world being replaced.
		// @param byteLimit Maximum snapshot size in bytes.
		// @param affectedStore Optional snapshot bytes of the affected store, if present.
		// @return False if the snapshot or its world layout cannot be staged.
		bool StageReplacement(
			const Universe &live,
			core::Name affected,
			size_t byteLimit,
			std::vector<std::byte> *affectedStore = nullptr
		);

		// Reports whether this candidate will retain the live world at `id`.
		// @param id Candidate world slot.
		// @return True if its original world is reserved for commit.
		bool IsRetained(WorldId id) const;

		// Returns the identity the retained world's store will have after commit.
		// @param id Candidate world slot.
		// @return Original store identity, or zero for a non-retained world.
		uint64_t ProjectedStoreIdentity(WorldId id) const;
		// Reports the current incarnation of a world's store without exposing it.
		// @param id World slot to inspect.
		// @return Store identity, or zero when the world is absent.
		uint64_t StoreIdentityOf(WorldId id) const noexcept;

		// Transfers reserved live worlds into this candidate without allocation.
		// This must immediately precede `live.ReplaceWith(*this)` on success.
		// @param live Universe originally passed to LoadReplacement.
		// @return False without transferring anything if a reservation is stale.
		bool CommitRetainedWorlds(Universe &live) noexcept;
		// Checks a retention plan without modifying either universe.
		// @param live Universe originally passed to LoadReplacement.
		// @return True if every reservation still names the original store.
		bool CanCommitRetainedWorlds(const Universe &live) const noexcept;

		// Checks whether a candidate can be swapped at the current safe point.
		// @param candidate Fully prepared replacement universe.
		// @param transferRetained True when reserved live worlds will be transferred first.
		// @return False if either universe or the transfer plan is not ready.
		bool CanReplaceWith(const Universe &candidate, bool transferRetained = false) const noexcept;

		// Replaces this universe's state with a fully loaded candidate.
		//
		// `Load` clears its target on a malformed stream. A checkpoint host loads
		// and rehydrates a scratch universe first, then commits it through this
		// door so a refusal cannot destroy the live episode.
		//
		// Both universes must be idle and owned by the calling driver thread.
		void ReplaceWith(Universe &candidate);

		// Installs what is told about a teleport no world answers to.
		//
		// Called at the barrier before any of its traffic is applied, once for
		// each distinct destination name, in name order. The registry may grow
		// here: a world created under that name receives the teleport at this same
		// barrier, and otherwise the sender is told `NoSuchWorld`. Never called in
		// a federated universe, which applies no traffic of its own.
		//
		// @param handler What to call, or an empty function to stop.
		void SetAbsentDestinationHandler(std::function<void(core::Name)> handler);

		// The bus traffic applied at the most recent barrier.
		//
		// This is what a recording records. Stamped with `From` and ordered
		// exactly as it was applied, so replaying it reproduces the barrier
		// rather than approximating it.
		//
		// @return A view valid until the next Tick.
		std::span<const Envelope> LastTraffic() const;

		// Uses `traffic` for the next barrier instead of the worlds' outboxes.
		//
		// The replay path. A world's own outbox is discarded for that barrier -
		// a replayed world re-derives the same requests, and applying both the
		// recorded and the re-derived copy would double every operation.
		//
		// @param traffic The recorded envelopes, in the order they were applied.
		void InjectTraffic(std::vector<Envelope> traffic);

		// Queues one delivery for a world's next barrier.
		//
		// What a federated universe does with what its driver sends back. Not
		// for a system: a world posts through `Postbox` and receives through
		// its inbox, and a caller reaching in here is the driver's side of a
		// link rather than anything inside the simulation.
		//
		// @param world    The world to deliver to.
		// @param delivery What arrived for it.
		// @return `false` for an unknown world or the staged message/byte bound.
		bool Deliver(core::Name world, const Delivery &delivery);

		// Hands the driver what a host's worlds posted.
		//
		// Applied at the next barrier alongside what local worlds posted, in
		// the same `(From, Sequence)` order, so a universe split across
		// processes routes identically to one that is not.
		//
		// **An envelope whose sender is not one of that host's worlds is
		// dropped.** This is `Envelope::From` being stamped rather than trusted,
		// carried across a process boundary: a host that could claim to be a
		// world it does not hold could read that world's replies and publish in
		// its name.
		//
		// @param host    The host that sent them.
		// @param traffic The envelopes it collected.
		// @return The number accepted. Anything less means some were refused.
		size_t IngestTraffic(core::Name host, std::span<const Envelope> traffic);

		// What the last barrier decided for worlds that live elsewhere.
		//
		// The driver hands these to the hosts holding them. Accumulated rather
		// than replaced, so a driver that services its links less often than it
		// ticks does not lose deliveries - it is the caller's job to take them.
		//
		// @return The pending deliveries, in barrier order.
		std::span<const RemoteDelivery> Outbound() const;

		// Takes the pending remote deliveries, leaving none.
		//
		// @return The deliveries, in barrier order.
		std::vector<RemoteDelivery> TakeOutbound();

		// The snapshot format this build writes; versions 6 and 7 remain readable.
		static constexpr uint32_t SNAPSHOT_VERSION = 8;

		// Reports whether the caller is the driver thread.
		//
		// @return `true` when structural operations are allowed.
		// @threadsafe
		bool IsOnDriverThread() const;

		// Copies presentation state into an isolated replacement candidate and
		// retires endpoints belonging to the world being replaced.
		// @param source The live universe whose presentation state is copied.
		// @param affected Stable name of the world being replaced or created.
		// @return Whether both universes are at a safe point and queued traffic
		//         outside the target can be proven not to reference it.
		bool PreparePresentationReplacement(const Universe &source, core::Name affected);

		// Configures a host-assigned presentation session outside tick batches.
		bool ConfigurePresentation(uint64_t session, const PresentationLimits &limits = {});
		// Opens a named presentation endpoint for a local world.
		PresentationOpen OpenPresentation(WorldId world, core::Name channel);
		// Returns a locally admitted presentation endpoint receipt.
		PresentationAddress LookupPresentation(WorldId world, std::string_view channel) const;
		// Returns this host's complete local presentation directory.
		PresentationDirectory LocalPresentationDirectory() const;
		// Returns presentation routes available to one local consumer.
		PresentationDirectory PresentationRoutesFor(core::Name consumer) const;
		// Applies authenticated presentation routes supplied by the driver.
		PresentationStatus AcceptPresentationRoutesFromDriver(const PresentationDirectory &directory);
		// Withdraws a retired remote host and its queued presentation traffic.
		void RetirePresentationHost(core::Name host);
		// Withdraws a remote host whose name is never used again.
		void ForgetPresentationHost(core::Name host);
		// Applies a newer complete presentation directory from a remote host.
		PresentationStatus
		ApplyPresentationDirectory(core::Name host, const PresentationDirectory &directory);
		// Registers one trusted remote presentation endpoint.
		PresentationStatus RegisterRemotePresentation(core::Name host, const PresentationAddress &address);
		// Closes a locally opened presentation endpoint.
		PresentationStatus ClosePresentation(const PresentationAddress &address);
		// Routes a local world's presentation payload through its endpoint receipts.
		// A present worldReferences list must name every world in the payload.
		// Omit it when payload dependencies are unknown.
		PresentationStatus SendPresentation(
			WorldId source,
			const PresentationAddress &from,
			const PresentationAddress &to,
			uint64_t correlation,
			std::span<const std::byte> payload,
			PresentationPriority priority = PresentationPriority::Routine,
			std::optional<std::span<const std::string_view>> worldReferences = std::nullopt
		);
		// Admits presentation traffic from an authenticated remote host.
		PresentationStatus IngestPresentation(core::Name host, const PresentationMessage &message);
		// For a host receiving verified traffic on its trusted driver link.
		PresentationStatus AcceptPresentationFromDriver(const PresentationMessage &message);
		// Transfers all inbound presentation messages for an endpoint.
		std::vector<PresentationMessage> TakePresentation(const PresentationAddress &address);
		// Transfers presentation messages queued for remote hosts.
		std::vector<PresentationOutbound> TakePresentationOutbound();
		// Returns retained presentation queue bytes and message count.
		PresentationQueueSize PresentationQueueUsage() const;
		// Returns cumulative presentation ownership-transfer counts.
		PresentationTraffic PresentationTrafficCounts() const;

		// Host-owned phase handshake. Begin charges fixed frame time once and returns
		// the number of local catch-up rounds. Every round joins Input, collects
		// requests, serves destinations, applies a complete reply set, then resumes
		// Simulation. Empty local rounds are legal when another host owes more.
		bool HasTickExchangeEndpoints() const;
		// Opens a joined exchange frame and returns local catch-up rounds.
		int BeginTickExchangeFrame(float frameSeconds, std::optional<double> clockSeconds = std::nullopt);
		// Begins the input phase for the next joined exchange round.
		bool BeginTickExchangeRound();
		// Collects locally produced requests for the open exchange round.
		bool CollectTickExchangeRequests(std::vector<TickExchangeRequest> &requests);
		// Serves requests on their destination lanes and appends replies.
		bool ServeTickExchangeRequests(
			std::span<const TickExchangeRequest> requests, std::vector<TickExchangeReply> &replies
		);
		// Applies a complete reply set on each source lane.
		bool ApplyTickExchangeReplies(std::span<const TickExchangeReply> replies);
		// Runs Simulation, then joins worlds before their Physics phase.
		bool AdvanceTickExchangeRoundToPhysics();
		// Collects one world's opaque fixed-step barrier payload.
		using FixedStepBarrierCollect = std::function<void(WorldId, ecs::Store &, std::vector<std::byte> &)>;
		// Applies one resolved fixed-step barrier payload to its owner.
		using FixedStepBarrierApply = std::function<bool(WorldId, ecs::Store &, std::span<const std::byte>)>;
		// Collects payloads after Simulation and before the joined Physics phase.
		bool CollectFixedStepBarrier(
			FixedStepBarrierCollect collect, std::vector<FixedStepBarrierRecord> &records
		);
		// Applies resolved barrier payloads before the joined Physics phase.
		bool
		ApplyFixedStepBarrier(FixedStepBarrierApply apply, std::span<const FixedStepBarrierRecord> records);
		// Completes the current round and restores simulation phase.
		bool FinishTickExchangeRound();
		// Closes a completed exchange frame.
		bool EndTickExchangeFrame();
		// Cancels an incomplete frame and restores normal ticking.
		void CancelTickExchangeFrame();
		// Reports whether a host-owned exchange frame is open.
		bool TickExchangeFrameOpen() const;

	  private:
		enum class ExchangeWork : uint8_t {
			Input,
			Collect,
			Serve,
			Apply,
			Simulation,
			Commit,
			BarrierCollect,
			BarrierApply,
			Cancel,
			Count
		};
		bool ExchangeUsesWorkers(ExchangeWork work) const;
		void DispatchExchangeWorlds(ExchangeWork work, const std::function<void(size_t)> &body);
		// Puts what each active world recorded on its worker into this frame's graph,
		// under one bar named `batch`. Call after the join.
		void SpliceWorkerTraces(std::string_view batch, std::span<const float> milliseconds);
		// A costly simulation stage must not send cheap exchange bookkeeping to
		// the pool. Retain joined body cost separately for each dispatch stage.
		std::array<float, static_cast<size_t>(ExchangeWork::Count)> ExchangeWorkMilliseconds{};
		std::vector<float> ExchangeWorldMilliseconds;
		void CompleteExchangeFrame();
		enum class ExchangePhase : uint8_t {
			Closed,
			BetweenRounds,
			Input,
			Collected,
			Applied,
			Simulated,
			BarrierCollected,
			BarrierApplied
		};
		ExchangePhase ExchangeStage = ExchangePhase::Closed;
		unsigned ExchangeRound = 0;
		unsigned ExchangeRounds = 0;
		uint64_t ExchangeStarted = 0;
		std::vector<uint8_t> ExchangeParticipants;
		std::vector<TickExchangeRequest> ExchangeRequests;
		// A structural change waiting for the barrier.
		struct Control {
			enum class Kind : uint8_t { Create, Destroy, SetState, Recover };

			Kind What = Kind::Create;
			WorldId Target;
			WorldSettings Settings;
			WorldState State = WorldState::Active;

			// The host, for a `Create` that is registering a remote world.
			core::Name Host;
		};

		void Apply(const Control &control);
		void ApplyState(WorldId id, WorldState state);
		void DrainControls();

		// Offers absent teleport destinations, then routes one barrier's traffic.
		void RouteBarrier();
		void RefreshLanes(unsigned laneCount);

		// How many ticks each lane's worlds may run this driver tick, into
		// `CatchUpByLane`. Read after `RefreshLanes`.
		void BudgetCatchUp(float frameSeconds);
		int CatchUpLimit(size_t index) const;

		// Whether spreading `total` milliseconds of world work over `lanes`
		// saves more than the per-lane floor costs. Lanes finish no sooner than
		// `heaviest`, the most expensive single world, or an even share.
		bool LanesPay(std::span<const unsigned> lanes, float total, float heaviest) const;
		// `built` is the world to hold, or null to make an empty one.
		WorldId
		Adopt(const WorldSettings &settings, core::Name host = {}, std::unique_ptr<World> built = nullptr);
		WorldId AdoptAt(
			const WorldSettings &settings,
			core::Name host,
			size_t index,
			std::unique_ptr<World> built = nullptr
		);
		// One world as a snapshot carries it.
		struct SavedWorld;
		static bool WriteWorld(
			core::ByteWriter &writer,
			const World &world,
			core::Name host,
			std::vector<std::byte> *storeCopy,
			std::vector<core::Name> *leftOut
		);
		static bool ReadWorld(core::ByteReader &reader, uint32_t version, SavedWorld &saved);
		bool RestoreWorld(WorldId id, const SavedWorld &saved);
		bool SaveInternal(
			core::ByteWriter &writer,
			core::Name affected,
			std::vector<std::byte> *affectedStore,
			std::vector<core::Name> *leftOut = nullptr
		) const;
		bool LoadInternal(core::ByteReader &reader, const Universe *layout, core::Name affected);
		bool LoadReplacement(
			core::ByteReader &reader, const Universe &live, core::Name affected, uint64_t sourceRevision
		);
		uint64_t MutationRevision() const noexcept;
		bool RetainedMutation(WorldId id);
		void NoteGlobalMutation() noexcept;
		friend class DataFactorySession;
		World *Reach(WorldId id);
		const World *Reach(WorldId id) const;
		void RequireDriverThread(const char *what) const;

		WorldId FindPresentationWorld(std::string_view name) const;
		PresentationBus PresentationMessages;
		UniverseSettings Settings_;
		UniverseStatistics Stats;

		// Held by pointer so that a reference to one survives the list growing,
		// and so that destroying a world does not move its neighbours.
		std::vector<std::unique_ptr<World>> Registry;

		struct RetainedWorld {
			core::Name Name;
			uint64_t Identity = 0;
		};
		std::vector<RetainedWorld> RetainedWorlds;
		bool RetentionViolation = false;
		uint64_t GlobalMutationRevision = 1;
		uint64_t RetainedSourceRevision = 0;
		const Universe *RetainedSource = nullptr;

		// The host holding each world, parallel to `Registry`. An invalid Name
		// is a world this process holds.
		//
		// Parallel rather than a field on `World`, because a `World` is storage
		// plus a scheduler plus a clock and a remote one has none of the three
		// - putting the host on it would be putting a driver's bookkeeping
		// inside the thing being booked.
		std::vector<core::Name> Hosts;

		// The pinned worker holding each local world's stable execution lane,
		// parallel to `Registry`. More worlds than workers share lanes, but tasks
		// on one lane are serial and therefore never contend for its processor.
		static constexpr unsigned INVALID_LANE = static_cast<unsigned>(-1);
		std::vector<unsigned> LaneByWorld;
		// Driver-only scratch, rebuilt from current local worlds on every refresh.
		std::vector<size_t> LaneLoads;
		// The tick ceiling of each lane, then of worlds on no lane.
		std::vector<int> CatchUpByLane;
		unsigned LaneCount = 0;

		std::vector<Control> Pending;
		std::vector<std::function<void(WorldId, ecs::Store &, WorldState)>> StateObservers;

		// Reused between driver ticks rather than rebuilt, because the active
		// list is walked every frame and most frames it is nearly the same.
		std::vector<World *> ActiveList;
		std::vector<int> OwedList;
		// Each active world's last tick, for its worker bar.
		std::vector<float> WorkerMilliseconds;
		std::vector<unsigned> ActiveLanes;
		std::vector<unsigned> DispatchLanes;

		// Reused by PresentMany. The public requests are values, while these
		// pointers remain private to the joined dispatch that consumes them.
		std::vector<World *> PresentationList;
		std::vector<Presentation> PresentationRequests;
		std::vector<unsigned> PresentationLanes;
		std::vector<uint8_t> PresentationQueued;

		// The bus backends and the barrier that applies traffic to them. Held
		// by pointer so the header does not have to describe either - a
		// DataStore's table is nobody else's business, and neither is the order
		// the driver puts a tick's envelopes in.
		std::unique_ptr<class BusRouter> Router;

		// Told about teleports to worlds nobody holds. Belongs to whoever drives
		// this universe, so replacing the state leaves it in place.
		std::function<void(core::Name)> AbsentDestination;

		std::thread::id Driver;
		size_t EntryDepth = 0;
		bool Ticking = false;

		// The timer sample of the latest driver tick, and the pinned clock's
		// running total of frame seconds. See `UniverseSettings::WallClockEpoch`.
		double LastClockSample = 0.0;
		double PinnedClockSeconds = 0.0;
	};
}
