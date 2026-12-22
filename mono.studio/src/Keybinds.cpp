#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string_view>
#include <studio/Keybinds.hpp>

namespace studio {

	namespace {
		// One built-in row. Plain pointers so the table stays `constexpr`;
		// `Keybind` owns its strings because registered rows are built at run
		// time.
		struct DefaultRow {
			Action Bound;
			const char *Id;
			const char *Name;
			const char *Description;
			Scope Where;
			Chord Keys;
		};

		// The defaults, and they are Roblox Studio's where Studio has one.
		//
		// **Only established editor conventions ship bound.** Undo, redo,
		// search and the palette are commands people reach for without visiting
		// preferences; Escape is the settings door the client and Studio Play
		// share. Other editor commands remain reachable from menus and are bound
		// deliberately through the Keybinds page.
		//
		// Shipping a key nobody asked for is how F5 came to mean Play in one
		// place and Stop in another, spelled out in three files. A central table
		// cannot drift, and a binding added here carries its scope with it.
		//
		// Ordered by what they do rather than alphabetically, because that is
		// the order somebody scans a shortcut list in: the file, then running,
		// then editing, then the panels.
		constexpr std::array<DefaultRow, static_cast<size_t>(Action::Count)> DEFAULTS{{
			{Action::NewGame, "file.new", "New Game", "Start an empty universe", Scope::Global, {}},
			{Action::OpenGame, "file.open", "Open Game", "Open a game or universe file", Scope::Global, {}},
			{Action::Save, "file.save", "Save", "Write the game to its file", Scope::Global, {}},
			{Action::SaveAs, "file.saveas", "Save As", "Write the game somewhere new", Scope::Global, {}},
			{Action::NewWorld,
			 "world.new",
			 "New World",
			 "Add an empty scene to the universe",
			 Scope::Global,
			 {}},

			{Action::Play,
			 "run.play",
			 "Play",
			 "Run the server and a client in this process",
			 Scope::Global,
			 {}},
			{Action::RunServer, "run.server", "Run", "Run the server's scripts only", Scope::Global, {}},
			{Action::Stop, "run.stop", "Stop", "Stop and restore the scene as it was", Scope::Global, {}},
			{Action::StopAll, "run.stopall", "Stop All", "Stop every running scene", Scope::Global, {}},
			{Action::ClientSettings,
			 "run.client_settings",
			 "Client Settings",
			 "Open the in-game settings while Play is running",
			 Scope::Viewport,
			 {ImGuiKey_Escape, false, false, false}},

			// **Every non-text editor panel, but not a focused text field.** A
			// script owns Ctrl+Z for its own text undo, while world history should
			// work whether the author was using the tree, a viewport or a property
			// panel. `DrawShortcuts` leaves when imgui says text input owns keys.
			{Action::Undo,
			 "edit.undo",
			 "Undo",
			 "Reverse the last edit",
			 Scope::Editor,
			 {ImGuiKey_Z, true, false, false}},
			{Action::Redo,
			 "edit.redo",
			 "Redo",
			 "Reapply the last undone edit",
			 Scope::Editor,
			 {ImGuiKey_Z, true, true, false}},

			{Action::Duplicate,
			 "edit.duplicate",
			 "Duplicate",
			 "Copy the selection beside itself",
			 Scope::Tree,
			 {}},
			{Action::Delete, "edit.delete", "Delete", "Delete the selection", Scope::Tree, {}},
			{Action::SelectNone, "edit.selectnone", "Select None", "Clear the selection", Scope::Tree, {}},

			// **Unbound, like everything else here, and F2 was asked for.**
			// `tests/Keybinds.cpp` holds the rule above still: every action
			// ships unbound, because a default nobody asked for is how one key
			// came to mean two things in three files. Shipping F2 would have
			// been a decision to override a tested invariant to save one visit
			// to the Keybinds page - so the action is here, the operator and
			// the tree's context menu make it reachable, and F2 is one binding
			// away rather than baked in.
			{Action::Rename, "edit.rename", "Rename", "Rename the selected instance", Scope::Tree, {}},

			// **`Viewport`, and that scope is the whole reason these can be
			// digits at all.** A plain `1` bound globally is a `1` the script
			// editor never sees and a rename field swallows; scoped here it can
			// only fire while somebody is working in a picture of the world,
			// which is the only place a handle exists to switch between.
			{Action::ToolSelect,
			 "tool.select",
			 "Select Tool",
			 "Click to select, with no handles",
			 Scope::Viewport,
			 {}},
			{Action::ToolMove,
			 "tool.move",
			 "Move Tool",
			 "Drag an axis to move the selection",
			 Scope::Viewport,
			 {}},
			{Action::ToolRotate,
			 "tool.rotate",
			 "Rotate Tool",
			 "Drag a ring to turn the selection",
			 Scope::Viewport,
			 {}},
			{Action::ToolScale,
			 "tool.scale",
			 "Scale Tool",
			 "Drag an axis to resize the selection",
			 Scope::Viewport,
			 {}},
			{Action::ToolPaintMask,
			 "tool.paintMask",
			 "Paint Mask Tool",
			 "Drag over a surface to paint a named mask",
			 Scope::Viewport,
			 {}},

			{Action::ShowStatistics,
			 "panel.statistics",
			 "Statistics",
			 "Show the frame rate panel",
			 Scope::Global,
			 {}},
			{Action::ShowFrameGraph,
			 "panel.framegraph",
			 "CPU FrameGraph",
			 "Show where the frame's CPU time went",
			 Scope::Global,
			 {}},
			{Action::ShowGpuFrameGraph,
			 "panel.gpuframegraph",
			 "GPU FrameGraph",
			 "Show where the frame's GPU time went",
			 Scope::Global,
			 {}},
			{Action::ShowHeap, "panel.heap", "CPU Heap", "Show where the memory went", Scope::Global, {}},
			{Action::ShowGpuHeap,
			 "panel.gpuheap",
			 "GPU Heap",
			 "Show where the GPU memory went",
			 Scope::Global,
			 {}},
			{Action::ShowPreferences,
			 "panel.preferences",
			 "Preferences",
			 "Show or hide Studio preferences",
			 Scope::Global,
			 {}},

			// Ctrl+Shift+P, the palette key VS Code and its descendants share.
			{Action::CommandPalette,
			 "panel.palette",
			 "Command Palette",
			 "Find and run any command",
			 Scope::Global,
			 {ImGuiKey_P, true, true, false}},
			{Action::SearchAllReplaceAll,
			 "script.search_replace_all",
			 "Search-All-Replace-All",
			 "Open script search and replace across the active script",
			 Scope::Script,
			 {ImGuiKey_F, true, true, false}},
			// F2 to match the shipped client, so the key is the same in Play.
			{Action::TakeScreenshot,
			 "view.screenshot",
			 "Screenshot",
			 "Save a 1920x1080 image of the selected viewport",
			 Scope::Global,
			 {ImGuiKey_F2, false, false, false}},
			// F11 as in the shipped client: a script that plays must be stoppable
			// without looking for how.
			{Action::ToggleScriptInput,
			 "run.script_input",
			 "Script Input",
			 "Stop scripts from controlling the played world's input, or allow them again",
			 Scope::Global,
			 {ImGuiKey_F11, false, false, false}},
		}};

