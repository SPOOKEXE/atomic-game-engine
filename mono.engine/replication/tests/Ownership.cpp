// What a client is allowed to write, and what happens to the rest.
//
// **The trust boundary, so these are adversarial rather than illustrative.**
// Every case here is a client saying something it should not be able to say:
// state for an entity it does not own, a component the server never sends it,
// last tick's position arriving after this tick's, and - the one that motivated
// the whole shape of `WriteComponents` - a delta whose owned entity is second in
// a packed value stream, where a filter that skipped bytes instead of reading
// them would land the wrong client's position on it.
//
// The policy those enforce is `Authority::SetOwnership`'s: the engine decides
// *who*, the host decides *what*, and neither pretends to do the other's half.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Submission.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <span>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.replication.ownership")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::replication::ApplyStatus;
using engine::replication::Authority;
using engine::replication::BuildSubmission;
using engine::replication::ClientId;
using engine::replication::Delta;

namespace ownership_test {
	struct Spot {
		float X = 0.0f;
	};

	// Replicated by nobody here, which is the point: owning an entity does not
	// grant a name.
	struct Hidden {
		int Value = 0;
	};

	// Counts how often its reader runs.
	struct Counted {
		int Value = 0;
		static inline int Reads = 0;
	};

	void RegisterTypes() {
		static bool once = [] {
			engine::ecs::Components::Register<Spot>("ownership_test.Spot");
			engine::ecs::Components::Register<Hidden>("ownership_test.Hidden");
			engine::ecs::Components::Register<Counted>(
				"ownership_test.Counted",
				[](engine::core::ByteWriter &writer, const void *, size_t count) {
					for (size_t index = 0; index < count; index++)
						writer.WriteInt32(1);
				},
				[](engine::core::ByteReader &reader, void *, size_t count) {
					Counted::Reads += static_cast<int>(count);
					for (size_t index = 0; index < count; index++)
						(void)reader.ReadInt32();
				}
			);
			return true;
		}();
		(void)once;
	}

	// The bytes a client would put on the wire.
	template <class Message> std::vector<std::byte> Encode(const Message &message) {
		engine::core::ByteWriter writer;
		WriteMessage(writer, message);
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}

	// A server with one admitted client and a world to write into.
	struct Server {
		Server() : World("ownership_server") {
			RegisterTypes();
			Authority_.Replicate(Name("ownership_test.Spot"));
		}

		// Hands `entity` to the client, and nothing else.
		void Owns(Entity entity) {
			Authority_.SetOwnership([entity](ClientId, Entity subject, const Store &) {
				return subject == entity;
			});
		}

		bool Receive(const Delta &delta) {
			return Authority_.Receive(Handle, Encode(delta));
		}

		ApplyStatus Apply() {
			return Authority_.ApplySubmitted(Handle, World);
		}

		Store World;
		Authority Authority_;
		ClientId Handle = Authority_.Admit();
	};

	// A delta naming `entities` with one `Spot` each, values in order.
	Delta SpotsFor(std::span<const Entity> entities, std::span<const float> values, uint64_t tick) {
		Store scratch("ownership_client");
		for (size_t index = 0; index < entities.size(); index++) {
			scratch.CreateAt(entities[index]);
			scratch.Set<Spot>(entities[index], Spot{values[index]});
		}

		const std::array<Name, 1> components{Name("ownership_test.Spot")};
		return BuildSubmission(scratch, tick, entities, components);
	}
}

using namespace ownership_test;

TEST_CASE("an authority told nothing accepts nothing", "[replication][ownership]") {
	// **The default is refusal, and that is the decision.** Accepting until
	// somebody remembers to restrict it would make the insecure state the one a
	// host gets by forgetting - which is how most of the bugs this module's
	// AGENTS.md is about begin.
	Server server;

	const Entity mine = server.World.Create();
	server.World.Set<Spot>(mine, Spot{1.0f});

	const std::array<Entity, 1> entities{mine};
	const std::array<float, 1> values{99.0f};

	CHECK_FALSE(server.Receive(SpotsFor(entities, values, 1)));
	CHECK(server.Apply() == ApplyStatus::Ok);
	CHECK(server.World.Get<Spot>(mine)->X == 1.0f);
}

