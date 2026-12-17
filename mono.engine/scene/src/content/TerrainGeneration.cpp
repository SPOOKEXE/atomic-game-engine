#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

namespace engine::scene {

	namespace {
		// Wavelength of the widest octave of the built-in generators, in metres.
		// Chosen so default 64 m chunks show a few hills each without the ground
		// reading as noise.
		constexpr double BASE_WAVELENGTH = 512.0;
		constexpr int OCTAVES = 5;
		// Thinnest box a chunk reports on any axis, so a flat chunk still has a
		// bound a broad phase and a mesh fit can use.
		constexpr float MINIMUM_HALF_EXTENT = 0.01f;
		// How many chunks one viewer enumerates out along an axis. A 41 x 41
		// square already holds more than `MAX_TERRAIN_CHUNKS`, so a longer reach
		// would only enumerate chunks the cap then drops.
		constexpr int64_t MAXIMUM_CHUNK_RADIUS = 20;

		uint64_t Mix(uint64_t value) {
			value += 0x9e3779b97f4a7c15ull;
			value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
			value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
			return value ^ (value >> 31);
		}

		// A lattice value in `[-1, 1]`, from integer arithmetic only so every
		// machine produces the same bits.
		double Lattice(uint64_t seed, int64_t x, int64_t z, int octave) {
			const uint64_t hashed =
				Mix(seed ^ Mix(static_cast<uint64_t>(x) ^ Mix(static_cast<uint64_t>(z) ^ Mix(octave + 1))));
			return static_cast<double>(hashed >> 11) * (2.0 / 9007199254740992.0) - 1.0;
		}

		double Smooth(double t) {
			return t * t * t * (t * (t * 6.0 - 15.0) + 10.0);
		}

		// Smoothly interpolated value noise in `[-1, 1]`, one lattice unit wide.
		double ValueNoise(uint64_t seed, double x, double z, int octave) {
			const double fx = std::floor(x);
			const double fz = std::floor(z);
			const auto ix = static_cast<int64_t>(fx);
			const auto iz = static_cast<int64_t>(fz);
			const double tx = Smooth(x - fx);
			const double tz = Smooth(z - fz);
			const double a = Lattice(seed, ix, iz, octave);
			const double b = Lattice(seed, ix + 1, iz, octave);
			const double c = Lattice(seed, ix, iz + 1, octave);
			const double d = Lattice(seed, ix + 1, iz + 1, octave);
			const double top = a + (b - a) * tx;
			const double bottom = c + (d - c) * tx;
			return top + (bottom - top) * tz;
		}

		// Octaves of value noise, halving amplitude and wavelength each time,
		// normalised back into `[-1, 1]`. `ridged` folds each octave into sharp
		// crests instead of rounded hills.
		float Fractal(uint64_t seed, double x, double z, bool ridged) {
			double sum = 0.0;
			double amplitude = 1.0;
			double total = 0.0;
			double frequency = 1.0 / BASE_WAVELENGTH;
			for (int octave = 0; octave < OCTAVES; ++octave) {
				double value = ValueNoise(seed, x * frequency, z * frequency, octave);
				if (ridged) value = 1.0 - 2.0 * std::abs(value);
				sum += value * amplitude;
				total += amplitude;
				amplitude *= 0.5;
				frequency *= 2.0;
			}
			return static_cast<float>(std::clamp(sum / total, -1.0, 1.0));
		}

		float FlatHeight(uint64_t, double, double) {
			return 0.0f;
		}

		float HillsHeight(uint64_t seed, double x, double z) {
			return Fractal(seed, x, z, false);
		}

		float RidgesHeight(uint64_t seed, double x, double z) {
			return Fractal(seed, x, z, true);
		}

		struct GeneratorTable {
			std::mutex Lock;
			std::map<uint32_t, TerrainHeightFunction> Functions;

			GeneratorTable() {
				Functions[core::Name("Flat").Id()] = FlatHeight;
				Functions[core::Name("Hills").Id()] = HillsHeight;
				Functions[core::Name("Ridges").Id()] = RidgesHeight;
			}
		};

		GeneratorTable &Generators() {
			static GeneratorTable table;
			return table;
		}

		struct ChunkKey {
			int32_t X = 0;
			int32_t Z = 0;
			auto operator<=>(const ChunkKey &) const = default;
		};

		struct Wanted {
			ChunkKey Key;
			double DistanceSquared = 0.0;
		};

