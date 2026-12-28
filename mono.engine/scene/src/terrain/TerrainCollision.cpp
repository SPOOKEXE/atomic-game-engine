// Smooth ground as things collide with it.

#include "TerrainStreaming.hpp"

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
	// Heights of the squares last built, kept because an edit does not change them
	// and they are most of what building one again costs.
	struct TerrainHeights {
		static constexpr size_t KEPT = 64;
		uint64_t Recipe = 0;
		// The last used is last.
		std::vector<std::shared_ptr<const TerrainColumn>> Columns;

		std::shared_ptr<const TerrainColumn> Take(const GroundSquare &square) {
			const auto at = std::ranges::find_if(Columns, [&](const auto &column) {
				return column->X == square.X && column->Z == square.Z;
			});
			if (at == Columns.end()) return nullptr;
			auto found = *at;
			Columns.erase(at);
			return found;
		}
		void Keep(std::shared_ptr<const TerrainColumn> column) {
			if (Columns.size() >= KEPT) Columns.erase(Columns.begin());
			Columns.push_back(std::move(column));
		}
	};

	namespace {
		const TerrainEditedColumn *
		EditedAt(const std::vector<TerrainEditedColumn> &columns, const GroundSquare &square) {
			const auto at = std::ranges::lower_bound(
				columns, std::tuple(square.X, square.Z), {}, [](const TerrainEditedColumn &column) {
					return std::tuple(column.X, column.Z);
				}
			);
			return at != columns.end() && at->X == square.X && at->Z == square.Z ? &*at : nullptr;
		}

		// The ground of one square as one mesh round its middle.
		struct GroundPiece {
			GroundSquare Square;
			const TerrainEditedColumn *Edited = nullptr;
			std::shared_ptr<const TerrainColumn> Heights;
			// The chunks above each other, lowest first, and their surfaces.
			std::vector<int32_t> Chunks;
			std::vector<TerrainChunkSurface> Surfaces;
			EditableMeshGeometry Mesh;
			// Metres from the world's zero.
			std::array<double, 3> Centre{};
			core::Vector3 HalfExtent;
		};

		// Which chunks of its square a piece is made of.
		void ListChunks(const TerrainSnapshot &ground, GroundPiece &out) {
			const TerrainColumn &column = *out.Heights;
			const double side = double(ground.VoxelSize) * TERRAIN_CHUNK_CELLS;
			if (ground.Height != nullptr) {
				// A surface vertex can sit a cell away from the height it stands for.
				const auto low = int32_t(std::floor((double(column.Lowest) - ground.VoxelSize) / side));
				const auto high = int32_t(std::floor((double(column.Highest) + ground.VoxelSize) / side));
				for (int32_t y = low; y <= high; ++y)
					out.Chunks.push_back(y);
			}
			if (out.Edited != nullptr) {
				const std::span<const int32_t> heights = out.Edited->Heights();
				out.Chunks.insert(out.Chunks.end(), heights.begin(), heights.end());
			}
			std::ranges::sort(out.Chunks);
			const auto spare = std::ranges::unique(out.Chunks);
			out.Chunks.erase(spare.begin(), spare.end());
			out.Surfaces.resize(out.Chunks.size());
		}

		// Joins a piece's surfaces.
		void JoinPiece(const TerrainSnapshot &ground, GroundPiece &out) {
			const GroundSquare &square = out.Square;
			const double side = double(ground.VoxelSize) * TERRAIN_CHUNK_CELLS;
			// What the mesh's own zero is above the world's.
			const double base = out.Chunks.empty() ? 0.0 : double(out.Chunks.front()) * side;
			const float step = ground.VoxelSize / TERRAIN_VERTEX_STEPS;
			for (size_t index = 0; index < out.Chunks.size(); ++index) {
				const TerrainChunkSurface &surface = out.Surfaces[index];
				const auto first = uint32_t(out.Mesh.Positions.size());
				const float up = float(double(out.Chunks[index]) * side - base);
				for (const TerrainVertex &vertex : surface.Vertices) {
					out.Mesh.Positions.push_back(
						{float(vertex.Position[0]) * step,
						 float(vertex.Position[1]) * step + up,
						 float(vertex.Position[2]) * step}
					);
					out.Mesh.Normals.push_back(UnpackTerrainNormal(vertex.Normal));
				}
				for (const uint16_t part : surface.Indices)
					out.Mesh.Indices.push_back(first + part);
			}
			EditableMeshGeometry &mesh = out.Mesh;
			core::Vector3 least{}, most{};
			if (!mesh.Positions.empty()) least = most = mesh.Positions.front();
			for (const core::Vector3 &position : mesh.Positions) {
				least = {
					std::min(least.X, position.X),
					std::min(least.Y, position.Y),
					std::min(least.Z, position.Z)
				};
				most = {
					std::max(most.X, position.X), std::max(most.Y, position.Y), std::max(most.Z, position.Z)
				};
			}
			const core::Vector3 middle = (least + most) * 0.5f;
			for (core::Vector3 &position : mesh.Positions)
				position = position - middle;
			mesh.UVs.resize(mesh.Positions.size());
			mesh.Colours.resize(mesh.Positions.size(), {1.0f, 1.0f, 1.0f});
			mesh.Alphas.resize(mesh.Positions.size(), 0.0f);
			out.Centre = {square.X * side + middle.X, base + middle.Y, square.Z * side + middle.Z};
			out.HalfExtent = (most - least) * 0.5f;
		}

		// Works out the pieces, on every thread there is. Waited for, so a tick ends the
		// same however many there are.
		void MakePieces(const TerrainSnapshot &ground, std::vector<GroundPiece> &pieces) {
			ENGINE_PROFILE_CAT("collide smooth terrain", core::ProfileCategory::Terrain);
			const TerrainField field = ground.Field();
			const auto each = [](size_t count, const auto &work) {
				parallel::Jobs::For(
					count,
					1,
					[&](size_t from, size_t to) {
						for (size_t index = from; index < to; ++index)
							work(index);
					},
					2
				);
			};
			each(pieces.size(), [&](size_t index) {
				GroundPiece &piece = pieces[index];
				if (piece.Heights == nullptr)
					piece.Heights = std::make_shared<const TerrainColumn>(
						SampleTerrainColumn(field, piece.Square.X, piece.Square.Z, 0)
					);
				ListChunks(ground, piece);
			});
			std::vector<std::pair<GroundPiece *, size_t>> chunks;
			for (GroundPiece &piece : pieces)
				for (size_t index = 0; index < piece.Chunks.size(); ++index)
					chunks.emplace_back(&piece, index);
			const TerrainSurroundings around = TerrainSurroundings::Uniform(0);
			each(chunks.size(), [&](size_t index) {
				const auto &[piece, at] = chunks[index];
				piece->Surfaces[at] = MeshTerrainChunk(
					field, *piece->Heights, {piece->Square.X, piece->Chunks[at], piece->Square.Z, 0}, around
				);
			});
			each(pieces.size(), [&](size_t index) { JoinPiece(ground, pieces[index]); });
		}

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
				float Up;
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
					int64_t(std::floor(at.Z / side)) != square.Z)
					return;
				if (TerrainDistanceAt(field, {at.X, at.Y, at.Z}) >= 0.0f) return;
				const float half =
					collider->Extent.Y + (collider->Shape == ShapeKind::Capsule ? collider->Extent.X : 0.0f);
				// The first place above with room to stand. No brush is higher, so somebody
				// deeper was not buried by one.
				const float highest = float(MAX_TERRAIN_EDIT_CORNERS) * ground.VoxelSize;
				const auto open = [&](float up) {
					return TerrainDistanceAt(field, {at.X, at.Y + up, at.Z}) >= 0.0f;
				};
				for (float up = 0.0f; up <= highest; up += ground.VoxelSize * 0.25f)
					if (open(up) && open(up + half * 2.0f)) {
						buried.push_back({model, up + half});
						return;
					}
			});
			for (const Buried &row : buried) {
				core::CFrame frame = PivotOf(store, row.Model);
				frame.Position.Y += row.Up;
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

	size_t StreamSmoothTerrain(ecs::Store &store, ecs::Entity terrain, size_t maxBuilds) {
		// A replica is held up by its server, so it need not wait.
		const TerrainSnapshot ground =
			TerrainSnapshotOf(store, store.AdoptOnly() ? TerrainWait::Never : TerrainWait::Start);
		const auto columns = TerrainEditedColumnsOf(store);
		if (!store.HasResource<TerrainHeightsHeld>()) store.SetResource(TerrainHeightsHeld{});
		// Its own hold, because a chunk may add a resource and move the one it is in.
		std::shared_ptr<TerrainHeights> kept = store.Resource<TerrainHeightsHeld>()->Heights;
		if (kept == nullptr) {
			kept = std::make_shared<TerrainHeights>();
			store.ResourceMutable<TerrainHeightsHeld>()->Heights = kept;
		}
		TerrainHeights &heights = *kept;
		if (std::exchange(heights.Recipe, ground.Recipe) != ground.Recipe) heights.Columns.clear();
		std::vector<GroundPiece> pieces;
		SolidChunks solid(store);
		const GroundSquares squares{
			.Extent = double(ground.VoxelSize) * TERRAIN_CHUNK_CELLS,
			.Reach = TerrainSettings(store).ViewDistance,
			.Most = MAXIMUM_SMOOTH_SQUARES,
			.Recipe = TerrainMix(ground.Recipe, ground.Height != nullptr ? 1 : 0),
			.Source = columns,
			.Signature =
				[&](const GroundSquare &square) {
					const TerrainEditedColumn *const edited = EditedAt(*columns, square);
					// Nothing stands where nothing grows and nobody built.
					if (edited == nullptr) return ground.Height != nullptr ? ground.Recipe : uint64_t(0);
					const uint64_t key = TerrainMix(ground.Recipe, edited->Signature);
					return key == 0 ? uint64_t(1) : key;
				},
			.Build =
				[&](const GroundSquare &square, uint64_t signature) {
					GroundPiece &piece = *std::ranges::find(pieces, square, &GroundPiece::Square);
					return MakeGroundChunk(
						store,
						terrain,
						{square.X, square.Z, signature},
						piece.Centre,
						piece.HalfExtent,
						std::move(piece.Mesh),
						false
					);
				},
			.Prepare =
				[&](std::span<const GroundSquare> missing) {
					pieces.resize(missing.size());
					for (size_t index = 0; index < missing.size(); ++index) {
						pieces[index].Square = missing[index];
						pieces[index].Edited = EditedAt(*columns, missing[index]);
						pieces[index].Heights = heights.Take(missing[index]);
					}
					MakePieces(ground, pieces);
					for (GroundPiece &piece : pieces)
						heights.Keep(std::move(piece.Heights));
				},
			.Cost =
				[&](const GroundSquare &square) {
					const TerrainEditedColumn *const edited = EditedAt(*columns, square);
					return 2 + (edited != nullptr ? edited->Heights().size() : 0);
				},
			.Solid = [&](ecs::Entity chunk) { return solid(chunk); },
			.Replaced = [&](const GroundSquare &square) { RaiseBuried(store, ground, square); },
		};
		return StreamGround(store, terrain, squares, maxBuilds);
	}
}
