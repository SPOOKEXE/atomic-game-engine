// The keybind table, and the file it survives in.
//
// **Reachable headlessly because almost none of it needs a frame.**
// `ImGui::GetKeyName` reads a static table and takes no context, so binding,
// conflict resolution and the whole save/load path are ordinary functions over
// ordinary data, and so is `KeyCapture`, which takes held keys and a clock.
// What is *not* here is `Fired` and `HeldKeys`: both read
// `ImGuiIO` and a frame's key state, which needs a context, a display size and
// two `NewFrame` calls to mean anything - that is a backend test wearing a unit
// test's clothes, and `mono.studio/AGENTS.md` carries the invariant instead.
//
// The scope *decision* is still covered here, because the part that can be
// wrong without a keyboard is which scope a binding claims and whether the
// table survives a round trip.

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <studio/Keybinds.hpp>
#include <utility>
#include <vector>

TEST_SUITE_ID("studio.keybinds")

using studio::Action;
using studio::Chord;
using studio::Keybind;
using studio::Keybinds;
using studio::Scope;

namespace {
	// **Every case resets first**, because the table is process-wide by design
	// - `input::Actions` made the same choice - and a suite whose cases had to
	// run in one order would pass alone and fail together.
	struct Fixture {
		Fixture() {
			Keybinds::Reset();
			Keybinds::SetScope(Scope::Global);
		}
		~Fixture() {
			Keybinds::Reset();
		}
	};

	std::filesystem::path ScratchFile(const char *leaf) {
		return std::filesystem::temp_directory_path() / leaf;
	}

	// The action holding a chord, or `Count` when no action row does.
	Action HolderOf(Chord chord) {
		const Keybind *holder = Keybinds::Holder(chord);
		return holder != nullptr ? holder->Bound : Action::Count;
	}
}

