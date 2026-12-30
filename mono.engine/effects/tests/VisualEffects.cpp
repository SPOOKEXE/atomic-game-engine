// Effects made of several parts: when each part is asked for something, that a
// particle's birth and death start what they should where they should, and that a
// play is the same to one who joins late.

#include "HostileRows.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/ecs/TypeDescriptor.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <map>
#include <random>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.effects.visual_effects")
TEST_DEPENDS("engine.effects.particles")

using namespace engine;
using core::Name;
using core::NumberRange;
using core::Vector3;
using ecs::Entity;
using ecs::Store;
using effects::EffectEvent;
using effects::EffectRuns;
using effects::EffectTrigger;
using effects::ParticleEmitter;
using effects::ParticleSystem;
using effects::VisualEffect;

namespace {
	constexpr float STEP = 1.0f / 60.0f;

	struct World {
		Store Rows{"visual_effects_test"};
		Entity Part, Effect;

		explicit World(bool device = false) {
			effects::RegisterEffectClasses();
			effects::InstallParticles(Rows, 4096);
			Rows.ResourceMutable<ParticleSystem>()->DeviceStepped = device;
			Rows.SetResource(effects::RibbonBuffer{});
			scene::PartDesc desc;
			desc.Simulated = false;
			desc.Size = {0.01f, 0.01f, 0.01f};
			desc.Frame.Position = {100.0f, 5.0f, 0.0f};
			Part = scene::MakePart(Rows, desc);
			Effect = Make("VisualEffect", Part);
		}

		Entity Make(std::string_view name, Entity parent) {
			const Entity made = Rows.CreateInstance(ecs::Classes::Find(Name(name)));
			REQUIRE(Rows.SetParent(made, parent));
			return made;
		}

		// An emitter that is off, whose particles stay put for `life` seconds.
		Entity Emitter(float life) {
			const Entity made = Make("ParticleEmitter", Effect);
			auto &settings = *Rows.GetMutable<ParticleEmitter>(made);
			settings.Enabled = false;
			settings.Rate = 0.0f;
			settings.Lifetime = NumberRange{life, life};
			settings.Speed = NumberRange{0.0f, 0.0f};
			return made;
		}

		EffectEvent &Event(Entity target, float time) {
			const Entity made = Make("EffectEvent", Effect);
			auto &event = *Rows.GetMutable<EffectEvent>(made);
			event.Target = target;
			event.Time = time;
			return event;
		}

		void Tick(int count = 1) {
			for (int at = 0; at < count; ++at) {
				Rows.AdvanceTick(STEP);
				scene::ResolveAttachments(Rows);
				(void)effects::StepEffects(Rows, STEP);
				(void)effects::RefreshEmitters(Rows);
				(void)effects::StepParticles(Rows, STEP);
				Rows.ClearChanges();
			}
		}

		uint32_t LiveOf(Entity emitter) const {
			const uint32_t slot = Rows.Get<effects::EmitterSlot>(emitter)->Index;
			return slot == effects::NO_SLOT ? 0 : Rows.Resource<ParticleSystem>()->RuntimeStates[slot].Live;
		}
		// The block's rows on the host.
		std::vector<effects::ParticleState> Particles(Entity emitter) const {
			const auto &system = *Rows.Resource<ParticleSystem>();
			const uint32_t slot = Rows.Get<effects::EmitterSlot>(emitter)->Index;
			if (slot == effects::NO_SLOT) return {};
			const auto first = system.States.begin() + system.Blocks[slot].First;
			return {first, first + system.RuntimeStates[slot].Live};
		}
	};

	Vector3 PlaceOf(const World &world) {
		return world.Rows.Get<scene::Transform>(world.Part)->Frame.Position;
	}
}

TEST_CASE("a burst can start away from its emitter and among its ordinary particles", "[effects][births]") {
	World world;
	const Entity emitter = world.Emitter(10.0f);
	auto &settings = *world.Rows.GetMutable<ParticleEmitter>(emitter);
	settings.Enabled = true;
	settings.Rate = 60.0f;
	world.Tick(5);
	const size_t before = world.Particles(emitter).size();
	REQUIRE(before >= 4);

	const Vector3 here{1.0f, 2.0f, 3.0f}, there{-4.0f, 0.0f, 9.0f}, thrown{0.0f, 6.0f, 0.0f};
	REQUIRE(effects::EmitParticles(world.Rows, emitter, 3));
	REQUIRE(effects::EmitParticlesAt(world.Rows, emitter, 4, {here, {}, ecs::NULL_ENTITY, true}));
	REQUIRE(effects::EmitParticlesAt(world.Rows, emitter, 5, {there, thrown, ecs::NULL_ENTITY, true}));
	CHECK_FALSE(effects::EmitParticlesAt(world.Rows, world.Part, 5, {there, {}, ecs::NULL_ENTITY, true}));
	world.Tick();
	std::array<int, 3> at{};
	for (const auto &particle : world.Particles(emitter)) {
		if ((particle.Position - here).Magnitude() < 0.05f)
			at[0]++;
		else if ((particle.Position - there).Magnitude() < 0.05f) {
			at[1]++;
			CHECK((particle.Velocity - thrown).Magnitude() < 1.0e-4f);
		} else if ((particle.Position - PlaceOf(world)).Magnitude() < 0.05f)
			at[2]++;
	}
	CHECK(at[0] == 4);
	CHECK(at[1] == 5);
	CHECK(static_cast<size_t>(at[2]) == before + 3 + 1);

	// They are remembered for a while and then not, and count for nothing by then.
	const auto &system = *world.Rows.Resource<ParticleSystem>();
	CHECK(system.Births.size() == 2);
	world.Tick(40);
	CHECK(system.Births.empty());

	// One asked for and cleared before it was taken leaves nothing behind.
	REQUIRE(effects::EmitParticlesAt(world.Rows, emitter, 4, {here, {}, ecs::NULL_ENTITY, true}));
	REQUIRE(effects::ClearParticles(world.Rows, emitter));
	CHECK(system.Births.empty());
	for (size_t ask = 0; ask < effects::MAX_PARTICLE_BIRTHS; ++ask)
		REQUIRE(effects::EmitParticlesAt(world.Rows, emitter, 1, {here, {}, ecs::NULL_ENTITY, true}));
	CHECK_FALSE(effects::EmitParticlesAt(world.Rows, emitter, 1, {here, {}, ecs::NULL_ENTITY, true}));
}

