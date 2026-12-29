#pragma once

// The upscaling choices as Studio draws them: in the settings of a Play client, in the
// preferences for edit viewports and on Lighting's own properties.
//
// @tier client

#include <engine/scene/environment/UpscaleOptions.hpp>

#include <client/UpscaleChoices.hpp>
#include <cstdint>
#include <span>

namespace studio {

	// Every upscaling setting. One this machine cannot run is greyed, with why as its hint, and
	// the sizes wait for an upscaler.
	//
	// @param options  Changed in place.
	// @param choices  What `client::UpscalerChoicesOf` said.
	// @param view     The pixels of the view the sizes are about, or zeroes when none is known.
	// @param decider  Who decides while the upscaler is `Default`, as in `the game`.
	// @return Whether anything was changed.
	bool DrawUpscaleSettings(
		engine::scene::UpscaleOptions &options,
		std::span<const client::UpscalerChoice> choices,
		client::PixelSize view,
		const char *decider
	);

	// The sizes an upscaler takes, with `auto` first, which is 0.
	//
	// @param upscaler `Default` lists every size there is, since it is not known yet which one draws.
	bool DrawRenderScale(
		const char *label,
		float &scale,
		engine::scene::Upscaler upscaler,
		int32_t targetLines,
		client::PixelSize view
	);

	// The targets, with the window first, which is 0.
	bool DrawUpscaleTarget(const char *label, int32_t &lines, client::PixelSize view);
}
