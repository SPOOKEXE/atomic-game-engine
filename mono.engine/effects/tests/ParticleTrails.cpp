// What a firework asks of particles: light beyond white, sizes that differ, rounds of
// even births, a flicker each to its own, and trails laid along other particles.
//
// The device repeats all of it, and `engine.render.particlebirthsgpu` holds the two together.

#include "HostileRows.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/ecs/TypeDescriptor.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <vector>

TEST_SUITE_ID("engine.effects.particle_trails")
TEST_DEPENDS("engine.effects.particles")

namespace {
	using namespace engine;
	using core::Color3;
	using core::Vector3;
	using effects::ParticleEmitter;
	using effects::ParticleSystem;

	constexpr float STEP = 1.0f / 60.0f;

	struct World {
		ecs::Store Store{"particle-trails"};
		ecs::Entity Part;

		World() {
			effects::RegisterEffectClasses();
			effects::InstallParticles(Store, 65'536);
			scene::PartDesc description;
			description.Simulated = false;
			// Births are spread through it, and a trail's about the particle it is laid along.
			description.Size = {0.01f, 0.01f, 0.01f};
			Part = scene::MakePart(Store, description);
		}

		ecs::Entity Emitter() {
			const ecs::Entity made = Store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
			REQUIRE(Store.SetParent(made, Part));
			Settings(made).Rate = 0.0f;
			return made;
		}

		ParticleEmitter &Settings(ecs::Entity emitter) {
			return *Store.GetMutable<ParticleEmitter>(emitter);
		}

		void Refresh() {
			scene::ResolveAttachments(Store);
			effects::RefreshEmitters(Store);
		}

		void Step(int ticks = 1) {
			for (int tick = 0; tick < ticks; ++tick) {
				Refresh();
				(void)effects::StepParticles(Store, STEP);
			}
		}

		ParticleSystem &Pool() {
			return *Store.ResourceMutable<ParticleSystem>();
		}

		uint32_t Slot(ecs::Entity emitter) {
			return Store.Get<effects::EmitterSlot>(emitter)->Index;
		}

		uint32_t Live(ecs::Entity emitter) {
			const uint32_t slot = Slot(emitter);
			return slot == effects::NO_SLOT ? 0 : Pool().RuntimeStates[slot].Live;
		}

		std::vector<effects::ParticleState> States(ecs::Entity emitter) {
			const auto from = Pool().States.begin() + Pool().Blocks[Slot(emitter)].First;
			return {from, from + Live(emitter)};
		}

		std::vector<effects::ParticleInstance> Shown(ecs::Entity emitter) {
			const auto from = Pool().Instances.begin() + Pool().Blocks[Slot(emitter)].First;
			return {from, from + Live(emitter)};
		}
	};

