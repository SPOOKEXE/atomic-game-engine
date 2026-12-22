#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scripthost.textchat")

using namespace engine;

namespace {
	std::string AttributeText(const ecs::Store &store, ecs::Entity instance, const char *name) {
		ecs::AttributeValue value;
		if (!ecs::GetAttribute(store, instance, core::Name(name), value)) return {};
		return value.String;
	}
}

TEST_CASE("a server script hears chat and posts system messages in both languages", "[script][textchat]") {
	scene::RegisterSceneClasses();
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		CAPTURE(static_cast<int>(language));
		ecs::Store store("script.textchat.server");
		scene::InstallServices(store);
		const ecs::Entity workspace = scene::WorkspaceOf(store);
		const ecs::Entity alice = scene::AddPlayer(store, "alice", false, 7);
		store.GetMutable<scene::PlayerIdentity>(alice)->DisplayName = core::Name("Alice");

		const auto runtime = script::MakeRuntime(store, language);
		const bool ran = runtime->Run(
			language == script::Language::Luau ? R"(
local chat = game:GetService('ChatService')
chat.MessageReceived:Connect(function(message)
	workspace:SetAttribute('Heard', message.SenderName .. ': ' .. message.Text .. ' ' .. message.Status .. ' ' .. message.Channel)
end)
local system = chat:FindFirstChild('System')
assert(system.ReadOnly and system.AutoJoin)
assert(system:DisplaySystemMessage('   ') == 'Empty')
local red = Instance.new('ChatChannel')
red.Name = 'Red'
red.Parent = chat
local member = Instance.new('ChatMember')
member.Player = game:GetService('Players'):FindFirstChild('alice')
member.Muted = true
member.Parent = red
assert(chat.General:FindFirstChildOfClass('ChatMember').Player.Name == 'alice')
assert(not pcall(function() chat.General:SendAsync('hi') end))
assert(not pcall(function() workspace:SendAsync('hi') end))
)"
											   : R"(
const chat = game.GetService('ChatService');
chat.MessageReceived.Connect((message) => {
	workspace.SetAttribute('Heard', `${message.SenderName}: ${message.Text} ${message.Status} ${message.Channel}`);
});
const system = chat.FindFirstChild('System');
if (!system.ReadOnly || !system.AutoJoin) throw new Error('system');
if (system.DisplaySystemMessage('   ') !== 'Empty') throw new Error('empty');
const red = Instance.new('ChatChannel');
red.Name = 'Red';
red.Parent = chat;
const member = Instance.new('ChatMember');
member.Player = game.GetService('Players').FindFirstChild('alice');
member.Muted = true;
member.Parent = red;
if (chat.FindFirstChild('General').FindFirstChildOfClass('ChatMember').Player.Name !== 'alice') throw new Error('member');
let refused = false;
try { chat.FindFirstChild('General').SendAsync('hi'); } catch (error) { refused = true; }
if (!refused) throw new Error('server SendAsync');
)",
			"textchat"
		);
		INFO(runtime->LastError());
		REQUIRE(ran);

		// What the host does with a client's send.
		REQUIRE(
			script::SubmitTextChat(store, alice, "General", "hello there") == script::TextChatStatus::Success
		);
		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
		INFO(runtime->LastError());
		CHECK(AttributeText(store, workspace, "Heard") == "Alice: hello there Success General");

		// The script's ChatMember mutes alice in Red. With no fan-out the refusal
		// is logged here, so the script hears it.
		CHECK(script::SubmitTextChat(store, alice, "Red", "hi") == script::TextChatStatus::Muted);
		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
		CHECK(AttributeText(store, workspace, "Heard") == "Alice: hi Muted Red");

		REQUIRE(runtime->Run(
			language == script::Language::Luau
				? "assert(game:GetService('ChatService').System:DisplaySystemMessage('restart soon') == "
				  "'Success')"
				: "if (game.GetService('ChatService').FindFirstChild('System').DisplaySystemMessage('restart "
				  "soon') !== 'Success') throw new Error('system');",
			"system"
		));
		REQUIRE(runtime->Heartbeat(1.0f / 60.0f));
		CHECK(AttributeText(store, workspace, "Heard") == "System: restart soon Success System");
	}
}

TEST_CASE(
	"a client script queues its send and hears SendingMessage in both languages", "[script][textchat]"
) {
	scene::RegisterSceneClasses();
	for (const auto language : {script::Language::Luau, script::Language::JavaScript}) {
		CAPTURE(static_cast<int>(language));
		ecs::Store store("script.textchat.client");
		scene::InstallServices(store);
		const ecs::Entity me = scene::AddPlayer(store, "me", true, 3);
		store.SetResource(scene::LocalPlayer{me});

		script::RuntimeLimits limits;
		limits.Role = script::HostRole::OfClient();
		const auto runtime = script::MakeRuntime(store, language, limits);
		const bool ran = runtime->Run(
			language == script::Language::Luau ? R"(
local chat = game:GetService('ChatService')
local general = chat:FindFirstChild('General')
local sending = ''
chat.SendingMessage:Connect(function(message)
	sending = message.Text .. ' ' .. message.Status .. ' ' .. message.SenderName
end)
-- A client may not write shared instances, so the handler reports by sending.
chat.MessageReceived:Connect(function(message)
	general:SendAsync(sending .. ' / ' .. message.Text .. ' ' .. message.Status)
end)
assert(general:SendAsync('  hi  ') == 'Sending')
assert(general:SendAsync('\t') == 'Empty')
-- A client's system message is shown to this client and sent to nobody.
assert(general:DisplaySystemMessage('only me') == 'Success')
)"
											   : R"(
const chat = game.GetService('ChatService');
const general = chat.FindFirstChild('General');
let sending = '';
chat.SendingMessage.Connect((message) => { sending = `${message.Text} ${message.Status} ${message.SenderName}`; });
// A client may not write shared instances, so the handler reports by sending.
chat.MessageReceived.Connect((message) => { general.SendAsync(`${sending} / ${message.Text} ${message.Status}`); });
if (general.SendAsync('  hi  ') !== 'Sending') throw new Error('send');
if (general.SendAsync('\t') !== 'Empty') throw new Error('empty');
if (general.DisplaySystemMessage('only me') !== 'Success') throw new Error('client DisplaySystemMessage');
)",
			"textchat"
		);
		INFO(runtime->LastError());
		REQUIRE(ran);
		const auto outbox = script::TakeTextChatOutbox(store);
		REQUIRE(outbox.size() == 1);
		CHECK(outbox[0].Text == "hi");
		CHECK(outbox[0].Channel == "General");

		// The authority refused it; the host hands the answer back.
		script::TextChatMessage refusal;
		refusal.Channel = "General";
		refusal.Text = "hi";
		refusal.Status = script::TextChatStatus::Throttled;
		script::AcceptTextChatMessage(store, refusal);
		const bool beat = runtime->Heartbeat(1.0f / 60.0f);
		INFO(runtime->LastError());
		REQUIRE(beat);
		const auto report = script::TakeTextChatOutbox(store);
		REQUIRE(report.size() == 2);
		CHECK(report[0].Text == "hi Sending me / only me Success");
		CHECK(report[1].Text == "hi Sending me / hi Throttled");
	}
}
