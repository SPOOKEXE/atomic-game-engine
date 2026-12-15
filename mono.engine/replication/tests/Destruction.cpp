// A broken wall on every client: one that watched it break, and one that came
// later and gets the opening in its first snapshot.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>

TEST_SUITE_ID("engine.replication.destruction")
TEST_DEPENDS("engine.replication.stream")
TEST_DEPENDS("engine.scene.breakgroup")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::replication::Authority;
using engine::replication::Replica;

namespace destruction_replication_test {
	// The immutable host policy may first be consumed by another suite.
	[[maybe_unused]] const bool SceneRegistered = [] {
		engine::scene::RegisterSceneClasses();
		return true;
	}();

	struct Client {
		Store World{"destruction.client"};
		Replica Replica_;
		engine::replication::ClientId Handle;
	};

	struct Host {
		Store World{"destruction.server"};
		Authority Authority_;
		std::vector<Client *> Clients;
		uint64_t Now = 0;

		Host() {
			for (const auto &component : engine::replication::DefaultReplicatedComponents())
				Authority_.Replicate(Name(component.Name), component.Detection, component.Resource);
		}

		void Join(Client &client) {
			client.Handle = Authority_.Admit();
			Clients.push_back(&client);
			Settle();
			REQUIRE(client.Replica_.Joined());
		}

		void Settle() {
			for (int attempt = 0; attempt < 48; attempt++) {
				Authority_.Publish(World, ++Now);
				for (Client *client : Clients) {
					for (const auto &message : Authority_.Outgoing(client->Handle))
						client->Replica_.Receive(client->World, message);
					const auto answer = client->Replica_.Acknowledge();
					if (!answer.empty()) Authority_.Receive(client->Handle, answer);
				}
				World.ClearChanges();
			}
		}
	};
}

using namespace destruction_replication_test;

TEST_CASE(
	"a client that joins late sees the opening a client before it saw made", "[replication][destruction]"
) {
	Host host;
	Store &server = host.World;
	const auto box = [&](engine::core::Vector3 at, engine::core::Vector3 size) {
		engine::scene::PartDesc description;
		description.Frame = engine::core::CFrame{at};
		description.Size = size;
		description.Simulated = false;
		return engine::scene::MakePart(server, description);
	};
	const Entity floor = box({0, -0.5f, 0}, {40, 1, 40});
	const Entity group = server.CreateInstance(engine::ecs::Classes::Find(Name("BreakGroup")), "Wall");
	server.GetMutable<engine::scene::BreakGroup>(group)->MaximumDebris = 2;
	REQUIRE(engine::scene::BakePieces(server, group, box({0, 2, 0}, {4, 4, 0.5f}), {4, 4, 1}, floor) == 16);

	std::vector<Entity> pieces, links;
	server.EachDescendant(group, [&](Entity instance) {
		(server.Has<engine::scene::WeldConstraint>(instance) ? links : pieces).push_back(instance);
	});
	REQUIRE(pieces.size() == 16);

	// What one world says of every piece and every link.
	const auto describe = [&](Store &world) {
		std::vector<int> said;
		for (const Entity piece : pieces)
			said.push_back(!world.Alive(piece) ? 0 : world.Has<engine::scene::Simulated>(piece) ? 2 : 1);
		for (const Entity link : links) {
			const auto *weld = world.Alive(link) ? world.Get<engine::scene::WeldConstraint>(link) : nullptr;
			said.push_back(weld == nullptr ? 0 : weld->Enabled ? 2 : 1);
		}
		return said;
	};

	Client early;
	host.Join(early);
	CHECK(describe(early.World) == describe(server));

	// A whole column: two pieces fall and the other two go, past the group's two.
	const std::vector<Entity> column{pieces[1], pieces[5], pieces[9], pieces[13]};
	const auto broken = engine::scene::BreakPieces(server, group, column);
	CHECK(broken.Released == 2);
	CHECK(broken.Removed == 2);
	host.Settle();
	Client late;
	host.Join(late);

	const std::vector<int> said = describe(server);
	CHECK(std::count(said.begin(), said.begin() + 16, 0) == 2);
	CHECK(std::count(said.begin(), said.begin() + 16, 2) == 2);
	CHECK(describe(early.World) == said);
	CHECK(describe(late.World) == said);
	for (Client *client : {&early, &late}) {
		CHECK(client->World.Get<engine::scene::BreakGroup>(group) != nullptr);
		// Whose time is up is the host's business.
		CHECK(client->World.CountMatching<const engine::scene::DestructionState>() == 0);
	}
}
