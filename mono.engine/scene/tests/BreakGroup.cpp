#include <engine/core/Log.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/BreakGroup.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <spdlog/sinks/callback_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <limits>
#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.scene.breakgroup")
TEST_DEPENDS("engine.scene.part")

using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::BreakLimits;
using engine::scene::BreakResult;
using engine::scene::Motion;
using engine::scene::PartDesc;
using engine::scene::Simulated;

namespace {
	Entity MakeGroup(Store &store) {
		return store.CreateInstance(Classes::Find(Name("BreakGroup")), "Building");
	}

	Entity MakePart(Store &store, Entity parent, bool simulated = false) {
		PartDesc description;
		description.Simulated = simulated;
		const Entity part = engine::scene::MakePart(store, description);
		REQUIRE(store.SetParent(part, parent));
		return part;
	}
}

TEST_CASE("a break group releases every anchored descendant once", "[scene][breakgroup]") {
	engine::scene::RegisterSceneClasses();
	Store store("scene.breakgroup.release");
	const Entity group = MakeGroup(store);
	const Entity first = MakePart(store, group);

	const Entity nested = store.CreateInstance(Classes::Find(Name("Model")), "Floor");
	REQUIRE(store.SetParent(nested, group));
	const Entity second = MakePart(store, nested);
	const Entity moving = MakePart(store, group, true);

	CHECK(engine::scene::ReleaseBreakGroup(store, group) == 2);
	CHECK(store.Has<Simulated>(first));
	CHECK(store.Has<Motion>(first));
	CHECK(store.Has<Simulated>(second));
	CHECK(store.Has<Motion>(second));
	CHECK(store.Has<Simulated>(moving));
	CHECK(store.Has<Motion>(moving));
	CHECK(engine::scene::ReleaseBreakGroup(store, group) == 0);
}

TEST_CASE("only the BreakGroup class can release a subtree", "[scene][breakgroup]") {
	engine::scene::RegisterSceneClasses();
	Store store("scene.breakgroup.class");
	const Entity ordinaryModel = store.CreateInstance(Classes::Find(Name("Model")), "Ordinary");
	const Entity part = MakePart(store, ordinaryModel);

	CHECK(engine::scene::ReleaseBreakGroup(store, ordinaryModel) == 0);
	CHECK_FALSE(store.Has<Simulated>(part));
	CHECK_FALSE(store.Has<Motion>(part));
}

namespace {
	// A wall four wide and three high on a floor, baked from one part.
	struct Wall {
		Store World{"scene.breakgroup.wall"};
		Entity Group;
		Entity Floor;
		// Row by row from the bottom.
		std::vector<Entity> Pieces;

		explicit Wall(bool supported = true) {
			engine::scene::RegisterSceneClasses();
			Group = MakeGroup(World);
			PartDesc floor;
			floor.Size = {40.0f, 1.0f, 40.0f};
			floor.Frame = engine::core::CFrame{engine::core::Vector3{10.0f, -0.5f, 0.0f}};
			Floor = engine::scene::MakePart(World, floor);
			PartDesc whole;
			whole.Size = {4.0f, 3.0f, 0.5f};
			whole.Frame = engine::core::CFrame{engine::core::Vector3{0.0f, 1.5f, 0.0f}};
			const Entity part = engine::scene::MakePart(World, whole);
			World.GetMutable<engine::scene::RigidBody>(part)->Mass = 24.0f;
			World.Set(part, BreakLimits{5.0f, 0.0f, 0.0f});
			REQUIRE(
				engine::scene::BakePieces(
					World, Group, part, {4, 3, 1}, supported ? Floor : engine::ecs::NULL_ENTITY
				) == 12
			);
			CHECK_FALSE(World.Alive(part));
			World.EachChild(Group, [&](Entity child) {
				if (World.Has<engine::scene::Collider>(child)) Pieces.push_back(child);
			});
			REQUIRE(Pieces.size() == 12);
		}

		Entity At(int column, int row) const {
			return Pieces[static_cast<size_t>(row * 4 + column)];
		}
		size_t Fallen() const {
			return static_cast<size_t>(std::count_if(Pieces.begin(), Pieces.end(), [&](Entity piece) {
				return World.Alive(piece) && World.Has<Simulated>(piece);
			}));
		}
		BreakResult Break(std::vector<Entity> pieces) {
			return engine::scene::BreakPieces(World, Group, pieces);
		}
	};
}

namespace {
	// The destruction lines the host's log gets while this is attached.
	struct LimitLines {
		std::vector<std::string> Lines;
		spdlog::sink_ptr Sink;
		LimitLines() {
			Sink = std::make_shared<spdlog::sinks::callback_sink_mt>(
				[this](const spdlog::details::log_msg &entry) {
					const std::string line(entry.payload.data(), entry.payload.size());
					if (line.find("destruction: ") != std::string::npos) Lines.push_back(line);
				}
			);
			engine::core::Log::Logger().sinks().push_back(Sink);
		}
		~LimitLines() {
			std::erase(engine::core::Log::Logger().sinks(), Sink);
		}
		LimitLines(const LimitLines &) = delete;
		LimitLines &operator=(const LimitLines &) = delete;

