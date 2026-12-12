// See `Fidelity.hpp`.

#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/UpdateCadence.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Fidelity.hpp>
#include <engine/scene/characters/Intent.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace engine::scene {

	namespace {
		constexpr std::string_view TIER_NAMES[] = {"Full", "Reduced", "Coarse", "Dormant"};
		constexpr std::string_view REASON_NAMES[] = {
			"Possessed", "Important", "Promoted", "Near", "Far", "Unobserved", "Disabled"
		};

		static_assert(sizeof(CharacterFidelity) == 40, "CharacterFidelity holds no padding");
		static_assert(sizeof(CharacterFidelitySettings) == 24, "CharacterFidelitySettings holds no padding");

		// The fixed ticks `seconds` spans, at least one.
		uint64_t FidelityTicksOf(const ecs::Store &store, float seconds) {
			const float delta = store.Time().Delta;
			if (!(seconds > 0.0f) || !(delta > 0.0f)) return 0;
			const double ticks = std::ceil(static_cast<double>(seconds) / static_cast<double>(delta));
			return static_cast<uint64_t>(std::clamp(ticks, 1.0, 1.0e9));
		}

		ecs::Entity FidelityRootOf(ecs::Entity row, const Humanoid &humanoid) {
			return humanoid.RootPart == ecs::NULL_ENTITY ? row : humanoid.RootPart;
		}

		const CharacterFidelitySettings &SettingsOf(const ecs::Store &store) {
			static const CharacterFidelitySettings defaults;
			const auto *settings = store.Resource<CharacterFidelitySettings>();
			return settings != nullptr ? *settings : defaults;
		}

		// The live camera's position, when there is one.
		std::optional<core::Vector3> CameraPosition(const ecs::Store &store) {
			const auto *active = store.Resource<ActiveCamera>();
			const auto *placed = active == nullptr ? nullptr : store.Get<Transform>(active->Entity);
			if (placed == nullptr) return std::nullopt;
			return placed->Frame.Position;
		}
	}

	uint32_t TierInterval(SimulationTier tier) {
		switch (tier) {
		case SimulationTier::Full:
			return 1;
		case SimulationTier::Reduced:
			return 2;
		case SimulationTier::Coarse:
			return 4;
		case SimulationTier::Dormant:
			return 8;
		}
		return 1;
	}

	std::string_view DescribeTier(SimulationTier tier) {
		const auto index = static_cast<size_t>(tier);
		return index < std::size(TIER_NAMES) ? TIER_NAMES[index] : TIER_NAMES[0];
	}

	std::string_view DescribeReason(FidelityReason reason) {
		const auto index = static_cast<size_t>(reason);
		return index < std::size(REASON_NAMES) ? REASON_NAMES[index] : REASON_NAMES[0];
	}

	SimulationTier
	TierForDistance(const CharacterFidelitySettings &settings, float distance, SimulationTier current) {
		if (!std::isfinite(distance)) return SimulationTier::Dormant;
		const float boundaries[] = {
			settings.ReducedDistance, settings.CoarseDistance, settings.DormantDistance
		};
		const auto held = static_cast<size_t>(current);
		size_t tier = 0;
		for (size_t index = 0; index < std::size(boundaries); ++index) {
			// Leaving the current tier outward needs the distance past the
			// boundary by the hysteresis; coming back in needs it short by as much.
			const float boundary = index < held ? boundaries[index] - settings.Hysteresis
												: boundaries[index] + settings.Hysteresis;
			if (distance > boundary) tier = index + 1;
		}
		return static_cast<SimulationTier>(tier);
	}

	uint32_t FidelityPhase(ecs::Entity humanoid, uint32_t interval) {
		if (interval <= 1) return 0;
		// The id's high bits mixed down, so neighbouring ids spread across slots.
		const uint64_t mixed = (humanoid.Id * 0x9E3779B97F4A7C15ull) >> 32;
		return static_cast<uint32_t>(mixed % interval);
	}

	uint32_t StepTicksDue(const CharacterFidelity &fidelity, ecs::Entity humanoid, uint64_t tick) {
		if (fidelity.LastStepTick == 0) return 1;
		if (tick <= fidelity.LastStepTick) return 0;
		const uint64_t elapsed = tick - fidelity.LastStepTick;
		const uint32_t interval = std::max(fidelity.Interval, 1u);
		const bool slot = (tick + FidelityPhase(humanoid, interval)) % interval == 0;
		if (!slot && elapsed < interval) return 0;
		return static_cast<uint32_t>(std::min<uint64_t>(elapsed, std::numeric_limits<uint16_t>::max()));
	}

	FidelityCounts UpdateCharacterFidelity(ecs::Store &store) {
		FidelityCounts counts;
		if (store.AdoptOnly()) return counts;
		ENGINE_PROFILE_CAT("character.tier", core::ProfileCategory::Simulation);
		const CharacterFidelitySettings &settings = SettingsOf(store);
		const uint64_t tick = store.Time().Tick;
		const uint64_t promotion = FidelityTicksOf(store, settings.PromotionSeconds);

		// Viewers: every possessed character's root, and the live camera.
		std::vector<core::Vector3> viewers;
		std::vector<ecs::Entity> missing;
		// A character in storage is never stepped, so it is never tiered.
		store.Query<const Humanoid>().Without<OutsideWorld>().Each([&](ecs::Entity row,
																	   const Humanoid &humanoid) {
			if (!humanoid.Enabled) return;
			if (!store.Has<CharacterFidelity>(row)) missing.push_back(row);
			if (DriverOf(store, row) != DriverKind::Player) return;
			if (const auto *placed = store.Get<Transform>(FidelityRootOf(row, humanoid)))
				viewers.push_back(placed->Frame.Position);
		});
		// The camera is somebody looking only where a local player is: a
		// dedicated server's workspace camera watches nothing.
		if (const auto camera = CameraPosition(store); camera && store.HasResource<LocalPlayer>())
			viewers.push_back(*camera);
		for (const ecs::Entity row : missing) {
			CharacterFidelity fresh;
			fresh.LastHealth = store.Get<Humanoid>(row)->Health;
			if (const auto *state = store.Get<CharacterState>(row)) fresh.StateRevision = state->Revision;
			store.Set(row, fresh);
		}

		static const core::Name dead("Dead"), physics("Physics");
		store.Query<const Humanoid, CharacterFidelity>().Without<OutsideWorld>().Each(
			[&](ecs::Entity row, const Humanoid &humanoid, CharacterFidelity &fidelity) {
				if (!humanoid.Enabled) return;
				// Damage and a change into `Dead` or `Physics` hold Full for a while.
				bool promoted = humanoid.Health < fidelity.LastHealth;
				fidelity.LastHealth = humanoid.Health;
				if (const auto *state = store.Get<CharacterState>(row); state != nullptr) {
					if (state->Revision != fidelity.StateRevision &&
						(state->Name == dead || state->Name == physics))
						promoted = true;
					fidelity.StateRevision = state->Revision;
				}
				if (promoted && promotion > 0) {
					if (fidelity.PromotedUntilTick < tick) counts.Promotions++;
					fidelity.PromotedUntilTick = std::max(fidelity.PromotedUntilTick, tick + promotion);
				}

				SimulationTier tier = SimulationTier::Full;
				FidelityReason reason = FidelityReason::Near;
				if (!settings.Enabled) {
					reason = FidelityReason::Disabled;
				} else if (DriverOf(store, row) == DriverKind::Player) {
					reason = FidelityReason::Possessed;
				} else if (fidelity.Important) {
					reason = FidelityReason::Important;
				} else if (fidelity.PromotedUntilTick >= tick) {
					reason = FidelityReason::Promoted;
				} else if (viewers.empty()) {
					reason = FidelityReason::Unobserved;
				} else {
					const auto *placed = store.Get<Transform>(FidelityRootOf(row, humanoid));
					float nearest = std::numeric_limits<float>::infinity();
					if (placed != nullptr)
						for (const core::Vector3 &viewer : viewers)
							nearest = std::min(nearest, (placed->Frame.Position - viewer).Magnitude());
					tier = TierForDistance(settings, nearest, fidelity.Tier);
					reason = tier == SimulationTier::Full ? FidelityReason::Near : FidelityReason::Far;
				}
				fidelity.Tier = tier;
				fidelity.Reason = reason;
				fidelity.Interval = TierInterval(tier);
				counts.Tiers[static_cast<size_t>(tier)]++;
			}
		);

		// Process-wide gauges: with several worlds, the last world ticked wins.
		core::Metrics::SetGauge("character.tier.full", counts.Tiers[0]);
		core::Metrics::SetGauge("character.tier.reduced", counts.Tiers[1]);
		core::Metrics::SetGauge("character.tier.coarse", counts.Tiers[2]);
		core::Metrics::SetGauge("character.tier.dormant", counts.Tiers[3]);
		if (counts.Promotions > 0) core::Metrics::Count("character.tier.promotions", counts.Promotions);
		return counts;
	}

	const CharacterFidelity *FidelityOf(const ecs::Store &store, ecs::Entity humanoid) {
		return store.Get<CharacterFidelity>(humanoid);
	}

	bool PromoteCharacter(ecs::Store &store, ecs::Entity humanoid, float seconds) {
		if (store.AdoptOnly() || !store.Has<Humanoid>(humanoid) || !std::isfinite(seconds) || seconds < 0.0f)
			return false;
		if (!store.Has<CharacterFidelity>(humanoid)) {
			CharacterFidelity fresh;
			fresh.LastHealth = store.Get<Humanoid>(humanoid)->Health;
			store.Set(humanoid, fresh);
		}
		CharacterFidelity *fidelity = store.GetMutable<CharacterFidelity>(humanoid);
		const uint64_t until = store.Time().Tick + FidelityTicksOf(store, seconds);
		if (fidelity->PromotedUntilTick < store.Time().Tick)
			core::Metrics::Count("character.tier.promotions", 1);
		fidelity->PromotedUntilTick = std::max(fidelity->PromotedUntilTick, until);
		return true;
	}

	bool SetCharacterImportant(ecs::Store &store, ecs::Entity humanoid, bool important) {
		if (store.AdoptOnly() || !store.Has<Humanoid>(humanoid)) return false;
		if (!store.Has<CharacterFidelity>(humanoid)) {
			CharacterFidelity fresh;
			fresh.LastHealth = store.Get<Humanoid>(humanoid)->Health;
			store.Set(humanoid, fresh);
		}
		store.GetMutable<CharacterFidelity>(humanoid)->Important = important;
		return true;
	}

	std::optional<UpdateCadence> CharacterPoseCadence(const ecs::Store &store, ecs::Entity animator) {
		const ecs::Entity humanoid = store.ParentOf(animator);
		const Humanoid *row = humanoid == ecs::NULL_ENTITY ? nullptr : store.Get<Humanoid>(humanoid);
		if (row == nullptr) return std::nullopt;
		const ecs::Entity model = store.ParentOf(humanoid);

		SimulationTier tier = SimulationTier::Full;
		if (const CharacterFidelity *fidelity = store.Get<CharacterFidelity>(humanoid)) {
			tier = fidelity->Tier;
		} else {
			// A replica decides nothing; its own camera's distance picks the cadence.
			const CharacterFidelitySettings &settings = SettingsOf(store);
			const auto camera = CameraPosition(store);
			const auto *placed = store.Get<Transform>(FidelityRootOf(humanoid, *row));
			if (settings.Enabled && camera && placed != nullptr)
				tier = TierForDistance(
					settings, (placed->Frame.Position - *camera).Magnitude(), SimulationTier::Full
				);
		}

		UpdateCadence policy;
		policy.Identity = model == ecs::NULL_ENTITY ? core::Name{} : store.InstanceNameOf(model);
		policy.Owner = model;
		const uint32_t interval = TierInterval(tier);
		for (auto &domain : policy.Domains)
			domain = {1, 1};
		policy.Domains[static_cast<size_t>(UpdateDomain::VisualPose)] = {interval, interval};
		return policy;
	}

	void RegisterFidelityComponents() {
		ecs::Components::Register<CharacterFidelity>("scene.CharacterFidelity");
		ecs::Components::Register<CharacterFidelitySettings>("scene.CharacterFidelitySettings");
	}
}
