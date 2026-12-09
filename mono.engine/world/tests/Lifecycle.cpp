// The world lifetime policy, which existed only inside a running editor before.
//
// **Every case here was previously reachable by opening the studio and waiting
// five minutes.** That is the actual argument for hoisting it - `DEFERRED.md`
// D00017 makes the case about a second copy, and it is right, but the dividend
// that arrived first is that the three refusals now have assertions instead of
// comments.

#include <engine/testing/Suite.hpp>
#include <engine/world/Enums.hpp>
#include <engine/world/Lifecycle.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.world.lifecycle")

using engine::world::DecideLifecycle;
using engine::world::LifecycleAction;
using engine::world::LifecycleInputs;
using engine::world::WorldState;

namespace {
	// An active world that has been empty for an hour, which is the arrangement
	// every refusal below is a refusal *of*. Written as the default so each case
	// changes exactly the one fact it is about.
	LifecycleInputs Stale() {
		LifecycleInputs inputs;
		inputs.State = WorldState::Active;
		inputs.Occupied = false;
		inputs.IdleSeconds = 3600.0;
		inputs.IdleLimit = 300.0;
		inputs.LastWorld = false;
		return inputs;
	}
}

TEST_CASE("an empty world past its limit suspends, and every refusal leaves it", "[world][lifecycle]") {
	CHECK(DecideLifecycle(Stale()) == LifecycleAction::Suspend);

	// **Occupancy outranks the clock rather than resetting it**, which is what
	// lets a caller leave `IdleSeconds` stale while somebody is standing in a
	// world. Closing a world somebody is watching freezes it in front of them.
	LifecycleInputs inputs = Stale();
	inputs.Occupied = true;
	CHECK(DecideLifecycle(inputs) == LifecycleAction::Leave);

	// A universe with every world suspended is a game that has stopped without
	// saying so.
	inputs = Stale();
	inputs.LastWorld = true;
	CHECK(DecideLifecycle(inputs) == LifecycleAction::Leave);

	// Inside the limit it is left alone. The boundary is inclusive at the
	// limit, so a limit of zero suspends immediately rather than never - which
	// is what `--idle-close 0` has to mean.
	inputs = Stale();
	inputs.IdleSeconds = 299.0;
	CHECK(DecideLifecycle(inputs) == LifecycleAction::Leave);
	inputs.IdleSeconds = 300.0;
	CHECK(DecideLifecycle(inputs) == LifecycleAction::Suspend);

	// A faulted world belongs to the supervisor: suspending it would take it
	// out of the quarantine that is trying to restore it from its snapshot.
	inputs = Stale();
	inputs.State = WorldState::Faulted;
	CHECK(DecideLifecycle(inputs) == LifecycleAction::Leave);

	// `Idle` is already the reduced-rate state. Deciding between it and
	// `Suspended` would put a second opinion beside `SetState`.
	inputs.State = WorldState::Idle;
	CHECK(DecideLifecycle(inputs) == LifecycleAction::Leave);
}

TEST_CASE("a suspended world wakes for its inbox and for nothing else", "[world][lifecycle]") {
	LifecycleInputs inputs = Stale();
	inputs.State = WorldState::Suspended;
	CHECK(DecideLifecycle(inputs) == LifecycleAction::Leave);

	// **Nothing can occupy a world that is not running.** Somebody arriving in
	// one is a teleport, and a teleport is a message - so the inbox is the only
	// thing that can say a suspended world is wanted, and treating occupancy as
	// a second answer would be a race with whatever wrote it.
	inputs.Occupied = true;
	CHECK(DecideLifecycle(inputs) == LifecycleAction::Leave);

	inputs.InboxWaiting = true;
	CHECK(DecideLifecycle(inputs) == LifecycleAction::Resume);
}

// --- what a state says about ticking -----------------------------------------

// **`Ticks` exists because callers were spelling it `state == Active` and two
// states tick.** The one that got caught was in the editor: an interpolation
// alpha derived from a state test drew an `Idle` world at the tick rate while
// it was simulating perfectly well, and - with the other half of the same
// question missing - drew every part of an *edited* world at the origin. See
// `studio/Presentation.hpp`.
//
// Enumerated rather than tested in two groups, so adding a state to `WorldState`
// and forgetting it here is a compile error in the switch and a missing line
// in this list.
TEST_CASE("two world states tick and three do not", "[world][lifecycle]") {
	CHECK(engine::world::Ticks(WorldState::Active));
	CHECK(engine::world::Ticks(WorldState::Idle));

	CHECK_FALSE(engine::world::Ticks(WorldState::Suspended));
	CHECK_FALSE(engine::world::Ticks(WorldState::Faulted));

	// **`Remote` is a record of a world this process does not hold**, so it is
	// not merely not ticking here - there is no storage to tick.
	CHECK_FALSE(engine::world::Ticks(WorldState::Remote));
}

// --- how it sleeps ------------------------------------------------------------
//
// **A world with nobody in it is not always a world with nothing happening**, so
// the timeout is one of three answers rather than the only one. The case below
// holds the two that are not it, plus the ceiling - which is enforced here so
// that no host can be the one that forgets it.

TEST_CASE("the sleep mode and the idle ceiling decide before the clock", "[world][lifecycle]") {
	// Never: the arrangement every other case suspends on - empty, an hour past
	// a five-minute limit, not the last world - is left running.
	LifecycleInputs inputs = Stale();
	inputs.Sleep = engine::world::IdleSleep::Never;
	CHECK(DecideLifecycle(inputs) == LifecycleAction::Leave);

	// **And it is still a lifecycle rather than a switch that turns one off.** A
	// world that was suspended before the mode changed still wakes for its
	// inbox, because the alternative is a teleport into a world nothing can
	// open.
	inputs.State = WorldState::Suspended;
	inputs.InboxWaiting = true;
	CHECK(DecideLifecycle(inputs) == LifecycleAction::Resume);

	// Immediate: **the clock is not consulted at all**, which is why this is a
	// mode rather than a limit of zero. Occupancy still outranks it.
	inputs = Stale();
	inputs.Sleep = engine::world::IdleSleep::Immediate;
	inputs.IdleSeconds = 0.0;
	inputs.IdleLimit = 3600.0;
	CHECK(DecideLifecycle(inputs) == LifecycleAction::Suspend);
	inputs.Occupied = true;
	CHECK(DecideLifecycle(inputs) == LifecycleAction::Leave);

	// **A ceiling every host has to remember is a ceiling one of them will
	// not**, so the decision applies it. Past ten minutes a timeout has stopped
	// being a grace period and become "keep this world up", which is what
	// `IdleSleep::Never` is for. Just under the ceiling still waits, so the cap
	// is a cap rather than the limit being ignored altogether.
	inputs = Stale();
	inputs.IdleLimit = 86400.0;
	inputs.IdleSeconds = engine::world::MAXIMUM_IDLE_LIMIT_SECONDS + 1.0;
	CHECK(DecideLifecycle(inputs) == LifecycleAction::Suspend);
	inputs.IdleSeconds = engine::world::MAXIMUM_IDLE_LIMIT_SECONDS - 1.0;
	CHECK(DecideLifecycle(inputs) == LifecycleAction::Leave);
}
