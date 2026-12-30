#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "nodes/SunCasters.hpp"
#include "upscale/TemporalViews.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/render/interface/FrameOverlayHook.hpp>
#include <engine/render/presentation/PictureRest.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>

#include <algorithm>
#include <bit>
#include <optional>
#include <span>
#include <utility>

namespace engine::render {
	namespace {
		// What moves without a word to the host.
		bool Streams(const Renderer &renderer, const View &view) {
			return !view.Particles.empty() || view.GpuParticles || !view.Bodies.empty() ||
				   !view.WeatherParticles.empty() || !view.MeshDeformers.empty() ||
				   RibbonsFollowClock(view) || renderer.HasPendingWeatherWork(view.World) ||
				   WaterMoving(renderer, view.WorldName, view.Slot) ||
				   (view.Lighting.Stars.Enabled && view.Lighting.Stars.Twinkle > 0.0f) ||
				   (view.Lighting.Aurora.Enabled && view.Lighting.Aurora.Speed > 0.0f) ||
				   view.Lighting.ShaderLensCount != 0;
		}

		bool ShaderMoves(const RendererAccess::Impl &state, core::Name shader, core::Name owner) {
			return shader.IsValid() &&
				   !state.StillShaders.contains(RendererAccess::Impl::ShaderVariantKey(shader, owner));
		}

		// Whether anything is drawn by an effect or a shader that reads the clock.
		bool DrawnByClock(const RendererAccess::Impl &state, const View &view) {
			// The nodes a frame runs a program of its author in.
			static const core::Name raster("raster"), dispatch("dispatch");
			if (const InstalledPipeline *const pipeline = state.PipelineFor(view.Pipeline);
				pipeline != nullptr)
				for (uint32_t value = 1; value <= pipeline->Graph.Count(); ++value)
					if (const graph::Node *const node = pipeline->Graph.Find(graph::NodeId{value});
						node != nullptr && node->Enabled && (node->Kind == raster || node->Kind == dispatch))
						return true;
			const auto moves = [&](const scene::DrawInstance &row) {
				return row.Effect != scene::SurfaceEffect::None ||
					   ShaderMoves(state, row.Shader, state.ShaderOwnerOf(view, row.SourceWorld));
			};
			const size_t passes = std::min(view.Lighting.PassCount, view.Lighting.Passes.size());
			const core::Name owner = state.ShaderOwnerOf(view, view.ImageGraphWorldName);
			return std::ranges::any_of(
					   std::span(view.Lighting.Passes).first(passes),
					   [&](const scene::ResolvedPass &pass) { return ShaderMoves(state, pass.Shader, owner); }
				   ) ||
				   std::ranges::any_of(view.Instances, moves) ||
				   std::ranges::any_of(view.Groups, [&](const InstanceGroupView &group) {
					   return std::ranges::any_of(group.Meshes, moves, &InstanceMeshView::Look);
				   });
		}

		// How often the pictures of these marks were drawn. It never goes back.
		uint64_t PicturesDrawn(const RendererAccess::Impl &state, uint64_t marks) {
			uint64_t drawn = 0;
			for (; marks != 0; marks &= marks - 1)
				drawn += state.CameraPictureEpochs[std::countr_zero(marks)];
			return drawn;
		}

		// How many pictures of an unchanged scene a pipeline goes on getting better for.
		uint32_t PicturesToSettle(const InstalledPipeline *pipeline) {
			if (pipeline == nullptr) return PictureRest::SETTLE;
			const UpscalePlan &plan = pipeline->Upscale;
			return std::max(
				{PictureRest::SETTLE, plan.Settle, plan.Temporal ? 2 * JitterPhases(plan.Scale) : 0}
			);
		}
	}

	bool PictureRest::Keeps(const Renderer &renderer, const View &view, FrameOverlayHook *spatial) {
		ENGINE_PROFILE_CAT("picture rest", core::ProfileCategory::Render);
		const auto &held = RendererAccess::State(renderer);
		if (held == nullptr || view.Target == nullptr) return false;
		const RendererAccess::Impl &state = *held;
		const auto changed = [&] {
			Signature = 0;
			return false;
		};
		// With other rows there is no need to read them, nor anything else.
		if (std::exchange(Rows, view.InstanceRevision) != view.InstanceRevision) return changed();
		if (Streams(renderer, view)) return changed();
		const std::optional<uint64_t> interface = spatial == nullptr ? 0 : spatial->WorldContent();
		if (!interface) return changed();

		const InstalledPipeline *const pipeline = state.PipelineFor(view.Pipeline);
		// What came and went on the device. The pictures of cameras are asked about on their own,
		// or else the cameras of a world would wake one another for ever.
		const uint64_t resources = state.ResourceEpoch - state.CameraPictureEpoch;
		uint64_t signature = ScenePresentationSignature(
			view,
			{.Lighting = view.Lighting,
			 .Animation = renderer.DrawnAnimationSignature(state.AnimationSeconds),
			 .Resources = resources,
			 .SurfaceBounces = state.SurfaceBounces,
			 .SurfaceLimit = state.SurfaceLimit,
			 .PostProcess = {},
			 .Untextured = state.UntexturedMode,
			 .Wireframe = state.WireframeMode}
		);
		for (const uint64_t word :
			 {*interface,
			  uint64_t(view.Target->Width) << 32 | view.Target->Height,
			  uint64_t(view.UpscaledLines) << 1 | uint64_t(view.TransparentBackground),
			  pipeline == nullptr ? 0 : uint64_t(pipeline->Revision)})
			signature = scene::MixSignature(signature, word);
		signature = scene::NonzeroSignature(signature);
		if (std::exchange(Signature, signature) != signature) {
			Settle = PicturesToSettle(pipeline);
			if (!view.Surfaces.empty()) Settle = std::max(Settle, SETTLE_MIRRORS);
			// A mirror may still hold a picture of a screen from before.
			if (view.Surfaces.empty()) Shown = 0;
			return false;
		}
		if (std::exchange(ClockKey, signature) != signature) Clocked = DrawnByClock(state, view);
		if (Clocked) return false;
		if (Settle > 0) {
			--Settle;
			return false;
		}
		if (state.SunPicks != nullptr && state.SunPicks->Owes(view.Slot)) return false;
		return Pictures == PicturesDrawn(state, Shown);
	}

	void PictureRest::Begin(Renderer &renderer) {
		if (auto &state = RendererAccess::State(renderer); state != nullptr)
			(void)state->Textures.TakeWatchedReads();
	}

	void PictureRest::End(Renderer &renderer, const View &view, FrameOverlayHook *spatial) {
		auto &state = RendererAccess::State(renderer);
		if (state == nullptr) return;
		// What is found stays until the scene is another one: a mirror that was not drawn
		// anew this time looked nothing up.
		Shown |= state->Textures.TakeWatchedReads();
		if (spatial != nullptr) {
			// In a mirror or through a hole in space a sign shows from anywhere.
			std::optional<graph::Frustum> sight;
			if (view.Surfaces.empty() && view.Lighting.WormholeCount == 0 && view.Target != nullptr &&
				view.Target->Height != 0)
				sight = graph::Frustum::FromViewProjection(
					scene::ResolveCamera(
						view.CameraFrame, view.Camera, float(view.Target->Width) / float(view.Target->Height)
					)
						.ViewProjection
				);
			Shown |= spatial->CameraPictures(sight ? &*sight : nullptr);
		}
		Pictures = PicturesDrawn(*state, Shown);
	}
}
