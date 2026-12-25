#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/TextChatService.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

TEST_SUITE_ID("engine.script.textchat")

using engine::ecs::Entity;
using engine::ecs::Store;
using namespace engine::script;

namespace {
	void Register() {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		RegisterScriptComponents();
	}

	// A server world with fan-out on and two players.
	struct Room {
		Store World{"textchat"};
		Entity Alice;
		Entity Bob;

		Room() {
			Register();
			engine::scene::InstallServices(World);
			Alice = engine::scene::AddPlayer(World, "alice", false, 101);
			Bob = engine::scene::AddPlayer(World, "bob", false, 202);
			ReachTextChat(World).Fanout = true;
		}
	};
}

TEST_CASE("text is normalized and refused by its checks", "[script][textchat]") {
	std::string out;
	CHECK(NormalizeTextChat("  hi\r\nthere\t ", out) == TextChatStatus::Success);
	CHECK(out == "hi  there");
	CHECK(NormalizeTextChat("   \n\t", out) == TextChatStatus::Empty);
	CHECK(NormalizeTextChat("", out) == TextChatStatus::Empty);
	CHECK(NormalizeTextChat(std::string(MAXIMUM_TEXT_CHAT_SCALARS + 1, 'a'), out) == TextChatStatus::TooLong);
	CHECK(NormalizeTextChat(std::string(MAXIMUM_TEXT_CHAT_SCALARS, 'a'), out) == TextChatStatus::Success);
	CHECK(NormalizeTextChat("bell\x07", out) == TextChatStatus::InvalidText);
	CHECK(NormalizeTextChat("bad \xC3", out) == TextChatStatus::InvalidText);
	CHECK(NormalizeTextChat("overlong \xC0\xAF", out) == TextChatStatus::InvalidText);
	CHECK(NormalizeTextChat("caf\xC3\xA9", out) == TextChatStatus::Success);
	// 200 two-byte scalars fit the scalar cap and the byte cap.
	std::string wide;
	for (size_t index = 0; index < MAXIMUM_TEXT_CHAT_SCALARS; index++)
		wide += "\xC3\xA9";
	CHECK(NormalizeTextChat(wide, out) == TextChatStatus::Success);
}

TEST_CASE("the sender name is the DisplayName at the time of sending", "[script][textchat]") {
	Room room;
	room.World.GetMutable<engine::scene::PlayerIdentity>(room.Alice)->DisplayName =
		engine::core::Name("Alice A");
	REQUIRE(SubmitTextChat(room.World, room.Alice, TEXT_CHAT_GENERAL, "one") == TextChatStatus::Success);
	room.World.GetMutable<engine::scene::PlayerIdentity>(room.Alice)->DisplayName =
		engine::core::Name("Renamed");
	REQUIRE(SubmitTextChat(room.World, room.Alice, TEXT_CHAT_GENERAL, "two") == TextChatStatus::Success);
	room.World.GetMutable<engine::scene::PlayerIdentity>(room.Alice)->DisplayName = engine::core::Name("");
	REQUIRE(SubmitTextChat(room.World, room.Alice, TEXT_CHAT_GENERAL, "three") == TextChatStatus::Success);

	const auto log = TextChatLogOf(room.World);
	REQUIRE(log.size() == 3);
	CHECK(log[0].SenderName == "Alice A");
	CHECK(log[1].SenderName == "Renamed");
	CHECK(log[2].SenderName == "alice");
}

TEST_CASE("refusals reach only the sender and are not logged", "[script][textchat]") {
	Room room;
	CHECK(SubmitTextChat(room.World, room.Bob, TEXT_CHAT_GENERAL, "   ") == TextChatStatus::Empty);
	CHECK(SubmitTextChat(room.World, room.Bob, TEXT_CHAT_SYSTEM, "spoof") == TextChatStatus::NotMember);
	// The channel is a client's text, and a name is kept as long as the process.
	constexpr std::string_view MADE_UP = "a channel nobody made";
	CHECK(SubmitTextChat(room.World, room.Bob, MADE_UP, "hi") == TextChatStatus::UnknownChannel);
	CHECK_FALSE(engine::core::Name::Exists(MADE_UP));
	CHECK(
		SubmitTextChat(
			room.World, room.Bob, TEXT_CHAT_GENERAL, std::string(MAXIMUM_TEXT_CHAT_SCALARS + 1, 'x')
		) == TextChatStatus::TooLong
	);
	CHECK(SubmitTextChat(room.World, Entity{}, TEXT_CHAT_GENERAL, "ghost") == TextChatStatus::NoSender);

	const auto outgoing = ReachTextChat(room.World).Outgoing;
	REQUIRE(outgoing.size() == 4);
	for (const TextChatDelivery &delivery : outgoing) {
		CHECK(delivery.Recipients == std::vector<Entity>{room.Bob});
		CHECK(delivery.Message.Status != TextChatStatus::Success);
	}
	CHECK(TextChatLogOf(room.World).empty());
}

