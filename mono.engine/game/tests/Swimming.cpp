// Characters in deep water, with the installed controller: a flat pool with waves, a shore, a pier
// and a cliff, a river that carries, and the sea, a lake and a river of a planet. The copy
// a client predicts must end each tick where the authority ends it.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/characters/Upright.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/planets/PlanetBake.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetRivers.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/script/CharacterController.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterStep.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.game.swimming")
TEST_DEPENDS("engine.game.charactercontroller")
TEST_DEPENDS("engine.water.waterstep")

using namespace engine;
using core::CFrame;
using core::Vector3;
using ecs::Entity;

namespace {
	constexpr float TICK = 1.0f / 60.0f;
	// Metres of water over the middle of a body that floats, and from its middle to its feet.
	constexpr float FLOATS = 1.0f, HALF = 2.5f;
	// How far a body may be off that line at rest, and when it swims through short steep waves, which
	// it does not follow to every crest.
	constexpr float NEAR = 0.05f, CHOP = 0.3f;

	// An authority world with water, the default controller and one character.
	struct SwimWorld {
		ecs::Store Store{"swimming"};
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;
		Entity Root, Humanoid;
		uint32_t Lease = 0;
		// Ticks whose predicted copy did not end where the body did, and how far off at the most.
		size_t Unlike = 0;
		float Off = 0.0f;
		// Changes of state, and those into and out of `Swimming`.
		size_t Changes = 0, Entered = 0, Left = 0;

		SwimWorld() {
			game::RegisterGameClasses();
			water::RegisterWaterTypes();
			scene::InstallServices(Store);
			Store.SetResource(script::SourceCache{});
			REQUIRE(script::InstallDefaultPlayerScripts(Store) != ecs::NULL_ENTITY);
			physics::PreparePhysicsWorld(Store);
			scene::PrepareGravity(Store);
			physics::RegisterPhysicsSystems(Systems);
			physics::RegisterCharacterSystems(Systems);
			scene::RegisterGravitySystem(Systems);
			water::RegisterWaterSystem(Systems);
			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfServer();
			std::string error;
			Runtime = game::StartWorldScripts(Store, Systems, limits, error);
			INFO(error);
			REQUIRE(Runtime != nullptr);
		}

		Entity Block(const CFrame &frame, const Vector3 &size) {
			const Entity part = scene::MakePart(Store, {.Frame = frame, .Size = size});
			Store.SetParent(part, scene::WorkspaceOf(Store));
			return part;
		}

		Entity Water(scene::WaterShape shape, const Vector3 &size, const scene::WaterWaves &waves) {
			const Entity water = Store.CreateInstance(scene::WaterBodyClass(), "Water");
			Store.GetMutable<scene::WaterBody>(water)->Shape = shape;
			Store.GetMutable<scene::WaterBody>(water)->Size = size;
			Store.Set(water, waves);
			Store.SetParent(water, scene::WorkspaceOf(Store));
			return water;
		}

		void Stand(const CFrame &feet) {
			scene::CharacterDesc desc;
			desc.Frame = feet;
			desc.Name = "Swimmer";
			const Entity model = scene::MakeCharacter(Store, desc);
			Root = Store.Get<scene::Character>(model)->Root;
			Humanoid = Store.Get<scene::Character>(model)->Humanoid;
			Lease = scene::AcquireDriver(Store, Humanoid, scene::DriverKind::Script, ecs::NULL_ENTITY);
			REQUIRE(Lease != 0);
		}

		// Puts the character somewhere at rest.
		void Put(const Vector3 &middle) {
			Store.GetMutable<scene::Transform>(Root)->Frame.Position = middle;
			if (Store.Has<scene::Motion>(Root)) Store.Set(Root, scene::Motion{});
		}

		CFrame Pose() const {
			return Store.Get<scene::Transform>(Root)->Frame;
		}
		std::string_view State() const {
			return scene::CharacterStateOf(Store, Humanoid).Text();
		}
		bool Grounded() const {
			return Store.Get<scene::Humanoid>(Humanoid)->Grounded;
		}
		// Metres of water over the middle of the body.
		float Over() {
			const auto sample = water::CurrentWater(Store).Over(Pose().Position);
			return sample ? sample->Height : -1.0e6f;
		}

