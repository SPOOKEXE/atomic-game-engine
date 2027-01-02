#pragma once

// The window, and everything that is not a value.
//
// **The launcher is a window over `Plan.hpp` and a spawn through
// `Supervisor.hpp`, and it links neither the client, the server, the origin nor
// the editor.** That is what keeps it a `client`-tier program with no tier
// escape at all, and it is why it works the same whether the tree beside it was
// built an hour ago or is missing half its programs.
//
// **Why a window rather than a terminal.** The launcher is the first thing a
// person opens, and the modes it offers end in a window every time - a game, an
// editor, or a server whose log you want beside them. Being the odd one out
// would have been a decision to explain.
//
// **The frame is a UI-only frame, and it still submits one `render::View`.**
// `Renderer::Render` returns without presenting when handed no views at all, so
// the empty default view below is not ceremony: it is what makes the frame
// reach the swapchain with nothing but the interface drawn into it.
//
// @tier L13 · client
// @since v0.18

#include <engine/control/Server.hpp>
#include <engine/control/Surface.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/interface/Overlay.hpp>
#include <engine/ui/Interface.hpp>

#include <cstdint>
#include <launcher/AddressBook.hpp>
#include <launcher/Catalogue.hpp>
#include <launcher/Description.hpp>
#include <launcher/Plan.hpp>
#include <launcher/Supervisor.hpp>
#include <map>
#include <memory>
#include <string>

struct SDL_Window;

namespace network {
	class Presence;
}

namespace launcher {

	// How one run of the launcher is set up.
	//
	// @since v0.18
	struct Options {
		// Window width in pixels.
		int Width = 1100;

		// Window height in pixels.
		int Height = 720;

		// What every font and padding is multiplied by.
		float Scale = 1.0f;

		// Run with no window. Needs a frame budget or an MCP listener with a
		// quit action, because otherwise nothing can end the run.
		bool Headless = false;

		// Loopback MCP port, or -1 when control is disabled.
		int ControlPort = -1;

		// Exit after this many presented frames, or negative for no limit.
		int64_t MaximumFrames = -1;

		// The mode to open on, or empty for the front screen.
		std::string StartMode;

		// A `.agame` or `.aworld` opened on the command line. The Play form
		// arrives with this already in its `game` row, so a game folder
		// needs nothing but a launcher and the file beside it.
		std::filesystem::path Game;

		// Read shaders and data from here rather than beside the binary.
		std::filesystem::path Assets;
	};

	// The launcher's window, its screens and the child it is watching.
	class Launcher {
	  public:
		friend struct LauncherControlProbe;
		Launcher();
		~Launcher();

		Launcher(const Launcher &) = delete;
		Launcher &operator=(const Launcher &) = delete;

		// Starts the interface and asks every staged program what it accepts.
		//
		// @param options How to set it up.
		// @return `false` when the window, the renderer or the interface refused.
		bool Initialise(const Options &options);

		// Runs until the window is closed or the frame budget runs out.
		//
		// @return The process exit code: zero unless a child could not be
		//         started at all, which is the one failure a launcher is
		//         responsible for.
		int Run();

	  private:
		void InstallControl();
		void PumpControl();
		void DispatchControlInput(const engine::control::InputAutomationEvent &event);
		// One frame: events, then widgets, then a present.
		void Frame(float frameSeconds);

		// The front screen - one button per mode, greyed where the program is
		// not staged.
		void DrawModes();

		// One mode's form: a heading, a search, and three tabs.
		void DrawForm();

		// The Join screen's server browser: sessions announcing on the local
		// subnet, plus the saved address book. Picking a row fills the form's
		// `connect` row; the book is persisted on every change.
		void DrawServerBrowser();

		// Puts an address into the open form's `connect` row and turns it on.
		void SetConnect(const std::string &address);

		// The pinned block - what this mode is, in five or six rows.
		void DrawCommonTab(const Mode &mode, const Description &description);

		// Every option the program declared, grouped by name prefix.
		void DrawAllTab(const Description &description);

		// `core::Flags`' declared table, grouped by dotted prefix.
		void DrawSettingsTab(const Description &description);

