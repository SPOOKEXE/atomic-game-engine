#include "ClimateRules.hpp"
#include "KeptPatches.hpp"
#include "PlanetWoods.hpp"
#include "RoundPlacement.hpp"
#include "Seeds.hpp"
#include "SolidMap.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Placement.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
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
		constexpr double CLUMP_WIDTH = 1.7;
		constexpr uint64_t HEIGHTS = 0x5357415244;
		constexpr uint64_t LEAVES = 0x4c4541564553;
		constexpr uint64_t CLUMPS = 0x434c554d50;

		// One site with a species chosen, before spacing thins them.
		//
		// @tparam Space `FlatSpace` or `RoundSpace`: what differs between the two kinds of ground.
		template <class Space> struct Candidate {
			const typename Space::Site *Site = nullptr;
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
		template <class Space> class Grid {
		  public:
			using Plant = Candidate<Space>;
			using Spot = typename Space::Spot;

			Grid(const Space &space, std::span<const Plant> candidates, float reach)
				: Grid(space, candidates, reach, 0.0f, std::numeric_limits<float>::infinity()) {}

			// Of the candidates alone whose spacing is at least `closest` and under `widest`.
			Grid(
				const Space &space,
				std::span<const Plant> candidates,
				float reach,
				float closest,
				float widest
			)
				: Ground(&space), Cell(std::max(reach, 0.05f)) {
				for (const Plant &candidate : candidates) {
					if (candidate.Spacing < closest || candidate.Spacing >= widest) continue;
					const Spot at = space.SpotOf(*candidate.Site);
					Entries.push_back({Of(at.Down), Of(at.Across), at, &candidate});
				}
				if (Entries.empty()) return;
				int64_t lastRow = FirstRow = Entries.front().Row,
						lastColumn = FirstColumn = Entries.front().Column;
				for (const Entry &entry : Entries) {
					FirstRow = std::min(FirstRow, entry.Row), lastRow = std::max(lastRow, entry.Row);
					FirstColumn = std::min(FirstColumn, entry.Column);
					lastColumn = std::max(lastColumn, entry.Column);
				}
				RowCount = lastRow - FirstRow + 1, ColumnCount = lastColumn - FirstColumn + 1;
				// Counted into their cells, which keeps the order of `candidates` in each.
				Starts.assign(static_cast<size_t>(RowCount * ColumnCount) + 1, 0);
				const auto cellOf = [&](const Entry &entry) {
					return static_cast<size_t>(
						(entry.Row - FirstRow) * ColumnCount + entry.Column - FirstColumn
					);
				};
				for (const Entry &entry : Entries)
					++Starts[cellOf(entry) + 1];
				for (size_t cell = 1; cell < Starts.size(); ++cell)
					Starts[cell] += Starts[cell - 1];
				std::vector<uint32_t> next(Starts.begin(), Starts.end() - 1);
				Places.resize(Entries.size());
				for (const Entry &entry : Entries)
					Places[next[cellOf(entry)]++] = {entry.At, entry.Of};
				Entries = {};
			}

			// Calls `visit` with every candidate within a cell of `site`, and the square of how
			// far it is, until it returns false.
			template <class Visit> void Near(const typename Space::Site &site, Visit visit) const {
				const Spot at = Ground->SpotOf(site);
				const int64_t row = Of(at.Down), column = Of(at.Across);
				Look(at, row - 1, row + 1, column - 1, column + 1, visit);
			}

			// The same with every candidate within `reach` metres, and some past it.
			template <class Visit> void Near(const Spot &at, float reach, Visit visit) const {
				Look(
					at,
					Of(at.Down - reach),
					Of(at.Down + reach),
					Of(at.Across - reach),
					Of(at.Across + reach),
					visit
				);
			}

		  private:
			struct Entry {
				int64_t Row;
				int64_t Column;
				Spot At;
				const Plant *Of;
			};
			struct Place {
				Spot At;
				const Plant *Of;
			};
			template <class Number> int64_t Of(Number value) const {
				return static_cast<int64_t>(std::floor(value / Cell));
			}

			template <class Visit>
			void Look(
				const Spot &at, int64_t firstRow, int64_t lastRow, int64_t left, int64_t right, Visit &visit
			) const {
				firstRow = std::max<int64_t>(firstRow - FirstRow, 0);
				lastRow = std::min(lastRow - FirstRow, RowCount - 1);
				left = std::max<int64_t>(left - FirstColumn, 0);
				right = std::min(right - FirstColumn, ColumnCount - 1);
				if (left > right) return;
				for (int64_t row = firstRow; row <= lastRow; ++row) {
					const Place *place =
						Places.data() + Starts[static_cast<size_t>(row * ColumnCount + left)];
					const Place *const end =
						Places.data() + Starts[static_cast<size_t>(row * ColumnCount + right) + 1];
					for (; place != end; ++place)
						if (!visit(*place->Of, Space::Squared(place->At, at))) return;
				}
			}

			const Space *Ground;
			float Cell;
			int64_t FirstRow = 0, FirstColumn = 0, RowCount = 0, ColumnCount = 0;
			// While it is made.
			std::vector<Entry> Entries;
			// By row and column, and where each cell starts among them, with the end of the last one.
			std::vector<Place> Places;
			std::vector<uint32_t> Starts;
		};

		// Who among the candidates of one stratum outranks another. They lie in bands by the room
		// they ask for, each twice the last, so that one broad herb does not have every blade of
		// grass look as far around itself as that herb does.
		template <class Space> class Rivals {
		  public:
			using Plant = Candidate<Space>;

			Rivals(const Space &space, std::span<const Plant> candidates) : Ground(&space) {
				float closest = std::numeric_limits<float>::infinity(), widest = 0.0f;
				for (const Plant &plant : candidates) {
					closest = std::min(closest, plant.Spacing);
					widest = std::max(widest, plant.Spacing);
				}
				if (candidates.empty()) return;
				for (float from = std::max(closest, 0.05f), least = 0.0f; least <= widest; from *= 2.0f) {
					const float to = from * 2.0f;
					Bands.push_back({std::min(to, widest), Grid<Space>(space, candidates, to, least, to)});
					least = to;
				}
			}

			// Whether no plant that comes first is closer than half the room of both.
			bool Stands(const Plant &plant) const {
				const auto at = Ground->SpotOf(*plant.Site);
				bool stands = true;
				for (const Band &band : Bands) {
					// A little more, for what the distance and the cells round off, far from zero above all.
					const float far = static_cast<float>(std::abs(at.Across) + std::abs(at.Down));
					const float reach = (plant.Spacing + band.Widest) * 0.5005f + 0.01f + far * 1e-6f;
					const float reach2 = reach * reach;
					band.Plants.Near(at, reach, [&](const Plant &other, float distance2) {
						// Most are told off by this alone, without a look at the plant itself.
						if (distance2 >= reach2) return true;
						const float apart = (plant.Spacing + other.Spacing) * 0.5f;
						if (distance2 >= apart * apart) return true;
						if (other.Priority < plant.Priority || &other == &plant) return true;
						stands = other.Priority == plant.Priority && other.Site->Key < plant.Site->Key;
						return stands;
					});
					if (!stands) break;
				}
				return stands;
			}

		  private:
			struct Band {
				float Widest;
				Grid<Space> Plants;
			};
			const Space *Ground;
			std::vector<Band> Bands;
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

		// How strongly a species gathers at a place: around 1 on average, near
		// zero between its patches.
		//
		// @param map What its own noise is there.
		float PatchOf(const SpeciesRecipe &recipe, float map) {
			return 1.0f + (Ramp(-0.25f, 0.45f, map) * 2.2f - 1.0f) * recipe.PatchStrength;
		}

		// Which clump of ground cover a place is in, from -1 to 1: each a step or two wide,
		// with its own height and green.
		float ClumpOf(float map) {
			return Ramp(-0.4f, 0.4f, map) * 2.0f - 1.0f;
		}

		// How a plant's size leans, from -1 to 1. Trees and shrubs each have their own.
		// Ground cover mostly follows its neighbours, tall in one place and low in the
		// next, or a meadow ends at one height like a lawn.
		float SizeOf(float map, float clump, float own) {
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

		template <class Space>
		Color3 TintOf(
			const SpeciesRecipe &recipe,
			const PlacementSettings &settings,
			Space &space,
			const Candidate<Space> &plant,
			Stream &random
		) {
			const Color3 ground = space.GroundAt(plant.Climate, plant.Light, *plant.Site);
			Color3 target = Space::LeavesOn(recipe, ground, plant.Hash);
			// A plant at the edge of what it bears looks it, and no two trees turn on
			// the same day.
			const float failing = (1.0f - plant.Health) * Space::FAILING;
			const float autumn = AutumnInSeason(recipe, settings.Season) * random.Range(0.6f, 1.0f);
			target = MixPerceptual(target, recipe.AutumnColour, std::max(failing, autumn));
			// Low clumps are the darker ones, as what stands about them shades them.
			const bool woody = recipe.Layer != Stratum::Ground;
			const float bright =
				random.Range(woody ? Space::DARKEST : 0.88f, woody ? Space::LIGHTEST : 1.12f) *
				(1.0f + 0.13f * plant.Clump);
			// No two trees or shrubs are the same green: one is yellower, the next bluer.
			const float warm = woody ? random.Range(-Space::WARMEST, Space::WARMEST) : 0.0f;
			const auto ratio = [&](float wanted, float own) {
				return std::clamp(wanted * bright / std::max(own, 0.004f), 0.0f, 8.0f);
			};
			const Color3 mesh = Space::MeshOf(recipe);
			return {
				ratio(target.R * (1.0f + warm), mesh.R),
				ratio(target.G, mesh.G),
				ratio(target.B * (1.0f - warm), mesh.B)
			};
		}
	}

	Color3 SeenLeaves(const SpeciesRecipe &recipe) {
		const Color3 mixed = recipe.LeafColour.Lerp(recipe.LeafAccent, 0.5f);
		if (recipe.Layer != Stratum::Canopy) return mixed;
		const auto light = [](const Color3 &of) { return 0.21f * of.R + 0.72f * of.G + 0.07f * of.B; };
		return mixed * (light(recipe.LeafColour) / std::max(light(mixed), 0.004f));
	}

	Color3 LeavesOnGround(const SpeciesRecipe &recipe, const Color3 &ground, float own) {
		constexpr std::array<float, STRATUM_COUNT> LEAST{0.0f, 0.6f, 0.5f};
		const float soil = std::max(recipe.GroundTint, LEAST[static_cast<size_t>(recipe.Layer)]);
		Color3 leaves = MixPerceptual(recipe.LeafColour, ground, soil * (1.0f - own));
		if (recipe.Layer != Stratum::Canopy) return leaves;
		// A yellow crown over green grass looks sick, so it gives up half of what it is yellower.
		const float yellow = leaves.R / std::max(leaves.G, 0.004f),
					here = ground.R / std::max(ground.G, 0.004f);
		if (yellow > here) leaves.R = leaves.G * std::sqrt(yellow * here);
		return leaves;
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

	namespace {
		// Flat ground, on X and Z.
		class FlatSpace {
		  public:
			using Site = PlantSite;
			struct Spot {
				float Across = 0.0f, Down = 0.0f;
			};
			// How far the leaves of two trees or shrubs may differ in light and from yellow to blue.
			//@{
			static constexpr float DARKEST = 0.88f, LIGHTEST = 1.12f, WARMEST = 0.13f;
			//@}
			// How far the leaves of a plant turn that hardly bears its climate.
			static constexpr float FAILING = 0.35f;
			// What a plant's leaves are to look like, and what they are in its mesh.
			//@{
			static Color3 LeavesOn(const SpeciesRecipe &recipe, const Color3 &ground, uint64_t) {
				return MixPerceptual(recipe.LeafColour, ground, recipe.GroundTint);
			}
			static Color3 MeshOf(const SpeciesRecipe &recipe) {
				return recipe.LeafColour;
			}
			//@}

			FlatSpace(
				std::span<const SpeciesRecipe> species,
				const PlacementSettings &settings,
				const StratumSites &sites,
				const PlacementArea &area
			)
				: Settings(settings), Offered(sites), Area(area), Around(area), Climate(settings.Climate),
				  Heights(Combine(settings.Seed, HEIGHTS), 3), Clumps(Combine(settings.Seed, CLUMPS), 2) {
				Patches.reserve(species.size());
				for (const SpeciesRecipe &recipe : species)
					Patches.emplace_back(Combine(settings.Seed, HashText(recipe.Name)), 2);
			}

			// The sites of a stratum, and from here on what lies within its margin.
			std::span<const Site> Sites(size_t stratum, const StratumDemand &demand) {
				Around = Area.Grown(demand.Margin);
				return Offered[stratum];
			}
			double SpacingOf(size_t, const StratumDemand &demand) const {
				return demand.Spacing;
			}
			bool Reaches(const Site &site) const {
				return Around.Contains(site.Position);
			}
			bool Inside(const Site &site) const {
				return Area.Contains(site.Position);
			}
			static float SpacingFor(uint16_t, const SpeciesRecipe &recipe, float) {
				return recipe.Spacing;
			}
			static uint8_t VariantOf(uint16_t, float drawn) {
				return IndividualOf(PLANT_VARIANTS, drawn);
			}
			static float WeightOf(const Site &site) {
				return site.Weight;
			}

			Spot SpotOf(const Site &site) const {
				return {site.Position.X, site.Position.Z};
			}
			static float Squared(const Spot &a, const Spot &b) {
				const float x = a.Across - b.Across;
				const float z = a.Down - b.Down;
				return x * x + z * z;
			}
			static auto OrderOf(const Site &site) {
				return std::tie(site.Key, site.Position.X, site.Position.Z);
			}

			// The climate of a site. What is asked next is asked there.
			ClimateSample ClimateAt(const Site &site) {
				Place = PlaceOf(Settings.Zero, site.Position);
				return SampleClimate(Settings.Climate, Climate, Place, site.Normal, site.Water, site.Hollow);
			}
			// How much of a species its own noise and its biomes let grow.
			float ShareOf(uint16_t index, const SpeciesRecipe &recipe) {
				if (recipe.PatchStrength <= 0.0f) return 1.0f;
				return PatchOf(
					recipe, Patches[index].At(Place.X / recipe.PatchSize, Place.Z / recipe.PatchSize)
				);
			}
			static float ThinnedTo(uint16_t, const SpeciesRecipe &) {
				return 1.0f;
			}
			static float StandOf(uint16_t, const SpeciesRecipe &) {
				return 1.0f;
			}
			static bool Grows(uint16_t) {
				return true;
			}
			static bool IsWild(uint16_t) {
				return true;
			}
			static float MostAt(size_t, bool) {
				return std::numeric_limits<float>::infinity();
			}
			bool Belongs(uint16_t) const {
				return true;
			}
			static float
			SuitabilityFor(uint16_t, const SpeciesRecipe &recipe, const ClimateSample &climate, float light) {
				return SuitabilityOf(recipe, climate, light);
			}
			// Woods of flat ground stay as saved worlds have them.
			static void Gather(std::span<std::pair<uint16_t, float>>) {}
			float ClumpHere() {
				return Clumps.At(Place.X / CLUMP_WIDTH, Place.Z / CLUMP_WIDTH);
			}
			float SwardHere() {
				return Heights.At(Place.X / SWARD, Place.Z / SWARD);
			}
			Color3 GroundAt(const ClimateSample &climate, float light, const Site &site) const {
				return GroundColour(
					Settings.Palette, climate, light, PlaceOf(Settings.Zero, site.Position), Settings.Seed
				);
			}

			// Where a plant stands before it sinks, and which way.
			bool Stand(const Site &site, const SpeciesRecipe &recipe, Vector3 &at, Vector3 &up) const {
				up = Vector3{0.0f, 1.0f, 0.0f}.Lerp(site.Normal, recipe.SlopeAlign).Unit();
				at = site.Position;
				return true;
			}

		  private:
			const PlacementSettings &Settings;
			const StratumSites &Offered;
			const PlacementArea &Area;
			PlacementArea Around;
			world::WorldPoint Place;
			// Read at places close together.
			ClimateMaps Climate;
			FractalMap Heights;
			FractalMap Clumps;
			// One for each species.
			std::vector<FractalMap> Patches;
		};

		constexpr uint64_t DRIFTS = 0x6472696674, MOTTLES = 0x6d6f74746c, SOILS = 0x534f494c;

		// How far the noon sun stands on a slope of a body whose axis is Y: it shines from over the
		// equator, so at the equator no side has more of it.
		float SunnyOf(const RoundSite &site) {
			const float across = std::sqrt(site.Up.X * site.Up.X + site.Up.Z * site.Up.Z);
			if (across < 0.001f) return 0.0f;
			const Vector3 noon{site.Up.X / across, 0.0f, site.Up.Z / across};
			const Vector3 level = noon - site.Up * noon.Dot(site.Up);
			return std::clamp(site.Normal.Dot(level), -1.0f, 1.0f);
		}

		ClimateSample SampleRound(const PlacementSettings &settings, const RoundSite &site, float soil) {
			ClimateSample sample;
			sample.Slope = SlopeOf({0.0f, site.Normal.Dot(site.Up), 0.0f});
			const float steep = std::min(sample.Slope * (1.0f / 60.0f), 1.0f);
			const float sunny = SunnyOf(site);
			sample.Temperature = site.Climate.Temperature + sunny * SUN_WARMS;
			sample.WaterDistance = std::clamp(site.OverWater, -10000.0f, 10000.0f);
			const float moisture = site.Climate.Moisture - sunny * SUN_DRIES - steep * STEEP_DRIES +
								   site.Hollow * GATHERED_WATER;
			sample.Moisture = MoistureBy(sample.WaterDistance, moisture);
			sample.Fertility = std::clamp(
				settings.Climate.Fertility +
					std::clamp(soil * 1.7f, -1.0f, 1.0f) * settings.Climate.FertilityVariation -
					(site.Climate.Rock - 0.5f) * 0.3f - steep * STEEP_BARES + site.Hollow * GATHERED_SOIL,
				0.0f,
				1.0f
			);
			return sample;
		}

		float NoiseAt(SolidMap &map, const RoundSite &site, double wide) {
			return map.At(site.Foot[0] / wide, site.Foot[1] / wide, site.Foot[2] / wide);
		}

		// The ground of a round body.
		class RoundSpace {
		  public:
			using Site = RoundSite;
			struct Spot {
				double Across = 0.0, Down = 0.0;
				PlanetPlace Foot{};
			};
			// More than on flat ground: whole forests are seen from the air, where a roof of one green is
			// a carpet.
			//@{
			static constexpr float DARKEST = 0.74f, LIGHTEST = 1.2f, WARMEST = 0.12f;
			//@}
			// A plant is at home in all of its biome, however far that goes past its own niche.
			static constexpr float FAILING = 0.1f;
			// Few plants keep the green, the grey or the yellow they have by themselves.
			//@{
			static Color3 LeavesOn(const SpeciesRecipe &recipe, const Color3 &ground, uint64_t hash) {
				constexpr float RARE = 0.93f;
				return LeavesOnGround(
					recipe, ground, 0.8f * Ramp(RARE, 1.0f, Stream(hash).Fork(LEAVES).Unit())
				);
			}
			static Color3 MeshOf(const SpeciesRecipe &recipe) {
				return SeenLeaves(recipe);
			}
			//@}
			// The part of their shrubs that stands between the thickets, and what thickets and gaps have on
			// average. The ground draws the shrubs far off by the same numbers.
			static constexpr float LONE = 0.1f, THICK = LONE + (1.0f - LONE) * scene::THICKETS;
			// The part of its grass that bare sand has.
			static constexpr float TUFTS = 0.12f;
			// What `scene::GroupedAt` is on average, beside its most.
			static constexpr float GROUPS = 1.0f / 1.9f;

			RoundSpace(
				std::span<const SpeciesRecipe> species,
				std::span<const uint32_t> biomes,
				const PlacementSettings &settings,
				RoundSoil &soil,
				ChunkKey key,
				GatheredRoundSites sites
			)
				: Settings(settings), Biomes(biomes), Soil(soil), Gathered(std::move(sites)),
				  Fertile(Combine(settings.Seed, SOILS), 3), Heights(Combine(settings.Seed, HEIGHTS), 3),
				  Clumps(Combine(settings.Seed, CLUMPS), 2), Drifts(Combine(settings.Seed, DRIFTS), 3),
				  Mottles(Combine(settings.Seed, MOTTLES), 2), Shift(scene::WoodShiftOf(settings.Seed)),
				  Woods(settings.Seed), Patches(species.size()), Names(species) {
				LookAt(key);
				Individuals = IndividualsOf(species, biomes);
			}

			// Tells spots along the axes of a chunk's face from here on: whoever asks for a chunk looks at
			// its plants along the same two.
			void LookAt(ChunkKey key) {
				const scene::PlanetFaceAxes axes =
					scene::PlanetFaceAxesOf(static_cast<uint32_t>(key.Face) % scene::PLANET_FACES);
				Right = axes.Right;
				Down = axes.Down;
			}

			std::span<const Site> Sites(size_t stratum, const StratumDemand &) const {
				return Gathered[stratum];
			}
			double SpacingOf(size_t stratum, const StratumDemand &) const {
				return Soil.SpacingOf(stratum);
			}
			static bool Reaches(const Site &) {
				return true;
			}
			static bool Inside(const Site &site) {
				return site.Inside;
			}
			static float WeightOf(const Site &) {
				return 1.0f;
			}
			uint8_t VariantOf(uint16_t index, float drawn) const {
				return IndividualOf(Individuals[index], drawn);
			}

			Spot SpotOf(const Site &site) const {
				Spot spot{0.0, 0.0, site.Foot};
				for (size_t axis = 0; axis < 3; ++axis) {
					spot.Across += Right[axis] * site.Foot[axis];
					spot.Down += Down[axis] * site.Foot[axis];
				}
				return spot;
			}
			static float Squared(const Spot &a, const Spot &b) {
				return static_cast<float>(SquaredBetween(a.Foot, b.Foot));
			}
			static auto OrderOf(const Site &site) {
				return std::tie(site.Key, site.Foot[0], site.Foot[2]);
			}

			ClimateSample ClimateAt(const Site &site) {
				Here = &site;
				Shares = scene::PlanetBiomesOf(site.Climate, site.FromWater);
				Woody = PlanetWoods::WoodySharesOf(Shares);
				Wooded = -1.0f;
				Thicket = Bush = -1.0f;
				Sand = -1.0f;
				return SampleRound(Settings, site, NoiseAt(Fertile, site, Settings.Climate.Scale));
			}
			// Whether this body has the species at all, and whether its biomes are here.
			//@{
			bool Grows(uint16_t index) const {
				return Biomes[index] != NO_BIOME;
			}
			bool IsWild(uint16_t index) const {
				return Biomes[index] == 0;
			}
			bool Belongs(uint16_t index) const {
				return ShareIn(Shares, index) > 0.0f;
			}
			//@}
			float ShareOf(uint16_t index, const SpeciesRecipe &recipe) {
				const float share = ShareIn(recipe.Layer == Stratum::Ground ? Shares : Woody, index);
				if (recipe.PatchStrength <= 0.0f) return share;
				std::optional<SolidMap> &patches = Patches[index];
				if (!patches) patches.emplace(Combine(Settings.Seed, HashText(recipe.Name)), 2);
				return share * PatchOf(recipe, NoiseAt(*patches, *Here, recipe.PatchSize));
			}
			// The share of a full stand that shrubs come to at a very place: all of it in a thicket and few
			// between two. Each kind by its own patches alone, they fill each other's gaps and stand as
			// evenly as if somebody had set them out. Under the roof of a wood they stand wherever light
			// falls in, and are not thinned at all: that would leave more room to ferns than to hazels.
			//
			// In a thicket those that are more than a step apart gather in bushes of three to eight that
			// touch, for one by one and as far from each other as they can be they look planted.
			float ThicketFor(const SpeciesRecipe &recipe) {
				LookForThicket();
				if (Bush < 0.0f) {
					constexpr double BUSH = 12.0;
					const scene::PlanetPlace &foot = Here->Foot;
					Bush = Thicket > 0.0f
							   ? scene::ThicketAt({foot[0] * BUSH, foot[1] * BUSH, foot[2] * BUSH}, Shift)
							   : 0.0f;
				}
				const float open = InBushes(recipe) ? Thicket * Bush : Thicket;
				return open + (1.0f - open) * Roofed();
			}
			static bool InBushes(const SpeciesRecipe &recipe) {
				return recipe.Spacing >= 1.0f;
			}
			// How much of that the open land between copses and between groups of trees leaves.
			float ThinnedTo(uint16_t index, const SpeciesRecipe &recipe) {
				// What was named without a biome keeps to its own niche and to no copse.
				if (recipe.Layer != Stratum::Canopy || Biomes[index] == 0) return 1.0f;
				LookForWood();
				const float thin = ThinPart(index);
				return thin + (1.0f - thin) * Wooded * Grouped;
			}
			// No less than `StandOf` is for any species of a stratum, and so than the share of sites a plant
			// is offered at: `OfferFor` is never above it. Most sites of open land are done with after this.
			//
			// @param wild Whether one of them keeps to no biome.
			float MostAt(size_t stratum, bool wild) {
				constexpr float ROUNDING = 1.0001f;
				if (wild) return std::numeric_limits<float>::infinity();
				const float strand = Woods.StrandAt(Shares, Here->Foot, Here->OverWater);
				if (strand <= 0.0f || stratum == static_cast<size_t>(Stratum::Ground))
					return strand * ROUNDING;
				if (stratum == static_cast<size_t>(Stratum::Understory)) {
					LookForThicket();
					return strand * (Thicket + (1.0f - Thicket) * Roofed()) * ROUNDING;
				}
				// Where no biome has trees that stand thinly, they keep to woods and copses.
				if (ThinShareOf(~0u) > 0.0f) return strand * ROUNDING;
				LookForWood();
				return Wooded * Grouped > 0.0f ? strand * ROUNDING : 0.0f;
			}
			// The share of a full stand that shrubs and trees of open land come to at a very place, for they
			// keep together and leave gaps. Weights cannot say that: every place has a score of sites, and
			// where a few of those are left the ground is as full as with all.
			float StandOf(uint16_t index, const SpeciesRecipe &recipe) {
				if (Biomes[index] == 0) return 1.0f;
				const float strand = Woods.StrandAt(Shares, Here->Foot, Here->OverWater);
				if (strand <= 0.0f) return strand;
				if (recipe.Layer == Stratum::Ground) return strand * (1.0f - (1.0f - TUFTS) * OpenSand());
				if (recipe.Layer == Stratum::Understory)
					return strand * ThicketFor(recipe) *
						   std::min(ShareIn(Woody, index) / ShareIn(Shares, index), 1.0f);
				const float thin = ThinPart(index);
				if (thin <= 0.0f) return strand;
				const float open =
					ThinShareOf(~0u) * std::min(Woods.GroupedAt({}, Here->Foot) * GROUPS, 1.0f);
				return strand * (1.0f - thin + thin * open);
			}
			// A biome's share already says how well its climate is met. What a species wants of warmth
			// and wet then only leans it to one side of its biome.
			float SuitabilityFor(
				uint16_t index, const SpeciesRecipe &recipe, const ClimateSample &climate, float light
			) const {
				if (Biomes[index] == 0) return SuitabilityOf(recipe, climate, light);
				float suits = Suitability(recipe.Light, light);
				if (suits > 0.0f) suits *= Suitability(recipe.Slope, climate.Slope);
				if (suits > 0.0f) suits *= Suitability(recipe.WaterDistance, climate.WaterDistance);
				if (suits > 0.0f) suits *= Suitability(recipe.Fertility, climate.Fertility);
				if (suits > 0.0f)
					suits *= 0.25f + 0.75f * Suitability(recipe.Temperature, climate.Temperature) *
										 Suitability(recipe.Moisture, climate.Moisture);
				return suits;
			}
			// Metres to the next plant of a kind. In a closed wood trees stand crown to crown, however far
			// apart their recipe has them in the open. What stands in groups is closer there by what the gaps
			// take, so that a wide land has as many as without them. Giants keep their distance.
			//
			// @param closest What sites are apart.
			float SpacingFor(uint16_t index, const SpeciesRecipe &recipe, float closest) {
				constexpr float CROWNS = 1.08f;
				if (recipe.Layer == Stratum::Ground || Biomes[index] == 0 || recipe.Spacing >= GIANT_SPACING)
					return recipe.Spacing;
				const auto grouped = [&](float share) {
					return std::max(recipe.Spacing * std::sqrt(share), std::min(closest, recipe.Spacing));
				};
				if (recipe.Layer == Stratum::Understory) {
					const float full = InBushes(recipe) ? THICK * scene::THICKETS : THICK;
					return grouped(full + (1.0f - full) * Roofed());
				}
				const float open = grouped(1.0f - (1.0f - GROUPS) * ThinPart(index));
				if (Wooded <= 0.0f) return open;
				const float packed =
					std::clamp(recipe.Spread * CROWNS, closest, std::max(recipe.Spacing, closest));
				return open + (std::min(packed, open) - open) * Shaded();
			}
			// Trees of one kind stand together in groves some hundred metres wide. Mixed tree by tree, a wood
			// seen from above is speckle. Giants stand one by one over all of them. How many trees there are
			// in all stays as it was. `terrain-woods.glsl` has the same groves from afar.
			//
			// @param weights Each species with the sum of the weights up to and with its own.
			void Gather(std::span<std::pair<uint16_t, float>> weights) {
				if (weights.size() < 2) return;
				Row.clear();
				float all = 0.0f, before = 0.0f;
				for (const auto &[index, upTo] : weights) {
					const float own = upTo - std::exchange(before, upTo);
					const SpeciesRecipe &recipe = Names[index];
					const bool alone = recipe.Spacing >= GIANT_SPACING;
					if (!alone) all += own;
					Row.push_back({alone ? 0 : GrovePlaceOf(recipe), own, alone});
				}
				if (all <= 0.0f) return;
				const float grove = scene::GroveAt(Here->Foot, Shift);
				float sum = 0.0f;
				for (size_t at = 0; at < Row.size(); ++at) {
					const InRow &tree = Row[at];
					if (!tree.Alone) {
						float from = 0.0f;
						for (const InRow &other : Row)
							if (!other.Alone && other.Place < tree.Place) from += other.Weight;
						sum += all * scene::GroveShare(grove, from / all, (from + tree.Weight) / all);
					} else
						sum += tree.Weight;
					weights[at].second = sum;
				}
			}
			float ClumpHere() {
				return NoiseAt(Clumps, *Here, CLUMP_WIDTH);
			}
			float SwardHere() {
				return NoiseAt(Heights, *Here, SWARD);
			}
			Color3 GroundAt(const ClimateSample &climate, float light, const Site &site) {
				const float vary = NoiseAt(Drifts, site, 23.0) * 0.2f + NoiseAt(Mottles, site, 4.5) * 0.12f;
				return GroundColour(Settings.Palette, climate, light, vary);
			}

			bool Stand(const Site &site, const SpeciesRecipe &recipe, Vector3 &at, Vector3 &up) {
				Vector3 normal;
				if (!Soil.Settle(site, recipe.Layer != Stratum::Ground, at, normal)) return false;
				up = site.Up.Lerp(normal, recipe.SlopeAlign).Unit();
				Altitudes += site.Altitude;
				++Stood;
				return true;
			}
			float MeanAltitude() const {
				return Stood == 0 ? 0.0f : static_cast<float>(Altitudes / static_cast<double>(Stood));
			}

		  private:
			// How far a place is out on the bare sand of a desert. That lies in stretches of some 400 metres,
			// half of the land, with more thickets and grass between them.
			float OpenSand() {
				if (Sand >= 0.0f) return Sand;
				constexpr double WIDE = 0.125;
				const float desert = Shares[size_t(scene::PlanetBiome::Desert)];
				Sand = 0.0f;
				if (desert > 0.0f) {
					const scene::PlanetPlace &foot = Here->Foot;
					Sand = desert *
						   (1.0f - scene::ThicketAt({foot[0] * WIDE, foot[1] * WIDE, foot[2] * WIDE}, Shift));
				}
				return Sand;
			}
			void LookForThicket() {
				if (Thicket >= 0.0f) return;
				Thicket = (LONE + (1.0f - LONE) * scene::ThicketAt(Here->Foot, Shift)) * (1.0f - OpenSand());
			}
			void LookForWood() {
				if (Wooded >= 0.0f) return;
				Wooded = Woods.WoodedAt(Shares, Here->Foot);
				Grouped = Woods.GroupedAt(Shares, Here->Foot);
			}
			// Whether a place is under the roof of a wood, as opposed to in a clearing or open land.
			float Shaded() {
				LookForWood();
				return Wooded * PlanetWoods::ClosedIn(Shares);
			}
			// The same for shrubs, all of it already where land of another kind has a small part.
			float Roofed() {
				return Ramp(0.2f, 0.8f, Shaded());
			}
			// The share of the trees here that those of these biomes make in which trees stand thinly.
			float ThinShareOf(uint32_t biomes) const {
				float share = 0.0f;
				for (uint32_t left = biomes & ((1u << scene::PLANET_BIOMES) - 1); left != 0;
					 left &= left - 1) {
					const auto biome = static_cast<size_t>(std::countr_zero(left));
					if (BiomeWoods()[biome].Stands == WoodStand::Thin) share += Woody[biome];
				}
				return share;
			}
			// How much of a tree is one of open land and how little one of forests and copses.
			float ThinPart(uint16_t index) const {
				const float share = ShareIn(Woody, index);
				return share > 0.0f ? ThinShareOf(Biomes[index]) / share : 0.0f;
			}
			float ShareIn(const scene::PlanetBiomeShares &shares, uint16_t index) const {
				uint32_t left = Biomes[index];
				if (left == 0) return 1.0f;
				float share = 0.0f;
				for (left &= ~NO_BIOME; left != 0; left &= left - 1)
					share += shares[static_cast<size_t>(std::countr_zero(left))];
				return share;
			}

			const PlacementSettings &Settings;
			std::span<const uint32_t> Biomes;
			RoundSoil &Soil;
			GatheredRoundSites Gathered;
			double Altitudes = 0.0;
			size_t Stood = 0;
			std::array<int32_t, 3> Right{}, Down{};
			// The site whose climate was asked for last, and the biomes there.
			const Site *Here = nullptr;
			scene::PlanetBiomeShares Shares{};
			// As `PlanetWoods::WoodySharesOf` has them, for trees and shrubs.
			scene::PlanetBiomeShares Woody{};
			// As `PlanetWoods::WoodedAt` has it, or less than zero until a tree asks.
			float Wooded = -1.0f;
			// As `PlanetWoods::GroupedAt` has it, since then.
			float Grouped = 1.0f;
			// How much of a thicket and of a bush in it is here, or less than zero until a shrub asks.
			float Thicket = -1.0f, Bush = -1.0f;
			// As `OpenSand` has it, or less than zero until a plant asks.
			float Sand = -1.0f;
			SolidMap Fertile, Heights, Clumps, Drifts, Mottles;
			scene::WoodShift Shift;
			PlanetWoods Woods;
			// One for each species that somebody asked for.
			std::vector<std::optional<SolidMap>> Patches;
			// The trees that may grow at a site, for `Gather`.
			struct InRow {
				uint64_t Place;
				float Weight;
				bool Alone;
			};
			std::vector<InRow> Row;
			std::span<const SpeciesRecipe> Names;
			std::vector<uint8_t> Individuals;
		};

		// Puts plants in the order of their sites' keys, which is the same whoever gathered them.
		template <class Space> void SortBySite(std::vector<Candidate<Space>> &plants) {
			// The keys beside each other, for a plant is much to move and its site is elsewhere.
			struct Row {
				uint64_t Key;
				const typename Space::Site *Site;
				uint32_t At;
			};
			std::vector<Row> rows;
			rows.reserve(plants.size());
			for (const Candidate<Space> &plant : plants)
				rows.push_back({plant.Site->Key, plant.Site, static_cast<uint32_t>(rows.size())});
			std::ranges::sort(rows, [](const Row &a, const Row &b) {
				return a.Key != b.Key ? a.Key < b.Key : Space::OrderOf(*a.Site) < Space::OrderOf(*b.Site);
			});
			std::vector<Candidate<Space>> sorted;
			sorted.reserve(plants.size());
			for (const Row &row : rows)
				sorted.push_back(plants[row.At]);
			plants = std::move(sorted);
		}

		// How the plants of either kind of ground are chosen, stratum by stratum.
		template <class Space> class Planter {
		  public:
			using Plant = Candidate<Space>;
			using Site = typename Space::Site;

			Planter(
				Space &space,
				std::span<const SpeciesRecipe> species,
				const PlacementSettings &settings,
				const std::atomic<bool> *cancelled
			)
				: Ground(space), Species(species), Settings(settings), Cancelled(cancelled),
				  Reaches(ReachOf(species)), Chance(std::clamp(settings.Density, 0.0f, 1.0f)) {}

			const Reach &Of(size_t stratum) const {
				return Reaches[stratum];
			}

			// Chooses who may stand on the sites of a stratum, in the order of their sites' keys.
			//
			// @param apartBy Metres between two sites.
			// @param shades  What stands over them, the tallest stratum first.
			// @return False when it was cancelled.
			bool Choose(
				size_t stratum,
				std::span<const Site> sites,
				float apartBy,
				std::span<const Grid<Space>> shades,
				std::vector<Plant> &candidates
			) {
				candidates.clear();
				Grown.clear();
				Wild = false;
				for (uint16_t index = 0; index < Species.size(); ++index)
					if (static_cast<size_t>(Species[index].Layer) == stratum &&
						Species[index].Abundance > 0.0f && Ground.Grows(index)) {
						Grown.push_back(index);
						Wild |= Ground.IsWild(index);
					}
				for (const Site &site : sites) {
					if (Stopped()) return false;
					if (Ground.Reaches(site)) Try(stratum, site, apartBy, shades, candidates);
				}
				SortBySite<Space>(candidates);
				return true;
			}

			// Appends those that no neighbour pushes out.
			//
			// One pass: a plant falls to any candidate that outranks it, standing or
			// not. A second pass would let the edge of the region decide.
			//
			// @param asked `bool(const Plant &)`: whether anybody wants to know of a plant.
			// @return False when it was cancelled.
			template <class Asked>
			bool Thin(std::span<const Plant> candidates, std::vector<Plant> &stand, const Asked &asked) {
				const Rivals<Space> neighbours(Ground, candidates);
				for (const Plant &plant : candidates) {
					if (Stopped()) return false;
					if (asked(plant) && neighbours.Stands(plant)) stand.push_back(plant);
				}
				return true;
			}

			// Appends those of a stratum that are in the square asked for, set on the ground.
			void Set(size_t stratum, std::span<const Plant> stand, std::vector<PlantInstance> &out) {
				for (const Plant &plant : stand) {
					if (!Ground.Inside(*plant.Site)) continue;
					const SpeciesRecipe &recipe = Species[plant.Species];
					// Its own stream, so a new draw above does not change every colour.
					Stream random = Stream(plant.Hash).Fork(1);
					PlantInstance instance;
					instance.Key = Combine(plant.Site->Key, stratum);
					instance.Species = plant.Species;
					instance.Variant = plant.Variant;
					instance.Layer = recipe.Layer;
					if (!Ground.Stand(*plant.Site, recipe, instance.Position, instance.Up)) continue;
					instance.Position = instance.Position - instance.Up * (recipe.Sink * plant.Scale);
					instance.Turn = random.Unit();
					// One wind blows over all of them, so what it has bent leans one way.
					if (recipe.WindLean > 0.0f)
						instance.Turn *= 1.0f - 0.92f * std::min(recipe.WindLean, 1.0f);
					instance.Scale = plant.Scale;
					instance.Tint = TintOf(recipe, Settings, Ground, plant, random);
					out.push_back(instance);
				}
			}

		  private:
			bool Stopped() {
				return ++Polled % POLL_EVERY == 0 && Cancelled != nullptr &&
					   Cancelled->load(std::memory_order_relaxed);
			}

			void
			Try(size_t stratum,
				const Site &site,
				float apartBy,
				std::span<const Grid<Space>> shades,
				std::vector<Plant> &candidates) {
				Plant plant;
				plant.Site = &site;
				plant.Hash = Combine(Combine(Settings.Seed, site.Key), stratum);
				Stream random(plant.Hash);
				// Drawn first, so a thin layer costs no climate.
				const float draw = random.Unit();
				if (draw >= Chance || !(Space::WeightOf(site) > 0.0f)) return;
				bool blocked = false;
				for (const Grid<Space> &shade : shades)
					shade.Near(site, [&](const Plant &above, float distance2) {
						const float edge = above.Crown * SHADE_REACH;
						if (distance2 >= edge * edge) return true;
						const SpeciesRecipe &over = Species[above.Species];
						// Nothing grows out of a trunk.
						const float stem = over.StemRadius * (1.0f + over.RootFlare) * above.Scale;
						blocked = distance2 < stem * stem;
						const float distance = std::sqrt(distance2);
						plant.Light *= 1.0f - over.Shade * (1.0f - Ramp(above.Crown * 0.7f, edge, distance));
						return !blocked;
					});
				if (blocked) return;
				plant.Climate = Ground.ClimateAt(site);
				if (draw >= Ground.MostAt(stratum, Wild)) return;

				Weights.clear();
				// Of what may grow here, and of all that would if no part of the land were kept open.
				float total = 0.0f, whole = 0.0f;
				for (const uint16_t index : Grown) {
					const SpeciesRecipe &recipe = Species[index];
					if (!Ground.Belongs(index)) continue;
					const float suits = Ground.SuitabilityFor(index, recipe, plant.Climate, plant.Light);
					if (suits <= 0.0f) continue;
					const float own = suits * recipe.Abundance * Ground.ShareOf(index, recipe);
					whole += own;
					total += own * Ground.ThinnedTo(index, recipe);
					Weights.emplace_back(index, total);
				}
				if (stratum == static_cast<size_t>(Stratum::Canopy)) Ground.Gather(Weights);
				// Below one, part of the ground stays bare; above, species share it.
				const float shared = std::max(whole, 1.0f);
				const float pick = random.Unit() * shared;
				const auto chosen =
					std::ranges::find_if(Weights, [&](const auto &entry) { return pick < entry.second; });
				if (chosen == Weights.end()) return;
				const SpeciesRecipe &recipe = Species[chosen->first];
				// Never above `chance`, so the test before the climate lost no plant.
				const float apart = Ground.SpacingFor(chosen->first, recipe, apartBy);
				const float reachOver = apart / apartBy;
				const float rivals =
					std::numbers::pi_v<float> * reachOver * reachOver * std::min(total / shared, 1.0f);
				const float paint = std::min(Space::WeightOf(site), 1.0f);
				const float stands = paint * Chance * Ground.StandOf(chosen->first, recipe);
				if (draw >= OfferFor(stands, rivals) / paint) return;
				plant.Species = chosen->first;
				plant.Health = Ground.SuitabilityFor(chosen->first, recipe, plant.Climate, plant.Light);
				plant.Variant = Ground.VariantOf(chosen->first, random.Unit());
				float size = random.Signed();
				if (recipe.Layer == Stratum::Ground) {
					plant.Clump = ClumpOf(Ground.ClumpHere());
					size = SizeOf(Ground.SwardHere(), plant.Clump, size);
				}
				plant.Scale = (1.0f + size * recipe.SizeVariation) * (0.75f + 0.25f * plant.Health);
				plant.Spacing = apart;
				plant.Crown = CrownRadius(recipe, plant.Variant, plant.Scale);
				plant.Priority = core::math::noise::Mix(plant.Hash);
				candidates.push_back(plant);
			}

			Space &Ground;
			std::span<const SpeciesRecipe> Species;
			const PlacementSettings &Settings;
			const std::atomic<bool> *Cancelled;
			const std::array<Reach, STRATUM_COUNT> Reaches;
			const float Chance;
			size_t Polled = 0;
			// The species of the stratum that is chosen from, and what of them may grow at a site.
			std::vector<uint16_t> Grown;
			// Whether one of them keeps to no biome.
			bool Wild = false;
			std::vector<std::pair<uint16_t, float>> Weights;
		};

		// The plants of a square, everything they follow from worked out for it alone.
		template <class Space>
		void PlaceOn(
			Space &space,
			std::span<const SpeciesRecipe> species,
			const PlacementSettings &settings,
			std::vector<PlantInstance> &out,
			bool ground,
			const std::atomic<bool> *cancelled
		) {
			using Plant = Candidate<Space>;
			Planter<Space> planter(space, species, settings, cancelled);
			const std::array<StratumDemand, STRATUM_COUNT> demands =
				DemandOf(species, settings.Density, ground);
			// Plants that stand, tallest stratum first: what shades the next one.
			std::array<std::vector<Plant>, STRATUM_COUNT> standing;
			std::vector<Grid<Space>> shades;
			shades.reserve(STRATUM_COUNT);
			std::vector<Plant> candidates;
			for (size_t stratum = 0; stratum < STRATUM_COUNT; ++stratum) {
				if (!planter.Of(stratum).Any) continue;
				if (stratum == static_cast<size_t>(Stratum::Ground) && !ground) break;
				const auto apartBy = static_cast<float>(space.SpacingOf(stratum, demands[stratum]));
				std::vector<Plant> &stand = standing[stratum];
				if (!planter.Choose(
						stratum, space.Sites(stratum, demands[stratum]), apartBy, shades, candidates
					) ||
					!planter.Thin(candidates, stand, [](const Plant &) { return true; }))
					return;
				if (stratum + 1 < STRATUM_COUNT) shades.emplace_back(space, stand, planter.Of(stratum).Crown);
				planter.Set(stratum, stand, out);
			}
		}

		// Trees or shrubs of one chunk, chosen or standing.
		struct Growth {
			std::vector<Candidate<RoundSpace>> Plants;
			// Those they stand on, one for each.
			std::vector<RoundSite> Sites;

			size_t Weight() const {
				return Plants.size() + 1;
			}
			void Hold(std::span<const Candidate<RoundSpace>> plants) {
				Plants.assign(plants.begin(), plants.end());
				Sites.reserve(plants.size());
				for (Candidate<RoundSpace> &plant : Plants)
					plant.Site = &Sites.emplace_back(*plant.Site);
			}
		};
	}

	struct RoundStands::Kept {
		// Up to 240 trees and shrubs are chosen from on a chunk, and those of a ring some six chunks wide
		// round an eye are asked for until it is grown. Half as many and a rain forest is worked out
		// twice. It comes to 44 MB and goes when the eye rests.
		static constexpr size_t MOST = size_t{1} << 18;
		KeptPatches<Growth> Patches{MOST};
	};
	RoundStands::RoundStands() : All(std::make_unique<Kept>()) {}
	RoundStands::~RoundStands() = default;
	void RoundStands::Clear() {
		All->Patches.Clear();
	}

	namespace {
		// One job's way to the trees and shrubs of chunks, made or found.
		class StandReader {
		  public:
			using Plant = Candidate<RoundSpace>;
			using Patches = KeptPatches<Growth>;

			StandReader(
				RoundSpace &space,
				RoundSoil &soil,
				Planter<RoundSpace> &planter,
				Patches &kept,
				const std::array<StratumDemand, STRATUM_COUNT> &demands,
				uint64_t seed
			)
				: Space(space), Soil(soil), Planting(planter), Kept(kept), Demands(demands), Seed(seed) {}

			// Who stands in a chunk.
			Patches::Patch Standing(size_t stratum, ChunkKey key) {
				return Take(stratum * 2 + 1, std::span(&key, 1)).front();
			}
			// Those of all chunks that may come within `reach` of one, by the keys of their sites.
			// `held` keeps those sites.
			std::vector<Plant> Around(
				size_t stratum, bool standing, ChunkKey key, double reach, std::vector<Patches::Patch> &held
			) {
				const RoundCells &cells = Soil.Squares();
				std::vector<ChunkKey> keys;
				cells.Within(
					key.Face / static_cast<int32_t>(scene::PLANET_FACES),
					cells.MiddleOf(key, 0),
					cells.HalfDiagonal(key, 0) + reach,
					0,
					keys
				);
				std::vector<Plant> plants;
				for (Patches::Patch &patch : Take(stratum * 2 + (standing ? 1 : 0), keys)) {
					plants.insert(plants.end(), patch->Plants.begin(), patch->Plants.end());
					held.push_back(std::move(patch));
				}
				SortBySite<RoundSpace>(plants);
				return plants;
			}

		  private:
			// The candidates of a stratum follow from who stands in the taller ones, and who stands from the
			// candidates, so each level of patches takes from lower ones alone.
			std::vector<Patches::Patch> Take(size_t level, std::span<const ChunkKey> keys) {
				return Kept.Take(static_cast<uint32_t>(level), keys, [&](ChunkKey key, Growth &out) {
					ENGINE_PROFILE_CAT("vegetation.stand-round", core::ProfileCategory::Terrain);
					if (level % 2 == 0)
						Choose(level / 2, key, out);
					else
						Thin(level / 2, key, out);
				});
			}
			void Choose(size_t stratum, ChunkKey key, Growth &out) {
				std::vector<Patches::Patch> held;
				std::vector<std::vector<Plant>> taller;
				for (size_t above = 0; above < stratum; ++above)
					taller.push_back(Around(above, true, key, Planting.Of(above).Crown, held));
				std::vector<RoundSite> sites;
				Soil.GatherChunk(key, stratum, Demands[stratum], Seed, sites);
				Space.LookAt(key);
				std::vector<Grid<RoundSpace>> shades;
				shades.reserve(taller.size());
				for (size_t above = 0; above < stratum; ++above)
					shades.emplace_back(Space, taller[above], Planting.Of(above).Crown);
				std::vector<Plant> candidates;
				Planting.Choose(
					stratum, sites, static_cast<float>(Soil.SpacingOf(stratum)), shades, candidates
				);
				out.Hold(candidates);
			}
			void Thin(size_t stratum, ChunkKey key, Growth &out) {
				std::vector<Patches::Patch> held;
				const Patches::Patch own = Take(stratum * 2, std::span(&key, 1)).front();
				if (own->Plants.empty()) return;
				const std::vector<Plant> candidates =
					Around(stratum, false, key, Planting.Of(stratum).Spacing, held);
				const RoundSite *const first = own->Sites.data(), *const last = first + own->Sites.size();
				Space.LookAt(key);
				std::vector<Plant> stand;
				Planting.Thin(candidates, stand, [&](const Plant &plant) {
					return !std::less<>{}(plant.Site, first) && std::less<>{}(plant.Site, last);
				});
				out.Hold(stand);
			}

			RoundSpace &Space;
			RoundSoil &Soil;
			Planter<RoundSpace> &Planting;
			Patches &Kept;
			const std::array<StratumDemand, STRATUM_COUNT> &Demands;
			const uint64_t Seed;
		};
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
		ENGINE_PROFILE_CAT("vegetation.place", core::ProfileCategory::Terrain);
		species = species.first(std::min(species.size(), MAXIMUM_LAYER_SPECIES));
		FlatSpace space(species, settings, sites, area);
		PlaceOn(space, species, settings, out, ground, cancelled);
	}

	uint64_t GrovePlaceOf(const SpeciesRecipe &recipe) {
		// Not by its name, to which a number is added where another planet has made up the same one.
		uint64_t place = 0;
		for (const float own :
			 {recipe.Height, recipe.Spread, recipe.StemRadius, recipe.LeafLength, recipe.Abundance})
			place = Combine(place, std::bit_cast<uint32_t>(own));
		// Needles beside needles, as those are the darkest.
		return place >> 1 | (recipe.Evergreen > 0.5f ? 0 : uint64_t{1} << 63);
	}

	std::vector<uint8_t>
	IndividualsOf(std::span<const SpeciesRecipe> species, std::span<const uint32_t> biomes) {
		// What the trees of a biome come to together, and the fewest one of them has.
		constexpr int TREES = 11, FEWEST = 3;
		constexpr uint8_t SHRUBS = 2;
		// The last is for those without a biome.
		std::array<int, scene::PLANET_BIOMES + 1> trees{};
		const auto each = [&](size_t index, auto visit) {
			if (biomes[index] == 0) visit(trees[scene::PLANET_BIOMES]);
			for (uint32_t left = biomes[index] & ~NO_BIOME; left != 0; left &= left - 1)
				visit(trees[static_cast<size_t>(std::countr_zero(left))]);
		};
		for (size_t index = 0; index < species.size(); ++index)
			if (species[index].Layer == Stratum::Canopy) each(index, [](int &count) { ++count; });
		std::vector<uint8_t> individuals(species.size(), static_cast<uint8_t>(PLANT_VARIANTS));
		for (size_t index = 0; index < species.size(); ++index) {
			const SpeciesRecipe &recipe = species[index];
			if (recipe.Layer == Stratum::Understory) individuals[index] = SHRUBS;
			if (recipe.Layer != Stratum::Canopy) continue;
			int most = 1;
			each(index, [&](int count) { most = std::max(most, count); });
			individuals[index] =
				static_cast<uint8_t>(std::clamp(TREES / most, FEWEST, static_cast<int>(PLANT_VARIANTS)));
		}
		return individuals;
	}

	uint8_t IndividualOf(uint32_t individuals, float drawn) {
		// From young to old, and on average as old as all six.
		constexpr std::array<uint8_t, 2> TWO{1, 4};
		constexpr std::array<uint8_t, 3> THREE{0, 3, 5};
		constexpr std::array<uint8_t, 4> FOUR{0, 2, 3, 5};
		const auto at = static_cast<size_t>(drawn * static_cast<float>(individuals));
		switch (individuals) {
		case 2:
			return TWO[at];
		case 3:
			return THREE[at];
		case 4:
			return FOUR[at];
		default:
			return static_cast<uint8_t>(at);
		}
	}

	void PlaceRoundPlants(
		std::span<const SpeciesRecipe> species,
		std::span<const uint32_t> biomes,
		const PlacementSettings &settings,
		RoundSoil &soil,
		const std::array<StratumDemand, STRATUM_COUNT> &demands,
		ChunkKey key,
		int shift,
		std::vector<PlantInstance> &out,
		float &altitude,
		bool ground,
		const std::atomic<bool> *cancelled
	) {
		ENGINE_PROFILE_CAT("vegetation.place-round", core::ProfileCategory::Terrain);
		RoundSpace space(
			species,
			BiomesOn(biomes, species.size(), static_cast<size_t>(key.Face) / scene::PLANET_FACES),
			settings,
			soil,
			key,
			soil.Gather(key, shift, demands, settings.Seed, ground)
		);
		PlaceOn(space, species, settings, out, ground, cancelled);
		altitude = space.MeanAltitude();
	}

	void PlaceRoundChunk(
		std::span<const SpeciesRecipe> species,
		std::span<const uint32_t> biomes,
		const PlacementSettings &settings,
		RoundSoil &soil,
		RoundStands &stands,
		const std::array<StratumDemand, STRATUM_COUNT> &demands,
		ChunkKey key,
		bool cover,
		std::vector<PlantInstance> &out,
		float &altitude,
		const std::atomic<bool> *cancelled
	) {
		ENGINE_PROFILE_CAT("vegetation.place-round", core::ProfileCategory::Terrain);
		constexpr auto GROUND = static_cast<size_t>(Stratum::Ground);
		RoundSpace space(
			species,
			BiomesOn(biomes, species.size(), static_cast<size_t>(key.Face) / scene::PLANET_FACES),
			settings,
			soil,
			key,
			{}
		);
		// What others may read is made whole, so only what this chunk alone needs can be cancelled.
		Planter<RoundSpace> shared(space, species, settings, nullptr);
		StandReader reader(space, soil, shared, stands.All->Patches, demands, settings.Seed);
		const auto stopped = [&] {
			return cancelled != nullptr && cancelled->load(std::memory_order_relaxed);
		};
		if (!cover) {
			for (size_t stratum = 0; stratum < GROUND; ++stratum) {
				if (stopped()) return;
				const auto stand = reader.Standing(stratum, key);
				soil.Enter(key);
				shared.Set(stratum, stand->Plants, out);
			}
		} else if (shared.Of(GROUND).Any) {
			std::array<StratumDemand, STRATUM_COUNT> own;
			own[GROUND] = demands[GROUND];
			std::vector<KeptPatches<Growth>::Patch> held;
			std::vector<std::vector<Candidate<RoundSpace>>> taller;
			for (size_t stratum = 0; stratum < GROUND; ++stratum) {
				if (stopped()) return;
				const double reach = double(own[GROUND].Margin) + shared.Of(stratum).Crown;
				taller.push_back(reader.Around(stratum, true, key, reach, held));
			}
			const GatheredRoundSites sites = soil.Gather(key, 0, own, settings.Seed, true);
			space.LookAt(key);
			std::vector<Grid<RoundSpace>> shades;
			for (size_t stratum = 0; stratum < GROUND; ++stratum)
				shades.emplace_back(space, taller[stratum], shared.Of(stratum).Crown);
			Planter<RoundSpace> planter(space, species, settings, cancelled);
			std::vector<Candidate<RoundSpace>> candidates, stand;
			if (!planter.Choose(
					GROUND, sites[GROUND], static_cast<float>(soil.SpacingOf(GROUND)), shades, candidates
				) ||
				!planter.Thin(candidates, stand, [](const auto &plant) { return plant.Site->Inside; }))
				return;
			planter.Set(GROUND, stand, out);
		}
		altitude = space.MeanAltitude();
	}

	ClimateSample ClimateOf(const PlacementSettings &settings, const RoundSite &site) {
		SolidMap soils(Combine(settings.Seed, SOILS), 3);
		return SampleRound(settings, site, NoiseAt(soils, site, settings.Climate.Scale));
	}

	Color3 GroundColourOf(const PlacementSettings &settings, const RoundSite &site) {
		SolidMap drifts(Combine(settings.Seed, DRIFTS), 3), mottles(Combine(settings.Seed, MOTTLES), 2);
		const float vary = NoiseAt(drifts, site, 23.0) * 0.2f + NoiseAt(mottles, site, 4.5) * 0.12f;
		return GroundColour(settings.Palette, ClimateOf(settings, site), 1.0f, vary);
	}
}
