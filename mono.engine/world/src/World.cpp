#include "UniverseProfiling.hpp"

#include <engine/core/Clock.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/world/Postbox.hpp>
#include <engine/world/WallClock.hpp>
#include <engine/world/World.hpp>

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>

namespace engine::world {

	World::World(WorldId id, const WorldSettings &settings)
		: Handle(id), Settings_(settings), Store_(settings.Name.Text()), Timestep(settings.TickRate) {
		// **Before anything can touch a mailbox, including this world's own
		// tick.** A `Store::Resource<T>` on a type nobody registered mints one
		// under the *compiler's* spelling - `engine::world::Inbox` rather than
		// `world.Inbox` - and the failure is not here: it is the next `Universe`
		// to register them properly, aborting with "a type has one name" in
		// whichever test order happened to reach it first.
		//
		// `script::OpenServices` already says this for the bindings; the tick
		// below drains an inbox, so a world is now a toucher too. Idempotent, so
		// it costs a hash lookup per world.
		RegisterMailboxTypes();

		// Anchored once, here, and never read from the machine again while the
		// world runs. `Universe` replaces it when its settings pin the clock.
		const double epoch = SampleUnixSeconds();
		Store_.SetResource(WallClock{epoch, SampleClockSeconds(), SampleUtcOffsetSeconds(epoch)});
		// Before the first publish, so a world at rest sends no delta for it.
		StampWallClock();

		// The root exists from the start, so no system has to check whether the
		// world has one. It is this world's `workspace`.
		RootEntity = Store_.Create("workspace");
	}

	World::~World() {
		Store_.BindToCallingThread();
	}

	int World::Owed(float frameSeconds, int maximumTicks) {
		if (State_ == WorldState::Suspended || State_ == WorldState::Faulted ||
			State_ == WorldState::Remote) {
			// Not merely skipped: the accumulator is not advanced either, so a
			// world resumed after an hour does not owe a hour of ticks.
			return 0;
		}

		Timestep.SetRate(State_ == WorldState::Idle ? Settings_.IdleTickRate : Settings_.TickRate);

		const int owed = Timestep.Advance(frameSeconds, maximumTicks);

		// The timestep gives up on a stall rather than trying to catch it, and
		// the count it dropped is worth surfacing: a figure that climbs is a
		// world that cannot keep up with its own rate.
		Stats.DroppedTicks = Timestep.Dropped();
		return owed;
	}

	double World::SecondsUntilTick() const {
		if (State_ == WorldState::Suspended || State_ == WorldState::Faulted ||
			State_ == WorldState::Remote) {
			return std::numeric_limits<double>::infinity();
		}
		// A copy, because `Owed` applies the state's rate before it advances
		// and a state changed since the last tick has not reached `Timestep`.
		core::FixedTimestep next = Timestep;
		next.SetRate(State_ == WorldState::Idle ? Settings_.IdleTickRate : Settings_.TickRate);
		return next.SecondsUntilTick();
	}

	void World::PrepareTick(bool firstInBatch) {
		// Clear before the batch, so publication and presentation retain writes
		// from every owed tick. A faster world can run several ticks before its
		// host publishes once; clearing between them would lose earlier writes.
		//
		// **Skipped while the bits are being held for a publish that
		// has not come round yet.** A world replicating at 20 Hz while
		// ticking at 60 spends two ticks in three not publishing, and
		// clearing after each of them would send whatever moved on the
		// third and nothing else - a script that set a colour on either
		// of the other two would have written it into a bitmap nobody
		// ever read. A world with no replication rate clears on its next batch.
		{
			TickPhaseTimer timing(TickPhaseMilliseconds[WorldProfiling::Prepare]);
			ENGINE_PROFILE_CAT("tick prepare", engine::core::ProfileCategory::Simulation);
			if (firstInBatch && !HoldingChanges) {
				Store_.ClearChanges();
			}

			// **Catch-up ticks after the first see an empty inbox, and that
			// is exactly-once delivery.** A barrier fills this world's inbox
			// at most once per host frame and this loop may run several
			// ticks in that frame - so without this, a world owing three
			// ticks handed the same message to its systems three times. It
			// was found as a teleport that admitted the same player three
			// times into the destination world.
			//
			// **The first tick of the batch keeps it**, because that one is
			// the delivery: the barrier ran immediately before this call and
			// `Universe::Tick` is what orders the two. The mail also
			// survives this whole call, so a caller reading `Postbox::
			// Deliveries` after a tick still sees what arrived - which is
			// what every bus suite does and what the router's own
			// replace-on-next-mail rule was already promising.
			if (!firstInBatch) {
				if (Inbox *inbox = Store_.ResourceMutable<Inbox>(); inbox != nullptr) {
					inbox->Arrived.clear();
				}
			}

			Store_.AdvanceTick(Timestep.Delta());
			StampWallClock();
		}
	}

