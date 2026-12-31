// `mirror-overlay`: the panes composited back over the lit frame, each reading
// the picture `surface-capture` drew for its slot.

#include "capture/ViewRecording.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>

#include <utility>
#include <vector>

namespace engine::render {

	void ViewRecording::RegisterMirrorNodes(ContextNodeTable<ViewRecording> &frameNodes) {
		frameNodes.Set(core::Name("mirror-overlay"), &ViewRecording::RecordNodeMirrorOverlay);
	}

	bool ViewRecording::RecordNodeMirrorOverlay(const graph::RunContext &context) {
		Impl::SurfaceBank &bank = *Prepared.Bank;

		ENGINE_PROFILE_CAT("mirror overlay pass", core::ProfileCategory::Portals);

		if (!Live.Activity.MirrorOverlay) {
			if (context.Reads.empty() || context.Writes.empty()) return false;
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
		const bool exactCopy = source.IsValid() && target.IsValid() && source.Format == target.Format &&
							   source.Width == target.Width && source.Height == target.Height;
		if (!exactCopy || source.Texture == target.Texture) EnterNamedPass(context.Name);
		const bool published = exactCopy ? CopyImage(context.Name, source, target)
										 : DrawImage(source, target, SDL_GPU_LOADOP_CLEAR);
		if (!published) {
			ENGINE_WARN("'{}' needs a scene image and an output image", context.Name.Text());
			return false;
		}

		if (!Prepared.HaveInstances || (Prepared.SurfaceInCamera == 0 && Prepared.TransparentSurfaces == 0))
			return true;

		const bool hdr = WritesLight(context.Writes, target);
		const TargetFormats formats = PackTargetFormats(target.Format, Live.DepthFormat);
		Live.ColourTarget.texture = target.Texture;
		Live.ColourTarget.load_op = SDL_GPU_LOADOP_LOAD;
		Live.ColourTarget.store_op = SDL_GPU_STOREOP_STORE;
		Live.ColourTarget.cycle = false;
		Live.DepthTarget.load_op = SDL_GPU_LOADOP_LOAD;
		Live.DepthTarget.store_op = SDL_GPU_STOREOP_STORE;
		Live.DepthTarget.cycle = false;

		InvalidateBackgroundTexture(Live.DepthTarget.texture);
		// Each pane's covered pixels are counted, outside the pass for the
		// pool reset, so a pane nothing sees can skip its capture later.
		SurfaceOcclusion &visibility = State->SurfaceVisibility;
		visibility.Collect();
		const bool measure = visibility.Begin(
			Live.Command, uint32_t(Input.TargetSlot), State->FrameCounter, Input.VisibilityCameraFrame
		);
		struct EndMeasure {
			SurfaceOcclusion &Visibility;
			bool Active;
			~EndMeasure() {
				if (Active) Visibility.End();
			}
		} endMeasure{visibility, measure};
		SDL_GPURenderPass *pass =
			SDL_BeginGPURenderPass(Live.Command, &Live.ColourTarget, 1, &Live.DepthTarget);
		if (pass == nullptr) return false;
		SDL_PushGPUFragmentUniformData(Live.Command, 1, &Prepared.SceneLights, sizeof(Prepared.SceneLights));
		SDL_PushGPUFragmentUniformData(Live.Command, 2, &State->Beams, sizeof(State->Beams));
		SDL_SetGPUViewport(pass, &Prepared.SceneViewport);
		SDL_SetGPUScissor(pass, &Prepared.SceneScissor);

		if (Prepared.HaveInstances && (Prepared.SurfaceInCamera > 0 || Prepared.TransparentSurfaces > 0)) {
			State->BindPipeline(
				pass,
				hdr ? State->HdrOpaquePipeline : State->OpaquePipeline,
				hdr ? Impl::PipelineFamily::HdrOpaque : Impl::PipelineFamily::Opaque,
				formats
			);
			State->BindInstanceBuffers(pass);
			const SDL_GPUBufferBinding indexBinding{State->Meshes.Indices(), 0};
			SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);

			const glm::mat4 &viewProjection = Prepared.Matrices.ViewProjection;
			const auto frameUniforms = FrameUniforms::OfScene(viewProjection, Prepared.LightViewProjection);
			SDL_PushGPUVertexUniformData(Live.Command, 0, &frameUniforms, sizeof(frameUniforms));

			const LightingUniforms plainLighting = LightingAt(Input.VisibilityViewer, 0.0f, 0.0f);
			const ShadowBinding shadow = ShadowBindings();
			const bool surfaceImagesEnabled = GraphEnabled(core::Name("surface-capture"));
			// The same for all panes, but for the picture each shows. Working it out for each of
			// hundreds cost more than their draws.
			auto mirrorFrame = frameUniforms;
			LightingUniforms mirroredUniforms = LightingAt(Input.VisibilityViewer, 1.0f, 0.0f);
			// A capture holds radiance, so a display target maps it where the pane samples it.
			mirroredUniforms.Mirror.z = hdr ? 0.0f : 1.0f;

			// Each slot's view, for the pane rectangle its measurement records.
			static thread_local std::vector<const SurfaceView *> viewOf;
			viewOf.assign(scene::MAX_SURFACES, nullptr);
			for (const SurfaceView &candidate : Input.Surfaces) {
				if (candidate.Index >= 0 && size_t(candidate.Index) < viewOf.size() &&
					viewOf[size_t(candidate.Index)] == nullptr) {
					viewOf[size_t(candidate.Index)] = &candidate;
				}
			}

			// Whose picture the vertex stage was told of last.
			bool showsPicture = false;
			const auto drawMirrors = [&](bool blended) {
				for (size_t index = 0; index < scene::MAX_SURFACES; index++) {
					const scene::SurfaceRun &run = Prepared.CameraRuns[index];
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
					if (surfaceImagesEnabled && shown.Ready && Prepared.Claimed[index]) {
						mirrorFrame.SurfaceViewProjection = shown.ViewProjection;
						mirroredUniforms.Flags.w = shown.ImageOpacity;
						mirroredUniforms.Mirror.x = static_cast<float>(shown.Effect);
						SDL_PushGPUVertexUniformData(Live.Command, 0, &mirrorFrame, sizeof(mirrorFrame));
						showsPicture = true;
						// A slot's cell of a capture atlas page binds the
						// same texture as its neighbours, so consecutive
						// panes share one descriptor set.
						const Impl::SurfaceImageView view = State->SurfaceImage(bank, shown);
						mirroredUniforms.SurfaceRect = view.Rect;
						paneLighting = &mirroredUniforms;
						image = view.Texture;
						Result.SurfaceInstances += count;
					} else if (std::exchange(showsPicture, false)) {
						SDL_PushGPUVertexUniformData(Live.Command, 0, &frameUniforms, sizeof(frameUniforms));
					}

					const SurfaceView *view = viewOf[index];
					const uint32_t query =
						measure && view != nullptr
							? visibility.Open(
								  Live.Command, int16_t(index), view->PaneCentre, view->PaneNormal
							  )
							: SurfaceOcclusion::QUERIES;
					Result.DrawCalls += State->DrawSlots(
						Live.Command,
						pass,
						Prepared.SceneCount + first,
						count,
						paneLighting,
						shadow.Texture,
						shadow.Sampler,
						image,
						State->SurfaceSampler,
						0,
						Result.Triangles,
						nullptr,
						Impl::SlotSelection::All,
						Impl::VisibilityPass::MainCamera,
						Prepared.Pipeline->Name
					);
					visibility.Close(Live.Command, query);
				}
			};

			// The panes all draw through the same few pipelines, so each run of
			// calls keeps the variant bound rather than binding it and the
			// pass's own pipeline again per pane.
			if (Prepared.SurfaceInCamera > 0) {
				State->HoldDrawPipelines = true;
				drawMirrors(false);
				State->ReleaseDrawPipelines(pass);
			}
			if (Prepared.TransparentSurfaces > 0) {
				State->BindPipeline(
					pass,
					hdr ? State->HdrTransparentPipeline : State->TransparentPipeline,
					hdr ? Impl::PipelineFamily::HdrTransparent : Impl::PipelineFamily::Transparent,
					formats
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