TEST_CASE("bindings survive a save and refuse what they cannot read", "[studio][keybinds]") {
	SECTION("bindings survive a save and a load") {
		const Fixture fixture;

		const std::filesystem::path path = ScratchFile("atomic-keybinds-roundtrip.ini");
		std::filesystem::remove(path);

		const Chord play{ImGuiKey_F5};
		const Chord saveAs{ImGuiKey_S, true, true, false};

		Keybinds::Set(Action::Play, play);
		Keybinds::Set(Action::SaveAs, saveAs);

		REQUIRE(Keybinds::Save(path));

		// Everything forgotten, then read back. A table that only appeared to
		// persist because it had never been cleared would pass a weaker test.
		Keybinds::Reset();
		REQUIRE_FALSE(Keybinds::Of(Action::Play).IsBound());

		REQUIRE(Keybinds::Load(path));

		CHECK(Keybinds::Of(Action::Play) == play);
		CHECK(Keybinds::Of(Action::SaveAs) == saveAs);

		// Deliberately unbound survives too: "I cleared this" is a decision, and a
		// load that restored the default over it would undo it on every restart.
		CHECK_FALSE(Keybinds::Of(Action::Save).IsBound());

		std::filesystem::remove(path);
	}

	SECTION("a missing file is not an error") {
		const Fixture fixture;

		// A fresh install has no file and every action keeps its default. Reporting
		// that as a failure would put a warning in front of somebody on first run
		// about a file they were never going to have.
		CHECK_FALSE(Keybinds::Load(ScratchFile("atomic-keybinds-does-not-exist.ini")));
	}

	SECTION("a file naming an unknown command leaves the rest alone") {
		const Fixture fixture;

		const std::filesystem::path path = ScratchFile("atomic-keybinds-unknown.ini");

		{
			std::ofstream out(path, std::ios::trunc);
			out << "# a comment, and a blank line follow\n";
			out << "\n";
			out << "run.play = F5\n";

			// A command from a later build. Not corruption - a file from a later
			// version - so it is skipped rather than refusing the whole table.
			out << "some.command.from.the.future = Ctrl+K\n";
			out << "run.server = F6\n";
		}

		REQUIRE(Keybinds::Load(path));

		CHECK(Keybinds::Of(Action::Play) == Chord{ImGuiKey_F5});
		CHECK(Keybinds::Of(Action::RunServer) == Chord{ImGuiKey_F6});

		std::filesystem::remove(path);
	}

	SECTION("loaded bindings replace conflicting defaults and earlier entries") {
		const Fixture fixture;
		const std::filesystem::path path = ScratchFile("atomic-keybinds-conflict.ini");
		{
			std::ofstream out(path, std::ios::trunc);
			out << "run.play = Ctrl+Z\n";
			out << "run.server = Ctrl+Z\n";
		}

		REQUIRE(Keybinds::Load(path));
		CHECK_FALSE(Keybinds::Of(Action::Undo).IsBound());
		CHECK_FALSE(Keybinds::Of(Action::Play).IsBound());
		CHECK(Keybinds::Of(Action::RunServer) == Chord{ImGuiKey_Z, true, false, false});
		CHECK(HolderOf(Chord{ImGuiKey_Z, true, false, false}) == Action::RunServer);

		std::filesystem::remove(path);
	}

	SECTION("an unreadable key clears the binding rather than guessing") {
		const Fixture fixture;

		Keybinds::Set(Action::Play, Chord{ImGuiKey_F5});

		const std::filesystem::path path = ScratchFile("atomic-keybinds-garbage.ini");
		{
			std::ofstream out(path, std::ios::trunc);
			out << "run.play = Ctrl+NotAKeyName\n";
		}

		REQUIRE(Keybinds::Load(path));

		// The file said something about this command. Leaving F5 in place would be
		// inventing an answer the file did not give.
		CHECK_FALSE(Keybinds::Of(Action::Play).IsBound());

		std::filesystem::remove(path);
	}

	SECTION("the scope a binding claims survives being read back") {
		const Fixture fixture;

		// Scope is a property of the command rather than of the binding, so it is
		// not written to the file - which means a build may change it and every
		// saved key still means what it meant. What must hold is that the table
		// actually assigns one, and that editing keys never moves it.
		for (const Keybind &binding : Keybinds::All()) {
			INFO(binding.Id);
			CHECK(
				(binding.Where == Scope::Global || binding.Where == Scope::Editor ||
				 binding.Where == Scope::Viewport || binding.Where == Scope::Tree ||
				 binding.Where == Scope::Script)
			);
		}

		Keybinds::Set(Action::Delete, Chord{ImGuiKey_Delete});

		for (const Keybind &binding : Keybinds::All()) {
			if (binding.Bound == Action::Delete) {
				// Deleting the selection belongs to the tree and the viewport.
				// Bound globally it would fire while somebody was typing in a
				// script.
				CHECK(binding.Where == Scope::Tree);
			}
		}
	}
}

