#pragma once

// What `PathTracer` keeps for one picture it is adding to, and how the
// `reference-trace` node adds to one inside a frame.
//
// The picture is a buffer of sums, so its state after a number of samples is
// the same however they were spread over frames. Its noise is measured at 16
// samples and each doubling. A picture that stops at a noise target waits at
// that sample count for the measurement to come back, so where it stops does
// not depend on how late the device was.

#include "RendererAccess.hpp"
#include "diagnostics/VulkanTimestamps.hpp"
#include "raytrace/PathTracer.hpp"
#include "raytrace/RayDoors.hpp"
#include "raytrace/RayWater.hpp"

#include <SDL3/SDL_gpu.h>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>

namespace engine::render {
	// The block of path-tiles.glsl. See there for the order.
	struct PathTiles {
		static constexpr uint32_t SIZE = 8, ACROSS = 256;
		uint32_t Across = 0, All = 0, Step = 1, Unused = 0;
		uint32_t First = 0, Count = 0, Ahead = 0, Unused2 = 0;

		// The order of a picture of this size.
		static PathTiles Of(uint32_t width, uint32_t height);
	};
	static_assert(sizeof(PathTiles) == 32);

	// How many tiles the next piece of a picture may trace, found by trying, and the brake
	// on a scene that no piece is small enough for.
	//
	// It starts with one tile and grows while pieces are short. A few tiles take as long as
	// their longest path while the rest of the device idles, so their time says nothing
	// about many, and twice as many may take no longer.
	struct TraceRate {
		// No piece may hold the device longer: the desktop stands still for that long.
		static constexpr double BRAKE = 15.0;
		// The same on a processor that draws, which holds up no desktop. A tile there waits
		// for whatever else the machine does, and only a hopeless one takes this long.
		static constexpr double PROCESSOR_BRAKE = 5000.0;
		double Brake = BRAKE;
		uint32_t Tiles = 1;
		// The most tiles that came back in time since the last restart or slow piece.
		uint32_t Proven = 0;
		// One tile alone took too long, so the picture is given up.
		bool Stopped = false;

		void Restart() {
			Tiles = 1;
			Proven = 0;
		}
		// Whether another piece may go while `waiting` have not told their time. Only a size
		// that was quick before may, so a slow one is known before the next is asked for.
		bool Ready(uint32_t waiting) const {
			return !Stopped && (waiting == 0 || Tiles <= Proven);
		}
		// Takes what a piece of `traced` tiles took. `most` is what one should take.
		void Learn(double milliseconds, uint32_t traced, double most);
	};

	struct ReferencePicture {
		ReferenceState Progress;
		uint32_t Width = 0, Height = 0;
		// A `vec4` a pixel: summed radiance, and summed squared luminance.
		SDL_GPUBuffer *Sums = nullptr;
		// The sky image's shares, and the image they were measured from.
		SDL_GPUBuffer *Shares = nullptr;
		uint64_t SkySignature = 0;
		// Everything the picture depends on, and zero before the first.
		uint64_t Signature = 0;
		uint64_t LastUsed = 0;
		// The world's water as it stood when the picture began. Waves would start it anew each
		// frame, so they stand still in it.
		RayWaters Waters;
		// And its wormholes.
		RayDoors Doors;
		// What this frame has of the world behind one of them.
		SDL_GPUTexture *Beyond = nullptr;

		TraceRate Rate;
		// What the measured pieces of this picture took, and how many tiles they were.
		double Spent = 0.0;
		uint64_t SpentTiles = 0;
		// What the rate was learned from: where the eye was, which way it looked, and
		// how much there was to see.
		glm::vec4 RateEye{0.0f}, RateForward{0.0f};
		size_t RateInstances = 0;
		// The device's clock around each piece, and how many tiles that was. Without
		// timestamps nothing is learned, and every piece is `UNTIMED_TILES`.
		std::unique_ptr<VulkanTimestamps> Clock;
		std::array<uint32_t, VulkanTimestamps::SLOTS> Timed{};

		// The measurement under way: written by one frame, copied out by a later
		// one, and read when its fence is passed.
		SDL_GPUBuffer *Noise = nullptr;
		SDL_GPUTransferBuffer *Cleared = nullptr, *Readback = nullptr;
		SDL_GPUFence *Fence = nullptr;
		uint32_t MeasuredAt = 0;
		uint64_t MeasuredRestart = 0;
		bool Measuring = false;
	};

	// What one frame gives the node.
	struct ReferenceFrame {
		SDL_GPUCommandBuffer *Command = nullptr;
		// The sky or cloud image, or null for the world's even ambient light.
		SDL_GPUTexture *Environment = nullptr;
		// Takes the picture so far, as `rgba16f` of this size.
		SDL_GPUTexture *Output = nullptr;
		uint32_t Width = 0, Height = 0;
		core::Name Node;
	};

	// Adds one frame's samples to the node's picture and writes it out. Nothing is
	// traced once the picture has converged. False when the device refused.
	bool RecordReference(
		RendererAccess::Impl &state,
		const View &view,
		const ReferenceSettings &settings,
		const ReferenceFrame &frame,
		uint32_t &dispatches
	);

	void ReleasePicture(SDL_GPUDevice *device, ReferencePicture &picture);
}
