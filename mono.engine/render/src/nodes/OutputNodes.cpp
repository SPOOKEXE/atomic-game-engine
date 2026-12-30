// Everything that composes or hands out the finished image.
//
// **The order in this file is the order a frame reaches them**, which is not
// the order the graph declares - `interface` draws the game's own UI into an
// image, `overlay` composes that and the debug panels onto the scene,
// `present` copies one image into another, `viewer` and `capture` take copies
// away, and `output-image` is what actually reaches the swapchain. Host chrome
// is deliberately not here: `ViewRecording::Finish` records it after this node,
// so a graph preview or an authored capture holds only the game image.

#include "SceneDepth.hpp"
#include "capture/ViewRecording.hpp"
#include "pipeline/RenderCounters.hpp"
#include "portal/DoorwayImage.hpp"
#include "presentation/GpuCommandIdentity.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/capture/DataFactoryHookBind.hpp>

#include <algorithm>
#include <filesystem>
#include <string>

namespace engine::render {

	void ViewRecording::RegisterOutputNodes(ContextNodeTable<ViewRecording> &frameNodes) {
		frameNodes.Set(core::Name("spatial-overlay"), &ViewRecording::RecordNodeSpatialOverlay);

		frameNodes.Set(core::Name("eye-image"), &ViewRecording::RecordNodeEyeImage);

		frameNodes.Set(core::Name("interface"), &ViewRecording::RecordNodeInterface);

		frameNodes.Set(core::Name("overlay"), &ViewRecording::RecordNodeOverlay);

		frameNodes.Set(core::Name("present"), &ViewRecording::RecordNodePresent);

		frameNodes.Set(core::Name("viewer"), &ViewRecording::RecordNodeViewer);

		frameNodes.Set(core::Name("capture"), &ViewRecording::RecordNodeCapture);

		frameNodes.Set(core::Name("output-image"), &ViewRecording::RecordNodeOutputImage);
	}

	bool ViewRecording::RecordNodeSpatialOverlay(const graph::RunContext &context) {
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (!node || context.Writes.size() != 2) return false;
		const auto resolve = [&](core::Name port) {
			const auto found = std::find(node->WritePorts.begin(), node->WritePorts.end(), port);
			return found == node->WritePorts.end()
					   ? Impl::NamedTexture{}
					   : GraphTexture(context.Writes[found - node->WritePorts.begin()], context, true);
		};
		const auto colour = resolve(core::Name("colour")), depth = resolve(core::Name("z"));
		if (!colour.IsValid() || !depth.IsValid() || !HoldsLight(colour.Format) ||
			!HoldsDepth(depth.Format) || colour.Width != depth.Width || colour.Height != depth.Height)
			return false;
		EnterNamedPass(context.Name);
		SDL_GPUColorTargetInfo target{};
		target.texture = colour.Texture;
		target.load_op = SDL_GPU_LOADOP_CLEAR;
		target.store_op = SDL_GPU_STOREOP_STORE;
		target.cycle = true;
		SDL_GPUDepthStencilTargetInfo z{};
		z.texture = depth.Texture;
		z.clear_depth = SceneDepth::EMPTY;
		z.load_op = SDL_GPU_LOADOP_CLEAR;
		z.store_op = SDL_GPU_STOREOP_DONT_CARE;
		z.cycle = true;
		auto *pass = SDL_BeginGPURenderPass(Live.Command, &target, 1, &z);
		if (!pass) return false;
		const SDL_GPUViewport viewport{0, 0, float(colour.Width), float(colour.Height), 0, 1};
		SDL_SetGPUViewport(pass, &viewport);
		if (Prepared.DrawInterface && Input.GameInterfaceHook) {
			const auto lighting = LightingAt(Input.VisibilityViewer, 0, 0);
			Result.DrawCalls += Input.GameInterfaceHook->RecordWorld(
				WorldInterfaceCapture{
					Live.Command,
					pass,
					Prepared.Matrices.ViewProjection,
					Input.VisibilityCameraFrame,
					{lighting.Ambient.x, lighting.Ambient.y, lighting.Ambient.z},
					{lighting.Direction.x, lighting.Direction.y, lighting.Direction.z},
					colour.Width,
					colour.Height,
					0,
					0,
					PackTargetFormats(colour.Format, depth.Format)
				},
				true,
				WorldColourTarget::Hdr
			);
		}
		SDL_EndGPURenderPass(pass);
		Count(RenderCounter::SpatialOverlayOutputBytes, colour.Bytes());
		return true;
	}

