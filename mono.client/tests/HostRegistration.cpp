// What every client test case finds already registered, and that it is everything.

#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/game/Game.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Layer.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

#include <client/ContentDemand.hpp>
#include <client/Scene.hpp>
#include <cstddef>
#include <vector>

TEST_SUITE_ID("client.host_registration")

namespace {
	// How many types the first drawn world registered. Taken before any case runs,
	// because a later one may have registered the missing type itself.
	size_t RegisteredLate = 0;

	// What a frame asks of a world before the renderer sees it.
	size_t DrawFirstWorld() {
		engine::ecs::Store store("host_registration.world");
		engine::ecs::Scheduler systems;
		client::InstallPresentation(store, systems, 16);
		const engine::ecs::Entity workspace = engine::scene::InstallServices(store);
		const engine::ecs::Entity part = engine::scene::MakePart(store, {});
		(void)store.SetParent(part, workspace);
		systems.RunPhases(store, engine::ecs::Phase::PreRender, engine::ecs::Phase::PreRender);
		std::vector<engine::core::Name> wanted;
		(void)client::WantedContentRevision(store);
		client::CollectWantedContent(store, wanted);
		return client::ContentRowsRead(store);
	}

	// Registers everything a running client registers, before the first case.
	//
	// `replication::DefaultReplicatedComponents` is built once, from whatever is
	// registered when it is first read. Cases run in a random order, so a network
	// case that registers only the scene would otherwise leave every later case
	// with a table that has no interface rows.
	class HostRegistration : public Catch::EventListenerBase {
	  public:
		using Catch::EventListenerBase::EventListenerBase;

		void testRunStarting(const Catch::TestRunInfo &) override {
			engine::scene::EnsureClassTree();
			engine::scene::RegisterSceneComponents();
			engine::physics::RegisterPhysicsComponents();
			(void)engine::gui::RegisterGuiClasses();
			(void)engine::script::ScriptClass();
			(void)engine::effects::RegisterEffectClasses();
			engine::vegetation::RegisterVegetationClasses();
			engine::game::RegisterGameClasses();
			client::RegisterClientComponents();
			const size_t before = engine::ecs::Components::Count();
			(void)DrawFirstWorld();
			RegisteredLate = engine::ecs::Components::Count() - before;
		}
	};
}

CATCH_REGISTER_LISTENER(HostRegistration)

// The client closes the component table before its first world is drawn, and a type
// that registers itself on first use then ends the program.
TEST_CASE("a world is drawn after the component table is closed", "[client][registration]") {
	CHECK(RegisteredLate == 0);

	struct Closed {
		Closed() {
			engine::ecs::Components::Seal();
		}
		~Closed() {
			engine::ecs::Components::Unseal();
		}
	} closed;
	CHECK(DrawFirstWorld() > 0);
}
