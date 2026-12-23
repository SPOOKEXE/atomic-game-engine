#include "RayGround.hpp"

#include "RayScene.hpp"
#include "RendererState.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/render/View.hpp>
#include <engine/render/terrain/TerrainView.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <utility>

namespace engine::render {
	namespace {
		// Triangles read in one `Sync`, which is well under a millisecond.
		constexpr size_t MOST_GROUND_READ = 1u << 14;
		// `Sync`s the drawn ground may keep this one waiting.
		constexpr uint32_t LONGEST_GROUND_WAIT = 30;
		// The least the horizon shrinks to, in metres, and `Sync`s until there may be more
		// ground again: a rest after there was no room at all, and longer each time that
		// more was too much.
		constexpr double LEAST_GROUND = 256.0;
		constexpr uint32_t GROUND_RESTS = 30, GROUND_GROWS = 30, LONGEST_GROUND_GROWS = 1u << 14;
		// Widths of a chunk between one step of detail and the next.
		constexpr float GROUND_DETAIL_STEP = 0.5f;
		// Steps of `MeanHeight`, so that it stays as it is for most sets.
		constexpr double GROUND_HEIGHT_STEP = 32.0;
	}

	GeometryMesh RayGroundMesh(
		const scene::TerrainChunkSurface &surface, uint8_t level, float voxelSize, uint8_t foldFrom
	) {
		GeometryMesh mesh;
		const float step = scene::TerrainCellSize(voxelSize, level) / scene::TERRAIN_VERTEX_STEPS;
		mesh.Positions.reserve(surface.Vertices.size());
		mesh.Normals.reserve(surface.Vertices.size());
		mesh.TexCoords.reserve(surface.Vertices.size());
		for (const scene::TerrainVertex &vertex : surface.Vertices) {
			// By the level a vertex belongs to and not the chunk's, so that a neighbour
			// that shares it has it in the same place.
			const bool folds = uint32_t(level) + vertex.Above >= foldFrom;
			const std::array<int16_t, 3> &at = folds ? vertex.Parent : vertex.Position;
			const core::Vector3 normal =
				scene::UnpackTerrainNormal(folds ? vertex.ParentNormal : vertex.Normal);
			mesh.Positions.push_back(glm::vec3(at[0], at[1], at[2]) * step);
			mesh.Normals.emplace_back(normal.X, normal.Y, normal.Z);
			mesh.TexCoords.emplace_back(float(vertex.Material), 0.0f);
		}
		mesh.Indices.reserve(surface.Indices.size());
		for (size_t at = 0; at + 2 < surface.Indices.size(); at += 3) {
			const uint16_t a = surface.Indices[at], b = surface.Indices[at + 1], c = surface.Indices[at + 2];
			const glm::vec3 &first = mesh.Positions[a], &second = mesh.Positions[b],
							&third = mesh.Positions[c];
			if (first == second || second == third || third == first) continue;
			mesh.Indices.insert(mesh.Indices.end(), {a, b, c});
		}
		return mesh;
	}

	GeometryInstance RayGround::PlaceOf(const Piece &piece, bool shown) const {
		GeometryInstance placed;
		placed.Mesh = piece.Mesh;
		placed.Frame.Position =
			world::LocalPositionOf(Origin, {piece.Corner[0], piece.Corner[1], piece.Corner[2]});
		placed.FirstMaterial = Material;
		placed.Mask = shown ? ray_mask::GROUND : 0u;
		return placed;
	}

	void RayGround::Remove(GeometryScene &scene, uint32_t id) {
		const auto found = Pieces.find(id);
		if (found == Pieces.end()) return;
		const Piece &piece = found->second;
		if (piece.Slot != NO_GEOMETRY) scene.RemoveInstance(piece.Slot);
		if (piece.Mesh != NO_GEOMETRY) scene.RemoveMesh(piece.Mesh);
		Held -= piece.Triangles;
		Pieces.erase(found);
	}

	void RayGround::Clear(GeometryScene &scene) {
		while (!Pieces.empty())
			Remove(scene, Pieces.begin()->first);
		Chunks.reset();
		Shown.clear();
		Next.clear();
		TooMany.clear();
		Leaving.clear();
		Pending = Resting = false;
		Step = Coarsest();
		Visible = Waited = SinceStep = GrowsAfter = 0;
	}

