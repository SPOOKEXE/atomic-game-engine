#pragma once

// A library of poses that can be searched for the one that best continues what
// a character is doing toward where it wants to go.
//
// Every clip is sampled at one rate. A frame's row says where the root will be
// and face at three times ahead, where the feet are, how they and the hips
// move, and which feet are planted, all in the root's own frame. Each group of
// values is divided by its spread over the whole library and multiplied by its
// weight when the row is built, so finding a frame is finding the row nearest a
// query by squared distance.
//
// **The search returns exactly what reading every row returns.** Boxes round
// each 16 and each 64 frames bound the distance from below, summed in the same
// order, and rounding never turns a smaller sum into a larger one. Equal costs
// go to the lower frame.
//
// Built once from clips and stored as bytes. The boxes are rebuilt on reading.
//
// @tier L8 · shared

#include <engine/assets/Animation.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/types/Vector3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::assets {

	// How a database is sampled and what matters in a match.
	struct PoseDatabaseSettings {
		// Frames kept for each second of clip.
		float SampleRate = 30.0f;
		// How far ahead each trajectory point looks, in seconds, rising.
		std::array<float, 3> Horizon{0.2f, 0.4f, 0.6f};

		// The joints and contact curves a row is read from.
		std::string LeftFoot = "LeftFoot";
		std::string RightFoot = "RightFoot";
		std::string Hips = "Hips";
		std::string LeftContact = "LeftFootContact";
		std::string RightContact = "RightFootContact";

		// How much each group counts, from 0 (ignored) to 100.
		float TrajectoryPositionWeight = 2.0f;
		float TrajectoryDirectionWeight = 1.5f;
		float FootPositionWeight = 0.75f;
		float FootVelocityWeight = 1.0f;
		float HipVelocityWeight = 1.0f;
		float ContactWeight = 0.35f;
		// Added, squared, to the cost of a clip that ends, so of two poses that
		// fit a steady walk alike the loop is taken and not the tail of a start.
		float EndingWeight = 0.5f;
	};

	// One clip offered to `BuildPoseDatabase`.
	struct PoseDatabaseSource {
		std::string Name;
		const AnimationData *Clip = nullptr;
		bool Looped = false;
	};

	// One clip's run of frames.
	struct PoseDatabaseClip {
		// What a player finds the clip by.
		std::string Name;
		uint32_t FirstFrame = 0;
		uint32_t FrameCount = 0;
		float Duration = 0.0f;
		bool Looped = false;

		bool operator==(const PoseDatabaseClip &) const = default;
	};

	// The frame a search chose, and what the choice cost.
	struct PoseMatch {
		static constexpr uint32_t NONE = 0xFFFFFFFFu;

		uint32_t Frame = NONE;
		// Squared weighted distance.
		float Cost = std::numeric_limits<float>::max();
		// Rows whose distance was computed.
		uint32_t Compared = 0;
	};

	// Where a character is headed, in its root's planar frame: a point and a
	// facing at each time of `PoseDatabaseSettings::Horizon`.
	struct PoseTrajectory {
		std::array<core::Vector3, 3> Position{};
		std::array<core::Vector3, 3> Facing{
			core::Vector3{0, 0, -1}, core::Vector3{0, 0, -1}, core::Vector3{0, 0, -1}
		};
	};

	// The library.
	class PoseDatabase {
	  public:
		static constexpr uint32_t MAGIC = 0x31445041; // "APD1"
		static constexpr uint16_t VERSION = 1;
		static constexpr uint32_t MAXIMUM_CLIPS = 4096;
		static constexpr uint32_t MAXIMUM_FRAMES = 1u << 20u;
		// Values that mean something in a row, and the row's stored width.
		static constexpr size_t FEATURES = 30;
		static constexpr size_t WIDTH = 32;

		using Row = std::array<float, WIDTH>;

		const PoseDatabaseSettings &Settings() const {
			return How;
		}
		std::span<const PoseDatabaseClip> Clips() const {
			return Library;
		}
		uint32_t FrameCount() const {
			return static_cast<uint32_t>(Rows.size());
		}
		const Row &FrameRow(uint32_t frame) const {
			return Rows[frame];
		}

		// Whether a search may choose a frame. The tail of a clip that does not
		// loop is not offered: there is nothing left of it to play.
		bool Searchable(uint32_t frame) const {
			return Offered[frame] != 0;
		}

		// The clip a frame belongs to, by index into `Clips`.
		uint32_t ClipOf(uint32_t frame) const;
		// A frame's time in its clip, in seconds.
		float TimeOf(uint32_t frame) const;
		// The frame nearest `time` in a clip.
		uint32_t FrameAt(uint32_t clip, float time) const;
		// The clip called `name`, or `PoseMatch::NONE`.
		uint32_t ClipNamed(std::string_view name) const;

		// The row to search for: the pose at `frame`, headed along `trajectory`.
		Row Query(uint32_t frame, const PoseTrajectory &trajectory) const;

		// The searchable frame nearest `query`, unless none costs less than
		// `best`, which is then returned. Frames from `skipFirst` up to
		// `skipLast` are passed over.
		PoseMatch
		Search(const Row &query, PoseMatch best = {}, uint32_t skipFirst = 0, uint32_t skipLast = 0) const;

		// `Search` with no boxes: every row, in order.
		PoseMatch SearchEveryRow(
			const Row &query, PoseMatch best = {}, uint32_t skipFirst = 0, uint32_t skipLast = 0
		) const;

		// Squared distance between a query and a frame's row.
		float CostOf(const Row &query, uint32_t frame) const;

		bool Write(core::ByteWriter &writer) const;
		// Refuses anything malformed and leaves `out` alone when it does.
		static bool Read(core::ByteReader &reader, PoseDatabase &out);

	  private:
		friend bool BuildPoseDatabase(
			std::span<const MeshJoint> rig,
			std::span<const PoseDatabaseSource> clips,
			const PoseDatabaseSettings &settings,
			PoseDatabase &out,
			std::string &error
		);

		// The least and greatest of each value over a run of frames.
		struct Box {
			Row Low, High;
			// Nothing in the run may be chosen.
			bool Empty = true;
		};

		void Enclose();

		PoseDatabaseSettings How;
		std::vector<PoseDatabaseClip> Library;
		// What a raw value is moved and multiplied by to become a row's value.
		Row Centre{};
		Row Scale{};
		std::vector<Row> Rows;
		std::vector<uint8_t> Offered;
		std::vector<Box> Small, Large;
	};

	// Builds a library from clips authored for one rig.
	//
	// @param rig      The joints the clips drive, in palette order.
	// @param clips    Every clip, each with a distinct name.
	// @param settings Sampling and weights.
	// @param out      Replaced on success.
	// @param error    Why it failed, naming the clip or joint.
	// @return `false` when nothing was built.
	bool BuildPoseDatabase(
		std::span<const MeshJoint> rig,
		std::span<const PoseDatabaseSource> clips,
		const PoseDatabaseSettings &settings,
		PoseDatabase &out,
		std::string &error
	);
}