TEST_CASE("a client writes what it owns and nothing else", "[replication][ownership]") {
	Server server;

	const Entity mine = server.World.Create();
	const Entity theirs = server.World.Create();
	server.World.Set<Spot>(mine, Spot{1.0f});
	server.World.Set<Spot>(theirs, Spot{2.0f});
	server.Owns(mine);

	const std::array<Entity, 2> entities{mine, theirs};
	const std::array<float, 2> values{10.0f, 20.0f};

	REQUIRE(server.Receive(SpotsFor(entities, values, 1)));
	REQUIRE(server.Apply() == ApplyStatus::Ok);

	CHECK(server.World.Get<Spot>(mine)->X == 10.0f);
	CHECK(server.World.Get<Spot>(theirs)->X == 2.0f);

	// Counted rather than only dropped. A steady zero is a game where nobody is
	// trying; anything else is a client submitting state for something it was
	// not handed.
	CHECK(server.Authority_.Stats().Unowned == 1);
}

TEST_CASE("a refused value does not shift the ones after it", "[replication][ownership]") {
	// **The case the whole design is arranged around.** A component's values
	// are one packed stream in entity order, so a filter that dropped an entity
	// *before* the write - by stripping it from the entity list - would leave
	// its bytes in the stream and put them on the next entity along. Here the
	// owned entity is second, so that mistake lands the unowned client's value
	// on the owned row and every check above still passes.
	Server server;

	const Entity theirs = server.World.Create();
	const Entity mine = server.World.Create();
	server.World.Set<Spot>(theirs, Spot{2.0f});
	server.World.Set<Spot>(mine, Spot{1.0f});
	server.Owns(mine);

	const std::array<Entity, 2> entities{theirs, mine};
	const std::array<float, 2> values{700.0f, 42.0f};

	REQUIRE(server.Receive(SpotsFor(entities, values, 1)));
	REQUIRE(server.Apply() == ApplyStatus::Ok);

	// 42, which is its own value. 700 would be the shift.
	CHECK(server.World.Get<Spot>(mine)->X == 42.0f);
	CHECK(server.World.Get<Spot>(theirs)->X == 2.0f);
}

TEST_CASE("owning an entity does not grant a component", "[replication][ownership]") {
	// A component the authority does not replicate is one the client was never
	// sent and has no business setting - server-side AI state, a pending bus
	// request. Ownership answers *which entity*, not *which fields of it*.
	Server server;

	const Entity mine = server.World.Create();
	server.World.Set<Hidden>(mine, Hidden{7});
	server.Owns(mine);

	Store scratch("ownership_client");
	scratch.CreateAt(mine);
	scratch.Set<Hidden>(mine, Hidden{999});

	const std::array<Entity, 1> entities{mine};
	const std::array<Name, 1> components{Name("ownership_test.Hidden")};

	REQUIRE(server.Receive(BuildSubmission(scratch, 1, entities, components)));
	REQUIRE(server.Apply() == ApplyStatus::Ok);

	CHECK(server.World.Get<Hidden>(mine)->Value == 7);
	CHECK(server.Authority_.Stats().Unowned == 1);

	// Nor does being sent one, once the host has said which may come back.
	server.World.Set<Spot>(mine, Spot{1.0f});
	const std::array<float, 1> values{5.0f};
	server.Authority_.SetSubmittable({Name("ownership_test.Hidden")});
	REQUIRE(server.Receive(SpotsFor(entities, values, 2)));
	REQUIRE(server.Apply() == ApplyStatus::Ok);
	CHECK(server.World.Get<Spot>(mine)->X == 1.0f);
	CHECK(server.Authority_.Stats().Unowned == 2);
	server.Authority_.SetSubmittable({Name("ownership_test.Spot")});
	REQUIRE(server.Receive(SpotsFor(entities, values, 3)));
	REQUIRE(server.Apply() == ApplyStatus::Ok);
	CHECK(server.World.Get<Spot>(mine)->X == 5.0f);
}