		// One tick, predicted first as a client would, in the waves the authority will have.
		void Step(const Vector3 &move, bool jump = false) {
			REQUIRE(scene::WriteIntent(Store, Humanoid, Lease, move, jump, {}));
			script::PredictedCharacter copy;
			copy.Frame = Pose();
			if (const auto *motion = Store.Get<scene::Motion>(Root)) copy.Velocity = motion->Linear;
			copy.Humanoid = *Store.Get<scene::Humanoid>(Humanoid);
			if (const auto *state = Store.Get<scene::CharacterState>(Humanoid)) copy.State = *state;
			copy.WaterSeconds = double(Store.Time().Tick + 1) * double(TICK);
			const bool predicted =
				script::PredictCharacter(Store, Root, copy, scene::CommandOf(Store, Humanoid), TICK);
			const std::string_view before = State();
			Systems.Tick(Store, TICK);
			const std::string_view now = State();
			if (now != before) {
				Changes++;
				Entered += now == "Swimming";
				Left += before == "Swimming";
			}
			const CFrame after = Pose();
			if (!predicted || std::memcmp(&after, &copy.Frame, sizeof(CFrame)) != 0 ||
				copy.State.Name != scene::CharacterStateOf(Store, Humanoid))
				Unlike++;
			Off = std::max(Off, (after.Position - copy.Frame.Position).Magnitude());
		}

		void Run(int ticks, const Vector3 &move = {}, bool jump = false) {
			for (int tick = 0; tick < ticks; ++tick)
				Step(move, jump);
		}

		// The furthest the body floats from its line while it swims so.
		float Worst(int ticks, const Vector3 &move = {}) {
			float worst = 0.0f;
			for (int tick = 0; tick < ticks; ++tick) {
				Step(move);
				worst = std::max(worst, std::fabs(Over() - FLOATS));
			}
			return worst;
		}
	};

	// A swell that lifts a body by most of a metre.
	scene::WaterWaves Swell() {
		scene::WaterWaves waves;
		waves.Height = 0.8f;
		waves.Length = 24.0f;
		return waves;
	}

	// A pool 12 m deep whose surface is at zero: a shore that slopes up to -X, a pier at +X whose top
	// is a metre over the water, and a cliff at +Z.
	void MakePool(SwimWorld &world) {
		(void)world.Water(scene::WaterShape::Rectangle, {120.0f, 12.0f, 60.0f}, Swell());
		(void)world.Block(CFrame(Vector3{0.0f, -13.0f, 0.0f}), {200.0f, 2.0f, 200.0f});
		// One metre up in three, from the bed to four metres over the water.
		const float slope = std::atan(1.0f / 3.0f);
		(void)world.Block(
			CFrame(Vector3{-48.0f, -4.0f, 0.0f}) * CFrame::Angles(0.0f, 0.0f, -slope) *
				CFrame(Vector3{0.0f, -1.0f, 0.0f}),
			{52.0f, 2.0f, 60.0f}
		);
		(void)world.Block(CFrame(Vector3{66.0f, -6.0f, 0.0f}), {20.0f, 14.0f, 60.0f});
		(void)world.Block(CFrame(Vector3{0.0f, 0.0f, 31.0f}), {120.0f, 30.0f, 4.0f});
	}

	struct Pooled {
		CFrame End;
		size_t Unlike = 0;
	};