		// Horizontal distance squared from a point to a chunk's square.
		double DistanceSquared(double x, double z, ChunkKey key, double extent) {
			const double minimumX = key.X * extent;
			const double minimumZ = key.Z * extent;
			const double dx = std::max({minimumX - x, 0.0, x - (minimumX + extent)});
			const double dz = std::max({minimumZ - z, 0.0, z - (minimumZ + extent)});
			return dx * dx + dz * dz;
		}

		// The active camera and every player-owned character's root, on the
		// horizontal plane.
		std::vector<std::pair<double, double>> Viewers(ecs::Store &store) {
			std::vector<std::pair<double, double>> viewers;
			const auto place = [&](ecs::Entity entity) {
				if (entity == ecs::NULL_ENTITY || !store.Alive(entity)) return;
				if (const Transform *transform = store.Get<Transform>(entity))
					viewers.emplace_back(transform->Frame.Position.X, transform->Frame.Position.Z);
			};
			if (const ActiveCamera *camera = store.Resource<ActiveCamera>()) place(camera->Entity);
			// A character in storage is nowhere, so it streams no terrain.
			store.Query<const Character>().Without<OutsideWorld>().Each([&](ecs::Entity model,
																			const Character &character) {
				if (store.Has<RosterMember>(model)) place(character.Root);
			});
			return viewers;
		}

		// Every chunk within `reach` of a viewer, nearest first, at most
		// `MAX_TERRAIN_CHUNKS`.
		std::vector<Wanted>
		WantedChunks(const std::vector<std::pair<double, double>> &viewers, double extent, double reach) {
			std::map<ChunkKey, double> nearest;
			const double reachSquared = reach * reach;
			for (const auto &[x, z] : viewers) {
				if (!std::isfinite(x) || !std::isfinite(z)) continue;
				const auto chunkX = static_cast<int64_t>(std::floor(x / extent));
				const auto chunkZ = static_cast<int64_t>(std::floor(z / extent));
				const int64_t radius =
					std::min(static_cast<int64_t>(std::ceil(reach / extent)), MAXIMUM_CHUNK_RADIUS);
				for (int64_t offsetZ = -radius; offsetZ <= radius; ++offsetZ) {
					for (int64_t offsetX = -radius; offsetX <= radius; ++offsetX) {
						const int64_t keyX = chunkX + offsetX;
						const int64_t keyZ = chunkZ + offsetZ;
						if (keyX < INT32_MIN || keyX > INT32_MAX || keyZ < INT32_MIN || keyZ > INT32_MAX)
							continue;
						const ChunkKey key{static_cast<int32_t>(keyX), static_cast<int32_t>(keyZ)};
						const double distance = DistanceSquared(x, z, key, extent);
						if (distance > reachSquared) continue;
						const auto [at, inserted] = nearest.emplace(key, distance);
						if (!inserted) at->second = std::min(at->second, distance);
					}
				}
			}
			std::vector<Wanted> wanted;
			wanted.reserve(nearest.size());
			for (const auto &[key, distance] : nearest)
				wanted.push_back({key, distance});
			// Distance then coordinates, so ties break the same way everywhere.
			std::sort(wanted.begin(), wanted.end(), [](const Wanted &left, const Wanted &right) {
				if (left.DistanceSquared != right.DistanceSquared)
					return left.DistanceSquared < right.DistanceSquared;
				return left.Key < right.Key;
			});
			if (wanted.size() > MAX_TERRAIN_CHUNKS) wanted.resize(MAX_TERRAIN_CHUNKS);
			return wanted;
		}

		ecs::ClassId ChunkClass() {
			return ecs::Classes::Find(core::Name("TerrainChunk"));
		}

		// Mints, fills and parents one chunk. Returns false when the store
		// refused the instance or the geometry.
		bool BuildChunk(
			ecs::Store &store,
			ecs::Entity terrain,
			const Terrain &recipe,
			TerrainHeightFunction height,
			ChunkKey key,
			uint64_t signature
		) {
			TerrainChunkMesh built = BuildTerrainChunk(recipe, height, key.X, key.Z);
			PartDesc desc;
			desc.Class = ChunkClass();
			desc.Frame = core::CFrame(built.Centre);
			desc.Size = built.HalfExtent * 2.0f;
			desc.Shape = ShapeKind::Mesh;
			const ecs::Entity chunk = MakePart(store, desc);
			if (chunk == ecs::NULL_ENTITY) return false;
			store.Set(chunk, TerrainChunk{key.X, key.Z, signature});
			// The grid is already centred, so the fit is its own box and the
			// renderer draws it unscaled.
			store.Set(chunk, EditableMeshFit{built.HalfExtent * -1.0f, built.HalfExtent});
			if (ReplaceEditableMesh(store, chunk, std::move(built.Geometry)) == EditableMeshCommit::Invalid) {
				store.DestroyInstance(chunk);
				return false;
			}
			const core::Name content = EditableMeshContentName(store, chunk);
			if (Visual *visual = store.GetMutable<Visual>(chunk)) visual->Mesh = content;
			if (Collider *collider = store.GetMutable<Collider>(chunk)) collider->Geometry = content;
			store.SetParent(chunk, terrain);
			return true;
		}
	}

