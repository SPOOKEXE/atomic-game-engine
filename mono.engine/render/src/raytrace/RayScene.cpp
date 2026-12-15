#include "RayScene.hpp"

#include "RayMesh.hpp"
#include "ReferencePicture.hpp"
#include "RendererState.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/resources/DefaultTexture.hpp>
#include <engine/render/resources/MissingTexture.hpp>
#include <engine/scene/content/TileSets.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>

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
		// Looks held past this many times what rows wear are laid out afresh.
		constexpr size_t MATERIAL_SLACK = 1024;

		float Luminance(const glm::vec3 &colour) {
			return colour.r * 0.2126f + colour.g * 0.7152f + colour.b * 0.0722f;
		}
		glm::vec3 Unit(const core::Color3 &colour) {
			return glm::clamp(glm::vec3(colour.R, colour.G, colour.B), glm::vec3(0.0f), glm::vec3(1.0f));
		}

		// FNV-1a, to tell whether a pose moved.
		uint64_t HashBytes(const void *data, size_t size) {
			uint64_t hash = 0xcbf29ce484222325ull;
			const auto *bytes = static_cast<const unsigned char *>(data);
			for (size_t index = 0; index < size; ++index)
				hash = (hash ^ bytes[index]) * 0x100000001b3ull;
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
		if (const auto found = Index.find(key); found != Index.end()) return found->second;
		if (Layers.size() >= MOST_LAYERS) return -1;
		const int32_t layer = int32_t(Layers.size());
		Layers.push_back({wanted});
		Index.emplace(key, layer);
		return layer;
	}

	int32_t RayLayers::MapOf(int32_t layer) const {
		if (layer < 0) return -1;
		const Layer &held = Layers[size_t(layer)];
		return int32_t(uint32_t(layer) | (held.Width - 1) << 9 | (held.Height - 1) << 20);
	}

	void RayLayers::Clear() {
		Layers.clear();
		Index.clear();
	}

	void RayLayers::Release(SDL_GPUDevice *device) {
		if (Texture != nullptr) gpu::ReleaseTexture(device, Texture);
		Texture = nullptr;
		Side = Capacity = 0;
		Clear();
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
			const Wanted &wanted = Layers[index].Shows;
			Source &source = sources[index];
			const core::Name owner = state.TextureContentOwnerWithFallback(
				wanted.Name, wanted.Owner, wanted.World, wanted.ViewWorld
			);
			source.Texture = wanted.Name.IsValid() ? state.Textures.Find(wanted.Name, owner) : nullptr;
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
			SDL_GPUBlitInfo blit{};
			blit.source.texture = source.Texture;
			blit.source.w = source.Width;
			blit.source.h = source.Height;
			blit.destination.texture = Texture;
			blit.destination.layer_or_depth_plane = uint32_t(index);
			layer.Width = std::min(source.Width, Side);
			layer.Height = std::min(source.Height, Side);
			blit.destination.w = layer.Width;
			blit.destination.h = layer.Height;
			blit.load_op = SDL_GPU_LOADOP_LOAD;
			blit.filter = layer.Width == source.Width && layer.Height == source.Height
							  ? SDL_GPU_FILTER_NEAREST
							  : SDL_GPU_FILTER_LINEAR;
			SDL_BlitGPUTexture(command, &blit);
			layer.Shown = source.Texture;
			layer.Revision = source.Revision;
			changed = true;
		}
		return changed;
	}

	// --- Rows -----------------------------------------------------------------

	void RayScene::Sync(RendererAccess::Impl &state, const View &view, const GeometryBudget &budget) {
		ENGINE_PROFILE_CAT("ray scene sync", core::ProfileCategory::Render);
		++Count;
		const std::span<const scene::DrawInstance> rows = view.Instances;
		const bool sameResources = state.ResourceEpoch == ResourceEpoch;
		const bool sameRows = Settled && sameResources && view.InstanceRevision != 0 &&
							  view.InstanceRevision == InstanceRevision && rows.data() == RowData &&
							  rows.size() == RowParts.size() && view.EyeRig == EyeRig &&
							  view.EyeHiddenRows.size() == HiddenRows;
		if (!sameRows) {
			InstanceRevision = view.InstanceRevision;
			RowData = rows.data();
			EyeRig = view.EyeRig;
			HiddenRows = view.EyeHiddenRows.size();
			ResourceEpoch = state.ResourceEpoch;
			MatchRows(rows);
			MissingRows = 0;
			Settled = true;
			Behind = false;
			size_t read = 0;
			for (size_t index = 0; index < rows.size(); ++index) {
				const scene::DrawInstance &row = rows[index];
				const bool own = !row.SourceWorld.IsValid() || row.SourceWorld == view.WorldName;
				const bool hidden =
					(view.EyeRig != 0 && own && row.Variant == 0 &&
					 (row.Rig == view.EyeRig || row.Source == view.EyeRig)) ||
					std::binary_search(view.EyeHiddenRows.begin(), view.EyeHiddenRows.end(), uint32_t(index));
				Part &part = Parts[RowParts[index]];
				part.LastSeen = Count;
				if (sameResources && part.Settled && part.Hidden == hidden &&
					std::memcmp(&part.Row, &row, sizeof(row)) == 0)
					continue;
				part.Row = row;
				part.Hidden = hidden;
				part.Settled = SyncPart(state, view, part, read);
				if (!part.Settled) ++MissingRows;
				Settled = Settled && part.Settled;
			}
			for (uint32_t index = 0; index < Parts.size(); ++index)
				if (Parts[index].LastSeen != 0 && Parts[index].LastSeen != Count) DropPart(index);
			for (auto mesh = Meshes.begin(); mesh != Meshes.end();) {
				if (mesh->second.Users > 0) {
					++mesh;
					continue;
				}
				Geometry.RemoveMesh(mesh->second.Slot);
				mesh = Meshes.erase(mesh);
			}
			if (Materials.size() > MaterialsWorn * 2 + MATERIAL_SLACK) LayOutMaterials(state, view);
		}
		PoseParts(state, view, budget.RefitTriangles);
		Progress = Geometry.Update(budget);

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
		if (lightsChanged || MaterialsDirty || (moved && (EmitterCount > 0 || Emitting > 0))) {
			GatherLights(view);
			++Version;
		}
		GeometryVersion = Geometry.Revision();
	}

	void RayScene::Settle(RendererAccess::Impl &state, const View &view) {
		constexpr GeometryBudget WITHOUT_LIMIT{
			std::numeric_limits<uint64_t>::max(),
			std::numeric_limits<uint64_t>::max(),
			std::numeric_limits<uint32_t>::max(),
			std::numeric_limits<uint64_t>::max(),
		};
		// Each pass reads a bounded share of the meshes and at least one.
		do {
			Sync(state, view, WITHOUT_LIMIT);
		} while (Working());
	}

	void RayScene::MatchRows(std::span<const scene::DrawInstance> rows) {
		const auto keyOf = [](const scene::DrawInstance &row) {
			return PartKey{row.Source, row.Variant, row.SourceWorld.Id(), 0};
		};
		// Rows mostly keep their order, and then so do their parts.
		const bool same =
			rows.size() == RowKeys.size() &&
			std::equal(rows.begin(), rows.end(), RowKeys.begin(), [&](const auto &row, const PartKey &held) {
				return keyOf(row) == held;
			});
		if (same) return;
		RowKeys.resize(rows.size());
		RowParts.resize(rows.size());
		// Rows with one identity, such as a hand-made list's, are told apart by
		// their order among themselves.
		std::map<PartKey, uint32_t> repeats;
		for (size_t index = 0; index < rows.size(); ++index) {
			RowKeys[index] = keyOf(rows[index]);
			PartKey key = RowKeys[index];
			key.Occurrence = repeats[key]++;
			const auto [found, added] = PartIndex.try_emplace(key, 0);
			if (added) {
				if (FreeParts.empty()) {
					found->second = uint32_t(Parts.size());
					Parts.emplace_back();
				} else {
					found->second = FreeParts.back();
					FreeParts.pop_back();
					Parts[found->second] = {};
				}
				Parts[found->second].Key = key;
			}
			RowParts[index] = found->second;
		}
	}

	void RayScene::DropPart(uint32_t index) {
		Part &part = Parts[index];
		if (part.Slot != NO_GEOMETRY) {
			Geometry.RemoveInstance(part.Slot);
			Named.reset();
		}
		if (part.Posed != NO_GEOMETRY) Geometry.RemoveMesh(part.Posed);
		if (part.Wears != nullptr) --part.Wears->Users;
		Emitting -= part.Emits ? 1 : 0;
		MaterialsWorn -= part.Runs;
		PartIndex.erase(part.Key);
		part = {};
		FreeParts.push_back(index);
	}

	bool RayScene::SyncPart(RendererAccess::Impl &state, const View &view, Part &part, size_t &read) {
		const scene::DrawInstance &row = part.Row;
		const core::Name owner = state.ViewMeshOwner(
			row.Mesh,
			view.ContentOwnerOf(row.SourceWorld),
			row.SourceWorld.IsValid() ? row.SourceWorld : view.WorldName
		);
		// An unnamed mesh is the default part; a named one that is not here yet is
		// absent, as it is from the picture.
		const bool resident = !row.Mesh.IsValid() || state.Meshes.Has(row.Mesh, owner);
		const MeshEntry &entry = state.Meshes.Resolve(row.Mesh, owner);
		bool settled = resident;

		HeldMesh *held = nullptr;
		if (resident) {
			const size_t triangles = entry.Whole.IndexCount / 3;
			held = &Meshes[uint64_t(owner.Id()) << 32 | row.Mesh.Id()];
			// One the scene had no room for is tried again once it holds less.
			const bool refused = held->RefusedAt != 0 && held->Revision == entry.Revision &&
								 Geometry.TriangleCount() >= held->RefusedAt;
			if (!refused && (held->Slot == NO_GEOMETRY || held->Revision != entry.Revision)) {
				GeometryMesh shape;
				if (read > 0 && read + triangles > MOST_READ_TRIANGLES) {
					settled = false;
					Behind = true;
				} else if (ReadMesh(state.Meshes, entry, shape)) {
					read += triangles;
					if (held->Slot == NO_GEOMETRY)
						held->Slot = Geometry.AddMesh(std::move(shape));
					else
						Geometry.ReplaceMesh(held->Slot, std::move(shape));
					held->Revision = entry.Revision;
					held->RefusedAt =
						held->Slot == NO_GEOMETRY ? std::max<size_t>(Geometry.TriangleCount(), 1) : 0;
				}
			}
		}
		if (held != part.Wears) {
			if (held != nullptr) ++held->Users;
			if (part.Wears != nullptr) --part.Wears->Users;
			part.Wears = held;
		}

		// A skinned row deforms a copy of its mesh; the copy starts over when the
		// mesh does.
		const bool skinned = held != nullptr && held->Slot != NO_GEOMETRY && row.SkinCount > 0 &&
							 entry.JointCount > 0 && !entry.Packed;
		if (part.Posed != NO_GEOMETRY &&
			(!skinned || part.PosedFrom != held->Slot || part.PosedRevision != held->Revision)) {
			Geometry.RemoveMesh(part.Posed);
			part.Posed = NO_GEOMETRY;
		}
		if (skinned && part.Posed == NO_GEOMETRY) {
			part.Posed = Geometry.AddDeforming(held->Slot);
			part.PosedFrom = held->Slot;
			part.PosedRevision = held->Revision;
			part.PoseHash = 0;
		}

		const uint32_t runs = std::max<uint32_t>(uint32_t(entry.Runs.size()), 1);
		MaterialsWorn += runs - part.Runs;
		part.Runs = runs;
		part.FirstMaterial = MaterialsFor(state, view, row, entry, entry.Revision);
		const bool emits =
			held != nullptr && row.EmissiveStrength > 0.0f && Luminance(Unit(row.EmissiveTint)) > 0.0f;
		Emitting += (emits ? 1 : 0) - (part.Emits ? 1 : 0);
		part.Emits = emits;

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
		placed.Centre = {entry.Centre.X, entry.Centre.Y, entry.Centre.Z};
		placed.FirstMaterial = part.FirstMaterial;

		const float opacity = 1.0f - row.Transparency;
		const bool cutout = row.Alpha == scene::AlphaMode::Transparency && opacity >= 0.98f;
		uint32_t mask = ray_mask::BOUNCE;
		if (!part.Hidden) mask |= ray_mask::CAMERA | (row.CastShadow ? ray_mask::SHADOW : 0);
		if ((!cutout && opacity < 0.999f) || row.TransmissionFactor > 0.0f) mask <<= 3;
		placed.Mask = opacity <= 0.0f ? 0 : mask;

		if (part.Slot == NO_GEOMETRY) {
			part.Slot = Geometry.AddInstance(placed);
			if (part.Slot == NO_GEOMETRY) return false;
		} else {
			Geometry.SetInstance(part.Slot, placed);
		}
		Named.reset();
		return settled && placed.Mesh != NO_GEOMETRY;
	}

	void RayScene::PoseParts(RendererAccess::Impl &state, const View &view, uint64_t budget) {
		struct Waiting {
			uint64_t LastPosed;
			uint32_t Part;
			uint64_t Hash;
		};
		std::vector<Waiting> waiting;
		for (const uint32_t index : RowParts) {
			const Part &part = Parts[index];
			if (part.Posed == NO_GEOMETRY ||
				size_t(part.Row.SkinFirst) + part.Row.SkinCount > view.JointFrames.size())
				continue;
			const auto joints = view.JointFrames.subspan(part.Row.SkinFirst, part.Row.SkinCount);
			// Never zero, which is a part not posed yet.
			const uint64_t hash = HashBytes(joints.data(), joints.size_bytes()) | 1;
			if (hash != part.PoseHash) waiting.push_back({part.LastPosed, index, hash});
		}
		// Longest since its last pose first, so a crowd past the budget takes turns.
		std::stable_sort(waiting.begin(), waiting.end(), [](const Waiting &a, const Waiting &b) {
			return a.LastPosed < b.LastPosed;
		});
		uint64_t spent = 0;
		size_t done = 0;
		std::vector<glm::vec3> positions, normals;
		for (; done < waiting.size(); ++done) {
			Part &part = Parts[waiting[done].Part];
			const core::Name owner = state.ViewMeshOwner(
				part.Row.Mesh,
				view.ContentOwnerOf(part.Row.SourceWorld),
				part.Row.SourceWorld.IsValid() ? part.Row.SourceWorld : view.WorldName
			);
			const MeshEntry &entry = state.Meshes.Resolve(part.Row.Mesh, owner);
			const uint64_t triangles = entry.Whole.IndexCount / 3;
			if (spent > 0 && spent + triangles > budget) break;
			spent += std::max<uint64_t>(triangles, 1);
			SkinMesh(
				state.Meshes.HostVerticesOf(entry),
				view.JointFrames.subspan(part.Row.SkinFirst, part.Row.SkinCount),
				positions,
				normals
			);
			Geometry.Pose(part.Posed, std::move(positions), std::move(normals));
			part.PoseHash = waiting[done].Hash;
			part.LastPosed = Count;
		}
		PosesWaiting = uint32_t(waiting.size() - done);
	}

	std::shared_ptr<const std::vector<RayScene::Identity>> RayScene::Identities() {
		if (Named == nullptr) {
			auto named = std::make_shared<std::vector<Identity>>(Geometry.Instances().size());
			for (const uint32_t index : RowParts) {
				const Part &part = Parts[index];
				if (part.Slot == NO_GEOMETRY) continue;
				(*named)[part.Slot] = {
					part.Row.Source, part.Row.Variant, part.Row.SourceWorld, part.Row.Mesh, part.FirstMaterial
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

	void RayScene::LayOutMaterials(RendererAccess::Impl &state, const View &view) {
		Materials.clear();
		MaterialIndex.clear();
		Sheets.clear();
		Colours.Clear();
		Data.Clear();
		size_t read = 0;
		for (const uint32_t index : RowParts)
			SyncPart(state, view, Parts[index], read);
		MaterialsDirty = CutoutsDirty = true;
	}

	uint32_t RayScene::MaterialsFor(
		RendererAccess::Impl &state,
		const View &view,
		const scene::DrawInstance &row,
		const MeshEntry &mesh,
		uint64_t meshRevision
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
		Append(key, meshRevision);
		Append(key, row.Tint);
		Append(key, row.SurfaceColour);
		Append(key, row.EmissiveTint);
		const float values[] = {
			row.EmissiveStrength,
			row.Transparency,
			row.AlphaCutoff,
			row.SpecularFactor,
			row.TransmissionFactor,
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
		const auto [found, added] = MaterialIndex.try_emplace(std::move(key), uint32_t(Materials.size()));
		if (!added) return found->second;

		const uint32_t first = found->second;
		const uint32_t runs = std::max<uint32_t>(uint32_t(mesh.Runs.size()), 1);
		Materials.resize(first + runs);
		MaterialsDirty = CutoutsDirty = true;
		const float opacity = std::clamp(1.0f - row.Transparency, 0.0f, 1.0f);
		const bool cutout = row.Alpha == scene::AlphaMode::Transparency && opacity >= 0.98f;
		for (uint32_t run = 0; run < runs; ++run) {
			const bool own = run < mesh.Textures.size();
			const core::Name colour = row.Texture.IsValid() ? row.Texture
									  : own					? mesh.Textures[run]
															: core::Name{};
			RayMaterial material;
			material.Tint = Unit(row.Tint);
			material.Flags =
				uint32_t(row.Alpha) | (mirror ? ray_material::MIRROR : 0) |
				(cutout ? ray_material::CUTOUT : 0) |
				(row.Resample == scene::SurfaceResampleMode::Pixelated ? ray_material::PIXELATED : 0);
			material.Surface = Unit(row.SurfaceColour);
			material.Opacity = opacity;
			material.Emission = Unit(row.EmissiveTint) * std::clamp(row.EmissiveStrength, 0.0f, 16.0f);
			material.Cutoff = row.AlphaCutoff;
			material.Cell.w = std::clamp(mirrorShare, 0.0f, 1.0f);
			if (own)
				material.Base = {
					mesh.Colours[run][0], mesh.Colours[run][1], mesh.Colours[run][2], mesh.Colours[run][3]
				};
			material.RoughnessChannel = row.RoughnessChannel;
			material.MetalnessChannel = row.MetalnessChannel;
			material.Specular = std::clamp(row.SpecularFactor, 0.0f, 1.0f);
			material.Transmission = std::clamp(row.TransmissionFactor, 0.0f, 1.0f);

			const core::Name maps[] = {
				colour, row.NormalMap, row.RoughnessMap, row.MetalnessMap, row.EmissiveMap, row.PackedPbrMap
			};
			// The maps of one tile, or of the only one.
			const auto fill = [&](RayMaterial &out, uint16_t tile) {
				int32_t *const layers[] = {
					&out.Colour, &out.Normal, &out.Roughness, &out.Metalness, &out.EmissiveMap, &out.Packed
				};
				for (size_t map = 0; map < std::size(maps); ++map) {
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
					const bool colours = map == 0 || map == 4;
					*layers[map] = (colours ? Colours : Data).LayerOf({name, owner, world, view.WorldName});
				}
			};
			fill(material, scene::UDIM_FIRST_TILE);
			uint32_t tileRows = 0;
			for (const core::Name &name : maps)
				if (name.IsValid() && scene::IsTileSet(name.Text()))
					for (const scene::UdimTile &tile : state.TileSetOf(name))
						tileRows =
							std::max(tileRows, uint32_t(tile.Tile - scene::UDIM_FIRST_TILE) / 10u + 1u);
			if (tileRows > 0) {
				const uint32_t firstTile = uint32_t(Materials.size());
				for (uint32_t tile = 0; tile < tileRows * 10; ++tile) {
					RayMaterial tiled = material;
					tiled.Colour = tiled.Normal = tiled.Roughness = tiled.Metalness = -1;
					tiled.EmissiveMap = tiled.Packed = -1;
					fill(tiled, uint16_t(scene::UDIM_FIRST_TILE + tile));
					Materials.push_back(tiled);
				}
				material.TileRows = tileRows;
				material.FirstTile = firstTile;
			} else if (colour.IsValid()) {
				Sheets.push_back({first + run, {colour, owner, world, view.WorldName}});
			}
			Materials[first + run] = material;
		}
		return first;
	}

	// --- Lights ---------------------------------------------------------------

	void RayScene::GatherLights(const View &view) {
		GatheredLights.assign(view.Lights.begin(), view.Lights.end());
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

		// Emissive triangles by the material row they wear, taken row by row while
		// the list has room: a surface is sampled directly or it is not, and a hit
		// on it must know which.
		for (RayMaterial &material : Materials) {
			if ((material.Flags & ray_material::LISTED) == 0) continue;
			material.Flags &= ~ray_material::LISTED;
			MaterialsDirty = CutoutsDirty = true;
		}
		std::map<uint32_t, uint32_t> counts;
		const auto eachTriangle = [&](auto &&visit) {
			for (const uint32_t index : RowParts) {
				const Part &part = Parts[index];
				if (!part.Emits || part.Slot == NO_GEOMETRY) continue;
				const TracedInstance &placed = Geometry.Instances()[part.Slot];
				if (placed.Mask == 0) continue;
				const uint32_t mesh = part.Posed != NO_GEOMETRY ? part.Posed : part.Wears->Slot;
				const std::span<const TracedTriangle> triangles = Geometry.TrianglesOf(mesh);
				for (uint32_t row = 0; row < triangles.size(); ++row)
					visit(part, placed, triangles[row], placed.FirstTriangle + row);
			}
		};
		eachTriangle([&](
						 const Part &, const TracedInstance &placed, const TracedTriangle &triangle, uint32_t
					 ) { ++counts[placed.FirstMaterial + triangle.Run]; });
		size_t room = MOST_EMITTERS;
		for (const auto &[row, count] : counts) {
			if (count > room) continue;
			room -= count;
			Materials[row].Flags |= ray_material::LISTED;
			MaterialsDirty = CutoutsDirty = true;
		}
		Emitters.clear();
		double total = 0.0;
		eachTriangle([&](const Part &part,
						 const TracedInstance &placed,
						 const TracedTriangle &triangle,
						 uint32_t row) {
			const RayMaterial &material = Materials[placed.FirstMaterial + triangle.Run];
			if ((material.Flags & ray_material::LISTED) == 0) return;
			// The rows of the inverse transform over their squared length are the
			// axes of the transform itself.
			glm::vec3 first(0.0f), second(0.0f);
			const glm::vec3 a = triangle.B - triangle.A, b = triangle.C - triangle.A;
			for (int axis = 0; axis < 3; ++axis) {
				const glm::vec3 turn(placed.Rows[axis]);
				const glm::vec3 column = turn / glm::dot(turn, turn);
				first += column * a[axis];
				second += column * b[axis];
			}
			total += 0.5 * double(glm::length(glm::cross(first, second))) * Luminance(material.Emission);
			Emitters.push_back({part.Slot, row, float(total), 0});
		});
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
	}

	// --- Upload ---------------------------------------------------------------

	bool RayScene::Upload(RendererAccess::Impl &state, SDL_GPUCommandBuffer *command) {
		ENGINE_PROFILE_CAT("ray scene upload", core::ProfileCategory::Render);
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
		// Queues the rows of `ranges`, or all of them into a buffer that had to grow.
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
				if (buffer.Handle != nullptr) gpu::ReleaseBuffer(state.Device, buffer.Handle);
				buffer = {grown, uint32_t(wanted)};
				ranges = {&whole, 1};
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
		const auto rows = [&](RayBuffer &buffer, const auto &held, const auto &ranges, uint32_t perItem = 1) {
			send(buffer, held.data(), sizeof(held[0]), held.size(), ranges, perItem);
		};
		rows(InstanceNodes, Geometry.InstanceNodes(), changes.InstanceNodes);
		rows(Instances, Geometry.Instances(), changes.Instances);
		rows(MeshNodes, Geometry.MeshNodes(), changes.MeshNodes);
		rows(Triangles, Geometry.Triangles(), changes.Triangles);
		rows(Corners, Geometry.Corners(), changes.Triangles, 3);
		const GeometryRange everything{0, std::numeric_limits<uint32_t>::max()};
		const std::span<const GeometryRange> all(&everything, 1), none;
		std::vector<RayMaterial> worn;
		if (MaterialsDirty) {
			worn = Materials;
			for (RayMaterial &material : worn) {
				for (int32_t *map : {&material.Colour, &material.EmissiveMap})
					*map = Colours.MapOf(*map);
				for (int32_t *map :
					 {&material.Normal, &material.Roughness, &material.Metalness, &material.Packed})
					*map = Data.MapOf(*map);
			}
		}
		rows(MaterialRows, worn, MaterialsDirty ? all : none);
		std::vector<RayEmitter> lights(Lights.size() * 3 + Emitters.size());
		if (LightsDirty) {
			static_assert(sizeof(RayLight) == sizeof(RayEmitter) * 3);
			if (!Lights.empty())
				std::memcpy(
					static_cast<void *>(lights.data()), Lights.data(), Lights.size() * sizeof(RayLight)
				);
			std::copy(Emitters.begin(), Emitters.end(), lights.begin() + ptrdiff_t(Lights.size() * 3));
		}
		rows(LightRows, lights, LightsDirty ? all : none);
		if (!sound) {
			ENGINE_ERROR("ray scene: the device refused a buffer");
			Lost = true;
			return false;
		}
		MaterialsDirty = LightsDirty = false;
		if (sends.empty()) return true;

		size_t total = 0;
		for (const Send &part : sends)
			total += part.Size;
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		info.size = uint32_t(total);
		SDL_GPUTransferBuffer *transfer = total <= std::numeric_limits<uint32_t>::max()
											  ? gpu::CreateTransferBuffer(state.Device, &info)
											  : nullptr;
		auto *mapped = transfer
						   ? static_cast<std::byte *>(SDL_MapGPUTransferBuffer(state.Device, transfer, false))
						   : nullptr;
		if (mapped == nullptr) {
			if (transfer != nullptr) gpu::ReleaseTransferBuffer(state.Device, transfer);
			Lost = true;
			return false;
		}
		uint32_t at = 0;
		for (const Send &part : sends) {
			std::memcpy(mapped + at, part.Bytes, part.Size);
			at += part.Size;
		}
		SDL_UnmapGPUTransferBuffer(state.Device, transfer);
		at = 0;
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		for (const Send &part : sends) {
			const SDL_GPUTransferBufferLocation source{transfer, at};
			const SDL_GPUBufferRegion destination{part.Buffer, part.Offset, part.Size};
			gpu::UploadBuffer(copy, &source, &destination, false, "ray scene");
			at += part.Size;
		}
		SDL_EndGPUCopyPass(copy);
		gpu::ReleaseTransferBuffer(state.Device, transfer);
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
			 {&InstanceNodes, &Instances, &MeshNodes, &Triangles, &Corners, &MaterialRows, &LightRows}) {
			if (buffer->Handle != nullptr) gpu::ReleaseBuffer(device, buffer->Handle);
			*buffer = {};
		}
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
		RayScene &RaySceneOf(RendererAccess::Impl &state, uint64_t id, core::Name name, uint64_t eye) {
			constexpr size_t MOST_WORLDS = 3;
			RayTraceState &rays = RaysOf(state);
			const uint64_t now = ++rays.Uses;
			for (RayTraceState::World &world : rays.Worlds)
				if (world.Id == id && world.Name == name && world.Eye == eye) {
					if (world.Scene->Lost) {
						world.Scene->Release(state.Device);
						world.Scene = std::make_unique<RayScene>();
						world.Scene->Serial = now;
					}
					world.LastUsed = now;
					return *world.Scene;
				}
			if (rays.Worlds.size() >= MOST_WORLDS) {
				const auto oldest = std::min_element(
					rays.Worlds.begin(), rays.Worlds.end(), [](const auto &a, const auto &b) {
						return a.LastUsed < b.LastUsed;
					}
				);
				oldest->Scene->Release(state.Device);
				rays.Worlds.erase(oldest);
			}
			rays.Worlds.push_back({id, eye, now, name, std::make_unique<RayScene>()});
			rays.Worlds.back().Scene->Serial = now;
			return *rays.Worlds.back().Scene;
		}
	}

	RayScene &RaySceneFor(RendererAccess::Impl &state, const View &view) {
		const uint64_t eye = view.EyeRig != 0 ? view.EyeRig : view.EyeHiddenRows.empty() ? 0 : ~0ull;
		return RaySceneOf(state, view.World, view.WorldName, eye);
	}

	RayScene &RaySceneFor(RendererAccess::Impl &state, uint64_t world, core::Name name) {
		return RaySceneOf(state, world, name, 0);
	}

	void ForgetRays(RendererAccess::Impl &state, uint64_t world, core::Name name) {
		if (state.Rays == nullptr) return;
		std::erase_if(state.Rays->Worlds, [&](const RayTraceState::World &held) {
			if (held.Id != world || held.Name != name) return false;
			held.Scene->Release(state.Device);
			return true;
		});
	}

	void RendererAccess::Impl::LoseRays() {
		if (Rays == nullptr) return;
		for (RayTraceState::World &world : Rays->Worlds)
			world.Scene->Lost = true;
		for (auto &[key, picture] : Rays->Pictures)
			picture->Signature = 0;
	}

	void ReleaseRays(RendererAccess::Impl &state) {
		if (state.Rays == nullptr) return;
		RayTraceState &rays = *state.Rays;
		for (RayTraceState::World &world : rays.Worlds)
			world.Scene->Release(state.Device);
		for (RayBatch &batch : rays.Batches)
			ReleaseBatch(state.Device, batch);
		if (rays.Sampler != nullptr) SDL_ReleaseGPUSampler(state.Device, rays.Sampler);
		for (auto &[key, picture] : rays.Pictures)
			ReleasePicture(state.Device, *picture);
		for (SDL_GPUComputePipeline *pipeline :
			 {rays.RayPipeline, rays.TracePipeline, rays.ResolvePipeline, rays.SharesPipeline})
			if (pipeline != nullptr) SDL_ReleaseGPUComputePipeline(state.Device, pipeline);
		state.Rays.reset();
	}
}
