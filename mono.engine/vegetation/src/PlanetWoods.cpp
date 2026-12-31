#include "Seeds.hpp"

#include <engine/vegetation/PlanetWoods.hpp>
#include <engine/vegetation/Species.hpp>

namespace engine::vegetation {
	namespace {
		// The part of a biome of copses that lies under them.
		constexpr float UNDER_COPSES = 0.14f;
		// And of one of forests. The rest are glades, some kilometres wide.
		constexpr float UNDER_FORESTS = 0.9f;

		constexpr std::array<BiomeWood, scene::PLANET_BIOMES> WOODS{{
			{WoodStand::None},
			{WoodStand::None},
			{WoodStand::Closed, 0.656f, 5.5f, 14.4f},
			{WoodStand::Thin, 0.066f, 5.6f, 11.1f},
			{WoodStand::Closed, 0.613f, 8.1f, 14.9f},
			{WoodStand::Closed, 0.726f, 11.8f, 28.5f},
			{WoodStand::Copses, 0.799f, 9.1f, 12.5f},
			{WoodStand::Thin, 0.200f, 5.4f, 6.1f},
			{WoodStand::Thin, 0.038f, 4.0f, 5.8f},
			{WoodStand::Thin, 0.182f, 10.9f, 8.4f},
			{WoodStand::Closed, 0.41f, 9.7f, 10.7f},
			{WoodStand::Closed, 1.06f, 18.7f, 31.7f},
			{WoodStand::Copses, 0.693f, 6.7f, 11.2f},
			{WoodStand::Thin, 0.323f, 7.6f, 9.5f},
		}};
	}

	std::span<const BiomeWood, scene::PLANET_BIOMES> BiomeWoods() {
		return WOODS;
	}

	scene::PlanetBiomeShares PlanetWoods::WoodySharesOf(const scene::PlanetBiomeShares &shares) {
		scene::PlanetBiomeShares woody;
		float sum = 0.0f;
		for (size_t biome = 0; biome < woody.size(); ++biome)
			sum += woody[biome] = shares[biome] * Ramp(0.1f, 0.3f, shares[biome]);
		// Ten biomes at one place, which no climate has.
		if (sum <= 0.0f) return shares;
		for (float &share : woody)
			share /= sum;
		return woody;
	}

	float PlanetWoods::PartOf(const scene::PlanetBiomeShares &shares) {
		float closed = 0.0f, copses = 0.0f;
		for (size_t biome = 0; biome < WOODS.size(); ++biome) {
			if (WOODS[biome].Stands == WoodStand::Closed) closed += shares[biome];
			if (WOODS[biome].Stands == WoodStand::Copses) copses += shares[biome];
		}
		return std::min(UNDER_FORESTS * Ramp(0.0f, 0.95f, closed) + UNDER_COPSES * copses, 1.0f);
	}

	float PlanetWoods::ClosedIn(const scene::PlanetBiomeShares &shares) {
		float sum = 0.0f;
		for (size_t biome = 0; biome < WOODS.size(); ++biome)
			if (WOODS[biome].Stands == WoodStand::Closed || WOODS[biome].Stands == WoodStand::Copses)
				sum += shares[biome];
		return std::min(sum, 1.0f);
	}

	float
	PlanetWoods::WoodedAt(const scene::PlanetBiomeShares &shares, const scene::PlanetPlace &foot) const {
		return scene::WoodedAt(PartOf(shares), foot, Shift);
	}

	float
	PlanetWoods::GroupedAt(const scene::PlanetBiomeShares &shares, const scene::PlanetPlace &foot) const {
		float whole = 0.0f;
		for (size_t biome = 0; biome < WOODS.size(); ++biome)
			whole += shares[biome] * WOODS[biome].Cover;
		return scene::GroupedAt(whole, foot, Shift);
	}

	float PlanetWoods::StrandAt(
		const scene::PlanetBiomeShares &shares, const scene::PlanetPlace &foot, float overWater
	) const {
		// Four times as wide as thickets are.
		constexpr double LONG = 0.25;
		const float beach = std::min(2.0f * shares[size_t(scene::PlanetBiome::TropicalShore)], 1.0f) *
							(1.0f - Ramp(1.5f, 3.5f, overWater));
		if (beach <= 0.0f) return 1.0f;
		const float stands = scene::ThicketAt({foot[0] * LONG, foot[1] * LONG, foot[2] * LONG}, Shift);
		return 1.0f - beach * (1.0f - stands);
	}

	WoodSample PlanetWoods::At(
		const scene::PlanetBiomeShares &shares, const scene::PlanetPlace &foot, float slope, float overWater
	) const {
		// A wood is full on steeper land than one tree wants, for many try to stand at every place. Trees of a
		// wetland stand in its shallows.
		constexpr NicheBand SLOPE{0.0f, 0.0f, 33.0f, 55.0f}, DRY{0.2f, 1.0f, 1.0e7f, 1.0e7f},
			WET{-0.8f, -0.3f, 1.0e7f, 1.0e7f};
		const float level = Suitability(SLOPE, slope);
		WoodSample wood;
		if (level <= 0.0f || overWater <= WET.Minimum) return wood;
		const float whole = WoodedAt(shares, foot) * GroupedAt(shares, foot), thin = GroupedAt({}, foot),
					strand = StrandAt(shares, foot, overWater);
		const scene::PlanetBiomeShares woody = WoodySharesOf(shares);
		for (size_t biome = 0; biome < WOODS.size(); ++biome) {
			const BiomeWood &own = WOODS[biome];
			if (own.Stands == WoodStand::None || woody[biome] <= 0.0f) continue;
			const bool wet = scene::PlanetBiomeTable()[biome].OverWater > 0.0f;
			const float cover = woody[biome] * own.Cover * (own.Stands == WoodStand::Thin ? thin : whole) *
								level * Suitability(wet ? WET : DRY, overWater) * strand;
			wood.Cover += cover;
			wood.CrownWidth += own.CrownWidth * cover;
			wood.Height += own.Height * cover;
		}
		if (wood.Cover <= 0.0f) return wood;
		const float by = 1.0f / wood.Cover;
		wood.CrownWidth *= by;
		wood.Height *= by;
		return wood;
	}
}