		size_t With(const std::string &text) const {
			return static_cast<size_t>(
				std::count_if(Lines.begin(), Lines.end(), [&](const std::string &line) {
					return line.find(text) != std::string::npos;
				})
			);
		}
	};
}

TEST_CASE("a baked wall stands on its floor and loses only what nothing holds", "[scene][breakgroup]") {
	Wall wall;
	const Entity corner = wall.At(0, 0);
	CHECK(wall.World.Get<engine::scene::Transform>(corner)->Frame.Position.X == -1.5f);
	CHECK(wall.World.Get<engine::scene::Transform>(corner)->Frame.Position.Y == 0.5f);
	CHECK(wall.World.Get<engine::scene::Collider>(corner)->Extent.Z == 0.25f);
	CHECK(wall.World.Get<engine::scene::RigidBody>(corner)->Mass == 2.0f);
	CHECK(wall.World.Get<BreakLimits>(corner)->Impulse == 5.0f);
	size_t links = 0;
	size_t supports = 0;
	wall.World.Each<const engine::scene::WeldConstraint>([&](Entity, const auto &weld) {
		links++;
		supports += weld.Part1 == wall.Floor ? 1 : 0;
	});
	CHECK(links == 9 + 8 + 4);
	CHECK(supports == 4);

	// One out of the middle: its neighbours still reach the floor.
	CHECK(wall.Break({wall.At(1, 1)}).Released == 1);
	CHECK(wall.World.Has<Simulated>(wall.At(1, 1)));
	CHECK(wall.World.Get<engine::scene::FallenPiece>(wall.At(1, 1))->Group == wall.Group);
	// Again is nothing new, and neither is a part of something else.
	CHECK(wall.Break({wall.At(1, 1), wall.Floor}).Released == 0);

	// The whole bottom row takes the rest down, welded together still.
	const BreakResult rest = wall.Break({wall.At(0, 0), wall.At(1, 0), wall.At(2, 0), wall.At(3, 0)});
	CHECK(rest.Released == 11);
	CHECK(wall.Fallen() == 12);
	size_t holding = 0;
	wall.World.Each<const engine::scene::WeldConstraint>([&](Entity, const auto &weld) {
		holding += weld.Enabled ? 1 : 0;
	});
	CHECK(holding == 1 + 3 + 3);

	// With nothing to stand on from the start, each piece stands by itself.
	Wall floating(false);
	CHECK(floating.Break({floating.At(0, 0), floating.At(1, 0)}).Released == 2);
	CHECK(floating.Fallen() == 2);
}

TEST_CASE("breaking keeps to the host's limits and the group's own", "[scene][breakgroup]") {
	Wall wall;
	wall.World.SetResource(engine::scene::DestructionLimits{.PiecesPerTick = 5, .FallenPieces = 9});
	engine::scene::BreakGroup policy;
	policy.MaximumDebris = 7;
	policy.DebrisLifetime = 0.05f;
	wall.World.Set(wall.Group, policy);
	const auto tick = [&] {
		wall.World.AdvanceTick(1.0f / 60.0f);
		engine::scene::SettleBreakGroups(wall.World);
	};

	// Five a tick, seven at once, and the rest gone.
	CHECK(engine::scene::ReleaseBreakGroup(wall.World, wall.Group) == 5);
	CHECK(wall.World.Get<engine::scene::BreakGroup>(wall.Group)->Unsettled);
	tick();
	CHECK(wall.Fallen() == 7);
	tick();
	CHECK_FALSE(wall.World.Get<engine::scene::BreakGroup>(wall.Group)->Unsettled);
	const auto *state = wall.World.Resource<engine::scene::DestructionState>();
	CHECK(state->Released == 7);
	CHECK(state->Removed == 5);

	// And those seven go when their time is up.
	for (int at = 0; at < 6; at++)
		tick();
	CHECK(wall.Fallen() == 0);
	CHECK(wall.World.CountMatching<const engine::scene::FallenPiece>() == 0);
	CHECK(wall.World.Resource<engine::scene::DestructionState>()->Expired == 7);

	// A group over the host's size is left standing and counted.
	Wall large;
	large.World.SetResource(engine::scene::DestructionLimits{.GroupPieces = 11});
	CHECK(large.Break({large.At(0, 0)}).Refused);
	CHECK(large.Fallen() == 0);
	CHECK(large.World.Resource<engine::scene::DestructionState>()->Refused == 1);

	// Nothing a recipe asks for is taken past its bounds.
	PartDesc description;
	const Entity part = engine::scene::MakePart(large.World, description);
	const auto refused = [&](uint32_t x, uint32_t y, uint32_t z) {
		return engine::scene::BakePieces(large.World, large.Group, part, {x, y, z}) == 0 &&
			   large.World.Alive(part);
	};
	CHECK(refused(0, 1, 1));
	CHECK(refused(65, 1, 1));
	CHECK(refused(64, 64, 1));
	large.World.GetMutable<engine::scene::Collider>(part)->Shape = engine::scene::ShapeKind::Sphere;
	CHECK(refused(2, 2, 2));
}

