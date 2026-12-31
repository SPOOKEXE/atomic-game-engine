#pragma once

// The seas and lakes of a world's round bodies on the device, see `engine/water/RoundWater.hpp`.
//
// Such water is told as flat water has it, by metres over X and Z: how far along the ground a place
// is from an anchor near the eye. The anchor stands still while the eye is near it and then rolls
// after it, so that ripples and foam, which are patterns over X and Z, stay where they are. The rows
// of a view are turned into the frame of the anchor, and `water-round.glsl` does the rest.
//
// @tier L12 · client

#include "../sky/AirModel.hpp"
#include "../weather/WeatherShadows.hpp"
#include "WaterGpu.hpp"

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/water/RoundLakes.hpp>
#include <engine/water/RoundWater.hpp>

#include <glm/glm.hpp>

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace engine::render {
	// `WaterRoundRows` in `water-round-rows.glsl`.
	struct RoundWaterRows {
		WaterWaveRows Waves{};
		glm::vec4 Ball{};
		glm::vec4 Eye{};
		glm::vec4 Reach{};
		glm::vec4 LakeX{};
		glm::vec4 LakeZ{};
		glm::vec4 Window{};
		glm::vec4 Wind{};
		//@{
		glm::vec4 Direct{};
		glm::vec4 Ambient{};
		glm::vec4 Outdoor{};
		//@}
		PlaceRows Place;
		// Of `WeatherShadowLightingUniforms`, turned.
		//@{
		std::array<glm::vec4, 4> CloudRegions{};
		glm::vec4 CloudControls{};
		glm::vec4 CloudRight{};
		glm::vec4 CloudOver{};
		glm::vec4 CloudMiddle{};
		//@}
	};

	// A frame on the zero height of a ball, straight up along its Y, and where it lies in the
	// pattern that ripples and foam make over X and Z.
	struct RoundAnchor {
		glm::dvec3 AxisX{1.0, 0.0, 0.0}, Up{0.0, 1.0, 0.0}, AxisZ{0.0, 0.0, 1.0};
		glm::dvec2 Pattern{0.0};

		// The anchor for an eye straight over `up`: this one while it is near by, else one that
		// was carried there along the ground, without a turn about the way up.
		[[nodiscard]] RoundAnchor For(const glm::dvec3 &up, double radius) const;
		// Metres along the ground to a place, over X and Z.
		[[nodiscard]] glm::dvec2 To(const glm::dvec3 &up, double radius) const;
	};

	// The axes of `anchor` after it was carried along the ground to `up`, without a turn about the way up.
	// Its pattern stays.
	void CarrySeaAnchor(RoundAnchor &anchor, const glm::dvec3 &up);

	// How the water of some body looks, packed.
	struct RoundLook {
		WaterBodyRow Row;
		core::Name Net;
		// Over X and Z of the ball's own axes, in metres a second.
		glm::vec2 Wind{0.0f};
	};

	// The round water of one world, as the last `SyncWater` found it.
	struct RoundSeas {
		std::shared_ptr<const water::RoundWater> Water;
		// In the order of `RoundWater::Dresses`.
		std::vector<RoundLook> Looks;
		// One for each of `RoundWater::Balls`. Any view may roll it on.
		std::vector<RoundAnchor> Anchors;
		// How wide a cell of the ground may be for each metre it is from the eye.
		float GroundCell = 0.0f;
	};

	// The round water of a world for its next picture, or null without any. What `held` has of the
	// anchors stays.
	std::shared_ptr<RoundSeas> SyncRoundSeas(
		const std::shared_ptr<RoundSeas> &held,
		const std::shared_ptr<const water::RoundWater> &water,
		ecs::Store &store,
		double seconds
	);
	// Whether both show the same at one moment of the water clock. Either may be null.
	bool SameRoundSeas(const RoundSeas *a, const RoundSeas *b);

	// What one view draws the water of the ball under its eye with.
	struct RoundSeaView {
		size_t Ball = 0;
		// From the frame of the anchor to the world.
		glm::dmat4 ToWorld{1.0};
		// What `View` was made of, there.
		glm::mat4 Matrix{1.0f};
		WaterViewRow View;
		// All but the waves and what is a surface's own.
		RoundWaterRows Rows;
		// The eye over the ball: from the anchor along the ground, and metres over the zero height.
		//@{
		glm::dvec2 Eye{0.0};
		glm::dvec3 Up{0.0, 1.0, 0.0};
		double Altitude = 0.0;
		//@}
	};

	// Of the picture of a view, how far each texel lies over a level a little under the sea of a ball,
	// for `water-solids.comp`. Nothing that lies lower is mirrored by the sea or stands before what is.
	struct SeabedRows {
		// From the eye to the upper left corner of the picture a metre along the view, and from
		// there over its whole width and height. `Corner.w` is how far the eye is from the middle of
		// the ball, 0 for a view whose picture has no such ground.
		glm::vec4 Corner{0.0f}, Across{0.0f}, Down{0.0f};
		// The way up at the eye, and how far it is over the level.
		glm::vec4 Eye{0.0f};
	};
	// @param seas Null where the world has no round water.
	// @param viewProjection What `view` was made of.
	SeabedRows SeabedRowsOf(const RoundSeas *seas, const WaterViewRow &view, const glm::mat4 &viewProjection);

	// One surface to draw: what `DrawSurfaces` pushes for flat water.
	struct RoundSurface {
		WaterBodyRow Row;
		RoundWaterRows Rows;
		core::Name Net;
		// In `WATER_GRID_SIDES`.
		size_t Grid = 0;
		// Which of the lakes it is, or `NO_LAKE` for the sea.
		uint32_t Lake = NO_LAKE;
		static constexpr uint32_t NO_LAKE = UINT32_MAX;
		// Of a lake, from `LakeMasks`.
		SDL_GPUTexture *Mask = nullptr;
	};

	// The frame and the rows of a view of `seas`, or none without a ball.
	//
	// @param view As flat water has it, in the world.
	// @param viewProjection What `view` was made of.
	std::optional<RoundSeaView> RoundSeaViewOf(
		RoundSeas &seas,
		const WaterViewRow &view,
		const glm::mat4 &viewProjection,
		const core::Vector3 &eye,
		const PlaceRows &place
	);

	// Lets the clouds of a planet shade the water of `view`, whose map takes the place of the one that
	// clear things tint the sun with. Others than a planet's change nothing.
	//
	// @return Whether it did.
	bool ShadeRoundSea(RoundSeaView &view, const WeatherShadowLightingUniforms &clouds);

	// The water that a lens is in or just over, as flat water in a frame that is level there. What
	// lies between the eye and what it sees under water is that near.
	struct RoundLens {
		WaterViewRow View;
		WaterBodyRow Row;
		WaterWaveRows Waves{};
		core::Name Net;
		// The surface without its waves, over Y of the frame.
		float RestHeight = 0.0f;
	};
	// @param reach Metres over the water that the lens may be.
	std::optional<RoundLens> RoundLensOf(
		const RoundSeas &seas,
		const WaterViewRow &view,
		const glm::mat4 &viewProjection,
		const core::Vector3 &eye,
		float reach
	);

	// Gives a look the colour of a river that carries so much earth, `water::RiverSiltOf`, as
	// `water-round.glsl` does for what is seen through its surface.
	void AddSilt(WaterBodyRow &row, float silt);
	// The same for an eye `down` metres under that surface, which sees no further than one over it does. It
	// gets darker on the way down. `shown` is 1 in a river and 0 where it has gone over into a lake or a sea.
	void AddSiltWithin(WaterBodyRow &row, float silt, float shown, float down);

	// `wakes` in the frame of a view, whose places are of the world.
	WaterWakes
	RoundWakesOf(const RoundSeas &seas, const RoundSeaView &view, const WaterWakes &wakes, uint32_t count);

	// The same for an anchor of one's own.
	WaterWakes WakesFrom(
		const water::RoundWater::Ball &ball,
		const RoundAnchor &anchor,
		const WaterWakes &wakes,
		uint32_t count
	);

	// `RoundWaterRows::Wind` over water that wears `dress`.
	glm::vec4 RoundWindOf(const RoundSeas &seas, const RoundSeaView &view, size_t dress);

	// The sea of the ball, or none where it has none.
	std::optional<RoundSurface> RoundSeaOf(const RoundSeas &seas, const RoundSeaView &view);

	// Lakes one view draws, the largest on its picture.
	inline constexpr size_t MOST_ROUND_LAKES = 96;
	// Which lakes the view sees, the largest on its picture first.
	std::vector<RoundSurface>
	RoundLakesOf(const RoundSeas &seas, const RoundSeaView &view, std::span<const water::RoundLake> lakes);
}