TEST_CASE("the action table gives every command a unique id, row and default", "[studio][keybinds]") {
	SECTION("established editor shortcuts have built-in bindings") {
		const Fixture fixture;

		// **The decision this suite exists to hold still.** Undo, redo, search and
		// the palette own their editor conventions, and Studio Play owns the same
		// Escape settings door, F2 screenshot and F11 script input keys as the shipped
		// client. A build
		// that adds another default without deciding to will fail here.
		for (const Keybind &binding : Keybinds::All()) {
			INFO(binding.Id);
			if (binding.Bound == Action::Undo) {
				CHECK(binding.Keys == Chord{ImGuiKey_Z, true, false, false});
				CHECK(binding.Where == Scope::Editor);
			} else if (binding.Bound == Action::Redo) {
				CHECK(binding.Keys == Chord{ImGuiKey_Z, true, true, false});
				CHECK(binding.Where == Scope::Editor);
			} else if (binding.Bound == Action::SearchAllReplaceAll) {
				CHECK(binding.Keys == Chord{ImGuiKey_F, true, true, false});
				CHECK(binding.Where == Scope::Script);
			} else if (binding.Bound == Action::CommandPalette) {
				CHECK(binding.Keys == Chord{ImGuiKey_P, true, true, false});
			} else if (binding.Bound == Action::ClientSettings) {
				CHECK(binding.Keys == Chord{ImGuiKey_Escape, false, false, false});
			} else if (binding.Bound == Action::TakeScreenshot) {
				CHECK(binding.Keys == Chord{ImGuiKey_F2, false, false, false});
			} else if (binding.Bound == Action::ToggleScriptInput) {
				CHECK(binding.Keys == Chord{ImGuiKey_F11, false, false, false});
			} else {
				CHECK_FALSE(binding.Keys.IsBound());
			}
		}
	}

	SECTION("every action has a unique, non-empty id") {
		const Fixture fixture;

		// The id is the only thing written to disk, so a duplicate is two commands
		// sharing one saved binding and an empty one is a command that cannot be
		// saved at all. Neither is visible until somebody restarts the editor.
		std::set<std::string> seen;

		for (const Keybind &binding : Keybinds::All()) {
			INFO(binding.Name);
			CHECK_FALSE(binding.Id.empty());
			CHECK(seen.insert(binding.Id).second);
		}
	}

	SECTION("stable command ids resolve without relying on enum order") {
		const Fixture fixture;

		const Keybind *play = Keybinds::Find("run.play");
		REQUIRE(play != nullptr);
		CHECK(play->Bound == Action::Play);

		const Keybind *preferences = Keybinds::Find("panel.preferences");
		REQUIRE(preferences != nullptr);
		CHECK(preferences->Bound == Action::ShowPreferences);
		CHECK_FALSE(preferences->Keys.IsBound());
		CHECK(Keybinds::Find("command.that.does.not.exist") == nullptr);
	}

	SECTION("every action addresses its own row") {
		const Fixture fixture;

		// **The check that would have caught seven cross-wired bindings.** The
		// action enum and the `DEFAULTS` table are two lists of the same things
		// written in two places, and they disagreed: the enum put
		// `ShowStatistics`, `ShowFrameGraph` and `ShowHeap` before the four tools
		// and the table put the tools first. `IndexOf` cast the enum to a
		// subscript, so binding "Select Tool" wrote onto the frame graph's row.
		//
		// The counts matched, so it compiled and every menu label looked plausible.
		// The cases above did not find it because they exercise `Save`, `SaveAs`,
		// `Play`, `RunServer` and `Delete` - all inside the prefix where the two
		// orders happen to agree.
		//
		// Asserted through the public surface rather than on `IndexOf`, which is
		// private: `All()` hands back the rows, so a row's `Bound` is what says
		// which action it is, and `Of` is what everything else reads.
		// **Asserted after a `Set`, because both sides agree while nothing is
		// bound.** `Of` and `Set` use the same index, so a wrong index is
		// self-consistent - and the seven cross-wired rows all ship *unbound*, so
		// reading them straight compares one empty string against another and finds
		// nothing. What the page shows is `All()`, and what the page writes is
		// `Set(row.Bound, ...)`; the bug is that those two disagree.
		Chord marker{ImGuiKey_F9};
		marker.Ctrl = true;
		marker.Alt = true;

		std::vector<Action> subjects;
		for (const Keybind &binding : Keybinds::All()) {
			if (binding.Bound != Action::Count) {
				subjects.push_back(binding.Bound);
			}
		}

		for (const Action subject : subjects) {
			const Chord original = Keybinds::Of(subject);
			Keybinds::Set(subject, marker);

			bool found = false;
			for (const Keybind &row : Keybinds::All()) {
				if (row.Bound != subject) {
					continue;
				}
				found = true;
				INFO(row.Id);
				CHECK(row.Keys.Text() == marker.Text());
			}
			CHECK(found);

			Keybinds::Set(subject, original);
		}
	}

	SECTION("the active scope is what was last set") {
		const Fixture fixture;

		CHECK(Keybinds::CurrentScope() == Scope::Global);

		Keybinds::SetScope(Scope::Script);
		CHECK(Keybinds::CurrentScope() == Scope::Script);

		Keybinds::SetScope(Scope::Tree);
		CHECK(Keybinds::CurrentScope() == Scope::Tree);
	}
}

