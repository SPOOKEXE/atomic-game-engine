#include <engine/ecs/Store.hpp>
#include <engine/gui/Video.hpp>

#include <string>

namespace engine::gui {

	core::Name VideoTextureName(ecs::Entity instance) {
		return core::Name(std::string(VIDEO_TEXTURE_PREFIX) + std::to_string(instance.Id));
	}

	void ReportVideo(ecs::Store &store, ecs::Entity instance, VideoEventKind kind, core::Name video) {
		if (store.Resource<VideoEvents>() == nullptr) store.SetResource(VideoEvents{});
		VideoEvents &events = *store.ResourceMutable<VideoEvents>();
		if (events.Log.size() >= VideoEvents::MAXIMUM) events.Log.pop_front();
		events.Log.push_back({events.NextSequence++, instance, kind, video});
	}

	std::vector<VideoEvent> TakeVideoEvents(const ecs::Store &store, uint64_t &cursor) {
		std::vector<VideoEvent> out;
		const VideoEvents *events = store.Resource<VideoEvents>();
		if (events == nullptr) return out;
		for (const VideoEvent &event : events->Log) {
			if (event.Sequence >= cursor) out.push_back(event);
		}
		cursor = events->NextSequence;
		return out;
	}

	uint64_t FirstVideoEvent(const ecs::Store &store) {
		const VideoEvents *events = store.Resource<VideoEvents>();
		return events == nullptr ? 1 : events->NextSequence;
	}
}
