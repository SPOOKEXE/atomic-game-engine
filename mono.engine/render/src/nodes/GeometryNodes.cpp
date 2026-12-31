// The material head and the ordered tail: every instanced draw the eye's own
// camera makes.
//
// The blended tail shares the opaque depth attachment. Transparent-layer
// capture instead owns a nearest-fragment attachment and exports unblended
// radiance/depth for deferred composition. The
// particles and the ribbons ride in the transparent node for the same reason -
// see its own comment for why they are not a node of their own.

#include "../SecondSurfaceDepth.hpp"
#include "EyeTint.hpp"
#include "RendererTestHooks.hpp"
#include "SceneDepth.hpp"
#include "TransparentLayerWork.hpp"
#include "capture/ViewRecording.hpp"
#include "diagnostics/GpuTransfers.hpp"
#include "pipeline/RenderCounters.hpp"
#include "presentation/GpuDrawPackets.hpp"
#include "resources/Tessellation.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/TileSets.hpp>

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <exception>
#include <limits>
#include <vector>

namespace engine::render {

	namespace {
		// The formats of a pass over the whole G-buffer, in attachment order.
		TargetFormats GBufferFormats(const RendererAccess::Impl::PbrSlot &pbr, SDL_GPUTextureFormat depth) {
			return PackTargetFormats(
				std::array{
					pbr.Albedo.Format,
					pbr.Normal.Format,
					pbr.Material.Format,
					pbr.Emissive.Format,
					pbr.ObjectIds.Format,
					pbr.SemanticIds.Format,
					pbr.PartIds.Format,
					pbr.MeshUv.Format
				},
				depth
			);
		}
	}

	void ViewRecording::RegisterGeometryNodes(ContextNodeTable<ViewRecording> &frameNodes) {
		frameNodes.Set(core::Name("tessellate"), &ViewRecording::RecordNodeTessellate);

		frameNodes.Set(core::Name("tessellated-draw"), &ViewRecording::RecordNodeTessellatedDraw);

		frameNodes.Set(core::Name("forward"), &ViewRecording::RecordNodeForward);

		frameNodes.Set(core::Name("gbuffer"), &ViewRecording::RecordNodeGbuffer);

		frameNodes.Set(core::Name("depth-peel"), &ViewRecording::RecordNodeDepthPeel);

		frameNodes.Set(core::Name("transparent-layer"), &ViewRecording::RecordNodeTransparentLayer);

		frameNodes.Set(core::Name("transparent"), &ViewRecording::RecordNodeTransparent);
		frameNodes.Set(core::Name("highlights"), &ViewRecording::RecordNodeHighlights);
		frameNodes.Set(core::Name("decals"), &ViewRecording::RecordNodeDecals);
	}

	bool ViewRecording::RecordNodeTessellate(const graph::RunContext &context) {
		if (context.Writes.size() != 3 || Live.Command == nullptr || State->Meshes.Vertices() == nullptr ||
			State->Meshes.Indices() == nullptr || State->InstanceIndexBuffer == nullptr)
			return false;
		SDL_GPUBuffer *vertices = GraphBuffer(context.Writes[0], context, true);
		SDL_GPUBuffer *indices = GraphBuffer(context.Writes[1], context, true);
		SDL_GPUBuffer *commands = GraphBuffer(context.Writes[2], context, true);
		if (vertices == nullptr || indices == nullptr || commands == nullptr) return false;
		const auto *vertexDesc = Prepared.Pipeline->Graph.FindResourceDesc(context.Writes[0]);
		const auto *indexDesc = Prepared.Pipeline->Graph.FindResourceDesc(context.Writes[1]);
		const auto *commandDesc = Prepared.Pipeline->Graph.FindResourceDesc(context.Writes[2]);
		if (vertexDesc == nullptr || indexDesc == nullptr || commandDesc == nullptr) return false;
		const auto bytes = [&](const graph::ResourceDesc &desc) {
			const glm::uvec2 whole = Prepared.ExtentFor(desc);
			return desc.Bytes(whole.x, whole.y);
		};
		const TessellationCapacity capacity{
			static_cast<uint32_t>(bytes(*vertexDesc) / sizeof(GpuTessellationVertex)),
			static_cast<uint32_t>(bytes(*indexDesc) / sizeof(uint32_t)),
			static_cast<uint32_t>(bytes(*commandDesc) / (TESSELLATION_COMMAND_WORDS * sizeof(uint32_t)))
		};
		const graph::Node *node = Prepared.Pipeline->Graph.Find(context.Node);
		const uint32_t maximum =
			node == nullptr ? 1u : std::clamp(node->Integer(core::Name("max-subdivisions"), 1), 1u, 8u);
		const float targetPixels =
			node == nullptr ? 12.0f : std::max(node->Number(core::Name("target-pixels"), 12.0f), 1.0f);
		const auto projectedEdge = [&](const scene::DrawInstance &instance) {
			const glm::vec3 centre{
				instance.Frame.Position.X, instance.Frame.Position.Y, instance.Frame.Position.Z
			};
			const float radius =
				std::max({instance.HalfExtent.X, instance.HalfExtent.Y, instance.HalfExtent.Z});
			const glm::vec4 clipCentre = Prepared.Matrices.ViewProjection * glm::vec4{centre, 1.0f};
			if (!std::isfinite(clipCentre.w) || std::abs(clipCentre.w) < 1e-5f) return 0.0f;
			const glm::vec2 centreNdc = glm::vec2(clipCentre) / clipCentre.w;
			float pixels = 0.0f;
			for (const glm::vec3 axis :
				 {glm::vec3{radius, 0.0f, 0.0f},
				  glm::vec3{0.0f, radius, 0.0f},
				  glm::vec3{0.0f, 0.0f, radius}}) {
				const glm::vec4 clip = Prepared.Matrices.ViewProjection * glm::vec4{centre + axis, 1.0f};
				if (std::isfinite(clip.w) && std::abs(clip.w) >= 1e-5f)
					pixels = std::max(
						pixels,
						glm::length(glm::vec2(clip) / clip.w - centreNdc) * 0.5f *
							std::max(Prepared.SceneWidth, Prepared.SceneHeight)
					);
			}
			return pixels * 2.0f;
		};
		std::vector<TessellationRequest> requests;
		bool fallback = false;
		for (uint32_t slot = Prepared.SceneCount;
			 slot < Prepared.SceneCount + Prepared.PlainOpaque && slot < State->SlotMesh.size();
			 ++slot) {
			const MeshEntry *mesh = State->SlotMesh[slot];
			if (mesh == nullptr) continue;
			// The compute input is the unpacked MeshVertex stream. Draw the entire
			// range coarsely when a source cannot use that layout.
			if (mesh->Packed) {
				fallback = true;
				break;
			}
			const uint32_t source = slot - Prepared.SceneCount;
			if (source >= State->DrawOrder.size() ||
				State->DrawOrder[source] >= State->SceneInstances.size()) {
				fallback = true;
				break;
			}
			const scene::DrawInstance &instance = State->SceneInstances[State->DrawOrder[source]];
			const uint32_t factor = TessellationFactor(projectedEdge(instance), targetPixels, maximum);
			if (mesh->Runs.empty()) {
				requests.push_back({mesh->Whole, 0, slot, factor});
			} else
				for (uint32_t material = 0; material < mesh->Runs.size(); ++material)
					requests.push_back({mesh->Runs[material], material, slot, factor});
		}
		TessellationPlan plan;
		bool complete = false;
		for (uint32_t ceiling = maximum; ceiling > 0 && !complete && !fallback; --ceiling) {
			std::vector<TessellationRequest> reduced = requests;
			for (TessellationRequest &request : reduced)
				request.Factor = std::min(request.Factor, ceiling);
			complete = BuildCompleteTessellationPlan(reduced, capacity, plan);
		}
		// A camera that stands gives the plan the device has already.
		const std::vector<GpuTessellationPlan> &sent = State->Tessellation.Entries;
		const bool held =
			!State->Tessellation.Fallback && State->Tessellation.Plans != nullptr &&
			State->Tessellation.Transfer != nullptr && sent.size() == plan.Entries.size() &&
			std::memcmp(sent.data(), plan.Entries.data(), sent.size() * sizeof(GpuTessellationPlan)) == 0;
		ENGINE_DELTA_ROWS("render.tessellation.plan", requests.size(), held ? 0 : plan.Entries.size());
		State->Tessellation.Fallback = fallback || (!requests.empty() && !complete);
		State->Tessellation.Entries = plan.Entries;
		State->Tessellation.Count = static_cast<uint32_t>(plan.Entries.size());
		if (State->Tessellation.Fallback || plan.Entries.empty()) return true;
		const auto grow = [](uint32_t value) {
			uint32_t next = 64;
			while (next < value)
				next *= 2;
			return next;
		};
		if (State->Tessellation.Capacity < plan.Entries.size() || State->Tessellation.Plans == nullptr) {
			if (State->Tessellation.Plans != nullptr)
				gpu::ReleaseBuffer(State->Device, State->Tessellation.Plans);
			if (State->Tessellation.Transfer != nullptr)
				gpu::ReleaseTransferBuffer(State->Device, State->Tessellation.Transfer);
			State->Tessellation.Capacity = grow(static_cast<uint32_t>(plan.Entries.size()));
			SDL_GPUBufferCreateInfo buffer{};
			buffer.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
			buffer.size = State->Tessellation.Capacity * sizeof(GpuTessellationPlan);
			State->Tessellation.Plans = gpu::CreateBuffer(State->Device, &buffer);
			SDL_GPUTransferBufferCreateInfo transfer{};
			transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
			transfer.size = buffer.size;
			State->Tessellation.Transfer = gpu::CreateTransferBuffer(State->Device, &transfer);
			if (State->Tessellation.Plans == nullptr || State->Tessellation.Transfer == nullptr) return false;
		}
		if (!held) {
			std::memcpy(
				SDL_MapGPUTransferBuffer(State->Device, State->Tessellation.Transfer, false),
				plan.Entries.data(),
				plan.Entries.size() * sizeof(GpuTessellationPlan)
			);
			SDL_UnmapGPUTransferBuffer(State->Device, State->Tessellation.Transfer);
			SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(Live.Command);
			SDL_GPUTransferBufferLocation source{State->Tessellation.Transfer, 0};
			SDL_GPUBufferRegion destination{
				State->Tessellation.Plans,
				0,
				static_cast<uint32_t>(plan.Entries.size() * sizeof(GpuTessellationPlan))
			};
			gpu::UploadBuffer(copy, &source, &destination, false, "tessellation plans");
			SDL_EndGPUCopyPass(copy);
		}
		if (State->Tessellation.Compute == nullptr)
			State->Tessellation.Compute = State->LoadComputePipeline("tessellate.comp", 0, 3, 0, 3, 64, 1);
		if (State->Tessellation.Compute == nullptr) return false;
		EnterNamedPass(context.Name);
		SDL_GPUStorageBufferReadWriteBinding writes[3]{};
		writes[0].buffer = vertices;
		writes[1].buffer = indices;
		writes[2].buffer = commands;
		SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(Live.Command, nullptr, 0, writes, 3);
		if (pass == nullptr) return false;
		SDL_BindGPUComputePipeline(pass, State->Tessellation.Compute);
		SDL_GPUBuffer *reads[]{State->Meshes.Vertices(), State->Meshes.Indices(), State->Tessellation.Plans};
		SDL_BindGPUComputeStorageBuffers(pass, 0, reads, 3);
		const uint32_t counts[]{
			State->Tessellation.Count, capacity.Vertices, capacity.Indices, capacity.Commands
		};
		SDL_PushGPUComputeUniformData(Live.Command, 0, counts, sizeof(counts));
		uint32_t maximumTriangles = 0;
		for (const GpuTessellationPlan &entry : plan.Entries)
			maximumTriangles = std::max(maximumTriangles, entry.SourceIndexCount / 3u);
		SDL_DispatchGPUCompute(pass, State->Tessellation.Count, (maximumTriangles + 63u) / 64u, 1);
		SDL_EndGPUComputePass(pass);
		Result.ComputeDispatches++;
		return true;
	}

