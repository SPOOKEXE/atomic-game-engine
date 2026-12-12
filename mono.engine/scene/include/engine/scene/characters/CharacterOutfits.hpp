#pragma once

// The outfit presets built into the engine, and the row a character wears one in.
//
// A preset is four body colours and at most one simple accessory made of a
// single part, attached through `EquipAccessory` like any other. The table is
// compiled in: a world needs no content to dress a character, and a preset name
// is what crosses a file or the wire (`CharacterOutfit::Preset`), never an index.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Color3.hpp>

#include <cstdint>
#include <span>
#include <string_view>

namespace engine::scene {

	// The single-part accessory a preset may add.
	//
	// @since v0.26
	enum class OutfitAccessory : uint8_t {
		None,
		// A flat cap on top of the head.
		Cap,
		// A taller rounded-off block over the head.
		Helmet,
		// A pack on the torso's back.
		Backpack,
		// A strip across the front of the head.
		Visor,
		// A band around the top of the torso.
		Scarf,
	};

	// One built-in outfit.
	//
	// @since v0.26
	struct OutfitPreset {
		// The name scripts, `StarterPlayer.CharacterOutfit` and saves use.
		std::string_view Name;
		core::Color3 Head;
		core::Color3 Torso;
		core::Color3 Arms;
		core::Color3 Legs;
		OutfitAccessory Accessory = OutfitAccessory::None;
		// The accessory's colour. Unused without one.
		core::Color3 AccessoryColour;
	};

	// The preset a character falls back to and a new `StarterPlayer` names.
	inline constexpr std::string_view DEFAULT_OUTFIT = "Default";

	// Which preset a character model was dressed in. Saved and replicated as
	// text, so a client and a later build both read the name.
	//
	// @since v0.26
	struct CharacterOutfit {
		core::Name Preset;
	};

	// Every built-in preset, `Default` first.
	std::span<const OutfitPreset> OutfitPresets();

	// The preset called `name`, or null.
	const OutfitPreset *FindOutfit(std::string_view name);
}
