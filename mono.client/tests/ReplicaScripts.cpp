// A script running in a world this process does not own, driven end to end.
//
// **Its own suite rather than more of `client.replicated`, because it stands a
// different world up.** That suite is the presentation seam: a bare store, a
// draw list and a snapshot buffer, and no class tree at all. This one needs the
// scene classes, the gui classes, the services, an occupant and two VMs' worth
// of registration - so sharing a file would make every interpolation case pay
// for a class table it never reads, which is the granularity `AGENTS.md` asks
// suites to be split at.
//
// **The order the cases build in is the order a client experiences.** The
// replica is created and its VM opened while the world is still empty, the tree
// arrives afterwards, and only then is the store adopt-only - which is exactly
// `Client::BeginConnecting` followed by the first snapshot. A fixture that
// populated the world before `BuildReplicatedWorld` would be testing
// `RunWorldScripts`, which is the host path and not this one.

#include "DefaultChat.hpp"

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/Services.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Chat.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Device.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Postbox.hpp>

#include <catch2/catch_test_macros.hpp>

#include <client/Replicated.hpp>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("client.replica.scripts")
TEST_DEPENDS("engine.scripthost.runtime")
TEST_DEPENDS("engine.scripthost.sourcecache")
TEST_DEPENDS("engine.gui.input")
TEST_DEPENDS("engine.gui.services")
TEST_DEPENDS("engine.scene.services")

using engine::core::Name;
using engine::core::UDim2;
using engine::core::Vector2;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Phase;
using engine::ecs::Scheduler;
using engine::ecs::Store;
using engine::script::Runtime;

namespace {
	constexpr float FRAME_SECONDS = 1.0f / 60.0f;

	// Script results stay on a client-created row. grug must not use logging
	// to give a LocalScript permission to change authoritative Workspace data.
	const char *NOTE = "local log = workspace:FindFirstChild('ClientScriptLog')\n"
					   "if not log then\n"
					   "log = Instance.new('Folder', workspace)\n"
					   "log.Name = 'ClientScriptLog'\n"
					   "end\n"
					   "local function note(mark)\n"
					   "log:SetAttribute('log', (log:GetAttribute('log') or '') .. mark)\n"
					   "end\n";

	// A client's replica: the VM opens over an empty world, the world arrives,
	// and then the store belongs to somebody else.
	struct Replica {
		Store World{"client.replica.scripts"};
		Scheduler Systems;
		engine::script::SourceCache Programs;
		std::shared_ptr<Runtime> Scripts;

		Entity Local = NULL_ENTITY;
		Entity Other = NULL_ENTITY;

		Replica() {
			engine::parallel::Jobs::Start(1);

			engine::scene::EnsureClassTree();
			engine::scene::RegisterSceneComponents();
			engine::scene::RegisterSceneClasses();
			engine::gui::RegisterGuiClasses();

			// The VM first, over nothing. This is `Client::BeginConnecting`:
			// the world is created, its systems are installed, and the snapshot
			// has not been asked for yet.
			Scripts = client::BuildReplicatedWorld(World, Systems, {});
		}

		~Replica() {
			engine::parallel::Jobs::Stop();
		}

		Replica(const Replica &) = delete;
		Replica &operator=(const Replica &) = delete;

		// What the authority sent: the fixtures, two occupants and their
		// containers. Written straight into the store because a snapshot is what
		// this stands in for, and this suite is about *which* scripts a replica
		// runs rather than about how a row got there - `client.replica.arrival`
		// is the one that carries every one of these over a real link, and it
		// exists because a hand-built replica cannot tell a component that
		// crosses from one that does not.
		void Arrive() {
			REQUIRE(engine::scene::InstallServices(World) != NULL_ENTITY);
			REQUIRE(engine::gui::InstallGuiServices(World) != NULL_ENTITY);

			Local = engine::scene::AddPlayer(World, "Ada", true, 1);
			Other = engine::scene::AddPlayer(World, "Bob", false, 2);
			REQUIRE(Local != NULL_ENTITY);
			REQUIRE(Other != NULL_ENTITY);
		}

		// The store stops being this process's the moment the authority owns it.
		void Adopt() {
			World.SetResource(Programs);
			World.SetAdoptOnly(true);
		}

		Entity ContainerOf(Entity player, std::string_view name) {
			const Entity found = World.FindFirstChild(player, name);
			REQUIRE(found != NULL_ENTITY);
			return found;
		}