TEST_CASE(
	"a host hears which limit acted, on what, how much and when, and not too often", "[scene][breakgroup]"
) {
	using engine::scene::DestructionLimit;
	LimitLines log;
	Wall wall;
	const std::string group = "of group " + std::to_string(wall.Group.Id) + " in";
	const auto tick = [&] {
		wall.World.AdvanceTick(1.0f / 60.0f);
		engine::scene::SettleBreakGroups(wall.World);
	};
	const auto limits = [&](engine::scene::DestructionLimits value) { wall.World.SetResource(value); };

	// The defaults are no news, and a world nothing happened in holds no state.
	tick();
	CHECK(log.Lines.empty());
	CHECK(wall.World.Resource<engine::scene::DestructionState>() == nullptr);

	limits({.PiecesPerTick = 5, .FallenPieces = 4});
	tick();
	REQUIRE(log.Lines.size() == 1);
	CHECK(log.With("changed 1 time(s) in ticks 2 to 2; now PiecesPerTick 5, FallenPieces 4") == 1);

	// Twelve pieces: five now and seven put off, then one over the world's four.
	engine::scene::BreakGroup policy;
	policy.MaximumDebris = 100;
	wall.World.Set(wall.Group, policy);
	(void)engine::scene::ReleaseBreakGroup(wall.World, wall.Group);
	CHECK(log.With("PiecesPerTick 5 put off 7 piece(s) " + group) == 1);
	CHECK(log.With("FallenPieces 4 removed 1 piece(s) " + group) == 1);
	tick();
	tick();
	CHECK(log.Lines.size() == 3);
	CHECK(wall.World.Resource<engine::scene::DestructionState>()->Removed == 8);

	// What fell between two lines is in the next one, with the ticks it took.
	for (int at = 0; at < 600; at++)
		tick();
	CHECK(log.With("FallenPieces 4 removed 7 piece(s) " + group) == 1);
	CHECK(log.With("ticks 3 to 4") == 1);
	CHECK(log.Lines.size() == 4);

	// A group's own debris bound is told apart from the world's, and two groups
	// in one line say so.
	Wall small;
	policy.MaximumDebris = 10;
	small.World.Set(small.Group, policy);
	(void)engine::scene::ReleaseBreakGroup(small.World, small.Group);
	CHECK(log.With("MaximumDebris removed 2 piece(s)") == 1);
	engine::scene::RecordDestructionLimit(small.World, DestructionLimit::MaximumDebris, small.Group, 3);
	engine::scene::RecordDestructionLimit(small.World, DestructionLimit::MaximumDebris, small.Floor, 4);
	for (int at = 0; at < 600; at++) {
		small.World.AdvanceTick(1.0f / 60.0f);
		engine::scene::SettleBreakGroups(small.World);
	}
	CHECK(log.With("removed 7 piece(s) of group " + std::to_string(small.Group.Id) + " and others") == 1);

	// Every limit hit and every limit changed each tick for a minute: at most
	// one line each in ten seconds, and nothing left out of the count.
	log.Lines.clear();
	Wall hostile;
	for (uint32_t at = 0; at < 3600; at++) {
		hostile.World.SetResource(engine::scene::DestructionLimits{.GroupPieces = 1 + at % 2});
		hostile.World.AdvanceTick(1.0f / 60.0f);
		engine::scene::SettleBreakGroups(hostile.World);
		for (int again = 0; again < 8; again++)
			CHECK(hostile.Break({hostile.At(0, 0)}).Refused);
	}
	const auto &state = *hostile.World.Resource<engine::scene::DestructionState>();
	CHECK(log.Lines.size() == state.Records);
	CHECK(log.With("changed") == 6);
	CHECK(log.With("refused") == 6);
	CHECK(log.Lines.size() == 12);
	CHECK(state.Refused == 3600 * 8);
}

TEST_CASE("break limits and policy are properties", "[scene][breakgroup]") {
	engine::scene::RegisterSceneClasses();
	Store store("scene.breakgroup.properties");
	const Entity group = MakeGroup(store);
	const Entity part = MakePart(store, group);
	const auto set = [&](Entity instance, const char *name, float value) {
		return store.SetProperty(instance, Name(name), &value, sizeof(value));
	};
	CHECK_FALSE(store.Has<BreakLimits>(part));
	REQUIRE(set(part, "BreakImpulse", 12.0f));
	REQUIRE(set(part, "BreakStressTime", 2.0f));
	CHECK(*store.Get<BreakLimits>(part) == BreakLimits{12.0f, 0.0f, 2.0f});
	CHECK_FALSE(set(part, "BreakImpulse", -1.0f));
	CHECK_FALSE(set(part, "BreakImpulse", std::numeric_limits<float>::quiet_NaN()));
	REQUIRE(set(part, "BreakImpulse", 0.0f));
	REQUIRE(set(part, "BreakStressTime", 0.0f));
	CHECK_FALSE(store.Has<BreakLimits>(part));
	REQUIRE(set(group, "DebrisLifetime", -3.0f));
	CHECK(store.Get<engine::scene::BreakGroup>(group)->DebrisLifetime == 0.0f);
}
