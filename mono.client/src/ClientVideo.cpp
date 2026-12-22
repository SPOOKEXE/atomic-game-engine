#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <client/Client.hpp>

// Where the client's worlds meet `client/Videos.hpp`.

namespace client {
	void Client::AdvanceVideos(double seconds) {
		ENGINE_PROFILE_CAT("client.videos", engine::core::ProfileCategory::Engine);
		Videos.Pump();
		for (const engine::core::Name name : Videos.TakeReleased())
			ForgetRequest(name);

		const engine::audio::AudioFormat format = Sound ? Sound->Format() : engine::audio::AudioFormat{};
		engine::audio::AudioMixer *mixer = Sound ? &Sound->Mixer() : nullptr;
		const auto advance = [&](engine::world::WorldId id, bool heard) {
			if (!id.IsValid()) return;
			VideoStage &stage = VideoStages.try_emplace(id.Index, Videos.Worker()).first->second;
			Universe_->Enter(id, [&](engine::ecs::Store &store) {
				Videos.OpenNamed(store, format);
				stage.Advance(store, Videos.Catalogue(), seconds);
				if (heard && mixer) stage.SyncAudio(store, *mixer, seconds);
			});
		};
		const engine::world::WorldId successor = PortalNext ? PortalNext->World : engine::world::WorldId{};

		std::erase_if(VideoStages, [&](auto &entry) {
			const engine::world::WorldId world{entry.first};
			if (world == Replicated || world == successor ||
				std::find(Simulated.begin(), Simulated.end(), world) != Simulated.end())
				return false;
			return entry.second.Clear(mixer) || mixer == nullptr;
		});

		for (const engine::world::WorldId id : Simulated)
			advance(id, true);
		if (ReportedJoin) advance(Replicated, true);

		// A world seen through a portal before the player is in it plays
		// without being heard, as its other sounds do.
		if (successor != Replicated) advance(successor, false);
	}

	bool Client::UploadVideos(engine::world::WorldId world, engine::core::Name owner) {
		const auto stage = VideoStages.find(world.Index);
		return stage != VideoStages.end() && stage->second.Upload(Renderer, owner);
	}
}