		// The live table: one row per `DEFAULTS` entry in that order, then the
		// rows `Register` added. `Saved` holds chords `Load` read for ids that
		// have no row yet.
		struct BindingTable {
			std::vector<Keybind> Rows;
			std::map<std::string, size_t, std::less<>> ById;
			std::map<std::string, Chord, std::less<>> Saved;
		};

		Keybind RowFromDefault(const DefaultRow &row) {
			return Keybind{row.Bound, row.Id, row.Name, row.Description, row.Where, row.Keys};
		}

		BindingTable &LiveBindings() {
			static BindingTable table = [] {
				BindingTable built;
				for (const DefaultRow &row : DEFAULTS) {
					built.ById.emplace(row.Id, built.Rows.size());
					built.Rows.push_back(RowFromDefault(row));
				}
				return built;
			}();
			return table;
		}

		// Where the keyboard is this frame. Reset by the interface layer before
		// anything asks. See `Keybinds::SetScope`.
		Scope &ActiveScope() {
			static Scope scope = Scope::Global;
			return scope;
		}

		// The frame a binding was last changed on. See `Keybinds::Set`.
		int &LastBoundFrame() {
			static int frame = -1;
			return frame;
		}

		// imgui's frame counter, or -1 where there is no imgui.
		//
		// **Guarded, because this table is used without a context.**
		// `tests/Keybinds.cpp` exercises `Set` and `Of` directly and
		// `Editor::Initialise` reads the saved bindings before the context
		// exists; `ImGui::GetFrameCount` dereferences the current context and
		// there is not always one. Answering -1 there is the honest value: it
		// can never equal a real frame, so the guard in `Fired` is simply off.
		int CurrentFrame() {
			return ImGui::GetCurrentContext() != nullptr ? ImGui::GetFrameCount() : -1;
		}

