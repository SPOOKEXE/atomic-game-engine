#include "IntentLease.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>

#include <array>
#include <cmath>

namespace engine::scene {

	namespace {
		using core::Vector3;

		constexpr std::array<std::string_view, 5> KIND_NAMES{"None", "Player", "Script", "Bot", "Replay"};

		bool Finite(const Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		// How far past one a direction's length may be before it is scaled.
		// A unit vector that went through a rotation is a rounding error long,
		// and rescaling it would change the bits a sender wrote for nothing.
		constexpr float UNIT_TOLERANCE = 1e-4f;

		// Clamped to unit length rather than normalised, so a script asking for
		// half speed keeps it. Only a longer vector is scaled down.
		Vector3 AtMostUnit(const Vector3 &value) {
			const float length = value.Magnitude();
			return length > 1.0f + UNIT_TOLERANCE ? value * (1.0f / length) : value;
		}

		// The row to write, made on first use. Refused on a replica and for
		// anything that carries no `Humanoid`.
		CharacterIntent *WritableIntent(ecs::Store &store, ecs::Entity humanoid) {
			if (store.AdoptOnly() || !store.Alive(humanoid) || !store.Has<Humanoid>(humanoid)) {
				return nullptr;
			}
			if (!store.Has<CharacterIntent>(humanoid)) {
				store.Set(humanoid, CharacterIntent{});
			}
			return store.GetMutable<CharacterIntent>(humanoid);
		}

		void Neutral(CharacterIntent &intent) {
			intent.MoveDirection = Vector3{};
			intent.FacingDirection = Vector3{};
			intent.Jump = false;
		}

		// Moves the lease to `kind` and `holder` under a fresh generation, with
		// neutral intent: a lease change routes future intent only.
		uint32_t Lease(ecs::Store &store, CharacterIntent &intent, DriverKind kind, ecs::Entity holder) {
			intent.Kind = kind;
			intent.Holder = holder;
			intent.Generation++;
			// Zero is the refusal every caller tests for, so a wrapped counter
			// skips it.
			if (intent.Generation == 0) intent.Generation = 1;
			intent.Sequence = 0;
			intent.WrittenTick = store.Time().Tick;
			Neutral(intent);
			return intent.Generation;
		}

		// How many ticks a player intent stands, at least one.
		uint64_t ExpiryTicks(const ecs::Store &store) {
			const float delta = store.Time().Delta;
			if (!(delta > 0.0f)) return 1;
			const double ticks =
				std::ceil(static_cast<double>(PLAYER_INTENT_EXPIRY_SECONDS) / static_cast<double>(delta));
			return ticks < 1.0 ? 1 : static_cast<uint64_t>(ticks);
		}
	}

	std::string_view DescribeDriverKind(DriverKind kind) {
		const auto index = static_cast<size_t>(kind);
		return index < KIND_NAMES.size() ? KIND_NAMES[index] : KIND_NAMES[0];
	}

	std::optional<DriverKind> ParseDriverKind(std::string_view name) {
		for (size_t index = 0; index < KIND_NAMES.size(); index++) {
			if (KIND_NAMES[index] == name) return static_cast<DriverKind>(index);
		}
		return std::nullopt;
	}

	DriverKind DriverOf(const ecs::Store &store, ecs::Entity humanoid) {
		const CharacterIntent *intent = store.Get<CharacterIntent>(humanoid);
		return intent == nullptr ? DriverKind::None : intent->Kind;
	}

	uint32_t AcquireDriver(ecs::Store &store, ecs::Entity humanoid, DriverKind kind, ecs::Entity holder) {
		if (kind == DriverKind::None || kind == DriverKind::Player) {
			return 0;
		}
		CharacterIntent *intent = WritableIntent(store, humanoid);
		if (intent == nullptr) {
			return 0;
		}
		const bool free = intent->Kind == DriverKind::None;
		const bool same = intent->Kind == kind && intent->Holder == holder;
		if (!free && !same) {
			return 0;
		}
		return Lease(store, *intent, kind, holder);
	}

	bool ReleaseDriver(ecs::Store &store, ecs::Entity humanoid, uint32_t generation) {
		if (store.AdoptOnly() || generation == 0) {
			return false;
		}
		CharacterIntent *intent = store.GetMutable<CharacterIntent>(humanoid);
		if (intent == nullptr || intent->Kind == DriverKind::None || intent->Generation != generation) {
			return false;
		}
		(void)Lease(store, *intent, DriverKind::None, ecs::NULL_ENTITY);
		return true;
	}

