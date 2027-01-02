#include "Sites.hpp"

#include "Seeds.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/vegetation/Streaming.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <utility>

namespace engine::vegetation {

	namespace {
		using core::Vector3;

		// A square of side one holds this many of the points `ScatterMask` spreads at
		// a spacing of one, so asking closer by its root gives one.
		constexpr float SCATTER_PACKING = 0.73f;
		// Steeper than this nothing roots, whatever a recipe says.
		constexpr float STEEPEST = 85.0f;
		// The most sites one call returns. A chunk never needs near as many.
		constexpr size_t MAXIMUM_SITES = 200000;
		// Metres between the corners smooth ground is read at for plants far off. The gullies
		// ground generators make are several times as wide.
		constexpr float COARSE_CORNERS = 8.0f;
		// The most heights of generated ground kept while one chunk is gathered.
		constexpr double MAXIMUM_CORNERS = 1 << 18;

		// How hollow generated ground lies, worked out at the corners of a wide grid of the
		// world and even between them. Neighbouring sites share the corners.
		class Hollows {
		  public:
			explicit Hollows(const GeneratedGround &ground) {
				if (ground.Smooth) {
					if (ground.Smooth->Height != nullptr) Smooth = &*ground.Smooth;
				} else if (scene::GeneratesGround(ground.Recipe)) {
					Height = scene::FindTerrainGenerator(ground.Recipe.Generator);
					Seed = ground.Recipe.Seed;
					Extent = ground.Recipe.VerticalExtent;
				}
			}
			float At(double x, double z) {
				if (Height == nullptr && Smooth == nullptr) return 0.0f;
				const auto column = static_cast<int64_t>(std::floor(x / REACH));
				const auto row = static_cast<int64_t>(std::floor(z / REACH));
				// Sites come row by row, so most lie in the square of the one before.
				if (!Known || column != Column || row != Row) {
					Known = true;
					Column = column;
					Row = row;
					Corners = {
						Corner(column, row),
						Corner(column + 1, row),
						Corner(column, row + 1),
						Corner(column + 1, row + 1)
					};
				}
				const auto u = static_cast<float>(x / REACH - static_cast<double>(column));
				const auto v = static_cast<float>(z / REACH - static_cast<double>(row));
				const float hollow = (Corners[0] * (1.0f - u) + Corners[1] * u) * (1.0f - v) +
									 (Corners[2] * (1.0f - u) + Corners[3] * u) * v;
				return std::clamp(hollow, -1.0f, 1.0f);
			}

		  private:
			// Metres to the ground a place is compared with: about half the width of a gully.
			static constexpr double REACH = 32.0;
			// The rise over `REACH` on every side that makes a gully a deep one.
			static constexpr float DEEP = 0.25f;

			float Corner(int64_t x, int64_t z) {
				const auto [held, added] = Hollowed.try_emplace(std::pair{x, z}, 0.0f);
				if (added) {
					const float around =
						(Rise(x - 1, z) + Rise(x + 1, z) + Rise(x, z - 1) + Rise(x, z + 1)) * 0.25f;
					held->second = (around - Rise(x, z)) / (static_cast<float>(REACH) * DEEP);
				}
				return held->second;
			}
			float Rise(int64_t x, int64_t z) {
				const auto [held, added] = Rises.try_emplace(std::pair{x, z}, 0.0f);
				if (added) {
					const double atX = static_cast<double>(x) * REACH, atZ = static_cast<double>(z) * REACH;
					if (Smooth != nullptr) return held->second = Smooth->LandAt(atX, atZ);
					const float value = Height(Seed, atX, atZ);
					held->second = std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) * Extent : 0.0f;
				}
				return held->second;
			}

			// Smooth ground, which the caller keeps, or else the recipe of the grid.
			const scene::TerrainSnapshot *Smooth = nullptr;
			scene::TerrainHeightFunction Height = nullptr;
			uint64_t Seed = 0;
			float Extent = 0.0f;
			// The square of the last place asked, and the heights worked out so far.
			bool Known = false;
			int64_t Column = 0;
			int64_t Row = 0;
			std::array<float, 4> Corners{};
			std::map<std::pair<int64_t, int64_t>, float> Rises;
			std::map<std::pair<int64_t, int64_t>, float> Hollowed;
		};