	// All that happens in a pool, on one swim.
	Pooled SwimThePool(bool checks) {
		SwimWorld world;
		MakePool(world);
		world.Stand(CFrame(Vector3{-66.0f, 2.3f, 0.0f}));
		world.Run(60);
		REQUIRE(world.State() == "Idle");

		// Down the shore, in, and across to the pier.
		const Vector3 on{1.0f, 0.0f, 0.0f};
		float worst = 0.0f;
		int ticks = 0;
		for (; world.Pose().Position.X < 40.0f && ticks < 3'000; ++ticks) {
			world.Step(on);
			if (world.Pose().Position.X > -20.0f) worst = std::max(worst, std::fabs(world.Over() - FLOATS));
		}
		INFO("swam across in " << ticks << " ticks, " << worst << " m off the line");
		if (checks) {
			CHECK(ticks < 3'000);
			CHECK(worst < CHOP);
			CHECK(world.State() == "Swimming");
			// Once in, however the waves run up the shore.
			CHECK(world.Entered == 1);
			CHECK(world.Left == 0);
			const Vector3 speed = world.Store.Get<scene::Motion>(world.Root)->Linear;
			CHECK(speed.X == Catch::Approx(8.0f).margin(1.5f));
			CHECK(world.Pose().LookVector().X > 0.99f);
		}
		// At rest it bobs with the waves and goes nowhere.
		const Vector3 rests = world.Pose().Position;
		const size_t still = world.Changes;
		const float bobs = world.Worst(600);
		INFO("bobs " << bobs << " m off the line");
		if (checks) {
			CHECK(bobs < NEAR);
			CHECK((world.Pose().Position - rests).Magnitude() < 6.0f);
			CHECK(world.Changes == still);
		}

		// A look a little down swims along the surface, a steeper one dives to the bed.
		const Vector3 down{0.0f, -0.9f, -0.43f};
		const float shallow = world.Worst(60, Vector3{0.0f, -0.35f, -0.93f});
		world.Run(180, down);
		const float deep = world.Pose().Position.Y;
		if (checks) {
			CHECK(shallow < CHOP);
			CHECK(deep == Catch::Approx(-12.0f + HALF).margin(0.2f));
			CHECK(world.State() == "Swimming");
		}
		// A held jump comes up, and does not leap out.
		float highest = -100.0f;
		for (int tick = 0; tick < 240; ++tick) {
			world.Step({}, true);
			highest = std::max(highest, -world.Over());
		}
		const float held = world.Worst(60);
		if (checks) {
			CHECK(highest < -FLOATS + 0.3f);
			CHECK(held < NEAR);
		}
		// One that does nothing comes up too, only slower.
		world.Run(90, down);
		const float sunk = world.Over();
		world.Run(60);
		if (checks) {
			CHECK(sunk > 3.0f);
			CHECK(world.Over() < sunk - 0.6f);
			CHECK(world.Over() > FLOATS);
		}
		world.Run(600);

		// No way up a cliff, however long it tries.
		const size_t before = world.Changes;
		world.Run(400, Vector3{0.0f, 0.0f, 1.0f});
		if (checks) {
			CHECK(world.Pose().Position.Z > 27.0f);
			CHECK(world.Changes == before);
			CHECK(world.State() == "Swimming");
		}
		world.Run(120, Vector3{0.0f, 0.0f, -1.0f});

		// Out over the pier, which is a metre high.
		for (ticks = 0; ticks < 600 && !(world.Grounded() && world.Pose().Position.X > 58.0f); ++ticks)
			world.Step(on);
		INFO("on the pier after " << ticks << " ticks at " << world.Pose().Position.Y);
		if (checks) {
			CHECK(ticks < 600);
			CHECK(world.Pose().Position.Y == Catch::Approx(1.0f + HALF).margin(0.1f));
			CHECK(world.Left == 1);
		}
		world.Run(30);
		if (checks) CHECK(world.State() == "Idle");

		// Off a high place into the water it does not reach the bed.
		world.Put({30.0f, 30.0f, 0.0f});
		float deepest = 0.0f;
		for (int tick = 0; tick < 420; ++tick) {
			world.Step({});
			deepest = std::min(deepest, world.Pose().Position.Y);
		}
		INFO("fell " << -deepest << " m deep");
		if (checks) {
			CHECK(deepest < -2.0f);
			CHECK(deepest > -9.0f);
			CHECK(world.State() == "Swimming");
		}
		// Back to the shore, and out on foot.
		for (ticks = 0; ticks < 1'500 && world.Pose().Position.X > -66.0f; ++ticks)
			world.Step(on * -1.0f);
		INFO(
			world.Unlike << " ticks unlike the prediction, by " << world.Off << " m; it entered "
						 << world.Entered << " and left " << world.Left
		);
		if (checks) {
			CHECK(world.Grounded());
			CHECK(world.Pose().Position.Y > HALF);
			CHECK(world.State() == "Running");
			CHECK(world.Entered == 2);
			CHECK(world.Left == 2);
			CHECK(world.Unlike == 0);
		}
		return {world.Pose(), world.Unlike};
	}
}

TEST_CASE("a character swims a pool, dives in it and climbs out", "[game][swimming]") {
	const Pooled first = SwimThePool(true);
	// The same again to the bit, as a replay needs it.
	const Pooled again = SwimThePool(false);
	CHECK(std::memcmp(&first.End, &again.End, sizeof(CFrame)) == 0);
}

TEST_CASE("a game may have its characters walk on the bed", "[game][swimming]") {
	for (const bool byState : {false, true}) {
		INFO((byState ? "the state off" : "CanSwim off"));
		SwimWorld world;
		MakePool(world);
		world.Stand(CFrame(Vector3{0.0f, -11.0f, 0.0f}));
		if (byState)
			REQUIRE(
				scene::SetCharacterStateEnabled(world.Store, world.Humanoid, core::Name("Swimming"), false)
			);
		else
			world.Store.GetMutable<scene::Humanoid>(world.Humanoid)->CanSwim = false;
		world.Run(60);
		world.Run(60, Vector3{1.0f, 0.0f, 0.0f});
		CHECK(world.Grounded());
		CHECK(world.State() == "Running");
		CHECK(world.Pose().Position.X > 14.0f);
		CHECK(world.Entered == 0);
		CHECK(world.Unlike == 0);
	}
}

TEST_CASE("a river carries a character that swims in it", "[game][swimming]") {
	SwimWorld world;
	const Entity river = world.Water(scene::WaterShape::River, {4.0f, 4.0f, 4.0f}, {});
	for (const Vector3 &place : {Vector3{0, 2, 0}, Vector3{100, 1.5f, 0}, Vector3{200, 1, 60}}) {
		const Entity point = world.Store.CreateInstance(scene::WaterPointClass(), "Point");
		world.Store.SetParent(point, river);
		world.Store.GetMutable<scene::Transform>(point)->Frame.Position = place;
		world.Store.Set(point, scene::WaterPoint{.Width = 16.0f, .Depth = 6.0f, .Speed = 2.0f});
	}
	world.Stand(CFrame(Vector3{10.0f, -0.6f - FLOATS, 0.0f}));
	world.Run(60);
	const float from = world.Pose().Position.X;
	const float worst = world.Worst(1'200);
	const float carried = world.Pose().Position.X - from;
	INFO("carried " << carried << " m, " << worst << " m off the line, unlike " << world.Unlike);
	CHECK(world.State() == "Swimming");
	CHECK(carried > 30.0f);
	CHECK(carried < 42.0f);
	CHECK(worst < NEAR);
	// Its own stroke is faster than the water.
	const float turned = world.Pose().Position.X;
	world.Run(300, Vector3{-1.0f, 0.0f, 0.0f});
	CHECK(world.Pose().Position.X < turned - 20.0f);
	CHECK(world.Unlike == 0);
}

TEST_CASE("characters swim the sea of a planet on every side of it", "[game][swimming][planets]") {
	constexpr float RADIUS = 60'000.0f;
	const Vector3 sides[] = {
		{0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, Vector3{-0.5f, -0.6f, 0.4f}.Unit()
	};
	for (const Vector3 &up : sides) {
		INFO("at " << up.X << ", " << up.Y << ", " << up.Z);
		SwimWorld world;
		// The world's zero is at the surface there, as it is near a player.
		const Entity planet = world.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")));
		scene::TerrainPlanet row;
		row.Radius = RADIUS;
		row.Position = up * -RADIUS;
		world.Store.Set(planet, row);
		REQUIRE(world.Store.SetParent(planet, scene::TerrainInstanceOf(world.Store)));
		const CFrame level = scene::UprightOf(up);
		world.Stand(CFrame(up * 6.0f) * level);
		world.Run(240);
		CHECK(world.State() == "Swimming");
		CHECK(world.Pose().UpVector().Dot(up) > 0.99f);

		const Vector3 ahead = level.LookVector();
		const Vector3 begun = world.Pose().Position;
		const float across = world.Worst(600, ahead);
		INFO("swam " << (world.Pose().Position - begun).Magnitude() << " m, " << across << " m off the line");
		CHECK(across < CHOP);
		CHECK((world.Pose().Position - begun).Dot(ahead) > 65.0f);
		world.Run(60);
		CHECK(world.Worst(300) < NEAR);

		world.Run(120, (ahead * 0.4f - up).Unit());
		CHECK(world.Over() > 10.0f);
		CHECK(world.State() == "Swimming");
		world.Run(240, {}, true);
		CHECK(world.Worst(60) < NEAR);
		CHECK(world.Entered == 1);
		CHECK(world.Left == 0);
		INFO(world.Unlike << " ticks unlike the prediction, by " << world.Off << " m");
		CHECK(world.Unlike == 0);
	}
}

TEST_CASE("a character walks into the sea of a planet and out again", "[game][swimming][planets]") {
	SwimWorld world;
	scene::RegisterTerrainSystem(world.Systems);
	const Entity terrain = scene::TerrainInstanceOf(world.Store);
	world.Store.GetMutable<scene::Terrain>(terrain)->ViewDistance = 32.0f;
	world.Store.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
	const Entity planet = world.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")));
	scene::TerrainPlanet row;
	row.Radius = 900.0f;
	row.Relief = 60.0f;
	row.Position = {};
	world.Store.Set(planet, row);
	REQUIRE(world.Store.SetParent(planet, terrain));

	// The first shore down the ball on which it goes from dry ground to deep water in 45 m.
	const auto ground = scene::TerrainSnapshotOf(world.Store).Round;
	REQUIRE(ground != nullptr);
	const auto height = [&](const Vector3 &way) {
		double from = double(row.Radius);
		for (int step = 0; step < 4; ++step)
			from -= double(ground->DistanceAt({way.X * from, way.Y * from, way.Z * from}));
		return float(from - double(row.Radius));
	};
	Vector3 up, seaward;
	for (int at = 0; at < 40'000 && up == Vector3{}; ++at) {
		const float y = 0.2f - 0.7f * float(at) / 40'000.0f, turn = 2.399963f * float(at);
		const float level = std::sqrt(1.0f - y * y);
		const Vector3 way{level * std::cos(turn), y, level * std::sin(turn)};
		if (const float here = height(way); here < 2.0f || here > 5.0f) continue;
		const CFrame upright = scene::UprightOf(way);
		for (int side = 0; side < 8 && up == Vector3{}; ++side) {
			const float angle = 0.785398f * float(side);
			const Vector3 to = upright.VectorToWorldSpace({std::cos(angle), 0.0f, std::sin(angle)});
			const auto along = [&](float metres) {
				return height((way + to * (metres / row.Radius)).Unit());
			};
			if (along(45.0f) < -8.0f && along(60.0f) < -8.0f && along(80.0f) < -6.0f) up = way, seaward = to;
		}
	}
	REQUIRE(up != Vector3{});
	INFO("the shore is at " << up.X << ", " << up.Y << ", " << up.Z);
	world.Stand(CFrame(up * (row.Radius + height(up) + 0.3f)) * scene::UprightOf(up));
	// The ground is there for players alone.
	const Entity player = scene::AddPlayer(world.Store, "Swimmer");
	REQUIRE(scene::AddRosterCharacter(world.Store, player, world.Store.ParentOf(world.Humanoid)));
	world.Run(60);
	CHECK(world.State() == "Idle");
	const auto out = [&] { return (world.Pose().Position - up * row.Radius).Dot(seaward); };
	const auto walk = [&](float side) {
		const Vector3 stands = world.Pose().UpVector();
		world.Step((seaward - stands * seaward.Dot(stands)).Unit() * side);
	};
	for (int tick = 0; tick < 900 && out() < 60.0f; ++tick)
		walk(1.0f);
	CHECK(out() >= 60.0f);
	CHECK(world.State() == "Swimming");
	CHECK(world.Entered == 1);
	CHECK(world.Left == 0);
	world.Run(60);
	CHECK(world.Worst(120) < NEAR);
	for (int tick = 0; tick < 1'500 && out() > 2.0f; ++tick)
		walk(-1.0f);
	CHECK(out() <= 2.0f);
	CHECK(world.Grounded());
	CHECK(world.State() == "Running");
	CHECK(world.Entered == 1);
	CHECK(world.Left == 1);
	INFO(world.Unlike << " ticks unlike the prediction, by " << world.Off << " m");
	CHECK(world.Unlike == 0);
}

TEST_CASE("characters swim the lakes and rivers of a planet", "[game][swimming][planets][rivers]") {
	// Large enough for rivers in which a character cannot stand.
	scene::TerrainPlanet recipe;
	recipe.Seed = 7, recipe.Radius = 2'000'000.0f, recipe.Age = 60.0f, recipe.Plates = 12;
	scene::PlanetBakeOptions options;
	options.Side = 128, options.Samples = 4'000;
	const std::shared_ptr<const scene::PlanetMap> map = scene::BakePlanet(recipe, options);
	recipe.Map = core::Name("test.swimming.planet");
	const std::shared_ptr<const scene::PlanetGround> land = scene::PlanetGround::Make(recipe, map);
	REQUIRE(land != nullptr);
	const scene::PlanetRivers *const rivers = land->AllRivers();
	REQUIRE(rivers != nullptr);

	// The deepest river that is over the sea and in no lake, and the deepest lake a river comes to.
	scene::PlanetPlace inRiver{}, inLake{};
	double riverLevel = 0.0, riverDepth = 0.0, lakeLevel = 0.0, lakeDepth = 0.0;
	scene::PlanetRiver stream;
	for (uint32_t node = 0; node < rivers->Nodes().size(); ++node) {
		const scene::PlanetPlace way = rivers->Nodes()[node].Way;
		if (const scene::PlanetLake lake = land->LakeAt(way); lake.Share >= 1.0f) {
			const double deep = double(lake.Level) - land->HeightAt(way);
			if (deep > lakeDepth && double(lake.Level) > 1.0)
				inLake = way, lakeDepth = deep, lakeLevel = double(lake.Level);
			continue;
		}
		if (rivers->Nodes()[node].Next == scene::PlanetRivers::NOWHERE) continue;
		const scene::PlanetRivers::Point here = rivers->PointsFrom(node)[8];
		scene::PlanetRiver river;
		if (here.Level < 1.0 || land->LakeAt(here.Way).Share > 0.0f || !land->RiverAt(here.Way, 0.0, river))
			continue;
		const double deep = river.Depth;
		if (deep > riverDepth) inRiver = here.Way, riverDepth = deep, riverLevel = here.Level, stream = river;
	}
	INFO(
		"a river " << riverDepth << " m deep, " << stream.Speed << " m/s, a lake " << lakeDepth << " m deep"
	);
	REQUIRE(riverDepth > 4.0);
	REQUIRE(lakeDepth > 8.0);

	for (const bool lake : {true, false}) {
		INFO((lake ? "the lake" : "the river"));
		const scene::PlanetPlace &way = lake ? inLake : inRiver;
		const double out = double(recipe.Radius) + (lake ? lakeLevel : riverLevel);
		SwimWorld world;
		scene::SetPlanetMap(world.Store, recipe.Map, map);
		world.Store.GetMutable<scene::SmoothTerrain>(scene::TerrainInstanceOf(world.Store))->Smooth = true;
		const Entity planet = world.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")));
		scene::TerrainPlanet row = recipe;
		// The world's zero is at the surface there.
		row.Position = {float(-way[0] * out), float(-way[1] * out), float(-way[2] * out)};
		world.Store.Set(planet, row);
		REQUIRE(world.Store.SetParent(planet, scene::TerrainInstanceOf(world.Store)));
		REQUIRE(scene::TerrainSnapshotOf(world.Store).Round != nullptr);
		const Vector3 up{float(way[0]), float(way[1]), float(way[2])};
		world.Stand(CFrame(up * 1.0f) * scene::UprightOf(up));
		world.Run(240);
		CHECK(world.State() == "Swimming");
		CHECK(world.Worst(180) < NEAR);
		const Vector3 begun = world.Pose().Position;
		world.Run(300);
		const Vector3 went = world.Pose().Position - begun;
		if (lake) {
			CHECK(went.Magnitude() < 1.0f);
		} else {
			const Vector3 along{float(stream.Along[0]), float(stream.Along[1]), float(stream.Along[2])};
			INFO("carried " << went.Dot(along) << " m in 5 s");
			CHECK(went.Dot(along) > 0.5f * float(stream.Speed) * 5.0f);
			CHECK(went.Dot(along) < 1.2f * float(stream.Speed) * 5.0f);
		}
		CHECK(world.State() == "Swimming");
		CHECK(world.Entered == 1);
		CHECK(world.Left == 0);
		INFO(world.Unlike << " ticks unlike the prediction, by " << world.Off << " m");
		CHECK(world.Unlike == 0);
	}
}
