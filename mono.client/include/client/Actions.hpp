#pragma once

// arch-waiver public-header: forward client API. Presentation consumers use
// these action values without duplicating input-to-world policy.

// The client's own diagnostic bindings, and the table that names their keys.
//
// **These are this program's intents and not the engine's**, which is why they
// live here and not in `Engine::input`. Every member below is a panel this
// client draws, a snapshot it writes, the settings overlay, or the request to
// stop. None is a thing a *game* asks for -
// a game reads `scene::InputState`, which `input::Translator` writes, and that
// is the half that genuinely belongs to the engine.
//
// `docs/retired/ARCH_REVIEW.md` C6 named this, and it was right: an engine module at
// L12 whose job is input had thirteen members that only a profiler and a HUD
// could want, and exactly one target in the repository - this one - ever named
// them.
//
// **The key table moved with the enum, deliberately.** `input/AGENTS.md`'s rule
// was "nothing outside this module names a key", and what that rule is actually
// protecting is that a binding lives in *one* table rather than as branches
// spread over a codebase. That property is kept: `src/ActionBindings.cpp` is
// still the only place in this program where an `SDLK_` appears, and
// `input::KeyOf` is still the only place a keycode becomes a `scene::KeyCode`.
//
// This type translates events. It does not pump them - the program owns its
// event loop, because on some platforms SDL insists on it.
//
// @tier L13 · client
// @since v0.19

#include <SDL3/SDL_events.h>

#include <cstdint>
#include <string_view>

namespace client {

	// An input intent exposed independently of its current key binding.
	//
	// Every action except Count has a human-readable name and binding for UI
	// discovery.
	//
	// @client
	enum class Action : uint8_t {
		// Requests that the client stop. Window close also fires it.
		Quit,
		// Opens or closes the in-game settings menu.
		ToggleSettings,
		// Moves the settings menu selection up.
		SettingsUp,
		// Moves the settings menu selection down.
		SettingsDown,
		// Activates the selected settings menu row.
		SettingsActivate,
		// Puts the selected control back to the game's own.
		SettingsClear,

		// Toggles the statistics panel.
		ToggleStatistics,
		// Toggles the network panel.
		ToggleNetwork,
		// Toggles the frame graph panel.
		ToggleFrameGraph,
		// Selects the previous profiler tab.
		PreviousProfilerTab,
		// Selects the next profiler tab.
		NextProfilerTab,
		// Scrolls the profiler view up.
		ScrollProfilerUp,
		// Scrolls the profiler view down.
		ScrollProfilerDown,
		// Reduces the visible profiler graph depth.
		DecreaseProfilerDepth,
		// Increases the visible profiler graph depth.
		IncreaseProfilerDepth,
		// Writes the retained profiler history to a snapshot.
		WriteProfilerSnapshot,
		// Shows the next of raw, q50, q90 and max over the last ten frames.
		NextProfilerStatistic,
		// Shows the one before.
		PreviousProfilerStatistic,
		// Saves all four as Markdown.
		WriteProfilerReport,
		// Toggles wireframe rendering.
		ToggleWireframe,
		// Toggles the interactive debug panel.
		ToggleDebugPanel,
		// Saves a 1920x1080 PNG of the shown camera. See `client/Screenshot.hpp`.
		TakeScreenshot,
		// Stops the input a script makes, or allows it again.
		ToggleScriptInput,

		// Counts actions and is not itself an action.
		Count,
	};

	// Returns the human-readable name of an action, or "?" for Count or an
	// unknown value.
	//
	// @param action The action to name.
	// @client
	std::string_view GetActionName(client::Action action);

	// Returns the current binding as display text, or an empty string when no
	// binding exists, as for Quit in a page. UI uses this text to make bindings discoverable.
	//
	// @param action The action whose binding to describe.
	// @client
	std::string_view GetActionBinding(client::Action action);

	// Translates caller-supplied SDL events into per-frame action state.
	//
	// The caller owns the event pump. This type only consumes individual events
	// and records fired and held states.
	//
	// @client
	class Actions {
	  public:
		// Handles one event and reports whether the action layer consumed it.
		// Window-close requests fire Quit. Bound key transitions update action
		// state; a repeated key-down for a bound action is consumed without firing
		// the action again.
		//
		// @param event The event supplied by the caller-owned SDL event pump.
		// @return True when the action layer consumed the event.
		// @client
		bool HandleEvent(const SDL_Event &event);

		// Records an automation event separately from physical input.
		//
		// @param event The synthetic event supplied by the caller-owned pump.
		// @return True when the action layer consumed the event.
		// @client
		bool HandleSyntheticEvent(const SDL_Event &event);

		// Lets Q, E and the report's key act on the frame graph. Off, they are the game's keys
		// alone and no action sees them go down. Set before each event.
		//
		// @param enabled Whether the frame graph is open and nobody is typing.
		// @client
		void SetProfilerKeys(bool enabled);

		// Says whether somebody is writing text, or choosing a new key for a control. A key that
		// writes a character is then no action. Function keys and Escape still are. Set before each
		// event.
		//
		// @param typing Whether the keyboard belongs to a text box.
		// @client
		void SetTyping(bool typing);

		// Clears synthetic action holds and edges without changing physical input.
		// @client
		void CancelSyntheticInput();

		// Starts an input frame by clearing fired edges while preserving held
		// states. Call once before pumping that frame's events, not after them.
		//
		// This method does not pump events.
		//
		// @client
		void BeginFrame();

		// Reports whether the action fired since the last BeginFrame call.
		// This is edge-triggered: a held key fires once, not once per frame.
		//
		// @param action The action to query.
		// @client
		bool Fired(client::Action action) const;

		// Reports whether the action is currently held.
		// This is level-triggered and remains true across BeginFrame calls until
		// the corresponding key-up event is handled.
		//
		// @param action The action to query.
		// @client
		bool Held(client::Action action) const;

	  private:
		bool HandleEventFrom(const SDL_Event &event, bool synthetic);
		bool ProfilerKeys = false;
		bool Typing = false;
		bool PhysicalFired[static_cast<size_t>(Action::Count)] = {};
		bool SyntheticFired[static_cast<size_t>(Action::Count)] = {};
		bool PhysicalHeld[static_cast<size_t>(Action::Count)] = {};
		bool SyntheticHeld[static_cast<size_t>(Action::Count)] = {};
	};
}