TEST_CASE("a followed particle goes where the pool's own does", "[effects][births]") {
	World world;
	const Entity emitter = world.Emitter(0.5f);
	auto &settings = *world.Rows.GetMutable<ParticleEmitter>(emitter);
	settings.Speed = NumberRange{2.0f, 9.0f};
	settings.SpreadAngle = {180.0f, 180.0f};
	settings.Lifetime = NumberRange{0.2f, 0.5f};
	settings.Acceleration = {0.0f, -30.0f, 0.0f};
	settings.Drag = 0.7f;
	settings.NoiseStrength = 12.0f;
	settings.NoiseFrequency = 0.8f;
	REQUIRE(effects::EmitParticlesAt(world.Rows, emitter, 24, {{7.0f, 7.0f, 7.0f}, {}, world.Effect, true}));
	world.Tick();
	const auto &system = *world.Rows.Resource<ParticleSystem>();
	REQUIRE(system.Births.size() == 1);
	const effects::ParticleBirths births = system.Births[0];
	std::vector<effects::ParticleState> followed;
	for (uint32_t at = 0; at < births.Count; ++at) {
		effects::ParticleState state;
		REQUIRE(effects::FollowBirth(system, births, at, state));
		followed.push_back(state);
	}
	effects::ParticleState past;
	CHECK_FALSE(effects::FollowBirth(system, births, births.Count, past));
	size_t died = 0;
	for (int tick = 0; tick < 40; ++tick) {
		const auto pool = world.Particles(emitter);
		REQUIRE(pool.size() == followed.size());
		for (const auto &one : followed) {
			const auto same = std::ranges::find(pool, one.Seed, &effects::ParticleState::Seed);
			REQUIRE(same != pool.end());
			REQUIRE(same->Position == one.Position);
			REQUIRE(same->Age == one.Age);
		}
		died += std::erase_if(followed, [&](effects::ParticleState &one) {
			return !effects::FollowStep(system, births.Block, STEP, one);
		});
		(void)effects::StepParticles(world.Rows, STEP);
	}
	CHECK(died == 24);
}

TEST_CASE("events happen once each at their time, repeats and chances included", "[effects][events]") {
	World world;
	const Entity sparks = world.Emitter(100.0f), smoke = world.Emitter(100.0f), rare = world.Emitter(100.0f);
	world.Event(sparks, 0.0f).Count = 7;
	{
		EffectEvent &event = world.Event(smoke, 0.1f);
		event.Count = 2;
		event.Repeat = 5;
		event.Interval = 0.1f;
	}
	{
		EffectEvent &event = world.Event(rare, 0.0f);
		event.Count = 1;
		event.Repeat = 200;
		event.Interval = 0.001f;
		event.Chance = 0.25f;
	}
	CHECK(effects::EffectLength(world.Rows, world.Effect) == Catch::Approx(0.5));
	world.Tick(30);
	CHECK(world.LiveOf(sparks) == 0);
	CHECK_FALSE(effects::EffectPlaying(world.Rows, world.Effect));

	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	CHECK(effects::EffectPlaying(world.Rows, world.Effect));
	world.Tick(2);
	CHECK(world.LiveOf(sparks) == 7);
	CHECK(world.LiveOf(smoke) == 0);
	world.Tick(6);
	CHECK(world.LiveOf(smoke) == 2);
	world.Tick(40);
	CHECK(world.LiveOf(sparks) == 7);
	CHECK(world.LiveOf(smoke) == 10);
	CHECK(world.LiveOf(rare) > 25);
	CHECK(world.LiveOf(rare) < 80);
	CHECK_FALSE(effects::EffectPlaying(world.Rows, world.Effect));
	// The room was for a whole play, not for its first burst.
	CHECK(
		world.Rows.Resource<ParticleSystem>()
			->Blocks[world.Rows.Get<effects::EmitterSlot>(smoke)->Index]
			.Capacity >= 10
	);

	// Played again it all happens again, and the authored rows were never touched.
	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick(60);
	CHECK_FALSE(world.Rows.Get<ParticleEmitter>(sparks)->Enabled);
	CHECK_FALSE(effects::PlayEffect(world.Rows, world.Part));
	CHECK_FALSE(effects::StopEffect(world.Rows, world.Part));
}