	void RayGround::Restart(GeometryScene &scene) {
		Chunks = std::make_unique<TerrainChunks>();
		Pending = false;
		Next.clear();
		Leaving.clear();
		std::vector<uint32_t> gone;
		for (const auto &[id, piece] : Pieces)
			(piece.Shown ? Leaving : gone).push_back(id);
		for (const uint32_t id : gone)
			Remove(scene, id);
	}

	uint32_t RayGround::Coarsest() const {
		return uint32_t(std::ceil(std::max(Rules.Detail - 1.0f, 0.0f) / GROUND_DETAIL_STEP));
	}

	RayGround::Amount RayGround::StepOf(uint32_t step) const {
		const uint32_t coarsest = Coarsest();
		return {
			std::max(Rules.Detail - GROUND_DETAIL_STEP * float(std::min(step, coarsest)), 1.0f),
			step > coarsest ? std::ldexp(1.0, int(coarsest) - int(step)) : 1.0
		};
	}

	void RayGround::Shrink() {
		if (Step < Coarsest() || Reach() > LEAST_GROUND) ++Step;
		SinceStep = 0;
		GrowsAfter = std::clamp(GrowsAfter * 2, GROUND_GROWS, LONGEST_GROUND_GROWS);
	}

	void RayGround::Take(GeometryScene &scene) {
		const std::span<TerrainChunks::Chunk *const> waiting = Chunks->Waiting();
		size_t taken = 0, read = 0;
		bool full = false;
		for (; taken < waiting.size() && read < MOST_GROUND_READ; ++taken) {
			TerrainChunks::Chunk &chunk = *waiting[taken];
			read += chunk.Surface.Indices.size() / 3 + 1;
			const float cell = scene::TerrainCellSize(Voxel, chunk.Key.Level);
			GeometryMesh mesh = RayGroundMesh(chunk.Surface, chunk.Key.Level, Voxel, Rules.FoldFrom);
			Piece piece;
			piece.Triangles = uint32_t(mesh.Indices.size() / 3);
			piece.Corner = scene::TerrainChunkCorner(chunk.Key, Voxel);
			piece.Middle = piece.Corner[1] +
						   double(chunk.Surface.Bounds.Minimum.Y + chunk.Surface.Bounds.Maximum.Y) * 0.5;
			const double side = double(cell) * scene::TERRAIN_CHUNK_CELLS;
			piece.Area = side * side;
			if (uint64_t(Held) + piece.Triangles > uint64_t(Rules.MostTriangles) * 2) {
				full = true;
				break;
			}
			if (piece.Triangles != 0) {
				piece.Mesh = scene.AddMesh(std::move(mesh));
				if (piece.Mesh != NO_GEOMETRY) piece.Slot = scene.AddInstance(PlaceOf(piece, false));
				if (piece.Slot == NO_GEOMETRY) {
					if (piece.Mesh != NO_GEOMETRY) scene.RemoveMesh(piece.Mesh);
					full = true;
					break;
				}
			}
			Held += piece.Triangles;
			chunk.FirstVertex = ++LastId;
			Pieces.emplace(LastId, piece);
		}
		if (taken != 0) Chunks->Place(taken);
		if (!full) return;
		Shrink();
		Restart(scene);
		Resting = true;
	}

	bool RayGround::Ready(const GeometryScene &scene) const {
		return std::ranges::all_of(Next, [&](uint32_t id) {
			const Piece &piece = Pieces.at(id);
			return piece.Mesh == NO_GEOMETRY ||
				   (scene.MeshReady(piece.Mesh) && scene.InstanceReady(piece.Slot));
		});
	}

