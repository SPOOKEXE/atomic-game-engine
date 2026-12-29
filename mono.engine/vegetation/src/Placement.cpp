#include "Seeds.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/vegetation/Placement.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <tuple>

namespace engine::vegetation {

	namespace {
		using core::Color3;
		using core::Vector3;
		using core::math::noise::FractalMap;

		// Closest two sites may be, so a recipe cannot ask for millions.
		constexpr std::array<float, STRATUM_COUNT> CLOSEST{1.0f, 0.5f, 0.28f};
		// A crown's shade fades out just past its edge.
		constexpr float SHADE_REACH = 1.15f;
		constexpr size_t POLL_EVERY = 256;
		// Metres from one tall stretch of ground cover to the next, and its map.
		constexpr double SWARD = 9.0;
		// The same of one clump in it.
		constexpr double CLUMP = 1.7;
		constexpr uint64_t HEIGHTS = 0x5357415244;
		constexpr uint64_t CLUMPS = 0x434c554d50;

		// One site with a species chosen, before spacing thins them.
		struct Candidate {
			const PlantSite *Site = nullptr;
			uint64_t Hash = 0;
			uint64_t Priority = 0;
			uint16_t Species = 0;
			uint8_t Variant = 0;
			float Scale = 1.0f;
			float Health = 1.0f;
			float Light = 1.0f;
			float Spacing = 0.0f;
			float Crown = 0.0f;
			// Of ground cover, as `ClumpOf` has it.
			float Clump = 0.0f;
			ClimateSample Climate;
		};

		// Candidates by square cell. The cells are aligned to the world, so two
		// overlapping regions visit the ones they share in the same order.
		class Grid {
		  public:
			Grid(std::span<const Candidate> candidates, float reach) : Cell(std::max(reach, 0.05f)) {
				if (candidates.empty()) return;
				Entries.reserve(candidates.size());
				for (const Candidate &candidate : candidates) {
					const Vector3 &at = candidate.Site->Position;
					Entries.push_back({Of(at.Z), Of(at.X), at.X, at.Z, &candidate});
				}
				// `candidates` come sorted by key and lie in one array, whose order is kept.
				std::sort(Entries.begin(), Entries.end(), [](const Entry &a, const Entry &b) {
					if (a.Row != b.Row) return a.Row < b.Row;
					if (a.Column != b.Column) return a.Column < b.Column;
					return a.Of < b.Of;
				});
				FirstRow = Entries.front().Row;
				Rows.assign(static_cast<size_t>(Entries.back().Row - FirstRow) + 2, Entries.size());
				for (size_t index = Entries.size(); index-- > 0;)
					Rows[static_cast<size_t>(Entries[index].Row - FirstRow)] = index;
				// A row without an entry starts where the next one does.
				for (size_t row = Rows.size() - 1; row-- > 0;)
					Rows[row] = std::min(Rows[row], Rows[row + 1]);
			}

			// Calls `visit` with every candidate within a cell of `at`, and the square of how
			// far it is, until it returns false.
			template <class Visit> void Near(const Vector3 &at, Visit visit) const {
				const int64_t column = Of(at.X);
				const int64_t middle = Of(at.Z) - FirstRow;
				const auto rows = static_cast<int64_t>(Rows.size()) - 1;
				const Entry *entries = Entries.data();
				for (int64_t row = std::max<int64_t>(middle - 1, 0); row <= middle + 1 && row < rows; ++row) {
					// The first of the row that is not left of the cells looked at.
					size_t from = Rows[static_cast<size_t>(row)];
					const size_t end = Rows[static_cast<size_t>(row) + 1];
					for (size_t to = end; from < to;) {
						const size_t half = from + (to - from) / 2;
						if (entries[half].Column < column - 1)
							from = half + 1;
						else
							to = half;
					}
					for (const Entry *entry = entries + from; entry != entries + end; ++entry) {
						if (entry->Column > column + 1) break;
						const float x = entry->X - at.X;
						const float z = entry->Z - at.Z;
						if (!visit(*entry->Of, x * x + z * z)) return;
					}
				}
			}

		  private:
			struct Entry {
				int64_t Row;
				int64_t Column;
				float X;
				float Z;
				const Candidate *Of;
			};
			int64_t Of(float value) const {
				return static_cast<int64_t>(std::floor(value / Cell));
			}

