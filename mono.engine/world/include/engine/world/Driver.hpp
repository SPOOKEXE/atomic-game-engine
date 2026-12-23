#pragma once

// One barrier over worlds here and worlds elsewhere.
//
// `Universe` routes buses. `Supervisor` starts hosts and watches them. Neither
// knows about the other, and this is the twenty lines that join them - kept as
// its own type rather than folded into either, because a `Universe` that knew
// how to spawn a process would be a simulation layer that knew about processes,
// and a `Supervisor` that knew about envelopes would be a second router.
//
// **The order in a tick is the whole design.**
//
//     1. pump the links      - what hosts said since the last barrier
//     2. ingest their traffic - checked against the host that sent it
//     3. tick the universe   - one barrier, local and remote worlds together
//     4. dispatch outward    - what the barrier decided for remote worlds
//     5. poll the hosts      - restart what died
//     6. place worlds        - give a world whose host is gone another one
//
// Step 3 is the claim: a world's bus behaviour does not depend on which process
// holds it, because there is one router and it runs once. Step 2 before it and
// step 4 after are what make that true rather than aspirational.
//
// **A host is granted worlds, and only those.** The driver's directory is the
// only thing that knows which host holds which world; a host is told about its
// own and nothing else. That is what makes `IngestTraffic`'s check possible,
// and it is why a host cannot address a neighbour except through a bus.
//
// **A host may also be started on demand.** `SetWorldProvider` answers a
// teleport to a world nobody holds with a host of its own, and such a host may
// ask to end for good. The universe never waits for one: until it is ready the
// others tick without it and what arrives for it is kept here.
//
// **A world outlives its host.** One whose host cannot come back is given to
// another that is running, then to a new one on this machine if that is
// allowed, and otherwise waits for a host to join. It keeps its handle, its
// name and its subscriptions wherever it goes. Worlds that have a host are never
// moved, so a host that joins late takes only what is waiting.
//
// @tier L4 · shared

#include <engine/core/Name.hpp>
#include <engine/world/CellBalance.hpp>
#include <engine/world/Placement.hpp>
#include <engine/world/ShardTransfer.hpp>
#include <engine/world/Supervisor.hpp>
#include <engine/world/Universe.hpp>
#include <engine/world/World.hpp>

#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

namespace engine::world {

	// How a driver finds hosts for worlds that have none.
	struct PlacementSettings {
		// Whether `Start` leaves every world for hosts that join, and starts none
		// itself.
		bool OnJoin = false;

		// How many hosts to wait for before the first world is placed, so the
		// first to join does not take them all. Only with `OnJoin`.
		uint32_t GatherHosts = 1;

		// How long to wait for them. After that the worlds go to whoever came.
		double GatherSeconds = 30.0;

		// How long a world waits for a host to join before one is started on this
		// machine. Negative never starts one.
		double SpawnAfterSeconds = -1.0;

		// How many hosts in a row a world may lose before it is held down.
		uint32_t LossLimit = DEFAULT_LOSS_LIMIT;
	};

	// Where one of a driver's worlds is.
	struct WorldPlacement {
		// The world.
		core::Name World;

		// The host it was given to. Invalid while it waits for one.
		core::Name Host;

		// Whether it runs there. `false` while the host builds it or restarts.
		bool Running = false;

		// Whether it was given up on.
		bool HeldDown = false;

		// Hosts it has lost in a row.
		uint32_t Losses = 0;

		// The tick of the newest checkpoint kept for it, or zero.
		uint64_t CheckpointTick = 0;
	};

	// How a driver splits its worlds between itself and its hosts.
	//
	// @since v0.2
	struct DriverSettings {
		// The universe the driver runs locally.
		UniverseSettings Universe;

		// How hosts are spawned and watched.
		SupervisorSettings Hosts;

		// Where a world goes when its host is gone.
		PlacementSettings Placement;

		// All supervised hosts must run the phase-controlled loop when enabled.
		// Waiting happens only on the driver thread, with a monotonic deadline.
		bool CoordinateHostTicks = false;
		// When the shards of a distributed world give each other cells. Never, unless
		// there is a budget.
		CellBalanceSettings Balance;
		// Maximum wait for one coordinated host round, in seconds.
		double TickExchangeSeconds = 1.0;
	};

	// What one driver barrier did.
	//
	// @since v0.2
	struct DriverStatistics {
		// Frames taken off host links.
		size_t FramesReceived = 0;

