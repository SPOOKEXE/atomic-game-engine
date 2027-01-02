#pragma once

// The frames a world can be drawn with, as one set: `Enum.RenderingProfile` in a
// script, a dropdown in Studio and `RenderingProfile` here.
//
// The engine's own frames are the C++ enum. A game may bring frames of its own, so
// the set stays open and what a world stores is the member's name. `graph` holds the
// frames themselves.
//
// @tier L4 · shared

#include <engine/core/Name.hpp>

#include <cstdint>
#include <string_view>

namespace engine::world {

	// The frames the engine ships, and none.
	//
	// @since v0.28
	enum class RenderingProfile : uint8_t {
		// No choice: `Lighting` leaves the world its own setting. Stored as an empty name.
		WorldSetting,
		Default2D,
		DefaultOrthographic,
		DefaultPBR,
		DefaultPseudo3D,
		PathTraced,
		RasterUpscaled,
		RayTracedPerformance,
		RayTracedQuality,

		// How many there are. Keep last.
		Count
	};

	// What the set is called.
	core::Name RenderingProfileEnum();

	// What a frame is called, wherever a name is stored. Empty for `WorldSetting`.
	core::Name FrameName(RenderingProfile profile);

	// The member that stands for a stored name, and the name a member is stored as.
	// They differ for `WorldSetting` alone.
	//@{
	core::Name MemberOfFrame(core::Name stored);
	core::Name FrameOfMember(core::Name member);
	//@}

	// The name written in a file or on a command line. The spelling the engine's frames had
	// before v0.28 ("Ray Traced Quality") reads as today's. Scripts use the enum instead.
	core::Name FrameNameInFile(std::string_view text);

	// Registers the engine's members. Idempotent.
	void RegisterRenderingProfiles();

	// Adds a game's own frame to the set, so that a script can name it.
	void OfferFrame(core::Name frame);
}
