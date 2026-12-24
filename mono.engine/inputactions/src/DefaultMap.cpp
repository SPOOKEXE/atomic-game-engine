#include <engine/core/Assert.hpp>
#include <engine/inputactions/InputActions.hpp>

namespace engine::inputactions {

	namespace {
		// Letters are the keys the layout calls by them, not places on the board,
		// because that is what a script's `Enum.KeyCode.W` has always meant here.
		constexpr std::string_view SOURCE = R"json({
  "version": 1,
  "name": "Default",
  "contexts": [{"name": "Gameplay", "priority": 0, "active": true}],
  "actions": [
    {
      "name": "Move", "type": "Vector2", "aggregation": "Sum", "category": "Movement",
      "bindings": [
        {"id": "Keys", "up": "keyboard/w", "down": "keyboard/s", "left": "keyboard/a", "right": "keyboard/d"},
        {"id": "Arrows", "up": "keyboard/up", "down": "keyboard/down", "left": "keyboard/left", "right": "keyboard/right"},
        {"id": "Stick", "control": "gamepad/stick/left",
         "processors": [{"type": "RadialDeadzone", "min": 0.2, "rescale": false}]},
        {"id": "Joystick", "right": "joystick/axis/0", "down": "joystick/axis/1",
         "processors": [{"type": "RadialDeadzone", "min": 0.2, "rescale": false}]},
        {"id": "Thumb", "scheme": "Touch", "control": "virtual/TouchControls/Main/Thumbstick",
         "processors": [{"type": "RadialDeadzone", "min": 0.2, "rescale": false}]}
      ]
    },
    {
      "name": "Jump", "type": "Boolean", "category": "Movement", "toggleable": true,
      "bindings": [
        {"id": "Key", "control": "keyboard/space"},
        {"id": "Button", "control": "gamepad/button/south"},
        {"id": "JoystickButton", "control": "joystick/button/0"},
        {"id": "Thumb", "scheme": "Touch", "control": "virtual/TouchControls/Main/Jump"}
      ]
    },
    {
      "name": "Look", "type": "Vector2", "category": "Camera",
      "bindings": [
        {"id": "Stick", "control": "gamepad/stick/right",
         "processors": [{"type": "RadialDeadzone", "min": 0.2, "rescale": false}]},
        {"id": "Joystick", "right": "joystick/axis/2", "down": "joystick/axis/3",
         "processors": [{"type": "RadialDeadzone", "min": 0.2, "rescale": false}]}
      ]
    },
    {
      "name": "PointerLook", "type": "Vector2", "consume": "Never", "category": "Camera", "rebindable": false,
      "bindings": [{"id": "Mouse", "control": "mouse/delta"}]
    },
    {
      "name": "Zoom", "type": "Scalar", "category": "Camera",
      "bindings": [{"id": "Keys", "positive": "keyboard/i", "negative": "keyboard/o"}]
    },
    {
      "name": "ZoomStep", "type": "Scalar", "aggregation": "Sum", "consume": "Never", "category": "Camera",
      "rebindable": false,
      "bindings": [{"id": "Wheel", "control": "mouse/wheel/y"}]
    },
    {
      "name": "ShiftLock", "type": "Boolean", "consume": "Never", "category": "Camera",
      "bindings": [
        {"id": "Left", "control": "keyboard/leftshift"},
        {"id": "Right", "control": "keyboard/rightshift"}
      ]
    },
    {
      "name": "ToggleChat", "type": "Boolean", "consume": "Never", "category": "Interface",
      "displayName": "Toggle Chat",
      "bindings": [{"id": "Key", "control": "keyboard/tab"}]
    },
    {
      "name": "Fire", "type": "Boolean", "consume": "Never", "category": "Combat",
      "bindings": [
        {"id": "Mouse", "control": "mouse/button/primary"},
        {"id": "Trigger", "control": "gamepad/trigger/right"}
      ]
    }
  ],
  "touch": [
    {
      "name": "Thumbstick", "type": "Stick", "action": "Move",
      "anchor": [0, 1], "offset": [120, -120], "size": 120, "area": [0, 0.3333, 0.4, 0.6667],
      "portrait": {"area": [0, 0.6, 1, 0.4]}
    },
    {
      "name": "Jump", "type": "Button", "action": "Jump", "label": "Jump",
      "anchor": [1, 1], "offset": [-60, -55], "size": 70,
      "large": {"offset": [-110, -150], "size": 120}
    }
  ]
})json";
	}

	const MapDefinition &DefaultMap() {
		static const MapDefinition MAP = [] {
			std::vector<MapIssue> issues;
			std::optional<MapDefinition> map = ParseMap(SOURCE, issues);
			ENGINE_ASSERT_MSG(map.has_value(), "the default input map does not parse");
			return map ? std::move(*map) : MapDefinition{};
		}();
		return MAP;
	}
}
