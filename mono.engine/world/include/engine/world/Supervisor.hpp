#pragma once

// Which worlds run in which process, and what happens when one dies.
//
// Processes isolate hard faults. They may also be assigned distinct physical
// cores when a deployment uses one bounded host process per core. A world that
// aborts on an affinity violation then takes down one host rather than the
// server, without every host contending for the same scheduler lane.
//
// **Grouping is the whole policy.** Soft faults - a system throwing, a script
// erroring, a budget overrun - are quarantined per world by `World::Tick` and
// never need a process. A hard fault takes the address space, and nothing
// inside a process can arrange otherwise. So the only question a supervisor
// answers is *who shares an address space with whom*, and a world that cannot
// tolerate a neighbour's hard fault declares `Isolation::Dedicated`.
//
// **What restarting means.** A host that dies is respawned, and each of its
// worlds is restored from the last checkpoint the host sent. A world that never
// sent one is built from the game again, and loses what it had not put in a
// DataStore. A host that keeps dying is held down rather than restarted forever,
// because a crash loop that looks alive on every dashboard is worse than one
// that stops.
//
// **Not every host is a child.** `Join` takes in a host that started itself,
// usually on another machine, and gives it worlds with `Grant`. Nothing here can
// start that host again, so when it dies it is failed at once and its worlds are
// the driver's to place (`Driver`, `Placement.hpp`).
//
// **How the driver talks to one.** Each host gets a `HostLink` over a channel
// created when it is spawned, and `Pump` drains every link once a barrier. A
// heartbeat arriving on the link is the same event as one reported by hand, so
// nothing downstream distinguishes an in-process host from a real one. The
// traffic a host's worlds posted arrives the same way and is handed to the
// driver's barrier as though those worlds were local - which is the whole
// claim: where a world runs is a deployment decision, not a design one.
//
// @tier L4 · shared

