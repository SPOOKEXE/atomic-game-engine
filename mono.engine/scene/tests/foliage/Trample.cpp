#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Upright.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/scene/foliage/Trample.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.scene.trample")
TEST_TIER("fast")
TEST_DEPENDS("engine.scene.foliagefield")

using namespace engine;
using Catch::Approx;

namespace {
	constexpr float TICK = 1.0f / 60.0f;

	// A meadow with a trail, and what walks through it.
	struct Meadow {
		ecs::Store Store{"trample"};
		ecs::Entity Species;
		ecs::Entity Log;

		explicit Meadow(float seconds) {
			scene::RegisterSceneClasses();
			const ecs::Entity camera = Store.CreateInstance(scene::CameraClass(), "Camera");
			Store.Set(camera, scene::Transform{});
			Store.SetResource(scene::ActiveCamera{camera});
			const ecs::Entity field = Store.CreateInstance(scene::FoliageFieldClass(), "Meadow");
			Species = Store.CreateInstance(scene::FoliageSpeciesClass(), "Grass");
			Store.SetParent(Species, field);
			scene::FoliageSpecies look = *Store.Get<scene::FoliageSpecies>(Species);
			look.BendStrength = 1.0f;
			look.TrailSeconds = seconds;
			Store.Set(Species, look);
		}

		void Step(int ticks = 1) {
			for (int tick = 0; tick < ticks; ++tick) {
				Store.AdvanceTick(TICK);
				scene::StepTrample(Store);
			}
		}

		const scene::TrampleMemory *Memory() const {
			return Store.Resource<scene::TrampleMemory>();
		}

		// A log of a metre across that lies along Z.
		void AddLog(const core::Vector3 &at) {
			Log = Store.CreateInstance(scene::PartClass(), "Log");
			Store.Set(Log, scene::Transform{core::CFrame(at)});
			Store.Set(Log, scene::Bounds{{0.5f, 0.5f, 2.0f}});
			Store.Set(Log, scene::Collider{});
			Store.Set(Log, scene::Simulated{});
			Store.Set(Log, scene::Motion{});
		}

		void Roll(const core::Vector3 &velocity, int ticks) {
			for (int tick = 0; tick < ticks; ++tick) {
				scene::Transform transform = *Store.Get<scene::Transform>(Log);
				transform.Frame.Position = transform.Frame.Position + velocity * TICK;
				Store.Set(Log, transform);
				scene::Motion motion;
				motion.Linear = velocity;
				Store.Set(Log, motion);
				Step();
			}
			Store.Set(Log, scene::Motion{});
		}
	};
}

TEST_CASE("a way is remembered, rises and is forgotten", "[scene][foliage][trample]") {
	Meadow meadow(10.0f);
	meadow.AddLog({0, 0.5f, 0});
	meadow.Step(10);
	REQUIRE(meadow.Memory() != nullptr);
	// Nothing moved, so nothing was pressed.
	CHECK(meadow.Memory()->Trail.Next == 0);
	CHECK(scene::TrampleAt(meadow.Store, {0, 0, 0}) == 0.0f);

	meadow.Roll({4, 0, 0}, 120);
	const uint64_t pressed = meadow.Memory()->Trail.Next;
	// Eight metres, a strip for every three quarters of one.
	CHECK(pressed >= 8);
	CHECK(pressed <= 14);
	CHECK(scene::TrampleAt(meadow.Store, {4, 0, 0}) > 0.9f);
	// It is as wide as the log is long, and no wider.
	CHECK(scene::TrampleAt(meadow.Store, {4, 0, 1.8f}) > 0.7f);
	CHECK(scene::TrampleAt(meadow.Store, {4, 0, 3.2f}) == 0.0f);
	// A floor above or below it was not walked on.
	CHECK(scene::TrampleAt(meadow.Store, {4, 3, 0}) == 0.0f);
	CHECK(scene::TrampleAt(meadow.Store, {4, -3, 0}) == 0.0f);

	// It lies still: what is left is pressed once, and then nothing more.
	meadow.Step(30);
	const uint64_t rested = meadow.Memory()->Trail.Next;
	CHECK(rested <= pressed + 1);
	meadow.Step(60);
	CHECK(meadow.Memory()->Trail.Next == rested);
	CHECK(scene::TrampleAt(meadow.Store, {4, 0, 0}) > 0.9f);
	meadow.Step(5 * 60);
	const float rising = scene::TrampleAt(meadow.Store, {4, 0, 0});
	CHECK(rising < 0.8f);
	CHECK(rising > 0.1f);
	meadow.Step(5 * 60);
	CHECK(scene::TrampleAt(meadow.Store, {4, 0, 0}) == 0.0f);
	// Worn ways last three times as long, so the strips themselves stay until then.
	meadow.Step(25 * 60);
	CHECK(meadow.Memory()->Trail.First == meadow.Memory()->Trail.Next);

	// Without a trail time nothing is kept.
	scene::FoliageSpecies look = *meadow.Store.Get<scene::FoliageSpecies>(meadow.Species);
	look.TrailSeconds = 0.0f;
	meadow.Store.Set(meadow.Species, look);
	meadow.Step();
	CHECK(meadow.Memory() == nullptr);
	scene::PressTrample(meadow.Store, {0, 0, 0}, 1.0f, 1.0f);
	CHECK(scene::TrampleAt(meadow.Store, {0, 0, 0}) == 0.0f);
}

