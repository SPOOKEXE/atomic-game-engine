#include "RayGround.hpp"

#include "RayScene.hpp"
#include "RendererState.hpp"
#include "terrain/RoundCover.hpp"
#include "terrain/TerrainDevice.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/View.hpp>
#include <engine/render/terrain/TerrainView.hpp>
#include <engine/scene/terrain/RoundGround.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <utility>

namespace engine::render {
	namespace {
		// Triangles copied into the scene in one `Sync`, 160 bytes each and as many again
		// for the device.
		constexpr size_t MOST_GROUND_TAKEN = 1u << 12;
		// Pieces let go in one `Sync`.
		constexpr size_t MOST_GROUND_LEFT = 64;
		// Pieces that tasks make at a time, so that what waits to be taken stays small, and
		// how many one of them makes. Starting one may wake a thread, which takes longer
		// than anything else here, so a `Sync` starts few.
		constexpr size_t MOST_GROUND_MADE = 64, GROUND_TASK_PIECES = 8, GROUND_TASKS = 2;
		// `TerrainChunks::Request::Starting` of this one.
		constexpr uint64_t GROUND_STARTING = 200'000;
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
		const scene::TerrainChunkSurface &surface,
		uint8_t level,
		float voxelSize,
		uint8_t foldFrom,
		const scene::RoundGround *round,
		std::span<const TerrainRuleRow> covers,
		const std::array<double, 3> &corner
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
			if (round == nullptr || covers.empty()) {
				mesh.TexCoords.emplace_back(float(vertex.Material), 0.0f);
				continue;
			}
			const glm::vec3 &off = mesh.Positions.back();
			mesh.TexCoords.push_back(PackRoundCover(RoundCoverAt(
				covers,
				*round,
				{corner[0] + off.x, corner[1] + off.y, corner[2] + off.z},
				normal,
				// As the place: the same from a neighbour of another level.
				scene::TerrainCellSize(voxelSize, uint8_t(level + vertex.Above)),
				vertex.Material
			)));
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
		// A set shows all at once.
		placed.Early = true;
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
		Leave();
		Shown.clear();
		Next.clear();
		TooMany.clear();
		Leaving.clear();
		Pending = Resting = false;
		Step = Coarsest();
		Visible = Waited = SinceStep = GrowsAfter = 0;
	}

	void RayGround::Leave() {
		if (Work != nullptr)
			Ends.Start("end ray ground", [work = std::move(Work)]() mutable { work.reset(); });
	}

