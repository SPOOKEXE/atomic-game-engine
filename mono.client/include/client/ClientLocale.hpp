#pragma once

// Which locale this client shows its interface in.
//
// There are three voices: the operating system, the player's choice (a flag,
// `--locale` or the settings menu) and a LocalScript writing
// `LocalizationService.LocaleId`. The choice wins over the system, and the
// latest of choice and script wins over the other.
//
// @tier L13 · client

#include <engine/world/World.hpp>

#include <string>
#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace client {

	// The canonical tag of a platform's language and country codes.
	//
	// @param country Empty or null when the platform gives none.
	// @return `scene::DEFAULT_LOCALE` when they do not make a locale.
	std::string LocaleFromPlatform(const char *language, const char *country);

	// The first locale the operating system asks for. Needs SDL started.
	std::string PlatformLocale();

	// Keeps the shown world's `LocalizationService` and the player's choice the
	// same.
	class LocaleFollower {
	  public:
		// Applies the choice to the world, or takes the choice a script made in
		// it since the last call.
		//
		// @param choice A canonical tag, or empty to follow the system.
		// @param system A canonical tag.
		// @return The locale the world shows, or an empty string when it has no
		//         `LocalizationService`.
		std::string Follow(
			engine::ecs::Store &store,
			engine::world::WorldId world,
			std::string &choice,
			std::string_view system
		);

	  private:
		engine::world::WorldId World;
		std::string Shown;
	};
}