			float Cell;
			int64_t FirstRow = 0;
			std::vector<Entry> Entries;
			// Where each row starts among the entries, and the end of the last one.
			std::vector<size_t> Rows;
		};

		// The numbers of one stratum that bound how far its plants reach.
		struct Reach {
			float Spacing = 0.0f;
			float Closest = 0.0f;
			float Crown = 0.0f;
			bool Any = false;
		};

		std::array<Reach, STRATUM_COUNT> ReachOf(std::span<const SpeciesRecipe> species) {
			std::array<Reach, STRATUM_COUNT> reaches;
			for (const SpeciesRecipe &recipe : species) {
				Reach &reach = reaches[static_cast<size_t>(recipe.Layer)];
				reach.Closest = reach.Any ? std::min(reach.Closest, recipe.Spacing) : recipe.Spacing;
				reach.Any = true;
				reach.Spacing = std::max(reach.Spacing, recipe.Spacing);
				reach.Crown =
					std::max(reach.Crown, recipe.Spread * (1.0f + recipe.SizeVariation) * SHADE_REACH);
			}
			return reaches;
		}

		// The share of sites to offer so that `share` of a full stand is left once
		// spacing has thinned it. `rivals` is how many candidates a full stand has
		// within one plant's spacing: a plant stands when it outranks them all, so of
		// `n` rivals `(1 - e^-n) / n` stand, and this is that turned around.
		float OfferFor(float share, float rivals) {
			if (share >= 1.0f || rivals < 0.01f) return share;
			return -std::log1p(-share * (1.0f - std::exp(-rivals))) / rivals;
		}

		// The noise maps one call reads at places close together.
		struct Maps {
			Maps(std::span<const SpeciesRecipe> species, const PlacementSettings &settings)
				: Climate(settings.Climate), Heights(Combine(settings.Seed, HEIGHTS), 3),
				  Clumps(Combine(settings.Seed, CLUMPS), 2) {
				Patches.reserve(species.size());
				for (const SpeciesRecipe &recipe : species)
					Patches.emplace_back(Combine(settings.Seed, HashText(recipe.Name)), 2);
			}

			ClimateMaps Climate;
			FractalMap Heights;
			FractalMap Clumps;
			// One for each species.
			std::vector<FractalMap> Patches;
		};

		// How strongly a species gathers at a place: around 1 on average, near
		// zero between its patches.
		float PatchOf(const SpeciesRecipe &recipe, FractalMap &patches, const world::WorldPoint &at) {
			if (recipe.PatchStrength <= 0.0f) return 1.0f;
			const float map = patches.At(at.X / recipe.PatchSize, at.Z / recipe.PatchSize);
			return 1.0f + (Ramp(-0.25f, 0.45f, map) * 2.2f - 1.0f) * recipe.PatchStrength;
		}

		// Which clump of ground cover a place is in, from -1 to 1: each a step or two wide,
		// with its own height and green.
		float ClumpOf(FractalMap &clumps, const world::WorldPoint &at) {
			const float map = clumps.At(at.X / CLUMP, at.Z / CLUMP);
			return Ramp(-0.4f, 0.4f, map) * 2.0f - 1.0f;
		}

		// How a plant's size leans, from -1 to 1. Trees and shrubs each have their own.
		// Ground cover mostly follows its neighbours, tall in one place and low in the
		// next, or a meadow ends at one height like a lawn.
		float SizeOf(Stratum stratum, Maps &maps, float clump, const world::WorldPoint &at, float own) {
			if (stratum != Stratum::Ground) return own;
			const float map = maps.Heights.At(at.X / SWARD, at.Z / SWARD);
			return std::clamp(
				(Ramp(-0.5f, 0.5f, map) * 2.0f - 1.0f) * 0.5f + clump * 0.6f + own * 0.2f - 0.15f, -1.0f, 1.0f
			);
		}

