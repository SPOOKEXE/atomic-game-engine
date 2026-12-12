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
// @tier L4 · shared

#include <engine/core/Name.hpp>
#include <engine/world/Supervisor.hpp>
#include <engine/world/Universe.hpp>
#include <engine/world/World.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace engine::world {

	// How a driver splits its worlds between itself and its hosts.
	//
	// @since v0.2
	struct DriverSettings {
		// The universe the driver runs locally.
		UniverseSettings Universe;

		// How hosts are spawned and watched.
		SupervisorSettings Hosts;

		// All supervised hosts must run the phase-controlled loop when enabled.
		// Waiting happens only on the driver thread, with a monotonic deadline.
		bool CoordinateHostTicks = false;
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
		FixedStepBarrierCallbacks Barrier;

		std::function<std::optional<WorldSettings>(core::Name)> Provider;
		std::vector<DemandHost> Demand;
		uint64_t DemandLaunches = 0;

		// Reused between barriers so a driver stops allocating.
		std::vector<HostDelivery> Batch;
		std::vector<Envelope> Envelopes;
	};
}