TEST_CASE("beams, trails and lights are held on and let go", "[effects][events]") {
	World world;
	const Entity beam = world.Make("Beam", world.Effect), light = world.Make("PointLight", world.Effect);
	world.Rows.GetMutable<effects::Beam>(beam)->Enabled = false;
	for (const Entity target : {beam, light}) {
		EffectEvent &event = world.Event(target, 0.1f);
		event.Duration = 0.2f;
		event.FadeTime = 0.2f;
	}
	const auto level = [&](Entity target) {
		return effects::EffectLevel(world.Rows.Resource<EffectRuns>(), target);
	};
	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick(4);
	CHECK(level(beam) == 0.0f);
	world.Tick(6);
	CHECK(level(beam) == 1.0f);
	CHECK(level(light) == 1.0f);
	world.Tick(14);
	CHECK(level(beam) > 0.3f);
	CHECK(level(beam) < 0.7f);
	world.Tick(8);
	CHECK(level(beam) == 0.0f);
	CHECK(world.Rows.Resource<EffectRuns>()->Levels.empty());

	// Stopped, they go out at once.
	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick(10);
	CHECK(level(light) == 1.0f);
	REQUIRE(effects::StopEffect(world.Rows, world.Effect));
	world.Tick();
	CHECK(level(light) == 0.0f);
	CHECK_FALSE(effects::EffectPlaying(world.Rows, world.Effect));
}

TEST_CASE("a particle's birth and death start things where it is", "[effects][events]") {
	const bool device = GENERATE(false, true);
	CAPTURE(device);
	World world(device);
	const Entity rockets = world.Emitter(0.5f), embers = world.Emitter(5.0f);
	{
		auto &settings = *world.Rows.GetMutable<ParticleEmitter>(rockets);
		settings.Speed = NumberRange{10.0f, 10.0f};
		settings.EmissionDirection = scene::NormalId::Top;
	}
	const Entity light = world.Make("PointLight", world.Effect);
	const Entity mark = world.Make("ProjectedDecal", world.Effect);
	world.Event(rockets, 0.0f).Count = 3;
	const auto chain = [&](Entity target, EffectTrigger trigger) -> EffectEvent & {
		EffectEvent &event = world.Event(target, 0.0f);
		event.Trigger = trigger;
		event.Source = rockets;
		return event;
	};
	chain(embers, EffectTrigger::ParticleDied).Count = 6;
	chain(mark, EffectTrigger::ParticleDied);
	chain(light, EffectTrigger::ParticleBorn).Duration = 0.2f;

	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick(4);
	const auto &runs = *world.Rows.Resource<EffectRuns>();
	CHECK(runs.Particles.size() == 3);
	REQUIRE(runs.Flashes.size() == 3);
	CHECK((runs.Flashes[0].Position - PlaceOf(world)).Magnitude() < 0.1f);
	CHECK(effects::FlashLevel(runs.Flashes[0]) == 1.0f);
	world.Tick(20);
	CHECK(runs.Flashes.empty());
	CHECK(world.LiveOf(embers) == 0);

	world.Tick(10);
	CHECK(runs.Particles.empty());
	const Vector3 burst = PlaceOf(world) + Vector3{0.0f, 5.0f, 0.0f};
	const auto &stamps = world.Rows.Resource<effects::DecalPool>()->Stamps;
	REQUIRE(stamps.size() == 3);
	for (const auto &stamp : stamps)
		CHECK((stamp.Frame.Position - burst).Magnitude() < 0.4f);
	const auto &system = *world.Rows.Resource<ParticleSystem>();
	const uint32_t slot = world.Rows.Get<effects::EmitterSlot>(embers)->Index;
	REQUIRE(slot != effects::NO_SLOT);
	// Three bursts of six have room, though they were asked for one at a time.
	CHECK(system.Blocks[slot].Capacity >= 18);
	size_t placed = 0;
	for (const auto &births : system.Births)
		if (births.Emitter == embers) {
			placed += births.Count;
			CHECK((births.Start.Position - burst).Magnitude() < 0.4f);
		}
	CHECK(placed == 18);
	if (!device)
		for (const auto &particle : world.Particles(embers))
			CHECK((particle.Position - burst).Magnitude() < 0.4f);

	// The world's origin moves and everything in the air goes with it.
	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick(4);
	const Vector3 old = runs.Particles.at(0).State.Position;
	const auto point = world::WorldPointOf(world.Rows, old);
	REQUIRE(world::ShiftWorldOrigin(world.Rows, {1, 0, 0}));
	const auto moved = world::WorldPointOf(world.Rows, runs.Particles.at(0).State.Position);
	CHECK(point.X == Catch::Approx(moved.X));

	// Stopped with `clear`, what is in the air goes and starts nothing.
	const size_t marks = stamps.size();
	REQUIRE(effects::StopEffect(world.Rows, world.Effect, true));
	world.Tick(60);
	CHECK(runs.Particles.empty());
	CHECK(stamps.size() <= marks);
}

TEST_CASE("a particle dies of age though another emitter takes its block", "[effects][events]") {
	const bool device = GENERATE(false, true);
	// Around the thirtieth tick the fuse is out and its block is free to be taken.
	const int taken = GENERATE(26, 27, 28, 29, 30, 31, 32, 33, 34);
	CAPTURE(device, taken);
	World world(device);
	const Entity fuse = world.Emitter(0.5f), burst = world.Emitter(5.0f);
	world.Event(fuse, 0.0f).Count = 1;
	EffectEvent &event = world.Event(burst, 0.0f);
	event.Trigger = EffectTrigger::ParticleDied;
	event.Source = fuse;
	event.Count = 9;
	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick(taken);
	for (int more = 0; more < 6; ++more) {
		const Entity other = world.Emitter(1.0f);
		auto &settings = *world.Rows.GetMutable<ParticleEmitter>(other);
		settings.Enabled = true;
		settings.Rate = 30.0f;
	}
	world.Tick(40 - taken);
	size_t started = 0;
	for (const auto &births : world.Rows.Resource<ParticleSystem>()->Births)
		if (births.Emitter == burst) started += births.Count;
	CHECK(started == 9);
}

