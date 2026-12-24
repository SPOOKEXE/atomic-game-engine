#include <engine/ecs/Store.hpp>
#include <engine/gui/Localization.hpp>
#include <engine/gui/WorldLocalization.hpp>
#include <engine/inputactions/Names.hpp>
#include <engine/scene/Localization.hpp>

#include <functional>

namespace engine::inputactions {

	InputNames::InputNames(ecs::Store &store) : Locale(scene::ViewerLocale(store)) {
		(void)gui::WorldLocalization(store);
		Words = store.Resource<gui::LocalizationCache>()->Catalogue;
	}

	std::string InputNames::Text(std::string_view key, std::string_view source) const {
		gui::LocalizedMessage message;
		const bool keyed = !key.empty() && Words->HasKey(key);
		if (!keyed && !Words->HasSource(source)) return std::string(source);
		if (keyed) message.Key = core::Name(key);
		message.Source = source;
		return Words->Resolve(message, Locale);
	}

	std::string InputNames::Action(const ActionDefinition &action) const {
		return Text(
			std::string(ACTION_NAME_KEY) + action.Name,
			action.DisplayName.empty() ? action.Name : action.DisplayName
		);
	}

	std::string InputNames::Category(const ActionDefinition &action) const {
		return action.Category.empty() ? std::string() : Text({}, action.Category);
	}

	std::string InputNames::Control(ControlId control) const {
		return Text({}, DisplayOf(control));
	}

	std::string InputNames::Binding(const BindingDefinition &binding) const {
		return DisplayOf(binding, [this](ControlId control) { return Control(control); });
	}

	uint64_t InputNames::Revision() const {
		return Words->Revision() ^ (std::hash<std::string>{}(Locale) * 0x9e3779b97f4a7c15ull);
	}
}
