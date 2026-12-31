// The pool, the step and the packing - everything the roadmap's number rests on.
//
// **This is the suite that makes a GPU unnecessary.** The whole reason the pool
// and the step live in `shared` rather than in `render` is that the arithmetic
// they do is the part that is easy to get wrong and impossible to see in a
// screenshot: a block whose live prefix is off by one loses a particle somewhere
// off camera, and the frame looks fine.

#include "HostileRows.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/ecs/TypeDescriptor.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/TextureCatalogue.hpp>
#include <engine/scene/environment/VectorField.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.effects.particles")

using engine::core::CFrame;
using engine::core::Color3;
using engine::core::ColorSequence;
using engine::core::NumberRange;
using engine::core::NumberSequence;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::effects::CURVE_SAMPLES;
using engine::effects::EmitterSlot;
using engine::effects::FlipbookCells;
using engine::effects::FlipbookLayout;
using engine::effects::FlipbookMode;
using engine::effects::MAX_PARTICLE_SIZE;
using engine::effects::NO_SLOT;
using engine::effects::PackParticleSize;
using engine::effects::ParticleCurves;
using engine::effects::ParticleEmitter;
using engine::effects::ParticleShape;
using engine::effects::ParticleSystem;
using engine::effects::SampleAt;
using engine::effects::SampleColourAt;
using engine::effects::SampleCurves;
using engine::effects::UnpackParticleHeight;
using engine::effects::UnpackParticleWidth;

namespace {
	// A world with a pool, a part to emit from, and an emitter on it.
	//
	// Returns the emitter so a test can write its properties; the part is
	// reachable through `store.ParentOf`.
	Entity MakeEmitter(Store &store, uint32_t poolCapacity = 4096) {
		engine::effects::RegisterEffectClasses();
		engine::effects::InstallParticles(store, poolCapacity);

		engine::scene::PartDesc desc;
		desc.Size = Vector3{2.0f, 2.0f, 2.0f};
		desc.Simulated = false;
		const Entity part = engine::scene::MakePart(store, desc);

		const Entity emitter =
			store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("ParticleEmitter")));
		store.SetParent(emitter, part);
		return emitter;
	}

	ParticleEmitter &Settings(Store &store, Entity emitter) {
		return *store.GetMutable<ParticleEmitter>(emitter);
	}

	// One frame: refresh the blocks, then step. The two are separate systems in a
	// scheduler and are called together here for the same reason they are
	// registered in that order - a block handed out after the step emits nothing
	// for one frame.
	engine::effects::ParticleStatistics Frame(Store &store, float delta) {
		engine::scene::ResolveAttachments(store);
		engine::effects::RefreshEmitters(store);
		return engine::effects::StepParticles(store, delta);
	}

	bool HasParent(const Store &store, Entity emitter) {
		return store.ParentOf(emitter) != engine::ecs::NULL_ENTITY;
	}
}

// --- the packing -------------------------------------------------------------

TEST_CASE("a particle's size survives being packed", "[effects]") {
	const uint32_t packed = PackParticleSize(1.5f, 3.25f);

	// A millimetre of resolution over sixty-four metres, so the round trip is
	// close rather than exact - and the tolerance is the quantum rather than a
	// number picked to make the test pass.
	const float quantum = MAX_PARTICLE_SIZE / 65535.0f;
	REQUIRE(std::abs(UnpackParticleWidth(packed) - 1.5f) <= quantum);
	REQUIRE(std::abs(UnpackParticleHeight(packed) - 3.25f) <= quantum);

	// **Clamped, never wrapped**, which is the failure the packing exists to
	// avoid: a wrapped size is a sixty-five-metre puff drawn one millimetre
	// across, which reads as a particle that vanished.
	const uint32_t huge = PackParticleSize(1000.0f, 1000.0f);
	REQUIRE(UnpackParticleWidth(huge) == Catch::Approx(MAX_PARTICLE_SIZE).margin(quantum));

	// And the low end, which is where an over-squashed particle lands.
	const uint32_t negative = PackParticleSize(-4.0f, -4.0f);
	REQUIRE(UnpackParticleWidth(negative) == 0.0f);
	REQUIRE(UnpackParticleHeight(negative) == 0.0f);
}

// --- the sampled curves ------------------------------------------------------

TEST_CASE("a curve is sampled at both ends, not just the first fifteen", "[effects]") {
	ParticleEmitter emitter;
	emitter.Size = NumberSequence{4.0f, 0.0f};
	emitter.Transparency = NumberSequence{0.0f, 1.0f};
	emitter.Colour = ColorSequence{Color3{1.0f, 0.0f, 0.0f}, Color3{0.0f, 0.0f, 1.0f}};

	ParticleCurves curves;
	SampleCurves(emitter, curves);

	// **The last sample is at time 1 and not at 15/16.** Off by one in the
	// direction that shows: a size curve ending at zero that never reaches zero
	// makes every particle pop out of existence at its final width instead of
	// shrinking away.
	REQUIRE(curves.Size[0] == Catch::Approx(4.0f));
	REQUIRE(curves.Size[CURVE_SAMPLES - 1] == Catch::Approx(0.0f).margin(1e-5));

	// Alpha is stored as opacity - one minus transparency - because that is what
	// the packed colour wants, and doing the flip in the step would be half a
	// million subtractions to save one here.
	REQUIRE(curves.Alpha[0] == Catch::Approx(1.0f));
	REQUIRE(curves.Alpha[CURVE_SAMPLES - 1] == Catch::Approx(0.0f).margin(1e-5));

	REQUIRE(SampleAt(curves.Size, 0.5f) == Catch::Approx(2.0f).margin(0.05));
	REQUIRE(SampleAt(curves.Size, -1.0f) == Catch::Approx(4.0f));
	REQUIRE(SampleAt(curves.Size, 2.0f) == Catch::Approx(0.0f).margin(1e-5));

	// The colour blend is integer arithmetic in the packed representation, so a
	// midpoint between pure red and pure blue is about half of each.
	const uint32_t middle = SampleColourAt(curves.Colour, 0.5f);
	REQUIRE((middle & 0xFFu) > 100);
	REQUIRE((middle & 0xFFu) < 155);
	REQUIRE(((middle >> 16) & 0xFFu) > 100);
	REQUIRE(((middle >> 16) & 0xFFu) < 155);
}

// --- blocks ------------------------------------------------------------------

TEST_CASE("an emitter gets a block sized by its own rate and lifetime", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);

	Settings(store, emitter).Rate = 10.0f;
	Settings(store, emitter).Lifetime = NumberRange{2.0f, 2.0f};

	REQUIRE(store.Get<EmitterSlot>(emitter)->Index == NO_SLOT);
	Frame(store, 0.0f);

	const auto *system = store.Resource<ParticleSystem>();
	const uint32_t slot = store.Get<EmitterSlot>(emitter)->Index;
	REQUIRE(slot != NO_SLOT);

	// Rate times the longest life, rounded up, plus one - the plus one is what
	// stops an emitter at exactly one particle a second with a one-second life
	// oscillating between zero slots and one.
	REQUIRE(system->Blocks[slot].Capacity == 21);
}

TEST_CASE("an emitter added after quiet ticks of moving parts still claims a block", "[effects]") {
	Store store("effects_test");
	engine::effects::RegisterEffectClasses();
	engine::effects::InstallParticles(store, 4096);
	engine::scene::PartDesc desc;
	desc.Size = Vector3{2.0f, 2.0f, 2.0f};
	desc.Simulated = false;
	const Entity part = engine::scene::MakePart(store, desc);
	store.Observe<engine::scene::Transform>();

	// No emitter yet: parts move, and the refresh has nothing to do.
	for (int tick = 0; tick < 3; ++tick) {
		store.GetMutable<engine::scene::Transform>(part)->Frame.Position.X += 1.0f;
		store.MarkChanged<engine::scene::Transform>(part);
		CHECK(Frame(store, 1.0f / 60.0f).Blocks == 0);
	}

	const Entity emitter =
		store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("ParticleEmitter")));
	store.SetParent(emitter, part);
	Settings(store, emitter).Rate = 10.0f;
	Frame(store, 0.0f);
	REQUIRE(store.Get<EmitterSlot>(emitter)->Index != NO_SLOT);
	CHECK(store.Resource<ParticleSystem>()->Statistics.Blocks == 1);
}

TEST_CASE("an activation policy gates blocks and restores resident emission", "[effects][activation]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	const Entity part = store.ParentOf(emitter);
	auto *system = store.ResourceMutable<ParticleSystem>();
	system->DeviceStepped = true;

	Settings(store, emitter).Rate = 20.0f;
	Settings(store, emitter).Lifetime = NumberRange{2.0f, 2.0f};
	store.SetParent(emitter, engine::ecs::NULL_ENTITY);
	engine::effects::RefreshEmitters(store, HasParent, 1);
	CHECK(store.Get<EmitterSlot>(emitter)->Index == NO_SLOT);
	CHECK(system->Blocks.empty());

	store.SetParent(emitter, part);
	engine::effects::RefreshEmitters(store, HasParent, 1);
	const uint32_t slot = store.Get<EmitterSlot>(emitter)->Index;
	REQUIRE(slot != NO_SLOT);
	CHECK(system->RuntimeStates[slot].Enabled);
	CHECK(system->RuntimeStates[slot].ContinuousRate == Catch::Approx(20.0f));

	store.SetParent(emitter, engine::ecs::NULL_ENTITY);
	engine::effects::RefreshEmitters(store, HasParent, 1);
	CHECK_FALSE(system->RuntimeStates[slot].Enabled);
	CHECK(system->RuntimeStates[slot].ContinuousRate == 0.0f);
	CHECK(system->RuntimeStates[slot].DeviceRetiring);

	store.SetParent(emitter, part);
	engine::effects::RefreshEmitters(store, HasParent, 1);
	CHECK(system->RuntimeStates[slot].Enabled);
	CHECK(system->RuntimeStates[slot].ContinuousRate == Catch::Approx(20.0f));
	CHECK_FALSE(system->RuntimeStates[slot].DeviceRetiring);
	CHECK(system->RetiringBlocks.empty());
}

// Roblox emits nothing from storage. The part moves, not the emitter, so the
// emitter's own rows never change: only `OutsideWorld` membership says so.
TEST_CASE("an emitter in storage owns no block until its part enters Workspace", "[effects][activation]") {
	Store store("effects_test");
	engine::scene::RegisterSceneClasses();
	const Entity workspace = engine::scene::InstallServices(store);
	const Entity storage =
		engine::scene::ServiceOf(store, engine::ecs::Classes::Find(engine::core::Name("ReplicatedStorage")));
	REQUIRE(storage != engine::ecs::NULL_ENTITY);
	const Entity emitter = MakeEmitter(store);
	const Entity part = store.ParentOf(emitter);
	REQUIRE(store.SetParent(part, storage));
	Settings(store, emitter).Rate = 20.0f;

	engine::scene::SyncWorldMembership(store);
	engine::effects::RefreshEmitters(store);
	CHECK(store.Get<EmitterSlot>(emitter)->Index == NO_SLOT);

	REQUIRE(store.SetParent(part, workspace));
	engine::scene::SyncWorldMembership(store);
	engine::effects::RefreshEmitters(store);
	const uint32_t slot = store.Get<EmitterSlot>(emitter)->Index;
	REQUIRE(slot != NO_SLOT);
	CHECK(store.Resource<ParticleSystem>()->RuntimeStates[slot].ContinuousRate == Catch::Approx(20.0f));
}

// Leaving Workspace is not disabling: the particles in the air go with the
// emitter at once, and an `Emit` queued in storage is dropped.
TEST_CASE(
	"an emitter leaving Workspace gives its block and live particles back at once", "[effects][activation]"
) {
	Store store("effects_test");
	engine::scene::RegisterSceneClasses();
	const Entity workspace = engine::scene::InstallServices(store);
	const Entity storage =
		engine::scene::ServiceOf(store, engine::ecs::Classes::Find(engine::core::Name("ServerStorage")));
	const Entity emitter = MakeEmitter(store);
	const Entity part = store.ParentOf(emitter);
	REQUIRE(store.SetParent(part, workspace));
	Settings(store, emitter).Rate = 60.0f;
	Settings(store, emitter).Lifetime = NumberRange{5.0f, 5.0f};
	engine::scene::SyncWorldMembership(store);
	Frame(store, 1.0f / 60.0f);
	REQUIRE(store.Resource<ParticleSystem>()->Statistics.Live > 0);

	REQUIRE(store.SetParent(part, storage));
	engine::scene::SyncWorldMembership(store);
	Frame(store, 1.0f / 60.0f);
	CHECK(store.Get<EmitterSlot>(emitter)->Index == NO_SLOT);
	CHECK(store.Resource<ParticleSystem>()->Statistics.Live == 0);

	store.GetMutable<EmitterSlot>(emitter)->Requested = 10;
	Frame(store, 1.0f / 60.0f);
	CHECK(store.Get<EmitterSlot>(emitter)->Requested == 0);
	CHECK(store.Get<EmitterSlot>(emitter)->Index == NO_SLOT);
}

// `template:Clone()`, `Parent = part`, `Emit(10)` in one resume, before any sync.
TEST_CASE("a burst asked of an emitter just taken out of storage is not lost", "[effects][activation]") {
	Store store("effects_test");
	engine::scene::RegisterSceneClasses();
	const Entity workspace = engine::scene::InstallServices(store);
	const Entity storage =
		engine::scene::ServiceOf(store, engine::ecs::Classes::Find(engine::core::Name("ReplicatedStorage")));
	const Entity emitter = MakeEmitter(store);
	const Entity part = store.ParentOf(emitter);
	REQUIRE(store.SetParent(part, storage));
	Settings(store, emitter).Enabled = false;
	engine::scene::SyncWorldMembership(store);
	Frame(store, 1.0f / 60.0f);

	REQUIRE(store.SetParent(part, workspace));
	REQUIRE(engine::effects::EmitParticles(store, emitter, 10));
	Frame(store, 1.0f / 60.0f);
	CHECK(store.Resource<ParticleSystem>()->Statistics.Live == 10);
}

