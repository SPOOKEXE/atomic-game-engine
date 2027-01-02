#pragma once

// arch-waiver public-header: forward client API. Studio shows one in each played panel.

// The engine's Escape menu: a script of the engine in a world of its own.
//
// It owns a second `Universe`, so no name, tag, signal or message of a game or a plugin
// leads here. Its script runs with `ScriptOrigin::Engine`, comes out of the program itself,
// and knows the game only as the rows its `EngineMenuHost` copies to it.
//
// A frame of a host while the menu is open:
//   1. feed the pointer, keys and pads of this frame to `Update`, and none of them to the game
//   2. wrap the game's interface hook in `render::StackedInterface` with `Hook()` on top
//   3. mix `Signature()` into the signature of its interface
// When `Fallback()` answers, the host draws those rows itself: the script has failed.
// Closed, nothing here runs and nothing is drawn.
//
// @tier L13 · client

#include <engine/gui/Compile.hpp>
#include <engine/gui/Input.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/script/Host.hpp>
#include <engine/world/World.hpp>

#include <client/GuiInput.hpp>
#include <client/SettingRow.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::render {
	class FrameOverlayHook;
	class InterfacePass;
	class Renderer;
}

namespace engine::script {
	class Runtime;
}

namespace engine::world {
	class Universe;
}

namespace client {

	// The menu's own program, in Luau.
	std::string_view EngineMenuSource();

	// One frame for an open menu.
	//
	// @since v0.29
	struct EngineMenuFrame {
		// The screen, in the units pointer positions use, with the person's interface and text
		// sizes. The same one the host lays its game's interface out on.
		engine::gui::Screen Display;
		// The size of what is drawn into, in pixels.
		uint32_t PixelWidth = 0;
		uint32_t PixelHeight = 0;
		// What the person did, in the same coordinates. A press counts by its sample, not by
		// `Pointer.Down` alone. Escape is ignored here: it goes through `PressEscape`.
		GuiFrameInput Input;
		// The keys that are down, so that a held arrow moves on.
		engine::scene::KeyBits Held;
		// Whether fingers were used last. Rows are higher then.
		bool Touch = false;
		// The presentation clock.
		double Seconds = 0.0;
	};

	// What a host draws when the menu's script has failed: rows for `DrawMenuPanel`.
	//
	// @since v0.29
	struct EngineMenuFallback {
		std::string Title;
		std::vector<std::string> Rows;
		size_t Selected = 0;
		std::string Footer;
	};

	// @since v0.29
	class EngineMenu {
	  public:
		// How long after an Escape that the game got another one opens the menu whatever the
		// game does.
		static constexpr double ESCAPE_SECONDS = 1.0;

		// @param source The menu's program. Anything but the engine's own is for a test.
		explicit EngineMenu(std::string_view source = EngineMenuSource());
		~EngineMenu();
		EngineMenu(const EngineMenu &) = delete;
		EngineMenu &operator=(const EngineMenu &) = delete;

		// Says who answers it and who draws it. Starts nothing.
		//
		// @param host      Outlives this.
		// @param renderer  Null for a run that draws nothing. Outlives this.
		// @param pixelSize What the host opened its game's interface pass with.
		// @return `false` when there is a renderer and it gives no interface pass.
		bool Initialise(
			EngineMenuHost &host, engine::render::Renderer *renderer = nullptr, float pixelSize = 16.0f
		);

		// Gives back what the renderer lent, before the renderer goes.
		void Shutdown();

		// Starts the world and its script now rather than at the first `Open`.
		void Warm();

		void Open();
		void Close();
		void Toggle() {
			Shown ? Close() : Open();
		}
		bool IsOpen() const {
			return Shown;
		}

		// One press of Escape. In the menu it goes one step back, and out at last. Before that it
		// belongs to a text box the game has focused, but only once: a second press within
		// `ESCAPE_SECONDS` opens the menu.
		//
		// @param now          The presentation clock.
		// @param gameHasFocus Whether a text box of the game has the keyboard.
		// @return `false` when the press is the game's.
		bool PressEscape(double now, bool gameHasFocus);

		// Runs one frame of the open menu: the host's rows, this frame's input, and what the
		// person changed. Does nothing while closed.
		//
		// @return Whether the menu looks different than before.
		bool Update(const EngineMenuFrame &frame);

		// What draws the menu, or null while it is closed, failed or has no renderer.
		engine::render::FrameOverlayHook *Hook();

		// Changes whenever the picture does. 0 while closed.
		uint64_t Signature() const;

		// What to draw instead, while open and failed.
		const EngineMenuFallback *Fallback() const {
			return Shown && Failed ? &Instead : nullptr;
		}

		// For tests and counters.
		//@{
		size_t Steps() const {
			return Stepped;
		}
		const engine::gui::Compiled &List() const {
			return Compiled;
		}
		const engine::render::InterfacePass *Pass() const {
			return Interface.get();
		}
		engine::world::Universe *World() {
			return Universe.get();
		}
		engine::world::WorldId WorldId() const {
			return Menu;
		}
		//@}

	  private:
		class Surface;

		// What the script asked for. Done after its world is left, because a host may enter
		// worlds of its own to answer.
		struct Wish {
			enum class Kind : uint8_t { Set, Reset, Press, Leave, Resume };
			Kind What = Kind::Resume;
			std::string Id;
			std::string Value;
		};

		// One way through the rows, as the script hears it.
		enum class Step : uint8_t { Up, Down, Left, Right, Accept, Back, Reset, Previous, Next };

		bool Start();
		void Fail(std::string_view why);
		bool Tell(std::string_view what, engine::script::HostValue value);
		bool TellRows();
		void CollectSteps(const EngineMenuFrame &frame);
		bool RunWishes();
		bool Draw(const EngineMenuFrame &frame);
		bool UpdateFallback();

		std::string Source;
		EngineMenuHost *Host = nullptr;
		engine::render::Renderer *Renderer = nullptr;
		float PixelSize = 16.0f;

		std::unique_ptr<engine::world::Universe> Universe;
		engine::world::WorldId Menu;
		std::unique_ptr<Surface> Offered;
		std::shared_ptr<engine::script::Runtime> Vm;
		std::unique_ptr<engine::render::InterfacePass> Interface;
		engine::gui::Compiled Compiled;
		engine::gui::Router Router;

		std::vector<SettingRow> Rows;
		std::vector<engine::gui::SettingsMenuAction> GameRows;
		std::string LeaveText;
		// What the script was told last, so that an unchanged frame tells it nothing.
		bool RowsTold = false;
		bool TouchTold = false;
		std::vector<Wish> Wishes;
		std::vector<Step> Pending;
		EngineMenuFallback Instead;

		std::optional<double> GameEscape;
		double LastSeconds = 0.0;
		// The direction that is held, and when it moves again.
		std::optional<Step> HeldStep;
		double RepeatAt = 0.0;
		bool StickWasOut = false;

		size_t Stepped = 0;
		uint64_t Opened = 0;
		uint32_t DrawnWidth = 0;
		uint32_t DrawnHeight = 0;
		bool PointerWasDown = false;
		// The mouse as 0 and the fingers whose press began in the open menu.
		std::vector<uint32_t> Contacts;
		bool Shown = false;
		bool Failed = false;
	};
}