TEST_CASE(
	"a server that applies nothing keeps a client's newest submissions", "[replication][ownership][hostile]"
) {
	Server server;
	const Entity mine = server.World.Create();
	const Entity theirs = server.World.Create();
	server.World.Set<Spot>(mine, Spot{1.0f});
	server.World.Set<Spot>(theirs, Spot{2.0f});
	server.Owns(mine);

	const std::array<Entity, 2> entities{mine, theirs};
	for (uint64_t tick = 1; tick <= 1000; tick++) {
		const std::array<float, 2> values{static_cast<float>(tick), 0.0f};
		REQUIRE(server.Receive(SpotsFor(entities, values, tick)));
	}
	REQUIRE(server.Apply() == ApplyStatus::Ok);
	CHECK(server.World.Get<Spot>(mine)->X == 1000.0f);
	CHECK(server.World.Get<Spot>(theirs)->X == 2.0f);
	// One refused row for each submission that was still there.
	CHECK(server.Authority_.Stats().Unowned == 128);
}

TEST_CASE("a component no client may write is refused unread", "[replication][ownership][hostile]") {
	// A reader takes bytes as they come, and what it costs is up to them. A client
	// chooses which one runs by naming its component, so only those it may write run.
	Server server;
	const Entity mine = server.World.Create();
	server.World.Set<Spot>(mine, Spot{1.0f});
	server.Owns(mine);

	Store scratch("ownership_client");
	scratch.CreateAt(mine);
	scratch.Set<Counted>(mine, Counted{});
	scratch.Set<Spot>(mine, Spot{5.0f});
	const std::array<Entity, 1> entities{mine};
	const std::array<Name, 2> components{Name("ownership_test.Counted"), Name("ownership_test.Spot")};

	Counted::Reads = 0;
	REQUIRE(server.Receive(BuildSubmission(scratch, 1, entities, components)));
	REQUIRE(server.Apply() == ApplyStatus::Ok);
	CHECK(Counted::Reads == 0);
	CHECK_FALSE(server.World.Has<Counted>(mine));
	CHECK(server.World.Get<Spot>(mine)->X == 5.0f);
	CHECK(server.Authority_.Stats().Unowned == 1);

	// Nor one that is sent to clients and may not come back.
	server.Authority_.Replicate(Name("ownership_test.Counted"));
	server.Authority_.SetSubmittable({Name("ownership_test.Spot")});
	REQUIRE(server.Receive(BuildSubmission(scratch, 2, entities, components)));
	REQUIRE(server.Apply() == ApplyStatus::Ok);
	CHECK(Counted::Reads == 0);
	CHECK(server.Authority_.Stats().Unowned == 2);
}

TEST_CASE("a client cannot add to the server's names", "[replication][ownership][hostile]") {
	// A name lives as long as the process, so each one a client makes up is kept.
	Server server;
	const Entity mine = server.World.Create();
	server.World.Set<Spot>(mine, Spot{1.0f});
	server.Owns(mine);

	// Written with a name of the same length and changed in the bytes, because
	// both ends of this test share one table.
	const auto forged = [](std::vector<std::byte> bytes, std::string_view from, std::string_view to) {
		const auto text = std::as_bytes(std::span(from));
		const auto at = std::ranges::search(bytes, text);
		REQUIRE_FALSE(at.empty());
		std::ranges::copy(std::as_bytes(std::span(to)), at.begin());
		return bytes;
	};
	constexpr std::string_view KNOWN = "ownership_test.Spot";
	constexpr std::string_view UNKNOWN = "ownership_test.Sp0t";

	const std::array<Entity, 1> entities{mine};
	const std::array<float, 1> values{5.0f};
	const std::vector<std::byte> delta = Encode(SpotsFor(entities, values, 1));
	engine::replication::GroupSignatures audit;
	audit.Components = {Name(KNOWN)};
	engine::replication::SchemaChunk schema;
	schema.Component = Name(KNOWN);
	schema.TotalBytes = 4;
	schema.Bytes = std::vector<std::byte>(4);

	const size_t names = Name::Count();
	const auto refused = [&](const std::vector<std::byte> &message) {
		CHECK_FALSE(server.Authority_.Receive(server.Handle, forged(message, KNOWN, UNKNOWN)));
		CHECK_FALSE(Name::Exists(UNKNOWN));
	};
	refused(delta);
	refused(Encode(audit));
	refused(Encode(schema));
	CHECK(server.Apply() == ApplyStatus::Ok);
	CHECK(server.World.Get<Spot>(mine)->X == 1.0f);
	CHECK(Name::Count() == names);

	// A name both ends have is read as before.
	REQUIRE(server.Authority_.Receive(server.Handle, delta));
	REQUIRE(server.Apply() == ApplyStatus::Ok);
	CHECK(server.World.Get<Spot>(mine)->X == 5.0f);
}