	void RegisterTerrainGenerator(core::Name name, TerrainHeightFunction function) {
		if (!name.IsValid()) return;
		GeneratorTable &table = Generators();
		std::lock_guard lock(table.Lock);
		if (function == nullptr)
			table.Functions.erase(name.Id());
		else
			table.Functions[name.Id()] = function;
	}

	TerrainHeightFunction FindTerrainGenerator(core::Name name) {
		if (!name.IsValid()) return nullptr;
		GeneratorTable &table = Generators();
		std::lock_guard lock(table.Lock);
		const auto found = table.Functions.find(name.Id());
		return found == table.Functions.end() ? nullptr : found->second;
	}

	uint64_t TerrainRecipeSignature(const Terrain &terrain) {
		uint64_t signature = Mix(terrain.Seed);
		signature = Mix(signature ^ terrain.Generator.Id());
		signature = Mix(signature ^ std::bit_cast<uint32_t>(terrain.ChunkExtent));
		signature = Mix(signature ^ std::bit_cast<uint32_t>(terrain.VerticalExtent));
		signature = Mix(signature ^ terrain.ChunkResolution);
		return signature | 1u;
	}

	TerrainChunkMesh
	BuildTerrainChunk(const Terrain &terrain, TerrainHeightFunction height, int32_t x, int32_t z) {
		ENGINE_PROFILE_CAT("BuildTerrainChunk", core::ProfileCategory::Terrain);
		TerrainChunkMesh out;
		const uint32_t resolution = std::max<uint32_t>(terrain.ChunkResolution, 1);
		const uint32_t side = resolution + 1;
		const double extent = terrain.ChunkExtent;
		const double spacing = extent / resolution;
		const double originX = static_cast<double>(x) * extent;
		const double originZ = static_cast<double>(z) * extent;
		const float vertical = terrain.VerticalExtent;
		const auto sample = [&](double worldX, double worldZ) {
			const float value = height(terrain.Seed, worldX, worldZ);
			return std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) * vertical : 0.0f;
		};

		// Heights on a grid one sample wider on every side, so normals at the
		// edge use the neighbour chunk's samples and match across the seam.
		const uint32_t padded = side + 2;
		std::vector<float> heights(static_cast<size_t>(padded) * padded);
		float lowest = sample(originX, originZ);
		float highest = lowest;
		for (uint32_t row = 0; row < padded; ++row) {
			for (uint32_t column = 0; column < padded; ++column) {
				const float value = sample(
					originX + (static_cast<double>(column) - 1.0) * spacing,
					originZ + (static_cast<double>(row) - 1.0) * spacing
				);
				heights[static_cast<size_t>(row) * padded + column] = value;
				if (row >= 1 && row <= side && column >= 1 && column <= side) {
					lowest = std::min(lowest, value);
					highest = std::max(highest, value);
				}
			}
		}
		// Grid coordinates, where -1 and `side` are the borrowed border.
		const auto at = [&](int64_t column, int64_t row) {
			return heights[static_cast<size_t>((row + 1) * padded + column + 1)];
		};

		const float halfExtent = static_cast<float>(extent * 0.5);
		const float centreY = (lowest + highest) * 0.5f;
		out.Centre = {
			static_cast<float>(originX + extent * 0.5), centreY, static_cast<float>(originZ + extent * 0.5)
		};
		out.HalfExtent = {
			std::max(halfExtent, MINIMUM_HALF_EXTENT),
			std::max((highest - lowest) * 0.5f, MINIMUM_HALF_EXTENT),
			std::max(halfExtent, MINIMUM_HALF_EXTENT),
		};

