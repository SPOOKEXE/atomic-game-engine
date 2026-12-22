#pragma once

// An image naming which group of instances covers each pixel, drawn from the
// rows of the camera's draw list.
//
// `highlights` fills it with the highlight that covers a row and `decals` with the
// receiver class a row belongs to. Both clear it first, so one image serves every
// node and view of a frame. See `ViewRecording::BeginInstanceMask`.

#include "RendererAccess.hpp"
#include "pipeline/TargetPipelines.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace engine::render {

	struct InstanceMask {
		// What each draw slot is marked with, by absolute slot. Zero is unmarked.
		// The caller fills it before `ViewRecording::DrawInstanceMask`.
		std::vector<uint8_t> Marks;

		SDL_GPUDevice *Device = nullptr;
		// R8, holding a mark over 255.
		SDL_GPUTexture *Image = nullptr;
		uint32_t Width = 0;
		uint32_t Height = 0;
		// Without and with the test against the scene depth.
		std::array<TargetPipeline, 2> Pipelines{};
		std::array<TargetPipeline, 2> Packed{};
		bool PipelinesTried = false;
		// The slots of the mark being drawn.
		std::vector<uint8_t> Selected;

		InstanceMask() = default;
		InstanceMask(const InstanceMask &) = delete;
		InstanceMask &operator=(const InstanceMask &) = delete;
		~InstanceMask();

		// Makes the pipelines once, and the image at this size.
		//
		// @return `false` when the device refused, which is logged.
		bool Ensure(RendererAccess::Impl &state, uint32_t width, uint32_t height);
	};
}
