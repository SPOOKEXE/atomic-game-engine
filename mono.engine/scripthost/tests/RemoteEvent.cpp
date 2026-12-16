#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/RemoteEvent.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <memory>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.scripthost.remoteevent")
TEST_DEPENDS("engine.script.instanceshim")
TEST_DEPENDS("engine.script.remoteevent")

namespace {
	using namespace engine;

	// One end of a link. Both ends are built in the same order, so an instance
	// has the same handle in each, as a replica's do.
	struct End {
		ecs::Store Store;
		ecs::Entity Player;
		ecs::Entity Remote;
		std::unique_ptr<script::Runtime> Runtime;

		End(const char *name,
			script::Language language,
			script::HostRole role,
			script::RuntimeLimits limits = {})
			: Store(name) {
			(void)script::ScriptClass();
			scene::InstallServices(Store);
			Player = scene::AddPlayer(Store, "viewer");
			Remote = Store.CreateInstance(ecs::Classes::Find(core::Name("RemoteEvent")), "Link");
			REQUIRE(Store.SetParent(Remote, scene::WorkspaceOf(Store)));
			const auto prize = Store.CreateInstance(ecs::Classes::Find(core::Name("Part")), "Prize");
			REQUIRE(Store.SetParent(prize, scene::WorkspaceOf(Store)));
			if (role.Client) Store.SetResource(scene::LocalPlayer{Player});
			limits.Role = role;
			Runtime = script::MakeRuntime(Store, language, limits);
			REQUIRE(Runtime != nullptr);
		}

		void Run(const char *luau, const char *js) {
			const bool ran = Runtime->Run(Runtime->Which() == script::Language::Luau ? luau : js);
			INFO(Runtime->LastError());
			REQUIRE(ran);
		}

		void Beat() {
			const bool beat = Runtime->Heartbeat(1.0f / 60.0f);
			INFO(Runtime->LastError());
			REQUIRE(beat);
		}

		bool Made(const char *name) {
			return Store.FindFirstRoot(name) != ecs::NULL_ENTITY;
		}
	};

	// A request as a client's link would carry it.
	std::vector<std::byte> Request(ecs::Entity event, std::string_view text) {
		script::ScriptValue arguments(script::ValueTag::Array);
		arguments.Items.emplace_back(script::ValueTag::String).Text = text;
		std::vector<std::byte> message;
		REQUIRE(script::EncodeRemoteEvent(event, true, arguments, message));
		return message;
	}
}