TEST_CASE("stars burst into stars that burst into stars", "[effects][events][graph]") {
	const bool device = GENERATE(false, true);
	CAPTURE(device);
	World world(device);
	// A pop is five stars and a spark, and each star that dies is another pop, half as large.
	// The pop stands beside the effect that plays it, as it may be used by several.
	const Entity pop = world.Make("VisualEffect", world.Part);
	const auto under =
		[&](Entity effect, Entity target, EffectTrigger trigger, Entity source) -> EffectEvent & {
		auto &event = *world.Rows.GetMutable<EffectEvent>(world.Make("EffectEvent", effect));
		event.Target = target;
		event.Trigger = trigger;
		event.Source = source;
		return event;
	};
	const auto emitter = [&](Entity effect, float life, float speed) {
		const Entity made = world.Make("ParticleEmitter", effect);
		auto &settings = *world.Rows.GetMutable<ParticleEmitter>(made);
		settings.Enabled = false;
		settings.Rate = 0.0f;
		settings.Lifetime = NumberRange{life, life};
		settings.Speed = NumberRange{speed, speed};
		settings.Shape = effects::ParticleShape::Sphere;
		return made;
	};
	const Entity shell = emitter(world.Effect, 0.2f, 0.0f);
	const Entity stars = emitter(pop, 0.5f, 8.0f), late = emitter(pop, 50.0f, 0.0f);
	world.Event(shell, 0.0f).Count = 1;
	under(world.Effect, pop, EffectTrigger::ParticleDied, shell);
	under(pop, stars, EffectTrigger::Time, ecs::NULL_ENTITY).Count = 5;
	{
		EffectEvent &again = under(pop, pop, EffectTrigger::ParticleDied, stars);
		again.Scale = 0.5f;
		again.MaxDepth = 3;
	}
	// Each pop has a clock of its own.
	{
		EffectEvent &spark = under(pop, late, EffectTrigger::Time, ecs::NULL_ENTITY);
		spark.Time = 0.25f;
		spark.Count = 1;
	}

	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick();
	const auto &runs = *world.Rows.Resource<EffectRuns>();
	const auto &system = *world.Rows.Resource<ParticleSystem>();
	// Followed ones are all the stars there are, on either kind of pool.
	size_t most[3] = {};
	std::map<float, size_t> scales;
	for (int tick = 0; tick < 150; ++tick) {
		world.Tick();
		size_t count = 0;
		for (const auto &particle : runs.Particles)
			if (particle.Emitter == stars) {
				count++;
				CHECK(particle.State.Scale == std::pow(0.5f, static_cast<float>(particle.Depth - 1)));
				CHECK(particle.State.Velocity.Magnitude() == Catch::Approx(8.0f * particle.State.Scale));
				most[particle.Depth - 1] = std::max(most[particle.Depth - 1], count);
			}
		if (!device && tick % 10 == 0)
			for (const auto &particle : world.Particles(stars))
				scales[particle.Scale]++;
	}
	CHECK(most[0] == 5);
	CHECK(most[1] == 25);
	CHECK(most[2] == 125);
	CHECK(runs.Refused == 0);
	CHECK(runs.Particles.empty());
	CHECK(runs.Plays.empty());
	if (!device) {
		CHECK(scales.size() == 3);
		// One spark for each of the 1 + 5 + 25 pops, where its star died.
		CHECK(world.LiveOf(late) == 31);
	}
	// Room was made for all of it before the first of it was asked for.
	CHECK(system.Reserved.at(stars.Id) == 2 * (5 + 25 + 125));
	CHECK(system.Reserved.at(late.Id) == 2 * (1 + 5 + 25));

	// An unbounded circle ends at the depth limit and at the limits of a world.
	world.Rows.EachChild(pop, [&](Entity child) {
		if (const auto *event = world.Rows.Get<EffectEvent>(child); event != nullptr && event->MaxDepth == 3)
			world.Rows.GetMutable<EffectEvent>(child)->MaxDepth = 0;
	});
	world.Rows.GetMutable<ParticleEmitter>(stars)->MaxParticles = 1000;
	world.Rows.GetMutable<ParticleEmitter>(late)->MaxParticles = 1000;
	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	size_t deepest = 0;
	for (int tick = 0; tick < 60 * 6; ++tick) {
		world.Tick();
		for (const auto &particle : runs.Particles)
			deepest = std::max(deepest, static_cast<size_t>(particle.Depth));
	}
	CHECK(deepest >= 4);
	CHECK(deepest < effects::MAX_EFFECT_DEPTH);
	CHECK(runs.Particles.empty());
	CHECK(runs.Plays.empty());
	CHECK_FALSE(effects::EffectPlaying(world.Rows, world.Effect));

	// Ended with `clear` in the middle, nothing of the whole web goes on.
	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick(50);
	CHECK(runs.Particles.size() >= 5);
	REQUIRE(effects::StopEffect(world.Rows, world.Effect, true));
	world.Tick(2);
	CHECK(runs.Particles.empty());
	CHECK(runs.Plays.empty());
}

