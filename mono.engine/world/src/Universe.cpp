#include "BusRouter.hpp"
#include "UniverseProfiling.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/world/Universe.hpp>
#include <engine/world/WallClock.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace engine::world {

	void ReportWorkerSchedulerTimings(
		World &world,
		std::span<const ecs::Scheduler::Timing> timings,
		float worldMilliseconds,
		const std::array<float, 3> &tickPhaseMilliseconds
	) {
		float systemsMilliseconds = 0.0f;
		for (const ecs::Scheduler::Timing &timing : timings) {
			systemsMilliseconds += timing.Milliseconds;
		}

		const std::string_view worldName = world.Name().Text();
		core::FrameGraph::ReportedScope worldScope(
			worldName.empty() ? std::string_view("world") : worldName,
			core::ProfileCategory::ECS,
			worldMilliseconds
		);
		constexpr std::array<std::string_view, 3> phaseNames{"tick setup", "tick prepare", "tick commit"};
		const auto reportTickPhase = [&](WorldProfiling::Phase phase) {
			if (tickPhaseMilliseconds[phase] > 0.0f) {
				core::FrameGraph::Report(
					phaseNames[phase], core::ProfileCategory::Simulation, tickPhaseMilliseconds[phase]
				);
			}
		};
		reportTickPhase(WorldProfiling::Setup);
		reportTickPhase(WorldProfiling::Prepare);
		{
			core::FrameGraph::ReportedScope systemsScope(
				"ecs.systems", core::ProfileCategory::ECS, systemsMilliseconds
			);

			for (uint8_t phaseIndex = 0; phaseIndex < static_cast<uint8_t>(ecs::Phase::Count); phaseIndex++) {
				const auto phase = static_cast<ecs::Phase>(phaseIndex);
				float phaseMilliseconds = 0.0f;
				for (const ecs::Scheduler::Timing &timing : timings) {
					if (timing.RunPhase == phase) {
						phaseMilliseconds += timing.Milliseconds;
					}
				}

				core::FrameGraph::ReportedScope phaseScope(
					ecs::GetPhaseName(phase), core::ProfileCategory::ECS, phaseMilliseconds
				);
				for (const ecs::Scheduler::Timing &timing : timings) {
					if (timing.RunPhase == phase) {
						core::FrameGraph::Report(
							timing.Name, core::ProfileCategory::ECS, timing.Milliseconds
						);
					}
				}
			}
		}
		reportTickPhase(WorldProfiling::Commit);
	}

	Universe::Universe(const UniverseSettings &settings)
		: Settings_(settings), Router(std::make_unique<BusRouter>()), Driver(std::this_thread::get_id()) {
		// The mailbox resource types need serialisers of their own - an outbox
		// holds a vector and a Name, neither of which survives being written as
		// its object representation.
		RegisterMailboxTypes();
	}

	Universe::~Universe() = default;

	bool Universe::IsOnDriverThread() const {
		return std::this_thread::get_id() == Driver;
	}

	void Universe::RequireDriverThread(const char *what) const {
		if (IsOnDriverThread()) {
			return;
		}

		// Aborts rather than throws, for the same reason the store's affinity
		// check does: by the time this fires the race has happened, and
		// unwinding would hand the corrupted state to whoever caught it.
		ENGINE_ERROR(
			"universe: {} called from a thread that is not the driver. Structural "
			"changes happen at the barrier, on one thread.",
			what
		);
		std::abort();
	}

	// The three lookups below live on WorldDirectory rather than here, because
	// the router does them too and two implementations of "which world is this"
	// would agree until the day one of them did not. A directory is a view over
	// `Registry` and `Hosts`, so building one costs two spans.

	World *Universe::Reach(WorldId id) {
		return WorldDirectory{Registry, Hosts}.Reach(id);
	}

	const World *Universe::Reach(WorldId id) const {
		return WorldDirectory{Registry, Hosts}.Reach(id);
	}

	// A world this heavy, and this many times heavier than every other world
	// together, ticks on the owning thread instead of a lane. On a lane its own
	// parallel loops (physics, particles, transforms) run inline, so a 100,000
	// body physics world loses the whole pool to save the few milliseconds the
	// light worlds beside it cost. Studio Play is the usual case: one heavy
	// server world, a light client replica and small demo worlds.
	constexpr float DOMINANT_WORLD_MILLISECONDS = 4.0f;
	constexpr float DOMINANT_WORLD_RATIO = 3.0f;

	// Lanes finish no sooner than the heaviest world or an even share of the
	// total, and each lane woken costs a handover. Overlap pays when what it
	// saves covers the floor for every lane it wakes, and never when one world
	// dominates (see DOMINANT_WORLD_MILLISECONDS).
	bool Universe::LanesPay(std::span<const unsigned> lanes, float total, float heaviest) const {
		const float others = total - heaviest;
		if (heaviest >= DOMINANT_WORLD_MILLISECONDS && heaviest >= others * DOMINANT_WORLD_RATIO) {
			return false;
		}
		// Distinct lanes, by mask while they fit in one; past that every entry
		// is counted, which only overstates the cost.
		uint64_t seen = 0;
		size_t woken = 0;
		for (const unsigned lane : lanes) {
			if (lane >= LaneCount) continue;
			if (lane < 64) {
				if ((seen & (uint64_t{1} << lane)) != 0) continue;
				seen |= uint64_t{1} << lane;
			}
			woken++;
		}
		const float overlapped = std::max(heaviest, woken > 0 ? total / static_cast<float>(woken) : total);
		return total - overlapped >= Settings_.WorldParallelFloorMilliseconds * static_cast<float>(woken);
	}

	void Universe::RefreshLanes(unsigned laneCount) {
		ENGINE_PROFILE_CAT("Universe::RefreshLanes", engine::core::ProfileCategory::Simulation);
		if (laneCount != LaneCount) {
			LaneCount = laneCount;
			LaneByWorld.assign(Registry.size(), INVALID_LANE);
		} else {
			LaneByWorld.resize(Registry.size(), INVALID_LANE);
		}

		if (laneCount == 0) {
			std::fill(LaneByWorld.begin(), LaneByWorld.end(), INVALID_LANE);
			return;
		}

		LaneLoads.resize(laneCount);
		std::fill(LaneLoads.begin(), LaneLoads.end(), size_t{0});
		for (size_t index = 0; index < Registry.size(); index++) {
			const bool local =
				Registry[index] != nullptr && (index >= Hosts.size() || !Hosts[index].IsValid());
			if (!local) {
				LaneByWorld[index] = INVALID_LANE;
				continue;
			}
			if (LaneByWorld[index] < laneCount) {
				LaneLoads[LaneByWorld[index]]++;
			}
		}

		for (size_t index = 0; index < Registry.size(); index++) {
			const bool local =
				Registry[index] != nullptr && (index >= Hosts.size() || !Hosts[index].IsValid());
			if (!local || LaneByWorld[index] < laneCount) {
				continue;
			}

			const auto lightest = std::min_element(LaneLoads.begin(), LaneLoads.end());
			const unsigned lane = static_cast<unsigned>(std::distance(LaneLoads.begin(), lightest));
			LaneByWorld[index] = lane;
			(*lightest)++;
		}
	}

	WorldId Universe::Adopt(const WorldSettings &settings, core::Name host) {
		// A hole from a destroyed world is reused, so a universe that creates
		// and destroys instanced subareas all day does not grow its registry
		// forever. Handles are not recycled into stale references because a
		// destroyed world's handle stops resolving the moment its slot is null.
		Hosts.resize(Registry.size());

		for (size_t index = 0; index < Registry.size(); index++) {
			if (Registry[index] == nullptr) {
				return AdoptAt(settings, host, index);
			}
		}

		Registry.emplace_back();
		Hosts.emplace_back();
		return AdoptAt(settings, host, Registry.size() - 1);
	}

	WorldId Universe::AdoptAt(const WorldSettings &settings, core::Name host, size_t index) {
		if (index >= WorldId::INVALID || index >= Registry.size() || Registry[index] != nullptr) return {};
		const WorldId id{static_cast<uint32_t>(index)};
		Registry[index] = std::make_unique<World>(id, settings);
		if (Settings_.WallClockEpoch >= 0.0) {
			Registry[index]->Store_.SetResource(WallClock{Settings_.WallClockEpoch, LastClockSample, 0, 0});
		}
		Registry[index]->ClockSample = LastClockSample;
		Registry[index]->StampWallClock();
		Hosts[index] = host;
		if (host.IsValid()) Registry[index]->SetState(WorldState::Remote);
		RefreshLanes(parallel::Jobs::PinnedWorkerCount());
		return id;
	}

	WorldId Universe::Create(const WorldSettings &settings, WorldStatus *status) {
		RequireDriverThread("Create");
		NoteGlobalMutation();

		const auto report = [status](WorldStatus value) {
			if (status != nullptr) {
				*status = value;
			}
		};

		if (!settings.Name.IsValid() || settings.Name.Text().empty()) {
			// Everything that crosses a boundary addresses a world by name, so
			// a world without one cannot be reached by anything outside it.
			report(WorldStatus::NoName);
			return WorldId{};
		}

		if (const WorldId existing = Find(settings.Name); existing.IsValid()) {
			report(WorldStatus::NameTaken);
			return existing;
		}

		if (Ticking) {
			// Queued rather than applied. A registry that grew underneath a
			// running batch would move the very worlds the batch is iterating.
			Control control;
			control.What = Control::Kind::Create;
			control.Settings = settings;
			Pending.push_back(control);

			report(WorldStatus::Ok);
			return WorldId{};
		}

		report(WorldStatus::Ok);
		return Adopt(settings);
	}

	WorldId Universe::CreateRemote(const WorldSettings &settings, core::Name host, WorldStatus *status) {
		RequireDriverThread("CreateRemote");
		NoteGlobalMutation();

		const auto report = [status](WorldStatus value) {
			if (status != nullptr) {
				*status = value;
			}
		};

		if (!settings.Name.IsValid() || settings.Name.Text().empty()) {
			report(WorldStatus::NoName);
			return WorldId{};
		}
		if (!host.IsValid()) {
			// A remote world with no host is a name the driver can address and
			// can never reach, which is worse than not having it.
			report(WorldStatus::NoName);
			return WorldId{};
		}

		if (const WorldId existing = Find(settings.Name); existing.IsValid()) {
			report(WorldStatus::NameTaken);
			return existing;
		}

		if (Ticking) {
			Control control;
			control.What = Control::Kind::Create;
			control.Settings = settings;
			control.Host = host;
			Pending.push_back(control);

			report(WorldStatus::Ok);
			return WorldId{};
		}

		report(WorldStatus::Ok);
		return Adopt(settings, host);
	}

	core::Name Universe::HostOf(WorldId id) const {
		return WorldDirectory{Registry, Hosts}.HostOf(id);
	}

	bool Universe::IsRemote(WorldId id) const {
		return HostOf(id).IsValid();
	}

	WorldStatus Universe::MoveRemote(WorldId id, core::Name host) {
		RequireDriverThread("MoveRemote");
		NoteGlobalMutation();
		if (RetainedMutation(id) || Ticking || TickExchangeFrameOpen()) return WorldStatus::Busy;
		if (!host.IsValid()) return WorldStatus::NoName;
		if (!IsRemote(id)) return WorldStatus::NoSuchWorld;
		if (Hosts[id.Index] == host) return WorldStatus::Ok;

		// What the old host published for it is gone with the old host. The new
		// one publishes its own when it has built the world.
		PresentationMessages.RemoveWorld(NameOf(id));
		Hosts[id.Index] = host;
		return WorldStatus::Ok;
	}

	WorldStatus Universe::Destroy(WorldId id) {
		RequireDriverThread("Destroy");
		NoteGlobalMutation();
		if (RetainedMutation(id)) return WorldStatus::Busy;

		if (Reach(id) == nullptr) {
			return WorldStatus::NoSuchWorld;
		}

		if (Ticking) {
			Control control;
			control.What = Control::Kind::Destroy;
			control.Target = id;
			Pending.push_back(control);
			return WorldStatus::Ok;
		}

		PresentationMessages.RemoveWorld(NameOf(id));
		Router->RemoveWorld(id, NameOf(id));
		Registry[id.Index].reset();
		if (id.Index < LaneByWorld.size()) {
			LaneByWorld[id.Index] = INVALID_LANE;
		}
		if (id.Index < Hosts.size()) {
			Hosts[id.Index] = core::Name{};
		}
		return WorldStatus::Ok;
	}

	WorldStatus Universe::SetState(WorldId id, WorldState state) {
		RequireDriverThread("SetState");
		NoteGlobalMutation();
		if (RetainedMutation(id)) return WorldStatus::Busy;

		World *world = Reach(id);
		if (world == nullptr) {
			return WorldStatus::NoSuchWorld;
		}

		if (Ticking) {
			Control control;
			control.What = Control::Kind::SetState;
			control.Target = id;
			control.State = state;
			Pending.push_back(control);
			return WorldStatus::Ok;
		}

		ApplyState(id, state);
		return WorldStatus::Ok;
	}

	bool Universe::OnState(std::function<void(WorldId, ecs::Store &, WorldState)> observer) {
		RequireDriverThread("OnState");
		if (Ticking || !observer || StateObservers.size() >= 16) return false;
		StateObservers.push_back(std::move(observer));
		return true;
	}

	void Universe::ApplyState(WorldId id, WorldState state) {
		World *world = Reach(id);
		if (!world) return;
		const auto before = world->State();
		world->SetState(state);
		if (world->State() == before || IsRemote(id)) return;
		world->Storage().BindToCallingThread();
		// Reuse the structural queue while stores are borrowed. An observer may
		// request a later transition but cannot destroy this store mid-notification.
		struct NotificationGuard {
			bool &Ticking;
			~NotificationGuard() {
				Ticking = false;
			}
		} guard{Ticking};
		Ticking = true;
		for (const auto &observer : StateObservers)
			observer(id, world->Storage(), world->State());
	}

	WorldStatus Universe::Recover(WorldId id) {
		RequireDriverThread("Recover");
		NoteGlobalMutation();
		if (RetainedMutation(id)) return WorldStatus::Busy;

		World *world = Reach(id);
		if (world == nullptr) {
			return WorldStatus::NoSuchWorld;
		}

		if (Ticking) {
			Control control;
			control.What = Control::Kind::Recover;
			control.Target = id;
			Pending.push_back(control);
			return WorldStatus::Ok;
		}

		PresentationMessages.RemoveWorld(world->Name());
		world->Recover();
		return WorldStatus::Ok;
	}

	void Universe::Apply(const Control &control) {
		switch (control.What) {
		case Control::Kind::Create:
			if (!Find(control.Settings.Name).IsValid()) {
				Adopt(control.Settings, control.Host);
			}
			break;

		case Control::Kind::Destroy:
			if (control.Target.IsValid() && control.Target.Index < Registry.size()) {
				PresentationMessages.RemoveWorld(NameOf(control.Target));
				Router->RemoveWorld(control.Target, NameOf(control.Target));
				Registry[control.Target.Index].reset();
				if (control.Target.Index < LaneByWorld.size()) {
					LaneByWorld[control.Target.Index] = INVALID_LANE;
				}
				if (control.Target.Index < Hosts.size()) {
					Hosts[control.Target.Index] = core::Name{};
				}
			}
			break;

		case Control::Kind::SetState:
			ApplyState(control.Target, control.State);
			break;

		case Control::Kind::Recover:
			if (World *world = Reach(control.Target); world != nullptr) {
				PresentationMessages.RemoveWorld(world->Name());
				world->Recover();
			}
			break;
		}
	}

	void Universe::DrainControls() {
		if (Pending.empty()) {
			return;
		}

		// Taken by move before replaying, because applying one may queue
		// another - a create whose settings name a world that is also being
		// destroyed this barrier.
		std::vector<Control> controls;
		controls.swap(Pending);

		for (const Control &control : controls) {
			Apply(control);
		}
	}

	void Universe::SetAbsentDestinationHandler(std::function<void(core::Name)> handler) {
		RequireDriverThread("SetAbsentDestinationHandler");
		AbsentDestination = std::move(handler);
	}

	void Universe::RouteBarrier() {
		// Asked before the router walks the registry, because an answer adds to it.
		if (AbsentDestination && !Settings_.Federated) {
			for (const core::Name name : Router->AbsentDestinations(WorldDirectory{Registry, Hosts})) {
				AbsentDestination(name);
			}
		}

		const BarrierCounts barrier = Router->Route(WorldDirectory{Registry, Hosts}, Settings_);
		Stats.BusOperations = barrier.BusOperations;
		Stats.Deliveries = barrier.Deliveries;
	}

	WorldId Universe::Find(core::Name name) const {
		return WorldDirectory{Registry, Hosts}.Find(name);
	}

	size_t Universe::Count() const {
		size_t count = 0;
		for (const auto &world : Registry) {
			if (world != nullptr) {
				count++;
			}
		}
		return count;
	}

	size_t Universe::CountInState(WorldState state) const {
		size_t count = 0;
		for (const auto &world : Registry) {
			if (world != nullptr && world->State() == state) {
				count++;
			}
		}
		return count;
	}

	std::vector<WorldId> Universe::Worlds() const {
		std::vector<WorldId> handles;
		for (size_t index = 0; index < Registry.size(); index++) {
			if (Registry[index] != nullptr) {
				handles.push_back(WorldId{static_cast<uint32_t>(index)});
			}
		}
		return handles;
	}

	void Universe::EachWorld(const std::function<void(WorldId)> &body) const {
		for (size_t index = 0; index < Registry.size(); index++) {
			if (Registry[index] != nullptr) {
				body(WorldId{static_cast<uint32_t>(index)});
			}
		}
	}

	core::Name Universe::NameOf(WorldId id) const {
		const World *world = Reach(id);
		return world == nullptr ? core::Name{} : world->Name();
	}

	WorldSettings Universe::SettingsOf(WorldId id) const {
		const World *world = Reach(id);
		return world == nullptr ? WorldSettings{} : world->Settings();
	}

	WorldStatus Universe::Reconfigure(WorldId id, const WorldSettings &settings) {
		RequireDriverThread("Reconfigure");
		NoteGlobalMutation();
		if (RetainedMutation(id)) return WorldStatus::Busy;
		World *world = Reach(id);
		if (world == nullptr) {
			return WorldStatus::NoSuchWorld;
		}
		world->Reconfigure(settings);
		return WorldStatus::Ok;
	}

	WorldStatus Universe::Rename(WorldId id, core::Name name) {
		return Rename(id, name, {});
	}

	WorldStatus Universe::Rename(WorldId id, core::Name name, std::span<const PresentationAddress> retiring) {
		RequireDriverThread("Rename");
		NoteGlobalMutation();
		if (RetainedMutation(id)) return WorldStatus::Busy;
		World *world = Reach(id);
		if (world == nullptr) return WorldStatus::NoSuchWorld;
		if (!name.IsValid()) return WorldStatus::NoName;
		if (name == world->Name()) return WorldStatus::Ok;
		if (Find(name).IsValid()) return WorldStatus::NameTaken;
		if (Ticking || TickExchangeFrameOpen() || Settings_.Federated || !Router->RenameReady() ||
			!PresentationMessages.CanRetireWorld(world->Name(), retiring))
			return WorldStatus::Busy;

		for (size_t index = 0; index < Registry.size(); ++index) {
			if (Registry[index] == nullptr) continue;
			if (IsRemote(WorldId(static_cast<uint32_t>(index)))) return WorldStatus::Busy;
			ecs::Store &store = Registry[index]->Storage();
			store.BindToCallingThread();
			if (const Outbox *outbox = store.Resource<Outbox>(); outbox && !outbox->Pending.empty())
				return WorldStatus::Busy;
			if (const Inbox *inbox = store.Resource<Inbox>(); inbox && !inbox->Arrived.empty())
				return WorldStatus::Busy;
		}
		if (HasTickExchangeEndpoints()) return WorldStatus::Busy;
		world->Rename(name);
		PresentationMessages.RetireWorld(retiring);
		return WorldStatus::Ok;
	}

	bool Universe::TakeReplicationTick(WorldId id) {
		RequireDriverThread("TakeReplicationTick");
		NoteGlobalMutation();
		if (RetainedMutation(id)) return false;
		World *world = Reach(id);
		return world != nullptr && world->TakeReplicationTick();
	}

	WorldStatus Universe::SetRenderingProfile(WorldId id, core::Name profile) {
		RequireDriverThread("SetRenderingProfile");
		NoteGlobalMutation();
		if (RetainedMutation(id)) return WorldStatus::Busy;
		World *world = Reach(id);
		if (world == nullptr) {
			return WorldStatus::NoSuchWorld;
		}
		world->SetRenderingProfile(profile);
		return WorldStatus::Ok;
	}

	WorldState Universe::StateOf(WorldId id) const {
		const World *world = Reach(id);
		return world == nullptr ? WorldState::Suspended : world->State();
	}

	float Universe::AlphaOf(WorldId id) const {
		const World *world = Reach(id);
		return world == nullptr ? 0.0f : world->Alpha();
	}

	WorldStatistics Universe::StatisticsOf(WorldId id) const {
		const World *world = Reach(id);
		return world == nullptr ? WorldStatistics{} : world->Statistics();
	}

	double Universe::SecondsUntilNextTick() const {
		double soonest = std::numeric_limits<double>::infinity();
		for (const auto &world : Registry) {
			if (world != nullptr) soonest = std::min(soonest, world->SecondsUntilTick());
		}
		return soonest;
	}

	void Universe::SetMode(ExecutionMode mode) {
		RequireDriverThread("SetMode");
		NoteGlobalMutation();
		Settings_.Mode = mode;
	}

	void Universe::BudgetCatchUp(float frameSeconds) {
		const size_t lanes = LaneLoads.size();
		CatchUpByLane.assign(lanes + 1, Settings_.MaximumCatchUpTicks);
		if (!(Settings_.CatchUpShare > 0.0f)) return;
		std::vector<float> cost(lanes + 1);
		for (size_t index = 0; index < Registry.size(); index++)
			if (Registry[index] != nullptr)
				cost[std::min<size_t>(LaneByWorld[index], lanes)] +=
					Registry[index]->Statistics().LastTickMilliseconds;
		const float budget = std::max(frameSeconds, 0.0f) * 1000.0f * Settings_.CatchUpShare;
		for (size_t lane = 0; lane <= lanes; lane++)
			if (cost[lane] * static_cast<float>(Settings_.MaximumCatchUpTicks) > budget)
				CatchUpByLane[lane] = std::max(static_cast<int>(budget / cost[lane]), 1);
	}

	int Universe::CatchUpLimit(size_t index) const {
		return CatchUpByLane[std::min<size_t>(LaneByWorld[index], CatchUpByLane.size() - 1)];
	}

	void Universe::SetMaximumCatchUpTicks(int ticks) {
		RequireDriverThread("SetMaximumCatchUpTicks");
		NoteGlobalMutation();
		Settings_.MaximumCatchUpTicks = std::max(ticks, 1);
	}

	void Universe::SetWorldParallelFloorMilliseconds(float milliseconds) {
		RequireDriverThread("SetWorldParallelFloorMilliseconds");
		NoteGlobalMutation();
		Settings_.WorldParallelFloorMilliseconds = std::max(milliseconds, 0.0f);
	}

	void Universe::SetBusBudgetPerTick(uint32_t budget) {
		RequireDriverThread("SetBusBudgetPerTick");
		NoteGlobalMutation();
		Settings_.BusBudgetPerTick = budget;
	}

	void Universe::SetChannelQueueLimit(uint32_t limit) {
		RequireDriverThread("SetChannelQueueLimit");
		NoteGlobalMutation();
		Settings_.ChannelQueueLimit = limit;
	}

	void Universe::SetChannelsPerWorld(uint32_t channels) {
		RequireDriverThread("SetChannelsPerWorld");
		NoteGlobalMutation();
		Settings_.ChannelsPerWorld = channels;
	}

	// --- the buses, which BusRouter owns -----------------------------------
	//
	// The thread check stays on this side. It is a rule about who may call a
	// universe, and a router repeating it would be enforcing a rule it cannot
	// see the reason for.

	std::span<const Envelope> Universe::LastTraffic() const {
		return Router->LastTraffic();
	}

	size_t Universe::IngestTraffic(core::Name host, std::span<const Envelope> traffic) {
		RequireDriverThread("IngestTraffic");
		NoteGlobalMutation();
		return Router->Ingest(host, traffic, WorldDirectory{Registry, Hosts});
	}

	std::span<const RemoteDelivery> Universe::Outbound() const {
		return Router->Outbound();
	}

	std::vector<RemoteDelivery> Universe::TakeOutbound() {
		RequireDriverThread("TakeOutbound");
		NoteGlobalMutation();
		return Router->TakeOutbound();
	}

	bool Universe::Deliver(core::Name world, const Delivery &delivery) {
		RequireDriverThread("Deliver");
		NoteGlobalMutation();
		return Router->QueueDelivery(Find(world), delivery, WorldDirectory{Registry, Hosts}, Settings_);
	}

	void Universe::InjectTraffic(std::vector<Envelope> traffic) {
		RequireDriverThread("InjectTraffic");
		NoteGlobalMutation();
		Router->Inject(std::move(traffic));
	}

	size_t Universe::SubscriberCount(core::Name topic) const {
		return Router->SubscriberCount(topic);
	}

	BusStatus Universe::Peek(BusKind bus, core::Name key, std::vector<std::byte> *value) const {
		return Router->Peek(bus, key, value);
	}

	std::vector<SharedStoreEntry> Universe::SharedStoreEntries(BusKind store) const {
		RequireDriverThread("SharedStoreEntries");
		return Router->SharedStoreEntries(store);
	}

	BusStatus Universe::SetSharedStoreValue(BusKind store, core::Name key, std::span<const std::byte> value) {
		RequireDriverThread("SetSharedStoreValue");
		NoteGlobalMutation();
		return Router->SetSharedStoreValue(store, key, value);
	}

	BusStatus Universe::RemoveSharedStoreValue(BusKind store, core::Name key) {
		RequireDriverThread("RemoveSharedStoreValue");
		NoteGlobalMutation();
		return Router->RemoveSharedStoreValue(store, key);
	}

	BusStatus Universe::ReplaceSharedStoreEntries(BusKind store, std::span<const SharedStoreEntry> entries) {
		RequireDriverThread("ReplaceSharedStoreEntries");
		NoteGlobalMutation();
		return Router->ReplaceSharedStoreEntries(store, entries);
	}

	// --- snapshots ---------------------------------------------------------

	namespace {
		// Recognises a universe snapshot before anything else is read.
		constexpr uint64_t UNIVERSE_MAGIC = 0x5649'4E55'4F4E'4F4Dull;

		// Recognises one world saved on its own.
		constexpr uint64_t WORLD_MAGIC = 0x444C'5257'4F4E'4F4Dull;
	}

	bool Universe::Save(core::ByteWriter &writer) const {
		return SaveInternal(writer, {}, nullptr);
	}

	bool Universe::SaveForComparison(core::ByteWriter &writer, std::vector<core::Name> &leftOut) const {
		return SaveInternal(writer, {}, nullptr, &leftOut);
	}

	bool Universe::WriteWorld(
		core::ByteWriter &writer,
		const World &world,
		core::Name host,
		std::vector<std::byte> *storeCopy,
		std::vector<core::Name> *leftOut
	) {
		writer.WriteName(world.Name());
		writer.WriteDouble(world.Settings().TickRate);
		writer.WriteDouble(world.Settings().IdleTickRate);
		writer.WriteDouble(world.Settings().PhysicsTickRate);
		writer.WriteDouble(world.Settings().ReplicationTickRate);
		writer.WriteDouble(world.Settings().ScriptTickRate);
		writer.WriteDouble(world.Settings().GlobalSimulatedNetworkLatency);
		writer.WriteUInt8(static_cast<uint8_t>(world.Settings().IsolationLevel));
		writer.WriteUInt32(world.Settings().FaultLimit);
		writer.WriteName(world.Settings().RenderingProfile);
		writer.WriteUInt8(static_cast<uint8_t>(world.State()));

		writer.WriteName(host);

		const auto clock = world.Timestep.Capture();
		core::FixedTimestep checkedClock;
		if (!checkedClock.Restore(clock) || !std::isfinite(world.ReplicationAccumulator) ||
			world.ReplicationAccumulator < 0.0) {
			return false;
		}
		writer.WriteDouble(clock.Rate);
		writer.WriteDouble(clock.Accumulator);
		writer.WriteUInt64(clock.Ticks);
		writer.WriteUInt64(clock.DroppedTicks);
		writer.WriteDouble(world.ReplicationAccumulator);
		writer.WriteBool(world.ReplicationPending);
		writer.WriteBool(world.HoldingChanges);
		writer.WriteUInt64(world.Stats.ReplicationTicks);
		writer.WriteUInt32(world.Stats.Faults);
		writer.WriteUInt32(world.ConsecutiveFaults);

		// Length-prefixed, so a reader that does not understand a world can
		// skip it rather than losing its place in the stream.
		core::ByteWriter storage(0, writer.Remaining());
		const ecs::Store &store = const_cast<World &>(world).Storage();
		if (!(leftOut == nullptr ? store.Save(storage) : store.SaveForComparison(storage, *leftOut))) {
			return false;
		}
		writer.WriteUInt32(static_cast<uint32_t>(storage.Size()));
		writer.WriteRaw(storage.Bytes().data(), storage.Size());
		if (storeCopy != nullptr) *storeCopy = storage.TakeBytes();
		return true;
	}

	bool Universe::SaveInternal(
		core::ByteWriter &writer,
		core::Name affected,
		std::vector<std::byte> *affectedStore,
		std::vector<core::Name> *leftOut
	) const {
		RequireDriverThread("Save");
		if (Ticking) return false;

		writer.WriteUInt64(UNIVERSE_MAGIC);
		writer.WriteUInt32(SNAPSHOT_VERSION);

		writer.WriteUInt8(static_cast<uint8_t>(Settings_.Mode));
		writer.WriteInt32(Settings_.MaximumCatchUpTicks);
		writer.WriteUInt32(Settings_.BusBudgetPerTick);
		writer.WriteBool(Settings_.Federated);
		writer.WriteUInt32(Settings_.ChannelQueueLimit);
		writer.WriteUInt32(Settings_.ChannelsPerWorld);

		// --- worlds ---
		writer.WriteUInt32(static_cast<uint32_t>(Count()));
		for (size_t index = 0; index < Registry.size(); index++) {
			const auto &world = Registry[index];
			if (world == nullptr) {
				continue;
			}

			// The host holding it, or an invalid Name for a world this process
			// holds. Without it a restored driver would bring every remote
			// world back as a local one - with an empty store, ticking, and
			// answering for a world that is still running somewhere else.
			const core::Name host = index < Hosts.size() ? Hosts[index] : core::Name{};
			const bool wanted = affectedStore != nullptr && world->Name() == affected;
			if (!WriteWorld(writer, *world, host, wanted ? affectedStore : nullptr, leftOut)) {
				return false;
			}
		}

		// --- buses ---
		Router->WriteBuses(writer, WorldDirectory{Registry, Hosts});

		return true;
	}

	bool Universe::Load(core::ByteReader &reader) {
		RequireDriverThread("Load");
		NoteGlobalMutation();
		if (RetainedSourceRevision != 0) {
			RetentionViolation = true;
			return false;
		}
		return LoadInternal(reader, nullptr, {});
	}

	uint64_t Universe::MutationRevision() const noexcept {
		RequireDriverThread("MutationRevision");
		return GlobalMutationRevision;
	}

	void Universe::NoteGlobalMutation() noexcept {
		if (GlobalMutationRevision != UINT64_MAX) ++GlobalMutationRevision;
	}

	bool Universe::StageReplacement(
		const Universe &live, core::Name affected, size_t byteLimit, std::vector<std::byte> *affectedStore
	) {
		RequireDriverThread("StageReplacement");
		live.RequireDriverThread("StageReplacement source");
		const uint64_t revision = live.MutationRevision();
		core::ByteWriter bytes(0, byteLimit);
		if (!live.SaveInternal(bytes, affected, affectedStore)) return false;
		core::ByteReader reader(bytes.Bytes());
		return LoadReplacement(reader, live, affected, revision) && reader.Remaining() == 0;
	}

	bool Universe::LoadReplacement(
		core::ByteReader &reader, const Universe &live, core::Name affected, uint64_t sourceRevision
	) {
		if (&live == this || live.Ticking || live.TickExchangeFrameOpen() || RetainedSourceRevision != 0 ||
			live.RetainedSourceRevision != 0 || sourceRevision == UINT64_MAX ||
			live.MutationRevision() != sourceRevision)
			return false;
		RequireDriverThread("LoadReplacement");
		live.RequireDriverThread("LoadReplacement source");
		const WorldId target = live.Find(affected);
		for (const auto &control : live.Pending) {
			if ((control.What == Control::Kind::Create && control.Settings.Name == affected) ||
				(control.What != Control::Kind::Create && control.Target == target && target.IsValid()))
				return false;
		}
		NoteGlobalMutation();
		RetainedSourceRevision = sourceRevision;
		RetainedSource = &live;
		if (!LoadInternal(reader, &live, affected) || live.MutationRevision() != sourceRevision) {
			RetainedSourceRevision = 0;
			RetainedSource = nullptr;
			return false;
		}
		return true;
	}

	struct Universe::SavedWorld {
		WorldSettings Settings;
		WorldState State = WorldState::Active;
		core::Name Host;

		// Empty in a snapshot older than version 8, which did not carry one.
		std::optional<core::FixedTimestep::State> Clock;
		double ReplicationAccumulator = 0.0;
		bool ReplicationPending = false;
		bool HoldingChanges = false;
		uint64_t ReplicationTicks = 0;
		uint32_t Faults = 0;
		uint32_t ConsecutiveFaults = 0;
		std::vector<std::byte> Store;
	};

	bool Universe::ReadWorld(core::ByteReader &reader, uint32_t version, SavedWorld &saved) {
		saved.Settings.Name = reader.ReadName();
		saved.Settings.TickRate = reader.ReadDouble();
		saved.Settings.IdleTickRate = reader.ReadDouble();
		saved.Settings.PhysicsTickRate = reader.ReadDouble();
		saved.Settings.ReplicationTickRate = reader.ReadDouble();
		if (version >= 7) saved.Settings.ScriptTickRate = reader.ReadDouble();
		saved.Settings.GlobalSimulatedNetworkLatency = reader.ReadDouble();
		saved.Settings.IsolationLevel = static_cast<Isolation>(reader.ReadUInt8());
		saved.Settings.FaultLimit = reader.ReadUInt32();
		saved.Settings.RenderingProfile = reader.ReadName();

		saved.State = static_cast<WorldState>(reader.ReadUInt8());
		saved.Host = reader.ReadName();
		if (version >= 8) {
			core::FixedTimestep::State clock;
			clock.Rate = reader.ReadDouble();
			clock.Accumulator = reader.ReadDouble();
			clock.Ticks = reader.ReadUInt64();
			clock.DroppedTicks = reader.ReadUInt64();
			saved.Clock = clock;
			saved.ReplicationAccumulator = reader.ReadDouble();
			const uint8_t replicationPending = reader.ReadUInt8();
			const uint8_t holdingChanges = reader.ReadUInt8();
			saved.ReplicationTicks = reader.ReadUInt64();
			saved.Faults = reader.ReadUInt32();
			saved.ConsecutiveFaults = reader.ReadUInt32();
			if (!std::isfinite(saved.ReplicationAccumulator) || saved.ReplicationAccumulator < 0.0 ||
				replicationPending > 1 || holdingChanges > 1) {
				return false;
			}
			saved.ReplicationPending = replicationPending != 0;
			saved.HoldingChanges = holdingChanges != 0;
		}

		// The other side of the length prefix `WriteWorld` wrote. Checked
		// against what is left, because a length read out of a damaged buffer
		// is not a length.
		const uint32_t length = reader.ReadUInt32();
		if (reader.Failed() || length > reader.Remaining()) return false;
		saved.Store.resize(length);
		if (length != 0) reader.ReadRaw(saved.Store.data(), length);
		return !reader.Failed() && saved.Settings.Name.IsValid();
	}

	bool Universe::RestoreWorld(WorldId id, const SavedWorld &saved) {
		World *world = Reach(id);
		core::ByteReader reader(saved.Store);
		if (!world->Storage().Load(reader)) return false;
		if (saved.Clock) {
			if (!world->Timestep.Restore(*saved.Clock)) return false;
			world->ReplicationAccumulator = saved.ReplicationAccumulator;
			world->ReplicationPending = saved.ReplicationPending;
			world->HoldingChanges = saved.HoldingChanges;
			world->Stats.DroppedTicks = saved.Clock->DroppedTicks;
			world->Stats.ReplicationTicks = saved.ReplicationTicks;
			world->Stats.Faults = saved.Faults;
			world->ConsecutiveFaults = saved.ConsecutiveFaults;
		}
		ApplyState(id, saved.State);
		return true;
	}

	bool Universe::SaveWorld(WorldId id, core::ByteWriter &writer) const {
		RequireDriverThread("SaveWorld");
		const World *world = Reach(id);
		if (Ticking || TickExchangeFrameOpen() || world == nullptr || IsRemote(id)) return false;
		writer.WriteUInt64(WORLD_MAGIC);
		writer.WriteUInt32(SNAPSHOT_VERSION);
		return WriteWorld(writer, *world, {}, nullptr, nullptr);
	}

	WorldId Universe::LoadWorld(core::ByteReader &reader, core::Name expected) {
		RequireDriverThread("LoadWorld");
		NoteGlobalMutation();
		if (Ticking || TickExchangeFrameOpen()) return {};
		if (reader.ReadUInt64() != WORLD_MAGIC || reader.ReadUInt32() != SNAPSHOT_VERSION) {
			ENGINE_ERROR("universe: not a copy of a world this build can read.");
			return {};
		}

		SavedWorld saved;
		if (!ReadWorld(reader, SNAPSHOT_VERSION, saved) || saved.Settings.Name != expected ||
			saved.Host.IsValid() || saved.State == WorldState::Remote || Find(expected).IsValid()) {
			ENGINE_ERROR("universe: the copy of world '{}' is damaged or misplaced.", expected.Text());
			return {};
		}

		const WorldId id = Adopt(saved.Settings);
		if (!RestoreWorld(id, saved)) {
			ENGINE_ERROR("universe: the copy of world '{}' would not load.", expected.Text());
			Destroy(id);
			return {};
		}

		// The host sent these to the buses before it died, and the buses are not
		// what went back in time. Applying them again would write an old value
		// over a newer one.
		ecs::Store &store = Registry[id.Index]->Storage();
		if (auto *outbox = store.ResourceMutable<Outbox>()) outbox->Pending.clear();
		if (auto *inbox = store.ResourceMutable<Inbox>()) inbox->Arrived.clear();
		return id;
	}

	bool Universe::LoadInternal(core::ByteReader &reader, const Universe *layout, core::Name affected) {
		RequireDriverThread("Load");
		if (Ticking) return false;

		const auto abandon = [this] {
			for (const auto &world : Registry) {
				if (world != nullptr) {
					PresentationMessages.RemoveWorld(world->Name());
				}
			}
			Registry.clear();
			Hosts.clear();
			LaneByWorld.clear();
			Pending.clear();
			Router->Reset();
			RetainedWorlds.clear();
			RetentionViolation = false;
			return false;
		};

		abandon();

		if (reader.ReadUInt64() != UNIVERSE_MAGIC) {
			ENGINE_ERROR("universe: not a snapshot.");
			return abandon();
		}

		const uint32_t version = reader.ReadUInt32();
		if (version != SNAPSHOT_VERSION && version != 7 && version != 6) {
			ENGINE_ERROR(
				"universe: snapshot version {}, this build reads 6, 7 and {}.", version, SNAPSHOT_VERSION
			);
			return abandon();
		}

		Settings_.Mode = static_cast<ExecutionMode>(reader.ReadUInt8());
		Settings_.MaximumCatchUpTicks = reader.ReadInt32();
		Settings_.BusBudgetPerTick = reader.ReadUInt32();
		Settings_.Federated = reader.ReadBool();
		Settings_.ChannelQueueLimit = reader.ReadUInt32();
		Settings_.ChannelsPerWorld = reader.ReadUInt32();
		if (layout != nullptr) {
			Registry.resize(layout->Registry.size());
			Hosts.resize(layout->Registry.size());
		}

		const uint32_t worlds = reader.ReadUInt32();
		for (uint32_t index = 0; index < worlds && !reader.Failed(); index++) {
			SavedWorld saved;
			if (!ReadWorld(reader, version, saved)) return abandon();

			const WorldId requested = layout == nullptr ? WorldId{} : layout->Find(saved.Settings.Name);
			if (layout != nullptr && (!requested.IsValid() || layout->HostOf(requested) != saved.Host))
				return abandon();
			const WorldId id = layout == nullptr ? Adopt(saved.Settings, saved.Host)
												 : AdoptAt(saved.Settings, saved.Host, requested.Index);
			if (!id.IsValid() || !RestoreWorld(id, saved)) return abandon();
		}

		// After the worlds, so a subscriber naming one resolves against the
		// registry this snapshot restored rather than against whatever was here
		// before.
		Router->ReadBuses(reader, WorldDirectory{Registry, Hosts});

		if (reader.Failed()) {
			return abandon();
		}
		if (layout != nullptr) {
			if (Count() != layout->Count() || layout->MutationRevision() != RetainedSourceRevision)
				return abandon();
			// Snapshot format intentionally omits transient router queues. Keep the
			// live router's complete value state in this isolated candidate instead.
			Router = std::make_unique<BusRouter>(*layout->Router);
			Settings_ = layout->Settings_;
			Stats = layout->Stats;
			LaneByWorld = layout->LaneByWorld;
			LaneCount = layout->LaneCount;
			Pending = layout->Pending;
			RetainedWorlds.resize(Registry.size());
			for (size_t index = 0; index < Registry.size(); ++index) {
				if (Registry[index] == nullptr || Registry[index]->Name() == affected) continue;
				if (index >= layout->Registry.size() || !layout->Registry[index] ||
					layout->Registry[index]->Name() != Registry[index]->Name())
					return abandon();
				RetainedWorlds[index] = {
					Registry[index]->Name(), layout->Registry[index]->Storage().Identity()
				};
			}
		}

		return true;
	}

	bool Universe::IsRetained(WorldId id) const {
		return id.IsValid() && id.Index < RetainedWorlds.size() && RetainedWorlds[id.Index].Identity != 0;
	}

	uint64_t Universe::ProjectedStoreIdentity(WorldId id) const {
		return IsRetained(id) ? RetainedWorlds[id.Index].Identity : 0;
	}

	uint64_t Universe::StoreIdentityOf(WorldId id) const noexcept {
		const World *world = Reach(id);
		return world == nullptr ? 0 : const_cast<World *>(world)->Storage().Identity();
	}

	bool Universe::RetainedMutation(WorldId id) {
		if (!IsRetained(id)) return false;
		RetentionViolation = true;
		return true;
	}

	bool Universe::CanCommitRetainedWorlds(const Universe &live) const noexcept {
		if (&live == this || !IsOnDriverThread() || !live.IsOnDriverThread() || Ticking || live.Ticking ||
			EntryDepth != 0 || live.EntryDepth != 0 || TickExchangeFrameOpen() ||
			live.TickExchangeFrameOpen() || RetentionViolation || RetainedSourceRevision == 0 ||
			RetainedSource != &live || live.RetainedSourceRevision != 0 ||
			live.MutationRevision() != RetainedSourceRevision)
			return false;
		for (size_t index = 0; index < RetainedWorlds.size(); ++index) {
			const auto &expected = RetainedWorlds[index];
			if (expected.Identity == 0) continue;
			if (index >= live.Registry.size() || index >= Registry.size() || !Registry[index] ||
				!live.Registry[index] || live.Registry[index]->Name() != expected.Name ||
				Registry[index]->Name() != expected.Name ||
				live.Registry[index]->Storage().Identity() != expected.Identity ||
				live.HostOf(WorldId(static_cast<uint32_t>(index))) != Hosts[index])
				return false;
		}
		return true;
	}

	bool Universe::CommitRetainedWorlds(Universe &live) noexcept {
		if (!CanCommitRetainedWorlds(live)) return false;
		NoteGlobalMutation();
		for (size_t index = 0; index < RetainedWorlds.size(); ++index)
			if (RetainedWorlds[index].Identity != 0) Registry[index].swap(live.Registry[index]);
		RetainedWorlds.clear();
		RetainedSourceRevision = 0;
		RetainedSource = nullptr;
		live.NoteGlobalMutation();
		return true;
	}

	bool Universe::CanReplaceWith(const Universe &candidate, bool transferRetained) const noexcept {
		if (&candidate == this || !IsOnDriverThread() || !candidate.IsOnDriverThread() || Ticking ||
			candidate.Ticking || TickExchangeFrameOpen() || candidate.TickExchangeFrameOpen() ||
			EntryDepth != 0 || candidate.EntryDepth != 0 || RetainedSourceRevision != 0)
			return false;
		if (transferRetained) return candidate.CanCommitRetainedWorlds(*this);
		return candidate.RetainedSourceRevision == 0;
	}

	void Universe::ReplaceWith(Universe &candidate) {
		RequireDriverThread("ReplaceWith");
		NoteGlobalMutation();
		candidate.RequireDriverThread("ReplaceWith");
		if (RetainedSourceRevision != 0) {
			RetentionViolation = true;
			return;
		}
		if (candidate.RetainedSourceRevision != 0) {
			candidate.RetentionViolation = true;
			return;
		}
		if (Ticking || candidate.Ticking) {
			std::abort();
		}

		candidate.NoteGlobalMutation();
		// The candidate was loaded and rehydrated before this point. Swapping the
		// owned state is the commit: the old universe remains intact until every
		// parser and rehydration check has accepted the checkpoint.
		using std::swap;
		swap(PresentationMessages, candidate.PresentationMessages);
		candidate.Settings_.CatchUpShare = Settings_.CatchUpShare;
		swap(Settings_, candidate.Settings_);
		swap(Stats, candidate.Stats);
		swap(Registry, candidate.Registry);
		swap(Hosts, candidate.Hosts);
		swap(LaneByWorld, candidate.LaneByWorld);
		swap(LaneCount, candidate.LaneCount);
		swap(Pending, candidate.Pending);
		swap(Router, candidate.Router);
		PresentationMessages.CommitStaging();

		// These are per-frame scratch spans into the old registry. No paused
		// checkpoint has a running batch, so clearing them preserves the next
		// driver's ordinary scheduling path without retaining stale pointers.
		ActiveList.clear();
		OwedList.clear();
		ActiveLanes.clear();
		DispatchLanes.clear();
		PresentationList.clear();
		PresentationRequests.clear();
		PresentationLanes.clear();
		PresentationQueued.clear();
	}

	void Universe::Tick(float frameSeconds) {
		double sample = 0.0;
		if (Settings_.WallClockEpoch >= 0.0) {
			PinnedClockSeconds += static_cast<double>(frameSeconds);
			sample = PinnedClockSeconds;
		} else {
			sample = SampleClockSeconds();
		}
		Tick(frameSeconds, sample);
	}

	void Universe::Tick(float frameSeconds, double clockSeconds) {
		RequireDriverThread("Tick");
		// Handed to every world before any of them ticks, so all of this
		// driver tick's scripts read one `os.clock()` value.
		LastClockSample = clockSeconds;
		for (const auto &world : Registry) {
			if (world != nullptr) world->ClockSample = clockSeconds;
		}
		NoteGlobalMutation();
		if (!RetainedWorlds.empty()) {
			RetentionViolation = true;
			return;
		}
		ENGINE_PROFILE_CAT("Universe::Tick", engine::core::ProfileCategory::Simulation);
		if (Ticking) {
			ENGINE_ERROR("universe: Tick called while an exchange frame is open");
			return;
		}
		if (HasTickExchangeEndpoints()) {
			const int rounds = BeginTickExchangeFrame(frameSeconds);
			if (rounds < 0) return;
			for (int round = 0; round < rounds; ++round) {
				std::vector<TickExchangeRequest> requests;
				std::vector<TickExchangeReply> replies;
				if (!BeginTickExchangeRound() || !CollectTickExchangeRequests(requests) ||
					!ServeTickExchangeRequests(requests, replies) || !ApplyTickExchangeReplies(replies) ||
					!FinishTickExchangeRound()) {
					CancelTickExchangeFrame();
					return;
				}
			}
			(void)EndTickExchangeFrame();
			return;
		}

		const uint64_t started = core::Clock::Nanoseconds();

		// --- 1. the barrier ---
		//
		// `Simulation`, not `ECS`: this is the machinery around the systems
		// rather than the systems themselves, and a driver spending more on its
		// barrier than on its worlds is a real problem that one category could
		// not show.
		{
			ENGINE_PROFILE_CAT("barrier", engine::core::ProfileCategory::Simulation);
			DrainControls();
			RouteBarrier();
		}

		// --- 2. who owes a tick ---
		std::vector<size_t> order;
		{
			ENGINE_PROFILE_CAT("schedule worlds", engine::core::ProfileCategory::Simulation);
			RefreshLanes(parallel::Jobs::PinnedWorkerCount());
			BudgetCatchUp(frameSeconds);
			ActiveList.clear();
			OwedList.clear();
			ActiveLanes.clear();

			for (size_t index = 0; index < Registry.size(); index++) {
				const auto &world = Registry[index];
				if (world == nullptr) {
					continue;
				}

				const int owed = world->Owed(frameSeconds, CatchUpLimit(index));
				if (owed <= 0) {
					continue;
				}

				ActiveList.push_back(world.get());
				OwedList.push_back(owed);
				ActiveLanes.push_back(LaneByWorld[index]);
			}

			// Longest first, by what the world's last tick cost. Each lane handles its
			// assigned worlds in this order, so the expensive work begins before the
			// cheap worlds waiting behind it.
			order.resize(ActiveList.size());
			for (size_t index = 0; index < order.size(); index++) {
				order[index] = index;
			}
			std::sort(order.begin(), order.end(), [this](size_t left, size_t right) {
				const float leftCost = ActiveList[left]->Statistics().LastTickMilliseconds;
				const float rightCost = ActiveList[right]->Statistics().LastTickMilliseconds;
				if (leftCost != rightCost) {
					return leftCost > rightCost;
				}
				// Ties broken by index rather than left unspecified, so two runs
				// dispatch in the same order and a recorded run replays.
				return left < right;
			});

			DispatchLanes.resize(order.size());
			for (size_t at = 0; at < order.size(); at++) {
				DispatchLanes[at] = ActiveLanes[order[at]];
			}
		}

		// --- 3. the only parallel step ---
		Ticking = true;

		// **The flag is read here as well as inside `Jobs::ForWorkers`, and one is not
		// enough.** Forcing the dispatch inline would already put every world on
		// this thread - but this branch would still report an aggregate
		// `worlds (pinned workers)` bar *beside* the real spans that are now being
		// kept, and the flame graph would count the tick twice. A measurement
		// instrument that makes the picture wrong in a new way is worse than no
		// instrument, so the shape goes serial with the execution.
		// **And a universe of one world ticks here rather than on a lane, which
		// is a performance decision rather than a tidiness one.**
		//
		// Every parallel loop a world contains is nested inside this dispatch:
		// `StepParticles` over its blocks, `CapturePreviousTransforms` over its
		// transforms, the physics integrate. Idle workers help a nested `For`,
		// but waking them costs more than naming them, so a world that is alone
		// gains nothing from a lane and pays for both handovers.
		//
		// With two or more substantial worlds the lanes overlap the worlds
		// themselves, which is the coarser and better-balanced split. Cheap worlds
		// stay here because the measured dispatch floor says the handoff costs more
		// than their previous ticks. With one there is nothing to overlap at all.
		// Ticking it here leaves the pool free for whatever the world dispatches.
		//
		// It also makes the frame graph better rather than worse, which the
		// paragraph above worries about for the flag: the world's spans are now
		// on the frame's owning thread and are kept, instead of arriving as one
		// aggregate bar with everything it contained refused.
		bool parallel = false;
		{
			ENGINE_PROFILE_CAT("select dispatch", engine::core::ProfileCategory::Simulation);
			float estimated = 0.0f;
			float heaviest = 0.0f;
			for (size_t index = 0; index < ActiveList.size(); index++) {
				const float estimate = ActiveList[index]->Statistics().LastTickMilliseconds *
									   static_cast<float>(OwedList[index]);
				estimated += estimate;
				heaviest = std::max(heaviest, estimate);
			}
			parallel = Settings_.Mode == ExecutionMode::WorldParallel && !parallel::ForceSerialCompute() &&
					   order.size() > 1 && LanesPay(DispatchLanes, estimated, heaviest);
		}

		if (parallel && !ActiveList.empty() && LaneCount > 0) {
			// A world keeps its lane while the pinned worker prefix is unchanged.
			// Excess worlds share a lane and run there in deterministic index
			// order, which preserves the distinct-core guarantee for work
			// that is actually simultaneous without inventing processors.
			parallel::Jobs::ForWorkers(DispatchLanes, [this, &order](size_t begin, size_t end) {
				for (size_t at = begin; at < end; at++) {
					const size_t index = order[at];
					ActiveList[index]->Tick(OwedList[index]);
				}
			});

			// **The workers' time, reported rather than timed from here.**
			// Every span a world opened ran on a worker thread, and the frame
			// graph refuses those - so without this the most expensive thing a
			// driver does shows up only in the drop counter. The workers
			// measured themselves; this is the number they handed back.
			//
			// It is the *sum* across workers, so it exceeds the wall time this
			// scope took whenever more than one of them ran. That is the point:
			// the bar says how much work the tick contained, and the scope
			// around it says how long it took to do. `FrameGraph::Report`
			// keeps the two from being subtracted from each other.
			const parallel::BatchTiming batch = parallel::Jobs::LastBatch();
			core::FrameGraph::ReportedScope workers(
				"worlds (pinned workers)", core::ProfileCategory::ECS, batch.BusyMilliseconds
			);

			// Preserve tick housekeeping beside the scheduler subtree so worker
			// setup, preparation and commit remain attributable after the join.
			for (size_t at = 0; at < ActiveList.size(); at++) {
				World *world = ActiveList[at];
				if (world == nullptr || OwedList[at] == 0) {
					continue;
				}

				ReportWorkerSchedulerTimings(
					*world,
					world->Systems().Timings(),
					world->Statistics().LastTickMilliseconds,
					WorldProfiling::TickPhases(*world)
				);
			}
		} else {
			const bool serialRequested =
				Settings_.Mode == ExecutionMode::WorldSerial || parallel::ForceSerialCompute();
			core::FrameGraph::Scope worlds(
				serialRequested ? std::string_view("worlds (serial)") : std::string_view("worlds (driver)"),
				core::ProfileCategory::ECS
			);
			for (const size_t index : order) {
				ActiveList[index]->Tick(OwedList[index]);
			}
		}

		// --- 4. diagnostics, and anything the tick queued ---
		// Every worker has joined before the router can touch an outbox. Bus and
		// service traffic therefore crosses cores as copied envelopes at the next
		// driver barrier, never as shared world storage.
		{
			ENGINE_PROFILE_CAT("tick diagnostics", engine::core::ProfileCategory::Simulation);
			Ticking = false;
			DrainControls();

			Stats.ActiveWorlds = ActiveList.size();
			Stats.Suspended = 0;
			Stats.Faulted = 0;
			Stats.Remote = 0;
			Stats.SimulationTicks = 0;

			for (const auto &world : Registry) {
				if (world == nullptr) {
					continue;
				}
				if (world->State() == WorldState::Suspended) {
					Stats.Suspended++;
				}
				if (world->State() == WorldState::Faulted) {
					Stats.Faulted++;
				}
				if (world->State() == WorldState::Remote) {
					Stats.Remote++;
				}
				Stats.SimulationTicks += world->Statistics().Ticks;
			}

			Stats.LastTickMilliseconds =
				static_cast<float>(static_cast<double>(core::Clock::Nanoseconds() - started) / 1'000'000.0);
		}
	}

	WorldStatus Universe::StepPaused(WorldId id, const std::function<void()> &boundary) {
		RequireDriverThread("StepPaused");
		NoteGlobalMutation();
		if (!RetainedWorlds.empty()) {
			RetentionViolation = true;
			return WorldStatus::Busy;
		}
		if (Ticking) {
			return WorldStatus::WrongThread;
		}
		World *world = Reach(id);
		if (world == nullptr) return WorldStatus::NoSuchWorld;
		if (world->State() != WorldState::Suspended) return WorldStatus::WrongThread;

		// A paused step is still a universe boundary. Routing here keeps mailbox
		// delivery exactly once, including driver-staged arrivals, and lets a
		// world post traffic for the next manual boundary just as it does in Tick.
		// Validate before this work so an invalid request cannot consume controls
		// or move another world's mail. Controls can destroy or resume the target,
		// so resolve it again before dereferencing it.
		DrainControls();
		world = Reach(id);
		if (world == nullptr) return WorldStatus::NoSuchWorld;
		if (world->State() != WorldState::Suspended) return WorldStatus::WrongThread;

		RouteBarrier();

		Ticking = true;
		try {
			if (boundary) boundary();
			world->TickPaused();
		} catch (...) {
			Ticking = false;
			throw;
		}
		Ticking = false;

		Stats.ActiveWorlds = 1;
		Stats.Suspended = 0;
		Stats.Faulted = 0;
		Stats.Remote = 0;
		Stats.SimulationTicks = 0;
		for (const auto &candidate : Registry) {
			if (candidate == nullptr) continue;
			if (candidate->State() == WorldState::Suspended) Stats.Suspended++;
			if (candidate->State() == WorldState::Faulted) Stats.Faulted++;
			if (candidate->State() == WorldState::Remote) Stats.Remote++;
			Stats.SimulationTicks += candidate->Statistics().Ticks;
		}
		return world->State() == WorldState::Faulted ? WorldStatus::Faulted : WorldStatus::Ok;
	}

	WorldStatus Universe::Present(WorldId id, float frameSeconds, float alpha) {
		RequireDriverThread("Present");
		NoteGlobalMutation();
		if (RetainedMutation(id)) return WorldStatus::Busy;

		if (Reach(id) == nullptr) {
			return WorldStatus::NoSuchWorld;
		}
		if (IsRemote(id)) {
			return WorldStatus::Ok;
		}

		const Presentation request{id, frameSeconds, alpha};
		(void)PresentMany(std::span<const Presentation>(&request, 1));
		return WorldStatus::Ok;
	}

	size_t Universe::PresentMany(
		std::span<const Presentation> requests, const std::function<void(WorldId, ecs::Store &)> &collect
	) {
		RequireDriverThread("PresentMany");
		NoteGlobalMutation();
		for (const auto &request : requests) {
			if (RetainedMutation(request.World)) return 0;
		}

		if (Ticking) return 0;

		RefreshLanes(parallel::Jobs::PinnedWorkerCount());
		PresentationList.clear();
		PresentationRequests.clear();
		PresentationLanes.clear();
		PresentationList.reserve(requests.size());
		PresentationRequests.reserve(requests.size());
		PresentationLanes.reserve(requests.size());
		PresentationQueued.resize(Registry.size());
		std::fill(PresentationQueued.begin(), PresentationQueued.end(), uint8_t{0});

		for (const Presentation &request : requests) {
			World *world = Reach(request.World);
			if (world == nullptr || IsRemote(request.World)) {
				continue;
			}

			if (PresentationQueued[request.World.Index] != 0) {
				continue;
			}
			PresentationQueued[request.World.Index] = 1;

			PresentationList.push_back(world);
			PresentationRequests.push_back(request);
			PresentationLanes.push_back(
				request.World.Index < LaneByWorld.size() ? LaneByWorld[request.World.Index] : INVALID_LANE
			);
		}

		// **One world presents here rather than on a lane**, for the reason the
		// tick's own dispatch gives in full: a batch owns the process-wide pool,
		// so every parallel loop inside `World::Present` - the draw-list build,
		// the attachment resolve - runs inline while the rest of the pool waits
		// for a batch of one to finish.
		const bool parallel =
			Settings_.Mode == ExecutionMode::WorldParallel && !parallel::ForceSerialCompute() &&
			LaneCount > 0 && PresentationList.size() > 1 &&
			std::all_of(PresentationLanes.begin(), PresentationLanes.end(), [this](unsigned lane) {
				return lane < LaneCount;
			});

		if (parallel && !PresentationList.empty()) {
			parallel::Jobs::ForWorkers(PresentationLanes, [this, &collect](size_t begin, size_t end) {
				for (size_t index = begin; index < end; index++) {
					const Presentation &request = PresentationRequests[index];
					PresentationList[index]->Present(request.FrameSeconds, request.Alpha);
					if (collect) collect(request.World, PresentationList[index]->Storage());
				}
			});
		} else {
			for (size_t index = 0; index < PresentationList.size(); index++) {
				const Presentation &request = PresentationRequests[index];
				PresentationList[index]->Present(request.FrameSeconds, request.Alpha);
				if (collect) collect(request.World, PresentationList[index]->Storage());
			}
		}

		return PresentationList.size();
	}

	WorldStatus Universe::Enter(WorldId id, const std::function<void(ecs::Store &, ecs::Scheduler &)> &body) {
		RequireDriverThread("Enter");
		if (RetainedMutation(id)) return WorldStatus::Busy;

		if (Ticking) {
			// The world may be mid-tick on a worker, and the store's affinity
			// check would be the only thing between that and a data race.
			ENGINE_ERROR("universe: Enter called while a tick batch is in flight.");
			std::abort();
		}

		World *world = Reach(id);
		if (world == nullptr) {
			return WorldStatus::NoSuchWorld;
		}

		// Rebound because the last thread to hold it was a job worker.
		world->Storage().BindToCallingThread();
		struct EntryScope {
			size_t &Depth;
			explicit EntryScope(size_t &depth) : Depth(depth) {
				++Depth;
			}
			~EntryScope() {
				--Depth;
			}
		} entry(EntryDepth);
		body(world->Storage(), world->Systems());
		return WorldStatus::Ok;
	}

	WorldStatus Universe::Enter(WorldId id, const std::function<void(ecs::Store &)> &body) {
		return Enter(id, [&body](ecs::Store &store, ecs::Scheduler &) { body(store); });
	}

	bool Universe::IsEntering() const {
		RequireDriverThread("IsEntering");
		return EntryDepth != 0;
	}
}
