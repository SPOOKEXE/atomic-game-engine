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

#include <engine/inputactions/Names.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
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
			// Shows what is kept for the next model of pad, or for every device.
			Pad,
			// Finds out how a pad reads, keeps what was found, or stops.
			//@{
			Calibrate,
			KeepCalibration,
			StopCalibration,
			//@}
			// Puts everything back to the game's own, or what is kept for a model of pad.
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

	// The rows for one local player. While a conflict waits or a pad is calibrated, only
	// the answers to that.
	//
	// @param model Only what can be kept for this model of pad. Empty for what counts on
	//              every device.
	// @param names The player's words for actions and controls. Null for the game's own.
	std::vector<ControlsRow> ControlsRows(
		engine::inputactions::InputActions &actions,
		uint8_t slot,
		const std::string &model = {},
		const engine::inputactions::InputNames *names = nullptr
	);

	// Keyboard navigation of the page.
	class ControlsMenu {
	  public:
		// Shows the page from its first row.
		void Open() {
			*this = {};
			Shown = true;
		}
		// Leaves the page, or the question of a conflict or a calibration with nothing
		// changed.
		void Leave(engine::inputactions::InputActions &actions);
		// Leaves the page with nothing to tell, once its world has gone.
		void Close() {
			*this = {};
		}
		bool IsOpen() const {
			return Shown;
		}

		// The words the page uses from its next read on. Kept until others come.
		void Speak(engine::inputactions::InputNames names) {
			Words = std::move(names);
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
		void ResetAll(engine::inputactions::InputActions &actions);
		void NextPad(const engine::inputactions::InputActions &actions);
		void BeginCalibration(engine::inputactions::InputActions &actions);

		std::optional<engine::inputactions::InputNames> Words;
		std::vector<ControlsRow> Held;
		std::string Said;
		size_t Selection = 0;
		// The row that asked for a capture.
		ControlsRow Wanted;
		uint8_t Slot = 0;
		// The model of pad the page is about, or empty.
		std::string Model;
		bool Shown = false;
		bool Asked = false;
		bool Capturing = false;
		bool Calibrating = false;
	};

	// Draws the page over the frame.
	void DrawControlsMenu(engine::render::OverlayImage &image, const ControlsMenu &menu);
}