		// One script instance, its program, and where it lives.
		Entity Program(std::string_view name, Entity parent, bool local, const std::string &source) {
			Programs.Set(Name(std::string(name) + ".luau"), source);

			const Entity instance =
				engine::script::MakeScript(World, std::string(name) + ".luau", name, local);
			REQUIRE(instance != NULL_ENTITY);
			if (parent != NULL_ENTITY) {
				REQUIRE(World.SetParent(instance, parent));
			}
			return instance;
		}

		// One tick: adopt what arrived, then beat.
		void Tick() {
			World.SetFrame(FRAME_SECONDS, 0.0f);
			Systems.RunPhases(World, Phase::PreSimulation, Phase::Simulation);
			World.FlushSignals();
		}

		std::string Log() {
			return Read("log");
		}

		std::string Read(const char *attribute) {
			engine::ecs::AttributeValue value;
			const Entity log = World.FindFirstChild(engine::scene::WorkspaceOf(World), "ClientScriptLog");
			if (!engine::ecs::GetAttribute(World, log, Name(attribute), value)) {
				return {};
			}
			return value.String;
		}
	};
}

TEST_CASE("a client's replica opens a VM of its own", "[client][replication][scripting]") {
	Replica replica;
	REQUIRE(replica.Scripts != nullptr);

	// **The role is what makes a `Script` stay unrun**, and it is the runtime's
	// rather than a filter applied at the call site.
	CHECK_FALSE(replica.Scripts->Role().Server);
	CHECK(replica.Scripts->Role().Client);
}

TEST_CASE(
	"a LocalScript in this client's own tree runs, and a Script does not", "[client][replication][scripting]"
) {
	Replica replica;
	replica.Arrive();

	const Entity mine = replica.ContainerOf(replica.Local, engine::scene::PLAYER_SCRIPTS_NAME);

	replica.Program("Mine", mine, true, std::string(NOTE) + "note('mine ')\n");
	replica.Program("Server", mine, false, std::string(NOTE) + "note('server ')\n");

	replica.Adopt();
	replica.Tick();

	CHECK(replica.Log() == "mine ");
}

TEST_CASE("a LocalScript outside this client's own tree does not run", "[client][replication][scripting]") {
	Replica replica;
	replica.Arrive();

	// Three containers a `LocalScript` can sit in and not be this viewer's:
	// somebody else's player, the template every player is copied from, and the
	// shared world every client can see.
	const Entity theirs = replica.ContainerOf(replica.Other, engine::scene::PLAYER_SCRIPTS_NAME);
	const Entity starterPlayer =
		engine::scene::ServiceOf(replica.World, engine::ecs::Classes::Find(Name("StarterPlayer")));
	REQUIRE(starterPlayer != NULL_ENTITY);
	const Entity template_ = engine::scene::ServiceUnder(
		replica.World, starterPlayer, engine::ecs::Classes::Find(Name("StarterPlayerScripts"))
	);
	REQUIRE(template_ != NULL_ENTITY);

	replica.Program("Theirs", theirs, true, std::string(NOTE) + "note('theirs ')\n");
	replica.Program("Template", template_, true, std::string(NOTE) + "note('template ')\n");
	replica.Program(
		"Loose", engine::scene::WorkspaceOf(replica.World), true, std::string(NOTE) + "note('loose ')\n"
	);

	// And one that must run, so an empty log cannot pass by the world being
	// broken rather than by the rule holding.
	const Entity mine = replica.ContainerOf(replica.Local, engine::scene::PLAYER_SCRIPTS_NAME);
	replica.Program("Mine", mine, true, std::string(NOTE) + "note('mine ')\n");

	replica.Adopt();
	replica.Tick();

	CHECK(replica.Log() == "mine ");
}

TEST_CASE(
	"a LocalScript under ReplicatedFirst runs before anybody is named", "[client][replication][scripting]"
) {
	Replica replica;
	replica.Arrive();

	const Entity first =
		engine::scene::ServiceOf(replica.World, engine::ecs::Classes::Find(Name("ReplicatedFirst")));
	REQUIRE(first != NULL_ENTITY);

	replica.Program("Early", first, true, std::string(NOTE) + "note('early ')\n");

	// The identity is deliberately taken away: `ReplicatedFirst` is everybody's,
	// and its whole point is running ahead of the world a player is put into.
	replica.World.SetResource(engine::scene::LocalPlayer{NULL_ENTITY});

	replica.Adopt();
	replica.Tick();

	CHECK(replica.Log() == "early ");
}