TEST_CASE("the rate limit throttles a burst and recovers after the window", "[script][textchat]") {
	Room room;
	TextChatState &state = ReachTextChat(room.World);
	for (uint32_t index = 0; index < state.MessagesPerWindow; index++) {
		REQUIRE(SubmitTextChat(room.World, room.Alice, TEXT_CHAT_GENERAL, "spam") == TextChatStatus::Success);
	}
	CHECK(SubmitTextChat(room.World, room.Alice, TEXT_CHAT_GENERAL, "spam") == TextChatStatus::Throttled);
	// Another player has a budget of their own.
	CHECK(SubmitTextChat(room.World, room.Bob, TEXT_CHAT_GENERAL, "fine") == TextChatStatus::Success);

	const double window = ReachTextChat(room.World).RateWindowSeconds;
	for (double elapsed = 0.0; elapsed < window; elapsed += 1.0 / 60.0)
		room.World.AdvanceTick(1.0f / 60.0f);
	CHECK(SubmitTextChat(room.World, room.Alice, TEXT_CHAT_GENERAL, "back") == TextChatStatus::Success);
}

TEST_CASE("channels and members are instances the checks read", "[script][textchat]") {
	Room room;
	using namespace engine::scene;
	// Both players joined General and System when they were added.
	const Entity general = FindChatChannel(room.World, TEXT_CHAT_GENERAL);
	REQUIRE(general != Entity{});
	CHECK(FindChatMember(room.World, general, room.Alice) != Entity{});
	CHECK(FindChatMember(room.World, FindChatChannel(room.World, TEXT_CHAT_SYSTEM), room.Bob) != Entity{});

	const Entity red = AddChatChannel(room.World, "Red");
	REQUIRE(red != Entity{});
	CHECK(AddChatChannel(room.World, "Red") == Entity{});
	const Entity aliceInRed = AddChatMember(room.World, red, room.Alice);
	REQUIRE(aliceInRed != Entity{});
	CHECK(room.World.ParentOf(aliceInRed) == red);

	CHECK(SubmitTextChat(room.World, room.Bob, "Red", "let me in") == TextChatStatus::NotMember);
	CHECK(SubmitTextChat(room.World, room.Alice, "Red", "secret") == TextChatStatus::Success);
	auto outgoing = ReachTextChat(room.World).Outgoing;
	REQUIRE(outgoing.size() == 2);
	CHECK(outgoing[1].Recipients == std::vector<Entity>{room.Alice});

	room.World.GetMutable<ChatMember>(aliceInRed)->Muted = true;
	CHECK(SubmitTextChat(room.World, room.Alice, "Red", "muted") == TextChatStatus::Muted);
	room.World.GetMutable<ChatMember>(aliceInRed)->Muted = false;
	room.World.GetMutable<ChatMember>(aliceInRed)->CanSend = false;
	CHECK(SubmitTextChat(room.World, room.Alice, "Red", "quiet") == TextChatStatus::NotMember);
	room.World.GetMutable<ChatMember>(aliceInRed)->CanSend = true;
	room.World.GetMutable<ChatMember>(aliceInRed)->UseDisplayName = false;
	room.World.GetMutable<PlayerIdentity>(room.Alice)->DisplayName = engine::core::Name("Alice A");
	REQUIRE(SubmitTextChat(room.World, room.Alice, "Red", "named") == TextChatStatus::Success);
	CHECK(TextChatLogOf(room.World).back().SenderName == "alice");

	room.World.DestroyInstance(aliceInRed);
	CHECK(SubmitTextChat(room.World, room.Alice, "Red", "gone") == TextChatStatus::NotMember);

	// An AutoJoin channel made later admits a player on their next send.
	const Entity blue = AddChatChannel(room.World, "Blue", true);
	CHECK(SubmitTextChat(room.World, room.Bob, "Blue", "joined") == TextChatStatus::Success);
	CHECK(FindChatMember(room.World, blue, room.Bob) != Entity{});
}

