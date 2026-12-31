#pragma once

// The channels of one river, or of a whole network of them, found through a grid.
//
// A channel is a curve through its points, cut into cross-sections a few metres
// apart. The sections are grouped into pieces. A piece knows its box from the
// points alone, so finding the pieces near a place needs no section, and a
// piece makes its sections when it is first asked for them. A network far longer
// than anyone will ever see costs its points and one box a piece.
//
// It never changes once made. Whoever holds the points makes a new one when they
// change.
//
// @tier L9 · shared

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/spatial/HashGrid.hpp>

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace engine::water {
	// Metres between cross-sections along a channel, at most, on a segment that needs
	// no more of them than `MAX_SEGMENT_STEPS`.
	inline constexpr float CHANNEL_STEP_METRES = 2.0f;
	// The same where the water falls.
	inline constexpr float FALL_STEP_METRES = 0.5f;
	inline constexpr uint32_t MAX_SEGMENT_STEPS = 512;
	// Steps from one cross-section to the next in a piece, at most.
	inline constexpr uint32_t PIECE_STEPS = 32;

	// The middle of a river's surface at one place, with its width, depth and speed.
	struct ChannelPoint {
		core::Vector3 Position;
		scene::WaterPoint Shape;
		// How much earth the water carries, 0 as clear as its `WaterAppearance` to 1 brown and opaque.
		float Silt = 0.0f;
		// How much of it is seen, 0 to 1. Less where it runs out over other water.
		float Shown = 1.0f;
	};

	// The points of one channel, from its spring to its mouth, as a run of an array. A
	// stretch comes before the one it runs `Into`.
	using scene::RiverStretch;

	// One cross-section of a river. The renderer's ribbon has the same ones.
	struct ChannelSection {
		// Middle of the surface, `Level` included, from the piece's `Place`.
		core::Vector3 Centre;
		// Unit, level, from the left bank to the right.
		core::Vector3 Right;
		// Unit, the way the water runs, falling with the channel.
		core::Vector3 Along;
		float HalfWidth = 0.0f;
		float Depth = 0.0f;
		// Metres per second along `Along`, before `WaterBody::Flow`.
		float Speed = 0.0f;
		// White water, 0 calm to 1 a waterfall, from how steep and fast it is.
		float Rapids = 0.0f;
		// Metres along the stretch from its first point, down its falls too, or by the `ways` of the
		// channels.
		float Way = 0.0f;
		// Metres below the lip of the fall it is part of. The height of that fall a little
		// way below it, then 0 again.
		float Fallen = 0.0f;
		// What tells that fall from all others, 0 to 1, as far as `Fallen` goes on. Falls with one
		// pattern would run in step. It goes by the place of the lip, or by its `Way` where the
		// channels were given `ways`.
		float Luck = 0.0f;
		// The white that rapids and falls upstream have left on the water, 0 to 1. It
		// dies out on the way down.
		float Foam = 0.0f;
		// Metres the middle of the surface stands below `Centre`, where water speeds up
		// toward an edge and thins. Less toward the banks, as the depth is.
		float Dip = 0.0f;
		// Of `ChannelPoint`.
		//@{
		float Silt = 0.0f;
		float Shown = 1.0f;
		//@}

		// The same `side` metres from the middle, at most `HalfWidth`.
		[[nodiscard]] static float DipAt(float dip, float side, float halfWidth) {
			const float share = halfWidth > 0.0f ? side / halfWidth : 0.0f;
			return dip * (1.0f - share * share);
		}
	};

	// Some of a stretch's cross-sections. The last one is the first of the next piece.
	struct RiverPiece {
		uint32_t Stretch = 0;
		// Which section of the stretch is its first, and how many follow that one.
		//@{
		uint32_t From = 0;
		uint32_t Steps = 0;
		//@}
		// Everything between the banks, from the bed to the surface at rest.
		core::AABB Bounds;
		// What its sections are measured from, in whole metres, so that they keep
		// their digits however far off the piece is.
		core::Vector3 Place;
	};

	// The foot of a fall of a river.
	struct RiverFall {
		// The piece it is in.
		uint32_t Piece = 0;
		// The middle of the water there.
		core::Vector3 Foot;
		// Unit, level, the way the water runs on.
		core::Vector3 Along;
		// Of the water at the foot.
		float HalfWidth = 0.0f;
		// Metres from the lip down to it.
		float Height = 0.0f;
		// The power the falling water brings down for each metre of that width.
		float Watts = 0.0f;
	};

	// A river under or over one place.
	struct RiverSpot {
		float SurfaceY = 0.0f;
		float HalfWidth = 0.0f;
		float Depth = 0.0f;
		float Speed = 0.0f;
		float Rapids = 0.0f;
		// Unit, the way the water runs.
		core::Vector3 Along;
		// Metres from the middle toward the right bank.
		float Side = 0.0f;
		// Of `ChannelPoint`.
		//@{
		float Silt = 0.0f;
		float Shown = 1.0f;
		//@}
	};

	// White water, 0 calm to 1 a waterfall, where a channel falls `slope` metres a metre.
	//
	// @param speed Metres a second along the channel.
	// @param depth Metres of water in it.
	[[nodiscard]] float RapidsOf(float slope, float speed, float depth);

	// The channels of some stretches of points, cut and in their grid. See the top of the file.
	class RiverChannels {
	  public:
		// Points that are no numbers, or lie past any world, are left out, and so is a
		// stretch with fewer than two others. One that ran into what is left out, or into a
		// stretch before it, runs into nothing.
		//
		// @param level Metres every surface stands above its points.
		// @param ways  `ChannelSection::Way` at each point, growing down each stretch, for a river of
		//              which only a part is here. Empty counts from the first point of each.
		// @param own   Tells these channels from others with the same points, whose places are from
		//              another zero. For `ChannelSection::Luck` alone.
		RiverChannels(
			std::span<const ChannelPoint> points,
			std::span<const RiverStretch> stretches,
			float level,
			std::span<const float> ways = {},
			uint64_t own = 0
		);
		~RiverChannels();
		RiverChannels(const RiverChannels &) = delete;
		RiverChannels &operator=(const RiverChannels &) = delete;

		// Whether these are the channels `points` would make as one stretch.
		[[nodiscard]] bool MadeFrom(std::span<const ChannelPoint> points, float level) const;

		[[nodiscard]] std::span<const ChannelPoint> Points() const {
			return Kept;
		}
		[[nodiscard]] std::span<const RiverStretch> Stretches() const {
			return Runs;
		}
		// Stretch by stretch, each from its spring to its mouth.
		[[nodiscard]] std::span<const RiverPiece> Pieces() const {
			return Cut;
		}
		// In the order of their pieces.
		[[nodiscard]] std::span<const RiverFall> RiverFalls() const {
			return Drops;
		}
		// Everything the pieces cover.
		[[nodiscard]] const core::AABB &Bounds() const {
			return Whole;
		}
		// The deepest water at any point, in metres.
		[[nodiscard]] float Deepest() const {
			return Bed;
		}
		[[nodiscard]] float Level() const {
			return Rise;
		}

		// The cross-sections of one piece, `Steps + 1` of them. Made on the first
		// call and kept.
		//
		// @threadsafe
		[[nodiscard]] std::span<const ChannelSection> SectionsOf(size_t piece) const;

		// Unit, level, the way the water runs at one of `Points`.
		//
		// @threadsafe
		[[nodiscard]] core::Vector3 HeadingAt(uint32_t point) const;

		// The channel that covers a level place, or nothing on dry land. Of two that
		// meet, the higher surface.
		//
		// @threadsafe
		[[nodiscard]] std::optional<RiverSpot> At(float x, float z) const;

		// Whether any piece's bounds, raised by `above`, meet `box`.
		//
		// @threadsafe
		[[nodiscard]] bool Touches(const core::AABB &box, float above) const;

		// Writes the pieces whose bounds lie over the level part of `box`, in order.
		//
		// @threadsafe
		void Over(const core::AABB &box, std::vector<uint32_t> &found) const;

	  private:
		using Sections = std::vector<ChannelSection>;

		void CutStretch(uint32_t stretch, bool told);
		void FindFalls(uint32_t stretch, uint32_t firstPiece);
		core::Vector3 Heading(const RiverStretch &run, uint32_t segment) const;
		std::unique_ptr<const Sections> Make(const RiverPiece &piece) const;

		std::vector<ChannelPoint> Kept;
		std::vector<RiverStretch> Runs;
		// Beside each point, the sections of its stretch before it, and the metres.
		//@{
		std::vector<uint32_t> Before;
		std::vector<float> Ways;
		//@}
		// Whether those metres were given.
		bool Told = false;
		uint64_t Own = 0;
		std::vector<RiverPiece> Cut;
		std::vector<RiverFall> Drops;
		// One for each piece, null until it is asked for.
		std::unique_ptr<std::atomic<const Sections *>[]> Made;
		// The pieces' bounds without their heights. A piece's index is its id.
		spatial::HashGrid Near;
		core::AABB Whole;
		float Bed = 0.0f;
		float Rise = 0.0f;
	};
}