#include <engine/core/Name.hpp>
#include <engine/parallel/Channel.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/world/Enums.hpp>
#include <engine/world/HostLink.hpp>
#include <engine/world/World.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace engine::world {

	// One process, and the worlds it was given.
	//
	// @since v0.2
	struct HostPlan {
		// What this host is called, for logs and for the directory.
		core::Name Name;

		// The worlds it hosts, by name. Names rather than ids, because an id
		// means something different in the process that reads it.
		std::vector<core::Name> Worlds;

		// Whether this host was created for one world that asked to be alone.
		bool Dedicated = false;
	};

	// How a supervisor spawns and watches hosts.
	//
	// @since v0.2
	struct SupervisorSettings {
		// The program a host runs. Empty means hosts are not spawned at all,
		// which is the in-process case.
		std::filesystem::path Program;

		// Arguments every host is started with, before its own.
		std::vector<std::string> Arguments;

		// How many `Shared` worlds may sit in one host.
		//
		// Several rather than one, because a process per subarea does not scale
		// to hundreds of them - and soft faults are quarantined per world
		// whatever the grouping.
		uint32_t WorldsPerHost = 8;

		// An exact number of shared hosts, balanced to within one world.
		//
		// Zero uses `WorldsPerHost`. Dedicated worlds remain alone and do not
		// count toward this number.
		uint32_t SharedHosts = 0;

		// Bind spawned hosts to distinct physical cores. Core zero is normally
		// reserved for the driver, so a driver sets `FirstPhysicalCore` to one.
		bool PinToPhysicalCores = false;

		// The physical-core slot assigned to the first host.
		uint32_t FirstPhysicalCore = 0;

		// How long a host may go without a heartbeat before it is presumed
		// dead.
		double HeartbeatSeconds = 5.0;

		// How many times a host may be restarted before it is held down.
		//
		// A host that dies deterministically would otherwise respawn forever,
		// burning the machine while looking alive.
		uint32_t RestartLimit = 3;

		// How long a host may take to build a world it was granted. It answers
		// nothing while it builds, so this stands in for the heartbeat deadline.
		double GrantSeconds = 60.0;

		// Shared grace period for every host to flush and exit during shutdown.
		// Stragglers are killed after this monotonic deadline.
		double ShutdownSeconds = 2.0;
	};

	// What a supervised host is doing.
	//
	// @since v0.2
	enum class HostState : uint8_t {
		// Not started.
		Idle,

		// Started and answering.
		Running,

		// Started and overdue on its heartbeat.
		Silent,

		// Stopped, and being restarted.
		Restarting,

		// Stopped too many times. Held down deliberately.
		Failed,

		// Let go for good. Told to stop, and off the list once it has.
		Retiring,
	};

	// Returns a stable, human-readable name for a host state.
	//
	// @param state The state to name.
	// @return A view valid for the lifetime of the process.
	const char *Describe(HostState state);

	// One host as the supervisor sees it.
	//
	// @since v0.2
	struct HostStatus {
		// What the host is called. A name rather than an index, because this
		// crosses a process boundary and an index derived from start order does
		// not survive one.
		core::Name Name;

		// Where the host is in its lifecycle.
		HostState State = HostState::Idle;

		// How many times it has been restarted.
		uint32_t Restarts = 0;

		// Seconds since its last heartbeat, or zero if it has never sent one.
		double SinceHeartbeat = 0.0;

		// The tick its last heartbeat reported.
		//
		// A heartbeat says the link is being serviced; this says the simulation
		// is. A host answering promptly while this number sits still is stuck
		// in a way a deadline alone would never notice.
		uint64_t Tick = 0;

		// What its last reported tick cost, in milliseconds.
		//
		// Measured in the host and sent, because a driver cannot time another
		// address space. This is the latest figure received, so it is one
		// barrier behind - which is worth far more than the nothing a driver
		// could otherwise say about where a host's time goes.
		float Milliseconds = 0.0f;

		// The host's replication port, or zero when it serves no clients.
		uint16_t Port = 0;

		// Whether it has a link the driver can speak on.
		bool Linked = false;

		// Whether it has said its worlds are built.
		bool Ready = false;

		// Whether it was started on demand rather than by `Start`.
		bool OnDemand = false;

		// Whether it asked to retire and has not been answered yet.
		bool RetireRequested = false;

		// Whether a teleport arrival was sent to it that it had not read when it
		// asked to retire.
		bool ArrivalsUnread = false;

		// The worlds it was given.
		std::vector<core::Name> Worlds;

		// How many of them it has. The rest are grants it has not answered.
		uint32_t Held = 0;

		// Whether it is building a granted world, and so answers nothing.
		bool Building = false;

		// Whether it started itself and joined, rather than being spawned here.
		bool Joined = false;

		// How many worlds it offered to hold when it joined. Zero for a spawned
		// host, which offers nothing.
		uint32_t Capacity = 0;

		// Where clients reach it, without a port. Empty for this machine.
		std::string Address;

		// The operating-system process holding the worlds, or zero for an
		// injected launcher that did not spawn one.
		uint64_t ProcessId = 0;

		// The physical-core slot assigned at startup, or UINT32_MAX when hosts
		// are not pinned.
		uint32_t PhysicalCore = UINT32_MAX;

		// One-based process selector assigned by the driver, never used twice.
		uint32_t ProcessIndex = 0;
	};

	// Assigns worlds to hosts.
	//
	// Deterministic: the same worlds in the same order produce the same plan,
	// so two runs of a universe group identically and a restarted supervisor
	// rebuilds what was there.
	//
	// @param worlds  The worlds to place, with their isolation levels.
	// @param perHost How many `Shared` worlds may share one process.
	// @return One plan per host, in the order the hosts should be started.
	// @since v0.2
	std::vector<HostPlan> PlanHosts(const std::vector<WorldSettings> &worlds, uint32_t perHost);

	// Assigns shared worlds across an exact number of hosts.
	//
	// The first hosts receive one extra world when division is uneven. Dedicated
	// worlds are still placed alone before them.
	//
	// @param worlds The worlds to place.
	// @param hosts  The requested shared host count. Zero places none.
	// @return A deterministic plan with at most one world of size difference.
	// @since v0.20
	std::vector<HostPlan> PlanHostsAcross(const std::vector<WorldSettings> &worlds, uint32_t hosts);

	// A complete presentation directory attributed to the connection that supplied it.
	struct HostPresentationDirectory {
		// Authenticated host that advertised the directory.
		core::Name Host;
		// Complete endpoint directory received from that host.
		PresentationDirectory Directory;
	};
	// A presentation message attributed to its authenticated host connection.
	struct HostPresentation {
		// Host that supplied the message.
		core::Name Host;
		// Owned message awaiting the driver's presentation pump.
		PresentationMessage Message;
	};

	// A world a host could not build.
	struct HostGrantRefusal {
		// The host that refused.
		core::Name Host;

		// Which run of it, so the same name joining again is not held to it.
		uint32_t ProcessIndex = 0;

		// The world it refused.
		core::Name World;
	};

	// A host that started itself and wants worlds.
	struct HostJoin {
		// What it calls itself. Unique among the hosts that are up.
		core::Name Name;

		// How many worlds it will hold.
		uint32_t Capacity = 1;

		// Where clients reach it, without a port. Empty for this machine.
		std::string Address{};
	};

	// Spawns hosts, watches them, and restarts the ones that die.
	//
	// @since v0.2
	class Supervisor {
	  public:
		// How a host is started.
		//
		// Injected so that the policy can be exercised without spawning real
		// processes, and so that the cross-process transport lands as a
		// different launcher rather than a change to this class.
		//
		// Returns `false` when the host could not be started.
		using Launcher = std::function<bool(const HostPlan &, parallel::Process &)>;

		// Creates a supervisor.
		//
		// @param settings How to spawn and watch.
		explicit Supervisor(const SupervisorSettings &settings = {});

		// Stops every host it started.
		~Supervisor();

		// A supervisor owns processes and is never copied.
		Supervisor(const Supervisor &) = delete;

		// A supervisor owns processes and is never copy-assigned.
		Supervisor &operator=(const Supervisor &) = delete;

		// Replaces how hosts are started.
		//
		// @param launcher The launcher to use, or an empty function to restore
		//                 the default one that spawns `Settings().Program`.
		void SetLauncher(Launcher launcher);

		// Starts a host for each plan.
		//
		// @param plans The plans to run.
		// @return The number of hosts that started.
		size_t Start(const std::vector<HostPlan> &plans);

		// Starts one more host, which may later ask to retire.
		//
		// Not pinned to a physical core: the slots `Start` hands out are counted
		// against the machine once, and a host that comes and goes is not in that
		// count.
		//
		// @param plan The plan to run. Its name must not be in use.
		// @return `false` when it could not be started. Nothing is kept of it.
		bool StartOnDemand(const HostPlan &plan);

		// Lets an on-demand host go for good.
		//
		// Asks it to stop and returns at once. `Poll` takes it off the list when
		// it has ended, killing it after `ShutdownSeconds`, and nothing it still
		// sends is listened to.
		//
		// @param host The host to let go.
		// @param now  The current time, in seconds.
		// @return `false` when no on-demand host has that name.
		bool Dismiss(core::Name host, double now);

		// Turns down a request to retire. The host runs on and may ask again.
		//
		// @param host The host that asked.
		void KeepRunning(core::Name host);

		// Takes in a host that started itself.
		//
		// It holds no worlds until `Grant` gives it some. It must keep sending
		// heartbeats from here on, worlds or not.
		//
		// @param host    What it offers.
		// @param channel This end of its link, already known to be who it says.
		// @param now     The current time, in seconds.
		// @return `false` when a host of that name is still up.
		bool Join(const HostJoin &host, std::unique_ptr<parallel::Channel> channel, double now);

		// Starts a host here that holds no worlds yet.
		//
		// @param host What to call it. The name must not be in use.
		// @return `false` when it could not be started. Nothing is kept of it.
		bool StartEmpty(core::Name host);

		// Gives a world to a host that is already running.
		//
		// The host restores it from the last checkpoint the world sent, from
		// whichever host that was, or builds it when there is none. Sent by
		// `SendGrants`, one world at a time.
		//
		// **A checkpoint is restored once.** A world that dies again before it
		// has sent another is built from the game instead, because the state
		// itself may be what kills it.
		//
		// @param host  The host to give it to.
		// @param world The world.
		// @return `false` for a host that is not running.
		bool Grant(core::Name host, core::Name world);

		// Forgets that a host held a world, because the host is gone or refused.
		//
		// A joined host that has died is dropped with the last of its worlds.
		//
		// @param host  The host.
		// @param world The world.
		void Withdraw(core::Name host, core::Name world);

		// Sends what the hosts are owed of their grants, about a megabyte a host.
		//
		// @param now The current time, in seconds.
		void SendGrants(double now);

		// Takes the grants hosts have refused. Each is withdrawn already.
		std::vector<HostGrantRefusal> TakeRefusals();

		// Whether a host has a world, or is building it.
		//
		// @param host  The host.
		// @param world The world.
		// @return `false` for a world the host has not been told about.
		bool Holds(core::Name host, core::Name world) const;

		// The tick of the newest checkpoint kept for a world.
		//
		// @param world The world.
		// @return The tick, or zero when none is kept.
		uint64_t CheckpointTick(core::Name world) const;

		// `Checkpoint::Applied` of that checkpoint, or zero when none is kept.
		uint64_t CheckpointApplied(core::Name world) const;

		// Gives a host a link, in place of the one a spawn would have made.
		//
		// For an injected launcher - a test, or an in-process host - so that
		// the protocol can be exercised without a second process. The default
		// launcher calls this itself.
		//
		// @param host    The host the link belongs to.
		// @param channel This end of it.
		// @return `false` for an unknown host.
		bool Attach(core::Name host, std::unique_ptr<parallel::Channel> channel);

		// Drains every host's link.
		//
		// Call once a barrier, before `Poll`. A heartbeat arriving here is the
		// same event as one reported by hand, so an in-process host and a
		// spawned one are indistinguishable to everything downstream.
		//
		// Traffic a host's worlds posted accumulates in `Traffic()` for the
		// driver's barrier to apply.
		//
		// @param now The current time, in seconds.
		// @return The number of frames handled.
		size_t Pump(double now);

		// The bus traffic hosts have handed over since it was last taken.
		//
		// Each envelope carries the host that sent it, not just the world it
		// claims to come from - the router's check is *this host holds that
		// world*, and it cannot be made against a field the sender wrote.
		//
		// @return The traffic, in arrival order.
		std::span<const HostTraffic> Traffic() const {
			return Inbound;
		}

		// Takes the accumulated traffic, leaving none.
		//
		// @return The traffic, in arrival order.
		std::vector<HostTraffic> TakeTraffic();

		// Presentation has separate byte and message bounds and is never taken
		// by the simulation traffic drain. Refused messages are counted.
		std::vector<HostPresentation> TakePresentationTraffic();
		// Transfers received host directories, leaving no retained copies.
		std::vector<HostPresentationDirectory> TakePresentationDirectories();
		// Transfers hosts whose presentation session was replaced or disconnected.
		std::vector<core::Name> TakeReplacedPresentationHosts();
		// Reports whether a connected host requested a route-directory update.
		bool WantsPresentationRoutes(core::Name host) const;
		// Queues a route directory for a connected host's next link pump.
		bool PublishPresentationRoutes(core::Name host, const PresentationDirectory &directory);
		// Queues one bounded presentation message for a connected host.
		bool SendPresentation(core::Name host, const PresentationMessage &message);
		// Returns messages refused by presentation link admission or transport.
		uint64_t PresentationDropped() const {
			return PresentationRefused;
		}

		// One outstanding command and result per connected host. Cancel may replace
		// a pending command for the same frame. Replies are checked against this
		// link's world ownership and exact pending phase before they become visible.
		bool SendTickExchange(core::Name host, const TickExchangeCommand &command);
		// Transfers the completed exchange result for one host, when available.
		std::optional<TickExchangeResult> TakeTickExchange(core::Name host);
		// Waits until that host may have answered. `Pump` then reads the answer.
		void WaitFor(core::Name host, std::chrono::milliseconds most) const;
		// Retires an unresponsive phase participant. Poll owns restart policy.
		void CloseLink(core::Name host);
		// Returns exchange commands or results refused by link admission.
		uint64_t TickExchangeDropped() const {
			return ExchangeRefused;
		}

		// Hands envelopes to one host.
		//
		// @param host    The host to send to.
		// @param traffic The envelopes it should apply at its next barrier.
		// @return `false` when the host is unknown or its link is gone.
		bool SendTo(core::Name host, std::span<const Envelope> traffic);

		// Hands a host what the buses answered for its worlds.
		//
		// The return half of `SendTo`. A host owns no bus backend, so every
		// answer its worlds get comes through here.
		//
		// @param host       The host to send to.
		// @param deliveries What to put in its worlds' inboxes.
		// @return `false` when the host is unknown or its link is gone.
		bool DeliverTo(core::Name host, std::span<const HostDelivery> deliveries);

		// Asks a host to shut down cleanly.
		//
		// Over the link rather than by signal, so the host finishes the tick it
		// is in and flushes what it owes. `StopAll` follows this with a
		// deadline and then a kill.
		//
		// @param host The host to ask.
		// @return `false` when the host is unknown or its link is gone.
		bool AskToStop(core::Name host);

		// The worlds hosts have reported as held down.
		//
		// A world past its own crash-loop cutoff has stopped simulating inside
		// a host that is otherwise healthy, and nothing outside that process
		// would know unless it said so.
		//
		// @return The world names, in the order they were reported.
		std::span<const core::Name> HeldDown() const {
			return Downed;
		}

		// Records that a host is alive.
		//
		// Called by `Pump` when a heartbeat arrives, and callable directly for
		// a host with no link of its own. The supervisor has no clock of its
		// own beyond the one it is given, so time is passed in rather than
		// read - which is what lets a test drive a five-second deadline in a
		// microsecond, and what keeps a wall clock out of anything that has to
		// be reproducible.
		//
		// @param host The host that reported in.
		// @param now  The current time, in seconds, on whatever clock the
		//             caller is using consistently.
		void Heartbeat(core::Name host, double now);

		// Checks every host, restarting the ones that have died or gone silent and
		// dropping dismissed ones that have ended. A host that asked to retire is
		// left alone until it is answered.
		//
		// @param now The current time, in seconds.
		// @return The number of hosts restarted by this call.
		size_t Poll(double now);

		// Stops every host.
		void StopAll();

		// What every host is doing.
		//
		// @return One record per host, in start order. A host that has retired is
		//         not listed.
		std::vector<HostStatus> Hosts() const;

		// One host's record.
		//
		// @param host The host to ask about.
		// @return The record, or an empty one for an unknown host.
		HostStatus StatusOf(core::Name host) const;

		// The number of hosts being supervised.
		//
		// @return The host count.
		size_t Count() const {
			return Entries.size();
		}

		// How this supervisor was configured.
		//
		// @return The settings.
		const SupervisorSettings &Settings() const {
			return Settings_;
		}

	  private:
		// A world that was given to a host and has not been answered for.
		struct PendingGrant {
			core::Name World;

			// What it is restored from. Null when it is built instead.
			std::shared_ptr<const Checkpoint> State;
			uint64_t Offset = 0;

			// Whether the host has been told, and by when it must answer.
			bool Sent = false;
			double Deadline = 0.0;
		};

		// The newest copy of one world.
		struct SavedWorld {
			std::shared_ptr<const Checkpoint> State;

			// Whether a host was given it and the world has not settled since.
			bool Restored = false;

			// When the world began running from it. Infinite while it does not.
			double RunningSince = std::numeric_limits<double>::infinity();
		};

		struct Entry {
			HostPlan Plan;
			HostState State = HostState::Idle;
			parallel::Process Child;
			std::unique_ptr<HostLink> Link;
			uint32_t Restarts = 0;
			double LastHeartbeat = 0.0;
			uint64_t Tick = 0;
			float Milliseconds = 0.0f;
			uint16_t Port = 0;
			bool EverBeat = false;
			bool Ready = false;
			bool OnDemand = false;
			bool PresentationSubscriber = false;

			// How many arrivals it had read when it asked to retire. Empty while
			// no request is waiting.
			std::optional<uint64_t> RetireArrivals;

			// Whether it started itself. Such a host has no child to restart.
			bool Joined = false;
			uint32_t Capacity = 0;
			std::string Address;

			// Whether it is launched without worlds and given them by grant.
			bool AwaitsGrants = false;
			std::vector<PendingGrant> Grants;
			std::map<core::Name, CheckpointAssembly> Assembling;

			// When a dismissed host is killed rather than waited for.
			double StopDeadline = 0.0;
			std::optional<TickExchangeCommand> ExchangePending;
			std::optional<TickExchangeResult> ExchangeReceived;
			uint32_t PhysicalCore = UINT32_MAX;
			uint32_t ProcessIndex = 0;
		};

		bool Launch(Entry &entry);
		static bool Ended(Entry &entry, double now);
		void QueueGrant(Entry &entry, core::Name world);
		void QueueRestart(Entry &entry);
		void KeepCheckpoint(Entry &entry, CheckpointPiece piece);
		void AnswerGrant(Entry &entry, const HostFrame &frame, double now);
		void TrustSettledCheckpoints(double now);
		void GiveUp(Entry &entry);
		static HostStatus StatusFrom(const Entry &entry);
		Entry *Find(core::Name host);
		void RetireLink(core::Name host);
		const Entry *Find(core::Name host) const;

		SupervisorSettings Settings_;
		Launcher Launch_;
		std::vector<Entry> Entries;

		// The newest copy of every world that sends them. Kept here rather than
		// with the host, because it is for when the host is gone.
		std::map<core::Name, SavedWorld> Saved;
		std::vector<HostGrantRefusal> Refusals;

		// How many hosts were ever given a process index.
		uint32_t ProcessIndices = 0;

		// What hosts have handed over, awaiting the driver's barrier.
		std::vector<HostTraffic> Inbound;
		std::vector<HostPresentation> PresentationInbound;
		std::vector<HostPresentationDirectory> DirectoryInbound;
		std::vector<core::Name> ReplacedPresentationHosts;
		uint64_t PresentationBytes = 0;
		uint64_t PresentationRefused = 0;
		uint64_t ExchangeRefused = 0;

		// Worlds reported past their own crash-loop cutoff.
		std::vector<core::Name> Downed;

		// Reused across barriers so a supervisor polled every tick stops
		// allocating.
		std::vector<HostFrame> Frames;
	};
}
