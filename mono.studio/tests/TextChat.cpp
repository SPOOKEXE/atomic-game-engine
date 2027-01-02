#include <engine/game/Game.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <memory>
#include <string>
#include <studio/PlayLink.hpp>

TEST_SUITE_ID("studio.textchat")
TEST_DEPENDS("engine.script.textchat")

using namespace engine;

namespace {
	// Two Play clients in a world whose scripts are `language`. Each client's
	// script sends one line, and each replica's default chat window shows both.
	// @param network The profile both clients are on.
	void PlayChat(script::Language language, std::string_view network = "off") {
		const bool javascript = language == script::Language::JavaScript;
		const std::string path = javascript ? "studio-chat-client.js" : "studio-chat-client.luau";
		parallel::Jobs::Start(1);
		scene::RegisterSceneClasses();
		gui::RegisterGuiClasses();
		(void)script::ScriptClass();
		world::Universe worlds;
		world::WorldSettings settings;
		settings.Name = core::Name("textchat.studio");
		settings.TickRate = 60;
		const world::WorldId authority = worlds.Create(settings);
		std::shared_ptr<script::Runtime> runtime;
		worlds.Enter(authority, [&](ecs::Store &store, ecs::Scheduler &systems) {
			scene::InstallServices(store);
			const auto client = script::MakeScript(store, path, "Chatter", true);
			// Copied into each player's own scripts, so it runs once that player's
			// replica has joined and ChatService has arrived.
			const ecs::Entity starter =
				store.FindFirstChild(store.FindFirstRoot("StarterPlayer"), "StarterPlayerScripts");
			REQUIRE(store.SetParent(client, starter));
			script::SourceCache sources;
			sources.Set(
				core::Name(path),
				javascript ? "const general = game.GetService('ChatService').FindFirstChild('General');\n"
							 "if (general.SendAsync('Hello from ' + "
							 "game.GetService('Players').LocalPlayer.Name) !== "
							 "'Sending') throw new Error('send');\n"
						   : "local chat = game:GetService('ChatService')\n"
							 "assert(chat.General:SendAsync('Hello from ' .. "
							 "game:GetService('Players').LocalPlayer.Name) == 'Sending')\n"
			);
			store.SetResource(sources);
			script::SourceMirror mirror;
			script::MirrorSourcePrograms(store, mirror);
			script::RuntimeLimits limits;
			limits.Role = {.Server = true, .Client = false, .Studio = true};
			std::string failure;
			runtime = game::StartWorldScripts(store, systems, limits, failure);
			INFO(failure);
			REQUIRE(runtime != nullptr);
		});

		std::array<studio::PlayLink, 2> links;
		for (size_t index = 0; index < links.size(); ++index) {
			std::string failure;
			const auto profile = net::ParseProfileSpec(network, {}, failure);
			REQUIRE(profile);
			links[index].SetNetwork({*profile, {}, 1, {}});
			REQUIRE(links[index].Start(worlds, authority, 60, failure, index == 0 ? "first" : "second"));
		}
		std::array<studio::PlayLink *, 2> stepped{&links[0], &links[1]};
		const int ticks = network == "off" ? 80 : 600;
		for (int tick = 0; tick < ticks; ++tick) {
			for (studio::PlayLink &link : links)
				link.AdvanceNetwork(1.0 / 60.0);
			studio::PlayLink::StepMany(worlds, stepped, [&](world::WorldId world) {
				return world == authority ? runtime.get() : nullptr;
			});
			worlds.Tick(1.0f / 60.0f);
		}

		const auto delivered = [](const ecs::Store &store) {
			std::vector<std::string> lines;
			for (const auto &message : script::TextChatLogOf(store)) {
				if (message.Status == script::TextChatStatus::Success)
					lines.push_back(message.SenderName + ": " + message.Text);
			}
			std::ranges::sort(lines);
			return lines;
		};
		const std::vector<std::string> expected{"first: Hello from first", "second: Hello from second"};
		worlds.Enter(authority, [&](ecs::Store &store) { CHECK(delivered(store) == expected); });
		for (studio::PlayLink &link : links) {
			worlds.Enter(link.ReplicaWorld(), [&](ecs::Store &store) {
				CHECK(delivered(store) == expected);

				// The play viewport compiles this replica's PlayerGui, where the
				// default chat window shows both lines as text once it is open.
				gui::CompileRequest request;
				request.Display.Width = 800.0f;
				request.Display.Height = 600.0f;
				request.ScreenGuis = gui::ScreenGuiSource::PlayerGui;
				request.Viewer = store.Resource<scene::LocalPlayer>()->Instance;
				const ecs::Entity chat =
					store.FindFirstChild(store.FindFirstChild(request.Viewer, "PlayerGui"), "Chat");
				const ecs::Entity window = store.FindFirstChild(chat, "Window");
				REQUIRE(window != ecs::NULL_ENTITY);
				store.GetMutable<gui::Element>(window)->Visible = true;
				gui::Layout(store, request.Display);
				gui::Compiled list;
				list.Rebuild(store, request);
				std::vector<std::string> shown;
				for (const gui::DrawCommand &command : list.Commands().Commands) {
					if (command.Kind == gui::DrawKind::Text &&
						command.Text.find(": Hello from ") != std::string::npos)
						shown.push_back(command.Text);
				}
				std::ranges::sort(shown);
				CHECK(shown == expected);
			});
		}

		for (auto &link : links)
			link.Stop(worlds);
		worlds.Enter(authority, [&](ecs::Store &) { runtime.reset(); });
		(void)worlds.Destroy(authority);
		parallel::Jobs::Stop();
	}
}

TEST_CASE("Studio play carries chat from each client to every client", "[studio][textchat]") {
	PlayChat(script::Language::Luau);
	PlayChat(script::Language::Luau, "poor");
}

TEST_CASE("Studio play shows the JavaScript chat window in a JavaScript world", "[studio][textchat]") {
	PlayChat(script::Language::JavaScript);
}