		// The one browse dialog every path row shares, and what it lands in.
		void DrawBrowseDialogs();

		// What a supervised child is doing, and the buttons that act on it.
		void DrawSupervision();

		// The command line the Launch button will run, and the button.
		void DrawLaunch();

		// One option's row - a checkbox, a field, and its buttons.
		//
		// Drawn inside a three-column table so a long name cannot push a value
		// field off the panel, which is what a fixed `SameLine` offset did.
		void DrawOption(const DescribedOption &option, size_t row);

		// A row's value as a list to pick from, with a filter above it.
		//
		// @return Whether a value was picked.
		bool DrawChoices(const DescribedOption &option, std::string &value);

		// Every row naming this option, in form order.
		//
		// A separate pass rather than an index, because `+`, `-` and a
		// multi-folder pick all change the row count *while* the form is being
		// drawn - so a loop holding an index from before the change walks off
		// the end of the vector.
		void DrawRowsOf(const DescribedOption &option);

		// Opens a mode, building its form from what its program declared.
		void Open(const Mode &mode);

		// Starts the current form's command line.
		void Launch();

		Options Settings;
		SDL_Window *Window = nullptr;
		engine::render::Renderer Renderer;
		engine::render::OverlayImage Overlay;
		engine::ui::Interface Interface;
		engine::control::Server ControlServer;
		engine::control::Surface ControlSurface{
			"launcher", "Open modes, configure child options, and supervise a staged program."
		};
		engine::control::HookLease LauncherControlHook;
		std::vector<engine::control::HookLease> BuiltinControlHooks;
		bool ControlOnly = false;
		std::vector<engine::control::InputAutomationEvent> DeferredControlRelease;

		std::vector<Mode> Catalogue;
		Descriptions Programs;

		// Which mode is open, or empty on the front screen.
		std::string Open_;

		// One form per mode id, kept while the launcher is open so that
		// stepping out to the front screen and back does not lose what somebody
		// typed. **Not persisted between runs** - that is a profiles feature and
		// it is not this version's.
		std::map<std::string, Form, std::less<>> Forms;

		// What the search box holds, per mode.
		std::string Query;

		// What the filter of the open list of choices holds.
		std::string ChoiceQuery;

		// Whether the previous frame had a search running.
		//
		// A search forces every group with a hit open, because a match hidden
		// inside a collapsed header reads as no match at all. This is what lets
		// the groups close again when the box is cleared, without the override
		// running on every other frame and making the headers unclickable - see
		// `ForceHeaderState`.
		bool WasSearching = false;

		// The path a browse dialog is editing, and the row it belongs to.
		std::string BrowsePath;
		size_t BrowseRow = 0;

		// Which of the three dialogs the last Browse button asked for. One
		// dialog each, shared by every row, because only one can be open and a
		// popup per option would be forty popups.
		enum class Browsing : uint8_t { None, File, Folder, Folders };
		Browsing BrowseKind = Browsing::None;

		// Set by a Browse button, consumed by `DrawBrowseDialogs`.
		//
		// **The request is recorded rather than acted on, and it has to be.**
		// `ImGui::OpenPopup` names the popup against the id stack at the moment
		// it is called, and a Browse button is called from inside a row's
		// `PushID` inside a table inside the scrolling child - three levels
		// deeper than the `BeginPopupModal` that has to match it. Opening from
		// there produces an id nothing ever begins, so the button highlights,
		// the tooltip shows, and no dialog appears. Deferring to the one place
		// the modal lives makes both ends agree by construction.
		bool BrowseRequested = false;

		Supervisor Child;

		// Discover-only presence for the Join screen, opened lazily on first
		// use. It announces nothing; it only listens for servers on the subnet.
		std::unique_ptr<network::Presence> Browser;

		// Saved addresses for the Join screen, and where they live on disk.
		AddressBook Book;
		std::filesystem::path BookPath;
		std::string BookName;
		std::string BookAddress;

		// The last thing that went wrong, shown until something else happens.
		std::string Failure;

		int64_t FramesDrawn = 0;
		bool Quit = false;
	};
}