TEST_CASE(
	"a joining replica runs only ReplicatedFirst until its tree is built", "[client][replication][scripting]"
) {
	Replica replica;
	replica.World.SetResource(engine::world::Replica{});
	replica.Arrive();

	const Entity first =
		engine::scene::ServiceOf(replica.World, engine::ecs::Classes::Find(Name("ReplicatedFirst")));
	const Entity mine = replica.ContainerOf(replica.Local, engine::scene::PLAYER_SCRIPTS_NAME);
	replica.Program("Early", first, true, std::string(NOTE) + "note('early ')\n");
	replica.Program("Mine", mine, true, std::string(NOTE) + "note('mine ')\n");

	replica.Adopt();
	replica.Tick();
	replica.Tick();
	CHECK(replica.Log() == "early ");

	// The joining snapshot has been applied; assets may still be loading.
	replica.World.ResourceMutable<engine::world::Replica>()->Joined = true;
	replica.Tick();
	CHECK(replica.Log() == "early mine ");
}

TEST_CASE(
	"a replica switches to the language its client scripts arrive in", "[client][replication][scripting]"
) {
	Replica replica;
	REQUIRE(replica.Scripts->Which() == engine::script::Language::Luau);
	replica.Arrive();

	const Entity mine = replica.ContainerOf(replica.Local, engine::scene::PLAYER_SCRIPTS_NAME);
	replica.Programs.Set(
		Name("Mine.js"),
		"let log = workspace.FindFirstChild('ClientScriptLog');\n"
		"if (!log) { log = Instance.new('Folder'); log.Name = 'ClientScriptLog'; log.Parent = workspace; }\n"
		"log.SetAttribute('log', (log.GetAttribute('log') || '') + 'js ');\n"
	);
	const Entity script = engine::script::MakeScript(replica.World, "Mine.js", "Mine", true);
	REQUIRE(replica.World.SetParent(script, mine));
	replica.Adopt();

	bool settled = false;
	const auto fresh =
		client::AdoptReplicaScriptLanguage(replica.World, replica.Systems, {}, *replica.Scripts, settled);
	CHECK(settled);
	REQUIRE(fresh != nullptr);
	CHECK(fresh->Which() == engine::script::Language::JavaScript);
	CHECK(replica.Log() == "js ");

	// The scheduler now beats the fresh runtime, which ran the script once.
	replica.Tick();
	replica.Tick();
	CHECK(replica.Log() == "js ");

	// Already in the right language: nothing to switch.
	settled = false;
	CHECK(client::AdoptReplicaScriptLanguage(replica.World, replica.Systems, {}, *fresh, settled) == nullptr);
	CHECK(settled);
}

TEST_CASE("a script that arrived is started once and not once per tick", "[client][replication][scripting]") {
	Replica replica;
	replica.Arrive();

	const Entity mine = replica.ContainerOf(replica.Local, engine::scene::PLAYER_SCRIPTS_NAME);
	replica.Program("Once", mine, true, std::string(NOTE) + "note('x')\n");

	replica.Adopt();
	for (int tick = 0; tick < 5; tick++) {
		replica.Tick();
	}

	CHECK(replica.Log() == "x");
}

TEST_CASE("a replica retries a LocalScript whose program arrives later", "[client][replication][scripting]") {
	Replica replica;
	replica.Arrive();

	const Entity mine = replica.ContainerOf(replica.Local, engine::scene::PLAYER_SCRIPTS_NAME);
	const Entity pending = engine::script::MakeScript(replica.World, "Delayed.luau", "Delayed", true);
	REQUIRE(pending != NULL_ENTITY);
	REQUIRE(replica.World.SetParent(pending, mine));

	// The instance can arrive in a snapshot before the observed string row.
	replica.Adopt();
	replica.Tick();
	CHECK(replica.World.Get<engine::script::Disabled>(pending) == nullptr);

	// The connector now supplies the missing row. It must be retried rather
	// than left disabled by the earlier filesystem miss.
	replica.World.SetAdoptOnly(false);
	replica.World.Set(
		pending, engine::script::Program{Name("Delayed.luau"), std::string(NOTE) + "note('delayed ')\n"}
	);
	replica.World.SetAdoptOnly(true);
	replica.Tick();

	CHECK(replica.Log() == "delayed ");
	CHECK(replica.World.Get<engine::script::Disabled>(pending) == nullptr);
}

