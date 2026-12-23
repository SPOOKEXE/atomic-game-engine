#include <engine/input/Automation.hpp>
#include <engine/script/VirtualDeviceService.hpp>
#include <engine/world/Universe.hpp>

#include <SDL3/SDL_video.h>

#include <client/Client.hpp>
#include <client/ScriptInput.hpp>

namespace client {

	namespace {
		// A script that taps a key now and then keeps the line up between the taps.
		constexpr double DRIVEN_SECONDS = 1.5;
		constexpr double SAID_SECONDS = 3.0;
	}

	void ScriptInputNotice::Toggle(double now) {
		Allowed = !Allowed;
		SaidUntil = now + SAID_SECONDS;
		DrivenUntil = 0.0;
	}

	void ScriptInputNotice::Update(bool driving, double now) {
		if (driving && Allowed) DrivenUntil = now + DRIVEN_SECONDS;
		if (now < DrivenUntil)
			Line = "A script controls the input. " + Key + " stops it";
		else if (now < SaidUntil)
			Line = Allowed ? std::string("Scripts may control the input")
						   : "Scripts may not control the input. " + Key + " allows it";
		else
			Line.clear();
	}

	engine::input::AutomationSurface Client::AutomationSurface() const {
		int width = Settings.Width;
		int height = Settings.Height;
		if (Window != nullptr) (void)SDL_GetWindowSize(Window, &width, &height);
		return {
			Window == nullptr ? 0 : SDL_GetWindowID(Window),
			engine::core::Vector2{static_cast<float>(width), static_cast<float>(height)}
		};
	}

	void Client::DriveScriptInput() {
		const engine::input::AutomationSurface surface = AutomationSurface();
		const engine::input::AutomationDriver::Sink sink{
			// The game's input and nothing else: a script reaches neither the client's own
			// keys nor its menus and panels.
			.Feed =
				[&](const SDL_Event &event) {
					std::vector<SDL_Event> fingers;
					const bool taken =
						Device.Take(event, surface.Size.X, surface.Size.Y, TextInputActive, fingers);
					for (const SDL_Event &finger : fingers)
						(void)Input.HandleSyntheticEvent(finger);
					if (!taken) (void)Input.HandleSyntheticEvent(event);
				},
			.Cancel =
				[&] {
					Input.CancelSyntheticInput();
					Device.Mouse = {};
					Device.MouseHeld = false;
				},
		};

		const engine::world::WorldId world = InterfaceWorld();
		if (AutomatedWorld.IsValid() && AutomatedWorld != world) {
			if (Universe_->NameOf(AutomatedWorld).IsValid())
				Universe_->Enter(AutomatedWorld, [&](engine::ecs::Store &store) {
					Automation.Leave(store, sink);
				});
			else
				Automation.Leave(sink);
		}
		AutomatedWorld = world;

		bool driving = false;
		if (world.IsValid()) {
			// A window in the background and an open menu take the game's input away
			// from the player, so they take it from a script too.
			auto blocked = engine::scene::AutomationRefusal::None;
			if (!ScriptInput.Allowed)
				blocked = engine::scene::AutomationRefusal::StoppedByUser;
			else if (!Input.State().Focused || Menu.IsOpen())
				blocked = engine::scene::AutomationRefusal::NotFocused;
			Universe_->Enter(world, [&](engine::ecs::Store &store) {
				engine::script::ReapEndedRuntimes(store);
				const size_t fed =
					Automation.Drive(store, surface, Input.State().MousePosition, blocked, sink);
				driving = fed > 0 || engine::scene::EnsureAutomation(store).Active();
			});
		}
		ScriptInput.Update(driving, Clock.Now());
	}
}