		// Where an action's row sits in the table.
		//
		// **Found by searching `DEFAULTS` for the action rather than by casting
		// it.** The enum and the table are two lists of the same things and
		// were once written in different orders, so a cast subscript wired
		// "Select Tool" to the frame graph's row. A row is found by what it says
		// it binds, which is the only thing that can be right.
		size_t IndexOf(Action action) {
			static const std::array<size_t, static_cast<size_t>(Action::Count)> table = [] {
				std::array<size_t, static_cast<size_t>(Action::Count)> found{};
				found.fill(0);
				for (size_t at = 0; at < std::size(DEFAULTS); at++) {
					const auto slot = static_cast<size_t>(DEFAULTS[at].Bound);
					if (slot < found.size()) {
						found[slot] = at;
					}
				}
				return found;
			}();

			const auto index = static_cast<size_t>(action);
			return index < table.size() ? table[index] : 0;
		}

		Keybind *RowById(std::string_view id) {
			BindingTable &table = LiveBindings();
			const auto found = table.ById.find(id);
			return found != table.ById.end() ? &table.Rows[found->second] : nullptr;
		}

		// Binds one row. **Cleared from whoever else held the chord first.** Two
		// rows on one chord is a key that does two things, and which one happens
		// depends on the order `DrawShortcuts` happens to test them in.
		void BindRow(Keybind &target, Chord chord) {
			if (chord.IsBound()) {
				for (Keybind &binding : LiveBindings().Rows) {
					if (&binding != &target && binding.Keys == chord) {
						binding.Keys = Chord{};
					}
				}
			}
			target.Keys = chord;

			// **The frame the binding changed, so it cannot also fire on it.**
			// A capture commits while its keys may still be down, and
			// `ImGui::IsKeyPressed(key, false)` is true for the whole frame of a
			// press - so the press that set Ctrl+D to Duplicate could duplicate
			// the selection later in the same frame. A frame number rather than
			// a flag somebody has to clear: the guard expires by itself.
			LastBoundFrame() = CurrentFrame();
		}

		// Text before the key: `Ctrl+Shift+`. Written once for `Text`, the
		// live capture and the file, which all spell modifiers the same way.
		std::string ModifierPrefix(const Chord &chord) {
			std::string text;
			if (chord.Ctrl) {
				text += "Ctrl+";
			}
			if (chord.Shift) {
				text += "Shift+";
			}
			if (chord.Alt) {
				text += "Alt+";
			}
			if (chord.Super) {
				text += "Super+";
			}
			return text;
		}

		bool FiredRow(const Keybind &binding) {
			// **Nothing fires on the frame a binding was set.** See `BindRow`. The
			// whole dispatcher rather than the one row, because the press that
			// bound Ctrl+D may also be somebody else's chord - and a frame in
			// which the shortcuts do nothing at all is not a frame anybody
			// notices.
			if (const int frame = CurrentFrame(); frame >= 0 && frame == LastBoundFrame()) {
				return false;
			}

			const Chord chord = binding.Keys;
			if (!chord.IsBound()) {
				return false;
			}

			// **Scoped, so a key can mean different things in different panels.**
			// A global binding fires wherever the editor has focus. Editor
			// history runs in any non-script panel, and all other bindings fire
			// only in the panel they belong to. Without this a plain `Delete`
			// bound for the tree would delete the selection while somebody was
			// typing in a script.
			//
			// Selection commands also fire in a viewport, which shows the same
			// selection the tree does. Not in every panel: a node graph has a
			// selection of its own and takes Delete and Ctrl+D for it.
			const bool active = binding.Where == ActiveScope() ||
								(binding.Where == Scope::Tree && ActiveScope() == Scope::Viewport);
			const bool editor = binding.Where == Scope::Editor && ActiveScope() != Scope::Script;
			if (binding.Where != Scope::Global && !active && !editor) {
				return false;
			}

			if (!ImGui::IsKeyPressed(chord.Key, false)) {
				return false;
			}

			// **Exactly, not at least.** `Ctrl+S` firing on `Ctrl+Shift+S` means
			// Save As also saves, which is the kind of thing that silently
			// overwrites the wrong file.
			const ImGuiIO &io = ImGui::GetIO();
			return io.KeyCtrl == chord.Ctrl && io.KeyShift == chord.Shift && io.KeyAlt == chord.Alt &&
				   io.KeySuper == chord.Super;
		}