		// How high the water of a shore stands for a plant beside it. It counts for less with
		// each metre from its edge. So a bank a hand above a stream is wet beside it and dry
		// ground some steps away, before the water is out of the network's sight.
		float WaterOf(const scene::RiverShore &shore) {
			constexpr float DRYING = 0.2f;
			return shore.Surface - std::max(shore.Away, 0.0f) * DRYING;
		}

		// The generated ground: heights at the corners a chunk samples, and the same
		// two triangles between them, so roots meet the drawn surface.
		class Ground {
		  public:
			Ground(const GeneratedGround &ground, const world::WorldPoint &zero, bool coarse)
				: Made(ground), Around(ground), Zero(zero) {
				if (Made.Smooth) {
					if (coarse)
						Voxels = std::max(static_cast<int32_t>(COARSE_CORNERS / Made.Smooth->VoxelSize), 1);
					Step = static_cast<double>(Made.Smooth->VoxelSize) * Voxels;
					return;
				}
				Height = scene::GeneratesGround(Made.Recipe)
							 ? scene::FindTerrainGenerator(Made.Recipe.Generator)
							 : nullptr;
				Step = static_cast<double>(Made.Recipe.ChunkExtent) /
					   std::max<uint32_t>(Made.Recipe.ChunkResolution, 1);
			}
			bool Exists() const {
				if (Made.Smooth)
					return Made.Smooth->Height != nullptr ||
						   (Made.Smooth->Volume != nullptr && !Made.Smooth->Volume->Empty());
				return Height != nullptr && Step > 0.0;
			}
			// Remembers the corners under `area`. Dozens of sites share each, and
			// working a height out is most of what a site costs.
			void Hold(const PlacementArea &area) {
				First[0] = static_cast<int64_t>(std::floor((area.Minimum.X + Zero.X) / Step));
				First[1] = static_cast<int64_t>(std::floor((area.Minimum.Y + Zero.Z) / Step));
				const double wide =
					std::floor((area.Maximum.X + Zero.X) / Step) - static_cast<double>(First[0]) + 3.0;
				const double deep =
					std::floor((area.Maximum.Y + Zero.Z) / Step) - static_cast<double>(First[1]) + 3.0;
				Wide = Deep = 0;
				Held.clear();
				if (!(wide * deep <= MAXIMUM_CORNERS)) return;
				Wide = static_cast<int64_t>(wide);
				Deep = static_cast<int64_t>(deep);
				Held.assign(static_cast<size_t>(Wide * Deep), std::numeric_limits<float>::quiet_NaN());
			}
			// Puts a site on the ground at a place of the world, or says there is none.
			bool At(double x, double z, PlantSite &site) {
				site.Hollow = Around.At(x, z);
				const double column = std::floor(x / Step);
				const double row = std::floor(z / Step);
				// Further out than whole numbers go there is no ground to ask for.
				if (!(std::abs(column) < WIDEST) || !(std::abs(row) < WIDEST)) return false;
				const float a = Sample(column, row);
				const float b = Sample(column + 1.0, row);
				const float c = Sample(column, row + 1.0);
				const float d = Sample(column + 1.0, row + 1.0);
				if (Made.Smooth) {
					scene::TerrainFooting footing;
					if (Voxels == 1 || Edited(x, z)) {
						const bool stands =
							Voxels == 1 ? scene::TerrainFootingAt(*Made.Smooth, x, z, {a, b, c, d}, footing)
										: scene::TerrainFootingAt(*Made.Smooth, x, z, footing);
						if (!stands) return false;
					} else {
						if (Made.Smooth->Height == nullptr) return false;
						const auto u = static_cast<float>(x / Step - column);
						const auto v = static_cast<float>(z / Step - row);
						const auto step = static_cast<float>(Step);
						footing.Height = std::lerp(std::lerp(a, b, u), std::lerp(c, d, u), v);
						footing.Normal =
							Vector3{
								-std::lerp(b - a, d - c, v) / step, 1.0f, -std::lerp(c - a, d - b, u) / step
							}
								.Unit();
					}
					Set(site, x, footing.Height, z);
					site.Normal = footing.Normal;
					scene::RiverShore shore;
					if (Made.Smooth->Rivers != nullptr && Made.Smooth->Rivers->ShoreAt(x, z, shore)) {
						// Nothing roots where the water falls.
						if (shore.Falls && shore.Away < 0.0f) return false;
						site.Water = WaterOf(shore);
					} else {
						site.Water = NO_WATER;
					}
					return true;
				}
				const auto u = static_cast<float>(x / Step - column);
				const auto v = static_cast<float>(z / Step - row);
				// `BuildTerrainChunk` cuts each square from b to c.
				const bool low = u + v <= 1.0f;
				const float alongX = low ? b - a : d - c;
				const float alongZ = low ? c - a : d - b;
				const float height =
					low ? a + alongX * u + alongZ * v : d - alongX * (1.0f - u) - alongZ * (1.0f - v);
				const auto step = static_cast<float>(Step);
				Set(site, x, height, z);
				site.Normal = Vector3{-alongX / step, 1.0f, -alongZ / step}.Unit();
				return true;
			}
			// Whether a road or a pad leaves room for a plant of a stratum at a place. Grass grows
			// into its edges and between wheel tracks, and nothing taller stands on it.
			//
			// @param spacing Metres between such plants, by which their boughs reach out.
			// @param luck    0 to 1, the plant's own.
			bool Roomy(double x, double z, size_t stratum, float spacing, float luck) const {
				if (!Made.Smooth || Made.Smooth->Works == nullptr) return true;
				const scene::TerrainWorks::Cover cover = Made.Smooth->Works->CoverAt(x, z);
				if (stratum == static_cast<size_t>(Stratum::Ground)) return luck >= cover.Share;
				return cover.Away >= std::min(spacing * 0.3f, MOST_CLEAR);
			}
			const world::WorldPoint &Origin() const {
				return Zero;
			}

