// The material head and the ordered tail: every instanced draw the eye's own
// camera makes.
//
// The blended tail shares the opaque depth attachment. Transparent-layer
// capture instead owns a nearest-fragment attachment and exports unblended
// radiance/depth for deferred composition. The
// particles and the ribbons ride in the transparent node for the same reason -
// see its own comment for why they are not a node of their own.

#include "../SecondSurfaceDepth.hpp"
#include "TransparentLayerWork.hpp"
#include "capture/ViewRecording.hpp"
#include "presentation/GpuDrawPackets.hpp"
#include "resources/Tessellation.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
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
#include <exception>
#include <limits>
#include <vector>

namespace engine::render {

	void ViewRecording::RegisterGeometryNodes(ContextNodeTable<ViewRecording> &frameNodes) {
		frameNodes.Set(core::Name("tessellate"), &ViewRecording::RecordNodeTessellate);

		frameNodes.Set(core::Name("tessellated-draw"), &ViewRecording::RecordNodeTessellatedDraw);

		frameNodes.Set(core::Name("forward"), &ViewRecording::RecordNodeForward);

		frameNodes.Set(core::Name("gbuffer"), &ViewRecording::RecordNodeGbuffer);

		frameNodes.Set(core::Name("depth-peel"), &ViewRecording::RecordNodeDepthPeel);

		frameNodes.Set(core::Name("transparent-layer"), &ViewRecording::RecordNodeTransparentLayer);

		frameNodes.Set(core::Name("transparent"), &ViewRecording::RecordNodeTransparent);
	}

