// The renderer reads the rows of an emitter again only when its batch says that they may have
// changed, and draws what it would draw had it read them all.

#include "../RenderFixture.hpp"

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
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

TEST_SUITE_ID("engine.render.particlerowsgpu")
TEST_DEPENDS("engine.render.particlepicturegpu")

TEST_CASE("emitters that stand are not read again beside one that moves", "[render][gpu][particles]") {
	using namespace engine;
	using namespace engine::render;
	test::FixtureDevice device;
	device.Initialise();
	if (!device.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	constexpr uint32_t SIZE = 96;
	const SceneTarget target{SIZE, SIZE};

	ecs::Store store("particle-rows");
	effects::RegisterEffectClasses();
	effects::InstallParticles(store, 4096, 4096);
	store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
	std::vector<ecs::Entity> parts, emitters;
	for (int at = 0; at < 9; ++at) {
		scene::PartDesc description;
		description.Simulated = false;
		description.Frame.Position = {float(at % 3 - 1) * 6.0f, float(at / 3 - 1) * 6.0f, -12};
		parts.push_back(scene::MakePart(store, description));
		emitters.push_back(store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter"))));
		REQUIRE(store.SetParent(emitters.back(), parts.back()));
		auto *settings = store.GetMutable<effects::ParticleEmitter>(emitters.back());
		settings->Rate = 10;
		settings->Lifetime = core::NumberRange{0.5f, 0.5f};
		settings->Speed = core::NumberRange{1, 2};
		settings->Size = core::NumberSequence{1.5f};
		settings->LightInfluence = 0;
		settings->Additive = at % 2 == 0;
	}

	// The second list says of no batch when it changed.
	ParticleFrame particles;
	std::vector<ParticleBatch> untold;
	const auto draw = [&](std::span<const ParticleBatch> batches, uint64_t world, float seconds) {
		View view;
		view.World = world;
		view.WorldName = core::Name(world == 1 ? "particle-rows.told" : "particle-rows.untold");
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.5707963f;
		view.Camera.FarPlane = 100.0f;
		view.Particles = batches;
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
		return test::CaptureResource(
				   device.Render,
				   core::Name("composed-image"),
				   view.Slot,
				   SIZE,
				   SIZE,
				   test::ImageFormat::Bgra8Unorm
		)
			.Bytes;
	};

	std::vector<std::byte> last;
	for (int frame = 0; frame < 60; ++frame) {
		const float seconds = 1.0f / 30.0f;
		store.GetMutable<scene::Transform>(parts[4])->Frame.Position.X = float(frame % 20) * 0.2f - 2.0f;
		if (frame == 20) store.GetMutable<effects::ParticleEmitter>(emitters[2])->Brightness = 4;
		// One that leaves the picture, whose particles outlive the box they are asked by.
		if (frame == 30) store.GetMutable<scene::Transform>(parts[0])->Frame.Position.X = 400;
		if (frame == 45) store.GetMutable<effects::ParticleEmitter>(emitters[7])->Enabled = false;
		scene::ResolveAttachments(store);
		effects::RefreshEmitters(store);
		(void)effects::StepParticles(store, seconds);
		store.ClearChanges();
		CollectParticleBatches(store, particles);
		particles.Detach();
		if (frame == 10) {
			// Only the one that moves was changed since the last picture.
			const uint64_t newest = std::ranges::max(particles.Batches, {}, &ParticleBatch::Changed).Changed;
			CHECK(std::ranges::count(particles.Batches, newest, &ParticleBatch::Changed) == 1);
		}
		untold = particles.Batches;
		for (ParticleBatch &batch : untold)
			batch.Changed = 0;
		last = draw(particles.Batches, 1, seconds);
		INFO("frame " << frame);
		REQUIRE(last == draw(untold, 2, seconds));
	}
	const auto lit = [&] {
		return std::ranges::any_of(last, [at = size_t(0)](std::byte value) mutable {
			return at++ % 4 != 3 && std::to_integer<int>(value) > 100;
		});
	};
	CHECK(lit());

	// The contract from its other side: what no batch tells of is not read.
	const auto moved = [&](bool tell) {
		particles.ResidentRevision++;
		for (effects::EmitterBlock &block : particles.Blocks) {
			block.Frame.Position.Y += 30;
			block.Revision++;
		}
		if (tell)
			for (ParticleBatch &batch : particles.Batches)
				batch.Changed = 0;
		for (int step = 0; step < 30; ++step)
			last = draw(particles.Batches, 1, 1.0f / 30.0f);
		return lit();
	};
	CHECK(moved(false));
	CHECK_FALSE(moved(true));
}

TEST_CASE("folded emitters are in sight when each of them is", "[render][gpu][particles]") {
	using namespace engine;
	using namespace engine::render;
	test::FixtureDevice device;
	device.Initialise();
	if (!device.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	const SceneTarget target{64, 64};

	// All about the eye, row after row, so that some folds lie in sight, some out of it and some
	// across its edge.
	ecs::Store store("particle-folds");
	effects::RegisterEffectClasses();
	effects::InstallParticles(store, 65536, 4096);
	store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
	std::vector<ecs::Entity> parts;
	for (int at = 0; at < 900; ++at) {
		scene::PartDesc description;
		description.Simulated = false;
		description.Frame.Position = {
			float(at % 30 - 15) * 3.0f, float(at % 7 - 3), float(at / 30 - 15) * 3.0f
		};
		parts.push_back(scene::MakePart(store, description));
		const ecs::Entity emitter = store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
		REQUIRE(store.SetParent(emitter, parts.back()));
		auto *settings = store.GetMutable<effects::ParticleEmitter>(emitter);
		settings->Rate = 4;
		settings->Lifetime = core::NumberRange{0.5f, 1.0f};
		settings->Speed = core::NumberRange{0, 1};
		settings->Size = core::NumberSequence{0.1f};
		settings->LightInfluence = 0;
		settings->Additive = at % 3 == 0;
	}

	ParticleFrame particles;
	uint32_t fewest = UINT32_MAX, most = 0;
	for (int frame = 0; frame < 48; ++frame) {
		// A few go somewhere else and are drawn wherever one looks until their particles are gone.
		if (frame == 16)
			for (int at = 100; at < 900; at += 37)
				store.GetMutable<scene::Transform>(parts[at])->Frame.Position.Y += 40;
		scene::ResolveAttachments(store);
		effects::RefreshEmitters(store);
		(void)effects::StepParticles(store, 1.0f / 15.0f);
		store.ClearChanges();
		CollectParticleBatches(store, particles);
		// Alone in its group, each is asked for itself.
		std::vector<ParticleBatch> alone = particles.Batches;
		for (size_t at = 0; at < alone.size(); at++)
			alone[at].LightInfluence = float(at) * 1.0e-6f;
		const auto drawn = [&](std::span<const ParticleBatch> batches, uint64_t world) {
			View view;
			view.World = world;
			view.WorldName = core::Name(world == 1 ? "particle-folds.folded" : "particle-folds.alone");
			view.Target = &target;
			view.CameraFrame = core::CFrame::Angles(0.0f, float(frame) * 0.39f, 0.0f);
			view.Camera.FieldOfViewRadians = 0.9f;
			view.Camera.FarPlane = frame % 2 == 0 ? 100.0f : 20.0f;
			view.Particles = batches;
			view.ParticleRevision = particles.Revision;
			view.ParticleBirths = particles.Births;
			view.ParticleLayoutRevision = particles.LayoutRevision;
			view.ParticleResidentRevision = particles.ResidentRevision;
			view.ParticleBlocks = particles.BlockCount;
			view.ParticlePool = particles.Pool;
			view.ParticleOrigin = particles.Origin;
			view.ParticleDelta = 1.0f / 15.0f;
			view.Damage.Scene = true;
			OverlayImage overlay;
			const auto result = device.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			REQUIRE(result.Submitted);
			return result.ParticlesDrawn;
		};
		const uint32_t folded = drawn(particles.Batches, 1);
		INFO("frame " << frame);
		REQUIRE(folded == drawn(alone, 2));
		fewest = std::min(fewest, folded);
		most = std::max(most, folded);
	}
	CHECK(fewest > 0);
	CHECK(most > fewest);
	CHECK(most < 900 * 5 / 2);
}

TEST_CASE(
	"an emitter that keeps moving is drawn while its old particles can be seen", "[render][gpu][particles]"
) {
	using namespace engine;
	using namespace engine::render;
	test::FixtureDevice device;
	device.Initialise();
	if (!device.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	constexpr uint32_t SIZE = 96;
	const SceneTarget target{SIZE, SIZE};

	ecs::Store store("particle-places");
	effects::RegisterEffectClasses();
	effects::InstallParticles(store, 16384, 16384);
	store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
	std::vector<ecs::Entity> parts;
	for (int at = 0; at < 40; ++at) {
		scene::PartDesc description;
		description.Simulated = false;
		parts.push_back(scene::MakePart(store, description));
		const ecs::Entity emitter = store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
		REQUIRE(store.SetParent(emitter, parts.back()));
		auto *settings = store.GetMutable<effects::ParticleEmitter>(emitter);
		settings->Rate = 20;
		settings->Lifetime = core::NumberRange{0.3f, 1.0f};
		settings->Speed = core::NumberRange{0, 1};
		settings->Acceleration = {0, -1, 0};
		settings->Size = core::NumberSequence{0.4f};
		settings->LightInfluence = 0;
		settings->LockedToPart = at % 5 == 4;
	}

	ParticleFrame particles;
	uint64_t drawnByBox = 0, drawnAlways = 0;
	bool leftBehind = false;
	const auto lit = [](const std::vector<std::byte> &picture) {
		return std::ranges::any_of(picture, [at = size_t(0)](std::byte value) mutable {
			return at++ % 4 != 3 && std::to_integer<int>(value) > 100;
		});
	};
	for (int frame = 0; frame < 130; ++frame) {
		constexpr float SECONDS = 1.0f / 20.0f;
		// All go round the eye together. The last fifty frames they stay behind it.
		for (size_t at = 0; at < parts.size(); ++at) {
			const float turn = frame < 80 ? float(frame) * 0.12f : 3.14159f;
			const core::Vector3 place{
				float(at % 8) - 3.5f, float(at / 8) - 2.0f + float(frame % 2) * 0.1f, -14
			};
			store.GetMutable<scene::Transform>(parts[at])->Frame =
				core::CFrame::Angles(0, turn, 0) * core::CFrame{place};
		}
		scene::ResolveAttachments(store);
		effects::RefreshEmitters(store);
		(void)effects::StepParticles(store, SECONDS);
		store.ClearChanges();
		CollectParticleBatches(store, particles);
		particles.Detach();
		// The same but for a push that moves nothing. As it is another one every time, nobody can
		// tell where the living ones are, and all are drawn.
		std::vector<effects::EmitterBlock> blocks = particles.Blocks;
		std::vector<ParticleBatch> always = particles.Batches;
		for (ParticleBatch &batch : always) {
			effects::EmitterBlock &block = blocks[size_t(batch.Block - particles.Blocks.data())];
			block.Acceleration.X = float(frame % 2 + 1) * 1.0e-20f;
			batch.Block = &block;
		}
		const auto draw = [&](std::span<const ParticleBatch> batches, uint64_t world, uint64_t &drawn) {
			View view;
			view.World = world;
			view.WorldName = core::Name(world == 1 ? "particle-places.box" : "particle-places.always");
			view.Target = &target;
			view.Camera.FieldOfViewRadians = 0.9f;
			view.Camera.FarPlane = 100.0f;
			view.Particles = batches;
			view.ParticleRevision = particles.Revision;
			view.ParticleBirths = particles.Births;
			view.ParticleLayoutRevision = particles.LayoutRevision;
			view.ParticleResidentRevision = particles.ResidentRevision;
			view.ParticleBlocks = particles.BlockCount;
			view.ParticlePool = particles.Pool;
			view.ParticleOrigin = particles.Origin;
			view.ParticleDelta = SECONDS;
			view.Damage.Scene = true;
			OverlayImage overlay;
			const auto result = device.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			REQUIRE(result.Submitted);
			drawn = result.ParticlesDrawn;
			return test::CaptureResource(
					   device.Render,
					   core::Name("composed-image"),
					   view.Slot,
					   SIZE,
					   SIZE,
					   test::ImageFormat::Bgra8Unorm
			)
				.Bytes;
		};
		uint64_t boxed = 0, whole = 0;
		const auto picture = draw(particles.Batches, 1, boxed);
		INFO("frame " << frame);
		REQUIRE(picture == draw(always, 2, whole));
		drawnByBox += boxed;
		drawnAlways += whole;
		const float ahead = store.Get<scene::Transform>(parts[0])->Frame.Position.Z;
		leftBehind = leftBehind || (ahead > 2 && lit(picture));
		// Every box of the places in sight is forgotten two lives after them.
		if (frame >= 80 + 2 * 20 + 1) CHECK(boxed == 0);
	}
	CHECK(leftBehind);
	CHECK(drawnByBox > 0);
	CHECK(drawnByBox < drawnAlways * 9 / 10);
}