TEST_CASE("a world loaded over emitters keeps nothing of their pool", "[effects][snapshot]") {
	const auto running = [](Store &store, bool device, int more) {
		const Entity first = MakeEmitter(store);
		store.ResourceMutable<ParticleSystem>()->DeviceStepped = device;
		Settings(store, first).Rate = 40.0f;
		std::vector<Entity> others;
		for (int at = 0; at < more; at++) {
			others.push_back(
				store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("ParticleEmitter")))
			);
			store.SetParent(others.back(), store.ParentOf(first));
			Settings(store, others.back()).Rate = 10.0f + float(at);
		}
		for (int tick = 0; tick < 20; tick++)
			Frame(store, 1.0f / 60.0f);
		return std::pair{first, others};
	};

	for (const bool device : {false, true}) {
		INFO("device " << device);
		Store source{"source"};
		const Entity emitter = running(source, device, 1).first;
		engine::core::ByteWriter writer;
		REQUIRE(source.Save(writer));

		// Many blocks, some of them freed and some still retiring.
		Store used{"used"};
		const auto [kept, others] = running(used, device, 12);
		for (size_t at = 0; at < others.size(); at += 2)
			used.Destroy(others[at]);
		Settings(used, others[1]).Enabled = false;
		Frame(used, 1.0f / 60.0f);
		{
			const auto &pool = *used.Resource<ParticleSystem>();
			REQUIRE(pool.SpawnStates.size() > 2);
			REQUIRE((!pool.FreeSlots.empty() || !pool.RetiringBlocks.empty()));

			// The reader clears whatever it is given, not only the new pool a load hands it.
			ParticleSystem worn = pool;
			engine::core::ByteReader none({});
			engine::ecs::Components::Describe(engine::ecs::Components::Of<ParticleSystem>())
				.Read(none, &worn, 1);
			CHECK(worn.SpawnStates.empty());
			CHECK(worn.RuntimeStates.empty());
			CHECK(worn.FreeSlots.empty());
			CHECK(worn.RetiringBlocks.empty());
		}
		Store fresh{"fresh"};
		for (Store *store : {&used, &fresh}) {
			engine::core::ByteReader reader(writer.Bytes());
			REQUIRE(store->Load(reader));
			const auto &pool = *store->Resource<ParticleSystem>();
			CHECK(pool.Blocks.empty());
			CHECK(pool.SpawnStates.empty());
			CHECK(pool.RuntimeStates.empty());
			CHECK(pool.FreeSlots.empty());
			CHECK(pool.RetiringBlocks.empty());
			CHECK(pool.Births.empty());
			CHECK(pool.Reserved.empty());
			CHECK(pool.Free.empty());
			CHECK(pool.States.empty());
			CHECK(store->Get<EmitterSlot>(emitter)->Index == NO_SLOT);
			// How large a pool is belongs to whoever draws the world, so it is asked for again.
			REQUIRE(pool.MaximumCapacity == 0);
			engine::effects::InstallParticles(*store, 4096);
			store->ResourceMutable<ParticleSystem>()->DeviceStepped = device;
			for (int tick = 0; tick < 20; tick++)
				Frame(*store, 1.0f / 60.0f);
			const auto &again = *store->Resource<ParticleSystem>();
			CHECK(again.Blocks.size() == 2);
			CHECK(again.SpawnStates.size() == 2);
			CHECK(again.Statistics.EmittersRefused == 0);
			if (!device) CHECK(again.Statistics.Live > 0);
		}
	}
}

TEST_CASE("a disabled emitter keeps its block until its particles are gone", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);

	Settings(store, emitter).Rate = 60.0f;
	Settings(store, emitter).Lifetime = NumberRange{0.2f, 0.2f};

	Frame(store, 1.0f / 60.0f);
	REQUIRE(store.Resource<ParticleSystem>()->Statistics.Live > 0);

	// **Disabling does not kill what is already alive**, which is Roblox's
	// behaviour and the only usable one: an explosion is enabled for a frame and
	// then off, and a version that cleared the pool would make that emit nothing
	// anybody ever saw.
	Settings(store, emitter).Enabled = false;
	Frame(store, 1.0f / 60.0f);
	REQUIRE(store.Resource<ParticleSystem>()->Statistics.Live > 0);
	REQUIRE(store.Get<EmitterSlot>(emitter)->Index != NO_SLOT);

	// Once they have aged out, the block goes back.
	for (int step = 0; step < 30; step++) {
		Frame(store, 1.0f / 60.0f);
	}
	REQUIRE(store.Resource<ParticleSystem>()->Statistics.Live == 0);
	REQUIRE(store.Get<EmitterSlot>(emitter)->Index == NO_SLOT);
}

// A script that rewrites a property every tick must not rebuild the presented
// batch layout; only the fields a batch copies move it.
TEST_CASE("an emitter edit moves the layout only when a batch field changes", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	Settings(store, emitter).Rate = 10.0f;
	Frame(store, 0.0f);
	REQUIRE(store.Get<EmitterSlot>(emitter)->Index != NO_SLOT);
	const uint64_t layout = store.Resource<ParticleSystem>()->LayoutRevision;

	store.ClearChanges();
	Settings(store, emitter).Speed = NumberRange{5.0f, 5.0f};
	Frame(store, 0.0f);
	CHECK(store.Resource<ParticleSystem>()->LayoutRevision == layout);

	store.ClearChanges();
	Settings(store, emitter).Additive = true;
	Frame(store, 0.0f);
	CHECK(store.Resource<ParticleSystem>()->LayoutRevision == layout + 1);

	// The grade lives in its own row and is a batch field all the same.
	store.ClearChanges();
	const engine::core::Name thermal("Thermal");
	REQUIRE(store.SetProperty(emitter, engine::core::Name("Effect"), &thermal, sizeof(thermal)));
	Frame(store, 0.0f);
	CHECK(store.Resource<ParticleSystem>()->LayoutRevision == layout + 2);

	store.ClearChanges();
	Settings(store, emitter).DepthFade = 0.5f;
	Frame(store, 0.0f);
	CHECK(store.Resource<ParticleSystem>()->LayoutRevision == layout + 3);

	store.ClearChanges();
	Settings(store, emitter).HaloSize = 6.0f;
	Frame(store, 0.0f);
	CHECK(store.Resource<ParticleSystem>()->LayoutRevision == layout + 4);
}

// Emitters are refreshed in the middle of a tick. What moves after that is cleared before
// they are refreshed again, and only the emitters it carries may become other ones by it.
TEST_CASE("an emitter whose parent stands is left alone while other things move", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	const Entity part = store.ParentOf(emitter);
	Settings(store, emitter).Rate = 10.0f;
	Settings(store, emitter).VelocityInheritance = 1.0f;
	engine::scene::PartDesc desc;
	desc.Simulated = false;
	const Entity stranger = engine::scene::MakePart(store, desc);
	const auto place = [&](Entity moved, float x) {
		store.GetMutable<engine::scene::Transform>(moved)->Frame.Position.X = x;
	};
	const auto tick = [&](auto &&late) {
		engine::scene::ResolveAttachments(store);
		engine::effects::RefreshEmitters(store);
		late();
		store.ClearChanges();
	};
	const auto nothing = [] {};
	tick(nothing);
	tick(nothing);
	const uint32_t slot = store.Get<EmitterSlot>(emitter)->Index;
	REQUIRE(slot != NO_SLOT);
	const auto block = [&]() -> const engine::effects::EmitterBlock & {
		return store.Resource<ParticleSystem>()->Blocks[slot];
	};
	const auto resident = [&] { return store.Resource<ParticleSystem>()->ResidentRevision; };

	uint32_t revision = block().Revision;
	const uint64_t sent = resident();
	for (int step = 1; step <= 5; ++step)
		tick([&] { place(stranger, float(step)); });
	CHECK(block().Revision == revision);
	CHECK(resident() == sent);

	// Its own part moved in the same way is seen in the next tick, and once.
	tick([&] { place(part, 7.0f); });
	CHECK(block().Frame.Position.X == 0.0f);
	tick(nothing);
	CHECK(block().Frame.Position.X == 7.0f);
	CHECK(block().Revision != revision);
	revision = block().Revision;
	tick([&] { place(stranger, 0.0f); });
	tick(nothing);
	CHECK(block().Revision == revision);

	// So are its size and its speed, which leave the frame as it was.
	tick([&] { store.GetMutable<engine::scene::Bounds>(part)->HalfExtent.X = 4.0f; });
	tick(nothing);
	CHECK(store.Resource<ParticleSystem>()->SpawnStates[slot].Half.X == 4.0f);
	CHECK(block().Revision != revision);
	revision = block().Revision;
	engine::scene::Motion rising;
	rising.Linear.Y = 3.0f;
	tick([&] { store.Set(part, rising); });
	tick(nothing);
	CHECK(store.Resource<ParticleSystem>()->SpawnStates[slot].Inherited.Y == 3.0f);
	CHECK(block().Revision != revision);

	// A field the emitter lies in moves with its part, which is not the emitter's parent.
	engine::scene::VectorField3D wind;
	wind.Vector = {1.0f, 0.0f, 0.0f};
	store.Set(stranger, wind);
	store.SetParent(part, stranger);
	tick(nothing);
	tick(nothing);
	REQUIRE(block().ForceField.Source == stranger);
	revision = block().Revision;
	tick([&] { place(stranger, 12.0f); });
	tick(nothing);
	CHECK(block().ForceField.Frame.Position.X == 12.0f);
	CHECK(block().Revision != revision);
}

// Most ticks ask only the emitters that something was done to. A second world that asks all of
// them in every tick has to come to the same rows, and a reader has to be told of each that changed.
TEST_CASE("asking only the emitters that something concerns changes no block", "[effects]") {
	using engine::effects::EmitterBlock;
	constexpr size_t PARTS = 12;
	struct World {
		Store Rows{"effects_test"};
		std::vector<Entity> Parts, Points, Emitters;
		std::map<uint32_t, std::array<uint32_t, 3>> Seen;
	};
	std::array<World, 2> worlds;
	const auto kind = engine::ecs::Classes::Find;
	for (World &world : worlds) {
		Store &store = world.Rows;
		world.Emitters.push_back(MakeEmitter(store));
		store.ResourceMutable<ParticleSystem>()->DeviceStepped = true;
		world.Parts.push_back(store.ParentOf(world.Emitters[0]));
		while (world.Parts.size() < PARTS) {
			engine::scene::PartDesc desc;
			desc.Simulated = false;
			world.Parts.push_back(engine::scene::MakePart(store, desc));
		}
		for (size_t part = 0; part < PARTS; part++) {
			const Entity point = store.CreateInstance(kind(engine::core::Name("Attachment")));
			store.SetParent(point, world.Parts[part]);
			world.Points.push_back(point);
			for (int each = 0; each < 4; each++) {
				const Entity emitter = store.CreateInstance(kind(engine::core::Name("ParticleEmitter")));
				store.SetParent(emitter, each < 3 ? world.Parts[part] : point);
				ParticleEmitter &settings = Settings(store, emitter);
				settings.Rate = 5.0f;
				settings.Lifetime = NumberRange{0.2f, 0.4f};
				settings.VelocityInheritance = part % 3 == 0 && each == 1 ? 1.0f : 0.0f;
				settings.RateOverDistance = part % 4 == 0 && each == 2 ? 3.0f : 0.0f;
				if (part % 5 == 1 && each == 2) settings.TrailOf = world.Emitters.back();
				world.Emitters.push_back(emitter);
			}
		}
		engine::scene::VectorField3D wind;
		wind.Vector = {1.0f, 0.0f, 0.0f};
		store.Set(world.Parts[2], wind);
	}

	uint32_t dice = 7;
	const auto roll = [&](uint32_t sides) {
		dice = dice * 1664525u + 1013904223u;
		return (dice >> 8) % sides;
	};
	size_t narrower = 0;
	uint64_t told = 0;
	for (int tick = 0; tick < 600; tick++) {
		const uint32_t what = roll(12), which = roll(1000), late = roll(PARTS);
		const float value = float(roll(100)) * 0.1f;
		for (size_t at = 0; at < worlds.size(); at++) {
			Store &store = worlds[at].Rows;
			const Entity part = worlds[at].Parts[which % PARTS];
			const Entity emitter = worlds[at].Emitters[which % worlds[at].Emitters.size()];
			const auto turned = [&](Entity moved) {
				auto &frame = store.GetMutable<engine::scene::Transform>(moved)->Frame;
				frame.Position.X = value;
			};
			if (what < 4) turned(part);
			if (what == 4)
				store.GetMutable<engine::scene::Attachment>(worlds[at].Points[which % PARTS])
					->Frame.Position.Y = value;
			if (what == 5) Settings(store, emitter).Rate = value * 4.0f;
			if (what == 6) Settings(store, emitter).Enabled = !Settings(store, emitter).Enabled;
			if (what == 7) (void)engine::effects::EmitParticles(store, emitter, 3);
			if (what == 8) store.GetMutable<engine::scene::Bounds>(part)->HalfExtent.X = value;
			if (what == 9) {
				engine::scene::Motion motion;
				motion.Linear.Y = value;
				store.Set(part, motion);
			}
			if (what == 10 && which % 5 == 0) store.SetParent(emitter, part);
			if (what == 11 && which % 5 == 0) Settings(store, emitter).MaxParticles = int(which % 40);

			auto &system = *store.ResourceMutable<ParticleSystem>();
			if (at == 1) system.RefreshRequested = true;
			engine::scene::ResolveAttachments(store);
			const uint32_t generation = system.ClaimGeneration;
			engine::effects::RefreshEmitters(store);
			if (at == 0) narrower += system.ClaimGeneration == generation;
			(void)engine::effects::StepParticles(store, 1.0f / 60.0f);
			// Something moves after them, so that no list of what was written is whole.
			if (tick % 3 != 0) turned(worlds[at].Parts[late]);
			store.ClearChanges();
		}

		const auto &some = *worlds[0].Rows.Resource<ParticleSystem>();
		const auto &all = *worlds[1].Rows.Resource<ParticleSystem>();
		INFO("tick " << tick << " did " << what << " to " << which);
		REQUIRE(some.Blocks.size() == all.Blocks.size());
		REQUIRE(some.Statistics.Blocks == all.Statistics.Blocks);
		REQUIRE(some.LayoutRevision == all.LayoutRevision);
		REQUIRE(some.ResidentRevision == all.ResidentRevision);
		for (uint32_t index = 0; index < some.Blocks.size(); index++) {
			const EmitterBlock &one = some.Blocks[index], &other = all.Blocks[index];
			INFO("block " << index);
			REQUIRE(one.Capacity == other.Capacity);
			const std::array<uint32_t, 3> now{one.Generation, one.Revision, one.CurveRevision};
			if (worlds[0].Seen[index] != now) REQUIRE(some.RowChangedSince(index, told));
			worlds[0].Seen[index] = now;
			REQUIRE(now == std::array{other.Generation, other.Revision, other.CurveRevision});
			if (one.Capacity == 0) continue;
			REQUIRE(one.First == other.First);
			REQUIRE(one.Owner == other.Owner);
			REQUIRE(one.Frame.Position == other.Frame.Position);
			REQUIRE(one.Source == other.Source);
			REQUIRE(one.TrailRate == other.TrailRate);
			REQUIRE(one.ForceField.Source == other.ForceField.Source);
			REQUIRE(some.SpawnStates[index].Half == all.SpawnStates[index].Half);
			REQUIRE(some.SpawnStates[index].Inherited == all.SpawnStates[index].Inherited);
			REQUIRE(some.RuntimeStates[index].Requested == all.RuntimeStates[index].Requested);
			REQUIRE(some.RuntimeStates[index].Live == all.RuntimeStates[index].Live);
			REQUIRE(some.RuntimeStates[index].ContinuousRate == all.RuntimeStates[index].ContinuousRate);
			REQUIRE(some.RuntimeStates[index].DeviceRetiring == all.RuntimeStates[index].DeviceRetiring);
		}
		told = some.ResidentRevision;
	}
	// Otherwise this compared a thing with itself.
	CHECK(narrower > 100);
}

