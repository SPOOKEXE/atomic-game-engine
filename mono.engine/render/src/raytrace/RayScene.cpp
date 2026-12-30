#include "RayScene.hpp"

#include "RayMesh.hpp"
#include "ReferencePicture.hpp"
#include "RendererState.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/resources/DefaultTexture.hpp>
#include <engine/render/resources/MissingTexture.hpp>
#include <engine/scene/content/TileSets.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/packing.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <optional>
#include <thread>
#include <tuple>
#include <utility>

namespace engine::render {
	namespace {
		// Most layers one array holds, and the most it may take up. Past the bytes
		// its side halves; past the layers a surface goes without.
		constexpr uint32_t MOST_LAYERS = 512;
		constexpr size_t MOST_LAYER_BYTES = size_t(256) << 20;
		constexpr uint32_t LEAST_SIDE = 64, MOST_SIDE = 2048;
		// What `MapOf` packs.
		static_assert(MOST_LAYERS <= 1u << 9 && MOST_SIDE <= 1u << 11);
		// Triangles copied out of the mesh table in one `Sync`.
		constexpr size_t MOST_READ_TRIANGLES = size_t(1) << 18;
		constexpr size_t MOST_LIGHTS = 64, MOST_EMITTERS = 65536;
		// Cells along the longest side of each coarser copy of a mesh.
		constexpr std::array<uint32_t, 4> COARSE_CELLS{0, 64, 16, 4};
		// Uses of a scene before one the device refused asks it again.
		constexpr uint64_t REFUSED_USES = 600;
		// The least size of `RayScene::Staging`: more than the ground of a frame.
		constexpr uint32_t STAGING_BYTES = 4u << 20;
		// The most it grows to for bodies that send more than that each frame.
		constexpr uint32_t MOST_STAGING_BYTES = 32u << 20;
		// Uses of a scene without such an upload before it is small again.
		constexpr uint64_t STAGING_REST = 240;
		// Bytes a thread copies at a time.
		constexpr size_t COPY_BYTES = 1u << 18;
		// `GeometryBudget::InstanceWork` for ground: a third of a millisecond, as
		// boxes this few cost more each.
		constexpr uint64_t GROUND_INSTANCE_WORK = 1u << 13;
		// Of white, what a surface shader is taken to send back until its average is
		// known: middle grey.
		constexpr float GUESSED_SHARE = 0.18f;
		// Syncs between two searches for rows that are not drawn, and between two
		// averages of a kind of surface whose values keep changing.
		constexpr uint64_t MEANS_REST = 30;
		// `RowStates`.
		constexpr uint8_t ROW_SAME = 0, ROW_CHANGED = 1, ROW_HIDDEN = 2;

		float Luminance(const glm::vec3 &colour) {
			return colour.r * 0.2126f + colour.g * 0.7152f + colour.b * 0.0722f;
		}
		glm::vec3 Unit(const core::Color3 &colour) {
			return glm::clamp(glm::vec3(colour.R, colour.G, colour.B), glm::vec3(0.0f), glm::vec3(1.0f));
		}

		// To tell whether a pose moved: every joint of a crowd is read each frame, so it takes
		// eight bytes at a time.
		uint64_t HashBytes(const void *data, size_t size) {
			uint64_t hash = 0xcbf29ce484222325ull ^ size;
			const auto *bytes = static_cast<const unsigned char *>(data);
			for (size_t at = 0; at < size; at += sizeof(uint64_t)) {
				uint64_t word = 0;
				std::memcpy(&word, bytes + at, std::min(size - at, sizeof(word)));
				hash = (hash ^ word) * 0x9E3779B97F4A7C15ull;
				// Down again, or two signs that turn would cancel out.
				hash ^= hash >> 32;
			}
			return hash;
		}

		template <typename Value> void Append(std::string &key, const Value &value) {
			static_assert(std::is_trivially_copyable_v<Value>);
			key.append(reinterpret_cast<const char *>(&value), sizeof(value));
		}
	}

	// --- Textures -------------------------------------------------------------

	int32_t RayLayers::LayerOf(const Wanted &wanted) {
		const auto key = std::make_tuple(wanted.Name.Id(), wanted.Owner.Id(), wanted.World.Id());
		if (const auto found = Index.find(key); found != Index.end()) {
			++Layers[size_t(found->second)].Uses;
			return found->second;
		}
		int32_t layer = int32_t(Layers.size());
		if (!Free.empty()) {
			layer = Free.back();
			Free.pop_back();
		} else if (Layers.size() < MOST_LAYERS) {
			Layers.emplace_back();
		} else {
			return -1;
		}
		Layers[size_t(layer)] = {.Shows = wanted, .Uses = 1};
		Index.emplace(key, layer);
		return layer;
	}

	void RayLayers::Drop(int32_t layer) {
		Layer &held = Layers[size_t(layer)];
		if (--held.Uses > 0) return;
		Index.erase(std::make_tuple(held.Shows.Name.Id(), held.Shows.Owner.Id(), held.Shows.World.Id()));
		held = {};
		Free.push_back(layer);
	}

	int32_t RayLayers::MapOf(int32_t layer) const {
		if (layer < 0) return layer;
		const Layer &held = Layers[size_t(layer)];
		return int32_t(uint32_t(layer) | (held.Width - 1) << 9 | (held.Height - 1) << 20);
	}

	void RayLayers::Release(SDL_GPUDevice *device) {
		if (Texture != nullptr) gpu::ReleaseTexture(device, Texture);
		Texture = nullptr;
		Side = Capacity = 0;
		Layers.clear();
		Free.clear();
		Index.clear();
	}

	bool RayLayers::Refresh(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		struct Source {
			SDL_GPUTexture *Texture = nullptr;
			uint32_t Width = 1, Height = 1;
			uint64_t Revision = 0;
		};
		static const uint32_t defaultSide = uint32_t(DefaultTexture().Width);
		std::vector<Source> sources(Layers.size());
		uint32_t largest = LEAST_SIDE;
		for (size_t index = 0; index < Layers.size(); ++index) {
			if (Layers[index].Uses == 0) continue;
			const Wanted &wanted = Layers[index].Shows;
			Source &source = sources[index];
			const core::Name owner = state.TextureContentOwnerWithFallback(
				wanted.Name, wanted.Owner, wanted.World, wanted.ViewWorld
			);
			source.Texture = wanted.Name.IsValid() ? state.Textures.Peek(wanted.Name, owner) : nullptr;
			if (source.Texture != nullptr &&
				state.Textures.SizeOf(wanted.Name, source.Width, source.Height, owner)) {
				// A streamed texture's handle starts at its resident level.
				const TextureTable::StreamState stream = state.Textures.StreamingState(wanted.Name, owner);
				if (stream.Streamed) {
					source.Width = std::max(source.Width >> stream.Resident, 1u);
					source.Height = std::max(source.Height >> stream.Resident, 1u);
				}
				source.Revision = state.Textures.RevisionOf(wanted.Name, owner);
			} else {
				const bool missing = wanted.Name.IsValid() && !state.AwaitingTexture(wanted.Name, owner);
				source.Texture = missing ? state.Textures.Missing() : state.Textures.Default();
				source.Width = source.Height = missing ? MISSING_TEXTURE_SIDE : defaultSide;
			}
			largest = std::max({largest, source.Width, source.Height});
		}

		// At least two layers, so the binding is an array however little is worn.
		uint32_t capacity = std::max(Capacity, 2u);
		while (capacity < Layers.size())
			capacity *= 2;
		uint32_t side = std::min(std::bit_ceil(largest), MOST_SIDE);
		while (side > LEAST_SIDE && size_t(side) * side * 4 * capacity > MOST_LAYER_BYTES)
			side /= 2;
		bool changed = false;
		if (Texture == nullptr || side > Side || capacity > Capacity) {
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
			info.format = Format;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
			info.width = info.height = side;
			info.layer_count_or_depth = capacity;
			info.num_levels = 1;
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;
			SDL_GPUTexture *grown = gpu::CreateTexture(state.Device, &info);
			if (grown == nullptr) return false;
			if (Texture != nullptr) gpu::ReleaseTexture(state.Device, Texture);
			Texture = grown;
			Side = side;
			Capacity = capacity;
			for (Layer &layer : Layers)
				layer.Shown = nullptr;
			changed = true;
		}
		for (size_t index = 0; index < Layers.size(); ++index) {
			const Source &source = sources[index];
			Layer &layer = Layers[index];
			if (source.Texture == nullptr ||
				(layer.Shown == source.Texture && layer.Revision == source.Revision))
				continue;
			layer.Width = std::min(source.Width, Side);
			layer.Height = std::min(source.Height, Side);
			if (!state.DrawTexture(
					command, source.Texture, {Texture, Format, uint32_t(index), layer.Width, layer.Height}
				))
				continue;
			layer.Shown = source.Texture;
			layer.Revision = source.Revision;
			changed = true;
		}
		return changed;
	}

	// --- Rows -----------------------------------------------------------------

	void RayScene::Thin(const RayThinning &thinning, size_t view, const glm::vec3 &eye, float pixels) {
		Thins = true;
		if (thinning.LeastPixels != Thinning.LeastPixels || thinning.FlatPixels != Thinning.FlatPixels ||
			thinning.SlipPixels != Thinning.SlipPixels) {
			// Every band was made for the old sizes.
			for (Band &band : Bands)
				band.Near = std::numeric_limits<float>::infinity();
		}
		Thinning = thinning;
		pixels = std::max(pixels, 1.0f);
		auto held =
			std::find_if(Eyes.begin(), Eyes.end(), [&](const Eye &other) { return other.View == view; });
		if (held == Eyes.end()) held = Eyes.insert(Eyes.end(), Eye{.View = view, .Pixels = 0.0f});
		Regrades |= held->At != eye || held->Pixels != pixels;
		*held = {view, eye, pixels, Count + 1};
	}

