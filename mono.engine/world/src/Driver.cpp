#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/world/Driver.hpp>

#include <algorithm>
#include <string>
#include <utility>

namespace engine::world {

	namespace {
		// The most payload kept for one on-demand host that cannot take it yet.
		// Half a link frame, so all of it always goes over in one.
		constexpr size_t MAXIMUM_WAITING_BYTES = parallel::Channel::DEFAULT_MAXIMUM_FRAME / 2;
	}

	Driver::Driver(const DriverSettings &settings)
		: Settings_(settings), Universe_(settings.Universe), LocalExchange(Universe_),
		  Supervisor_(settings.Hosts) {}

	Driver::~Driver() {
		Stop();
	}

	void Driver::SetFixedStepBarrier(FixedStepBarrierCallbacks callbacks) {
		Barrier = std::move(callbacks);
		LocalExchange.SetFixedStepBarrier(Barrier);
	}

	size_t Driver::Start(const std::vector<WorldSettings> &remote) {
		if (Settings_.Placement.OnJoin) {
			RegisterUnplaced(remote);
			return 0;
		}

		const std::vector<HostPlan> plans = Settings_.Hosts.SharedHosts > 0
												? PlanHostsAcross(remote, Settings_.Hosts.SharedHosts)
												: PlanHosts(remote, Settings_.Hosts.WorldsPerHost);

		// Registered before anything is spawned, so the buses can address a
		// remote world from the first barrier rather than from whenever its
		// host happens to answer. A subscription or a teleport arriving in
		// between is queued for it like any other.
		for (const HostPlan &plan : plans) {
			for (const core::Name world : plan.Worlds) {
				const auto found =
					std::find_if(remote.begin(), remote.end(), [world](const WorldSettings &settings) {
						return settings.Name == world;
					});
				if (found == remote.end()) {
					continue;
				}

				WorldStatus status = WorldStatus::Ok;
				Universe_.CreateRemote(*found, plan.Name, &status);
				if (status != WorldStatus::Ok) {
					ENGINE_ERROR(
						"driver: could not register remote world '{}': {}", world.Text(), Describe(status)
					);
				}
			}
		}

		const size_t started = Supervisor_.Start(plans);
		for (const HostPlan &plan : plans) {
			const uint32_t index = Supervisor_.StatusOf(plan.Name).ProcessIndex;
			for (const core::Name world : plan.Worlds) {
				PlacedWorld &placed = Placed.emplace_back();
				placed.Name = world;
				placed.Host = plan.Name;
				placed.ProcessIndex = index;
			}
		}
		return started;
	}

	void Driver::Tick(float frameSeconds, double now) {
		ENGINE_PROFILE_CAT("Driver::Tick", core::ProfileCategory::Simulation);

		Stats = DriverStatistics{};

		// --- 1. what the hosts said ---
		Stats.FramesReceived = Supervisor_.Pump(now);

		// --- 2. their traffic, checked against who sent it ---
		//
		// Grouped by host so the check runs per host: the driver's directory
		// says which worlds a host holds, and an envelope claiming to come from
		// any other world is refused rather than routed. The traffic is already
		// in arrival order and hosts are drained one at a time, so a host's
		// slice is contiguous and the grouping is a scan rather than a sort.
		{
			const std::vector<HostTraffic> traffic = Supervisor_.TakeTraffic();

			size_t index = 0;
			while (index < traffic.size()) {
				const core::Name host = traffic[index].Host;

				size_t end = index;
				Envelopes.clear();
				while (end < traffic.size() && traffic[end].Host == host) {
					Envelopes.push_back(traffic[end].Message);
					end++;
				}

				const size_t accepted = Universe_.IngestTraffic(host, Envelopes);
				Stats.TrafficAccepted += accepted;
				Stats.TrafficRefused += Envelopes.size() - accepted;
				index = end;
			}

			// Noted with the traffic they follow on the link. A request that
			// arrives later in this call may follow traffic not ingested yet.
			for (DemandHost &demand : Demand) {
				demand.Retiring = Supervisor_.StatusOf(demand.Host).RetireRequested;
			}
		}

		// --- 3. one barrier, local and remote worlds together ---
		if (Settings_.CoordinateHostTicks || Barrier.Valid())
			Stats.TickExchangeFailed = !TickHosts(frameSeconds, now);
		else
			Universe_.Tick(frameSeconds);

		// --- 4. what the barrier decided for worlds that live elsewhere ---
		DispatchOutbound();

		// --- 5. restart what died ---
		Stats.Restarted = Supervisor_.Poll(now);
		SettleDemandHosts(now);

		// --- 6. find a host for every world that has none ---
		PlaceWorlds(now);

		// --- what the hosts said their tick cost ---
		//
		// **A driver cannot time another address space**, so it plots the
		// latest figure each host measured and sent. That is a barrier behind,
		// which is the price of the only honest number available - and being a
		// barrier behind about a host beats the alternative, which is a frame
		// graph on which a process holding half the universe does not appear.
		for (const HostStatus &host : Supervisor_.Hosts()) {
			if (host.Milliseconds > 0.0f) {
				core::FrameGraph::ReportNamed(
					"host", host.Name.Text(), core::ProfileCategory::ECS, host.Milliseconds
				);
			}
		}
	}

