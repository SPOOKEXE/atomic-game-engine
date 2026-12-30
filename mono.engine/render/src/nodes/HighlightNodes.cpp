// The `highlights` node: Roblox `Highlight`s over the finished scene image.
//
// Two steps. The mask pass marks every camera row a highlight covers in the
// `InstanceMask` with the highlight's index. Occluded highlights test
// the scene depth and draw first; AlwaysOnTop ones ignore it and draw last, so
// they win where the two overlap. The composite (`highlight.frag`) then lays
// each masked pixel's fill and each nearby unmasked pixel's outline over the
// transparent image. Nothing is drawn, and nothing is allocated, for a view
// with no highlights.

#include "InstanceMask.hpp"
#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "capture/ViewRecording.hpp"
#include "pipeline/RenderCounters.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/gui/Highlights.hpp>

#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <utility>

namespace engine::render {
	namespace {
		// `highlight.frag`'s uniform block. Its arrays hold `MAX_HIGHLIGHTS`
		// styles with room to spare, so a mask value is always in range.
		struct HighlightUniforms {
			std::array<glm::vec4, 32> Fill{};
			std::array<glm::vec4, 32> Outline{};
			glm::vec4 Params{};
		};
		static_assert(sizeof(HighlightUniforms) == 1040, "std140 layout of highlight.frag's block");
		static_assert(gui::MAX_HIGHLIGHTS < 32, "a style index plus one must fit the uniform arrays");

		float Linear(float channel) {
			return channel <= 0.04045f ? channel / 12.92f : std::pow((channel + 0.055f) / 1.055f, 2.4f);
		}

		glm::vec4 StyleColour(const core::Color3 &colour, float opacity, bool linear) {
			const float alpha = std::clamp(opacity, 0.0f, 1.0f);
			if (!linear) return {colour.R, colour.G, colour.B, alpha};
			return {Linear(colour.R), Linear(colour.G), Linear(colour.B), alpha};
		}

		// The outline's width in pixels: three at 1080 rows, at least two.
		float OutlineRadius(uint32_t height) {
			return std::clamp(std::round(static_cast<float>(height) / 360.0f), 2.0f, 6.0f);
		}
	}

	// What highlights keep between frames.
	struct HighlightResources {
		TargetPipeline Composite;

		// @param image The format of the image the highlights go over.
		bool EnsurePipeline(RendererAccess::Impl &state, SDL_GPUTextureFormat image) {
			// The styles blend over the image and leave its alpha.
			return state.EnsureFullscreen(
				Composite,
				"highlight.frag",
				1,
				1,
				std::array{image},
				{
					.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA,
					.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
					.color_blend_op = SDL_GPU_BLENDOP_ADD,
					.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO,
					.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE,
					.alpha_blend_op = SDL_GPU_BLENDOP_ADD,
					.color_write_mask = 0,
					.enable_blend = true,
					.enable_color_write_mask = false,
					.padding1 = 0,
					.padding2 = 0,
				}
			);
		}
	};

