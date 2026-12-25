// The `bloom` node: the bright parts of a picture, spread over their surroundings.

#include "BloomPlan.hpp"
#include "RendererState.hpp"
#include "capture/ViewRecording.hpp"

#include <array>
#include <cstdint>

namespace engine::render {

	float ViewRecording::BloomStrength() const {
		const bool refused = Prepared.Refuses(scene::RenderFeature::PostProcessing);
		return refused || State->BloomRadius <= 0.0f ? 0.0f : State->BloomIntensity;
	}

	bool ViewRecording::RecordNodeBloom(const graph::RunContext &context) {
		if (context.Reads.size() != 1 || context.Writes.size() != 1 || Prepared.Pbr == nullptr) return false;
		const Impl::NamedTexture source = GraphTexture(context.Reads.front(), context, false);
		const Impl::NamedTexture target = GraphTexture(context.Writes.front(), context, true);
		if (!source.IsValid() || !target.IsValid() || !HoldsLight(source.Format) ||
			!HoldsLight(target.Format) || source.Width != target.Width || source.Height != target.Height)
			return false;

		if (BloomStrength() <= 0.0f) return ClearImage(context.Name, target, SDL_FColor{});
		if (!State->EnsureFullscreen(State->BloomPipeline, "bloom.frag", 1, 1, std::array{target.Format}))
			return false;
		auto &images = Prepared.Pbr->BloomImages;
		for (Impl::NamedTexture &image : images)
			if (!State->EnsureNodeImage(image, (target.Width + 1) / 2, (target.Height + 1) / 2)) return false;

		// The shader's steps, in its order.
		enum class Step { Gather, Halve, Across, Down, Enlarge };
		struct StepUniforms {
			glm::vec4 Settings{};
			glm::vec4 Source{};
		};
		const BloomPlan plan = PlanBloom(State->BloomRadius, target.Width, target.Height);
		EnterNamedPass(context.Name);

		// The part of an image that holds the picture as it is now.
		Impl::NamedTexture held = source;
		uint32_t width = source.Width, height = source.Height;
		// Not cycled: a step's image is read by the next one alone.
		const auto draw = [&](Step step, const Impl::NamedTexture &into, uint32_t wide, uint32_t high) {
			SDL_GPUColorTargetInfo colour{};
			colour.texture = into.Texture;
			colour.load_op = SDL_GPU_LOADOP_DONT_CARE;
			colour.store_op = SDL_GPU_STOREOP_STORE;
			colour.cycle = step == Step::Enlarge;
			SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(Live.Command, &colour, 1, nullptr);
			if (pass == nullptr) return false;
			State->Graphics.Bind(pass, State->BloomPipeline, PackTargetFormats(into.Format));
			const SDL_GPUTextureSamplerBinding binding{held.Texture, Live.Sampler};
			SDL_BindGPUFragmentSamplers(pass, 0, &binding, 1);
			const StepUniforms uniforms{
				.Settings = {float(step), State->BloomThreshold, plan.Deviation, float(1u << plan.Halvings)},
				.Source = {float(width), float(height), 1.0f / float(held.Width), 1.0f / float(held.Height)},
			};
			SDL_PushGPUFragmentUniformData(Live.Command, 0, &uniforms, sizeof(uniforms));
			const SDL_GPUViewport viewport{0, 0, float(wide), float(high), 0, 1};
			const SDL_Rect scissor{0, 0, int(wide), int(high)};
			SDL_SetGPUViewport(pass, &viewport);
			SDL_SetGPUScissor(pass, &scissor);
			SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
			SDL_EndGPURenderPass(pass);
			++Result.DrawCalls;
			held = into;
			width = wide;
			height = high;
			return true;
		};

		// The two images take turns, each step in the corner of the one not read.
		size_t next = 0;
		const auto step = [&](Step kind, uint32_t wide, uint32_t high) {
			const bool drawn = draw(kind, images[next], wide, high);
			next ^= 1;
			return drawn;
		};
		for (uint32_t halving = 0; halving < plan.Halvings; ++halving)
			if (!step(halving == 0 ? Step::Gather : Step::Halve, (width + 1) / 2, (height + 1) / 2))
				return false;
		return step(Step::Across, width, height) && step(Step::Down, width, height) &&
			   draw(Step::Enlarge, target, target.Width, target.Height);
	}
}
