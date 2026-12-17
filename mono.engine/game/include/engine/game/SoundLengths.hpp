#pragma once

// Fills `scene::SoundLengths` from the content a host holds.
//
// A server mixes nothing, and still has to know how long its clips are: it says
// when a sound ends, and scripts there read `TimeLength`.
//
// @tier L12 · shared

#include <cstddef>
#include <filesystem>

namespace engine::assets {
	class ChunkStore;
	class Manifest;
}

namespace engine::scene {
	struct SoundLengths;
}

namespace engine::game {

	// Records every sound in a content store's manifest, by its published name.
	// @return How many were recorded.
	size_t AddSoundLengthsFrom(
		scene::SoundLengths &into, const assets::ChunkStore &chunks, const assets::Manifest &manifest
	);

	// Where the sounds an engine package ships are, or where its build staged
	// them. The directory may be absent.
	std::filesystem::path PackagedAudioDirectory();

	// Records the WAV files an engine package ships in `directory`, under the
	// names a world uses for them: `audio/<file>.wav`.
	// @return How many were recorded, 0 for a directory that is not there.
	size_t AddPackagedSoundLengths(scene::SoundLengths &into, const std::filesystem::path &directory);
}
