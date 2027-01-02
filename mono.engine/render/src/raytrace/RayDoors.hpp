#pragma once

// The mouths of wormholes that rays go through, flat doorways among them, as `path-doors.glsl`
// reads them.
//
// A mouth has no triangles in a `RayScene`. A ray asks each of these few where it goes in, and
// `Follow` carries on from the other mouth. A doorway takes it straight on, as the opening does
// that the rasteriser cuts. A sphere bends it by how far from its middle the ray goes by, which
// is one row of numbers a shape, taken from the library the rasteriser's table comes from.
//
// Rays go by every other shape: how a torus, a cylinder or a thick box bends one is known by a
// long march alone.
//
// @tier L12 · client

#include "RendererAccess.hpp"

#include <engine/scene/portals/Wormhole.hpp>
#include <engine/wormhole/Shape.hpp>

#include <SDL3/SDL_gpu.h>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::graph {
	struct Frustum;
}

namespace engine::scene {
	struct WorldLighting;
}

namespace engine::render {
	struct View;

	// Pairs one picture's rays go through, as many as the rasteriser draws of them.
	inline constexpr size_t MOST_RAY_PAIRS = 4;
	// Numbers of one half of a sphere's row, `BEND_SAMPLES` in path-doors.glsl.
	inline constexpr size_t RAY_BEND_SAMPLES = 128;

	// How a sphere turns the rays that come in at its rim, on either side of the one that
	// circles in its throat for good.
	struct RayBend {
		wormhole::WormholeShape Shape;
		double LensRadius = 0.0;
		// Past the first of these space is flat, and a ray that goes by the middle nearer than
		// the second comes out at the other mouth. Zero for a shape that has none.
		float FlatRadius = 0.0f, WaistRadius = 0.0f;
		// Two angles of 16 bits a number: first of the rays that go through, from the one
		// through the middle on, then of those that come back, from the rim on.
		std::array<uint32_t, RAY_BEND_SAMPLES> Angles{};
		uint64_t LastUsed = 0;
	};

	// The bends of the spheres seen of late. One takes a few milliseconds to make.
	class RayBends {
	  public:
		const RayBend &Of(const wormhole::WormholeShape &shape, double lensRadius);

	  private:
		std::vector<RayBend> Held;
		uint64_t Uses = 0;
	};

	// How a ray takes one, `DOOR_*` in path-doors.glsl.
	enum class RayDoorKind : uint8_t { None, Disc, Box, Prism, Sphere };

	// One mouth, `HeldDoor` in path-doors.glsl. Its partner is the other one of its two.
	struct RayDoor {
		// The world to its axes, by rows.
		std::array<glm::vec4, 3> In{};
		// Its axes to the world, by rows.
		std::array<glm::vec4, 3> Out{};
		// Its `RayDoorKind`, below zero where the way through leads to another world. Then the
		// radius of a disc, half of a box over X and Y or half a side of a prism, and of a
		// sphere its flat radius, its waist and its own radius.
		glm::vec4 Shape{0.0f};
	};

	// `Doors` in path-doors.glsl.
	struct RayDoors {
		// How many mouths there are, two a pair, and which of the view's pairs they are, a bit
		// each. Then one past the mouth whose far world the picture shows, or zero.
		glm::uvec4 Counts{0u};
		std::array<RayDoor, 2 * MOST_RAY_PAIRS> Mouths{};
		// `RayBend::Angles` of each pair.
		std::array<std::array<uint32_t, RAY_BEND_SAMPLES>, MOST_RAY_PAIRS> Bends{};
		// Its world to the clip space of that picture.
		glm::mat4 PictureFromWorld{1.0f};
	};
	// SDL hands a program no more than this of one uniform block on some devices.
	static_assert(sizeof(RayDoors) <= 4096);

	// The mouths that rays round `eye` are the most likely to meet: the pairs that look largest
	// from there.
	RayDoors PackRayDoors(std::span<const scene::WormholeState> pairs, const glm::vec3 &eye, RayBends &bends);

	// The same for the world a view shows, none where it has no wormholes. Of the doors to other
	// worlds that have a picture (`View::DoorwayPictures`) the one that looks largest shows it.
	RayDoors RayDoorsOf(RendererAccess::Impl &state, const View &view);

	// That picture, or a stand-in to bind.
	SDL_GPUTexture *
	RayDoorPicture(const RendererAccess::Impl &state, const View &view, const RayDoors &doors);

	// Whether rays go through the mouths of a pair at all.
	bool RaysGoThrough(const scene::WormholeState &pair);

	// Whether a view shows a flat doorway of its own world, which rays may answer for.
	bool DoorwayInView(const scene::WorldLighting &lighting, const graph::Frustum &shown);

	// The same number for doors that show the same.
	uint64_t RayDoorKey(const RayDoors &doors);

	// The uniform block `path-doors.glsl` reads them from, in every program that follows paths.
	// The last of the four there are.
	inline constexpr uint32_t RAY_DOOR_BLOCK = 3;
}
