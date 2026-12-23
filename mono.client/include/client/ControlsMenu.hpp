#pragma once

// arch-waiver public-header: forward client API. The settings panel's controls page,
// a presentation contract as `SettingsMenu.hpp` is.

// The controls page of the ESC settings menu: what every action is bound to, a
// person's own bindings, and what they need changed about every map.
//
// It holds which row is picked and nothing else. What a row does goes straight to
// the world's `InputActions`, and `ProfileKeeper` is what saves it.
//
// @tier L13 · client

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace engine::inputactions {
	class InputActions;
}

namespace engine::render {
	class OverlayImage;
}

namespace client {

	// One row of the page.
	struct ControlsRow {
		// What choosing it does.
		enum class Purpose : uint8_t {
			// Waits for a control for one part of a binding.
			Rebind,
			// Turns holding an action into toggling it, or back.
			Toggle,
			// Moves an accessibility setting to its next step.
			Setting,
			// Answers a conflict.
			Resolve,
			// Shows the next local player's controls.
			Player,
			// Puts everything back to the game's own.
			ResetAll,
			// Leaves the page.
			Back,
		};
		// Which of these it is.
		Purpose Does = Purpose::Back;
		// What a person reads.
		std::string Text;
		// The binding a `Rebind` row is about, or the action of a `Toggle`.
		//@{
		std::string Action;
		std::string Binding;
		//@}
		// The control within the binding, the setting, or the `ConflictPolicy`.
		uint8_t Index = 0;
	};

	// The rows for one local player. While a conflict waits, only its answers.
	std::vector<ControlsRow> ControlsRows(engine::inputactions::InputActions &actions, uint8_t slot);

	// Keyboard navigation of the page.
	class ControlsMenu {
	  public:
		// Shows the page from its first row.
		void Open() {
			*this = {};
			Shown = true;
		}
		// Leaves the page, or the question of a conflict with nothing changed.
		void Leave(engine::inputactions::InputActions &actions);
		// Leaves the page with nothing to tell, once its world has gone.
		void Close() {
			*this = {};
		}
		bool IsOpen() const {
			return Shown;
		}

		// Moves the picked row with wraparound.
		void Move(int direction);

		// Does what the picked row says.
		void Activate(engine::inputactions::InputActions &actions);

		// Puts the picked binding or setting back to the game's own.
		void Reset(engine::inputactions::InputActions &actions);

		// Starts a capture that was asked for, once the key that asked is up, and
		// reads the rows again.
		//
		// @param quiet Whether no key is held.
		void Follow(engine::inputactions::InputActions &actions, bool quiet);

		// Whether the next press answers a capture rather than moving the page. True
		// from the moment one is asked for.
		bool Listening() const {
			return Asked || Capturing;
		}

		// The rows as `Follow` last read them, which one is picked, and what the page
		// says under them.
		//@{
		const std::vector<ControlsRow> &Rows() const {
			return Held;
		}
		size_t Selected() const {
			return Selection;
		}
		std::string_view Message() const {
			return Said;
		}
		//@}

	  private:
		void Read(engine::inputactions::InputActions &actions);

		std::vector<ControlsRow> Held;
		std::string Said;
		size_t Selection = 0;
		// The row that asked for a capture.
		ControlsRow Wanted;
		uint8_t Slot = 0;
		bool Shown = false;
		bool Asked = false;
		bool Capturing = false;
	};

	// Draws the page over the frame.
	void DrawControlsMenu(engine::render::OverlayImage &image, const ControlsMenu &menu);
}
