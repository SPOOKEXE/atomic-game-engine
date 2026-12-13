#pragma once

// `LocalizationService`'s methods, the `Translator` they hand out, and a
// `LocalizationTable`'s own.
//
//     local service = game:GetService("LocalizationService")
//     local translator = service:GetTranslatorForPlayerAsync(player)
//     label.Text = translator:FormatByKey("shop.price", { count = 3 })
//
// A `Translator` is fixed to one locale and reads the world's tables when it is
// asked, so one kept for the length of a game follows an edited table. The
// methods named `Async` answer at once; the names are the ones a ported script
// calls.
//
// @tier L9 · shared
// @since v0.27

#include <span>
#include <string>

namespace engine::script {
	struct InstanceMethod;

	// What a `Translator` instance holds. Made for one run and never saved.
	struct Translator {
		// A canonical tag.
		std::string LocaleId;
	};

	// Most translators one world holds, one for each locale asked for.
	inline constexpr size_t MAXIMUM_TRANSLATORS = 256;

	// Registers `Translator`'s component.
	void RegisterLocalizationServiceComponents();

	// Registers the `Translator` class.
	void RegisterTranslatorClass();

	// `LocalizationService`, `Translator` and `LocalizationTable` methods, which
	// both VMs install.
	std::span<const InstanceMethod> LocalizationInstanceMethods();
}
