// Flat particles of different pictures cover each other by their places, not by their pictures.

#include "../RenderFixture.hpp"

#include <engine/assets/Texture.hpp>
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

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.particleordergpu")
TEST_DEPENDS("engine.render.particlework")

TEST_CASE("a near flat particle covers a far one whatever its picture", "[render][gpu][particles]") {
	using namespace engine;
	using namespace engine::render;
	test::FixtureDevice device;
	device.Initialise();
	if (!device.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	constexpr uint32_t SIZE = 32;
	const SceneTarget target{SIZE, SIZE};

	// Three opaque pictures of one colour each.
	std::array<core::Name, 3> pictures;
	for (size_t colour = 0; colour < pictures.size(); ++colour) {
		assets::TextureData texture;
		texture.Width = texture.Height = 4;
		texture.Format = assets::TextureFormat::RGBA8;
		texture.Pixels.assign(4 * 4 * 4, std::byte{0});
		for (size_t pixel = 0; pixel < 16; ++pixel)
			texture.Pixels[pixel * 4 + colour] = texture.Pixels[pixel * 4 + 3] = std::byte{255};
		pictures[colour] = core::Name("particle-order." + std::to_string(colour));
		REQUIRE(device.Render.AddTexture(pictures[colour], texture));
	}

	struct Puff {
		size_t Colour = 0;
		float Distance = 0.0f;
		bool Glows = false;
	};
	uint64_t world = 960;
	// The colour in the middle of the screen, for a camera that looks past the puffs by `turn`
	// radians.
	const auto seen = [&](std::span<const Puff> puffs, float turn = 0.0f) {
		ecs::Store store("particle-order");
		effects::RegisterEffectClasses();
		effects::InstallParticles(store, 4096, 4096);
		store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
		for (const Puff &puff : puffs) {
			scene::PartDesc description;
			description.Simulated = false;
			description.Frame = core::CFrame({0, 0, -puff.Distance});
			description.Size = {0.01f, 0.01f, 0.01f};
			const ecs::Entity part = scene::MakePart(store, description);
			const ecs::Entity emitter =
				store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
			REQUIRE(store.SetParent(emitter, part));
			auto *settings = store.GetMutable<effects::ParticleEmitter>(emitter);
			settings->Rate = 0;
			settings->Lifetime = core::NumberRange{1000, 1000};
			settings->Speed = core::NumberRange{0, 0};
			settings->SpreadAngle = {0.0f, 0.0f};
			settings->Size = core::NumberSequence{puff.Distance * 0.5f};
			settings->Transparency = core::NumberSequence{0};
			settings->LightInfluence = 0;
			settings->LightEmission = puff.Glows ? 1.0f : 0.0f;
			settings->Texture = pictures[puff.Colour];
			REQUIRE(effects::EmitParticles(store, emitter, 1));
		}

		View view;
		view.World = ++world;
		view.WorldName = core::Name("particle-order-" + std::to_string(world));
		view.Target = &target;
		view.CameraFrame = core::CFrame::Angles(0, turn, 0);
		view.Camera.FieldOfViewRadians = 1.5707963f;
		view.Camera.FarPlane = 200.0f;
		ParticleFrame particles;
		for (int frame = 0; frame < 3; ++frame) {
			const float seconds = frame < 2 ? 1.0f / 60.0f : 0.0f;
			scene::ResolveAttachments(store);
			effects::RefreshEmitters(store);
			(void)effects::StepParticles(store, seconds);
			store.ClearChanges();
			CollectParticleBatches(store, particles);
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
			OverlayImage overlay;
			REQUIRE(device.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
		}
		const auto image = test::CaptureSlot(device.Render, view.Slot, SIZE, SIZE);
		const std::byte *const pixel = &image.Bytes[SIZE / 2 * image.RowStrideBytes + SIZE / 2 * 4];
		std::string colours;
		for (size_t channel = 0; channel < 3; ++channel)
			if (std::to_integer<int>(pixel[channel]) > 100) colours += "RGB"[channel];
		return colours;
	};

	// Any two, near and far, both ways round.
	for (size_t near = 0; near < 3; ++near)
		for (size_t far = 0; far < 3; ++far) {
			if (near == far) continue;
			INFO("near " << near << ", far " << far);
			const std::array puffs{Puff{near, 10}, Puff{far, 60}};
			CHECK(seen(puffs) == std::string(1, "RGB"[near]));
			// What glows behind smoke does not shine through it.
			const std::array glow{Puff{near, 10}, Puff{far, 60, true}};
			CHECK(seen(glow) == std::string(1, "RGB"[near]));
		}
	// Three in a row, the nearest in the middle of the order they are told in.
	CHECK(seen(std::array{Puff{1, 25}, Puff{0, 8}, Puff{2, 90}}) == "R");
	CHECK(seen(std::array{Puff{0, 25}, Puff{2, 8}, Puff{1, 90}}) == "B");
	CHECK(seen(std::array{Puff{2, 90}, Puff{1, 8}, Puff{0, 25}}) == "G");

	// Two in one place keep the order they had, from wherever one looks.
	const std::array together{Puff{0, 20}, Puff{1, 20.5f}};
	const std::string first = seen(together);
	CHECK(first.size() == 1);
	for (const float turn : {-0.2f, -0.1f, 0.1f, 0.2f})
		CHECK(seen(together, turn) == first);
}