TEST_CASE("a pool that is full refuses blocks rather than overlapping them", "[effects]") {
	Store store("effects_test");
	engine::effects::RegisterEffectClasses();
	engine::effects::InstallParticles(store, 64);

	engine::scene::PartDesc desc;
	desc.Simulated = false;
	const Entity part = engine::scene::MakePart(store, desc);

	// Each wants 21 slots against a pool of 64, so the fourth cannot fit.
	std::vector<Entity> emitters;
	for (int index = 0; index < 4; index++) {
		const Entity emitter =
			store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("ParticleEmitter")));
		emitters.push_back(emitter);
		store.SetParent(emitter, part);
		store.GetMutable<ParticleEmitter>(emitter)->Rate = 10.0f;
		store.GetMutable<ParticleEmitter>(emitter)->Lifetime = NumberRange{2.0f, 2.0f};
	}

	Frame(store, 0.0f);

	const auto *system = store.Resource<ParticleSystem>();
	REQUIRE(system->Statistics.EmittersRefused == 1);
	REQUIRE(system->Statistics.EmitterClaimAttempts == 4);

	// A full pool is a state, not a reason to run the same failed allocation
	// and warning path on every tick. The refusal remains visible in statistics.
	store.ClearChanges();
	Frame(store, 0.0f);
	system = store.Resource<ParticleSystem>();
	CHECK(system->Statistics.EmittersRefused == 1);
	CHECK(system->Statistics.EmitterClaimAttempts == 0);

	// Returning capacity wakes refused rows once. Reclaim follows claim within a
	// refresh, so the newly free range is deliberately consumed next frame.
	store.Destroy(emitters.front());
	store.ClearChanges();
	Frame(store, 0.0f);
	store.ClearChanges();
	Frame(store, 0.0f);
	system = store.Resource<ParticleSystem>();
	CHECK(system->Statistics.EmittersRefused == 0);
	CHECK(system->Statistics.EmitterClaimAttempts == 1);
	CHECK(store.Get<EmitterSlot>(emitters.back())->Index != NO_SLOT);

	// **The blocks that did fit must not overlap**, which is the failure a
	// refusal exists to prevent: two emitters sharing a range write each other's
	// particles and the effect flickers between two shapes.
	for (const auto &left : system->Blocks) {
		for (const auto &right : system->Blocks) {
			if (&left == &right || left.Capacity == 0 || right.Capacity == 0) {
				continue;
			}
			const bool disjoint =
				left.First + left.Capacity <= right.First || right.First + right.Capacity <= left.First;
			REQUIRE(disjoint);
		}
	}
}

TEST_CASE("a growable pool expands once before refusing emitter blocks", "[effects]") {
	Store store("effects_test");
	engine::effects::RegisterEffectClasses();
	engine::effects::InstallParticles(store, 64, 128);

	engine::scene::PartDesc desc;
	desc.Simulated = false;
	const Entity part = engine::scene::MakePart(store, desc);

	for (int index = 0; index < 7; index++) {
		const Entity emitter =
			store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("ParticleEmitter")));
		store.SetParent(emitter, part);
		store.GetMutable<ParticleEmitter>(emitter)->Rate = 10.0f;
		store.GetMutable<ParticleEmitter>(emitter)->Lifetime = NumberRange{2.0f, 2.0f};
	}

	Frame(store, 0.0f);

	const auto *system = store.Resource<ParticleSystem>();
	REQUIRE(system->Capacity == 128);
	REQUIRE(system->MaximumCapacity == 128);
	CHECK(system->Used == 126);
	CHECK(system->Instances.size() == 128);
	CHECK(system->States.size() == 128);
	CHECK(system->Statistics.EmittersRefused == 1);
	CHECK(system->Statistics.EmitterClaimAttempts == 7);

	store.ClearChanges();
	Frame(store, 0.0f);
	CHECK(store.Resource<ParticleSystem>()->Statistics.EmitterClaimAttempts == 0);
}

TEST_CASE("a device particle pool grows from no host allocation", "[effects]") {
	Store store("effects_test");
	engine::effects::RegisterEffectClasses();
	engine::effects::InstallParticles(store, 0, 128);
	store.ResourceMutable<ParticleSystem>()->DeviceStepped = true;

	const ParticleSystem *system = store.Resource<ParticleSystem>();
	REQUIRE(system != nullptr);
	CHECK(system->Capacity == 0);
	CHECK(system->Instances.empty());
	CHECK(system->States.empty());

	engine::scene::PartDesc desc;
	desc.Simulated = false;
	const Entity part = engine::scene::MakePart(store, desc);
	const Entity emitter =
		store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("ParticleEmitter")));
	store.SetParent(emitter, part);
	store.GetMutable<ParticleEmitter>(emitter)->Rate = 10.0f;
	store.GetMutable<ParticleEmitter>(emitter)->Lifetime = NumberRange{2.0f, 2.0f};

	Frame(store, 0.0f);

	system = store.Resource<ParticleSystem>();
	CHECK(system->Capacity == 32);
	CHECK(system->MaximumCapacity == 128);
	CHECK(system->Used == 21);
	CHECK(system->Instances.empty());
	CHECK(system->States.empty());
}

// --- the step ----------------------------------------------------------------

TEST_CASE("particles are born, age and are retired", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);

	Settings(store, emitter).Rate = 60.0f;
	Settings(store, emitter).Lifetime = NumberRange{0.5f, 0.5f};
	Settings(store, emitter).Speed = NumberRange{0.0f, 0.0f};

	// **Two on the first frame and one on every frame after**, which is the
	// accumulator's starting debt plus the frame's own owing: a block begins
	// owing one so that "enable it and it starts" holds at every rate, and at
	// sixty a second a frame owes one more.
	const auto first = Frame(store, 1.0f / 60.0f);
	REQUIRE(first.Emitted == 2);
	REQUIRE(first.Live == 2);

	for (int step = 0; step < 29; step++) {
		Frame(store, 1.0f / 60.0f);
	}

	// Thirty frames at sixty a second is half a second, which is exactly the
	// lifetime - so the pool is full of particles about to expire.
	//
	// **Thirty-one and not thirty**, because a fresh block owes one particle
	// immediately: `RefreshEmitters` starts the accumulator at 1 so an emitter
	// enabled at a low rate does not go dark for `1 / Rate` seconds. One extra at
	// the very start, and the steady rate is unchanged.
	REQUIRE(store.Resource<ParticleSystem>()->Statistics.Live == 31);

	// **And then back to thirty, which is the claim worth pinning.** The starting
	// debt moves the *first* particle and nothing else: once the extra one has
	// aged out the population is rate times lifetime - sixty a second over half a
	// second - exactly as it was before the debt existed. An emitter that kept its
	// extra particle forever would be one whose rate quietly did not mean what it
	// says.
	const auto later = Frame(store, 1.0f / 60.0f);

	// The population is what this case pins. There used to be a
	// `REQUIRE(later.Retired >= 0)` above this line: `Retired` is a `uint32_t`,
	// so that was true of every value it could hold - a line that read as a
	// check and could not fail. It is gone rather than tightened, because on
	// this frame `Retired` is *zero* while `Live` falls from 31 to 30, and what
	// that says about when a retirement is counted is not something this case
	// was written to answer.
	REQUIRE(later.Live == 30);
}

TEST_CASE("a fractional rate still emits", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);

	// **Three a second at sixty frames a second owes 0.05 of a particle**, and
	// truncating that emits nothing forever. The accumulator is what makes a low
	// rate work at all.
	Settings(store, emitter).Rate = 3.0f;
	Settings(store, emitter).Lifetime = NumberRange{10.0f, 10.0f};

	// **One immediately, then three over the second**, which is the other half of
	// the accumulator's job and the one a slow fox emitter at a fifth of a
	// particle a second found: a block starts owing one, so "enable it and it
	// starts" is true at every rate. Without it an author sees nothing for five
	// seconds, turns the rate up, gets a crowd, and never learns the first one
	// was merely late.
	const uint32_t first = Frame(store, 1.0f / 60.0f).Emitted;
	REQUIRE(first == 1);

	uint32_t emitted = 0;
	for (int step = 0; step < 60; step++) {
		emitted += Frame(store, 1.0f / 60.0f).Emitted;
	}
	REQUIRE(emitted == 3);
}

TEST_CASE("device emitters retain timers without a host planning walk", "[effects][device]") {
	Store store("effects_test");
	engine::effects::RegisterEffectClasses();
	constexpr uint32_t emitters = 600;
	engine::effects::InstallParticles(store, emitters * 6);
	store.ResourceMutable<ParticleSystem>()->DeviceStepped = true;

	engine::scene::PartDesc desc;
	desc.Simulated = false;
	const Entity part = engine::scene::MakePart(store, desc);
	const auto emitterClass = engine::ecs::Classes::Find(engine::core::Name("ParticleEmitter"));
	for (uint32_t index = 0; index < emitters; index++) {
		const Entity emitter = store.CreateInstance(emitterClass);
		store.SetParent(emitter, part);
		Settings(store, emitter).Rate = 5.0f;
		Settings(store, emitter).Lifetime = NumberRange{1.0f, 1.0f};
	}

	Frame(store, 1.0f / 60.0f);
	const ParticleSystem *system = store.Resource<ParticleSystem>();
	REQUIRE(system != nullptr);
	REQUIRE(system->RuntimeStates.size() == emitters);
	for (const engine::effects::EmitterRuntime &runtime : system->RuntimeStates) {
		CHECK(runtime.ContinuousRate == 5.0f);
		CHECK(runtime.Spawned == 0);
		CHECK(runtime.Pending == 1.0f);
	}

	// A second tick still does no work proportional to the emitter count. The
	// device runtime table advances these fields when the scene is presented.
	const uint64_t revision = system->PresentationRevision;
	Frame(store, 1.0f / 60.0f);
	system = store.Resource<ParticleSystem>();
	CHECK(system->PresentationRevision == revision + 1);
	CHECK(system->RuntimeStates.back().Spawned == 0);
}

TEST_CASE("acceleration moves a particle and drag slows it", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);

	Settings(store, emitter).Rate = 60.0f;
	Settings(store, emitter).Lifetime = NumberRange{10.0f, 10.0f};
	Settings(store, emitter).Speed = NumberRange{0.0f, 0.0f};
	Settings(store, emitter).Acceleration = Vector3{0.0f, -10.0f, 0.0f};
	Settings(store, emitter).Shape = ParticleShape::Box;

	Frame(store, 0.1f);
	const Vector3 born = store.Resource<ParticleSystem>()->Instances[0].Position;

	for (int step = 0; step < 10; step++) {
		Frame(store, 0.1f);
	}
	const Vector3 fallen = store.Resource<ParticleSystem>()->Instances[0].Position;

	// Semi-implicit Euler, so it has fallen - the exact distance is the
	// integrator's and is not what this pins.
	REQUIRE(fallen.Y < born.Y);
}