TEST_CASE("a capture waits for the keys to settle", "[studio][keybinds]") {
	using Outcome = studio::KeyCapture::Outcome;
	constexpr double SETTLE = studio::KeyCapture::SETTLE_SECONDS;

	const std::vector<ImGuiKey> none;
	const std::vector<ImGuiKey> shift{ImGuiKey_LeftShift};
	const std::vector<ImGuiKey> shiftP{ImGuiKey_LeftShift, ImGuiKey_P};

	SECTION("Shift on the way to Shift+P is not the binding") {
		studio::KeyCapture capture;
		capture.Begin(none);
		CHECK(capture.Update(shift, 0.0) == Outcome::Waiting);
		// Modifiers alone never commit, however long they are held.
		CHECK(capture.Update(shift, SETTLE * 3.0) == Outcome::Waiting);

		CHECK(capture.Update(shiftP, SETTLE * 3.0) == Outcome::Waiting);
		CHECK(capture.Text() == "Shift+P");
		CHECK(capture.Update(shiftP, SETTLE * 3.5) == Outcome::Waiting);
		CHECK(capture.Update(shiftP, SETTLE * 4.0) == Outcome::Bound);
		CHECK(capture.Gathered() == Chord{ImGuiKey_P, false, true, false});
	}

	SECTION("releasing everything commits what was held at once") {
		studio::KeyCapture capture;
		capture.Begin(none);
		capture.Update(shift, 0.0);
		capture.Update(shiftP, 0.1);
		// P let go first: still waiting, the gathered chord is kept.
		CHECK(capture.Update(shift, 0.2) == Outcome::Waiting);
		CHECK(capture.Update(none, 0.3) == Outcome::Bound);
		CHECK(capture.Gathered() == Chord{ImGuiKey_P, false, true, false});
	}

	SECTION("a change restarts the settle time") {
		studio::KeyCapture capture;
		capture.Begin(none);
		capture.Update(std::vector<ImGuiKey>{ImGuiKey_P}, 0.0);
		CHECK(capture.Update(shiftP, SETTLE * 0.9) == Outcome::Waiting);
		CHECK(capture.Update(shiftP, SETTLE * 1.5) == Outcome::Waiting);
		CHECK(capture.Update(shiftP, SETTLE * 2.0) == Outcome::Bound);
		CHECK(capture.Gathered() == Chord{ImGuiKey_P, false, true, false});
	}

	SECTION("modifiers released without a key start over") {
		studio::KeyCapture capture;
		capture.Begin(none);
		capture.Update(std::vector<ImGuiKey>{ImGuiKey_LeftCtrl}, 0.0);
		CHECK(capture.Update(none, 0.1) == Outcome::Waiting);
		CHECK(capture.Text().empty());
		capture.Update(shiftP, 0.2);
		CHECK(capture.Update(none, 0.3) == Outcome::Bound);
		CHECK(capture.Gathered() == Chord{ImGuiKey_P, false, true, false});
	}

	SECTION("plain Escape clears, Shift+Escape binds") {
		studio::KeyCapture capture;
		capture.Begin(none);
		CHECK(capture.Update(std::vector<ImGuiKey>{ImGuiKey_Escape}, 0.0) == Outcome::Cleared);

		capture.Begin(none);
		capture.Update(shift, 0.0);
		capture.Update(std::vector<ImGuiKey>{ImGuiKey_LeftShift, ImGuiKey_Escape}, 0.1);
		CHECK(capture.Update(none, 0.2) == Outcome::Bound);
		CHECK(capture.Gathered() == Chord{ImGuiKey_Escape, false, true, false});
	}

	SECTION("a key down when the capture began is ignored until pressed again") {
		// Enter activating the row is still down on the next frame.
		const std::vector<ImGuiKey> enter{ImGuiKey_Enter};
		studio::KeyCapture capture;
		capture.Begin(enter);
		CHECK(capture.Update(enter, 0.0) == Outcome::Waiting);
		CHECK(capture.Update(enter, SETTLE * 2.0) == Outcome::Waiting);
		CHECK(capture.Text().empty());
		CHECK(capture.Update(none, SETTLE * 2.1) == Outcome::Waiting);
		CHECK(capture.Update(enter, SETTLE * 2.2) == Outcome::Waiting);
		CHECK(capture.Update(none, SETTLE * 2.3) == Outcome::Bound);
		CHECK(capture.Gathered() == Chord{ImGuiKey_Enter});
	}
}

