// Messages that go after the world: what they name is there when they are heard.
//
// The world and the messages a host sends beside it travel on channels that do not
// wait for each other, so on a network that loses datagrams a message used to come
// first. What it named was then not there, had no class, or had no parent.
//
// Each case sends some messages twice, once with `SendAfterWorld` and once with
// `SendTo`. The second kind keeps the first one honest: where none of them comes too
// early, the network was too good to show anything.

#include "Wire.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/net/LossyTransport.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/replication/Listener.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Postbox.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <deque>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.replication.afterworld")
TEST_DEPENDS("engine.net.lossytransport")
TEST_DEPENDS("engine.replication.usermessages")

using namespace replication_wire;
using namespace engine;

namespace after_world_test {
	using replication::ChangeDetection;
	using replication::Replica;

	ecs::ClassId ThingClass() {
		static const ecs::ClassId id =
			ecs::Classes::Register("AfterWorldTestThing", ecs::Classes::RegisterInstanceRoot(), {});
		return id;
	}

	void ReplicateInstances(replication::Authority &authority) {
		RegisterTypes();
		(void)ThingClass();
		authority.Replicate(core::Name("endtoend_test.Spot"));
		authority.Replicate(core::Name("ecs.Hierarchy"));
		authority.Replicate(core::Name("ecs.InstanceName"), ChangeDetection::Signature);
		authority.Replicate(core::Name("ecs.InstanceClass"), ChangeDetection::Signature);
	}

	// What a message says: its number, and what the server's world was then.
	struct Said {
		uint64_t Number = 0;
		bool After = false;
		ecs::Entity Thing;
		ecs::Entity Parent;
		float Value = 0.0f;
		bool Gone = false;

		std::vector<std::byte> Write() const {
			core::ByteWriter writer;
			writer.WriteUInt64(Number);
			writer.WriteBool(After);
			writer.WriteUInt64(Thing.Id);
			writer.WriteUInt64(Parent.Id);
			writer.WriteFloat(Value);
			writer.WriteBool(Gone);
			return {writer.Bytes().begin(), writer.Bytes().end()};
		}
		static Said Read(std::span<const std::byte> bytes) {
			core::ByteReader reader(bytes);
			Said said;
			said.Number = reader.ReadUInt64();
			said.After = reader.ReadBool();
			said.Thing.Id = reader.ReadUInt64();
			said.Parent.Id = reader.ReadUInt64();
			said.Value = reader.ReadFloat();
			said.Gone = reader.ReadBool();
			REQUIRE_FALSE(reader.Failed());
			return said;
		}
	};

	// What was heard too early, by what was missing.
	struct Early {
		size_t Missing = 0;
		size_t Classless = 0;
		size_t Orphan = 0;
		size_t Stale = 0;
		size_t Undead = 0;

		size_t Total() const {
			return Missing + Classless + Orphan + Stale + Undead;
		}
	};

	// One host and one client over a bad network, on a clock of its own.
	struct Room {
		double Now = 0.0;
		uint64_t Tick = 0;
		std::vector<std::unique_ptr<net::Transport>> Ends = net::MakeLoopbackTransport(2);
		std::unique_ptr<net::LossyTransport> ClientEnd;
		std::unique_ptr<replication::Listener> Server;
		std::unique_ptr<replication::Connector> Client;
		ecs::Store World{"server"};
		ecs::Store Copy{"client"};
		ecs::Entity Root;

		std::vector<Said> Heard;
		Early Stamped;
		Early Plain;

