#pragma once

// arch-waiver public-header: forward client API. This is the complete
// presentation compositor contract for client-tier consumers.

// The client's side of `world::ViewChannel`: N views in, one frame out.
//
// **A view is produced somewhere and drawn somewhere else.** Reading a world's
// draw list straight out of its store at render time works exactly as long as
// there is one world in this process producing at this process's frame rate.
// The moment either stops being true - a second world, a world in a host, a
// mirror rendering from a surface camera - the renderer is reaching into
// something that is being written by somebody with a different clock.
//
// A channel per view is the answer already built at L4. This is the consumer:
// it publishes on behalf of each world it tracks, takes the newest frame from
// each, and hands the renderer one list. A view whose producer stalled keeps
// its last frame and is counted as stale rather than disappearing, because a
// world flickering out of existence for one frame is worse than a world one
// frame behind.
//
// **Worlds are separate spaces.** Nothing says two worlds' coordinates mean the
// same thing - `world/AGENTS.md` is explicit that worlds do not share anything
// but a bus. So the compositor *places* them: each view after the first is
// offset along X by a spacing the caller chooses. That is a compositor's
// decision to make and not a simulation's, which is exactly why it is here and
// not in a system.
//
// @client

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/render/presentation/WrittenRows.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/world/ViewChannel.hpp>
#include <engine/world/World.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace client {

	// One tracked view: its channel, and the last frame taken from it.
	//
	// @since v0.2
	struct ViewState {
		// The world this views.
		engine::core::Name World;

		// Its handle in the universe.
		engine::world::WorldId Id;

		// The last header taken.
		engine::world::ViewHeader Header;

		// How many instances the last frame carried.
		size_t Instances = 0;

		// Whether the last `Compose` found something new.
		bool Fresh = false;

		// Consecutive composes with nothing new. A number that climbs is a
		// producer that has stopped, which looks identical to a still scene
		// unless somebody counts it.
		uint64_t Stale = 0;
	};

	// N view channels, and the one draw list they compose into.
	//
	// @since v0.2
	class Compositor {
	  public:
		// Starts tracking a world's view.
		//
		// The channel is reserved at this size, so publishing a list that fits
		// never allocates - which is what keeps a producer off the allocator
		// inside its own render phase.
		//
		// **A starting size, not a ceiling.** A world that outgrows it grows
		// the channel in steps rather than being refused: the number a caller
		// has at this point is a guess about a world a script has not built
		// yet, and a guess that stops a world being drawn is worse than an
		// occasional reallocation. `Publish` says when it grows.
		//
		// @param id               The world's handle.
		// @param world            Its name, which is what crosses.
		// @param maximumInstances The draw list size to reserve for.
		void Track(engine::world::WorldId id, engine::core::Name world, size_t maximumInstances);
		// Retire a replaced replica's channel before reusing its world handle.
		bool Untrack(engine::world::WorldId id);

		// Publishes one world's view.
		//
		// Called from inside that world's `Enter`, after its `PreRender` phase
		// has filled the draw list.
		//
		// @param id      The world publishing.
		// @param frame   Where the view was taken from.
		// @param camera  The live camera's field of view and clipping distances.
		// @param list    What it drew.
		// @param tick    The tick that produced it.
		// @param alpha   The interpolation position it used.
		// @param joints  Joint transforms referenced by skinned rows.
		// @param rows    The list's `DrawList::RowsRevision`, or zero when the
		//                publisher cannot vouch for unchanged rows.
		// @param written What was written since an earlier `rows`, or null.
		// @return `false` only for an untracked world. A list larger than the
		//         channel grows it rather than being refused.
		bool Publish(
			engine::world::WorldId id,
			const engine::core::CFrame &frame,
			const engine::scene::Camera &camera,
			std::span<const engine::scene::DrawInstance> list,
			uint64_t tick,
			float alpha,
			std::span<const engine::core::CFrame> joints = {},
			uint64_t rows = 0,
			const engine::render::WrittenRows *written = nullptr
		);

		// Opens a world's free channel slot so a collector copies its rows
		// straight in (`render::DrawRowSink`), instead of into a packet that
		// `Publish` then copies again. The caller stamps the rows as `Publish`
		// would, and `CloseRows` publishes them. The rows stay readable through
		// the world's next publish.
		//
		// One world opens and closes on one thread; different worlds may do so
		// at once, each on its own channel.
		//
		// @param id       The world publishing.
		// @param rows     How many rows the slot holds.
		// @param joints   How many joint frames follow them.
		// @return The rows to fill, or empty for an untracked world.
		std::span<engine::scene::DrawInstance>
		OpenRows(engine::world::WorldId id, size_t rows, size_t joints);

		// What was written since the rows that still stand in the slot `OpenRows` opened, up
		// to those published last, for `render::DrawRowSink::Missed`. A world's channel hands
		// its slots out in turn, so an opened one holds the rows of a frame or two ago.
		//
		// @return It, good until `CloseRows`, or null when the slot holds nothing that
		//         as many rows and joints could be made from.
		const engine::render::WrittenRows *MissedRows(engine::world::WorldId id) const;

		// Publishes the rows `OpenRows` opened, with `Publish`'s other fields.
		// Joints past the count `OpenRows` was given are left out.
		//
		// @return `false` when no slot is open for the world.
		bool CloseRows(
			engine::world::WorldId id,
			const engine::core::CFrame &frame,
			const engine::scene::Camera &camera,
			uint64_t tick,
			float alpha,
			std::span<const engine::core::CFrame> joints,
			uint64_t rows,
			const engine::render::WrittenRows *written = nullptr
		);

		// The rows published last for a world, when they are these: a nonzero `rows`
		// revision, as many rows and as many joints. They stay where they are, so what the
		// renderer made of them holds. `RepeatRows` publishes them again.
		//
		// @return The rows, or empty when the last ones are others or carried no revision.
		std::span<engine::scene::DrawInstance>
		HeldRows(engine::world::WorldId id, uint64_t rows, size_t count, size_t joints);

		// Publishes the rows `HeldRows` returned, seen from another place or at another tick.
		//
		// @return `false` for an untracked world, or one with nothing published.
		bool RepeatRows(
			engine::world::WorldId id,
			const engine::core::CFrame &frame,
			const engine::scene::Camera &camera,
			uint64_t tick,
			float alpha
		);

		// The name a tracked world's rows are stamped with, or invalid.
		engine::core::Name WorldOf(engine::world::WorldId id) const;

		// Takes the newest frame from every channel and rebuilds the draw list.
		//
		// @param spacing World units between adjacent views along X. Zero
		//                overlays them, which is what a single view wants and
		//                what a mirror would want.
		// @param selected The world whose camera and unshifted rows are used.
		// A selected world uses its own camera and unshifted rows. Other channels
		// are still consumed so switching selection can use their newest frame.
		void Compose(float spacing, engine::world::WorldId selected = {});

		// What to draw: the selected world, or every tracked view together.
		//
		// @return The combined instances, valid until the next `Compose`.
		std::span<const engine::scene::DrawInstance> Instances() const {
			return Drawn;
		}

		// Revision of the combined instances for `View::InstanceRevision`: the
		// same nonzero value means the same rows. Zero when any composed
		// channel published without a revision.
		uint64_t InstanceRevision() const {
			return CombinedRevision;
		}

		// What was written since an earlier `InstanceRevision`, for `View::Written`.
		//
		// @return It, good until the next `Compose`.
		const engine::render::WrittenRows &Written() const {
			return DrawnWritten;
		}

		// The flat skinning palette referenced by the combined instances.
		std::span<const engine::core::CFrame> JointFrames() const {
			return DrawnJoints;
		}

		// Where to draw from.
		//
		// The selected world's camera, or the first tracked view's camera shifted
		// far enough to hold the rest. A
		// compositor with one camera and several worlds has to choose, and
		// choosing the first and framing the row is the choice that shows
		// something rather than nothing.
		//
		// @return The camera's world-space placement.
		const engine::core::CFrame &CameraFrame() const {
			return ViewFrame;
		}

		// What to draw through.
		//
		// Separate from the placement because that is how a world holds it: a
		// `scene::Transform` on the camera row and a `scene::Camera` beside it.
		// Composing moves the placement and never the lens.
		//
		// @return The live camera's field of view and clipping distances.
		const engine::scene::Camera &Camera() const {
			return ViewCamera;
		}

		// The views being tracked.
		//
		// @return One record per view, in the order they were added.
		std::span<const ViewState> Views() const {
			return States;
		}

		// The number of views.
		//
		// @return The view count.
		size_t Count() const {
			return States.size();
		}

		// Frames published and never taken, across every channel.
		//
		// The number worth putting on F5: a figure that climbs is a compositor
		// that cannot keep up with its producers, which is a tuning problem
		// rather than a bug - but only if somebody can see it.
		//
		// @return The dropped count.
		uint64_t Dropped() const;

		// How many times a channel raised its payload ceiling, across every slot.
		//
		// The companion to `Dropped`, and the one that says a draw list is
		// growing without bound: a figure that settles is a set of worlds that
		// found their size, and one that keeps climbing is memory going up with
		// no upper edge. `ViewChannel::Growths` carries the argument.
		//
		// @return The raise count.
		uint64_t Growths() const;

		// Views that had nothing new at the last `Compose`.
		//
		// @return The stale view count.
		size_t StaleViews() const;

	  private:
		struct Slot {
			ViewState State;
			std::unique_ptr<engine::world::ViewChannel> Channel;

			// Borrowed from the channel's consumer-held slot. The third channel
			// slot keeps a stale view drawable without a fourth payload copy here.
			std::span<const std::byte> Payload;

			// The slot `OpenRows` opened until `CloseRows`, and its counts.
			std::span<std::byte> Opened;
			size_t OpenedRows = 0;
			size_t OpenedJoints = 0;
			engine::render::WrittenRows OpenedMissed;

			// What each slot of the channel was closed with by `CloseRows`, by its rows and
			// joints, and what was written since. `Missed.From` is zero for a slot of which
			// nothing is known.
			struct Standing {
				engine::render::WrittenRows Missed;
				size_t Rows = 0;
				size_t Joints = 0;
			};
			std::array<Standing, engine::world::ViewChannel::SLOTS> Stand;

			// The rows of the last publish, with their revision and how many joints follow.
			// They stay readable until the publish after the next.
			std::span<engine::scene::DrawInstance> Last;
			uint64_t LastRevision = 0;
			size_t LastJoints = 0;

			// Where the last rows were seen from since, if they were published again. `Told`
			// once a `Compose` has taken it.
			struct Repeat {
				engine::core::CFrame Frame;
				// arch-waiver ecs-copy: the camera of one publish, as in the slot's prefix.
				engine::scene::Camera Camera;
				uint64_t Tick = 0;
				float Alpha = 0.0f;
				bool Told = false;
			};
			std::optional<Repeat> Again;
		};

		// Notes what a slot was just filled with.
		static void
		Keep(Slot &slot, std::span<std::byte> payload, uint64_t rows, size_t count, size_t joints);

		// One composed view's rows and joints, borrowed from its slot.
		struct Part {
			size_t Index = 0;
			std::span<const engine::scene::DrawInstance> Rows;
			std::span<const engine::core::CFrame> Joints;
		};

		Slot *Find(engine::world::WorldId id);

		// Grows a slot's channel to hold a list, returning the list's payload size.
		size_t Fit(Slot &slot, size_t instances, size_t joints);

		std::vector<Slot> Slots;
		std::vector<ViewState> States;
		std::vector<Part> Parts;

		// What `Instances` and `JointFrames` return: a lone view's slot, or
		// the combined copy below when several views are drawn together.
		std::span<const engine::scene::DrawInstance> Drawn;
		std::span<const engine::core::CFrame> DrawnJoints;
		std::vector<engine::scene::DrawInstance> Combined;
		uint64_t CombinedRevision = 0;
		engine::render::WrittenRows DrawnWritten;
		std::vector<engine::core::CFrame> CombinedJoints;
		engine::core::CFrame ViewFrame;
		// arch-waiver ecs-copy: the camera one publish is being built with, beside
		// the scratch buffers it is built into. Read from the store per view and
		// dropped at the end of it; keeping it is what stops the allocation.
		engine::scene::Camera ViewCamera;
	};
}