TEST_CASE("a trail stays where it is when the world's origin moves", "[scene][foliage][trample]") {
	Meadow meadow(60.0f);
	meadow.AddLog({0, 0.5f, 0});
	meadow.Roll({4, 0, 0}, 60);
	const float before = scene::TrampleAt(meadow.Store, {2, 0, 0.3f});
	REQUIRE(before > 0.9f);
	const uint64_t pressed = meadow.Memory()->Trail.Next;

	// The origin goes there and everything that stands gets a smaller place.
	world::WorldOrigin origin = world::WorldOriginOf(meadow.Store);
	origin.Steps = {4, 0, -2};
	const core::Vector3 shift{4 * origin.Step, 0, -2 * origin.Step};
	meadow.Store.SetResource(origin);
	const ecs::Entity eye = meadow.Store.Resource<scene::ActiveCamera>()->Entity;
	meadow.Store.Set(eye, scene::Transform{core::CFrame(core::Vector3{} - shift)});
	scene::Transform transform = *meadow.Store.Get<scene::Transform>(meadow.Log);
	transform.Frame.Position = transform.Frame.Position - shift;
	meadow.Store.Set(meadow.Log, transform);
	meadow.Step(5);
	CHECK(scene::TrampleAt(meadow.Store, core::Vector3{2, 0, 0.3f} - shift) == Approx(before).margin(0.01));
	// The log did not travel, so it left no strip of a kilometre.
	CHECK(meadow.Memory()->Trail.Next <= pressed + 1);

	// Who is set down elsewhere did not walk there.
	transform.Frame.Position = transform.Frame.Position + core::Vector3{30, 0, 0};
	meadow.Store.Set(meadow.Log, transform);
	meadow.Step(30);
	CHECK(scene::TrampleAt(meadow.Store, core::Vector3{15, 0, 0} - shift) == 0.0f);
}