	void RayGround::Swap(GeometryScene &scene) {
		for (const uint32_t id : Shown)
			Pieces.at(id).Shown = false;
		Visible = 0;
		double height = 0.0, area = 0.0;
		// The new ones first: should one `Update` not get through all of them, some
		// ground is there twice rather than not at all.
		for (const uint32_t id : Next) {
			Piece &piece = Pieces.at(id);
			piece.Shown = true;
			Visible += piece.Triangles;
			height += piece.Middle * piece.Area;
			area += piece.Area;
			if (piece.Slot != NO_GEOMETRY) scene.SetInstance(piece.Slot, PlaceOf(piece, true));
		}
		if (area > 0.0) Height = float(std::round(height / area / GROUND_HEIGHT_STEP) * GROUND_HEIGHT_STEP);
		for (const uint32_t id : Shown) {
			const Piece &piece = Pieces.at(id);
			if (!piece.Shown && piece.Slot != NO_GEOMETRY)
				scene.SetInstance(piece.Slot, PlaceOf(piece, false));
		}
		// A chunk is whole from `NextDetail` of its widths on. Past the finest its cells are
		// that share of the way, or twice it where the vertices stand a level up.
		const float width = Voxel * float(scene::TERRAIN_CHUNK_CELLS);
		Fine = width * NextDetail;
		Slope = 2.0f / (float(scene::TERRAIN_CHUNK_CELLS) * NextDetail);
		Shown = std::exchange(Next, {});
		Pending = false;
	}

	void RayGround::Sync(
		GeometryScene &scene,
		const TerrainView *ground,
		const glm::vec3 &eye,
		const RayGroundRules &rules,
		uint32_t material,
		bool waits
	) {
		if (ground == nullptr) {
			if (Chunks != nullptr) Clear(scene);
			return;
		}
		ENGINE_PROFILE_CAT("ray scene ground", core::ProfileCategory::Render);
		if (Chunks == nullptr) {
			// A coarse set first, which is there soonest.
			Chunks = std::make_unique<TerrainChunks>();
			Step = Coarsest();
			// A set, and part of the next one beside it.
			scene.Reserve(std::min(rules.MostTriangles, 1u << 19) / 4 * 5);
		}
		if (Rules != rules) {
			Rules = rules;
			Restart(scene);
			Step = Coarsest();
		}
		Horizon = double(ground->Horizon);
		Voxel = ground->Ground.VoxelSize;
		if (Origin.Steps != ground->Origin.Steps || Origin.Step != ground->Origin.Step ||
			Material != material) {
			Origin = ground->Origin;
			Material = material;
			for (const auto &[id, piece] : Pieces)
				if (piece.Slot != NO_GEOMETRY) scene.SetInstance(piece.Slot, PlaceOf(piece, piece.Shown));
		}
		++SinceStep;
		if (Resting && SinceStep < GROUND_RESTS) return;
		Resting = false;
		// Nothing is asked for while a set waits for its trees: the next one would let go
		// of pieces this one is about to show.
		if (Pending) {
			if (!Ready(scene)) return;
			Swap(scene);
		}
		std::erase_if(Leaving, [&](uint32_t id) {
			const auto found = Pieces.find(id);
			if (found != Pieces.end() && found->second.Shown) return false;
			Remove(scene, id);
			return true;
		});
		Waited = waits ? Waited + 1 : 0;
		if (waits && Waited < LONGEST_GROUND_WAIT) return;

		const world::WorldPoint at = world::WorldPointOf(Origin, {eye.x, eye.y, eye.z});
		const float detail = StepOf(Step).Detail;
		Chunks->Update({ground->Ground, {at.X, at.Y, at.Z}, Reach(), detail});
		for (const TerrainChunks::Chunk &chunk : Chunks->TakeDropped())
			Leaving.push_back(chunk.FirstVertex);
		Take(scene);

		const std::span<const TerrainChunks::Chunk *const> next = Chunks->Shown();
		if (next.empty() || std::ranges::equal(next, Shown, {}, &TerrainChunks::Chunk::FirstVertex)) {
			// With room to spare there is more of it again.
			if (Step > 0 && Chunks->Settled() && SinceStep > GrowsAfter &&
				Visible < Rules.MostTriangles / 2) {
				--Step;
				SinceStep = 0;
			}
			return;
		}
		Next.clear();
		uint32_t triangles = 0;
		for (const TerrainChunks::Chunk *const chunk : next) {
			Next.push_back(chunk->FirstVertex);
			triangles += Pieces.at(chunk->FirstVertex).Triangles;
		}
		if (triangles <= Rules.MostTriangles || (Step >= Coarsest() && Reach() <= LEAST_GROUND)) {
			TooMany.clear();
			Pending = true;
			NextDetail = Chunks->ShownDetail();
		} else if (Next != TooMany) {
			// It stays what the chunks show until the smaller one is there.
			TooMany = Next;
			Shrink();
		}
	}

