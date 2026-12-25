#pragma once

// Reads the curves of `Sequence.hpp` from bytes a file or another machine wrote.
//
// @tier L1 · shared

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/types/Sequence.hpp>

#include <cstddef>
#include <cstdint>

namespace engine::core {
	// Reads a curve: a count, then that many keypoints.
	//
	// **A count the bytes left cannot hold fails at once**, because looping on it
	// is four billion rounds for four bytes. Keypoints past the capacity are read
	// and dropped, so a curve from a build with a higher cap still loads and what
	// follows it is read from its own place.
	//
	// @param reader   The bytes. Failed when the count is a lie.
	// @param sequence What to read into. Emptied first.
	// @param bytes    How long one keypoint is.
	// @param next     Reads one keypoint and returns it.
	template <class Sequence, class Next>
	void ReadKeypoints(ByteReader &reader, Sequence &sequence, size_t bytes, const Next &next) {
		sequence = Sequence{};
		const uint32_t count = reader.ReadUInt32();
		if (count > reader.Remaining() / bytes) {
			reader.Fail();
			return;
		}
		for (uint32_t index = 0; index < count; index++)
			(void)sequence.Add(next());
		// The curve loads shorter than it was saved and looks subtly wrong, with
		// nothing else to tie it to the load.
		if (sequence.Count < count)
			ENGINE_WARN(
				"a saved curve of {} keypoints is past this build's capacity; {} were dropped",
				count,
				count - sequence.Count
			);
	}
}