		  private:
			// Whether the voxels round a place were dug or heaped up.
			bool Edited(double x, double z) const {
				if (Made.Smooth->Volume == nullptr) return false;
				const double voxel = Made.Smooth->VoxelSize;
				const std::array<int32_t, 2> low{
					static_cast<int32_t>(std::floor(x / voxel)), static_cast<int32_t>(std::floor(z / voxel))
				};
				return Made.Smooth->Volume->Signature(low, {low[0] + 1, low[1] + 1}) != 0;
			}
			void Set(PlantSite &site, double x, double y, double z) const {
				site.Position = {
					static_cast<float>(x - Zero.X),
					static_cast<float>(y - Zero.Y),
					static_cast<float>(z - Zero.Z)
				};
			}
			float Sample(double column, double row) {
				const int64_t x = static_cast<int64_t>(column) - First[0];
				const int64_t z = static_cast<int64_t>(row) - First[1];
				const bool held = x >= 0 && x < Wide && z >= 0 && z < Deep;
				if (!held) return Work(column, row);
				float &corner = Held[static_cast<size_t>(z * Wide + x)];
				if (std::isnan(corner)) corner = Work(column, row);
				return corner;
			}
			float Work(double column, double row) const {
				if (Made.Smooth)
					return Made.Smooth->Field().HeightAt(
						static_cast<int32_t>(column) * Voxels, static_cast<int32_t>(row) * Voxels
					);
				const float value = Height(Made.Recipe.Seed, column * Step, row * Step);
				return std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) * Made.Recipe.VerticalExtent
											: 0.0f;
			}

			// Corners from the world's zero, as `TerrainFootingAt` has it.
			static constexpr double WIDEST = 1 << 27;
			// Metres that the widest tree stands from the edge of a road.
			static constexpr float MOST_CLEAR = 3.0f;
			static_assert(MOST_CLEAR <= scene::TerrainWorks::COVER);