		float SuitabilityOf(const SpeciesRecipe &recipe, const ClimateSample &climate, float light) {
			// Cheapest to fail first.
			float suits = Suitability(recipe.Light, light);
			if (suits > 0.0f) suits *= Suitability(recipe.Slope, climate.Slope);
			if (suits > 0.0f) suits *= Suitability(recipe.WaterDistance, climate.WaterDistance);
			if (suits > 0.0f) suits *= Suitability(recipe.Temperature, climate.Temperature);
			if (suits > 0.0f) suits *= Suitability(recipe.Moisture, climate.Moisture);
			if (suits > 0.0f) suits *= Suitability(recipe.Fertility, climate.Fertility);
			return suits;
		}

		Color3 TintOf(
			const SpeciesRecipe &recipe,
			const PlacementSettings &settings,
			const Candidate &plant,
			Stream &random
		) {
			const Color3 ground = GroundColour(
				settings.Palette,
				plant.Climate,
				plant.Light,
				PlaceOf(settings.Zero, plant.Site->Position),
				settings.Seed
			);
			Color3 target = MixPerceptual(recipe.LeafColour, ground, recipe.GroundTint);
			// A plant at the edge of what it bears looks it, and no two trees turn on
			// the same day.
			const float failing = (1.0f - plant.Health) * 0.35f;
			const float autumn = AutumnInSeason(recipe, settings.Season) * random.Range(0.6f, 1.0f);
			target = MixPerceptual(target, recipe.AutumnColour, std::max(failing, autumn));
			// Low clumps are the darker ones, as what stands about them shades them.
			const float bright = random.Range(0.88f, 1.12f) * (1.0f + 0.13f * plant.Clump);
			// No two trees or shrubs are the same green: one is yellower, the next bluer.
			const float warm = recipe.Layer == Stratum::Ground ? 0.0f : random.Range(-0.13f, 0.13f);
			const auto ratio = [&](float wanted, float own) {
				return std::clamp(wanted * bright / std::max(own, 0.004f), 0.0f, 8.0f);
			};
			return {
				ratio(target.R * (1.0f + warm), recipe.LeafColour.R),
				ratio(target.G, recipe.LeafColour.G),
				ratio(target.B * (1.0f - warm), recipe.LeafColour.B)
			};
		}
	}

	float LeavesInSeason(const SpeciesRecipe &recipe, float season) {
		const float bare = Ramp(0.6f, 0.74f, season) * (1.0f - Ramp(0.9f, 1.0f, season));
		return 1.0f - bare * (1.0f - recipe.Evergreen);
	}

	float AutumnInSeason(const SpeciesRecipe &recipe, float season) {
		return Ramp(0.44f, 0.6f, season) * (1.0f - Ramp(0.88f, 0.98f, season)) * (1.0f - recipe.Evergreen);
	}

	SpeciesRecipe InSeason(SpeciesRecipe recipe, float season) {
		constexpr float STEPS = 8.0f, IN_THE_MESH = 0.75f;
		const float turned = std::round(AutumnInSeason(recipe, season) * STEPS) / STEPS * IN_THE_MESH;
		if (turned > 0.0f) {
			recipe.LeafColour = MixPerceptual(recipe.LeafColour, recipe.AutumnColour, turned);
			recipe.LeafAccent = MixPerceptual(recipe.LeafAccent, recipe.AutumnColour, turned);
		}
		return recipe;
	}

	bool BloomsInSeason(const SpeciesRecipe &recipe, float season) {
		if (recipe.BloomStart <= recipe.BloomEnd)
			return season >= recipe.BloomStart && season <= recipe.BloomEnd;
		return season >= recipe.BloomStart || season <= recipe.BloomEnd;
	}

	float VariantAge(const SpeciesRecipe &recipe, uint32_t variant) {
		const float t =
			(static_cast<float>(variant % PLANT_VARIANTS) + 1.0f) / static_cast<float>(PLANT_VARIANTS);
		// Woods hold saplings among the grown trees; ground cover grows back each
		// year and is nearly even.
		const float youngest = recipe.Layer == Stratum::Ground ? 0.8f : 0.45f;
		return youngest + (1.0f - youngest) * t;
	}

	GrowthRequest VariantRequest(const SpeciesRecipe &recipe, uint64_t seed, uint32_t variant, float season) {
		GrowthRequest request;
		request.Seed = Combine(Combine(seed, HashText(recipe.Name)), variant);
		request.Age = VariantAge(recipe, variant);
		request.Leaves = LeavesInSeason(recipe, season);
		request.Blooming = BloomsInSeason(recipe, season);
		return request;
	}