	bool ViewRecording::RecordNodeTessellate(const graph::RunContext &context) {
		if (context.Writes.size() != 3 || Command == nullptr || State->Meshes.Vertices() == nullptr ||
			State->Meshes.Indices() == nullptr || State->InstanceIndexBuffer == nullptr)
			return false;
		SDL_GPUBuffer *vertices = GraphBuffer(context.Writes[0], context, true);
		SDL_GPUBuffer *indices = GraphBuffer(context.Writes[1], context, true);
		SDL_GPUBuffer *commands = GraphBuffer(context.Writes[2], context, true);
		if (vertices == nullptr || indices == nullptr || commands == nullptr) return false;
		const auto *vertexDesc = Pipeline->Graph.FindResourceDesc(context.Writes[0]);
		const auto *indexDesc = Pipeline->Graph.FindResourceDesc(context.Writes[1]);
		const auto *commandDesc = Pipeline->Graph.FindResourceDesc(context.Writes[2]);
		if (vertexDesc == nullptr || indexDesc == nullptr || commandDesc == nullptr) return false;
		const TessellationCapacity capacity{
			static_cast<uint32_t>(vertexDesc->Bytes(SceneWidth, SceneHeight) / sizeof(GpuTessellationVertex)),
			static_cast<uint32_t>(indexDesc->Bytes(SceneWidth, SceneHeight) / sizeof(uint32_t)),
			static_cast<uint32_t>(
				commandDesc->Bytes(SceneWidth, SceneHeight) / (TESSELLATION_COMMAND_WORDS * sizeof(uint32_t))
			)
		};
		const graph::Node *node = Pipeline->Graph.Find(context.Node);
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
			const glm::vec4 clipCentre = Matrices.ViewProjection * glm::vec4{centre, 1.0f};
			if (!std::isfinite(clipCentre.w) || std::abs(clipCentre.w) < 1e-5f) return 0.0f;
			const glm::vec2 centreNdc = glm::vec2(clipCentre) / clipCentre.w;
			float pixels = 0.0f;
			for (const glm::vec3 axis :
				 {glm::vec3{radius, 0.0f, 0.0f},
				  glm::vec3{0.0f, radius, 0.0f},
				  glm::vec3{0.0f, 0.0f, radius}}) {
				const glm::vec4 clip = Matrices.ViewProjection * glm::vec4{centre + axis, 1.0f};
				if (std::isfinite(clip.w) && std::abs(clip.w) >= 1e-5f)
					pixels = std::max(
						pixels,
						glm::length(glm::vec2(clip) / clip.w - centreNdc) * 0.5f *
							std::max(SceneWidth, SceneHeight)
					);
			}
			return pixels * 2.0f;
		};
		std::vector<TessellationRequest> requests;
		bool fallback = false;
		for (uint32_t slot = SceneCount; slot < SceneCount + PlainOpaque && slot < State->SlotMesh.size();
			 ++slot) {
			const MeshEntry *mesh = State->SlotMesh[slot];
			if (mesh == nullptr) continue;
			// The compute input is the unpacked MeshVertex stream. Draw the entire
			// range coarsely when a source cannot use that layout.
			if (mesh->Packed) {
				fallback = true;
				break;
			}
			const uint32_t source = slot - SceneCount;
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
		std::memcpy(
			SDL_MapGPUTransferBuffer(State->Device, State->Tessellation.Transfer, false),
			plan.Entries.data(),
			plan.Entries.size() * sizeof(GpuTessellationPlan)
		);
		SDL_UnmapGPUTransferBuffer(State->Device, State->Tessellation.Transfer);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(Command);
		SDL_GPUTransferBufferLocation source{State->Tessellation.Transfer, 0};
		SDL_GPUBufferRegion destination{
			State->Tessellation.Plans,
			0,
			static_cast<uint32_t>(plan.Entries.size() * sizeof(GpuTessellationPlan))
		};
		SDL_UploadToGPUBuffer(copy, &source, &destination, false);
		SDL_EndGPUCopyPass(copy);
		if (State->Tessellation.Compute == nullptr)
			State->Tessellation.Compute = State->LoadComputePipeline("tessellate.comp", 0, 3, 0, 3, 64, 1);
		if (State->Tessellation.Compute == nullptr) return false;
		EnterNamedPass(context.Name);
		SDL_GPUStorageBufferReadWriteBinding writes[3]{};
		writes[0].buffer = vertices;
		writes[1].buffer = indices;
		writes[2].buffer = commands;
		SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(Command, nullptr, 0, writes, 3);
		if (pass == nullptr) return false;
		SDL_BindGPUComputePipeline(pass, State->Tessellation.Compute);
		SDL_GPUBuffer *reads[]{State->Meshes.Vertices(), State->Meshes.Indices(), State->Tessellation.Plans};
		SDL_BindGPUComputeStorageBuffers(pass, 0, reads, 3);
		const uint32_t counts[]{
			State->Tessellation.Count, capacity.Vertices, capacity.Indices, capacity.Commands
		};
		SDL_PushGPUComputeUniformData(Command, 0, counts, sizeof(counts));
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
		depthTarget.clear_depth = 1.0f;
		depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
		depthTarget.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Command, &target, 1, &depthTarget);
		if (pass == nullptr) return false;
		if (State->HdrOpaquePipeline == nullptr) {
			SDL_EndGPURenderPass(pass);
			return false;
		}
		State->BindPipeline(pass, State->HdrOpaquePipeline, Impl::PipelineFamily::HdrOpaque);
		State->BindInstanceBuffers(pass, State->InstanceIndexBuffer);
		if (State->Tessellation.Fallback) {
			const SDL_GPUBufferBinding coarse{State->Meshes.Indices(), 0};
			SDL_BindGPUIndexBuffer(pass, &coarse, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			SDL_SetGPUViewport(pass, &SceneViewport);
			SDL_SetGPUScissor(pass, &SceneScissor);
			SDL_PushGPUVertexUniformData(Command, 0, &Frame, sizeof(Frame));
			Result.DrawCalls += State->DrawSlots(
				Command,
				pass,
				SceneCount,
				PlainOpaque,
				&Lighting,
				State->ShadowTexture,
				State->ShadowSampler,
				nullptr,
				State->SurfaceSampler,
				0,
				Result.Triangles,
				nullptr,
				Impl::SlotSelection::All,
				Impl::VisibilityPass::MainCamera,
				Pipeline->Name
			);
			SDL_EndGPURenderPass(pass);
			return true;
		}
		const SDL_GPUBufferBinding vertex{vertices, 0};
		SDL_BindGPUVertexBuffers(pass, 0, &vertex, 1);
		const SDL_GPUBufferBinding index{indices, 0};
		SDL_BindGPUIndexBuffer(pass, &index, SDL_GPU_INDEXELEMENTSIZE_32BIT);
		SDL_SetGPUViewport(pass, &SceneViewport);
		SDL_SetGPUScissor(pass, &SceneScissor);
		SDL_PushGPUVertexUniformData(Command, 0, &Frame, sizeof(Frame));
		for (uint32_t command = 0; command < State->Tessellation.Count; ++command) {
			const GpuTessellationPlan &entry = State->Tessellation.Entries[command];
			if (entry.Instance >= SceneCount && entry.Instance - SceneCount < State->DrawOrder.size()) {
				State->RecordVisibilityCandidates(
					std::span(&State->SceneInstances[State->DrawOrder[entry.Instance - SceneCount]], 1)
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
				entry.Instance >= State->SlotPackedPbrChannels.size() ||
				entry.Instance >= State->SlotSeam.size() || entry.Instance >= State->SlotSeamFirst.size() ||
				entry.Instance >= State->SlotSeamSecond.size() ||
				entry.Instance >= State->SlotSeamCentre.size() ||
				entry.Instance >= State->SlotSeamLight.size())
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
				  State->SlotPackedPbrMap[entry.Instance]})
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
				SDL_GPUTexture *found = State->Textures.Find(texture, owner);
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
					SDL_GPUTexture *map = State->Textures.Find(name, mapOwner);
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
				SDL_GPUTexture *packedPbr = State->Textures.Find(
					packedName,
					State->TextureContentOwnerWithFallback(
						packedName,
						State->SlotContentOwner[entry.Instance],
						State->SlotImageGraphWorld[entry.Instance],
						State->SlotImageGraphFallbackWorld[entry.Instance]
					)
				);
				SDL_GPUSampler *sampler =
					State->SlotResample[entry.Instance] == scene::SurfaceResampleMode::Pixelated
						? State->Textures.PixelSampler()
						: State->Textures.Sampler();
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
					{sampled != nullptr ? sampled : State->FallbackTexture, sampler},
					{State->BeamTexture != nullptr ? State->BeamTexture : State->FallbackTexture,
					 beamSampler},
					{normal != nullptr ? normal : State->FallbackTexture, sampler},
					{roughness != nullptr ? roughness : State->FallbackTexture, sampler},
					{occlusion != nullptr ? occlusion : State->FallbackTexture, sampler},
					{emissive != nullptr ? emissive : State->FallbackTexture, sampler},
					{height != nullptr ? height : State->FallbackTexture, sampler},
					{metalness != nullptr ? metalness : State->FallbackTexture, sampler},
					{packedPbr != nullptr ? packedPbr : State->FallbackTexture, sampler},
					{State->RefractionTexture != nullptr ? State->RefractionTexture : State->FallbackTexture,
					 State->RefractionSampler != nullptr ? State->RefractionSampler : fallbackSampler},
					{State->RefractionGuardTexture != nullptr ? State->RefractionGuardTexture
															  : State->FallbackTexture,
					 State->RefractionSampler != nullptr ? State->RefractionSampler : fallbackSampler}
				};
				SDL_BindGPUFragmentSamplers(pass, 0, bindings, 13);
				const auto cloudGeneration = State->WeatherFieldOf(Request.World, Pipeline->Name);
				const auto *cloudLighting =
					cloudGeneration != nullptr ? cloudGeneration->Shadows.LightingFor(Command) : nullptr;
				const SDL_GPUTextureSamplerBinding cloudMap{
					cloudLighting && Lighting.CloudShadow.Receiver.w != 0 && cloudGeneration->Shadows.Texture
						? cloudGeneration->Shadows.Texture
						: State->FallbackTexture,
					State->WeatherSampler
				};
				SDL_BindGPUFragmentSamplers(pass, 15, &cloudMap, 1);
				const SDL_GPUTextureSamplerBinding reserved[2]{
					{State->FallbackTexture, fallbackSampler}, {State->FallbackTexture, fallbackSampler}
				};
				SDL_BindGPUFragmentSamplers(pass, 13, reserved, 2);
				LightingUniforms material = Lighting;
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
					0.0f
				};
				const FlipbookCell cell = State->Textures.CellOf(texture, State->AnimationSeconds, owner);
				material.Flipbook =
					glm::vec4{cell.Scale, cell.OffsetU, cell.OffsetV, static_cast<float>(tile)};
				material.SeamPlane = State->SlotSeam[entry.Instance];
				material.SeamFirst = State->SlotSeamFirst[entry.Instance];
				material.SeamSecond = State->SlotSeamSecond[entry.Instance];
				material.SeamCentre = State->SlotSeamCentre[entry.Instance];
				const glm::vec3 seamLight{State->SlotSeamLight[entry.Instance]};
				if (glm::dot(seamLight, seamLight) > 0.0f) material.Direction = glm::vec4{seamLight, 0.0f};
				SDL_PushGPUFragmentUniformData(Command, 0, &material, sizeof(material));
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
		colourTarget.cycle = true;
		SDL_GPUDepthStencilTargetInfo depthTarget{};
		depthTarget.texture = depth.Texture;
		depthTarget.clear_depth = 1.0f;
		depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
		depthTarget.store_op = SDL_GPU_STOREOP_STORE;
		depthTarget.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
		depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		depthTarget.cycle = true;

		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Command, &colourTarget, 1, &depthTarget);
		if (pass == nullptr) {
			ENGINE_ERROR("forward: SDL_BeginGPURenderPass: {}", SDL_GetError());
			return false;
		}
		State->BindPipeline(pass, State->ForwardPipeline, Impl::PipelineFamily::Opaque);
		SDL_SetGPUViewport(pass, &SceneViewport);
		SDL_SetGPUScissor(pass, &SceneScissor);
		SDL_PushGPUVertexUniformData(Command, 0, &Frame, sizeof(Frame));
		if (HaveInstances && PlainOpaque > 0) {
			State->BindInstanceBuffers(pass, State->InstanceIndexBuffer);
			const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
			SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			Result.DrawCalls += State->DrawSlots(
				Command,
				pass,
				SceneCount,
				PlainOpaque,
				&Lighting,
				State->ShadowTexture,
				State->ShadowSampler,
				nullptr,
				State->SurfaceSampler,
				0,
				Result.Triangles,
				nullptr,
				Impl::SlotSelection::All,
				Impl::VisibilityPass::MainCamera,
				Pipeline->Name
			);
		}
		SDL_EndGPURenderPass(pass);
		return true;
	}

	bool ViewRecording::RecordNodeGbuffer(const graph::RunContext &context) {
		ViewRecording &recording = *this;
		recording.EmptyGBufferNormals = false;
		recording.EmptyHardwareDepth = nullptr;
		Impl *const State = recording.State;
		FrameResult &result = recording.Result;
		SDL_GPUCommandBuffer *const command = recording.Command;
		const uint32_t sceneWidth = recording.SceneWidth;
		const uint32_t sceneHeight = recording.SceneHeight;
		const bool haveInstances = recording.HaveInstances;
		const uint32_t plainOpaque = recording.PlainOpaque;
		const uint32_t sceneCount = recording.SceneCount;
		SDL_GPUDepthStencilTargetInfo &depthTarget = recording.DepthTarget;
		Impl::PbrSlot &pbr = *recording.Pbr;
		const FrameUniforms &frameUniforms = recording.Frame;
		const LightingUniforms &lighting = recording.Lighting;
		const SDL_GPUViewport &sceneViewport = recording.SceneViewport;
		const SDL_Rect &sceneScissor = recording.SceneScissor;
		const auto enterNamedPass = [&recording](
										core::Name name, SDL_GPUCommandBuffer *recordedCommand = nullptr
									) { recording.EnterNamedPass(name, recordedCommand); };

		enterNamedPass(context.Name);

		// Ordinary geometry uses one pass, or two around the occlusion cull. The second
		// begins where the first ended - every target loads - so the two
		// together paint exactly the frame one pass would have, minus the
		// pixels the cull proved covered.
		const bool occluded = State->OcclusionFrame.Active && haveInstances && plainOpaque > 0 &&
							  State->EnsurePyramid(sceneWidth, sceneHeight);

		const auto beginGBuffer = [&](bool clear) {
			SDL_GPUColorTargetInfo gbufferTargets[8]{};
			for (size_t target = 0; target < 8; target++) {
				gbufferTargets[target].clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f};
				gbufferTargets[target].load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
				gbufferTargets[target].store_op = SDL_GPU_STOREOP_STORE;
				// Cycling is for the frame's first touch; the late pass
				// must draw over the early pass's pixels, not fresh memory.
				gbufferTargets[target].cycle = clear;
			}
			gbufferTargets[0].texture = pbr.Albedo;
			gbufferTargets[1].texture = pbr.Normal;
			gbufferTargets[2].texture = pbr.Material;
			gbufferTargets[3].texture = pbr.Emissive;
			gbufferTargets[4].texture = pbr.ObjectIds;
			gbufferTargets[5].texture = pbr.SemanticIds;
			gbufferTargets[6].texture = pbr.PartIds;
			gbufferTargets[7].texture = pbr.MeshUv;
			// Custom opaque shaders do not write this attachment. NaN preserves
			// that absence instead of mislabeling those pixels as authored (0, 0).
			gbufferTargets[7].clear_color = SDL_FColor{
				std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f
			};

			depthTarget.load_op = clear ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
			depthTarget.store_op = SDL_GPU_STOREOP_STORE;
			depthTarget.cycle = clear;

			SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(command, gbufferTargets, 8, &depthTarget);
			if (pass == nullptr) {
				return pass;
			}
			if (!haveInstances || plainOpaque == 0) return pass;
			State->BindPipeline(pass, State->GBufferPipeline, Impl::PipelineFamily::GBuffer);
			SDL_SetGPUViewport(pass, &sceneViewport);
			SDL_SetGPUScissor(pass, &sceneScissor);
			SDL_PushGPUVertexUniformData(command, 0, &frameUniforms, sizeof(frameUniforms));
			// Authored surfaces light themselves in this pass.
			SDL_PushGPUFragmentUniformData(command, 1, &recording.SceneLights, sizeof(recording.SceneLights));
			SDL_PushGPUFragmentUniformData(command, 2, &State->Beams, sizeof(State->Beams));
			return pass;
		};
		const auto drawOpaque =
			[&](SDL_GPURenderPass *pass, SDL_GPUBuffer *indices, const Impl::IndirectPhase *phase) {
				if (!State->DrawPacketCapture) {
					State->BindInstanceBuffers(pass, indices);
					const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
					SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
				}
				result.DrawCalls += State->DrawSlots(
					command,
					pass,
					sceneCount,
					plainOpaque,
					&lighting,
					State->ShadowTexture,
					State->ShadowSampler,
					nullptr,
					State->SurfaceSampler,
					0,
					result.Triangles,
					phase,
					Impl::SlotSelection::All,
					Impl::VisibilityPass::MainCamera,
					Pipeline->Name
				);
			};

		const auto authored = [&](uint32_t slot) {
			const auto found = State->ShaderVariants.find(
				Impl::ShaderVariantKey(State->SlotShader[slot], State->SlotShaderOwner[slot])
			);
			return found != State->ShaderVariants.end() && found->second.DrawnAhead();
		};
		bool customOpaque = false;
		if (haveInstances && !State->ShaderVariants.empty()) {
			for (uint32_t slot = sceneCount; slot < sceneCount + plainOpaque; ++slot)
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
		if (haveInstances && !State->ShaderVariants.empty()) {
			for (uint32_t slot = sceneCount; slot < sceneCount + plainOpaque && !surfaces; ++slot)
				surfaces = litSurface(slot);
		}
		if (!occluded && !customOpaque && !surfaces && haveInstances && plainOpaque > 0 &&
			State->GpuQueues.HasCapacity(2)) {
			try {
				// Select and clear owner-owned generations before freezing their bindings.
				auto *prepare = beginGBuffer(true);
				if (!prepare) return false;
				SDL_EndGPURenderPass(prepare);
				auto packet = std::make_shared<GpuDrawPacket>(State->Device, *State->GpuQueues.Api());
				const std::array textures{
					pbr.Albedo,
					pbr.Normal,
					pbr.Material,
					pbr.Emissive,
					pbr.ObjectIds,
					pbr.SemanticIds,
					pbr.PartIds,
					pbr.MeshUv
				};
				for (size_t target = 0; target < textures.size(); ++target) {
					auto &binding = packet->Targets[target];
					binding.texture = static_cast<SDL_GPUTexture *>(
						packet->Resources.Freeze(ATOMIC_GPU_RESOURCE_TEXTURE, textures[target])
					);
					binding.load_op = SDL_GPU_LOADOP_LOAD;
					binding.store_op = SDL_GPU_STOREOP_STORE;
				}
				packet->Depth = depthTarget;
				packet->Depth.texture = static_cast<SDL_GPUTexture *>(
					packet->Resources.Freeze(ATOMIC_GPU_RESOURCE_TEXTURE, depthTarget.texture)
				);
				packet->Depth.load_op = SDL_GPU_LOADOP_LOAD;
				packet->Depth.cycle = false;
				DrawEncoder encoder(command, nullptr, packet.get());
				encoder.Pipeline(State->ActivePipeline);
				encoder.Viewport(sceneViewport);
				encoder.Scissor(sceneScissor);
				encoder.VertexUniform(0, &frameUniforms, sizeof(frameUniforms));
				const SDL_GPUBufferBinding vertices{State->Meshes.Vertices(), 0};
				encoder.VertexBuffers(0, &vertices, 1);
				const SDL_GPUBufferBinding indices{State->Meshes.Indices(), 0};
				encoder.IndexBuffer(indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
				SDL_GPUBuffer *const storage[]{
					State->InstanceBuffer,
					State->InstanceIndexBuffer,
					State->SkinOffsetBuffer,
					State->JointBuffer,
					State->Meshes.Attributes()
				};
				encoder.VertexStorage(0, storage, 5);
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
					recording.TimedCommand = recording.Command;
					return true;
				}
				return packet->Record(recording.Command);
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
			colour.texture = pbr.Emissive;
			colour.load_op = SDL_GPU_LOADOP_LOAD;
			colour.store_op = SDL_GPU_STOREOP_STORE;
			depthTarget.load_op = SDL_GPU_LOADOP_LOAD;
			depthTarget.cycle = false;
			auto *pass = SDL_BeginGPURenderPass(command, &colour, 1, &depthTarget);
			if (pass == nullptr) return false;
			State->BindPipeline(pass, State->HdrOpaquePipeline, Impl::PipelineFamily::HdrOpaque);
			State->BindInstanceBuffers(pass, State->InstanceIndexBuffer);
			const SDL_GPUBufferBinding indices{State->Meshes.Indices(), 0};
			SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			SDL_SetGPUViewport(pass, &sceneViewport);
			SDL_SetGPUScissor(pass, &sceneScissor);
			SDL_PushGPUVertexUniformData(command, 0, &frameUniforms, sizeof(frameUniforms));
			SDL_PushGPUFragmentUniformData(command, 1, &recording.SceneLights, sizeof(recording.SceneLights));
			SDL_PushGPUFragmentUniformData(command, 2, &State->Beams, sizeof(State->Beams));
			for (uint32_t slot = sceneCount; slot < sceneCount + plainOpaque;) {
				if (!authored(slot)) {
					++slot;
					continue;
				}
				const auto first = slot++;
				while (slot < sceneCount + plainOpaque && authored(slot))
					++slot;
				result.DrawCalls += State->DrawSlots(
					command,
					pass,
					first,
					slot - first,
					&lighting,
					State->ShadowTexture,
					State->ShadowSampler,
					nullptr,
					State->SurfaceSampler,
					0,
					result.Triangles,
					nullptr,
					Impl::SlotSelection::All,
					Impl::VisibilityPass::MainCamera,
					Pipeline->Name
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
			if (haveInstances && plainOpaque > 0) {
				drawOpaque(gbuffer, State->InstanceIndexBuffer, nullptr);
			}
			SDL_EndGPURenderPass(gbuffer);
			recording.EmptyGBufferNormals = !haveInstances || plainOpaque == 0;
			if (recording.EmptyGBufferNormals && depthTarget.clear_depth == 1.0f)
				recording.EmptyHardwareDepth = depthTarget.texture;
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
		State->BuildPyramid(command, depthTarget.texture);
		State->DispatchOcclusionCull(command, frameUniforms.ViewProjection);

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
		result.DrawCalls += State->DrawSlots(
			command,
			latePass,
			sceneCount,
			plainOpaque,
			&lighting,
			State->ShadowTexture,
			State->ShadowSampler,
			nullptr,
			State->SurfaceSampler,
			0,
			result.Triangles,
			nullptr,
			Impl::SlotSelection::LodOnly,
			Impl::VisibilityPass::MainCamera,
			Pipeline->Name
		);
		SDL_EndGPURenderPass(latePass);
		return true;
	}

	bool ViewRecording::RecordNodeDepthPeel(const graph::RunContext &context) {
		const graph::Node *node = Pipeline->Graph.Find(context.Node);
		if (node == nullptr || context.Reads.size() != 3 || context.Writes.size() != 3 || Pbr == nullptr ||
			State->DepthPeelPipeline == nullptr) {
			ENGINE_ERROR(
				"depth-peel setup invalid: node={} reads={} writes={} pbr={} pipeline={}",
				node != nullptr,
				context.Reads.size(),
				context.Writes.size(),
				Pbr != nullptr,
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
			first.Format != State->DepthFormat || z.Format != State->DepthFormat ||
			depth.Format != SDL_GPU_TEXTUREFORMAT_R32_FLOAT ||
			validity.Format != SDL_GPU_TEXTUREFORMAT_R8_UNORM || first.Width < depth.Width ||
			first.Height < depth.Height || z.Width != depth.Width || z.Height != depth.Height ||
			validity.Width != depth.Width || validity.Height != depth.Height) {
			ENGINE_ERROR(
				"depth-peel resources invalid: valid={}/{}/{}/{} formats={}/{}/{}/{} expected-depth={} "
				"sizes={}x{}/{}x{}/{}x{}/{}x{}",
				first.IsValid(),
				z.IsValid(),
				depth.IsValid(),
				validity.IsValid(),
				int(first.Format),
				int(z.Format),
				int(depth.Format),
				int(validity.Format),
				int(State->DepthFormat),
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

		const auto depthRule = SecondSurfaceRule(State->DepthFormat);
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
		secondZ.clear_depth = 1.0f;
		secondZ.load_op = SDL_GPU_LOADOP_CLEAR;
		secondZ.store_op = SDL_GPU_STOREOP_STORE;
		secondZ.stencil_load_op = SDL_GPU_LOADOP_CLEAR;
		secondZ.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		secondZ.cycle = true;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Command, targets, 2, &secondZ);
		if (pass == nullptr) {
			ENGINE_ERROR("depth-peel: SDL_BeginGPURenderPass: {}", SDL_GetError());
			return false;
		}
		State->BindPipeline(pass, State->DepthPeelPipeline, Impl::PipelineFamily::DepthPeel);
		SDL_SetGPUViewport(pass, &SceneViewport);
		SDL_SetGPUScissor(pass, &SceneScissor);
		SDL_PushGPUVertexUniformData(Command, 0, &Frame, sizeof(Frame));
		const core::Vector3 eye = Request.VisibilityCameraFrame.Position;
		const core::Vector3 forward = Request.VisibilityCameraFrame.LookVector();
		const std::array<glm::vec4, 2> peelUniforms{
			glm::vec4{forward.X, forward.Y, forward.Z, -forward.Dot(eye)},
			glm::vec4{depthRule->SourceQuantum, depthRule->NextRepresentable ? 1.0f : 0.0f, 0, 0},
		};
		SDL_PushGPUFragmentUniformData(Command, 1, peelUniforms.data(), sizeof(peelUniforms));
		if (HaveInstances && PlainOpaque > 0) {
			State->BindInstanceBuffers(pass, State->InstanceIndexBuffer);
			const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
			SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			Result.DrawCalls += State->DrawSlots(
				Command,
				pass,
				SceneCount,
				PlainOpaque,
				&Lighting,
				first.Texture,
				State->OverlaySampler,
				nullptr,
				State->SurfaceSampler,
				0,
				Result.Triangles,
				nullptr,
				Impl::SlotSelection::All,
				Impl::VisibilityPass::Secondary,
				Pipeline->Name
			);
		}
		SDL_EndGPURenderPass(pass);
		core::Metrics::Count("render.depth_peel.pixels", uint64_t(depth.Width) * depth.Height);
		return true;
	}

	bool ViewRecording::RecordNodeTransparentLayer(const graph::RunContext &context) {
		EnsureLocalShadowAtlas();
		const auto *node = Pipeline->Graph.Find(context.Node);
		if (!node || PlainTransparent != TransparentCount) return false;
		TransparentLayerWork work{
			.Meshes = PlainTransparent,
			.Particles = ParticleCount,
			.Ribbons = RibbonCount,
		};
		const bool particleLayers = work.Particles != 0;
		const bool ribbonLayers = work.Ribbons != 0;
		const uint32_t first = SceneCount + static_cast<uint32_t>(OpaqueCount);
		for (uint32_t slot = first; slot < first + PlainTransparent; ++slot)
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
			opaque.Format != SDL_GPU_TEXTUREFORMAT_D32_FLOAT ||
			colour.Format != SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT ||
			depth.Format != SDL_GPU_TEXTUREFORMAT_R32_FLOAT || z.Format != SDL_GPU_TEXTUREFORMAT_D32_FLOAT)
			return false;
		// The scene depth attachment can retain block-rounded capacity while
		// this view uses a smaller viewport starting at the same origin.
		if (opaque.Width < colour.Width || opaque.Height < colour.Height) return false;
		for (const auto &input : {depth, z, previous.IsValid() ? previous : z})
			if (input.Width != colour.Width || input.Height != colour.Height) return false;
		if ((previous.IsValid() && previous.Format != SDL_GPU_TEXTUREFORMAT_D32_FLOAT) ||
			!State->DepthLinearPipeline || !State->EnsureTransparentLayer())
			return false;
		auto *interface = DrawInterface ? Request.GameInterfaceHook : nullptr;
		const size_t interfaceBatches = interface ? interface->WorldBatchCount() : 0;
		work.InterfaceBatches = static_cast<uint32_t>(interfaceBatches);
		const auto scratchColour = texture(true, "interface-colour"), scratchZ = texture(true, "interface-z");
		if (interfaceBatches &&
			(!interface->SupportsWorldLayers() ||
			 (interface->HasWorldOverlay() && !GraphEnabled(core::Name("spatial-overlay"))) ||
			 !scratchColour.IsValid() || !scratchZ.IsValid() ||
			 scratchColour.Format != SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT ||
			 scratchZ.Format != SDL_GPU_TEXTUREFORMAT_D32_FLOAT || scratchColour.Width != colour.Width ||
			 scratchColour.Height != colour.Height || scratchZ.Width != colour.Width ||
			 scratchZ.Height != colour.Height || !State->EnsureInterfaceLayer()))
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
		depthTarget.clear_depth = 1;
		depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
		depthTarget.store_op = SDL_GPU_STOREOP_STORE;
		depthTarget.cycle = true;
		for (uint32_t phase = 0; phase < work.PhaseCount(); ++phase) {
			targets[0].cycle = phase == 0;
			auto *pass = SDL_BeginGPURenderPass(Command, targets, 1, phase == 0 ? &depthTarget : nullptr);
			if (!pass) return false;
			++recordedPasses;
			const auto eye = Request.VisibilityCameraFrame.Position;
			const auto forward = Request.VisibilityCameraFrame.LookVector();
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
			if (PlainTransparent) {
				State->BindPipeline(
					pass,
					phase == 0 ? State->TransparentLayerPipeline : State->TransparentLayerColourPipeline,
					Impl::PipelineFamily::Other
				);
				SDL_BindGPUFragmentSamplers(pass, 13, bounds, 2);
				State->BindInstanceBuffers(pass);
				const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
				SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
				const FrameUniforms frame{Matrices.ViewProjection, LightViewProjection, glm::mat4{1}};
				SDL_PushGPUVertexUniformData(Command, 0, &frame, sizeof(frame));
				SDL_PushGPUFragmentUniformData(Command, 1, &SceneLights, sizeof(SceneLights));
				SDL_PushGPUFragmentUniformData(Command, 2, &State->Beams, sizeof(State->Beams));
				SDL_PushGPUFragmentUniformData(Command, 3, capture.data(), sizeof(capture));
				auto lighting = LightingAt(eye, 0, 0);
				if (!shadow.IsValid()) lighting.Flags.x = 0;
				Result.DrawCalls += State->DrawSlots(
					Command,
					pass,
					first,
					PlainTransparent,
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
					Pipeline->Name
				);
			}
			if (particleLayers || ribbonLayers) {
				auto *layerPipeline =
					particleLayers
						? (phase == 0 ? State->ParticleLayerPipeline : State->ParticleLayerColourPipeline)
						: (phase == 0 ? State->RibbonLayerPipeline : State->RibbonLayerColourPipeline);
				State->BindPipeline(pass, layerPipeline, Impl::PipelineFamily::Other);
				SDL_BindGPUFragmentSamplers(pass, 1, bounds, 2);
				SDL_PushGPUFragmentUniformData(Command, 1, capture.data(), sizeof(capture));
				const auto layer =
					phase == 0 ? TransparentLayerPhase::Nearest : TransparentLayerPhase::Colour;
				if (particleLayers)
					Result.DrawCalls += State->DrawParticles(
						Command,
						pass,
						Matrices.ViewProjection,
						Request.VisibilityCameraFrame,
						Result.Triangles,
						Result.ParticlesDrawn,
						Result.Culled,
						SceneLights,
						WorldColourTarget::Hdr,
						layer
					);
				if (ribbonLayers)
					Result.DrawCalls += State->DrawRibbons(
						Command,
						pass,
						Matrices.ViewProjection,
						Request.VisibilityCameraFrame,
						Request.RibbonRuns,
						Result.Triangles,
						WorldColourTarget::Hdr,
						layer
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
				scratchDepth.clear_depth = 1;
				scratchDepth.load_op = SDL_GPU_LOADOP_CLEAR;
				scratchDepth.store_op = SDL_GPU_STOREOP_STORE;
				scratchDepth.cycle = scratch.cycle;
				auto *batchPass = SDL_BeginGPURenderPass(Command, &scratch, 1, &scratchDepth);
				if (!batchPass) return false;
				++recordedPasses;
				const SDL_GPUViewport viewport{0, 0, float(colour.Width), float(colour.Height), 0, 1};
				SDL_SetGPUViewport(batchPass, &viewport);
				const auto lighting = LightingAt(Request.VisibilityCameraFrame.Position, 0, 0);
				WorldInterfaceCapture capture;
				capture.Command = Command;
				capture.Pass = batchPass;
				capture.ViewProjection = Matrices.ViewProjection;
				capture.Camera = Request.VisibilityCameraFrame;
				capture.Ambient = {lighting.Ambient.x, lighting.Ambient.y, lighting.Ambient.z};
				capture.Sun = {lighting.Direction.x, lighting.Direction.y, lighting.Direction.z};
				capture.Width = colour.Width;
				capture.Height = colour.Height;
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
					SDL_BeginGPURenderPass(Command, mergeTargets, 1, phase == 0 ? &mergeDepth : nullptr);
				if (!merge) return false;
				++recordedPasses;
				State->BindPipeline(
					merge,
					phase == 0 ? State->InterfaceLayerPipeline : State->InterfaceLayerColourPipeline,
					Impl::PipelineFamily::Other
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
				const auto eye = Request.VisibilityCameraFrame.Position;
				const auto forward = Request.VisibilityCameraFrame.LookVector();
				struct Uniforms {
					glm::mat4 Inverse;
					glm::vec4 CameraDepth, Flags;
				} uniforms{
					glm::inverse(Matrices.ViewProjection),
					{forward.X, forward.Y, forward.Z, -forward.Dot(eye)},
					{phase == 0 && previous.IsValid() ? 1.f : 0.f, phase == 1 ? 1.f : 0.f, 0, 0}
				};
				SDL_PushGPUFragmentUniformData(Command, 0, &uniforms, sizeof(uniforms));
				SDL_DrawGPUPrimitives(merge, 3, 1, 0, 0);
				++Result.DrawCalls;
				SDL_EndGPURenderPass(merge);
				core::Metrics::Count("render.transparent_layer.interface_batches", 1);
			}
		}

		// Body depth uses this same D32 reconstruction. Interpolated world depth
		// can put coincident glass in front of an opaque body after import.
		auto linearUniforms = Uniforms;
		linearUniforms.Target.x = static_cast<float>(depth.Width);
		linearUniforms.Target.y = static_cast<float>(depth.Height);
		linearUniforms.Target.z = linearUniforms.Target.w = 1;
		linearUniforms.Direction.w = 1;
		const std::array linearBindings{SDL_GPUTextureSamplerBinding{z.Texture, DepthBindings[0].sampler}};
		Fullscreen(
			context.Name,
			State->DepthLinearPipeline,
			depth.Texture,
			depth.Width,
			depth.Height,
			linearBindings,
			&linearUniforms,
			nullptr,
			SDL_FColor{}
		);
		++recordedPasses;
		core::Metrics::Count(
			"render.transparent_layer.depth_bytes", uint64_t(depth.Width) * depth.Height * 4
		);
		core::Metrics::Count("render.transparent_layer.passes", recordedPasses);
		core::Metrics::Count("render.transparent_layer.pixels", uint64_t(colour.Width) * colour.Height);
		return true;
	}

	bool ViewRecording::RecordNodeTransparent(const graph::RunContext &context) {
		EnsureLocalShadowAtlas();
		if (!RecordTransparentDraws(context)) return false;
		// Passes staged after transparent draws go over what this node wrote.
		for (const graph::ResourceId resource : context.Writes) {
			const auto written = GraphTexture(resource, context, false);
			if (!written.IsValid()) continue;
			return RunAuthoredPasses(
				scene::PassStage::Transparent, written.Texture, written.Width, written.Height, context.Name
			);
		}
		return true;
	}

	bool ViewRecording::RecordTransparentDraws(const graph::RunContext &context) {
		ViewRecording &recording = *this;
		Impl *const State = recording.State;
		FrameResult &result = recording.Result;
		SDL_GPUCommandBuffer *const command = recording.Command;
		const core::CFrame &visibilityCameraFrame = recording.Request.VisibilityCameraFrame;
		FrameOverlayHook *const gameInterfaceHook = recording.Request.GameInterfaceHook;
		const std::span<const effects::RibbonRun> ribbonRuns = recording.Request.RibbonRuns;
		const uint32_t sceneWidth = recording.SceneWidth;
		const uint32_t sceneHeight = recording.SceneHeight;
		const bool haveInstances = recording.HaveInstances;
		const size_t opaqueCount = recording.OpaqueCount;
		const glm::mat4 &lightViewProjection = recording.LightViewProjection;
		const uint32_t transparentCount = recording.TransparentCount;
		const uint32_t plainTransparent = recording.PlainTransparent;
		const uint32_t sceneCount = recording.SceneCount;
		const uint32_t instanceCount = recording.InstanceCount;
		const LightUniforms &lightUniforms = recording.SceneLights;
		const uint32_t particleCount = recording.ParticleCount;
		const uint32_t ribbonCount = recording.RibbonCount;
		const scene::CameraMatrices &matrices = recording.Matrices;
		SDL_GPUColorTargetInfo &colourTarget = recording.ColourTarget;
		SDL_GPUDepthStencilTargetInfo &depthTarget = recording.DepthTarget;
		const bool drawInterface =
			recording.DrawInterface && gameInterfaceHook != nullptr && gameInterfaceHook->AffectsScene();
		const bool captureDepth = recording.Request.Source->SpatialSnapshotSequence != 0 &&
								  recording.Request.Source->SnapshotLayersKnown &&
								  recording.Request.Source->CaptureSpatialDepth;
		const auto enterNamedPass = [&recording](
										core::Name name, SDL_GPUCommandBuffer *recordedCommand = nullptr
									) { recording.EnterNamedPass(name, recordedCommand); };
		const auto lightingAt = [&recording](
									const core::Vector3 &eye, float surfaceMode, float imageOpacity
								) { return recording.LightingAt(eye, surfaceMode, imageOpacity); };
		const auto graphTexture =
			[&recording](graph::ResourceId resource, const graph::RunContext &runContext, bool make) {
				return recording.GraphTexture(resource, runContext, make);
			};
		const auto drawImage = [&recording](
								   const Impl::NamedTexture &source,
								   const Impl::NamedTexture &target,
								   SDL_GPULoadOp load,
								   bool reverseSpectrum = false
							   ) { return recording.DrawImage(source, target, load, reverseSpectrum); };

		ENGINE_PROFILE_CAT("transparent pass", core::ProfileCategory::Render);
		// Publish the incoming scene even when no transparent hosts draw.

		if (!recording.Activity.Transparent) {
			if (context.Reads.empty() || context.Writes.empty()) return false;
			State->RefractionTexture = nullptr;
			State->RefractionSampler = nullptr;
			State->RefractionGuardTexture = nullptr;
			return recording.PublishIdentity(context, context.Reads.front(), context.Writes.front());
		}

		Impl::NamedTexture source;
		Impl::NamedTexture target;
		if (!context.Reads.empty()) {
			source = graphTexture(context.Reads.front(), context, false);
		}
		for (const graph::ResourceId resource : context.Writes) {
			target = graphTexture(resource, context, true);
			if (target.IsValid()) {
				break;
			}
		}
		State->RefractionGuardTexture = nullptr;
		// A grid-only view publishes colour and grid together, preserving the
		// incoming image for branches and captures without an extra scene copy.
		const bool gridOnly = recording.Activity.Grid && plainTransparent == 0 && !drawInterface &&
							  particleCount == 0 && ribbonCount == 0;
		if (gridOnly && !captureDepth && recording.ComposeGroundGrid(context.Name, source, target)) {
			State->RefractionTexture = nullptr;
			State->RefractionSampler = nullptr;
			recording.StageHistoryWrites(context, command);
			return true;
		}
		const bool exactCopy = source.IsValid() && target.IsValid() && source.Format == target.Format &&
							   source.Width == target.Width && source.Height == target.Height;
		if (!exactCopy || source.Texture == target.Texture) enterNamedPass(context.Name);
		const bool published = exactCopy ? recording.CopyImage(context.Name, source, target)
										 : drawImage(source, target, SDL_GPU_LOADOP_CLEAR);
		if (!published) {
			ENGINE_WARN("'{}' needs a scene image and an output image", context.Name.Text());
			return false;
		}
		bool hasTransmission = false;
		for (uint32_t index = 0; index < plainTransparent; ++index) {
			const uint32_t slot = sceneCount + static_cast<uint32_t>(opaqueCount) + index;
			if (slot < State->SlotTransmissionFactor.size() &&
				State->SlotTransmissionFactor[slot] > 0.00001f) {
				hasTransmission = true;
				break;
			}
		}
		// Source slots contain every opaque row before camera culling, so this
		// wider raster can see geometry the presentation frustum rejected.
		const uint32_t guardWidth = sceneWidth + sceneWidth / 2;
		const uint32_t guardHeight = sceneHeight + sceneHeight / 2;
		if (hasTransmission && recording.Pbr != nullptr && recording.SceneOpaque > 0 && guardWidth <= 4096 &&
			guardHeight <= 4096 && State->HdrOpaquePipeline != nullptr &&
			State->EnsureRefractionGuard(*recording.Pbr, guardWidth, guardHeight)) {
			const SDL_GPUViewport guardViewport{
				0.0f, 0.0f, static_cast<float>(guardWidth), static_cast<float>(guardHeight), 0.0f, 1.0f
			};
			SDL_GPURenderPass *guard = recording.OpenScenePass(
				recording.Pbr->RefractionGuard,
				recording.Pbr->RefractionGuardDepth,
				false,
				&guardViewport,
				lightUniforms,
				nullptr,
				WorldColourTarget::Hdr
			);
			if (guard != nullptr) {
				glm::mat4 guardProjection = matrices.Projection;
				guardProjection[0][0] *= static_cast<float>(sceneWidth) / guardWidth;
				guardProjection[1][1] *= static_cast<float>(sceneHeight) / guardHeight;
				const FrameUniforms guardFrame{
					guardProjection * matrices.View, lightViewProjection, glm::mat4{1.0f}
				};
				SDL_PushGPUVertexUniformData(command, 0, &guardFrame, sizeof(guardFrame));
				const LightingUniforms guardLighting = lightingAt(visibilityCameraFrame.Position, 0.0f, 0.0f);
				result.DrawCalls += State->DrawSlots(
					command,
					guard,
					0,
					static_cast<uint32_t>(recording.SceneOpaque),
					&guardLighting,
					State->ShadowTexture,
					State->ShadowSampler,
					nullptr,
					State->SurfaceSampler,
					0,
					result.Triangles,
					nullptr,
					Impl::SlotSelection::All,
					Impl::VisibilityPass::Secondary,
					Pipeline->Name
				);
				SDL_EndGPURenderPass(guard);
				State->RefractionGuardTexture = recording.Pbr->RefractionGuard;
				core::Metrics::Count("render.refraction_guard.pixels", uint64_t(guardWidth) * guardHeight);
			}
		}

		const auto &grid = recording.Request.Source->Grid;
		const bool drawGrid = grid.Enabled && grid.Strength != 0.0f;
		if (!drawGrid && plainTransparent == 0 && !drawInterface && particleCount == 0 && ribbonCount == 0 &&
			!captureDepth) {
			State->RefractionTexture = nullptr;
			State->RefractionSampler = nullptr;
			State->RefractionGuardTexture = nullptr;
			return true;
		}
		const bool hdr = target.Format == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		const auto worldTarget = hdr ? WorldColourTarget::Hdr : WorldColourTarget::Display;
		State->RefractionTexture = source.Texture;
		State->RefractionSampler = recording.Sampler;
		colourTarget.texture = target.Texture;
		colourTarget.load_op = SDL_GPU_LOADOP_LOAD;
		colourTarget.store_op = SDL_GPU_STOREOP_STORE;
		colourTarget.cycle = false;
		// Empty mirror and portal overlays may skip their passes entirely.
		// Load opaque depth here instead of inheriting their attachment state.
		depthTarget.load_op = SDL_GPU_LOADOP_LOAD;
		depthTarget.store_op = SDL_GPU_STOREOP_STORE;
		depthTarget.cycle = false;

		recording.InvalidateBackgroundTexture(depthTarget.texture);
		if (captureDepth) (void)recording.ReserveSpatialDepth();
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(command, &colourTarget, 1, &depthTarget);
		if (pass == nullptr) {
			State->RefractionTexture = nullptr;
			State->RefractionSampler = nullptr;
			State->RefractionGuardTexture = nullptr;
			return false;
		}
		core::Metrics::Count("render.transparent.raster_passes", 1);
		// **The light set, pushed once for the whole pass.** Uniform state
		// on a command buffer persists until it is replaced, so one push
		// before the draws serves every one of them - which is the whole
		// reason this is a second buffer rather than fields on the
		// per-draw `LightingUniforms`.
		SDL_PushGPUFragmentUniformData(command, 1, &lightUniforms, sizeof(lightUniforms));

		// **The beams, beside the lights and for the same reason.**
		// Which holes carry a shadow is a fact about the frame, so it
		// is pushed once per pass rather than per draw - and it is
		// pushed even when there are none, because a stale block from
		// a previous frame would shadow through a hole that is no
		// longer there.
		SDL_PushGPUFragmentUniformData(command, 2, &State->Beams, sizeof(State->Beams));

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
			0.0f, 0.0f, static_cast<float>(sceneWidth), static_cast<float>(sceneHeight), 0.0f, 1.0f
		};
		SDL_SetGPUViewport(pass, &view);

		// The scissor goes with it. A viewport shrinks what is drawn but
		// does not clip what a pipeline with no depth test could still
		// scribble outside it, and the border is memory nothing owns.
		const SDL_Rect scissor{0, 0, static_cast<int>(sceneWidth), static_cast<int>(sceneHeight)};
		SDL_SetGPUScissor(pass, &scissor);

		// The grid shares opaque depth and precedes every transparent draw.
		recording.DrawGroundGrid(pass, matrices.ViewProjection, visibilityCameraFrame, worldTarget);

		if (plainTransparent > 0 || drawInterface || particleCount > 0 || ribbonCount > 0) {
			State->BindPipeline(
				pass,
				hdr ? State->HdrOpaquePipeline : State->OpaquePipeline,
				hdr ? Impl::PipelineFamily::HdrOpaque : Impl::PipelineFamily::Opaque
			);

			if (haveInstances) {
				State->BindInstanceBuffers(pass);
				const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
				SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
			}

			const glm::mat4 &viewProjection = matrices.ViewProjection;

			const FrameUniforms frameUniforms{
				viewProjection,
				lightViewProjection,
				glm::mat4{1.0f},
			};
			SDL_PushGPUVertexUniformData(command, 0, &frameUniforms, sizeof(frameUniforms));

			// **The surface flag is off for the opaque range and on for a
			// second draw over the instances that carry one.** Whether an
			// instance samples the surface is per instance and the uniform
			// is per draw, so the split is a third draw rather than a
			// per-fragment branch on data the shader does not have.
			const LightingUniforms lighting = lightingAt(visibilityCameraFrame.Position, 0.0f, 0.0f);
			SDL_PushGPUFragmentUniformData(command, 0, &lighting, sizeof(lighting));

			// Both samplers, every draw. A shadow map that was not rendered
			// binds another texture in its place rather than nothing: the
			// flag above is what stops it being read, and an unbound sampler
			// is undefined behaviour on several backends where a wrongly
			// bound one is merely ignored.
			//
			// **`FallbackTexture` rather than `OverlayTexture`**, which only
			// exists while a debug panel has something in it. A scene of
			// nothing but transparent geometry casts nothing, so the shadow
			// map is absent too - and with the panels closed both were null
			// and the guard below skipped the bind and drew anyway. See
			// `Impl::FallbackTexture`.
			SDL_GPUTexture *const shadow =
				State->ShadowTexture != nullptr ? State->ShadowTexture : State->FallbackTexture;
			SDL_GPUSampler *const shadowSampler =
				State->ShadowSampler != nullptr ? State->ShadowSampler : State->OverlaySampler;
			SDL_GPUSampler *const surfaceSampler =
				State->SurfaceSampler != nullptr ? State->SurfaceSampler : shadowSampler;

			OverlayRecordStatus worldStatus = OverlayRecordStatus::Complete;
			const auto recordWorld = [&](bool alwaysOnTop) {
				const WorldInterfaceCapture capture{
					command,
					pass,
					viewProjection,
					visibilityCameraFrame,
					core::Color3{State->Ambient.x, State->Ambient.y, State->Ambient.z},
					core::Vector3{State->Sun.x, State->Sun.y, State->Sun.z},
					sceneWidth,
					sceneHeight
				};
				uint32_t draws = 0;
				const auto status =
					gameInterfaceHook->RecordWorldChecked(capture, alwaysOnTop, worldTarget, draws);
				if (status == OverlayRecordStatus::Failed ||
					(status == OverlayRecordStatus::Unknown && worldStatus == OverlayRecordStatus::Complete))
					worldStatus = status;
				result.DrawCalls += draws;
			};
			if (drawInterface) recordWorld(false);

			if (transparentCount > 0) {
				// Same pass, same depth attachment, different pipeline -
				// blending on and depth writes off. A separate render pass
				// would have to reload the depth buffer, and the whole point
				// is that these fragments are tested against what the opaque
				// pass already wrote.
				//
				// Still its own stage, sharing a render pass. What the list
				// describes is what is drawn and in what order, not how many
				// times a target is bound.
				State->BindPipeline(
					pass,
					hdr ? State->HdrTransparentPipeline : State->TransparentPipeline,
					hdr ? Impl::PipelineFamily::HdrTransparent : Impl::PipelineFamily::Transparent
				);

				if (plainTransparent > 0) {
					result.DrawCalls += State->DrawSlots(
						command,
						pass,
						sceneCount + static_cast<uint32_t>(opaqueCount),
						plainTransparent,
						&lighting,
						shadow,
						shadowSampler,
						nullptr,
						surfaceSampler,
						0,
						result.Triangles,
						nullptr,
						Impl::SlotSelection::All,
						Impl::VisibilityPass::MainCamera,
						Pipeline->Name
					);
				}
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
			if (particleCount > 0) {
				result.DrawCalls += State->DrawParticles(
					command,
					pass,
					frameUniforms.ViewProjection,
					visibilityCameraFrame,
					result.Triangles,
					result.ParticlesDrawn,
					result.Culled,
					recording.SceneLights,
					worldTarget
				);
			}

			// The beams and trails, after the particles. See the header for
			// why the order is fixed rather than sorted.
			if (ribbonCount > 0) {
				result.DrawCalls += State->DrawRibbons(
					command,
					pass,
					frameUniforms.ViewProjection,
					visibilityCameraFrame,
					ribbonRuns,
					result.Triangles,
					worldTarget
				);
			}

			if (drawInterface) recordWorld(true);

			recording.SpatialWorldStatus = drawInterface ? worldStatus
														 : (recording.Request.Source->SnapshotSpatialCommands
																? OverlayRecordStatus::Failed
																: OverlayRecordStatus::Complete);

			// **Counted as it is drawn rather than derived from the instance
			// count.** While everything was a cube, triangles were thirty-six
			// indices times however many instances; with a mesh per instance
			// there is no such multiplier, and the honest number is the one
			// `DrawSlots` accumulated. `instanceCount` is still what the
			// instance counter reports.
			(void)instanceCount;
		}

		SDL_EndGPURenderPass(pass);
		if (captureDepth && recording.RecordSpatialDepth(depthTarget.texture))
			recording.SnapshotNodeOutput = target.Texture;
		// The deferred resolve has consumed the opaque G-buffer by this point.
		// Overlay the sorted transmissive tail into those metadata attachments
		// only now, so data capture sees its authored labels and factors without
		// making the deferred lighting source contain the glass itself.
		if (plainTransparent > 0 && recording.Pbr != nullptr &&
			State->GBufferTransparentPipeline != nullptr) {
			recording.EmptyGBufferNormals = false;
			Impl::PbrSlot &pbr = *recording.Pbr;
			SDL_GPUColorTargetInfo metadata[8]{};
			SDL_GPUTexture *const textures[] = {
				pbr.Albedo,
				pbr.Normal,
				pbr.Material,
				pbr.Emissive,
				pbr.ObjectIds,
				pbr.SemanticIds,
				pbr.PartIds,
				pbr.MeshUv,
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
				auto metadataDepth = depthTarget;
				metadataDepth.load_op = SDL_GPU_LOADOP_LOAD;
				metadataDepth.store_op = SDL_GPU_STOREOP_STORE;
				metadataDepth.cycle = false;
				auto *metadataPass = SDL_BeginGPURenderPass(command, metadata, 8, &metadataDepth);
				if (metadataPass != nullptr) {
					State->BindPipeline(
						metadataPass, State->GBufferTransparentPipeline, Impl::PipelineFamily::Other
					);
					State->BindInstanceBuffers(metadataPass);
					const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
					SDL_BindGPUIndexBuffer(metadataPass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
					const FrameUniforms frame{matrices.ViewProjection, lightViewProjection, glm::mat4{1.0f}};
					SDL_PushGPUVertexUniformData(command, 0, &frame, sizeof(frame));
					const auto metadataLighting = lightingAt(visibilityCameraFrame.Position, 0.0f, 0.0f);
					result.DrawCalls += State->DrawSlots(
						command,
						metadataPass,
						static_cast<uint32_t>(sceneCount + opaqueCount),
						plainTransparent,
						&metadataLighting,
						State->ShadowTexture,
						State->ShadowSampler,
						nullptr,
						State->SurfaceSampler,
						0,
						result.Triangles,
						nullptr,
						Impl::SlotSelection::All,
						Impl::VisibilityPass::Secondary,
						Pipeline->Name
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