	void Driver::DispatchOutbound() {
		const std::vector<RemoteDelivery> outbound = Universe_.TakeOutbound();

		// Grouped by host, so a host with twenty deliveries gets one frame
		// rather than twenty. The list is already in barrier order and the
		// grouping is stable, so each host's slice keeps that order.
		core::Name current;
		Batch.clear();

		const auto flush = [this, &current] {
			if (Batch.empty()) {
				return;
			}
			if (Supervisor_.DeliverTo(current, Batch)) {
				Stats.DeliveriesSent += Batch.size();
			} else {
				// A host that died between the barrier and this line. The
				// deliveries go nowhere, and it is worth counting rather
				// than swallowing: the world comes back from a checkpoint
				// and these were never in one.
				Stats.DeliveriesDropped += Batch.size();
			}
			Batch.clear();
		};

		for (const RemoteDelivery &delivery : outbound) {
			if (DemandHost *demand = FindDemand(delivery.Host); demand != nullptr) {
				demand->Waiting.push_back(HostDelivery{delivery.World, delivery.Message});
				continue;
			}
			if (!Supervisor_.Holds(delivery.Host, delivery.World)) {
				// Between hosts. One that is already building it reads this when it
				// is done, and one that has not been told yet would discard it.
				Stats.DeliveriesDropped++;
				continue;
			}
			if (delivery.Host != current) {
				flush();
				current = delivery.Host;
			}
			Batch.push_back(HostDelivery{delivery.World, delivery.Message});
		}
		flush();

		for (DemandHost &demand : Demand) {
			SendWaiting(demand);
		}
	}

	void Driver::SendWaiting(DemandHost &demand) {
		if (demand.Waiting.empty()) {
			return;
		}
		if (Supervisor_.StatusOf(demand.Host).Ready && Supervisor_.DeliverTo(demand.Host, demand.Waiting)) {
			Stats.DeliveriesSent += demand.Waiting.size();
			demand.Waiting.clear();
			return;
		}

		// Kept here rather than in the link, which a restart throws away. Not the
		// replies: they answer a process that may be gone, and the next one
		// numbers its tickets from the start again.
		const size_t before = demand.Waiting.size();
		std::erase_if(demand.Waiting, [](const HostDelivery &delivery) {
			return delivery.Message.Reply.Expected();
		});

		size_t kept = 0;
		size_t bytes = 0;
		const size_t limit = std::min<size_t>(demand.Waiting.size(), Universe_.Settings().ChannelQueueLimit);
		while (kept < limit && demand.Waiting[kept].Message.Payload.size() <= MAXIMUM_WAITING_BYTES - bytes) {
			bytes += demand.Waiting[kept].Message.Payload.size();
			kept++;
		}
		demand.Waiting.resize(kept);
		Stats.DeliveriesDropped += before - kept;
	}

	Driver::DemandHost *Driver::FindDemand(core::Name host) {
		const auto found = std::find_if(Demand.begin(), Demand.end(), [host](const DemandHost &demand) {
			return demand.Host == host;
		});
		return found == Demand.end() ? nullptr : &*found;
	}

	void Driver::SetWorldProvider(std::function<std::optional<WorldSettings>(core::Name)> provider) {
		Provider = std::move(provider);
		Universe_.SetAbsentDestinationHandler(
			Provider ? [this](core::Name destination) { Provision(destination); }
					 : std::function<void(core::Name)>{}
		);
	}