TEST_CASE(
	"events share out a burst, meet a particle in mid life and go along with it", "[effects][events][graph]"
) {
	World world;
	const Entity stars = world.Emitter(1.0f);
	{
		auto &settings = *world.Rows.GetMutable<ParticleEmitter>(stars);
		settings.Speed = NumberRange{6.0f, 6.0f};
		settings.EmissionDirection = scene::NormalId::Top;
	}
	world.Event(stars, 0.0f).Count = 8;
	std::array<Entity, 3> kinds{};
	for (int at = 0; at < 3; ++at) {
		kinds[static_cast<size_t>(at)] = world.Emitter(50.0f);
		EffectEvent &event = world.Event(kinds[static_cast<size_t>(at)], 0.0f);
		event.Trigger = EffectTrigger::ParticleLived;
		event.Source = stars;
		event.Count = 1;
		event.Every = 3;
		event.Skip = at;
		event.LifeShare = {0.5f, 0.5f};
	}
	// One star of the eight has a lamp and a sound that ride on it.
	const Entity lamp = world.Make("PointLight", world.Effect), sound = world.Make("Sound", world.Effect);
	for (const Entity target : {lamp, sound}) {
		EffectEvent &event = world.Event(target, 0.0f);
		event.Trigger = EffectTrigger::ParticleBorn;
		event.Source = stars;
		event.Every = 8;
		event.Duration = 10.0f;
		event.FadeTime = 0.1f;
		event.FollowParticle = true;
		event.Scale = 2.5f;
	}
	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick();
	const auto &runs = *world.Rows.Resource<EffectRuns>();
	world.Tick(20);
	CHECK(world.LiveOf(kinds[0]) == 0);
	REQUIRE(runs.Flashes.size() == 1);
	REQUIRE(runs.Voices.size() == 1);
	REQUIRE(runs.Particles.size() == 8);
	const Vector3 star = runs.Particles.front().State.Position;
	CHECK(star.Y > PlaceOf(world).Y + 1.0f);
	CHECK(runs.Flashes[0].Position == star);
	CHECK(runs.Flashes[0].Scale == 2.5f);
	const Entity copy = runs.Voices[0].Copy;
	CHECK(copy != sound);
	CHECK(world.Rows.Get<scene::SoundSpot>(copy)->Position == star);
	CHECK_FALSE(scene::SoundPlaying(world.Rows, sound));

	// Eight among three is three, three and two, all where their star was half way up.
	world.Tick(20);
	CHECK(world.LiveOf(kinds[0]) == 3);
	CHECK(world.LiveOf(kinds[1]) == 3);
	CHECK(world.LiveOf(kinds[2]) == 2);
	for (const Entity kind : kinds)
		for (const auto &particle : world.Particles(kind))
			CHECK(particle.Position.Y == Catch::Approx(PlaceOf(world).Y + 3.0f).margin(0.25f));

	// The lamp goes out with its star, long before its own ten seconds.
	world.Tick(40);
	CHECK(runs.Particles.empty());
	CHECK(runs.Flashes.empty());
	REQUIRE(effects::StopEffect(world.Rows, world.Effect));
	world.Tick();
	CHECK(runs.Voices.empty());
	CHECK_FALSE(world.Rows.Alive(copy));
}

TEST_CASE("an effect's parts are where the part it is on is, however deep", "[effects][events]") {
	World world;
	const auto offset = [&](Entity point, const Vector3 &by) {
		world.Rows.GetMutable<scene::Attachment>(point)->Frame.Position = by;
	};
	const Entity tip = world.Make("Attachment", world.Effect);
	offset(world.Effect, {0.0f, 1.0f, 0.0f});
	offset(tip, {0.0f, 0.0f, 2.0f});
	const Entity sparks = world.Emitter(100.0f);
	REQUIRE(world.Rows.SetParent(sparks, tip));
	const Entity scorch = world.Make("ProjectedDecal", world.Effect);
	offset(scorch, {0.0f, -1.0f, 0.0f});
	world.Event(sparks, 0.0f).Count = 1;
	world.Event(scorch, 0.0f);
	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick(3);
	const Vector3 part = PlaceOf(world);
	REQUIRE(world.Particles(sparks).size() == 1);
	CHECK((world.Particles(sparks)[0].Position - (part + Vector3{0.0f, 1.0f, 2.0f})).Magnitude() < 0.05f);
	const auto &stamps = world.Rows.Resource<effects::DecalPool>()->Stamps;
	REQUIRE(stamps.size() == 1);
	CHECK((stamps[0].Frame.Position - part).Magnitude() < 0.001f);
}

TEST_CASE("an effect edited while it plays goes on as edited", "[effects][events]") {
	World world;
	const Entity sparks = world.Emitter(100.0f), late = world.Emitter(100.0f);
	world.Event(sparks, 0.5f).Count = 1;
	world.Rows.GetMutable<VisualEffect>(world.Effect)->Duration = 2.0f;
	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick(10);

	// Another count, an event more, and a third whose target goes before its time.
	Entity first = ecs::NULL_ENTITY;
	world.Rows.EachChild(world.Effect, [&](Entity child) {
		if (world.Rows.Get<EffectEvent>(child) != nullptr) first = child;
	});
	world.Rows.GetMutable<EffectEvent>(first)->Count = 3;
	world.Event(late, 0.6f).Count = 2;
	const Entity gone = world.Emitter(1.0f);
	world.Event(gone, 0.7f).Count = 5;
	world.Tick(5);
	world.Rows.DestroyInstance(gone);
	world.Tick(40);
	CHECK(world.LiveOf(sparks) == 3);
	CHECK(world.LiveOf(late) == 2);
	CHECK(effects::EffectPlaying(world.Rows, world.Effect));

	// Shorter than where it already is.
	world.Rows.GetMutable<VisualEffect>(world.Effect)->Duration = 0.8f;
	world.Tick();
	CHECK_FALSE(effects::EffectPlaying(world.Rows, world.Effect));
}

