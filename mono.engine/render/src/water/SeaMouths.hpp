#pragma once

// The mouths of rivers in the seas and lakes that a view draws, see `engine/water/RoundMouths.hpp`: the
// rows that `water-mouth.glsl` reads, and which of a planet's thousands go into them.
//
// @tier L12 · client

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace engine::core {
	struct Vector3;
}
namespace engine::water {
	struct RiverSpot;
}

namespace engine::render {
	struct RoundLens;
	struct RoundSeas;
	struct RoundSeaView;
	struct RoundSurface;
	struct RoundWaterRows;
	struct WaterBodyRow;

	// Mouths that one surface knows of. More have no room in a block of 4 KB.
	inline constexpr size_t MOST_SEA_MOUTHS = 11;

	// `WaterMouth` of `water-round-rows.glsl`.
	struct SeaMouthRow {
		glm::vec4 Place{}, Axis{}, More{};
		std::array<glm::vec4, 8> Points{};
	};

	// The end of `WaterRoundRows` there.
	struct SeaMouthRows {
		glm::vec4 Colour{}, Absorption{}, Look{};
		std::array<SeaMouthRow, MOST_SEA_MOUTHS> Row{};
	};

	// Tells each of `surfaces` of the mouths in it, the largest on the picture. Those that would be the
	// next to go have faded, so none of them pops.
	void PutMouths(const RoundSeas &seas, const RoundSeaView &view, std::span<RoundSurface> surfaces);

	// Whether a mouth in view is still worked out, so that a picture nothing moves in is drawn again.
	bool MouthsArrive(const RoundSeas &seas);

	// Whether a river runs out of the lake at one of them.
	bool HasRiverLeaving(const SeaMouthRows &rows);

	// How much of `rows` there is to push: all but the mouths nobody put there.
	uint32_t BytesOf(const RoundWaterRows &rows);

	// Gives the water of `row` the look of a river that owns so much of it, `WaterMouthLook` of
	// `water-mouth.glsl`.
	//
	// @param river What a clear river looks like.
	// @param out   `water::MouthWater::Out`.
	void AddMouth(WaterBodyRow &row, const WaterBodyRow &river, float own, float silt, float out);

	// The same for an eye `down` metres under the surface, which sees no further than one over it does. It
	// gets darker on the way down.
	void AddMouthWithin(
		WaterBodyRow &row, const WaterBodyRow &river, float own, float silt, float out, float down
	);

	// The water round a lens that is in the sea, in a lake or in a river: its row then has the colour and
	// the earth of what is there.
	//
	// @param river   Of `RiverWindows::SpotAt`, or null.
	// @param seconds Of the clock of the water.
	void AddRivers(
		RoundLens &lens,
		const RoundSeas &seas,
		const core::Vector3 &eye,
		const water::RiverSpot *river,
		float seconds
	);
}
