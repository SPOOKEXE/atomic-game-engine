// The night field and its shells: one effect each that climbs, bursts into a round of stars
// with trails along their paths and lamps riding on them, and starts more bursts at its stars.

#include <engine/core/Flags.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/effects/VisualEffects.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.examples.e2e.fireworks")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")
TEST_DEPENDS("engine.effects.particles")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Scheduler;
using engine::ecs::Store;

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

	Entity InScene(Store &store, std::string_view name) {
		return store.FindFirstChild(engine::scene::WorkspaceOf(store), name);
	}

	double NumberAttribute(Store &store, std::string_view name) {
		engine::ecs::AttributeValue value;
		REQUIRE(engine::ecs::GetAttribute(store, engine::scene::WorkspaceOf(store), Name(name), value));
		if (value.Type == engine::ecs::PropertyType::Double) {
			return value.Double;
		}
		REQUIRE(value.Type == engine::ecs::PropertyType::Int32);
		return value.Int32;
	}

	std::string StringAttribute(Store &store, std::string_view name) {
		engine::ecs::AttributeValue value;
		REQUIRE(engine::ecs::GetAttribute(store, engine::scene::WorkspaceOf(store), Name(name), value));
		REQUIRE(value.Type == engine::ecs::PropertyType::String);
		return value.String;
	}

	struct Field {
		Store World{"fireworks.field"};
		Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;

		// The short show opens with single shells far enough apart to look at each.
		Field() {
			engine::core::Flags::Reset();
			REQUIRE(engine::examples::DeclareFlags());
			REQUIRE(
				engine::core::Flags::Set(
					"demo.attributes", "Show=NightField", engine::core::FlagSource::CommandLine
				) == engine::core::FlagStatus::Applied
			);
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath("Fireworks.luau"), error, &Runtime
			);
			INFO(error);
			REQUIRE(loaded);
			REQUIRE(Runtime != nullptr);
			engine::effects::InstallParticles(World, 1u << 17);
		}

		~Field() {
			engine::core::Flags::Reset();
		}

		// The game's scripts and then the particles, as a client runs them.
		void Run(float seconds) {
			const int ticks = static_cast<int>(std::lround(seconds * 60.0f));
			for (int tick = 0; tick < ticks; ++tick) {
				Systems.Tick(World, 1.0f / 60.0f);
				World.FlushSignals();
				// What was cloned out of storage counts as in the world from here on.
				(void)engine::scene::SyncWorldMembership(World);
				(void)engine::scene::ResolveAttachments(World);
				(void)engine::effects::StepEffects(World, 1.0f / 60.0f);
				(void)engine::effects::RefreshEmitters(World);
				(void)engine::effects::StepParticles(World, 1.0f / 60.0f);
			}
			INFO(Runtime->LastError());
			REQUIRE(Runtime->LastError().empty());
		}

		// Where the particles of one emitter of an effect are.
		std::vector<engine::core::Vector3> Places(Entity effect, std::string_view emitter) {
			std::vector<engine::core::Vector3> places;
			const Entity found = World.FindFirstChild(effect, emitter);
			REQUIRE(found != engine::ecs::NULL_ENTITY);
			const auto *slot = World.Get<engine::effects::EmitterSlot>(found);
			if (slot == nullptr || slot->Index == engine::effects::NO_SLOT) return places;
			const auto &pool = *World.Resource<engine::effects::ParticleSystem>();
			for (uint32_t row = 0; row < pool.RuntimeStates[slot->Index].Live; ++row)
				places.push_back(pool.States[pool.Blocks[slot->Index].First + row].Position);
			return places;
		}
	};
}