TEST_CASE("an effect loops, plays by itself, nests, and ends", "[effects][events]") {
	World world;
	const Entity sparks = world.Emitter(100.0f);
	world.Event(sparks, 0.05f).Count = 1;
	auto &authored = *world.Rows.GetMutable<VisualEffect>(world.Effect);
	authored.Duration = 0.1f;
	authored.Looped = true;
	authored.AutoPlay = true;
	world.Tick(61);
	CHECK(world.LiveOf(sparks) >= 9);
	CHECK(world.LiveOf(sparks) <= 11);
	CHECK(effects::EffectPlaying(world.Rows, world.Effect));
	CHECK(effects::EffectPosition(world.Rows, world.Effect) < 0.1);

	// Another effect plays this one: once, with its own clock.
	REQUIRE(effects::StopEffect(world.Rows, world.Effect, true));
	world.Tick();
	CHECK(world.LiveOf(sparks) == 0);
	world.Rows.GetMutable<VisualEffect>(world.Effect)->Looped = false;
	const Entity outer = world.Make("VisualEffect", world.Part);
	const Entity row = world.Make("EffectEvent", outer);
	world.Rows.GetMutable<EffectEvent>(row)->Target = world.Effect;
	REQUIRE(effects::PlayEffect(world.Rows, outer));
	world.Tick(20);
	CHECK(world.LiveOf(sparks) == 1);
	CHECK(effects::EffectLength(world.Rows, outer) == Catch::Approx(0.1));
	// One that names itself does not play for ever.
	world.Rows.GetMutable<EffectEvent>(row)->Target = outer;
	REQUIRE(effects::PlayEffect(world.Rows, outer));
	world.Tick(20);
	CHECK_FALSE(effects::EffectPlaying(world.Rows, outer));

	// Destroyed in the middle, nothing goes on.
	world.Rows.GetMutable<VisualEffect>(world.Effect)->Looped = true;
	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick(3);
	world.Rows.DestroyInstance(world.Effect);
	world.Tick(3);
	world.Rows.DestroyInstance(outer);
	world.Tick();
	CHECK(world.Rows.Resource<EffectRuns>()->Runs.empty());
}

TEST_CASE("one who joins late sees the rest and does not hear the past", "[effects][events]") {
	World server;
	const Entity early = server.Emitter(100.0f), late = server.Emitter(100.0f);
	server.Event(early, 0.0f).Count = 3;
	server.Event(late, 2.0f).Count = 4;
	REQUIRE(effects::PlayEffect(server.Rows, server.Effect));
	const auto row = *server.Rows.Get<effects::EffectPlayback>(server.Effect);
	CHECK(row.Playing);
	// A minute of the row's ticks later nothing of it is left; a second later the end is.
	for (const auto &[seconds, seen] : {std::pair{60, 0u}, std::pair{1, 4u}}) {
		World joined;
		const Entity a = joined.Emitter(100.0f), b = joined.Emitter(100.0f);
		joined.Event(a, 0.0f).Count = 3;
		joined.Event(b, 2.0f).Count = 4;
		for (int tick = 0; tick < seconds * 60; ++tick)
			joined.Rows.AdvanceTick(STEP);
		joined.Rows.Set(joined.Effect, row);
		joined.Tick(90);
		CHECK(joined.LiveOf(a) == 0);
		CHECK(joined.LiveOf(b) == seen);
	}
}

TEST_CASE("a cloned effect plays its own parts", "[effects][events]") {
	World world;
	const Entity sparks = world.Emitter(100.0f), smoke = world.Emitter(100.0f);
	world.Event(sparks, 0.0f).Count = 2;
	EffectEvent &follow = world.Event(smoke, 0.0f);
	follow.Trigger = EffectTrigger::ParticleBorn;
	follow.Source = sparks;
	follow.Count = 1;

	std::vector<std::pair<Entity, Entity>> copies;
	const Entity copy = world.Rows.CloneInstance(world.Effect, [&](Entity from, Entity to) {
		copies.emplace_back(from, to);
	});
	REQUIRE(world.Rows.SetParent(copy, world.Part));
	const auto copyOf = [&](Entity from) {
		return std::ranges::find(copies, from, &std::pair<Entity, Entity>::first)->second;
	};
	REQUIRE(effects::PlayEffect(world.Rows, copy));
	world.Tick(5);
	CHECK(world.LiveOf(copyOf(sparks)) == 2);
	CHECK(world.LiveOf(copyOf(smoke)) == 2);
	CHECK(world.LiveOf(sparks) == 0);
	CHECK(world.LiveOf(smoke) == 0);
}

