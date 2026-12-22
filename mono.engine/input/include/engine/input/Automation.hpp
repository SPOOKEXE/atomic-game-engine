#pragma once

// Emulated input as the events a platform sends.
//
// `AutomationDriver` takes what a world's scripts queued in `scene::AutomationState`
// and hands the host one SDL event at a time, for the translator it already has. The
// control tools build their events here too, so an emulated key is the same key
// whoever asked for it. Nothing here reaches the operating system.
//
// @tier L12 · client

#include <engine/core/types/Vector2.hpp>
#include <engine/scene/characters/InputAutomation.hpp>

#include <SDL3/SDL_events.h>

#include <cstdint>
#include <functional>
#include <string_view>

namespace engine::input {

	// Where emulated events land.
	//
	// @since v0.28
	struct AutomationSurface {
		// The window they say they came from, or zero without one.
		uint32_t Window = 0;
		// The size of the screen, in the pixels a pointer is in.
		core::Vector2 Size;
	};

	// Whether the platform has a key by this name.
	bool KnowsKey(std::string_view name);

	// Builds the event a mouse or a keyboard would have sent.
	//
	// @param pointer Where the pointer is. A move changes it.
	// @param[out] event Text points into `input`, which has to outlive it.
	// @return False for a key or button the platform has no name for, and for a
	//         gamepad, which `AutomationDriver` builds because it owns the pad.
	bool BuildAutomationEvent(
		const scene::InputAutomationEvent &input,
		const AutomationSurface &surface,
		core::Vector2 &pointer,
		SDL_Event &event
	);

	// Builds the event a touch screen would have sent. A `Tap` is its down.
	void BuildAutomationTouch(
		const scene::TouchAutomationEvent &input, const AutomationSurface &surface, SDL_Event &event
	);

	// Feeds one world's emulated input to a host, for as long as that world is played.
	//
	// @since v0.28
	class AutomationDriver {
	  public:
		// What the host does with the events.
		struct Sink {
			// Takes one event, as `Translator::HandleSyntheticEvent` does.
			std::function<void(const SDL_Event &)> Feed;
			// Lets go of every emulated key, button and finger at once, as
			// `Translator::CancelSyntheticInput` does.
			std::function<void()> Cancel;
		};

		// Runs one input frame. Call it on the world in front, once per frame, before
		// the world reads its input.
		//
		// @param pointer Where the host's pointer is now.
		// @param blocked Why scripts may not drive, or `None`.
		// @return How many events were fed.
		size_t Drive(
			ecs::Store &store,
			const AutomationSurface &surface,
			core::Vector2 pointer,
			scene::AutomationRefusal blocked,
			const Sink &sink
		);

		// Ends it for a world that is no longer in front, or is about to go.
		void Leave(ecs::Store &store, const Sink &sink);

		// The same for a world that is already gone.
		void Leave(const Sink &sink);

	  private:
		void Pad(const scene::InputAutomationEvent &input, const Sink &sink);
		void LetGo(const Sink &sink);

		// The world whose withdrawals `SeenWithdrawals` counts.
		uint64_t World = 0;
		uint64_t SeenWithdrawals = 0;
		bool PadConnected = false;
	};
}
