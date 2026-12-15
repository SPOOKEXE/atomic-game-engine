// Particles that live on the device stay where they are in the world when the
// world's origin moves.

#include "../RenderFixture.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/environment/GpuParticleField.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_test_macros.hpp>

#include <span>

TEST_SUITE_ID("engine.render.particleorigingpu")
TEST_DEPENDS("engine.render.gpuparticlefieldgpu")

namespace {
	using namespace engine;
	using namespace engine::render::test;

	const render::SceneTarget ORIGIN_TARGET{320, 180};

	CapturedImage Draw(FixtureDevice &fixture, const render::View &view) {
		render::OverlayImage overlay;
		const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(frame.Submitted);
		return CaptureResource(
			fixture.Render,
			core::Name("composed-image"),
			view.Slot,
			ORIGIN_TARGET.Width,
			ORIGIN_TARGET.Height,
			ImageFormat::Bgra8Unorm
		);
	}

	// Pixels that differ by more than a float camera a kilometre out explains.
	size_t PixelsApart(const CapturedImage &left, const CapturedImage &right) {
		size_t pixels = 0;
		for (uint32_t y = 0; y < left.Height; ++y)
			for (uint32_t x = 0; x < left.Width; ++x) {
				const size_t at = y * left.RowStrideBytes + x * 4;
				int worst = 0;
				for (size_t channel = 0; channel < 3; ++channel)
					worst = std::max(
						worst,
						std::abs(
							std::to_integer<int>(left.Bytes[at + channel]) -
							std::to_integer<int>(right.Bytes[at + channel])
						)
					);
				pixels += worst > 24;
			}
		return pixels;
	}

	render::View OriginView(uint32_t world) {
		render::View view;
		view.Target = &ORIGIN_TARGET;
		view.World = world;
		view.WorldName = core::Name("particle-origin-" + std::to_string(world));
		view.Camera.FarPlane = 4'000.0f;
		view.Lighting.Ambient = {1.0f, 1.0f, 1.0f};
		view.Lighting.FogEnd = 100'000.0f;
		return view;
	}
}

TEST_CASE("device particles stay in their place when the origin moves", "[render][gpu][particles]") {
	FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	constexpr std::array<int64_t, 3> STEPS{1, 0, -2};
	const core::Vector3 delta{-1'024.0f, 0.0f, 2'048.0f};

	SECTION("an emitter's particles") {
		ecs::Store store("particle-origin");
		effects::RegisterEffectClasses();
		effects::InstallParticles(store, 4'096, 4'096);
		store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
		scene::PartDesc description;
		description.Simulated = false;
		description.Frame.Position = {0.0f, -4.0f, -20.0f};
		const ecs::Entity part = scene::MakePart(store, description);
		const ecs::Entity emitter = store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
		REQUIRE(store.SetParent(emitter, part));
		auto *settings = store.GetMutable<effects::ParticleEmitter>(emitter);
		settings->Rate = 300.0f;
		settings->Lifetime = core::NumberRange{4.0f, 4.0f};
		settings->Speed = core::NumberRange{4.0f, 8.0f};
		settings->LightInfluence = 0.0f;
		settings->NoiseStrength = 60.0f;
		settings->NoiseFrequency = 0.37f;

		render::View view = OriginView(181);
		const CapturedImage empty = Draw(fixture, view);
		render::ParticleFrame particles;
		const auto step = [&](float seconds) {
			scene::ResolveAttachments(store);
			effects::RefreshEmitters(store);
			(void)effects::StepParticles(store, seconds);
			render::CollectParticleBatches(store, particles);
			view.Particles = particles.Batches;
			view.ParticleRevision = particles.Revision;
			view.ParticleLayoutRevision = particles.LayoutRevision;
			view.ParticleResidentRevision = particles.ResidentRevision;
			view.ParticleBlocks = particles.BlockCount;
			view.ParticlePool = particles.Pool;
			view.ParticleOrigin = particles.Origin;
			view.ParticleDelta = seconds;
			return Draw(fixture, view);
		};
		for (int tick = 0; tick < 60; ++tick)
			(void)step(1.0f / 60.0f);
		const CapturedImage before = step(0.0f);
		const size_t covered = PixelsApart(empty, before);
		REQUIRE(covered > 200);

		// Twice, the second while nothing else asks for a step.
		REQUIRE(world::ShiftWorldOrigin(store, STEPS));
		view.CameraFrame.Position = view.CameraFrame.Position + delta;
		CHECK(PixelsApart(before, step(0.0f)) * 20 < covered);
		CHECK(PixelsApart(before, step(0.0f)) * 20 < covered);
		// And it goes on from there: what was alive and what is born since are
		// one plume.
		const CapturedImage on = step(1.0f / 60.0f);
		CHECK(PixelsApart(before, on) * 2 < covered);
	}
	SECTION("a particle field") {
		render::View view = OriginView(182);
		view.CameraFrame = core::CFrame::LookAt({0.0f, 185.0f, 650.0f}, {0.0f, 185.0f, 0.0f});
		const CapturedImage empty = Draw(fixture, view);
		view.GpuParticles.emplace();
		auto &field = view.GpuParticles->Field;
		field.RequestedCount = 4'096;
		field.Seed = 17;
		field.VelocityResponse = 0;
		field.Styles[0].Size = 9;
		field.Styles[0].Alpha = 1;
		field.Styles[0].Colour = {1, 1, 1};
		field.Styles[0].Acceleration = {};
		// Out of their start by the time the origin moves, so a population that
		// began again would show.
		for (uint32_t sample = 0; sample < 256; ++sample)
			field.SpawnSamples.push_back(
				{{float(sample % 16) * 8 - 60, float(sample / 16) * 8 + 100, 0}, 600, {30, 0, 0}, 0}
			);
		view.ParticleDelta = 0.25f;
		for (int tick = 0; tick < 8; ++tick)
			(void)Draw(fixture, view);
		view.ParticleDelta = 0.0f;
		const CapturedImage before = Draw(fixture, view);
		const size_t covered = PixelsApart(empty, before);
		REQUIRE(covered > 200);

		view.GpuParticles->Origin.Steps = STEPS;
		view.GpuParticles->Frame.Position = view.GpuParticles->Frame.Position + delta;
		view.CameraFrame.Position = view.CameraFrame.Position + delta;
		CHECK(PixelsApart(before, Draw(fixture, view)) * 20 < covered);
		CHECK(PixelsApart(before, Draw(fixture, view)) * 20 < covered);
	}
}