	bool ViewRecording::RecordNodeTessellatedDraw(const graph::RunContext &context) {
		if (context.Reads.size() != 3 || context.Writes.size() != 2) return false;
		if (State->Tessellation.Count == 0 && !State->Tessellation.Fallback) return true;
		SDL_GPUBuffer *vertices =
			State->Tessellation.Fallback ? nullptr : GraphBuffer(context.Reads[0], context, false);
		SDL_GPUBuffer *indices =
			State->Tessellation.Fallback ? nullptr : GraphBuffer(context.Reads[1], context, false);
		SDL_GPUBuffer *commands =
			State->Tessellation.Fallback ? nullptr : GraphBuffer(context.Reads[2], context, false);
		auto colour = GraphTexture(context.Writes[0], context, true);
		auto depth = GraphTexture(context.Writes[1], context, true);
		if ((!State->Tessellation.Fallback &&
			 (vertices == nullptr || indices == nullptr || commands == nullptr)) ||
			!colour.IsValid() || !depth.IsValid())
			return false;
		EnterNamedPass(context.Name);
		SDL_GPUColorTargetInfo target{};
		target.texture = colour.Texture;
		target.clear_color = SDL_FColor{0, 0, 0, 1};
		target.load_op = SDL_GPU_LOADOP_CLEAR;
		target.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPUDepthStencilTargetInfo depthTarget{};
		depthTarget.texture = depth.Texture;
		depthTarget.clear_depth = SceneDepth::EMPTY;
		depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
		depthTarget.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &target, 1, &depthTarget);
		if (pass == nullptr) return false;
		if (State->HdrOpaquePipeline == nullptr) {
			SDL_EndGPURenderPass(pass);
			return false;
		}
		State->BindPipeline(
			pass,
			State->HdrOpaquePipeline,
			Impl::PipelineFamily::HdrOpaque,
			PackTargetFormats(colour.Format, depth.Format)
		);
		State->BindInstanceBuffers(pass, State->InstanceIndexBuffer);
		if (State->Tessellation.Fallback) {
			const SDL_GPUBufferBinding coarse{State->Meshes.Indices(), 0};
			SDL_BindGPUIndexBuffer(pass, &coarse, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			SDL_SetGPUViewport(pass, &Prepared.SceneViewport);
			SDL_SetGPUScissor(pass, &Prepared.SceneScissor);
			SDL_PushGPUVertexUniformData(Live.Command, 0, &Prepared.Frame, sizeof(Prepared.Frame));
			Result.DrawCalls += State->DrawSlots(
				Live.Command,
				pass,
				Prepared.SceneCount,
				Prepared.PlainOpaque,
				&Prepared.Lighting,
				State->ShadowTexture,
				State->ShadowSampler,
				nullptr,
				State->SurfaceSampler,
				0,
				Result.Triangles,
				nullptr,
				Impl::SlotSelection::All,
				Impl::VisibilityPass::MainCamera,
				Prepared.Pipeline->Name
			);
			SDL_EndGPURenderPass(pass);
			return true;
		}
		const SDL_GPUBufferBinding vertex{vertices, 0};
		SDL_BindGPUVertexBuffers(pass, 0, &vertex, 1);
		// These vertices are none of the mesh table's, so they have no channels there.
		if (SDL_GPUBuffer *const none = State->EnsureEmptyStorage())
			SDL_BindGPUVertexStorageBuffers(pass, 4, &none, 1);
		const SDL_GPUBufferBinding index{indices, 0};
		SDL_BindGPUIndexBuffer(pass, &index, SDL_GPU_INDEXELEMENTSIZE_32BIT);
		SDL_SetGPUViewport(pass, &Prepared.SceneViewport);
		SDL_SetGPUScissor(pass, &Prepared.SceneScissor);
		SDL_PushGPUVertexUniformData(Live.Command, 0, &Prepared.Frame, sizeof(Prepared.Frame));
		for (uint32_t command = 0; command < State->Tessellation.Count; ++command) {
			const GpuTessellationPlan &entry = State->Tessellation.Entries[command];
			if (entry.Instance >= Prepared.SceneCount &&
				entry.Instance - Prepared.SceneCount < State->DrawOrder.size()) {
				State->RecordVisibilityCandidates(
					std::span(
						&State->SceneInstances[State->DrawOrder[entry.Instance - Prepared.SceneCount]], 1
					)
				);
			}
			if (entry.Instance >= State->SlotMesh.size() || entry.Instance >= State->SlotTexture.size() ||
				entry.Instance >= State->SlotContentOwner.size() ||
				entry.Instance >= State->SlotResample.size() ||
				entry.Instance >= State->SlotNormalMap.size() ||
				entry.Instance >= State->SlotRoughnessMap.size() ||
				entry.Instance >= State->SlotOcclusionMap.size() ||
				entry.Instance >= State->SlotHeightMap.size() ||
				entry.Instance >= State->SlotMetalnessMap.size() ||
				entry.Instance >= State->SlotEmissiveMap.size() ||
				entry.Instance >= State->SlotPackedPbrMap.size() ||
				entry.Instance >= State->SlotPackedPbrChannels.size())
				continue;
			const MeshEntry *mesh = State->SlotMesh[entry.Instance];
			if (mesh == nullptr) continue;
			const TessellationMaterial source =
				TessellationMaterialFor(*mesh, entry.Material, State->SlotTexture[entry.Instance]);
			const core::Name setTexture = source.Texture;
			// A UDIM set draws once per tile with that tile's names; see DrawSlots.
			std::vector<uint16_t> tiles;
			for (const core::Name name :
				 {setTexture,
				  State->SlotNormalMap[entry.Instance],
				  State->SlotRoughnessMap[entry.Instance],
				  State->SlotOcclusionMap[entry.Instance],
				  State->SlotHeightMap[entry.Instance],
				  State->SlotMetalnessMap[entry.Instance],
				  State->SlotEmissiveMap[entry.Instance],
				  State->SlotPackedPbrMap[entry.Instance],
				  State->SlotScatterMap[entry.Instance]})
				for (const auto &entryTile : State->TileSetOf(name)) {
					if (std::find(tiles.begin(), tiles.end(), entryTile.Tile) != tiles.end()) continue;
					const core::Name tileOwner = State->TextureContentOwnerWithFallback(
						entryTile.Texture,
						State->SlotContentOwner[entry.Instance],
						State->SlotImageGraphWorld[entry.Instance],
						State->SlotImageGraphFallbackWorld[entry.Instance]
					);
					if (State->TileDraws(name, entryTile.Texture, tileOwner)) tiles.push_back(entryTile.Tile);
				}
			std::sort(tiles.begin(), tiles.end());
			if (tiles.empty()) tiles.push_back(0);
			for (const uint16_t tile : tiles) {
				const auto pick = [&](core::Name name) {
					if (tile == 0 || !scene::IsTileSet(name.Text())) return name;
					for (const auto &entryTile : State->TileSetOf(name))
						if (entryTile.Tile == tile) return entryTile.Texture;
					return core::Name{};
				};
				const core::Name texture = pick(setTexture);
				const core::Name owner = State->TextureContentOwnerWithFallback(
					texture,
					State->SlotContentOwner[entry.Instance],
					State->SlotImageGraphWorld[entry.Instance],
					State->SlotImageGraphFallbackWorld[entry.Instance]
				);
				SDL_GPUTexture *found = State->Textures.FindWorn(texture, owner);
				const TextureChoice choice = ChooseTexture(
					found != nullptr, texture.IsValid(), State->AwaitingTexture(texture, owner)
				);
				SDL_GPUTexture *sampled = choice == TextureChoice::Named	 ? found
										  : choice == TextureChoice::Missing ? State->Textures.Missing()
																			 : State->Textures.Default();
				const bool absent = choice == TextureChoice::Missing;
				const auto dataMap = [&](core::Name name) {
					const core::Name mapOwner = State->TextureContentOwnerWithFallback(
						name,
						State->SlotContentOwner[entry.Instance],
						State->SlotImageGraphWorld[entry.Instance],
						State->SlotImageGraphFallbackWorld[entry.Instance]
					);
					SDL_GPUTexture *map = State->Textures.FindWorn(name, mapOwner);
					if (map != nullptr) return map;
					if (name.IsValid() && !State->AwaitingTexture(name, mapOwner))
						return State->Textures.Missing();
					return static_cast<SDL_GPUTexture *>(nullptr);
				};
				SDL_GPUTexture *normal = dataMap(pick(State->SlotNormalMap[entry.Instance]));
				SDL_GPUTexture *roughness = dataMap(pick(State->SlotRoughnessMap[entry.Instance]));
				SDL_GPUTexture *occlusion = dataMap(pick(State->SlotOcclusionMap[entry.Instance]));
				SDL_GPUTexture *height = dataMap(pick(State->SlotHeightMap[entry.Instance]));
				SDL_GPUTexture *metalness = dataMap(pick(State->SlotMetalnessMap[entry.Instance]));
				SDL_GPUTexture *emissive = dataMap(pick(State->SlotEmissiveMap[entry.Instance]));
				// Keep legacy semantic maps active while the packed texture is still
				// loading or is absent. `dataMap` would turn that state into a marker.
				const core::Name packedName = pick(State->SlotPackedPbrMap[entry.Instance]);
				SDL_GPUTexture *packedPbr = State->Textures.FindWorn(
					packedName,
					State->TextureContentOwnerWithFallback(
						packedName,
						State->SlotContentOwner[entry.Instance],
						State->SlotImageGraphWorld[entry.Instance],
						State->SlotImageGraphFallbackWorld[entry.Instance]
					)
				);
				// Where glass reads what is behind it, and white until it is here; see `DrawSlots`.
				const core::Name scatterName = pick(State->SlotScatterMap[entry.Instance]);
				SDL_GPUTexture *const scatterMap =
					State->SlotTransmissionFactor[entry.Instance] > 0.0f || !scatterName.IsValid()
						? nullptr
						: State->Textures.FindWorn(
							  scatterName,
							  State->TextureContentOwnerWithFallback(
								  scatterName,
								  State->SlotContentOwner[entry.Instance],
								  State->SlotImageGraphWorld[entry.Instance],
								  State->SlotImageGraphFallbackWorld[entry.Instance]
							  )
						  );
				const bool pixelated =
					State->SlotResample[entry.Instance] == scene::SurfaceResampleMode::Pixelated;
				const auto worn = [&](SDL_GPUTexture *map) -> SDL_GPUTextureSamplerBinding {
					return {
						map != nullptr ? map : State->FallbackTexture,
						pixelated ? State->Textures.PixelSampler() : State->Textures.SamplerFor(map),
					};
				};
				SDL_GPUSampler *fallbackSampler =
					State->SurfaceSampler != nullptr ? State->SurfaceSampler : State->Textures.Sampler();
				SDL_GPUSampler *shadowSampler =
					State->ShadowSampler != nullptr ? State->ShadowSampler : fallbackSampler;
				SDL_GPUSampler *beamSampler =
					State->ShadowSampler != nullptr ? State->ShadowSampler : shadowSampler;
				const SDL_GPUTextureSamplerBinding bindings[]{
					{State->ShadowTexture != nullptr ? State->ShadowTexture : State->FallbackTexture,
					 shadowSampler},
					{State->FallbackTexture, fallbackSampler},
					worn(sampled),
					{State->BeamTexture != nullptr ? State->BeamTexture : State->FallbackTexture,
					 beamSampler},
					worn(normal),
					worn(roughness),
					worn(occlusion),
					worn(emissive),
					worn(height),
					worn(metalness),
					worn(packedPbr),
					scatterMap != nullptr
						? worn(scatterMap)
						: SDL_GPUTextureSamplerBinding{
							  State->RefractionTexture != nullptr ? State->RefractionTexture
																  : State->FallbackTexture,
							  State->RefractionSampler != nullptr ? State->RefractionSampler : fallbackSampler
						  },
					{State->RefractionGuardTexture != nullptr ? State->RefractionGuardTexture
															  : State->FallbackTexture,
					 State->RefractionSampler != nullptr ? State->RefractionSampler : fallbackSampler}
				};
				SDL_BindGPUFragmentSamplers(pass, 0, bindings, 13);
				const auto cloudGeneration = State->WeatherFieldOf(Input.World, Prepared.Pipeline->Name);
				const auto *cloudLighting =
					cloudGeneration != nullptr ? cloudGeneration->Shadows.LightingFor(Live.Command) : nullptr;
				const SDL_GPUTextureSamplerBinding cloudMap{
					cloudLighting && Prepared.Lighting.CloudShadow.Receiver.w != 0 &&
							cloudGeneration->Shadows.Texture
						? cloudGeneration->Shadows.Texture
						: State->FallbackTexture,
					State->WeatherSampler
				};
				SDL_BindGPUFragmentSamplers(pass, 15, &cloudMap, 1);
				SDL_GPUBuffer *const crowns = State->CrownRowsBound();
				SDL_BindGPUFragmentStorageBuffers(pass, 0, &crowns, 1);
				const SDL_GPUTextureSamplerBinding reserved[2]{
					{State->FallbackTexture, fallbackSampler}, {State->FallbackTexture, fallbackSampler}
				};
				SDL_BindGPUFragmentSamplers(pass, 13, reserved, 2);
				LightingUniforms material = Prepared.Lighting;
				if (material.CloudShadow.Receiver.w != 0)
					material.CloudShadow = cloudLighting ? *cloudLighting : WeatherShadowLightingUniforms{};
				const std::array<float, 4> tint = absent ? std::array<float, 4>{1, 1, 1, 1} : source.Colour;
				material.BaseColour = glm::vec4{tint[0], tint[1], tint[2], tint[3]};
				material.Surface = glm::vec4{
					sampled != nullptr ? 1.0f : 0.0f,
					0.0f,
					height != nullptr ||
							(packedPbr != nullptr && State->SlotPackedPbrChannels[entry.Instance].z < 4.0f)
						? 1.0f
						: 0.0f,
					0.04f
				};
				material.Material = glm::vec4{
					normal != nullptr ? 1.0f : 0.0f,
					roughness != nullptr ? 1.0f : 0.0f,
					occlusion != nullptr ? 1.0f : 0.0f,
					emissive != nullptr ? 1.0f : 0.0f,
				};
				material.MaterialExtra = glm::vec4{
					metalness != nullptr ? 1.0f : 0.0f,
					packedPbr != nullptr ? 1.0f : 0.0f,
					State->SlotSpecularFactor[entry.Instance],
					State->SlotTransmissionFactor[entry.Instance]
				};
				material.PackedPbrChannels = State->SlotPackedPbrChannels[entry.Instance];
				material.Transmission = glm::vec4{
					State->SlotIndexOfRefraction[entry.Instance],
					State->SlotThickness[entry.Instance],
					0.0f,
					State->RefractionTexture != nullptr ? 0.0f : 1.0f
				};
				material.Scatter =
					glm::vec4{State->SlotScatter[entry.Instance], scatterMap != nullptr ? 1.0f : 0.0f};
				const FlipbookCell cell = State->Textures.CellOf(texture, State->AnimationSeconds, owner);
				material.Flipbook =
					glm::vec4{cell.Scale, cell.OffsetU, cell.OffsetV, static_cast<float>(tile)};
				SDL_PushGPUFragmentUniformData(Live.Command, 0, &material, sizeof(material));
				SDL_DrawGPUIndexedPrimitivesIndirect(
					pass, commands, command * TESSELLATION_COMMAND_WORDS * sizeof(uint32_t), 1
				);
			}
		}
		SDL_EndGPURenderPass(pass);
		Result.DrawCalls += State->Tessellation.Count;
		return true;
	}

