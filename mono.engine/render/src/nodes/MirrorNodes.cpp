// `mirror-overlay`: the panes composited back over the lit frame, each reading
// the picture `surface-capture` drew for its slot.

#include "capture/ViewRecording.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <vector>

namespace engine::render {

	void ViewRecording::RegisterMirrorNodes(ContextNodeTable<ViewRecording> &frameNodes) {
		frameNodes.Set(core::Name("mirror-overlay"), &ViewRecording::RecordNodeMirrorOverlay);
	}

	bool ViewRecording::RecordNodeMirrorOverlay(const graph::RunContext &context) {
		ViewRecording &recording = *this;
		Impl *const State = recording.State;
		FrameResult &result = recording.Result;
		SDL_GPUCommandBuffer *const command = recording.Command;
		const core::CFrame &behaviourFrame = recording.Request.VisibilityCameraFrame;
		const bool haveInstances = recording.HaveInstances;
		const auto &claimed = recording.Claimed;
		Impl::SurfaceBank &bank = *recording.Bank;
		const glm::mat4 &lightViewProjection = recording.LightViewProjection;
		const uint32_t surfaceInCamera = recording.SurfaceInCamera;
		const auto &cameraRuns = recording.CameraRuns;
		const uint32_t transparentSurfaces = recording.TransparentSurfaces;
		const uint32_t sceneCount = recording.SceneCount;
		const LightUniforms &lightUniforms = recording.SceneLights;
		SDL_GPUColorTargetInfo &colourTarget = recording.ColourTarget;
		SDL_GPUDepthStencilTargetInfo &depthTarget = recording.DepthTarget;
		const SDL_GPUViewport &sceneViewport = recording.SceneViewport;
		const SDL_Rect &sceneScissor = recording.SceneScissor;
		const auto graphEnabled = [&recording](core::Name kind) { return recording.GraphEnabled(kind); };
		const auto enterNamedPass = [&recording](
										core::Name name, SDL_GPUCommandBuffer *recordedCommand = nullptr
									) { recording.EnterNamedPass(name, recordedCommand); };
		const auto lightingAt = [&recording](
									const core::Vector3 &eye, float surfaceMode, float imageOpacity
								) { return recording.LightingAt(eye, surfaceMode, imageOpacity); };
		const auto shadowBinding = [&recording] { return recording.ShadowBindings(); };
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

		ENGINE_PROFILE_CAT("mirror overlay pass", core::ProfileCategory::Render);

		if (!recording.Activity.MirrorOverlay) {
			if (context.Reads.empty() || context.Writes.empty()) return false;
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
		const bool exactCopy = source.IsValid() && target.IsValid() && source.Format == target.Format &&
							   source.Width == target.Width && source.Height == target.Height;
		if (!exactCopy || source.Texture == target.Texture) enterNamedPass(context.Name);
		const bool published = exactCopy ? recording.CopyImage(context.Name, source, target)
										 : drawImage(source, target, SDL_GPU_LOADOP_CLEAR);
		if (!published) {
			ENGINE_WARN("'{}' needs a scene image and an output image", context.Name.Text());
			return false;
		}

		if (!haveInstances || (surfaceInCamera == 0 && transparentSurfaces == 0)) return true;

		const bool hdr = target.Format == SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		colourTarget.texture = target.Texture;
		colourTarget.load_op = SDL_GPU_LOADOP_LOAD;
		colourTarget.store_op = SDL_GPU_STOREOP_STORE;
		colourTarget.cycle = false;
		depthTarget.load_op = SDL_GPU_LOADOP_LOAD;
		depthTarget.store_op = SDL_GPU_STOREOP_STORE;
		depthTarget.cycle = false;

		recording.InvalidateBackgroundTexture(depthTarget.texture);
		// Each pane's covered pixels are counted, outside the pass for the
		// pool reset, so a pane nothing sees can skip its capture later.
		SurfaceOcclusion &visibility = State->SurfaceVisibility;
		visibility.Collect();
		const bool measure = visibility.Begin(
			command, uint32_t(recording.Request.TargetSlot), State->FrameCounter, behaviourFrame
		);
		struct EndMeasure {
			SurfaceOcclusion &Visibility;
			bool Active;
			~EndMeasure() {
				if (Active) Visibility.End();
			}
		} endMeasure{visibility, measure};
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(command, &colourTarget, 1, &depthTarget);
		if (pass == nullptr) return false;
		SDL_PushGPUFragmentUniformData(command, 1, &lightUniforms, sizeof(lightUniforms));
		SDL_PushGPUFragmentUniformData(command, 2, &State->Beams, sizeof(State->Beams));
		SDL_SetGPUViewport(pass, &sceneViewport);
		SDL_SetGPUScissor(pass, &sceneScissor);

		if (haveInstances && (surfaceInCamera > 0 || transparentSurfaces > 0)) {
			State->BindPipeline(
				pass,
				hdr ? State->HdrOpaquePipeline : State->OpaquePipeline,
				hdr ? Impl::PipelineFamily::HdrOpaque : Impl::PipelineFamily::Opaque
			);
			State->BindInstanceBuffers(pass);
			const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
			SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);

			const glm::mat4 &viewProjection = recording.Matrices.ViewProjection;
			const FrameUniforms frameUniforms{
				viewProjection,
				lightViewProjection,
				glm::mat4{1.0f},
			};
			SDL_PushGPUVertexUniformData(command, 0, &frameUniforms, sizeof(frameUniforms));

			const LightingUniforms plainLighting = lightingAt(behaviourFrame.Position, 0.0f, 0.0f);
			const ShadowBinding shadow = shadowBinding();
			const bool surfaceImagesEnabled = graphEnabled(core::Name("surface-capture"));
			LightingUniforms mirroredUniforms{};

			// Each slot's view, for the pane rectangle its measurement records.
			static thread_local std::vector<const SurfaceView *> viewOf;
			viewOf.assign(scene::MAX_SURFACES, nullptr);
			for (const SurfaceView &candidate : recording.Request.Surfaces) {
				if (candidate.Index >= 0 && size_t(candidate.Index) < viewOf.size() &&
					viewOf[size_t(candidate.Index)] == nullptr) {
					viewOf[size_t(candidate.Index)] = &candidate;
				}
			}

			const auto drawMirrors = [&](bool blended) {
				for (size_t index = 0; index < scene::MAX_SURFACES; index++) {
					const scene::SurfaceRun &run = cameraRuns[index];
					const uint32_t count = blended ? run.BlendedCount : run.OpaqueCount;
					const uint32_t first = blended ? run.BlendedFirst : run.OpaqueFirst;
					if (count == 0) {
						continue;
					}

					const Impl::SurfaceSlotState &shown = bank.Surfaces[index];
					const LightingUniforms *paneLighting = &plainLighting;
					SDL_GPUTexture *image = nullptr;

					// **`claimed` as well as `Ready`.** `Ready` says the
					// slot has been drawn into at some point; `claimed` says
					// something aimed at it *this* frame. A pane still naming
					// a slot whose camera has gone passes the first and fails
					// the second, and without the second it samples whatever
					// that camera last drew - a mirror deleted in the editor
					// leaving a frozen picture where it stood. Scene-side,
					// `ReleaseUnaimedSurfaces` takes the pane off the slot;
					// this makes the ghost impossible for every other reason
					// a slot stops being drawn as well.
					if (surfaceImagesEnabled && shown.Ready && claimed[index]) {
						const FrameUniforms mirrorFrame{
							viewProjection,
							lightViewProjection,
							shown.ViewProjection,
						};
						mirroredUniforms = lightingAt(behaviourFrame.Position, 1.0f, shown.ImageOpacity);
						mirroredUniforms.Mirror.x = static_cast<float>(shown.Effect);
						// A capture holds radiance, so a display target maps it
						// where the pane samples it.
						mirroredUniforms.Mirror.z = hdr ? 0.0f : 1.0f;
						SDL_PushGPUVertexUniformData(command, 0, &mirrorFrame, sizeof(mirrorFrame));
						// A slot's cell of a capture atlas page binds the
						// same texture as its neighbours, so consecutive
						// panes share one descriptor set.
						const Impl::SurfaceImageView view = State->SurfaceImage(bank, shown);
						mirroredUniforms.SurfaceRect = view.Rect;
						paneLighting = &mirroredUniforms;
						image = view.Texture;
						result.SurfaceInstances += count;
					}

					const SurfaceView *view = viewOf[index];
					const uint32_t query =
						measure && view != nullptr
							? visibility.Open(command, int16_t(index), view->PaneCentre, view->PaneNormal)
							: SurfaceOcclusion::QUERIES;
					result.DrawCalls += State->DrawSlots(
						command,
						pass,
						sceneCount + first,
						count,
						paneLighting,
						shadow.Texture,
						shadow.Sampler,
						image,
						State->SurfaceSampler,
						0,
						result.Triangles,
						nullptr,
						Impl::SlotSelection::All,
						Impl::VisibilityPass::MainCamera,
						Pipeline->Name
					);
					visibility.Close(command, query);
					SDL_PushGPUVertexUniformData(command, 0, &frameUniforms, sizeof(frameUniforms));
				}
			};

			// The panes all draw through the same few pipelines, so each run of
			// calls keeps the variant bound rather than binding it and the
			// pass's own pipeline again per pane.
			if (surfaceInCamera > 0) {
				State->HoldDrawPipelines = true;
				drawMirrors(false);
				State->ReleaseDrawPipelines(pass);
			}
			if (transparentSurfaces > 0) {
				State->BindPipeline(
					pass,
					hdr ? State->HdrTransparentPipeline : State->TransparentPipeline,
					hdr ? Impl::PipelineFamily::HdrTransparent : Impl::PipelineFamily::Transparent
				);
				State->HoldDrawPipelines = true;
				drawMirrors(true);
				State->ReleaseDrawPipelines(pass);
			}
		}

		SDL_EndGPURenderPass(pass);
		return true;
	}
}
