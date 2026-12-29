// A burst asked for at a place in the world is born there on the device as it is on
// the host, among the particles its emitter makes by itself.

#include "../RenderFixture.hpp"

#include <engine/assets/Texture.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/content/TextureCatalogue.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.particlebirthsgpu")
TEST_DEPENDS("engine.effects.visual_effects")
TEST_DEPENDS("engine.render.particleorigingpu")

namespace {
	using namespace engine;
	using namespace engine::render::test;

	const render::SceneTarget BIRTH_TARGET{320, 180};

	CapturedImage Draw(FixtureDevice &fixture, const render::View &view) {
		render::OverlayImage overlay;
		const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(frame.Submitted);
		return CaptureResource(
			fixture.Render,
			core::Name("composed-image"),
			view.Slot,
			BIRTH_TARGET.Width,
			BIRTH_TARGET.Height,
			ImageFormat::Bgra8Unorm
		);
	}

	// Which pixels something is drawn on, against a view with nothing in it.
	std::vector<bool> Covered(const CapturedImage &empty, const CapturedImage &image) {
		std::vector<bool> pixels(size_t(image.Width) * image.Height);
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x)
				for (size_t channel = 0; channel < 3; ++channel) {
					const size_t at = y * image.RowStrideBytes + x * 4 + channel;
					if (std::abs(
							std::to_integer<int>(image.Bytes[at]) - std::to_integer<int>(empty.Bytes[at])
						) > 24)
						pixels[size_t(y) * image.Width + x] = true;
				}
		return pixels;
	}

	// The same pixels from the host's own particles: a square each, facing the camera.
	std::vector<bool> Expected(const effects::ParticleSystem &pool, const scene::Camera &camera) {
		const auto width = static_cast<float>(BIRTH_TARGET.Width);
		const auto height = static_cast<float>(BIRTH_TARGET.Height);
		std::vector<bool> pixels(size_t(BIRTH_TARGET.Width) * BIRTH_TARGET.Height);
		const float scale = height * 0.5f / std::tan(camera.FieldOfViewRadians * 0.5f);
		for (size_t block = 0; block < pool.Blocks.size(); ++block)
			for (uint32_t row = 0; row < pool.RuntimeStates[block].Live; ++row) {
				const uint32_t particle = pool.Blocks[block].First + row;
				const core::Vector3 at = pool.States[particle].Position;
				const float metre = scale / -at.Z;
				const float half = effects::UnpackParticleWidth(pool.Instances[particle].Size) * 0.5f * metre;
				const float x = width * 0.5f + at.X * metre, y = height * 0.5f - at.Y * metre;
				for (int down = int(std::ceil(y - half - 0.5f)); float(down) + 0.5f < y + half; ++down)
					for (int across = int(std::ceil(x - half - 0.5f)); float(across) + 0.5f < x + half;
						 ++across)
						if (down >= 0 && across >= 0 && down < int(BIRTH_TARGET.Height) &&
							across < int(BIRTH_TARGET.Width))
							pixels[size_t(down) * BIRTH_TARGET.Width + size_t(across)] = true;
			}
		return pixels;
	}

	size_t Count(const std::vector<bool> &pixels) {
		return static_cast<size_t>(std::ranges::count(pixels, true));
	}

	size_t Apart(const std::vector<bool> &left, const std::vector<bool> &right) {
		size_t apart = 0;
		for (size_t at = 0; at < left.size(); ++at)
			apart += left[at] != right[at];
		return apart;
	}

	// The right half alone, where only what was asked for elsewhere is.
	std::vector<bool> RightHalf(std::vector<bool> pixels) {
		for (size_t at = 0; at < pixels.size(); ++at)
			if (at % BIRTH_TARGET.Width < BIRTH_TARGET.Width / 2) pixels[at] = false;
		return pixels;
	}

	// One world of one emitter, stepped here or on the device.
	struct Puffs {
		FixtureDevice &Fixture;
		ecs::Store Store{"particle-births"};
		ecs::Entity Emitter;
		render::View View;
		render::ParticleFrame Particles;

		ecs::Entity Add() {
			const ecs::Entity made = Store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
			REQUIRE(Store.SetParent(made, Store.ParentOf(Emitter)));
			return made;
		}

		// `rows` is what the pool begins with. With `reserved` the emitter has room for as many
		// from the start: out of room, a host drops the new and a device the old.
		Puffs(
			FixtureDevice &fixture,
			bool device,
			uint32_t world,
			uint32_t rows = 4'096,
			uint32_t reserved = 512
		)
			: Fixture(fixture) {
			effects::RegisterEffectClasses();
			effects::InstallParticles(Store, rows, 4'096);
			Store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = device;
			scene::PartDesc description;
			description.Simulated = false;
			description.Size = {0.01f, 0.01f, 0.01f};
			description.Frame.Position = {-5.0f, -2.0f, -8.0f};
			const ecs::Entity part = scene::MakePart(Store, description);
			Emitter = Store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
			REQUIRE(Store.SetParent(Emitter, part));
			auto &settings = *Store.GetMutable<effects::ParticleEmitter>(Emitter);
			settings.Rate = 60.0f;
			settings.Lifetime = core::NumberRange{2.0f, 3.0f};
			settings.Speed = core::NumberRange{0.5f, 2.0f};
			settings.SpreadAngle = {180.0f, 180.0f};
			settings.LightInfluence = 0.0f;
			settings.Size = core::NumberSequence{0.6f};
			effects::ReserveParticles(Store, Emitter, reserved);

			View.Target = &BIRTH_TARGET;
			View.World = world;
			View.WorldName = core::Name("particle-births-" + std::to_string(world));
			View.Camera.FarPlane = 100.0f;
			View.Lighting.Ambient = {1.0f, 1.0f, 1.0f};
		}

		void Simulate(float seconds) {
			scene::ResolveAttachments(Store);
			effects::RefreshEmitters(Store);
			(void)effects::StepParticles(Store, seconds);
		}

		CapturedImage Step(float seconds) {
			Simulate(seconds);
			render::CollectParticleBatches(Store, Particles);
			View.Particles = Particles.Batches;
			View.ParticleRevision = Particles.Revision;
			View.ParticleLayoutRevision = Particles.LayoutRevision;
			View.ParticleResidentRevision = Particles.ResidentRevision;
			View.ParticleBlocks = Particles.BlockCount;
			View.ParticlePool = Particles.Pool;
			View.ParticleBirths = Particles.Births;
			View.ParticleOrigin = Particles.Origin;
			View.ParticleDelta = seconds;
			return Draw(Fixture, View);
		}
	};
}