	float CrownRadius(const SpeciesRecipe &recipe, uint32_t variant, float scale) {
		return recipe.Spread * AgeScale(VariantAge(recipe, variant)) * scale;
	}

	std::array<StratumDemand, STRATUM_COUNT>
	DemandOf(std::span<const SpeciesRecipe> species, float density, bool ground) {
		const std::array<Reach, STRATUM_COUNT> reaches = ReachOf(species);
		std::array<StratumDemand, STRATUM_COUNT> demands;
		// Above full density the sites themselves move closer.
		const float crowd = std::sqrt(std::clamp(density, 1.0f, 4.0f));
		// Ground cover reads the shade of both strata above it, and each stratum
		// reads the neighbours that may push its plants out.
		float margin = 0.0f;
		for (size_t stratum = ground ? STRATUM_COUNT : static_cast<size_t>(Stratum::Ground); stratum-- > 0;) {
			const Reach &reach = reaches[stratum];
			if (!reach.Any) continue;
			// Its own shade counts only when something below it is placed.
			margin += (margin > 0.0f ? reach.Crown : 0.0f) + reach.Spacing;
			demands[stratum] = {std::max(reach.Closest * 0.7f, CLOSEST[stratum]) / crowd, margin};
		}
		return demands;
	}

	void PlacePlants(
		std::span<const SpeciesRecipe> species,
		const PlacementSettings &settings,
		const StratumSites &sites,
		const PlacementArea &area,
		std::vector<PlantInstance> &out,
		bool ground,
		const std::atomic<bool> *cancelled
	) {
		ENGINE_PROFILE("vegetation.place");
		species = species.first(std::min(species.size(), MAXIMUM_LAYER_SPECIES));
		const std::array<Reach, STRATUM_COUNT> reaches = ReachOf(species);
		const std::array<StratumDemand, STRATUM_COUNT> demands = DemandOf(species, settings.Density, ground);
		const float chance = std::clamp(settings.Density, 0.0f, 1.0f);

		// Plants that stand, tallest stratum first: what shades the next one.
		std::array<std::vector<Candidate>, STRATUM_COUNT> standing;
		std::vector<Grid> shades;
		shades.reserve(STRATUM_COUNT);
		std::vector<Candidate> candidates;
		std::vector<std::pair<uint16_t, float>> weights;
		Maps maps(species, settings);

		for (size_t stratum = 0; stratum < STRATUM_COUNT; ++stratum) {
			if (!reaches[stratum].Any) continue;
			if (stratum == static_cast<size_t>(Stratum::Ground) && !ground) break;
			candidates.clear();
			const PlacementArea reach = area.Grown(demands[stratum].Margin);
			size_t polled = 0;
			for (const PlantSite &site : sites[stratum]) {
				if (++polled % POLL_EVERY == 0 && cancelled != nullptr &&
					cancelled->load(std::memory_order_relaxed))
					return;
				if (!reach.Contains(site.Position)) continue;
				Candidate plant;
				plant.Site = &site;
				plant.Hash = Combine(Combine(settings.Seed, site.Key), stratum);
				Stream random(plant.Hash);
				// Drawn first, so a thin layer costs no climate.
				const float draw = random.Unit();
				if (draw >= chance || !(site.Weight > 0.0f)) continue;
				const world::WorldPoint place = PlaceOf(settings.Zero, site.Position);
				bool blocked = false;
				for (const Grid &shade : shades)
					shade.Near(site.Position, [&](const Candidate &above, float distance2) {
						const float edge = above.Crown * SHADE_REACH;
						if (distance2 >= edge * edge) return true;
						const SpeciesRecipe &over = species[above.Species];
						// Nothing grows out of a trunk.
						const float stem = over.StemRadius * (1.0f + over.RootFlare) * above.Scale;
						blocked = distance2 < stem * stem;
						const float distance = std::sqrt(distance2);
						plant.Light *= 1.0f - over.Shade * (1.0f - Ramp(above.Crown * 0.7f, edge, distance));
						return !blocked;
					});
				if (blocked) continue;
				plant.Climate = SampleClimate(
					settings.Climate, maps.Climate, place, site.Normal, site.Water, site.Hollow
				);

				weights.clear();
				float total = 0.0f;
				for (uint16_t index = 0; index < species.size(); ++index) {
					const SpeciesRecipe &recipe = species[index];
					if (static_cast<size_t>(recipe.Layer) != stratum || recipe.Abundance <= 0.0f) continue;
					const float suits = SuitabilityOf(recipe, plant.Climate, plant.Light);
					if (suits <= 0.0f) continue;
					total += suits * recipe.Abundance * PatchOf(recipe, maps.Patches[index], place);
					weights.emplace_back(index, total);
				}
				// Below one, part of the ground stays bare; above, species share it.
				const float pick = random.Unit() * std::max(total, 1.0f);
				const auto chosen =
					std::ranges::find_if(weights, [&](const auto &entry) { return pick < entry.second; });
				if (chosen == weights.end()) continue;
				const SpeciesRecipe &recipe = species[chosen->first];
				// Never above `chance`, so the test before the climate lost no plant.
				const float reachOver = recipe.Spacing / demands[stratum].Spacing;
				const float rivals =
					std::numbers::pi_v<float> * reachOver * reachOver * std::min(total, 1.0f);
				const float paint = std::min(site.Weight, 1.0f);
				if (draw >= OfferFor(paint * chance, rivals) / paint) continue;
				plant.Species = chosen->first;
				plant.Health = SuitabilityOf(recipe, plant.Climate, plant.Light);
				plant.Variant = static_cast<uint8_t>(random.Unit() * static_cast<float>(PLANT_VARIANTS));
				if (recipe.Layer == Stratum::Ground) plant.Clump = ClumpOf(maps.Clumps, place);
				const float size = SizeOf(recipe.Layer, maps, plant.Clump, place, random.Signed());
				plant.Scale = (1.0f + size * recipe.SizeVariation) * (0.75f + 0.25f * plant.Health);
				plant.Spacing = recipe.Spacing;
				plant.Crown = CrownRadius(recipe, plant.Variant, plant.Scale);
				plant.Priority = core::math::noise::Mix(plant.Hash);
				candidates.push_back(plant);
			}

			std::ranges::sort(candidates, [](const Candidate &a, const Candidate &b) {
				return std::tie(a.Site->Key, a.Site->Position.X, a.Site->Position.Z) <
					   std::tie(b.Site->Key, b.Site->Position.X, b.Site->Position.Z);
			});
			// One pass: a plant falls to any candidate that outranks it, standing or
			// not. A second pass would let the edge of the region decide.
			const Grid neighbours(candidates, reaches[stratum].Spacing);
			std::vector<Candidate> &stand = standing[stratum];
			for (const Candidate &plant : candidates) {
				if (++polled % POLL_EVERY == 0 && cancelled != nullptr &&
					cancelled->load(std::memory_order_relaxed))
					return;
				bool stands = true;
				neighbours.Near(plant.Site->Position, [&](const Candidate &other, float distance2) {
					if (other.Priority < plant.Priority || &other == &plant) return true;
					const float apart = (plant.Spacing + other.Spacing) * 0.5f;
					if (distance2 >= apart * apart) return true;
					stands = other.Priority == plant.Priority && other.Site->Key < plant.Site->Key;
					return stands;
				});
				if (stands) stand.push_back(plant);
			}
			if (stratum + 1 < STRATUM_COUNT) shades.emplace_back(stand, reaches[stratum].Crown);

			for (const Candidate &plant : stand) {
				if (!area.Contains(plant.Site->Position)) continue;
				const SpeciesRecipe &recipe = species[plant.Species];
				// Its own stream, so a new draw above does not change every colour.
				Stream random = Stream(plant.Hash).Fork(1);
				PlantInstance instance;
				instance.Key = Combine(plant.Site->Key, stratum);
				instance.Species = plant.Species;
				instance.Variant = plant.Variant;
				instance.Layer = recipe.Layer;
				instance.Up = Vector3{0.0f, 1.0f, 0.0f}.Lerp(plant.Site->Normal, recipe.SlopeAlign).Unit();
				instance.Position = plant.Site->Position - instance.Up * (recipe.Sink * plant.Scale);
				instance.Turn = random.Unit();
				instance.Scale = plant.Scale;
				instance.Tint = TintOf(recipe, settings, plant, random);
				out.push_back(instance);
			}
		}
	}
}
