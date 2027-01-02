#pragma once

// Colour of ground cover, mixed the way an eye sees it.
//
// Mixes happen in Oklab, where halfway between two colours looks halfway. Mixing
// straw and lush green in linear light passes through a muddy brown; in Oklab it
// passes through the yellow greens a drying meadow has.
//
// Only looks read these: cube roots may differ in the last bit between C
// libraries, so no placement decision may depend on a mixed colour.
//
// @tier L8 · shared

#include <engine/core/types/Color3.hpp>
#include <engine/vegetation/Climate.hpp>

namespace engine::vegetation {

	// The sRGB channels a colour picker or a picture shows for a linear colour, and
	// back. Channels are held to 0 to 1.
	//
	// @threadsafe
	//@{
	core::Color3 EncodedColour(const core::Color3 &linear);
	core::Color3 DecodedColour(const core::Color3 &encoded);
	//@}

	// `from` moved toward `to` by `amount`, 0 to 1, through Oklab. Takes and
	// returns linear colours, and stays inside the sRGB gamut.
	//
	// @threadsafe
	core::Color3 MixPerceptual(const core::Color3 &from, const core::Color3 &to, float amount);

	// What ground cover looks like at the corners of the climate.
	struct GroundPalette {
		core::Color3 Lush = core::Color3::FromRGB(92, 132, 50);
		core::Color3 Dry = core::Color3::FromRGB(176, 158, 88);
		core::Color3 Moss = core::Color3::FromRGB(104, 124, 38);
		core::Color3 Cold = core::Color3::FromRGB(128, 132, 98);

		bool operator==(const GroundPalette &) const = default;
	};

	// The colour ground cover has at one place: lush where it is wet and mild, dry
	// where it is hot or parched, mossy in the damp shade and pale in the cold,
	// with noise so a uniform field is not one colour. Continuous over space.
	//
	// @param light How much sky reaches the ground, 0 to 1.
	// @threadsafe
	core::Color3 GroundColour(
		const GroundPalette &palette,
		const ClimateSample &climate,
		float light,
		const world::WorldPoint &place,
		uint64_t seed
	);
	// The same where the caller has its own noise.
	//
	// @param vary How far the place leans to the wet and warm side, about -0.3 to 0.3.
	// @threadsafe
	core::Color3
	GroundColour(const GroundPalette &palette, const ClimateSample &climate, float light, float vary);
}
