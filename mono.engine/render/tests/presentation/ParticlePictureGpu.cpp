// A particle shows its picture the right way up and the right way round, whichever way its quad
// is turned.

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
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.render.particlepicturegpu")
TEST_DEPENDS("engine.render.particlebirthsgpu")

TEST_CASE("a particle's picture is upright in every orientation", "[render][gpu][particles]") {
	using namespace engine;
	using namespace engine::render;
	using effects::ParticleOrientation;
	test::FixtureDevice device;
	device.Initialise();
	if (!device.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	constexpr uint32_t SIZE = 64;
	const SceneTarget target{SIZE, SIZE};

	// A sheet of two by two cells. The first has a colour in each of its corners, named here as
	// one reads them, and the others are black.
	constexpr uint32_t SHEET = 32, QUARTER = SHEET / 4;
	constexpr std::string_view COLOURS = "RGBW";
	const core::Name sheet("particle-picture.sheet");
	assets::TextureData texture;
	texture.Width = texture.Height = SHEET;
	texture.Format = assets::TextureFormat::RGBA8;
	texture.Pixels.assign(size_t(SHEET) * SHEET * 4, std::byte{0});
	for (uint32_t y = 0; y < SHEET; ++y)
		for (uint32_t x = 0; x < SHEET; ++x) {
			std::byte *const pixel = &texture.Pixels[(size_t(y) * SHEET + x) * 4];
			pixel[3] = std::byte{255};
			if (x >= 2 * QUARTER || y >= 2 * QUARTER) continue;
			const uint32_t corner = y / QUARTER * 2 + x / QUARTER;
			for (uint32_t channel = 0; channel < 3; ++channel)
				if (corner == channel || corner == 3) pixel[channel] = std::byte{255};
		}
	REQUIRE(device.Render.AddTexture(sheet, texture));

	// The colours of one particle's corners on the screen: top left, top right, bottom left and
	// bottom right.
	uint64_t world = 880;
	// @param spin Degrees a second, over the second it lives before it is seen.
	const auto corners = [&](ParticleOrientation facing, core::Vector3 velocity, float turn, float spin) {
		ecs::Store store("particle-picture");
		effects::RegisterEffectClasses();
		effects::InstallParticles(store, 4096, 4096);
		store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
		scene::PartDesc description;
		description.Simulated = false;
		// Particles leave by the top of the part, which points along the velocity.
		const core::Vector3 aside = velocity.Cross({0.3f, 0.5f, 0.8f}).Unit();
		description.Frame = core::CFrame::FromMatrix({0, 0, -10}, aside, velocity);
		description.Size = {0.01f, 0.01f, 0.01f};
		const ecs::Entity part = scene::MakePart(store, description);
		const ecs::Entity emitter = store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
		REQUIRE(store.SetParent(emitter, part));
		auto *settings = store.GetMutable<effects::ParticleEmitter>(emitter);
		settings->Rate = 0;
		settings->Lifetime = core::NumberRange{1000, 1000};
		settings->Speed = core::NumberRange{0.01f, 0.01f};
		settings->SpreadAngle = {0.0f, 0.0f};
		settings->Size = core::NumberSequence{10};
		settings->LightInfluence = 0;
		settings->Orientation = facing;
		settings->Rotation = core::NumberRange{turn, turn};
		settings->RotationSpeed = core::NumberRange{spin, spin};
		settings->Texture = sheet;
		settings->Flipbook = effects::FlipbookLayout::Grid2x2;
		settings->FlipbookFrames = 1;
		REQUIRE(effects::EmitParticles(store, emitter, 1));

		View view;
		view.World = ++world;
		view.WorldName = core::Name("particle-picture-" + std::to_string(world));
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.5707963f;
		view.Camera.FarPlane = 100.0f;
		ParticleFrame particles;
		const int steps = spin == 0.0f ? 1 : 21;
		for (int frame = 0; frame < steps + 2; ++frame) {
			// The first brings it into the world.
			const float seconds = frame == 0 ? 1.0f / 60.0f : frame < steps ? 0.05f : 0.0f;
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
		// The square is half as wide as the picture.
		std::string seen;
		for (const uint32_t y : {SIZE * 3 / 8, SIZE * 5 / 8})
			for (const uint32_t x : {SIZE * 3 / 8, SIZE * 5 / 8}) {
				const std::byte *const pixel = &image.Bytes[y * image.RowStrideBytes + x * 4];
				std::array<bool, 3> lit;
				for (size_t channel = 0; channel < 3; ++channel)
					lit[channel] = std::to_integer<int>(pixel[channel]) > 100;
				const int count = lit[0] + lit[1] + lit[2];
				seen += count == 3 ? COLOURS[3] : count == 1 ? COLOURS[lit[0] ? 0 : lit[1] ? 1 : 2] : '.';
			}
		return seen;
	};

	const core::Vector3 up{0, 1, 0}, right{1, 0, 0}, towards{0, 0, 1}, away{0, 0, -1};
	for (const auto facing : {ParticleOrientation::FacingCamera, ParticleOrientation::FacingCameraWorldUp}) {
		CHECK(corners(facing, right, 0, 0) == "RGBW");
		// A turn and a spin go as the hands of a clock.
		CHECK(corners(facing, right, 90, 0) == "BRWG");
		CHECK(corners(facing, right, 0, 90) == "BRWG");
		CHECK(corners(facing, right, 0, -90) == "GWRB");
	}
	// Its top is ahead.
	CHECK(corners(ParticleOrientation::VelocityParallel, up, 0, 0) == "RGBW");
	CHECK(corners(ParticleOrientation::VelocityParallel, right, 0, 0) == "BRWG");
	// Seen from before it is as it was painted, and from behind as through a glass.
	CHECK(corners(ParticleOrientation::VelocityPerpendicular, towards, 0, 0) == "RGBW");
	CHECK(corners(ParticleOrientation::VelocityPerpendicular, away, 0, 0) == "GRWB");
}

// Moved straight back along the view it slid out of the middle of the picture, and spray stood
// beside the water it came from.
TEST_CASE("a particle drawn nearer keeps its place and its size", "[render][gpu][particles]") {
	using namespace engine;
	using namespace engine::render;
	test::FixtureDevice device;
	device.Initialise();
	if (!device.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	constexpr uint32_t SIZE = 128;
	const SceneTarget target{SIZE, SIZE};
	const core::Name white("particle-nearer.white");
	assets::TextureData texture;
	texture.Width = texture.Height = 4;
	texture.Format = assets::TextureFormat::RGBA8;
	texture.Pixels.assign(4 * 4 * 4, std::byte{255});
	REQUIRE(device.Render.AddTexture(white, texture));

	struct Seen {
		double X = 0, Y = 0, Count = 0;
	};
	uint64_t world = 980;
	const auto draw = [&](float nearer) {
		ecs::Store store("particle-nearer");
		effects::RegisterEffectClasses();
		effects::InstallParticles(store, 4096, 4096);
		store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
		scene::PartDesc description;
		description.Simulated = false;
		description.Frame.Position = {5, 4, -10};
		description.Size = {0.01f, 0.01f, 0.01f};
		const ecs::Entity part = scene::MakePart(store, description);
		const ecs::Entity emitter = store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
		REQUIRE(store.SetParent(emitter, part));
		auto *settings = store.GetMutable<effects::ParticleEmitter>(emitter);
		settings->Rate = 0;
		settings->Lifetime = core::NumberRange{1000, 1000};
		settings->Speed = core::NumberRange{0.01f, 0.01f};
		settings->SpreadAngle = {0.0f, 0.0f};
		settings->Size = core::NumberSequence{2};
		settings->LightInfluence = 0;
		settings->Texture = white;
		settings->ZOffset = nearer;
		REQUIRE(effects::EmitParticles(store, emitter, 1));

		View view;
		view.World = ++world;
		view.WorldName = core::Name("particle-nearer-" + std::to_string(world));
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.5707963f;
		view.Camera.FarPlane = 100.0f;
		ParticleFrame particles;
		for (int frame = 0; frame < 3; ++frame) {
			const float seconds = frame == 0 ? 1.0f / 60.0f : 0.0f;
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
		Seen seen;
		for (uint32_t y = 0; y < SIZE; ++y)
			for (uint32_t x = 0; x < SIZE; ++x) {
				const std::byte *const pixel = &image.Bytes[y * image.RowStrideBytes + x * 4];
				// White alone: the sky is not.
				if (std::to_integer<int>(pixel[0]) < 200 || std::to_integer<int>(pixel[2]) < 200) continue;
				seen.X += x, seen.Y += y, seen.Count += 1;
			}
		REQUIRE(seen.Count > 0);
		return Seen{seen.X / seen.Count, seen.Y / seen.Count, seen.Count};
	};

	const Seen there = draw(0.0f), nearer = draw(4.0f);
	CAPTURE(there.X, there.Y, there.Count, nearer.X, nearer.Y, nearer.Count);
	// Right of the middle and above it.
	CHECK(there.X > SIZE * 0.6);
	CHECK(there.Y < SIZE * 0.45);
	CHECK(std::abs(nearer.X - there.X) < 1.0);
	CHECK(std::abs(nearer.Y - there.Y) < 1.0);
	CHECK(std::abs(nearer.Count - there.Count) < 0.1 * there.Count);
}
