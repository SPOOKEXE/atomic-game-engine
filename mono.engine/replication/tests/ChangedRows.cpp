// What a publish builds, ranks and asks the host about, against how much moved.
//
// The cost of a steady publish is the rows it touches, so these cases count
// rows through `Authority::Statistics` instead of timing anything: a settled
// world offers none, a change is offered until the client is known to have it,
// and only a tick that cannot fit puts rows in order.

#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <vector>

TEST_SUITE_ID("engine.replication.changedrows")
// The delta path these rows travel.
TEST_DEPENDS("engine.replication.stream")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::replication::Authority;
using engine::replication::AuthoritySettings;
using engine::replication::ClientId;
using engine::replication::Replica;

namespace changed_rows_test {
	struct Level {
		float Value = 0.0f;
	};

	// Eight floats, signed rather than observed, so a change is only what the
	// signature says it is.
	struct Eight {
		std::array<float, 8> Values{};
	};

	constexpr size_t WORLD = 600;

	// How many publishes pass before the server hears about one.
	constexpr size_t ACK_DELAY = 3;

	// One server, one client and acknowledgements that arrive late, which is
	// every link there is.
	struct Link {
		explicit Link(size_t bytesPerTick) : Server("changed_rows_server"), Client("changed_rows_client") {
			static const bool registered = [] {
				engine::ecs::Components::Register<Level>("changed_rows_test.Level");
				return true;
			}();
			(void)registered;

			AuthoritySettings settings;
			settings.BytesPerTick = bytesPerTick;
			settings.Audit.Enabled = false;
			Source = Authority(settings);
			Source.Replicate(Name("changed_rows_test.Level"));
			Server.Observe<Level>();
			Handle = Source.Admit();
			for (size_t index = 0; index < WORLD; index++) {
				Made.push_back(Server.Create());
				Server.Set<Level>(Made.back(), Level{});
			}
		}

		// Publishes one tick and returns what it did. A `refuse`d tick never
		// reaches the link.
		const Authority::Statistics &Tick(bool refuse = false) {
			Source.Publish(Server, ++Now);
			Server.ClearChanges();
			const std::span<const std::vector<std::byte>> sent = Source.Outgoing(Handle);
			for (size_t index = 0; index < sent.size(); index++) {
				if (refuse)
					Source.Unsent(Handle, index);
				else
					Receiver.Receive(Client, sent[index]);
			}
			Late.push_back(Receiver.Acknowledge());
			if (Late.size() > ACK_DELAY) {
				if (!Late.front().empty()) Source.Receive(Handle, Late.front());
				Late.pop_front();
			}
			Resnapshots += Source.Stats().Resnapshots;
			return Source.Stats();
		}

		void Settle() {
			for (int tick = 0; tick < 200; tick++)
				Tick();
		}

		void Change(size_t first, size_t count, float value) {
			for (size_t index = first; index < first + count; index++)
				Server.Set<Level>(Made[index], Level{value});
		}

		size_t Holding(float value) const {
			size_t held = 0;
			for (const Entity entity : Made) {
				const Level *level = Client.Get<Level>(entity);
				held += level != nullptr && level->Value == value ? 1 : 0;
			}
			return held;
		}

		Store Server;
		Store Client;
		Authority Source;
		Replica Receiver;
		ClientId Handle;
		std::vector<Entity> Made;
		std::deque<std::vector<std::byte>> Late;
		uint64_t Now = 0;
		size_t Resnapshots = 0;
	};
}

using namespace changed_rows_test;

TEST_CASE("a publish works on the rows that moved and no others", "[replication][priority]") {
	Link link(4096);
	size_t scored = 0;
	link.Source.SetPriority([&scored](ClientId, Entity entity) {
		scored++;
		return static_cast<float>(entity.Id % 64) / 64.0f;
	});
	link.Source.SetPriorityRefinement([](ClientId, Entity, float hint) { return hint; });
	link.Settle();

	// Settled, so a world of hundreds costs the order nothing.
	for (int tick = 0; tick < 5; tick++) {
		const Authority::Statistics &quiet = link.Tick();
		CHECK(quiet.Visible == WORLD);
		CHECK(quiet.Offered == 0);
		CHECK(quiet.Ranked == 0);
		CHECK(quiet.Refined == 0);
	}

	// A few rows that fit are built, sent unranked, and offered again only
	// until the publication that first carried them is acknowledged.
	scored = 0;
	link.Change(40, 10, 1.0f);
	for (size_t tick = 0; tick <= ACK_DELAY; tick++) {
		const Authority::Statistics &few = link.Tick();
		CHECK(few.Offered == 10);
		CHECK(few.Ranked == 0);
		CHECK(few.Deferred == 0);
	}
	CHECK(link.Holding(1.0f) == 10);
	CHECK(link.Tick().Offered == 0);
	CHECK(scored == 0);

	// The change ended a spell longer than `ResnapshotAfterTicks`, which is not
	// a client that has been behind for that long.
	CHECK(link.Resnapshots == 0);

	// Every row at once does not fit. Each is ranked, the cheap score is asked
	// once for each, and the second hook only about the rows drawn.
	link.Change(0, WORLD, 2.0f);
	const Authority::Statistics full = link.Tick();
	CHECK(full.Offered == WORLD);
	CHECK(full.Ranked == WORLD);
	CHECK(full.Deferred > 0);
	CHECK(full.Refined > 0);
	CHECK(full.Refined < WORLD);
	CHECK(full.Refined >= WORLD - full.Deferred);
	CHECK(scored == WORLD);

	link.Settle();
	CHECK(link.Holding(2.0f) == WORLD);
	CHECK(link.Tick().Offered == 0);
}