	// --- RayScene -------------------------------------------------------------

	void RayScene::SyncGround(RendererAccess::Impl &state, const View &view) {
		const TerrainView *const ground = view.Terrain;
		if (ground == nullptr) {
			Ground.Sync(Geometry, nullptr, {}, *GroundRules, 0, false);
			GroundHead.reset();
			return;
		}
		if (!GroundRows) {
			GroundRows = MaterialRanges.Claim(scene::MAXIMUM_TERRAIN_LAYERS + 1);
			if (Materials.size() < MaterialRanges.End()) Materials.resize(MaterialRanges.End());
			GroundCovered = 0;
		}
		GroundHead = GroundRows;
		// Of two views of one world the first has the fine ground round it.
		const auto eye = std::ranges::min_element(Eyes, {}, &Eye::View);
		const core::Vector3 seen = view.SeenFrom().Position;
		Ground.Sync(
			Geometry,
			ground,
			eye != Eyes.end() ? eye->At : glm::vec3(seen.X, seen.Y, seen.Z),
			*GroundRules,
			*GroundHead,
			state.Terrain != nullptr && state.Terrain->Arriving(state.FrameCounter)
		);
		CoverRayGround(state, view, *GroundHead);
	}

	void RayScene::CoverRayGround(RendererAccess::Impl &state, const View &view, uint32_t head) {
		const TerrainView &ground = *view.Terrain;
		uint64_t key = ground.LayersKey;
		for (const float value : {Ground.MeanHeight(), Ground.Exact(), Ground.Slip()})
			key = scene::TerrainMix(key, std::bit_cast<uint32_t>(value));
		for (const int64_t steps : ground.Origin.Steps)
			key = scene::TerrainMix(key, uint64_t(steps));
		if (key == GroundCovered && state.ResourceEpoch == GroundEpoch) return;
		GroundCovered = key;
		GroundEpoch = state.ResourceEpoch;

		const world::WorldPoint zero = world::WorldPointOf(ground.Origin, {});
		const std::array<double, 3> anchor{zero.X, zero.Y, zero.Z};
		const TerrainRulesUniforms rules = TerrainRulesFor(ground.Layers, anchor);
		const TerrainColoursUniforms colours = TerrainColoursFor(ground.Layers, anchor);
		const core::Name owner = view.ContentOwnerOf(view.WorldName);
		const auto meanOf = [&](const core::Name &name) {
			return MeanOf(state, {name, owner, view.WorldName, view.WorldName});
		};
		std::array<RayMaterial, scene::MAXIMUM_TERRAIN_LAYERS + 1> rows{};
		rows[0].Flags = ray_material::LAYERS;
		rows[0].Base = rules.Anchor;
		rows[0].Emission = {float(double(Ground.MeanHeight()) - zero.Y), Ground.Exact(), Ground.Slip()};
		for (size_t index = 0, held = 0; index < scene::MAXIMUM_TERRAIN_LAYERS; ++index) {
			while (held + 1 < ground.Layers.size() && ground.Layers[held + 1].Index <= index)
				++held;
			RayMaterial &row = rows[index + 1];
			row.Cell = rules.Rows[index].Slope;
			row.Base = rules.Rows[index].Height;
			row.Surface = glm::vec3(colours.Rows[index]);
			row.Opacity = colours.Rows[index].a;
			if (held >= ground.Maps.size()) continue;
			const scene::MaterialMaps &maps = ground.Maps[held];
			if (maps.Colour.IsValid())
				row.Surface *= glm::vec3(meanOf(maps.Colour).value_or(glm::vec4(0.5f)));
			// As `TerrainDevice::CoverGround` finds a layer's roughness.
			const bool own = maps.Roughness.IsValid();
			if (own || (maps.RoughnessChannel < 4 && maps.PackedPbr.IsValid()))
				if (const std::optional<glm::vec4> mean = meanOf(own ? maps.Roughness : maps.PackedPbr))
					row.Opacity = (*mean)[own ? 0 : int(maps.RoughnessChannel)];
		}
		for (size_t index = 0; index < rows.size(); ++index) {
			RayMaterial &row = Materials[head + index];
			if (std::memcmp(&row, &rows[index], sizeof(row)) == 0) continue;
			row = rows[index];
			MaterialsDirty = true;
		}
	}
}
