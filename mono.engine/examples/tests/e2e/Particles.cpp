// The night fair particle scene: the four flipbook fox bays, the effect stalls,
// the beam and trail, and the firefly grid, simulated by the particle step.

#include <engine/assets/Packaged.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/TextureCatalogue.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.examples.e2e.particles")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")
TEST_DEPENDS("engine.effects.particles")
TEST_DEPENDS("engine.effects.ribbon")

using Catch::Approx;
using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Scheduler;
using engine::ecs::Store;
using engine::effects::FlipbookLayout;
using engine::effects::FlipbookMode;
using engine::effects::ParticleEmitter;

namespace {
	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	constexpr std::string_view BACKFLIP = "demoassets/Particles/image/fox_backflip.atex";
	constexpr std::string_view JUMP = "demoassets/Particles/image/fox_jump.atex";

	// A shipped sheet, read from where the client reads it.
	engine::assets::TextureData ReadSheet(std::string_view texture) {
		const auto bytes = engine::assets::ReadPackaged(engine::assets::PackagedRoot(), texture);
		REQUIRE(bytes.has_value());

		engine::assets::TextureData sheet;
		engine::core::ByteReader reader(*bytes);
		REQUIRE(engine::assets::Texture::Read(reader, sheet));
		return sheet;
	}

	// Records a sheet's facts into the world, which is what a client does when
	// the texture arrives and what the scene's flipbook check waits for.
	void RecordSheet(Store &store, std::string_view texture, const engine::assets::TextureData &sheet) {
		REQUIRE(
			engine::scene::RecordTexture(
				store,
				Name(texture),
				{.Side = sheet.FlipbookSide,
				 .Frames = sheet.FlipbookFrames,
				 .FrameRate = sheet.FlipbookFrameRate,
				 .FrameDurations = sheet.FlipbookFrameDurations,
				 .CumulativeEnds = {}}
			)
		);
	}

	Entity InScene(Store &store, std::string_view name) {
		return store.FindFirstChild(engine::scene::WorkspaceOf(store), name);
	}

	struct Fair {
		Store World{"particles.fair"};
		Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;

		Fair() {
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath("Particles.luau"), error, &Runtime
			);
			INFO(error);
			REQUIRE(loaded);
			REQUIRE(Runtime != nullptr);
		}

		// The emitter a named fox bay carries, wherever under the bay it hangs.
		Entity Fox(std::string_view bay) {
			const Entity host = InScene(World, bay);
			INFO(bay);
			REQUIRE(host != engine::ecs::NULL_ENTITY);
			const Entity found = World.FindFirstChild(host, std::string(bay) + "Foxes", true);
			REQUIRE(found != engine::ecs::NULL_ENTITY);
			return found;
		}
	};
}

