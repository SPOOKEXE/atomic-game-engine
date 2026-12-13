#pragma once

// Which language a person reads, and the service scripts ask about it.
//
// `LocalizationService.LocaleId` belongs to one viewer: each client and each
// Studio viewport has its own, and it is never saved or sent as a property. The
// client reports it to the server, which stores it on that person's `Player`.
// Looking a message up is `gui/Localization.hpp`, which this module never
// links.
//
// @tier L7 · shared
// @since v0.27

#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>

#include <string>
#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// What a world with no viewer answers, and what a table is written in when
	// its author does not say.
	inline constexpr std::string_view DEFAULT_LOCALE = "en";

	// On `LocalizationService`, in a world somebody is looking at.
	struct LocalizationViewer {
		// The locale the interface is shown in. A canonical tag.
		std::string LocaleId{DEFAULT_LOCALE};
		// The locale the operating system asked for. A canonical tag.
		std::string SystemLocaleId{DEFAULT_LOCALE};
	};

	// On a `Player`: the locale that person's client reported. Present on the
	// server and, for its own player, on a client. Other clients are not told.
	struct PlayerLocale {
		// A canonical tag.
		std::string LocaleId;
	};

	// On a `LocalizationTable` whose source text is not in `DEFAULT_LOCALE`.
	struct LocalizationSource {
		// The locale the table's `Source` column is written in.
		std::string LocaleId{DEFAULT_LOCALE};
	};

	// The world's `LocalizationService`, or null before `InstallServices`.
	ecs::Entity LocalizationServiceOf(const ecs::Store &store);

	// Gives the world a viewer, or updates what the operating system asked for.
	// A viewer who has not chosen a locale follows the system one.
	//
	// @param system Any accepted spelling. `DEFAULT_LOCALE` when it is not a
	//               locale.
	// @return False when the world has no `LocalizationService` yet, as a replica
	//         has not before its first snapshot.
	bool InstallLocalizationViewer(ecs::Store &store, std::string_view system);

	// The locale this world is shown in. `DEFAULT_LOCALE` with no viewer.
	std::string ViewerLocale(const ecs::Store &store);

	// Changes the locale this world is shown in.
	//
	// @param locale Any accepted spelling.
	// @return False with no viewer, or when it is not a locale.
	bool SetViewerLocale(ecs::Store &store, std::string_view locale);

	// Stores what a person's client reported. The text is untrusted.
	//
	// @return False when it is not a locale, or `player` is not a `Player`.
	bool SetPlayerLocale(ecs::Store &store, ecs::Entity player, std::string_view locale);

	// The components above. Called by `RegisterSceneComponents`.
	void RegisterLocalizationComponents();

	// The properties of `LocalizationService`, `Player.LocaleId` and
	// `LocalizationTable.SourceLocaleId`. Called while the service classes are
	// registered.
	void RegisterLocalizationProperties(ecs::ClassId player);
}