TEST_CASE("a press on a TextButton in a replica reaches its script", "[client][replication][scripting]") {
	Replica replica;
	replica.Arrive();

	// The interface a client is shown, under its own `PlayerGui`.
	const Entity playerGui = replica.ContainerOf(replica.Local, engine::gui::PLAYER_GUI);

	const Entity screen =
		replica.World.CreateInstance(engine::gui::GuiClass("ScreenGui"), std::string("ScreenGui"));
	REQUIRE(screen != NULL_ENTITY);
	REQUIRE(replica.World.SetParent(screen, playerGui));

	const Entity button =
		replica.World.CreateInstance(engine::gui::GuiClass("TextButton"), std::string("Button"));
	REQUIRE(button != NULL_ENTITY);
	REQUIRE(replica.World.SetParent(button, screen));

	engine::gui::Element element;
	element.Position = UDim2{0.0f, 0.0f, 0.0f, 0.0f};
	element.Size = UDim2{0.0f, 100.0f, 0.0f, 100.0f};
	replica.World.Set(button, element);

	const Entity mine = replica.ContainerOf(replica.Local, engine::scene::PLAYER_SCRIPTS_NAME);
	replica.Program(
		"Interface",
		mine,
		true,
		std::string(NOTE) +
			"local button = game:GetService('Players').LocalPlayer:FindFirstChild('Button', true)\n"
			"button.Activated:Connect(function() note('activated ') end)\n"
			"button.MouseButton1Click:Connect(function() note('clicked ') end)\n"
	);

	replica.Adopt();

	// The tick that starts it, so the connection exists before the pointer does.
	replica.Tick();
	REQUIRE(replica.Log().empty());

	// **The whole chain and not a hand-built `GuiEvent`.** A test that
	// synthesised events would pass against a client that never routed one,
	// which is the bug this closes wearing a different hat: the press was picked
	// correctly and handed to a VM that was not the button's.
	engine::gui::CompileRequest request;
	request.Display.Width = 800.0f;
	request.Display.Height = 600.0f;

	engine::gui::Compiled list;
	engine::gui::Router router;

	const auto frame = [&](float x, float y, bool down) {
		request.Hovered = router.Hovered();
		request.Pressed = router.Pressed();

		engine::gui::Layout(replica.World, request.Display);
		list.Rebuild(replica.World, request);

		engine::gui::Pointer pointer;
		pointer.Position = Vector2{x, y};
		pointer.Down = down;
		pointer.Inside = true;

		replica.Scripts->DeliverGuiEvents(router.Update(replica.World, list.Commands(), pointer));
		replica.Tick();
	};

	frame(50.0f, 50.0f, false);
	frame(50.0f, 50.0f, true);
	frame(50.0f, 50.0f, false);

	INFO(replica.Scripts->LastError());
	CHECK(replica.Log().find("activated ") != std::string::npos);
	CHECK(replica.Log().find("clicked ") != std::string::npos);
}

TEST_CASE(
	"a client script's write to replicated state is refused, and it can tell",
	"[client][replication][scripting]"
) {
	Replica replica;
	replica.Arrive();

	const Entity part = replica.World.CreateInstance(engine::scene::PartClass(), std::string("Rock"));
	REQUIRE(part != NULL_ENTITY);
	REQUIRE(replica.World.SetParent(part, engine::scene::WorkspaceOf(replica.World)));

	const Entity mine = replica.ContainerOf(replica.Local, engine::scene::PLAYER_SCRIPTS_NAME);
	replica.Program(
		"Writer",
		mine,
		true,
		std::string(NOTE) +
			"local ok, err = pcall(function() workspace.Rock.Transparency = 0.5 end)\n"
			"log:SetAttribute('refused', tostring(not ok))\n"
			"log:SetAttribute('why', tostring(err))\n"
			"local attribute = pcall(function() workspace:SetAttribute('authority', true) end)\n"
			"log:SetAttribute('attributeRefused', tostring(not attribute))\n"
			"local made = Instance.new('Part', workspace)\n"
			"made.Name = 'Minted'\n"
			"made.Transparency = 0.25\n"
	);

	replica.Adopt();
	replica.Tick();

	// **Raised rather than returned false.** A script author cannot tell a write
	// that was rejected from one that was applied and replaced by the next
	// delta, so the refusal has to arrive as an error at the line that made it.
	CHECK(replica.Read("refused") == "true");
	CHECK(replica.Read("why").find("replica") != std::string::npos);
	CHECK(replica.Read("attributeRefused") == "true");
	engine::ecs::AttributeValue authorityAttribute;
	CHECK_FALSE(
		engine::ecs::GetAttribute(
			replica.World, engine::scene::WorkspaceOf(replica.World), Name("authority"), authorityAttribute
		)
	);

	// And the value did not move.
	const auto *visual = replica.World.Get<engine::scene::Visual>(part);
	REQUIRE(visual != nullptr);
	CHECK(visual->Transparency == 0.0f);

	const Entity minted = replica.World.FindFirstChild(engine::scene::WorkspaceOf(replica.World), "Minted");
	REQUIRE(minted != NULL_ENTITY);
	CHECK(Store::IsPredicted(minted));
	CHECK(engine::ecs::IsClientLocalInstance(replica.World, minted));
	const auto *mintedVisual = replica.World.Get<engine::scene::Visual>(minted);
	REQUIRE(mintedVisual != nullptr);
	CHECK(mintedVisual->Transparency == 0.25f);
}