TEST_CASE("a row is settled by any publication that carried its value", "[replication][recovery]") {
	Link link(8192);
	link.Settle();

	// The second send is refused. The first still carried the value, so its
	// acknowledgement settles the row.
	link.Change(0, 1, 1.0f);
	CHECK(link.Tick().Offered == 1);
	CHECK(link.Tick(true).Offered == 1);
	for (size_t tick = 2; tick <= ACK_DELAY; tick++)
		CHECK(link.Tick().Offered == 1);
	CHECK(link.Tick().Offered == 0);
	CHECK(link.Holding(1.0f) == 1);

	// A send refused outright carried nothing.
	link.Change(0, 1, 2.0f);
	link.Tick(true);
	CHECK(link.Holding(2.0f) == 0);
	CHECK(link.Tick().Offered == 1);
	CHECK(link.Holding(2.0f) == 1);

	// A newer value is not covered by an acknowledgement of the older one.
	link.Settle();
	link.Change(0, 1, 3.0f);
	link.Tick();
	link.Change(0, 1, 4.0f);
	for (size_t tick = 0; tick <= ACK_DELAY; tick++)
		CHECK(link.Tick().Offered == 1);
	CHECK(link.Tick().Offered == 0);
	CHECK(link.Holding(4.0f) == 1);
}

TEST_CASE("fields that flip the same bits together still cross", "[replication][signature]") {
	engine::ecs::Components::Register<Eight>("changed_rows_test.Eight");
	Store server("signed_rows_server");
	Store client("signed_rows_client");
	AuthoritySettings settings;
	settings.Audit.Enabled = false;
	Authority source(settings);
	source.Replicate(Name("changed_rows_test.Eight"), engine::replication::ChangeDetection::Signature);
	const ClientId handle = source.Admit();
	Replica receiver;
	uint64_t now = 0;

	const auto tick = [&] {
		source.Publish(server, ++now);
		server.ClearChanges();
		for (const std::vector<std::byte> &message : source.Outgoing(handle))
			receiver.Receive(client, message);
		if (const auto heard = receiver.Acknowledge(); !heard.empty()) source.Receive(handle, heard);
	};

	// Every value differs by row, so no one row's other fields decide the case.
	constexpr size_t ROWS = 64;
	const auto resting = [](size_t row) {
		Eight value;
		for (size_t field = 0; field < value.Values.size(); field++)
			value.Values[field] = 0.37f * static_cast<float>(row + 1) + 1.3f * static_cast<float>(field);
		return value;
	};
	std::vector<Entity> made;
	for (size_t row = 0; row < ROWS; row++) {
		made.push_back(server.Create());
		server.Set<Eight>(made.back(), resting(row));
	}

	// Every set of fields that could change in one tick: negated, as a velocity
	// turning round is, and from 0 to 2, one exponent bit, as
	// `Humanoid::HipHeight` and `StoodHipHeight` go together.
	for (uint32_t fields = 1; fields < 256; fields++) {
		for (const bool negated : {true, false}) {
			for (const bool after : {false, true}) {
				for (size_t row = 0; row < ROWS; row++) {
					Eight value = resting(row);
					for (size_t field = 0; field < value.Values.size(); field++) {
						if ((fields >> field & 1) == 0) continue;
						if (negated)
							value.Values[field] *= after ? -1.0f : 1.0f;
						else
							value.Values[field] = after ? 2.0f : 0.0f;
					}
					server.Set<Eight>(made[row], value);
				}
				for (int step = 0; step < 3; step++)
					tick();
			}
			size_t held = 0;
			for (const Entity entity : made) {
				const Eight *value = client.Get<Eight>(entity);
				held += value != nullptr && value->Values == server.Get<Eight>(entity)->Values ? 1 : 0;
			}
			INFO("fields " << fields << (negated ? " negated" : " from 0 to 2"));
			CHECK(held == ROWS);
		}
	}
}

TEST_CASE("signed rows cross while others come and go and after they rest", "[replication][signature]") {
	engine::ecs::Components::Register<Eight>("changed_rows_test.Eight");
	Store server("restless_rows_server");
	Store client("restless_rows_client");
	AuthoritySettings settings;
	settings.Audit.Enabled = false;
	Authority source(settings);
	source.Replicate(Name("changed_rows_test.Eight"), engine::replication::ChangeDetection::Signature);
	const ClientId handle = source.Admit();
	Replica receiver;
	uint64_t now = 0;

	std::vector<Entity> made;
	const auto make = [&] {
		made.push_back(server.Create());
		server.Set<Eight>(made.back(), Eight{});
	};
	for (size_t row = 0; row < 100; row++)
		make();

	// What an authority keeps of the rows depends on how long they stood, so each
	// stretch is longer than it waits: rows that come and go, rest, and one change at rest.
	for (const bool churns : {true, false, true, false}) {
		for (int step = 0; step < 150; step++) {
			if (churns) {
				server.Destroy(made.front());
				made.erase(made.begin());
				make();
			}
			Eight value;
			value.Values[step % 8] = static_cast<float>(now + 1);
			const Entity written = made[static_cast<size_t>(step * 7 % 90)];
			server.Set<Eight>(written, value);

			source.Publish(server, ++now);
			server.ClearChanges();
			for (const std::vector<std::byte> &message : source.Outgoing(handle))
				receiver.Receive(client, message);
			if (const auto heard = receiver.Acknowledge(); !heard.empty()) source.Receive(handle, heard);
			// The join takes a few publications.
			if (now < 10) continue;
			size_t held = 0;
			for (const Entity entity : made) {
				const Eight *const there = client.Get<Eight>(entity);
				held += there != nullptr && there->Values == server.Get<Eight>(entity)->Values ? 1 : 0;
			}
			INFO("publication " << now);
			CHECK(held == made.size());
		}
	}
}