		EditableMeshGeometry &geometry = out.Geometry;
		const size_t vertices = static_cast<size_t>(side) * side;
		geometry.Positions.reserve(vertices);
		geometry.Normals.reserve(vertices);
		geometry.UVs.reserve(vertices);
		geometry.Colours.reserve(vertices);
		geometry.Alphas.assign(vertices, 0.0f);
		const float twoSpacing = static_cast<float>(spacing * 2.0);
		for (uint32_t row = 0; row < side; ++row) {
			for (uint32_t column = 0; column < side; ++column) {
				const float value = at(column, row);
				geometry.Positions.push_back({
					static_cast<float>(column * spacing - extent * 0.5),
					value - centreY,
					static_cast<float>(row * spacing - extent * 0.5),
				});
				const int64_t x = column;
				const int64_t z = row;
				const float slopeX = (at(x + 1, z) - at(x - 1, z)) / twoSpacing;
				const float slopeZ = (at(x, z + 1) - at(x, z - 1)) / twoSpacing;
				geometry.Normals.push_back(core::Vector3{-slopeX, 1.0f, -slopeZ}.Unit());
				geometry.UVs.push_back({
					static_cast<float>(static_cast<double>(column) / resolution),
					static_cast<float>(static_cast<double>(row) / resolution),
				});
				// Grass low, rock high, by where the sample sits in the range.
				const float t =
					vertical > 0.0f ? std::clamp(value / vertical * 0.5f + 0.5f, 0.0f, 1.0f) : 0.5f;
				geometry.Colours.push_back({0.22f + 0.38f * t, 0.42f + 0.16f * t, 0.16f + 0.42f * t});
			}
		}

		geometry.Indices.reserve(static_cast<size_t>(resolution) * resolution * 6);
		for (uint32_t row = 0; row < resolution; ++row) {
			for (uint32_t column = 0; column < resolution; ++column) {
				const uint32_t a = row * side + column;
				const uint32_t b = a + 1;
				const uint32_t c = a + side;
				const uint32_t d = c + 1;
				// Counter-clockwise seen from above.
				geometry.Indices.insert(geometry.Indices.end(), {a, c, b, b, c, d});
			}
		}
		return out;
	}

	size_t StreamTerrain(ecs::Store &store, size_t maxBuilds) {
		ENGINE_PROFILE_CAT("StreamTerrain", core::ProfileCategory::Terrain);
		const Terrain recipe = TerrainSettings(store);
		const TerrainHeightFunction height =
			GeneratesGround(recipe) ? FindTerrainGenerator(recipe.Generator) : nullptr;
		const ecs::Entity terrain = TerrainInstanceOf(store);
		const bool generating = height != nullptr && terrain != ecs::NULL_ENTITY && ChunkClass().IsValid();

		std::vector<std::pair<double, double>> viewers;
		std::vector<Wanted> wanted;
		double keepSquared = 0.0;
		uint64_t signature = 0;
		if (generating) {
			const double extent = recipe.ChunkExtent;
			viewers = Viewers(store);
			wanted = WantedChunks(viewers, extent, recipe.ViewDistance);
			const double keep = recipe.ViewDistance + extent * 0.5;
			keepSquared = keep * keep;
			signature = TerrainRecipeSignature(recipe);
		}

		// Present chunks: kept when current and still near a viewer, else gone.
		size_t changed = 0;
		std::set<ChunkKey> present;
		std::vector<ecs::Entity> doomed;
		store.Each<const TerrainChunk>([&](ecs::Entity entity, const TerrainChunk &chunk) {
			const ChunkKey key{chunk.X, chunk.Z};
			bool keep = generating && chunk.Signature == signature && !present.contains(key) &&
						store.ParentOf(entity) == terrain;
			if (keep) {
				keep = std::any_of(viewers.begin(), viewers.end(), [&](const auto &viewer) {
					return DistanceSquared(viewer.first, viewer.second, key, recipe.ChunkExtent) <=
						   keepSquared;
				});
			}
			if (keep)
				present.insert(key);
			else
				doomed.push_back(entity);
		});
		for (const ecs::Entity entity : doomed)
			store.DestroyInstance(entity);
		changed += doomed.size();
		if (!generating) return changed;

		size_t built = 0;
		for (const Wanted &want : wanted) {
			if (built >= maxBuilds || present.size() >= MAX_TERRAIN_CHUNKS) break;
			if (present.contains(want.Key)) continue;
			if (!BuildChunk(store, terrain, recipe, height, want.Key, signature)) break;
			present.insert(want.Key);
			++built;
		}
		core::FrameGraph::Count(
			"terrain chunks", core::ProfileCategory::Terrain, static_cast<double>(present.size())
		);
		core::FrameGraph::Count(
			"terrain chunks built", core::ProfileCategory::Terrain, static_cast<double>(built)
		);
		return changed + built;
	}

	void RegisterTerrainSystem(ecs::Scheduler &scheduler) {
		scheduler.Add(
			"scene.terrain",
			ecs::Phase::PreSimulation,
			[](ecs::Store &store) { (void)StreamTerrain(store); },
			ecs::SystemOrder{{}, {}, {"physics.editable-mesh"}}
		);
		scheduler.SetCategory("scene.terrain", core::ProfileCategory::Terrain);
	}
}