TEST_CASE("a particle samples the nearest vector field without an ECS lookup per particle", "[effects]") {
	Store store("effects_field");
	const Entity emitter = MakeEmitter(store);
	const Entity part = store.ParentOf(emitter);

	engine::scene::RegisterSceneClasses();
	const Entity field =
		store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("VectorField3D")));
	store.SetParent(part, field);
	engine::scene::VectorField3D *description = store.GetMutable<engine::scene::VectorField3D>(field);
	REQUIRE(description != nullptr);
	description->Vector = Vector3{8.0f, 0.0f, 0.0f};
	description->LocalSpace = false;

	Settings(store, emitter).Rate = 1.0f;
	Settings(store, emitter).Lifetime = NumberRange{10.0f, 10.0f};
	Settings(store, emitter).Speed = NumberRange{0.0f, 0.0f};
	Settings(store, emitter).Shape = ParticleShape::Box;

	Frame(store, 0.1f);
	Frame(store, 0.1f);

	const ParticleSystem *system = store.Resource<ParticleSystem>();
	REQUIRE(system->Statistics.Live > 0);
	CHECK(system->States[0].Velocity.X == Catch::Approx(0.8f));
	CHECK(system->States[0].Velocity.Y == 0.0f);
	CHECK(system->States[0].Velocity.Z == 0.0f);
}

TEST_CASE("adding a field to an emitter ancestor refreshes retained particle blocks", "[effects]") {
	Store store("effects_field_refresh");
	const Entity emitter = MakeEmitter(store);
	const Entity part = store.ParentOf(emitter);

	Settings(store, emitter).Rate = 60.0f;
	Settings(store, emitter).Lifetime = NumberRange{10.0f, 10.0f};
	Settings(store, emitter).Speed = NumberRange{0.0f, 0.0f};
	Settings(store, emitter).Shape = ParticleShape::Box;

	Frame(store, 0.1f);
	ParticleSystem *system = store.ResourceMutable<ParticleSystem>();
	REQUIRE(system != nullptr);
	const uint32_t slot = store.Get<EmitterSlot>(emitter)->Index;
	REQUIRE(slot != NO_SLOT);
	REQUIRE(system->Blocks[slot].ForceField.Source == engine::ecs::NULL_ENTITY);

	engine::scene::VectorField3D field;
	field.Vector = Vector3{8.0f, 0.0f, 0.0f};
	field.LocalSpace = false;
	store.SetComponent(part, engine::ecs::Components::Of<engine::scene::VectorField3D>(), &field);

	Frame(store, 0.1f);
	REQUIRE(system->Blocks[slot].ForceField.Source == part);
	CHECK(system->States[0].Velocity.X == Catch::Approx(0.8f));
}

TEST_CASE("distance emission follows parent travel rather than frame time", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);

	Settings(store, emitter).Rate = 0.0f;
	Settings(store, emitter).RateOverDistance = 2.0f;
	Settings(store, emitter).Lifetime = NumberRange{10.0f, 10.0f};
	Settings(store, emitter).Speed = NumberRange{0.0f, 0.0f};

	CHECK(Frame(store, 0.0f).Emitted == 0);

	const Entity part = store.ParentOf(emitter);
	auto *transform = store.GetMutable<engine::scene::Transform>(part);
	REQUIRE(transform != nullptr);
	transform->Frame.Position.X += 3.0f;

	// Two particles per metre over three metres, with no elapsed time. A
	// time-rate implementation would emit none here.
	CHECK(Frame(store, 0.0f).Emitted == 6);
}

TEST_CASE("distance emission counts no way over a cut", "[effects]") {
	for (const bool device : {false, true})
		for (const bool attached : {false, true}) {
			INFO("device " << device << ", on an attachment " << attached);
			Store store("effects_test");
			const Entity emitter = MakeEmitter(store);
			const Entity part = store.ParentOf(emitter);
			if (attached) {
				const Entity point = store.CreateInstance(engine::scene::AttachmentClass(), "Point");
				REQUIRE(store.SetParent(point, part));
				REQUIRE(store.SetParent(emitter, point));
			}
			auto *system = store.ResourceMutable<ParticleSystem>();
			system->DeviceStepped = device;
			Settings(store, emitter).Rate = 0.0f;
			Settings(store, emitter).RateOverDistance = 2.0f;
			Settings(store, emitter).Lifetime = NumberRange{10.0f, 10.0f};

			// What this frame asks for: a device counts all requests so far.
			uint32_t before = 0;
			const auto asked = [&] {
				const auto emitted = static_cast<uint32_t>(Frame(store, 0.0f).Emitted);
				if (!device) return emitted;
				const uint32_t total =
					system->RuntimeStates[store.Get<EmitterSlot>(emitter)->Index].Requested;
				return total - std::exchange(before, total);
			};
			const auto move = [&](float way) {
				store.GetMutable<engine::scene::Transform>(part)->Frame.Position.X += way;
			};
			CHECK(asked() == 0);
			move(3.0f);
			CHECK(asked() == 6);
			for (const float place : {100.0f, -400.0f}) {
				REQUIRE(engine::scene::CutTo(store, part, CFrame{Vector3{place, 0.0f, 0.0f}}));
				CHECK(asked() == 0);
				// The way starts anew at the new place.
				move(3.0f);
				CHECK(asked() == 6);
				const uint32_t index = store.Get<EmitterSlot>(emitter)->Index;
				CHECK(system->Blocks[index].Frame.Position.X == place + 3.0f);
			}
		}
}

TEST_CASE("an emitter's cached frame follows reparenting and a moved attachment", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	Frame(store, 0.0f);

	engine::scene::PartDesc desc;
	desc.Frame = CFrame{Vector3{12.0f, 3.0f, -7.0f}};
	desc.Simulated = false;
	const Entity destination = engine::scene::MakePart(store, desc);

	store.ClearChanges();
	REQUIRE(store.SetParent(emitter, destination));
	engine::effects::RefreshEmitters(store);

	const uint32_t slot = store.Get<EmitterSlot>(emitter)->Index;
	REQUIRE(slot != NO_SLOT);
	CHECK(store.Resource<ParticleSystem>()->Blocks[slot].Frame.Position == desc.Frame.Position);

	// An attachment under the part: moving the part moves the emitter through it.
	const Entity point = store.CreateInstance(engine::scene::AttachmentClass(), "EmitterPoint");
	REQUIRE(store.SetParent(point, destination));
	store.GetMutable<engine::scene::Attachment>(point)->Frame = CFrame{Vector3{0.0f, 2.0f, 0.0f}};
	REQUIRE(store.SetParent(emitter, point));
	Frame(store, 0.0f);

	store.ClearChanges();
	auto *transform = store.GetMutable<engine::scene::Transform>(destination);
	REQUIRE(transform != nullptr);
	transform->Frame.Position = Vector3{9.0f, 0.0f, 0.0f};
	Frame(store, 0.0f);

	const uint32_t moved = store.Get<EmitterSlot>(emitter)->Index;
	REQUIRE(moved != NO_SLOT);
	CHECK(store.Resource<ParticleSystem>()->Blocks[moved].Frame.Position == Vector3{9.0f, 2.0f, 0.0f});
}

TEST_CASE("a locked particle flies as a loose one does and goes with its part", "[effects]") {
	constexpr float STEP = 1.0f / 60.0f;
	// Turned every way, so no two axes can be mistaken for each other.
	CFrame turned = CFrame::Angles(0.4f, 1.1f, -0.7f);
	turned.Position = Vector3{30.0f, 5.0f, -12.0f};

	const auto world = [&](Store &store, bool locked) {
		const Entity emitter = MakeEmitter(store);
		auto &settings = Settings(store, emitter);
		settings.Rate = 60.0f;
		settings.Lifetime = NumberRange{5.0f, 5.0f};
		settings.Speed = NumberRange{2.0f, 6.0f};
		settings.SpreadAngle = {30.0f, 30.0f};
		settings.Acceleration = Vector3{1.0f, -4.0f, 0.5f};
		settings.Drag = 0.2f;
		settings.NoiseStrength = 2.0f;
		settings.LockedToPart = locked;
		store.GetMutable<engine::scene::Transform>(store.ParentOf(emitter))->Frame = turned;
		return store.ParentOf(emitter);
	};
	Store lockedStore("effects_locked"), looseStore("effects_loose");
	const Entity part = world(lockedStore, true);
	(void)world(looseStore, false);
	const auto &locked = *lockedStore.Resource<ParticleSystem>();
	const auto &loose = *looseStore.Resource<ParticleSystem>();
	const auto live = [](const ParticleSystem &system) { return system.RuntimeStates[0].Live; };

	// While the part stands still, being locked to it changes nothing.
	for (int step = 0; step < 60; ++step) {
		Frame(lockedStore, STEP);
		Frame(looseStore, STEP);
	}
	REQUIRE(live(locked) > 50);
	REQUIRE(live(locked) == live(loose));
	float apart = 0.0f, flown = 0.0f;
	for (uint32_t row = 0; row < live(locked); ++row) {
		const auto &one = locked.States[locked.Blocks[0].First + row];
		const auto &other = loose.States[loose.Blocks[0].First + row];
		REQUIRE(one.Seed == other.Seed);
		apart = std::max(apart, (one.Position - other.Position).Magnitude());
		flown = std::max(flown, (one.Position - turned.Position).Magnitude());
	}
	CHECK(flown > 3.0f);
	CHECK(apart < 1.0e-2f);

	// Then the part is somewhere else and turned another way, and they are where they were on it.
	std::map<uint32_t, Vector3> before;
	for (uint32_t row = 0; row < live(locked); ++row) {
		const auto &state = locked.States[locked.Blocks[0].First + row];
		before[state.Seed] = turned.PointToObjectSpace(state.Position);
	}
	CFrame moved = CFrame::Angles(-1.2f, 0.3f, 2.0f);
	moved.Position = Vector3{-8.0f, 40.0f, 3.0f};
	lockedStore.GetMutable<engine::scene::Transform>(part)->Frame = moved;
	Frame(lockedStore, 1.0e-4f);
	size_t followed = 0;
	for (uint32_t row = 0; row < live(locked); ++row) {
		const auto &state = locked.States[locked.Blocks[0].First + row];
		const auto was = before.find(state.Seed);
		if (was == before.end()) continue;
		followed += (moved.PointToObjectSpace(state.Position) - was->second).Magnitude() < 1.0e-2f;
	}
	CHECK(followed == before.size());
}

TEST_CASE("a disabled emitter accepts a burst and clear invalidates its block", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);

	Settings(store, emitter).Enabled = false;
	Settings(store, emitter).Rate = 0.0f;
	Settings(store, emitter).Lifetime = NumberRange{10.0f, 10.0f};

	REQUIRE(engine::effects::EmitParticles(store, emitter, 5));
	CHECK(Frame(store, 0.0f).Emitted == 5);
	CHECK(store.Resource<ParticleSystem>()->Statistics.Live == 5);

	REQUIRE(engine::effects::ClearParticles(store, emitter));
	Frame(store, 0.0f);
	CHECK(store.Resource<ParticleSystem>()->Statistics.Live == 0);
	CHECK(store.Get<EmitterSlot>(emitter)->Index == NO_SLOT);
}