	void World::StampWallClock() {
		WallClock *clock = Store_.ResourceMutable<WallClock>();
		if (clock == nullptr) return;
		clock->TickClock = ClockSample;

		// A replica's `ServerClock` is the authority's, delivered by
		// replication, so only an authority writes its own.
		const Replica *replica = Store_.Resource<Replica>();
		if (replica != nullptr && replica->Active) return;
		// The timestep's delta rather than the clock's, so this is right before
		// the first tick too, when the clock still holds its default.
		const ecs::WorldTime time = Store_.Time();
		const double delta = static_cast<double>(Timestep.Delta());
		const ServerClock now{
			clock->UnixEpoch + time.Elapsed - static_cast<double>(time.Tick) * delta, delta
		};
		// Within a millisecond is the same clock: `Elapsed` is a running sum, and
		// its rounding must not turn into a rewrite and a delta to every client.
		const ServerClock *published = Store_.Resource<ServerClock>();
		if (published == nullptr || published->TickDelta != now.TickDelta ||
			std::abs(published->UnixAtTickZero - now.UnixAtTickZero) > 1e-3)
			Store_.SetResource(now);
	}

	void World::CommitTick() {

		{
			TickPhaseTimer timing(TickPhaseMilliseconds[WorldProfiling::Commit]);
			ENGINE_PROFILE_CAT("tick commit", engine::core::ProfileCategory::Simulation);

			// After the simulation phases, so a property written three times
			// signals once and never mutates a world inside a system iteration.
			Store_.FlushSignals();

			// Charged after the tick, so a publication covers a tick that ran.
			if (AdvanceReplication()) {
				ReplicationPending = true;
				HoldingChanges = false;
				Stats.ReplicationTicks++;
			} else {
				HoldingChanges = true;
			}
		}
	}

	void World::Tick(int ticks) {
		if (ticks <= 0) {
			return;
		}

		ENGINE_PROFILE_CAT("World::Tick", engine::core::ProfileCategory::Simulation);

		const uint64_t started = core::Clock::Nanoseconds();
		TickPhaseMilliseconds = {};

		{
			TickPhaseTimer timing(TickPhaseMilliseconds[WorldProfiling::Setup]);
			ENGINE_PROFILE_CAT("tick setup", engine::core::ProfileCategory::Simulation);

			// Whichever worker claimed this world runs it, so the handoff is the
			// ordinary case rather than a setup step.
			Store_.BindToCallingThread();

			// Once per batch. Before the loop so a catch-up batch reports its whole
			// system cost while clearing no timing that belongs to an earlier owed
			// tick in this same frame.
			Scheduler_.ClearTimings();
		}

		try {
			for (int tick = 0; tick < ticks; tick++) {
				PrepareTick(tick == 0);

				Scheduler_.RunPhases(Store_, ecs::Phase::Input, ecs::Phase::Replication);

				CommitTick();
			}
			ConsecutiveFaults = 0;
		} catch (const std::exception &failure) {
			// A soft fault: one world stops, its neighbours never notice. A
			// hard fault is not caught and cannot be - see AGENTS.md.
			Stats.Faults++;
			ConsecutiveFaults++;
			State_ = WorldState::Faulted;

			ENGINE_ERROR(
				"world '{}' faulted on tick {}: {}", Settings_.Name.Text(), Store_.Time().Tick, failure.what()
			);
		} catch (...) {
			Stats.Faults++;
			ConsecutiveFaults++;
			State_ = WorldState::Faulted;

			ENGINE_ERROR("world '{}' faulted on tick {}", Settings_.Name.Text(), Store_.Time().Tick);
		}

		const auto elapsed =
			static_cast<float>(static_cast<double>(core::Clock::Nanoseconds() - started) / 1'000'000.0);
		Stats.LastTickMilliseconds = elapsed;
		Stats.SlowestTickMilliseconds = std::max(Stats.SlowestTickMilliseconds, elapsed);
	}

	void World::TickPaused() {
		// A manual boundary advances simulation, not the idle-rate scheduler.
		Timestep.SetRate(Settings_.TickRate);
		Tick(1);
	}

	bool World::BeginExchangeRound(bool firstInBatch) {
		if (ExchangeOpen || State_ == WorldState::Faulted || State_ == WorldState::Suspended ||
			State_ == WorldState::Remote)
			return false;
		if (firstInBatch) TickPhaseMilliseconds = {};
		const uint64_t began = core::Clock::Nanoseconds();
		{
			TickPhaseTimer timing(TickPhaseMilliseconds[WorldProfiling::Setup]);
			ENGINE_PROFILE_CAT("tick setup", engine::core::ProfileCategory::Simulation);
			Store_.BindToCallingThread();
			if (firstInBatch) {
				Scheduler_.ClearTimings();
				Stats.LastTickMilliseconds = 0;
			}
		}
		try {
			PrepareTick(firstInBatch);
			Scheduler_.RunPhases(Store_, ecs::Phase::Input, ecs::Phase::Input);
			ExchangeOpen = true;
		} catch (const std::exception &failure) {
			ENGINE_ERROR("world '{}' input exchange fault: {}", Settings_.Name.Text(), failure.what());
			CancelExchangeRound();
		} catch (...) {
			CancelExchangeRound();
		}
		Stats.LastTickMilliseconds += static_cast<float>(core::Clock::Nanoseconds() - began) / 1'000'000;
		return ExchangeOpen;
	}