TEST_CASE("a burst placed in the world is born there on the device", "[render][gpu][particles][births]") {
	FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	constexpr float STEP = 1.0f / 60.0f;
	Puffs device(fixture, true, 191), host(fixture, false, 192);
	const CapturedImage empty = Draw(fixture, device.View);
	const auto both = [&](auto &&ask) {
		ask(device);
		ask(host);
	};
	std::vector<bool> drawn, expected;
	const auto step = [&](int ticks) {
		for (int tick = 0; tick < ticks; ++tick) {
			drawn = Covered(empty, device.Step(STEP));
			host.Simulate(STEP);
		}
		expected = Expected(*host.Store.Resource<effects::ParticleSystem>(), device.View.Camera);
	};
	step(20);
	CHECK(Count(drawn) > 100);
	CHECK(Count(RightHalf(drawn)) == 0);
	// The edges of a square may round either way.
	CHECK(Apart(drawn, expected) * 6 < Count(expected));

	// A burst at a place, one on the move elsewhere, and an ordinary one between them.
	both([](Puffs &world) {
		REQUIRE(
			effects::EmitParticlesAt(
				world.Store, world.Emitter, 60, {{4.0f, 2.0f, -8.0f}, {}, ecs::NULL_ENTITY, true}
			)
		);
		REQUIRE(effects::EmitParticles(world.Store, world.Emitter, 30));
		REQUIRE(
			effects::EmitParticlesAt(
				world.Store,
				world.Emitter,
				60,
				{{4.0f, -2.0f, -8.0f}, {3.0f, 0.0f, 0.0f}, ecs::NULL_ENTITY, true}
			)
		);
	});
	step(12);
	const size_t covered = Count(RightHalf(expected));
	REQUIRE(covered > 200);
	CHECK(Apart(RightHalf(drawn), RightHalf(expected)) * 6 < covered);

	// Later the same again, while the first are still in the air.
	both([](Puffs &world) {
		REQUIRE(
			effects::EmitParticlesAt(
				world.Store,
				world.Emitter,
				40,
				{{1.0f, 0.0f, -8.0f}, {0.0f, 2.0f, 0.0f}, ecs::NULL_ENTITY, true}
			)
		);
	});
	step(30);
	CHECK(Count(RightHalf(expected)) > covered);
	CHECK(Apart(drawn, expected) * 6 < Count(expected));

	// They die of age like any other.
	both([](Puffs &world) {
		world.Store.GetMutable<effects::ParticleEmitter>(world.Emitter)->Enabled = false;
	});
	step(200);
	CHECK(Count(drawn) == 0);
	CHECK(Count(expected) == 0);
}