TEST_CASE("an emitter whose rate rises gets the rows for it and loses no particle", "[effects][device]") {
	constexpr float STEP = 1.0f / 60.0f;
	const auto start = [](Store &store, Entity emitter, float rate) {
		Settings(store, emitter).Lifetime = NumberRange{1.0f, 1.0f};
		Settings(store, emitter).Rate = rate;
	};
	const auto blockOf = [](const Store &store, Entity emitter) {
		const uint32_t index = store.Get<EmitterSlot>(emitter)->Index;
		REQUIRE(index != NO_SLOT);
		return store.Resource<ParticleSystem>()->Blocks[index];
	};
	Store risen("effects_test"), steady("effects_test");
	const Entity climbs = MakeEmitter(risen), even = MakeEmitter(steady);
	start(risen, climbs, 1.0f);
	start(steady, even, 100.0f);

	// The age of each particle by its number. One that is gone before its second is over
	// was overwritten or dropped.
	std::map<uint32_t, float> alive;
	size_t cut = 0, moves = 0;
	uint32_t first = 0;
	const auto step = [&](float rate) {
		Settings(risen, climbs).Rate = rate;
		Frame(risen, STEP);
		Frame(steady, STEP);
		const auto *system = risen.Resource<ParticleSystem>();
		const auto block = blockOf(risen, climbs);
		std::map<uint32_t, float> now;
		for (uint32_t row = 0; row < system->Statistics.Live; ++row) {
			const auto &state = system->States[block.First + row];
			now[state.Seed] = state.Age;
			CHECK(system->Instances[block.First + row].Position == state.Position);
		}
		for (const auto &[number, age] : alive)
			cut += age + 2.0f * STEP < 1.0f && !now.contains(number) ? 1 : 0;
		alive = std::move(now);
		moves += std::exchange(first, block.First) != block.First ? 1 : 0;
	};
	for (int tick = 0; tick < 30; ++tick)
		step(1.0f);
	CHECK(alive.size() <= 2);
	for (int tick = 0; tick < 90; ++tick)
		step(100.0f);
	const uint32_t wanted = steady.Resource<ParticleSystem>()->Statistics.Live;
	CHECK(wanted > 95);
	INFO("alive " << alive.size() << ", from the start " << wanted << ", cut short " << cut);
	CHECK(std::abs(int(alive.size()) - int(wanted)) <= 2);
	CHECK(cut == 0);

	// A rate that wobbles or falls moves nothing, and one that climbs does it seldom.
	moves = 0;
	for (int tick = 0; tick < 60; ++tick)
		step(100.0f + float(tick % 7) * 3.0f);
	step(5.0f);
	CHECK(moves == 0);
	for (int tick = 0; tick < 300; ++tick)
		step(100.0f + float(tick));
	CHECK(moves <= 2);
	CHECK(cut == 0);

	// No more than its own limit.
	Settings(risen, climbs).MaxParticles = 150;
	Frame(risen, STEP);
	Settings(risen, climbs).Rate = 1'000.0f;
	Frame(risen, STEP);
	CHECK(blockOf(risen, climbs).Capacity == 150);

	// In a full pool it goes on with what it has, and gets its rows when some come free.
	{
		Store full("effects_test");
		const Entity small = MakeEmitter(full, 40), large = MakeEmitter(full, 40);
		start(full, large, 29.0f);
		Frame(full, STEP);
		start(full, small, 1.0f);
		Frame(full, STEP);
		Settings(full, small).Rate = 20.0f;
		Frame(full, STEP);
		CHECK(blockOf(full, small).Capacity < 21);
		CHECK(blockOf(full, large).Capacity == 30);
		full.DestroyInstance(large);
		Frame(full, STEP);
		Frame(full, STEP);
		CHECK(blockOf(full, small).Capacity >= 21);
	}

	// A device moves the particles itself on its next step, and it may take a while to come
	// to that. So the block stays the same one, and nobody gets the old rows while one of
	// its particles can be alive.
	{
		Store device("effects_test");
		const Entity emitter = MakeEmitter(device);
		device.ResourceMutable<ParticleSystem>()->DeviceStepped = true;
		start(device, emitter, 1.0f);
		Frame(device, STEP);
		const auto before = blockOf(device, emitter);
		const uint32_t index = device.Get<EmitterSlot>(emitter)->Index;
		const uint64_t layout = device.Resource<ParticleSystem>()->LayoutRevision;
		Settings(device, emitter).Rate = 100.0f;
		Frame(device, STEP);
		const auto after = blockOf(device, emitter);
		CHECK(device.Get<EmitterSlot>(emitter)->Index == index);
		CHECK(after.Generation == before.Generation);
		CHECK(after.Revision != before.Revision);
		CHECK(after.Capacity >= 101);
		CHECK(device.Resource<ParticleSystem>()->LayoutRevision != layout);
		const auto claims = [&] {
			const Entity other =
				device.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("ParticleEmitter")));
			REQUIRE(device.SetParent(other, device.ParentOf(emitter)));
			start(device, other, 1.0f);
			Frame(device, STEP);
			return blockOf(device, other).First;
		};
		CHECK(claims() != before.First);
		for (int tick = 0; tick < 62; ++tick)
			Frame(device, STEP);
		CHECK(claims() == before.First);
	}
}

TEST_CASE("changing MaxParticles reclaims the block at the new capacity and keeps its row", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);

	Settings(store, emitter).Enabled = false;
	Settings(store, emitter).Rate = 0.0f;
	Settings(store, emitter).MaxParticles = 2;
	REQUIRE(engine::effects::EmitParticles(store, emitter, 8));
	CHECK(Frame(store, 0.0f).Emitted == 2);

	const uint32_t firstSlot = store.Get<EmitterSlot>(emitter)->Index;
	REQUIRE(firstSlot != NO_SLOT);
	CHECK(store.Resource<ParticleSystem>()->Blocks[firstSlot].Capacity == 2);

	Settings(store, emitter).MaxParticles = 6;
	REQUIRE(engine::effects::EmitParticles(store, emitter, 6));
	CHECK(Frame(store, 0.0f).Emitted == 6);

	const uint32_t grownSlot = store.Get<EmitterSlot>(emitter)->Index;
	REQUIRE(grownSlot != NO_SLOT);
	CHECK(grownSlot == firstSlot);
	CHECK(store.Resource<ParticleSystem>()->Blocks[grownSlot].Capacity == 6);

	// Repeated capacity edits keep reusing the one runtime row.
	for (int edit = 0; edit < 32; edit++) {
		Settings(store, emitter).MaxParticles = edit % 2 == 0 ? 2 : 3;
		REQUIRE(engine::effects::EmitParticles(store, emitter, 3));
		Frame(store, 0.0f);
		REQUIRE(store.Get<EmitterSlot>(emitter)->Index != NO_SLOT);
	}
	CHECK(store.Resource<ParticleSystem>()->Blocks.size() == 1);
}

TEST_CASE("resident force modules accelerate and cap a particle", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);

	Settings(store, emitter).Rate = 60.0f;
	Settings(store, emitter).Lifetime = NumberRange{10.0f, 10.0f};
	Settings(store, emitter).Speed = NumberRange{0.0f, 0.0f};
	Settings(store, emitter).Shape = ParticleShape::Sphere;
	Settings(store, emitter).RadialAcceleration = 20.0f;
	Settings(store, emitter).TangentialAcceleration = 10.0f;
	Settings(store, emitter).NoiseStrength = 5.0f;
	Settings(store, emitter).NoiseFrequency = 0.75f;
	Settings(store, emitter).NoiseScrollSpeed = 2.0f;
	Settings(store, emitter).MaxSpeed = 1.0f;

	Frame(store, 0.1f);
	Frame(store, 0.1f);

	const auto *system = store.Resource<ParticleSystem>();
	REQUIRE(system->Statistics.Live > 0);
	const float speed = system->States[0].Velocity.Magnitude();
	CHECK(speed > 0.9f);
	CHECK(speed <= 1.001f);
}

TEST_CASE("noise stays where it is in the world when the origin moves", "[effects][world-origin]") {
	Store still("effects_test"), moved("effects_test");
	for (Store *store : {&still, &moved}) {
		auto &settings = Settings(*store, MakeEmitter(*store));
		settings.Rate = 60.0f;
		settings.Lifetime = NumberRange{10.0f, 10.0f};
		settings.NoiseStrength = 40.0f;
		settings.NoiseFrequency = 0.37f;
		settings.NoiseScrollSpeed = 2.0f;
	}
	float apart = 0.0f;
	for (int tick = 0; tick < 60; tick++) {
		if (tick == 20) REQUIRE(engine::world::ShiftWorldOrigin(moved, {1, 0, 0}));
		if (tick == 40) REQUIRE(engine::world::ShiftWorldOrigin(moved, {0, -1, 1}));
		Frame(still, 1.0f / 60.0f);
		Frame(moved, 1.0f / 60.0f);
		const auto *here = still.Resource<ParticleSystem>();
		const auto *there = moved.Resource<ParticleSystem>();
		REQUIRE(here->Statistics.Live == there->Statistics.Live);
		for (size_t at = 0; at < here->Statistics.Live; at++) {
			const engine::world::WorldPoint place =
				engine::world::WorldPointOf(moved, there->States[at].Position);
			const Vector3 other{
				static_cast<float>(place.X), static_cast<float>(place.Y), static_cast<float>(place.Z)
			};
			apart = std::max(apart, (other - here->States[at].Position).Magnitude());
		}
	}
	CHECK(still.Resource<ParticleSystem>()->Statistics.Live > 40);
	CHECK(apart < 0.01f);
}

TEST_CASE("particle force controls survive component serialisation", "[effects]") {
	engine::effects::RegisterEffectComponents();

	ParticleEmitter emitter;
	emitter.RateOverDistance = 7.0f;
	emitter.MaxParticles = 321;
	emitter.MaxSpeed = 12.0f;
	emitter.NoiseStrength = 3.0f;
	emitter.NoiseFrequency = 0.25f;
	emitter.NoiseScrollSpeed = -2.0f;
	emitter.RadialAcceleration = 4.0f;
	emitter.TangentialAcceleration = -5.0f;
	emitter.Flipbook = FlipbookLayout::Grid16x16;
	emitter.FlipbookFrames = 256;

	const auto component = engine::ecs::Components::Find(engine::core::Name("effects.ParticleEmitter"));
	const engine::ecs::TypeDescriptor &type = engine::ecs::Components::Describe(component);
	engine::core::ByteWriter writer;
	type.Write(writer, &emitter, 1);

	ParticleEmitter restored;
	engine::core::ByteReader reader(writer.Bytes());
	type.Read(reader, &restored, 1);

	CHECK(restored.RateOverDistance == 7.0f);
	CHECK(restored.MaxParticles == 321);
	CHECK(restored.MaxSpeed == 12.0f);
	CHECK(restored.NoiseStrength == 3.0f);
	CHECK(restored.NoiseFrequency == 0.25f);
	CHECK(restored.NoiseScrollSpeed == -2.0f);
	CHECK(restored.RadialAcceleration == 4.0f);
	CHECK(restored.TangentialAcceleration == -5.0f);
	CHECK(restored.Flipbook == FlipbookLayout::Grid16x16);
	CHECK(restored.FlipbookFrames == 256);
}

TEST_CASE("an emitter's curves hold no more keypoints than were sent", "[effects][hostile]") {
	engine::effects::RegisterEffectComponents();
	const auto &type = engine::ecs::Components::Describe(
		engine::ecs::Components::Find(engine::core::Name("effects.ParticleEmitter"))
	);
	// Four curves lead a row: three of numbers, then the colours.
	for (const int huge : {0, 3}) {
		INFO("curve " << huge);
		engine::core::ByteWriter bytes;
		for (int curve = 0; curve <= huge; ++curve)
			bytes.WriteUInt32(curve == huge ? 0xFFFFFFFFu : 0u);
		ParticleEmitter emitter;
		engine::core::ByteReader reader(bytes.Bytes());
		type.Read(reader, &emitter, 1);
		CHECK(reader.Failed());
	}

	// More than fit are dropped, and what follows them is still read in its place.
	ParticleEmitter plain;
	plain.Size = {};
	plain.Transparency = {};
	plain.Squash = {};
	plain.Colour = {};
	plain.MaxParticles = 321;
	plain.FlipbookFrames = 77;
	engine::core::ByteWriter tail, bytes;
	type.Write(tail, &plain, 1);
	constexpr size_t EMPTY_CURVES = 4 * sizeof(uint32_t);
	constexpr uint32_t KEYPOINTS = engine::core::SEQUENCE_CAPACITY + 5;
	for (const int numbers : {3, 3, 3, 4}) {
		bytes.WriteUInt32(KEYPOINTS);
		for (uint32_t key = 0; key < KEYPOINTS; ++key) {
			bytes.WriteFloat(static_cast<float>(key) / KEYPOINTS);
			for (int number = 1; number < numbers; ++number)
				bytes.WriteFloat(0.5f);
		}
	}
	const auto rest = tail.Bytes().subspan(EMPTY_CURVES);
	bytes.WriteRaw(rest.data(), rest.size());
	ParticleEmitter restored;
	engine::core::ByteReader reader(bytes.Bytes());
	type.Read(reader, &restored, 1);
	CHECK_FALSE(reader.Failed());
	CHECK(reader.Remaining() == 0);
	CHECK(restored.Size.Count == engine::core::SEQUENCE_CAPACITY);
	CHECK(restored.Colour.Count == engine::core::SEQUENCE_CAPACITY);
	CHECK(restored.MaxParticles == 321);
	CHECK(restored.FlipbookFrames == 77);
}

TEST_CASE("an emitter's numbers arrive as a script could set them", "[effects][hostile]") {
	using Row = ParticleEmitter;
	using engine::effects::testing::ThroughBytes;
	constexpr std::string_view COMPONENT = "effects.ParticleEmitter";
	engine::effects::testing::CheckHeldToSetters<Row>(
		"ParticleEmitter",
		COMPONENT,
		{{&Row::Rate, "Rate"},
		 {&Row::RateOverDistance, "RateOverDistance"},
		 {&Row::Drag, "Drag"},
		 {&Row::MaxSpeed, "MaxSpeed"},
		 {&Row::NoiseStrength, "NoiseStrength"},
		 {&Row::NoiseFrequency, "NoiseFrequency"},
		 {&Row::VelocityInheritance, "VelocityInheritance"},
		 {&Row::LightEmission, "LightEmission"},
		 {&Row::LightInfluence, "LightInfluence"},
		 {&Row::Brightness, "Brightness"},
		 {&Row::ShapePartial, "ShapePartial"},
		 {&Row::DepthFade, "DepthFade"},
		 {&Row::HaloSize, "HaloSize"},
		 {&Row::HaloStrength, "HaloStrength"},
		 {&Row::TimeScale, "TimeScale"}},
		{{&Row::MaxParticles, "MaxParticles"}}
	);

	// These have no range of their own, and must be numbers all the same.
	constexpr float INFINITE = std::numeric_limits<float>::infinity();
	for (const float value : {std::numeric_limits<float>::quiet_NaN(), INFINITE, -INFINITE}) {
		INFO(value);
		Row hostile;
		for (NumberRange *range :
			 {&hostile.Lifetime,
			  &hostile.Speed,
			  &hostile.Rotation,
			  &hostile.RotationSpeed,
			  &hostile.FlipbookFramerate})
			*range = {value, value};
		hostile.Size = NumberSequence(value);
		hostile.Colour = ColorSequence(Color3{value, value, value});
		hostile.Acceleration = {value, value, value};
		hostile.SpreadAngle = {value, value};
		hostile.NoiseScrollSpeed = hostile.RadialAcceleration = value;
		hostile.TangentialAcceleration = hostile.ZOffset = value;
		const Row back = ThroughBytes(COMPONENT, hostile);
		CHECK(back.Lifetime == Row{}.Lifetime);
		CHECK(back.Speed == Row{}.Speed);
		CHECK(back.Rotation == Row{}.Rotation);
		CHECK(back.RotationSpeed == Row{}.RotationSpeed);
		CHECK(back.FlipbookFramerate == Row{}.FlipbookFramerate);
		CHECK(back.Acceleration == Row{}.Acceleration);
		CHECK(back.SpreadAngle == Row{}.SpreadAngle);
		CHECK(back.NoiseScrollSpeed == Row{}.NoiseScrollSpeed);
		CHECK(back.RadialAcceleration == Row{}.RadialAcceleration);
		CHECK(back.TangentialAcceleration == Row{}.TangentialAcceleration);
		CHECK(back.ZOffset == Row{}.ZOffset);
		CHECK(std::isfinite(back.Size.Evaluate(0.5f)));
		CHECK(std::isfinite(back.Colour.Evaluate(0.5f).G));
	}

	// An ordinal past the last of its enum is the default, not a value no case handles.
	Row unnamed;
	unnamed.EmissionDirection = static_cast<engine::scene::NormalId>(6);
	unnamed.Orientation = static_cast<engine::effects::ParticleOrientation>(4);
	unnamed.Shape = static_cast<ParticleShape>(4);
	unnamed.ShapeStyle = static_cast<engine::effects::ParticleShapeStyle>(2);
	unnamed.ShapeDirection = static_cast<engine::effects::ParticleShapeDirection>(3);
	unnamed.Flipbook = static_cast<FlipbookLayout>(255);
	unnamed.FlipbookPlayback = static_cast<FlipbookMode>(4);
	unnamed.FlipbookFrames = 65535;
	const Row named = ThroughBytes(COMPONENT, unnamed);
	CHECK(named.EmissionDirection == Row{}.EmissionDirection);
	CHECK(named.Orientation == Row{}.Orientation);
	CHECK(named.Shape == Row{}.Shape);
	CHECK(named.ShapeStyle == Row{}.ShapeStyle);
	CHECK(named.ShapeDirection == Row{}.ShapeDirection);
	CHECK(named.Flipbook == Row{}.Flipbook);
	CHECK(named.FlipbookPlayback == Row{}.FlipbookPlayback);
	CHECK(named.FlipbookFrames == 4096);
}

