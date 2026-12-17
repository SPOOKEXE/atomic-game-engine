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
		ecs::Entity Function;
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
			Function = Store.CreateInstance(ecs::Classes::Find(core::Name("RemoteFunction")), "Ask");
			REQUIRE(Store.SetParent(Function, scene::WorkspaceOf(Store)));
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

	// Carries what waits on each end to the other, and runs both. The server may
	// report a failed script.
	void Exchange(End &server, End &client) {
		script::SubmitRemoteEvents(client.Store, [&](std::span<const std::byte> message) {
			return script::AcceptRemoteEvent(server.Store, message, server.Player);
		});
		server.Store.AdvanceTick(1.0f / 60.0f);
		(void)server.Runtime->Heartbeat(1.0f / 60.0f);
		script::DeliverRemoteEvents(server.Store, server.Player, [&](std::span<const std::byte> message) {
			return script::AcceptRemoteEvent(client.Store, message);
		});
		client.Beat();
	}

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

TEST_CASE(
	"a RemoteEvent carries every datatype there and back in either language", "[script][remote-event]"
) {
	const auto authorityLanguage = GENERATE(script::Language::Luau, script::Language::JavaScript);
	const auto clientLanguage = GENERATE(script::Language::Luau, script::Language::JavaScript);
	End server("remote_types_server", authorityLanguage, script::HostRole::OfServer());
	End client("remote_types_client", clientLanguage, script::HostRole::OfClient());
	const auto hidden = server.Store.CreateInstance(ecs::Classes::Find(core::Name("Part")), "Hidden");
	REQUIRE(server.Store.SetParent(hidden, server.Store.FindFirstRoot("ServerStorage")));

	// The authority names what it was given, then sends the same values back.
	server.Run(
		R"(workspace.Link.OnServerEvent:Connect(function(player, values)
			local kinds = {}
			for index, value in values do kinds[index] = typeof(value) end
			Instance.new("Part").Name = table.concat(kinds, " ")
			workspace.Link:FireClient(player, values, game:GetService("ServerStorage").Hidden, 0 / 0, -math.huge)
		end))",
		R"(workspace.FindFirstChild("Link").OnServerEvent.Connect(function(player, values) {
			const proof = Instance.new("Part");
			proof.Name = values.map((value) => typeOf(value)).join(" ");
			const hidden = game.GetService("ServerStorage").FindFirstChild("Hidden");
			workspace.FindFirstChild("Link").FireClient(player, values, hidden, NaN, -Infinity);
		});)"
	);
	client.Run(
		R"(
		local sent = {
			Vector2.new(1, 2), Vector3.new(1, 2, 3), CFrame.new(1, 2, 3), Color3.new(0, 0.5, 1),
			UDim.new(0.5, 4), UDim2.new(0.1, 2, 0.3, 4), Rect.new(1, 2, 3, 4),
			Region3.new(Vector3.new(-1, -1, -1), Vector3.new(1, 1, 1)),
			Ray.new(Vector3.new(1, 2, 3), Vector3.new(0, 1, 0)), NumberRange.new(2, 5),
			NumberSequence.new({ NumberSequenceKeypoint.new(0, 1, 0.5), NumberSequenceKeypoint.new(1, 0) }),
			ColorSequence.new(Color3.new(1, 0, 0), Color3.new(0, 0, 1)),
			NumberSequenceKeypoint.new(0.5, 2, 0.25), ColorSequenceKeypoint.new(0.5, Color3.new(0, 1, 0)),
			Enum.Material.Neon, TweenInfo.new(2, Enum.EasingStyle.Elastic, Enum.EasingDirection.InOut, 3, true),
			DateTime.fromUnixTimestampMillis(1700000000123), buffer.fromstring("raw\0bytes"), workspace.Prize,
		}
		workspace.Link.OnClientEvent:Connect(function(back, hidden, nan, infinity)
			assert(hidden == nil and nan ~= nan and infinity == -math.huge)
			assert(#back == #sent)
			for index, value in sent do
				assert(typeof(back[index]) == typeof(value), typeof(value) .. " became " .. typeof(back[index]))
			end
			for index, value in sent do
				assert(index == 18 or back[index] == value, typeof(value) .. " changed")
			end
			assert(back[8].Size == Vector3.new(2, 2, 2) and back[9].Direction == Vector3.new(0, 1, 0))
			assert(back[11].Keypoints[1].Envelope == 0.5 and back[12].Keypoints[2].Value.B == 1)
			assert(back[16].EasingStyle == Enum.EasingStyle.Elastic and back[16].Reverses)
			assert(back[17].UnixTimestampMillis == 1700000000123 and buffer.tostring(back[18]) == "raw\0bytes")
			Instance.new("Part").Name = "whole"
		end)
		workspace.Link:FireServer(sent)
	)",
		R"(
		const raw = new Uint8Array([114, 97, 119, 0, 255]);
		const sent = [
			Vector2.new(1, 2), Vector3.new(1, 2, 3), CFrame.new(1, 2, 3), Color3.new(0, 0.5, 1),
			UDim.new(0.5, 4), UDim2.new(0.1, 2, 0.3, 4), Rect.new(1, 2, 3, 4),
			Region3.new(Vector3.new(-1, -1, -1), Vector3.new(1, 1, 1)),
			Ray.new(Vector3.new(1, 2, 3), Vector3.new(0, 1, 0)), NumberRange.new(2, 5),
			NumberSequence.new([NumberSequenceKeypoint.new(0, 1, 0.5), [1, 0]]),
			ColorSequence.new([ColorSequenceKeypoint.new(0, Color3.new(1, 0, 0)), [1, Color3.new(0, 0, 1)]]),
			NumberSequenceKeypoint.new(0.5, 2, 0.25), ColorSequenceKeypoint.new(0.5, Color3.new(0, 1, 0)),
			Enum.Material.Neon, TweenInfo.new(2, Enum.EasingStyle.Elastic, Enum.EasingDirection.InOut, 3, true),
			DateTime.fromUnixTimestampMillis(1700000000123), raw, workspace.FindFirstChild("Prize"),
		];
		const check = (held, what) => { if (!held) throw new Error(what); };
		workspace.FindFirstChild("Link").OnClientEvent.Connect(function(back, hidden, nan, infinity) {
			check(hidden === null && Number.isNaN(nan) && infinity === -Infinity, "wrong tail");
			sent.forEach((value, index) =>
				check(typeOf(back[index]) === typeOf(value), typeOf(value) + " became " + typeOf(back[index])));
			check(back[0].Equals(sent[0]) && back[5].Y.Offset === 4 && back[6].Max.Y === 4, "screen values");
			check(back[7].Size.X === 2 && back[8].Direction.Y === 1 && back[9].Max === 5, "space values");
			check(back[10].Keypoints[0].Envelope === 0.5 && back[11].Keypoints[1].Value.B === 1, "sequences");
			check(back[12].Envelope === 0.25 && back[13].Value.G === 1, "keypoints");
			check(back[14] === Enum.Material.Neon && back[15].EasingStyle === Enum.EasingStyle.Elastic, "enums");
			check(back[16].UnixTimestampMillis === 1700000000123, "date");
			check(new Uint8Array(back[17]).join() === raw.join() && back[18].Equals(sent[18]), "bytes or part");
			const proof = Instance.new("Part");
			proof.Name = "whole";
		});
		workspace.FindFirstChild("Link").FireServer(sent);
	)"
	);

	script::SubmitRemoteEvents(client.Store, [&](std::span<const std::byte> message) {
		return script::AcceptRemoteEvent(server.Store, message, server.Player);
	});
	server.Beat();
	CHECK(server.Made("Vector2 Vector3 CFrame Color3 UDim UDim2 Rect Region3 Ray NumberRange NumberSequence "
					  "ColorSequence NumberSequenceKeypoint ColorSequenceKeypoint EnumItem TweenInfo DateTime "
					  "buffer Instance"));
	script::DeliverRemoteEvents(server.Store, server.Player, [&](std::span<const std::byte> message) {
		return script::AcceptRemoteEvent(client.Store, message);
	});
	client.Beat();
	CHECK(client.Made("whole"));
}