	void RayGround::Restart(GeometryScene &scene) {
		Leave();
		Work = std::make_unique<Workshop>();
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

	void RayGround::Start() {
		const std::span<TerrainChunks::Chunk *const> waiting = Work->Chunks.Waiting();
		const size_t end = std::min(waiting.size(), MOST_GROUND_MADE);
		size_t index = 0;
		while (index < end && waiting[index]->FirstVertex != 0)
			++index;
		for (size_t tasks = 0; index < end && tasks < GROUND_TASKS; ++tasks) {
			// The task has the surfaces for itself: nobody reads a chunk's again once it is
			// waiting here.
			struct Source {
				scene::TerrainChunkSurface Surface;
				uint8_t Level;
				std::array<double, 3> Corner;
			};
			std::vector<Source> sources;
			const size_t first = index;
			for (; index < end && sources.size() < GROUND_TASK_PIECES; ++index) {
				TerrainChunks::Chunk &chunk = *waiting[index];
				chunk.FirstVertex = ++LastId;
				// Without the triangles of the level above, which only the sun maps draw.
				chunk.Surface.Indices.resize(chunk.Indices);
				sources.push_back(
					{std::exchange(chunk.Surface, {}),
					 chunk.Key.Level,
					 scene::TerrainChunkCorner(chunk.Key, Voxel)}
				);
			}
			const auto batch = Work->Scope.Start(
				"ray scene ground pieces",
				[sources = std::move(sources),
				 voxel = Voxel,
				 fold = Rules.FoldFrom,
				 round = Round,
				 covers = Covers] {
					auto built = std::make_shared<std::vector<BuiltGeometry>>();
					for (const Source &source : sources)
						built->push_back(BuildGeometry(RayGroundMesh(
							source.Surface,
							source.Level,
							voxel,
							fold,
							round.get(),
							covers != nullptr ? std::span<const TerrainRuleRow>(*covers)
											  : std::span<const TerrainRuleRow>(),
							source.Corner
						)));
					return built;
				}
			);
			for (size_t of = first; of < index; ++of)
				Work->Builds.push_back({waiting[of]->FirstVertex, batch, of - first});
		}
	}

	void RayGround::Take(GeometryScene &scene) {
		ENGINE_PROFILE_CAT("take ray ground", core::ProfileCategory::Render);
		const std::span<TerrainChunks::Chunk *const> waiting = Work->Chunks.Waiting();
		std::deque<Build> &builds = Work->Builds;
		size_t taken = 0, read = 0;
		bool full = false;
		for (; taken < waiting.size() && read < MOST_GROUND_TAKEN; ++taken) {
			const TerrainChunks::Chunk &chunk = *waiting[taken];
			// Those before it are of chunks that were let go.
			while (!builds.empty() && builds.front().Id != chunk.FirstVertex)
				builds.pop_front();
			if (builds.empty() || !builds.front().Batch.Ready()) break;
			BuiltGeometry &built = (*builds.front().Batch.Value())[builds.front().Index];
			Piece piece;
			piece.Triangles = uint32_t(built.Triangles.size());
			full = uint64_t(Held) + piece.Triangles > uint64_t(Rules.MostTriangles) * 2;
			if (full && Lets()) {
				// There is room once those have gone.
				full = false;
				break;
			}
			read += piece.Triangles;
			piece.Corner = scene::TerrainChunkCorner(chunk.Key, Voxel);
			const double side =
				double(scene::TerrainCellSize(Voxel, chunk.Key.Level)) * scene::TERRAIN_CHUNK_CELLS;
			piece.Area = side * side;
			if (!full && piece.Triangles != 0) {
				const BvhNode &whole = built.Nodes.front();
				piece.Middle = piece.Corner[1] + double(whole.Minimum.y + whole.Maximum.y) * 0.5;
				piece.Mesh = scene.AddBuilt(std::move(built));
				full = piece.Mesh == NO_GEOMETRY;
			}
			if (full) break;
			builds.pop_front();
			Held += piece.Triangles;
			Pieces.emplace(chunk.FirstVertex, piece);
		}
		ENGINE_DELTA_ROWS("render.raytrace.ground.take", waiting.size(), taken);
		if (waiting.empty()) builds.clear();
		if (taken != 0) Work->Chunks.Place(taken);
		if (full) Refuse(scene);
	}

	bool RayGround::Lets() const {
		return std::ranges::any_of(Leaving, [&](uint32_t id) {
			const auto found = Pieces.find(id);
			return found != Pieces.end() && !found->second.Shown;
		});
	}

	void RayGround::Refuse(GeometryScene &scene) {
		Shrink();
		Restart(scene);
		Resting = true;
	}

	bool RayGround::PlaceNext(GeometryScene &scene) {
		return std::ranges::all_of(Next, [&](uint32_t id) {
			Piece &piece = Pieces.at(id);
			if (piece.Mesh != NO_GEOMETRY && piece.Slot == NO_GEOMETRY)
				piece.Slot = scene.AddInstance(PlaceOf(piece, false));
			return piece.Mesh == NO_GEOMETRY || piece.Slot != NO_GEOMETRY;
		});
	}

	bool RayGround::Ready(const GeometryScene &scene) const {
		return std::ranges::all_of(Next, [&](uint32_t id) {
			const Piece &piece = Pieces.at(id);
			return piece.Mesh == NO_GEOMETRY ||
				   (scene.MeshReady(piece.Mesh) && scene.InstanceReady(piece.Slot));
		});
	}

	void RayGround::Swap(GeometryScene &scene) {
		ENGINE_PROFILE_CAT("show ray ground", core::ProfileCategory::Render);
		ENGINE_DELTA_ROWS("render.raytrace.ground.show", Shown.size() + Next.size(), Next.size());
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
			if (Work != nullptr) Clear(scene);
			return;
		}
		ENGINE_PROFILE_CAT("ray scene ground", core::ProfileCategory::Render);
		if (Ends.Outstanding() > 0) Ends.Poll();
		if (Work == nullptr) {
			// A coarse set first, which is there soonest.
			Work = std::make_unique<Workshop>();
			Step = Coarsest();
			// A set, the next one beside it, and the gaps pieces of other sizes leave between
			// them. Rows nobody has written take no memory.
			scene.Reserve(std::min(rules.MostTriangles, 1u << 19) * 3);
		}
		if (Rules != rules) {
			Rules = rules;
			Restart(scene);
			Step = Coarsest();
		}
		Horizon = double(ground->Horizon);
		Voxel = ground->Ground.VoxelSize;
		Round = ground->Ground.Round;
		if (Round == nullptr)
			Covers.reset(), CoversKey = 0;
		else if (Covers == nullptr || CoversKey != ground->LayersKey) {
			CoversKey = ground->LayersKey;
			const TerrainRulesUniforms made = TerrainRulesFor(ground->Layers, {});
			const std::span rows(made.Rows.data(), size_t(made.Anchor.w));
			// Another colour alone is a matter of the material rows.
			if (Covers == nullptr || Covers->size() != rows.size() ||
				std::memcmp(Covers->data(), rows.data(), rows.size_bytes()) != 0) {
				if (Covers != nullptr) Restart(scene);
				Covers = std::make_shared<const std::vector<TerrainRuleRow>>(rows.begin(), rows.end());
			}
		}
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
		if (Work->Scope.Outstanding() > 0) Work->Scope.Poll();
		// Nothing is asked for while a set waits for its places: the next one would let go
		// of pieces this one is about to show.
		if (Pending) {
			if (!Ready(scene)) return;
			Swap(scene);
		}
		if (!Leaving.empty()) {
			ENGINE_PROFILE_CAT("let ray ground go", core::ProfileCategory::Render);
			size_t left = 0;
			std::erase_if(Leaving, [&](uint32_t id) {
				const auto found = Pieces.find(id);
				if ((found != Pieces.end() && found->second.Shown) || left == MOST_GROUND_LEFT) return false;
				Remove(scene, id);
				++left;
				return true;
			});
		}
		Waited = waits ? Waited + 1 : 0;
		if (waits && Waited < LONGEST_GROUND_WAIT) return;

		const world::WorldPoint at = world::WorldPointOf(Origin, {eye.x, eye.y, eye.z});
		const float detail = StepOf(Step).Detail;
		Work->Chunks.Update({ground->Ground, {at.X, at.Y, at.Z}, Reach(), detail, GROUND_STARTING});
		for (const TerrainChunks::Chunk &chunk : Work->Chunks.TakeDropped())
			Leaving.push_back(chunk.FirstVertex);
		Start();
		Take(scene);
		if (Resting) return;

		const std::span<const TerrainChunks::Chunk *const> next = Work->Chunks.Shown();
		if (next.empty() || std::ranges::equal(next, Shown, {}, &TerrainChunks::Chunk::FirstVertex)) {
			// With room to spare there is more of it again.
			if (Step > 0 && Work->Chunks.Settled() && SinceStep > GrowsAfter &&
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
			// All of them at once, so that the tree over the instances is made once a set.
			if (!PlaceNext(scene)) {
				Refuse(scene);
				return;
			}
			Pending = true;
			NextDetail = Work->Chunks.ShownDetail();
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
		if (ground.Ground.Round != nullptr) key = scene::TerrainMix(key, ground.Ground.Round->Signature());
		for (const float value : {Ground.MeanHeight(), Ground.Exact(), Ground.Slip()})
			key = scene::TerrainMix(key, std::bit_cast<uint32_t>(value));
		for (const int64_t steps : ground.Origin.Steps)
			key = scene::TerrainMix(key, uint64_t(steps));
		if (key == GroundCovered && state.ResourceEpoch == GroundEpoch) return;
		GroundCovered = key;
		GroundEpoch = state.ResourceEpoch;

		const world::WorldPoint zero = world::WorldPointOf(ground.Origin, {});
		const std::array<double, 3> anchor{zero.X, zero.Y, zero.Z};
		const TerrainRulesUniforms rules = TerrainRulesFor(ground.Layers, anchor, ground.Ground.Round.get());
		const TerrainColoursUniforms colours = TerrainColoursFor(ground.Layers, ground.Maps, anchor);
		const core::Name owner = view.ContentOwnerOf(view.WorldName);
		const auto meanOf = [&](const core::Name &name) {
			return MeanOf(state, {name, owner, view.WorldName, view.WorldName});
		};
		std::array<RayMaterial, scene::MAXIMUM_TERRAIN_LAYERS + 1> rows{};
		rows[0].Flags = ray_material::LAYERS;
		rows[0].Base = rules.Anchor;
		rows[0].Cell = rules.Round;
		rows[0].Emission = {float(double(Ground.MeanHeight()) - zero.Y), Ground.Exact(), Ground.Slip()};
		for (size_t index = 0, held = 0; index < scene::MAXIMUM_TERRAIN_LAYERS; ++index) {
			while (held + 1 < ground.Layers.size() && ground.Layers[held + 1].Index <= index)
				++held;
			RayMaterial &row = rows[index + 1];
			row.Cell = rules.Rows[index].Slope;
			row.Base = rules.Rows[index].Height;
			row.Emission = glm::vec3(rules.Rows[index].Patch);
			row.Cutoff = rules.Rows[index].Patch.w;
			row.Surface = glm::vec3(colours.Rows[index]);
			row.Opacity = colours.Rows[index].a;
			row.Specular = 1.0f - colours.Dullness[index / 4][int(index % 4)];
			if (held >= ground.Maps.size()) continue;
			const scene::MaterialMaps &maps = ground.Maps[held];
			const std::optional<glm::vec4> mean =
				maps.Colour.IsValid() ? meanOf(maps.Colour) : std::optional<glm::vec4>{};
			if (LacksGroundColour(ground.Layers[held], maps, mean.has_value()))
				row.Surface *= UNMAPPED_GROUND;
			else if (mean)
				row.Surface *= glm::vec3(*mean);
			// As `TerrainDevice::CoverGround` finds a layer's roughness.
			const bool own = maps.Roughness.IsValid();
			if (own || (maps.RoughnessChannel < 4 && maps.PackedPbr.IsValid()))
				if (const std::optional<glm::vec4> rough = meanOf(own ? maps.Roughness : maps.PackedPbr))
					row.Opacity = (*rough)[own ? 0 : int(maps.RoughnessChannel)];
		}
		if (const scene::RoundGround *const round = ground.Ground.Round.get(); round != nullptr) {
			// Ground no triangle is there for looks like that below the world's origin.
			const scene::RoundGround::Body &body = round->Nearest(anchor);
			const scene::PlanetPlace up = round->UpAt(anchor);
			const double out = body.Radius + body.Land->HeightAt(up);
			const RoundCover cover = RoundCoverAt(
				std::span(rules.Rows).first(size_t(rules.Anchor.w)),
				*round,
				{body.Middle[0] + up[0] * out, body.Middle[1] + up[1] * out, body.Middle[2] + up[2] * out},
				{float(up[0]), float(up[1]), float(up[2])},
				1000.0f,
				UINT32_MAX
			);
			rows[0].Surface = glm::vec3(0.0f);
			for (size_t rank = 0; rank < cover.Ids.size(); ++rank)
				rows[0].Surface += rows[size_t(cover.Ids[rank]) + 1].Surface * cover.Shares[rank];
		}
		for (size_t index = 0; index < rows.size(); ++index) {
			RayMaterial &row = Materials[head + index];
			if (std::memcmp(&row, &rows[index], sizeof(row)) == 0) continue;
			row = rows[index];
			MaterialsDirty = true;
		}
	}
}
