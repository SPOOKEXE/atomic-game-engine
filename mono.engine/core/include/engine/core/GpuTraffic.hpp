#pragma once

// Bytes moved between CPU and GPU each frame, keyed by who moved them.
//
// `GpuFrameGraph` says how long the device worked. This says what crossed the
// bus to feed it: uploads (CPU to GPU), downloads (GPU to CPU readbacks) and
// waits (the CPU blocking on a fence or on device idle). It exists to find a
// source that re-uploads unchanged data every frame, a readback that could be
// a frame late instead of a stall, and a wait nobody needs.
//
// **Recording costs one relaxed load while disabled.** Enabled, a transfer is
// a hash, a short probe and a few adds under one lock, into a fixed table of
// `MAXIMUM_SOURCES` labels with names copied into fixed storage. Nothing
// allocates after the first call. A label that does not fit the table is
// counted under `OVERFLOW_LABEL`.
//
// **A label is a system or pass, not an object.** "mesh table vertices" is a
// row a person can act on; a row per mesh name fills the table and hides the
// pattern. Callers pass string literals or a pass name that already exists.
//
// The reader calls `EndFrame` once per frame it shows and `Read` when it
// draws. `EndFrame` closes the open frame into a history ring and advances
// each source's streak: consecutive closed frames in which it moved anything.
//
// @tier L0 · shared

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace engine::core {
	// What one recorded transfer was.
	//
	// @since v0.26
	enum class GpuTransfer : uint8_t {
		// CPU to GPU: a buffer or texture upload from a transfer buffer.
		Upload,
		// GPU to CPU: a buffer or texture copy into a transfer buffer the CPU
		// maps afterwards.
		Download,
		// The CPU blocked on the device: a fence wait or a wait for idle.
		Wait,
	};

	// Totals for one frame, of one source or of everything.
	//
	// @since v0.26
	struct GpuTrafficFrame {
		uint64_t UploadBytes = 0;
		uint64_t DownloadBytes = 0;
		// Microseconds the CPU spent inside recorded waits.
		uint64_t WaitMicroseconds = 0;
		uint32_t Uploads = 0;
		uint32_t Downloads = 0;
		uint32_t Waits = 0;

		bool Active() const {
			return Uploads + Downloads + Waits > 0;
		}
	};

	// One label's figures as of the newest closed frame.
	//
	// @since v0.26
	struct GpuTrafficSource {
		// Points into storage that lives for the process.
		std::string_view Name;
		// The newest closed frame.
		GpuTrafficFrame Last;
		// Sums since the last reset.
		GpuTrafficFrame Total;
		// Closed frames in a row, ending with the newest, that had traffic.
		uint32_t Streak = 0;
		uint32_t LongestStreak = 0;
		// Closed frames with any traffic since the last reset.
		uint32_t ActiveFrames = 0;
	};

	// A copy of the recorder's state for a panel to draw from.
	//
	// @since v0.26
	struct GpuTrafficSample {
		// Closed frames, oldest first, at most `GpuTraffic::HISTORY`.
		std::vector<GpuTrafficFrame> Frames;
		// Every label with traffic since the last reset, in first-seen order.
		std::vector<GpuTrafficSource> Sources;
		// Frames closed since the last reset; the denominator for
		// `ActiveFrames`.
		uint64_t ClosedFrames = 0;
	};

	// Process-wide transfer counters. Every member is thread-safe.
	//
	// @since v0.26
	class GpuTraffic {
	  public:
		static constexpr size_t MAXIMUM_SOURCES = 256;
		static constexpr size_t NAME_BYTES = 48;
		static constexpr size_t HISTORY = 600;
		static constexpr std::string_view OVERFLOW_LABEL = "(labels over the table)";

		// Turns recording on or off. Either edge clears every counter, so a
		// panel reopened later does not show a streak across the gap.
		static void SetEnabled(bool enabled);
		static bool IsEnabled();

		// Adds one transfer under `label`. `amount` is bytes for an upload or
		// download and microseconds for a wait. Ignored while disabled.
		static void Record(std::string_view label, GpuTransfer kind, uint64_t amount);

		// Closes the open frame. Ignored while disabled.
		static void EndFrame();

		// Copies the history and every source into `into`, reusing its storage.
		static void Read(GpuTrafficSample &into);

		// Zeroes every counter and the history. Interned names stay.
		static void Reset();
	};
}