		// Envelopes hosts handed over and the driver accepted.
		size_t TrafficAccepted = 0;

		// Envelopes refused because the host does not hold the world they
		// claimed to come from.
		//
		// **Not zero is a bug or an attack, never a load figure.** A host only
		// ever posts on behalf of worlds it was granted, so anything here means
		// either the driver's directory and the host's disagree, or something
		// is pretending.
		size_t TrafficRefused = 0;

		// Deliveries sent out to hosts.
		size_t DeliveriesSent = 0;

		// Deliveries that could not be sent because a link was gone, or kept
		// because an on-demand host is not up and too much is waiting already.
		size_t DeliveriesDropped = 0;

		// Hosts restarted by this barrier.
		size_t Restarted = 0;
		// Whether this barrier failed to complete a coordinated host round.
		bool TickExchangeFailed = false;
		// Sets that went from one shard to another.
		size_t ShardTransfers = 0;
		// Offers that were refused, and those that wait because the log is full or
		// their shard does not tick.
		size_t ShardOffersRefused = 0;
		size_t ShardOffersWaiting = 0;
	};

	// One explicit presentation pump. Counts queue admission and transport refusal,
	// not successful GPU work or application-level acknowledgement.
	struct PresentationPumpResult {
		// Messages admitted to bounded outgoing queues.
		uint64_t Accepted = 0;
		// Payload bytes admitted to outgoing queues.
		uint64_t AcceptedPayloadBytes = 0;
		// Messages refused by queue or route admission.
		uint64_t Refused = 0;
		// Messages handed to presentation links.
		uint64_t Sent = 0;
		// Payload bytes handed to presentation links.
		uint64_t SentPayloadBytes = 0;
		// Messages lost when a link was unavailable.
		uint64_t Dropped = 0;
	};

	// A universe, its hosts, and one barrier over both.
	//
	// @since v0.2
	class Driver {
	  public:
		// Creates a driver.
		//
		// @param settings How to run the universe and its hosts.
		explicit Driver(const DriverSettings &settings = {});

		// Stops every host.
		~Driver();

		// A driver owns processes and is never copied.
		Driver(const Driver &) = delete;

		// A driver owns processes and is never copy-assigned.
		Driver &operator=(const Driver &) = delete;

		// The worlds this process holds, plus the record of the ones it does
		// not.
		//
		// @return The universe.
		Universe &Worlds() {
			return Universe_;
		}

		// The worlds this process holds, plus the record of the ones it does
		// not.
		//
		// @return The universe.
		const Universe &Worlds() const {
			return Universe_;
		}

		// The hosts.
		//
		// @return The supervisor.
		Supervisor &Hosts() {
			return Supervisor_;
		}

		// The hosts.
		//
		// @return The supervisor.
		const Supervisor &Hosts() const {
			return Supervisor_;
		}

		// Places worlds into hosts, starts them, and records them.
		//
		// The grouping is `PlanHosts`', which is deterministic - the same
		// worlds in the same order produce the same plan, so a restarted driver
		// rebuilds what was there.
		//
		// Every world placed is registered in the universe as `Remote`, so the
		// buses can address it from the first barrier rather than from whenever
		// its host happens to answer.
		//
		// With `PlacementSettings::OnJoin` no host is started. The worlds wait
		// for hosts given to `Supervisor::Join`.
		//
		// @param remote The worlds to give to hosts.
		// @return The number of hosts started.
		size_t Start(const std::vector<WorldSettings> &remote);

		// Installs what decides whether a world nobody holds may be started.
		//
		// Asked at the barrier about every teleport to a name the directory does
		// not know, once per name, before any of that barrier's traffic is
		// applied. Returned settings start one host holding just that world, and
		// the teleport is delivered when it is ready. `nullopt` refuses, and the
		// sender is told `NoSuchWorld`, as it is when the host will not launch.
		//
		// Runs inside `Tick` on the driver thread. It may read the driver, and
		// `OnDemandHosts` already counts what it allowed earlier in the barrier.
		// It must not change the universe.
		//
		// @param provider Given the name, returns the world's settings. Their
		//                 `Name` is ignored. Empty refuses everything.
		void SetWorldProvider(std::function<std::optional<WorldSettings>(core::Name destination)> provider);

		// How many on-demand hosts are running or starting. One that retired or
		// was given up on is not counted, though its process may still be ending.
		//
		// @return The host count.
		size_t OnDemandHosts() const {
			return Demand.size();
		}

