#pragma once

// Device time of work that is submitted on a command buffer of its own, apart from the one
// of the frame. The timestamps of a frame live in a pool that is reset in the frame's own
// command buffer, so work beside it needs others.

#include "diagnostics/VulkanTimestamps.hpp"

#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstdint>
#include <string_view>

namespace engine::render {
	// Timestamps for every submission that can be on the device at once. One VulkanTimestamps
	// holds four of them, which is fewer than one frame may submit.
	class SubmissionTimestamps {
	  public:
		static constexpr uint32_t BANKS = 6;
		static constexpr uint32_t SLOTS = BANKS * VulkanTimestamps::SLOTS;
		static constexpr uint32_t NO_SLOT = SLOTS;

		bool Probe(SDL_GPUDevice *);
		// Opens a free slot and writes its first mark, or returns NO_SLOT.
		uint32_t Begin(SDL_GPUCommandBuffer *);
		void Mark(uint32_t slot, SDL_GPUCommandBuffer *);
		void Submitted(uint32_t slot);
		void Abandon(uint32_t slot);
		bool Pending(uint32_t slot) const;
		bool Collect(uint32_t slot, double *times, uint32_t &count);
		void Shutdown();

	  private:
		std::array<VulkanTimestamps, BANKS> Banks;
	};

	// Reports one such submission to the GPU frame graph, from here to `End`. Costs nothing
	// while that graph is closed. Without `End` it reports nothing, which is what a command
	// buffer that is cancelled wants. A submission that finds no free slot counts as dropped.
	//
	// Found by its device and not handed around, because tables that know nothing of the
	// renderer submit such work too.
	class SubmissionRange {
	  public:
		// @param command Null for work that did not come about: then this does nothing.
		// @param name As the graph shows it, `gpu ` first. A literal, because it is kept.
		SubmissionRange(SDL_GPUDevice *device, SDL_GPUCommandBuffer *command, std::string_view name);
		~SubmissionRange();
		SubmissionRange(const SubmissionRange &) = delete;
		SubmissionRange &operator=(const SubmissionRange &) = delete;

		// The last thing to record before the submission, outside any pass.
		void End();

	  private:
		SubmissionTimestamps *Stamps = nullptr;
		SDL_GPUCommandBuffer *Command = nullptr;
		uint32_t Slot = SubmissionTimestamps::NO_SLOT;
	};

	// Reports what the device has finished since. Never waits.
	void CollectSubmissionRanges(SDL_GPUDevice *);
	// Before the device goes, and after it is idle.
	void ReleaseSubmissionRanges(SDL_GPUDevice *);
}
