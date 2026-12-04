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
local chat = game:GetService('TextChatService')
chat.MessageReceived:Connect(function(message)
	workspace:SetAttribute('Heard', message.SenderName .. ': ' .. message.Text .. ' ' .. message.Status .. ' ' .. message.Channel)
end)
assert(chat:DisplaySystemMessage('   ') == 'Empty')
assert(chat:CreateChannel('Red') == true)
local channels = chat:GetChannels()
assert(#channels == 3 and channels[1] == 'General' and channels[3] == 'Red')
assert(not pcall(function() chat:SendAsync('hi') end))
)"
											   : R"(
const chat = game.GetService('TextChatService');
chat.MessageReceived.Connect((message) => {
	workspace.SetAttribute('Heard', `${message.SenderName}: ${message.Text} ${message.Status} ${message.Channel}`);
});
if (chat.DisplaySystemMessage('   ') !== 'Empty') throw new Error('empty');
if (chat.CreateChannel('Red') !== true) throw new Error('create');
const channels = chat.GetChannels();
if (channels.length !== 3 || channels[0] !== 'General' || channels[2] !== 'Red') throw new Error('channels');
let refused = false;
try { chat.SendAsync('hi'); } catch (error) { refused = true; }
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

		REQUIRE(runtime->Run(
			language == script::Language::Luau
				? "assert(game:GetService('TextChatService'):DisplaySystemMessage('restart soon') == "
				  "'Success')"
				: "if (game.GetService('TextChatService').DisplaySystemMessage('restart soon') !== "
				  "'Success') throw new Error('system');",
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
local chat = game:GetService('TextChatService')
local sending = ''
chat.SendingMessage:Connect(function(message)
	sending = message.Text .. ' ' .. message.Status .. ' ' .. message.SenderName
end)
-- A client may not write shared instances, so the handler reports by sending.
chat.MessageReceived:Connect(function(message)
	chat:SendAsync(sending .. ' / ' .. message.Text .. ' ' .. message.Status)
end)
assert(chat:SendAsync('  hi  ') == 'Sending')
assert(chat:SendAsync('\t') == 'Empty')
assert(not pcall(function() chat:DisplaySystemMessage('nope') end))
)"
											   : R"(
const chat = game.GetService('TextChatService');
let sending = '';
chat.SendingMessage.Connect((message) => { sending = `${message.Text} ${message.Status} ${message.SenderName}`; });
// A client may not write shared instances, so the handler reports by sending.
chat.MessageReceived.Connect((message) => { chat.SendAsync(`${sending} / ${message.Text} ${message.Status}`); });
if (chat.SendAsync('  hi  ') !== 'Sending') throw new Error('send');
if (chat.SendAsync('\t') !== 'Empty') throw new Error('empty');
let refused = false;
try { chat.DisplaySystemMessage('nope'); } catch (error) { refused = true; }
if (!refused) throw new Error('client DisplaySystemMessage');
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
		REQUIRE(report.size() == 1);
		CHECK(report[0].Text == "hi Sending me / hi Throttled");
	}
}