TEST_CASE("shells climb, burst, leave trails and burst again at each star", "[examples][scene][fireworks]") {
	const StagedAssets assets;
	Field field;
	Store &world = field.World;

	field.Run(0.1f);
	const Entity line = InScene(world, "FiringLine");
	REQUIRE(line != engine::ecs::NULL_ENTITY);
	CHECK(world.FindFirstChild(line, "Triple30") != engine::ecs::NULL_ENTITY);
	CHECK(InScene(world, "Ground") != engine::ecs::NULL_ENTITY);
	CHECK(NumberAttribute(world, "FireworksShots") == 0.0);

	// The show opens within the first second, with the shell that has a red heart.
	const std::string_view shown = "Gold Outer Red Inner";
	field.Run(0.1f);
	CHECK(InScene(world, shown) == engine::ecs::NULL_ENTITY);
	field.Run(1.2f);
	const Entity shell = InScene(world, shown);
	REQUIRE(shell != engine::ecs::NULL_ENTITY);
	CHECK(StringAttribute(world, "FireworksPreset") == shown);
	CHECK(NumberAttribute(world, "FireworksShots") == 1.0);
	CHECK(NumberAttribute(world, "FireworksBursts") == 0.0);

	// It climbs for a second and a half, and until then nothing but the shell is up there.
	const auto climbing = field.Places(shell, "Shell");
	REQUIRE(climbing.size() == 1);
	CHECK(climbing[0].Y > 20.0f);
	const Entity burst = world.FindFirstChild(shell, "Burst");
	REQUIRE(burst != engine::ecs::NULL_ENTITY);
	CHECK(field.Places(burst, "Stars1").empty());
	const auto &flashes = world.Resource<engine::effects::EffectRuns>()->Flashes;
	CHECK(flashes.size() == 1);

	field.Run(1.3f);
	CHECK(NumberAttribute(world, "FireworksBursts") == 1.0);
	CHECK(field.Places(shell, "Shell").empty());
	const auto gold = field.Places(burst, "Stars1"), red = field.Places(burst, "Stars2");
	CHECK(gold.size() == 74);
	CHECK(red.size() == 38);

	// A round of stars is as far out on every side, and the red ones are inside it.
	const auto middle = [](const std::vector<engine::core::Vector3> &places) {
		engine::core::Vector3 sum;
		for (const auto &place : places)
			sum = sum + place;
		return sum * (1.0f / static_cast<float>(places.size()));
	};
	const auto reach = [](const std::vector<engine::core::Vector3> &places, engine::core::Vector3 from) {
		float least = 1e9f, most = 0.0f;
		for (const auto &place : places) {
			least = std::min(least, (place - from).Magnitude());
			most = std::max(most, (place - from).Magnitude());
		}
		return std::pair{least, most};
	};
	const engine::core::Vector3 heart = middle(gold);
	CHECK(heart.Y > 45.0f);
	const auto [near, far] = reach(gold, heart);
	CHECK(near > 10.0f);
	CHECK(far < near * 1.4f);
	CHECK(reach(red, middle(red)).second < near);

	// Sparks lie all along the ways of the stars and not only where these are, or were born.
	size_t between = 0;
	world.EachChild(burst, [&](Entity child) {
		const auto *emitter = world.Get<engine::effects::ParticleEmitter>(child);
		if (emitter == nullptr || emitter->TrailOf != world.FindFirstChild(burst, "Stars1") ||
			!emitter->Additive)
			return;
		const auto *slot = world.Get<engine::effects::EmitterSlot>(child);
		REQUIRE(slot != nullptr);
		const auto &pool = *world.Resource<engine::effects::ParticleSystem>();
		for (uint32_t row = 0; row < pool.RuntimeStates[slot->Index].Live; ++row) {
			const float out =
				(pool.States[pool.Blocks[slot->Index].First + row].Position - heart).Magnitude();
			between += out > near * 0.3f && out < near * 0.8f;
		}
	});
	CHECK(between > 500);

	// The flash of the burst still lights the field, and a lamp rides on one star in thirteen.
	CHECK(flashes.size() == 7);

	// The next shell is one star into five, and each of all of those into five again.
	field.Run(5.8f);
	const Entity cascade = InScene(world, "Cascade");
	REQUIRE(cascade != engine::ecs::NULL_ENTITY);
	size_t stars = 5;
	for (const std::string_view step : {"Burst", "Generation2", "Generation3", "Generation4"}) {
		INFO(step);
		const Entity effect = world.FindFirstChild(cascade, step);
		REQUIRE(effect != engine::ecs::NULL_ENTITY);
		CHECK(field.Places(effect, "Stars1").size() == stars);
		stars *= 5;
		field.Run(1.03f);
	}

	// When its last smoke is gone a shell is taken away, and the show has gone on.
	CHECK(InScene(world, shown) == engine::ecs::NULL_ENTITY);
	CHECK(NumberAttribute(world, "FireworksShots") == 1.0);
	CHECK(NumberAttribute(world, "FireworksBursts") == 2.0);
	CHECK(StringAttribute(world, "FireworksPreset") == "Cascade");
}