	float Channel(const effects::ParticleInstance &particle, int channel) {
		return static_cast<float>((particle.Colour >> (channel * 8)) & 0xFFu) / 255.0f * particle.Glow;
	}
}

TEST_CASE("a colour brighter than white keeps its hue and its light", "[effects][trails]") {
	World world;
	const ecs::Entity emitter = world.Emitter();
	auto &settings = world.Settings(emitter);
	settings.Speed = core::NumberRange{0.0f};
	settings.Lifetime = core::NumberRange{1.0f};
	settings.Brightness = 4.0f;
	// A curve of brightness is one of colour: two, a half and nothing times the hue.
	settings.Colour = core::ColorSequence{Color3{2.0f, 1.0f, 0.5f}, Color3{0.0f, 0.0f, 0.0f}};
	REQUIRE(effects::EmitParticles(world.Store, emitter, 1));
	world.Step();
	const auto born = world.Shown(emitter);
	REQUIRE(born.size() == 1);
	CHECK(Channel(born[0], 0) == Catch::Approx(8.0f).margin(0.05f));
	CHECK(Channel(born[0], 1) == Catch::Approx(4.0f).margin(0.05f));
	CHECK(Channel(born[0], 2) == Catch::Approx(2.0f).margin(0.05f));
	world.Step(30);
	CHECK(Channel(world.Shown(emitter)[0], 0) == Catch::Approx(4.0f).margin(0.3f));

	// What is no brighter than white is as it was: all of it in the colour.
	world.Settings(emitter).Brightness = 0.25f;
	settings.Colour = core::ColorSequence{Color3{1.0f, 0.5f, 0.0f}};
	world.Step();
	CHECK(world.Shown(emitter)[0].Glow == 1.0f);
	CHECK(Channel(world.Shown(emitter)[0], 0) == Catch::Approx(0.25f).margin(0.01f));

	// A picture without more than white is held to it, and a mesh's glow is lit apart.
	settings.Brightness = 4.0f;
	effects::ParticleCurves curves;
	effects::SampleCurves(settings, curves);
	CHECK(curves.Glow[0] == 4.0f);
	effects::HoldToWhite(curves);
	CHECK(curves.Glow[0] == 1.0f);
	CHECK((curves.Colour[0] & 0xFFFFu) == 0xFFFFu);
	effects::SampleCurves(settings, curves, true);
	CHECK(curves.Glow[0] == 1.0f);
}

TEST_CASE("a size envelope and a flicker differ from particle to particle", "[effects][trails]") {
	World world;
	const ecs::Entity emitter = world.Emitter();
	auto &settings = world.Settings(emitter);
	settings.Lifetime = core::NumberRange{5.0f};
	settings.Size = core::NumberSequence{2.0f};
	for (uint32_t key = 0; key < settings.Size.Count; ++key)
		settings.Size.Keypoints[key].Envelope = 0.5f;
	settings.Flicker = 0.8f;
	settings.FlickerRate = 10.0f;
	REQUIRE(effects::EmitParticles(world.Store, emitter, 400));
	world.Step();
	float smallest = 100.0f, largest = 0.0f, dimmest = 100.0f, brightest = 0.0f;
	const auto shown = world.Shown(emitter);
	REQUIRE(shown.size() == 400);
	for (const auto &particle : shown) {
		const float width = effects::UnpackParticleWidth(particle.Size);
		smallest = std::min(smallest, width);
		largest = std::max(largest, width);
		dimmest = std::min(dimmest, particle.Glow);
		brightest = std::max(brightest, particle.Glow);
	}
	CHECK(smallest >= 1.49f);
	CHECK(smallest < 1.55f);
	CHECK(largest <= 2.51f);
	CHECK(largest > 2.45f);
	CHECK(dimmest >= 0.19f);
	CHECK(dimmest < 0.4f);
	CHECK(brightest <= 1.0f);
	CHECK(brightest > 0.9f);

	// It moves by small steps, keeps its size, and has been bright and dim within a second.
	const float width = effects::UnpackParticleWidth(shown[0].Size);
	float before = shown[0].Glow, low = before, high = before;
	for (int tick = 0; tick < 90; ++tick) {
		world.Step();
		const auto now = world.Shown(emitter)[0];
		CHECK(std::abs(now.Glow - before) < 0.8f * 10.0f * STEP * 1.6f);
		CHECK(effects::UnpackParticleWidth(now.Size) == width);
		before = now.Glow;
		low = std::min(low, before);
		high = std::max(high, before);
	}
	CHECK(high - low > 0.4f);
}

TEST_CASE("even births stand as far apart as so many can", "[effects][trails]") {
	World world;
	const ecs::Entity emitter = world.Emitter();
	auto &settings = world.Settings(emitter);
	settings.Lifetime = core::NumberRange{5.0f};
	settings.Speed = core::NumberRange{10.0f};
	settings.SpreadAngle = {0.0f, 0.0f};
	settings.ShapeStyle = effects::ParticleShapeStyle::Surface;
	settings.Shape = effects::ParticleShape::Sphere;
	constexpr int COUNT = 72;
	settings.EvenCount = COUNT;
	const auto ways = [&](uint32_t count) {
		effects::ClearParticles(world.Store, emitter);
		world.Step();
		REQUIRE(effects::EmitParticles(world.Store, emitter, count));
		world.Step();
		std::vector<Vector3> found;
		for (const auto &state : world.States(emitter))
			found.push_back(state.Velocity.Unit());
		REQUIRE(found.size() == count);
		return found;
	};
	// The least angle between any two, as its cosine.
	const auto closest = [](const std::vector<Vector3> &all) {
		float most = -1.0f;
		for (size_t one = 0; one < all.size(); ++one)
			for (size_t other = 0; other < one; ++other)
				most = std::max(most, all[one].Dot(all[other]));
		return most;
	};
	const auto sphere = ways(COUNT);
	Vector3 sum;
	for (const Vector3 &way : sphere)
		sum = sum + way;
	CHECK(sum.Magnitude() / COUNT < 0.02f);
	// 72 caps over a whole sphere can be 27 degrees apart at best; a random round has two
	// within three or so.
	CHECK(closest(sphere) < std::cos(17.0f * 3.14159f / 180.0f));

	// Rounds that turn are each as even and do not repeat each other.
	world.Settings(emitter).EvenTurned = true;
	const auto turned = ways(COUNT * 2);
	const std::vector<Vector3> first(turned.begin(), turned.begin() + COUNT);
	const std::vector<Vector3> second(turned.begin() + COUNT, turned.end());
	CHECK(closest(first) == Catch::Approx(closest(sphere)).margin(0.001f));
	CHECK(closest(second) == Catch::Approx(closest(sphere)).margin(0.001f));
	CHECK(first[0].Dot(second[0]) < 0.999f);

	// Three in a disc are a third of a turn apart in one plane, whichever way that lies.
	world.Settings(emitter).Shape = effects::ParticleShape::Disc;
	settings.EvenCount = 3;
	const auto split = ways(3);
	CHECK(split[0].Dot(split[1]) == Catch::Approx(-0.5f).margin(0.001f));
	CHECK(split[1].Dot(split[2]) == Catch::Approx(-0.5f).margin(0.001f));
	CHECK((split[0] + split[1] + split[2]).Magnitude() < 0.001f);
}

TEST_CASE("a trail lies along the paths of the particles it follows", "[effects][trails]") {
	World world;
	const ecs::Entity stars = world.Emitter(), sparks = world.Emitter();
	auto &star = world.Settings(stars);
	star.Lifetime = core::NumberRange{1.0f};
	star.Speed = core::NumberRange{20.0f};
	star.SpreadAngle = {180.0f, 180.0f};
	star.Acceleration = {0.0f, -10.0f, 0.0f};
	star.Drag = 1.0f;
	auto &spark = world.Settings(sparks);
	spark.TrailOf = stars;
	spark.Rate = 100.0f;
	spark.Lifetime = core::NumberRange{0.5f};
	spark.Speed = core::NumberRange{0.0f};
	spark.Acceleration = {};
	// Followed though it comes later in the world, and nothing until there is something.
	world.Step(3);
	CHECK(world.Live(sparks) == 0);
	CHECK_FALSE(effects::EmitParticles(world.Store, sparks, 5));

	constexpr uint32_t STARS = 12;
	REQUIRE(effects::EmitParticles(world.Store, stars, STARS));
	std::vector<std::vector<Vector3>> paths(STARS);
	for (int tick = 0; tick < 30; ++tick) {
		world.Step();
		const auto now = world.States(stars);
		REQUIRE(now.size() == STARS);
		for (uint32_t at = 0; at < STARS; ++at)
			paths[at].push_back(now[at].Position);
	}
	// As many as the rate says along each, and each on the way its star took, though that
	// went a third of a metre in a tick.
	const auto laid = world.States(sparks);
	CHECK(std::abs(static_cast<int>(laid.size()) - int(STARS) * 49) < int(STARS) * 3);
	std::map<size_t, int> counts;
	float farthest = 0.0f;
	std::set<int> places;
	for (const auto &state : laid) {
		float nearest = 1000.0f;
		size_t path = 0;
		for (size_t at = 0; at < paths.size(); ++at) {
			Vector3 from = paths[at].front();
			for (const Vector3 &to : paths[at]) {
				const Vector3 way = to - from;
				const float share =
					std::clamp((state.Position - from).Dot(way) / std::max(way.Dot(way), 1e-9f), 0.0f, 1.0f);
				const float apart = (state.Position - (from + way * share)).Magnitude();
				if (apart < nearest) {
					nearest = apart;
					path = at;
				}
				from = to;
			}
		}
		farthest = std::max(farthest, nearest);
		counts[path]++;
		places.insert(static_cast<int>(std::lround(state.Age / STEP * 8.0f)));
	}
	CHECK(farthest < 0.02f);
	CHECK(counts.size() == STARS);
	// Born all through a tick, not in one clump at the end of each.
	CHECK(places.size() > 150);

	// They stay behind and fade after the stars are gone, and take some speed along if asked.
	world.Step(33);
	CHECK(world.Live(stars) == 0);
	CHECK(world.Live(sparks) > STARS * 20);
	world.Settings(sparks).VelocityInheritance = 0.5f;
	REQUIRE(effects::EmitParticles(world.Store, stars, 1));
	effects::ClearParticles(world.Store, sparks);
	world.Step(4);
	const auto moving = world.States(sparks);
	REQUIRE_FALSE(moving.empty());
	CHECK(moving[0].Velocity.Magnitude() > 8.0f);
	CHECK(moving[0].Velocity.Magnitude() < 11.0f);

	// Nobody lays along a trail, or along nothing.
	const ecs::Entity third = world.Emitter();
	world.Settings(third).TrailOf = sparks;
	world.Settings(third).Rate = 50.0f;
	world.Step(5);
	CHECK(world.Live(third) == 0);
	world.Store.Destroy(stars);
	world.Step(60);
	CHECK(world.Live(sparks) == 0);
}

TEST_CASE("a trail on the device has a lane for every particle it follows", "[effects][trails][device]") {
	World world;
	world.Pool().DeviceStepped = true;
	const ecs::Entity stars = world.Emitter(), sparks = world.Emitter();
	world.Settings(stars).Lifetime = core::NumberRange{1.0f, 2.0f};
	world.Settings(sparks).TrailOf = stars;
	world.Settings(sparks).Rate = 40.0f;
	world.Settings(sparks).Lifetime = core::NumberRange{0.5f, 1.0f};
	REQUIRE(effects::EmitParticles(world.Store, stars, 100));
	world.Step();
	REQUIRE(world.Slot(sparks) != effects::NO_SLOT);
	const auto block = world.Pool().Blocks[world.Slot(sparks)];
	const uint32_t followed = world.Pool().Blocks[world.Slot(stars)].Capacity;
	CHECK(block.Source == world.Slot(stars));
	CHECK(block.TrailRate == 40.0f);
	CHECK(followed >= 100);
	CHECK(block.Lanes >= followed);
	CHECK(block.Capacity / block.Lanes >= 41);
	CHECK(block.Capacity % block.Lanes == 0);

	// A rate it has room for changes what the device is told and moves nothing. One it has
	// not gets new rows.
	const uint32_t revision = block.Revision;
	world.Settings(sparks).Rate = 45.0f;
	world.Step();
	const auto faster = world.Pool().Blocks[world.Slot(sparks)];
	CHECK(faster.First == block.First);
	CHECK(faster.TrailRate == 45.0f);
	CHECK(faster.Revision != revision);
	world.Settings(sparks).Rate = 200.0f;
	world.Step();
	const auto fastest = world.Pool().Blocks[world.Slot(sparks)];
	CHECK(fastest.Capacity / fastest.Lanes >= 200);

	// With nothing left to follow it gives its rows back once its own have faded.
	world.Store.Destroy(stars);
	world.Step(120);
	CHECK(world.Slot(sparks) == effects::NO_SLOT);
}

TEST_CASE("what a firework asks of an emitter crosses a file", "[effects][trails][hostile]") {
	effects::RegisterEffectClasses();
	const auto &type =
		ecs::Components::Describe(ecs::Components::Find(core::Name("effects.ParticleEmitter")));
	ParticleEmitter emitter;
	const auto written = [&] {
		core::ByteWriter bytes;
		type.Write(bytes, &emitter, 1);
		return std::vector<std::byte>(bytes.Bytes().begin(), bytes.Bytes().end());
	};
	const size_t plain = written().size();
	emitter.Flicker = 0.5f;
	emitter.FlickerRate = 30.0f;
	emitter.EvenCount = 72;
	emitter.EvenTurned = true;
	emitter.TrailOf = ecs::Entity{77};
	const auto bytes = written();
	CHECK(bytes.size() > plain);
	ParticleEmitter restored;
	core::ByteReader reader(bytes);
	type.Read(reader, &restored, 1);
	CHECK_FALSE(reader.Failed());
	CHECK(reader.Remaining() == 0);
	CHECK(restored.Flicker == 0.5f);
	CHECK(restored.FlickerRate == 30.0f);
	CHECK(restored.EvenCount == 72);
	CHECK(restored.EvenTurned);
	CHECK(restored.TrailOf == ecs::Entity{77});

	effects::testing::CheckHeldToSetters<ParticleEmitter>(
		"ParticleEmitter",
		"effects.ParticleEmitter",
		{{&ParticleEmitter::Flicker, "Flicker"}, {&ParticleEmitter::FlickerRate, "FlickerRate"}},
		{{&ParticleEmitter::EvenCount, "EvenCount"}}
	);

	// An emitter that follows itself, or numbers past any use, come to nothing worse.
	World world;
	const ecs::Entity self = world.Emitter();
	auto &settings = world.Settings(self);
	settings.TrailOf = self;
	settings.Rate = 1.0e9f;
	settings.EvenCount = effects::MAX_EVEN_COUNT;
	world.Step(3);
	CHECK(world.Live(self) == 0);
	const ecs::Entity source = world.Emitter();
	world.Settings(source).Rate = 200.0f;
	world.Settings(self).TrailOf = source;
	world.Step(30);
	CHECK(world.Live(self) <= world.Pool().TrailCeiling);
}
