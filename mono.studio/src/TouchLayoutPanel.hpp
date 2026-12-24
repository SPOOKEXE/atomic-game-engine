#pragma once

// The Touch tab of the Input Actions panel: a map's touch controls on the screen of a
// device, moved with the mouse.
//
// A map says only what it changes of the engine's own controls, so an edit writes one
// row and leaves out what the row does not change.

#include "InputActionsPanel.hpp"

#include <engine/core/types/Vector2.hpp>
#include <engine/inputactions/Map.hpp>
#include <engine/inputactions/TouchLayout.hpp>

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace client {
	struct DevicePreset;
}

namespace studio {

	// One control as a device shows it.
	struct ShownTouchControl {
		// The row with everything the engine's own map says under it.
		engine::inputactions::TouchControlDefinition Definition;
		engine::inputactions::PlacedTouchControl Place;
		// Whether the engine's map has a control of this name, and this map a row for it.
		//@{
		bool Engine = false;
		bool Own = false;
		//@}
	};

	// What is wrong with a control on one screen.
	struct TouchLayoutProblem {
		std::string Control;
		std::string Text;
	};

	// The phones and tablets, by their place in `client::DevicePresets`.
	std::vector<size_t> TouchPresets();

	// The screen of a preset as it is held.
	engine::inputactions::TouchScreen TouchScreenOf(const client::DevicePreset &preset, bool sideways);

	// The controls of a map laid over the engine's own, the ones it takes away left out.
	std::vector<ShownTouchControl> ShownTouchControls(
		const engine::inputactions::MapDefinition &map, const engine::inputactions::TouchScreen &screen
	);

	// Controls that cover each other, that did not fit where they were put, that are hard
	// to hit and that ask for an action nobody has.
	std::vector<TouchLayoutProblem> TouchLayoutProblems(
		const engine::inputactions::MapDefinition &map, std::span<const ShownTouchControl> shown
	);

	// The placement that puts a control's centre at a point of a screen: from the nearest
	// corner, edge or middle, in whole points.
	engine::inputactions::TouchPlacement
	PlacementAt(const engine::core::Vector2 &centre, const engine::inputactions::TouchScreen &screen);

	// Changes where a control is. What the screen shows is what changes: a tablet's own
	// size is changed on a tablet, and every other screen keeps what it had.
	//
	// @param only Says it for this sort of screen alone, a tablet's or an upright one.
	// @return Whether the control is there and anything changed.
	bool ChangeTouchPlacement(
		engine::inputactions::MapDefinition &map,
		std::string_view name,
		const engine::inputactions::TouchScreen &screen,
		bool only,
		const engine::inputactions::TouchPlacement &change
	);

	// Gives every sort of screen what this one shows.
	bool ShareTouchPlacement(
		engine::inputactions::MapDefinition &map,
		std::string_view name,
		const engine::inputactions::TouchScreen &screen
	);

	// The map's own row for a control, made when it has none.
	engine::inputactions::TouchControlDefinition &
	OwnTouchControl(engine::inputactions::MapDefinition &map, std::string_view name);

	// Adds a control in the middle of the screen.
	//
	// @return Its name, or empty when the map has as many as it may.
	std::string
	AddTouchControl(engine::inputactions::MapDefinition &map, engine::inputactions::TouchControlKind kind);

	// Takes a control away. One of the engine's stays as a row that hides it.
	bool RemoveTouchControl(engine::inputactions::MapDefinition &map, std::string_view name);

	// Leaves a control of the engine's as the engine has it.
	bool RestoreTouchControl(engine::inputactions::MapDefinition &map, std::string_view name);

	// Draws the tab.
	//
	// @return What somebody changed.
	std::optional<MapEdit> DrawTouchLayout(InputActionsPanel &panel);
}
