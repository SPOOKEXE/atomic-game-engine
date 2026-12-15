// Finding a host for every world that has lost one or never had one.

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/world/Driver.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

namespace engine::world {

	namespace {
		// What a world is registered under while no host has it. Never the name of
		// one, so nothing sent to it can arrive anywhere.
		constexpr const char *UNPLACED = "host.none";

		constexpr double NOT_RUNNING = std::numeric_limits<double>::infinity();
	}

	void Driver::RegisterUnplaced(const std::vector<WorldSettings> &remote) {
		for (const WorldSettings &settings : remote) {
			WorldStatus status = WorldStatus::Ok;
			Universe_.CreateRemote(settings, core::Name(UNPLACED), &status);
			if (status != WorldStatus::Ok) {
				ENGINE_ERROR(
					"driver: could not register remote world '{}': {}", settings.Name.Text(), Describe(status)
				);
				continue;
			}
			Placed.push_back(PlacedWorld{settings.Name});
		}
	}

	void Driver::PlaceWorlds(double now) {
		ENGINE_PROFILE("driver place worlds");
		NotePlacementChanges(now);

		const bool waiting = std::any_of(Placed.begin(), Placed.end(), [](const PlacedWorld &world) {
			return !world.Host.IsValid() && !world.HeldDown;
		});
		if (waiting && HostsGathered(now)) {
			for (PlacedWorld &world : Placed) {
				if (!world.Host.IsValid() && !world.HeldDown) {
					PlaceWorld(world, now);
				}
			}
		}
		Supervisor_.SendGrants(now);
		for (PlacedWorld &world : Placed) {
			world.Reached = world.Host.IsValid() && Supervisor_.Holds(world.Host, world.Name);
		}
	}

	void Driver::NotePlacementChanges(double now) {
		for (const HostGrantRefusal &refusal : Supervisor_.TakeRefusals()) {
			for (PlacedWorld &world : Placed) {
				if (world.Name == refusal.World && world.Host == refusal.Host) {
					world.Refused.push_back(refusal.ProcessIndex);
					LoseHost(world, now);
				}
			}
		}

		for (PlacedWorld &world : Placed) {
			if (!world.Host.IsValid()) {
				continue;
			}
			const HostStatus host = Supervisor_.StatusOf(world.Host);
			if (host.ProcessIndex != world.ProcessIndex || host.State == HostState::Failed) {
				LoseHost(world, now);
				continue;
			}
			if (host.Restarts != world.Restarts) {
				// Back on the same host, which still counts: it is the world that
				// is being judged, not the host.
				world.Restarts = host.Restarts;
				if (world.Reached) world.Losses = CountHostLoss(world.Losses, now - world.Since);
				world.Since = NOT_RUNNING;
			}
			if (std::isinf(world.Since) && host.Ready && !host.Building &&
				Supervisor_.Holds(world.Host, world.Name)) {
				world.Since = now;
			}
		}
	}

	void Driver::LoseHost(PlacedWorld &world, double now) {
		if (world.Reached) world.Losses = CountHostLoss(world.Losses, now - world.Since);
		ENGINE_WARN("world '{}' has lost host '{}'.", world.Name.Text(), world.Host.Text());
		Supervisor_.Withdraw(world.Host, world.Name);

		// Not left under the old name: a host that joins under it later must not
		// speak for a world it was never given.
		(void)Universe_.MoveRemote(Universe_.Find(world.Name), core::Name(UNPLACED));
		world.Host = {};
		world.Since = NOT_RUNNING;
		world.WaitingSince = now;
		world.Announced = false;
	}

	bool Driver::HostsGathered(double now) {
		if (Gathered || !Settings_.Placement.OnJoin) {
			return true;
		}
		if (GatheringSince < 0.0) {
			GatheringSince = now;
		}
		const std::vector<HostStatus> hosts = Supervisor_.Hosts();
		const auto joined = std::count_if(hosts.begin(), hosts.end(), [](const HostStatus &host) {
			return host.Joined && host.State == HostState::Running;
		});
		Gathered = joined >= static_cast<std::ptrdiff_t>(Settings_.Placement.GatherHosts) ||
				   now - GatheringSince >= Settings_.Placement.GatherSeconds;
		return Gathered;
	}