TEST_CASE("a client removes nothing from what it owns", "[replication][ownership][hostile]") {
	// Owning a body is saying where it is, and a body with no place is not that.
	Server server;
	const Entity mine = server.World.Create();
	server.World.Set<Spot>(mine, Spot{1.0f});
	server.Owns(mine);

	const std::array<Entity, 1> entities{mine};
	const std::array<float, 1> values{5.0f};
	Delta delta = SpotsFor(entities, values, 1);
	delta.Components.front().Removed = {mine};
	REQUIRE(server.Receive(delta));
	REQUIRE(server.Apply() == ApplyStatus::Ok);
	REQUIRE(server.World.Has<Spot>(mine));
	CHECK(server.World.Get<Spot>(mine)->X == 5.0f);
	CHECK(server.Authority_.Stats().Unowned == 1);

	delta.Tick = 2;
	delta.Components.front().Entities.clear();
	delta.Components.front().Values.clear();
	REQUIRE(server.Receive(delta));
	REQUIRE(server.Apply() == ApplyStatus::Ok);
	CHECK(server.World.Has<Spot>(mine));
	CHECK(server.Authority_.Stats().Unowned == 2);
}

TEST_CASE("a submission older than the last one is refused", "[replication][ownership]") {
	// Not merged, because a submission is the client's whole answer for what it
	// owns: last tick's position arriving after this tick's would drag the
	// entity backwards on every machine watching it.
	Server server;

	const Entity mine = server.World.Create();
	server.World.Set<Spot>(mine, Spot{0.0f});
	server.Owns(mine);

	const std::array<Entity, 1> entities{mine};
	const std::array<float, 1> late{5.0f};
	const std::array<float, 1> later{9.0f};

	REQUIRE(server.Receive(SpotsFor(entities, later, 10)));
	CHECK_FALSE(server.Receive(SpotsFor(entities, late, 9)));

	// And equal is refused too: a duplicate says nothing new, and a second
	// answer for one tick is a client contradicting itself.
	CHECK_FALSE(server.Receive(SpotsFor(entities, late, 10)));

	REQUIRE(server.Apply() == ApplyStatus::Ok);
	CHECK(server.World.Get<Spot>(mine)->X == 9.0f);
}

TEST_CASE("a submission with nothing in it is refused", "[replication][ownership]") {
	Server server;
	server.Owns(server.World.Create());

	Delta empty;
	empty.Tick = 1;
	empty.Final = true;

	CHECK_FALSE(server.Receive(empty));
}

TEST_CASE("a client cannot tell the server what exists", "[replication][ownership]") {
	// **The asymmetry that makes this safe to have at all.** A delta is a client
	// saying where the thing it owns is; a snapshot or a structure message is a
	// client saying what the world contains, which is the one thing an authority
	// may never be told. Opening the delta path did not open those.
	Server server;
	server.Owns(server.World.Create());

	engine::replication::Structure structure;
	structure.Tick = 1;
	structure.Created.push_back(Entity{99});

	engine::core::ByteWriter writer;
	WriteMessage(writer, structure);
	const std::vector<std::byte> message(writer.Bytes().begin(), writer.Bytes().end());

	CHECK_FALSE(server.Authority_.Receive(server.Handle, message));
}