		void AddModifier(Chord &chord, Modifier modifier) {
			switch (modifier) {
			case Modifier::None:
				break;
			case Modifier::Ctrl:
				chord.Ctrl = true;
				break;
			case Modifier::Shift:
				chord.Shift = true;
				break;
			case Modifier::Alt:
				chord.Alt = true;
				break;
			case Modifier::Super:
				chord.Super = true;
				break;
			}
		}

		bool HoldsKey(std::span<const ImGuiKey> keys, ImGuiKey key) {
			return std::find(keys.begin(), keys.end(), key) != keys.end();
		}
	}

	Modifier ModifierOf(ImGuiKey key) {
		switch (static_cast<int>(key)) {
		case ImGuiKey_LeftCtrl:
		case ImGuiKey_RightCtrl:
		case ImGuiKey_ReservedForModCtrl:
		case ImGuiMod_Ctrl:
			return Modifier::Ctrl;
		case ImGuiKey_LeftShift:
		case ImGuiKey_RightShift:
		case ImGuiKey_ReservedForModShift:
		case ImGuiMod_Shift:
			return Modifier::Shift;
		case ImGuiKey_LeftAlt:
		case ImGuiKey_RightAlt:
		case ImGuiKey_ReservedForModAlt:
		case ImGuiMod_Alt:
			return Modifier::Alt;
		case ImGuiKey_LeftSuper:
		case ImGuiKey_RightSuper:
		case ImGuiKey_ReservedForModSuper:
		case ImGuiMod_Super:
			return Modifier::Super;
		default:
			return Modifier::None;
		}
	}

	bool IsKeyboardKey(ImGuiKey key) {
		// imgui orders the named keys keyboard first, then gamepad, then mouse,
		// then the four mod keys.
		const bool keyboard = key >= ImGuiKey_NamedKey_BEGIN && key < ImGuiKey_GamepadStart;
		return keyboard || ModifierOf(key) != Modifier::None;
	}

	void KeyCapture::Begin(std::span<const ImGuiKey> held) {
		Keys = Chord{};
		Held.clear();
		Ignored.assign(held.begin(), held.end());
		ChangedSeconds = 0.0;
	}

	KeyCapture::Outcome KeyCapture::Update(std::span<const ImGuiKey> held, double nowSeconds) {
		// A key held when the capture began counts only once it has been let go
		// and pressed again.
		std::erase_if(Ignored, [&](ImGuiKey key) { return !HoldsKey(held, key); });

		std::vector<ImGuiKey> now;
		for (const ImGuiKey key : held) {
			if (!HoldsKey(Ignored, key) && !HoldsKey(now, key)) {
				now.push_back(key);
			}
		}

		const bool changed =
			now.size() != Held.size() ||
			std::any_of(now.begin(), now.end(), [&](ImGuiKey key) { return !HoldsKey(Held, key); });

		if (!changed) {
			const bool settled = nowSeconds - ChangedSeconds >= SETTLE_SECONDS;
			return Keys.IsBound() && !Held.empty() && settled ? Outcome::Bound : Outcome::Waiting;
		}

		const Chord before = Keys;
		for (const ImGuiKey key : now) {
			const Modifier modifier = ModifierOf(key);
			if (modifier != Modifier::None) {
				AddModifier(Keys, modifier);
			} else if (!HoldsKey(Held, key)) {
				// The newest key wins: a chord has one, and the last one pressed
				// is the one somebody is still deciding on.
				Keys.Key = key;
			}
		}
		Held = std::move(now);
		ChangedSeconds = nowSeconds;

		// Plain Escape is how the page says "unbound". With a modifier held it
		// is an ordinary key, so Shift+Escape can still be bound.
		const bool modifiers = Keys.Ctrl || Keys.Shift || Keys.Alt || Keys.Super;
		if (Keys.Key == ImGuiKey_Escape && !before.IsBound() && !modifiers) {
			return Outcome::Cleared;
		}

		if (Held.empty()) {
			// Everything let go. With a key gathered that is the chord, at once;
			// with only modifiers it was a false start, so begin again.
			if (Keys.IsBound()) {
				return Outcome::Bound;
			}
			Keys = Chord{};
		}
		return Outcome::Waiting;
	}

