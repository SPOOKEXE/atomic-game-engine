#pragma once

// The device rows of an adornment pass, packed from resolved geometry.
//
// Free of any camera and any device: `adornment.vert` turns a row into a quad
// for the view being drawn, so the rows change only when the geometry does.

#include <engine/core/types/Vector3.hpp>
#include <engine/render/interface/AdornmentGeometry.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {

	// The most rows one view draws. Past it the rest are dropped, which is a
	// partial outline rather than an unbounded upload.
	inline constexpr size_t MAX_ADORNMENT_RECORDS = 65536;

	// One line or one face, as `adornment.vert` reads it.
	struct AdornmentRecord {
		// A line's two ends in `A` and `B`, or a face's four corners.
		core::Vector3 A;
		// A line's width in studs, or `FACE`.
		float Thickness = 0.0f;
		core::Vector3 B;
		// RGBA8, red in the low byte.
		uint32_t Colour = 0;
		core::Vector3 C;
		uint32_t AlwaysOnTop = 0;
		core::Vector3 D;
		uint32_t Unused = 0;

		// The `Thickness` that marks a face.
		static constexpr float FACE = -1.0f;
	};
	static_assert(sizeof(AdornmentRecord) == 64, "std430 layout of adornment.vert's Record");

	// Packs geometry into draw order.
	//
	// What the world can hide comes first and what is `AlwaysOnTop` last, so one
	// draw puts the second over the first. Within each, faces come before lines
	// so an outline stays visible against its own fill. A fully transparent line
	// or face, and a line with no length, makes no row.
	//
	// @param lines   The resolved lines.
	// @param faces   The resolved faces.
	// @param hosted  The host's faces, which follow those.
	// @param records Replaced with the rows, at most `MAX_ADORNMENT_RECORDS`.
	// @return How many rows the cap dropped.
	size_t PackAdornments(
		std::span<const AdornmentLine> lines,
		std::span<const AdornmentFace> faces,
		std::span<const AdornmentFace> hosted,
		std::vector<AdornmentRecord> &records
	);
}
