#pragma once

// Which key asks for which action. The desktop's table is in `ActionBindings.cpp`. A page has its own
// in `platform/web/ActionBindings.cpp`, because the browser acts on the function keys itself.

#include <SDL3/SDL_keycode.h>

#include <client/Actions.hpp>
#include <span>
#include <string_view>

namespace client {

	struct ActionBinding {
		client::Action Bound;
		SDL_Keycode Key;
		std::string_view Display;
		// Read only while `SetProfilerKeys` says so, for a key games use.
		bool ProfilerOnly = false;
	};

	// The one table of this program that names a key. Everything else asks for
	// an action, which is what makes rebinding a table edit rather than a
	// search. `input::KeyOf` is the only other place an `SDLK_` appears, and it
	// answers a different question: what a script sees.
	std::span<const ActionBinding> ActionBindings();
}