		explicit Room(std::string_view profile, uint32_t seed, net::WireMode wire = net::WireMode::Quic) {
			std::string error;
			const auto network = net::ParseProfileSpec(profile, {}, error);
			INFO(error);
			REQUIRE(network);
			net::LossSettings conditions = net::SettingsFor(*network, net::LinkEnd::Client, seed);
			conditions.Now = [this] { return Now; };
			ClientEnd = std::make_unique<net::LossyTransport>(std::move(Ends[1]), conditions);

			replication::ListenerSettings serving;
			serving.Wire = wire;
			serving.Quic.Connection.ScheduleSeed = 1;
			Server = std::make_unique<replication::Listener>(*Ends[0], serving);
			ReplicateInstances(Server->Authority());

			replication::ConnectorSettings joining;
			joining.Quic.Connection.ScheduleSeed = 2;
			joining.AttemptSeconds = 20.0;
			Client = std::make_unique<replication::Connector>(*ClientEnd, Ends[0]->Local(), Now, joining);
			Client->OnUserMessage([this](std::span<const std::byte> bytes) { Hear(Said::Read(bytes)); });

			World.Observe<Spot>();
			Copy.SetAdoptOnly(true);
			Copy.SetResource(world::Replica{});
			Root = World.CreateInstance(ThingClass(), "root");
		}

		ecs::Entity Make(ecs::Entity parent, float value) {
			const ecs::Entity made = World.CreateInstance(ThingClass(), "thing");
			REQUIRE(World.SetParent(made, parent));
			World.Set(made, Spot{value, 0.0f});
			return made;
		}

		// Compares what a message says with the client's world at this moment.
		void Hear(const Said &said) {
			Heard.push_back(said);
			Early &early = said.After ? Stamped : Plain;
			if (said.Gone) {
				early.Undead += Copy.Alive(said.Thing);
				return;
			}
			// The world may be ahead of a message, and never behind it.
			if (!World.Alive(said.Thing) && !Copy.Alive(said.Thing)) return;
			const Spot *spot = Copy.Alive(said.Thing) ? Copy.Get<Spot>(said.Thing) : nullptr;
			if (!Copy.Alive(said.Thing))
				early.Missing++;
			else if (!Copy.ClassOf(said.Thing).IsValid())
				early.Classless++;
			else if (Copy.ParentOf(said.Thing) == ecs::NULL_ENTITY || world::IsArriving(Copy, said.Thing))
				early.Orphan++;
			else if (spot == nullptr || spot->X < said.Value)
				early.Stale++;
		}

		// One tick. `say` runs between the publication and the next poll, where a
		// host sends its events.
		void Step(const std::function<void()> &say = {}) {
			Tick++;
			Now = static_cast<double>(Tick) / 60.0;
			Server->Poll(Now);
			Server->Publish(World, Tick, Now);
			if (say) say();
			Server->Advance(Now);
			World.ClearChanges();
			Client->Poll(Copy, Now);
			Client->Advance(Now);
		}

		// Drops what the server no longer shows this client, as a client does.
		void Forget() {
			for (const ecs::Entity entity : Client->Forgotten())
				Copy.Destroy(entity);
			Client->ClearForgotten();
		}

		replication::ClientId Peer() const {
			const auto links = Server->Links();
			REQUIRE(links.size() == 1);
			return links.front().Client;
		}

		bool Join() {
			for (int tick = 0; tick < 3600 && !Client->Joined(); tick++)
				Step();
			return Client->Joined();
		}
	};
}

using namespace after_world_test;

