// Smooth ground as things collide with it.

#include "EditedGround.hpp"
#include "GroundPieces.hpp"
#include "TerrainStreaming.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/content/ShapedColliders.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainSurface.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <tuple>
#include <utility>

namespace engine::scene::detail {
	namespace {
		// Whether physics has baked what a chunk collides with. It may put a bake off to
		// a later tick, and cuts a large mesh into cells that bake one by one.
		class SolidChunks {
		  public:
			explicit SolidChunks(ecs::Store &store) : Store(store) {}

			bool operator()(ecs::Entity chunk) {
				const auto *ledger = Store.Resource<EditableMeshCollision>();
				const auto *mesh = Store.Get<EditableMesh>(chunk);
				// Nobody bakes here, or there is nothing to meet.
				if (ledger == nullptr || mesh == nullptr) return true;
				if (!EditableMeshSplitsCollision(Store, chunk, *mesh)) return Baked(*ledger, chunk, *mesh);
				if (!std::exchange(Known, true)) {
					Lists = &ShapedCollidersOf(Store);
					Store.Each<const SplitCollisionCell>([&](ecs::Entity cell,
															 const SplitCollisionCell &row) {
						Cells.push_back({row.Owner, cell, row.Revision});
					});
				}
				bool cut = false;
				for (const auto &[owner, cell, revision] : Cells) {
					if (owner != chunk || revision != mesh->Revision) continue;
					cut = true;
					const auto *part = Store.Get<EditableMesh>(cell);
					// A cell nothing is near is not wanted, and holds nobody.
					const ShapedColliders::Wish *const wish = Lists->WishOf(cell.Id);
					const bool wanted = wish != nullptr && wish->Shapes != 0;
					if (part != nullptr && wanted && !Baked(*ledger, cell, *part)) return false;
				}
				return cut;
			}

		  private:
			static bool
			Baked(const EditableMeshCollision &ledger, ecs::Entity entity, const EditableMesh &mesh) {
				const auto row = std::ranges::lower_bound(
					ledger.Rows, entity.Id, {}, &EditableMeshCollision::Baked::Instance
				);
				return row != ledger.Rows.end() && row->Instance == entity.Id &&
					   row->Revision == mesh.Revision;
			}

			// A cell that stands in for part of a chunk's mesh.
			struct Part {
				ecs::Entity Owner;
				ecs::Entity Cell;
				uint64_t Revision = 0;
			};

			ecs::Store &Store;
			bool Known = false;
			// arch-waiver ecs-copy: the world's lists, for as long as this pass writes nothing.
			const ShapedColliders *Lists = nullptr;
			std::vector<Part> Cells;
		};

		// Puts characters the ground closed over on top of it. A surface holds nobody
		// from below, so they would fall for good.
		void RaiseBuried(ecs::Store &store, const TerrainSnapshot &ground, const GroundSquare &square) {
			if (store.AdoptOnly()) return;
			struct Buried {
				ecs::Entity Model;
				core::Vector3 Up;
			};
			std::vector<Buried> buried;
			const TerrainField field = ground.Field();
			const double side = double(ground.VoxelSize) * TERRAIN_CHUNK_CELLS;
			const world::WorldOrigin origin = world::WorldOriginOf(store);
			store.Query<const Character>().Without<OutsideWorld>().Each([&](ecs::Entity model,
																			const Character &character) {
				if (character.Root == ecs::NULL_ENTITY || !store.Alive(character.Root)) return;
				const auto *transform = store.Get<Transform>(character.Root);
				const auto *collider = store.Get<Collider>(character.Root);
				// One that is held still, or meets nothing, is somebody else's to place.
				if (transform == nullptr || collider == nullptr || collider->Trigger ||
					!store.Has<Motion>(character.Root))
					return;
				const world::WorldPoint at = world::WorldPointOf(origin, transform->Frame.Position);
				if (int64_t(std::floor(at.X / side)) != square.X ||
					int64_t(std::floor(at.Z / side)) != square.Z ||
					(ground.Round != nullptr && int64_t(std::floor(at.Y / side)) != square.Y))
					return;
				const PlanetPlace way = ground.Round != nullptr ? ground.Round->UpAt({at.X, at.Y, at.Z})
																: PlanetPlace{0.0, 1.0, 0.0};
				if (TerrainDistanceAt(field, {at.X, at.Y, at.Z}) >= 0.0f) return;
				const float half =
					collider->Extent.Y + (collider->Shape == ShapeKind::Capsule ? collider->Extent.X : 0.0f);
				// The first place above with room to stand. No brush is higher, so somebody
				// deeper was not buried by one.
				const float highest = float(MAX_TERRAIN_EDIT_CORNERS) * ground.VoxelSize;
				const auto open = [&](float up) {
					return TerrainDistanceAt(
							   field, {at.X + way[0] * up, at.Y + way[1] * up, at.Z + way[2] * up}
						   ) >= 0.0f;
				};
				for (float up = 0.0f; up <= highest; up += ground.VoxelSize * 0.25f)
					if (open(up) && open(up + half * 2.0f)) {
						const float rise = up + half;
						buried.push_back(
							{model, {float(way[0]) * rise, float(way[1]) * rise, float(way[2]) * rise}}
						);
						return;
					}
			});
			for (const Buried &row : buried) {
				core::CFrame frame = PivotOf(store, row.Model);
				frame.Position = frame.Position + row.Up;
				(void)PivotTo(store, row.Model, frame);
			}
		}
	}