	bool World::FinishExchangeRound() {
		if (!ExchangeOpen) return false;
		Store_.BindToCallingThread();
		const uint64_t began = core::Clock::Nanoseconds();
		try {
			Scheduler_.RunPhases(Store_, ecs::Phase::Physics, ecs::Phase::Replication);
			CommitTick();
			ExchangeOpen = false;
			ConsecutiveFaults = 0;
		} catch (const std::exception &failure) {
			ENGINE_ERROR("world '{}' exchange commit fault: {}", Settings_.Name.Text(), failure.what());
			CancelExchangeRound();
		} catch (...) {
			CancelExchangeRound();
		}

		Stats.LastTickMilliseconds += static_cast<float>(core::Clock::Nanoseconds() - began) / 1'000'000;
		Stats.SlowestTickMilliseconds = std::max(Stats.SlowestTickMilliseconds, Stats.LastTickMilliseconds);
		return State_ != WorldState::Faulted;
	}

	bool World::AdvanceExchangeRoundToPhysics() {
		if (!ExchangeOpen) return false;
		Store_.BindToCallingThread();
		const uint64_t began = core::Clock::Nanoseconds();
		try {
			Scheduler_.RunPhases(Store_, ecs::Phase::Simulation, ecs::Phase::Simulation);
		} catch (const std::exception &failure) {
			ENGINE_ERROR("world '{}' seam barrier fault: {}", Settings_.Name.Text(), failure.what());
			CancelExchangeRound();
		} catch (...) {
			CancelExchangeRound();
		}
		Stats.LastTickMilliseconds += static_cast<float>(core::Clock::Nanoseconds() - began) / 1'000'000;
		return State_ != WorldState::Faulted;
	}

	void World::CancelExchangeRound() {
		ExchangeOpen = false;
		State_ = WorldState::Faulted;
		Stats.Faults++;
		ConsecutiveFaults++;
	}

	bool World::AdvanceReplication() {
		if (!(Settings_.ReplicationTickRate > 0.0)) {
			// Every tick, which is what a world that said nothing about
			// replication has always done.
			//
			// **A positive test rather than `<= 0`, so a NaN lands here.** The
			// rate arrives from a game file and from a universe snapshot, and
			// `1.0 / NaN` compared against an accumulator would hold the world
			// on this path anyway with a NaN accumulated behind it.
			return true;
		}

		ReplicationAccumulator += static_cast<double>(Timestep.Delta());

		const double interval = 1.0 / Settings_.ReplicationTickRate;
		if (ReplicationAccumulator < interval) {
			return false;
		}

		// **The remainder is capped at one interval rather than carried in
		// full.** A rate above the world's tick rate owes more than one publish
		// per tick and can never pay it, so an uncapped accumulator would climb
		// for ever and the world would publish on every tick anyway - the same
		// behaviour with a number that grows without bound behind it. Capped,
		// asking for more publishes than there are ticks quietly means "every
		// tick", which is the only honest answer a world can give.
		ReplicationAccumulator = std::min(ReplicationAccumulator - interval, interval);
		return true;
	}

	bool World::TakeReplicationTick() {
		const bool due = ReplicationPending;
		ReplicationPending = false;
		return due;
	}

	void World::Present(float frameSeconds, float alpha) {
		if (State_ == WorldState::Faulted) {
			return;
		}

		Store_.BindToCallingThread();
		Store_.SetFrame(frameSeconds, alpha);
		Scheduler_.RunPhases(Store_, ecs::Phase::RenderPreparation, ecs::Phase::Render);
	}

	void World::SetState(WorldState state) {
		if (State_ == WorldState::Faulted && state != WorldState::Faulted) {
			// Leaving a fault goes through Recover, which is where the
			// crash-loop cap lives. Otherwise a caller could clear a fault by
			// setting the state and the cap would never fire.
			return;
		}
		State_ = state;
	}

	bool World::Recover() {
		if (State_ != WorldState::Faulted) {
			return true;
		}

		if (ConsecutiveFaults >= Settings_.FaultLimit) {
			// Held down deliberately. A world that faults every tick would
			// otherwise restore and re-fault forever, burning its host's budget
			// while looking alive on every dashboard.
			ENGINE_WARN(
				"world '{}' has faulted {} times in a row and is being held down.",
				Settings_.Name.Text(),
				ConsecutiveFaults
			);
			return false;
		}

		State_ = WorldState::Active;
		return true;
	}
}