TEST_CASE(
	"a RemoteEvent carries values and instances both ways between either language", "[script][remote-event]"
) {
	const auto authorityLanguage = GENERATE(script::Language::Luau, script::Language::JavaScript);
	const auto clientLanguage = GENERATE(script::Language::Luau, script::Language::JavaScript);
	End server("remote_server", authorityLanguage, script::HostRole::OfServer());
	End client("remote_client", clientLanguage, script::HostRole::OfClient());
	REQUIRE(server.Remote == client.Remote);

	server.Run(
		R"(
		local remote = workspace.Link
		remote.OnServerEvent:Connect(function(player, count, record, missing, last)
			assert(player == game:GetService("Players").viewer and count == 7)
			assert(record.Target == workspace.Prize and record.At == Vector3.new(1, 2, 3))
			assert(record.List[2] == "b" and missing == nil and last == true)
			remote:FireClient(player, "reply", { From = player, Items = { workspace.Prize } })
			remote:FireAllClients("everyone")
		end)
	)",
		R"(
		const remote = workspace.FindFirstChild("Link");
		remote.OnServerEvent.Connect(function(player, count, record, missing, last) {
			const prize = workspace.FindFirstChild("Prize");
			if (player.Name !== "viewer" || count !== 7) throw new Error("wrong sender or count");
			if (!record.Target.Equals(prize) || record.At.Y !== 2) throw new Error("wrong record");
			if (record.List[1] !== "b" || missing !== null || last !== true) throw new Error("wrong tail");
			remote.FireClient(player, "reply", { From: player, Items: [prize] });
			remote.FireAllClients("everyone");
		});
	)"
	);
	client.Run(
		R"(workspace.Link:FireServer(7, { Target = workspace.Prize, At = Vector3.new(1, 2, 3),
			List = { "a", "b" } }, nil, true))",
		R"(workspace.FindFirstChild("Link").FireServer(7, { Target: workspace.FindFirstChild("Prize"),
			At: Vector3.new(1, 2, 3), List: ["a", "b"] }, null, true);)"
	);

	size_t sent = 0;
	script::SubmitRemoteEvents(client.Store, [&](std::span<const std::byte> message) {
		sent++;
		return script::AcceptRemoteEvent(server.Store, message, server.Player);
	});
	REQUIRE(sent == 1);
	server.Beat();
	script::DeliverRemoteEvents(server.Store, server.Player, [&](std::span<const std::byte> message) {
		sent++;
		return script::AcceptRemoteEvent(client.Store, message);
	});
	REQUIRE(sent == 3);

	// Nothing listens yet, so both pushes wait for the script that will.
	client.Beat();
	client.Run(
		R"(
		local order = {}
		workspace.Link.OnClientEvent:Connect(function(kind, record)
			table.insert(order, kind)
			if kind == "reply" then
				assert(record.From == game:GetService("Players").LocalPlayer)
				assert(record.Items[1] == workspace.Prize)
			end
			Instance.new("Part").Name = table.concat(order, ",")
		end)
	)",
		R"(
		const order = [];
		workspace.FindFirstChild("Link").OnClientEvent.Connect(function(kind, record) {
			order.push(kind);
			if (kind === "reply") {
				if (record.From.Name !== "viewer") throw new Error("wrong player");
				if (record.Items[0].Name !== "Prize") throw new Error("wrong instance");
			}
			const proof = Instance.new("Part");
			proof.Name = order.join(",");
		});
	)"
	);
	client.Beat();
	CHECK(client.Made("reply,everyone"));
	client.Beat();
	CHECK_FALSE(client.Made("reply,everyone,reply"));
}

TEST_CASE("a combined host carries RemoteEvents without a link", "[script][remote-event]") {
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	End both("remote_both", language, script::HostRole::OfBoth());
	both.Run(
		R"(
		local remote = workspace.Link
		remote.OnServerEvent:Connect(function(player, word)
			remote:FireClient(player, word .. "!")
		end)
		remote.OnClientEvent:Connect(function(word) Instance.new("Part").Name = word end)
		remote:FireServer("hello")
	)",
		R"(
		const remote = workspace.FindFirstChild("Link");
		remote.OnServerEvent.Connect(function(player, word) { remote.FireClient(player, word + "!"); });
		remote.OnClientEvent.Connect(function(word) { const part = Instance.new("Part"); part.Name = word; });
		remote.FireServer("hello");
	)"
	);
	both.Beat();
	both.Beat();
	CHECK(both.Made("hello!"));
}

TEST_CASE(
	"RemoteEvent sender identity comes from the host rather than its payload", "[script][remote-event]"
) {
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	End server("remote_senders", language, script::HostRole::OfServer());
	const auto second = scene::AddPlayer(server.Store, "second");
	server.Run(
		R"(workspace.Link.OnServerEvent:Connect(function(sender, payload)
			Instance.new("Part").Name = sender.Name .. ":" .. payload
		end))",
		R"(workspace.FindFirstChild("Link").OnServerEvent.Connect(function(sender, payload) {
			const proof = Instance.new("Part");
			proof.Name = sender.Name + ":" + payload;
		});)"
	);
	const auto message = Request(server.Remote, "second");
	REQUIRE(script::AcceptRemoteEvent(server.Store, message, server.Player));
	REQUIRE(script::AcceptRemoteEvent(server.Store, message, second));
	server.Beat();
	CHECK(server.Made("viewer:second"));
	CHECK(server.Made("second:second"));
	// Only an admitted player can be a sender, and one who left is not.
	CHECK_FALSE(script::AcceptRemoteEvent(server.Store, message, server.Remote));
	server.Store.Destroy(second);
	CHECK_FALSE(script::AcceptRemoteEvent(server.Store, message, second));
}

