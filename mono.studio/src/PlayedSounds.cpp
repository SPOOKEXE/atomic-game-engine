#include "PlayedSounds.hpp"

#include "EditorState.hpp"
#include "WeatherAudio.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Sounds.hpp>

#include <studio/Editor.hpp>
#include <studio/Viewports.hpp>

namespace studio {
	size_t PlayedSounds::Add(engine::core::Name name, std::span<const std::byte> bytes) {
		ENGINE_PROFILE_CAT("audio decode", engine::core::ProfileCategory::Assets);
		const std::optional<engine::audio::SampleBuffer> samples = client::DecodeAudio(bytes);
		if (!samples) return 0;
		// The format Studio opens its device in.
		auto ready = std::make_shared<const engine::audio::SampleBuffer>(
			samples->ConvertTo(engine::audio::AudioFormat{})
		);
		const size_t held = ready->Data().size_bytes();
		return Catalogue.Add(name, std::move(ready)) ? held : 0;
	}

	void PlayedSounds::Learn(engine::ecs::Store &store) {
		engine::scene::PublishSoundLengths(store, Catalogue.Lengths());
	}

	bool PlayedSounds::WantsDevice(engine::ecs::Store &store) const {
		bool wanted = false;
		store.Each<const engine::scene::Sound>([&](engine::ecs::Entity sound, const engine::scene::Sound &) {
			wanted = wanted || (engine::scene::SoundPlaying(store, sound) &&
								Catalogue.Find(engine::scene::HeardSound(store, sound).SoundId));
		});
		return wanted;
	}

	void PlayedSounds::Sync(
		engine::ecs::Store &store, engine::audio::Device &device, const engine::core::CFrame &camera
	) {
		Silence(device.Mixer(), store.Identity());
		Stages[store.Identity()].Sync(
			store,
			device.Mixer(),
			Catalogue,
			client::ResolveListener(store, camera.Position),
			device.Format().SampleRate,
			camera.RightVector()
		);
	}

	void PlayedSounds::Silence(engine::audio::AudioMixer &mixer, uint64_t heard) {
		std::erase_if(Stages, [&](auto &entry) {
			if (entry.first == heard) return false;
			entry.second.Clear(mixer);
			return entry.second.PendingCloses() == 0;
		});
	}

	void Editor::PumpSounds() {
		ENGINE_PROFILE_CAT("studio.sounds", engine::core::ProfileCategory::Audio);
		if (!Universe) return;
		EachOpenWorld([this](engine::ecs::Store &store) { State->Sounds.Learn(store); });

		const WorldId shown = ViewportWorld(FocusedViewport);
		const bool heard = !Settings.Headless && !FactoryHost && shown.IsValid() &&
						   (RunOf(shown) || RunForReplica(shown)) && !IsPaused(shown);
		if (heard) {
			const ViewportState *viewport = ExtraAt(FocusedViewport);
			const engine::core::CFrame listener = viewport ? viewport->Frame : CameraFrame;
			// A client's own world and not its authority's: it holds the server's sounds
			// and those its local scripts made.
			Universe->Enter(shown, [&](engine::ecs::Store &store) {
				// It asks every sound of the world, so not once there is a device.
				const bool open = WeatherAudio_ && WeatherAudio_->Device;
				if (!open && State->Sounds.WantsDevice(store)) {
					if (!WeatherAudio_) WeatherAudio_ = std::make_unique<WeatherAudio>();
					(void)WeatherAudio_->Open();
				}
				if (WeatherAudio_ && WeatherAudio_->Device)
					State->Sounds.Sync(store, *WeatherAudio_->Device, listener);
			});
		} else if (WeatherAudio_ && WeatherAudio_->Device) {
			State->Sounds.Silence(WeatherAudio_->Device->Mixer());
		}
	}
}
