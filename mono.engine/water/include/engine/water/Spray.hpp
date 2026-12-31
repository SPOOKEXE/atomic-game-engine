#pragma once

// Where water throws spray: at the feet of falls, and where waves run into steep rock.
//
// Only a machine that draws makes a `SprayCollector`. Nothing here is saved or sent, and
// nothing here knows what a particle is.
//
// @tier L9 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/water/WaterField.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::water {
	// The most sources there are at a time, falls and strikes together.
	inline constexpr size_t MAX_SPRAY_SOURCES = 48;
	// Metres from an eye past which there are none. The foam is all one sees there.
	inline constexpr float SPRAY_REACH = 150.0f;
	// Metres of a rock face that throw spray as one.
	inline constexpr float STRIKE_SPACING = 3.0f;

	// A piece of steep shore that waves run into.
	struct StrikePoint {
		// On the line of the still water, in metres from the low corner of the map.
		//@{
		float X = 0.0f;
		float Z = 0.0f;
		//@}
		// Unit, from the rock out over the water.
		//@{
		float OutX = 1.0f;
		float OutZ = 0.0f;
		//@}
	};

	// Rows of blocks `FindStrikePoints` looks through for a whole map. A block is
	// `STRIKE_SPACING` wide and gives one point at most.
	[[nodiscard]] int32_t StrikeRows(const ShoreMap &map);

	// Appends the strike points of some rows of blocks. How the rows are cut up changes
	// nothing in what is found.
	void FindStrikePoints(const ShoreMap &map, int32_t first, int32_t rows, std::vector<StrikePoint> &found);

	// How strong the spray of a fall is, 0 to 1.
	//
	// @param watts The power the water brings down for each metre of the fall's width.
	[[nodiscard]] float FallSpray(float watts);

	enum class SprayKind : uint8_t {
		// Throws all the time.
		Fall,
		// Throws once for each wave, see `SpraySource::Struck`.
		Strike
	};

	// A place that throws spray while it is in sight.
	struct SpraySource {
		// The same for one place from step to step.
		uint64_t Id = 0;
		SprayKind Kind = SprayKind::Fall;
		ecs::Entity Body;
		// The middle of it, on the water, in the world.
		core::Vector3 Place;
		// Unit, level, the way the spray is thrown: down the river, or from a rock out over
		// the sea.
		core::Vector3 Out;
		// Metres it goes on for to each side, across `Out`.
		float HalfWidth = 0.0f;
		// Metres the water fell. Zero for a strike.
		float Height = 0.0f;
		// 0 to 1 before `WaterAppearance::Spray`, and up to 2 after it.
		float Strength = 0.0f;
		// How much of it is shown, 0 to 1. It fades in when it is taken into the sources and
		// out before it leaves them.
		float Shown = 0.0f;
		// Strength of the wave that struck in the last step, else 0.
		float Struck = 0.0f;
		// Metres a second the water rose at the rock as that wave came in. A higher wave throws
		// its spray higher.
		float Rise = 0.0f;
	};

	// Who looks.
	struct SprayEye {
		core::Vector3 Place;
		// Unit, the way it looks, and the cosine of half the angle it sees, corners included.
		//@{
		core::Vector3 Ahead{0.0f, 0.0f, -1.0f};
		float CosHalf = 0.0f;
		//@}
	};

	// Picks the sources that some eyes see, step by step. One for each world that is drawn.
	class SprayCollector {
	  public:
		SprayCollector();
		~SprayCollector();
		SprayCollector(const SprayCollector &) = delete;
		SprayCollector &operator=(const SprayCollector &) = delete;

		// @param store   Has the `WaterAppearance` of each body of `field`.
		// @param seconds Since the last step. While it is zero no wave strikes.
		void
		Step(const ecs::Store &store, const WaterField &field, std::span<const SprayEye> eyes, float seconds);

		// `MAX_SPRAY_SOURCES` at most.
		[[nodiscard]] std::span<const SpraySource> Sources() const;

		// Places looked at in the last step: falls near an eye and waves asked for. Zero
		// where no water could spray.
		[[nodiscard]] size_t Asked() const;

	  private:
		struct State;
		std::unique_ptr<State> Held;
	};
}