TEST_CASE(
	"resource delta filters consume values without changing entity permissions", "[replication][ownership]"
) {
	RegisterTypes();
	Store receiver("receiver");
	const Entity owner = receiver.Create();
	receiver.Set<Spot>(owner, Spot{1});
	receiver.SetResource(Spot{99});
	engine::core::ByteWriter bytes;
	const auto &descriptor = engine::ecs::Components::Describe(engine::ecs::Components::Of<Spot>());
	for (const Spot value : {Spot{22}, Spot{33}})
		descriptor.Write(bytes, &value, 1);
	engine::replication::ComponentDelta component;
	component.Component = Name("ownership_test.Spot");
	component.Entities = {engine::ecs::NULL_ENTITY, owner};
	component.Values.assign(bytes.Bytes().begin(), bytes.Bytes().end());
	Delta delta;
	delta.Components.push_back(component);
	size_t calls = 0;
	const auto refuseResource = [&](Name name) {
		++calls;
		CHECK(name == component.Component);
		return false;
	};
	Delta malformed = delta;
	malformed.Components[0].Values.resize(sizeof(float) - 1);
	CHECK(
		engine::replication::WriteComponents(receiver, malformed, {}, refuseResource).Status ==
		ApplyStatus::Malformed
	);
	CHECK(calls == 0);
	CHECK(receiver.Resource<Spot>()->X == 99);
	const auto filtered = engine::replication::WriteComponents(receiver, delta, {}, refuseResource);
	CHECK(filtered.Status == ApplyStatus::Ok);
	CHECK(filtered.Refused == 1);
	CHECK(calls == 1);
	CHECK(receiver.Resource<Spot>()->X == 99);
	CHECK(receiver.Get<Spot>(owner)->X == 33);
	const auto deny = [&](Name, Entity) { return false; };
	const auto denied = engine::replication::WriteComponents(receiver, delta, deny, refuseResource);
	CHECK(denied.Status == ApplyStatus::Ok);
	CHECK(denied.Refused == 2);
	CHECK(calls == 1);
	CHECK(receiver.Get<Spot>(owner)->X == 33);
	const auto allowed = engine::replication::WriteComponents(receiver, delta);
	CHECK(allowed.Status == ApplyStatus::Ok);
	CHECK(receiver.Resource<Spot>()->X == 22);
}

TEST_CASE("component tombstones obey entity and resource permissions", "[replication][ownership]") {
	RegisterTypes();
	Store receiver("receiver");
	const Entity entity = receiver.Create();
	receiver.Set(entity, Spot{1});
	receiver.SetResource(Spot{9});
	Delta delta;
	engine::replication::ComponentDelta component;
	component.Component = Name("ownership_test.Spot");
	component.Removed = {entity, engine::ecs::NULL_ENTITY};
	delta.Components.push_back(component);
	const auto denyEntity = [](Name, Entity) { return false; };
	const auto denied = engine::replication::WriteComponents(receiver, delta, denyEntity);
	CHECK(denied.Refused == 2);
	REQUIRE(receiver.Get<Spot>(entity));
	REQUIRE(receiver.Resource<Spot>());
	const auto denyResource = [](Name) { return false; };
	const auto filtered = engine::replication::WriteComponents(receiver, delta, {}, denyResource);
	CHECK(filtered.Refused == 1);
	CHECK(receiver.Get<Spot>(entity) == nullptr);
	REQUIRE(receiver.Resource<Spot>());
	const auto removed = engine::replication::WriteComponents(receiver, delta);
	CHECK(removed.Status == ApplyStatus::Ok);
	CHECK(receiver.Resource<Spot>() == nullptr);
	CHECK(receiver.Alive(entity));
}
