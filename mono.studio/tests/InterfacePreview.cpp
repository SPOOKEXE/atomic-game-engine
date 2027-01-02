#include "InterfacePreview.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/InterfaceParticles.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/gui/Compile.hpp>
#include <engine/gui/Components.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <vector>

TEST_SUITE_ID("studio.interface_preview")
TEST_DEPENDS("engine.effects.interface_particles")

using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Entity;
using studio::InterfacePreview;
using studio::InterfacePreviewOf;

TEST_CASE("a viewport plays, holds and hides 2D particles", "[studio][interface_preview]") {
	// An edited world previews them, a paused one holds them, and the menu hides both.
	CHECK(InterfacePreviewOf(true, false, false) == InterfacePreview::Playing);
	CHECK(InterfacePreviewOf(true, true, true) == InterfacePreview::Playing);
	CHECK(InterfacePreviewOf(true, true, false) == InterfacePreview::Held);
	for (const bool playing : {false, true})
		for (const bool active : {false, true})
			CHECK(InterfacePreviewOf(false, playing, active) == InterfacePreview::Hidden);

	engine::effects::RegisterEffectClasses();
	engine::ecs::Store store("studio.interface_preview_test");
	const Entity container = store.CreateInstance(Classes::Find(Name("Instance")), "StarterGui");
	const auto make = [&](const char *name, Entity parent) {
		const Entity made = store.CreateInstance(Classes::Find(Name(name)));
		REQUIRE(store.SetParent(made, parent));
		return made;
	};
	const Entity screen = make("ScreenGui", container);
	const Entity panel = make("Frame", screen);
	store.GetMutable<engine::gui::Element>(panel)->Size = engine::core::UDim2{0.0f, 200.0f, 0.0f, 100.0f};
	const Entity emitter = make("ParticleEmitter2D", panel);
	auto &settings = *store.GetMutable<engine::effects::ParticleEmitter>(emitter);
	settings.Rate = 60.0f;
	settings.Speed = {50.0f, 50.0f};
	settings.Lifetime = {60.0f, 60.0f};

	engine::gui::CompileRequest request;
	request.Display.Width = 800.0f;
	request.Display.Height = 600.0f;
	engine::gui::Compiled list;
	engine::effects::InterfaceParticleFrame frame;
	double seconds = 5.0;
	const auto step = [&](InterfacePreview preview) {
		seconds += 1.0 / 60.0;
		list.Rebuild(store, request);
		return studio::PreviewInterfaceParticles(
			store, list.Commands(), list.Signature(), seconds, preview, frame
		);
	};
	bool redrawn = false;
	for (int index = 0; index < 60; index++)
		redrawn = step(InterfacePreview::Playing);
	CHECK(redrawn);
	const size_t born = frame.Particles.size();
	REQUIRE(born > 40);

	// Held for ten seconds: none is born, dies or moves, and nothing asks for a frame.
	const std::vector<engine::effects::InterfaceParticle> before = frame.Particles;
	for (int index = 0; index < 600; index++)
		CHECK_FALSE(step(InterfacePreview::Held));
	REQUIRE(frame.Particles.size() == born);
	for (size_t index = 0; index < born; index++)
		CHECK(frame.Particles[index].Position == before[index].Position);

	// Hidden: one more frame to be rid of them, then none.
	CHECK(step(InterfacePreview::Hidden));
	CHECK(frame.Runs.empty());
	CHECK(frame.Particles.empty());
	CHECK_FALSE(step(InterfacePreview::Hidden));

	// Shown again, they play.
	for (int index = 0; index < 30; index++)
		redrawn = step(InterfacePreview::Playing);
	CHECK(redrawn);
	CHECK(frame.Particles.size() > 20);
}
