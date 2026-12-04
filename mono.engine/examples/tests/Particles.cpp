// The night fair particle scene: the four flipbook fox bays, the effect stalls,
// the beam and trail, and the firefly grid, simulated by the particle step.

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

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.examples.particles")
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

	constexpr std::string_view FOX_TEXTURE = "effects/fox_dance.atex";

	// The packaged atlas, read the way the client reads it.
	engine::assets::TextureData ReadFoxAtlas() {
		const std::filesystem::path path = engine::core::Paths::Assets() / "examples" / FOX_TEXTURE;
		std::ifstream input(path, std::ios::binary | std::ios::ate);
		REQUIRE(input.good());
		std::vector<std::byte> bytes(static_cast<size_t>(input.tellg()));
		input.seekg(0);
		input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		REQUIRE(input.good());

		engine::assets::TextureData atlas;
		engine::core::ByteReader reader(bytes);
		REQUIRE(engine::assets::Texture::Read(reader, atlas));
		return atlas;
	}

	// Records the atlas facts into the world, which is what a client does when
	// the texture arrives and what the scene's flipbook check waits for.
	void RecordFoxAtlas(Store &store, const engine::assets::TextureData &atlas) {
		REQUIRE(
			engine::scene::RecordTexture(
				store,
				Name(FOX_TEXTURE),
				{.Side = atlas.FlipbookSide,
				 .Frames = atlas.FlipbookFrames,
				 .FrameRate = atlas.FlipbookFrameRate,
				 .FrameDurations = atlas.FlipbookFrameDurations,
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
		const ParticleEmitter &Fox(std::string_view bay) {
			const Entity host = InScene(World, bay);
			INFO(bay);
			REQUIRE(host != engine::ecs::NULL_ENTITY);
			const Entity found = World.FindFirstChild(host, std::string(bay) + "Foxes", true);
			REQUIRE(found != engine::ecs::NULL_ENTITY);
			const auto *emitter = World.Get<ParticleEmitter>(found);
			REQUIRE(emitter != nullptr);
			return *emitter;
		}
	};
}

TEST_CASE("the packaged particle flipbook resolves without a CDN", "[examples][scene][particles]") {
	const StagedAssets assets;
	const engine::assets::TextureData atlas = ReadFoxAtlas();
	CHECK(atlas.IsFlipbook());
	CHECK(atlas.FlipbookSide == 8);
	CHECK(atlas.FlipbookFrames == 64);
	CHECK(atlas.FlipbookFrameRate == Approx(24.0f).margin(0.1f));

	// The scene's Heartbeat asserts the recorded facts; an error here is one of
	// those asserts failing.
	Fair fair;
	RecordFoxAtlas(fair.World, atlas);
	fair.Systems.Tick(fair.World, 1.0f / 60.0f);
	INFO(fair.Runtime->LastError());
	CHECK(fair.Runtime->LastError().empty());
}

TEST_CASE("the night fair plays every flipbook mode from one atlas", "[examples][scene][particles]") {
	const StagedAssets assets;
	Fair fair;

	struct Bay {
		const char *Name;
		FlipbookMode Mode;
		bool RandomStart;
	};
	for (const Bay bay : {
			 Bay{"OneShot", FlipbookMode::OneShot, false},
			 Bay{"Loop", FlipbookMode::Loop, true},
			 Bay{"PingPong", FlipbookMode::PingPong, true},
			 Bay{"Random", FlipbookMode::Random, false},
		 }) {
		INFO(bay.Name);
		const ParticleEmitter &fox = fair.Fox(bay.Name);
		CHECK(fox.Texture == Name(FOX_TEXTURE));
		CHECK(fox.Flipbook == FlipbookLayout::Grid8x8);
		CHECK(fox.FlipbookPlayback == bay.Mode);
		CHECK(fox.FlipbookStartRandom == bay.RandomStart);
		// Zero adopts the baked count rather than a second copy of it.
		CHECK(fox.FlipbookFrames == 0);
	}

	// The OneShot fox hangs off an Attachment, the resolve beams and trails share.
	const Entity stage = fair.World.FindFirstChild(InScene(fair.World, "OneShot"), "FoxStage");
	REQUIRE(stage != engine::ecs::NULL_ENTITY);
	CHECK(fair.World.ClassOf(stage) == engine::ecs::Classes::Find(Name("Attachment")));
	CHECK(fair.World.FindFirstChild(stage, "OneShotFoxes") != engine::ecs::NULL_ENTITY);
}

TEST_CASE("the night fair's stalls, beam, trail and firefly grid all emit", "[examples][scene][particles]") {
	const StagedAssets assets;
	Fair fair;
	Store &world = fair.World;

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
	RecordFoxAtlas(world, ReadFoxAtlas());
	engine::effects::InstallParticles(world, static_cast<uint32_t>(fireflies + 64) * 16);
	engine::effects::ParticleStatistics statistics;
	for (int tick = 0; tick < 60; ++tick) {
		fair.Systems.Tick(world, 1.0f / 60.0f);
		world.FlushSignals();
		engine::scene::ResolveAttachments(world);
		(void)engine::effects::RefreshEmitters(world);
		statistics = engine::effects::StepParticles(world, 1.0f / 60.0f);
	}
	INFO(fair.Runtime->LastError());
	CHECK(fair.Runtime->LastError().empty());
	CHECK(statistics.EmittersRefused == 0);
	CHECK(statistics.Live > fireflies);

	const engine::core::CFrame after = world.Get<engine::scene::Transform>(sparkler)->Frame;
	CHECK(after.QuaternionY != Approx(before.QuaternionY).margin(1e-3f));
}