	void RayScene::Sync(RendererAccess::Impl &state, const View &view, const GeometryBudget &budget) {
		if (Lost) return;
		ENGINE_PROFILE_CAT("ray scene sync", core::ProfileCategory::Render);
		++Count;
		if (Coarsening.Outstanding() > 0) Coarsening.Poll();
		RetireLooks();
		uint64_t revision = 0;
		const std::span<const scene::DrawInstance> rows = Points.Join(view, revision);
		if (state.ResourceEpoch != ResourceEpoch) {
			ResourceEpoch = state.ResourceEpoch;
			Read = RefreshResources(state) && Read;
		}
		size_t read = 0;
		const bool sameRows = Read && revision != 0 && revision == InstanceRevision &&
							  rows.data() == RowData &&
							  rows.size() == RowParts.size() && view.EyeRig == EyeRig &&
							  view.EyeHiddenRows.size() == HiddenRows;
		if (!sameRows) {
			ENGINE_PROFILE_CAT("ray scene rows", core::ProfileCategory::Render);
			++Done.Rows;
			InstanceRevision = revision;
			RowData = rows.data();
			EyeRig = view.EyeRig;
			HiddenRows = view.EyeHiddenRows.size();
			// What was not placed is a changed row, so it lists itself again.
			for (const uint32_t index : Unplaced)
				Parts[index].Listed = false;
			Unplaced.clear();
			MatchRows(rows);
			RowStates.resize(rows.size());
			// Finding out that a row is as it was reads all of it, so a big world's
			// are read by every thread.
			parallel::Jobs::For(
				rows.size(),
				2048,
				[&](size_t begin, size_t end) {
					for (size_t index = begin; index < end; ++index) {
						const scene::DrawInstance &row = rows[index];
						const bool own = !row.SourceWorld.IsValid() || row.SourceWorld == view.WorldName;
						const bool hidden =
							(view.EyeRig != 0 && own && row.Variant == 0 &&
							 (row.Rig == view.EyeRig || row.Source == view.EyeRig)) ||
							std::binary_search(
								view.EyeHiddenRows.begin(), view.EyeHiddenRows.end(), uint32_t(index)
							);
						Part &part = Parts[RowParts[index]];
						const bool same = part.Settled && part.Hidden == hidden && part.Made != nullptr &&
										  part.MadeRevision == part.Made->Revision &&
										  std::memcmp(&part.Row, &row, sizeof(row)) == 0;
						RowStates[index] = uint8_t(same ? ROW_SAME : hidden ? ROW_HIDDEN : ROW_CHANGED);
					}
				},
				8192
			);
			Read = true;
			Behind = Crowded = false;
			RefusedAt = 0;
			size_t renewed = 0;
			for (size_t index = 0; index < rows.size(); ++index) {
				if (RowStates[index] == ROW_SAME) continue;
				++renewed;
				Part &part = Parts[RowParts[index]];
				part.Used = true;
				part.Row = rows[index];
				part.Hidden = RowStates[index] == ROW_HIDDEN;
				PlacePart(state, view, RowParts[index], read);
			}
			ENGINE_DELTA_ROWS("render.raytrace.rows.match", rows.size(), renewed);
		} else if (Behind || (RefusedAt != 0 && Geometry.TriangleCount() < RefusedAt) ||
				   (Crowded && Geometry.InstanceCount() < MAXIMUM_SCENE_INSTANCES)) {
			// The rows are as they were, so only what waits has anything to gain.
			Behind = Crowded = false;
			RefusedAt = 0;
			const std::vector<uint32_t> waiting = std::exchange(Unplaced, {});
			for (const uint32_t index : waiting)
				Parts[index].Listed = false;
			for (const uint32_t index : waiting)
				if (!Parts[index].Settled) PlacePart(state, view, index, read);
		}
		if (Thins) {
			Regrade(state, view, read);
		}
		if (Thins || PlantEye) SyncPlants(state, view);
		if (GroundRules) SyncGround(state, view);
		MissingRows = uint32_t(std::ranges::count_if(Unplaced, [this](uint32_t index) {
			return !Parts[index].Settled;
		}));
		WearMeans(state);
		KeepInBudget();
		PoseParts(state, view, budget.RefitTriangles);
		GeometryBudget spent = budget;
		// `PoseParts` has shared this out already. A second queue would only add to the wait.
		spent.RefitTriangles = std::numeric_limits<uint64_t>::max();
		// Ground comes by the hundred pieces while somebody walks, so its share of the tree
		// over the instances is made over a few frames.
		if (Ground.Arriving()) spent.InstanceWork = std::min(spent.InstanceWork, GROUND_INSTANCE_WORK);
		Progress = Geometry.Update(spent);
		Done.Refits += Progress.MeshesRefitted;
		Done.Refitted += Progress.TrianglesRefitted;
		for (HeldLook *const look : Retired)
			if (look->Stamp == 0) look->Stamp = Geometry.AskedMoves() + 1;

		for (const Sheet &sheet : Sheets) {
			const core::Name owner = state.TextureContentOwnerWithFallback(
				sheet.Shows.Name, sheet.Shows.Owner, sheet.Shows.World, sheet.Shows.ViewWorld
			);
			const FlipbookCell cell = state.Textures.CellOf(sheet.Shows.Name, state.AnimationSeconds, owner);
			const glm::vec4 now(cell.Scale, cell.OffsetU, cell.OffsetV, Materials[sheet.Row].Cell.w);
			if (Materials[sheet.Row].Cell == now) continue;
			Materials[sheet.Row].Cell = now;
			MaterialsDirty = CutoutsDirty = true;
		}
		const bool moved = Geometry.Revision() != GeometryVersion;
		if (moved || MaterialsDirty) ++Version;
		const bool lightsChanged = GatheredLights.size() != view.Lights.size() ||
								   !std::equal(
									   view.Lights.begin(),
									   view.Lights.end(),
									   GatheredLights.begin(),
									   [](const SceneLight &a, const SceneLight &b) {
										   return a.Position == b.Position && a.Range == b.Range &&
												  a.Colour == b.Colour && a.Direction == b.Direction &&
												  a.ConeCosine == b.ConeCosine && a.Shadows == b.Shadows &&
												  a.ShadowNear == b.ShadowNear;
									   }
								   );
		if (lightsChanged) {
			GatherLamps(view);
			++Version;
		}
		if (EmittingDirty || moved || MaterialsDirty) {
			if (EmittingDirty) {
				Emitting.clear();
				for (const uint32_t index : RowParts)
					if (Parts[index].Emits) Emitting.push_back(index);
			}
			EmittingDirty = false;
			if (GatherEmitters()) ++Version;
		}
		GeometryVersion = Geometry.Revision();
	}