	std::string KeyCapture::Text() const {
		std::string text = ModifierPrefix(Keys);
		if (Keys.IsBound()) {
			return text + ImGui::GetKeyName(Keys.Key);
		}
		if (!text.empty()) {
			text.pop_back();
		}
		return text;
	}

	std::string Chord::Text() const {
		if (!IsBound()) {
			return {};
		}

		// imgui's own name for the key, so a name never has to be written down
		// twice - and so a key this table has never heard of still reads as
		// something rather than as a number.
		return ModifierPrefix(*this) + ImGui::GetKeyName(Key);
	}

	std::span<Keybind> Keybinds::All() {
		return LiveBindings().Rows;
	}

	const Keybind *Keybinds::Find(std::string_view id) {
		return RowById(id);
	}

	const Keybind &Keybinds::Register(
		std::string_view id, std::string_view name, std::string_view description, Scope where
	) {
		if (const Keybind *found = RowById(id)) {
			return *found;
		}

		BindingTable &table = LiveBindings();
		table.ById.emplace(std::string(id), table.Rows.size());
		table.Rows.push_back(
			Keybind{
				Action::Count, std::string(id), std::string(name), std::string(description), where, Chord{}
			}
		);

		// A chord the file named before this row existed. Applied through `BindRow`
		// so it takes the chord from whoever had it, as `Load` does.
		if (const auto saved = table.Saved.find(id); saved != table.Saved.end()) {
			const Chord chord = saved->second;
			table.Saved.erase(saved);
			BindRow(table.Rows.back(), chord);
		}
		return table.Rows.back();
	}

	Chord Keybinds::Of(Action action) {
		return LiveBindings().Rows[IndexOf(action)].Keys;
	}

	void Keybinds::Set(Action action, Chord chord) {
		BindRow(LiveBindings().Rows[IndexOf(action)], chord);
	}

	bool Keybinds::Set(std::string_view id, Chord chord) {
		Keybind *row = RowById(id);
		if (row == nullptr) {
			return false;
		}
		BindRow(*row, chord);
		return true;
	}

	void Keybinds::Reset() {
		BindingTable &table = LiveBindings();
		for (size_t at = 0; at < table.Rows.size(); at++) {
			table.Rows[at].Keys = at < std::size(DEFAULTS) ? DEFAULTS[at].Keys : Chord{};
		}
		table.Saved.clear();
	}

	void Keybinds::SetScope(Scope scope) {
		ActiveScope() = scope;
	}

	Scope Keybinds::CurrentScope() {
		return ActiveScope();
	}

	const Keybind *Keybinds::Holder(Chord chord, std::string_view ignore) {
		if (!chord.IsBound()) {
			return nullptr;
		}

		for (const Keybind &binding : LiveBindings().Rows) {
			if (binding.Id != ignore && binding.Keys == chord) {
				return &binding;
			}
		}
		return nullptr;
	}

	bool Keybinds::Fired(Action action) {
		return FiredRow(LiveBindings().Rows[IndexOf(action)]);
	}

	bool Keybinds::Fired(std::string_view id) {
		const Keybind *row = RowById(id);
		return row != nullptr && FiredRow(*row);
	}

	bool Keybinds::FiredRegistered() {
		const std::span<const Keybind> rows = LiveBindings().Rows;
		for (const Keybind &row : rows.subspan(std::size(DEFAULTS))) {
			// Registered rows ship unbound, so most stop at this check.
			if (row.Keys.IsBound() && FiredRow(row)) {
				return true;
			}
		}
		return false;
	}