TEST_CASE(
	"an emitter without a fade or a halo is saved as it was before there were any", "[effects][emitter]"
) {
	engine::effects::RegisterEffectClasses();
	const auto &type =
		engine::ecs::Components::Describe(engine::ecs::Components::Of<engine::effects::ParticleEmitter>());
	std::array<ParticleEmitter, 4> rows;
	rows[0].SoftParticles = true;
	rows[1].DepthFade = 1.5f;
	rows[3].HaloSize = 8.0f;
	rows[3].HaloStrength = 0.5f;
	rows[2].Rate = 7.0f;
	const auto written = [&](std::span<const ParticleEmitter> some) {
		engine::core::ByteWriter bytes;
		type.Write(bytes, some.data(), some.size());
		return std::vector<std::byte>(bytes.Bytes().begin(), bytes.Bytes().end());
	};
	// A row used to end in one byte, whether its particles are soft.
	const auto soft = written({&rows[0], 1}), plain = written({&rows[2], 1}), fading = written({&rows[1], 1});
	CHECK(soft.back() == std::byte{1});
	CHECK(plain.back() == std::byte{0});
	CHECK(soft.size() == plain.size());
	CHECK(fading.size() == plain.size() + sizeof(float));
	CHECK(written({&rows[3], 1}).size() == plain.size() + 2 * sizeof(float));

	const auto all = written(rows);
	std::array<ParticleEmitter, 4> back;
	back[0].DepthFade = back[0].HaloSize = 9.0f;
	engine::core::ByteReader reader(all);
	type.Read(reader, back.data(), back.size());
	CHECK_FALSE(reader.Failed());
	CHECK(reader.Remaining() == 0);
	for (size_t row = 0; row < rows.size(); ++row) {
		CHECK(back[row].DepthFade == rows[row].DepthFade);
		CHECK(back[row].HaloSize == rows[row].HaloSize);
		CHECK(back[row].HaloStrength == rows[row].HaloStrength);
		CHECK(back[row].SoftParticles == rows[row].SoftParticles);
		CHECK(back[row].Rate == rows[row].Rate);
	}
}

TEST_CASE("an emitter of huge numbers fills its block and no more", "[effects][hostile]") {
	// Finite, so a script may set them, and past what any integer holds.
	constexpr float HUGE_NUMBER = std::numeric_limits<float>::max();
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	ParticleEmitter &settings = Settings(store, emitter);
	settings.Rate = 500.0f;
	settings.Lifetime = NumberRange{HUGE_NUMBER, HUGE_NUMBER};
	settings.RotationSpeed = NumberRange{HUGE_NUMBER, HUGE_NUMBER};
	settings.Rotation = NumberRange{-HUGE_NUMBER, HUGE_NUMBER};
	settings.FlipbookFramerate = NumberRange{HUGE_NUMBER, HUGE_NUMBER};
	settings.Flipbook = FlipbookLayout::Grid4x4;
	settings.Size = NumberSequence(-HUGE_NUMBER, HUGE_NUMBER);
	settings.Squash = NumberSequence(HUGE_NUMBER, -HUGE_NUMBER);
	settings.Transparency = NumberSequence(-HUGE_NUMBER, HUGE_NUMBER);
	for (int frame = 0; frame < 4; ++frame)
		(void)Frame(store, 0.1f);

	const auto *system = store.Resource<ParticleSystem>();
	const uint32_t slot = store.Get<EmitterSlot>(emitter)->Index;
	REQUIRE(slot != NO_SLOT);
	CHECK(system->Blocks[slot].Capacity == system->BlockCeiling);
	// The first comes at once, and then fifty a frame.
	CHECK(system->RuntimeStates[slot].Live == 1 + 4 * 50);
	for (uint32_t sample = 0; sample + 1 < CURVE_SAMPLES; ++sample) {
		INFO(sample);
		const ParticleCurves &curves = system->Blocks[slot].Curves;
		CHECK(std::isfinite(curves.Size[sample + 1] - curves.Size[sample]));
		CHECK(std::isfinite(curves.Squash[sample + 1] - curves.Squash[sample]));
		CHECK(std::isfinite(curves.Alpha[sample + 1] - curves.Alpha[sample]));
	}
}

TEST_CASE("a spawn point lands inside the parent's own volume", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);

	Settings(store, emitter).Rate = 500.0f;
	Settings(store, emitter).Lifetime = NumberRange{10.0f, 10.0f};
	Settings(store, emitter).Speed = NumberRange{0.0f, 0.0f};
	Settings(store, emitter).Shape = ParticleShape::Sphere;

	Frame(store, 0.2f);

	// **The parent's `Bounds` is the volume**, which is Roblox's arrangement:
	// resizing a part resizes its effect without touching the emitter. The part
	// is two metres on a side, so a sphere inscribed in it has a radius of one.
	const auto *system = store.Resource<ParticleSystem>();
	REQUIRE(system->Statistics.Live > 10);
	for (uint32_t index = 0; index < system->Statistics.Live; index++) {
		REQUIRE(system->Instances[index].Position.Magnitude() <= 1.001f);
	}
}

TEST_CASE("a flipbook runs over the particle's own life under OneShot", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);

	Settings(store, emitter).Rate = 60.0f;
	Settings(store, emitter).Lifetime = NumberRange{1.0f, 1.0f};
	Settings(store, emitter).Speed = NumberRange{0.0f, 0.0f};
	Settings(store, emitter).Flipbook = FlipbookLayout::Grid4x4;

	Frame(store, 1.0f / 60.0f);
	const auto *system = store.Resource<ParticleSystem>();

	const auto cellOf = [](uint32_t packed) { return packed >> 16; };
	REQUIRE(cellOf(system->Instances[0].RotationAndCell) == 0);

	// Half a second into a one-second life is halfway through the sheet.
	for (int step = 0; step < 30; step++) {
		Frame(store, 1.0f / 60.0f);
	}

	// The oldest particle is at the front of the block, because retirement is a
	// swap and nothing has retired yet.
	const uint32_t cells = FlipbookCells(FlipbookLayout::Grid4x4);
	const uint32_t cell = cellOf(system->Instances[0].RotationAndCell);
	REQUIRE(cell > 0);
	REQUIRE(cell < cells);
}

TEST_CASE("a flipbook can start every particle at a deterministic random phase", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);

	Settings(store, emitter).Rate = 120.0f;
	Settings(store, emitter).Lifetime = NumberRange{5.0f, 5.0f};
	Settings(store, emitter).Speed = NumberRange{0.0f, 0.0f};
	Settings(store, emitter).Flipbook = FlipbookLayout::Grid4x4;
	Settings(store, emitter).FlipbookFrames = 16;
	Settings(store, emitter).FlipbookStartRandom = true;

	// The first-step cells are the test. A later animation can hide a failed
	// start phase because ordinary playback has already moved every particle.
	Frame(store, 0.1f);
	const auto *system = store.Resource<ParticleSystem>();
	REQUIRE(system->Statistics.Live > 8);

	std::set<uint32_t> cells;
	for (uint32_t index = 0; index < system->Statistics.Live; index++) {
		cells.insert(system->Instances[index].RotationAndCell >> 16);
	}
	CHECK(cells.size() > 1);
	const uint32_t initial = system->Instances[0].RotationAndCell >> 16;

	// A randomized start is a phase, not the Random playback mode: each Loop
	// particle still advances after birth.
	Settings(store, emitter).FlipbookPlayback = FlipbookMode::Loop;
	Settings(store, emitter).FlipbookFramerate = NumberRange{4.0f, 4.0f};
	Frame(store, 0.25f);

	const uint32_t advanced = system->Instances[0].RotationAndCell >> 16;
	CHECK(advanced == (initial + 1) % 16);
}

// --- the roadmap's number ----------------------------------------------------

TEST_CASE("the pool holds the scale the roadmap asks for", "[effects]") {
	// **Ten thousand emitters rather than the roadmap's hundred thousand**, and
	// the difference is what a *test* is for against what a *benchmark* is for.
	// This asserts the arithmetic holds at a scale where every block is checked
	// individually - a hundred thousand emitters at five particles each is a
	// three-second test that pins the same properties.
	// `engine.effects.bench.particles` is where the full count is measured.
	engine::parallel::Jobs::Start(0);

	Store store("effects_test");
	engine::effects::RegisterEffectClasses();

	constexpr uint32_t EMITTERS = 10000;
	constexpr uint32_t PER_EMITTER = 5;
	engine::effects::InstallParticles(store, EMITTERS * (PER_EMITTER + 1));

	engine::scene::PartDesc desc;
	desc.Simulated = false;

	for (uint32_t index = 0; index < EMITTERS; index++) {
		desc.Frame = CFrame{Vector3{static_cast<float>(index % 100), 0.0f, static_cast<float>(index / 100)}};
		const Entity part = engine::scene::MakePart(store, desc);

		const Entity emitter =
			store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("ParticleEmitter")));
		store.SetParent(emitter, part);

		// Five particles each: a rate and a lifetime whose product is five.
		auto *settings = store.GetMutable<ParticleEmitter>(emitter);
		settings->Rate = 5.0f;
		settings->Lifetime = NumberRange{1.0f, 1.0f};
		settings->Speed = NumberRange{1.0f, 1.0f};
	}

	// Run long enough for every emitter to reach its steady state.
	for (int step = 0; step < 90; step++) {
		Frame(store, 1.0f / 60.0f);
	}

	const auto &statistics = store.Resource<ParticleSystem>()->Statistics;
	REQUIRE(statistics.Blocks == EMITTERS);
	REQUIRE(statistics.EmittersRefused == 0);

	// Five per emitter in the steady state, give or take the fractional
	// accumulator's rounding on any given frame.
	REQUIRE(statistics.Live >= EMITTERS * 4);
	REQUIRE(statistics.Live <= EMITTERS * (PER_EMITTER + 1));

	// **Every block's live prefix stays inside its own range**, which is the
	// invariant the whole parallel step rests on: a block that wrote past its
	// capacity would be writing another emitter's particles, and the symptom is
	// an effect that flickers between two shapes rather than a crash.
	const auto *system = store.Resource<ParticleSystem>();
	for (size_t index = 0; index < system->Blocks.size(); index++) {
		const auto &block = system->Blocks[index];
		REQUIRE(system->RuntimeStates[index].Live <= block.Capacity);
		REQUIRE(block.First + block.Capacity <= system->Capacity);
	}

	engine::parallel::Jobs::Stop();
}

// --- what a flipbook takes from its texture, added at v0.10 -------------------

TEST_CASE("an existing emitter adopts texture facts when content arrives", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	const engine::core::Name texture("effects/late.atex");

	Settings(store, emitter).Texture = texture;
	Settings(store, emitter).Flipbook = FlipbookLayout::Grid8x8;
	Frame(store, 0.0f);

	const uint32_t slot = store.Get<EmitterSlot>(emitter)->Index;
	REQUIRE(slot != NO_SLOT);
	const auto *system = store.Resource<ParticleSystem>();
	REQUIRE(system->Blocks[slot].Frames == 64);
	REQUIRE(system->Blocks[slot].FlipbookRate == 12.0f);

	// The emitter row stays untouched. The catalogue revision alone must
	// invalidate playback values cached before the content pump knew the file.
	store.ClearChanges();
	REQUIRE(
		engine::scene::RecordTexture(
			store,
			texture,
			engine::scene::FlipbookFacts{
				.Side = 8, .Frames = 24, .FrameRate = 30.0f, .FrameDurations = {}, .CumulativeEnds = {}
			}
		)
	);
	engine::effects::RefreshEmitters(store);

	CHECK(system->Blocks[slot].Frames == 24);
	CHECK(system->Blocks[slot].FlipbookRate == 30.0f);
}

