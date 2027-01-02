#pragma once

// An image naming which group of instances covers each pixel, drawn from the
// rows of the camera's draw list.
//
// `highlights` fills it with the highlight that covers a row and `decals` with the
// receiver class a row belongs to. Both clear it first, so one image of a size
// serves every node and view of a frame. See `ViewRecording::BeginInstanceMask`.

#include "RendererAccess.hpp"
#include "pipeline/TargetPipelines.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace engine::render {

	struct InstanceMask {
		// What each draw slot is marked with, by absolute slot. Zero is unmarked.
		// The caller fills it before `ViewRecording::BeginInstanceMask`.
		std::vector<uint8_t> Marks;

		// The image `Ensure` last chose: R8, holding a mark over 255.
		SDL_GPUTexture *Image = nullptr;

		// One image per size in use. A view and its mirrors differ in size and take
		// turns within a frame.
		struct Sized {
			SDL_GPUTexture *Image = nullptr;
			uint32_t Width = 0;
			uint32_t Height = 0;
			uint64_t Used = 0;
		};
		static constexpr size_t MAXIMUM_SIZES = 8;
		std::vector<Sized> Images;
		uint64_t Uses = 0;

		SDL_GPUDevice *Device = nullptr;
		// Without and with the test against the scene depth.
		std::array<TargetPipeline, 2> Pipelines{};
		std::array<TargetPipeline, 2> Packed{};
		bool PipelinesTried = false;
		// The marked slots, those of one mark after another and in order, and where each
		// mark's begin. The slots of mark `m` end where those of `m + 1` begin.
		//@{
		std::vector<uint32_t> Slots;
		std::array<uint32_t, 257> Starts{};
		//@}
		// The slots of the mark being drawn, when they lie in too many places to draw each
		// place by itself.
		std::vector<uint8_t> Selected;

		InstanceMask() = default;
		InstanceMask(const InstanceMask &) = delete;
		InstanceMask &operator=(const InstanceMask &) = delete;
		~InstanceMask();

		// Makes the pipelines once, and picks or makes the image of this size, in the
		// place of the one longest unused past `MAXIMUM_SIZES`.
		//
		// @return `false` when the device refused, which is logged.
		bool Ensure(RendererAccess::Impl &state, uint32_t width, uint32_t height);

		// Finds `Slots` and `Starts` from `Marks`.
		void Sort();
	};
}