TEST_CASE(
	"scripts press plants, and a client hears of what its server's pressed", "[scene][foliage][trample]"
) {
	Meadow server(20.0f), client(20.0f);
	client.Store.SetAdoptOnly(true);
	server.Step(5);
	client.Step(5);
	scene::PressTrample(server.Store, {5, 0, 5}, 2.0f, 0.5f);
	CHECK(scene::TrampleAt(server.Store, {5, 0, 5}) == Approx(0.5f).margin(0.02));
	server.Step();
	// Its own is not pressed a second time.
	CHECK(server.Memory()->Trail.Next == 1);

	const auto *calls = server.Store.Resource<scene::TrampleCalls>();
	REQUIRE(calls != nullptr);
	client.Store.SetResource(*calls);
	client.Step();
	CHECK(scene::TrampleAt(client.Store, {5, 0, 5}) == Approx(0.5f).margin(0.02));
	client.Step(10);
	CHECK(client.Memory()->Trail.Next == 1);

	// A client's own stays with it.
	scene::PressTrample(client.Store, {-5, 0, 0}, 1.0f, 1.0f);
	CHECK(scene::TrampleAt(client.Store, {-5, 0, 0}) > 0.9f);
	CHECK(client.Store.Resource<scene::TrampleCalls>()->Next == 1);

	// More than the ring holds: the last of them arrive.
	for (int press = 0; press < 50; ++press)
		scene::PressTrample(server.Store, {float(press) * 4.0f, 0, 40}, 1.0f, 1.0f);
	client.Store.SetResource(*server.Store.Resource<scene::TrampleCalls>());
	client.Step();
	CHECK(scene::TrampleAt(client.Store, {4.0f * 49, 0, 40}) > 0.9f);
	CHECK(scene::TrampleAt(client.Store, {4.0f * 2, 0, 40}) == 0.0f);

	// Numbers from a server that are none press nothing.
	scene::TrampleCalls broken = *server.Store.Resource<scene::TrampleCalls>();
	broken.Ring[broken.Next % scene::MAXIMUM_TRAMPLE_CALLS].At[0] = std::nan("");
	++broken.Next;
	client.Store.SetResource(broken);
	const uint64_t before = client.Memory()->Trail.Next;
	client.Step();
	CHECK(client.Memory()->Trail.Next == before);
}

TEST_CASE("a trail is copied by what is new, and its memory is bounded", "[scene][foliage][trample]") {
	scene::TrampleTrail trail, copy;
	trail.World = 7;
	trail.Longest = 100.0f;
	scene::TrampleStamp stamp;
	stamp.Side = 1.0f;
	for (int press = 0; press < 10; ++press) {
		stamp.From[0] = press;
		stamp.Seconds = trail.Seconds = press;
		trail.Press(stamp);
	}
	copy.Follow(trail);
	CHECK(copy.Next == 10);
	CHECK(copy.At(4).From[0] == 4.0);
	CHECK(copy.Any(0.0, 0.5));
	CHECK(copy.Any(8.5, 9.5));
	CHECK_FALSE(copy.Any(9.5, 20.0));
	for (size_t press = 10; press < scene::MAXIMUM_TRAMPLE_STAMPS + 100; ++press) {
		stamp.From[0] = double(press);
		trail.Press(stamp);
	}
	copy.Follow(trail);
	CHECK(copy.Ring.size() == scene::MAXIMUM_TRAMPLE_STAMPS);
	CHECK(copy.First == 100);
	CHECK(copy.At(copy.First).From[0] == 100.0);
	CHECK(copy.At(copy.Next - 1).From[0] == double(scene::MAXIMUM_TRAMPLE_STAMPS + 99));

	// Another world's is taken whole.
	scene::TrampleTrail other;
	other.World = 8;
	other.Longest = 5.0f;
	stamp.From[0] = -1.0;
	other.Press(stamp);
	copy.Follow(other);
	CHECK(copy.Next == 1);
	CHECK(copy.At(0).From[0] == -1.0);
}

TEST_CASE("a press lies along the way and outwards beside it", "[scene][foliage][trample]") {
	scene::TrampleStamp stamp;
	stamp.Way = {1, 0.5f, 0};
	stamp.Side = 0.4f;
	const scene::TramplePress middle = scene::TramplePressOf(stamp, 0.5f, 0.0f);
	CHECK(middle.PushX > 0.95f);
	CHECK(std::abs(middle.PushZ) < 0.01f);
	CHECK(middle.Crush == Approx(1.0f));
	CHECK(middle.Rise == Approx(0.25f));
	const scene::TramplePress beside = scene::TramplePressOf(stamp, 0.5f, 0.6f);
	CHECK(beside.PushZ > 0.3f);
	CHECK(beside.Crush < middle.Crush);
	CHECK(beside.Strength < middle.Strength);
	CHECK(scene::TramplePressOf(stamp, -0.2f, 0.0f).Behind);
	CHECK(scene::TramplePressOf(stamp, 1.2f, 0.0f).Strength == 0.0f);

	// It stands for a third of its time, and longer where many went.
	CHECK(scene::TrampleLeft(3.0f, 10.0f, 0.0f) == 1.0f);
	CHECK(scene::TrampleLeft(6.5f, 10.0f, 0.0f) < 0.7f);
	CHECK(scene::TrampleLeft(10.0f, 10.0f, 0.0f) == 0.0f);
	CHECK(scene::TrampleLeft(10.0f, 10.0f, 1.0f) == 1.0f);
	CHECK(scene::TrampleLeft(0.0f, 0.0f, 0.0f) == 0.0f);
}

