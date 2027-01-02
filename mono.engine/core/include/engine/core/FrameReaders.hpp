#pragma once

// A second reader of every finished frame, beside the panel a program draws.
//
// `FrameGraph::SetSink` has one place, which Studio's panel takes while it is open, and
// `GpuFrameGraph::Drain` gives each device frame to one caller. Whoever publishes frames
// outside the program (`engine/dashboard`) reads here, so neither takes a frame from the
// other.
//
// @tier L0 · shared

#include <engine/core/FrameGraph.hpp>

#include <functional>
#include <span>

namespace engine::core {
	// Called with every analysed frame, on the thread that analysed it. The rules of
	// `FrameGraph::Sink` hold: it must not call back into `FrameGraph`.
	//
	// Replaces the reader, and an empty one removes it. Returns once no call to the old one
	// is running.
	//
	// @threadsafe
	// @since v0.28
	void SetFrameReader(FrameGraph::Sink reader);

	// The ranges of one device frame. The names live for the process, the rest for the call.
	//
	// @since v0.28
	using GpuFrameReader = std::function<void(std::span<const FrameSpan>)>;

	// Called with every device frame as it closes, on the thread that closed it. It must be
	// quick and must not call back into `GpuFrameGraph`.
	//
	// With a reader set, device frames that no panel drains are let go and do not fill the
	// buffer.
	//
	// @threadsafe
	// @since v0.28
	void SetGpuFrameReader(GpuFrameReader reader);
}