TEST_CASE("a message is never heard before the world it was sent after", "[replication][lab]") {
	const net::WireMode wire = GENERATE(net::WireMode::Quic, net::WireMode::Datagram);
	const std::string_view profile = GENERATE("mobile", "poor", "extreme", "dropouts");
	Early plain;
	uint64_t longest = 0;
	for (const uint32_t seed : {1u, 2u, 3u, 5u, 8u, 13u}) {
		INFO("wire " << static_cast<int>(wire) << ", " << profile << ", seed " << seed);
		Room room(profile, seed, wire);
		REQUIRE(room.Join());
		const replication::ClientId peer = room.Peer();

		uint64_t sent = 0;
		std::deque<Said> waiting;
		std::deque<ecs::Entity> things;
		std::vector<ecs::Entity> folders{room.Root};
		const auto say = [&](ecs::Entity thing, bool gone) {
			Said said;
			said.Number = sent++;
			said.After = true;
			said.Thing = thing;
			said.Gone = gone;
			if (!gone) {
				said.Parent = room.World.ParentOf(thing);
				said.Value = room.World.Get<Spot>(thing)->X;
			}
			waiting.push_back(said);
			said.After = false;
			(void)room.Server->SendTo(peer, said.Write(), room.Now);
		};
		for (int tick = 0; tick < 600; tick++) {
			std::vector<std::pair<ecs::Entity, bool>> news;
			// A folder in a folder, so an instance and its parent both arrive.
			if (tick % 15 == 0) {
				const ecs::Entity folder = room.Make(folders.back(), 1.0f);
				if (folders.size() < 4) folders.push_back(folder);
			}
			if (tick % 2 == 0) {
				things.push_back(room.Make(folders[static_cast<size_t>(tick) % folders.size()], 1.0f));
				news.emplace_back(things.back(), false);
			}
			for (const ecs::Entity thing : things)
				room.World.Set(thing, Spot{static_cast<float>(tick + 2), 0.0f});
			if (tick % 4 == 0) {
				const ecs::Entity moved = things[things.size() / 2];
				REQUIRE(room.World.SetParent(moved, folders[static_cast<size_t>(tick / 4) % folders.size()]));
				news.emplace_back(moved, false);
			}
			if (things.size() > 40) {
				news.emplace_back(things.front(), true);
				room.World.DestroyInstance(things.front());
				things.pop_front();
			}
			room.Step([&] {
				for (const auto &[thing, gone] : news)
					say(thing, gone);
				while (!waiting.empty() &&
					   room.Server->SendAfterWorld(peer, waiting.front().Write(), room.Now))
					waiting.pop_front();
			});
		}
		for (int tick = 0; tick < 1200; tick++)
			room.Step([&] {
				while (!waiting.empty() &&
					   room.Server->SendAfterWorld(peer, waiting.front().Write(), room.Now))
					waiting.pop_front();
			});

		const Early &early = room.Stamped;
		CAPTURE(early.Missing, early.Classless, early.Orphan, early.Stale, early.Undead);
		CHECK(early.Total() == 0);
		// Every one of them, once, and in the order they were sent.
		std::vector<uint64_t> numbers;
		for (const Said &said : room.Heard)
			if (said.After) numbers.push_back(said.Number);
		CHECK(numbers.size() == sent);
		CHECK(std::ranges::is_sorted(numbers));
		CHECK(std::ranges::adjacent_find(numbers) == numbers.end());
		CHECK(room.Client->Live());
		CHECK(room.Client->ReplicaStats().Held == 0);
		CHECK(room.Server->Authority().StatusOf(peer).HeldMessages == 0);
		longest = std::max(longest, room.Client->ReplicaStats().LongestHeld);
		plain.Missing += room.Plain.Missing;
		plain.Classless += room.Plain.Classless;
		plain.Orphan += room.Plain.Orphan;
		plain.Stale += room.Plain.Stale;
		plain.Undead += room.Plain.Undead;
	}
	// The same network, and the same messages without the rule.
	CAPTURE(plain.Missing, plain.Classless, plain.Orphan, plain.Stale, plain.Undead, longest);
	CHECK(plain.Total() > 0);
}

