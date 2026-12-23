#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <memory>
#include <string>
#include <studio/PlayLink.hpp>

TEST_SUITE_ID("studio.remoteevents")
TEST_DEPENDS("engine.scripthost.remoteevent")

namespace {
	using namespace engine;
	struct RemoteSession {
		world::Universe Worlds;
		world::WorldId Authority;
		std::array<studio::PlayLink, 2> Links;
		std::shared_ptr<script::Runtime> AuthorityRuntime;

		// @param network The profile both clients are on.
		explicit RemoteSession(std::string_view clientSource, std::string_view network = "off") {
			parallel::Jobs::Start(1);
			scene::RegisterSceneClasses();
			(void)script::ScriptClass();
			world::WorldSettings settings;
			settings.Name = core::Name("remote.studio");
			settings.TickRate = 60;
			Authority = Worlds.Create(settings);
			Worlds.Enter(Authority, [&](ecs::Store &store, ecs::Scheduler &systems) {
				scene::InstallServices(store);
				const auto remote =
					store.CreateInstance(ecs::Classes::Find(core::Name("RemoteEvent")), "ViewPose");
				REQUIRE(remote != ecs::NULL_ENTITY);
				REQUIRE(store.SetParent(remote, store.FindFirstRoot("ReplicatedStorage")));
				const auto server = script::MakeScript(store, "studio-remote-server.luau", "Receiver");
				REQUIRE(store.SetParent(server, store.FindFirstRoot("ServerScriptService")));
				const auto client = script::MakeScript(store, "studio-remote-client.luau", "Sender", true);
				REQUIRE(store.SetParent(client, store.FindFirstRoot("ReplicatedFirst")));
				script::SourceCache sources;
				sources.Set(core::Name("studio-remote-server.luau"), R"(
local remote = game:GetService('ReplicatedStorage').ViewPose
remote.OnServerEvent:Connect(function(sender, payload)
    assert(sender and sender:IsA('Player'))
    local proof = Instance.new('Part')
    proof.Name = sender.Name .. ':' .. payload
    proof.Parent = workspace
    remote:FireClient(sender, 'for ' .. sender.Name, proof)
end)
)");
				sources.Set(core::Name("studio-remote-client.luau"), clientSource);
				store.SetResource(sources);
				script::SourceMirror mirror;
				script::MirrorSourcePrograms(store, mirror);
				script::RuntimeLimits limits;
				limits.Role = {.Server = true, .Client = false, .Studio = true};
				std::string failure;
				AuthorityRuntime = game::StartWorldScripts(store, systems, limits, failure);
				INFO(failure);
				REQUIRE(AuthorityRuntime != nullptr);
				REQUIRE(failure.empty());
			});
			for (size_t index = 0; index < Links.size(); ++index) {
				std::string failure;
				const auto profile = net::ParseProfileSpec(network, {}, failure);
				REQUIRE(profile);
				Links[index].SetNetwork({*profile, {}, 1, {}});
				REQUIRE(Links[index].Start(Worlds, Authority, 60, failure, index == 0 ? "first" : "second"));
				INFO(failure);
			}
		}

		~RemoteSession() {
			for (auto &link : Links)
				link.Stop(Worlds);
			Worlds.Enter(Authority, [&](ecs::Store &) { AuthorityRuntime.reset(); });
			(void)Worlds.Destroy(Authority);
			parallel::Jobs::Stop();
		}

		void Step(size_t count) {
			std::array<studio::PlayLink *, 2> links{&Links[0], &Links[1]};
			for (size_t tick = 0; tick < count; ++tick) {
				for (studio::PlayLink *link : links)
					link->AdvanceNetwork(1.0 / 60.0);
				studio::PlayLink::StepMany(Worlds, links, [&](world::WorldId world) {
					return world == Authority ? AuthorityRuntime.get() : nullptr;
				});
				Worlds.Tick(1.0f / 60.0f);
			}
		}
	};
}

TEST_CASE(
	"two Studio clients authenticate RemoteEvent senders independently of payload", "[studio][remote-event]"
) {
	RemoteSession session(R"(
game:GetService('ReplicatedStorage').ViewPose:FireServer('second')
)");
	session.Step(32);
	session.Worlds.Enter(session.Authority, [](ecs::Store &store) {
		const auto workspace = scene::WorkspaceOf(store);
		CHECK(store.FindFirstChild(workspace, "first:second") != ecs::NULL_ENTITY);
		CHECK(store.FindFirstChild(workspace, "second:second") != ecs::NULL_ENTITY);
		CHECK(store.FindFirstChild(workspace, "nil:second") == ecs::NULL_ENTITY);
	});
}

TEST_CASE("a Studio client hears only the pushes addressed to it", "[studio][remote-event]") {
	// The same scripts hear the same things on a network that loses and delays.
	const bool poor = GENERATE(false, true);
	INFO((poor ? "poor network" : "direct"));
	RemoteSession session(
		R"(
local remote = game:GetService('ReplicatedStorage').ViewPose
remote.OnClientEvent:Connect(function(text, proof)
    assert(text == 'for ' .. game:GetService('Players').LocalPlayer.Name, text)
    assert(proof.Parent == workspace)
    if not string.find(proof.Name, 'heard', 1, true) then remote:FireServer('heard ' .. proof.Name) end
end)
remote:FireServer('ask')
)",
		poor ? "poor" : "off"
	);
	session.Step(poor ? 480 : 48);
	session.Worlds.Enter(session.Authority, [](ecs::Store &store) {
		const auto workspace = scene::WorkspaceOf(store);
		CHECK(store.FindFirstChild(workspace, "first:heard first:ask") != ecs::NULL_ENTITY);
		CHECK(store.FindFirstChild(workspace, "second:heard second:ask") != ecs::NULL_ENTITY);
		CHECK(store.FindFirstChild(workspace, "second:heard first:ask") == ecs::NULL_ENTITY);
	});
}
