#pragma once

// Which skinned bodies a ray scene poses again in one `Sync`, and in what order. The nearest
// keep up with their picture, then the largest error in pixels goes first, and no body waits
// for ever.
//
//     shift = PoseShift(ReachOfJoints(vertices), posed, now) * scale;   // metres
//     bodies.push_back({shift * pixelsAMetre, pixelsAMetre, triangles, lastPosed, dueSince});
//     for (uint32_t body : turns.Take(bodies, update, budget)) ...
//
// Private to the renderer. `RayScene` is its one user.

#include <engine/assets/Mesh.hpp>
#include <engine/core/types/CFrame.hpp>

#include <glm/vec3.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {
	// A ball around all the corners one joint moves. The radius is negative when it moves none.
	struct JointReach {
		glm::vec3 Centre{0.0f};
		float Radius = -1.0f;
	};

	// The ball of every joint the vertices name.
	std::vector<JointReach> ReachOfJoints(std::span<const assets::MeshVertex> vertices);

	// The furthest any corner of a body can have come from one pose to another, in the units of
	// its mesh. Never less than the truth. Infinite when the poses have not as many joints.
	float PoseShift(
		std::span<const JointReach> reaches,
		std::span<const core::CFrame> before,
		std::span<const core::CFrame> now
	);

	// How far a body may be from its picture before rays need its new pose.
	namespace pose_error {
		// Pixels past which it is posed in this update.
		inline constexpr float SEEN = 0.5f;
		// Pixels up to which it counts as still. Joints of a body that only walks differ in
		// their last bits on every tick, which is less than this.
		inline constexpr float STILL = 0.125f;
		// Updates after its last pose at which anything between the two is posed.
		inline constexpr uint64_t UPDATES = 4;
	}

	// One body as `PoseTurns` sees it.
	struct PoseWait {
		// How far its last pose is from where it is now. Infinite is always due.
		float Pixels = 0.0f;
		// How large it looks: the nearest are those with the most pixels a metre.
		float Nearness = 0.0f;
		uint32_t Triangles = 0;
		// The update of its last pose, or zero before the first.
		uint64_t Posed = 0;
		// The update it became due in, or zero while it is not. Written by `Take`.
		uint64_t Due = 0;
	};

	// Shares a budget of triangles among the bodies that are due.
	//
	// Half is held for the nearest bodies that move, as many as fit in there together, and at
	// least one. Each of those is posed in the update it becomes due in. By error alone it would
	// lose its turn to far ones, whose error grows for as long as they wait. What they leave and
	// another quarter go to the largest error.
	//
	// The last quarter goes to whoever has been due longest and is saved up for one that costs
	// more. So any body is posed at most `ceil(4 * W / budget)` updates after it became due,
	// where W is the triangles of all that have been due as long as it has, its own among them.
	class PoseTurns {
	  public:
		// @param update Counts from one, higher in each call.
		// @return Indices into `bodies`, valid until the next call.
		std::span<const uint32_t> Take(std::span<PoseWait> bodies, uint64_t update, uint64_t budget);

		// Due bodies the last `Take` had no room for.
		uint32_t Waiting() const {
			return Left;
		}

	  private:
		std::vector<uint32_t> Moving, Queue, Taken;
		// Triangles saved up for the one that has been due longest.
		uint64_t Saved = 0;
		uint32_t Left = 0;
	};
}