// The block moves to more rows, twice with the whole pool, and its particles go along.
TEST_CASE(
	"a turned part keeps its locked particles on the device as on the host", "[render][gpu][particles]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	constexpr float STEP = 1.0f / 60.0f;
	Puffs device(fixture, true, 193), host(fixture, false, 194);
	const CapturedImage empty = Draw(fixture, device.View);
	// A jet out of the part's own top, which points right and a little up.
	const auto place = [](Puffs &world, float turn, const core::Vector3 &at) {
		core::CFrame frame = core::CFrame::Angles(0.0f, 0.0f, turn);
		frame.Position = at;
		world.Store.GetMutable<scene::Transform>(world.Store.ParentOf(world.Emitter))->Frame = frame;
	};
	for (Puffs *world : {&device, &host}) {
		auto &settings = *world->Store.GetMutable<effects::ParticleEmitter>(world->Emitter);
		settings.Speed = core::NumberRange{4.0f, 5.0f};
		settings.SpreadAngle = {8.0f, 8.0f};
		settings.Acceleration = {0.0f, 1.0f, 0.0f};
		settings.LockedToPart = true;
		place(*world, -1.3f, {-5.0f, -2.0f, -8.0f});
	}
	const auto step = [&](int ticks) {
		std::vector<bool> drawn;
		for (int tick = 0; tick < ticks; ++tick) {
			drawn = Covered(empty, device.Step(STEP));
			host.Simulate(STEP);
		}
		const auto expected = Expected(*host.Store.Resource<effects::ParticleSystem>(), device.View.Camera);
		INFO("drawn " << Count(drawn) << ", expected " << Count(expected));
		CHECK(Count(expected) > 1'000);
		CHECK(Apart(drawn, expected) * 6 < Count(expected));
		return drawn;
	};
	CHECK(Count(RightHalf(step(75))) > 100);
	// The part turns over and all of the jet with it.
	for (Puffs *world : {&device, &host})
		place(*world, 1.3f, {5.0f, 1.0f, -8.0f});
	step(2);
}

TEST_CASE(
	"an emitter whose rate rises keeps its particles and makes all of the new ones on the device",
	"[render][gpu][particles][births]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	constexpr float STEP = 1.0f / 60.0f;
	Puffs device(fixture, true, 193, 32, 0), host(fixture, false, 194, 32, 0);
	const CapturedImage empty = Draw(fixture, device.View);
	const auto step = [&](float rate, int ticks, const char *what) {
		for (Puffs *world : {&device, &host})
			world->Store.GetMutable<effects::ParticleEmitter>(world->Emitter)->Rate = rate;
		std::vector<bool> drawn;
		for (int tick = 0; tick < ticks; ++tick) {
			drawn = Covered(empty, device.Step(STEP));
			host.Simulate(STEP);
		}
		const auto &pool = *host.Store.Resource<effects::ParticleSystem>();
		const std::vector<bool> expected = Expected(pool, device.View.Camera);
		INFO(
			what << ": alive " << pool.RuntimeStates[0].Live << ", rows " << pool.Blocks[0].Capacity
				 << ", drawn on " << Count(drawn) << " pixels of " << Count(expected) << ", apart on "
				 << Apart(drawn, expected)
		);
		REQUIRE(Count(expected) > 100);
		CHECK(Apart(drawn, expected) * 6 < Count(expected));
		return pool.Blocks[0].Capacity;
	};
	const uint32_t few = step(8.0f, 100, "a low rate");
	const uint32_t some = step(40.0f, 1, "the tick it rises");
	CHECK(some > few);
	CHECK(step(40.0f, 60, "a second later") == some);
	CHECK(step(200.0f, 1, "the tick it rises again") > some);
	step(200.0f, 60, "a second after that");
}

// Six frames on a sheet of sixteen cells, and the ten cells without a frame are clear.
TEST_CASE("a flipbook shows the same frames from the device as from the host", "[render][gpu][particles]") {
	FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	constexpr float STEP = 1.0f / 60.0f;
	constexpr uint32_t SIDE = 64, CELL = SIDE / 4, FRAMES = 6;
	uint32_t world = 195;
	const auto check = [&](effects::FlipbookMode mode, bool uneven, bool late) {
		CAPTURE(mode, uneven, late);
		const core::Name sheet("flipbook-births-" + std::to_string(world));
		assets::TextureData image;
		image.Width = image.Height = SIDE;
		image.FlipbookSide = 4;
		image.FlipbookFrames = FRAMES;
		if (uneven) image.FlipbookFrameDurations = {0.4f, 1.0f, 0.6f, 0.8f, 0.5f, 0.7f};
		image.Pixels.resize(size_t(SIDE) * SIDE * 4);
		for (uint32_t y = 0; y < SIDE; ++y)
			for (uint32_t x = 0; x < SIDE; ++x) {
				const uint32_t frame = y / CELL * 4 + x / CELL;
				if (frame >= FRAMES) continue;
				// Red, green, blue and what two of them make.
				std::byte *pixel = image.Pixels.data() + (size_t(y) * SIDE + x) * 4;
				for (uint32_t channel = 0; channel < 3; ++channel)
					pixel[channel] = std::byte(((frame % 3 == channel) != (frame >= 3)) ? 255 : 0);
				pixel[3] = std::byte{255};
			}
		REQUIRE(fixture.Render.AddTexture(sheet, image));

		Puffs device(fixture, true, world), host(fixture, false, world + 1);
		world += 2;
		const CapturedImage empty = Draw(fixture, device.View);
		const scene::FlipbookFacts facts{
			.Side = 4,
			.Frames = FRAMES,
			.FrameRate = uneven ? 0.0f : 12.0f,
			.FrameDurations = image.FlipbookFrameDurations,
			.CumulativeEnds = {}
		};
		for (Puffs *one : {&device, &host}) {
			auto &settings = *one->Store.GetMutable<effects::ParticleEmitter>(one->Emitter);
			settings.Texture = sheet;
			settings.Flipbook = effects::FlipbookLayout::Grid4x4;
			settings.FlipbookPlayback = mode;
			settings.FlipbookStartRandom = true;
			settings.Size = core::NumberSequence{0.3f};
			settings.Speed = core::NumberRange{2.0f, 5.0f};
			if (!late) REQUIRE(scene::RecordTexture(one->Store, sheet, facts));
		}
		CapturedImage drawn;
		for (int tick = 0; tick < 45; ++tick) {
			if (late && tick == 30)
				for (Puffs *one : {&device, &host})
					REQUIRE(scene::RecordTexture(one->Store, sheet, facts));
			drawn = device.Step(STEP);
			host.Simulate(STEP);
		}

		// Which frame the picture shows in the middle of each of the host's particles.
		const auto &pool = *host.Store.Resource<effects::ParticleSystem>();
		const float metres =
			float(BIRTH_TARGET.Height) * 0.5f / std::tan(device.View.Camera.FieldOfViewRadians * 0.5f);
		std::vector<core::Vector3> middles;
		for (uint32_t row = 0; row < pool.RuntimeStates[0].Live; ++row) {
			const core::Vector3 at = pool.States[pool.Blocks[0].First + row].Position;
			middles.push_back(
				{float(BIRTH_TARGET.Width) * 0.5f - at.X / at.Z * metres,
				 float(BIRTH_TARGET.Height) * 0.5f + at.Y / at.Z * metres,
				 0.3f / -at.Z * metres}
			);
		}
		size_t seen = 0, wrong = 0;
		for (size_t row = 0; row < middles.size(); ++row) {
			const float x = middles[row].X, y = middles[row].Y, wide = middles[row].Z;
			const uint32_t at = pool.Blocks[0].First + static_cast<uint32_t>(row);
			// Only what lies alone, so that its middle shows itself, and all of it in the picture.
			bool alone = x > wide && y > wide && x + wide < float(BIRTH_TARGET.Width) &&
						 y + wide < float(BIRTH_TARGET.Height);
			for (size_t other = 0; other < middles.size(); ++other)
				alone &=
					other == row || std::max(std::abs(middles[other].X - x), std::abs(middles[other].Y - y)) >
										middles[other].Z * 0.5f + 2.0f;
			if (!alone) continue;
			const std::byte *pixel = drawn.Bytes.data() + size_t(y) * drawn.RowStrideBytes + size_t(x) * 4;
			const int most = std::to_integer<int>(std::max({pixel[0], pixel[1], pixel[2]}));
			const uint32_t frame = pool.Instances[at].RotationAndCell >> 16;
			bool same = most > 60 && frame < FRAMES;
			// The picture has blue first.
			for (uint32_t channel = 0; channel < 3; ++channel)
				same &= (std::to_integer<int>(pixel[2 - channel]) * 2 > most) ==
						((frame % 3 == channel) != (frame >= 3));
			++seen;
			wrong += !same;
		}
		CAPTURE(seen, wrong);
		REQUIRE(seen >= 8);
		CHECK(wrong == 0);
	};
	check(effects::FlipbookMode::PingPong, true, false);
	check(effects::FlipbookMode::Random, false, true);
}

TEST_CASE(
	"a trail lies along the same paths on the device as on the host", "[render][gpu][particles][trails]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	constexpr float STEP = 1.0f / 60.0f;
	Puffs device(fixture, true, 211, 16'384, 12), host(fixture, false, 212, 16'384, 12);
	const CapturedImage empty = Draw(fixture, device.View);
	const auto step = [&](int ticks, const char *what) {
		std::vector<bool> drawn;
		for (int tick = 0; tick < ticks; ++tick) {
			drawn = Covered(empty, device.Step(STEP));
			host.Simulate(STEP);
		}
		const auto expected = Expected(*host.Store.Resource<effects::ParticleSystem>(), device.View.Camera);
		INFO(
			what << ": drawn on " << Count(drawn) << " pixels of " << Count(expected) << ", apart on "
				 << Apart(drawn, expected)
		);
		CHECK(Apart(drawn, expected) * 6 < Count(expected));
		return Count(drawn);
	};
	// Two rounds of six even ways out of the middle, that slow down and sag, and sparks of
	// all sizes along them.
	ecs::Entity trails[2];
	for (Puffs *world : {&device, &host}) {
		auto &settings = *world->Store.GetMutable<effects::ParticleEmitter>(world->Emitter);
		settings.Rate = 0.0f;
		settings.Shape = effects::ParticleShape::Sphere;
		settings.EvenCount = 6;
		settings.EvenTurned = true;
		settings.SpreadAngle = {0.0f, 0.0f};
		settings.Speed = core::NumberRange{6.0f};
		settings.Drag = 1.5f;
		settings.Acceleration = {0.0f, -2.0f, 0.0f};
		settings.Lifetime = core::NumberRange{1.0f};
		settings.Size = core::NumberSequence{0.2f};
		const ecs::Entity trail = world->Add();
		trails[world == &host] = trail;
		auto &sparks = *world->Store.GetMutable<effects::ParticleEmitter>(trail);
		sparks.TrailOf = world->Emitter;
		sparks.Rate = 60.0f;
		sparks.Lifetime = core::NumberRange{0.6f, 0.8f};
		sparks.Speed = core::NumberRange{0.0f, 0.3f};
		sparks.SpreadAngle = {180.0f, 180.0f};
		sparks.LightInfluence = 0.0f;
		sparks.VelocityInheritance = 0.1f;
		sparks.Size = core::NumberSequence{0.3f};
		for (uint32_t key = 0; key < sparks.Size.Count; ++key)
			sparks.Size.Keypoints[key].Envelope = 0.2f;
		REQUIRE(
			effects::EmitParticlesAt(
				world->Store, world->Emitter, 12, {{0.0f, 1.0f, -9.0f}, {}, ecs::NULL_ENTITY, true}
			)
		);
	}
	const size_t early = step(15, "on their way");
	const size_t late = step(30, "slowing down");
	CHECK(late > early);
	// The sparks fall behind and outlive what they were laid along, and then fade.
	CHECK(step(30, "the stars are out") > 200);
	for (int tick = 0; tick < 60; ++tick) {
		(void)device.Step(STEP);
		host.Simulate(STEP);
	}
	CHECK(Count(Covered(empty, device.Step(STEP))) == 0);
	host.Simulate(STEP);

	// A second burst with other trails, for the rows of the first are free again.
	for (Puffs *world : {&device, &host}) {
		world->Store.GetMutable<effects::ParticleEmitter>(trails[world == &host])->Rate = 120.0f;
		REQUIRE(
			effects::EmitParticlesAt(
				world->Store, world->Emitter, 6, {{0.0f, 0.0f, -9.0f}, {}, ecs::NULL_ENTITY, true}
			)
		);
	}
	step(40, "a second burst");
}

TEST_CASE(
	"bursts of other sizes are the same on the device as on the host", "[render][gpu][particles][trails]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	constexpr float STEP = 1.0f / 60.0f;
	Puffs device(fixture, true, 217, 16'384, 24), host(fixture, false, 218, 16'384, 24);
	const CapturedImage empty = Draw(fixture, device.View);
	for (Puffs *world : {&device, &host}) {
		auto &settings = *world->Store.GetMutable<effects::ParticleEmitter>(world->Emitter);
		settings.Rate = 0.0f;
		settings.Shape = effects::ParticleShape::Sphere;
		settings.SpreadAngle = {0.0f, 0.0f};
		settings.Speed = core::NumberRange{3.0f};
		settings.Drag = 1.0f;
		settings.Lifetime = core::NumberRange{1.0f};
		settings.Size = core::NumberSequence{0.4f};
		auto &sparks = *world->Store.GetMutable<effects::ParticleEmitter>(world->Add());
		sparks.TrailOf = world->Emitter;
		sparks.Rate = 40.0f;
		sparks.Lifetime = core::NumberRange{0.5f};
		sparks.Speed = core::NumberRange{0.0f, 0.3f};
		sparks.SpreadAngle = {180.0f, 180.0f};
		sparks.LightInfluence = 0.0f;
		sparks.Size = core::NumberSequence{0.2f};
		// A small one on the left, a large one on the right, and one as authored at the
		// emitter itself, which has a velocity to add and no place.
		for (const float scale : {0.5f, 2.0f, 1.0f}) {
			effects::ParticleStart start;
			start.Scale = scale;
			start.Placed = scale != 1.0f;
			start.Position = {scale * 4.0f - 5.0f, 1.5f, -11.0f};
			if (!start.Placed) start.Velocity = {1.0f, 0.0f, 0.0f};
			REQUIRE(effects::EmitParticlesAt(world->Store, world->Emitter, 8, start));
		}
	}
	for (int look = 0; look < 3; ++look) {
		std::vector<bool> drawn;
		for (int tick = 0; tick < 15; ++tick) {
			drawn = Covered(empty, device.Step(STEP));
			host.Simulate(STEP);
		}
		const auto &pool = *host.Store.Resource<effects::ParticleSystem>();
		const auto expected = Expected(pool, device.View.Camera);
		CAPTURE(look, Count(drawn), Count(expected), Apart(drawn, expected));
		CHECK(Count(expected) > 200);
		CHECK(Apart(drawn, expected) * 6 < Count(expected));
		std::array<size_t, 3> sizes{};
		for (uint32_t row = 0; row < pool.RuntimeStates[0].Live; ++row)
			sizes[static_cast<size_t>(pool.States[pool.Blocks[0].First + row].Scale)]++;
		CHECK(sizes == std::array<size_t, 3>{8, 8, 8});
	}
}

TEST_CASE(
	"a particle brighter than white shows it, and flickers as the host says",
	"[render][gpu][particles][trails]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	constexpr float STEP = 1.0f / 60.0f;
	uint32_t world = 213;
	// How bright the picture is in the middle of each particle that lies alone, beside what
	// the host says it is multiplied by.
	const auto levels = [&](float brightness, float flicker) {
		Puffs device(fixture, true, world), host(fixture, false, world + 1);
		world += 2;
		for (Puffs *one : {&device, &host}) {
			auto &settings = *one->Store.GetMutable<effects::ParticleEmitter>(one->Emitter);
			settings.Colour = core::ColorSequence{core::Color3{1.0f, 0.5f, 0.25f}};
			// Nearly clear, so that more than white is still not all the picture can show.
			settings.Transparency = core::NumberSequence{0.9f};
			settings.Brightness = brightness;
			settings.Flicker = flicker;
			settings.FlickerRate = 4.0f;
			settings.Size = core::NumberSequence{0.4f};
			settings.Speed = core::NumberRange{2.0f, 5.0f};
		}
		CapturedImage drawn;
		for (int tick = 0; tick < 45; ++tick) {
			drawn = device.Step(STEP);
			host.Simulate(STEP);
		}
		const auto &pool = *host.Store.Resource<effects::ParticleSystem>();
		const float metres =
			float(BIRTH_TARGET.Height) * 0.5f / std::tan(device.View.Camera.FieldOfViewRadians * 0.5f);
		std::vector<core::Vector3> middles;
		for (uint32_t row = 0; row < pool.RuntimeStates[0].Live; ++row) {
			const core::Vector3 at = pool.States[pool.Blocks[0].First + row].Position;
			middles.push_back(
				{float(BIRTH_TARGET.Width) * 0.5f - at.X / at.Z * metres,
				 float(BIRTH_TARGET.Height) * 0.5f + at.Y / at.Z * metres,
				 0.4f / -at.Z * metres}
			);
		}
		std::vector<std::pair<float, float>> found;
		for (size_t row = 0; row < middles.size(); ++row) {
			const float x = middles[row].X, y = middles[row].Y, wide = middles[row].Z;
			bool alone = x > wide && y > wide && x + wide < float(BIRTH_TARGET.Width) &&
						 y + wide < float(BIRTH_TARGET.Height);
			for (size_t other = 0; other < middles.size(); ++other)
				alone &=
					other == row || std::max(std::abs(middles[other].X - x), std::abs(middles[other].Y - y)) >
										(middles[other].Z + wide) * 0.5f;
			if (!alone) continue;
			const std::byte *pixel = drawn.Bytes.data() + size_t(y) * drawn.RowStrideBytes + size_t(x) * 4;
			found.emplace_back(
				pool.Instances[pool.Blocks[0].First + row].Glow, std::to_integer<int>(pixel[2]) / 255.0f
			);
		}
		REQUIRE(found.size() >= 8);
		return found;
	};
	const auto mean = [](const std::vector<std::pair<float, float>> &found) {
		float sum = 0.0f;
		for (const auto &[glow, seen] : found)
			sum += seen;
		return sum / static_cast<float>(found.size());
	};
	const float white = mean(levels(1.0f, 0.0f)), bright = mean(levels(6.0f, 0.0f));
	CAPTURE(white, bright);
	CHECK(bright > white * 2.0f);

	auto twinkling = levels(6.0f, 1.0f);
	std::ranges::sort(twinkling);
	const size_t third = twinkling.size() / 3;
	CHECK(
		mean({twinkling.end() - ptrdiff_t(third), twinkling.end()}) >
		mean({twinkling.begin(), twinkling.begin() + ptrdiff_t(third)}) + 0.15f
	);
	for (const auto &one : twinkling)
		for (const auto &other : twinkling)
			if (one.first > other.first + 1.5f) CHECK(one.second > other.second);
}

// More change in every frame than one frame can tell the device about.
TEST_CASE("thousands of moving emitters are all drawn", "[render][gpu][particles][births]") {
	FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	constexpr float STEP = 1.0f / 60.0f;
	const uint32_t CELL = 4, ACROSS = BIRTH_TARGET.Width / CELL, DOWN = BIRTH_TARGET.Height / CELL;
	Puffs crowd(fixture, true, 230, 16'384, 0);
	const CapturedImage empty = Draw(fixture, crowd.View);
	const float metres =
		float(BIRTH_TARGET.Height) * 0.5f / std::tan(crowd.View.Camera.FieldOfViewRadians * 0.5f) / 8.0f;
	// Each stands on a cell of the picture of its own and covers it.
	std::vector<ecs::Entity> parts, emitters;
	const auto place = [&](size_t index, float nudge) {
		core::CFrame frame;
		frame.Position = {
			(float(index % ACROSS * CELL + CELL / 2) - float(BIRTH_TARGET.Width) * 0.5f + nudge) / metres,
			(float(BIRTH_TARGET.Height) * 0.5f - float(index / ACROSS * CELL + CELL / 2)) / metres,
			-8.0f
		};
		return frame;
	};
	for (size_t index = 0; index < size_t(ACROSS) * DOWN; ++index) {
		scene::PartDesc description;
		description.Simulated = false;
		description.Size = {0.001f, 0.001f, 0.001f};
		description.Frame = place(index, 0.0f);
		parts.push_back(scene::MakePart(crowd.Store, description));
		emitters.push_back(crowd.Store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter"))));
		REQUIRE(crowd.Store.SetParent(emitters.back(), parts.back()));
		auto &settings = *crowd.Store.GetMutable<effects::ParticleEmitter>(emitters.back());
		settings.Rate = 0.0f;
		settings.Speed = core::NumberRange{0.0f};
		settings.Lifetime = core::NumberRange{100.0f};
		settings.LightInfluence = 0.0f;
		settings.LockedToPart = true;
		settings.Size = core::NumberSequence{(float(CELL) + 1.0f) / metres};
		REQUIRE(effects::EmitParticles(crowd.Store, emitters.back(), 1));
	}
	REQUIRE(emitters.size() > 2'048);
	crowd.Store.DestroyInstance(crowd.Store.ParentOf(crowd.Emitter));
	const size_t all = size_t(BIRTH_TARGET.Width) * BIRTH_TARGET.Height;
	// A new one has to wait until the device has been told about it.
	for (int tick = 0; tick < 6; ++tick)
		(void)crowd.Step(STEP);
	CHECK(Count(Covered(empty, crowd.Step(STEP))) == all);
	size_t fewest = all;
	for (int tick = 0; tick < 8; ++tick) {
		for (size_t index = 0; index < parts.size(); ++index)
			crowd.Store.GetMutable<scene::Transform>(parts[index])->Frame =
				place(index, tick % 2 == 0 ? 0.25f : -0.25f);
		// One that is drawn apart from the others makes the draw list anew.
		crowd.Store.GetMutable<effects::ParticleEmitter>(emitters[0])->ZOffset =
			tick % 2 == 0 ? 0.001f : 0.0f;
		fewest = std::min(fewest, Count(Covered(empty, crowd.Step(STEP))));
	}
	CHECK(fewest * 100 > all * 99);
}
