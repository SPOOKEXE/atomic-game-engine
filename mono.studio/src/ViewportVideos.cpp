#include "EditorState.hpp"
#include "WeatherAudio.hpp"

#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <studio/Editor.hpp>
#include <studio/Viewports.hpp>

// The videos of the interfaces Studio's viewports show.
//
// An edited document previews its videos in silence and is never written to. A
// Play viewport runs them as the client it stands for would, and the focused
// one is heard.

namespace studio {
	void Editor::PumpVideos(double seconds) {
		ENGINE_PROFILE_CAT("studio.videos", engine::core::ProfileCategory::Engine);
		State->Videos.Pump();
		++VideoPass;

		const bool audible = !Settings.Headless && !FactoryHost;
		const WorldId focused = ViewportWorld(FocusedViewport);
		for (size_t index = 0; index <= Extras.size(); ++index) {
			const WorldId world = ViewportOpen(index) ? ViewportWorld(index) : WorldId{};
			if (!world.IsValid() || ViewportGuiSourceFor(IsRunning(world), IsReplicaWorld(world)) ==
										ViewportGuiSource::None) {
				continue;
			}
			const bool playing = IsReplicaWorld(world);
			const bool held = playing && IsPaused(world);
			Universe->Enter(world, [&](engine::ecs::Store &store) {
				ViewportVideos &videos =
					State->VideoStages
						.try_emplace(
							store.Identity(),
							ViewportVideos{
								client::VideoStage(State->Videos.Worker()), Universe->NameOf(world)
							}
						)
						.first->second;
				// Two panels on one world share its videos.
				if (videos.Pass == VideoPass) {
					return;
				}
				videos.Pass = VideoPass;
				State->Videos.OpenNamed(store, {});
				if (!held) {
					videos.Stage.Advance(
						store,
						State->Videos.Catalogue(),
						seconds,
						playing ? client::VideoAuthority::Run : client::VideoAuthority::Edit
					);
				}

				const bool heard = audible && playing && !held && world == focused;
				if (heard && videos.Stage.WantsVoice()) {
					if (!WeatherAudio_) WeatherAudio_ = std::make_unique<WeatherAudio>();
					(void)WeatherAudio_->Open();
				}
				if (!WeatherAudio_ || !WeatherAudio_->Device) {
					return;
				}
				if (heard) {
					videos.Stage.SyncAudio(store, WeatherAudio_->Device->Mixer(), seconds);
				} else {
					videos.Stage.Silence(WeatherAudio_->Device->Mixer());
				}
			});
		}

		engine::audio::AudioMixer *mixer =
			WeatherAudio_ && WeatherAudio_->Device ? &WeatherAudio_->Device->Mixer() : nullptr;
		std::erase_if(State->VideoStages, [&](auto &entry) {
			ViewportVideos &videos = entry.second;
			if (videos.Pass == VideoPass) {
				return false;
			}
			const bool closed = videos.Stage.Clear(mixer) || mixer == nullptr;
			(void)videos.Stage.Upload(State->Renderer, videos.Owner);
			return closed;
		});
	}

	bool Editor::UploadVideos(const engine::ecs::Store &store) {
		const auto found = State->VideoStages.find(store.Identity());
		return found != State->VideoStages.end() &&
			   found->second.Stage.Upload(State->Renderer, found->second.Owner);
	}
}