	bool WriteIntent(
		ecs::Store &store,
		ecs::Entity humanoid,
		uint32_t generation,
		const Vector3 &move,
		bool jump,
		const Vector3 &facing
	) {
		if (generation == 0 || !Finite(move) || !Finite(facing)) {
			return false;
		}
		CharacterIntent *intent = store.AdoptOnly() ? nullptr : store.GetMutable<CharacterIntent>(humanoid);
		if (intent == nullptr || intent->Kind == DriverKind::None || intent->Generation != generation) {
			return false;
		}
		intent->MoveDirection = AtMostUnit(move);
		const float facingLength = facing.Magnitude();
		intent->FacingDirection = facingLength > 0.0f ? facing * (1.0f / facingLength) : Vector3{};
		intent->Jump = intent->Jump || jump;
		intent->Sequence++;
		intent->WrittenTick = store.Time().Tick;
		return true;
	}

	bool WriteUndrivenIntent(ecs::Store &store, ecs::Entity humanoid, const Vector3 &move, bool jump) {
		if (!Finite(move)) {
			return false;
		}
		CharacterIntent *intent = WritableIntent(store, humanoid);
		if (intent == nullptr || intent->Kind != DriverKind::None) {
			return false;
		}
		intent->MoveDirection = AtMostUnit(move);
		intent->FacingDirection = Vector3{};
		intent->Jump = intent->Jump || jump;
		intent->WrittenTick = store.Time().Tick;
		return true;
	}

	uint32_t ImplicitScriptDriver(ecs::Store &store, ecs::Entity humanoid) {
		if (store.AdoptOnly()) {
			return 0;
		}
		if (const CharacterIntent *held = store.Get<CharacterIntent>(humanoid);
			held != nullptr && held->Kind == DriverKind::Script && held->Holder == ecs::NULL_ENTITY) {
			return held->Generation;
		}
		return AcquireDriver(store, humanoid, DriverKind::Script, ecs::NULL_ENTITY);
	}

	uint32_t PlayerDriverOf(const ecs::Store &store, ecs::Entity humanoid, ecs::Entity player) {
		const CharacterIntent *intent = store.Get<CharacterIntent>(humanoid);
		if (intent == nullptr || intent->Kind != DriverKind::Player || intent->Holder != player ||
			player == ecs::NULL_ENTITY) {
			return 0;
		}
		return intent->Generation;
	}

	IntentCommand CommandOf(const ecs::Store &store, ecs::Entity humanoid) {
		const CharacterIntent *intent = store.Get<CharacterIntent>(humanoid);
		if (intent == nullptr) {
			return {};
		}
		IntentCommand command{intent->MoveDirection, intent->FacingDirection, intent->Jump};

		// A player's input arrives every tick, so one that stops arriving is a
		// player who is no longer there to steer. Movement and facing lapse; a
		// latched jump was a real press and is still owed.
		if (intent->Kind == DriverKind::Player) {
			const uint64_t tick = store.Time().Tick;
			if (tick > intent->WrittenTick && tick - intent->WrittenTick > ExpiryTicks(store)) {
				command.Move = Vector3{};
				command.Facing = Vector3{};
			}
		}
		return command;
	}

	void ConsumeJump(ecs::Store &store, ecs::Entity humanoid) {
		if (CharacterIntent *intent = store.GetMutable<CharacterIntent>(humanoid);
			intent != nullptr && intent->Jump) {
			intent->Jump = false;
		}
	}

	void GrantPlayerDriver(ecs::Store &store, ecs::Entity humanoid, ecs::Entity player) {
		if (CharacterIntent *intent = WritableIntent(store, humanoid); intent != nullptr) {
			(void)Lease(store, *intent, DriverKind::Player, player);
		}
	}

	void RevokePlayerDriver(ecs::Store &store, ecs::Entity humanoid, ecs::Entity player) {
		if (store.AdoptOnly()) {
			return;
		}
		CharacterIntent *intent = store.GetMutable<CharacterIntent>(humanoid);
		if (intent == nullptr || intent->Kind != DriverKind::Player || intent->Holder != player) {
			return;
		}
		(void)Lease(store, *intent, DriverKind::None, ecs::NULL_ENTITY);
	}
}