TEST_CASE("a chord binds one action and reads as a person writes it", "[studio][keybinds]") {
	SECTION("a chord belongs to exactly one action") {
		const Fixture fixture;

		const Chord save{ImGuiKey_S, true, false, false};

		Keybinds::Set(Action::Save, save);
		CHECK(Keybinds::Of(Action::Save) == save);
		CHECK(HolderOf(save) == Action::Save);

		// **The one that was already there loses it.** Two actions on one key is a
		// key that does two things at once, and the one somebody notices is
		// whichever happens to be checked first - a bug that reads as the editor
		// being haunted.
		Keybinds::Set(Action::SaveAs, save);

		CHECK(Keybinds::Of(Action::SaveAs) == save);
		CHECK_FALSE(Keybinds::Of(Action::Save).IsBound());
		CHECK(HolderOf(save) == Action::SaveAs);

		// The row being edited does not count as its own conflict, which is what
		// lets the page say "this is free" while showing the key already in it.
		CHECK(Keybinds::Holder(save, "file.saveas") == nullptr);
	}

	SECTION("modifiers are part of the chord") {
		const Fixture fixture;

		const Chord save{ImGuiKey_S, true, false, false};
		const Chord saveAs{ImGuiKey_S, true, true, false};

		Keybinds::Set(Action::Save, save);
		Keybinds::Set(Action::SaveAs, saveAs);

		// Ctrl+S and Ctrl+Shift+S are different keys. Treating them as the same one
		// is how Save As also saves, which silently overwrites the wrong file.
		CHECK(Keybinds::Of(Action::Save) == save);
		CHECK(Keybinds::Of(Action::SaveAs) == saveAs);
		CHECK(HolderOf(save) == Action::Save);
		CHECK(HolderOf(saveAs) == Action::SaveAs);
	}

	SECTION("a chord reads the way a person writes it") {
		const Fixture fixture;

		CHECK(Chord{}.Text().empty());
		CHECK(Chord{ImGuiKey_F5}.Text() == "F5");
		CHECK((Chord{ImGuiKey_S, true, false, false}.Text()) == "Ctrl+S");
		CHECK((Chord{ImGuiKey_S, true, true, false}.Text()) == "Ctrl+Shift+S");
	}

	SECTION("resetting clears what was bound") {
		const Fixture fixture;

		Keybinds::Set(Action::Play, Chord{ImGuiKey_F5});
		REQUIRE(Keybinds::Of(Action::Play).IsBound());

		Keybinds::Reset();

		CHECK_FALSE(Keybinds::Of(Action::Play).IsBound());
	}

	SECTION("binding one action leaves every other alone") {
		const Fixture fixture;

		// The report was "keybinds do not set properly (changes other keybinds)",
		// and this is that sentence as a test: bind each action in turn to
		// something unmistakable and check that nothing else moved.
		// **Every action's own row, taken by value first.** `All()` hands back the
		// live rows, so anything read through that reference after a `Set` is the
		// value `Set` just wrote - restoring from it would put the marker back
		// rather than the original, and the next iteration would find the marker
		// already held.
		std::vector<std::pair<Action, std::string>> subjects;
		for (const Keybind &binding : Keybinds::All()) {
			if (binding.Bound != Action::Count) {
				subjects.emplace_back(binding.Bound, binding.Id);
			}
		}

		for (const auto &[subject, id] : subjects) {
			const Chord original = Keybinds::Of(subject);

			std::vector<std::pair<Action, std::string>> before;
			for (const auto &[other, ignored] : subjects) {
				if (other != subject) {
					before.emplace_back(other, Keybinds::Of(other).Text());
				}
			}

			// **A chord nothing holds**, because `Set` deliberately takes a chord
			// away from whoever had it - `Keybinds::Holder` is that rule - and a
			// marker some other action already owned would make this assert that a
			// designed behaviour is a bug.
			Chord marker{ImGuiKey_F12};
			marker.Ctrl = true;
			marker.Shift = true;
			marker.Alt = true;
			REQUIRE(Keybinds::Holder(marker) == nullptr);

			Keybinds::Set(subject, marker);

			INFO(id);
			CHECK(Keybinds::Of(subject).Text() == marker.Text());

			for (const auto &[action, text] : before) {
				INFO(id);
				CHECK(Keybinds::Of(action).Text() == text);
			}

			Keybinds::Set(subject, original);
		}
	}

	SECTION("left, right and imgui's mod key fold into one modifier") {
		// imgui reports a held Shift as `LeftShift` and as the named key
		// `ReservedForModShift`, whose name is "ModShift". Reading both made the
		// capture print `Shift+ModShift`.
		CHECK(studio::ModifierOf(ImGuiKey_LeftShift) == studio::Modifier::Shift);
		CHECK(studio::ModifierOf(ImGuiKey_RightShift) == studio::Modifier::Shift);
		CHECK(studio::ModifierOf(ImGuiKey_ReservedForModShift) == studio::Modifier::Shift);
		CHECK(studio::ModifierOf(ImGuiKey_RightCtrl) == studio::Modifier::Ctrl);
		CHECK(studio::ModifierOf(ImGuiKey_ReservedForModCtrl) == studio::Modifier::Ctrl);
		CHECK(studio::ModifierOf(ImGuiKey_LeftAlt) == studio::Modifier::Alt);
		CHECK(studio::ModifierOf(ImGuiKey_ReservedForModAlt) == studio::Modifier::Alt);
		CHECK(studio::ModifierOf(ImGuiKey_RightSuper) == studio::Modifier::Super);
		CHECK(studio::ModifierOf(ImGuiKey_ReservedForModSuper) == studio::Modifier::Super);
		CHECK(studio::ModifierOf(ImGuiKey_P) == studio::Modifier::None);

		// Mouse buttons and gamepad inputs are named keys too, and the click that
		// starts a capture must not become its chord.
		CHECK(studio::IsKeyboardKey(ImGuiKey_P));
		CHECK(studio::IsKeyboardKey(ImGuiKey_ReservedForModShift));
		CHECK_FALSE(studio::IsKeyboardKey(ImGuiKey_MouseLeft));
		CHECK_FALSE(studio::IsKeyboardKey(ImGuiKey_GamepadStart));

		studio::KeyCapture capture;
		capture.Begin({});
		const std::vector<ImGuiKey> shift{ImGuiKey_LeftShift, ImGuiKey_ReservedForModShift};
		capture.Update(shift, 0.0);
		CHECK(capture.Text() == "Shift");

		const std::vector<ImGuiKey> all{
			ImGuiKey_LeftShift,
			ImGuiKey_ReservedForModShift,
			ImGuiKey_RightCtrl,
			ImGuiKey_ReservedForModCtrl,
			ImGuiKey_LeftAlt,
			ImGuiKey_ReservedForModAlt,
			ImGuiKey_LeftSuper,
			ImGuiKey_ReservedForModSuper,
			ImGuiKey_P,
		};
		capture.Update(all, 0.1);
		CHECK(capture.Text() == "Ctrl+Shift+Alt+Super+P");
		CHECK(capture.Text().find("Mod") == std::string::npos);
	}

	SECTION("Super is part of a chord and survives the file") {
		const Fixture fixture;

		Chord super{ImGuiKey_K};
		super.Super = true;
		CHECK(super.Text() == "Super+K");
		CHECK_FALSE(super == Chord{ImGuiKey_K});

		const std::filesystem::path path = ScratchFile("atomic-keybinds-super.ini");
		Keybinds::Set(Action::Play, super);
		REQUIRE(Keybinds::Save(path));
		Keybinds::Reset();
		REQUIRE(Keybinds::Load(path));
		CHECK(Keybinds::Of(Action::Play) == super);
		std::filesystem::remove(path);
	}
}

