// A picture with too many particles over each other draws as many of them as its limit
// leaves, on the device too.

#include "../RenderFixture.hpp"
#include "presentation/ParticleCover.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <span>
#include <string>

TEST_SUITE_ID("engine.render.particlecovergpu")
TEST_DEPENDS("engine.render.particlecover")
TEST_DEPENDS("engine.render.particlebirthsgpu")

TEST_CASE("a picture too full of particles is drawn with fewer", "[render][gpu][particles][cover]") {
	using namespace engine;
	using namespace engine::render;
	test::FixtureDevice device;
	device.Initialise();
	if (!device.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	constexpr uint32_t SIZE = 32;
	const render::SceneTarget target{SIZE, SIZE};
	const auto counted = [] {
		const auto counter = core::Metrics::Get("render.particles.thinned");
		return counter ? uint64_t(counter->Value) : uint64_t(0);
	};

	struct Seen {
		int Brightness = 0;
		uint32_t Drawn = 0;
	};
	// So many faint squares of fourteen metres on one spot, ten metres before the eye. Each adds a
	// little light, so the picture says how many there are. The light is enough that the last one
	// still counts in an image of half floats.
	const auto draw = [&](uint32_t count, uint64_t world, effects::ParticleStart start = {}) {
		ecs::Store store("particle-cover");
		effects::RegisterEffectClasses();
		effects::InstallParticles(store, 4096, 4096);
		store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
		scene::PartDesc description;
		description.Simulated = false;
		description.Frame.Position = {0, 0, -10};
		description.Size = {0.01f, 0.01f, 0.01f};
		const ecs::Entity part = scene::MakePart(store, description);
		const ecs::Entity emitter = store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
		REQUIRE(store.SetParent(emitter, part));
		auto *settings = store.GetMutable<effects::ParticleEmitter>(emitter);
		settings->Rate = 0;
		settings->Lifetime = core::NumberRange{1000, 1000};
		settings->Speed = core::NumberRange{0, 0};
		settings->Size = core::NumberSequence{14};
		settings->Additive = true;
		settings->LightInfluence = 0;
		settings->Colour = core::ColorSequence{core::Color3{0.02f, 0.02f, 0.02f}};
		settings->Transparency = core::NumberSequence{1.0f - 6.0f / 255.0f};
		if (start.Follower != ecs::NULL_ENTITY) start.Follower = part;
		REQUIRE(effects::EmitParticlesAt(store, emitter, count, start));

		render::View view;
		view.World = world;
		view.WorldName = core::Name("particle-cover-" + std::to_string(world));
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.5707963f;
		view.Camera.FarPlane = 100.0f;
		render::ParticleFrame particles;
		Seen seen;
		for (int frame = 0; frame < 3; ++frame) {
			const float seconds = frame == 0 ? 1.0f / 60.0f : 0.0f;
			scene::ResolveAttachments(store);
			effects::RefreshEmitters(store);
			(void)effects::StepParticles(store, seconds);
			store.ClearChanges();
			render::CollectParticleBatches(store, particles);
			view.Particles = particles.Batches;
			view.ParticleRevision = particles.Revision;
			view.ParticleBirths = particles.Births;
			view.ParticleLayoutRevision = particles.LayoutRevision;
			view.ParticleResidentRevision = particles.ResidentRevision;
			view.ParticleBlocks = particles.BlockCount;
			view.ParticlePool = particles.Pool;
			view.ParticleOrigin = particles.Origin;
			view.ParticleDelta = seconds;
			view.Damage.Scene = true;
			render::OverlayImage overlay;
			const auto result = device.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			REQUIRE(result.Submitted);
			seen.Drawn = result.ParticlesDrawn;
		}
		const auto image = test::CaptureSlot(device.Render, view.Slot, SIZE, SIZE);
		// Of the whole picture, because those on their way out are smaller.
		uint64_t sum = 0;
		for (uint32_t y = 0; y < SIZE; ++y)
			for (uint32_t x = 0; x < SIZE; ++x)
				sum += std::to_integer<uint64_t>(image.Bytes[y * image.RowStrideBytes + x * 4 + 1]);
		seen.Brightness = int(sum / (SIZE * SIZE));
		return seen;
	};

	// Each covers half of the picture. A stack this near counts for up to twice of that, so
	// this many are within the limit for certain.
	const auto most = uint32_t(render::MAXIMUM_PARTICLE_SCREENS / 0.49f), within = most * 4 / 9;
	const uint64_t before = counted();
	const Seen half = draw(within / 2, 802), full = draw(within, 803);
	CHECK(counted() == before);
	CHECK(full.Drawn >= within);
	const Seen crowd = draw(3 * most, 804);
	INFO(
		"bright " << half.Brightness << ", " << full.Brightness << " and " << crowd.Brightness << " with "
				  << crowd.Drawn << " of " << 3 * most
	);
	CHECK(full.Brightness > half.Brightness * 5 / 4);
	// Three times as many as allowed look like about as many as allowed.
	CHECK(crowd.Brightness > full.Brightness);
	CHECK(crowd.Brightness < full.Brightness * 3 / 2);
	CHECK(crowd.Drawn < most);
	CHECK(crowd.Drawn > most / 2);
	CHECK(counted() > before);

	// It is the same for an effect that follows them, and not for those that were placed
	// somewhere else: what they cover is not known.
	effects::ParticleStart start;
	start.Follower = ecs::Entity{1};
	CHECK(draw(3 * most, 805, start).Drawn == crowd.Drawn);
	start = {};
	start.Placed = true;
	start.Position = {0, 0, -10};
	CHECK(draw(3 * most, 806, start).Drawn == 3 * most);
}
