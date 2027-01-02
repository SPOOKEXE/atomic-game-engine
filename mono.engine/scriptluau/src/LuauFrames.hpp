#pragma once

// The VM's own call frames, for the two files that read them.
//
// Private to `scriptluau`, and only for a file in `NO_UNITY`: it includes the
// VM's internal headers.

#include "LuauBindings.hpp"

#include <cstdint>
#include <lstate.h>

namespace engine::script {

	// A frame's mark is the high 24 bits of its `CallInfo::flags`. The VM uses
	// the low ones and sets the whole field on every call, so a mark names one
	// call and never the next one at the same depth.
	constexpr unsigned int FRAME_MARK_SHIFT = 8;
	static_assert(LUA_CALLINFO_PCALL < (1 << FRAME_MARK_SHIFT));

	inline uint32_t FrameMark(const CallInfo *frame) {
		return frame->flags >> FRAME_MARK_SHIFT;
	}

	// The mark of a frame, given on first use.
	inline uint32_t EnsureFrameMark(LuauContext &context, CallInfo *frame) {
		if (FrameMark(frame) == 0) frame->flags |= context.Labels.NextMark() << FRAME_MARK_SHIFT;
		return FrameMark(frame);
	}
}
