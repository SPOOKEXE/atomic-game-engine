#include <engine/core/Clock.hpp>
#include <engine/core/Locale.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/ViewerLocale.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/scene/Localization.hpp>
#include <engine/scene/Services.hpp>

#include <SDL3/SDL_locale.h>
#include <SDL3/SDL_stdinc.h>

#include <client/Client.hpp>
#include <client/ClientLocale.hpp>

namespace client {
	std::string LocaleFromPlatform(const char *language, const char *country) {
		std::string tag = language != nullptr ? language : "";
		if (country != nullptr && country[0] != '\0') tag += std::string("-") + country;
		std::string locale = engine::core::NormalizeLocale(tag);
		return locale.empty() ? std::string(engine::scene::DEFAULT_LOCALE) : locale;
	}

	std::string PlatformLocale() {
		int count = 0;
		SDL_Locale **locales = SDL_GetPreferredLocales(&count);
		std::string first = locales != nullptr && count > 0
								? LocaleFromPlatform(locales[0]->language, locales[0]->country)
								: std::string(engine::scene::DEFAULT_LOCALE);
		SDL_free(locales);
		return first;
	}

	std::string LocaleFollower::Follow(
		engine::ecs::Store &store, engine::world::WorldId world, std::string &choice, std::string_view system
	) {
		const engine::ecs::Entity service = engine::scene::LocalizationServiceOf(store);
		if (service == engine::ecs::NULL_ENTITY) return {};
		// A row the world does not have yet, or lost to a fresh snapshot, says
		// nothing about what a script wants.
		const bool held = store.Has<engine::scene::LocalizationViewer>(service) && World == world;
		if (held) {
			const std::string now = engine::scene::ViewerLocale(store);
			if (now != Shown) choice = now;
		}
		(void)engine::scene::InstallLocalizationViewer(store, system);
		(void)engine::scene::SetViewerLocale(store, choice.empty() ? system : std::string_view(choice));
		World = world;
		Shown = engine::scene::ViewerLocale(store);
		return Shown;
	}

	void Client::SyncLocale(double nowSeconds) {
		const engine::world::WorldId world = InterfaceWorld();
		if (!world.IsValid() || Settings.PresentationSession != 0) return;
		const bool replica = ReportedJoin && world == Replicated;
		std::string shown;
		Universe_->Enter(world, [&](engine::ecs::Store &store) {
			shown = Locales.Follow(store, world, Settings.Locale, SystemLocale);
			if (replica || shown.empty()) return;
			// With no server there is nobody else to say it.
			if (const auto *local = store.Resource<engine::scene::LocalPlayer>(); local != nullptr)
				(void)engine::scene::SetPlayerLocale(store, local->Instance, shown);
		});
		if (!replica || Connection == nullptr || shown.empty() || shown == SentLocale) return;
		if (Connection->SendUser(engine::game::EncodeViewerLocale(shown), nowSeconds)) SentLocale = shown;
	}
}
