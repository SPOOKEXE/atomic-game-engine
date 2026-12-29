#pragma once

// The device side of the frame graph: what each GPU pass cost, as the GPU's own
// timestamps measured it.
//
// `FrameGraph` is CPU wall time on the frame's owning thread. Device time is a
// different resource that overlaps it, and arrives a few frames late when a
// query pool resolves, so it is kept here instead of in the CPU tree.
//
// **Nothing here waits on the device.** Producers call `Report` from whatever
// thread collected a resolved query pool; the span goes into a buffer that grows
// as it needs to. The panel calls `Drain` once per CPU frame and gets every span
// reported since the last drain. A renderer times one frame in a few, and a frame
// holds the work of itself alone, so figures are per frame and not sums over a run.
//
// Two switches, both read by producers:
//
//   - `Enabled` gates collection. Off, `Report` returns at once and renderers
//     write no timestamps, so a closed panel costs nothing.
//   - `Precise` asks renderers for a range per graph node (each shader pass)
//     instead of one range per submitted frame.
//
// @tier L0 · shared

#include <engine/core/FrameGraph.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace engine::core {
	// Everything reported since the last `Drain`.
	//
	// @since v0.26
	struct GpuFrameSample {
		// One `FrameSpan` per reported range, at depth 0, `Reported` and in the
		// `Gpu` category. Names point at interned copies that live for the
		// process, so the sample may be held as long as the caller likes.
		std::vector<FrameSpan> Spans;

		// `Spans[first, last)`: the newest closed device frame, or every span
		// when none closed. What a "latest frame" view draws.
		std::pair<size_t, size_t> LastFrame{0, 0};

		// Device frames that resolved into this sample. Zero means nothing new
		// arrived and the caller should keep showing what it had.
		uint32_t Frames = 0;

		// Sum of the spans' durations divided by `Frames`.
		float Milliseconds = 0.0f;

		// Ranges a producer could not record (a full query pool) since the last
		// drain. Pools grow after an overflow, so this is usually one frame's
		// worth.
		size_t Dropped = 0;
	};

	// Process-wide device timing buffer. Every member is thread-safe.
	//
	// @since v0.26
	class GpuFrameGraph {
	  public:
		// Turns collection on or off. Off also clears the buffer.
		static void SetEnabled(bool enabled);
		static bool IsEnabled();

		// Asks producers for a range per shader pass instead of per frame.
		static void SetPrecise(bool precise);
		static bool IsPrecise();

		// Adds one resolved range. Ignored while disabled, and counted as
		// dropped once 65536 ranges wait undrained.
		//
		// @param name                The pass or producer, copied and interned.
		// @param milliseconds        Device duration.
		// @param startMilliseconds   Offset from the start of its device frame,
		//                            or negative when the producer has none; the
		//                            span is then placed after every range of the
		//                            frame that has one.
		static void Report(std::string_view name, float milliseconds, float startMilliseconds = -1.0f);

		// Closes one device frame: the ranges reported since the last call
		// belong to one submission. Lets `Drain` turn several resolved frames
		// into a per-frame figure.
		static void EndDeviceFrame();

		// Passes over one device frame that was not timed. Producers with command
		// buffers of their own report on every frame, and what they reported for
		// this one would else pile up on the next timed frame.
		static void SkipDeviceFrame();

		// Adds to the dropped-range count shown beside the next sample.
		static void ReportDropped(size_t count);

		// Moves everything reported since the last call into `into`, reusing its
		// storage. `into.Frames` is zero when nothing arrived.
		static void Drain(GpuFrameSample &into);
	};
}
