#include <engine/core/Locale.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Binding.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Localization.hpp>
#include <engine/gui/TextResolution.hpp>
#include <engine/gui/Typing.hpp>

#include <algorithm>
#include <span>

namespace engine::gui {
	namespace {
		// `AutoLocalize` and the nearest root table, over every ancestor.
		LocalizationScope ScopeOver(const ecs::Store &store, ecs::Entity instance) {
			LocalizationScope found;
			for (ecs::Entity at = instance; at != ecs::NULL_ENTITY; at = store.ParentOf(at)) {
				const LocalizationScope *scope = store.Get<LocalizationScope>(at);
				if (scope == nullptr) continue;
				found.AutoLocalize = found.AutoLocalize && scope->AutoLocalize;
				if (found.RootLocalizationTable == ecs::NULL_ENTITY)
					found.RootLocalizationTable = scope->RootLocalizationTable;
			}
			return found;
		}

		// The catalogue holding this label's message, or null when its text is
		// shown as written. The ancestors are only walked for a label some table
		// could translate.
		const LocalizationCatalogue *CatalogueFor(
			const ecs::Store &store,
			ecs::Entity instance,
			core::Name key,
			std::string_view text,
			const LocalizationCatalogue &world
		) {
			const bool keyed = key.IsValid();
			const bool worldHolds = keyed || world.HasSource(text);
			if (!keyed && (text.empty() || store.Has<Entry>(instance))) return nullptr;
			if (!world.HasRoots()) {
				const bool shown = keyed || (worldHolds && ScopeOver(store, instance).AutoLocalize);
				return shown ? &world : nullptr;
			}
			const LocalizationScope scope = ScopeOver(store, instance);
			if (!keyed && !scope.AutoLocalize) return nullptr;
			const LocalizationCatalogue *root = world.Root(scope.RootLocalizationTable);
			if (root != nullptr && (keyed ? root->HasKey(key.Text()) : root->HasSource(text))) return root;
			return worldHolds ? &world : nullptr;
		}

		void AddArguments(const LabelLocalizationArguments &arguments, LocalizedMessage &message) {
			const size_t count = std::min<size_t>(arguments.Count, arguments.Values.size());
			for (const LabelLocalizationArgument &argument : std::span(arguments.Values).first(count)) {
				if (!argument.Name.IsValid()) continue;
				LocalizedArgument resolved;
				resolved.Name = argument.Name;
				resolved.Type = argument.Type;
				resolved.Value = argument.String;
				resolved.Number = argument.Number;
				resolved.UnixSeconds = argument.UnixSeconds;
				if (!message.AddArgument(std::move(resolved))) break;
			}
		}
	}

	bool LocalizesOwnText(const ecs::Store &store, ecs::Entity instance) {
		return !store.Has<Entry>(instance) && ScopeOver(store, instance).AutoLocalize;
	}

	const LocalizationCatalogue *
	RootCatalogue(const ecs::Store &store, ecs::Entity instance, const LocalizationCatalogue &world) {
		if (!world.HasRoots()) return nullptr;
		return world.Root(ScopeOver(store, instance).RootLocalizationTable);
	}

	std::string ResolveText(
		const ecs::Store &store,
		ecs::Entity instance,
		const Label &label,
		const TextResolutionRequest &request,
		bool *rightToLeft
	) {
		if (rightToLeft != nullptr) *rightToLeft = false;
		std::string text = label.Text;
		if (request.Catalogue != nullptr) {
			const LabelPresentation *presentation = store.Get<LabelPresentation>(instance);
			const core::Name key = presentation != nullptr ? presentation->LocalizationKey : core::Name();
			if (const LocalizationCatalogue *catalogue =
					CatalogueFor(store, instance, key, label.Text, *request.Catalogue);
				catalogue != nullptr) {
				LocalizedMessage message;
				message.Key = key;
				message.Source = label.Text;
				if (const auto *arguments = store.Get<LabelLocalizationArguments>(instance);
					arguments != nullptr)
					AddArguments(*arguments, message);
				std::string_view locale;
				text = catalogue->Resolve(
					message, request.Locale, request.StudioMissingLocalizationMarker, &locale
				);
				if (rightToLeft != nullptr) *rightToLeft = core::LocaleIsRightToLeft(locale);
			}
		}
		return TextWithComposition(store, instance, BoundText(store, instance, text));
	}
}
