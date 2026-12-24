#pragma once

// One person's changes to a map: other controls for an action, and the
// accessibility settings every map honours.
//
// **A profile is laid over the definition and compiled with it**, so the
// evaluator knows nothing of profiles and a rebound action is evaluated exactly
// as an authored one. What a person changed for one model of pad is laid over what
// they changed for every device while they play with that model. It holds only what
// differs, by stable names, and belongs to the person: it is never saved with a game,
// replicated or recorded.
//
// @tier L8 · shared

#include <engine/inputactions/Device.hpp>
#include <engine/inputactions/Map.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::inputactions {

	// The most overrides and toggles one profile holds.
	inline constexpr size_t MAXIMUM_OVERRIDES = 4096;

	// Other controls for one binding of one action.
	//
	// The binding's shape, processors and interaction stay the author's: a person
	// chooses what to press, not what pressing means.
	//
	// @since v0.28
	struct BindingOverride {
		// The action's name, as the map had it when this was saved.
		std::string Action;
		// The binding's id inside the action.
		std::string Binding;
		// Control paths in the shape's order. All empty unbinds it.
		std::vector<std::string> Controls;
		// Controls that must be held with it.
		std::vector<std::string> Modifiers;

		// Whether two overrides are the same.
		bool operator==(const BindingOverride &) const = default;
	};

	// What a person needs changed about every map.
	//
	// @since v0.28
	struct Accessibility {
		// Actions that turn on with one press and off with the next. Honoured only
		// where the author marked the action toggleable.
		std::vector<std::string> Toggles;
		// Uses the right stick wherever a map says left, and the other way round.
		bool SwapSticks = false;
		// Below this a stick reads as centred. Negative keeps the author's.
		float StickDeadzone = -1.0f;
		// Multiplies stick and pointer motion.
		//@{
		float StickSensitivity = 1.0f;
		float MouseSensitivity = 1.0f;
		//@}
		// Turns up into down for a look with the stick or the mouse.
		//@{
		bool InvertStickY = false;
		bool InvertMouseY = false;
		//@}
		// Stretches every hold, tap and multi-tap window.
		float HoldScale = 1.0f;
		// Stretches the delay and the interval of every repeat.
		float RepeatScale = 1.0f;
		// A modifier that is tapped alone counts as held until the chord it is for has
		// been pressed and let go, or until it is tapped again.
		bool StickyModifiers = false;
		// How long after it is let go a modifier still counts for a chord, in simulation
		// time, for a person who cannot hold two controls at once. Zero wants them
		// together.
		float ChordSeconds = 0.0f;
		// Multiplies the strength of every rumble, up to 1. Zero turns rumble off.
		float RumbleStrength = 1.0f;
		// The controls of a touch screen: how large they are, how solid, and whether left
		// and right are changed over.
		//@{
		float TouchScale = 1.0f;
		float TouchOpacity = 1.0f;
		bool TouchMirrored = false;
		//@}

		// Whether two settings are the same.
		bool operator==(const Accessibility &) const = default;
	};

	// Whether every control an override names is on a gamepad or a joystick, which is what
	// one kept for a model of pad must be. One that unbinds names none.
	bool IsForPads(const BindingOverride &changed);

	// The most models of pad one profile has rows for.
	inline constexpr size_t MAXIMUM_PAD_MODELS = 64;

	// What a person needs changed about one model of pad. A setting that is not here is
	// the one in `Accessibility`.
	//
	// @since v0.28
	struct PadSettings {
		// As the ones of these names in `Accessibility`.
		//@{
		std::optional<bool> SwapSticks;
		std::optional<float> StickDeadzone;
		std::optional<float> StickSensitivity;
		std::optional<bool> InvertStickY;
		std::optional<float> RumbleStrength;
		//@}

		// The settings with these laid over them.
		Accessibility Over(Accessibility access) const;

		// Whether two are the same.
		bool operator==(const PadSettings &) const = default;
	};

	// What a person changed for one model of pad.
	//
	// @since v0.28
	struct PadProfile {
		// Which model, as `ModelOf` has it.
		std::string Model;
		// What a person reads for it.
		std::string Name;
		// Changed bindings, each of which counts instead of the one for every pad.
		std::vector<BindingOverride> Overrides;
		// Changed settings.
		PadSettings Settings;

		// Whether two are the same.
		bool operator==(const PadProfile &) const = default;
	};

	// Turns a path on one stick into the same one on the other, and leaves the rest.
	void SwapStick(std::string &path);

	// Puts every setting inside its range, and the toggles in order.
	Accessibility ClampAccessibility(Accessibility access);

	// Everything one person changed about one map.
	//
	// @since v0.28
	struct InputProfile {
		// The file schema this build reads.
		static constexpr uint32_t VERSION = 1;

		// The map it was saved against.
		//@{
		std::string MapName;
		std::string Signature;
		//@}
		// Changed bindings.
		std::vector<BindingOverride> Overrides;
		// Settings for every action.
		Accessibility Access;
		// What is different on one model of pad.
		std::vector<PadProfile> Pads;

		// The row of a model, or null.
		const PadProfile *PadOf(std::string_view model) const;
		// The row of a model, made if there is none.
		//
		// @return Null for text that is no model, and once every row is taken.
		PadProfile *EditPad(std::string_view model, std::string_view name);
		// This profile as it counts on one model of pad, with no rows of its own for any.
		InputProfile For(std::string_view model) const;

		// The three below work on the overrides for every device, or on those of one
		// model when it is named.

		// The override of a binding, or null.
		const BindingOverride *
		Find(std::string_view action, std::string_view binding, std::string_view model = {}) const;
		// Replaces or adds an override. A model needs its row first, from `EditPad`.
		void Set(BindingOverride changed, std::string_view model = {});
		// Puts a binding back to the author's, or to the one for every device.
		//
		// @return Whether there was an override.
		bool Reset(std::string_view action, std::string_view binding, std::string_view model = {});
		// Drops the rows that change nothing.
		void Tidy();

		// Whether two profiles are the same.
		bool operator==(const InputProfile &) const = default;
	};

	// An override no binding takes, and why. It stays in the profile.
	//
	// @since v0.28
	struct OrphanedOverride {
		// Which override, by its place in the profile.
		size_t Index = 0;
		// What a person reads about it.
		std::string Reason;
	};

	// Reads a profile. A row that does not make sense is skipped and named; only
	// text that is not a profile at all is refused.
	std::optional<InputProfile> ParseProfile(std::string_view source, std::vector<MapIssue> &issues);

	// The profile's text.
	std::string WriteProfile(const InputProfile &profile);

	// Lays a profile over a normalized map, giving one `Plan` compiles. An action's
	// aliases are followed. A binding a person cleared has empty controls.
	//
	// @param orphans What found no home, in profile order.
	MapDefinition ApplyProfile(
		const MapDefinition &map, const InputProfile &profile, std::vector<OrphanedOverride> &orphans
	);

	// Two bindings one control would drive.
	//
	// @since v0.28
	struct BindingConflict {
		// The control they share.
		std::string Control;
		// The binding of the action asked about, or the first by map order.
		//@{
		std::string Action;
		std::string Binding;
		//@}
		// The other one.
		//@{
		std::string OtherAction;
		std::string OtherBinding;
		//@}
		// Whether both would answer one press at once. Otherwise something tells
		// them apart: contexts that are not live together, a modifier, a different
		// interaction, or both leaving the control alone.
		bool Hard = false;

		// Whether two conflicts are the same.
		bool operator==(const BindingConflict &) const = default;
	};

	// The most conflicts one search reports.
	inline constexpr size_t MAXIMUM_CONFLICTS = 1024;

	// Every pair of bindings of different actions that share a control, hard ones
	// first.
	//
	// @param action Only pairs with this action, or empty for all.
	std::vector<BindingConflict> FindConflicts(const MapDefinition &map, std::string_view action = {});
}
