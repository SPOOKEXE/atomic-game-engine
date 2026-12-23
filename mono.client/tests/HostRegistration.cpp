// What every client test case finds already registered.

#include <engine/effects/Registration.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/script/Instances.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Layer.hpp>

#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

#include <client/Scene.hpp>

TEST_SUITE_ID("client.host_registration")

namespace {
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
			client::RegisterClientComponents();
		}
	};
}

CATCH_REGISTER_LISTENER(HostRegistration)