TEST_CASE("a RemoteFunction answers either way between either language", "[script][remote-event]") {
	const auto authorityLanguage = GENERATE(script::Language::Luau, script::Language::JavaScript);
	const auto clientLanguage = GENERATE(script::Language::Luau, script::Language::JavaScript);
	End server("remote_function_server", authorityLanguage, script::HostRole::OfServer());
	End client("remote_function_client", clientLanguage, script::HostRole::OfClient());

	// One answer waits for a later tick, one fails, and one cannot be sent.
	server.Run(
		R"(
		workspace.Ask.OnServerInvoke = function(player, what, value)
			assert(player.Name == "viewer")
			if what == "fail" then error("no such thing") end
			if what == "bad" then return print end
			if what == "wait" then task.wait() end
			return { What = what, Value = value }
		end
		assert(not pcall(function() return workspace.Ask.OnServerInvoke end))
		assert(not pcall(function() workspace.Ask.OnClientInvoke = print end))
		task.spawn(function()
			local name, color = workspace.Ask:InvokeClient(game:GetService("Players").viewer, Color3.new(1, 0, 0))
			Instance.new("Part").Name = typeof(name) == "table" and name[1] .. name[2] or name .. color
		end)
	)",
		R"(
		const ask = workspace.FindFirstChild("Ask");
		ask.OnServerInvoke = async (player, what, value) => {
			if (player.Name !== "viewer") throw new Error("wrong player");
			if (what === "fail") throw new Error("no such thing");
			if (what === "bad") return () => {};
			if (what === "wait") await new Promise((done) => task.defer(done));
			return { What: what, Value: value };
		};
		let refusals = 0;
		try { ask.OnServerInvoke; } catch { refusals++; }
		try { ask.OnClientInvoke = () => {}; } catch { refusals++; }
		if (refusals !== 2) throw new Error("a callback was readable, or set on the wrong side");
		ask.InvokeClient(game.GetService("Players").FindFirstChild("viewer"), Color3.new(1, 0, 0)).then((answer) => {
			const proof = Instance.new("Part");
			proof.Name = Array.isArray(answer) ? answer.join("") : answer;
		});
	)"
	);
	client.Run(
		R"(
		workspace.Ask.OnClientInvoke = function(color) return "red", color.R end
		task.spawn(function()
			for _, what in { "now", "wait" } do
				local answer = workspace.Ask:InvokeServer(what, Enum.Material.Neon)
				assert(answer.What == what and answer.Value == Enum.Material.Neon)
			end
			local ok, why = pcall(function() return workspace.Ask:InvokeServer("fail") end)
			assert(not ok and string.find(why, "no such thing", 1, true), tostring(why))
			ok, why = pcall(function() return workspace.Ask:InvokeServer("bad") end)
			assert(not ok and string.find(why, "'function' cannot be sent", 1, true), tostring(why))
			Instance.new("Part").Name = "all answered"
		end)
	)",
		R"(
		const ask = workspace.FindFirstChild("Ask");
		ask.OnClientInvoke = (color) => ["red", color.R];
		const reason = async (what) => {
			try { await ask.InvokeServer(what); } catch (error) { return String(error); }
			return "nothing";
		};
		(async () => {
			for (const what of ["now", "wait"]) {
				const answer = await ask.InvokeServer(what, Enum.Material.Neon);
				if (answer.What !== what || answer.Value !== Enum.Material.Neon) throw new Error("wrong answer");
			}
			if (!(await reason("fail")).includes("no such thing")) throw new Error("the failure was lost");
			if (!(await reason("bad")).includes("'function' cannot be sent")) throw new Error("no refusal");
			const proof = Instance.new("Part");
			proof.Name = "all answered";
		})();
	)"
	);
	// The two failures are also errors on the server, which its beats report.
	for (int beat = 0; beat < 12; beat++)
		Exchange(server, client);
	CHECK(client.Made("all answered"));
	CHECK(server.Made("red1"));
}

