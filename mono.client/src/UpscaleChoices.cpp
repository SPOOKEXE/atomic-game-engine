#include <engine/render/presentation/UpscaledFrame.hpp>
#include <engine/render/upscale/Upscaler.hpp>

#include <algorithm>
#include <client/UpscaleChoices.hpp>
#include <cmath>
#include <format>

namespace client {
	using engine::scene::Upscaler;

	namespace {
		uint32_t Scaled(double length) {
			return static_cast<uint32_t>(std::max<long>(1, std::lround(length)));
		}
	}

	std::vector<UpscalerChoice> UpscalerChoicesOf(const engine::render::Renderer &renderer) {
		std::vector<UpscalerChoice> choices;
		for (const Upscaler upscaler : engine::scene::Upscalers()) {
			choices.push_back({upscaler, {}});
			// These two take nothing from a card.
			if (upscaler <= Upscaler::None) continue;
			const auto can =
				engine::render::UpscalerCapabilityOf(renderer, engine::render::MethodOf(upscaler));
			if (!can.Available) choices.back().Refusal = can.Reason;
		}
		return choices;
	}

	Upscaler NextUpscaler(Upscaler from, std::span<const UpscalerChoice> choices) {
		if (choices.empty()) return from;
		const auto held = std::ranges::find(choices, from, &UpscalerChoice::Method);
		const size_t start = held == choices.end() ? choices.size() - 1 : size_t(held - choices.begin());
		for (size_t step = 1; step <= choices.size(); step++) {
			const UpscalerChoice &next = choices[(start + step) % choices.size()];
			if (next.Refusal.empty()) return next.Method;
		}
		return from;
	}

	float NextRenderScale(const engine::scene::UpscaleOptions &options) {
		const std::span<const float> sizes = engine::scene::RenderScalesOf(options.Method);
		if (sizes.empty()) return options.RenderScale;
		const float held = engine::scene::FittedRenderScale(options.Method, options.RenderScale);
		const auto at = std::ranges::find(sizes, held);
		return at == sizes.end() || at + 1 == sizes.end() ? sizes.front() : *(at + 1);
	}

	int32_t NextUpscaleTarget(int32_t lines) {
		const std::span<const int32_t> targets = engine::scene::UpscaleTargets();
		const auto at = std::ranges::find(targets, lines);
		return at == targets.end() || at + 1 == targets.end() ? targets.front() : *(at + 1);
	}

	PixelSize UpscaleTargetSize(int32_t lines, PixelSize window) {
		if (lines <= 0 || window.Height == 0) return window;
		return {Scaled(double(window.Width) * lines / window.Height), static_cast<uint32_t>(lines)};
	}

	PixelSize RenderSize(Upscaler upscaler, float scale, int32_t lines, PixelSize window) {
		if (window.Width == 0 || window.Height == 0) return {};
		const PixelSize target = UpscaleTargetSize(lines, window);
		const double part = engine::scene::FittedRenderScale(upscaler, scale);
		return {Scaled(target.Width * part), Scaled(target.Height * part)};
	}

	std::string RenderSizeText(Upscaler upscaler, float scale, int32_t lines, PixelSize window) {
		const std::string percent =
			engine::scene::RenderScaleText(engine::scene::FittedRenderScale(upscaler, scale));
		const PixelSize drawn = RenderSize(upscaler, scale, lines, window);
		if (drawn == PixelSize{}) return percent;
		return std::format("{} x {} ({})", drawn.Width, drawn.Height, percent);
	}

	std::string TargetSizeText(int32_t lines, PixelSize window) {
		if (window.Width == 0 || window.Height == 0) return engine::scene::UpscaleTargetText(lines);
		const PixelSize target = UpscaleTargetSize(lines, window);
		return std::format("{}{} x {}", lines <= 0 ? "window " : "", target.Width, target.Height);
	}
}