TEST_CASE("system messages reach everybody and a client queues its sends", "[script][textchat]") {
	Room room;
	REQUIRE(PostSystemMessage(room.World, TEXT_CHAT_SYSTEM, "server restarting") == TextChatStatus::Success);
	const auto outgoing = ReachTextChat(room.World).Outgoing;
	REQUIRE(outgoing.size() == 1);
	CHECK(outgoing[0].Message.SenderName == "System");
	CHECK(outgoing[0].Message.SenderUserId == 0);
	CHECK(outgoing[0].Recipients.size() == 2);

	// No message can carry a name that is too long, so the channel is nobody's.
	const std::string longest(MAXIMUM_TEXT_CHAT_CHANNEL_BYTES, 'a'), over = longest + 'a';
	for (const std::string &channel : {longest, over}) {
		INFO(channel.size());
		(void)engine::scene::AddChatChannel(room.World, channel, true);
		const TextChatStatus wanted =
			channel == over ? TextChatStatus::UnknownChannel : TextChatStatus::Success;
		CHECK(SubmitTextChat(room.World, room.Alice, channel, "hey") == wanted);
		CHECK(PostSystemMessage(room.World, channel, "hey") == wanted);
		CHECK(ShowSystemMessage(room.World, channel, "hey") == wanted);
	}

	Store client("textchat.client");
	CHECK(QueueTextChat(client, TEXT_CHAT_GENERAL, "  ") == TextChatStatus::Empty);
	CHECK(QueueTextChat(client, TEXT_CHAT_GENERAL, " hey ") == TextChatStatus::Sending);
	const auto sends = TakeTextChatOutbox(client);
	REQUIRE(sends.size() == 1);
	CHECK(sends[0].Text == "hey");
	CHECK(TakeTextChatOutbox(client).empty());

	uint64_t cursor = 1;
	TextChatMessage delivered = outgoing[0].Message;
	AcceptTextChatMessage(client, delivered);
	const auto records = TakeTextChatRecords(client, cursor);
	REQUIRE(records.size() == 2);
	CHECK(records[0].Status == TextChatStatus::Sending);
	CHECK(records[1].Text == "server restarting");
	CHECK(TakeTextChatRecords(client, cursor).empty());
}

TEST_CASE("the log keeps the most recent messages", "[script][textchat]") {
	Register();
	Store client("textchat.log");
	for (size_t index = 0; index < TEXT_CHAT_LOG_CAPACITY + 5; index++) {
		TextChatMessage message;
		message.Channel = "General";
		message.Text = std::to_string(index);
		AcceptTextChatMessage(client, message);
	}
	const auto log = TextChatLogOf(client);
	REQUIRE(log.size() == TEXT_CHAT_LOG_CAPACITY);
	CHECK(log.front().Text == "5");
}

TEST_CASE(
	"a host fans out per player, keeps order on a refusal and expires leftovers", "[script][textchat]"
) {
	Room room;
	REQUIRE(SubmitTextChat(room.World, room.Alice, TEXT_CHAT_GENERAL, "one") == TextChatStatus::Success);
	REQUIRE(SubmitTextChat(room.World, room.Alice, TEXT_CHAT_GENERAL, "two") == TextChatStatus::Success);

	std::vector<std::string> alice;
	DeliverTextChat(room.World, room.Alice, [&](const TextChatMessage &message) {
		alice.push_back(message.Text);
		return true;
	});
	CHECK(alice == std::vector<std::string>{"one", "two"});

	// Bob's link is full after the first message; the second waits for the next try.
	std::vector<std::string> bob;
	DeliverTextChat(room.World, room.Bob, [&](const TextChatMessage &message) {
		if (!bob.empty()) return false;
		bob.push_back(message.Text);
		return true;
	});
	CHECK(bob == std::vector<std::string>{"one"});
	DeliverTextChat(room.World, room.Bob, [&](const TextChatMessage &message) {
		bob.push_back(message.Text);
		return true;
	});
	CHECK(bob == std::vector<std::string>{"one", "two"});
	CHECK(ReachTextChat(room.World).Outgoing.empty());

	// Nobody collects this one, and a later send drops it once it is stale.
	REQUIRE(SubmitTextChat(room.World, room.Alice, TEXT_CHAT_GENERAL, "stale") == TextChatStatus::Success);
	for (double elapsed = 0.0; elapsed <= TEXT_CHAT_DELIVERY_SECONDS + 1.0; elapsed += 0.5)
		room.World.AdvanceTick(0.5f);
	REQUIRE(SubmitTextChat(room.World, room.Bob, TEXT_CHAT_GENERAL, "fresh") == TextChatStatus::Success);
	REQUIRE(ReachTextChat(room.World).Outgoing.size() == 1);
	CHECK(ReachTextChat(room.World).Outgoing[0].Message.Text == "fresh");
}