namespace {
	// The highest flipbook cell the oldest particle shows over a one-second life
	// on an 8x8 grid, given the emitter's own frame count and an optional texture.
	uint32_t HighestCellOverALife(uint32_t emitterFrames, uint16_t textureFrames) {
		Store store("effects_test");
		const Entity emitter = MakeEmitter(store);
		if (textureFrames > 0) {
			const engine::core::Name texture("demoassets/Particles/image/fox_backflip.atex");
			REQUIRE(
				engine::scene::RecordTexture(
					store,
					texture,
					engine::scene::FlipbookFacts{
						.Side = 8,
						.Frames = textureFrames,
						.FrameRate = 24.0f,
						.FrameDurations = {},
						.CumulativeEnds = {}
					}
				)
			);
			Settings(store, emitter).Texture = texture;
		}
		Settings(store, emitter).Rate = 60.0f;
		Settings(store, emitter).Lifetime = NumberRange{1.0f, 1.0f};
		Settings(store, emitter).Speed = NumberRange{0.0f, 0.0f};
		Settings(store, emitter).Flipbook = FlipbookLayout::Grid8x8;
		Settings(store, emitter).FlipbookFrames = emitterFrames;

		const auto *system = store.Resource<ParticleSystem>();
		Frame(store, 1.0f / 60.0f);
		REQUIRE((system->Instances[0].RotationAndCell >> 16) == 0);

		// The oldest particle is at the front of the block, because retirement is a
		// swap and nothing has retired yet. Walk it to the end of its life.
		uint32_t highest = 0;
		for (int step = 0; step < 59; step++) {
			Frame(store, 1.0f / 60.0f);
			highest = std::max(highest, system->Instances[0].RotationAndCell >> 16);
		}
		return highest;
	}
}

TEST_CASE("a flipbook plays only the cells its emitter or texture says hold a frame", "[effects]") {
	// **Twenty-four of the grid's sixty-four cells.** A sheet that does not fill
	// its power-of-two grid would otherwise spend the difference drawing blank
	// quads: an effect that flashes on and vanishes rather than one that plays.
	CHECK(HighestCellOverALife(24, 0) == 23);

	// An emitter that says nothing adopts the count its baked texture states. A
	// wrong number written beside it looks fine and holds a halfway pose.
	CHECK(HighestCellOverALife(0, 24) == 23);

	// An author overriding the number means it: the texture is the default, not
	// the authority.
	CHECK(HighestCellOverALife(8, 48) == 7);
}

TEST_CASE("a looping flipbook runs at the rate its texture was drawn at", "[effects]") {
	// **Where an imported frame rate actually matters.** `OneShot` paces itself
	// off the particle's lifetime and ignores every rate - that is Roblox's
	// arrangement and it is unchanged - so a source's authored fps is for
	// `Loop` and `PingPong`, which is what this walks.
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);

	const engine::core::Name texture("effects/slow.atex");
	REQUIRE(
		engine::scene::RecordTexture(
			store,
			texture,
			engine::scene::FlipbookFacts{
				.Side = 4, .Frames = 16, .FrameRate = 4.0f, .FrameDurations = {}, .CumulativeEnds = {}
			}
		)
	);

	Settings(store, emitter).Texture = texture;
	Settings(store, emitter).Rate = 60.0f;
	Settings(store, emitter).Lifetime = NumberRange{1.0f, 1.0f};
	Settings(store, emitter).Speed = NumberRange{0.0f, 0.0f};
	Settings(store, emitter).Flipbook = FlipbookLayout::Grid4x4;
	Settings(store, emitter).FlipbookPlayback = FlipbookMode::Loop;

	const auto cellOf = [](uint32_t packed) { return packed >> 16; };
	const auto *system = store.Resource<ParticleSystem>();

	Frame(store, 1.0f / 60.0f);

	// The oldest particle is born on the first frame, so after twenty-nine more
	// it has aged 29/60 of a second. At four cells a second that is 1.93, which
	// floors to cell 1.
	uint32_t highest = 0;
	for (int step = 0; step < 29; step++) {
		Frame(store, 1.0f / 60.0f);
		highest = std::max(highest, cellOf(system->Instances[0].RotationAndCell));
	}
	// The twelve-a-second fallback would put the same age at cell 5.
	CHECK(highest == 1);
}

TEST_CASE("a 16 by 16 particle atlas reaches frame 65 without wrapping at 64", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	const engine::core::Name texture("effects/large.atex");
	REQUIRE(
		engine::scene::RecordTexture(
			store,
			texture,
			engine::scene::FlipbookFacts{
				.Side = 16, .Frames = 65, .FrameRate = 64.0f, .FrameDurations = {}, .CumulativeEnds = {}
			}
		)
	);
	auto &settings = Settings(store, emitter);
	settings.Texture = texture;
	settings.Rate = 64.0f;
	settings.Lifetime = NumberRange{2.0f, 2.0f};
	settings.Speed = NumberRange{0.0f, 0.0f};
	settings.Flipbook = FlipbookLayout::Grid16x16;
	settings.FlipbookPlayback = FlipbookMode::Loop;
	Frame(store, 1.0f / 64.0f);
	const auto *system = store.Resource<ParticleSystem>();
	REQUIRE(system->Blocks[store.Get<EmitterSlot>(emitter)->Index].Frames == 65);
	for (int tick = 0; tick < 64; tick++)
		Frame(store, 1.0f / 64.0f);
	CHECK((system->Instances[0].RotationAndCell >> 16) == 64);
	Frame(store, 1.0f / 64.0f);
	CHECK((system->Instances[0].RotationAndCell >> 16) == 0);
}

TEST_CASE("a looping particle follows unequal texture frame durations", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	const engine::core::Name texture("effects/variable.atex");
	REQUIRE(
		engine::scene::RecordTexture(
			store,
			texture,
			engine::scene::FlipbookFacts{
				.Side = 2, .Frames = 3, .FrameDurations = {0.04f, 0.10f, 0.06f}, .CumulativeEnds = {}
			}
		)
	);
	auto &settings = Settings(store, emitter);
	settings.Texture = texture;
	settings.Rate = 100.0f;
	settings.Lifetime = NumberRange{1.0f, 1.0f};
	settings.Speed = NumberRange{0.0f, 0.0f};
	settings.Flipbook = FlipbookLayout::Grid2x2;
	settings.FlipbookPlayback = FlipbookMode::Loop;
	Frame(store, 0.01f);
	const auto *system = store.Resource<ParticleSystem>();
	const auto cell = [&] { return system->Instances[0].RotationAndCell >> 16; };
	for (int tick = 0; tick < 3; tick++)
		Frame(store, 0.01f);
	CHECK(cell() == 0);
	for (int tick = 0; tick < 2; tick++)
		Frame(store, 0.01f);
	CHECK(cell() == 1);
	for (int tick = 0; tick < 10; tick++)
		Frame(store, 0.01f);
	CHECK(cell() == 2);
	for (int tick = 0; tick < 6; tick++)
		Frame(store, 0.01f);
	CHECK(cell() == 0);
}

TEST_CASE("unequal particle timing preserves playback modes and an explicit rate", "[effects]") {
	const auto checkPlayback = [](FlipbookMode mode,
								  float rate,
								  std::initializer_list<std::pair<int, uint32_t>> checkpoints) {
		Store store("effects_test");
		const Entity emitter = MakeEmitter(store);
		const engine::core::Name texture("effects/variable-modes.atex");
		REQUIRE(
			engine::scene::RecordTexture(
				store,
				texture,
				engine::scene::FlipbookFacts{
					.Side = 2, .Frames = 3, .FrameDurations = {0.04f, 0.10f, 0.06f}, .CumulativeEnds = {}
				}
			)
		);
		auto &settings = Settings(store, emitter);
		settings.Texture = texture;
		settings.Rate = 100.0f;
		settings.Lifetime = NumberRange{1.0f, 1.0f};
		settings.Speed = NumberRange{0.0f, 0.0f};
		settings.Flipbook = FlipbookLayout::Grid2x2;
		settings.FlipbookPlayback = mode;
		settings.FlipbookFramerate = NumberRange{rate, rate};
		Frame(store, 0.01f);
		const auto *system = store.Resource<ParticleSystem>();
		REQUIRE(system != nullptr);
		int tick = 0;
		for (const auto &[at, expected] : checkpoints) {
			while (tick < at) {
				Frame(store, 0.01f);
				tick++;
			}
			CAPTURE(
				mode, rate, at, system->Blocks[store.Get<EmitterSlot>(emitter)->Index].FlipbookTimelineScale
			);
			CHECK((system->Instances[0].RotationAndCell >> 16) == expected);
		}
	};

	checkPlayback(FlipbookMode::PingPong, 0.0f, {{5, 1}, {15, 2}, {21, 1}, {31, 0}});
	checkPlayback(FlipbookMode::OneShot, 0.0f, {{25, 1}, {75, 2}});
	checkPlayback(FlipbookMode::Loop, 30.0f, {{3, 1}, {8, 2}, {11, 0}});
}

TEST_CASE("no flipbook mode shows a cell past the last frame", "[effects]") {
	// Both sheets leave cells of their grid clear, and those cells draw nothing. A
	// texture that arrives late finds particles born when the whole grid counted.
	const auto check = [](FlipbookMode mode, uint16_t frames, bool late, bool randomStart) {
		CAPTURE(mode, frames, late, randomStart);
		Store store("effects_test");
		const Entity emitter = MakeEmitter(store);
		const engine::core::Name texture("effects/partial.atex");
		const engine::scene::FlipbookFacts facts{
			.Side = 8, .Frames = frames, .FrameRate = 24.0f, .FrameDurations = {}, .CumulativeEnds = {}
		};
		auto &settings = Settings(store, emitter);
		settings.Texture = texture;
		settings.Rate = 60.0f;
		settings.Lifetime = NumberRange{8.0f, 8.0f};
		settings.Speed = NumberRange{0.0f, 0.0f};
		settings.Flipbook = FlipbookLayout::Grid8x8;
		settings.FlipbookPlayback = mode;
		settings.FlipbookStartRandom = randomStart;

		if (!late) REQUIRE(engine::scene::RecordTexture(store, texture, facts));
		for (int step = 0; step < 60; step++)
			Frame(store, 1.0f / 60.0f);
		if (late) REQUIRE(engine::scene::RecordTexture(store, texture, facts));

		const auto *system = store.Resource<ParticleSystem>();
		std::set<uint32_t> seen;
		for (int step = 0; step < 360; step++) {
			Frame(store, 1.0f / 60.0f);
			for (uint32_t index = 0; index < system->Statistics.Live; index++)
				seen.insert(system->Instances[index].RotationAndCell >> 16);
		}
		CHECK(*seen.rbegin() < frames);
		CHECK(seen.size() > frames / 2u);
	};
	for (const FlipbookMode mode :
		 {FlipbookMode::OneShot, FlipbookMode::Loop, FlipbookMode::PingPong, FlipbookMode::Random})
		for (const uint16_t frames : {uint16_t(48), uint16_t(59)})
			for (const bool late : {false, true})
				for (const bool randomStart : {false, true})
					check(mode, frames, late, randomStart);
}

TEST_CASE("a random start on the way back of an unevenly timed ping-pong shows its own frame", "[effects]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	const engine::core::Name texture("effects/uneven-return.atex");
	REQUIRE(
		engine::scene::RecordTexture(
			store,
			texture,
			engine::scene::FlipbookFacts{
				.Side = 4,
				.Frames = 6,
				.FrameDurations = {0.4f, 1.0f, 0.6f, 0.8f, 0.5f, 0.7f},
				.CumulativeEnds = {}
			}
		)
	);
	auto &settings = Settings(store, emitter);
	settings.Texture = texture;
	settings.Rate = 1000.0f;
	settings.Lifetime = NumberRange{5.0f, 5.0f};
	settings.Speed = NumberRange{0.0f, 0.0f};
	settings.Flipbook = FlipbookLayout::Grid4x4;
	settings.FlipbookPlayback = FlipbookMode::PingPong;
	settings.FlipbookStartRandom = true;
	Frame(store, 0.1f);

	// Phases 0 to 5 are the way out and 6 to 9 are frames 4 to 1 on the way back.
	const auto *system = store.Resource<ParticleSystem>();
	std::set<uint32_t> phases;
	for (uint32_t index = 0; index < system->Statistics.Live; index++) {
		const uint32_t phase = system->States[index].Rotation >> 16;
		phases.insert(phase);
		CAPTURE(phase);
		CHECK((system->Instances[index].RotationAndCell >> 16) == (phase < 6 ? phase : 10 - phase));
	}
	CHECK(phases.size() == 10);
}

// --- cleanup ------------------------------------------------------------------