	void RayScene::Settle(RendererAccess::Impl &state, const View &view) {
		constexpr GeometryBudget WITHOUT_LIMIT{
			std::numeric_limits<uint64_t>::max(),
			std::numeric_limits<uint64_t>::max(),
			std::numeric_limits<uint32_t>::max(),
			std::numeric_limits<uint64_t>::max(),
			GeometryBudget{}.RebuildCost,
			std::numeric_limits<uint32_t>::max(),
		};
		// Each pass reads a bounded share of the meshes and at least one.
		do {
			Sync(state, view, WITHOUT_LIMIT);
			Coarsening.Join();
			// The ground's own work is on other threads and only looked at by `Sync`.
			if (Ground.Working()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
		} while (Placing());
	}

	void RayScene::MatchRows(std::span<const scene::DrawInstance> rows) {
		std::vector<RowKey> keys(rows.size());
		parallel::Jobs::For(
			rows.size(),
			4096,
			[&](size_t begin, size_t end) {
				for (size_t index = begin; index < end; ++index)
					keys[index] = {rows[index].Source, rows[index].Variant, rows[index].SourceWorld.Id(), 0};
			},
			8192
		);
		if (!Matcher.Match(std::move(keys))) return;
		RowParts = Matcher.Ids();
		Parts.resize(std::max(Parts.size(), Matcher.Limit()));
		Bands.resize(Parts.size());
		for (const uint32_t index : Matcher.Gone())
			DropPart(index);
	}

	void RayScene::PlacePart(RendererAccess::Impl &state, const View &view, uint32_t index, size_t &read) {
		const bool settled = SyncPart(state, view, index, read);
		Part &part = Parts[index];
		part.Settled = settled;
		if (settled || part.Listed) return;
		part.Listed = true;
		Unplaced.push_back(index);
	}

	void RayScene::DropPart(uint32_t index) {
		Part &part = Parts[index];
		Bare(part);
		if (part.Slot != NO_GEOMETRY) {
			Geometry.RemoveInstance(part.Slot);
			Named.reset();
		}
		LeftOut -= part.LeftOut ? 1 : 0;
		EmittingDirty = EmittingDirty || part.Emits;
		part = {};
		Bands[index] = {};
	}

	void RayScene::Unpose(Part &part) {
		if (part.Posed == NO_GEOMETRY) return;
		const size_t before = Geometry.TriangleCount();
		Geometry.RemoveMesh(part.Posed);
		PosedTriangles -= before - Geometry.TriangleCount();
		part.Posed = NO_GEOMETRY;
		PosedDirty = true;
	}

	void RayScene::Bare(Part &part) {
		Unpose(part);
		Wear(part.Wears, nullptr);
		Wear(part.Awaits, nullptr);
		WearLook(part, nullptr);
	}

	void RayScene::Wear(HeldMesh *&held, HeldMesh *mesh) {
		if (held == mesh) return;
		if (mesh != nullptr) ++mesh->Users;
		if (held != nullptr && --held->Users == 0) Unworn = true;
		held = mesh;
	}

	// --- What looks small ------------------------------------------------------

	bool RayScene::RefreshResources(RendererAccess::Impl &state) {
		ENGINE_PROFILE_CAT("ray scene resources", core::ProfileCategory::Render);
		bool same = true;
		for (auto &[key, source] : Sources) {
			Source now = source;
			Resolve(state, now);
			if (now.Resident == source.Resident && now.Owner == source.Owner &&
				now.MeshRevision == source.MeshRevision)
				continue;
			++now.Revision;
			source = now;
			same = false;
		}
		for (Average &average : Averages) {
			RayMaterial &material = Materials[average.Row];
			if (Averaged(state, average, material)) MaterialsDirty = true;
		}
		for (Painted &paint : Paints) {
			const uint64_t stamp = StampOf(state, paint);
			if (stamp == paint.Stamp) continue;
			paint.Stamp = stamp;
			paint.Settled = false;
			AskAgain = 0;
		}
		for (Band &band : Bands)
			if (band.Owes) {
				band.Near = std::numeric_limits<float>::infinity();
				Regrades = true;
			}
		return same;
	}

	const RayScene::Source &
	RayScene::SourceOf(RendererAccess::Impl &state, const View &view, const scene::DrawInstance &row) {
		const core::Name content = view.ContentOwnerOf(row.SourceWorld);
		const core::Name world = row.SourceWorld.IsValid() ? row.SourceWorld : view.WorldName;
		const auto [found, fresh] = Sources.try_emplace({content.Id(), world.Id(), row.Mesh.Id()});
		if (fresh) {
			found->second.Content = content;
			found->second.World = world;
			found->second.Mesh = row.Mesh;
			Resolve(state, found->second);
		}
		return found->second;
	}

	void RayScene::Resolve(RendererAccess::Impl &state, Source &source) {
		source.Owner = state.ViewMeshOwner(source.Mesh, source.Content, source.World);
		// An unnamed mesh is the default part; a named one that is not here yet is
		// absent, as it is from the picture.
		source.Resident = !source.Mesh.IsValid() || state.Meshes.Has(source.Mesh, source.Owner);
		const MeshEntry &entry = state.Meshes.Resolve(source.Mesh, source.Owner);
		source.MeshRevision = entry.Revision;
		source.Triangles = entry.Whole.IndexCount / 3;
	}

	float RayScene::ReachOf(const Band &band, float nearest) const {
		float least = std::numeric_limits<float>::infinity();
		for (const Eye &eye : Eyes)
			least =
				std::min(least, std::max(glm::distance(eye.At, band.At) - band.Radius, nearest) / eye.Pixels);
		return Eyes.empty() ? 0.0f : least;
	}

	RayScene::Grade RayScene::GradeOf(uint32_t levels, bool shines, Band &band) const {
		// So a thing at the edge of two grades does not change with every step.
		constexpr float SLACK = 1.1f;
		const float reach = ReachOf(band);
		const float size = 2.0f * band.Radius / Coarseness;
		const float across = reach > 0.0f ? size / reach : std::numeric_limits<float>::infinity();
		float above = std::numeric_limits<float>::infinity(), below = 0.0f;
		const auto reaches = [&](float least) {
			if (across >= least) {
				below = std::max(below, least);
				return true;
			}
			above = std::min(above, least);
			return false;
		};
		Grade grade;
		// The coarsest whose cells are still small enough.
		while (grade.Level + 1 < levels &&
			   !reaches(float(COARSE_CELLS[grade.Level + 1]) * Thinning.SlipPixels))
			++grade.Level;
		grade.Flat = !reaches(Thinning.FlatPixels);
		grade.LeftOut = !shines && !reaches(Thinning.LeastPixels);
		band.Near = std::isfinite(above) ? size / (above * SLACK) : 0.0f;
		band.Far = below > 0.0f ? size * SLACK / below : std::numeric_limits<float>::infinity();
		return grade;
	}

	void RayScene::Regrade(RendererAccess::Impl &state, const View &view, size_t &read) {
		ENGINE_PROFILE_CAT("ray scene grades", core::ProfileCategory::Render);
		// Parts looked at again in one `Sync`, which is about a millisecond.
		constexpr size_t MOST = 2048;
		const size_t eyes = Eyes.size();
		std::erase_if(Eyes, [this](const Eye &eye) { return eye.LastSeen + 16 < Count; });
		if (!Regrades && eyes == Eyes.size()) return;
		Regrades = Regrading = false;
		size_t done = 0;
		const size_t count = Bands.size();
		RegradeFrom = count > 0 ? RegradeFrom % count : 0;
		for (size_t step = 0; step < count; ++step) {
			const size_t index = RegradeFrom + step < count ? RegradeFrom + step : RegradeFrom + step - count;
			const Band &band = Bands[index];
			const float reach = ReachOf(band);
			if ((reach >= band.Near && reach < band.Far) || !Parts[index].Used) continue;
			if (done++ == MOST) {
				RegradeFrom = index;
				Regrades = Regrading = true;
				break;
			}
			PlacePart(state, view, uint32_t(index), read);
		}
		ENGINE_DELTA_ROWS("render.raytrace.parts.grade", count, done);
	}

	void RayScene::KeepInBudget() {
		// The ground has a budget of its own.
		const auto held = [this] { return Geometry.TriangleCount() - Ground.HeldTriangles(); };
		const size_t most = Thins ? Thinning.MostTriangles : 0;
		// A thinned scene keeps what it may soon want again while there is room.
		if (Unworn && held() > most - most / 4) {
			Unworn = false;
			std::erase_if(Meshes, [this](const auto &mesh) {
				if (mesh.second.Users > 0 || mesh.second.Pointless) return false;
				Geometry.RemoveMesh(mesh.second.Slot);
				return true;
			});
		}
		// Long enough for the last change to have come about.
		constexpr uint32_t WAIT = 30, LONGEST_WAIT = 3600;
		if (!Thins || Regrading || Behind || Progress.PendingMeshes > 0 || Count < CoarsenedAt + WAIT) return;
		constexpr float STEP = 1.25f, MOST_COARSE = 64.0f;
		const float before = Coarseness;
		// Taking things for smaller does nothing for the skinned ones, so a crowd of them
		// takes no more than half of what the rest may have.
		const size_t still = held() - PosedTriangles;
		const size_t room = most - std::min(PosedTriangles, most / 2);
		if (still > room) {
			// One step finer was too much, and will be again until something changes.
			RefineWait = Refined ? std::min(RefineWait * 2, LONGEST_WAIT) : RefineWait;
			Refined = false;
			Coarseness = std::min(Coarseness * STEP, MOST_COARSE);
		} else {
			RefineWait = Refined ? WAIT : RefineWait;
			Refined = false;
			if (still < room / 2 && Count >= CoarsenedAt + RefineWait) {
				Coarseness = std::max(Coarseness / STEP, 1.0f);
				Refined = Coarseness != before;
			}
		}
		if (Coarseness == before) return;
		CoarsenedAt = Count;
		Regrades = true;
		for (Band &band : Bands)
			band.Near = std::numeric_limits<float>::infinity();
	}

	RayScene::HeldMesh *RayScene::HoldMesh(
		RendererAccess::Impl &state,
		const MeshEntry &entry,
		const Source &source,
		uint32_t level,
		size_t &read
	) {
		HeldMesh &held = Meshes[{uint64_t(source.Owner.Id()) << 32 | source.Mesh.Id(), level}];
		if (held.Revision == entry.Revision) {
			if (held.Pointless) return HoldMesh(state, entry, source, level - 1, read);
			// One the scene had no room for is tried again once it holds less.
			if (held.Slot != NO_GEOMETRY ||
				(held.RefusedAt != 0 && Geometry.TriangleCount() >= held.RefusedAt))
				return &held;
		}
		const size_t triangles = source.Triangles;
		GeometryMesh shape;
		if (held.Making && held.MakingOf == entry.Revision) {
			held.Late = !held.Making->Ready();
			if (held.Late) return &held;
			shape = held.Making->Take();
			held.Making.reset();
			held.Pointless = shape.Indices.empty() || shape.Indices.size() / 3 > triangles * 2 / 3;
		} else {
			held.Late = read > 0 && read + triangles > MOST_READ_TRIANGLES;
			if (held.Late || !ReadMesh(state.Meshes, entry, shape)) return &held;
			read += std::max<size_t>(triangles, 1);
			held.Pointless = false;
			if (level > 0) {
				// Making a mesh coarser takes far longer than reading it.
				held.MakingOf = entry.Revision;
				held.Making = Coarsening.Start(
					"ray scene coarsen", [shape = std::move(shape), cells = COARSE_CELLS[level]]() mutable {
						CoarsenMesh(shape, cells);
						return std::move(shape);
					}
				);
				held.Late = true;
				return &held;
			}
		}
		held.Revision = entry.Revision;
		if (held.Pointless) return HoldMesh(state, entry, source, level - 1, read);
		if (held.Slot == NO_GEOMETRY)
			held.Slot = Geometry.AddMesh(std::move(shape));
		else
			Geometry.ReplaceMesh(held.Slot, std::move(shape));
		held.RefusedAt = held.Slot == NO_GEOMETRY ? std::max<size_t>(Geometry.TriangleCount(), 1) : 0;
		return &held;
	}

	bool RayScene::SyncPart(RendererAccess::Impl &state, const View &view, uint32_t index, size_t &read) {
		// Fewer triangles are not worth making fewer still.
		constexpr uint32_t WORTH_COARSENING = 64;
		Part &part = Parts[index];
		Band &band = Bands[index];
		const scene::DrawInstance &row = part.Row;
		const Source &source = SourceOf(state, view, row);
		const bool remade = part.Made != &source;
		part.Made = &source;
		part.MadeRevision = source.Revision;
		const MeshEntry &entry = state.Meshes.Resolve(source.Mesh, source.Owner);
		const bool shines = row.EmissiveStrength > 0.0f && Luminance(Unit(row.EmissiveTint)) > 0.0f;
		Grade grade;
		if (Thins) {
			band.At = {row.Frame.Position.X, row.Frame.Position.Y, row.Frame.Position.Z};
			band.Radius = glm::length(glm::vec3(row.HalfExtent.X, row.HalfExtent.Y, row.HalfExtent.Z));
			// A pose has a corner for each of the mesh's own.
			const bool whole =
				source.Triangles <= WORTH_COARSENING || (row.SkinCount > 0 && entry.JointCount > 0);
			grade = GradeOf(whole ? 1 : uint32_t(COARSE_CELLS.size()), shines, band);
		}
		band.Owes = false;
		LeftOut += (grade.LeftOut ? 1 : 0) - (part.LeftOut ? 1 : 0);
		part.LeftOut = grade.LeftOut;
		if (part.Emits != (shines && source.Resident)) {
			part.Emits = shines && source.Resident;
			EmittingDirty = true;
		}

		// A thing that is left out keeps its place in the tree, so that it can come back
		// without a new one, unless there are more things than places.
		if (grade.LeftOut && RowParts.size() > MAXIMUM_SCENE_INSTANCES) {
			Bare(part);
			if (part.Slot != NO_GEOMETRY) Geometry.RemoveInstance(part.Slot);
			part.Slot = NO_GEOMETRY;
			Named.reset();
			return source.Resident;
		}

		HeldMesh *held = nullptr;
		bool settled = source.Resident;
		if (source.Resident) {
			held = HoldMesh(state, entry, source, grade.Level, read);
			const auto ready = [this](const HeldMesh *mesh) {
				return mesh != nullptr && mesh->Slot != NO_GEOMETRY && Geometry.MeshReady(mesh->Slot);
			};
			// A coarser or finer one of the same mesh stays on show until the new one
			// is built.
			if (Thins && !remade && held != part.Wears && !ready(held) && ready(part.Wears)) {
				Wear(part.Awaits, held);
				if (held->RefusedAt == 0) {
					band.Near = std::numeric_limits<float>::infinity();
					Regrades = Regrading = true;
				}
				held = part.Wears;
			} else {
				Wear(part.Awaits, nullptr);
				if (held->Late) {
					settled = false;
					Behind = true;
				}
				if (held->RefusedAt != 0)
					RefusedAt = RefusedAt == 0 ? held->RefusedAt : std::min(RefusedAt, held->RefusedAt);
			}
		}
		Wear(part.Wears, held);

		// A skinned row deforms a copy of its mesh; the copy starts over when the
		// mesh does. One that is left out needs none.
		const bool skinned = held != nullptr && held->Slot != NO_GEOMETRY && row.SkinCount > 0 &&
							 entry.JointCount > 0 && !entry.Packed && !grade.LeftOut;
		if (part.Posed != NO_GEOMETRY &&
			(!skinned || part.PosedFrom != held->Slot || part.PosedRevision != held->Revision))
			Unpose(part);
		if (skinned && part.Posed == NO_GEOMETRY) {
			const size_t before = Geometry.TriangleCount();
			part.Posed = Geometry.AddDeforming(held->Slot);
			PosedDirty = true;
			PosedTriangles += Geometry.TriangleCount() - before;
			part.PosedFrom = held->Slot;
			part.PosedRevision = held->Revision;
			part.PosedWith.clear();
			part.LastPosed = part.PoseDue = 0;
		}

		HeldLook *look = grade.Flat ? LookFor(state, view, row, entry, true) : nullptr;
		band.Owes = grade.Flat && look == nullptr;
		if (look == nullptr) look = LookFor(state, view, row, entry, false);
		WearLook(part, look);

		GeometryInstance placed;
		if (held != nullptr) placed.Mesh = part.Posed != NO_GEOMETRY ? part.Posed : held->Slot;
		placed.Frame = row.Frame;
		// As `ToGpu` stretches a mesh's own box over the part's.
		const auto stretch = [](float half, float extent) {
			const float scale = extent > 1e-6f ? half / extent : half * 2.0f;
			// A part squashed flat is still there, and its transform must invert.
			return std::abs(scale) < 1e-6f ? 1e-6f : scale;
		};
		placed.Scale = {
			stretch(row.HalfExtent.X, entry.Extent.X),
			stretch(row.HalfExtent.Y, entry.Extent.Y),
			stretch(row.HalfExtent.Z, entry.Extent.Z),
		};
		part.Scale = placed.Scale;
		placed.Centre = {entry.Centre.X, entry.Centre.Y, entry.Centre.Z};
		placed.FirstMaterial = look->First;

		const float opacity = 1.0f - row.Transparency;
		const bool cutout = row.Alpha == scene::AlphaMode::Transparency && opacity >= 0.98f;
		uint32_t mask = ray_mask::BOUNCE;
		if (!part.Hidden) mask |= ray_mask::CAMERA | (row.CastShadow ? ray_mask::SHADOW : 0);
		if ((!cutout && opacity < 0.999f) || row.TransmissionFactor > 0.0f) mask <<= 3;
		placed.Mask = opacity <= 0.0f || grade.LeftOut ? 0 : mask;

		if (part.Slot == NO_GEOMETRY) {
			part.Slot = Geometry.AddInstance(placed);
			if (part.Slot == NO_GEOMETRY) {
				Crowded = true;
				return false;
			}
		} else {
			Geometry.SetInstance(part.Slot, placed);
		}
		Named.reset();
		return settled && placed.Mesh != NO_GEOMETRY;
	}

	void RayScene::PoseParts(RendererAccess::Impl &state, const View &view, uint64_t budget) {
		if (std::exchange(PosedDirty, false)) {
			PosedParts.clear();
			for (const uint32_t index : RowParts)
				if (Parts[index].Posed != NO_GEOMETRY) PosedParts.push_back(index);
		}
		PoseWaits.resize(PosedParts.size());
		if (PosedParts.empty()) {
			Turns.Take({}, Count, budget);
			return;
		}
		ENGINE_PROFILE_CAT("ray scene poses", core::ProfileCategory::Render);
		const auto jointsOf = [&](const Part &part) {
			return size_t(part.Row.SkinFirst) + part.Row.SkinCount > view.JointFrames.size()
					   ? std::span<const core::CFrame>{}
					   : view.JointFrames.subspan(part.Row.SkinFirst, part.Row.SkinCount);
		};
		const auto entryOf = [&](const Part &part) -> const MeshEntry & {
			return state.Meshes.Resolve(part.Made->Mesh, part.Made->Owner);
		};
		for (const uint32_t index : PosedParts) {
			HeldMesh &worn = *Parts[index].Wears;
			if (worn.ReachesOf == worn.Revision) continue;
			worn.Reaches = ReachOfJoints(state.Meshes.HostVerticesOf(entryOf(Parts[index])));
			worn.ReachesOf = worn.Revision;
		}
		// Without an eye any change counts, and without a budget nothing is put off.
		const bool exact = Eyes.empty() || budget == std::numeric_limits<uint64_t>::max();
		parallel::Jobs::For(
			PosedParts.size(),
			32,
			[&](size_t begin, size_t end) {
				// No eye shows what is nearer to it than this.
				constexpr float NEAREST = 0.1f;
				for (size_t index = begin; index < end; ++index) {
					const Part &part = Parts[PosedParts[index]];
					PoseWait &wait = PoseWaits[index];
					wait = {0.0f, 0.0f, part.Made->Triangles, part.LastPosed, part.PoseDue};
					const auto joints = jointsOf(part);
					if (joints.empty() ||
						(joints.size() == part.PosedWith.size() &&
						 std::memcmp(joints.data(), part.PosedWith.data(), joints.size_bytes()) == 0))
						continue;
					if (exact) {
						wait.Pixels = std::numeric_limits<float>::infinity();
						continue;
					}
					const Band &band = Bands[PosedParts[index]];
					wait.Nearness = 1.0f / ReachOf(band, NEAREST);
					if (part.LastPosed == 0)
						// It stands as it was modelled, which may be wrong by all of it.
						wait.Pixels = std::max(band.Radius * wait.Nearness, pose_error::SEEN * 2.0f);
					else {
						const glm::vec3 scale = glm::abs(part.Scale);
						wait.Pixels = PoseShift(part.Wears->Reaches, part.PosedWith, joints) *
									  std::max({scale.x, scale.y, scale.z}) * wait.Nearness;
					}
				}
			},
			128
		);
		const std::span<const uint32_t> taken = Turns.Take(PoseWaits, Count, budget);
		for (size_t index = 0; index < PosedParts.size(); ++index)
			Parts[PosedParts[index]].PoseDue = PoseWaits[index].Due;
		ENGINE_DELTA_ROWS("render.raytrace.poses.skin", PosedParts.size(), taken.size());
		struct Pose {
			uint32_t Part;
			std::span<const assets::MeshVertex> Vertices;
			std::vector<glm::vec3> Positions, Normals;
		};
		std::vector<Pose> poses;
		poses.reserve(taken.size());
		uint64_t spent = 0;
		for (const uint32_t index : taken) {
			const uint32_t part = PosedParts[index];
			poses.push_back({part, state.Meshes.HostVerticesOf(entryOf(Parts[part])), {}, {}});
			spent += PoseWaits[index].Triangles;
		}
		parallel::Jobs::For(
			poses.size(),
			1,
			[&](size_t begin, size_t end) {
				for (Pose &pose : std::span(poses).subspan(begin, end - begin))
					SkinMesh(pose.Vertices, jointsOf(Parts[pose.Part]), pose.Positions, pose.Normals);
			},
			// Fewer are done before another thread has woken.
			spent < 2048 ? std::numeric_limits<size_t>::max() : 2
		);
		for (Pose &pose : poses) {
			Part &part = Parts[pose.Part];
			Geometry.Pose(part.Posed, std::move(pose.Positions), std::move(pose.Normals));
			const auto joints = jointsOf(part);
			part.PosedWith.assign(joints.begin(), joints.end());
			part.LastPosed = Count;
			part.PoseDue = 0;
		}
		Done.Poses += poses.size();
	}

	std::shared_ptr<const std::vector<RayScene::Identity>> RayScene::Identities() {
		if (Named == nullptr) {
			auto named = std::make_shared<std::vector<Identity>>(Geometry.Instances().size());
			for (const uint32_t index : RowParts) {
				const Part &part = Parts[index];
				if (part.Slot == NO_GEOMETRY) continue;
				(*named)[part.Slot] = {
					part.Row.Source,
					part.Row.Variant,
					part.Row.SourceWorld,
					part.Row.Mesh,
					part.Look != nullptr ? part.Look->First : 0
				};
			}
			Named = std::move(named);
		}
		return Named;
	}

	void RayScene::ReadCutouts(RendererAccess::Impl &state) {
		if (!CutoutsDirty) return;
		CutoutsDirty = false;
		for (const Sheet &sheet : Sheets) {
			const RayMaterial &material = Materials[sheet.Row];
			if ((material.Flags & ray_material::CUTOUT) == 0) continue;
			const core::Name owner = state.TextureContentOwnerWithFallback(
				sheet.Shows.Name, sheet.Shows.Owner, sheet.Shows.World, sheet.Shows.ViewWorld
			);
			assets::TextureData pixels;
			GeometryCutout cutout;
			const TextureCopyStatus status =
				state.Textures.Copy(sheet.Shows.Name, pixels, size_t(64) << 20, owner);
			if (status == TextureCopyStatus::Copied &&
				(pixels.Format == assets::TextureFormat::RGBA8 ||
				 pixels.Format == assets::TextureFormat::RGBA8_LINEAR) &&
				pixels.Pixels.size() >= size_t(pixels.Width) * pixels.Height * 4) {
				auto mask = std::make_shared<AlphaMask>();
				mask->Width = pixels.Width;
				mask->Height = pixels.Height;
				mask->Alpha.resize(size_t(pixels.Width) * pixels.Height);
				for (size_t texel = 0; texel < mask->Alpha.size(); ++texel)
					mask->Alpha[texel] = std::to_integer<uint8_t>(pixels.Pixels[texel * 4 + 3]);
				cutout.Mask = std::move(mask);
				cutout.Cutoff = material.Cutoff;
				cutout.Scale = material.Base.a;
				cutout.Cell = glm::vec3(material.Cell);
				cutout.Pixelated = (material.Flags & ray_material::PIXELATED) != 0;
			} else if (status == TextureCopyStatus::Missing) {
				// Still on its way.
				CutoutsDirty = true;
			}
			Geometry.SetCutout(sheet.Row, std::move(cutout));
		}
	}

	// --- Materials ------------------------------------------------------------

	void RayScene::WearLook(Part &part, HeldLook *look) {
		if (part.Look == look) return;
		if (look != nullptr) ++look->Users;
		if (part.Look != nullptr && --part.Look->Users == 0) {
			// Its rows stay until the parts that wore it have moved off them, by the
			// count the end of this `Sync` writes.
			part.Look->Stamp = 0;
			if (!part.Look->Retires) Retired.emplace_back(part.Look);
			part.Look->Retires = true;
		}
		part.Look = look;
	}

	void RayScene::RetireLooks() {
		bool freed = false;
		std::erase_if(Retired, [&](HeldLook *look) {
			if (look->Users > 0) {
				look->Retires = false;
				return true;
			}
			if (look->Stamp > Geometry.MadeMoves() + 1) return false;
			const auto mine = [look](const auto &entry) {
				return entry.Row >= look->First && entry.Row < look->First + look->Count;
			};
			std::erase_if(Sheets, mine);
			std::erase_if(Averages, mine);
			std::erase_if(Lacks, mine);
			std::erase_if(Paints, [look](const Painted &paint) { return paint.Look == look; });
			for (uint32_t row = look->First; row < look->First + look->Count; ++row) {
				Geometry.SetCutout(row, {});
				Materials[row] = {};
			}
			for (const int32_t layer : look->ColourLayers)
				Colours.Drop(layer);
			for (const int32_t layer : look->DataLayers)
				Data.Drop(layer);
			MaterialRanges.Release(look->First, look->Count);
			Looks.erase(look->Key);
			return freed = true;
		});
		// Layers came free, so what went without a texture may have it.
		if (!freed) return;
		std::erase_if(Lacks, [&](const Lack &lack) {
			const int32_t layer = Colours.LayerOf(lack.Shows);
			if (layer < 0) return false;
			lack.Look->ColourLayers.push_back(layer);
			Materials[lack.Row].Colour = layer;
			Materials[lack.Row].Base = lack.Base;
			return MaterialsDirty = CutoutsDirty = true;
		});
	}

	// The average of an image where rays read it, or white for a name that is not
	// one. Nothing for one whose pixels the host has not kept.
	std::optional<glm::vec4>
	RayScene::MeanOf(RendererAccess::Impl &state, const RayLayers::Wanted &wanted) const {
		return state.Textures.MeanOf(
			wanted.Name,
			state.TextureContentOwnerWithFallback(wanted.Name, wanted.Owner, wanted.World, wanted.ViewWorld)
		);
	}

	bool RayScene::Averaged(RendererAccess::Impl &state, Average &average, RayMaterial &material) {
		const RayLayers::Wanted &shows = average.Shows;
		const core::Name owner =
			state.TextureContentOwnerWithFallback(shows.Name, shows.Owner, shows.World, shows.ViewWorld);
		// Asked first: a mean reads thousands of texels, and nearly every change to the
		// tables is to some other image.
		const uint64_t revision = state.Textures.RevisionOf(shows.Name, owner);
		if (revision == average.Revision) return false;
		++Done.Means;
		const std::optional<glm::vec4> mean = state.Textures.MeanOf(shows.Name, owner);
		if (!mean) return false;
		average.Revision = revision;
		// As `path-common.glsl` reads a roughness with no image: a step of 255 below -1.
		const auto level = [](float value) {
			return -2 - int32_t(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
		};
		switch (average.Map) {
		case RayMap::Colour:
			material.Base = average.Base * *mean;
			break;
		case RayMap::Roughness:
			material.Roughness = level(mean->r);
			break;
		case RayMap::Metalness:
			material.Metalness = level(mean->r);
			break;
		case RayMap::Emissive:
			material.Emission = glm::vec3(average.Base) * glm::vec3(*mean);
			break;
		case RayMap::Within:
			material.FirstTile = glm::packUnorm4x8(glm::vec4(glm::sqrt(glm::vec3(*mean)), mean->a));
			break;
		case RayMap::Packed:
			if (average.RoughnessChannel < 4)
				material.Roughness = level((*mean)[int(average.RoughnessChannel)]);
			if (average.MetalnessChannel < 4)
				material.Metalness = level((*mean)[int(average.MetalnessChannel)]);
			break;
		default:
			break;
		}
		return true;
	}

	RayScene::HeldLook *RayScene::LookFor(
		RendererAccess::Impl &state,
		const View &view,
		const scene::DrawInstance &row,
		const MeshEntry &mesh,
		bool flat
	) {
		const core::Name owner = view.ContentOwnerOf(row.SourceWorld);
		const core::Name world = row.SourceWorld.IsValid() ? row.SourceWorld : view.WorldName;
		const bool mirror = row.Surface >= 0;
		float mirrorShare = 1.0f;
		for (const SurfaceView &surface : view.Surfaces)
			if (mirror && surface.Index == row.Surface) mirrorShare = surface.ImageOpacity;

		// Everything a look depends on, byte for byte.
		std::string key;
		const uint32_t names[] = {
			row.Texture.Id(),
			row.NormalMap.Id(),
			row.RoughnessMap.Id(),
			row.MetalnessMap.Id(),
			row.EmissiveMap.Id(),
			row.PackedPbrMap.Id(),
			owner.Id(),
			world.Id(),
			row.Mesh.Id(),
		};
		Append(key, names);
		Append(key, mesh.Revision);
		Append(key, row.Tint);
		Append(key, row.SurfaceColour);
		Append(key, row.EmissiveTint);
		const float values[] = {
			row.EmissiveStrength,
			row.Transparency,
			row.AlphaCutoff,
			row.SpecularFactor,
			row.TransmissionFactor,
			row.IndexOfRefraction,
			row.Thickness,
			mirrorShare
		};
		Append(key, values);
		const uint8_t kinds[] = {
			row.RoughnessChannel,
			row.MetalnessChannel,
			uint8_t(row.Alpha),
			uint8_t(row.Resample),
			uint8_t(mirror)
		};
		Append(key, kinds);
		// A cutout keeps the image its holes come from.
		const float opacity = std::clamp(1.0f - row.Transparency, 0.0f, 1.0f);
		const bool cutout = row.Alpha == scene::AlphaMode::Transparency && opacity >= 0.98f;
		// Glass with a thickness is one body, and without one a sheet that bends nothing.
		const bool solid = row.TransmissionFactor > 0.0f && row.Thickness > 0.0f && !cutout && !mirror;
		// Nor does a whole program have a colour to find, so its part stays as it is.
		const core::Name shaderOwner = state.ShaderOwnerOf(view, row.SourceWorld);
		const auto variant =
			state.ShaderVariants.find(RendererAccess::Impl::ShaderVariantKey(row.Shader, shaderOwner));
		const bool painted = row.Shader.IsValid() && !cutout &&
							 (variant == state.ShaderVariants.end() || !variant->second.DrawnAhead());
		Painted paint;
		if (painted) {
			const uint32_t shaded[] = {row.Shader.Id(), row.MaterialTexture0.Id(), row.MaterialTexture1.Id()};
			Append(key, shaded);
			paint.Kind = HashBytes(key.data(), key.size());
			Append(key, row.MaterialParameters);
			Append(key, row.MaterialParameterMask);
			paint.Key = HashBytes(key.data(), key.size());
		}
		Append(key, flat);
		if (const auto found = Looks.find(key); found != Looks.end()) return &found->second;

		const core::Name shared[] = {
			row.Texture, row.NormalMap, row.RoughnessMap, row.MetalnessMap, row.EmissiveMap, row.PackedPbrMap
		};
		const uint32_t runs = std::max<uint32_t>(uint32_t(mesh.Runs.size()), 1);
		const auto colourOf = [&](uint32_t run) {
			return row.Texture.IsValid()		? row.Texture
				   : run < mesh.Textures.size() ? mesh.Textures[run]
												: core::Name{};
		};
		if (flat) {
			// A cutout needs its holes, a set of tiles has no one average, and an image
			// that is not here has none yet.
			const auto has = [&](core::Name name) {
				return !name.IsValid() || (!scene::IsTileSet(name.Text()) &&
										   MeanOf(state, {name, owner, world, view.WorldName}));
			};
			if (cutout || mirror) return nullptr;
			for (const core::Name &name : shared)
				if (&name != &shared[1] && !(painted && &name == &shared[0]) && !has(name)) return nullptr;
			for (uint32_t run = 0; run < runs && !painted; ++run)
				if (!has(colourOf(run))) return nullptr;
		}

		HeldLook look;
		std::vector<RayMaterial> made(runs);
		std::vector<Average> averages;
		std::vector<Lack> lacks;
		MaterialsDirty = CutoutsDirty = true;
		for (uint32_t run = 0; run < runs; ++run) {
			const core::Name colour = colourOf(run);
			RayMaterial material;
			material.Tint = Unit(row.Tint);
			material.Flags =
				uint32_t(row.Alpha) | (mirror ? ray_material::MIRROR : 0) |
				(cutout ? ray_material::CUTOUT : 0) |
				(row.Resample == scene::SurfaceResampleMode::Pixelated ? ray_material::PIXELATED : 0) |
				(solid ? ray_material::SOLID : 0);
			material.Surface = Unit(row.SurfaceColour);
			material.Opacity = opacity;
			material.Emission = Unit(row.EmissiveTint) * std::clamp(row.EmissiveStrength, 0.0f, 16.0f);
			material.Cutoff = cutout ? row.AlphaCutoff : std::clamp(row.IndexOfRefraction, 1.0f, 3.0f);
			material.Cell.w = solid ? row.Thickness : std::clamp(mirrorShare, 0.0f, 1.0f);
			if (run < mesh.Textures.size())
				material.Base = {
					mesh.Colours[run][0], mesh.Colours[run][1], mesh.Colours[run][2], mesh.Colours[run][3]
				};
			material.RoughnessChannel = row.RoughnessChannel;
			material.MetalnessChannel = row.MetalnessChannel;
			material.Specular = std::clamp(row.SpecularFactor, 0.0f, 1.0f);
			material.Transmission = std::clamp(row.TransmissionFactor, 0.0f, 1.0f);

			std::array<core::Name, std::size(shared)> maps;
			std::copy(std::begin(shared), std::end(shared), maps.begin());
			maps[0] = colour;
			if (flat) {
				for (size_t map = 0; map < maps.size(); ++map) {
					if (map == size_t(RayMap::Normal) || (map > 0 && !maps[map].IsValid()) ||
						(map == 0 && painted))
						continue;
					Average average{run, RayMap(map), {maps[map], owner, world, view.WorldName}};
					average.Base =
						RayMap(map) == RayMap::Emissive ? glm::vec4(material.Emission, 0.0f) : material.Base;
					average.RoughnessChannel = row.RoughnessChannel;
					average.MetalnessChannel = row.MetalnessChannel;
					Averaged(state, average, material);
					averages.push_back(average);
				}
				material.RoughnessChannel = material.MetalnessChannel = 255;
				made[run] = material;
				continue;
			}
			// The maps of one tile, or of the only one.
			const auto fill = [&](RayMaterial &out, uint32_t outRow, uint16_t tile) {
				int32_t *const layers[] = {
					&out.Colour, &out.Normal, &out.Roughness, &out.Metalness, &out.EmissiveMap, &out.Packed
				};
				for (size_t map = 0; map < maps.size(); ++map) {
					if (map == 0 && painted) continue;
					core::Name name = maps[map];
					if (name.IsValid() && scene::IsTileSet(name.Text())) {
						const std::vector<scene::UdimTile> &tiles = state.TileSetOf(name);
						const auto held = std::find_if(tiles.begin(), tiles.end(), [&](const auto &entry) {
							return entry.Tile == tile;
						});
						name = held != tiles.end() ? held->Texture : core::Name{};
					}
					// Only the colour has a default sheet; any other map is simply not there.
					if (map != 0 && !name.IsValid()) continue;
					const bool colours = map == size_t(RayMap::Colour) || map == size_t(RayMap::Emissive);
					const RayLayers::Wanted wanted{name, owner, world, view.WorldName};
					const int32_t layer = (colours ? Colours : Data).LayerOf(wanted);
					*layers[map] = layer;
					if (layer >= 0) {
						(colours ? look.ColourLayers : look.DataLayers).push_back(layer);
					} else if (map == 0) {
						// No room: its average until there is.
						lacks.push_back({outRow, nullptr, wanted, out.Base});
						if (const auto mean = MeanOf(state, wanted)) out.Base *= *mean;
					}
				}
			};
			uint32_t tileRows = 0;
			for (const core::Name &name : maps)
				if (name.IsValid() && scene::IsTileSet(name.Text()))
					for (const scene::UdimTile &tile : state.TileSetOf(name))
						tileRows =
							std::max(tileRows, uint32_t(tile.Tile - scene::UDIM_FIRST_TILE) / 10u + 1u);
			const RayMaterial plain = material;
			fill(material, run, scene::UDIM_FIRST_TILE);
			if (solid && !painted && tileRows == 0) {
				Average average{run, RayMap::Within, {colour, owner, world, view.WorldName}};
				Averaged(state, average, material);
				averages.push_back(average);
			}
			if (tileRows > 0) {
				material.TileRows = tileRows;
				material.FirstTile = uint32_t(made.size());
				for (uint32_t tile = 0; tile < tileRows * 10; ++tile) {
					RayMaterial tiled = plain;
					fill(tiled, uint32_t(made.size()), uint16_t(scene::UDIM_FIRST_TILE + tile));
					made.push_back(tiled);
				}
			}
			made[run] = material;
		}

		look.Key = key;
		look.Count = uint32_t(made.size());
		look.First = MaterialRanges.Claim(look.Count);
		if (Materials.size() < MaterialRanges.End()) Materials.resize(MaterialRanges.End());
		for (uint32_t index = 0; index < look.Count; ++index) {
			if (made[index].TileRows > 0) made[index].FirstTile += look.First;
			Materials[look.First + index] = made[index];
		}
		if (!flat)
			for (uint32_t run = 0; run < runs; ++run)
				if (!painted && colourOf(run).IsValid() && made[run].TileRows == 0)
					Sheets.push_back({look.First + run, {colourOf(run), owner, world, view.WorldName}});
		HeldLook &held = Looks.emplace(std::move(key), std::move(look)).first->second;
		for (Average &average : averages) {
			average.Row += held.First;
			Averages.push_back(average);
		}
		for (Lack &lack : lacks) {
			lack.Row += held.First;
			lack.Look = &held;
			Lacks.push_back(lack);
		}
		if (painted) {
			paint.Look = &held;
			paint.Shader = row.Shader;
			paint.ShaderOwner = shaderOwner;
			paint.Owner = owner;
			paint.World = world;
			paint.ViewWorld = view.WorldName;
			paint.Reads = {row.Texture, row.MaterialTexture0, row.MaterialTexture1};
			paint.Stamp = StampOf(state, paint);
			// Values that move every frame are never averaged in time, so the last
			// colour of the kind stands in.
			if (const auto like = RaysOf(state).Means.Like(paint.Kind)) {
				Paint(held, *like);
				Restless &kind = Changing[paint.Kind];
				if (kind.Changed != Count) {
					kind.InARow = kind.Changed + MEANS_REST > Count ? kind.InARow + 1 : 1;
					kind.Changed = Count;
				}
			} else {
				// White would throw far more light than nearly any surface does, and
				// what gathers rays over many frames is slow to forget it.
				paint.Guessed = true;
				Shade(held, GUESSED_SHARE);
			}
			Paints.push_back(paint);
			AskAgain = 0;
		}
		return &held;
	}

	// --- Surface shaders ------------------------------------------------------

	uint64_t RayScene::StampOf(RendererAccess::Impl &state, const Painted &paint) {
		using Impl = RendererAccess::Impl;
		const auto variant =
			state.ShaderVariants.find(Impl::ShaderVariantKey(paint.Shader, paint.ShaderOwner));
		if (variant == state.ShaderVariants.end()) return 0;
		uint64_t stamp = HashBytes(&variant->second.CodeHash, sizeof(variant->second.CodeHash));
		bool here = true;
		const auto read = [&](const core::Name &name) {
			const core::Name owner =
				state.TextureContentOwnerWithFallback(name, paint.Owner, paint.World, paint.ViewWorld);
			here =
				here && (state.Textures.Peek(name, owner) != nullptr || !state.AwaitingTexture(name, owner));
			stamp = scene::MixSignature(stamp, state.Textures.RevisionOf(name, owner));
		};
		for (const core::Name &name : paint.Reads) {
			if (!name.IsValid()) continue;
			if (scene::IsLayerSet(name.Text())) {
				for (const core::Name &layer : scene::ExpandLayerSet(name.Text()))
					read(layer);
			} else if (scene::IsTileSet(name.Text())) {
				for (const scene::UdimTile &tile : state.TileSetOf(name))
					read(tile.Texture);
			} else {
				read(name);
			}
		}
		return here ? stamp | 1 : 0;
	}

	void RayScene::Paint(HeldLook &look, const glm::vec3 &colour) {
		for (uint32_t row = look.First; row < look.First + look.Count; ++row) {
			RayMaterial &material = Materials[row];
			// The shader was given the tint and has used it as it likes.
			material.Tint = material.Surface = glm::vec3(1.0f);
			material.Base = glm::vec4(colour, 1.0f);
		}
		MaterialsDirty = true;
	}

	void RayScene::Shade(HeldLook &look, float by) {
		for (uint32_t row = look.First; row < look.First + look.Count; ++row)
			Materials[row].Base = glm::vec4(glm::vec3(Materials[row].Base) * by, Materials[row].Base.a);
		MaterialsDirty = true;
	}

	void RayScene::WearMeans(RendererAccess::Impl &state) {
		AwaitsMeans = false;
		for (Painted &paint : Paints) {
			if (paint.Settled || paint.Stamp == 0) continue;
			const SurfaceMeans::Answer *const answer = RaysOf(state).Means.Find(paint.Asks());
			paint.Settled = answer != nullptr;
			AwaitsMeans = AwaitsMeans || (answer == nullptr && Count >= AskAgain);
			if (answer == nullptr) continue;
			const bool guessed = std::exchange(paint.Guessed, false);
			if (answer->Colour)
				Paint(*paint.Look, *answer->Colour);
			else if (guessed)
				Shade(*paint.Look, 1.0f / GUESSED_SHARE);
		}
	}

	bool RayScene::Rests(uint64_t kind) const {
		// A value set now and then is asked for at once.
		constexpr uint64_t KEEPS_CHANGING = 3;
		const auto found = Changing.find(kind);
		return found != Changing.end() && found->second.InARow >= KEEPS_CHANGING &&
			   found->second.Changed + MEANS_REST > Count && found->second.Asked + MEANS_REST > Count;
	}

	void RayScene::AskMeans(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		SurfaceMeans &means = RaysOf(state).Means;
		means.Collect(state);
		if (!AwaitsMeans || !means.Free()) return;
		std::erase_if(Changing, [&](const auto &entry) {
			return entry.second.Changed + MEANS_REST <= Count;
		});
		// Neither what `Collect` just brought, nor a kind that keeps changing: its part
		// would be drawn from six sides with every frame, for a value it no longer has.
		std::unordered_map<const HeldLook *, const Painted *> wanted;
		for (const Painted &paint : Paints)
			if (!paint.Settled && paint.Stamp != 0 && means.Find(paint.Asks()) == nullptr &&
				!Rests(paint.Kind))
				wanted.emplace(paint.Look, &paint);
		if (wanted.empty()) return;
		// One part of each look stands for all of them, and is looked up among the rows
		// of this frame, which need not be the view's.
		std::map<std::tuple<uint64_t, uint64_t, uint32_t>, const Painted *> models;
		for (const uint32_t index : RowParts) {
			if (wanted.empty()) break;
			const Part &part = Parts[index];
			const auto found = wanted.find(part.Look);
			if (found == wanted.end()) continue;
			models.emplace(
				std::tuple(part.Row.Source, uint64_t(part.Row.Variant), part.Row.SourceWorld.Id()),
				found->second
			);
			wanted.erase(found);
		}
		std::vector<SurfaceMeans::Subject> subjects;
		const std::span<const scene::DrawInstance> rows = state.SceneInstances;
		for (uint32_t row = 0; row < rows.size() && subjects.size() < models.size(); ++row) {
			if (!rows[row].Shader.IsValid()) continue;
			const auto found = models.find(
				std::tuple(rows[row].Source, uint64_t(rows[row].Variant), rows[row].SourceWorld.Id())
			);
			if (found != models.end()) subjects.push_back({found->second->Asks(), found->second->Kind, row});
		}
		if (subjects.empty()) {
			AskAgain = Count + MEANS_REST;
			return;
		}
		for (const SurfaceMeans::Subject &subject : subjects)
			if (const auto kind = Changing.find(subject.Kind); kind != Changing.end())
				kind->second.Asked = Count;
		Done.Asked += subjects.size();
		means.Draw(state, command, subjects);
	}

	// --- Lights ---------------------------------------------------------------

	void RayScene::GatherLamps(const View &view) {
		GatheredLights.assign(view.Lights.begin(), view.Lights.end());
		ENGINE_DELTA("render.raytrace.lamps.gather");
		Lights.clear();
		for (const SceneLight &light : view.Lights) {
			if (Lights.size() == MOST_LIGHTS) break;
			RayLight row;
			row.Position = {light.Position.X, light.Position.Y, light.Position.Z};
			row.Range = light.Range;
			row.Colour = {light.Colour.R, light.Colour.G, light.Colour.B};
			// Negative when the light casts no shadow.
			row.Near = light.Shadows ? std::max(light.ShadowNear, 0.0f) : -1.0f;
			row.Direction = {light.Direction.X, light.Direction.Y, light.Direction.Z};
			row.ConeCosine = light.ConeCosine;
			const bool finite = std::isfinite(glm::dot(row.Position, row.Position) + row.Range) &&
								std::isfinite(glm::dot(row.Colour, row.Colour));
			if (finite && row.Range > 0.0f && Luminance(row.Colour) > 0.0f) Lights.push_back(row);
		}
		LightCount = uint32_t(Lights.size());
		LightsDirty = true;
	}

	uint64_t RayScene::EmitterSignature() const {
		uint64_t hash = scene::MixSignature(1, Emitting.size());
		for (const uint32_t index : Emitting) {
			const Part &part = Parts[index];
			if (part.Slot == NO_GEOMETRY || part.Wears == nullptr) continue;
			const TracedInstance &placed = Geometry.Instances()[part.Slot];
			hash = scene::MixSignature(hash, uint64_t(part.Slot) << 32 | placed.FirstTriangle);
			// Where a thing is and how it is turned say nothing about what it gives off.
			hash = MixFloat(MixFloat(MixFloat(hash, part.Scale.x), part.Scale.y), part.Scale.z);
			hash = scene::MixSignature(
				hash, Geometry.MeshRevision(part.Posed != NO_GEOMETRY ? part.Posed : part.Wears->Slot)
			);
			hash =
				scene::MixSignature(hash, uint64_t(placed.FirstMaterial) << 1 | (placed.Mask != 0 ? 1 : 0));
			if (part.Look == nullptr) continue;
			for (uint32_t row = part.Look->First; row < part.Look->First + part.Look->Count; ++row) {
				const RayMaterial &material = Materials[row];
				hash = MixFloat(hash, Luminance(material.Emission));
				hash = scene::MixSignature(hash, material.Flags & ray_material::LISTED);
			}
		}
		return hash;
	}

	bool RayScene::GatherEmitters() {
		if (EmitterSignature() == EmittersOf) return false;
		ENGINE_PROFILE_CAT("ray scene emitters", core::ProfileCategory::Render);
		++Done.Emitters;

		// Emissive triangles by the material row they wear, taken row by row while
		// the list has room: a surface is sampled directly or it is not, and a hit
		// on it must know which.
		struct Emitter {
			const Part *Of;
			const TracedInstance *Placed;
			std::span<const TracedTriangle> Triangles;
			std::span<const uint32_t> Runs;
		};
		std::vector<Emitter> shining;
		std::deque<std::vector<uint32_t>> posed;
		std::map<uint32_t, uint32_t> counts;
		for (const uint32_t index : Emitting) {
			const Part &part = Parts[index];
			if (part.Slot == NO_GEOMETRY || part.Wears == nullptr || part.Look == nullptr) continue;
			const TracedInstance &placed = Geometry.Instances()[part.Slot];
			if (placed.Mask == 0) continue;
			const bool own = part.Posed != NO_GEOMETRY;
			const uint32_t mesh = own ? part.Posed : part.Wears->Slot;
			const std::span<const TracedTriangle> triangles = Geometry.TrianglesOf(mesh);
			std::vector<uint32_t> &runs = own ? posed.emplace_back() : part.Wears->RunTriangles;
			if (own || part.Wears->RunsOf != Geometry.MeshRevision(mesh)) {
				runs.clear();
				for (const TracedTriangle &triangle : triangles) {
					if (triangle.Run >= runs.size()) runs.resize(size_t(triangle.Run) + 1);
					++runs[triangle.Run];
				}
				if (!own) part.Wears->RunsOf = Geometry.MeshRevision(mesh);
			}
			for (uint32_t run = 0; run < runs.size(); ++run)
				if (runs[run] > 0) counts[placed.FirstMaterial + run] += runs[run];
			shining.push_back({&part, &placed, triangles, runs});
		}
		std::vector<uint32_t> listed;
		size_t room = MOST_EMITTERS;
		for (const auto &[row, count] : counts) {
			if (count > room || !(Luminance(Materials[row].Emission) > 0.0f)) continue;
			room -= count;
			listed.push_back(row);
		}
		for (uint32_t row = 0; row < Materials.size(); ++row) {
			const bool lists = std::ranges::binary_search(listed, row);
			if (lists == ((Materials[row].Flags & ray_material::LISTED) != 0)) continue;
			Materials[row].Flags ^= ray_material::LISTED;
			MaterialsDirty = true;
		}
		ENGINE_DELTA("render.raytrace.emitters.gather");
		Emitters.clear();
		double total = 0.0;
		for (const Emitter &emitter : shining) {
			const uint32_t first = emitter.Placed->FirstMaterial;
			const auto lists = [&](uint32_t run) {
				return (Materials[first + run].Flags & ray_material::LISTED) != 0;
			};
			bool any = false;
			for (uint32_t run = 0; run < emitter.Runs.size(); ++run)
				any = any || (emitter.Runs[run] > 0 && lists(run));
			if (!any) continue;
			for (uint32_t row = 0; row < emitter.Triangles.size(); ++row) {
				const TracedTriangle &triangle = emitter.Triangles[row];
				if (!lists(triangle.Run)) continue;
				const glm::vec3 across = glm::cross(
					(triangle.B - triangle.A) * emitter.Of->Scale,
					(triangle.C - triangle.A) * emitter.Of->Scale
				);
				total +=
					0.5 * double(glm::length(across)) * Luminance(Materials[first + triangle.Run].Emission);
				Emitters.push_back({emitter.Of->Slot, emitter.Placed->FirstTriangle + row, float(total), 0});
			}
		}
		EmitterPower = float(total);
		if (!(EmitterPower > 0.0f) || !std::isfinite(EmitterPower)) {
			EmitterPower = 0.0f;
			Emitters.clear();
		}
		for (RayEmitter &emitter : Emitters)
			emitter.Power /= EmitterPower;
		if (!Emitters.empty()) Emitters.back().Power = 1.0f;
		EmitterCount = uint32_t(Emitters.size());
		LightsDirty = true;
		EmittersOf = EmitterSignature();
		return true;
	}

	// --- Upload ---------------------------------------------------------------

	bool RayScene::Upload(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		if (Lost) return false;
		ENGINE_PROFILE_CAT("ray scene upload", core::ProfileCategory::Render);
		// Buffers that had to grow: the new one starts with what the old one has.
		struct Growth {
			SDL_GPUBuffer *Old, *New;
			uint32_t Bytes;
		};
		std::vector<Growth> growths;
		const auto letGo = [&] {
			for (const Growth &growth : growths)
				gpu::ReleaseBuffer(state.Device, growth.Old);
			growths.clear();
		};
		const auto refused = [&] {
			letGo();
			if (!Refused)
				ENGINE_ERROR(
					"ray scene: the device refused a buffer; traced light stops and is tried again now and "
					"then"
				);
			Lost = Refused = true;
			return false;
		};
		const bool colours = Colours.Refresh(state, command), data = Data.Refresh(state, command);
		if (colours || data) {
			++Version;
			MaterialsDirty = CutoutsDirty = true;
		}
		if (Colours.Texture == nullptr || Data.Texture == nullptr) return false;

		struct Send {
			SDL_GPUBuffer *Buffer;
			const std::byte *Bytes;
			uint32_t Offset, Size;
		};
		std::vector<Send> sends;
		bool sound = true;
		// Queues the rows of `ranges`, or all of them into a buffer that is new.
		const auto send = [&](RayBuffer &buffer,
							  const void *rows,
							  size_t rowSize,
							  size_t count,
							  std::span<const GeometryRange> ranges,
							  uint32_t rowsPerItem) {
			const size_t bytes = std::max<size_t>(rowSize * count, 16);
			const GeometryRange whole{0, uint32_t(count / rowsPerItem)};
			if (buffer.Handle == nullptr || buffer.Capacity < bytes) {
				const size_t wanted = std::max<size_t>(bytes + bytes / 2, 4096);
				if (wanted > std::numeric_limits<uint32_t>::max()) {
					sound = false;
					return;
				}
				SDL_GPUBufferCreateInfo info{};
				info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
				info.size = uint32_t(wanted);
				SDL_GPUBuffer *grown = gpu::CreateBuffer(state.Device, &info);
				if (grown == nullptr) {
					sound = false;
					return;
				}
				if (buffer.Handle != nullptr)
					growths.push_back({buffer.Handle, grown, buffer.Capacity});
				else
					ranges = {&whole, 1};
				buffer = {grown, uint32_t(wanted)};
			}
			const uint32_t itemSize = uint32_t(rowSize * rowsPerItem);
			for (const GeometryRange &range : ranges) {
				const uint32_t end = std::min(range.First + range.Count, whole.Count);
				if (range.First >= end) continue;
				sends.push_back({
					buffer.Handle,
					static_cast<const std::byte *>(rows) + size_t(range.First) * itemSize,
					range.First * itemSize,
					(end - range.First) * itemSize,
				});
			}
		};
		const GeometryChanges changes = Geometry.TakeChanges();
		// A glowing thing that moved lights other places. Its emitters say nothing of where it is.
		const auto sent = [&](uint32_t slot) {
			const auto next = std::ranges::upper_bound(changes.Instances, slot, {}, &GeometryRange::First);
			return next != changes.Instances.begin() &&
				   slot - std::prev(next)->First < std::prev(next)->Count;
		};
		bool lightsChanged = std::ranges::any_of(Emitting, [&](uint32_t index) {
			return Parts[index].Slot != NO_GEOMETRY && sent(Parts[index].Slot);
		});
		const auto rows = [&](RayBuffer &buffer, const auto &held, const auto &ranges, uint32_t perItem = 1) {
			send(buffer, held.data(), sizeof(held[0]), held.size(), ranges, perItem);
		};
		rows(InstanceNodes, Geometry.InstanceNodes(), changes.InstanceNodes);
		rows(Instances, Geometry.Instances(), changes.Instances);
		std::vector<GeometryRange> wide = changes.MeshNodes;
		for (GeometryRange &range : wide) {
			const uint32_t end = WideRoom(range.First + range.Count);
			range.First /= 2;
			range.Count = end - range.First;
		}
		rows(MeshNodes, Geometry.WideNodes(), wide);
		if (Lends) rows(PairNodes, Geometry.MeshNodes(), changes.MeshNodes);
		rows(Triangles, Geometry.Triangles(), changes.Triangles);
		rows(Corners, Geometry.Corners(), changes.Triangles, 3);
		if (MaterialsDirty) {
			++Done.Materials;
			SentMaterials.Begin(Materials.size());
			for (uint32_t index = 0; index < Materials.size(); ++index) {
				RayMaterial material = Materials[index];
				for (int32_t *map : {&material.Colour, &material.EmissiveMap})
					*map = Colours.MapOf(*map);
				for (int32_t *map :
					 {&material.Normal, &material.Roughness, &material.Metalness, &material.Packed})
					*map = Data.MapOf(*map);
				SentMaterials.Put(index, material);
			}
			ENGINE_DELTA_ROWS(
				"render.raytrace.materials.send", Materials.size(), SentMaterials.ChangedRows()
			);
			rows(MaterialRows, SentMaterials.Rows(), SentMaterials.Changed());
		}
		if (LightsDirty) {
			// A light takes the room of three emitters, which come after the lights.
			using LightParts = std::array<RayEmitter, 3>;
			static_assert(sizeof(RayLight) == sizeof(LightParts));
			const uint32_t before = uint32_t(Lights.size() * 3);
			SentLights.Begin(before + Emitters.size());
			for (uint32_t light = 0; light < Lights.size(); ++light) {
				const LightParts parts = std::bit_cast<LightParts>(Lights[light]);
				for (uint32_t part = 0; part < 3; ++part)
					SentLights.Put(light * 3 + part, parts[part]);
			}
			for (uint32_t emitter = 0; emitter < Emitters.size(); ++emitter)
				SentLights.Put(before + emitter, Emitters[emitter]);
			ENGINE_DELTA_ROWS(
				"render.raytrace.lights.send", SentLights.Rows().size(), SentLights.ChangedRows()
			);
			rows(LightRows, SentLights.Rows(), SentLights.Changed());
			lightsChanged = lightsChanged || !SentLights.Changed().empty();
		}
		if (!sound) return refused();
		if (lightsChanged) ++LightChanges;
		MaterialsDirty = LightsDirty = false;
		const auto dropStaging = [&] {
			if (Staging != nullptr) gpu::ReleaseTransferBuffer(state.Device, std::exchange(Staging, nullptr));
			StagingBytes = 0;
		};
		if (Large && Count - LargeAt > STAGING_REST) {
			Large = false;
			if (StagingBytes > STAGING_BYTES) dropStaging();
		}
		if (sends.empty() && growths.empty()) {
			Refused = false;
			return true;
		}

		size_t total = 0;
		for (const Send &part : sends)
			total += part.Size;
		Done.Bytes += total;
		ENGINE_DELTA("render.raytrace.scene.upload");
		// One that is large for once has a buffer of its own, so that none of that stays. A second
		// one soon after it says that something large moves every frame.
		const bool large = total > STAGING_BYTES;
		const bool own = large && total > StagingBytes && (total > MOST_STAGING_BYTES || !Large);
		LargeAt = large ? Count : LargeAt;
		Large = Large || large;
		if (!own && total > StagingBytes) dropStaging();
		SDL_GPUTransferBuffer *transfer = own ? nullptr : Staging;
		if (transfer == nullptr && total <= std::numeric_limits<uint32_t>::max()) {
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			info.size =
				own ? uint32_t(total)
					: std::max(
						  STAGING_BYTES, uint32_t(std::min<size_t>(total + total / 4, MOST_STAGING_BYTES))
					  );
			transfer = gpu::CreateTransferBuffer(state.Device, &info);
			if (!own && transfer != nullptr) {
				Staging = transfer;
				StagingBytes = info.size;
			}
		}
		auto *mapped = transfer
						   ? static_cast<std::byte *>(SDL_MapGPUTransferBuffer(state.Device, transfer, !own))
						   : nullptr;
		if (mapped == nullptr) {
			if (own && transfer != nullptr) gpu::ReleaseTransferBuffer(state.Device, transfer);
			return refused();
		}
		// Several threads copy a large part: this memory takes longer to write than to read.
		uint32_t at = 0;
		for (const Send &part : sends) {
			parallel::Jobs::For(
				part.Size,
				COPY_BYTES,
				[&](size_t begin, size_t end) {
					std::memcpy(mapped + at + begin, part.Bytes + begin, end - begin);
				},
				COPY_BYTES * 4
			);
			at += part.Size;
		}
		SDL_UnmapGPUTransferBuffer(state.Device, transfer);
		at = 0;
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		for (const Growth &growth : growths) {
			const SDL_GPUBufferLocation from{growth.Old, 0}, to{growth.New, 0};
			SDL_CopyGPUBufferToBuffer(copy, &from, &to, growth.Bytes, false);
		}
		for (const Send &part : sends) {
			const SDL_GPUTransferBufferLocation source{transfer, at};
			const SDL_GPUBufferRegion destination{part.Buffer, part.Offset, part.Size};
			gpu::UploadBuffer(copy, &source, &destination, false, "ray scene");
			at += part.Size;
		}
		SDL_EndGPUCopyPass(copy);
		letGo();
		if (own) gpu::ReleaseTransferBuffer(state.Device, transfer);
		Refused = false;
		return true;
	}

	void RayScene::Bind(SDL_GPUComputePass *pass) const {
		SDL_GPUBuffer *const buffers[] = {
			InstanceNodes.Handle,
			Instances.Handle,
			MeshNodes.Handle,
			Triangles.Handle,
			Corners.Handle,
			MaterialRows.Handle,
		};
		SDL_BindGPUComputeStorageBuffers(pass, 0, buffers, uint32_t(std::size(buffers)));
	}

	void RayScene::Release(SDL_GPUDevice *device) {
		for (RayBuffer *buffer :
			 {&InstanceNodes,
			  &Instances,
			  &MeshNodes,
			  &PairNodes,
			  &Triangles,
			  &Corners,
			  &MaterialRows,
			  &LightRows}) {
			if (buffer->Handle != nullptr) gpu::ReleaseBuffer(device, buffer->Handle);
			*buffer = {};
		}
		if (Staging != nullptr) gpu::ReleaseTransferBuffer(device, std::exchange(Staging, nullptr));
		StagingBytes = 0;
		Colours.Release(device);
		Data.Release(device);
	}

	// --- The renderer's own ---------------------------------------------------

	RayTraceState &RaysOf(RendererAccess::Impl &state) {
		if (state.Rays == nullptr) {
			state.Rays = std::make_shared<RayTraceState>();
			SDL_GPUSamplerCreateInfo info{};
			info.min_filter = info.mag_filter = SDL_GPU_FILTER_LINEAR;
			info.address_mode_u = info.address_mode_v = info.address_mode_w =
				SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
			state.Rays->Sampler = SDL_CreateGPUSampler(state.Device, &info);
		}
		return *state.Rays;
	}

	namespace {
		// Frames a scene is kept with nobody tracing it.
		constexpr uint64_t RAYS_KEPT_FRAMES = 240;

		// Ends a scene without waiting for its tasks.
		void EndScene(RendererAccess::Impl &state, std::unique_ptr<RayScene> scene) {
			scene->Release(state.Device);
			state.Rays->Ends.Start("end ray scene", [scene = std::move(scene)]() mutable { scene.reset(); });
		}

		RayScene &
		RaySceneOf(RendererAccess::Impl &state, uint64_t id, core::Name name, uint64_t eye, RayUse use) {
			constexpr size_t MOST_WORLDS = 4;
			RayTraceState &rays = RaysOf(state);
			const uint64_t now = ++rays.Uses;
			for (RayTraceState::World &world : rays.Worlds)
				if (world.Id == id && world.Name == name && world.Eye == eye && world.Use == use) {
					if (world.Scene->Lost && world.RetryAt == 0) {
						// What it held goes now; building it all again waits.
						EndScene(state, std::exchange(world.Scene, std::make_unique<RayScene>()));
						world.Scene->Serial = now;
						world.Scene->Lost = world.Scene->Refused = true;
						world.RetryAt = now + REFUSED_USES;
					} else if (world.Scene->Lost && now >= world.RetryAt) {
						world.Scene->Lost = false;
						world.RetryAt = 0;
					}
					world.LastUsed = now;
					world.LastFrame = state.FrameCounter;
					return *world.Scene;
				}
			if (rays.Worlds.size() >= MOST_WORLDS) {
				const auto oldest = std::min_element(
					rays.Worlds.begin(), rays.Worlds.end(), [](const auto &a, const auto &b) {
						return a.LastUsed < b.LastUsed;
					}
				);
				EndScene(state, std::move(oldest->Scene));
				rays.Worlds.erase(oldest);
			}
			rays.Worlds.push_back(
				{id, eye, now, state.FrameCounter, name, use, std::make_unique<RayScene>()}
			);
			rays.Worlds.back().Scene->Serial = now;
			return *rays.Worlds.back().Scene;
		}
	}

	RayScene &RaySceneFor(RendererAccess::Impl &state, const View &view, RayUse use) {
		const uint64_t eye = view.EyeRig != 0 ? view.EyeRig : view.EyeHiddenRows.empty() ? 0 : ~0ull;
		return RaySceneOf(state, view.World, view.WorldName, eye, use);
	}

	RayScene &RaySceneFor(RendererAccess::Impl &state, uint64_t world, core::Name name) {
		return RaySceneOf(state, world, name, 0, RayUse::Measure);
	}

	void RestRays(RendererAccess::Impl &state) {
		if (state.Rays == nullptr) return;
		RayTraceState &rays = *state.Rays;
		if (rays.Ends.Outstanding() > 0) rays.Ends.Poll();
		std::erase_if(rays.Worlds, [&](RayTraceState::World &held) {
			if (held.Use == RayUse::Measure) return false;
			if (held.LastFrame + RAYS_KEPT_FRAMES >= state.FrameCounter) return false;
			EndScene(state, std::move(held.Scene));
			return true;
		});
	}

	void ForgetRays(RendererAccess::Impl &state, uint64_t world, core::Name name) {
		if (state.Rays == nullptr) return;
		std::erase_if(state.Rays->Worlds, [&](RayTraceState::World &held) {
			if (held.Id != world || held.Name != name) return false;
			EndScene(state, std::move(held.Scene));
			return true;
		});
	}

	void RendererAccess::Impl::LoseRays() {
		if (Rays == nullptr) return;
		for (RayTraceState::World &world : Rays->Worlds)
			world.Scene->Lost = true;
		for (auto &[key, picture] : Rays->Pictures)
			picture->Signature = 0;
		Rays->Means.Lose(Device);
	}

	void ReleaseRays(RendererAccess::Impl &state) {
		if (state.Rays == nullptr) return;
		RayTraceState &rays = *state.Rays;
		for (RayTraceState::World &world : rays.Worlds)
			world.Scene->Release(state.Device);
		rays.Means.Release(state.Device);
		for (RayBatch &batch : rays.Batches)
			ReleaseBatch(state.Device, batch);
		if (rays.Sampler != nullptr) SDL_ReleaseGPUSampler(state.Device, rays.Sampler);
		for (auto &[key, picture] : rays.Pictures)
			ReleasePicture(state.Device, *picture);
		for (SDL_GPUComputePipeline *pipeline :
			 {rays.RayPipeline,
			  rays.TracePipeline,
			  rays.ResolvePipeline,
			  rays.SharesPipeline,
			  rays.GuidePipeline,
			  rays.AccumulatePipeline,
			  rays.FilterPipeline,
			  rays.AccumulateShadowPipeline,
			  rays.FilterShadowPipeline,
			  rays.AnswerPipeline,
			  rays.ComposePipeline,
			  rays.GlassPipeline,
			  rays.GlassDepthPipeline,
			  rays.CacheFillPipeline,
			  rays.CacheSettlePipeline})
			if (pipeline != nullptr) SDL_ReleaseGPUComputePipeline(state.Device, pipeline);
		for (SDL_GPUComputePipeline *pipeline : rays.LightingPipelines)
			if (pipeline != nullptr) SDL_ReleaseGPUComputePipeline(state.Device, pipeline);
		state.Rays.reset();
	}
}
