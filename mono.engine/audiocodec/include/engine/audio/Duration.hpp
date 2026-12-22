#pragma once

// How long an audio file plays, without decoding it.
//
// A server holds the clips its world plays and never mixes them. It needs their
// lengths, to say where a sound is and when it ends.
//
// @tier L8 · shared

#include <cstddef>
#include <optional>
#include <span>

namespace engine::audio {

	// The length of a WAV or MPEG file in seconds at its own speed, read from its
	// headers. Equal to the decoded length, except that a stream cut from a
	// longer one may lose its first frames in the decode and not here.
	//
	// @return Nothing for a file `DecodeWav` and `DecodeMp3` would refuse for its
	//         structure, and for one with no samples.
	std::optional<double> AudioSeconds(std::span<const std::byte> bytes);
}
