// A shared Material on a client: what a part wears arrives as a reference, and
// the rows the server sends whole afterwards do not take the look away.

#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/replication/Authority.hpp>
#include <engine/replication/Defaults.hpp>
#include <engine/replication/Replica.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.replication.materials")
TEST_DEPENDS("engine.replication.stream")
TEST_DEPENDS("engine.scene.materials")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::MaterialBinding;
using engine::scene::MaterialRef;
using engine::scene::SurfaceAppearance;

namespace material_replication_test {
	// The immutable host policy may first be consumed by another suite.
	[[maybe_unused]] const bool SceneRegistered = [] {
		engine::scene::RegisterSceneClasses();
		return true;
	}();

	struct Pair {
		Store Server{"materials.server"};
		Store Client{"materials.client"};
		engine::replication::Authority Authority;
		engine::replication::Replica Replica;
		engine::replication::ClientId Handle;
		uint64_t Now = 0;

		// Whether the server resolves before each publish, as an export may.
		bool ServerResolves = false;

		Pair() {
			for (const auto &component : engine::replication::DefaultReplicatedComponents())
				Authority.Replicate(Name(component.Name), component.Detection, component.Resource);
			Handle = Authority.Admit();
		}

		// Ticks with a client that resolves every frame, as a drawing one does.
		void Settle() {
			for (int tick = 0; tick < 48; tick++) {
				if (ServerResolves) engine::scene::ResolveMaterials(Server);
				Authority.Publish(Server, ++Now);
				for (const auto &message : Authority.Outgoing(Handle))
					Replica.Receive(Client, message);
				const auto answer = Replica.Acknowledge();
				if (!answer.empty()) Authority.Receive(Handle, answer);
				Server.ClearChanges();
				if (Replica.Joined()) engine::scene::SyncMaterials(Client);
			}
			REQUIRE(Replica.Joined());
		}

		const SurfaceAppearance &Drawn(Entity part) {
			const auto *row = Client.Get<SurfaceAppearance>(part);
			REQUIRE(row != nullptr);
			return *row;
		}
	};
}

TEST_CASE("a client draws the material its server pointed a part at", "[replication][materials]") {
	material_replication_test::Pair link;
	Store &server = link.Server;
	const Entity part = server.CreateInstance(engine::scene::PartClass(), "Wall");
	link.Settle();

	// Both arrive in deltas, after the join.
	const Entity brick = server.CreateInstance(engine::scene::MaterialClass(), "Brick");
	server.GetMutable<MaterialRef>(brick)->ColourMap = Name("brick");
	server.GetMutable<MaterialRef>(brick)->Thickness = 4.0f;
	server.Set(part, MaterialBinding{brick});
	link.Settle();
	CHECK(link.Drawn(part).ColourMap == Name("brick"));
	CHECK(link.Drawn(part).Thickness == 4.0f);
	CHECK_FALSE(server.Get<SurfaceAppearance>(part)->ColourMap.IsValid());

	// The server's row names no map, and it is sent whole.
	server.GetMutable<SurfaceAppearance>(part)->EmissiveStrength = 2.0f;
	link.Settle();
	CHECK(link.Drawn(part).EmissiveStrength == 2.0f);
	CHECK(link.Drawn(part).ColourMap == Name("brick"));

	server.GetMutable<MaterialRef>(brick)->ColourMap = Name("brick.wet");
	link.Settle();
	CHECK(link.Drawn(part).ColourMap == Name("brick.wet"));

	const Entity tile = server.CreateInstance(engine::scene::MaterialClass(), "Tile");
	server.GetMutable<MaterialRef>(tile)->ColourMap = Name("tile");
	server.Set(part, MaterialBinding{tile});
	link.Settle();
	CHECK(link.Drawn(part).ColourMap == Name("tile"));

	server.DestroyInstance(tile);
	link.Settle();
	CHECK_FALSE(link.Drawn(part).ColourMap.IsValid());

	server.Set(part, MaterialBinding{brick});
	link.Settle();
	REQUIRE(link.Drawn(part).ColourMap == Name("brick.wet"));
	server.Remove<MaterialBinding>(part);
	link.Settle();
	CHECK_FALSE(link.Client.Has<MaterialBinding>(part));
	CHECK_FALSE(link.Drawn(part).ColourMap.IsValid());
}

TEST_CASE("what a server resolved neither reaches nor lingers on a client", "[replication][materials]") {
	material_replication_test::Pair link;
	Store &server = link.Server;
	const Entity brick = server.CreateInstance(engine::scene::MaterialClass(), "Brick");
	server.GetMutable<MaterialRef>(brick)->ColourMap = Name("brick");
	const Entity part = server.CreateInstance(engine::scene::PartClass(), "Wall");
	server.Set(part, MaterialBinding{brick});
	engine::scene::ResolveMaterials(server);
	REQUIRE(server.Get<SurfaceAppearance>(part)->ColourMap == Name("brick"));

	// Unbound after the resolve, so the server's row is stale, then joined late.
	server.Remove<MaterialBinding>(part);
	link.Settle();
	CHECK_FALSE(link.Drawn(part).ColourMap.IsValid());

	// Neither does a stale row travel with a later write to the same part.
	server.GetMutable<SurfaceAppearance>(part)->EmissiveStrength = 2.0f;
	link.Settle();
	CHECK(link.Drawn(part).EmissiveStrength == 2.0f);
	CHECK_FALSE(link.Drawn(part).ColourMap.IsValid());

	link.ServerResolves = true;
	server.Set(part, MaterialBinding{brick});
	link.Settle();
	CHECK(link.Drawn(part).ColourMap == Name("brick"));
	server.GetMutable<SurfaceAppearance>(part)->EmissiveStrength = 3.0f;
	link.Settle();
	CHECK(link.Drawn(part).EmissiveStrength == 3.0f);
	CHECK(link.Drawn(part).ColourMap == Name("brick"));
	server.Remove<MaterialBinding>(part);
	link.Settle();
	CHECK_FALSE(link.Drawn(part).ColourMap.IsValid());
}
