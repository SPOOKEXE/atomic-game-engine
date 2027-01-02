// Ropes and hair on a client. A strand's row is larger than a delta message, so a
// change to it crosses staged, and nothing in the default set may be too large for both.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <string>

TEST_SUITE_ID("engine.replication.strands")
TEST_DEPENDS("engine.replication.stream")

using engine::core::Name;
using engine::core::Vector3;

TEST_CASE("a strand changed after a client joined crosses", "[replication][cloth]") {
	engine::scene::RegisterSceneClasses();
	engine::ecs::Store server("strands.server"), client("strands.client");
	engine::replication::Authority authority;
	engine::replication::Replica replica;
	for (const auto &component : engine::replication::DefaultReplicatedComponents())
		authority.Replicate(Name(component.Name), component.Detection, component.Resource);
	const auto handle = authority.Admit();
	const auto run = [&](int ticks) {
		for (int tick = 0; tick < ticks; tick++) {
			server.AdvanceTick(1.0f / 60.0f);
			client.AdvanceTick(1.0f / 60.0f);
			authority.Publish(server, server.Time().Tick);
			for (const auto &message : authority.Outgoing(handle))
				replica.Receive(client, message);
			if (replica.Joined()) client.SetAdoptOnly(true);
			if (const auto answer = replica.Acknowledge(); !answer.empty()) authority.Receive(handle, answer);
			server.ClearChanges();
		}
	};

	const engine::ecs::Entity rope =
		server.CreateInstance(engine::ecs::Classes::Find(Name("ClothStrand")), "Rope");
	REQUIRE(engine::scene::SetStrandPoints(server, rope, std::array{Vector3{0, 0, 0}, Vector3{0, -1, 0}}));
	run(60);
	REQUIRE(replica.Joined());
	REQUIRE(engine::scene::StrandPointsOf(client, rope).size() == 2);

	std::array<Vector3, engine::scene::STRAND_CAPACITY> points;
	for (size_t index = 0; index < points.size(); index++)
		points[index] = {0, -float(index), 0.5f};
	REQUIRE(engine::scene::SetStrandPoints(server, rope, points));
	const float radius = 0.4f;
	REQUIRE(server.SetProperty(rope, Name("Radius"), &radius, sizeof(radius)));
	run(60);
	const auto arrived = engine::scene::StrandPointsOf(client, rope);
	REQUIRE(arrived.size() == points.size());
	CHECK(arrived.back() == points.back());
	CHECK(client.Get<engine::scene::ClothStrand>(rope)->Radius == radius);
}

TEST_CASE("every default component fits a delta message or can be staged", "[replication][defaults]") {
	engine::scene::RegisterSceneClasses();
	// What a message and one entry take beside the value; see `Authority::Publish`.
	constexpr size_t OVERHEAD = 200;
	const size_t message = engine::replication::AuthoritySettings{}.ChunkBytes;
	for (const auto &component : engine::replication::DefaultReplicatedComponents()) {
		if (component.Resource) continue;
		INFO(component.Name);
		const auto id = engine::ecs::Components::Find(Name(component.Name));
		REQUIRE(id.IsValid());
		const auto &type = engine::ecs::Components::Describe(id);
		const size_t bytes = type.Wire.Present() ? type.Wire.Size : type.Size;
		CHECK((OVERHEAD + bytes <= message || type.MaximumSerialisedBytes > 0));
	}
}
