#pragma once

// What the two kinds of driver lease share, and the lease operations only the
// possession transaction may perform. `Intent.hpp` and `Vehicles.hpp` are the
// public surfaces.

#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/Intent.hpp>

#include <cmath>
#include <cstdint>

namespace engine::scene {

	// Moves an intent row's lease to `kind` and `holder` under a fresh
	// generation. The caller writes neutral controls with it: a lease change
	// routes future intent only.
	template <class Row>
	uint32_t MoveLease(const ecs::Store &store, Row &intent, DriverKind kind, ecs::Entity holder) {
		intent.Kind = kind;
		intent.Holder = holder;
		intent.Generation++;
		// Zero is the refusal every caller tests for, so a wrapped counter
		// skips it.
		if (intent.Generation == 0) intent.Generation = 1;
		intent.Sequence = 0;
		intent.WrittenTick = store.Time().Tick;
		return intent.Generation;
	}

	// Whether `kind` and `holder` may take the lease: nobody holds it, they do, or
	// whoever held it is gone. A lease of their kind with no holder is open too.
	template <class Row>
	bool LeaseOpen(const ecs::Store &store, const Row &intent, DriverKind kind, ecs::Entity holder) {
		if (intent.Kind == DriverKind::None) return true;
		if (intent.Holder != ecs::NULL_ENTITY && !store.Alive(intent.Holder)) return true;
		return intent.Kind == kind && (intent.Holder == holder || intent.Holder == ecs::NULL_ENTITY);
	}

	// Whether a player wrote the row so long ago that they are no longer there to
	// steer. Other drivers' intent stands until the next write.
	template <class Row> bool LeaseLapsed(const ecs::Store &store, const Row &intent) {
		const uint64_t tick = store.Time().Tick;
		if (intent.Kind != DriverKind::Player || tick <= intent.WrittenTick) return false;
		const float delta = store.Time().Delta;
		const double ticks =
			delta > 0.0f
				? std::ceil(static_cast<double>(PLAYER_INTENT_EXPIRY_SECONDS) / static_cast<double>(delta))
				: 1.0;
		return tick - intent.WrittenTick > (ticks < 1.0 ? 1 : static_cast<uint64_t>(ticks));
	}

	// Takes `humanoid` for `player`, revoking whatever lease was held, and writes
	// neutral intent. Possession outranks every other driver.
	void GrantPlayerDriver(ecs::Store &store, ecs::Entity humanoid, ecs::Entity player);

	// Drops `player`'s `Player` lease on `humanoid` and writes neutral intent.
	// Does nothing when another driver holds it.
	void RevokePlayerDriver(ecs::Store &store, ecs::Entity humanoid, ecs::Entity player);

	// Takes the vehicle `controller` for `player`, who sits in its driver's seat,
	// from any driver but another player.
	//
	// @return The new generation, or zero when refused.
	uint32_t GrantVehicleDriver(ecs::Store &store, ecs::Entity controller, ecs::Entity player);
}