			// The caller's, who keeps it while one chunk is gathered.
			const GeneratedGround &Made;
			Hollows Around;
			world::WorldPoint Zero;
			scene::TerrainHeightFunction Height = nullptr;
			// Metres between corners, and for smooth ground the voxels.
			double Step = 1.0;
			int32_t Voxels = 1;
			// A rectangle of the lattice, a corner not yet worked out being NaN.
			std::vector<float> Held;
			std::array<int64_t, 2> First{};
			int64_t Wide = 0;
			int64_t Deep = 0;
		};

		void Spread(
			Ground &ground,
			const PlacementArea &area,
			size_t stratum,
			float spacing,
			uint64_t seed,
			std::vector<PlantSite> &out
		) {
			// Cells are the world's, so a moved origin leaves every site its key.
			const double cell = spacing;
			const world::WorldPoint &zero = ground.Origin();
			const auto firstX = static_cast<int64_t>(std::floor((area.Minimum.X + zero.X) / cell));
			const auto lastX = static_cast<int64_t>(std::floor((area.Maximum.X + zero.X) / cell));
			const auto firstZ = static_cast<int64_t>(std::floor((area.Minimum.Y + zero.Z) / cell));
			const auto lastZ = static_cast<int64_t>(std::floor((area.Maximum.Y + zero.Z) / cell));
			if (static_cast<double>(lastX - firstX + 1) * static_cast<double>(lastZ - firstZ + 1) >
				MAXIMUM_SITES)
				return;
			for (int64_t z = firstZ; z <= lastZ; ++z)
				for (int64_t x = firstX; x <= lastX; ++x) {
					PlantSite site;
					site.Key = Combine(Combine(seed, static_cast<uint64_t>(x)), static_cast<uint64_t>(z));
					Stream random(site.Key);
					// One site in each cell, kept off its edges so two seldom touch.
					const double at = 0.12 + 0.76 * static_cast<double>(random.Unit());
					const double across = 0.12 + 0.76 * static_cast<double>(random.Unit());
					const double placeX = (static_cast<double>(x) + at) * cell,
								 placeZ = (static_cast<double>(z) + across) * cell;
					const bool stands = ground.Roomy(placeX, placeZ, stratum, spacing, random.Unit()) &&
										ground.At(placeX, placeZ, site);
					if (stands && area.Contains(site.Position)) out.push_back(site);
				}
		}

		void SpreadPainted(
			const scene::ScatterGround &painted,
			const PlacementArea &area,
			float spacing,
			uint64_t seed,
			std::span<const ecs::Entity> moving,
			std::vector<PlantSite> &out
		) {
			scene::ScatterRequest request;
			request.Spacing = std::max(spacing * SCATTER_PACKING, scene::MINIMUM_SCATTER_SPACING);
			request.Seed = seed;
			request.Bounds = {
				{area.Minimum.X, -1e9f, area.Minimum.Y}, {area.Maximum.X, 1e9f, area.Maximum.Y}
			};
			request.MaximumSlopeDegrees = STEEPEST;
			request.MaximumPoints = MAXIMUM_SITES;
			std::vector<scene::SurfacePoint> points;
			scene::ScatterMask(painted, request, points);
			out.reserve(points.size());
			for (const scene::SurfacePoint &point : points) {
				if (std::ranges::find(moving, point.Surface) != moving.end()) continue;
				out.push_back({point.Position, point.Normal, point.Weight, point.Key});
			}
		}

		// Calls `fill(area, stratum, spacing, seed, out)` for every stratum that is wanted.
		template <class Fill>
		GatheredSites EachStratum(
			const PlacementArea &area,
			const std::array<StratumDemand, STRATUM_COUNT> &demands,
			uint64_t seed,
			bool ground,
			SharedSites *shared,
			Fill fill
		) {
			GatheredSites sites;
			for (size_t stratum = 0; stratum < STRATUM_COUNT; ++stratum) {
				const StratumDemand &demand = demands[stratum];
				if (demand.Spacing <= 0.0f || (stratum == static_cast<size_t>(Stratum::Ground) && !ground))
					continue;
				const uint64_t own = Combine(seed, stratum);
				const PlacementArea reach = area.Grown(demand.Margin);
				// Chunks share little of their ground cover, and it is the most to keep.
				if (shared == nullptr || stratum == static_cast<size_t>(Stratum::Ground)) {
					fill(reach, stratum, demand.Spacing, own, sites[stratum]);
					continue;
				}
				shared->Append(
					stratum,
					reach,
					demand.Spacing,
					[&](const PlacementArea &square, std::vector<PlantSite> &out) {
						fill(square, stratum, demand.Spacing, own, out);
					},
					sites[stratum]
				);
			}
			return sites;
		}
	}

	SharedSites::Square &SharedSites::At(size_t stratum, ChunkKey key) {
		const std::scoped_lock lock(Guard);
		std::unique_ptr<Square> &square = Squares[stratum][key];
		if (square == nullptr) square = std::make_unique<Square>();
		return *square;
	}

	void SharedSites::Append(
		size_t stratum,
		const PlacementArea &area,
		float spacing,
		const Fill &fill,
		std::vector<PlantSite> &out
	) {
		// Gathering looks a few spacings past the edge, so far apart sites want wider
		// squares.
		float extent = CHUNK_EXTENT;
		while (extent < spacing * 8.0f)
			extent *= 2.0f;
		const auto squareAt = [&](float at, double zero) {
			return static_cast<int64_t>(std::floor((at + zero) / extent));
		};
		for (int64_t z = squareAt(area.Minimum.Y, Zero.Z); z <= squareAt(area.Maximum.Y, Zero.Z); ++z)
			for (int64_t x = squareAt(area.Minimum.X, Zero.X); x <= squareAt(area.Maximum.X, Zero.X); ++x) {
				Square &square = At(stratum, {x, z});
				std::call_once(square.Once, [&] { fill(AreaOf({x, z}, extent, Zero), square.Sites); });
				std::ranges::copy_if(square.Sites, std::back_inserter(out), [&](const PlantSite &site) {
					return area.Contains(site.Position);
				});
			}
	}

	GatheredSites GatherPainted(
		const scene::ScatterGround &painted,
		const PlacementArea &area,
		const std::array<StratumDemand, STRATUM_COUNT> &demands,
		uint64_t seed,
		bool ground,
		std::span<const ecs::Entity> moving,
		SharedSites *shared
	) {
		ENGINE_PROFILE_CAT("vegetation.sites-painted", core::ProfileCategory::Terrain);
		ENGINE_DELTA("vegetation.sites.painted.find");
		return EachStratum(
			area,
			demands,
			seed,
			ground,
			shared,
			[&](const auto &reach, size_t, float spacing, uint64_t own, auto &out) {
				SpreadPainted(painted, reach, spacing, own, moving, out);
			}
		);
	}

	uint64_t GeneratedGround::Signature() const {
		return Smooth ? Combine(Smooth->Recipe, 1) : scene::TerrainRecipeSignature(Recipe);
	}

	float WaterBeside(const scene::TerrainSnapshot &ground, double x, double z) {
		scene::RiverShore shore;
		if (ground.Rivers == nullptr || !ground.Rivers->ShoreAt(x, z, shore)) return NO_WATER;
		return WaterOf(shore);
	}

	float HollowAt(const GeneratedGround &ground, double x, double z) {
		return Hollows(ground).At(x, z);
	}

	GeneratedGround GroundOf(ecs::Store &store) {
		GeneratedGround ground{scene::TerrainSettings(store), {}};
		if (scene::HasSmoothTerrain(store))
			ground.Smooth = scene::TerrainSnapshotOf(store, scene::TerrainWait::Never);
		return ground;
	}

	GatheredSites GatherGenerated(
		const GeneratedGround &generated,
		const world::WorldPoint &zero,
		const PlacementArea &area,
		const std::array<StratumDemand, STRATUM_COUNT> &demands,
		uint64_t seed,
		bool ground,
		SharedSites *shared,
		bool coarse
	) {
		ENGINE_PROFILE_CAT("vegetation.sites-generated", core::ProfileCategory::Terrain);
		ENGINE_DELTA("vegetation.sites.generated.find");
		Ground height(generated, zero, coarse);
		if (!height.Exists()) return {};
		return EachStratum(
			area,
			demands,
			seed,
			ground,
			shared,
			[&](const auto &reach, size_t stratum, float spacing, uint64_t own, auto &out) {
				height.Hold(reach);
				Spread(height, reach, stratum, spacing, own, out);
			}
		);
	}

	uint64_t HashSites(const GatheredSites &sites, bool ground) {
		uint64_t hash = 1;
		for (size_t index = 0; index < STRATUM_COUNT; ++index) {
			if (index == static_cast<size_t>(Stratum::Ground) && !ground) break;
			const std::vector<PlantSite> &stratum = sites[index];
			hash = Combine(hash, stratum.size());
			for (const PlantSite &site : stratum) {
				hash = Combine(Combine(hash, site.Key), std::bit_cast<uint32_t>(site.Weight));
				hash = Combine(
					hash,
					uint64_t{std::bit_cast<uint32_t>(site.Position.X)} << 32 |
						std::bit_cast<uint32_t>(site.Position.Z)
				);
				hash = Combine(
					hash,
					uint64_t{std::bit_cast<uint32_t>(site.Position.Y)} << 32 |
						std::bit_cast<uint32_t>(site.Normal.X + site.Normal.Z * 3.0f)
				);
			}
		}
		return hash;
	}
}