		// Where each world given to `Start` is, in the order they were given.
		std::vector<WorldPlacement> Placements() const;

		// One barrier over everything.
		//
		// @param frameSeconds Wall seconds since the last call.
		// @param now          The current time, in seconds, on whatever clock
		//                     the caller is using consistently. Passed in
		//                     rather than read, so a heartbeat deadline is
		//                     testable in a microsecond.
		void Tick(float frameSeconds, double now);

		// Installs the game-owned fixed-step barrier for both local worlds and
		// phase-controlled hosts. The resolver runs only on this driver.
		void SetFixedStepBarrier(FixedStepBarrierCallbacks callbacks);

		// Runs one world as several shards, each owning some of its cells.
		//
		// Every world `table` names has to be in the universe before the first
		// tick, here or on a host. A shard is stepped by the same commands in both
		// cases. While the host of one is being replaced, the others go on.
		//
		// @param table  Who owns what. The driver keeps it and is the only writer.
		// @param opener Opens the shards this process holds. A host needs its own,
		//               given to `TickExchangeHost::SetShardOpener`.
		// @param loaded What was loaded in which cell, from `game::LoadedInCells`. Without
		//               it a shard is believed about what the file had.
		// @return False without `DriverSettings::CoordinateHostTicks`, or for a
		//         world that is distributed already.
		bool Distribute(
			const CellTable &table,
			ShardOpener opener,
			std::optional<std::vector<LoadedInstance>> loaded = std::nullopt
		);

		// Installs what moves instances between shards, for the shards of this process
		// and for the checks before a decision. A host needs its own, given to
		// `TickExchangeHost::SetShardTransfers`. Without it every border is closed.
		void SetShardTransfers(ShardTransferCallbacks callbacks);

		// The log of what went from shard to shard in a distributed world, or null.
		const ShardTransferLog *TransfersOf(core::Name world) const;

		// Has a cell of a distributed world moved to another shard. It goes when all
		// that is in it rests, one cell at a time, and stays when that takes too long.
		//
		// @param world Any shard of the world.
		// @param busy  Whether it does not wait for that. The players in it are handed
		//              over first, and it stands still until its new shard has it.
		// @return The number of the order, or nothing with a reason.
		std::optional<uint64_t> MoveCell(
			core::Name world, const CellUnit &unit, uint32_t shard, std::string &reason, bool busy = false
		);

		// What each shard of a distributed world last said it costs. Empty while nothing
		// is balanced.
		std::span<const ShardLoad> LoadsOf(core::Name world) const;

		// Changes `DriverSettings::Balance` while the worlds run.
		void SetBalance(const CellBalanceSettings &balance) {
			Settings_.Balance = balance;
		}

		// What became of those orders, or null for a world that is not distributed.
		const CellMover *MovesOf(core::Name world) const;

		// The table of a distributed world, or null.
		const CellTable *TableOf(core::Name world) const;

		// One shard and where it runs.
		struct ShardPlace {
			core::Name World;
			// The host, or an invalid name for this process.
			core::Name Host;
			// The grant it runs under. Zero before its first tick.
			uint64_t Run = 0;
		};

		// Every shard of every distributed world, in order of world and shard.
		std::vector<ShardPlace> Shards() const;

		// Services presentation links without ticking worlds or touching their
		// simulation mailboxes. Authenticated directories update endpoint discovery;
		// disconnected or replaced links retire their presentation sessions.
		PresentationPumpResult PumpPresentation(double now);

		// Runs a world's presentation phase, if this process holds it.
		//
		// A remote world draws in its own host, or does not draw at all.
		//
		// @param id           The world to present.
		// @param frameSeconds Wall seconds the frame took.
		// @param alpha        How far the frame sits between two ticks.
		// @return `NoSuchWorld` for a world this process does not hold.
		WorldStatus Present(WorldId id, float frameSeconds, float alpha);

		// Asks every host to stop, then stops them.
		void Stop();

		// What the last barrier did.
		//
		// @return The statistics.
		const DriverStatistics &Statistics() const {
			return Stats;
		}

	  private:
		// A host started for one world nobody held.
		struct DemandHost {
			core::Name Host;
			core::Name World;

			// What the barrier decided for the world and the host has not taken.
			std::vector<HostDelivery> Waiting;

			// Whether its request to retire was in when this barrier began, which
			// is what makes the world's last traffic part of the barrier.
			bool Retiring = false;
		};

