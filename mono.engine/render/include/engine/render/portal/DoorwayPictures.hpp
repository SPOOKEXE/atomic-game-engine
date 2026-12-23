#pragma once

// Pictures of other worlds, seen through the flat doorways that lead to them.
//
// Every doorway keeps one picture: the world behind it, drawn on this machine
// from a copy held here, through the eye that looks into the door. A doorway
// on screen is drawn again each frame, over its own pixels only. The doorways
// standing in that far world show their pictures too, whichever frame those
// are from, so a chain of doors is as deep as it looks at the cost of one
// picture a door: A shows C, and C shows the A of the frame before.
//
//     Doors.Draw(renderer, frame, [&](size_t world, View &view) { return Fill(world, view); });
//     view.DoorwayPictures = Doors.In(frame.EyeWorld);
//
// @tier L12 · client

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/graph/Recursion.hpp>
#include <engine/render/View.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/portals/Wormhole.hpp>

#include <glm/mat4x4.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace engine::render {
	class Renderer;
	class FrameOverlayHook;

	// The first scene slot doorway pictures draw into, past the slots of
	// `RenderCameras`, and the most doorways that keep a picture at once.
	inline constexpr size_t DOORWAY_PICTURE_SLOT = 192;
	inline constexpr size_t MAX_DOORWAY_PICTURES = 12;

	// The most pictures of doorways inside other pictures drawn in one frame,
	// oldest first. The rest show the picture they have.
	inline constexpr size_t MAX_INNER_DOORWAY_DRAWS = 2;

	// One world whose doorways may be looked through this frame.
	struct DoorwayWorld {
		// The name `scene::WormholeState::RemoteWorld` calls it by. Not valid
		// for a world that no doorway leads to.
		core::Name Name;
		// Its resolved mouth pairs.
		std::span<const scene::WormholeState> Pairs;
		// How far around its doorways the copy goes, in metres, and zero for all
		// of it. Pictures of it fade into its sky over the last quarter.
		float Reach = 0.0f;
	};

	// The eye that looks and the worlds held here for it to see.
	struct DoorwayFrame {
		std::span<const DoorwayWorld> Worlds;
		// The index in `Worlds` of the world the eye is in.
		size_t EyeWorld = 0;
		core::CFrame Camera;
		scene::Camera Lens;
		// The eye's unjittered projection, and the size it is drawn at.
		glm::mat4 Projection{1.0f};
		uint32_t Width = 0;
		uint32_t Height = 0;
		// The scene slot the eye's own view draws into.
		size_t EyeSlot = 0;
		// What the eye's frame allows doorways (`Renderer::RecursionOf`). A depth
		// of one is the doors on screen, two those seen through them.
		graph::RecursionSettings Recursion;
		// The graph pictures draw with (`Renderer::InnerPipeline`), or invalid for
		// the engine's.
		core::Name Pipeline;
	};

	// One doorway as an eye looks into it.
	struct DoorwayShot {
		// The worlds, by index, that the doorway stands in and leads to.
		size_t From = 0;
		size_t Into = 0;
		// Store-local id of the mouth looked into.
		uint64_t Mouth = 0;
		// How many doorways the eye looks through before this one.
		uint32_t Depth = 0;
		// The eye carried through the doorway, and the projection that draws
		// `Width` by `Height` pixels at `Left`, `Top` of the eye's image, cut
		// at the far mouth.
		core::CFrame Eye;
		// How far `Eye` is from the far mouth.
		float Away = 0.0f;
		glm::mat4 Projection{1.0f};
		int32_t Left = 0;
		int32_t Top = 0;
		uint32_t Width = 0;
		uint32_t Height = 0;
		// The size the picture is drawn at, which is `Width` by `Height` at full scale.
		uint32_t DrawnWidth = 0;
		uint32_t DrawnHeight = 0;
		// The doorway's own pixels in the eye's image.
		uint64_t Pixels = 0;
		// The far mouth's plane, which cuts the picture (`View::DoorwayPlane`).
		glm::vec4 Plane{0.0f};
		// A point of the doorway's own world to the picture's clip space.
		glm::mat4 FromWorld{1.0f};
	};

	// Whether a pair can show a picture: an opening that bends no ray.
	bool TakesDoorwayPicture(const scene::WormholeState &pair);

	// Lists the doorways to picture: those the eye sees first, then those seen
	// through them, each doorway once, at its shallowest and then its largest.
	// `held` gives the size a doorway's picture has now, or zeros, so a picture
	// does not change size with every step.
	//
	// `DoorwayFrame::Recursion` bounds the list. Pictures are paid for in the
	// order listed, so deeper ones go without first: one that does not fit the
	// budget is drawn at half the size, up to three times, before it is left out.
	//
	// @return How many leading entries of `out` were written.
	size_t PlanDoorways(
		const DoorwayFrame &frame,
		const std::function<std::array<uint32_t, 2>(size_t from, uint64_t mouth)> &held,
		std::span<DoorwayShot> out
	);

	// The pictures of one display. Lives on the renderer's thread.
	class DoorwayPictures {
	  public:
		// Fills `view` with world `world` from the camera already in it, and
		// gives the hook that draws the world's own interface, or null. False
		// leaves the doorway as it is.
		struct Bound {
			bool Ready = false;
			FrameOverlayHook *Interface = nullptr;
			// The world's clock, for animated textures.
			double Seconds = 0.0;
			// Changes with whatever `Interface` draws.
			uint64_t Signature = 0;
		};
		using Bind = std::function<Bound(size_t world, View &view)>;

		// Draws this frame's pictures, the deepest first. Call before the
		// display's own view, once every world in `frame` is presented. A picture
		// nothing in has changed since is kept. The renderer is left at the clock
		// of the last world drawn. Returns how many were drawn.
		size_t Draw(Renderer &renderer, const DoorwayFrame &frame, const Bind &bind);

		// The pictures of the doorways standing in world `name`, for
		// `View::DoorwayPictures`. Valid until the next `Draw`.
		std::span<const DoorwayPicture> In(core::Name name) const;

		// Drops every picture.
		void Clear(Renderer &renderer);

	  private:
		struct Entry {
			core::Name From;
			uint64_t Mouth = 0;
			size_t Slot = 0;
			uint64_t Image = 0;
			uint32_t Width = 0;
			uint32_t Height = 0;
			uint32_t DrawnWidth = 0;
			uint32_t DrawnHeight = 0;
			// Zero until drawn.
			uint64_t Revision = 0;
			uint64_t DrawnFrame = 0;
			// What the picture was drawn from.
			uint64_t Signature = 0;
			uint64_t WantedFrame = 0;
			DoorwayPicture Picture;
		};
		struct Room {
			core::Name Name;
			std::vector<DoorwayPicture> Pictures;
		};

		void Publish();

		std::vector<Entry> Entries;
		std::vector<Room> Rooms;
		uint64_t Frame = 0;
		uint64_t Revision = 0;
		bool Installed = false;
	};
}
