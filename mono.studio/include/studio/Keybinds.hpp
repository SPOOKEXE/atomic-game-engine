#pragma once

// arch-waiver public-header: forward studio API. Editor integrations configure
// this complete shortcut contract.

// What every key in the editor does, in one table.
//
// **The same shape `input::Actions` gives the client, and for the same
// reason.** That header's first line is "the one table in the engine that names
// a key; everything else asks for an action" - and the editor had drifted from
// it: F5 was spelled out in `DrawShortcuts`, again in the Run menu's label, and
// a third time in a comment. Three copies of a binding are three places to
// change it and two places to forget.
//
// The editor cannot use `input::Actions` itself. That table is SDL keycodes
// read through `input::ActionState`, which is a polled input system a game
// loop drives; the editor's keys are read through imgui, which owns the
// keyboard while a text field has focus and must go on owning it. So this is
// the same idea over `ImGuiKey`, and the two tables are deliberately separate
// - see `Action` for the one binding they disagree about.
//
// **Rebinding is why this exists rather than a `switch`.** A key nobody can
// change is a key that is wrong for somebody, and an editor is a program people
// live in.

#include <cstdint>
#include <filesystem>
#include <imgui.h>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace studio {

	// Something the editor can be asked to do with a key.
	//
	// @since v0.7
	enum class Action : uint8_t {
		NewGame,
		OpenGame,
		Save,
		SaveAs,

		// Opens the New World prompt.
		NewWorld,

		Play,
		RunServer,
		// Stops the focused scene's run.
		Stop,
		// Stops every running scene.
		StopAll,
		// Opens the client settings overlay while a viewport is playing.
		ClientSettings,

		Undo,
		Redo,

		Duplicate,
		Delete,
		SelectNone,
		Rename,

		// The two panels the client puts on F3 and F5.
		//
		// **They are unbound here rather than bound to a different pair.** F5 is
		// Play in an editor and always will be, and inventing a second set of
		// function keys for the editor is a decision better made by whoever
		// wants them - which is what the Keybinds page is for.
		ShowStatistics,
		ShowFrameGraph,
		ShowGpuFrameGraph,
		ShowHeap,
		ShowGpuHeap,
		ShowPreferences,

		// The four manipulators.
		//
		// **Scoped to the viewport**, because that is the only place a handle
		// exists - and because a plain digit is a digit everywhere else. Studio
		// puts these on 1 to 4 and this ships them unbound for the reason the
		// table in `Keybinds.cpp` gives at length; the Keybinds page is one
		// visit away and `tests/Keybinds.cpp` is what stops the shortcut here.
		//
		// @since v0.13
		ToolSelect,
		ToolMove,
		ToolRotate,
		ToolScale,
		// The surface mask brush.
		ToolPaintMask,

		// The palette itself, which is a command like any other - it appears in
		// its own list, and that is correct rather than a curiosity: somebody
		// who has found the palette once should be able to find out what opens
		// it without leaving it.
		CommandPalette,

		// Opens the script search bar while the script editor owns the keyboard.
		SearchAllReplaceAll,

		// Saves a 1920x1080 PNG of the focused viewport's camera to
		// `~/Documents/atomic-game-engine/screenshots`. See `client/Screenshot.hpp`.
		TakeScreenshot,

		// Stops the scripts of the played world from controlling its input, or allows
		// them again. See `AutomationService`.
		ToggleScriptInput,

		Count,
	};

	// Where a binding applies.
	//
	// **A shortcut that fires everywhere is a shortcut that fires in the wrong
	// place.** Delete belongs to the tree and to the viewport, not to the
	// script editor where it is a character; F5 belongs to the transport
	// wherever you are. Without a scope the only guard available is
	// `io.WantCaptureKeyboard`, which answers "is a text field focused" and not
	// "does this key mean anything here" - so a binding on a plain letter could
	// never be added safely at all.
	//
	// @since v0.7
	enum class Scope : uint8_t {
		// Fires wherever the editor has focus. The file and transport commands.
		Global,

		// Fires in every editor panel except a text field. Editor history uses
		// this so a viewport and tree share undo without stealing text undo.
		Editor,

		// Only while a viewport is the panel being worked in.
		Viewport,

		// While the explorer or a viewport is, the two panels that show the
		// world selection. Selection and tree commands.
		Tree,

		// Only while the script editor is, where most keys are text.
		Script,
	};

	// A key and the modifiers held with it.
	//
	// @since v0.7
	struct Chord {
		// The key itself. `ImGuiKey_None` is what an unbound action carries,
		// which is what `IsBound` reads. Never a modifier key: see `ModifierOf`.
		ImGuiKey Key = ImGuiKey_None;

		bool Ctrl = false;	// Whether Ctrl is held with it.
		bool Shift = false; // Whether Shift is held with it.
		bool Alt = false;	// Whether Alt is held with it.
		bool Super = false; // Whether Super (Windows, Command) is held with it.

		// Whether this chord names a key at all.
		//
		// @return `false` for an action nobody has bound.
		bool IsBound() const {
			return Key != ImGuiKey_None;
		}

		// How the chord reads in a menu: `Ctrl+Shift+S`.
		//
		// @return The text, or an empty string when unbound.
		std::string Text() const;

		// Whether two chords are the same key with the same modifiers.
		//
		// @param other The chord to compare against.
		// @return `true` when the key and all four modifiers match.
		bool operator==(const Chord &other) const {
			return Key == other.Key && Ctrl == other.Ctrl && Shift == other.Shift && Alt == other.Alt &&
				   Super == other.Super;
		}
	};

	// The modifier a key stands for, with left, right and imgui's own mod key
	// folded into one.
	//
	// **imgui reports a held Shift twice**: as `ImGuiKey_LeftShift` and as the
	// named key `ImGuiKey_ReservedForModShift`, whose name is "ModShift". A
	// capture that walked the named keys therefore read `Shift+ModShift`. Every
	// key that means a modifier answers here, so nothing downstream sees the
	// difference between left, right and mod.
	//
	// @since v0.26
	enum class Modifier : uint8_t {
		None,
		Ctrl,
		Shift,
		Alt,
		Super,
	};

	// Which modifier a key is, if any.
	//
	// @param key Any `ImGuiKey`, including the `ImGuiMod_*` flags.
	// @return The modifier, or `Modifier::None` for an ordinary key.
	Modifier ModifierOf(ImGuiKey key);

	// Whether a key can be part of a binding: a keyboard key or a modifier.
	// Mouse buttons and gamepad inputs are named keys in imgui and are not, so
	// the click that starts a capture is never captured.
	//
	// @param key The key.
	// @return `true` for a keyboard key.
	bool IsKeyboardKey(ImGuiKey key);

	// Records a key combination over time, for the Keybinds page.
	//
	// **Committed after the keys settle, not when the first one goes down.**
	// Binding on the first press made `Shift+P` impossible to set: Shift went
	// down first and was taken as the chord. This gathers every key held, and
	// commits once a key is held and nothing has changed for `SETTLE_SECONDS`,
	// or at once when every key is released. Modifiers alone never commit.
	//
	// Pure state over a list of held keys and a clock, so the suite drives it
	// without a keyboard. `Keybinds::HeldKeys` is the live list.
	//
	// @since v0.26
	class KeyCapture {
	  public:
		// How long the held keys must stay unchanged before the chord commits.
		static constexpr double SETTLE_SECONDS = 1.0;

		// What `Update` decided.
		enum class Outcome : uint8_t {
			// Still gathering. `Text` says what is held so far.
			Waiting,
			// `Gathered` is the chord to bind.
			Bound,
			// Plain Escape was pressed: the row is to be unbound.
			Cleared,
		};

		// Starts a capture.
		//
		// @param held Keys already down, which are ignored until released.
		//             Enter that activated the row is the case this covers.
		void Begin(std::span<const ImGuiKey> held);

		// Feeds one frame of held keys.
		//
		// @param held        Every keyboard key down this frame, in any order.
		// @param nowSeconds  A clock in seconds, for the settle time.
		// @return What the capture decided this frame.
		Outcome Update(std::span<const ImGuiKey> held, double nowSeconds);

		// The chord gathered so far. Its key is unbound while only modifiers
		// have been held.
		//
		// @return The chord.
		Chord Gathered() const {
			return Keys;
		}

		// The live combination for the row being captured: `Ctrl+Shift+P`, or
		// `Ctrl+Shift` while only modifiers are down.
		//
		// @return The text, empty when nothing is held.
		std::string Text() const;

	  private:
		Chord Keys;
		std::vector<ImGuiKey> Held;
		std::vector<ImGuiKey> Ignored;
		double ChangedSeconds = 0.0;
	};

	// One row of the table.
	//
	// @since v0.7
	struct Keybind {
		// The action this row binds, or `Action::Count` for a row registered at
		// run time with `Keybinds::Register`, such as a panel toggle.
		Action Bound = Action::Count;

		// The name in the file, which is not the display name.
		//
		// **A saved binding has to survive an action being renamed for the
		// page, and it has to survive `Action`'s members being reordered** -
		// which an enum value cannot, because the number would then name a
		// different command. This is the only thing written to disk.
		std::string Id;

		// What the Keybinds page calls it.
		std::string Name;

		// The line that page prints under the name.
		std::string Description;

		// Where it applies. See `Scope`.
		Scope Where = Scope::Global;

		// What it is bound to now, which is not necessarily the default.
		Chord Keys;
	};

	// The editor's bindings.
	//
	// **Process-wide, like `input::Actions`.** Two editors in one process would
	// share them, which is a thing a test does and not a thing a person does -
	// and the alternative is threading a binding table through every panel that
	// wants to draw a shortcut in a menu.
	//
	// The first rows are one per `Action`, in a fixed order. Rows after them are
	// registered at run time by id: every panel and plugin dock widget gets one
	// so it can be bound like any action. See `Register`.
	//
	// @since v0.7
	class Keybinds {
	  public:
		// Every binding, in the order the Keybinds page lists them.
		//
		// Mutable, because the page edits them in place. **Invalidated by
		// `Register`**, which may grow the table.
		//
		// @return The table.
		static std::span<Keybind> All();

		// Finds a row by its stable persisted id.
		//
		// @param id The id written to the keybind file and exposed over MCP.
		// @return Its row, or null when no row has that id.
		static const Keybind *Find(std::string_view id);

		// Adds a bindable row that is not an `Action`, or finds the one that
		// exists.
		//
		// **Rows arrive after the file is read.** Plugins start late and panels
		// register from the editor, so `Load` keeps the chord of an id it has no
		// row for, and this applies it when the row appears. Registered rows
		// ship unbound.
		//
		// @param id          The stable id, written to the file.
		// @param name        What the Keybinds page calls it.
		// @param description The page's second line.
		// @param where       Where it fires.
		// @return The row, which is an action row when `id` names one.
		static const Keybind &
		Register(std::string_view id, std::string_view name, std::string_view description, Scope where);

		// What an action is bound to.
		//
		// @param action The action.
		// @return Its chord, which may be unbound.
		static Chord Of(Action action);

		// Binds an action, unbinding anything else that held the same chord.
		//
		// **A chord belongs to one row.** Two rows on one key is a key that
		// does two things at once, and the one somebody notices is whichever
		// happens to be checked first - a bug that reads as the editor being
		// haunted.
		//
		// This writes nothing on its own. `Save` is the write, and the editor
		// calls it once on the way out rather than on every rebind - a file
		// rewritten per keystroke of a capture dialog is a file that can be
		// caught half-written.
		//
		// @param action The action to bind.
		// @param chord  The chord, or an unbound one to clear it.
		static void Set(Action action, Chord chord);

		// Binds a row by id, with the same rule as `Set(Action, Chord)`.
		//
		// @param id    The row's id.
		// @param chord The chord, or an unbound one to clear it.
		// @return `false` when no row has that id.
		static bool Set(std::string_view id, Chord chord);

		// Puts every binding back to the built-in default. Registered rows
		// stay, unbound.
		static void Reset();

		// Which panel the editor is working in, for this frame.
		//
		// **Set once per frame before anything asks `Fired`.** A binding scoped
		// to the tree must not fire while the pointer is in a viewport, and the
		// only thing that knows which panel is in front is the interface layer.
		//
		// @param scope Where the keyboard currently is.
		static void SetScope(Scope scope);

		// Where the keyboard currently is.
		//
		// @return The scope set for this frame.
		static Scope CurrentScope();

		// Which row holds this chord.
		//
		// **For the page, so a conflict is shown before it is committed rather
		// than discovered as a key that does the wrong thing.** `Set` already
		// unbinds the loser; this is what lets the page say so first.
		//
		// @param chord  The chord to look for.
		// @param ignore The id of a row to skip, normally the row being edited.
		// @return The row holding it, or null when it is free.
		static const Keybind *Holder(Chord chord, std::string_view ignore = {});

		// Reads bindings from a file, leaving unnamed rows alone.
		//
		// **Missing is not an error.** A fresh install has no file and every
		// action keeps its default; an action the file has never heard of keeps
		// its default too, which is what lets a build add a command without
		// invalidating everybody's saved keys. An id with no row yet is kept for
		// `Register`, and written back by `Save` so a plugin that did not run
		// this time keeps its keys.
		//
		// @param path Where to read from.
		// @return `true` when a file was read.
		static bool Load(const std::filesystem::path &path);

		// Writes every bound action to a file.
		//
		// One `id = chord` line each, in table order, so a person can read it
		// and a diff means something. Unbound actions are written too - as an
		// empty chord - because "I cleared this on purpose" has to survive a
		// restart just as a binding does.
		//
		// @param path Where to write.
		// @return `true` when it was written.
		static bool Save(const std::filesystem::path &path);

		// Whether this action's chord was pressed this frame.
		//
		// **Modifiers are checked exactly**, so `Ctrl+S` does not fire on
		// `Ctrl+Shift+S`. Save and Save As were the pair that made this
		// necessary.
		//
		// @param action The action to test.
		// @return `true` on the frame it fired.
		static bool Fired(Action action);

		// Whether a row's chord was pressed this frame, by id.
		//
		// @param id The row's id.
		// @return `true` on the frame it fired; `false` for an unknown id.
		static bool Fired(std::string_view id);

		// Whether any row added by `Register` was pressed this frame. Asked every
		// frame, so the commands behind those rows are only built when one fires.
		//
		// @return `true` on the frame one fired. Action rows are not counted.
		static bool FiredRegistered();

		// Every keyboard key held right now, modifiers folded to their left
		// key so each appears once. The live input for `KeyCapture`.
		//
		// @return The keys, empty when nothing is down.
		static std::vector<ImGuiKey> HeldKeys();
	};
}