TEST_CASE(
	"a show is edited, taken back, sent in pieces and read from its own text", "[examples][scene][fireworks]"
) {
	const StagedAssets assets;
	Field field;
	field.Run(0.1f);
	const bool ran = field.Runtime->Run(R"lua(
		local libraries = game:GetService("ReplicatedStorage").FireworksLibraries
		local Catalogue = require(libraries.FireworkKit.Catalogue)
		local Racks = require(libraries.FireworkKit.Racks)
		local Document = require(libraries.FireworkShow.Document)
		local Session = require(libraries.FireworkShow.Session)
		local Starter = require(libraries.FireworkShow.Starter)
		local Tracks = require(libraries.FireworkShow.Tracks)
		local stock = {
			Work = function(id) return Catalogue.Get(id) ~= nil end,
			Rack = function(id) return Racks.Get(id) ~= nil end,
			Track = function(id) return Tracks.Get(id) ~= nil end,
		}

		-- The datasheet: a number, a name and a price for each, and numbers that can be true.
		assert(#Catalogue.Entries >= 44, "the catalogue shrank")
		for _, entry in Catalogue.Entries do
			assert(Catalogue.Get(entry.Id) == entry and entry.Name ~= "" and entry.Cost > 0, entry.Id)
			assert(entry.Lift >= 0 and entry.Burn > 0 and entry.High > 0, entry.Id .. " has no size")
			assert(table.find(Catalogue.Kinds, entry.Kind) ~= nil, entry.Id .. " is of no kind")
		end

		-- What an editor holds is only ever made of what it was sent.
		local held = nil
		local session
		local function send(old, new)
			for _, change in Document.Changes(old, new) do
				held = Document.Merge(held, change)
			end
		end
		local first = Starter.Show(stock, Catalogue.Get, false)
		send(nil, first)
		session = Session.New(stock, Catalogue.Get, first, send)
		local function same(what)
			assert(Document.ToText(held) == Document.ToText(session.Show), what .. ": the editor has another show")
		end
		same("at first")
		local begun = Document.ToText(first)
		assert(Document.Count(first) > 90 and #first.Places == 9)

		local place = first.Places[2].Id
		local ok, _, made = session.Do({ Op = "Add", Cues = {
			{ Time = 3, Work = "FW-201", Place = place, Lean = 12 },
			{ Time = 4, Work = "FW-216", Place = place },
		} })
		assert(ok and #made == 2)
		same("added")
		-- All of them stop where the first has to, so they stay a second apart.
		assert(session.Do({ Op = "Move", Ids = made, By = -10, Up = 1 }))
		local a, b = session.Show.Cues[made[1]], session.Show.Cues[made[2]]
		assert(a.Time == 0 and b.Time == 1 and a.Place == first.Places[3].Id and a.Lean == 12)
		assert(session.Do({ Op = "Set", Ids = { made[1] }, Work = "FW-401", Near = -200 }))
		assert(session.Show.Cues[made[1]].Work == "FW-401" and session.Show.Cues[made[1]].Near == -Document.STEEPEST)
		same("changed")

		-- Nonsense is refused whole and leaves everything as it was.
		local before = session.Show
		for _, op in {
			{ Op = "Add", Cues = { { Time = 1, Work = "FW-201", Place = place }, { Time = 1, Work = "FW-999", Place = place } } },
			{ Op = "Add", Cues = { { Time = 0 / 0, Work = "FW-201", Place = place } } },
			{ Op = "Set", Ids = made, Place = 9999 },
			{ Op = "Remove", Ids = { 9999 } },
			{ Op = "AddPlace", X = 0, Z = 0, Turn = 0, Rack = "Cannon", Name = "A" },
			{ Op = "Cost", Work = "FW-999", Cost = 1 },
			{ Op = "Nothing" },
			{ Op = "Text", Part = 2, Of = 3, Text = "cue" },
		} do
			assert(not session.Do(op), op.Op .. " was taken")
			assert(session.Show == before, op.Op .. " changed the show")
		end

		-- A rack goes with all that is in it, and comes back with it.
		local count = Document.Count(session.Show)
		assert(session.Do({ Op = "RemovePlace", Id = first.Places[3].Id }))
		assert(#session.Show.Places == 8 and Document.Count(session.Show) < count - 1)
		same("a rack less")
		assert(session.Do({ Op = "Undo" }))
		assert(session.Show == before)
		same("a rack again")
		assert(session.Do({ Op = "Cost", Work = "FW-201", Cost = 12.5 }))
		assert(session.Do({ Op = "Head", Name = "Harbour, late", Seconds = 5, Bpm = 1000 }))
		assert(session.Show.Seconds > 80 and session.Show.Bpm == 300 and session.Show.Name == "Harbour  late")

		-- Text in pieces is the same show again.
		local text = Document.ToText(session.Show)
		assert(session.Do({ Op = "New" }) and Document.Count(session.Show) == 0)
		local PIECE = 1000
		local of = math.ceil(#text / PIECE)
		for part = 1, of do
			local taken, why = session.Do({ Op = "Text", Part = part, Of = of, Text = string.sub(text, (part - 1) * PIECE + 1, part * PIECE) })
			assert(taken, why)
		end
		assert(Document.ToText(session.Show) == text, "the text changed on its way")
		same("read")
		local broken, why = Document.FromText("show,A,60,,1,120,0\nrack,L,0,0,0,Fan5\nshell,1,FW-201,1,0,0", stock)
		assert(broken == nil and string.find(why, "line 3") ~= nil, why)

		-- A large edit in several messages is one step.
		for _ = 1, 3 do
			assert(session.Do({ Op = "Add", Group = "g", Cues = { { Time = 2, Work = "FW-101", Place = session.Show.Places[1].Id } } }))
		end
		assert(session.Do({ Op = "Undo" }) and Document.ToText(session.Show) == text)
		while session.CanUndo() do
			session.Do({ Op = "Undo" })
		end
		assert(Document.ToText(session.Show) == begun, "undo does not go all the way back")
		same("undone")

		assert(session.Do({ Op = "Save" }))
		assert(table.find(session.Names(), first.Name) ~= nil)
		assert(session.Do({ Op = "New" }) and session.Do({ Op = "Load", Name = first.Name }))
		assert(Document.ToText(session.Show) == begun, "the store gave back another show")
	)lua");
	INFO(field.Runtime->LastError());
	CHECK(ran);
}