TEST_CASE("effects keep every authored field across a file", "[effects][events]") {
	effects::RegisterEffectComponents();
	const auto trip = [](std::string_view name, const auto &value) {
		const auto &type = ecs::Components::Describe(ecs::Components::Find(Name(name)));
		core::ByteWriter bytes, again;
		type.Write(bytes, &value, 1);
		std::remove_cvref_t<decltype(value)> restored;
		core::ByteReader reader(bytes.Bytes());
		type.Read(reader, &restored, 1);
		CHECK_FALSE(reader.Failed());
		CHECK(reader.Remaining() == 0);
		type.Write(again, &restored, 1);
		CHECK(std::ranges::equal(bytes.Bytes(), again.Bytes()));
		return restored;
	};
	const VisualEffect effect = trip("effects.VisualEffect", VisualEffect{2.0f, 3.0f, true, true});
	CHECK(effect.TimeScale == 3.0f);
	CHECK(effect.AutoPlay);
	EffectEvent event{
		Entity{11}, Entity{12}, 1.0f, 2, 3.0f, 4.0f, 5.0f, 6, 0.7f, 0.8f, EffectTrigger::ParticleDied, false
	};
	event.FollowParticle = true;
	event.Every = 3;
	event.Skip = 2;
	event.Scale = 0.5f;
	event.MaxDepth = 4;
	event.LifeShare = {0.25f, 0.75f};
	const EffectEvent back = trip("effects.EffectEvent", event);
	CHECK(back.Source == Entity{12});
	CHECK(back.Trigger == EffectTrigger::ParticleDied);
	CHECK(back.Count == 6);
	CHECK(back.FollowParticle);
	CHECK(back.Every == 3);
	CHECK(back.Skip == 2);
	CHECK(back.Scale == 0.5f);
	CHECK(back.MaxDepth == 4);
	CHECK(back.LifeShare == NumberRange{0.25f, 0.75f});

	// A row from before those fields is as long as its first ones, and has their defaults.
	{
		core::ByteWriter written;
		effects::WriteEffectEvents(written, &event, 1);
		std::vector<std::byte> older(written.Bytes().begin(), written.Bytes().end() - 25);
		older[0] = std::byte{1};
		core::ByteReader reader(older);
		EffectEvent read;
		effects::ReadEffectEvents(reader, &read, 1);
		CHECK_FALSE(reader.Failed());
		CHECK(reader.Remaining() == 0);
		CHECK(read.Count == 6);
		CHECK(read.Every == 1);
		CHECK(read.Scale == 1.0f);
	}

	// A trigger this build does not know never fires.
	core::ByteWriter bytes;
	event.Enabled = true;
	event.Trigger = static_cast<EffectTrigger>(9);
	effects::WriteEffectEvents(bytes, &event, 1);
	core::ByteReader reader(bytes.Bytes());
	EffectEvent unknown;
	effects::ReadEffectEvents(reader, &unknown, 1);
	CHECK_FALSE(unknown.Enabled);
}

TEST_CASE("repeats closer together than time can tell still end", "[effects][events][hostile]") {
	// A script may set this interval, and a later tick divides by it.
	World world;
	const Entity sparks = world.Emitter(100.0f);
	world.Event(sparks, 0.0f).Count = 1;
	Entity event;
	world.Rows.EachChild(world.Effect, [&](Entity child) {
		if (world.Rows.Has<EffectEvent>(child)) event = child;
	});
	const float interval = 1.0e-30f;
	const int32_t repeat = 3;
	REQUIRE(world.Rows.SetProperty(event, Name("Interval"), &interval, sizeof(interval)));
	REQUIRE(world.Rows.SetProperty(event, Name("Repeat"), &repeat, sizeof(repeat)));
	world.Rows.GetMutable<VisualEffect>(world.Effect)->Duration = 1.0f;
	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick(20);
	CHECK(world.LiveOf(sparks) == 3);

	// A row from a file asks for two billion at once and gets what a script could.
	EffectEvent greedy;
	greedy.Repeat = std::numeric_limits<int32_t>::max();
	greedy.Interval = 0.0f;
	CHECK(effects::testing::ThroughBytes("effects.EffectEvent", greedy).Repeat == 10000);
}

TEST_CASE(
	"an effect with too many events is refused by name, and plays once it has fewer",
	"[effects][events][hostile]"
) {
	World world;
	const Entity emitter = world.Emitter(1.0f);
	for (size_t at = 0; at < effects::MAX_EFFECT_EVENTS; ++at)
		world.Event(emitter, 0.0f).Count = at < 3 ? 1 : 0;
	// One that is off, and one aimed at nothing, are not in the way.
	world.Event(emitter, 0.0f).Enabled = false;
	(void)world.Event(ecs::NULL_ENTITY, 0.0f);
	const auto refused = [&] {
		return world.Rows.Resource<EffectRuns>()->Overfull.contains(world.Effect.Id);
	};
	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick();
	CHECK_FALSE(refused());
	CHECK(world.LiveOf(emitter) == 3);

	// Looped and with a length of its own, it still ends at once.
	auto &authored = *world.Rows.GetMutable<VisualEffect>(world.Effect);
	authored.Looped = true;
	authored.Duration = 2.0f;
	const Entity last = world.Make("EffectEvent", world.Effect);
	world.Rows.GetMutable<EffectEvent>(last)->Target = emitter;
	world.Tick(90);
	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick(2);
	CHECK(refused());
	CHECK_FALSE(effects::EffectPlaying(world.Rows, world.Effect));
	CHECK(world.LiveOf(emitter) == 0);

	REQUIRE(world.Rows.SetParent(last, world.Part));
	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick(2);
	CHECK_FALSE(refused());
	CHECK(effects::EffectPlaying(world.Rows, world.Effect));
	CHECK(world.LiveOf(emitter) == 3);
}