TEST_CASE("a RemoteFunction call ends when its answer can no longer come", "[script][remote-event]") {
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	End server("remote_function_lost", language, script::HostRole::OfServer());
	const auto second = scene::AddPlayer(server.Store, "second");
	server.Run(
		R"(for _, player in game:GetService("Players"):GetPlayers() do
			task.spawn(function()
				local ok, answer = pcall(function() return workspace.Ask:InvokeClient(player) end)
				Instance.new("Part").Name = tostring(ok) .. ":" .. tostring(answer)
			end)
		end)",
		R"(for (const player of game.GetService("Players").GetPlayers()) {
			const note = (text) => { const part = Instance.new("Part"); part.Name = text; };
			workspace.FindFirstChild("Ask").InvokeClient(player)
				.then((answer) => note("true:" + answer), (error) => note("false:" + error.message));
		})"
	);
	std::vector<std::byte> asked;
	script::DeliverRemoteEvents(server.Store, second, [&](std::span<const std::byte> message) {
		asked.assign(message.begin(), message.end());
		return true;
	});
	REQUIRE_FALSE(asked.empty());

	// An answer from a player who was not asked settles nothing.
	End client("remote_function_forger", script::Language::Luau, script::HostRole::OfClient());
	client.Run("workspace.Ask.OnClientInvoke = function() return 'forged' end", "");
	REQUIRE(script::AcceptRemoteEvent(client.Store, asked));
	client.Beat();
	size_t answers = 0;
	script::SubmitRemoteEvents(client.Store, [&](std::span<const std::byte> message) {
		answers++;
		(void)script::AcceptRemoteEvent(server.Store, message, server.Player);
		return true;
	});
	REQUIRE(answers == 1);
	server.Beat();
	server.Beat();
	CHECK_FALSE(server.Made("true:forged"));

	server.Store.Destroy(second);
	server.Beat();
	server.Beat();
	CHECK(server.Made("false:the player left before answering"));
	server.Store.Destroy(server.Function);
	server.Beat();
	server.Beat();
	CHECK(server.Made("false:the RemoteFunction was destroyed before it answered"));
}

