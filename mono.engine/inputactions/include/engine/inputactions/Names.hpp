#pragma once

// What a person reads for actions and controls, in the language of the world's viewer.
//
// The words are the `LocalizationTable`s' that every label uses. A name is looked up as a
// label's text is, by the text itself, so a table that has `Jump` once has it for the
// button, the prompt and the controls page. Two actions that read alike in one language
// and not in another are told apart by a key.
//
// @tier L8 · shared

#include <engine/inputactions/Control.hpp>
#include <engine/inputactions/Map.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace engine::ecs {
	class Store;
}

namespace engine::gui {
	class LocalizationCatalogue;
}

namespace engine::inputactions {

	// What comes before an action's own name in the key of its display name:
	// `input.Jump`.
	inline constexpr std::string_view ACTION_NAME_KEY = "input.";

	// The names for one world's viewer, by the tables as they were when it was made. Cheap
	// to make again.
	//
	// @since v0.28
	class InputNames {
	  public:
		// The names as the world's viewer reads them.
		explicit InputNames(ecs::Store &store);

		// An action's display name, or its own name without one.
		std::string Action(const ActionDefinition &action) const;
		// The heading an action is under, or empty.
		std::string Category(const ActionDefinition &action) const;
		// A control, such as `Left Stick`.
		std::string Control(ControlId control) const;
		// A binding's controls with its modifiers, as `DisplayOf` puts them together.
		std::string Binding(const BindingDefinition &binding) const;

		// Differs when a name may read differently: another language, or another table.
		uint64_t Revision() const;

	  private:
		std::string Text(std::string_view key, std::string_view source) const;

		std::shared_ptr<const gui::LocalizationCatalogue> Words;
		std::string Locale;
	};
}