	bool ViewRecording::RecordNodeEyeImage(const graph::RunContext &context) {
		EnterNamedPass(context.Name);
		if (Input.Source == nullptr || context.Writes.empty() || context.Writes.size() > 6) return false;
		const auto &view = *Input.Source;
		const auto *node = Prepared.Pipeline->Graph.Find(context.Node);
		if (node == nullptr) return false;
		const auto *layer = node->Parameter(core::Name("layer"));
		const bool spatialOverlay = layer && *layer == "spatial-overlay";
		const uint8_t layerIndex = layer && *layer == "transparent-0"	? 1
								   : layer && *layer == "transparent-1" ? 2
								   : spatialOverlay						? 3
																		: 0;
		static_assert(
			std::tuple_size_v<decltype(view.EyeTransparentImages)> == MAX_PORTAL_TRANSPARENT_LAYERS
		);
		const auto handle = spatialOverlay	  ? view.EyeSpatialOverlayImage
							: layerIndex == 0 ? view.EyeImage
											  : view.EyeTransparentImages[layerIndex - 1];
		const auto *scope = node->Parameter(core::Name("scope"));
		const auto expectedScope = scope && *scope == "opaque-lighting" ? PortalImageScope::OpaqueLighting
																		: PortalImageScope::CompleteWorld;
		const auto *projection = node->Parameter(core::Name("projection"));
		const auto expectedProjection =
			projection && *projection == "seam" ? PortalImageProjection::Seam : PortalImageProjection::Eye;
		graph::ResourceId colourId = context.Writes.front(), depthId{}, normalId{}, responseId{},
						  baselineId{}, directionalId{};
		for (size_t i = 0; i < node->WritePorts.size(); ++i) {
			if (node->WritePorts[i] == core::Name("depth"))
				depthId = context.Writes[i];
			else if (node->WritePorts[i] == core::Name("normal"))
				normalId = context.Writes[i];
			else if (node->WritePorts[i] == core::Name("ambient-response"))
				responseId = context.Writes[i];
			else if (node->WritePorts[i] == core::Name("lighting-baseline"))
				baselineId = context.Writes[i];
			else if (node->WritePorts[i] == core::Name("directional-response"))
				directionalId = context.Writes[i];
			else if (node->WritePorts[i] == core::Name("colour"))
				colourId = context.Writes[i];
		}
		const auto target = GraphTexture(colourId, context, true);
		if (!target.IsValid() || !HoldsLight(target.Format)) return false;
		const bool paired = depthId.IsValid();
		const bool directional = directionalId.IsValid();
		const bool ambient = normalId.IsValid() || responseId.IsValid() || baselineId.IsValid();
		if (directional && !ambient) return false;
		if (ambient && (!normalId.IsValid() || !responseId.IsValid() || !baselineId.IsValid() || !paired ||
						layerIndex != 0))
			return false;
		const auto normal = ambient ? GraphTexture(normalId, context, true) : Impl::NamedTexture{};
		const auto response = ambient ? GraphTexture(responseId, context, true) : Impl::NamedTexture{};
		const auto baseline = ambient ? GraphTexture(baselineId, context, true) : Impl::NamedTexture{};
		if (ambient && (!normal.IsValid() || !response.IsValid() || !baseline.IsValid() ||
						!HoldsLightAndAlpha(baseline.Format) || baseline.Width != target.Width ||
						baseline.Height != target.Height || !HoldsSurface(normal.Format) ||
						!HoldsLightAndAlpha(response.Format) || normal.Width != target.Width ||
						normal.Height != target.Height || response.Width != target.Width ||
						response.Height != target.Height))
			return false;
		const auto directionalResponse =
			directional ? GraphTexture(directionalId, context, true) : Impl::NamedTexture{};
		if (directional &&
			(!directionalResponse.IsValid() || !HoldsLightAndAlpha(directionalResponse.Format) ||
			 directionalResponse.Width != target.Width || directionalResponse.Height != target.Height))
			return false;
		if (spatialOverlay ? paired : (layerIndex != 0 && !paired)) return false;
		const auto depth = paired ? GraphTexture(depthId, context, true) : Impl::NamedTexture{};
		if (paired && (!depth.IsValid() || !HoldsDistance(depth.Format) || depth.Width != target.Width ||
					   depth.Height != target.Height))
			return false;
		State->RecordPortalImports(Live.Command, view, Input.TargetSlot);
		for (const auto &image : State->ImportedPortals) {
			const auto &owner = image.Binding;
			if (handle == 0 || image.Handle != handle || owner.Layer != layerIndex ||
				owner.World != view.World || owner.WorldName != view.WorldName ||
				owner.ViewSlot != Input.TargetSlot || owner.Portal != view.EyeImageKey ||
				owner.ExpectedProjection != expectedProjection || owner.ExpectedScope != expectedScope ||
				image.Texture == nullptr ||
				(!image.Ready && image.Recorded != GpuCommandIdentity(Live.Command)))
				continue;
			if (layerIndex != 0) {
				const auto base = std::find_if(
					State->ImportedPortals.begin(), State->ImportedPortals.end(), [&](const auto &candidate) {
						return candidate.Handle != 0 && candidate.Handle == view.EyeImage;
					}
				);
				if (base == State->ImportedPortals.end() || base->Binding.Layer != 0 ||
					base->Binding.World != owner.World || base->Binding.WorldName != owner.WorldName ||
					base->Binding.ViewSlot != owner.ViewSlot || base->Binding.Portal != owner.Portal ||
					base->Binding.Index != owner.Index || base->LayerSet != image.LayerSet ||
					base->Binding.Expected != owner.Expected ||
					base->Binding.ExpectedScope != owner.ExpectedScope ||
					base->Binding.ExpectedProjection != owner.ExpectedProjection ||
					base->Binding.Sampling != owner.Sampling || base->Width != image.Width ||
					base->Height != image.Height || base->ContentRevision != image.ContentRevision ||
					base->LightingRevision != image.LightingRevision ||
					(!base->Ready && base->Recorded != GpuCommandIdentity(Live.Command)))
					return false;
			}
			if (directional && !image.DirectionalResponseTexture) return false;
			if (paired && image.DepthTexture == nullptr) return false;
			if (ambient &&
				(!image.NormalTexture || !image.AmbientResponseTexture || !image.LightingBaselineTexture ||
				 image.Width != target.Width || image.Height != target.Height))
				return false;
			SDL_GPUBlitInfo blit{};
			blit.source.texture = image.Texture;
			blit.source.w = image.Width;
			blit.source.h = image.Height;
			blit.destination.texture = target.Texture;
			blit.destination.w = target.Width;
			blit.destination.h = target.Height;
			blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
			// Paired samples describe one surface; color filtering across depths breaks occlusion.
			blit.filter = paired ? SDL_GPU_FILTER_NEAREST : SDL_GPU_FILTER_LINEAR;
			blit.cycle = true;
			SDL_BlitGPUTexture(Live.Command, &blit);
			if (paired) {
				blit.source.texture = image.DepthTexture;
				blit.destination.texture = depth.Texture;
				blit.filter = SDL_GPU_FILTER_NEAREST;
				SDL_BlitGPUTexture(Live.Command, &blit);
			}
			if (ambient) {
				blit.source.texture = image.NormalTexture;
				blit.destination.texture = normal.Texture;
				SDL_BlitGPUTexture(Live.Command, &blit);
				blit.source.texture = image.AmbientResponseTexture;
				blit.destination.texture = response.Texture;
				SDL_BlitGPUTexture(Live.Command, &blit);
				blit.source.texture = image.LightingBaselineTexture;
				blit.destination.texture = baseline.Texture;
				SDL_BlitGPUTexture(Live.Command, &blit);
			}
			if (directional) {
				blit.source.texture = image.DirectionalResponseTexture;
				blit.destination.texture = directionalResponse.Texture;
				SDL_BlitGPUTexture(Live.Command, &blit);
			}
			Count(RenderCounter::EyeImageBlits, directional ? 6 : ambient ? 5 : paired ? 2 : 1);
			Count(
				RenderCounter::EyeImageOutputBytes,
				target.Bytes() + depth.Bytes() + normal.Bytes() + response.Bytes() + baseline.Bytes() +
					directionalResponse.Bytes()
			);
			return true;
		}
		if (paired || spatialOverlay) return false;
		// A stale or wrong-owner image must not leave the last room visible.
		SDL_GPUColorTargetInfo clear{};
		clear.texture = target.Texture;
		clear.clear_color = {0, 0, 0, 1};
		clear.load_op = SDL_GPU_LOADOP_CLEAR;
		clear.store_op = SDL_GPU_STOREOP_STORE;
		clear.cycle = true;
		auto *pass = SDL_BeginGPURenderPass(Live.Command, &clear, 1, nullptr);
		if (pass == nullptr) return false;
		SDL_EndGPURenderPass(pass);
		return true;
	}