TEST_CASE("a replica is a client to its scripts, and Studio's when Studio hosts it", "[client][scripting]") {
	for (const bool studio : {false, true}) {
		Store world("client.replica.role");
		Scheduler systems;
		engine::script::RuntimeLimits limits;
		limits.Role.Studio = studio;
		const auto runtime = client::BuildReplicatedWorld(world, systems, {}, limits);
		REQUIRE(runtime != nullptr);
		CHECK_FALSE(runtime->Role().Server);
		CHECK(runtime->Role().Client);
		CHECK(runtime->Role().Studio == studio);
	}
}

TEST_CASE("tearing a replica down leaves no runtime alive", "[client][replication][scripting]") {
	std::weak_ptr<Runtime> watched;

	{
		Store world("client.replica.teardown");
		Scheduler systems;

		std::shared_ptr<Runtime> runtime = client::BuildReplicatedWorld(world, systems, {});
		REQUIRE(runtime != nullptr);
		watched = runtime;

		// The caller's and the scheduler's, which is the arrangement
		// `game::StartWorldScripts` describes: the scheduler holds the last one
		// and drops it with the world.
		CHECK(watched.use_count() >= 2);
	}

	// **`world::World` declares its store before its scheduler**, so the
	// scheduler - and every runtime its lambdas hold - is destroyed first and the
	// VM never outlives the storage it was opened over. This orders its locals
	// the same way on purpose: a runtime that survived its store would be a
	// use-after-free on the next beat.
	CHECK(watched.expired());
}

TEST_CASE("a client follows a published node graph on its own canvas", "[client][replication][scripting]") {
	Replica replica;
	replica.Arrive();
	const Entity carrier = replica.World.CreateInstance(engine::ecs::Classes::Find(Name("Folder")), "Graph");
	REQUIRE(replica.World.SetParent(carrier, engine::scene::WorkspaceOf(replica.World)));
	const auto publish = [&](const char *text) {
		engine::ecs::AttributeValue value;
		value.Type = engine::ecs::PropertyType::String;
		value.String = text;
		REQUIRE(engine::ecs::SetAttribute(replica.World, carrier, Name("NodeGraphDocument"), value));
	};
	publish("ang 1\nnode \"one\" \"value\" 0 0 0 \"\" no no\n");
	replica.Program(
		"Follow",
		replica.ContainerOf(replica.Local, engine::scene::PLAYER_SCRIPTS_NAME),
		true,
		std::string(NOTE) + R"(
local registry = NodeGraph.Registry.new()
registry:DefineNode({
	Id = "value",
	Inputs = { { Name = "in", Type = "number", Default = 1 } },
	Outputs = { { Name = "out", Type = "number" } },
	Evaluate = function(_, i) return { out = i["in"] + 1 } end,
})
local graph = NodeGraph.Graph.subscribe(registry, workspace:WaitForChild("Graph"))
local canvas = Instance.new("NodeCanvas")
canvas.Name = "Canvas"
canvas.Parent = workspace
local view = NodeGraph.View.new(graph)
view.Parent = canvas
note(#graph:GetNodes() .. " ")
workspace:WaitForChild("Graph"):GetAttributeChangedSignal("NodeGraphDocument"):Connect(function()
	local runner = NodeGraph.Runner.new(graph)
	runner:Run()
	note("out " .. tostring(runner:Output("two", "out")))
end)
)"
	);
	replica.Adopt();
	replica.Tick();
	CHECK(replica.Log() == "1 ");
	publish(
		"ang 1\nnode \"one\" \"value\" 0 0 0 \"\" no no\nnode \"two\" \"value\" 0 300 0 \"\" no no\n"
		"link \"one\" \"out\" \"two\" \"in\"\n"
	);
	for (int tick = 0; tick < 4; tick++) {
		replica.Tick();
	}
	CHECK(replica.Log() == "1 out 3");
	const Entity canvas = replica.World.FindFirstChild(engine::scene::WorkspaceOf(replica.World), "Canvas");
	REQUIRE(canvas != NULL_ENTITY);
	size_t drawn = 0;
	replica.World.EachChild(canvas, [&](Entity child) {
		CHECK(Store::IsPredicted(child));
		drawn++;
	});
	CHECK(drawn == 3);
}