	std::vector<PlacementHost> Driver::CandidatesFor(const PlacedWorld &world) const {
		std::vector<PlacementHost> candidates;
		for (const HostStatus &host : Supervisor_.Hosts()) {
			const bool refused = std::find(world.Refused.begin(), world.Refused.end(), host.ProcessIndex) !=
								 world.Refused.end();

			// An on-demand host ends when its own world empties, so it is nowhere
			// to keep another one.
			if (host.State != HostState::Running || !host.Linked || host.OnDemand || refused) {
				continue;
			}
			PlacementHost &candidate = candidates.emplace_back();
			candidate.Name = host.Name;
			candidate.Worlds = static_cast<uint32_t>(host.Worlds.size());
			candidate.Capacity = host.Joined ? host.Capacity : std::max(Settings_.Hosts.WorldsPerHost, 1u);
			candidate.Milliseconds = host.Milliseconds;
			candidate.Exclusive =
				std::any_of(host.Worlds.begin(), host.Worlds.end(), [this](core::Name held) {
					return Universe_.SettingsOf(Universe_.Find(held)).IsolationLevel == Isolation::Dedicated;
				});
		}
		return candidates;
	}

	void Driver::PlaceWorld(PlacedWorld &world, double now) {
		const WorldId id = Universe_.Find(world.Name);
		PlacementInputs inputs;
		inputs.IsolationLevel = Universe_.SettingsOf(id).IsolationLevel;
		inputs.Losses = world.Losses;
		inputs.LossLimit = Settings_.Placement.LossLimit;
		inputs.CanSpawn = Settings_.Placement.SpawnAfterSeconds >= 0.0 &&
						  now - world.WaitingSince >= Settings_.Placement.SpawnAfterSeconds;

		Placement decided = DecidePlacement(inputs, CandidatesFor(world));
		if (decided.Action == PlacementAction::Spawn) {
			const core::Name host("host.local." + std::to_string(LocalLaunches++));
			if (!Supervisor_.StartEmpty(host)) {
				// Asked again after another wait, not every tick.
				world.WaitingSince = now;
				return;
			}
			decided = {PlacementAction::Place, host};
		}

		switch (decided.Action) {
		case PlacementAction::Place: {
			if (Universe_.MoveRemote(id, decided.Host) != WorldStatus::Ok ||
				!Supervisor_.Grant(decided.Host, world.Name)) {
				return;
			}
			const HostStatus host = Supervisor_.StatusOf(decided.Host);
			world.Host = decided.Host;
			world.ProcessIndex = host.ProcessIndex;
			world.Restarts = host.Restarts;
			ENGINE_INFO(
				"world '{}' goes to host '{}', {}",
				world.Name.Text(),
				decided.Host.Text(),
				Supervisor_.CheckpointTick(world.Name) == 0 ? "built from the game" : "from its checkpoint"
			);
			return;
		}
		case PlacementAction::HoldDown:
			world.HeldDown = true;
			ENGINE_ERROR(
				"world '{}' has lost {} hosts in a row and is held down.", world.Name.Text(), world.Losses
			);
			return;
		case PlacementAction::Wait:
		case PlacementAction::Spawn:
			if (!world.Announced) {
				world.Announced = true;
				ENGINE_WARN("world '{}' waits for a host with room.", world.Name.Text());
			}
			return;
		}
	}

	std::vector<WorldPlacement> Driver::Placements() const {
		std::vector<WorldPlacement> found;
		found.reserve(Placed.size());
		for (const PlacedWorld &world : Placed) {
			found.push_back(
				{world.Name,
				 world.Host,
				 !std::isinf(world.Since),
				 world.HeldDown,
				 world.Losses,
				 Supervisor_.CheckpointTick(world.Name)}
			);
		}
		return found;
	}
}