	bool ViewRecording::RecordNodeForward(const graph::RunContext &context) {
		if (context.Writes.size() != 2) {
			return false;
		}
		Impl::NamedTexture colour = GraphTexture(context.Writes[0], context, true);
		Impl::NamedTexture depth = GraphTexture(context.Writes[1], context, true);
		if (!colour.IsValid() || !depth.IsValid()) {
			return false;
		}

		EnterNamedPass(context.Name);
		SDL_GPUColorTargetInfo colourTarget{};
		colourTarget.texture = colour.Texture;
		colourTarget.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f};
		colourTarget.load_op = SDL_GPU_LOADOP_CLEAR;
		colourTarget.store_op = SDL_GPU_STOREOP_STORE;
		colourTarget.cycle = State->CyclesTargets();
		SDL_GPUDepthStencilTargetInfo depthTarget{};
		depthTarget.texture = depth.Texture;
		depthTarget.clear_depth = SceneDepth::EMPTY;
		depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
		depthTarget.store_op = SDL_GPU_STOREOP_STORE;
		depthTarget.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
		depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		depthTarget.cycle = true;

		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &colourTarget, 1, &depthTarget);
		if (pass == nullptr) {
			ENGINE_ERROR("forward: SDL_BeginGPURenderPass: {}", SDL_GetError());
			return false;
		}
		State->BindPipeline(
			pass,
			State->ForwardPipeline,
			Impl::PipelineFamily::Opaque,
			PackTargetFormats(colour.Format, depth.Format)
		);
		SDL_SetGPUViewport(pass, &Prepared.SceneViewport);
		SDL_SetGPUScissor(pass, &Prepared.SceneScissor);
		SDL_PushGPUVertexUniformData(Live.Command, 0, &Prepared.Frame, sizeof(Prepared.Frame));
		if (Prepared.HaveInstances && Prepared.PlainOpaque > 0) {
			State->BindInstanceBuffers(pass, State->InstanceIndexBuffer);
			const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
			SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			Result.DrawCalls += State->DrawSlots(
				Live.Command,
				pass,
				Prepared.SceneCount,
				Prepared.PlainOpaque,
				&Prepared.Lighting,
				State->ShadowTexture,
				State->ShadowSampler,
				nullptr,
				State->SurfaceSampler,
				0,
				Result.Triangles,
				nullptr,
				Impl::SlotSelection::All,
				Impl::VisibilityPass::MainCamera,
				Prepared.Pipeline->Name
			);
		}
		SDL_EndGPURenderPass(pass);
		return true;
	}

	bool ViewRecording::RecordNodeGbuffer(const graph::RunContext &context) {
		Live.EmptyGBufferNormals = false;
		Live.EmptyHardwareDepth = nullptr;
		Impl::PbrSlot &pbr = *Prepared.Pbr;

		EnterNamedPass(context.Name);

		// Ordinary geometry uses one pass, or two around the occlusion cull. The second
		// begins where the first ended - every target loads - so the two
		// together paint exactly the frame one pass would have, minus the
		// pixels the cull proved covered.
		const bool occluded = State->OcclusionFrame.Active && Prepared.HaveInstances &&
							  Prepared.PlainOpaque > 0 &&
							  State->EnsurePyramid(Prepared.SceneWidth, Prepared.SceneHeight);

		const auto beginGBuffer = [&](bool clear) {
			SDL_GPUColorTargetInfo gbufferTargets[8]{};
			for (size_t target = 0; target < 8; target++) {
				gbufferTargets[target].clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f};
				gbufferTargets[target].load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
				gbufferTargets[target].store_op = SDL_GPU_STOREOP_STORE;
				// Cycling is for the frame's first touch; the late pass
				// must draw over the early pass's pixels, not fresh memory.
				gbufferTargets[target].cycle = clear && State->CyclesTargets();
			}
			gbufferTargets[0].texture = pbr.Albedo.Texture;
			gbufferTargets[1].texture = pbr.Normal.Texture;
			gbufferTargets[2].texture = pbr.Material.Texture;
			gbufferTargets[3].texture = pbr.Emissive.Texture;
			gbufferTargets[4].texture = pbr.ObjectIds.Texture;
			gbufferTargets[5].texture = pbr.SemanticIds.Texture;
			gbufferTargets[6].texture = pbr.PartIds.Texture;
			gbufferTargets[7].texture = pbr.MeshUv.Texture;
			// Custom opaque shaders do not write this attachment. NaN preserves
			// that absence instead of mislabeling those pixels as authored (0, 0).
			gbufferTargets[7].clear_color = SDL_FColor{
				std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f
			};

			Live.DepthTarget.load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
			Live.DepthTarget.store_op = SDL_GPU_STOREOP_STORE;
			Live.DepthTarget.cycle = clear && State->CyclesTargets();

			SDL_GPURenderPass *pass =
				SDL_BeginGPURenderPass(Live.Command, gbufferTargets, 8, &Live.DepthTarget);
			if (pass == nullptr) {
				return pass;
			}
			if (!Prepared.HaveInstances || Prepared.PlainOpaque == 0) return pass;
			State->BindPipeline(
				pass,
				State->GBufferPipeline,
				Impl::PipelineFamily::GBuffer,
				GBufferFormats(pbr, Live.DepthFormat)
			);
			SDL_SetGPUViewport(pass, &Prepared.SceneViewport);
			SDL_SetGPUScissor(pass, &Prepared.SceneScissor);
			SDL_PushGPUVertexUniformData(Live.Command, 0, &Prepared.Frame, sizeof(Prepared.Frame));
			// Authored surfaces light themselves in this pass.
			SDL_PushGPUFragmentUniformData(
				Live.Command, 1, &Prepared.SceneLights, sizeof(Prepared.SceneLights)
			);
			SDL_PushGPUFragmentUniformData(Live.Command, 2, &State->Beams, sizeof(State->Beams));
			return pass;
		};
		const auto drawOpaque =
			[&](SDL_GPURenderPass *pass, SDL_GPUBuffer *indices, const Impl::IndirectPhase *phase) {
				if (!State->DrawPacketCapture) {
					State->BindInstanceBuffers(pass, indices);
					const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
					SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
				}
				Result.DrawCalls += State->DrawSlots(
					Live.Command,
					pass,
					Prepared.SceneCount,
					Prepared.PlainOpaque,
					&Prepared.Lighting,
					State->ShadowTexture,
					State->ShadowSampler,
					nullptr,
					State->SurfaceSampler,
					0,
					Result.Triangles,
					phase,
					Impl::SlotSelection::All,
					Impl::VisibilityPass::MainCamera,
					Prepared.Pipeline->Name
				);
			};

		const auto authored = [&](uint32_t slot) {
			const auto found = State->ShaderVariants.find(
				Impl::ShaderVariantKey(State->SlotShader[slot], State->SlotShaderOwner[slot])
			);
			return found != State->ShaderVariants.end() && found->second.DrawnAhead();
		};
		bool customOpaque = false;
		if (Prepared.HaveInstances && !State->ShaderVariants.empty()) {
			for (uint32_t slot = Prepared.SceneCount; slot < Prepared.SceneCount + Prepared.PlainOpaque;
				 ++slot)
				customOpaque = authored(slot) || customOpaque;
		}
		// A queued packet carries no fragment uniforms for a surface to light with.
		const auto litSurface = [&](uint32_t slot) {
			const auto found = State->ShaderVariants.find(
				Impl::ShaderVariantKey(State->SlotShader[slot], State->SlotShaderOwner[slot])
			);
			return found != State->ShaderVariants.end() && found->second.GBuffer != nullptr;
		};
		bool surfaces = false;
		if (Prepared.HaveInstances && !State->ShaderVariants.empty()) {
			for (uint32_t slot = Prepared.SceneCount;
				 slot < Prepared.SceneCount + Prepared.PlainOpaque && !surfaces;
				 ++slot)
				surfaces = litSurface(slot);
		}
		if (!occluded && !customOpaque && !surfaces && Prepared.HaveInstances && Prepared.PlainOpaque > 0 &&
			State->GpuQueues.HasCapacity(2)) {
			try {
				// Select and clear owner-owned generations before freezing their bindings.
				auto *prepare = beginGBuffer(true);
				if (!prepare) return false;
				SDL_EndGPURenderPass(prepare);
				auto packet = std::make_shared<GpuDrawPacket>(State->Device, *State->GpuQueues.Api());
				const std::array textures{
					pbr.Albedo.Texture,
					pbr.Normal.Texture,
					pbr.Material.Texture,
					pbr.Emissive.Texture,
					pbr.ObjectIds.Texture,
					pbr.SemanticIds.Texture,
					pbr.PartIds.Texture,
					pbr.MeshUv.Texture
				};
				for (size_t target = 0; target < textures.size(); ++target) {
					auto &binding = packet->Targets[target];
					binding.texture = static_cast<SDL_GPUTexture *>(
						packet->Resources.Freeze(ATOMIC_GPU_RESOURCE_TEXTURE, textures[target])
					);
					binding.load_op = SDL_GPU_LOADOP_LOAD;
					binding.store_op = SDL_GPU_STOREOP_STORE;
				}
				packet->Depth = Live.DepthTarget;
				packet->Depth.texture = static_cast<SDL_GPUTexture *>(
					packet->Resources.Freeze(ATOMIC_GPU_RESOURCE_TEXTURE, Live.DepthTarget.texture)
				);
				packet->Depth.load_op = SDL_GPU_LOADOP_LOAD;
				packet->Depth.cycle = false;
				DrawEncoder encoder(Live.Command, nullptr, packet.get());
				encoder.Pipeline(State->Graphics.For(State->ActivePipeline, State->ActiveFormats));
				encoder.Viewport(Prepared.SceneViewport);
				encoder.Scissor(Prepared.SceneScissor);
				encoder.VertexUniform(0, &Prepared.Frame, sizeof(Prepared.Frame));
				const SDL_GPUBufferBinding vertices{State->Meshes.Vertices(), 0};
				encoder.VertexBuffers(0, &vertices, 1);
				const SDL_GPUBufferBinding indices{State->Meshes.Indices(), 0};
				encoder.IndexBuffer(indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
				SDL_GPUBuffer *deformed = State->MeshDeform ? State->MeshDeform->DrawBuffer() : nullptr;
				SDL_GPUBuffer *const storage[]{
					State->InstanceBuffer,
					State->InstanceIndexBuffer,
					State->SkinOffsetBuffer,
					State->JointBuffer,
					State->Meshes.Attributes(),
					deformed != nullptr ? deformed : State->Meshes.Attributes()
				};
				encoder.VertexStorage(0, storage, 6);
				struct CaptureScope {
					GpuDrawPacket *&Capture;
					~CaptureScope() {
						Capture = nullptr;
					}
				};
				{
					CaptureScope capture{State->DrawPacketCapture};
					State->DrawPacketCapture = packet.get();
					drawOpaque(nullptr, State->InstanceIndexBuffer, nullptr);
				}
				if (State->GpuQueues.Raster(packet)) {
					Live.TimedCommand = Live.Command;
					return true;
				}
				return packet->Record(Live.Command);
			} catch (const std::exception &error) {
				State->GpuQueues.Refuse();
				ENGINE_ERROR("GPU raster packet admission failed: {}", error.what());
				return false;
			}
		}

		if (customOpaque) {
			// Authored colour occupies emissive while cleared normal alpha marks it
			// as already shaded. Drawing first preserves discard and nearest depth.
			auto *clear = beginGBuffer(true);
			if (clear == nullptr) return false;
			SDL_EndGPURenderPass(clear);
			SDL_GPUColorTargetInfo colour{};
			colour.texture = pbr.Emissive.Texture;
			colour.load_op = SDL_GPU_LOADOP_LOAD;
			colour.store_op = SDL_GPU_STOREOP_STORE;
			Live.DepthTarget.load_op = SDL_GPU_LOADOP_LOAD;
			Live.DepthTarget.cycle = false;
			auto *pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, &Live.DepthTarget);
			if (pass == nullptr) return false;
			State->BindPipeline(
				pass,
				State->HdrOpaquePipeline,
				Impl::PipelineFamily::HdrOpaque,
				PackTargetFormats(pbr.Emissive.Format, Live.DepthFormat)
			);
			State->BindInstanceBuffers(pass, State->InstanceIndexBuffer);
			const SDL_GPUBufferBinding indices{State->Meshes.Indices(), 0};
			SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			SDL_SetGPUViewport(pass, &Prepared.SceneViewport);
			SDL_SetGPUScissor(pass, &Prepared.SceneScissor);
			SDL_PushGPUVertexUniformData(Live.Command, 0, &Prepared.Frame, sizeof(Prepared.Frame));
			SDL_PushGPUFragmentUniformData(
				Live.Command, 1, &Prepared.SceneLights, sizeof(Prepared.SceneLights)
			);
			SDL_PushGPUFragmentUniformData(Live.Command, 2, &State->Beams, sizeof(State->Beams));
			for (uint32_t slot = Prepared.SceneCount; slot < Prepared.SceneCount + Prepared.PlainOpaque;) {
				if (!authored(slot)) {
					++slot;
					continue;
				}
				const auto first = slot++;
				while (slot < Prepared.SceneCount + Prepared.PlainOpaque && authored(slot))
					++slot;
				Result.DrawCalls += State->DrawSlots(
					Live.Command,
					pass,
					first,
					slot - first,
					&Prepared.Lighting,
					State->ShadowTexture,
					State->ShadowSampler,
					nullptr,
					State->SurfaceSampler,
					0,
					Result.Triangles,
					nullptr,
					Impl::SlotSelection::All,
					Impl::VisibilityPass::MainCamera,
					Prepared.Pipeline->Name
				);
			}
			SDL_EndGPURenderPass(pass);
		}

		if (!occluded) {
			SDL_GPURenderPass *gbuffer = beginGBuffer(!customOpaque);
			if (gbuffer == nullptr) {
				ENGINE_ERROR("gbuffer: SDL_BeginGPURenderPass: {}", SDL_GetError());
				return false;
			}
			if (Prepared.HaveInstances && Prepared.PlainOpaque > 0) {
				drawOpaque(gbuffer, State->InstanceIndexBuffer, nullptr);
			}
			SDL_EndGPURenderPass(gbuffer);
			Live.EmptyGBufferNormals = !Prepared.HaveInstances || Prepared.PlainOpaque == 0;
			if (Live.EmptyGBufferNormals && Live.DepthTarget.clear_depth == SceneDepth::EMPTY)
				Live.EmptyHardwareDepth = Live.DepthTarget.texture;
			return true;
		}

		// Trace rather than a counter in `FrameResult`: the survivor count
		// lives on the GPU and never comes back, so the honest numbers are
		// the two the CPU decided.
		ENGINE_TRACE(
			"gbuffer: occlusion cull of {} candidate(s) behind {} occluder(s) in {} run(s)",
			State->OcclusionFrame.CandidateCount,
			State->OcclusionFrame.EarlyTotal,
			State->OcclusionFrame.RunCount
		);

		// Early phase: the CPU-picked occluders, by indirect arguments so
		// both phases drive their draws the same way.
		const Impl::IndirectPhase early{State->Occlusion.Arguments, 0, &State->OcclusionFrame.RunEarly};
		State->RecordVisibilityCandidates(State->OcclusionFrame.EarlyInstances);
		SDL_GPURenderPass *earlyPass = beginGBuffer(!customOpaque);
		if (earlyPass == nullptr) {
			ENGINE_ERROR("gbuffer early: SDL_BeginGPURenderPass: {}", SDL_GetError());
			return false;
		}
		drawOpaque(earlyPass, State->InstanceIndexBuffer, &early);
		SDL_EndGPURenderPass(earlyPass);

		// The pyramid over what the occluders wrote, then the cull that
		// compacts the survivors and fills the late arguments.
		State->BuildPyramid(Live.Command, Live.DepthTarget.texture);
		State->DispatchOcclusionCull(Live.Command, Prepared.Matrices.ViewProjection);

		// Late phase: the survivors, loading everything the early phase
		// stored.
		const Impl::IndirectPhase late{
			State->Occlusion.Arguments, State->OcclusionFrame.ArgCount, &State->OcclusionFrame.RunCandidates
		};
		State->RecordVisibilityCandidates(State->OcclusionFrame.LateInstances);
		SDL_GPURenderPass *latePass = beginGBuffer(false);
		if (latePass == nullptr) {
			ENGINE_ERROR("gbuffer late: SDL_BeginGPURenderPass: {}", SDL_GetError());
			return false;
		}
		drawOpaque(latePass, State->Occlusion.LateIndices, &late);
		State->BindInstanceBuffers(latePass, State->InstanceIndexBuffer);
		Result.DrawCalls += State->DrawSlots(
			Live.Command,
			latePass,
			Prepared.SceneCount,
			Prepared.PlainOpaque,
			&Prepared.Lighting,
			State->ShadowTexture,
			State->ShadowSampler,
			nullptr,
			State->SurfaceSampler,
			0,
			Result.Triangles,
			nullptr,
			Impl::SlotSelection::Direct,
			Impl::VisibilityPass::MainCamera,
			Prepared.Pipeline->Name
		);
		SDL_EndGPURenderPass(latePass);
		return true;
	}

	bool ViewRecording::RecordNodeDepthPeel(const graph::RunContext &context) {
		const graph::Node *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (node == nullptr || context.Reads.size() != 3 || context.Writes.size() != 3 ||
			Prepared.Pbr == nullptr || State->DepthPeelPipeline == nullptr) {
			ENGINE_ERROR(
				"depth-peel setup invalid: node={} reads={} writes={} pbr={} pipeline={}",
				node != nullptr,
				context.Reads.size(),
				context.Writes.size(),
				Prepared.Pbr != nullptr,
				State->DepthPeelPipeline != nullptr
			);
			return false;
		}
		const auto texture = [&](bool output, const char *port) {
			const auto &ports = output ? node->WritePorts : node->ReadPorts;
			const auto resources = output ? context.Writes : context.Reads;
			const auto found = std::find(ports.begin(), ports.end(), core::Name(port));
			if (found == ports.end()) return Impl::NamedTexture{};
			const size_t index = static_cast<size_t>(found - ports.begin());
			return index < resources.size() ? GraphTexture(resources[index], context, output)
											: Impl::NamedTexture{};
		};
		const auto first = texture(false, "first-depth");
		const auto z = texture(true, "z");
		const auto depth = texture(true, "depth");
		const auto validity = texture(true, "validity");
		if (!first.IsValid() || !z.IsValid() || !depth.IsValid() || !validity.IsValid() ||
			!HoldsDepth(first.Format) || !HoldsDepth(z.Format) || !HoldsDistance(depth.Format) ||
			!HoldsMask(validity.Format) || first.Width < depth.Width || first.Height < depth.Height ||
			z.Width != depth.Width || z.Height != depth.Height || validity.Width != depth.Width ||
			validity.Height != depth.Height) {
			ENGINE_ERROR(
				"depth-peel resources invalid: valid={}/{}/{}/{} formats={}/{}/{}/{} "
				"sizes={}x{}/{}x{}/{}x{}/{}x{}",
				first.IsValid(),
				z.IsValid(),
				depth.IsValid(),
				validity.IsValid(),
				int(first.Format),
				int(z.Format),
				int(depth.Format),
				int(validity.Format),
				first.Width,
				first.Height,
				z.Width,
				z.Height,
				depth.Width,
				depth.Height,
				validity.Width,
				validity.Height
			);
			return false;
		}

		const auto depthRule = SecondSurfaceRule(first.Format);
		if (!depthRule) return false;

		EnterNamedPass(context.Name);
		SDL_GPUColorTargetInfo targets[2]{};
		targets[0].texture = depth.Texture;
		targets[1].texture = validity.Texture;
		for (auto &target : targets) {
			target.clear_color = SDL_FColor{0, 0, 0, 0};
			target.load_op = SDL_GPU_LOADOP_CLEAR;
			target.store_op = SDL_GPU_STOREOP_STORE;
			target.cycle = true;
		}
		SDL_GPUDepthStencilTargetInfo secondZ{};
		secondZ.texture = z.Texture;
		secondZ.clear_depth = SceneDepth::EMPTY;
		secondZ.load_op = SDL_GPU_LOADOP_CLEAR;
		secondZ.store_op = SDL_GPU_STOREOP_STORE;
		secondZ.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
		secondZ.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		secondZ.cycle = true;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, targets, 2, &secondZ);
		if (pass == nullptr) {
			ENGINE_ERROR("depth-peel: SDL_BeginGPURenderPass: {}", SDL_GetError());
			return false;
		}
		State->BindPipeline(
			pass,
			State->DepthPeelPipeline,
			Impl::PipelineFamily::DepthPeel,
			PackTargetFormats(std::array{depth.Format, validity.Format}, z.Format)
		);
		SDL_SetGPUViewport(pass, &Prepared.SceneViewport);
		SDL_SetGPUScissor(pass, &Prepared.SceneScissor);
		SDL_PushGPUVertexUniformData(Live.Command, 0, &Prepared.Frame, sizeof(Prepared.Frame));
		const core::Vector3 eye = Input.VisibilityCameraFrame.Position;
		const core::Vector3 forward = Input.VisibilityCameraFrame.LookVector();
		const std::array<glm::vec4, 2> peelUniforms{
			glm::vec4{forward.X, forward.Y, forward.Z, -forward.Dot(eye)},
			glm::vec4{depthRule->SourceQuantum, depthRule->NextRepresentable ? 1.0f : 0.0f, 0, 0},
		};
		SDL_PushGPUFragmentUniformData(Live.Command, 1, peelUniforms.data(), sizeof(peelUniforms));
		if (Prepared.HaveInstances && Prepared.PlainOpaque > 0) {
			State->BindInstanceBuffers(pass, State->InstanceIndexBuffer);
			const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
			SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			Result.DrawCalls += State->DrawSlots(
				Live.Command,
				pass,
				Prepared.SceneCount,
				Prepared.PlainOpaque,
				&Prepared.Lighting,
				first.Texture,
				State->OverlaySampler,
				nullptr,
				State->SurfaceSampler,
				0,
				Result.Triangles,
				nullptr,
				Impl::SlotSelection::All,
				Impl::VisibilityPass::Secondary,
				Prepared.Pipeline->Name
			);
		}
		SDL_EndGPURenderPass(pass);
		if (Prepared.Pbr != nullptr) Prepared.Pbr->PeeledDepth = first.Format;
		Count(RenderCounter::DepthPeelPixels, uint64_t(depth.Width) * depth.Height);
		return true;
	}

	bool ViewRecording::RecordNodeTransparentLayer(const graph::RunContext &context) {
		ReadLocalShadows(context);
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (!node || Prepared.PlainTransparent != Prepared.TransparentCount) return false;
		TransparentLayerWork work{
			.Meshes = Prepared.PlainTransparent,
			.Particles = Prepared.ParticleCount,
			.Ribbons = Prepared.RibbonCount,
		};
		const bool particleLayers = work.Particles != 0;
		const bool ribbonLayers = work.Ribbons != 0;
		const uint32_t first = Prepared.SceneCount + static_cast<uint32_t>(Prepared.OpaqueCount);
		for (uint32_t slot = first; slot < first + Prepared.PlainTransparent; ++slot)
			if (slot >= State->SlotShader.size() || State->SlotShader[slot].IsValid()) return false;
		const auto texture = [&](bool output, const char *port) {
			const auto &ports = output ? node->WritePorts : node->ReadPorts;
			const auto resources = output ? context.Writes : context.Reads;
			const auto found = std::find(ports.begin(), ports.end(), core::Name(port));
			if (found == ports.end()) return Impl::NamedTexture{};
			const size_t index = found - ports.begin();
			return index < resources.size() ? GraphTexture(resources[index], context, output)
											: Impl::NamedTexture{};
		};
		const auto opaque = texture(false, "opaque-z"), previous = texture(false, "previous-z");
		const bool hasPrevious =
			std::find(node->ReadPorts.begin(), node->ReadPorts.end(), core::Name("previous-z")) !=
			node->ReadPorts.end();
		if (hasPrevious && !previous.IsValid()) return false;
		const auto shadow = texture(false, "shadow");
		const auto colour = texture(true, "colour"), depth = texture(true, "depth"), z = texture(true, "z");
		if (!opaque.IsValid() || !colour.IsValid() || !depth.IsValid() || !z.IsValid() ||
			!HoldsDepth(opaque.Format) || !HoldsLightAndAlpha(colour.Format) ||
			!HoldsDistance(depth.Format) || !HoldsDepth(z.Format))
			return false;
		// The scene depth attachment can retain block-rounded capacity while
		// this view uses a smaller viewport starting at the same origin.
		if (opaque.Width < colour.Width || opaque.Height < colour.Height) return false;
		for (const auto &input : {depth, z, previous.IsValid() ? previous : z})
			if (input.Width != colour.Width || input.Height != colour.Height) return false;
		if ((previous.IsValid() && !HoldsDepth(previous.Format)) || !State->DepthLinearPipeline ||
			!State->EnsureTransparentLayer(colour.Format, z.Format))
			return false;
		auto *interface = Prepared.DrawInterface ? Input.GameInterfaceHook : nullptr;
		const size_t interfaceBatches = interface ? interface->WorldBatchCount() : 0;
		work.InterfaceBatches = static_cast<uint32_t>(interfaceBatches);
		const auto scratchColour = texture(true, "interface-colour"), scratchZ = texture(true, "interface-z");
		if (interfaceBatches &&
			(!interface->SupportsWorldLayers() ||
			 (interface->HasWorldOverlay() && !GraphEnabled(core::Name("spatial-overlay"))) ||
			 !scratchColour.IsValid() || !scratchZ.IsValid() || !HoldsLightAndAlpha(scratchColour.Format) ||
			 !HoldsDepth(scratchZ.Format) || scratchColour.Width != colour.Width ||
			 scratchColour.Height != colour.Height || scratchZ.Width != colour.Width ||
			 scratchZ.Height != colour.Height ||
			 !State->EnsureInterfaceLayer(scratchColour.Format, scratchZ.Format)))
			return false;
		EnterNamedPass(context.Name);
		uint32_t recordedPasses = 0;
		SDL_GPUColorTargetInfo targets[1]{};
		targets[0].texture = colour.Texture;
		for (auto &target : targets) {
			target.load_op = SDL_GPU_LOADOP_CLEAR;
			target.store_op = SDL_GPU_STOREOP_STORE;
			target.cycle = true;
		}
		SDL_GPUDepthStencilTargetInfo depthTarget{};
		depthTarget.texture = z.Texture;
		depthTarget.clear_depth = SceneDepth::EMPTY;
		depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
		depthTarget.store_op = SDL_GPU_STOREOP_STORE;
		depthTarget.cycle = true;
		for (uint32_t phase = 0; phase < work.PhaseCount(); ++phase) {
			targets[0].cycle = phase == 0;
			const TargetFormats layerFormats =
				PackTargetFormats(colour.Format, phase == 0 ? z.Format : SDL_GPU_TEXTUREFORMAT_INVALID);
			auto *pass =
				SDL_BeginGPURenderPass(Live.Command, targets, 1, phase == 0 ? &depthTarget : nullptr);
			if (!pass) return false;
			++recordedPasses;
			const auto eye = Input.VisibilityCameraFrame.Position;
			const auto forward = Input.VisibilityCameraFrame.LookVector();
			const std::array<glm::vec4, 3> capture{
				glm::vec4{eye.X, eye.Y, eye.Z, 0},
				glm::vec4{forward.X, forward.Y, forward.Z, 0},
				glm::vec4{phase == 0 && previous.IsValid() ? 1.f : 0.f, phase == 1 ? 1.f : 0.f, 0, 0}
			};
			const SDL_GPUTextureSamplerBinding bounds[] = {
				{opaque.Texture, State->OverlaySampler},
				{phase == 1			  ? z.Texture
				 : previous.IsValid() ? previous.Texture
									  : opaque.Texture,
				 State->OverlaySampler}
			};
			const SDL_GPUViewport viewport{0, 0, float(colour.Width), float(colour.Height), 0, 1};
			const SDL_Rect scissor{0, 0, int(colour.Width), int(colour.Height)};
			SDL_SetGPUViewport(pass, &viewport);
			SDL_SetGPUScissor(pass, &scissor);
			if (Prepared.PlainTransparent) {
				State->BindPipeline(
					pass,
					phase == 0 ? State->TransparentLayerPipeline : State->TransparentLayerColourPipeline,
					Impl::PipelineFamily::Other,
					layerFormats
				);
				SDL_BindGPUFragmentSamplers(pass, 13, bounds, 2);
				State->BindInstanceBuffers(pass);
				const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
				SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
				const auto frame =
					FrameUniforms::OfScene(Prepared.Matrices.ViewProjection, Prepared.LightViewProjection);
				SDL_PushGPUVertexUniformData(Live.Command, 0, &frame, sizeof(frame));
				SDL_PushGPUFragmentUniformData(
					Live.Command, 1, &Prepared.SceneLights, sizeof(Prepared.SceneLights)
				);
				SDL_PushGPUFragmentUniformData(Live.Command, 2, &State->Beams, sizeof(State->Beams));
				SDL_PushGPUFragmentUniformData(Live.Command, 3, capture.data(), sizeof(capture));
				auto lighting = LightingAt(Input.VisibilityViewer, 0, 0);
				if (!shadow.IsValid()) lighting.Flags.x = 0;
				Result.DrawCalls += State->DrawSlots(
					Live.Command,
					pass,
					first,
					Prepared.PlainTransparent,
					&lighting,
					shadow.IsValid() ? shadow.Texture : State->FallbackTexture,
					State->ShadowSampler ? State->ShadowSampler : State->OverlaySampler,
					nullptr,
					State->OverlaySampler,
					0,
					Result.Triangles,
					nullptr,
					Impl::SlotSelection::All,
					Impl::VisibilityPass::Secondary,
					Prepared.Pipeline->Name
				);
			}
			if (particleLayers || ribbonLayers) {
				const TargetPipeline &layerPipeline =
					particleLayers
						? (phase == 0 ? State->ParticleLayerPipeline : State->ParticleLayerColourPipeline)
						: (phase == 0 ? State->RibbonLayerPipeline : State->RibbonLayerColourPipeline);
				State->BindPipeline(pass, layerPipeline, Impl::PipelineFamily::Other, layerFormats);
				SDL_BindGPUFragmentSamplers(pass, 1, bounds, 2);
				SDL_PushGPUFragmentUniformData(Live.Command, 1, capture.data(), sizeof(capture));
				const auto layer =
					phase == 0 ? TransparentLayerPhase::Nearest : TransparentLayerPhase::Colour;
				if (particleLayers)
					Result.DrawCalls += State->DrawParticles(
						Live.Command,
						pass,
						Prepared.Matrices.ViewProjection,
						Input.VisibilityCameraFrame,
						Input.VisibilityViewer,
						Result.Triangles,
						Result.ParticlesDrawn,
						Result.Culled,
						Prepared.SceneLights,
						WorldColourTarget::Hdr,
						layer,
						0.0f,
						false,
						nullptr,
						Prepared.SceneHeight
					);
				if (ribbonLayers)
					Result.DrawCalls += State->DrawRibbons(
						Live.Command,
						pass,
						Prepared.Matrices.ViewProjection,
						Input.VisibilityCameraFrame,
						Input.VisibilityViewer,
						Input.RibbonRuns,
						Input.Source->RibbonFaces,
						Result.Triangles,
						WorldColourTarget::Hdr,
						layer,
						0,
						0.0f,
						Prepared.UpscaledHeight
					);
			}
			SDL_EndGPURenderPass(pass);
			// Capture one authored batch at the same projection, then peel its
			// actual colour/depth. This preserves authored discard and alpha.
			for (size_t batch = 0; batch < interfaceBatches; ++batch) {
				SDL_GPUColorTargetInfo scratch{};
				scratch.texture = scratchColour.Texture;
				scratch.load_op = SDL_GPU_LOADOP_CLEAR;
				scratch.store_op = SDL_GPU_STOREOP_STORE;
				scratch.cycle = phase == 0 && batch == 0;
				SDL_GPUDepthStencilTargetInfo scratchDepth{};
				scratchDepth.texture = scratchZ.Texture;
				scratchDepth.clear_depth = SceneDepth::EMPTY;
				scratchDepth.load_op = SDL_GPU_LOADOP_CLEAR;
				scratchDepth.store_op = SDL_GPU_STOREOP_STORE;
				scratchDepth.cycle = scratch.cycle;
				auto *batchPass = SDL_BeginGPURenderPass(Live.Command, &scratch, 1, &scratchDepth);
				if (!batchPass) return false;
				++recordedPasses;
				const SDL_GPUViewport viewport{0, 0, float(colour.Width), float(colour.Height), 0, 1};
				SDL_SetGPUViewport(batchPass, &viewport);
				const auto lighting = LightingAt(Input.VisibilityViewer, 0, 0);
				WorldInterfaceCapture capture;
				capture.Command = Live.Command;
				capture.Pass = batchPass;
				capture.ViewProjection = Prepared.Matrices.ViewProjection;
				capture.Camera = Input.VisibilityCameraFrame;
				capture.Ambient = {lighting.Ambient.x, lighting.Ambient.y, lighting.Ambient.z};
				capture.Sun = {lighting.Direction.x, lighting.Direction.y, lighting.Direction.z};
				capture.Width = colour.Width;
				capture.Height = colour.Height;
				capture.Formats = PackTargetFormats(scratchColour.Format, scratchZ.Format);
				const auto draws = interface->RecordWorldBatch(capture, batch);
				Result.DrawCalls += draws;
				SDL_EndGPURenderPass(batchPass);
				if (!draws) continue;
				SDL_GPUColorTargetInfo mergeTargets[1] = {targets[0]};
				for (auto &target : mergeTargets) {
					target.load_op = SDL_GPU_LOADOP_LOAD;
					target.cycle = false;
				}
				auto mergeDepth = depthTarget;
				mergeDepth.load_op = SDL_GPU_LOADOP_LOAD;
				mergeDepth.cycle = false;
				auto *merge =
					SDL_BeginGPURenderPass(Live.Command, mergeTargets, 1, phase == 0 ? &mergeDepth : nullptr);
				if (!merge) return false;
				++recordedPasses;
				State->BindPipeline(
					merge,
					phase == 0 ? State->InterfaceLayerPipeline : State->InterfaceLayerColourPipeline,
					Impl::PipelineFamily::Other,
					layerFormats
				);
				SDL_SetGPUViewport(merge, &viewport);
				const SDL_Rect scissor{0, 0, int(colour.Width), int(colour.Height)};
				SDL_SetGPUScissor(merge, &scissor);
				const SDL_GPUTextureSamplerBinding samplers[] = {
					{scratchColour.Texture, State->OverlaySampler},
					{scratchZ.Texture, State->OverlaySampler},
					{opaque.Texture, State->OverlaySampler},
					{phase == 1			  ? z.Texture
					 : previous.IsValid() ? previous.Texture
										  : opaque.Texture,
					 State->OverlaySampler}
				};
				SDL_BindGPUFragmentSamplers(merge, 0, samplers, 4);
				const auto eye = Input.VisibilityCameraFrame.Position;
				const auto forward = Input.VisibilityCameraFrame.LookVector();
				struct MergeUniforms {
					PassUnclip Inverse;
					glm::vec4 CameraDepth, Flags;
				} uniforms{
					Prepared.Uniforms.InverseViewProjection,
					{forward.X, forward.Y, forward.Z, -forward.Dot(eye)},
					{phase == 0 && previous.IsValid() ? 1.f : 0.f, phase == 1 ? 1.f : 0.f, 0, 0}
				};
				SDL_PushGPUFragmentUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
				SDL_DrawGPUPrimitives(merge, 3, 1, 0, 0);
				++Result.DrawCalls;
				SDL_EndGPURenderPass(merge);
				Count(RenderCounter::TransparentLayerInterfaceBatches, 1);
			}
		}

		// Body depth uses this same D32 reconstruction. Interpolated world depth
		// can put coincident glass in front of an opaque body after import.
		auto linearUniforms = Prepared.Uniforms;
		linearUniforms.Target.x = static_cast<float>(depth.Width);
		linearUniforms.Target.y = static_cast<float>(depth.Height);
		linearUniforms.Target.z = linearUniforms.Target.w = 1;
		linearUniforms.Direction.w = 1;
		const std::array linearBindings{
			SDL_GPUTextureSamplerBinding{z.Texture, Prepared.DepthBindings[0].sampler}
		};
		Fullscreen(
			context.Name,
			State->DepthLinearPipeline,
			depth,
			linearBindings,
			&linearUniforms,
			nullptr,
			SDL_FColor{}
		);
		++recordedPasses;
		Count(RenderCounter::TransparentLayerDepthBytes, depth.Bytes());
		Count(RenderCounter::TransparentLayerPasses, recordedPasses);
		Count(RenderCounter::TransparentLayerPixels, uint64_t(colour.Width) * colour.Height);
		return true;
	}

	bool ViewRecording::GlassInView() const {
		if (Prepared.Refuses(scene::RenderFeature::Refraction)) return false;
		const uint32_t first = Prepared.SceneCount + static_cast<uint32_t>(Prepared.OpaqueCount);
		const SlotTable<float> &factors = State->SlotTransmissionFactor;
		for (uint32_t index = 0; index < Prepared.PlainTransparent && first + index < factors.size(); ++index)
			if (factors[first + index] > 0.00001f) return true;
		return false;
	}

	SDL_GPUTexture *ViewRecording::RecordEyeTint(SDL_GPUTexture *depth, uint8_t turn) {
		if (test_support::EyeTintOff.Armed() || depth == nullptr) return nullptr;
		const uint32_t first = Prepared.SceneCount + static_cast<uint32_t>(Prepared.OpaqueCount);
		std::vector<ClearLook::Thing> things;
		things.reserve(Prepared.PlainTransparent);
		for (uint32_t index = 0; index < Prepared.PlainTransparent; ++index) {
			const uint8_t held = Live.UnderWater.empty() ? RecordingState::NO_WATER : Live.UnderWater[index];
			if (held == turn || turn == RecordingState::NO_WATER)
				things.push_back({first + index, nullptr, held != turn});
		}
		if (State->ClearSeen == nullptr) State->ClearSeen = std::make_shared<EyeTint>();
		const EyeTint::View seen{
			Prepared.Matrices.ViewProjection,
			Prepared.CameraEye,
			Prepared.Uniforms.CameraDepth,
			Prepared.SceneWidth,
			Prepared.SceneHeight,
			depth,
			Prepared.Uniforms.Planes.y
		};
		const bool any = State->ClearSeen->Record(
			*State, Live.Command, things, Prepared.SceneCount, seen, Result.DrawCalls
		);
		return any ? State->ClearSeen->Image() : nullptr;
	}

	void ViewRecording::TintBehind(
		SDL_GPURenderPass *pass,
		const CaptureBlendSlot &thing,
		const glm::mat4 &viewProjection,
		const core::Vector3 &eye
	) {
		if (test_support::EyeTintOff.Armed() || !EyeTint::Colours(*State, thing.Slot, thing.Source)) return;
		if (State->ClearSeen == nullptr) State->ClearSeen = std::make_shared<EyeTint>();
		const TargetFormats formats = State->ActiveFormats;
		State->ClearSeen->Behind(
			*State,
			Live.Command,
			pass,
			thing.Slot,
			thing.Source,
			viewProjection,
			{eye.X, eye.Y, eye.Z},
			Result.DrawCalls
		);
		PrimeScenePass(pass, Prepared.SceneLights, WorldColourTarget::Hdr, formats);
		State->BindPipeline(
			pass, State->HdrTransparentPipeline, Impl::PipelineFamily::HdrTransparent, formats
		);
	}

	void ViewRecording::DrawBlended(
		SDL_GPURenderPass *pass, const TargetFormats &formats, bool hdr, SDL_GPUTexture *takes, uint8_t turn
	) {
		if (Prepared.PlainTransparent == 0) return;
		State->BindPipeline(
			pass,
			hdr ? State->HdrTransparentPipeline : State->TransparentPipeline,
			hdr ? Impl::PipelineFamily::HdrTransparent : Impl::PipelineFamily::Transparent,
			formats
		);
		// One that is missing has another texture in its place: the uniforms say not to read it.
		SDL_GPUTexture *const shadow =
			State->ShadowTexture != nullptr ? State->ShadowTexture : State->FallbackTexture;
		SDL_GPUSampler *const shadowSampler =
			State->ShadowSampler != nullptr ? State->ShadowSampler : State->OverlaySampler;
		const LightingUniforms lighting = LightingAt(Input.VisibilityViewer, 0.0f, 0.0f);
		State->ClearTakes = takes;
		const auto held = [&](uint32_t index) {
			return Live.UnderWater.empty() ? RecordingState::NO_WATER : Live.UnderWater[index];
		};
		SDL_GPUViewport window{
			0.0f, 0.0f, float(Prepared.SceneWidth), float(Prepared.SceneHeight), 0.0f, 1.0f
		};
		for (uint32_t index = 0; index < Prepared.PlainTransparent;) {
			const uint8_t run = held(index);
			const uint32_t from = index;
			while (index < Prepared.PlainTransparent && held(index) == run)
				++index;
			const bool before = run != turn;
			if (before && turn != RecordingState::NO_WATER) continue;
			// Water was drawn over it before there was a sky, which hides what it covers. At the
			// farthest depth it passes where nothing else was drawn, and nowhere else.
			if (before) {
				window.min_depth = window.max_depth = SceneDepth::EMPTY;
				SDL_SetGPUViewport(pass, &window);
			}
			Result.DrawCalls += State->DrawSlots(
				Live.Command,
				pass,
				Prepared.SceneCount + static_cast<uint32_t>(Prepared.OpaqueCount) + from,
				index - from,
				&lighting,
				shadow,
				shadowSampler,
				nullptr,
				State->SurfaceSampler != nullptr ? State->SurfaceSampler : shadowSampler,
				0,
				Result.Triangles,
				nullptr,
				Impl::SlotSelection::All,
				Impl::VisibilityPass::MainCamera,
				Prepared.Pipeline->Name
			);
			if (before) {
				window.min_depth = 0.0f;
				window.max_depth = 1.0f;
				SDL_SetGPUViewport(pass, &window);
			}
		}
		State->ClearTakes = nullptr;
	}

	bool ViewRecording::RecordNodeTransparent(const graph::RunContext &context) {
		ReadLocalShadows(context);
		const bool drawInterface = Prepared.DrawInterface && Input.GameInterfaceHook != nullptr &&
								   Input.GameInterfaceHook->AffectsScene();
		const bool captureDepth = Input.Source->SpatialSnapshotSequence != 0 &&
								  Input.Source->SnapshotLayersKnown && Input.Source->CaptureSpatialDepth;

		ENGINE_PROFILE_CAT("transparent pass", core::ProfileCategory::Render);
		// Publish the incoming scene even when no transparent hosts draw.

		if (!Live.Activity.Transparent) {
			if (context.Reads.empty() || context.Writes.empty()) return false;
			State->RefractionTexture = nullptr;
			State->RefractionSampler = nullptr;
			State->RefractionGuardTexture = nullptr;
			return PublishIdentity(context, context.Reads.front(), context.Writes.front());
		}

		Impl::NamedTexture source;
		Impl::NamedTexture target;
		if (!context.Reads.empty()) {
			source = GraphTexture(context.Reads.front(), context, false);
		}
		for (const graph::ResourceId resource : context.Writes) {
			target = GraphTexture(resource, context, true);
			if (target.IsValid()) {
				break;
			}
		}
		State->RefractionGuardTexture = nullptr;
		// A grid-only view publishes colour and grid together, preserving the
		// incoming image for branches and captures without an extra scene copy.
		const bool gridOnly = Live.Activity.Grid && Prepared.PlainTransparent == 0 && !drawInterface &&
							  Prepared.ParticleCount == 0 && Prepared.RibbonCount == 0 &&
							  !Live.Activity.Highlights;
		if (gridOnly && !captureDepth && WritesLight(context.Writes, target) &&
			ComposeGroundGrid(context.Name, source, target)) {
			State->RefractionTexture = nullptr;
			State->RefractionSampler = nullptr;
			StageHistoryWrites(context, Live.Command);
			return true;
		}
		const bool exactCopy = source.IsValid() && target.IsValid() && source.Format == target.Format &&
							   source.Width == target.Width && source.Height == target.Height;
		if (!exactCopy || source.Texture == target.Texture) EnterNamedPass(context.Name);
		const bool published = [&] {
			ENGINE_PROFILE_CAT("carry scene image", core::ProfileCategory::Render);
			return exactCopy ? CopyImage(context.Name, source, target)
							 : DrawImage(source, target, SDL_GPU_LOADOP_CLEAR);
		}();
		if (!published) {
			ENGINE_WARN("'{}' needs a scene image and an output image", context.Name.Text());
			return false;
		}
		// Glass without an image to bend blends over what is behind it.
		const bool bends = !Prepared.Refuses(scene::RenderFeature::Refraction);
		const bool hasTransmission = GlassInView();
		// What rays found at the glass stands in for the wider picture.
		const Impl::NamedTexture traced =
			Live.GlassTraced ? ReadPort(context, core::Name("traced-glass")) : Impl::NamedTexture{};
		State->RefractionGuardTraced = traced.IsValid();
		if (hasTransmission && traced.IsValid()) State->RefractionGuardTexture = traced.Texture;
		// Source slots contain every opaque row before camera culling, so this
		// wider raster can see geometry the presentation frustum rejected.
		const uint32_t guardWidth = Prepared.SceneWidth + Prepared.SceneWidth / 2;
		const uint32_t guardHeight = Prepared.SceneHeight + Prepared.SceneHeight / 2;
		if (hasTransmission && !State->RefractionGuardTraced && Prepared.Pbr != nullptr &&
			Prepared.SceneOpaque > 0 && guardWidth <= 4096 && guardHeight <= 4096 &&
			State->HdrOpaquePipeline != nullptr &&
			State->EnsureRefractionGuard(*Prepared.Pbr, guardWidth, guardHeight)) {
			ENGINE_PROFILE_CAT("refraction guard", core::ProfileCategory::Render);
			const SDL_GPUViewport guardViewport{
				0.0f, 0.0f, static_cast<float>(guardWidth), static_cast<float>(guardHeight), 0.0f, 1.0f
			};
			SDL_GPURenderPass *guard = OpenScenePass(
				Prepared.Pbr->RefractionGuard,
				Prepared.Pbr->RefractionGuardDepth,
				PackTargetFormats(SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, State->DepthFormat),
				false,
				&guardViewport,
				Prepared.SceneLights,
				nullptr,
				WorldColourTarget::Hdr
			);
			if (guard != nullptr) {
				glm::mat4 guardProjection = Prepared.Matrices.Projection;
				for (int column = 0; column < 4; ++column) {
					guardProjection[column][0] *= static_cast<float>(Prepared.SceneWidth) / guardWidth;
					guardProjection[column][1] *= static_cast<float>(Prepared.SceneHeight) / guardHeight;
				}
				const auto guardFrame = FrameUniforms::OfScene(
					guardProjection * Prepared.Matrices.View, Prepared.LightViewProjection
				);
				SDL_PushGPUVertexUniformData(Live.Command, 0, &guardFrame, sizeof(guardFrame));
				const LightingUniforms guardLighting = LightingAt(Input.VisibilityViewer, 0.0f, 0.0f);
				Result.DrawCalls += State->DrawSlots(
					Live.Command,
					guard,
					0,
					static_cast<uint32_t>(Prepared.SceneOpaque),
					&guardLighting,
					State->ShadowTexture,
					State->ShadowSampler,
					nullptr,
					State->SurfaceSampler,
					0,
					Result.Triangles,
					nullptr,
					Impl::SlotSelection::All,
					Impl::VisibilityPass::Secondary,
					Prepared.Pipeline->Name
				);
				SDL_EndGPURenderPass(guard);
				State->RefractionGuardTexture = Prepared.Pbr->RefractionGuard;
				Count(RenderCounter::RefractionGuardPixels, uint64_t(guardWidth) * guardHeight);
			}
		}

		const auto &grid = Input.Source->Grid;
		const bool drawGrid = grid.Enabled && grid.Strength != 0.0f;
		if (!drawGrid && Prepared.PlainTransparent == 0 && !drawInterface && Prepared.ParticleCount == 0 &&
			Prepared.RibbonCount == 0 && !captureDepth) {
			State->RefractionTexture = nullptr;
			State->RefractionSampler = nullptr;
			State->RefractionGuardTexture = nullptr;
			return true;
		}
		const bool hdr = WritesLight(context.Writes, target);
		const auto worldTarget = hdr ? WorldColourTarget::Hdr : WorldColourTarget::Display;
		SDL_GPUTexture *const takes =
			hasTransmission && bends && !State->RefractionGuardTraced
				? RecordEyeTint(ReadPort(context, core::Name("linear-depth")).Texture)
				: nullptr;
		SDL_GPUTexture *const haze = RecordHazeBefore(takes);
		State->RefractionTexture = bends ? source.Texture : nullptr;
		State->RefractionSampler = Live.Sampler;
		Live.ColourTarget.texture = target.Texture;
		Live.ColourTarget.load_op = SDL_GPU_LOADOP_LOAD;
		Live.ColourTarget.store_op = SDL_GPU_STOREOP_STORE;
		Live.ColourTarget.cycle = false;
		// Empty mirror and portal overlays may skip their passes entirely.
		// Load opaque depth here instead of inheriting their attachment state.
		Live.DepthTarget.load_op = SDL_GPU_LOADOP_LOAD;
		Live.DepthTarget.store_op = SDL_GPU_STOREOP_STORE;
		Live.DepthTarget.cycle = false;

		InvalidateBackgroundTexture(Live.DepthTarget.texture);
		if (captureDepth) (void)ReserveSpatialDepth();
		SDL_GPURenderPass *pass =
			SDL_BeginGPURenderPass(Live.Command, &Live.ColourTarget, 1, &Live.DepthTarget);
		if (pass == nullptr) {
			State->RefractionTexture = nullptr;
			State->RefractionSampler = nullptr;
			State->RefractionGuardTexture = nullptr;
			return false;
		}
		Count(RenderCounter::TransparentRasterPasses, 1);
		// **The light set, pushed once for the whole pass.** Uniform state
		// on a command buffer persists until it is replaced, so one push
		// before the draws serves every one of them - which is the whole
		// reason this is a second buffer rather than fields on the
		// per-draw `LightingUniforms`.
		SDL_PushGPUFragmentUniformData(Live.Command, 1, &Prepared.SceneLights, sizeof(Prepared.SceneLights));

		// **The beams, beside the lights and for the same reason.**
		// Which holes carry a shadow is a fact about the frame, so it
		// is pushed once per pass rather than per draw - and it is
		// pushed even when there are none, because a stale block from
		// a previous frame would shadow through a hole that is no
		// longer there.
		SDL_PushGPUFragmentUniformData(Live.Command, 2, &State->Beams, sizeof(State->Beams));

		// **The world's rectangle inside an attachment that is larger than
		// it.** Without this the pass inherits a viewport covering the whole
		// texture, and a block-rounded target would draw the world into
		// 1600x960 while the panel shows the 1600x900 corner - the image
		// squashed by the rounding. Set once here and inherited by the
		// transparent draws in the same pass. See `SCENE_TARGET_BLOCK`.
		//
		// Correct on the window path too, where the two sizes are equal and
		// this restates the default rather than changing it.
		const SDL_GPUViewport view{
			0.0f,
			0.0f,
			static_cast<float>(Prepared.SceneWidth),
			static_cast<float>(Prepared.SceneHeight),
			0.0f,
			1.0f
		};
		SDL_SetGPUViewport(pass, &view);

		// The scissor goes with it. A viewport shrinks what is drawn but
		// does not clip what a pipeline with no depth test could still
		// scribble outside it, and the border is memory nothing owns.
		const SDL_Rect scissor{
			0, 0, static_cast<int>(Prepared.SceneWidth), static_cast<int>(Prepared.SceneHeight)
		};
		SDL_SetGPUScissor(pass, &scissor);

		// The grid overlays opaque parts and precedes every transparent draw.
		const TargetFormats formats = PackTargetFormats(target.Format, Live.DepthFormat);
		DrawGroundGrid(
			pass, Prepared.Matrices.ViewProjection, Input.VisibilityCameraFrame, worldTarget, formats
		);

		if (Prepared.PlainTransparent > 0 || drawInterface || Prepared.ParticleCount > 0 ||
			Prepared.RibbonCount > 0) {
			const glm::mat4 &viewProjection = Prepared.Matrices.ViewProjection;

			const auto frameUniforms = FrameUniforms::OfScene(viewProjection, Prepared.LightViewProjection);

			OverlayRecordStatus worldStatus = OverlayRecordStatus::Complete;
			const auto waits = Live.MouthsDrawn ? nullptr : SignsBeforeMouths();
			const auto recordWorld = [&](bool alwaysOnTop) {
				ENGINE_PROFILE_CAT("draw world interface", core::ProfileCategory::Interface);
				WorldInterfaceCapture capture{
					Live.Command,
					pass,
					viewProjection,
					Input.VisibilityCameraFrame,
					core::Color3{State->Ambient.x, State->Ambient.y, State->Ambient.z},
					core::Vector3{State->Sun.x, State->Sun.y, State->Sun.z},
					Prepared.SceneWidth,
					Prepared.SceneHeight,
					0,
					0,
					formats
				};
				if (waits)
					capture.Takes = [&](const core::Vector3 &middle, float reach) {
						const std::optional<size_t> place = waits(middle, reach);
						if (place) Live.SignsAtMouths->Waiting[*place] = 1;
						return !place;
					};
				uint32_t draws = 0;
				const auto status =
					Input.GameInterfaceHook->RecordWorldChecked(capture, alwaysOnTop, worldTarget, draws);
				if (status == OverlayRecordStatus::Failed ||
					(status == OverlayRecordStatus::Unknown && worldStatus == OverlayRecordStatus::Complete))
					worldStatus = status;
				Result.DrawCalls += draws;
			};
			if (drawInterface) recordWorld(false);

			// Bound after the world interface, which leaves its own pipeline,
			// vertex and index buffers and vertex uniforms on the pass.
			State->BindPipeline(
				pass,
				hdr ? State->HdrOpaquePipeline : State->OpaquePipeline,
				hdr ? Impl::PipelineFamily::HdrOpaque : Impl::PipelineFamily::Opaque,
				formats
			);

			if (Prepared.HaveInstances) {
				State->BindInstanceBuffers(pass);
				const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
				SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			}
			SDL_PushGPUVertexUniformData(Live.Command, 0, &frameUniforms, sizeof(frameUniforms));
			const LightingUniforms lighting = LightingAt(Input.VisibilityViewer, 0.0f, 0.0f);
			SDL_PushGPUFragmentUniformData(Live.Command, 0, &lighting, sizeof(lighting));

			if (Prepared.TransparentCount > 0) {
				// Same pass, same depth attachment, different pipeline -
				// blending on and depth writes off. A separate render pass
				// would have to reload the depth buffer, and the whole point
				// is that these fragments are tested against what the opaque
				// pass already wrote.
				//
				// Still its own stage, sharing a render pass. What the list
				// describes is what is drawn and in what order, not how many
				// times a target is bound.
				State->HazeBefore = haze;
				DrawBlended(pass, formats, hdr, takes);
				State->HazeBefore = nullptr;
			}

			// --- particles ---------------------------------------------
			//
			// **After every blended run and inside the same pass**, which is
			// the arrangement the header states: a particle is depth-tested
			// against the world and drawn over the glass. Sorting half a
			// million particles into the geometry's own order would cost more
			// than the artefact of not doing it.
			//
			// **Not their own node**, deliberately. Particles share the ordered
			// transparent target and depth state, so the graph's `transparent`
			// node owns them along with blended geometry. Splitting that node
			// would require a resource edge and an independently executable
			// backend operation, not another fixed pass label in this body.
			if (Prepared.ParticleCount > 0) {
				const Impl::NamedTexture linear = ReadPort(context, core::Name("linear-depth"));
				const Impl::SceneBehind behind{
					linear.Texture,
					{static_cast<float>(linear.Width) / static_cast<float>(Prepared.SceneWidth),
					 static_cast<float>(linear.Height) / static_cast<float>(Prepared.SceneHeight)},
					Prepared.Uniforms.CameraDepth
				};
				Result.DrawCalls += State->DrawParticles(
					Live.Command,
					pass,
					viewProjection,
					Input.VisibilityCameraFrame,
					Input.VisibilityViewer,
					Result.Triangles,
					Result.ParticlesDrawn,
					Result.Culled,
					Prepared.SceneLights,
					worldTarget,
					TransparentLayerPhase::None,
					0.0f,
					EyeInWater(),
					linear.IsValid() ? &behind : nullptr,
					Prepared.SceneHeight
				);
			}

			// The beams and trails, after the particles. See the header for
			// why the order is fixed rather than sorted.
			if (Prepared.RibbonCount > 0) {
				ENGINE_PROFILE_CAT("draw ribbons", core::ProfileCategory::Particles);
				Result.DrawCalls += State->DrawRibbons(
					Live.Command,
					pass,
					viewProjection,
					Input.VisibilityCameraFrame,
					Input.VisibilityViewer,
					Input.RibbonRuns,
					Input.Source->RibbonFaces,
					Result.Triangles,
					worldTarget,
					TransparentLayerPhase::None,
					0,
					0.0f,
					Prepared.UpscaledHeight
				);
			}

			if (drawInterface) recordWorld(true);

			Live.SpatialWorldStatus =
				drawInterface ? worldStatus
							  : (Input.Source->SnapshotSpatialCommands ? OverlayRecordStatus::Failed
																	   : OverlayRecordStatus::Complete);
		}

		SDL_EndGPURenderPass(pass);
		if (captureDepth && RecordSpatialDepth(Live.DepthTarget.texture))
			Live.SnapshotNodeOutput = target.Texture;
		// The deferred resolve has consumed the opaque G-buffer by this point.
		// Overlay the sorted transmissive tail into those metadata attachments
		// only now, so data capture sees its authored labels and factors without
		// making the deferred lighting source contain the glass itself.
		if (Prepared.PlainTransparent > 0 && Prepared.Pbr != nullptr &&
			State->GBufferTransparentPipeline != nullptr) {
			ENGINE_PROFILE_CAT("glass metadata", core::ProfileCategory::Render);
			Live.EmptyGBufferNormals = false;
			Impl::PbrSlot &pbr = *Prepared.Pbr;
			SDL_GPUColorTargetInfo metadata[8]{};
			SDL_GPUTexture *const textures[] = {
				pbr.Albedo.Texture,
				pbr.Normal.Texture,
				pbr.Material.Texture,
				pbr.Emissive.Texture,
				pbr.ObjectIds.Texture,
				pbr.SemanticIds.Texture,
				pbr.PartIds.Texture,
				pbr.MeshUv.Texture,
			};
			bool valid = true;
			for (size_t index = 0; index < std::size(metadata); ++index) {
				metadata[index].texture = textures[index];
				metadata[index].load_op = SDL_GPU_LOADOP_LOAD;
				metadata[index].store_op = SDL_GPU_STOREOP_STORE;
				metadata[index].cycle = false;
				valid = valid && textures[index] != nullptr;
			}
			if (valid) {
				auto metadataDepth = Live.DepthTarget;
				metadataDepth.load_op = SDL_GPU_LOADOP_LOAD;
				metadataDepth.store_op = SDL_GPU_STOREOP_STORE;
				metadataDepth.cycle = false;
				auto *metadataPass = SDL_BeginGPURenderPass(Live.Command, metadata, 8, &metadataDepth);
				if (metadataPass != nullptr) {
					State->BindPipeline(
						metadataPass,
						State->GBufferTransparentPipeline,
						Impl::PipelineFamily::Other,
						GBufferFormats(pbr, Live.DepthFormat)
					);
					State->BindInstanceBuffers(metadataPass);
					const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
					SDL_BindGPUIndexBuffer(metadataPass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
					const auto frame = FrameUniforms::OfScene(
						Prepared.Matrices.ViewProjection, Prepared.LightViewProjection
					);
					SDL_PushGPUVertexUniformData(Live.Command, 0, &frame, sizeof(frame));
					const auto metadataLighting = LightingAt(Input.VisibilityViewer, 0.0f, 0.0f);
					Result.DrawCalls += State->DrawSlots(
						Live.Command,
						metadataPass,
						static_cast<uint32_t>(Prepared.SceneCount + Prepared.OpaqueCount),
						Prepared.PlainTransparent,
						&metadataLighting,
						State->ShadowTexture,
						State->ShadowSampler,
						nullptr,
						State->SurfaceSampler,
						0,
						Result.Triangles,
						nullptr,
						Impl::SlotSelection::All,
						Impl::VisibilityPass::Secondary,
						Prepared.Pipeline->Name
					);
					SDL_EndGPURenderPass(metadataPass);
				}
			}
		}
		State->RefractionTexture = nullptr;
		State->RefractionGuardTexture = nullptr;
		State->RefractionSampler = nullptr;
		return true;
	}
}