TEST_CASE("a value that cannot be sent is named with its type and place", "[script][remote-event]") {
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	End client("remote_refusals", language, script::HostRole::OfClient());
	client.Run(
		R"(
		local function refused(text, ...)
			local ok, why = pcall(workspace.Link.FireServer, workspace.Link, ...)
			assert(not ok and string.find(why, text, 1, true), tostring(why))
		end
		refused("argument 2 is refused: a value of type 'function' cannot be sent", 1, print)
		refused("a value of type 'thread' at .Items[2].Task cannot be sent",
			{ Items = { 1, { Task = coroutine.create(print) } } })
		refused("a value of type 'Random' at [\"odd key\"]", { ["odd key"] = Random.new(1) })
		refused("a value of type 'table key' at .Map", { Map = { [{}] = 1 } })
		local loop = {}
		loop.Self = loop
		refused("the value at .Self contains itself", loop)
		assert(not pcall(workspace.Link.FireServer, workspace.Link, buffer.create(5000)))
	)",
		R"(
		const link = workspace.FindFirstChild("Link");
		const refused = (text, ...values) => {
			let why = "";
			try { link.FireServer(...values); } catch (error) { why = String(error); }
			if (!why.includes(text)) throw new Error("wrong refusal: " + why);
		};
		refused("argument 2 is refused: a value of type 'function' cannot be sent", 1, () => {});
		refused("a value of type 'symbol' at .Items[1].Task cannot be sent", { Items: [1, { Task: Symbol() }] });
		refused("a value of type 'Random' at [\"odd key\"]", { "odd key": Random.new(1) });
		refused("a value of type 'object' at .Map", { Map: new Map() });
		const loop = {};
		loop.Self = loop;
		refused("is nested too deeply", loop);
		refused("too large", new ArrayBuffer(5000));
	)"
	);
}

TEST_CASE("a sender's field names cannot reach a JavaScript object's prototype", "[script][remote-event]") {
	End server("remote_prototype", script::Language::JavaScript, script::HostRole::OfServer());
	server.Run(
		"",
		R"(workspace.FindFirstChild("Link").OnServerEvent.Connect(function(player, record) {
			if (record.stolen !== undefined) throw new Error("the prototype was replaced");
			if (!Object.keys(record).includes("__proto__")) throw new Error("the field was lost");
			const proof = Instance.new("Part");
			proof.Name = "own field";
		});)"
	);
	script::ScriptValue inner(script::ValueTag::Map);
	inner.Entries.emplace_back("stolen", script::ScriptValue(script::ValueTag::True));
	script::ScriptValue arguments(script::ValueTag::Array);
	arguments.Items.emplace_back(script::ValueTag::Map).Entries.emplace_back("__proto__", inner);
	std::vector<std::byte> message;
	REQUIRE(script::EncodeRemoteEvent(server.Remote, true, arguments, message));
	REQUIRE(script::AcceptRemoteEvent(server.Store, message, server.Player));
	server.Beat();
	CHECK(server.Made("own field"));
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