		// A world given to `Start`, and what became of the hosts it had.
		struct PlacedWorld {
			core::Name Name;
			core::Name Host{};

			// Which run of the host it was given to.
			uint32_t ProcessIndex = 0;
			uint32_t Restarts = 0;

			// When it began running there. Infinite while it does not.
			double Since = std::numeric_limits<double>::infinity();

			// When it last lost a host.
			double WaitingSince = 0.0;
			uint32_t Losses = 0;

			// Whether the host had been told to run it. A host lost before that
			// is not this world's doing.
			bool Reached = false;
			bool HeldDown = false;
			bool Announced = false;

			// The hosts that could not build it, by process index.
			std::vector<uint32_t> Refused{};
		};

		// One shard, and which run of which host its grant is for.
		struct GrantedShard {
			core::Name World;
			core::Name Host;
			uint32_t ProcessIndex = 0;
			uint32_t Restarts = 0;
			uint64_t Run = 0;
			// The table revision that host was told.
			uint64_t Told = 0;
			// The block of handles this grant mints from.
			uint32_t Block = 0;
			// Whether it was asked how much of the log it has.
			bool Asked = false;
			// The last entry of the log it has taken in.
			uint64_t Applied = 0;
			// What it is told first, because the log no longer goes back far enough.
			std::vector<ShardTransfer> Repair;
			// The cell it has staged, and how many bytes of that.
			uint64_t StagedMove = 0;
			uint64_t StagedBytes = 0;
			bool StagedWhole = false;
		};
		struct DistributedWorld {
			CellTable Table;
			std::vector<GrantedShard> Shards;
			// What the first shard to answer had loaded.
			std::optional<uint64_t> Authored;
			ShardTransferLog Log;
			CellMover Mover;
			std::vector<ShardLoad> Loads;
			CellBalanceState Balance;
			// Blocks of handles given out. Never one twice.
			uint32_t Blocks = 0;
		};

		// Adds the shards a host runs to its Begin, with the tables it lacks.
		//
		// @return False when a shard cannot be granted again.
		bool StampShards(const HostStatus *host, TickExchangeCommand &command);
		// Adds what the shards of a Settle have not taken in yet.
		//
		// @return Whether there is any reason to send it.
		bool FillSettle(TickExchangeCommand &command);
		// Decides about a cell both of its shards are ready to pass over.
		void DecideCells();
		// Decides whether a shard that costs too much gives a cell to another one.
		void BalanceShards();
		// Decides about what the shards offered at the end of a tick.
		void TakeOffers(std::vector<ShardOffer> &offers, const std::function<bool(core::Name)> &ticks);
		// Forgets what no shard can lose any more.
		void PruneTransfers();
		// Checks what a host answered for them.
		bool SettleShards(const TickExchangeCommand &command, const TickExchangeResult &result);

		void RegisterUnplaced(const std::vector<WorldSettings> &remote);
		void PlaceWorlds(double now);
		void NotePlacementChanges(double now);
		void LoseHost(PlacedWorld &world, double now);
		bool HostsGathered(double now);
		std::vector<PlacementHost> CandidatesFor(const PlacedWorld &world) const;
		void PlaceWorld(PlacedWorld &world, double now);

		bool TickHosts(float frameSeconds, double now);
		void Provision(core::Name destination);
		void DispatchOutbound();
		void SendWaiting(DemandHost &demand);
		void SettleDemandHosts(double now);
		DemandHost *FindDemand(core::Name host);
		DriverSettings Settings_;
		Universe Universe_;
		TickExchangeHost LocalExchange;
		Supervisor Supervisor_;
		DriverStatistics Stats;
		uint64_t ObservedPresentationDrops = 0;
		uint64_t ExchangeFrame = 0;
		std::vector<DistributedWorld> Distributed;
		uint64_t ShardRuns = 0;
		FixedStepBarrierCallbacks Barrier;
		ShardTransferCallbacks Transfers;

		std::function<std::optional<WorldSettings>(core::Name)> Provider;
		std::vector<DemandHost> Demand;
		uint64_t DemandLaunches = 0;

		std::vector<PlacedWorld> Placed;
		bool Gathered = false;
		double GatheringSince = -1.0;
		uint64_t LocalLaunches = 0;

		// Reused between barriers so a driver stops allocating.
		std::vector<HostDelivery> Batch;
		std::vector<Envelope> Envelopes;
	};
}
