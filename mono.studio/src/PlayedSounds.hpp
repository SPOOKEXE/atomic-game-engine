#pragma once

// What Studio has decoded of its documents' `Sound`s, and the voices of the one
// world its focused viewport hears. The output device is `WeatherAudio`'s.

#include <engine/audio/Device.hpp>
#include <engine/core/types/CFrame.hpp>

#include <client/Sounds.hpp>
#include <cstdint>
#include <span>
#include <unordered_map>

namespace studio {
	struct PlayedSounds {
		client::SoundCatalogue Catalogue;
		// By `Store::Identity`. More than one only while a world that stopped
		// being heard still has nodes to take down.
		std::unordered_map<uint64_t, client::SoundStage> Stages;

		// Decodes a sound and registers it under its content name.
		//
		// @return Bytes of samples held, or 0 for what is not audio.
		size_t Add(engine::core::Name name, std::span<const std::byte> bytes);

		// Tells a world how long every known sound is, so its positions run with
		// or without a device.
		void Learn(engine::ecs::Store &store);

		// Whether a world plays a sound there are samples for.
		bool WantsDevice(engine::ecs::Store &store) const;

		// Makes the mixer sound like this world, and no other, heard from `camera`
		// unless the world names a listener of its own, which faces as the camera does.
		void
		Sync(engine::ecs::Store &store, engine::audio::Device &device, const engine::core::CFrame &camera);

		// Stops every world but the one `heard` names, and all of them for 0.
		void Silence(engine::audio::AudioMixer &mixer, uint64_t heard = 0);
	};
}