	bool ViewRecording::RecordNodeHighlights(const graph::RunContext &context) {
		if (!Live.Activity.Highlights) return true;
		const auto target = ReadPort(context, core::Name("colour"));
		const auto depth = ReadPort(context, core::Name("depth"));
		const View &view = *Input.Source;
		const size_t styleCount = std::min(view.Highlights.size(), gui::MAX_HIGHLIGHTS);
		const uint32_t cameraCount = static_cast<uint32_t>(Prepared.OpaqueCount) + Prepared.TransparentCount;
		if (styleCount == 0 || view.HighlightSources.empty() || !Prepared.HaveInstances || cameraCount == 0 ||
			!target.IsValid() || !HoldsDepth(depth.Format) || !depth.IsValid())
			return true;
		ENGINE_PROFILE_CAT("highlights", core::ProfileCategory::Render);
		if (!State->Highlights) State->Highlights = std::make_shared<HighlightResources>();
		HighlightResources &resources = *State->Highlights;
		if (!resources.EnsurePipeline(*State, target.Format)) return true;
		InstanceMask *const mask = PrepareInstanceMask(target.Width, target.Height);
		if (mask == nullptr) return true;

		// Which highlight covers each camera row, or none. A source naming no
		// world names this view's, which is the world a row without a
		// `SourceWorld` came from.
		const core::Name viewWorld = view.WorldName;
		const std::span<const gui::HighlightSource> sources = view.HighlightSources;
		const auto find = [&](core::Name world, uint64_t source) -> const gui::HighlightSource * {
			const auto at = std::lower_bound(
				sources.begin(),
				sources.end(),
				std::pair{world.Id(), source},
				[](const gui::HighlightSource &row, const std::pair<uint32_t, uint64_t> &key) {
					return std::pair{row.World.Id(), row.Source} < key;
				}
			);
			return at != sources.end() && at->World == world && at->Source == source ? &*at : nullptr;
		};
		ENGINE_DELTA("render.highlights.find");
		std::array<uint32_t, gui::MAX_HIGHLIGHTS> rowsPerStyle{};
		for (uint32_t index = 0; index < cameraCount; ++index) {
			const uint32_t slot = Prepared.SceneCount + index;
			if (slot >= mask->Marks.size() || index >= State->DrawOrder.size()) break;
			const uint32_t row = State->DrawOrder[index];
			if (row >= State->SceneInstances.size()) continue;
			const scene::DrawInstance &instance = State->SceneInstances[row];
			const core::Name world = instance.SourceWorld.IsValid() ? instance.SourceWorld : viewWorld;
			const gui::HighlightSource *found = find(world, instance.Source);
			if (found == nullptr && world == viewWorld) found = find(core::Name{}, instance.Source);
			if (found == nullptr || found->Highlight >= styleCount) continue;
			mask->Marks[slot] = static_cast<uint8_t>(found->Highlight + 1);
			rowsPerStyle[found->Highlight]++;
		}
		if (std::all_of(rowsPerStyle.begin(), rowsPerStyle.end(), [](uint32_t rows) { return rows == 0; }))
			return true;

		InvalidateBackgroundTexture(target.Texture, context.Kind);
		EnterNamedPass(context.Name);
		MaskedPicture picture = MaskedView(depth);
		picture.Whole = true;
		SDL_GPURenderPass *pass = BeginInstanceMask(*mask, picture);
		if (pass == nullptr) return false;
		for (const gui::HighlightDepthMode mode :
			 {gui::HighlightDepthMode::Occluded, gui::HighlightDepthMode::AlwaysOnTop})
			for (size_t style = 0; style < styleCount; ++style)
				if (rowsPerStyle[style] != 0 && view.Highlights[style].DepthMode == mode)
					DrawInstanceMask(
						pass,
						*mask,
						picture,
						mode == gui::HighlightDepthMode::Occluded,
						static_cast<uint8_t>(style + 1)
					);
		SDL_EndGPURenderPass(pass);

		const bool linear = WritesLight(context.Writes, target);
		HighlightUniforms uniforms;
		for (size_t style = 0; style < styleCount; ++style) {
			const gui::HighlightStyle &row = view.Highlights[style];
			uniforms.Fill[style] = StyleColour(row.FillColor, row.FillOpacity, linear);
			uniforms.Outline[style] = StyleColour(row.OutlineColor, row.OutlineOpacity, linear);
		}
		uniforms.Params = {
			OutlineRadius(Prepared.SceneHeight),
			static_cast<float>(Prepared.SceneWidth),
			static_cast<float>(Prepared.SceneHeight),
			0.0f
		};
		SDL_GPUColorTargetInfo colour{};
		colour.texture = target.Texture;
		colour.load_op = SDL_GPU_LOADOP_LOAD;
		colour.store_op = SDL_GPU_STOREOP_STORE;
		pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
		if (pass == nullptr) return false;
		const SDL_GPUViewport viewport{
			0.0f,
			0.0f,
			static_cast<float>(Prepared.SceneWidth),
			static_cast<float>(Prepared.SceneHeight),
			0.0f,
			1.0f
		};
		const SDL_Rect scissor{
			0, 0, static_cast<int>(Prepared.SceneWidth), static_cast<int>(Prepared.SceneHeight)
		};
		SDL_SetGPUViewport(pass, &viewport);
		SDL_SetGPUScissor(pass, &scissor);
		State->Graphics.Bind(pass, resources.Composite, PackTargetFormats(target.Format));
		const SDL_GPUTextureSamplerBinding binding{
			mask->Image, State->OverlaySampler != nullptr ? State->OverlaySampler : Live.Sampler
		};
		SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
		SDL_PushGPUFragmentUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
		SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
		SDL_EndGPURenderPass(pass);
		Result.DrawCalls += 1;
		Count(RenderCounter::HighlightsStyles, styleCount);
		return true;
	}
}
