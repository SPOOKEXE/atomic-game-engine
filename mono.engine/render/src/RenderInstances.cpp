// Turning a draw order into draw calls, and the buffers they read.
//
// `DrawSlots` is the inner loop of every pass in the module: it walks a run of
// instance slots, splits it wherever the mesh, the textures or the shader
// change, and issues one call per run. `render/AGENTS.md` states the rule it
// must keep - the runs are split but never sorted, because the blended pass's
// order is back-to-front from the eye and reordering it is the transparency bug
// the sort exists to prevent. Opaque coats are the one exception: they are
// gathered and drawn at the end, see `scatter/CoatDraws.hpp`.

#include "ContentHash.hpp"
#include "DisplayColour.hpp"
#include "RenderTypes.hpp"
#include "RendererState.hpp"
#include "RendererTestHooks.hpp"
#include "bodies/BodyField.hpp"
#include "compute/MeshDeformStage.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "diagnostics/SubmissionTimings.hpp"
#include "diagnostics/VulkanTimestamps.hpp"
#include "groups/InstanceGroups.hpp"
#include "impostor/PartImpostors.hpp"
#include "presentation/GpuDrawPackets.hpp"
#include "resources/PackedMeshDescriptor.hpp"
#include "weather/RainGpu.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/resources/MissingTexture.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/content/TileSets.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace engine::render {

	void Renderer::Impl::RecordVisibilityDraw(uint32_t first, uint32_t count) {
		const uint32_t sceneCount = static_cast<uint32_t>(SceneInstances.size());
		// Scene slots feed shadows, mirrors, portals, and surfaces. The camera
		// rows start after them, so only they describe this view's main output.
		if (first < sceneCount) return;
		// Of a long list only the first few thousand things are observed, and they stand at its
		// front. The places of the others lie scattered and are not worth a look.
		const std::vector<uint32_t> &observed = ObservedRows.Observed;
		const uint32_t end = observed.empty() ? 0 : std::min(observed.back() + 1, sceneCount);
		const std::span<const uint32_t> order(DrawOrder);
		const size_t from = std::min<size_t>(first - sceneCount, order.size());
		for (const uint32_t index : order.subspan(from, std::min<size_t>(count, order.size() - from))) {
			if (index >= end) continue;
			if (const int32_t place = ObservedRows.PlaceOf(index); place >= 0)
				VisibilityWorking.Submitted(place, scene::IsTransparent(SceneInstances[index]));
		}
	}
	void Renderer::Impl::RecordVisibilityCandidate(uint32_t first, uint32_t count) {
		const uint32_t sceneCount = static_cast<uint32_t>(SceneInstances.size());
		if (first < sceneCount) return;
		for (uint32_t slot = first; slot < first + count; slot++) {
			const uint32_t source = slot - sceneCount;
			const uint32_t index = source < DrawOrder.size() ? DrawOrder[source] : sceneCount;
			if (index < SceneInstances.size())
				VisibilityWorking.GpuIndirectCandidate(ObservedRows.PlaceOf(index));
		}
	}

	void Renderer::Impl::RecordVisibilityCandidates(std::span<const scene::DrawInstance> instances) {
		for (const scene::DrawInstance &instance : instances)
			VisibilityWorking.GpuIndirectCandidate(instance);
	}
	SDL_GPUBuffer *Renderer::Impl::EnsureEmptyStorage() {
		if (EmptyStorageBuffer != nullptr) return EmptyStorageBuffer;
		SDL_GPUBufferCreateInfo info{};
		info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
		info.size = 256;
		EmptyStorageBuffer = gpu::CreateBuffer(Device, &info);
		if (EmptyStorageBuffer == nullptr) {
			ENGINE_ERROR("empty instance storage buffer: {}", SDL_GetError());
			return nullptr;
		}
		// A new buffer holds whatever was there before, and a table of nothing has to say so.
		SDL_GPUTransferBufferCreateInfo upload{};
		upload.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		upload.size = info.size;
		SDL_GPUTransferBuffer *const zeros = gpu::CreateTransferBuffer(Device, &upload);
		void *const mapped = zeros != nullptr ? SDL_MapGPUTransferBuffer(Device, zeros, false) : nullptr;
		SDL_GPUCommandBuffer *const command =
			mapped != nullptr ? SDL_AcquireGPUCommandBuffer(Device) : nullptr;
		if (mapped != nullptr) {
			std::memset(mapped, 0, info.size);
			SDL_UnmapGPUTransferBuffer(Device, zeros);
		}
		if (command != nullptr) {
			SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
			const SDL_GPUTransferBufferLocation from{zeros, 0};
			const SDL_GPUBufferRegion to{EmptyStorageBuffer, 0, info.size};
			gpu::UploadBuffer(copy, &from, &to, false, "empty instance storage");
			SDL_EndGPUCopyPass(copy);
			SDL_SubmitGPUCommandBuffer(command);
		} else
			ENGINE_WARN("empty instance storage buffer is not cleared: {}", SDL_GetError());
		if (zeros != nullptr) gpu::ReleaseTransferBuffer(Device, zeros);
		return EmptyStorageBuffer;
	}

	void Renderer::Impl::BindInstanceBuffers(
		SDL_GPURenderPass *pass, SDL_GPUBuffer *indices, SDL_GPUBuffer *instances, SDL_GPUBuffer *skinOffsets
	) {
		DrawEncoder encoder(nullptr, pass, DrawPacketCapture);
		const SDL_GPUBufferBinding vertices{Meshes.Vertices(), 0};
		encoder.VertexBuffers(0, &vertices, 1);

		SDL_GPUBuffer *storage[] = {
			instances != nullptr ? instances : InstanceBuffer,
			indices != nullptr				? indices
			: SecondarySlotPicks != nullptr ? SecondarySlotPicks->Indices
											: InstanceIndexBuffer,
			skinOffsets != nullptr ? skinOffsets : SkinOffsetBuffer,
			JointBuffer,
			Meshes.Attributes(),
			MeshDeform ? MeshDeform->DrawBuffer() : nullptr,
		};
		for (SDL_GPUBuffer *&buffer : storage) {
			if (buffer != nullptr) continue;
			// Without a buffer to stand in, binding a null one would fault in
			// the backend; drawing nothing this pass is the safe answer.
			if (EnsureEmptyStorage() == nullptr) return;
			buffer = EmptyStorageBuffer;
		}
		encoder.VertexStorage(0, storage, 6);
	}

	VertexValues Renderer::Impl::VertexValuesOf(uint32_t slot) const {
		VertexValues values;
		const MaterialValues &material = SlotMaterialValues[slot];
		std::memcpy(values.Parameters, material.Values, sizeof(material.Values));
		values.ParameterState.x = static_cast<float>(material.Mask);
		values.View = {static_cast<float>(std::fmod(AnimationSeconds, 1000.0)), Wind.X, Wind.Z, 0.0f};
		return values;
	}

	const scene::SurfaceShells *Renderer::Impl::ShellsOf(uint32_t slot) const {
		const core::Name shader = SlotShader[slot];
		if (!shader.IsValid() || WireframeMode) return nullptr;
		const auto found = ShaderVariants.find(ShaderVariantKey(shader, SlotShaderOwner[slot]));
		return found != ShaderVariants.end() && found->second.Shells.Count != 0 ? &found->second.Shells
																				: nullptr;
	}

	Renderer::Impl::CoatLook Renderer::Impl::CoatLookOf(const scene::SurfaceShells &shells, uint32_t slot) {
		const float *const values = &SlotMaterialValues[slot].Values[0];
		const auto held = static_cast<uint32_t>(SlotMaterialValues[slot].Mask);
		CoatLook coat{.Shells = &shells, .Height = shells.Height(values, held), .Most = float(shells.Count)};
		const StrandEntry *const entry = StrandEntryOf(slot);
		if (entry == nullptr) return coat;
		coat.Style = &entry->Style;
		coat.Most = entry->Style.Layers;
		const core::Name picture = SlotMaterialTexture0[slot];
		coat.Pictured = picture.IsValid() && !scene::IsStrandStyle(picture.Text());
		if (shells.Points && entry->Stack.Pieces != 0) {
			const auto pieces = std::span(entry->Stack.Feature).first(entry->Stack.Pieces);
			// `ScatterSeen` in engine-scatter.glsl.
			coat.Far =
				SCATTER_TOLD_APART * std::ranges::max(pieces) * shells.PointSize(values, held) * FocalPixels;
		}
		return coat;
	}

	CoatSeen
	Renderer::Impl::CoatSeenOf(const CoatLook &coat, uint32_t slot, const glm::vec3 &eye, bool pointed) {
		CoatSeen seen;
		const std::vector<uint32_t> &residents = SlotAt(ActiveSlot).InstanceIndices;
		if (coat.Height <= 0.0f || ActiveInstanceWorld == nullptr || slot >= residents.size()) return seen;
		const GpuInstance &row = ActiveInstanceWorld->Instances.Row(residents[slot]);
		const core::Vector3 &extent = SlotMesh[slot]->Extent;
		const float reach = glm::length(
			glm::vec3{row.Scale[0], row.Scale[1], row.Scale[2]} * glm::vec3{extent.X, extent.Y, extent.Z}
		);
		const float distance =
			glm::length(glm::vec3{row.Position[0], row.Position[1], row.Position[2]} - eye) - reach;
		seen.Distance = std::max(distance, 0.0f);
		seen.Pixels = coat.Height * FocalPixels / std::max(distance, coat.Height);
		// A layer every pixel and a half: closer ones are not told apart.
		constexpr float LEAST = 0.75f, SPACING = 1.5f;
		// Its pieces are looked for a little before they are needed.
		constexpr float AHEAD = 1.25f;
		seen.Blurred = distance > coat.Far;
		if (seen.Pixels < LEAST || distance > coat.Far * AHEAD) return seen;
		if (pointed) seen.Pieces = PiecesOf(*coat.Shells, slot);
		if (seen.Blurred) {
			seen.Pieces = nullptr;
			return seen;
		}
		seen.Layers = std::clamp(seen.Pixels / SPACING, 1.0f, coat.Most);
		return seen;
	}

	ContentHash Renderer::Impl::LookHashOf(uint32_t slot) const {
		ContentHash hash;
		hash.Add(static_cast<const void *>(SlotMesh[slot]));
		for (const core::Name name :
			 {SlotTexture[slot], SlotShader[slot], SlotMaterialTexture0[slot], SlotMaterialTexture1[slot]})
			hash.Add(uint64_t(name.Id()));
		hash.AddRow(std::to_array(SlotMaterialValues[slot].Values));
		return hash;
	}

	void Renderer::Impl::GatherLod(uint32_t slot, const LodDrawLevel &level, bool simpleShadow) {
		constexpr uint32_t NONE = std::numeric_limits<uint32_t>::max();
		const auto joins = [&](const LodRun &run) {
			return run.Level.Mesh == level.Mesh && run.Level.Texture == level.Texture &&
				   run.Level.Billboard == level.Billboard && run.SimpleShadow == simpleShadow &&
				   SlotMesh[run.Slot] == SlotMesh[slot] &&
				   (slot >= SlotWetness.size() || SlotWetness[run.Slot] == SlotWetness[slot]) &&
				   SlotsLookAlike(run.Slot, slot);
		};
		// Neighbours mostly go together.
		uint32_t run = LodParts.empty() ? NONE : LodParts.back()[0];
		if (run == NONE || !joins(LodRuns[run])) {
			const auto count = static_cast<uint32_t>(LodRuns.size());
			const uint64_t hash = LookHashOf(slot)
									  .Add(static_cast<const void *>(level.Mesh))
									  .Add(uint64_t(simpleShadow))
									  .Value();
			const auto [first, fresh] = LodRunOf.try_emplace(hash, count);
			run = count;
			for (uint32_t at = fresh ? NONE : first->second, last = NONE;; last = at, at = LodRuns[at].Next) {
				if (at == NONE) {
					if (last != NONE) LodRuns[last].Next = count;
					LodRuns.push_back({.Slot = slot, .Level = level, .SimpleShadow = simpleShadow});
					break;
				}
				if (joins(LodRuns[at])) {
					run = at;
					break;
				}
			}
		}
		++LodRuns[run].Count;
		LodParts.push_back({run, level.Row});
	}

	uint32_t Renderer::Impl::CoatedLookFor(uint32_t slot, const scene::SurfaceShells &shells, bool pointed) {
		constexpr uint32_t NONE = std::numeric_limits<uint32_t>::max();
		const auto count = static_cast<uint32_t>(CoatedLooks.size());
		const auto [first, fresh] = CoatedLookOf.try_emplace(LookHashOf(slot).Value(), count);
		if (!fresh) {
			uint32_t last = first->second;
			for (uint32_t look = last; look != NONE; look = CoatedLooks[look].Next) {
				if (SlotsShareRun(CoatedLooks[look].Slot, slot)) return look;
				last = look;
			}
			CoatedLooks[last].Next = count;
		}
		CoatedLooks.push_back({.Slot = slot, .Coat = CoatLookOf(shells, slot), .Pointed = pointed});
		return count;
	}

	const graph::RowBounds *Renderer::Impl::RowsKept() {
		const SceneSlot &slot = SlotAt(ActiveSlot);
		// A mesh bent on the device leaves its row's box, and the row does not say so.
		if (slot.BoundsFrame != FrameCounter || SceneInstances.empty() ||
			(MeshDeform != nullptr && MeshDeform->HasDeformed()))
			return nullptr;
		const bool same = slot.BoundsOf.data() == SceneInstances.data() &&
						  slot.BoundsOf.size() == SceneInstances.size() &&
						  slot.Bounds.Boxes().size() == SceneInstances.size();
		return same ? &slot.Bounds : nullptr;
	}

	void Renderer::Impl::AddBodySlots(std::vector<uint32_t> &slots) const {
		if (Bodies == nullptr) return;
		for (uint32_t slot = 0; slot < std::min(Bodies->SlotCarriers.size(), SceneOrder.size()); ++slot)
			if (Bodies->SlotCarriers[slot] != 0) slots.push_back(slot);
	}

	const Renderer::Impl::StrandEntry *Renderer::Impl::StrandEntryOf(uint32_t slot) {
		for (const core::Name name : {SlotMaterialTexture0[slot], SlotMaterialTexture1[slot]})
			if (name.IsValid() && scene::IsStyleText(name.Text())) {
				const StrandEntry &entry = StrandsOf(name);
				if (entry.Texture != nullptr) return &entry;
			}
		return nullptr;
	}

	const ScatterPoints::Set *Renderer::Impl::PiecesOf(const scene::SurfaceShells &shells, uint32_t slot) {
		if (!shells.Points || test_support::ScatterPointsOff.Armed()) return nullptr;
		const auto &values = SlotMaterialValues[slot];
		const float size = shells.PointSize(&values.Values[0], static_cast<uint32_t>(values.Mask));
		const auto &view = SlotAt(ActiveSlot);
		if (size <= 0.0f || slot >= view.InstanceIndices.size()) return nullptr;
		const uint32_t resident = view.InstanceIndices[slot];
		// A posed mesh is not where its vertices say.
		if (resident < view.SkinOffsets.size() && view.SkinOffsets[resident] != UINT32_MAX) return nullptr;
		const GpuInstance &row = ActiveInstanceWorld->Instances.Row(resident);
		const bool world = shells.PointsOnWorld(&values.Values[0], static_cast<uint32_t>(values.Mask));
		const PiecesAsked asked{
			.Frame = FrameCounter,
			.Mesh = SlotMesh[slot],
			.Scale = {row.Scale[0], row.Scale[1], row.Scale[2]},
			.Size = size,
			.Texts = {SlotMaterialTexture0[slot], SlotMaterialTexture1[slot]}
		};
		// Pieces that lie over the world are those of one part and not of its neighbour.
		if (!world && LastPieces.Frame == asked.Frame && LastPieces.Mesh == asked.Mesh &&
			LastPieces.Scale == asked.Scale && LastPieces.Size == asked.Size &&
			LastPieces.Texts[0] == asked.Texts[0] && LastPieces.Texts[1] == asked.Texts[1])
			return LastPieces.Found;
		for (const core::Name name : asked.Texts) {
			if (!name.IsValid() || !scene::IsScatterStyle(name.Text())) continue;
			const StrandEntry &entry = StrandsOf(name);
			if (!Pieces) Pieces = std::make_shared<ScatterPoints>();
			const ScatterPoints::Set *const found = Pieces->Find(
				*this,
				{.Mesh = *SlotMesh[slot],
				 .Scale = row.Scale,
				 .Place = row.Position,
				 .Turn = UnpackRotation(row.Rotation),
				 .World = world,
				 .Size = size,
				 .Text = name.Id(),
				 .Texels = entry.Texture,
				 .Stack = entry.Stack}
			);
			if (!world) {
				LastPieces = asked;
				LastPieces.Found = found;
			}
			return found;
		}
		return nullptr;
	}

	bool Renderer::Impl::PieceSheetsOf(
		uint32_t slot,
		const ScatterPoints::Set &pieces,
		float height,
		float sight,
		float nearest,
		SDL_GPUTexture *pictures,
		PieceSheets &sheets
	) {
		const core::Name names[2]{SlotMaterialTexture0[slot], SlotMaterialTexture1[slot]};
		const bool second = !names[0].IsValid() || !scene::IsScatterStyle(names[0].Text());
		const core::Name text = names[second ? 1 : 0], worn = names[second ? 0 : 1];
		const core::Name owner = TextureContentOwnerWithFallback(
			worn, SlotContentOwner[slot], SlotImageGraphWorld[slot], SlotImageGraphFallbackWorld[slot]
		);
		if (!PieceShapes) PieceShapes = std::make_shared<ScatterShapes>();
		const ScatterStack &stack = pieces.Stack;
		bool ready = true;
		for (uint32_t kind = 0; kind < stack.Pieces; ++kind) {
			sheets[kind] = nullptr;
			if (pieces.Ends[kind] == (kind == 0 ? 0 : pieces.Ends[kind - 1]) ||
				nearest > stack.Feature[kind] * sight)
				continue;
			const bool pictured = stack.Pictured[kind] && pictures != nullptr;
			sheets[kind] = PieceShapes->Find(
				*this,
				{.Look = stack.Look[kind],
				 .Piece = kind,
				 .Tuft = stack.Tuft[kind],
				 .Texels = StrandsOf(text).Texture,
				 .Height = height,
				 .Tall = stack.Tall[kind],
				 .Pictures = pictured ? pictures : nullptr,
				 .PictureRevision = pictured && worn.IsValid() ? Textures.RevisionOf(worn, owner) : 0,
				 // What is told apart of a piece is half of it, but of a tuft it is a blade.
				 .Pixels = stack.Tuft[kind] ? std::numeric_limits<float>::infinity()
											: 2.0f * stack.Feature[kind] * sight / SCATTER_TOLD_APART /
												  std::max(nearest, 1e-3f)}
			);
			ready = ready && sheets[kind] != nullptr;
		}
		return ready;
	}

	const Renderer::Impl::StrandEntry &Renderer::Impl::StrandsOf(core::Name name) {
		if (const auto held = Strands.find(name.Id()); held != Strands.end()) {
			held->second.Used = FrameCounter;
			return held->second;
		}
		// An editor makes a new text for each step of a slider, so the oldest go again. Those of the
		// picture stay, however many it wears.
		constexpr size_t MOST = 256;
		constexpr uint64_t IDLE_FRAMES = 60;
		if (Strands.size() >= MOST) {
			const auto oldest =
				std::ranges::min_element(Strands, {}, [](const auto &entry) { return entry.second.Used; });
			if (oldest->second.Used + IDLE_FRAMES < FrameCounter) {
				if (oldest->second.Texture != nullptr) gpu::ReleaseTexture(Device, oldest->second.Texture);
				Strands.erase(oldest);
			}
		}
		StrandEntry &entry = Strands[name.Id()];
		entry.Used = FrameCounter;
		std::string problem;
		std::vector<float> texels;
		uint32_t width = 0;
		if (scene::IsScatterStyle(name.Text())) {
			scene::ScatterStyle stack;
			if (scene::ParseScatterStyle(name.Text(), stack, &problem)) {
				texels = scene::ScatterTexels(stack);
				width = scene::SCATTER_TEXELS;
				entry.Stack = ScatterStack::Of(texels);
				entry.Style.Layers = stack.Common.Layers;
				entry.Style.LayerCurve = stack.Common.LayerCurve;
				entry.Style.Fins = stack.Common.Fins;
			}
		} else if (scene::ParseStrandStyle(name.Text(), entry.Style, &problem)) {
			const auto packed = scene::StrandTexels(entry.Style);
			texels.assign(packed.begin(), packed.end());
			width = static_cast<uint32_t>(texels.size() / 4);
		}
		if (texels.empty()) {
			ENGINE_WARN("render: style refused: {}", problem);
			return entry;
		}
		const auto height = static_cast<uint32_t>(texels.size() / 4) / width;
		const auto bytes = static_cast<uint32_t>(texels.size() * sizeof(float));
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D;
		info.format = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
		info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = width;
		info.height = height;
		info.layer_count_or_depth = info.num_levels = 1;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;
		const SDL_GPUTransferBufferCreateInfo staging{
			.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, .size = bytes, .props = 0
		};
		SDL_GPUTexture *const texture = gpu::CreateTexture(Device, &info);
		SDL_GPUTransferBuffer *const transfer = gpu::CreateTransferBuffer(Device, &staging);
		void *const mapped =
			transfer != nullptr ? SDL_MapGPUTransferBuffer(Device, transfer, false) : nullptr;
		// Its own command buffer, submitted ahead of the frame that reads it.
		SDL_GPUCommandBuffer *const command =
			texture != nullptr && mapped != nullptr ? SDL_AcquireGPUCommandBuffer(Device) : nullptr;
		if (mapped != nullptr) {
			std::memcpy(mapped, texels.data(), bytes);
			SDL_UnmapGPUTransferBuffer(Device, transfer);
		}
		if (command != nullptr) {
			SubmissionRange timing(Device, command, "gpu style upload");
			SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
			const SDL_GPUTextureTransferInfo from{transfer, 0, width, height};
			SDL_GPUTextureRegion to{};
			to.texture = texture;
			to.w = width;
			to.h = height;
			to.d = 1;
			gpu::UploadTexture(copy, &from, &to, false, bytes, "styles");
			SDL_EndGPUCopyPass(copy);
			timing.End();
			SDL_SubmitGPUCommandBuffer(command);
			entry.Texture = texture;
		} else if (texture != nullptr) {
			gpu::ReleaseTexture(Device, texture);
		}
		if (transfer != nullptr) gpu::ReleaseTransferBuffer(Device, transfer);
		return entry;
	}

	uint32_t Renderer::Impl::DrawSlots(
		SDL_GPUCommandBuffer *command,
		SDL_GPURenderPass *pass,
		uint32_t first,
		uint32_t count,
		const LightingUniforms *lighting,
		SDL_GPUTexture *shadow,
		SDL_GPUSampler *shadowSampler,
		SDL_GPUTexture *surface,
		SDL_GPUSampler *surfaceSampler,
		uint64_t tagFilter,
		uint64_t &triangles,
		const IndirectPhase *indirect,
		SlotSelection selection,
		VisibilityPass visibilityPass,
		core::Name weatherPipeline
	) {
		if (count == 0 || first + count > SlotMesh.size()) {
			return 0;
		}

		// **Nine call sites and three of them were outside every span.** This is
		// where a pass turns its slot range into draw calls, so it is the CPU
		// cost of recording geometry - the thing a frame graph is being read to
		// find. Named here rather than at each caller, which is what stops the
		// tenth caller from being the one that forgets.
		ENGINE_PROFILE_CAT("draw slots", core::ProfileCategory::Render);
		DrawEncoder encoder(command, pass, DrawPacketCapture);

		const SlotPicks *const picks = indirect == nullptr ? SecondarySlotPicks : nullptr;
		if (picks != nullptr && first + count > picks->End) return 0;
		// How many picked slots lie before one. The walk goes forward, so the last answer is a
		// few steps from the next, and a hundred thousand slots that were not picked are none.
		size_t pickedBefore = 0;
		const auto picksBefore = [&](uint32_t slot) {
			const std::span<const uint32_t> slots = picks->Slots;
			if (pickedBefore == 0)
				pickedBefore = size_t(std::ranges::lower_bound(slots, slot) - slots.begin());
			while (pickedBefore < slots.size() && slots[pickedBefore] < slot)
				++pickedBefore;
			while (pickedBefore > 0 && slots[pickedBefore - 1] >= slot)
				--pickedBefore;
			return uint32_t(pickedBefore);
		};
		// How many rows of the bound index stream some slots draw, and where the first one is.
		const auto rowsOf = [&](uint32_t slot, uint32_t run) {
			if (picks == nullptr) return run;
			const uint32_t before = picksBefore(slot);
			return picksBefore(slot + run) - before;
		};
		const auto rowAt = [&](uint32_t slot) {
			return picks == nullptr ? slot : picks->First + picksBefore(slot);
		};
		// The next slot from one on that draws anything, or the end.
		const auto nextDrawn = [&](uint32_t slot) {
			if (picks == nullptr) return slot;
			const uint32_t before = picksBefore(slot);
			return before < picks->Slots.size() ? std::min(picks->Slots[before], first + count)
												: first + count;
		};

		uint32_t calls = 0;

		// The neighbouring slots drawn last, which are noted together.
		uint32_t shownFirst = first, shownEnd = first;
		const auto noteShown = [&](uint32_t slot, uint32_t run) {
			// A mesh of several materials draws the same slots again.
			if (slot >= shownFirst && slot + run <= shownEnd) return;
			if (slot != shownEnd) {
				RecordVisibilityDraw(shownFirst, shownEnd - shownFirst);
				shownFirst = slot;
			}
			shownEnd = slot + run;
		};

		// Which slot-run and which draw argument the walk is at, for the
		// indirect phases. Argument order **is** walk order - the builder in
		// the upload path walks the same slots with the same predicate, so an
		// index here names the entry it wrote there.
		uint32_t slotRun = 0;
		uint32_t argument = 0;

		// What the pass bound before this call, so it can be put back.
		//
		// **Restored rather than left**, because a caller issues several
		// `DrawSlots` in one pass and every one of them assumes the pass's own
		// pipeline is bound. A run that ended on a variant would hand the next
		// call somebody else's fragment shader.
		const TargetPipeline base = ActivePipeline;
		const bool hold = HoldDrawPipelines && DrawPacketCapture == nullptr;
		TargetPipeline bound = hold && HeldDrawPipeline != nullptr ? HeldDrawPipeline : base;
		const WeatherGpuGeneration *cloudGeneration =
			ActiveInstanceWorld ? WeatherFieldOf(ActiveInstanceWorld->Id, weatherPipeline) : nullptr;
		const auto *cloudLighting =
			cloudGeneration != nullptr ? cloudGeneration->Shadows.LightingFor(command) : nullptr;
		const SDL_GPUTextureSamplerBinding cloudMap{
			cloudLighting && lighting && lighting->CloudShadow.Receiver.w != 0 &&
					cloudGeneration->Shadows.Texture
				? cloudGeneration->Shadows.Texture
				: FallbackTexture,
			WeatherSampler
		};
		encoder.FragmentSamplers(15, &cloudMap, 1);
		SDL_GPUBuffer *const crowns = CrownRowsBound();
		encoder.FragmentStorage(0, &crowns, 1);
		const bool layerPass = base == TransparentLayerPipeline || base == TransparentLayerColourPipeline ||
							   base == PackedTransparentLayerPipeline ||
							   base == PackedTransparentLayerColourPipeline;
		SDL_GPUTexture *const takes = visibilityPass == VisibilityPass::MainCamera ? ClearTakes : nullptr;
		const SDL_GPUTextureSamplerBinding reserved[2]{
			{takes != nullptr ? takes : FallbackTexture, OverlaySampler},
			{takes != nullptr && HazeBefore != nullptr ? HazeBefore : FallbackTexture, Textures.Sampler()}
		};
		if (!layerPass) encoder.FragmentSamplers(13, reserved, 2);
		// An authored surface reads its part's `SurfaceWetness` state at 13 and
		// the rain map at 14 (engine/wet, engine/rain); the engine's own
		// pipelines hold plain stand-ins there, so the two are swapped as the
		// pipeline changes. No authored variant draws in a layer pass.
		bool rainBound = false;
		const RainWorld *rain = ActiveRain;
		SDL_GPUTexture *const rainMap =
			rain != nullptr && rain->Valid && rain->Depth != nullptr ? rain->Depth : FallbackTexture;
		SDL_GPUSampler *const rainSampler = ShadowSampler != nullptr ? ShadowSampler : OverlaySampler;
		const auto packedPipeline = [&](const TargetPipeline &native) {
			if (native == OpaquePipeline) return EnsureDeferredPipeline(PackedOpaquePipeline, ActiveFormats);
			if (native == ForwardPipeline)
				return EnsureDeferredPipeline(PackedForwardPipeline, ActiveFormats);
			if (native == TransparentPipeline)
				return EnsureDeferredPipeline(PackedTransparentPipeline, ActiveFormats);
			if (native == WireframeOpaquePipeline)
				return EnsureDeferredPipeline(PackedWireframeOpaquePipeline, ActiveFormats);
			if (native == WireframeTransparentPipeline)
				return EnsureDeferredPipeline(PackedWireframeTransparentPipeline, ActiveFormats);
			if (native == HdrOpaquePipeline)
				return EnsureDeferredPipeline(PackedHdrOpaquePipeline, ActiveFormats);
			if (native == HdrTransparentPipeline)
				return EnsureDeferredPipeline(PackedHdrTransparentPipeline, ActiveFormats);
			if (native == HdrWireframeOpaquePipeline)
				return EnsureDeferredPipeline(PackedHdrWireframeOpaquePipeline, ActiveFormats);
			if (native == HdrWireframeTransparentPipeline)
				return EnsureDeferredPipeline(PackedHdrWireframeTransparentPipeline, ActiveFormats);
			if (native == GBufferPipeline)
				return EnsureDeferredPipeline(PackedGBufferPipeline, ActiveFormats);
			if (native == GBufferTransparentPipeline)
				return EnsureDeferredPipeline(PackedGBufferTransparentPipeline, ActiveFormats);
			if (native == WireframeGBufferPipeline)
				return EnsureDeferredPipeline(PackedWireframeGBufferPipeline, ActiveFormats);
			if (native == DepthPeelPipeline)
				return EnsureDeferredPipeline(PackedDepthPeelPipeline, ActiveFormats);
			if (native == ShadowPipeline)
				return EnsureDeferredPipeline(PackedMeshShadowPipeline, ActiveFormats);
			if (native == TransparentLayerPipeline) return PackedTransparentLayerPipeline;
			if (native == TransparentLayerColourPipeline) return PackedTransparentLayerColourPipeline;
			for (size_t mode = 0; mode < InstanceMaskPipelines.size(); ++mode)
				if (native != nullptr && native == InstanceMaskPipelines[mode])
					return PackedInstanceMaskPipelines[mode];
			if (native != nullptr && native == VelocityPipeline) return PackedVelocityPipeline;
			if (native != nullptr && PartImpostorDraws != nullptr && native == PartImpostorDraws->Bake())
				return PartImpostorDraws->PackedBake();
			return TargetPipeline{};
		};
		bool slotFourPacked = false;
		// Of the packed mesh bound last.
		PackedMeshDescriptor packedDescriptor{};
		// Whether the pipeline `bindMesh` last chose is an authored shader's.
		bool authoredPipeline = false;
		// Whether the pass asks for places alone. A deformed part finds its places by its vertices'
		// own numbers.
		bool placesOnly = false;
		const bool deforms = MeshDeform != nullptr && MeshDeform->HasDeformed();
		// The vertex uniform slot a deforming surface's values go to, or -1.
		int vertexValuesSlot = -1;
		// Which authored texture slots the bound shader reads as arrays.
		uint8_t arraySlots = 0;
		const auto bindMesh = [&](const MeshEntry &mesh,
								  const TargetPipeline &native,
								  const core::Name &shader,
								  core::Name owner,
								  uint32_t &materialSamplerCount,
								  bool twoSided,
								  bool simpleShadow) {
			TargetPipeline want = native;
			bool authoredMaterial = native != base;
			if (mesh.Packed) {
				const TargetPipeline variant =
					WireframeMode ? TargetPipeline{} : PackedVariantFor(shader, owner);
				want = variant != nullptr ? variant : packedPipeline(base);
				authoredMaterial = variant != nullptr;
			}
			placesOnly = simpleShadow && !authoredMaterial && base == ShadowPipeline;
			if (placesOnly)
				want = mesh.Packed ? EnsureDeferredPipeline(PackedMeshSolidShadowPipeline, ActiveFormats)
								   : SolidShadowPipeline;
			if (want == nullptr) return false;
			if (twoSided)
				if (const TargetPipeline twin = TwoSidedFor(want, ActiveFormats)) want = twin;
			// The binding count comes from the pipeline that was actually selected.
			// A valid authored name can still fall back for packed meshes, LODs, or
			// a pass family without a matching variant. Those pipelines are engine
			// PBR pipelines; forward and wireframe surface passes also declare
			// the two refraction samplers.
			const bool surfaceShader =
				native == OpaquePipeline || native == TransparentPipeline || native == HdrOpaquePipeline ||
				native == HdrTransparentPipeline || native == WireframeOpaquePipeline ||
				native == WireframeTransparentPipeline || native == HdrWireframeOpaquePipeline ||
				native == HdrWireframeTransparentPipeline || native == ForwardPipeline ||
				native == TransparentLayerPipeline || native == TransparentLayerColourPipeline;
			authoredPipeline = authoredMaterial;
			materialSamplerCount = authoredMaterial || surfaceShader ? 13u : 12u;
			vertexValuesSlot = -1;
			arraySlots = 0;
			if (authoredMaterial && shader.IsValid()) {
				const auto found = ShaderVariants.find(ShaderVariantKey(shader, owner));
				// After the frame block, and after the packed descriptor on a packed mesh.
				if (found != ShaderVariants.end() && found->second.Moves)
					vertexValuesSlot = mesh.Packed ? 2 : 1;
				if (found != ShaderVariants.end()) arraySlots = found->second.ArraySlots;
			}
			if (want != bound) {
				encoder.Pipeline(Graphics.For(want, ActiveFormats));
				bound = want;
			}
			// Slot 4 is the shader channel table for the full vertex format and the
			// packed bytes for a packed mesh, so it follows the mesh kind.
			if (!mesh.Packed) {
				if (slotFourPacked) {
					SDL_GPUBuffer *attributes = Meshes.Attributes();
					if (attributes == nullptr) return false;
					encoder.VertexStorage(4, &attributes, 1);
					slotFourPacked = false;
				}
				return true;
			}
			SDL_GPUBuffer *packed = Meshes.PackedVertices();
			if (packed == nullptr) return false;
			encoder.VertexStorage(4, &packed, 1);
			slotFourPacked = true;
			packedDescriptor = PackedMeshDescriptor::Of(mesh);
			encoder.VertexUniform(1, &packedDescriptor, sizeof(packedDescriptor));
			return true;
		};
		const auto resetShadowUniforms = [&] {
			const SDL_GPUTextureSamplerBinding defaultSampler{
				Textures.Default() != nullptr ? Textures.Default() : FallbackTexture,
				Textures.Sampler(),
			};
			encoder.FragmentSamplers(0, &defaultSampler, 1);
			const ShadowUniforms defaultUniforms;
			encoder.FragmentUniform(0, &defaultUniforms, sizeof(defaultUniforms));
		};
		bool shadowUniformsDirty = false;
		if (lighting == nullptr) {
			resetShadowUniforms();
		}

		// The material names one draw binds. A UDIM slot is drawn once per tile, and
		// each tile's draw names that tile's textures here in place of the set.
		struct SlotNames {
			core::Name Colour, Normal, Roughness, Occlusion, Height, Metalness, Emissive, PackedPbr,
				Material0, Material1, Scatter;
			bool operator==(const SlotNames &) const = default;
		};
		// What a draw's names stand for. Neighbouring runs mostly differ by their mesh alone,
		// and nothing comes into the tables or leaves them while a pass is recorded, so the
		// last answer serves until a name or an owner is another.
		struct WornMaterial {
			SlotNames Names;
			core::Name Owner, World, AuthoredWorld;
			uint8_t Arrays = 0;
			bool Known = false;
			// The colour map is the missing marker.
			bool Absent = false;
			SDL_GPUTexture *Colour = nullptr, *Normal = nullptr, *Roughness = nullptr, *Occlusion = nullptr,
						   *Height = nullptr, *Metalness = nullptr, *Emissive = nullptr, *Material0 = nullptr,
						   *Material1 = nullptr, *PackedPbr = nullptr, *Scatter = nullptr;
			FlipbookCell Cell = {};
		} lastWorn;
		const auto wornBy = [&](const SlotNames &names, uint32_t slot) -> const WornMaterial & {
			const core::Name owner = SlotContentOwner[slot];
			const core::Name world = SlotImageGraphWorld[slot];
			const core::Name authoredWorld = SlotImageGraphFallbackWorld[slot];
			if (lastWorn.Known && lastWorn.Arrays == arraySlots && lastWorn.Owner == owner &&
				lastWorn.World == world && lastWorn.AuthoredWorld == authoredWorld && lastWorn.Names == names)
				return lastWorn;
			const auto ownerOf = [&](core::Name name) {
				return TextureContentOwnerWithFallback(name, owner, world, authoredWorld);
			};
			lastWorn = {
				.Names = names,
				.Owner = owner,
				.World = world,
				.AuthoredWorld = authoredWorld,
				.Arrays = arraySlots,
				.Known = true
			};
			// **The default, not the fallback texel, and not "do not
			// sample".** A drawable naming no texture is not a drawable with
			// nothing to draw - it is one made of the engine's default
			// material, which `DefaultTexture.hpp` says is a real sheet of
			// white plastic. So the slot always has content and the shader
			// always samples it; what used to be the "no texture" branch is
			// now the case where `Material = None` means something.
			//
			// **And naming a texture that is not here is a third case, not
			// the first one again.** A part that asked for a sheet the table
			// does not hold gets the purple checkerboard, because "nobody
			// textured this" and "this asked for something that never
			// arrived" are different facts and only one of them is finished.
			// The same split `scene::KeepLoaded` makes for geometry.
			//
			// **A sheet still on its way is the first case, not the third**,
			// which is `D00107` closed: the marker now means *nothing is
			// coming*. `ChooseTexture` is the rule and carries the argument;
			// it is a free function so a suite can state it without a
			// device.
			const core::Name textureOwner = ownerOf(names.Colour);
			SDL_GPUTexture *const found = Textures.FindWorn(names.Colour, textureOwner);
			const TextureChoice choice = ChooseTexture(
				found != nullptr, names.Colour.IsValid(), AwaitingTexture(names.Colour, textureOwner)
			);

			// **Untextured draws the default and not the named image**, and
			// it is one substitution rather than a second pipeline family
			// because a texture is a *binding* and a fill mode is not -
			// `WireframeMode` had to become pipelines and this does not.
			// What it is for is the collider view: a collision shape drawn
			// over a textured scene is a wireframe over a photograph, and
			// nothing about the shape is legible in it.
			lastWorn.Colour = UntexturedMode					 ? Textures.Default()
							  : choice == TextureChoice::Named	 ? found
							  : choice == TextureChoice::Missing ? Textures.Missing()
																 : Textures.Default();
			lastWorn.Absent = !UntexturedMode && choice == TextureChoice::Missing;

			const auto dataMap = [&](core::Name name) {
				if (UntexturedMode) {
					// The data maps go with it. A normal map on a flat white
					// surface is the one that still reads, and reading it is
					// exactly what makes a shape hard to see.
					return static_cast<SDL_GPUTexture *>(nullptr);
				}
				const core::Name mapOwner = ownerOf(name);
				SDL_GPUTexture *foundMap = Textures.FindWorn(name, mapOwner);
				if (foundMap != nullptr) {
					return foundMap;
				}
				if (name.IsValid() && !AwaitingTexture(name, mapOwner)) {
					return Textures.Missing();
				}
				return static_cast<SDL_GPUTexture *>(nullptr);
			};

			lastWorn.Normal = dataMap(names.Normal);
			lastWorn.Roughness = dataMap(names.Roughness);
			lastWorn.Occlusion = dataMap(names.Occlusion);
			lastWorn.Height = dataMap(names.Height);
			lastWorn.Metalness = dataMap(names.Metalness);
			lastWorn.Emissive = dataMap(names.Emissive);
			// A map that is not here counts as white. The marker's stripes would sparkle.
			if (names.Scatter.IsValid() && !UntexturedMode)
				lastWorn.Scatter = Textures.FindWorn(names.Scatter, ownerOf(names.Scatter));
			// An authored shader's own textures take the two slots the engine's
			// refraction uses, which no authored shader reads.
			// An array slot reads a `layers:` set and nothing else; a plain slot
			// never reads one.
			const auto materialMap = [&](const core::Name &name, bool array) -> SDL_GPUTexture * {
				if (name.IsValid() && scene::IsStyleText(name.Text()))
					return array ? nullptr : StrandsOf(name).Texture;
				const bool layered = scene::IsLayerSet(name.Text());
				if (!array) return layered ? nullptr : dataMap(name);
				if (!layered) return nullptr;
				return LayeredTexture(name, owner, ownerOf);
			};
			lastWorn.Material0 = materialMap(names.Material0, (arraySlots & 1u) != 0);
			lastWorn.Material1 = materialMap(names.Material1, (arraySlots & 2u) != 0);
			// A missing packed map must leave each semantic on its legacy map or
			// scalar. Treating the missing marker as data would overwrite all of
			// them with magenta-channel values.
			lastWorn.PackedPbr = Textures.FindWorn(names.PackedPbr, ownerOf(names.PackedPbr));
			lastWorn.Cell = Textures.CellOf(names.Colour, AnimationSeconds, textureOwner);
			return lastWorn;
		};
		// How many layers over the skin the next draws of a shelled surface take, or 0, and
		// the variant whose fins they add, with the row those start at.
		float shellLayers = 0.0f;
		// How they are spaced, and `View.w` of the fins; see `RaiseFin` in fin-corner.glsl.
		float layerCurve = 0.0f, finValues = 0.0f;
		const ShaderVariant *fins = nullptr;
		uint32_t finInstance = 0;
		// Whether the next draws take their rows from `finInstance` on in the stream of `Coats`.
		bool gathered = false;
		// The pieces the slices of a scattered part show, each a quad of its own, and the
		// variant that draws them until they stand. Null for a coat the slices cut out of the
		// mesh.
		const ScatterPoints::Set *pieces = nullptr;
		const ShaderVariant *pieceShader = nullptr;
		// `CoatSeen::Blurred` of the next draws.
		bool coatBlurred = false;
		// How tall the coat of pieces is in metres and in pixels where it is nearest, how far that
		// is, how many metres a length of 1 is, how far round its standing quads reach, and the most
		// slices a piece gets.
		float pieceHeight = 0.0f, piecePixels = 0.0f, pieceNearest = 0.0f, pieceSize = 1.0f,
			  pieceRound = 0.0f, pieceLayers = 0.0f;
		const bool blended =
			ActiveFamily == PipelineFamily::Transparent || ActiveFamily == PipelineFamily::HdrTransparent;
		// One draw for one range of one mesh, over `run` consecutive instances. A
		// nonzero udimTile discards fragments outside that tile (see udim.glsl).
		const auto emitOne = [&](const MeshRange &range,
								 const SlotNames &names,
								 float udimTile,
								 bool firstTile,
								 const std::array<float, 4> &colour,
								 uint32_t slot,
								 uint32_t run,
								 bool simpleShadow,
								 uint32_t materialSamplerCount,
								 SDL_GPUBuffer *forcedArguments,
								 uint32_t forcedArgument,
								 bool tallyTriangles) {
			if (range.IndexCount == 0) {
				return;
			}
			const WetnessEntry *const wetness = Rain && slot < SlotWetness.size() && SlotWetness[slot] != 0
													? Rain->Find(WetnessOwnerOf(slot), SlotWetness[slot])
													: nullptr;
			if (lighting == nullptr && simpleShadow && shadowUniformsDirty) {
				resetShadowUniforms();
				shadowUniformsDirty = false;
			}
			VertexValues vertexValues;
			// Each layer knows where the next one over it stands, 2 for none, and so whether that hides it.
			const auto pushVertexValues = [&](float layer, float above = 2.0f) {
				vertexValues.View.w = layer;
				vertexValues.ParameterState.y = above;
				encoder.VertexUniform(
					static_cast<uint32_t>(vertexValuesSlot), &vertexValues, sizeof(vertexValues)
				);
			};
			if (vertexValuesSlot >= 0) {
				vertexValues = VertexValuesOf(slot);
				// The motion image takes what stands anywhere in the coat from its outermost
				// layer, which lies in front of all of it.
				pushVertexValues(
					ActiveFamily == PipelineFamily::Velocity && ShellsOf(slot) != nullptr ? 1.0f : 0.0f
				);
			}
			const core::Name &texture = names.Colour;
			PieceSheets sheets{};
			bool baked = false;
			bool sheetsFirst = true;
			// The shader's own two textures, for what follows a draw that had others there.
			SDL_GPUTextureSamplerBinding own[2]{};

			if (lighting != nullptr) {
				const WornMaterial &look = wornBy(names, slot);
				if (pieceShader != nullptr) {
					sheetsFirst = scene::IsScatterStyle(SlotMaterialTexture0[slot].Text());
					baked = PieceSheetsOf(
						slot,
						*pieces,
						pieceHeight / pieceSize,
						SCATTER_TOLD_APART * pieceSize * FocalPixels,
						pieceNearest,
						sheetsFirst ? look.Material1 : look.Material0,
						sheets
					);
				}
				if (!baked) {
					// The slices look the pieces up themselves until their pictures are there.
					pieces = nullptr;
					pieceShader = nullptr;
					if (pieceHeight > 0.0f) fins = nullptr;
				}
				SDL_GPUTexture *const height = look.Height;
				SDL_GPUTexture *const packedPbr = look.PackedPbr;
				// It lies where glass reads what is behind it. Glass scatters by its numbers alone.
				SDL_GPUTexture *const scatterMap =
					SlotTransmissionFactor[slot] > 0.0f || authoredPipeline ? nullptr : look.Scatter;
				const bool pixelated = SlotResample[slot] == scene::SurfaceResampleMode::Pixelated;
				const auto worn = [&](SDL_GPUTexture *map) -> SDL_GPUTextureSamplerBinding {
					return {
						map != nullptr ? map : FallbackTexture,
						pixelated ? Textures.PixelSampler() : Textures.SamplerFor(map, MaterialMipBias),
					};
				};
				SDL_GPUSampler *const fallbackSampler =
					surfaceSampler != nullptr ? surfaceSampler : Textures.Sampler();
				SDL_GPUSampler *const sampledShadowSampler =
					shadowSampler != nullptr ? shadowSampler : fallbackSampler;
				SDL_GPUSampler *const sampledBeamSampler =
					ShadowSampler != nullptr ? ShadowSampler : sampledShadowSampler;

				// **The fallback texel is bound rather than the binding being
				// skipped** for data maps, because a sampler a pipeline
				// declares must have something in it - an unbound one is
				// undefined behaviour on some backends and a validation error on
				// others. Those two are genuinely absent features rather than
				// defaulted ones, and their uniform flags still say so.
				// **A fourth sampler for the beams**, bound from the member
				// rather than passed in: which holes transport a shadow is a
				// property of the frame and not of one draw, and threading it
				// through would put it in a signature five passes call.
				const SDL_GPUTextureSamplerBinding samplers[] = {
					{shadow != nullptr ? shadow : FallbackTexture, sampledShadowSampler},
					{surface != nullptr ? surface : FallbackTexture, fallbackSampler},
					worn(look.Colour),
					{BeamTexture != nullptr ? BeamTexture : FallbackTexture, sampledBeamSampler},
					worn(look.Normal),
					worn(look.Roughness),
					worn(look.Occlusion),
					worn(look.Emissive),
					worn(height),
					worn(look.Metalness),
					worn(packedPbr),
					scatterMap != nullptr
						? worn(scatterMap)
						: SDL_GPUTextureSamplerBinding{RefractionTexture != nullptr ? RefractionTexture : FallbackTexture, RefractionSampler != nullptr ? RefractionSampler : fallbackSampler},
					{RefractionGuardTexture != nullptr ? RefractionGuardTexture : FallbackTexture,
					 RefractionSampler != nullptr ? RefractionSampler : fallbackSampler},
				};
				if (authoredPipeline) {
					SDL_GPUTextureSamplerBinding authored[13];
					std::copy(std::begin(samplers), std::begin(samplers) + 11, authored);
					const auto standIn = [&](uint8_t bit) {
						SDL_GPUTexture *array =
							(arraySlots & bit) != 0 ? EnsureFallbackArrayTexture() : nullptr;
						return array != nullptr ? array : FallbackTexture;
					};
					authored[11] = worn(look.Material0 != nullptr ? look.Material0 : standIn(1));
					authored[12] = worn(look.Material1 != nullptr ? look.Material1 : standIn(2));
					encoder.FragmentSamplers(0, authored, 13);
					std::copy(authored + 11, authored + 13, own);
					if (!layerPass) {
						SDL_GPUTexture *array = EnsureFallbackArrayTexture();
						SDL_GPUTexture *state =
							wetness != nullptr && wetness->State != nullptr ? wetness->State : array;
						const SDL_GPUTextureSamplerBinding rained[2]{
							{state != nullptr ? state : FallbackTexture, Textures.Sampler()},
							{rainMap, rainSampler},
						};
						encoder.FragmentSamplers(13, rained, 2);
						rainBound = true;
					}
				} else {
					encoder.FragmentSamplers(0, samplers, materialSamplerCount);
					if (rainBound) {
						encoder.FragmentSamplers(13, reserved, 2);
						rainBound = false;
					}
				}

				LightingUniforms uniforms = *lighting;
				if (uniforms.CloudShadow.Receiver.w != 0)
					uniforms.CloudShadow = cloudLighting ? *cloudLighting : WeatherShadowLightingUniforms{};

				// **The marker arrives as itself, so the base colour stops
				// applying to it.** Every other texture here is modulated by the
				// material's colour, which is what makes one grey sheet serve a
				// whole palette - but a magenta check multiplied by a dark red
				// part is a dark pattern that reads as somebody's intent. A
				// marker that can be tinted into looking deliberate is not a
				// marker.
				const std::array<float, 4> tint =
					look.Absent ? std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f} : colour;
				uniforms.BaseColour = glm::vec4{tint[0], tint[1], tint[2], tint[3]};
				uniforms.Surface = glm::vec4{
					look.Colour != nullptr ? 1.0f : 0.0f,
					0.0f,
					height != nullptr || (packedPbr != nullptr && SlotPackedPbrChannels[slot].z < 4.0f)
						? 1.0f
						: 0.0f,
					0.04f,
				};
				uniforms.Material = glm::vec4{
					look.Normal != nullptr ? 1.0f : 0.0f,
					look.Roughness != nullptr ? 1.0f : 0.0f,
					look.Occlusion != nullptr ? 1.0f : 0.0f,
					look.Emissive != nullptr ? 1.0f : 0.0f,
				};
				uniforms.MaterialExtra = glm::vec4{
					look.Metalness != nullptr ? 1.0f : 0.0f,
					packedPbr != nullptr ? 1.0f : 0.0f,
					SlotSpecularFactor[slot],
					SlotTransmissionFactor[slot]
				};
				uniforms.PackedPbrChannels = SlotPackedPbrChannels[slot];
				const auto &materialValues = SlotMaterialValues[slot];
				std::memcpy(uniforms.Parameters, materialValues.Values, sizeof(materialValues.Values));
				uniforms.ParameterState = glm::vec4{
					static_cast<float>(materialValues.Mask),
					look.Material0 != nullptr ? 1.0f : 0.0f,
					look.Material1 != nullptr ? 1.0f : 0.0f,
					pieces != nullptr || coatBlurred ? 1.0f : 0.0f
				};
				uniforms.Transmission = glm::vec4{
					SlotIndexOfRefraction[slot],
					SlotThickness[slot],
					RefractionGuardTexture == nullptr ? 0.0f
					: RefractionGuardTraced			  ? 2.0f
													  : 1.0f,
					RefractionTexture == nullptr ? 1.0f
					: takes != nullptr && !StandsForMany(*this, slot)
						? (HazeBefore != nullptr ? -2.0f : -1.0f)
					: look.Colour == Textures.Default() ? 0.25f
														: 0.0f
				};
				uniforms.Scatter = glm::vec4{SlotScatter[slot], scatterMap != nullptr ? 1.0f : 0.0f};
				if (rain != nullptr) {
					uniforms.RainMapX = rain->Rows[0];
					uniforms.RainMapY = rain->Rows[1];
					uniforms.RainMapZ = rain->Rows[2];
					uniforms.Rain = glm::vec4{rain->Falling.X, rain->Falling.Y, rain->Falling.Z, rain->Rate};
					uniforms.RainState = glm::vec4{
						rain->Exposed.Film,
						rain->Exposed.Soak,
						rain->Valid ? 1.0f / static_cast<float>(RAIN_MAP_RESOLUTION) : 0.0f,
						rain->DepthUnitsPerMetre
					};
				}
				if (wetness != nullptr && wetness->State != nullptr) {
					uniforms.Wetness = glm::vec4{
						wetness->Settings.Porosity,
						wetness->Settings.Bead,
						1.0f + wetness->Settings.AgeTime,
						static_cast<float>(wetness->Width / std::max(wetness->Height, 1u))
					};
					const auto fluid = [](const core::Color3 &color, float gloss) {
						return glm::vec4{color.R, color.G, color.B, gloss};
					};
					uniforms.FreshFluid = fluid(wetness->Settings.Color, wetness->Settings.Gloss);
					uniforms.AgedFluid = fluid(wetness->Settings.AgedColor, wetness->Settings.AgedGloss);
				}

				// **The cell is per draw, not per instance**, which is the whole
				// simplification: a sheet plays on the clock rather than on
				// anything an entity carries, so every part showing one GIF shows
				// the same frame. A per-instance phase is a real feature and is a
				// different one - `effects::FlipbookLayout` already has it for
				// particles, where the cell is a function of a particle's age.
				uniforms.Flipbook =
					glm::vec4{look.Cell.Scale, look.Cell.OffsetU, look.Cell.OffsetV, udimTile};

				// **The clock is stamped here and the effect arrives from the
				// caller.** Which effect is a fact about the surface being
				// sampled; what time it is, is a fact about the frame, and this
				// is the one place that already holds it.
				//
				// Wrapped rather than passed whole: a `float` a session old has
				// lost the precision these effects step by, and a scan line that
				// coarsens over an afternoon is a bug nobody would reproduce.
				uniforms.Mirror.y = static_cast<float>(std::fmod(AnimationSeconds, 1000.0));

				encoder.FragmentUniform(0, &uniforms, sizeof(uniforms));
			} else if (!simpleShadow) {
				// Depth only, with the colour map bound so a clipped surface casts
				// its authored silhouette. Needs only the compact shadow block
				// rather than all lighting.
				const core::Name textureOwner = TextureContentOwnerWithFallback(
					texture,
					SlotContentOwner[slot],
					SlotImageGraphWorld[slot],
					SlotImageGraphFallbackWorld[slot]
				);
				SDL_GPUTexture *const found = Textures.FindWorn(texture, textureOwner);
				const TextureChoice choice = ChooseTexture(
					found != nullptr, texture.IsValid(), AwaitingTexture(texture, textureOwner)
				);
				SDL_GPUTexture *const sampled = choice == TextureChoice::Named	   ? found
												: choice == TextureChoice::Missing ? Textures.Missing()
																				   : Textures.Default();
				const SDL_GPUTextureSamplerBinding sampler{
					sampled != nullptr ? sampled : FallbackTexture,
					SlotResample[slot] == scene::SurfaceResampleMode::Pixelated
						? Textures.PixelSampler()
						: Textures.SamplerFor(sampled),
				};
				encoder.FragmentSamplers(0, &sampler, 1);

				ShadowUniforms uniforms;
				uniforms.Material.x = colour[3];
				const FlipbookCell cell = Textures.CellOf(texture, AnimationSeconds, textureOwner);
				uniforms.Flipbook = glm::vec4{cell.Scale, cell.OffsetU, cell.OffsetV, udimTile};
				encoder.FragmentUniform(0, &uniforms, sizeof(uniforms));
				shadowUniformsDirty = true;
			}

			const auto issue = [&] {
				if (forcedArguments != nullptr) {
					encoder.Indirect(
						forcedArguments,
						forcedArgument * static_cast<uint32_t>(sizeof(SDL_GPUIndexedIndirectDrawCommand)),
						1
					);
				} else if (indirect != nullptr) {
					// The counts live on the GPU. `run` here is the phase's upper
					// bound, so the triangle tally can only overcount what the
					// cull discarded - an estimate is honest for a number whose
					// exact value never comes back to the CPU.
					encoder.Indirect(
						indirect->Arguments,
						(indirect->FirstArgument + argument) *
							static_cast<uint32_t>(sizeof(SDL_GPUIndexedIndirectDrawCommand)),
						1
					);
				} else {
					encoder.Indexed(
						range.IndexCount,
						run,
						range.FirstIndex,
						range.VertexOffset,
						gathered ? finInstance : rowAt(slot)
					);
				}
				calls++;
				if (tallyTriangles) triangles += static_cast<uint64_t>(range.IndexCount / 3) * run;
			};
			// Outermost layer first, so each one spares the pixels under it, and the skin
			// last. Blended layers go over one another the other way round.
			const auto layers = static_cast<uint32_t>(std::ceil(shellLayers));
			const auto skin = [&] {
				if (layers != 0) pushVertexValues(0.0f);
				issue();
			};
			if (pieceShader != nullptr) {
				// One draw for each kind of piece, tallest first, with all its slices.
				const TargetPipeline &pipeline =
					ActiveFamily == PipelineFamily::GBuffer ? pieceShader->FinGBuffer : pieceShader->Fin;
				encoder.Pipeline(Graphics.For(pipeline, ActiveFormats));
				SDL_GPUBuffer *const rows[] = {pieces->Points, Meshes.Indices()};
				encoder.VertexStorage(6, rows, 2);
				// A slice every pixel and a half: closer ones are not told apart.
				constexpr float SPACING = 1.5f;
				PieceValues values{.Values = vertexValues};
				values.Values.View.w = 0.0f;
				values.Sight = {
					pieceHeight * FocalPixels / SPACING, pieceLayers, 0.0f, std::exp2(2.0f * layerCurve)
				};
				for (uint32_t kind = 0; kind < pieces->Stack.Pieces; ++kind) {
					const uint32_t first = kind == 0 ? 0 : pieces->Ends[kind - 1];
					const uint32_t many = pieces->Ends[kind] - first;
					// `ScatterSeen` in engine-scatter.glsl says when the ground shows it instead.
					values.Sight.z =
						SCATTER_TOLD_APART * pieces->Stack.Feature[kind] * pieceSize * FocalPixels;
					// None are there, or all of them would fold up.
					if (sheets[kind] == nullptr) continue;
					const SDL_GPUTextureSamplerBinding shown[2]{
						{(*sheets[kind])[sheetsFirst ? 0 : 1], Textures.Sampler()},
						{(*sheets[kind])[sheetsFirst ? 1 : 0], Textures.Sampler()},
					};
					encoder.FragmentSamplers(11, shown, 2);
					const float slabs = std::ceil(
						std::clamp(
							piecePixels * pieces->Stack.Tall[kind] / SPACING,
							1.0f,
							std::max(pieceLayers * pieces->Stack.Tall[kind], 4.0f)
						) /
						float(ScatterShapes::SLICES)
					);
					values.Pieces = {float(first), float(many), slabs, pieceRound};
					const glm::vec3 &surface = pieces->Stack.Surface[kind];
					values.Coat = {pieceHeight, surface.x, surface.y, surface.z};
					// The stage for plain vertices, whatever the mesh is.
					encoder.VertexUniform(1, &values, sizeof(values));
					const uint32_t quads = many * (uint32_t(slabs) + (fins != nullptr ? 1u : 0u));
					encoder.Corners(quads * 6, run, finInstance);
					calls++;
					if (tallyTriangles) triangles += uint64_t(quads) * 2 * run;
				}
				encoder.Pipeline(Graphics.For(bound, ActiveFormats));
				encoder.FragmentSamplers(11, own, 2);
				if (slotFourPacked) encoder.VertexUniform(1, &packedDescriptor, sizeof(packedDescriptor));
				// The other materials of the mesh have the skin alone, as the pieces stand already.
				shellLayers = 0.0f;
				fins = nullptr;
				pieceShader = nullptr;
				pushVertexValues(0.0f);
				issue();
			} else {
				if (blended) skin();
				for (uint32_t index = 0; index < layers; ++index) {
					const uint32_t layer = blended ? index + 1 : layers - index;
					const auto stands = [&](uint32_t which) {
						return scene::StrandLayer(layerCurve, static_cast<float>(which) / shellLayers);
					};
					pushVertexValues(stands(layer), layer < layers ? stands(layer + 1) : 2.0f);
					issue();
				}
				if (!blended) skin();
			}
			if (fins != nullptr) {
				const TargetPipeline &pipeline =
					ActiveFamily == PipelineFamily::GBuffer
						? (slotFourPacked ? fins->PackedFinGBuffer : fins->FinGBuffer)
						: (slotFourPacked ? fins->PackedFin : fins->Fin);
				encoder.Pipeline(Graphics.For(pipeline, ActiveFormats));
				SDL_GPUBuffer *const mesh[] = {Meshes.Vertices(), Meshes.Indices()};
				encoder.VertexStorage(6, mesh, 2);
				vertexValues.ParameterState.y = static_cast<float>(range.FirstIndex & 0xFFFFu);
				vertexValues.ParameterState.z = static_cast<float>(range.FirstIndex >> 16u);
				vertexValues.ParameterState.w = static_cast<float>(range.VertexOffset);
				vertexValues.View.w = finValues;
				const PieceValues values{.Values = vertexValues};
				encoder.VertexUniform(static_cast<uint32_t>(vertexValuesSlot), &values, sizeof(values));
				// Three edges of two triangles for each triangle of the mesh.
				encoder.Corners(range.IndexCount * 6, run, finInstance);
				encoder.Pipeline(Graphics.For(bound, ActiveFormats));
				calls++;
				if (tallyTriangles) triangles += static_cast<uint64_t>(range.IndexCount * 2) * run;
			}
			// Gathered parts are no neighbours, and have been counted one by one.
			if (firstTile && !gathered && visibilityPass == VisibilityPass::MainCamera) {
				if (forcedArguments != nullptr)
					RecordVisibilityCandidate(slot, run);
				else if (indirect == nullptr)
					noteShown(slot, run);
			}
		};

		// The names last found to hold no set of tiles. Neighbouring runs mostly share them, and
		// asking reads the text of each.
		SlotNames untiled;
		// Expands UDIM sets into one emitOne per tile; a plain slot is one draw.
		const auto emit = [&](const MeshRange &range,
							  const core::Name &texture,
							  const std::array<float, 4> &colour,
							  uint32_t slot,
							  uint32_t run,
							  bool simpleShadow,
							  uint32_t materialSamplerCount,
							  SDL_GPUBuffer *forcedArguments,
							  uint32_t forcedArgument,
							  bool tallyTriangles) {
			const SlotNames plain{
				texture,
				SlotNormalMap[slot],
				SlotRoughnessMap[slot],
				SlotOcclusionMap[slot],
				SlotHeightMap[slot],
				SlotMetalnessMap[slot],
				SlotEmissiveMap[slot],
				SlotPackedPbrMap[slot],
				SlotMaterialTexture0[slot],
				SlotMaterialTexture1[slot],
				SlotScatterMap[slot],
			};
			const auto finish = [&] {
				if (forcedArguments == nullptr && indirect != nullptr) argument++;
			};
			const auto emitPlain = [&] {
				emitOne(
					range,
					plain,
					0.0f,
					true,
					colour,
					slot,
					run,
					simpleShadow,
					materialSamplerCount,
					forcedArguments,
					forcedArgument,
					tallyTriangles
				);
				finish();
			};
			if (plain == untiled) return emitPlain();
			const std::array<const core::Name *, 11> fields{
				&plain.Colour,
				&plain.Normal,
				&plain.Roughness,
				&plain.Occlusion,
				&plain.Height,
				&plain.Metalness,
				&plain.Emissive,
				&plain.PackedPbr,
				&plain.Material0,
				&plain.Material1,
				&plain.Scatter
			};
			if (std::none_of(fields.begin(), fields.end(), [](const core::Name *name) {
					return scene::IsTileSet(name->Text());
				})) {
				untiled = plain;
				return emitPlain();
			}
			std::array<const std::vector<scene::UdimTile> *, 11> sets{};
			for (size_t field = 0; field < fields.size(); ++field)
				sets[field] = &TileSetOf(*fields[field]);
			// A tile's name in one slot: the set's entry, nothing for a set lacking
			// the tile, or the slot's plain name shared by every tile.
			const auto tileName = [&](size_t field, uint16_t tile) {
				if (!scene::IsTileSet(fields[field]->Text())) return *fields[field];
				for (const auto &entry : *sets[field])
					if (entry.Tile == tile) return entry.Texture;
				return core::Name{};
			};
			const auto namesFor = [&](uint16_t tile) {
				return SlotNames{
					tileName(0, tile),
					tileName(1, tile),
					tileName(2, tile),
					tileName(3, tile),
					tileName(4, tile),
					tileName(5, tile),
					tileName(6, tile),
					tileName(7, tile),
					tileName(8, tile),
					tileName(9, tile),
					tileName(10, tile)
				};
			};
			// Tiles any set names, so a prefix set's probe of 1001..1020 draws only real
			// tiles; see `TileDraws`.
			std::vector<uint16_t> tiles;
			for (size_t field = 0; field < sets.size(); ++field)
				for (const auto &entry : *sets[field]) {
					if (std::find(tiles.begin(), tiles.end(), entry.Tile) != tiles.end()) continue;
					const core::Name owner = TextureContentOwnerWithFallback(
						entry.Texture,
						SlotContentOwner[slot],
						SlotImageGraphWorld[slot],
						SlotImageGraphFallbackWorld[slot]
					);
					if (TileDraws(*fields[field], entry.Texture, owner)) tiles.push_back(entry.Tile);
				}
			std::sort(tiles.begin(), tiles.end());
			if ((lighting == nullptr && simpleShadow) || tiles.empty()) {
				// A shadow draw that samples no colour covers every tile at once.
				const SlotNames names = namesFor(tiles.empty() ? scene::UDIM_FIRST_TILE : tiles.front());
				emitOne(
					range,
					names,
					0.0f,
					true,
					colour,
					slot,
					run,
					simpleShadow,
					materialSamplerCount,
					forcedArguments,
					forcedArgument,
					tallyTriangles
				);
				finish();
				return;
			}
			for (size_t index = 0; index < tiles.size(); ++index)
				emitOne(
					range,
					namesFor(tiles[index]),
					static_cast<float>(tiles[index]),
					index == 0,
					colour,
					slot,
					run,
					simpleShadow,
					materialSamplerCount,
					forcedArguments,
					forcedArgument,
					tallyTriangles && index == 0
				);
			finish();
		};

		uint32_t slot = first;
		const std::span<const uint8_t> mask =
			indirect == nullptr ? SecondarySlotMask : std::span<const uint8_t>{};
		const auto selected = [&](uint32_t candidate) {
			return (candidate >= mask.size() || mask[candidate] != 0) && rowsOf(candidate, 1) != 0;
		};
		// Whether the pass bound shows a coat in layers. Shadows and masks take the skin.
		const bool layered = lighting != nullptr && (blended || ActiveFamily == PipelineFamily::Opaque ||
													 ActiveFamily == PipelineFamily::HdrOpaque ||
													 ActiveFamily == PipelineFamily::GBuffer);
		// The variant that stands quads on a slot's skin, or null where the pass has none.
		const auto finsOf = [&](uint32_t at) -> const ShaderVariant * {
			if (!layered || blended || DrawPacketCapture != nullptr) return nullptr;
			const auto found = ShaderVariants.find(ShaderVariantKey(SlotShader[at], SlotShaderOwner[at]));
			if (found == ShaderVariants.end()) return nullptr;
			const bool gbuffer = ActiveFamily == PipelineFamily::GBuffer;
			return (gbuffer ? found->second.FinGBuffer : found->second.Fin) != nullptr ? &found->second
																					   : nullptr;
		};
		// Sets what `emitOne` draws of a slot's coat, after `bindMesh`.
		const auto dress = [&](const CoatLook &coat, uint32_t at, const CoatSeen &seen) {
			shellLayers = 0.0f;
			fins = nullptr;
			pieces = nullptr;
			pieceShader = nullptr;
			pieceHeight = 0.0f;
			coatBlurred = seen.Blurred;
			if (!layered || coat.Shells == nullptr || vertexValuesSlot < 0) return;
			shellLayers = seen.Layers;
			const scene::StrandStyle *const style = coat.Style;
			layerCurve = style != nullptr ? style->LayerCurve : 0.0f;
			// Where hair lies down the UVs an edge is one strand, and a fin of one strand is a plate. With a
			// picture of its way it lies in locks, which end along an edge.
			const bool plates = style != nullptr && style->Lying >= 0.5f && !coat.Pictured;
			const float reach = style == nullptr ? 1.0f : plates ? 0.0f : style->Fins;
			const float round = std::round(reach * 63.0f);
			finValues = round * 4.0f + 1.0f + (style != nullptr ? style->Accent : 0.0f);
			// Below this the layers stand closer than a fin could show.
			constexpr float LEAST_FIN_PIXELS = 6.0f;
			const ShaderVariant *const variant = finsOf(at);
			if (variant == nullptr) return;
			pieces = static_cast<const ScatterPoints::Set *>(seen.Pieces);
			if (pieces != nullptr) {
				pieceShader = variant;
				const auto &values = SlotMaterialValues[at];
				pieceHeight = coat.Height;
				pieceSize = coat.Shells->PointSize(&values.Values[0], static_cast<uint32_t>(values.Mask));
				piecePixels = seen.Pixels;
				pieceNearest = pieceHeight * FocalPixels / piecePixels;
				pieceRound = round / 63.0f;
				pieceLayers = coat.Most;
			}
			// The fins of a surface with pieces know nothing but pieces.
			if (round > 0.0f && seen.Pixels >= LEAST_FIN_PIXELS &&
				(!coat.Shells->Points || pieces != nullptr))
				fins = variant;
		};
		// Draws all of a mesh for `instances` rows that look like the slot `at`.
		const auto emitMesh = [&](const MeshEntry &mesh,
								  const core::Name &texture,
								  uint32_t at,
								  uint32_t instances,
								  bool simpleShadow,
								  uint32_t materialSamplerCount) {
			if (mesh.DrawnWhole()) {
				emit(
					placesOnly && !deforms && mesh.Corners.IndexCount != 0 ? mesh.Corners : mesh.Whole,
					texture,
					{1.0f, 1.0f, 1.0f, 1.0f},
					at,
					instances,
					simpleShadow,
					materialSamplerCount,
					nullptr,
					0,
					true
				);
				return;
			}
			for (size_t index = 0; index < mesh.Runs.size(); index++) {
				// **The instance's texture wins when it has one.** That is
				// what a `Material`'s `ColorMap` means: an imported mesh's own
				// per-material sheets are the default, and a part may
				// replace all of them at once.
				emit(
					mesh.Runs[index],
					texture.IsValid() ? texture : mesh.Textures[index],
					mesh.Colours[index],
					at,
					instances,
					simpleShadow,
					materialSamplerCount,
					nullptr,
					0,
					true
				);
			}
		};
		// Coated parts are gathered on the way and drawn when all plain ones are. Blended ones have
		// to stay in their order.
		const bool gathers = layered && !blended && indirect == nullptr && DrawPacketCapture == nullptr;
		Coats.Clear();
		CoatedLooks.clear();
		CoatedLookOf.clear();
		LodRuns.clear();
		LodRunOf.clear();
		LodParts.clear();
		// The maps of the sun are drawn before the levels are chosen. The occlusion plan has counted
		// parts with levels one by one.
		const bool finest = indirect == nullptr && !Lod.Ready;
		while (slot < first + count) {
			// **A filtered-out slot ends the run and is stepped over.** The draw
			// list is not re-ordered for it: the order is shared by every view
			// and a filter is per view, so partitioning for one surface would
			// partition for all of them and the screen pass would draw the group
			// instead of the world. The cost is a run break wherever an excluded
			// instance sits between two included ones, which is a draw call and
			// not a wrong picture.
			if (const uint32_t drawn = nextDrawn(slot); drawn != slot) {
				slot = drawn;
				continue;
			}
			if (!scene::MatchesTags(SlotTags[slot], tagFilter) || !selected(slot)) {
				slot++;
				continue;
			}

			const LodDraw *const levels = LevelsAt(slot);
			const bool lod = levels != nullptr;
			if (const BodyDevice::Carrier *const bodies = Bodies ? Bodies->CarrierAt(slot) : nullptr) {
				// Counts come from the device, so like a level of detail these wait
				// until both occlusion phases are done.
				if (indirect != nullptr) {
					argument += DrawArgumentCount(*SlotMesh[slot]);
					slotRun++;
					slot++;
					continue;
				}
				BindInstanceBuffers(
					pass, bodies->Field->DrawIndices(), bodies->Field->DrawRows(), bodies->Field->DrawSkins()
				);
				// Scene slots serve shadows, mirrors and captures, whose eyes are not
				// the camera's.
				const bool camera = slot >= SceneInstances.size();
				for (uint32_t level = 0; level < BODY_DRAW_LEVELS; ++level) {
					const MeshEntry &mesh = bodies->Field->DrawMesh(*this, bodies->Shape, level);
					uint32_t materialSamplerCount = 12;
					if (!bindMesh(mesh, base, {}, {}, materialSamplerCount, false, lighting == nullptr))
						continue;
					emit(
						mesh.Whole,
						SlotTexture[slot],
						{1.0f, 1.0f, 1.0f, 1.0f},
						slot,
						1,
						lighting == nullptr,
						materialSamplerCount,
						bodies->Field->DrawArguments(),
						BodyField::DrawList(camera, bodies->Shape, level),
						false
					);
				}
				BindInstanceBuffers(pass);
				slot++;
				continue;
			}
			if (const GroupDevice::Carrier *const group = Groups ? Groups->CarrierAt(slot) : nullptr) {
				// As bodies do, these wait until both occlusion phases are done.
				if (indirect != nullptr) {
					argument += DrawArgumentCount(*SlotMesh[slot]);
					slotRun++;
					slot++;
					continue;
				}
				const InstanceGroupField &field = *group->Field;
				const InstanceGroupField::Kind &kind = field.KindAt(group->Kind);
				const core::Name shader = SlotShader[slot], owner = SlotShaderOwner[slot];
				bool elsewhere = ActiveFamily == PipelineFamily::DepthPeel && shader.IsValid();
				if (ActiveFamily == PipelineFamily::GBuffer && shader.IsValid() && !SlotMesh[slot]->Packed) {
					const auto authored = ShaderVariants.find(ShaderVariantKey(shader, owner));
					elsewhere = authored != ShaderVariants.end() && authored->second.DrawnAhead();
				}
				// An eye nobody listed for sees every point there is.
				GroupEye eye = slot >= SceneInstances.size() ? GroupEye::Camera
							   : picks != nullptr			 ? GroupEye(picks->Eye)
															 : Groups->SceneEye;
				if (!Groups->Has(eye)) eye = GroupEye::All;
				if (elsewhere || !Groups->Has(eye)) {
					slot++;
					continue;
				}
				const TargetPipeline variant = WireframeMode ? TargetPipeline{} : VariantFor(shader, owner);
				const bool simpleShadow = lighting == nullptr && SlotShadowDetail[slot] == 0;
				BindInstanceBuffers(pass, Groups->Lists[size_t(eye)].Buffer, Groups->Rows[0], Groups->Skins);
				for (uint32_t level = 0; level < kind.LevelCount; ++level) {
					const MeshEntry &mesh = *kind.Levels[level].Mesh;
					uint32_t materialSamplerCount = 12;
					if (!bindMesh(
							mesh,
							variant != nullptr ? variant : base,
							shader,
							owner,
							materialSamplerCount,
							SlotTwoSided[slot],
							simpleShadow
						))
						continue;
					const bool whole = mesh.DrawnWhole();
					const size_t runs = whole ? 1 : mesh.Runs.size();
					for (size_t run = 0; run < runs; ++run)
						emit(
							whole ? mesh.Whole : mesh.Runs[run],
							whole || SlotTexture[slot].IsValid() ? SlotTexture[slot] : mesh.Textures[run],
							whole ? std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f} : mesh.Colours[run],
							slot,
							1,
							simpleShadow,
							materialSamplerCount,
							Groups->Arguments.Buffer,
							Groups->ArgumentAt(eye, field, kind.Levels[level].FirstDraw + uint32_t(run)),
							false
						);
				}
				BindInstanceBuffers(pass);
				slot++;
				continue;
			}
			if (selection == SlotSelection::Direct && !lod && ShellsOf(slot) == nullptr) {
				slot++;
				continue;
			}
			if (lod) {
				const MeshEntry *const baseMesh = SlotMesh[slot];
				if (indirect != nullptr) {
					// The ordinary occlusion plan still owns one run entry for this
					// slot. Advance over it, then draw the selected level once after
					// the early and late phases have completed.
					argument += DrawArgumentCount(*baseMesh);
					slotRun++;
					slot++;
					continue;
				}

				const core::Name shader = SlotShader[slot];
				if (ActiveFamily == PipelineFamily::DepthPeel && shader.IsValid()) {
					slot++;
					continue;
				}
				bool resolvedBeforeGBuffer = false;
				if (!baseMesh->Packed && ActiveFamily == PipelineFamily::GBuffer && shader.IsValid()) {
					const auto authored =
						ShaderVariants.find(ShaderVariantKey(shader, SlotShaderOwner[slot]));
					resolvedBeforeGBuffer = authored != ShaderVariants.end() && authored->second.DrawnAhead();
				}
				if (resolvedBeforeGBuffer) {
					slot++;
					continue;
				}

				const TargetPipeline wanted =
					WireframeMode ? TargetPipeline{} : VariantFor(shader, SlotShaderOwner[slot]);
				const TargetPipeline native = wanted != nullptr ? wanted : base;

				const LodDraw &draw = *levels;
				const uint32_t lodIndex = SlotLod[slot];
				const uint32_t selectedLevel =
					lodIndex < Lod.SelectedLevels.size() ? Lod.SelectedLevels[lodIndex] : 0;
				const bool simpleShadow = lighting == nullptr && SlotShadowDetail[slot] == 0;
				const scene::SurfaceShells *const shells = layered ? ShellsOf(slot) : nullptr;
				// A mesh of many clusters is worth asking the device which of them are in the picture,
				// for each part by itself. Others share a draw of the level they chose.
				constexpr uint32_t MOST_CLUSTERS = 16;
				const LodDrawLevel &chosen = draw.Levels[selectedLevel];
				if (!blended && shells == nullptr && DrawPacketCapture == nullptr &&
					chosen.ArgumentCount <= MOST_CLUSTERS) {
					GatherLod(slot, chosen, simpleShadow);
					if (visibilityPass == VisibilityPass::MainCamera) RecordVisibilityCandidate(slot, 1);
					slot++;
					continue;
				}
				BindInstanceBuffers(pass, Lod.Indices, Lod.Instances, Lod.SkinOffsets);
				const CoatLook coat = shells != nullptr ? CoatLookOf(*shells, slot) : CoatLook{};
				const CoatSeen seen =
					shells != nullptr
						? CoatSeenOf(coat, slot, glm::vec3(lighting->Eye), finsOf(slot) != nullptr)
						: CoatSeen{};
				for (uint32_t level = 0; level < draw.LevelCount; ++level) {
					const LodDrawLevel &levelDraw = draw.Levels[level];
					const MeshEntry &mesh = *levelDraw.Mesh;
					uint32_t materialSamplerCount = 12;
					if (!bindMesh(
							mesh,
							native,
							shader,
							SlotShaderOwner[slot],
							materialSamplerCount,
							SlotTwoSided[slot],
							simpleShadow
						))
						continue;
					dress(coat, slot, levelDraw.Billboard ? CoatSeen{} : seen);
					// Fins have no arguments of the device's, so the level this side picked has them.
					if (level != selectedLevel || levelDraw.Billboard) {
						fins = nullptr;
						// Pieces stand on the finest mesh, once, whichever level is under them.
						if (pieces != nullptr) shellLayers = 0.0f;
						pieces = nullptr;
						pieceShader = nullptr;
					}
					finInstance = levelDraw.Row;
					uint32_t lodArgument = levelDraw.FirstArgument;
					const auto issue = [&](const LodDrawRange &cluster) {
						const MeshRange &range = cluster.Range;
						if (range.IndexCount == 0) {
							return;
						}
						const bool material = cluster.Material < mesh.Textures.size();
						const core::Name texture =
							levelDraw.Texture.IsValid() ? levelDraw.Texture
							: SlotTexture[slot].IsValid()
								? SlotTexture[slot]
								: (material ? mesh.Textures[cluster.Material] : core::Name{});
						const std::array<float, 4> colour =
							material ? mesh.Colours[cluster.Material] : std::array<float, 4>{1, 1, 1, 1};
						emit(
							range,
							texture,
							colour,
							slot,
							1,
							simpleShadow,
							materialSamplerCount,
							Lod.Arguments,
							lodArgument++,
							level == selectedLevel
						);
					};
					for (const LodDrawRange &cluster : LodFrame.RangesOf(levelDraw)) {
						issue(cluster);
					}
				}
				BindInstanceBuffers(pass);
				slot++;
				continue;
			}
			const MeshEntry *const mesh = SlotMesh[slot];

			// **The shader joins what ends a run, because it is a pipeline.** A
			// pipeline bind is per draw at best, so two instances drawn through
			// different fragment shaders cannot share one - the same reason the
			// seam plane breaks a run, one level up from a uniform. A world
			// where nothing selects a shader holds one invalid name throughout
			// and never breaks on it. `SlotsShareRun` is the whole rule: the
			// data maps, the shader, the seam plane and its light all join the
			// mesh and the texture in what ends a run.
			const core::Name shader = SlotShader[slot];
			if (ActiveFamily == PipelineFamily::DepthPeel && shader.IsValid()) {
				slot++;
				continue;
			}

			uint32_t run = 1;
			// The last slot of the run that draws something.
			uint32_t previous = slot;
			bool simpleShadow = lighting == nullptr && SlotShadowDetail[slot] == 0;
			const bool plainShadow = simpleShadow && base == ShadowPipeline && indirect == nullptr &&
									 !shader.IsValid() && (finest || SlotLod[slot] == NO_LOD_DRAW);
			if (mask.empty() && tagFilter == 0 && !plainShadow) {
				if (picks == nullptr)
					run = SlotsAlikeFrom(slot, count - (slot - first), lighting == nullptr, simpleShadow);
				else
					run = LastPickAlike(
							  picks->Slots.subspan(picksBefore(slot)),
							  first + count,
							  lighting == nullptr,
							  simpleShadow
						  ) -
						  slot + 1;
				previous = slot + run - 1;
			}
			while (slot + run < first + count) {
				const uint32_t next = slot + run;
				// A slot with no row in the stream draws nothing, so it ends no run.
				if (const uint32_t drawn = nextDrawn(next); drawn != next) {
					run = drawn - slot;
					continue;
				}
				if (!scene::MatchesTags(SlotTags[next], tagFilter) || !selected(next)) break;
				const bool samePlainShadow =
					plainShadow && SlotShadowDetail[next] == 0 && SlotCarries[next] == 0 &&
					!SlotShader[next].IsValid() && (finest || SlotLod[next] == NO_LOD_DRAW) &&
					SlotMesh[next] == mesh && SlotContentOwner[next] == SlotContentOwner[slot];
				// Plain shadows run on over slots that look different, so only the first of
				// them says what the run binds.
				if (!samePlainShadow && !SlotsShareRun(plainShadow ? slot : previous, next, finest)) {
					break;
				}
				previous = next;
				simpleShadow = simpleShadow && SlotShadowDetail[slot + run] == 0;
				run++;
			}

			// **An indirect phase with nothing in this run skips its binds but
			// not its argument entries.** The argument buffer holds every run's
			// draws in walk order, so a run stepped over still advances the
			// index by the draws it would have emitted.
			const uint32_t phaseInstances =
				indirect != nullptr
					? (slotRun < indirect->RunDraws->size() ? (*indirect->RunDraws)[slotRun] : 0u)
					: rowsOf(slot, run);
			bool resolvedBeforeGBuffer = false;
			if (!mesh->Packed && ActiveFamily == PipelineFamily::GBuffer && shader.IsValid()) {
				const auto authored = ShaderVariants.find(ShaderVariantKey(shader, SlotShaderOwner[slot]));
				resolvedBeforeGBuffer = authored != ShaderVariants.end() && authored->second.DrawnAhead();
			}
			const scene::SurfaceShells *const shells = ShellsOf(slot);
			// A coat waits until both occlusion phases are done, as a level of detail does.
			if (resolvedBeforeGBuffer ||
				(indirect != nullptr && (phaseInstances == 0 || shells != nullptr))) {
				argument += DrawArgumentCount(*mesh);
				slotRun++;
				slot += run;
				continue;
			}

			if (gathers && shells != nullptr) {
				const uint32_t look = CoatedLookFor(slot, *shells, finsOf(slot) != nullptr);
				const CoatedLook &coated = CoatedLooks[look];
				const glm::vec3 eye(lighting->Eye);
				for (uint32_t part = slot; part < slot + run; ++part)
					if (rowsOf(part, 1) != 0)
						Coats.Add(look, part, CoatSeenOf(coated.Coat, part, eye, coated.Pointed));
				if (visibilityPass == VisibilityPass::MainCamera) noteShown(slot, run);
				slotRun++;
				slot += run;
				continue;
			}

			// **Bound per run and only where it changes.** A scene with no
			// custom shaders never enters this branch, and one where every part
			// wears the same one binds twice: once here and once on the way out.
			const TargetPipeline wanted =
				WireframeMode ? TargetPipeline{} : VariantFor(shader, SlotShaderOwner[slot]);
			const TargetPipeline native = wanted != nullptr ? wanted : base;
			uint32_t materialSamplerCount = 12;
			if (!bindMesh(
					*mesh,
					native,
					shader,
					SlotShaderOwner[slot],
					materialSamplerCount,
					SlotTwoSided[slot],
					simpleShadow
				)) {
				slotRun++;
				slot += run;
				continue;
			}

			// A run is cut where the coat changes: parts of one size share their pieces, and parts
			// about as far away the number of layers.
			const bool coated = layered && shells != nullptr;
			const CoatLook coat = coated ? CoatLookOf(*shells, slot) : CoatLook{};
			const bool pointed = coated && finsOf(slot) != nullptr;
			const auto seenFrom = [&](uint32_t at) {
				return coated ? CoatSeenOf(coat, at, glm::vec3(lighting->Eye), pointed) : CoatSeen{};
			};
			CoatSeen next = seenFrom(slot);
			for (uint32_t part = slot; part < slot + run;) {
				uint32_t members = slot + run - part;
				if (coated) {
					CoatSeen seen = next;
					for (members = 1; part + members < slot + run; ++members) {
						// A slot with no row draws nothing, so it cuts nothing.
						if (rowsOf(part + members, 1) == 0) continue;
						next = seenFrom(part + members);
						if (!seen.Joins(next)) break;
						seen.Take(next);
					}
					dress(coat, part, seen);
				}
				const uint32_t instances =
					indirect != nullptr || shells == nullptr ? phaseInstances : rowsOf(part, members);
				if (instances == 0) {
					part += members;
					continue;
				}
				finInstance = rowAt(part);
				emitMesh(*mesh, SlotTexture[part], part, instances, simpleShadow, materialSamplerCount);
				dress({}, part, {});
				part += members;
			}

			slotRun++;
			slot += run;
		}

		if (!LodParts.empty()) {
			// By run, each in the order its parts came.
			uint32_t next = 0;
			LodStarts.clear();
			for (const LodRun &run : LodRuns) {
				LodStarts.push_back(next);
				next += run.Count;
			}
			GatheredRows.resize(next);
			for (const auto &[run, row] : LodParts)
				GatheredRows[LodStarts[run]++] = row;
			if (SDL_GPUBuffer *const rows = LodRows.Send(Device, GatheredRows)) {
				BindInstanceBuffers(pass, rows, Lod.Instances, Lod.SkinOffsets);
				gathered = true;
				for (size_t index = 0; index < LodRuns.size(); ++index) {
					const LodRun &run = LodRuns[index];
					const core::Name shader = SlotShader[run.Slot], owner = SlotShaderOwner[run.Slot];
					const TargetPipeline variant =
						WireframeMode ? TargetPipeline{} : VariantFor(shader, owner);
					uint32_t materialSamplerCount = 12;
					if (!bindMesh(
							*run.Level.Mesh,
							variant != nullptr ? variant : base,
							shader,
							owner,
							materialSamplerCount,
							SlotTwoSided[run.Slot],
							run.SimpleShadow
						))
						continue;
					// Each start has moved on to the end of its run.
					finInstance = LodStarts[index] - run.Count;
					emitMesh(
						*run.Level.Mesh,
						run.Level.Texture.IsValid() ? run.Level.Texture : SlotTexture[run.Slot],
						run.Slot,
						run.Count,
						run.SimpleShadow,
						materialSamplerCount
					);
				}
				gathered = false;
				BindInstanceBuffers(pass);
			}
		}
		if (!Coats.Empty()) {
			const std::span<const CoatDraws::Draw> draws = Coats.Sort();
			const std::vector<uint32_t> &residents = SlotAt(ActiveSlot).InstanceIndices;
			GatheredRows.clear();
			for (const uint32_t coated : Coats.Slots())
				GatheredRows.push_back(coated < residents.size() ? residents[coated] : 0);
			if (SDL_GPUBuffer *const rows = CoatRows.Send(Device, GatheredRows)) {
				BindInstanceBuffers(pass, rows);
				gathered = true;
				for (const CoatDraws::Draw &draw : draws) {
					const CoatedLook &look = CoatedLooks[draw.Look];
					const core::Name shader = SlotShader[look.Slot], owner = SlotShaderOwner[look.Slot];
					const MeshEntry &mesh = *SlotMesh[look.Slot];
					const TargetPipeline variant = VariantFor(shader, owner);
					uint32_t materialSamplerCount = 12;
					if (!bindMesh(
							mesh,
							variant != nullptr ? variant : base,
							shader,
							owner,
							materialSamplerCount,
							SlotTwoSided[look.Slot],
							false
						))
						continue;
					dress(look.Coat, look.Slot, draw.Seen);
					finInstance = draw.First;
					emitMesh(
						mesh, SlotTexture[look.Slot], look.Slot, draw.Count, false, materialSamplerCount
					);
					dress({}, look.Slot, {});
				}
				gathered = false;
				BindInstanceBuffers(pass);
			}
		}

		RecordVisibilityDraw(shownFirst, shownEnd - shownFirst);

		// Put the pass's own pipeline back - see `base` above - unless the
		// caller holds it for the next call.
		if (hold) {
			HeldDrawPipeline = bound;
		} else if (bound != base && base != nullptr) {
			encoder.Pipeline(Graphics.For(base, ActiveFormats));
		}

		return calls;
	}

	bool Renderer::Impl::CreateGeometry() {
		// The built-in meshes and the sampler every texture shares. What used
		// to be an unconditional upload of one cube is now a table that starts
		// with six shapes and grows as content arrives.
		if (!Meshes.Initialise(Device) ||
			!Textures.Initialise(Device, RetainSourceTextures, TextureBudgetBytes)) {
			return false;
		}

		// The sampler stand-in, created here because this function already owns
		// a command buffer and a copy pass to fill it. See `FallbackTexture`.
		{
			SDL_GPUTextureCreateInfo info{};
			info.type = SDL_GPU_TEXTURETYPE_2D;
			info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
			info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
			info.width = 1;
			info.height = 1;
			info.layer_count_or_depth = 1;
			info.num_levels = 1;
			info.sample_count = SDL_GPU_SAMPLECOUNT_1;

			FallbackTexture = gpu::CreateTexture(Device, &info);
			if (!FallbackTexture) {
				ENGINE_ERROR("fallback texture: {}", SDL_GetError());
				return false;
			}
		}

		// A window of no size, the shape and one texel.
		constexpr uint32_t NO_CROWNS_BYTES = sizeof(CrownFrame) + sizeof(glm::vec4) * 2;
		{
			SDL_GPUBufferCreateInfo info{};
			info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
			info.size = NO_CROWNS_BYTES;
			NoCrowns = gpu::CreateBuffer(Device, &info);
			if (NoCrowns == nullptr) {
				ENGINE_ERROR("no crowns buffer: {}", SDL_GetError());
				return false;
			}
		}

		// One texel and the empty rows, and the transfer buffer is temporary because
		// nothing rewrites them.
		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
		transferInfo.size = NO_CROWNS_BYTES + OverlayImage::BYTES_PER_PIXEL;

		SDL_GPUTransferBuffer *transfer = gpu::CreateTransferBuffer(Device, &transferInfo);
		if (!transfer) {
			ENGINE_ERROR("cube transfer buffer: {}", SDL_GetError());
			return false;
		}

		// Opaque white for the fallback texel. Nothing reads it - the uniform
		// flag sees to that - but a texture whose contents were never written
		// is uninitialised device memory, and "nothing reads it" is a claim
		// about the shaders of the day rather than a property of the resource.
		constexpr uint8_t FALLBACK_TEXEL[OverlayImage::BYTES_PER_PIXEL] = {255, 255, 255, 255};

		auto *mapped = static_cast<uint8_t *>(SDL_MapGPUTransferBuffer(Device, transfer, false));
		std::memset(mapped, 0, NO_CROWNS_BYTES);
		std::memcpy(mapped + NO_CROWNS_BYTES, FALLBACK_TEXEL, sizeof(FALLBACK_TEXEL));
		SDL_UnmapGPUTransferBuffer(Device, transfer);

		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(Device);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);

		SDL_GPUTextureTransferInfo texel{};
		texel.transfer_buffer = transfer;
		texel.offset = NO_CROWNS_BYTES;
		texel.pixels_per_row = 1;
		texel.rows_per_layer = 1;

		SDL_GPUTextureRegion texelTarget{};
		texelTarget.texture = FallbackTexture;
		texelTarget.w = 1;
		texelTarget.h = 1;
		texelTarget.d = 1;
		gpu::UploadTexture(copy, &texel, &texelTarget, false, sizeof(FALLBACK_TEXEL), "fallback texture");
		const SDL_GPUTransferBufferLocation empty{transfer, 0};
		const SDL_GPUBufferRegion rows{NoCrowns, 0, NO_CROWNS_BYTES};
		gpu::UploadBuffer(copy, &empty, &rows, false, "no crowns");

		SDL_EndGPUCopyPass(copy);
		SDL_SubmitGPUCommandBuffer(command);
		gpu::ReleaseTransferBuffer(Device, transfer);

		return true;
	}

	bool Renderer::Impl::EnsureInstancePrefixCapacity(uint32_t bytes) {
		if (InstancePrefixBuffer != nullptr && InstancePrefixCapacityBytes >= bytes) return true;
		const uint32_t capacity = static_cast<uint32_t>(std::min<uint64_t>(
			std::max<uint64_t>(bytes, std::max<uint64_t>(InstancePrefixCapacityBytes, 256) * 2), UINT32_MAX
		));
		SDL_GPUBufferCreateInfo info{};
		info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
		info.size = capacity;
		SDL_GPUBuffer *replacement = gpu::CreateBuffer(Device, &info);
		if (replacement == nullptr) return false;
		if (InstancePrefixBuffer != nullptr) gpu::ReleaseBuffer(Device, InstancePrefixBuffer);
		InstancePrefixBuffer = replacement;
		InstancePrefixCapacityBytes = capacity;
		return true;
	}

	bool Renderer::Impl::EnsureInstanceCapacity(
		uint32_t rows, uint32_t indices, bool &rowsReallocated, bool &indicesReallocated
	) {
		SceneSlot &slot = SlotAt(ActiveSlot);
		if (ActiveInstanceWorld == nullptr) {
			return false;
		}
		InstanceWorld &world = *ActiveInstanceWorld;
		rowsReallocated = false;
		indicesReallocated = false;

		const auto grown = [](uint32_t have, uint32_t need) {
			uint32_t capacity = have == 0 ? 256 : have;
			while (capacity < need) {
				capacity *= 2;
			}
			return capacity;
		};

		if (rows > world.Capacity || world.Buffer == nullptr || world.Transfer == nullptr) {
			const uint32_t capacity = grown(world.Capacity, rows);
			if (world.Buffer != nullptr) {
				gpu::ReleaseBuffer(Device, world.Buffer);
			}
			if (world.Transfer != nullptr) {
				gpu::ReleaseTransferBuffer(Device, world.Transfer);
			}

			const uint32_t bytes = capacity * static_cast<uint32_t>(sizeof(GpuInstance));
			SDL_GPUBufferCreateInfo bufferInfo{};
			bufferInfo.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
			if (Caps.HasCompute) bufferInfo.usage |= SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
			bufferInfo.size = bytes;
			world.Buffer = gpu::CreateBuffer(Device, &bufferInfo);
			SDL_GPUTransferBufferCreateInfo transferInfo{};
			transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			transferInfo.size = bytes;
			world.Transfer = gpu::CreateTransferBuffer(Device, &transferInfo);
			if (world.Buffer == nullptr || world.Transfer == nullptr) {
				ENGINE_ERROR("resident instance buffer of {} entries: {}", capacity, SDL_GetError());
				world.Capacity = 0;
				return false;
			}
			world.Capacity = capacity;
			rowsReallocated = true;
		}

		const uint32_t indexVersion = static_cast<uint32_t>(FrameCounter % IndexResidency::VERSIONS);
		SceneSlot::InstanceIndexVersion &residentIndices = slot.InstanceIndexVersions[indexVersion];
		if (indices > residentIndices.Capacity || residentIndices.Buffer == nullptr ||
			residentIndices.Transfer == nullptr) {
			const uint32_t capacity = grown(residentIndices.Capacity, indices);
			if (residentIndices.Buffer != nullptr) {
				gpu::ReleaseBuffer(Device, residentIndices.Buffer);
			}
			if (residentIndices.Transfer != nullptr) {
				gpu::ReleaseTransferBuffer(Device, residentIndices.Transfer);
			}

			const uint32_t bytes = capacity * static_cast<uint32_t>(sizeof(uint32_t));
			SDL_GPUBufferCreateInfo bufferInfo{};
			bufferInfo.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
			bufferInfo.size = bytes;
			residentIndices.Buffer = gpu::CreateBuffer(Device, &bufferInfo);
			SDL_GPUTransferBufferCreateInfo transferInfo{};
			transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			transferInfo.size = bytes;
			residentIndices.Transfer = gpu::CreateTransferBuffer(Device, &transferInfo);
			if (residentIndices.Buffer == nullptr || residentIndices.Transfer == nullptr) {
				ENGINE_ERROR("instance index buffer of {} entries: {}", capacity, SDL_GetError());
				residentIndices.Capacity = 0;
				return false;
			}
			residentIndices.Capacity = capacity;
			indicesReallocated = true;
		}

		InstanceBuffer = world.Buffer;
		InstanceTransfer = world.Transfer;
		InstanceCapacity = world.Capacity;
		InstanceIndexBuffer = residentIndices.Buffer;
		InstanceIndexTransfer = residentIndices.Transfer;
		InstanceIndexCapacity = residentIndices.Capacity;
		return true;
	}
	SDL_GPUTexture *Renderer::Impl::EnsureFallbackArrayTexture() {
		if (FallbackArrayTexture != nullptr) return FallbackArrayTexture;
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
		info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
		info.width = info.height = 1;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;
		SDL_GPUTexture *texture = gpu::CreateTexture(Device, &info);
		if (texture == nullptr) return nullptr;
		// Its own command buffer, submitted ahead of the frame that samples it.
		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(Device);
		if (command == nullptr) {
			gpu::ReleaseTexture(Device, texture);
			return nullptr;
		}
		SDL_GPUColorTargetInfo clear{};
		clear.texture = texture;
		clear.clear_color = {1.0f, 1.0f, 1.0f, 1.0f};
		clear.load_op = SDL_GPU_LOADOP_CLEAR;
		clear.store_op = SDL_GPU_STOREOP_STORE;
		SDL_EndGPURenderPass(SDL_BeginGPURenderPass(command, &clear, 1, nullptr));
		SDL_SubmitGPUCommandBuffer(command);
		return FallbackArrayTexture = texture;
	}

	SDL_GPUTexture *Renderer::Impl::LayeredTexture(
		const core::Name &set, core::Name owner, const std::function<core::Name(core::Name)> &ownerOf
	) {
		const std::vector<core::Name> layers = scene::ExpandLayerSet(set.Text());
		if (layers.empty()) return nullptr;
		std::vector<uint64_t> revisions;
		std::vector<SDL_GPUTexture *> sources;
		for (const core::Name &layer : layers) {
			const core::Name layerOwner = ownerOf(layer);
			SDL_GPUTexture *found = Textures.Find(layer, layerOwner);
			if (found == nullptr) return nullptr;
			sources.push_back(found);
			revisions.push_back(Textures.RevisionOf(layer, layerOwner));
		}
		auto &entry = LayeredTextures[(uint64_t(owner.Id()) << 32) | set.Id()];
		if (entry.Texture != nullptr && entry.Revisions == revisions) return entry.Texture;

		// The first layer sets the size and colour space; the rest are scaled to it.
		uint32_t width = 0, height = 0;
		assets::TextureFormat format = assets::TextureFormat::RGBA8_LINEAR;
		Textures.SizeOf(layers.front(), width, height, ownerOf(layers.front()));
		Textures.FormatOf(layers.front(), format, ownerOf(layers.front()));
		if (width == 0 || height == 0) return nullptr;
		SDL_GPUTextureCreateInfo info{};
		info.type = SDL_GPU_TEXTURETYPE_2D_ARRAY;
		info.format = format == assets::TextureFormat::RGBA8 || format == assets::TextureFormat::RGBA4_SRGB
						  ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB
					  : format == assets::TextureFormat::RGBA16_FLOAT ||
							  format == assets::TextureFormat::RGBA32_FLOAT ||
							  format == assets::TextureFormat::R16_FLOAT ||
							  format == assets::TextureFormat::R32_FLOAT
						  ? SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
						  : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
		info.width = width;
		info.height = height;
		info.layer_count_or_depth = static_cast<Uint32>(layers.size());
		info.num_levels = GeneratedLevels(width, height);
		info.sample_count = SDL_GPU_SAMPLECOUNT_1;
		SDL_GPUTexture *texture = gpu::CreateTexture(Device, &info);
		if (texture == nullptr) return nullptr;
		// Its own command buffer, submitted ahead of the frame that samples it.
		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(Device);
		if (command == nullptr) {
			gpu::ReleaseTexture(Device, texture);
			return nullptr;
		}
		SubmissionRange timing(Device, command, "gpu layered texture");
		for (size_t index = 0; index < sources.size(); ++index)
			if (!DrawTexture(
					command,
					sources[index],
					{texture, info.format, static_cast<uint32_t>(index), width, height}
				)) {
				SDL_CancelGPUCommandBuffer(command);
				gpu::ReleaseTexture(Device, texture);
				return nullptr;
			}
		if (info.num_levels > 1) SDL_GenerateMipmapsForGPUTexture(command, texture);
		timing.End();
		SDL_SubmitGPUCommandBuffer(command);
		if (entry.Texture != nullptr) gpu::ReleaseTexture(Device, entry.Texture);
		entry.Texture = texture;
		entry.Revisions = std::move(revisions);
		return texture;
	}
}