TEST_CASE("ways round a planet are kept on every side of it", "[scene][foliage][trample][planets]") {
	const core::Vector3 sides[] = {
		{0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, core::Vector3{-0.5f, 0.3f, 0.7f}.Unit()
	};
	for (const core::Vector3 &up : sides) {
		INFO("at " << up.X << ", " << up.Y << ", " << up.Z);
		Meadow server(20.0f), client(20.0f);
		for (Meadow *const meadow : {&server, &client}) {
			(void)scene::InstallServices(meadow->Store);
			const ecs::Entity planet =
				meadow->Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")));
			scene::TerrainPlanet row;
			row.Radius = 50'000.0f;
			row.Position = up * -row.Radius;
			meadow->Store.Set(planet, row);
			REQUIRE(meadow->Store.SetParent(planet, scene::TerrainInstanceOf(meadow->Store)));
		}
		client.Store.SetAdoptOnly(true);
		// Places as level ground has them.
		const core::CFrame level = scene::UprightOf(up);
		const auto at = [&](float x, float y, float z) { return level.PointToWorldSpace({x, y, z}); };
		const auto trodden = [&](const Meadow &meadow, float x, float y, float z) {
			return scene::TrampleAt(meadow.Store, at(x, y, z));
		};

		// A script's press, on the server and on its client.
		server.Step(5);
		client.Step(5);
		scene::PressTrample(server.Store, at(5, 0, 5), 2.0f, 1.0f);
		const auto *calls = server.Store.Resource<scene::TrampleCalls>();
		REQUIRE(calls != nullptr);
		client.Store.SetResource(*calls);
		client.Step();
		for (const Meadow *const meadow : {&server, &client}) {
			CHECK(trodden(*meadow, 5, 0, 5) > 0.9f);
			CHECK(trodden(*meadow, 6.9f, 0, 5) > 0.7f);
			CHECK(trodden(*meadow, 5, 0, 8) == 0.0f);
			CHECK(trodden(*meadow, 5, 3, 5) == 0.0f);
			CHECK(trodden(*meadow, 5, -3, 5) == 0.0f);
		}

		// A log that rolls, lying across its way, is as wide as it is long.
		server.AddLog({});
		scene::Transform lies{level};
		lies.Frame.Position = at(0, 0.5f, -10);
		server.Store.Set(server.Log, lies);
		server.Roll(level.VectorToWorldSpace({4, 0, 0}), 120);
		CHECK(trodden(server, 4, 0, -10) > 0.9f);
		CHECK(trodden(server, 4, 0, -8.2f) > 0.7f);
		CHECK(trodden(server, 4, 0, -6.8f) == 0.0f);
		CHECK(trodden(server, 4, 3, -10) == 0.0f);

		// Who stands there stands on the ground.
		scene::CharacterDesc desc;
		desc.Frame = core::CFrame(at(-5, 0, 0)) * level;
		const ecs::Entity model = scene::MakeCharacter(server.Store, desc);
		std::vector<scene::TrampleTread> treads;
		scene::CollectTrampleTreads(server.Store, treads);
		const ecs::Entity root = server.Store.Get<scene::Character>(model)->Root;
		const auto own = std::ranges::find(treads, root, &scene::TrampleTread::Source);
		REQUIRE(own != treads.end());
		CHECK((own->Feet - at(-5, 0, 0)).Magnitude() < 0.05f);
	}
}