TEST_CASE(
	"a registered row binds like an action, even when saved before it registered", "[studio][keybinds]"
) {
	SECTION("a registered row binds like an action") {
		const Fixture fixture;

		const Keybind &row =
			Keybinds::Register("test.panel.alpha", "Toggle Alpha", "Show Alpha", Scope::Global);
		CHECK(row.Bound == Action::Count);
		CHECK_FALSE(row.Keys.IsBound());
		CHECK(Keybinds::Find("test.panel.alpha") != nullptr);

		// Registering again finds the same row rather than adding a second.
		const size_t rows = Keybinds::All().size();
		Keybinds::Register("test.panel.alpha", "Toggle Alpha", "Show Alpha", Scope::Global);
		CHECK(Keybinds::All().size() == rows);

		// An id that is an action's finds the action's row.
		CHECK(Keybinds::Register("run.play", "Play", "", Scope::Global).Bound == Action::Play);

		// One chord, one row, across actions and registered rows alike.
		const Chord chord{ImGuiKey_E, true, true, false};
		Keybinds::Set(Action::Save, chord);
		REQUIRE(Keybinds::Set("test.panel.alpha", chord));
		CHECK(Keybinds::Find("test.panel.alpha")->Keys == chord);
		CHECK_FALSE(Keybinds::Of(Action::Save).IsBound());
		CHECK(Keybinds::Holder(chord)->Id == "test.panel.alpha");
		CHECK_FALSE(Keybinds::Set("test.panel.missing", chord));

		Keybinds::Reset();
		CHECK_FALSE(Keybinds::Find("test.panel.alpha")->Keys.IsBound());
	}

	SECTION("a saved key for a row registered later is kept and applied") {
		const Fixture fixture;

		const std::filesystem::path path = ScratchFile("atomic-keybinds-late.ini");
		{
			std::ofstream out(path, std::ios::trunc);
			out << "plugin.late.widget = Ctrl+Shift+L\n";
			out << "plugin.absent.widget = Alt+J\n";
		}
		REQUIRE(Keybinds::Load(path));
		CHECK(Keybinds::Find("plugin.late.widget") == nullptr);

		// The plugin starts after the file was read.
		const Keybind &late = Keybinds::Register("plugin.late.widget", "Toggle Late", "", Scope::Global);
		CHECK(late.Keys == Chord{ImGuiKey_L, true, true, false});

		// A plugin that did not run this time keeps its key in the file.
		REQUIRE(Keybinds::Save(path));
		Keybinds::Reset();
		{
			std::ifstream in(path);
			const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
			CHECK(text.find("plugin.absent.widget = Alt+J") != std::string::npos);
			CHECK(text.find("plugin.late.widget = Ctrl+Shift+L") != std::string::npos);
		}
		std::filesystem::remove(path);
	}
}