TEST_CASE("room is kept for what a web of events may ask of each emitter", "[effects][events]") {
	std::mt19937 random(13);
	const auto below = [&](uint32_t limit) { return static_cast<int>(random() % limit); };
	size_t kept = 0;
	for (int web = 0; web < 40; ++web) {
		World world;
		std::vector<Entity> emitters;
		for (int at = 0; at < 1 + below(12); ++at) {
			emitters.push_back(world.Emitter(0.25f * static_cast<float>(1 + below(8))));
			world.Rows.GetMutable<ParticleEmitter>(emitters.back())->Rate = static_cast<float>(below(50));
		}
		std::vector<EffectEvent> events;
		for (int at = 0; at < below(60); ++at) {
			EffectEvent &event =
				world.Event(emitters[below(uint32_t(emitters.size()))], 5.0f + float(below(3)));
			event.Count = below(4);
			event.Repeat = 1 + below(3);
			event.Duration = below(3) == 0 ? 0.5f : 0.0f;
			if (below(3) != 0) {
				event.Trigger = below(2) == 0 ? EffectTrigger::ParticleBorn : EffectTrigger::ParticleDied;
				event.Source = emitters[below(uint32_t(emitters.size()))];
			}
			events.push_back(event);
		}
		// What each may have in the air: its timed bursts, and those each particle of
		// a source starts, link by link.
		std::map<uint64_t, double> expected;
		for (int link = 0; link < effects::MAX_EFFECT_DEPTH; ++link) {
			std::map<uint64_t, double> next;
			for (const EffectEvent &event : events) {
				const auto &emitter = *world.Rows.Get<ParticleEmitter>(event.Target);
				const bool timed = event.Trigger == EffectTrigger::Time;
				double count = event.Count;
				if (timed && event.Duration > 0.0f)
					count = 1.0 + static_cast<double>(emitter.Rate) *
									  std::min(event.Duration, emitter.Lifetime.Maximum);
				double &sum = next[event.Target.Id];
				sum = std::min(sum + count * (timed ? event.Repeat : expected[event.Source.Id]), 1.0e6);
			}
			expected = next;
		}
		REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
		world.Tick();
		const auto &reserved = world.Rows.Resource<ParticleSystem>()->Reserved;
		for (const Entity emitter : emitters) {
			// One play over the last one's particles.
			const auto want = static_cast<uint32_t>(std::min(expected[emitter.Id] * 2.0, 1.0e6));
			const auto found = reserved.find(emitter.Id);
			CHECK((found == reserved.end() ? 0u : found->second) == want);
			kept += want != 0;
		}
	}
	CHECK(kept > 50);
}

TEST_CASE("the length of effects that start each other is worked out once", "[effects][events][hostile]") {
	// Twenty ways round a circle, eight deep, are 25 billion paths.
	World world;
	const Entity other = world.Make("VisualEffect", world.Part);
	for (int at = 0; at < 20; ++at) {
		world.Event(other, 0.01f);
		const Entity back = world.Make("EffectEvent", other);
		world.Rows.GetMutable<EffectEvent>(back)->Target = world.Effect;
		world.Rows.GetMutable<EffectEvent>(back)->Time = 0.02f;
	}
	CHECK(effects::EffectLength(world.Rows, world.Effect) == Catch::Approx(0.12));
	REQUIRE(effects::PlayEffect(world.Rows, world.Effect));
	world.Tick(60);
	CHECK_FALSE(effects::EffectPlaying(world.Rows, world.Effect));
}

TEST_CASE("an effect's rows are held to what a script may set", "[effects][events][hostile]") {
	effects::testing::CheckHeldToSetters<VisualEffect>(
		"VisualEffect",
		"effects.VisualEffect",
		{{&VisualEffect::Duration, "Duration"}, {&VisualEffect::TimeScale, "TimeScale"}}
	);
	effects::testing::CheckHeldToSetters<EffectEvent>(
		"EffectEvent",
		"effects.EffectEvent",
		{{&EffectEvent::Time, "Time"},
		 {&EffectEvent::Interval, "Interval"},
		 {&EffectEvent::Duration, "Duration"},
		 {&EffectEvent::FadeTime, "FadeTime"},
		 {&EffectEvent::Chance, "Chance"},
		 {&EffectEvent::VelocityInheritance, "VelocityInheritance"},
		 {&EffectEvent::Scale, "Scale"}},
		{{&EffectEvent::Repeat, "Repeat"},
		 {&EffectEvent::Count, "Count"},
		 {&EffectEvent::Every, "Every"},
		 {&EffectEvent::Skip, "Skip"},
		 {&EffectEvent::MaxDepth, "MaxDepth"}}
	);
}

TEST_CASE("a hostile playback row reads as a play that can be stepped", "[effects][events][hostile]") {
	effects::RegisterEffectComponents();
	const auto &type = ecs::Components::Describe(ecs::Components::Find(Name("effects.EffectPlayback")));
	effects::EffectPlayback row;
	row.Tick = 40;
	row.Step = 1.0 / 60.0;
	row.Position = 1.5;
	row.Revision = 7;
	row.Playing = true;
	core::ByteWriter written;
	type.Write(written, &row, 1);
	std::vector<std::byte> bytes(written.Bytes().begin(), written.Bytes().end());
	const auto read = [&] {
		effects::EffectPlayback back;
		core::ByteReader reader(bytes);
		type.Read(reader, &back, 1);
		CHECK_FALSE(reader.Failed());
		return back;
	};
	CHECK(read().Position == 1.5);
	CHECK(read().Tick == 40);
	CHECK(read().Revision == 7);
	CHECK_FALSE(read().Cleared);

	// The layout is the struct's own, as rows already written have it.
	REQUIRE(bytes.size() == sizeof(effects::EffectPlayback));
	bytes[offsetof(effects::EffectPlayback, Playing)] = std::byte{0xFE};
	bytes[offsetof(effects::EffectPlayback, Reserved)] = std::byte{0xFF};
	effects::EffectPlayback back = read();
	uint8_t playing = 0;
	std::memcpy(&playing, &back.Playing, 1);
	CHECK(playing == 1);
	CHECK(back.Reserved[0] == 0);
	for (const double value :
		 {std::numeric_limits<double>::quiet_NaN(),
		  std::numeric_limits<double>::infinity(),
		  -std::numeric_limits<double>::infinity(),
		  1.0e300,
		  -1.0e300}) {
		INFO(value);
		std::memcpy(bytes.data() + offsetof(effects::EffectPlayback, Position), &value, sizeof(value));
		std::memcpy(bytes.data() + offsetof(effects::EffectPlayback, Step), &value, sizeof(value));
		back = read();
		CHECK(back.Position >= 0.0);
		CHECK(back.Position <= 1.0e9);
		CHECK(back.Step >= 0.0);
		CHECK(back.Step <= 1.0e9);
	}
}