TEST_CASE("messages stay in order when the world has nothing new for a while", "[replication][lab]") {
	// The server stamps none while the client has all there is. A stamped one that was lost on
	// the way then arrives together with those, and is the first of them.
	const net::WireMode wire = GENERATE(net::WireMode::Quic, net::WireMode::Datagram);
	const std::string_view profile = GENERATE("mobile", "poor", "extreme");
	size_t unstamped = 0;
	size_t refused = 0;
	for (const uint32_t seed : {1u, 2u, 3u, 5u, 8u, 13u}) {
		INFO("wire " << static_cast<int>(wire) << ", " << profile << ", seed " << seed);
		Room room(profile, seed, wire);
		REQUIRE(room.Join());
		const replication::ClientId peer = room.Peer();
		const auto held = [&] { return room.Server->Authority().StatusOf(peer).HeldMessages; };
		const ecs::Entity thing = room.Make(room.Root, 1.0f);
		uint64_t made = 0;
		uint64_t sent = 0;
		// The datagram wire carries a few messages in a tick, so a full queue takes it a while.
		for (int tick = 0; tick < 1800 || (room.Heard.size() < made && tick < 40'000); tick++) {
			const bool news = tick < 1800 && tick % 40 == 0;
			if (news) (void)room.Make(room.Root, 1.0f);
			room.Step([&] {
				// Several in the tick of a change, once more than may wait at once, and
				// one in each tick in which the client has everything.
				if (news) made += tick == 600 ? 2 * replication::MAXIMUM_STAMPED_MESSAGES : 5;
				if (tick < 1800 && sent == made && held() == 0) made++;
				while (sent < made) {
					const size_t before = held();
					if (!room.Server->SendAfterWorld(
							peer, Said{sent, true, thing, room.Root, 1.0f, false}.Write(), room.Now
						)) {
						refused++;
						break;
					}
					sent++;
					unstamped += held() == before;
				}
			});
		}
		CHECK(sent == made);
		CHECK(room.Heard.size() == made);
		size_t late = 0;
		for (size_t at = 1; at < room.Heard.size(); at++)
			late += room.Heard[at].Number != room.Heard[at - 1].Number + 1;
		CHECK(late == 0);
		CHECK(room.Client->ReplicaStats().EverHeld > 0);
		CHECK(room.Client->Live());
	}
	CHECK(unstamped > 0);
	CHECK(refused > 0);
}

TEST_CASE("a message about something that left the client's view is heard", "[replication]") {
	const uint32_t seed = GENERATE(1u, 4u, 9u);
	INFO("seed " << seed);
	Room room("poor", seed);
	std::set<uint64_t> hidden;
	room.Server->Authority().SetInterest([&](replication::ClientId, ecs::Entity entity, const ecs::Store &) {
		return !hidden.contains(entity.Id);
	});
	REQUIRE(room.Join());
	const replication::ClientId peer = room.Peer();

	std::vector<Said> said;
	for (uint64_t number = 0; number < 40; number++) {
		const ecs::Entity thing = room.Make(room.Root, 1.0f);
		// Half of them leave in the tick after, before the client can have them.
		room.Step([&] {
			said.push_back({number, true, thing, room.Root, 1.0f, false});
			REQUIRE(room.Server->SendAfterWorld(peer, said.back().Write(), room.Now));
		});
		room.Forget();
		if (number % 2 == 0) hidden.insert(thing.Id);
	}
	for (int tick = 0; tick < 1200; tick++) {
		room.Step();
		room.Forget();
	}
	REQUIRE(room.Heard.size() == said.size());
	for (size_t at = 0; at < said.size(); at++) {
		CHECK(room.Heard[at].Number == at);
		CHECK(room.Copy.Alive(said[at].Thing) == !hidden.contains(said[at].Thing.Id));
	}
	CHECK(room.Client->Live());
}

TEST_CASE("a client that is sent the world again hears what went after the old one", "[replication]") {
	// The client's answers stop, so the server gives up on the difference and sends a
	// whole world, which holds everything the messages were waiting for.
	Room room("poor", 3);
	REQUIRE(room.Join());
	const replication::ClientId peer = room.Peer();
	for (uint64_t number = 0; number < 10; number++) {
		const ecs::Entity thing = room.Make(room.Root, 1.0f);
		room.Step([&] {
			REQUIRE(room.Server->SendAfterWorld(
				peer, Said{number, true, thing, room.Root, 1.0f, false}.Write(), room.Now
			));
		});
	}
	room.ClientEnd->Interrupt(4.0);
	size_t resnapshots = 0;
	for (int tick = 0; tick < 1800; tick++) {
		room.Step();
		resnapshots += room.Server->Authority().Stats().Resnapshots;
	}
	CHECK(resnapshots > 0);
	CHECK(room.Heard.size() == 10);
	CHECK(room.Stamped.Total() == 0);
	CHECK(room.Client->Live());
}

namespace {
	std::vector<std::byte> Encoded(const auto &message) {
		core::ByteWriter writer;
		replication::WriteMessage(writer, message);
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}
}

TEST_CASE("a server may not have a client hold messages without end", "[replication][hostile]") {
	ReplicateInstances(*std::make_unique<replication::Authority>());
	ecs::Store copy{"client"};
	Replica replica;

	SECTION("in number") {
		for (size_t held = 0; held < 2 * replication::MAXIMUM_STAMPED_MESSAGES; held++)
			REQUIRE(replica.Await({{std::byte{1}}, UINT64_MAX}));
		CHECK_FALSE(replica.Await({{std::byte{1}}, UINT64_MAX}));
		// One that asks for less waits behind the rest, and is refused with them.
		CHECK_FALSE(replica.Await({{std::byte{1}}, 1}));
		CHECK(replica.Stats().Held == 2 * replication::MAXIMUM_STAMPED_MESSAGES);
		CHECK(replica.TakeReady().empty());
	}
	SECTION("in bytes") {
		const std::vector<std::byte> large(64 * 1024);
		size_t held = 0;
		while (replica.Await({large, UINT64_MAX}))
			held++;
		CHECK(held * large.size() == 2 * replication::MAXIMUM_STAMPED_BYTES);
	}
	SECTION("in time, and going backwards does not get one past another") {
		REQUIRE(replica.Await({{std::byte{1}}, UINT64_MAX}));
		REQUIRE(replica.Await({{std::byte{2}}, 1}));
		replication::Authority authority;
		ReplicateInstances(authority);
		ecs::Store world{"server"};
		world.Set(world.Create(), Spot{1.0f, 0.0f});
		const replication::ClientId peer = authority.Admit();
		uint64_t tick = 0;
		const auto step = [&] {
			tick++;
			world.Each<Spot>([&](ecs::Entity, Spot &spot) { spot.X = static_cast<float>(tick); });
			authority.Publish(world, tick);
			for (const auto &message : authority.Outgoing(peer))
				(void)replica.Receive(copy, message);
			world.ClearChanges();
			(void)authority.Receive(peer, replica.Acknowledge());
		};
		while (!replica.Overdue() && tick < Replica::HELD_PUBLICATIONS + 100)
			step();
		CHECK(replica.Overdue());
		CHECK(tick >= Replica::HELD_PUBLICATIONS);
		// The world went on, and neither was let through.
		CHECK(replica.Settled() > 0);
		CHECK(replica.TakeReady().empty());
		CHECK(replica.TakeHeld().size() == 2);
		CHECK_FALSE(replica.Overdue());
	}
}

TEST_CASE("a client that is made to hold too much closes the connection", "[replication][hostile]") {
	// The far end is a session and not a listener, because a listener does not do this.
	RegisterTypes();
	auto ends = net::MakeLoopbackTransport(2);
	double now = 0.0;
	replication::QuicSessionSettings accepting;
	accepting.BytesPerTick = 1024 * 1024;
	REQUIRE(net::quic::DrawIdentitySeed(accepting.Connection.Tls.Seed));
	accepting.Connection.Tls.HasSeed = true;
	std::unique_ptr<replication::QuicSession> hostile;
	replication::Connector client(*ends[1], ends[0]->Local(), now);
	ecs::Store copy{"client"};
	size_t heard = 0;
	client.OnUserMessage([&](std::span<const std::byte>) { heard++; });
	std::vector<std::byte> datagram;
	const std::vector<std::byte> message = Encoded(replication::User{{std::byte{1}}, UINT64_MAX});
	size_t sent = 0;
	for (int tick = 0; tick < 2000 && (!client.Admitted() || client.Live()); tick++) {
		now += 1.0 / 60.0;
		client.Poll(copy, now);
		client.Advance(now);
		while (true) {
			const auto inbound = ends[0]->Receive(datagram);
			if (inbound.Status != net::TransportStatus::Ok) break;
			if (hostile == nullptr)
				hostile = replication::QuicSession::Accept(*ends[0], inbound.From, datagram, now, accepting);
			else
				(void)hostile->Receive(datagram, now);
		}
		if (hostile == nullptr) continue;
		for (int burst = 0; burst < 256 && hostile->Send(message, now); burst++)
			sent++;
		(void)hostile->Flush(now);
		hostile->Advance(now);
	}
	CAPTURE(sent);
	CHECK(client.Admitted());
	CHECK_FALSE(client.Live());
	CHECK(heard == 0);
	CHECK(client.ReplicaStats().Held == 0);
}

TEST_CASE("a server holds its messages back while a client is behind", "[replication]") {
	replication::Authority authority;
	ReplicateInstances(authority);
	ecs::Store world{"server"};
	ecs::Store copy{"client"};
	Replica replica;
	const replication::ClientId peer = authority.Admit();
	world.Set(world.Create(), Spot{1.0f, 0.0f});
	uint64_t tick = 0;
	const auto step = [&] {
		authority.Publish(world, ++tick);
		for (const auto &message : authority.Outgoing(peer))
			(void)replica.Receive(copy, message);
		world.ClearChanges();
		(void)authority.Receive(peer, replica.Acknowledge());
	};

	// A client without a world owes everything.
	authority.Publish(world, ++tick);
	const auto first = authority.MessageStamp(peer, 8);
	REQUIRE(first);
	CHECK(*first > 0);
	for (size_t sent = 0; sent < replication::MAXIMUM_STAMPED_MESSAGES; sent++) {
		const auto stamp = authority.MessageStamp(peer, 8);
		REQUIRE(stamp);
		authority.NoteMessage(peer, *stamp, 8);
	}
	CHECK_FALSE(authority.MessageStamp(peer, 8));
	CHECK(authority.StatusOf(peer).HeldMessages == replication::MAXIMUM_STAMPED_MESSAGES);

	// The world of the first publication was lost, and is sent again in time.
	for (int ticks = 0; ticks < 300; ticks++)
		step();
	REQUIRE(replica.Joined());
	// Nothing is owed and nothing waits, so a message costs no wait at all.
	CHECK(authority.StatusOf(peer).HeldMessages == 0);
	CHECK(authority.MessageStamp(peer, 8) == uint64_t{0});

	// One too large for the bytes that are left goes alone, or it would never go.
	CHECK(authority.MessageStamp(peer, replication::MAXIMUM_STAMPED_BYTES * 2) == uint64_t{0});
	world.Set(world.Create(), Spot{2.0f, 0.0f});
	authority.Publish(world, ++tick);
	const auto large = authority.MessageStamp(peer, replication::MAXIMUM_STAMPED_BYTES);
	REQUIRE(large);
	CHECK(*large > 0);
	authority.NoteMessage(peer, *large, replication::MAXIMUM_STAMPED_BYTES);
	CHECK_FALSE(authority.MessageStamp(peer, 1));

	// A client may not say it holds what was not published.
	CHECK_FALSE(authority.Receive(peer, Encoded(replication::Applied{tick, 0, tick, 0, UINT64_MAX})));
	CHECK(authority.StatusOf(peer).HeldMessages == 1);
	CHECK_FALSE(authority.MessageStamp({99, 1}, 1));
}
