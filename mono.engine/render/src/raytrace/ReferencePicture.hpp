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

#include <engine/render/raytrace/PathTracer.hpp>

#include <SDL3/SDL_gpu.h>

#include <cstdint>

namespace engine::render {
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