	std::vector<ImGuiKey> Keybinds::HeldKeys() {
		std::vector<ImGuiKey> held;
		for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; key++) {
			const auto candidate = static_cast<ImGuiKey>(key);
			if (IsKeyboardKey(candidate) && ImGui::IsKeyDown(candidate)) {
				held.push_back(candidate);
			}
		}
		return held;
	}

	namespace {
		// **The key's name in the file, not its number.** `ImGuiKey` values move
		// between imgui versions, so a file holding integers would rebind
		// somebody's editor when the vendored library was updated - silently,
		// and to whatever key happened to take the number.
		std::string NameOfKey(ImGuiKey key) {
			const char *name = ImGui::GetKeyName(key);
			return name != nullptr ? std::string(name) : std::string();
		}

		ImGuiKey KeyOfName(std::string_view name) {
			if (name.empty()) {
				return ImGuiKey_None;
			}
			for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; key++) {
				const char *candidate = ImGui::GetKeyName(static_cast<ImGuiKey>(key));
				if (candidate != nullptr && name == candidate) {
					return static_cast<ImGuiKey>(key);
				}
			}
			return ImGuiKey_None;
		}

		std::string ChordInFile(const Chord &chord) {
			return chord.IsBound() ? ModifierPrefix(chord) + NameOfKey(chord.Key) : std::string();
		}
	}

	bool Keybinds::Save(const std::filesystem::path &path) {
		std::ofstream out(path, std::ios::trunc);
		if (!out) {
			return false;
		}

		out << "# atomic studio keybinds\n";
		out << "# one line per command: id = Ctrl+Shift+Key, or id = for unbound\n";

		for (const Keybind &binding : LiveBindings().Rows) {
			out << binding.Id << " = " << ChordInFile(binding.Keys) << "\n";
		}

		// Rows that never registered this run, such as a plugin that did not
		// start. Their keys are somebody's choice and outlive one session.
		for (const auto &[id, chord] : LiveBindings().Saved) {
			out << id << " = " << ChordInFile(chord) << "\n";
		}

		return out.good();
	}

	bool Keybinds::Load(const std::filesystem::path &path) {
		std::ifstream in(path);
		if (!in) {
			// **Not an error.** A fresh install has no file and every action
			// keeps its default, which is the behaviour somebody expects the
			// first time they open the editor.
			return false;
		}

		std::string line;
		while (std::getline(in, line)) {
			if (line.empty() || line.front() == '#') {
				continue;
			}

			const size_t equals = line.find('=');
			if (equals == std::string::npos) {
				continue;
			}

			auto trim = [](std::string_view text) {
				while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
					text.remove_prefix(1);
				}
				while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
					text.remove_suffix(1);
				}
				return text;
			};

			const std::string_view id = trim(std::string_view(line).substr(0, equals));
			const std::string_view value = trim(std::string_view(line).substr(equals + 1));
			if (id.empty()) {
				continue;
			}

			Chord chord;
			std::string_view rest = value;
			for (;;) {
				if (rest.starts_with("Ctrl+")) {
					chord.Ctrl = true;
					rest.remove_prefix(5);
				} else if (rest.starts_with("Shift+")) {
					chord.Shift = true;
					rest.remove_prefix(6);
				} else if (rest.starts_with("Alt+")) {
					chord.Alt = true;
					rest.remove_prefix(4);
				} else if (rest.starts_with("Super+")) {
					chord.Super = true;
					rest.remove_prefix(6);
				} else {
					break;
				}
			}

			chord.Key = KeyOfName(rest);

			// An unreadable key name clears the binding rather than leaving the
			// default in place: the file said something about this command, and
			// guessing it meant the default would be inventing an answer.
			if (!chord.Key) {
				chord = Chord{};
			}

			// **An id with no row is kept, not refused.** It is a panel or
			// plugin row that registers later, or a command from a later build;
			// `Register` applies it and `Save` writes it back either way.
			Keybind *found = RowById(id);
			if (found == nullptr) {
				LiveBindings().Saved[std::string(id)] = chord;
				continue;
			}

			// Saved bindings take precedence over defaults added by newer builds.
			BindRow(*found, chord);
		}

		return true;
	}
}