// The shipped sheets resolve without a content source, every fox bay plays its flipbook
// mode from one of them and shows no clear cell, and once simulated as a client does,
// every stall, the beam, the trail and the firefly grid emit with the scene's Heartbeat
// checks of the recorded sheets passing.
TEST_CASE(
	"the night fair plays every flipbook mode and every emitter from two sheets",
	"[examples][scene][particles]"
) {
	const StagedAssets assets;
	const engine::assets::TextureData backflip = ReadSheet(BACKFLIP);
	const engine::assets::TextureData jump = ReadSheet(JUMP);
	for (const auto *sheet : {&backflip, &jump}) {
		CHECK(sheet->FlipbookSide == 8);
		CHECK(sheet->FlipbookFrameRate == Approx(24.0f).margin(0.1f));
	}
	CHECK(backflip.FlipbookFrames == 48);
	CHECK(jump.FlipbookFrames == 59);

	Fair fair;
	Store &world = fair.World;
	struct Bay {
		const char *Name;
		std::string_view Texture;
		uint32_t Frames;
		FlipbookMode Mode;
		bool RandomStart;
	};
	const std::array bays{
		Bay{"OneShot", BACKFLIP, 48, FlipbookMode::OneShot, false},
		Bay{"Loop", BACKFLIP, 48, FlipbookMode::Loop, true},
		Bay{"PingPong", JUMP, 59, FlipbookMode::PingPong, true},
		Bay{"Random", JUMP, 59, FlipbookMode::Random, false},
	};
	for (const Bay &bay : bays) {
		INFO(bay.Name);
		const auto *settings = world.Get<ParticleEmitter>(fair.Fox(bay.Name));
		REQUIRE(settings != nullptr);
		const ParticleEmitter &fox = *settings;
		CHECK(fox.Texture == Name(bay.Texture));
		CHECK(fox.Flipbook == FlipbookLayout::Grid8x8);
		CHECK(fox.FlipbookPlayback == bay.Mode);
		CHECK(fox.FlipbookStartRandom == bay.RandomStart);
		// Zero adopts the baked count and speed rather than a second copy of them.
		CHECK(fox.FlipbookFrames == 0);
		CHECK(fox.FlipbookFramerate.Maximum == 0.0f);
	}

	// The OneShot fox hangs off an Attachment, the resolve beams and trails share.
	const Entity stage = fair.World.FindFirstChild(InScene(fair.World, "OneShot"), "FoxStage");
	REQUIRE(stage != engine::ecs::NULL_ENTITY);
	CHECK(fair.World.ClassOf(stage) == engine::ecs::Classes::Find(Name("Attachment")));
	CHECK(fair.World.FindFirstChild(stage, "OneShotFoxes") != engine::ecs::NULL_ENTITY);

	// The firefly grid: invisible hosts, one emitter each, submitting nothing.
	const engine::ecs::ClassId emitterClass = engine::ecs::Classes::Find(Name("ParticleEmitter"));
	size_t fireflies = 0;
	world.EachChild(engine::scene::WorkspaceOf(world), [&](Entity child) {
		if (world.InstanceNameOf(child) != Name("Firefly")) return;
		const auto *visual = world.Get<engine::scene::Visual>(child);
		REQUIRE(visual != nullptr);
		CHECK_FALSE(visual->Visible);
		const Entity emitter = world.FindFirstChildOfClass(child, emitterClass);
		CHECK(emitter != engine::ecs::NULL_ENTITY);
		fireflies++;
	});
	CHECK(fireflies >= 1024);

	// The stall emitters, each with the property it exists to show.
	const auto stall = [&](const char *pedestal, const char *name) -> const ParticleEmitter & {
		const Entity host = InScene(world, pedestal);
		INFO(pedestal);
		REQUIRE(host != engine::ecs::NULL_ENTITY);
		const Entity emitter = world.FindFirstChild(host, name);
		REQUIRE(emitter != engine::ecs::NULL_ENTITY);
		const auto *component = world.Get<ParticleEmitter>(emitter);
		REQUIRE(component != nullptr);
		return *component;
	};
	CHECK(stall("PlumeStall", "Plume").Rate == Approx(40.0f));
	CHECK(stall("ShellStall", "Shell").Shape == engine::effects::ParticleShape::Sphere);
	CHECK(stall("ShellStall", "Shell").Additive);
	CHECK(stall("ConfettiStall", "Confetti").Acceleration.Y < 0.0f);
	CHECK(stall("VortexStall", "Vortex").ShapeDirection == engine::effects::ParticleShapeDirection::Inward);

	// The beam joins the two lantern posts.
	const Entity left = InScene(world, "LeftPost");
	REQUIRE(left != engine::ecs::NULL_ENTITY);
	const auto *beam = world.Get<engine::effects::Beam>(world.FindFirstChild(left, "StageArc"));
	REQUIRE(beam != nullptr);
	CHECK(world.Alive(beam->Attachment0));
	CHECK(world.Alive(beam->Attachment1));
	CHECK(beam->Attachment0 != beam->Attachment1);

	// The sparkler spins under its trail.
	const Entity sparkler = InScene(world, "Sparkler");
	REQUIRE(sparkler != engine::ecs::NULL_ENTITY);
	const auto *trail = world.Get<engine::effects::Trail>(world.FindFirstChild(sparkler, "SparklerTrail"));
	REQUIRE(trail != nullptr);
	CHECK(world.Alive(trail->Attachment0));
	const engine::core::CFrame before = world.Get<engine::scene::Transform>(sparkler)->Frame;

	// Simulate as a client does: resolve attachments, refresh emitters, step.
	// Every emitter claims a block and particles come alive.
	RecordSheet(world, BACKFLIP, backflip);
	RecordSheet(world, JUMP, jump);
	engine::effects::InstallParticles(world, static_cast<uint32_t>(fireflies + 64) * 16);
	engine::effects::ParticleStatistics statistics;
	for (int tick = 0; tick < 60; ++tick) {
		fair.Systems.Tick(world, 1.0f / 60.0f);
		world.FlushSignals();
		engine::scene::ResolveAttachments(world);
		(void)engine::effects::RefreshEmitters(world);
		statistics = engine::effects::StepParticles(world, 1.0f / 60.0f);

		const auto *particles = world.Resource<engine::effects::ParticleSystem>();
		for (const Bay &bay : bays) {
			INFO(bay.Name);
			const uint32_t slot = world.Get<engine::effects::EmitterSlot>(fair.Fox(bay.Name))->Index;
			REQUIRE(slot != engine::effects::NO_SLOT);
			const uint32_t first = particles->Blocks[slot].First;
			REQUIRE(particles->RuntimeStates[slot].Live > 0);
			for (uint32_t row = first; row < first + particles->RuntimeStates[slot].Live; ++row)
				CHECK((particles->Instances[row].RotationAndCell >> 16) < bay.Frames);
		}
	}
	INFO(fair.Runtime->LastError());
	CHECK(fair.Runtime->LastError().empty());
	CHECK(statistics.EmittersRefused == 0);
	CHECK(statistics.Live > fireflies);

	const engine::core::CFrame after = world.Get<engine::scene::Transform>(sparkler)->Frame;
	CHECK(after.QuaternionY != Approx(before.QuaternionY).margin(1e-3f));
}