TEST_CASE("a destroyed emitter gives its block row back", "[effects]") {
	Store store("effects_test");

	// One emitter, so the pool and the classes exist, and it is the row every
	// later emitter should be handed.
	const Entity first = MakeEmitter(store, 4096);
	Settings(store, first).Rate = 10.0f;
	Settings(store, first).Lifetime = NumberRange{1.0f, 1.0f};
	Frame(store, 1.0f / 60.0f);

	const auto *system = store.Resource<engine::effects::ParticleSystem>();
	REQUIRE(system != nullptr);
	REQUIRE(system->Blocks.size() == 1);

	const Entity part = store.ParentOf(first);
	REQUIRE(part != engine::ecs::NULL_ENTITY);

	// **Twenty rounds of create-and-destroy, which is what a game does.** An
	// explosion, a muzzle flash and a footstep are each an emitter that exists
	// for a moment and goes; a scene that builds its emitters once and keeps
	// them - which is every scene in `examples/` - never reaches this at all,
	// and that is why it went unseen.
	for (int round = 0; round < 20; round++) {
		const Entity emitter =
			store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("ParticleEmitter")));
		store.SetParent(emitter, part);
		Settings(store, emitter).Rate = 10.0f;
		Settings(store, emitter).Lifetime = NumberRange{1.0f, 1.0f};

		// Claimed on this frame.
		Frame(store, 1.0f / 60.0f);

		store.Destroy(emitter);

		// **Two frames to recycle, and that is the design rather than a
		// shortfall.** The reclaim sweep runs after the claim walk inside one
		// `RefreshEmitters`, so a row freed on this frame is offered on the
		// next - which is what stops a row being reused underneath the walk
		// that freed it.
		Frame(store, 1.0f / 60.0f);
		Frame(store, 1.0f / 60.0f);
	}

	// **Two, not twenty-one.** One row for the emitter that never went away and
	// one that the twenty short-lived ones passed between them. Before the free
	// list this was twenty-one, and `MAX_EMITTER_SLOTS` was therefore a cap on
	// emitters ever made rather than on emitters emitting at once.
	CHECK(system->Blocks.size() == 2);
	CHECK(system->FrameParents.size() == system->Blocks.size());
	CHECK(system->FrameCuts.size() == system->Blocks.size());
	CHECK(system->SpawnStates.size() == system->Blocks.size());
	CHECK(system->RuntimeStates.size() == system->Blocks.size());

	// And the surviving emitter still has its own row and is still emitting.
	CHECK(system->Statistics.Blocks == 1);
	CHECK(store.Get<engine::effects::EmitterSlot>(first)->Index != engine::effects::NO_SLOT);
}

// --- the device-stepped pool -------------------------------------------------
//
// The unit boundary can pin what crosses to the GPU without pretending to
// execute a shader. The visual suite covers emission and integration together.
TEST_CASE("a device-stepped pool sends emitter state instead of particle births", "[effects][device]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	store.ResourceMutable<engine::effects::ParticleSystem>()->DeviceStepped = true;

	Settings(store, emitter).Rate = 60.0f;
	Settings(store, emitter).Lifetime = NumberRange{1.0f, 1.0f};

	Frame(store, 1.0f / 60.0f);
	const auto stats = Frame(store, 1.0f / 60.0f);

	const auto *system = store.Resource<engine::effects::ParticleSystem>();
	CHECK(stats.Emitted == 0);

	// **And the host pool is gone.** Neither array is read on this side once the
	// device owns it, so `StepParticles` releases both - fifty-four megabytes at
	// the client's default capacity that nothing would ever look at.
	CHECK(system->States.empty());
	CHECK(system->Instances.empty());

	REQUIRE(system->RuntimeStates.size() == 1);
	CHECK(system->RuntimeStates[0].ContinuousRate == 60.0f);
	CHECK(system->RuntimeStates[0].Spawned == 0);
}

TEST_CASE("device burst requests are batched from the emitter row", "[effects][device]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	store.ResourceMutable<engine::effects::ParticleSystem>()->DeviceStepped = true;

	Settings(store, emitter).Rate = 0.0f;
	Settings(store, emitter).Lifetime = NumberRange{0.25f, 0.25f};
	Frame(store, 1.0f / 60.0f);
	CHECK(store.Get<EmitterSlot>(emitter)->Index == NO_SLOT);

	REQUIRE(engine::effects::EmitParticles(store, emitter, 7));
	REQUIRE(engine::effects::EmitParticles(store, emitter, 5));
	CHECK(store.Get<EmitterSlot>(emitter)->Requested == 12);
	CHECK(store.Resource<engine::effects::ParticleSystem>()->Blocks.empty());

	Frame(store, 1.0f / 60.0f);
	auto *batched = store.ResourceMutable<engine::effects::ParticleSystem>();
	const uint32_t slot = store.Get<EmitterSlot>(emitter)->Index;
	REQUIRE(slot != NO_SLOT);
	CHECK(store.Get<EmitterSlot>(emitter)->Requested == 0);
	CHECK(batched->RuntimeStates[slot].Requested == 12);

	// The resident counter is a total the device compares with what it already
	// consumed. A second capped batch must advance it past one block ceiling.
	const uint64_t residentRevision = batched->ResidentRevision;
	const uint32_t blockRevision = batched->Blocks[slot].Revision;
	batched->BlockCeiling = 8;
	REQUIRE(engine::effects::EmitParticles(store, emitter, 40));
	Frame(store, 1.0f / 60.0f);
	CHECK(store.Resource<engine::effects::ParticleSystem>()->RuntimeStates[slot].Requested == 20);
	CHECK(store.Resource<engine::effects::ParticleSystem>()->ResidentRevision == residentRevision + 1);
	CHECK(store.Resource<engine::effects::ParticleSystem>()->Blocks[slot].Revision == blockRevision + 1);
}

TEST_CASE("queued particle bursts saturate before a device batch", "[effects][device]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	auto *system = store.ResourceMutable<engine::effects::ParticleSystem>();
	system->DeviceStepped = true;
	system->BlockCeiling = 8;

	Settings(store, emitter).Enabled = false;
	Settings(store, emitter).Rate = 0.0f;
	REQUIRE(engine::effects::EmitParticles(store, emitter, std::numeric_limits<uint32_t>::max()));
	REQUIRE(engine::effects::EmitParticles(store, emitter, 1));
	CHECK(store.Get<EmitterSlot>(emitter)->Requested == std::numeric_limits<uint32_t>::max());

	Frame(store, 0.0f);
	CHECK(store.Resource<ParticleSystem>()->RuntimeStates[0].Requested == 8);
}

TEST_CASE("a recycled device block disagrees with what it inherited", "[effects][device]") {
	Store store("effects_test");
	const Entity first = MakeEmitter(store);
	store.ResourceMutable<engine::effects::ParticleSystem>()->DeviceStepped = true;

	Settings(store, first).Rate = 60.0f;
	Settings(store, first).Lifetime = NumberRange{4.0f, 4.0f};

	Frame(store, 1.0f / 60.0f);
	Frame(store, 1.0f / 60.0f);

	auto *system = store.ResourceMutable<engine::effects::ParticleSystem>();
	const uint32_t generation = system->Blocks[0].Generation;
	const uint32_t row = system->Blocks[0].First;

	// The emitter goes and another takes its rows. Nothing clears them: the
	// particle written above is still in the array with four seconds left.
	const Entity part = store.ParentOf(first);
	store.Destroy(first);
	Frame(store, 1.0f / 60.0f);
	Frame(store, 1.0f / 60.0f);

	const Entity second =
		store.CreateInstance(engine::ecs::Classes::Find(engine::core::Name("ParticleEmitter")));
	store.SetParent(second, part);
	Settings(store, second).Rate = 60.0f;
	Settings(store, second).Lifetime = NumberRange{4.0f, 4.0f};
	Frame(store, 1.0f / 60.0f);

	system = store.ResourceMutable<engine::effects::ParticleSystem>();
	const uint32_t slot = store.Get<engine::effects::EmitterSlot>(second)->Index;
	REQUIRE(slot != engine::effects::NO_SLOT);

	// **The same rows and a different number**, which is what the step compares.
	// Without this the new emitter would draw the old one's particles, with its
	// own curves, for the four seconds they had left - the device still holds
	// them, because nothing was cleared.
	CHECK(system->Blocks[slot].First == row);
	CHECK(system->Blocks[slot].Generation != generation);
}

TEST_CASE("a device block empties once nothing has been born for a lifetime", "[effects][device]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	store.ResourceMutable<engine::effects::ParticleSystem>()->DeviceStepped = true;

	Settings(store, emitter).Rate = 60.0f;
	Settings(store, emitter).Lifetime = NumberRange{0.25f, 0.25f};

	for (int frame = 0; frame < 30; frame++) {
		Frame(store, 1.0f / 60.0f);
	}
	REQUIRE(store.Resource<engine::effects::ParticleSystem>()->RuntimeStates[0].Live > 0);

	// Turned off. The host cannot see a particle die, so this is the only thing
	// that ever brings `Live` back down - and without it a disabled emitter
	// holds its rows and goes on drawing its capacity in quads with no extent.
	Settings(store, emitter).Enabled = false;
	for (int frame = 0; frame < 30; frame++) {
		Frame(store, 1.0f / 60.0f);
	}

	CHECK(store.Resource<engine::effects::ParticleSystem>()->RuntimeStates[0].Live == 0);
}

TEST_CASE("a zero-rate device emitter retires after its particles age out", "[effects][device]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	auto *system = store.ResourceMutable<engine::effects::ParticleSystem>();
	system->DeviceStepped = true;

	Settings(store, emitter).Rate = 60.0f;
	Settings(store, emitter).Lifetime = NumberRange{0.25f, 0.25f};
	for (int frame = 0; frame < 30; frame++) {
		Frame(store, 1.0f / 60.0f);
	}

	const uint32_t slot = store.Get<EmitterSlot>(emitter)->Index;
	REQUIRE(slot != NO_SLOT);
	REQUIRE(system->RuntimeStates[slot].Live > 0);
	CHECK_FALSE(system->RuntimeStates[slot].DeviceRetiring);

	Settings(store, emitter).Rate = 0.0f;
	Frame(store, 1.0f / 60.0f);
	CHECK(system->RuntimeStates[slot].ContinuousRate == 0.0f);
	CHECK(system->RuntimeStates[slot].DeviceRetiring);
	CHECK(system->RetiringBlocks.size() == 1);

	// Resuming before the last particle's lifetime keeps the same device block.
	Settings(store, emitter).Rate = 60.0f;
	Frame(store, 1.0f / 60.0f);
	CHECK_FALSE(system->RuntimeStates[slot].DeviceRetiring);
	CHECK(system->RetiringBlocks.empty());

	Settings(store, emitter).Rate = 0.0f;
	for (int frame = 0; frame < 30; frame++) {
		Frame(store, 1.0f / 60.0f);
	}

	CHECK(store.Get<EmitterSlot>(emitter)->Index == NO_SLOT);
	CHECK(system->RetiringBlocks.empty());
}

TEST_CASE("a disabled device burst releases its block after its lifetime", "[effects][device]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	store.ResourceMutable<engine::effects::ParticleSystem>()->DeviceStepped = true;

	Settings(store, emitter).Enabled = false;
	Settings(store, emitter).Rate = 0.0f;
	Settings(store, emitter).Lifetime = NumberRange{0.25f, 0.25f};
	REQUIRE(engine::effects::EmitParticles(store, emitter, 8));
	Frame(store, 1.0f / 60.0f);

	const auto *slot = store.Get<engine::effects::EmitterSlot>(emitter);
	REQUIRE(slot != nullptr);
	REQUIRE(slot->Index != engine::effects::NO_SLOT);
	REQUIRE(store.Resource<engine::effects::ParticleSystem>()->RetiringBlocks.size() == 1);

	for (int frame = 0; frame < 30; frame++) {
		Frame(store, 1.0f / 60.0f);
	}

	CHECK(store.Get<engine::effects::EmitterSlot>(emitter)->Index == engine::effects::NO_SLOT);
	CHECK(store.Resource<engine::effects::ParticleSystem>()->RetiringBlocks.empty());
}

TEST_CASE("a disabled device burst renews retirement after clear", "[effects][device]") {
	Store store("effects_test");
	const Entity emitter = MakeEmitter(store);
	store.ResourceMutable<ParticleSystem>()->DeviceStepped = true;

	Settings(store, emitter).Enabled = false;
	Settings(store, emitter).Rate = 0.0f;
	Settings(store, emitter).Lifetime = NumberRange{0.25f, 0.25f};
	REQUIRE(engine::effects::EmitParticles(store, emitter, 8));
	Frame(store, 0.2f);

	REQUIRE(engine::effects::ClearParticles(store, emitter));
	REQUIRE(engine::effects::EmitParticles(store, emitter, 4));
	Frame(store, 0.2f);

	const EmitterSlot *slot = store.Get<EmitterSlot>(emitter);
	REQUIRE(slot != nullptr);
	REQUIRE(slot->Index != NO_SLOT);
	const auto &runtime = store.Resource<ParticleSystem>()->RuntimeStates[slot->Index];
	CHECK(runtime.DeviceRetiring);
	CHECK(runtime.Idle == Catch::Approx(0.2f));
	CHECK(runtime.Live > 0);
}

TEST_CASE("a 64 by 64 particle atlas reaches timed frame 4096", "[effects]") {
	Store store("large_sequence_particles");
	const Entity emitter = MakeEmitter(store);
	const engine::core::Name texture("effects/maximum.aseq");
	engine::scene::FlipbookFacts facts;
	facts.Side = 64;
	facts.Frames = 4096;
	facts.FrameDurations.assign(4096, .125f);
	REQUIRE(engine::scene::RecordTexture(store, texture, facts));
	auto &settings = Settings(store, emitter);
	settings.Texture = texture;
	settings.Rate = 8;
	settings.Lifetime = NumberRange{1024, 1024};
	settings.Speed = NumberRange{0, 0};
	settings.Flipbook = FlipbookLayout::Grid64x64;
	settings.FlipbookPlayback = FlipbookMode::Loop;
	Frame(store, .125f);
	Settings(store, emitter).Rate = 0;
	const auto *system = store.Resource<ParticleSystem>();
	for (int frame = 0; frame < 4095; ++frame)
		Frame(store, .125f);
	REQUIRE(system->Instances.size() > 0);
	CHECK((system->Instances[0].RotationAndCell >> 16) == 4095);
	Frame(store, .125f);
	CHECK((system->Instances[0].RotationAndCell >> 16) == 0);
}
