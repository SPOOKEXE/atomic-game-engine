#include <engine/render/presentation/UpscaledFrame.hpp>

#include <format>

namespace engine::render {
	namespace {
		scene::Upscaler NextBest(scene::Upscaler upscaler) {
			switch (upscaler) {
			case scene::Upscaler::DLSS:
				return scene::Upscaler::FSR2;
			case scene::Upscaler::FSR1:
			case scene::Upscaler::FSR2:
			case scene::Upscaler::Neural:
				return scene::Upscaler::Temporal;
			case scene::Upscaler::Default:
			case scene::Upscaler::None:
			case scene::Upscaler::Temporal:
				break;
			}
			return scene::Upscaler::None;
		}
	}

	UpscaleMethod MethodOf(scene::Upscaler upscaler) {
		switch (upscaler) {
		case scene::Upscaler::Default:
		case scene::Upscaler::None:
			return UpscaleMethod::None;
		case scene::Upscaler::Temporal:
			return UpscaleMethod::Temporal;
		case scene::Upscaler::FSR1:
			return UpscaleMethod::Fsr1;
		case scene::Upscaler::FSR2:
			return UpscaleMethod::Fsr2;
		case scene::Upscaler::Neural:
			return UpscaleMethod::Neural;
		case scene::Upscaler::DLSS:
			return UpscaleMethod::Dlss;
		}
		return UpscaleMethod::None;
	}

	UpscaleAnswer UpscaleHere(const Renderer &renderer, const scene::UpscaleOptions &wanted) {
		UpscaleAnswer answer{scene::ClampedUpscaleOptions(wanted), {}};
		// The drawn size the asker had in mind outlives the change of upscaler.
		if (answer.Options.Method != scene::Upscaler::Default)
			answer.Options.RenderScale =
				scene::FittedRenderScale(answer.Options.Method, answer.Options.RenderScale);
		while (answer.Options.Method > scene::Upscaler::None) {
			const auto capability = UpscalerCapabilityOf(renderer, MethodOf(answer.Options.Method));
			if (capability.Available) break;
			const scene::Upscaler next = NextBest(answer.Options.Method);
			if (answer.Reason.empty())
				answer.Reason =
					std::format("no {}: {}", scene::NameOf(answer.Options.Method), capability.Reason);
			answer.Options.Method = next;
		}
		answer.Options = scene::FittedUpscaleOptions(answer.Options);
		return answer;
	}
}
