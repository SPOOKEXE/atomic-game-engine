#pragma once

// The upscaling settings of the Lighting service, and what every settings screen needs to
// offer them: the upscalers, the sizes each one takes and how both are written. A server holds
// them like any other setting, and `render::UpscaledDocument` turns them into a frame.
//
// @tier L7 · shared

#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace engine::scene {
	// What builds a picture drawn small up to its target. Saved as a number, so append.
	//
	// @since v0.28
	enum class Upscaler : uint8_t {
		// Whatever comes next decides: a player leaves it to the game, and a game to its frame.
		Default,
		// Every pixel of the target is drawn.
		None,
		Temporal,
		FSR1,
		FSR2,
		// The engine's own network, on any card.
		Neural,
		// NVIDIA's network, on their cards.
		DLSS,
	};

	// Every upscaler, in the order a menu lists them.
	std::span<const Upscaler> Upscalers();

	// The name of an upscaler as `Enum.Upscaler` spells it.
	std::string_view NameOf(Upscaler upscaler);

	// The upscaler of this name, in any case, or nothing.
	std::optional<Upscaler> UpscalerNamed(std::string_view name);

	// The parts of each side of the target an upscaler can start from, the largest first. They
	// are what a menu offers. `Default` has none, since it is not known yet which one draws.
	std::span<const float> RenderScalesOf(Upscaler upscaler);

	// The size of `RenderScalesOf` nearest to this one, and the usual one of an upscaler for 0.
	// 1 for `Default` and `None`.
	float FittedRenderScale(Upscaler upscaler, float scale);

	// The lines a picture may be built up to, 0 first, which is the window's own.
	std::span<const int32_t> UpscaleTargets();

	// How this machine, or this game, wants the picture upscaled. On the Lighting service, for
	// `AmbientOcclusionSettings`' reasons. One without it leaves the frame as its author made it.
	//
	// @since v0.28
	struct UpscaleOptions {
		// The part of each side of the target that is drawn, 0.25 to 1, or 0 for the usual one.
		float RenderScale = 0.0f;
		// How much the picture is sharpened after, 0 to 1.
		float Sharpness = 0.2f;
		// The lines the picture is built up to before it is fitted to the window, or 0 for the
		// window's own. The width follows the window's shape.
		int32_t TargetLines = 0;
		// `Default` leaves everything here to whatever comes next.
		Upscaler Method = Upscaler::Default;

		// Reserved padding; keep these bytes zero.
		uint8_t Reserved[3] = {};

		bool operator==(const UpscaleOptions &) const = default;
	};

	// Resource: the options a script on a joined machine set for that machine alone, before the
	// ones the server sends. Never saved or sent.
	//
	// @since v0.28
	struct LocalUpscaleOptions {
		UpscaleOptions Options;
	};

	// Options with every number in the range its property documents.
	UpscaleOptions ClampedUpscaleOptions(UpscaleOptions options);

	// Clamped options at a size their upscaler has.
	UpscaleOptions FittedUpscaleOptions(UpscaleOptions options);

	// The options of a world on this machine, clamped, or nothing while the frame decides.
	//
	// @param store The world.
	std::optional<UpscaleOptions> UpscaleOptionsOf(const ecs::Store &store);

	// What settings, command lines and menus write.
	//@{
	// A drawn size: `auto`, a percentage as `67%`, or a part as `0.67`. Nothing when it is none
	// of them or outside 25 % to 100 %.
	std::optional<float> ParseRenderScale(std::string_view text);
	// `auto` or a percentage, which `ParseRenderScale` reads back.
	std::string RenderScaleText(float scale);
	// A target: `window` or 0, or one of `UpscaleTargets` as `1440` or `1440p`.
	std::optional<int32_t> ParseUpscaleTarget(std::string_view text);
	// `window` or `1440p`.
	std::string UpscaleTargetText(int32_t lines);

	// Options as somebody typed them, each empty when it was not said.
	struct UpscaleWords {
		std::string Upscaler = {};
		std::string RenderScale = {};
		std::string Target = {};
		std::string Sharpness = {};
	};

	// Sets what the words say and leaves the rest of the options as it was.
	//
	// @return What was wrong with the words that were not taken, with the ones there are, or
	//         empty.
	std::string ApplyUpscaleWords(UpscaleOptions &options, const UpscaleWords &words);
	//@}

	// Registered with the scene's own components and classes.
	//@{
	void RegisterUpscaleOptionsComponent();
	void RegisterUpscaleLightingProperties(ecs::ClassId lighting);
	//@}
}