	void Driver::Provision(core::Name destination) {
		std::optional<WorldSettings> settings = Provider(destination);
		if (!settings) {
			return;
		}
		settings->Name = destination;

		// Numbered, because the last host of this world may still be shutting
		// down, and outside the `host.` names the planner gives out.
		HostPlan plan;
		plan.Name = core::Name(
			"ondemand." + std::to_string(++DemandLaunches) + "." + std::string(destination.Text())
		);
		plan.Worlds.push_back(destination);
		plan.Dedicated = true;

		WorldStatus status = WorldStatus::Ok;
		const WorldId world = Universe_.CreateRemote(*settings, plan.Name, &status);
		if (status != WorldStatus::Ok) {
			ENGINE_ERROR(
				"driver: could not register on-demand world '{}': {}", destination.Text(), Describe(status)
			);
			return;
		}
		if (!Supervisor_.StartOnDemand(plan)) {
			Universe_.Destroy(world);
			return;
		}
		Demand.push_back(DemandHost{plan.Name, destination, {}, false});
	}

	void Driver::SettleDemandHosts(double now) {
		std::erase_if(Demand, [this, now](const DemandHost &demand) {
			const HostStatus status = Supervisor_.StatusOf(demand.Host);
			// One that holds nothing could not build its world.
			if (status.State != HostState::Failed && !status.Worlds.empty()) {
				// A barrier that did not complete may not have applied the world's
				// last traffic, so the request waits for one that did.
				if (!demand.Retiring || Stats.TickExchangeFailed) {
					return false;
				}
				if (!demand.Waiting.empty() || status.ArrivalsUnread) {
					// Somebody is on the way to a world that thought it was done.
					Supervisor_.KeepRunning(demand.Host);
					return false;
				}
				ENGINE_INFO("on-demand host '{}' retired.", demand.Host.Text());
			}

			// The name is free again from here, so the next teleport to it starts
			// another host.
			Stats.DeliveriesDropped += demand.Waiting.size();
			Supervisor_.Dismiss(demand.Host, now);
			if (const WorldId world = Universe_.Find(demand.World); Universe_.HostOf(world) == demand.Host) {
				Universe_.Destroy(world);
			}
			Universe_.ForgetPresentationHost(demand.Host);
			return true;
		});
	}

	PresentationPumpResult Driver::PumpPresentation(double now) {
		ENGINE_PROFILE_CAT("Driver::PumpPresentation", core::ProfileCategory::Render);
		PresentationPumpResult result;
		(void)Supervisor_.Pump(now);
		const uint64_t totalDrops = Supervisor_.PresentationDropped();
		result.Dropped = totalDrops - ObservedPresentationDrops;
		ObservedPresentationDrops = totalDrops;
		for (const auto host : Supervisor_.TakeReplacedPresentationHosts()) {
			Universe_.RetirePresentationHost(host);
		}
		for (const auto &host : Supervisor_.Hosts()) {
			if (!host.Linked) Universe_.RetirePresentationHost(host.Name);
		}
		for (const auto &incoming : Supervisor_.TakePresentationDirectories()) {
			if (Universe_.ApplyPresentationDirectory(incoming.Host, incoming.Directory) !=
				PresentationStatus::Ok) {
				result.Refused++;
			}
		}
		for (const HostPresentation &incoming : Supervisor_.TakePresentationTraffic()) {
			if (Universe_.IngestPresentation(incoming.Host, incoming.Message) == PresentationStatus::Ok) {
				result.Accepted++;
				result.AcceptedPayloadBytes += incoming.Message.Payload.size();
			} else {
				result.Refused++;
			}
		}
		bool routesReady = true;
		for (const auto &host : Supervisor_.Hosts()) {
			if (Supervisor_.WantsPresentationRoutes(host.Name)) {
				routesReady = Supervisor_.PublishPresentationRoutes(
								  host.Name, Universe_.PresentationRoutesFor(host.Name)
							  ) &&
							  routesReady;
			}
		}
		// Keep the bounded image queue owned by the bus until route control is queued first.
		if (!routesReady) return result;
		for (const PresentationOutbound &outbound : Universe_.TakePresentationOutbound()) {
			if (Supervisor_.SendPresentation(outbound.Host, outbound.Message)) {
				result.Sent++;
				result.SentPayloadBytes += outbound.Message.Payload.size();
			} else {
				result.Dropped++;
			}
		}
		return result;
	}

	WorldStatus Driver::Present(WorldId id, float frameSeconds, float alpha) {
		if (Universe_.IsRemote(id)) {
			// A remote world draws in its own host, or does not draw at all.
			// Presenting it here would run its `PreRender` phase against an
			// empty store, which is a frame of nothing rather than an error and
			// is therefore worth refusing loudly.
			return WorldStatus::NoSuchWorld;
		}
		return Universe_.Present(id, frameSeconds, alpha);
	}

	void Driver::Stop() {
		Supervisor_.StopAll();
		Demand.clear();
	}
}
