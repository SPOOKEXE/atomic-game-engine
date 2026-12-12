#pragma once

// What passes between a `VideoFrame` and whoever plays it.
//
// `gui` decodes nothing. It emits an image command naming a texture that
// belongs to the element, and whoever plays the video keeps that texture up to
// date. The name never changes while the element lives, so a new picture is a
// texture update and the compiled draw list stays as it is. What the player
// reports for scripts goes the other way, through `VideoEvents`.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <deque>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::gui {

	// What every name `VideoTextureName` makes starts with.
	inline constexpr std::string_view VIDEO_TEXTURE_PREFIX = "video-frame://";

	// The texture a `VideoFrame` draws.
	//
	// Entity ids repeat between worlds, so a renderer holding several worlds
	// resolves the name under each world's own residency owner.
	//
	// @param instance The `VideoFrame`.
	// @return A name no content can carry.
	// @since v0.27
	core::Name VideoTextureName(ecs::Entity instance);

	// What a `VideoFrame` reported.
	enum class VideoEventKind : uint8_t {
		// The video arrived and its length and size are known.
		Loaded,
		// `Playing` became true.
		Played,
		// `Playing` became false before the end.
		Paused,
		// A looped video started again.
		DidLoop,
		// A video that does not loop reached its end.
		Ended,
	};

	// One report, in the order the player made it.
	struct VideoEvent {
		// Increases by one per event over the life of the world.
		uint64_t Sequence = 0;
		ecs::Entity Instance = ecs::NULL_ENTITY;
		VideoEventKind Kind = VideoEventKind::Loaded;
		// The video it is about, as `VideoFrame.Video` named it.
		core::Name Video;
	};

	// The latest reports of one world, as a resource.
	//
	// Viewer-local like the playback it describes: never saved, never
	// replicated, and absent on a server, which plays nothing. Runtimes read it
	// with a cursor, so each sees every event once.
	//
	// @since v0.27
	struct VideoEvents {
		// Events kept. A runtime further behind than this misses the oldest.
		static constexpr size_t MAXIMUM = 1024;

		std::deque<VideoEvent> Log;
		uint64_t NextSequence = 1;
	};

	// Adds a report to a world's `VideoEvents`, making the resource if needed.
	//
	// @since v0.27
	void ReportVideo(ecs::Store &store, ecs::Entity instance, VideoEventKind kind, core::Name video);

	// The events with a sequence at or after `cursor`, which then moves past
	// the newest.
	//
	// @since v0.27
	std::vector<VideoEvent> TakeVideoEvents(const ecs::Store &store, uint64_t &cursor);

	// The cursor that skips everything reported so far.
	//
	// @since v0.27
	uint64_t FirstVideoEvent(const ecs::Store &store);
}