TEST_CASE(
	"the default chat window draws mixed-case lines as interface text and sends what is typed",
	"[client][replication][scripting][chat]"
) {
	for (const auto language : {engine::script::Language::Luau, engine::script::Language::JavaScript}) {
		CAPTURE(static_cast<int>(language));
		const bool javascript = language == engine::script::Language::JavaScript;
		Replica replica;
		replica.Arrive();
		if (javascript) {
			// A JavaScript game: its own client script decides the language.
			replica.Programs.Set(Name("Game.js"), "workspace.GetChildren();\n");
			const Entity script = engine::script::MakeScript(replica.World, "Game.js", "Game", true);
			REQUIRE(replica.World.SetParent(
				script, replica.ContainerOf(replica.Local, engine::scene::PLAYER_SCRIPTS_NAME)
			));
		}
		engine::world::Replica marker;
		marker.Joined = true;
		replica.World.SetResource(marker);
		replica.Adopt();
		std::shared_ptr<Runtime> scripts = replica.Scripts;
		if (javascript) {
			bool settled = false;
			scripts = client::AdoptReplicaScriptLanguage(
				replica.World, replica.Systems, {}, *replica.Scripts, settled
			);
			REQUIRE(scripts != nullptr);
			REQUIRE(scripts->Which() == engine::script::Language::JavaScript);
		}

		// The window installs once joined, in the world's language, and starts on
		// the following tick.
		replica.Tick();
		replica.Tick();
		INFO(scripts->LastError());
		const Entity playerGui = replica.ContainerOf(replica.Local, engine::gui::PLAYER_GUI);
		const Entity screen = replica.World.FindFirstChild(playerGui, "Chat");
		REQUIRE(screen != NULL_ENTITY);
		CHECK(
			client::IsDefaultChat(
				replica.World,
				replica.World.FindFirstChild(
					engine::scene::ServiceOf(
						replica.World, engine::ecs::Classes::Find(Name("ReplicatedFirst"))
					),
					client::DEFAULT_CHAT_NAME
				)
			)
		);

		// The window starts hidden, and the button in the top left corner shows and
		// hides it.
		const Entity hidden = replica.World.FindFirstChild(screen, "Window");
		const Entity toggle = replica.World.FindFirstChild(screen, "Toggle");
		REQUIRE(hidden != NULL_ENTITY);
		REQUIRE(toggle != NULL_ENTITY);
		const auto shown = [&] { return replica.World.Get<engine::gui::Element>(hidden)->Visible; };
		const auto press = [&] {
			REQUIRE(scripts->Run(
				javascript
					? "game.GetService('Players').LocalPlayer.FindFirstChild('PlayerGui')"
					  ".FindFirstChild('Chat').FindFirstChild('Toggle').VirtualLeftClick();\n"
					: "game:GetService('Players').LocalPlayer.PlayerGui.Chat.Toggle:VirtualLeftClick()\n",
				"toggle"
			));
			replica.Tick();
		};
		CHECK_FALSE(shown());
		CHECK(replica.World.Get<engine::gui::Element>(toggle)->Visible);
		press();
		CHECK(shown());
		press();
		CHECK_FALSE(shown());
		press();
		REQUIRE(shown());

		engine::script::TextChatMessage message;
		message.Channel = "General";
		message.SenderName = "Alice";
		message.Text = "Aa caf\xC3\xA9";
		engine::script::AcceptTextChatMessage(replica.World, message);
		replica.Tick();
		// The button's dot is for a message the player has not seen.
		const Entity unread = replica.World.FindFirstChild(toggle, "Unread");
		REQUIRE(unread != NULL_ENTITY);
		const auto dotted = [&] { return replica.World.Get<engine::gui::Element>(unread)->Visible; };
		CHECK_FALSE(dotted());

		// The line reaches the compiled list as text shaped with the interface
		// fonts, where "A" and "a" are two glyphs.
		const std::filesystem::path previous = engine::core::Paths::Assets();
		engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base());
		std::ifstream file(engine::core::Paths::Fonts() / "Inter.ttf", std::ios::binary);
		engine::core::Paths::SetAssetsOverride(previous);
		REQUIRE(file);
		const std::string raw{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
		engine::gui::FontPackage fonts;
		REQUIRE(fonts.Add(
			Name("fonts/Inter.ttf"),
			engine::gui::FontFace::Regular,
			{reinterpret_cast<const std::byte *>(raw.data()), raw.size()}
		));

		engine::gui::CompileRequest request;
		request.Display.Width = 800.0f;
		request.Display.Height = 600.0f;
		request.ScreenGuis = engine::gui::ScreenGuiSource::PlayerGui;
		request.Fonts = &fonts;
		request.Viewer = replica.Local;
		engine::gui::Layout(replica.World, request.Display);
		engine::gui::Compiled list;
		list.Rebuild(replica.World, request);
		const engine::gui::DrawCommand *line = nullptr;
		for (const engine::gui::DrawCommand &command : list.Commands().Commands) {
			if (command.Kind == engine::gui::DrawKind::Text && command.Text == "Alice: Aa caf\xC3\xA9")
				line = &command;
		}
		REQUIRE(line != nullptr);
		REQUIRE(line->Shaping.Status == engine::gui::TextShapeStatus::Ok);
		const auto glyphAt = [&](uint32_t source) {
			for (const auto &glyph : line->Shaping.Glyphs)
				if (glyph.SourceByte == source) return glyph.Index;
			return UINT32_MAX;
		};
		CHECK(glyphAt(7) != UINT32_MAX);
		CHECK(glyphAt(8) != UINT32_MAX);
		CHECK(glyphAt(7) != glyphAt(8));

		// "/" shows a window the player hid and focuses the entry; what is typed and
		// submitted is queued for the host.
		replica.World.GetMutable<engine::gui::Element>(hidden)->Visible = false;
		auto *input = replica.World.ResourceMutable<engine::scene::InputState>();
		REQUIRE(input != nullptr);
		input->Down.Set(engine::scene::KeyCode::Slash, true);
		replica.Tick();
		input = replica.World.ResourceMutable<engine::scene::InputState>();
		input->Down = {};
		const Entity entry = replica.World.FindFirstChild(screen, "Entry", true);
		REQUIRE(entry != NULL_ENTITY);
		CHECK(engine::gui::FocusedTextBox(replica.World) == entry);
		CHECK(shown());
		REQUIRE(scripts->Run(
			javascript ? "const entry = game.GetService('Players').LocalPlayer.FindFirstChild('PlayerGui')"
						 ".FindFirstChild('Chat').FindFirstChild('Window').FindFirstChild('Entry');\n"
						 "entry.VirtualText('Hello There');\n"
						 "entry.VirtualSubmit();\n"
					   : "local entry = game:GetService('Players').LocalPlayer.PlayerGui.Chat.Window.Entry\n"
						 "entry:VirtualText('Hello There')\n"
						 "entry:VirtualSubmit()\n",
			"type"
		));
		const auto sends = engine::script::TakeTextChatOutbox(replica.World);
		REQUIRE(sends.size() == 1);
		CHECK(sends[0].Channel == "General");
		CHECK(sends[0].Text == "Hello There");
		CHECK(engine::gui::FocusedTextBox(replica.World) == NULL_ENTITY);

		// A click focuses the entry as "/" does; letting go without Enter sends
		// nothing and clears what was typed.
		CHECK(replica.World.Get<engine::gui::Element>(entry)->Visible);
		REQUIRE(scripts->Run(
			javascript ? "entry.CaptureFocus(); entry.VirtualText('Never mind'); entry.ReleaseFocus();\n"
					   : "local entry = game:GetService('Players').LocalPlayer.PlayerGui.Chat.Window.Entry\n"
						 "entry:CaptureFocus() entry:VirtualText('Never mind') entry:ReleaseFocus()\n",
			"cancel"
		));
		replica.Tick();
		CHECK(engine::script::TakeTextChatOutbox(replica.World).empty());
		CHECK(replica.World.Get<engine::gui::Label>(entry)->Text.empty());

		// Hiding the window while its entry has the keyboard lets go of it.
		REQUIRE(scripts->Run(
			javascript
				? "entry.CaptureFocus();\n"
				: "game:GetService('Players').LocalPlayer.PlayerGui.Chat.Window.Entry:CaptureFocus()\n",
			"focus"
		));
		replica.Tick();
		REQUIRE(engine::gui::FocusedTextBox(replica.World) == entry);
		press();
		CHECK_FALSE(shown());
		CHECK(engine::gui::FocusedTextBox(replica.World) == NULL_ENTITY);

		// A message that comes meanwhile puts the dot on the button until the window
		// is open again.
		CHECK_FALSE(dotted());
		engine::script::AcceptTextChatMessage(replica.World, message);
		replica.Tick();
		CHECK(dotted());
		press();
		REQUIRE(shown());
		CHECK_FALSE(dotted());

		// Markup is shown as it was typed, a long line takes the room it needs,
		// and the log scrolls to the newest line while keeping the older ones.
		const auto arrive = [&](std::string text) {
			message.Text = std::move(text);
			engine::script::AcceptTextChatMessage(replica.World, message);
			replica.Tick();
			engine::gui::Layout(replica.World, request.Display);
			replica.Tick();
		};
		arrive("<b>x</b>");
		std::string wide;
		while (wide.size() < 180)
			wide += "words ";
		arrive(wide);
		for (int index = 0; index < 10; index++)
			arrive("line " + std::to_string(index));
		engine::gui::Layout(replica.World, request.Display);
		const Entity log = replica.World.FindFirstChild(screen, "Log", true);
		const auto *scrolling = replica.World.Get<engine::gui::Scrolling>(log);
		REQUIRE(scrolling != nullptr);
		CHECK(scrolling->CanvasPosition.Y > 0.0f);
		const Entity marked = replica.World.FindFirstChild(log, "Line3");
		CHECK(replica.World.Get<engine::gui::Label>(marked)->Text == "Alice: <b>x</b>");
		CHECK_FALSE(replica.World.Get<engine::gui::Label>(marked)->Rich);
		const auto *plainBox = replica.World.Get<engine::gui::Resolved>(marked);
		const auto *wideBox =
			replica.World.Get<engine::gui::Resolved>(replica.World.FindFirstChild(log, "Line4"));
		REQUIRE(plainBox != nullptr);
		REQUIRE(wideBox != nullptr);
		CHECK(wideBox->AbsoluteSize.Y > plainBox->AbsoluteSize.Y * 1.5f);

		// On glass the bottom left is the thumbstick's, so the window leaves it.
		const Entity window = replica.World.FindFirstChild(screen, "Window");
		const auto box = [&] { return *replica.World.Get<engine::gui::Resolved>(window); };
		const float keyboardTop = box().AbsolutePosition.Y;
		engine::scene::DeviceProfile phone;
		phone.Inputs = static_cast<uint8_t>(engine::scene::DeviceInput::Touch);
		replica.World.SetResource(phone);
		replica.Tick();
		engine::gui::Layout(replica.World, request.Display);
		CHECK(keyboardTop > request.Display.Height * 0.5f);
		CHECK(box().AbsolutePosition.Y + box().AbsoluteSize.Y < request.Display.Height * 0.5f);
		CHECK(box().AbsoluteSize.X <= request.Display.Width * 0.4f);

		// A channel nobody has spoken in keeps the tabs, so there is a way back.
		for (const char *channel : {"General", "System"})
			REQUIRE(
				engine::scene::AddChatMember(
					replica.World, engine::scene::FindChatChannel(replica.World, channel), replica.Local
				) != NULL_ENTITY
			);
		replica.Tick();
		replica.Tick();
		REQUIRE(scripts->Run(
			javascript
				? "game.GetService('Players').LocalPlayer.FindFirstChild('PlayerGui').FindFirstChild('Chat')"
				  ".FindFirstChild('Window').FindFirstChild('Channels').FindFirstChild('System')"
				  ".VirtualLeftClick();\n"
				: "game:GetService('Players').LocalPlayer.PlayerGui.Chat.Window.Channels.System:"
				  "VirtualLeftClick()\n",
			"tab"
		));
		replica.Tick();
		const Entity shownLine = replica.World.FindFirstChild(log, "Line1");
		CHECK_FALSE(replica.World.Get<engine::gui::Element>(shownLine)->Visible);
		const Entity tabs = replica.World.FindFirstChild(window, "Channels");
		CHECK(replica.World.Get<engine::gui::Element>(tabs)->Visible);

		const Entity installed = replica.World.FindFirstChild(
			engine::scene::ServiceOf(replica.World, engine::ecs::Classes::Find(Name("ReplicatedFirst"))),
			client::DEFAULT_CHAT_NAME
		);
		CHECK(engine::script::ActiveLanguageOf(replica.World, installed) == language);
	}
}