	void RegisterTerrainHeights() {
		// Worked out again where it is needed, so a snapshot holds none of it.
		ecs::Components::Register<TerrainHeightsHeld>(
			"scene.TerrainHeights",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<TerrainHeightsHeld *>(destination);
				for (size_t index = 0; index < count; ++index)
					rows[index] = {};
			}
		);
	}

	namespace {
		// `GroundSquares::Loose` for cubes `extent` metres wide.
		std::vector<GroundSquare> CubesOfBodies(ecs::Store &store, double extent, bool resting) {
			ENGINE_PROFILE_CAT("find ground under bodies", core::ProfileCategory::Terrain);
			ENGINE_DELTA("scene.terrain.bodies.find");
			// Metres more than a body needs: it lies on ground beside its cube, and what hits it
			// makes it faster than it was.
			constexpr double ROOM = 4.0;
			// Nothing is so large that more cubes than these on an axis matter.
			constexpr int64_t MOST = 64;
			const world::WorldOrigin origin = world::WorldOriginOf(store);
			const double ahead = resting ? 0.0 : double(store.Time().Delta) * 2.0;
			std::vector<GroundSquare> cubes;
			const auto add = [&](const Transform &transform, const Collider &collider, const Motion *motion) {
				if (collider.Trigger) return;
				const world::WorldPoint at = world::WorldPointOf(origin, transform.Frame.Position);
				const core::Vector3 going = motion != nullptr ? motion->Linear : core::Vector3{};
				const double half = double(collider.Extent.Magnitude()) +
									(collider.Shape == ShapeKind::Capsule ? double(collider.Extent.X) : 0.0) +
									ROOM;
				const std::array<double, 3> middle{at.X, at.Y, at.Z};
				const std::array<double, 3> way{going.X * ahead, going.Y * ahead, going.Z * ahead};
				std::array<int64_t, 3> low{}, high{};
				for (size_t axis = 0; axis < 3; ++axis) {
					const double from = (middle[axis] + std::min(way[axis], 0.0) - half) / extent;
					const double to = (middle[axis] + std::max(way[axis], 0.0) + half) / extent;
					if (!(from > double(INT32_MIN / 64)) || !(to < double(INT32_MAX / 64))) return;
					low[axis] = int64_t(std::floor(from));
					high[axis] = std::min(int64_t(std::floor(to)), low[axis] + MOST);
				}
				for (int64_t y = low[1]; y <= high[1]; ++y)
					for (int64_t z = low[2]; z <= high[2]; ++z)
						for (int64_t x = low[0]; x <= high[0]; ++x)
							cubes.push_back({int32_t(x), int32_t(z), int32_t(y)});
				// Bodies in a heap share theirs.
				if (cubes.size() > 4096) {
					std::ranges::sort(cubes);
					cubes.erase(std::ranges::unique(cubes).begin(), cubes.end());
				}
			};
			if (resting)
				store.Query<const Transform, const Collider>().With<Simulated>().Without<OutsideWorld>().Each(
					[&](ecs::Entity, const Transform &transform, const Collider &collider) {
						add(transform, collider, nullptr);
					}
				);
			else
				store.Query<const Transform, const Collider, const Motion>().Without<OutsideWorld>().Each(
					[&](ecs::Entity,
						const Transform &transform,
						const Collider &collider,
						const Motion &motion) { add(transform, collider, &motion); }
				);
			std::ranges::sort(cubes);
			cubes.erase(std::ranges::unique(cubes).begin(), cubes.end());
			return cubes;
		}

		// `StreamSmoothTerrain` round the bodies of a world, whose ground is cut into cubes.
		size_t StreamRoundTerrain(
			ecs::Store &store,
			ecs::Entity terrain,
			size_t maxBuilds,
			const TerrainSnapshot &ground,
			GroundPiecesHeld &held
		) {
			held.Follow(ground);
			std::vector<std::shared_ptr<GroundPiece>> pieces;
			std::vector<GroundSquare> later;
			SolidChunks solid(store);
			// Whether a camera flies here, whose ground is made behind the ticks.
			bool flown = false;
			// A cube knows its edits by itself.
			static const auto NONE = std::make_shared<const std::vector<TerrainEditedColumn>>();
			// Where edits are still packed there is no ground until they come: whatever stood there
			// would be other ground, and would have to be made twice.
			const EditedGround *const edits = store.AdoptOnly() ? nullptr : &EditedGround::Of(store);
			const uint64_t awaited = edits == nullptr ? 0 : AwaitedSignature(*edits);
			const auto isAwaited = [&](const GroundSquare &cube) {
				constexpr double HALF = TERRAIN_CHUNK_CELLS * 0.5;
				// A slope is read from the samples two voxels to each side.
				return AwaitsEditsAt(
					*edits,
					{cube.X * HALF * 2.0 + HALF, cube.Y * HALF * 2.0 + HALF, cube.Z * HALF * 2.0 + HALF},
					HALF + 2.0
				);
			};
			GroundSquares squares{
				.Extent = double(ground.VoxelSize) * TERRAIN_CHUNK_CELLS,
				.Reach = TerrainSettings(store).ViewDistance,
				.Most = MAXIMUM_SMOOTH_SQUARES,
				.Cubes = true,
				.Passes = [&](std::span<const GroundSquare> cubes,
							  std::span<uint8_t> out) { held.Passes(ground, cubes, out); },
				.Recipe = awaited == 0 ? ground.Recipe : TerrainMix(ground.Recipe, awaited),
				.Source = ground.Volume,
				.Signature =
					[&](const GroundSquare &cube) {
						return awaited != 0 && isAwaited(cube) ? uint64_t(0) : held.SignatureOf(ground, cube);
					},
				.Build =
					[&](const GroundSquare &cube, uint64_t signature) {
						const auto at = std::ranges::find(pieces, cube, [](const auto &piece) {
							return piece->Of().Square;
						});
						const GroundMesh &made = (*at)->Get(ground, nullptr);
						if (made.Mesh.Geometry.Indices.empty()) {
							held.MarkEmpty(cube, signature);
							return true;
						}
						return MakeGroundChunk(
							store,
							terrain,
							{cube.X, cube.Z, signature, cube.Y},
							made.Centre,
							made.HalfExtent,
							made.Mesh,
							false
						);
					},
				.Prepare =
					[&](std::span<const GroundSquare> missing, std::span<const uint64_t> signatures) {
						ENGINE_PROFILE_CAT("collide round terrain", core::ProfileCategory::Terrain);
						for (size_t index = 0; index < missing.size(); ++index)
							pieces.push_back(held.Hold(ground, missing[index], signatures[index]));
						// Even so little would wait for threads that are busy with other work.
						if (std::ranges::all_of(pieces, [](const auto &piece) { return piece->Ready(); }))
							return;
						parallel::Jobs::For(
							pieces.size(),
							1,
							[&](size_t from, size_t to) {
								for (size_t index = from; index < to; ++index)
									(void)pieces[index]->Get(ground, nullptr);
							},
							2
						);
					},
				.Ahead =
					[&](std::span<const GroundSquare> cubes, std::span<const uint64_t> signatures) {
						later.assign(cubes.begin(), cubes.end());
						held.MakeAhead(ground, NONE, cubes, signatures, flown);
					},
				.Solid = [&](ecs::Entity chunk) { return solid(chunk); },
				.Replaced = [&](const GroundSquare &cube) { RaiseBuried(store, ground, cube); },
			};
			squares.PutOff = [&](const GroundSquare &cube) { return held.PutOff(cube); };
			squares.Flown = [&](const std::array<double, 3> &eye, bool &wait) {
				flown = true;
				return held.Flown(ground, eye, squares.Extent, squares.Reach, squares.Most, wait);
			};
			squares.Loose = [&](bool resting) {
				std::vector<GroundSquare> cubes = CubesOfBodies(store, squares.Extent, resting);
				if (awaited != 0 && !resting) std::erase_if(cubes, isAwaited);
				return cubes;
			};
			squares.Made = [&](const GroundSquare &cube, uint64_t signature) {
				return held.Made(cube, signature);
			};
			const size_t changed = StreamGround(store, terrain, squares, maxBuilds);
			held.EndCall(later);
			// A flight also lets go of what it began and has left behind.
			if (changed != 0 || (flown && held.Count() != 0)) {
				store.Each<const TerrainChunk>([&](ecs::Entity, const TerrainChunk &chunk) {
					later.push_back({chunk.X, chunk.Z, chunk.Y});
				});
				std::ranges::sort(later);
				held.KeepOnly(later);
			}
			return changed;
		}
	}

	size_t StreamSmoothTerrain(ecs::Store &store, ecs::Entity terrain, size_t maxBuilds) {
		// A replica is held up by its server, so it need not wait.
		const TerrainSnapshot ground =
			TerrainSnapshotOf(store, store.AdoptOnly() ? TerrainWait::Never : TerrainWait::Start);
		if (!store.HasResource<TerrainHeightsHeld>()) store.SetResource(TerrainHeightsHeld{});
		// Its own hold, because a chunk may add a resource and move the one it is in.
		std::shared_ptr<GroundPiecesHeld> held = store.Resource<TerrainHeightsHeld>()->Pieces;
		if (held == nullptr) {
			held = std::make_shared<GroundPiecesHeld>();
			store.ResourceMutable<TerrainHeightsHeld>()->Pieces = held;
		}
		held->Tend();
		if (ground.Round != nullptr) return StreamRoundTerrain(store, terrain, maxBuilds, ground, *held);
		// What was built on planets that wait for their maps waits with them.
		static const auto none = std::make_shared<const std::vector<TerrainEditedColumn>>();
		const auto columns = ground.Awaited != nullptr ? none : TerrainEditedColumnsOf(store);
		// Those of this call, and which squares the next calls want.
		std::vector<std::shared_ptr<GroundPiece>> pieces;
		std::vector<GroundSquare> later;
		SolidChunks solid(store);
		const GroundSquares squares{
			.Extent = double(ground.VoxelSize) * TERRAIN_CHUNK_CELLS,
			.Reach = TerrainSettings(store).ViewDistance,
			.Most = MAXIMUM_SMOOTH_SQUARES,
			.Recipe = TerrainMix(ground.Recipe, ground.Height != nullptr ? 1 : 0),
			.Source = columns,
			.Signature =
				[&](const GroundSquare &square) {
					const TerrainEditedColumn *const edited = EditedColumnAt(*columns, square);
					// Nothing stands where nothing grows and nobody built.
					if (edited == nullptr && ground.Height == nullptr) return uint64_t(0);
					const uint64_t recipe = RecipeOverSquare(ground, square);
					if (edited == nullptr) return recipe;
					const uint64_t key = TerrainMix(recipe, edited->Signature);
					return key == 0 ? uint64_t(1) : key;
				},
			.Build =
				[&](const GroundSquare &square, uint64_t signature) {
					const auto at = std::ranges::find(pieces, square, [](const auto &piece) {
						return piece->Of().Square;
					});
					const GroundMesh &made = (*at)->Get(ground, EditedColumnAt(*columns, square));
					return MakeGroundChunk(
						store,
						terrain,
						{square.X, square.Z, signature},
						made.Centre,
						made.HalfExtent,
						made.Mesh,
						false
					);
				},
			.Prepare =
				[&](std::span<const GroundSquare> missing, std::span<const uint64_t> signatures) {
					ENGINE_PROFILE_CAT("collide smooth terrain", core::ProfileCategory::Terrain);
					for (size_t index = 0; index < missing.size(); ++index)
						pieces.push_back(held->Hold(ground, missing[index], signatures[index]));
					// On every thread there is, and waited for: a tick ends the same however many
					// there are and whichever of these another world has made.
					parallel::Jobs::For(
						pieces.size(),
						1,
						[&](size_t from, size_t to) {
							for (size_t index = from; index < to; ++index)
								(void)pieces[index]->Get(ground, EditedColumnAt(*columns, missing[index]));
						},
						2
					);
				},
			.Ahead =
				[&](std::span<const GroundSquare> squares, std::span<const uint64_t> signatures) {
					later.assign(squares.begin(), squares.end());
					held->MakeAhead(ground, columns, squares, signatures);
				},
			.Cost =
				[&](const GroundSquare &square) {
					const TerrainEditedColumn *const edited = EditedColumnAt(*columns, square);
					return 2 + (edited != nullptr ? edited->Heights().size() : 0);
				},
			.Solid = [&](ecs::Entity chunk) { return solid(chunk); },
			.Replaced = [&](const GroundSquare &square) { RaiseBuried(store, ground, square); },
		};
		const size_t changed = StreamGround(store, terrain, squares, maxBuilds);
		if (changed != 0) {
			store.Each<const TerrainChunk>([&](ecs::Entity, const TerrainChunk &chunk) {
				later.push_back({chunk.X, chunk.Z});
			});
			std::ranges::sort(later);
			held->KeepOnly(later);
		}
		return changed;
	}
}
