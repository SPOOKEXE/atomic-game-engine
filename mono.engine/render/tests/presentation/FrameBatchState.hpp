#pragma once

#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <engine/render/pipeline/PipelineReaders.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace engine::render::test {
	// What a batch left behind in the renderer's private state.
	struct FrameBatchState {
		bool Active = false;
		bool CommandOwned = false;
		bool VisibilityValid = false;
		size_t PendingHistoryWrites = 0;
		size_t ReadyHistoryTargets = 0;
		// Changes when any history image's identity, signature or readiness does.
		uint64_t HistoryFingerprint = 0;
		uint32_t LegacyTimingSlot = UINT32_MAX;
		uint64_t FrameCounter = 0;
		// Recorded frames whose command buffer reached submission. Zero unless the
		// caller keeps a `RenderHookScope` open.
		size_t SubmissionAttempts = 0;
	};

	inline FrameBatchState ReadFrameBatchState(const Renderer &renderer) {
		const auto &state = RendererAccess::State(renderer);
		FrameBatchState read;
		read.Active = state->BatchActive;
		read.CommandOwned = state->BatchSubmit.OwnsCommand();
		read.VisibilityValid = state->VisibilityCompleted.Valid;
		read.PendingHistoryWrites = state->GraphResources.PendingHistoryWrites.size();
		read.LegacyTimingSlot = state->BatchTimingSlot;
		read.FrameCounter = state->FrameCounter;
		read.HistoryFingerprint = 14695981039346656037ull;
		const auto mix = [&](uint64_t value) {
			read.HistoryFingerprint ^= value;
			read.HistoryFingerprint *= 1099511628211ull;
		};
		const auto mixText = [&](std::string_view text) {
			for (const unsigned char byte : text)
				mix(byte);
		};
		for (const auto &target : state->GraphResources.Targets) {
			if (!target.HistoryReady && target.HistorySignature == 0) continue;
			if (target.HistoryReady) read.ReadyHistoryTargets++;
			mixText(target.Pipeline.Text());
			mixText(target.Resource.Text());
			mix(static_cast<uint64_t>(target.Scope));
			mix(target.Owner);
			mix(target.HistorySignature);
			mix(target.HistoryReady ? 1 : 0);
		}
		// A frame that draws two worlds has a record for each.
		uint64_t counted = 0;
		for (const RenderStageRecord &record : RenderStageRecords(renderer)) {
			if (record.Boundary != RenderBoundary::Frame || record.Outcome == RenderOutcome::Skipped)
				continue;
			if (record.Source.Frame == std::exchange(counted, record.Source.Frame)) continue;
			read.SubmissionAttempts++;
		}
		return read;
	}
}