	bool ViewRecording::RecordNodeInterface(const graph::RunContext &context) {
		if (!Prepared.Damage.GameInterface) {
			return true;
		}

		EnterNamedPass(context.Name);
		Impl::NamedTexture target;
		for (const graph::ResourceId resource : context.Writes) {
			target = GraphTexture(resource, context, true);
			if (target.IsValid()) {
				break;
			}
		}
		if (!target.IsValid()) {
			ENGINE_WARN("'{}' has no image target", context.Name.Text());
			return true;
		}

		SDL_GPUColorTargetInfo interfaceTarget{};
		interfaceTarget.texture = target.Texture;
		// The screen interface belongs to the batch's last view and any other that
		// asked for it. The rest get a clear layer.
		const bool drawInterface = Prepared.DrawInterface && (!State->BatchActive || State->BatchFinal ||
															  Input.Source->ScreenInterface);
		// A hook that draws only in the window's format draws beside the image and
		// is copied into it.
		if (drawInterface && !Input.GameInterfaceHook->DrawScreenInto(target.Format) &&
			target.Format != State->ColourFormat()) {
			interfaceTarget.texture = State->EnsureInterfaceImage(target.Width, target.Height);
			if (interfaceTarget.texture == nullptr) return false;
		}
		interfaceTarget.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 0.0f};
		interfaceTarget.load_op = SDL_GPU_LOADOP_CLEAR;
		interfaceTarget.store_op = SDL_GPU_STOREOP_STORE;
		interfaceTarget.cycle = State->CyclesTargets();
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(Live.Command, &interfaceTarget, 1, nullptr);
		if (pass == nullptr) return false;
		if (!drawInterface) {
			SDL_EndGPURenderPass(pass);
			Live.ClearedInterfaceTexture = target.Texture;
			if (Input.Source->SnapshotLayersKnown && !Input.Source->SnapshotScreenCommands) {
				Live.SnapshotScreenStatus = OverlayRecordStatus::Complete;
				Live.SnapshotNodePerformed = true;
				Live.SnapshotNodeOutput = target.Texture;
			} else if (Input.Source->SnapshotLayersKnown &&
					   Prepared.SnapshotPreparationStatus == OverlayRecordStatus::Failed) {
				Live.SnapshotScreenStatus = OverlayRecordStatus::Failed;
				Live.SnapshotNodeOutput = target.Texture;
			}
			return true;
		}
		ENGINE_PROFILE_CAT("interface pass", core::ProfileCategory::Interface);
		Live.SnapshotScreenStatus = Input.GameInterfaceHook->RecordChecked(Live.Command, pass);
		Live.SnapshotNodePerformed = Live.SnapshotScreenStatus == OverlayRecordStatus::Complete;
		Live.SnapshotNodeOutput = target.Texture;
		SDL_EndGPURenderPass(pass);
		if (interfaceTarget.texture != target.Texture) {
			SDL_GPUBlitInfo blit{};
			blit.source = {interfaceTarget.texture, 0, 0, 0, 0, target.Width, target.Height};
			blit.destination = {target.Texture, 0, 0, 0, 0, target.Width, target.Height};
			blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
			blit.filter = SDL_GPU_FILTER_NEAREST;
			blit.cycle = true;
			SDL_BlitGPUTexture(Live.Command, &blit);
		}
		Result.DrawCalls++;
		return true;
	}

	bool ViewRecording::RecordNodeOverlay(const graph::RunContext &context) {
		if (!Prepared.Damage.SceneImage() && !Prepared.UploadOverlay) {
			return true;
		}

		Impl::NamedTexture sceneImage;
		Impl::NamedTexture interfaceImage;
		Impl::NamedTexture target;
		if (!context.Reads.empty()) {
			sceneImage = GraphTexture(context.Reads[0], context, false);
		}
		if (context.Reads.size() > 1) {
			interfaceImage = GraphTexture(context.Reads[1], context, false);
		}
		for (const graph::ResourceId resource : context.Writes) {
			target = GraphTexture(resource, context, true);
			if (target.IsValid()) {
				break;
			}
		}
		const bool exactCopy = sceneImage.IsValid() && target.IsValid() &&
							   sceneImage.Format == target.Format && sceneImage.Width == target.Width &&
							   sceneImage.Height == target.Height;
		if (!exactCopy || sceneImage.Texture == target.Texture) EnterNamedPass(context.Name);
		const bool published = exactCopy ? CopyImage(context.Name, sceneImage, target)
										 : DrawImage(sceneImage, target, SDL_GPU_LOADOP_CLEAR);
		if (!published) {
			ENGINE_WARN("'{}' has no scene image to compose", context.Name.Text());
			return true;
		}

		if (Prepared.HaveOverlay) {
			ENGINE_PROFILE_CAT("debug image overlay", core::ProfileCategory::Render);
			DrawOverlayImage(State->OverlayTexture, target, SDL_GPU_LOADOP_LOAD);
		}
		if (GraphEnabled(core::Name("interface")) && interfaceImage.IsValid() &&
			interfaceImage.Texture != Live.ClearedInterfaceTexture) {
			const bool composited = DrawOverlayImage(interfaceImage.Texture, target, SDL_GPU_LOADOP_LOAD);
			Live.SnapshotNodeComposited = composited && !Prepared.HaveOverlay;
			if (Live.SnapshotNodeComposited) Live.SnapshotNodeOutput = target.Texture;
		} else if (!Prepared.HaveOverlay && Input.Source->SnapshotLayersKnown && interfaceImage.IsValid() &&
				   interfaceImage.Texture == Live.ClearedInterfaceTexture) {
			// The clear can also carry a failed or unknown expected screen layer.
			Live.SnapshotNodeComposited = true;
			Live.SnapshotNodeOutput = target.Texture;
		}
		return true;
	}

	bool ViewRecording::RecordNodePresent(const graph::RunContext &context) {
		if (!Prepared.Damage.SceneImage() && !Prepared.UploadOverlay) {
			return true;
		}

		Impl::NamedTexture source;
		Impl::NamedTexture target;
		for (const graph::ResourceId resource : context.Reads) {
			source = GraphTexture(resource, context, false);
			if (source.IsValid()) {
				break;
			}
		}
		for (const graph::ResourceId resource : context.Writes) {
			target = GraphTexture(resource, context, true);
			if (target.IsValid()) {
				break;
			}
		}
		const bool exactCopy = source.IsValid() && target.IsValid() && source.Format == target.Format &&
							   source.Width == target.Width && source.Height == target.Height;
		if (!exactCopy || source.Texture == target.Texture) EnterNamedPass(context.Name);
		const bool published = exactCopy ? CopyImage(context.Name, source, target)
										 : DrawImage(source, target, SDL_GPU_LOADOP_CLEAR);
		Live.SnapshotNodePerformed =
			published && source.Width == target.Width && source.Height == target.Height;
		if (Live.SnapshotNodePerformed) Live.SnapshotNodeOutput = target.Texture;
		if (!published) {
			ENGINE_WARN("'{}' needs one readable image and one writable image", context.Name.Text());
		}
		return true;
	}

	bool ViewRecording::RecordNodeViewer(const graph::RunContext &context) {

		EnterNamedPass(context.Name);
		for (const graph::ResourceId resource : context.Reads) {
			const graph::ResourceDesc *desc = Prepared.Pipeline->Graph.FindResourceDesc(resource);
			const Impl::NamedTexture source = GraphTexture(resource, context, false);
			if (desc == nullptr || !source.IsValid()) {
				continue;
			}
			const graph::Node *node = Prepared.Pipeline->Graph.Find(context.Node);
			const size_t slot = node != nullptr ? node->Integer(core::Name("view"), 0) : Input.TargetSlot;
			// Onto the later-transfer buffer, per the traffic plan: this node
			// reads finished images, and the main buffer is submitted first.
			(void)State->RequestPreview(
				State->DownloadBuffer(),
				source.Texture,
				source.Width,
				source.Height,
				desc->Name,
				slot,
				source.Format
			);
			break;
		}
		return true;
	}

	bool ViewRecording::RecordNodeCapture(const graph::RunContext &context) {

		EnterNamedPass(context.Name);
		const graph::Node *node = Prepared.Pipeline->Graph.Find(context.Node);
		const std::string *path = node != nullptr ? node->Parameter(core::Name("path")) : nullptr;
		if (node != nullptr && !context.Reads.empty() && Input.Source != nullptr &&
			Input.Source->DoorwayImage != 0 && context.Name == DoorwayCaptureNode())
			return State->RecordDoorwayImage(
				Live.Command,
				Input.Source->DoorwayImage,
				ResourceTexture(context.Reads[0], Input.TargetSlot, false)
			);
		if (node != nullptr && !context.Reads.empty() && context.Reads.size() <= 6) {
			std::vector<size_t> slots;
			const bool frameCapture = context.View == graph::RunContext::WHOLE_FRAME;
			const bool pinnedView = frameCapture && node->Parameter(core::Name("view")) != nullptr;
			if (!frameCapture) {
				slots.push_back(Input.TargetSlot);
			} else if (pinnedView) {
				slots.push_back(node->Integer(core::Name("view"), 0));
			} else {
				for (const Impl::ResourceImageSlot &image : State->GraphResources.Images) {
					const auto &request = image.Image.Request;
					if (image.Phase != Impl::ResourceImagePhase::Queued ||
						request.Pipeline != Prepared.Pipeline->Name || request.Node != context.Name ||
						std::find(slots.begin(), slots.end(), request.ViewSlot) != slots.end()) {
						continue;
					}
					slots.push_back(request.ViewSlot);
				}
				// A capture node can also write an authored file without a resource-image
				// request. Its historic unpinned binding is physical slot zero.
				if (slots.empty()) slots.push_back(0);
			}
			graph::ResourceId colorId = context.Reads[0], depthId{}, normalId{}, ambientResponseId{},
							  lightingBaselineId{}, directionalResponseId{};
			for (size_t i = 0; i < node->ReadPorts.size(); ++i) {
				if (node->ReadPorts[i] == core::Name("depth"))
					depthId = context.Reads[i];
				else if (node->ReadPorts[i] == core::Name("normal"))
					normalId = context.Reads[i];
				else if (node->ReadPorts[i] == core::Name("ambient-response"))
					ambientResponseId = context.Reads[i];
				else if (node->ReadPorts[i] == core::Name("lighting-baseline"))
					lightingBaselineId = context.Reads[i];
				else if (node->ReadPorts[i] == core::Name("directional-response"))
					directionalResponseId = context.Reads[i];
				else
					colorId = context.Reads[i];
			}
			const auto *desc = Prepared.Pipeline->Graph.FindResourceDesc(colorId);
			const auto *depthDesc = Prepared.Pipeline->Graph.FindResourceDesc(depthId);
			const auto *normalDesc = Prepared.Pipeline->Graph.FindResourceDesc(normalId);
			const auto *ambientResponseDesc = Prepared.Pipeline->Graph.FindResourceDesc(ambientResponseId);
			const auto *lightingBaselineDesc = Prepared.Pipeline->Graph.FindResourceDesc(lightingBaselineId);
			const auto *directionalResponseDesc =
				Prepared.Pipeline->Graph.FindResourceDesc(directionalResponseId);
			for (const size_t slot : slots) {
				const DataCaptureSource &captureSource = slot < State->DataCaptureSources.size()
															 ? State->DataCaptureSources[slot]
															 : State->ActiveDataCaptureSource;
				auto source = ResourceTexture(colorId, slot, false);
				const auto depth = depthDesc ? ResourceTexture(depthId, slot, false) : Impl::NamedTexture{};
				auto normal = normalDesc ? ResourceTexture(normalId, slot, false) : Impl::NamedTexture{};
				if (slot < State->PbrSlots.size()) {
					const auto &pbr = State->PbrSlots[slot];
					const auto cropNative = [&](Impl::NamedTexture &image) {
						if (!image.IsValid() || captureSource.Width != pbr.Dimensions.ViewWidth ||
							captureSource.Height != pbr.Dimensions.ViewHeight ||
							image.Width < captureSource.Width || image.Height < captureSource.Height)
							return;
						for (SDL_GPUTexture *native :
							 {pbr.Albedo.Texture,
							  pbr.Normal.Texture,
							  pbr.Material.Texture,
							  pbr.Emissive.Texture,
							  pbr.MeshUv.Texture,
							  pbr.ObjectIds.Texture,
							  pbr.SemanticIds.Texture,
							  pbr.PartIds.Texture}) {
							if (image.Texture != native) continue;
							// These targets are block-padded, but the image outside the
							// viewport was never rasterized by the camera.
							image.Width = captureSource.Width;
							image.Height = captureSource.Height;
							return;
						}
					};
					cropNative(source);
					cropNative(normal);
				}
				const RenderObservationContext observation =
					DataFactoryObservation(*this, context, Prepared.Pipeline->Name, slot, captureSource);
				Owner.Hooks().Observe(observation);
				State->RecordResourceImages(
					Live.Command,
					observation,
					captureSource,
					Prepared.Pipeline->Name,
					context.Name,
					slot,
					desc != nullptr ? desc->Name : core::Name{},
					source,
					depthDesc != nullptr ? depthDesc->Name : core::Name{},
					depth,
					normalDesc ? normalDesc->Name : core::Name{},
					normal,
					ambientResponseDesc ? ambientResponseDesc->Name : core::Name{},
					ambientResponseDesc ? ResourceTexture(ambientResponseId, slot, false)
										: Impl::NamedTexture{},
					lightingBaselineDesc ? lightingBaselineDesc->Name : core::Name{},
					lightingBaselineDesc ? ResourceTexture(lightingBaselineId, slot, false)
										 : Impl::NamedTexture{},
					directionalResponseDesc ? directionalResponseDesc->Name : core::Name{},
					directionalResponseDesc ? ResourceTexture(directionalResponseId, slot, false)
											: Impl::NamedTexture{}
				);
			}
		}
		if (node == nullptr || path == nullptr || path->empty() || Live.AuthoredCapture.IsValid()) {
			return true;
		}
		const std::string *mode = node->Parameter(core::Name("capture.mode"));
		Live.AuthoredCaptureOnce = mode == nullptr || *mode != "every-frame";
		if (Live.AuthoredCaptureOnce) {
			const auto done = std::find_if(
				State->GraphCaptureReceipts.begin(),
				State->GraphCaptureReceipts.end(),
				[&](const Impl::GraphCaptureReceipt &receipt) {
					// A file path is process-wide even when the same authored
					// pipeline is installed once per world. Claiming by path keeps
					// those instances from overwriting one another in the same frame.
					return receipt.Node == context.Name && receipt.Path == *path;
				}
			);
			if (done != State->GraphCaptureReceipts.end()) {
				return true;
			}
		} else {
			const auto claimed = State->GraphCaptureFrames.find(*path);
			if (claimed != State->GraphCaptureFrames.end() && claimed->second == State->FrameCounter) {
				return true;
			}
			State->GraphCaptureFrames[*path] = State->FrameCounter;
		}
		for (size_t read = 0; read < context.Reads.size(); ++read) {
			if (read < node->ReadPorts.size() && node->ReadPorts[read] == core::Name("depth")) continue;
			const auto resource = context.Reads[read];
			const Impl::NamedTexture source = GraphTexture(resource, context, false);
			if (!source.IsValid()) {
				continue;
			}
			if (source.Format != SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM &&
				source.Format != SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB &&
				source.Format != SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM &&
				source.Format != SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB) {
				ENGINE_WARN("capture node '{}' needs a four-byte display target", context.Name.Text());
				return true;
			}
			Live.AuthoredCapture = source;
			Live.AuthoredCapturePath = *path;
			Live.AuthoredCaptureNode = context.Name;
			if (Live.AuthoredCaptureOnce) {
				State->GraphCaptureReceipts.push_back(
					{Prepared.Pipeline->Name, Live.AuthoredCaptureNode, Live.AuthoredCapturePath.string()}
				);
			}
			break;
		}
		return true;
	}

	bool ViewRecording::RecordNodeOutputImage(const graph::RunContext &context) {
		if (!Prepared.Damage.SceneImage() && !Prepared.UploadOverlay) {
			return true;
		}
		SDL_GPUTexture *const swapchain = Live.Swapchain;

		EnterNamedPass(context.Name);
		for (Impl::ResourcePreviewTarget &preview : State->GraphResources.Previews) {
			if (!preview.Refresh || preview.Route.Pipeline != Prepared.Pipeline->Name ||
				preview.Route.Slot != Input.TargetSlot) {
				continue;
			}
			ENGINE_PROFILE_CAT("draw resource preview", core::ProfileCategory::Render);
			graph::ResourceId resource;
			for (uint32_t value = 1; value <= Prepared.Pipeline->Graph.ResourceCount(); value++) {
				const graph::ResourceId candidate{value};
				const graph::ResourceDesc *desc = Prepared.Pipeline->Graph.FindResourceDesc(candidate);
				if (desc != nullptr && desc->Name == preview.Route.Resource) {
					resource = candidate;
					break;
				}
			}
			const Impl::NamedTexture source = resource.IsValid()
												  ? ResourceTexture(resource, preview.Route.Slot, false)
												  : Impl::NamedTexture{};
			if (!source.IsValid()) {
				continue;
			}
			constexpr uint32_t PREVIEW_SIDE = 256;
			uint32_t previewWidth = source.Width;
			uint32_t previewHeight = source.Height;
			if (std::max(previewWidth, previewHeight) > PREVIEW_SIDE) {
				if (previewWidth >= previewHeight) {
					previewHeight = std::max(1u, previewHeight * PREVIEW_SIDE / previewWidth);
					previewWidth = PREVIEW_SIDE;
				} else {
					previewWidth = std::max(1u, previewWidth * PREVIEW_SIDE / previewHeight);
					previewHeight = PREVIEW_SIDE;
				}
			}
			// A source that changed size remakes only the writable copy. The
			// interface draw list was recorded before this graph node and still
			// names the visible one, which keeps showing the last image until this
			// one is published; the stale writable texture is retired at the next
			// frame boundary rather than released under any draw list.
			const uint8_t writeSlot = preview.Slots.Writable();
			SDL_GPUTexture *&writeTexture = preview.Textures[writeSlot];
			if (writeTexture != nullptr && !preview.Slots.Fits(writeSlot, previewWidth, previewHeight)) {
				State->GraphResources.RetiredTextures.push_back(writeTexture);
				writeTexture = nullptr;
				preview.Slots.Made(writeSlot, 0, 0);
			}
			if (writeTexture == nullptr) {
				SDL_GPUTextureCreateInfo info{};
				info.type = SDL_GPU_TEXTURETYPE_2D;
				info.format = State->ColourFormat();
				info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
				info.width = previewWidth;
				info.height = previewHeight;
				info.layer_count_or_depth = 1;
				info.num_levels = 1;
				info.sample_count = SDL_GPU_SAMPLECOUNT_1;
				writeTexture = gpu::TakeTarget(State->Device, &info);
				if (writeTexture == nullptr) {
					continue;
				}
				preview.Slots.Made(writeSlot, previewWidth, previewHeight);
			}
			const Impl::NamedTexture target{writeTexture, previewWidth, previewHeight, State->ColourFormat()};
			// As it is stored, a scene's depth is black but for what is close to the camera.
			const scene::Camera &lens = Prepared.DrawCamera;
			const float depthShare =
				!IsSceneDepth(*Prepared.Pipeline->Graph.FindResourceDesc(resource), source) ? 0.0f
				: lens.Projection == scene::CameraProjection::Perspective ? lens.NearPlane / lens.FarPlane
																		  : -1.0f;
			if (DrawImage(source, target, SDL_GPU_LOADOP_CLEAR, preview.ReverseSpectrum, depthShare)) {
				preview.Slots.Publish(writeSlot);
				preview.Refresh = false;
			}
		}
		if (swapchain == nullptr && !Prepared.Offscreen) {
			return true;
		}
		Impl::NamedTexture source;
		for (const graph::ResourceId resource : context.Reads) {
			source = GraphTexture(resource, context, false);
			if (source.IsValid()) {
				break;
			}
		}
		const Impl::NamedTexture target =
			Prepared.Offscreen
				? Impl::
					  NamedTexture{Prepared.ViewTarget, Prepared.OutputWidth, Prepared.OutputHeight, State->ColourFormat()}
				: Impl::NamedTexture{swapchain, Prepared.Width, Prepared.Height, State->ColourFormat()};
		const bool drawn = [&] {
			ENGINE_PROFILE_CAT("draw output image", core::ProfileCategory::Render);
			return DrawImage(source, target, SDL_GPU_LOADOP_CLEAR);
		}();
		if (!drawn) {
			ENGINE_WARN("'{}' has no image wired into it", context.Name.Text());
			return true;
		}
		Live.SnapshotOutputValid = source.Width == target.Width && source.Height == target.Height;
		ENGINE_PROFILE_CAT("keep image for the next frame", core::ProfileCategory::Render);
		// No size gives up what a graph that did read it left behind.
		const bool kept = Prepared.Pipeline->ReadsLastFrame;
		if (State->EnsureHistory(
				Input.TargetSlot, kept ? Prepared.OutputWidth : 0, kept ? Prepared.OutputHeight : 0
			)) {
			Impl::SceneSlot &history = State->SlotAt(Input.TargetSlot);
			const Impl::NamedTexture historyTarget{
				history.History,
				history.HistoryWidth,
				history.HistoryHeight,
				State->ColourFormat(),
			};
			if (source.Texture == historyTarget.Texture ||
				DrawImage(source, historyTarget, SDL_GPU_LOADOP_CLEAR)) {
				history.HistoryReady = true;
			}
		}
		Live.WindowTarget.load_op = SDL_GPU_LOADOP_LOAD;
		return true;
	}
}