TEST_CASE(
	"RemoteEvent handlers retain their Script side and die with their source",
	"[script][remote-event][lifetime]"
) {
	using namespace engine;
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	(void)script::ScriptClass();
	ecs::Store store("remote_event_source");
	scene::InstallServices(store);
	const auto viewer = scene::AddPlayer(store, "viewer");
	store.SetResource(scene::LocalPlayer{viewer});
	store.SetResource(script::SourceCache{});
	const auto serverPath =
		core::Name(language == script::Language::Luau ? "remote-server.luau" : "remote-server.js");
	const auto clientPath =
		core::Name(language == script::Language::Luau ? "remote-client.luau" : "remote-client.js");
	store.ResourceMutable<script::SourceCache>()->Set(
		serverPath,
		language == script::Language::Luau ? R"(
		local remote = Instance.new('RemoteEvent', workspace)
		remote.Name = 'OwnedRemote'
		remote.OnServerEvent:Connect(function(sender, payload)
			assert(payload == 'request' and sender.Name == 'viewer')
			local run = game:GetService('RunService')
			assert(run:IsServer() and not run:IsClient())
			local proof = Instance.new('Part', workspace)
			proof.Name = 'AuthorityReply'
		end)
	)"
										   : R"(
		const remote = Instance.new('RemoteEvent', workspace);
		remote.Name = 'OwnedRemote';
		remote.OnServerEvent.Connect(function(sender, payload) {
			if (payload !== 'request' || sender.Name !== 'viewer') throw new Error('wrong request');
			const run = game.GetService('RunService');
			if (!run.IsServer() || run.IsClient()) throw new Error('handler lost Script side');
			const proof = Instance.new('Part', workspace);
			proof.Name = 'AuthorityReply';
		});
	)"
	);
	store.ResourceMutable<script::SourceCache>()->Set(
		clientPath,
		language == script::Language::Luau ? R"(
		workspace:FindFirstChild('OwnedRemote'):FireServer('request')
	)"
										   : R"(
		workspace.FindFirstChild('OwnedRemote').FireServer('request');
	)"
	);
	const auto server = script::MakeScript(store, serverPath.Text(), "RemoteOwner");
	const auto client = script::MakeScript(store, clientPath.Text(), "RemoteSender", true);
	REQUIRE(server != ecs::NULL_ENTITY);
	REQUIRE(client != ecs::NULL_ENTITY);
	auto runtime = script::MakeRuntime(store, language, {.Role = script::HostRole::OfBoth()});
	REQUIRE(runtime->RunInstance(server));
	const bool fired = runtime->RunInstance(client) && runtime->Heartbeat(1.0f / 60.0f);
	INFO(runtime->LastError());
	REQUIRE(fired);
	const auto workspace = scene::WorkspaceOf(store);
	const auto proof = store.FindFirstChild(workspace, "AuthorityReply");
	REQUIRE(proof != ecs::NULL_ENTITY);
	CHECK_FALSE(ecs::Store::IsPredicted(proof));
	const auto remote = store.FindFirstChild(workspace, "OwnedRemote");
	store.Destroy(server);
	store.Destroy(proof);
	REQUIRE(script::AcceptRemoteEvent(store, Request(remote, "request"), viewer));
	REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
	CHECK(store.FindFirstChild(workspace, "AuthorityReply") == ecs::NULL_ENTITY);
}

TEST_CASE(
	"a RemoteEvent handler that runs away does not spend the next call's budget",
	"[script][remote-event][budget]"
) {
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	script::RuntimeLimits limits;
	limits.StepBudget = 1000;
	End server("remote_event_budget", language, script::HostRole::OfServer(), limits);
	server.Run(
		R"(workspace.Link.OnServerEvent:Connect(function(_, payload)
			if payload == "exhaust" then while true do end end
			Instance.new("Part").Name = "recovered"
		end))",
		R"(workspace.FindFirstChild("Link").OnServerEvent.Connect(function(_, payload) {
			if (payload === "exhaust") { while (true) {} }
			const proof = Instance.new("Part");
			proof.Name = "recovered";
		});)"
	);
	REQUIRE(script::AcceptRemoteEvent(server.Store, Request(server.Remote, "exhaust"), server.Player));
	REQUIRE(script::AcceptRemoteEvent(server.Store, Request(server.Remote, "recover"), server.Player));
	CHECK_FALSE(server.Runtime->Heartbeat(1.0f / 60.0f));
	CHECK_FALSE(server.Runtime->LastError().empty());
	CHECK(server.Made("recovered"));
}
