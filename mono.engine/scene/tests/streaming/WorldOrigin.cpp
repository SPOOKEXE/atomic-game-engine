// What the scene moves with a world's origin, what it leaves, and what it
// will not let move at all.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/environment/FallHeight.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>
#include <engine/scene/environment/WeatherCompute.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldOrigin.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.scene.streaming.worldorigin")

using namespace engine;
using core::CFrame;
using core::Vector3;
using ecs::Entity;
using world::ShiftWorldOrigin;

namespace {
	struct OriginScene {
		ecs::Store Store{"scene.origin"};
		Entity Workspace;

		OriginScene() {
			scene::RegisterSceneComponents();
			scene::RegisterSceneClasses();
			Workspace = scene::InstallServices(Store);
			Store.SetResource(world::WorldOrigin{});
		}

		Entity Part(const Vector3 &at, Entity parent) {
			const Entity part = Store.CreateInstance(scene::PartClass(), "Part");
			REQUIRE(Store.SetParent(part, parent));
			Store.Set(part, scene::Transform{CFrame(at)});
			return part;
		}

		Vector3 At(Entity entity) const {
			return Store.Get<scene::Transform>(entity)->Frame.Position;
		}
	};
}

TEST_CASE(
	"a shift moves every row in world space and nothing in a space of its own", "[scene][world-origin]"
) {
	OriginScene world;
	ecs::Store &store = world.Store;
	const Vector3 by{-2'048.0f, 0.0f, 1'024.0f};
	const Entity part = world.Part({1.0f, 2.0f, 3.0f}, world.Workspace);

	const Entity water = store.CreateInstance(ecs::Classes::Find(core::Name("SurfaceWetness")));
	REQUIRE(store.SetParent(water, part));
	scene::SurfaceWetnessStrokes strokes;
	strokes.Recent[0].Point = {1.0f, 3.0f, 3.0f};
	strokes.Next = 2;
	store.Set(water, strokes);

	const Entity lattice = store.CreateInstance(scene::ClothLatticeClass());
	store.GetMutable<scene::ClothLattice>(lattice)->Origin = CFrame(Vector3{4.0f, 5.0f, 6.0f});

	// A body a portal carried: the map takes the places it took before.
	scene::PortalTransit transit;
	transit.Frame = CFrame(Vector3{10.0f, 0.0f, 0.0f}) * CFrame::Angles(0.0f, 1.5f, 0.0f);
	transit.Serial = 1;
	store.Set(part, transit);
	const Vector3 landed = transit.Frame.PointToWorldSpace({7.0f, 1.0f, 2.0f});

	scene::WormholeTraveller traveller;
	traveller.Written = traveller.Intended = CFrame(world.At(part));
	store.Set(part, traveller);

	// `gui` registers the real one, which this module does not link.
	if (!ecs::Classes::Find(core::Name("ViewportFrame")).IsValid())
		(void)ecs::Classes::Register("ViewportFrame", ecs::Classes::Find(core::Name("Instance")), {});
	const Entity frame = store.CreateInstance(ecs::Classes::Find(core::Name("ViewportFrame")));
	const Entity model = store.CreateInstance(scene::ModelClass(), "Model");
	REQUIRE(store.SetParent(model, frame));
	const Entity shown = world.Part({0.25f, 0.5f, 0.0f}, model);
	CHECK(scene::HasOwnSpace(store, shown));
	CHECK_FALSE(scene::HasOwnSpace(store, part));

	REQUIRE(ShiftWorldOrigin(store, {2, 0, -1}));
	CHECK(world.At(part) == Vector3{1.0f, 2.0f, 3.0f} + by);
	CHECK(store.Get<scene::SurfaceWetnessStrokes>(water)->Recent[0].Point == Vector3{1.0f, 3.0f, 3.0f} + by);
	CHECK(store.Get<scene::ClothLattice>(lattice)->Origin.Position == Vector3{4.0f, 5.0f, 6.0f} + by);
	const Vector3 lands =
		store.Get<scene::PortalTransit>(part)->Frame.PointToWorldSpace(Vector3{7.0f, 1.0f, 2.0f} + by);
	CHECK((lands - (landed + by)).Magnitude() < 0.01f);
	CHECK(store.Get<scene::WormholeTraveller>(part)->Written.Position == world.At(part));
	CHECK(world.At(shown) == Vector3{0.25f, 0.5f, 0.0f});
}

TEST_CASE("a place left far behind is there to the bit when the origin returns", "[scene][world-origin]") {
	OriginScene world;
	ecs::Store &store = world.Store;
	const Vector3 home{1.0f / 3.0f, 2.7182817f, -0.1f};
	const Entity stays = world.Part(home, world.Workspace);
	const Entity pushed = world.Part(home, world.Workspace);
	store.Set(stays, scene::PreviousTransform{CFrame(home)});

	// 1,000 km out, where a float holds 6 cm.
	REQUIRE(ShiftWorldOrigin(store, {977, 0, 0}));
	REQUIRE(store.Has<world::FarPlace>(stays));
	CHECK(world.At(stays).X + 1'000'448.0f != home.X);
	// One that moved while it was out there goes by where it moved to.
	store.GetMutable<scene::Transform>(pushed)->Frame.Position.X += 64.0f;

	REQUIRE(ShiftWorldOrigin(store, {-400, 0, 3}));
	REQUIRE(ShiftWorldOrigin(store, {-577, 0, -3}));
	CHECK(world.At(stays) == home);
	CHECK(store.Get<scene::PreviousTransform>(stays)->Frame.Position == home);
	CHECK_FALSE(store.Has<world::FarPlace>(stays));
	CHECK((world.At(pushed) - home - Vector3{64.0f, 0.0f, 0.0f}).Magnitude() < 0.07f);
}

TEST_CASE("a world using what no shift moves keeps its origin and says why", "[scene][world-origin]") {
	// Weather is a function of the place.
	{
		OriginScene world;
		const Entity sky = world.Store.CreateInstance(ecs::Classes::Find(core::Name("WeatherCompute")));
		REQUIRE(world.Store.Has<scene::WeatherCompute>(sky));
		CHECK(world::OriginHeldBy(world.Store) == "weather");
		CHECK_FALSE(ShiftWorldOrigin(world.Store, {1, 0, 0}));
		world.Store.Destroy(sky);
		CHECK(ShiftWorldOrigin(world.Store, {1, 0, 0}));
	}
	// Another world holds where this mouth is, and this one holds where the
	// other's is.
	{
		OriginScene world;
		const Entity mouth = world.Store.CreateInstance(ecs::Classes::Find(core::Name("Wormhole")));
		CHECK(world::OriginHeldBy(world.Store).empty());
		world.Store.GetMutable<scene::Wormhole>(mouth)->DestinationWorld = core::Name("elsewhere");
		CHECK(world::OriginHeldBy(world.Store) == "a wormhole to another world");
	}
	// A model in storage is cloned as it stands, so it may not be left where
	// its parts stop fitting each other.
	{
		OriginScene world;
		const Entity storage =
			world.Store.CreateInstance(ecs::Classes::Find(core::Name("Folder")), "Storage");
		const Entity model = world.Store.CreateInstance(scene::ModelClass(), "Template");
		REQUIRE(world.Store.SetParent(model, storage));
		const Entity part = world.Part({0.0f, 1.0f, 0.0f}, model);
		scene::SyncWorldMembership(world.Store);
		REQUIRE(world.Store.Has<scene::OutsideWorld>(part));
		CHECK(ShiftWorldOrigin(world.Store, {3, 0, 0}));
		CHECK(world::OriginHeldBy(world.Store).empty());
		CHECK(ShiftWorldOrigin(world.Store, {3, 0, 0}));
		CHECK(world::OriginHeldBy(world.Store) == "a far model outside the world");
		CHECK_FALSE(ShiftWorldOrigin(world.Store, {1, 0, 0}));
	}
}

TEST_CASE("instances written under another origin come back to their place", "[scene][world-origin]") {
	OriginScene world;
	const Entity model = world.Store.CreateInstance(scene::ModelClass(), "Model");
	REQUIRE(world.Store.SetParent(model, world.Workspace));
	const Entity part = world.Part({3.0f, 0.0f, 0.0f}, model);
	const Entity other = world.Part({5.0f, 0.0f, 0.0f}, world.Workspace);
	REQUIRE(ShiftWorldOrigin(world.Store, {1, 0, 0}));
	world.Store.GetMutable<scene::Transform>(part)->Frame.Position = {3.0f, 0.0f, 0.0f};
	const std::array roots{model};
	scene::MoveToWorldOrigin(world.Store, roots, {});
	CHECK(world.At(part) == Vector3{-1'021.0f, 0.0f, 0.0f});
	CHECK(world.At(other) == Vector3{-1'019.0f, 0.0f, 0.0f});
}

TEST_CASE("a player who falls without end is told as a fall, not as a far place", "[scene][world-origin]") {
	OriginScene world;
	ecs::Store &store = world.Store;
	const auto stand = [&](const char *name) {
		const Entity player = scene::AddPlayer(store, name);
		const Entity body = scene::LoadCharacter(store, player, CFrame(Vector3{0.0f, 5.0f, 0.0f}));
		REQUIRE(body != ecs::NULL_ENTITY);
		return *store.Get<scene::Character>(body);
	};
	const scene::Character ada = stand("Ada");
	(void)stand("Bea");
	const auto advises = [&](const char *words) {
		return scene::OriginAdviceOf(store).find(words) != std::string::npos;
	};
	const auto drop = [&](double height) {
		store.GetMutable<scene::Transform>(ada.Root)->Frame.Position =
			world::LocalPositionOf(store, world::WorldPoint{0.0, height, 0.0});
	};

	drop(-8'000.0);
	CHECK(scene::OriginAdviceOf(store).empty());
	// Bea is far above by now, and a portal between the two would be bad advice.
	drop(-8'900.0);
	CHECK(advises("fallen 8.9 km below"));
	CHECK(advises("Workspace.FallenPartsDestroyHeight"));
	CHECK_FALSE(advises("portal"));

	// An origin that goes along does not end the fall.
	const Entity service = scene::WorldStreamingServiceOf(store);
	const float distance = 2'048.0f;
	REQUIRE(store.SetProperty(service, core::Name("OriginDistance"), &distance, sizeof(distance)));
	drop(-40'000.0);
	REQUIRE(ShiftWorldOrigin(store, {0, -39, 0}));
	CHECK(advises("fallen 40.0 km below"));

	// Whoever stands down there is only far away.
	store.GetMutable<scene::Humanoid>(ada.Humanoid)->Grounded = true;
	CHECK_FALSE(advises("fallen"));
	CHECK(advises("players in one world are 40.0 km apart"));
	store.GetMutable<scene::Humanoid>(ada.Humanoid)->Grounded = false;
	CHECK(advises("fallen"));

	// A world that ends falls has nothing to be told about them.
	store.SetResource(scene::FallHeight{-500.0f});
	CHECK_FALSE(advises("fallen"));
}

TEST_CASE("the origin follows everybody while one origin serves them", "[scene][world-origin]") {
	OriginScene world;
	ecs::Store &store = world.Store;
	const auto stand = [&](const char *name, float x) {
		const Entity player = scene::AddPlayer(store, name);
		const Entity body = scene::LoadCharacter(store, player, CFrame(Vector3{x, 5.0f, 0.0f}));
		REQUIRE(body != ecs::NULL_ENTITY);
		return store.Get<scene::Character>(body)->Root;
	};
	const auto put = [&](Entity root, double x) {
		store.GetMutable<scene::Transform>(root)->Frame.Position =
			world::LocalPositionOf(store, world::WorldPoint{x, 5.0, 0.0});
	};
	const auto steps = [&] { return world::WorldOriginOf(store).Steps[0]; };
	const Entity ada = stand("Ada", 0.0f);

	// Nobody asked for it.
	put(ada, 5'000.0);
	CHECK_FALSE(scene::FollowWorldOrigin(store));
	CHECK(scene::OriginAdviceOf(store).empty());
	put(ada, 30'000.0);
	CHECK(scene::OriginAdviceOf(store).find("30.0 km from the world's origin") != std::string::npos);

	// The author's distance, with less than a step counting as one.
	const Entity service = scene::WorldStreamingServiceOf(store);
	const float distance = 10.0f;
	REQUIRE(store.SetProperty(service, core::Name("OriginDistance"), &distance, sizeof(distance)));
	put(ada, 1'000.0);
	CHECK_FALSE(scene::FollowWorldOrigin(store));
	put(ada, 30'000.0);
	CHECK(scene::FollowWorldOrigin(store));
	CHECK(steps() == 29);
	CHECK(scene::OriginAdviceOf(store).empty());
	CHECK(world::WorldPointOf(store, world.At(ada)).X == 30'000.0);

	// A lease is not a player, so it does not pull.
	scene::StreamingLease lease;
	lease.Centre = {-60'000.0f, 0.0f, 0.0f};
	lease.HalfExtent = {1.0f, 1.0f, 1.0f};
	REQUIRE(scene::TakeStreamingLease(store, lease, 600.0f) != 0);
	CHECK_FALSE(scene::FollowWorldOrigin(store));

	// Two together take it along. One who stays behind keeps it, and the host
	// is told that one world is too wide for them.
	const Entity bea = stand("Bea", 0.0f);
	put(ada, 60'000.0);
	put(bea, 63'000.0);
	CHECK(scene::FollowWorldOrigin(store));
	CHECK(steps() == 60);
	CHECK(scene::OriginAdviceOf(store).empty());
	put(bea, 100'000.0);
	CHECK_FALSE(scene::FollowWorldOrigin(store));
	CHECK(world::WorldOriginOf(store).Spread == 20'000.0f);
	const std::string advice = scene::OriginAdviceOf(store);
	CHECK(advice.find("players in one world are 40.0 km apart") != std::string::npos);
	CHECK(advice.find("portal") != std::string::npos);

	// A reader that keeps positions is told once what to add.
	world::WorldPoint seen = world::WorldPointOf(store, {});
	CHECK_FALSE(world::OriginMoveSince(store, seen));
	REQUIRE(ShiftWorldOrigin(store, {2, 0, -1}));
	REQUIRE(ShiftWorldOrigin(store, {1, 0, 0}));
	CHECK(world::OriginMoveSince(store, seen) == Vector3{-3'072.0f, 0.0f, 1'024.0f});
	CHECK_FALSE(world::OriginMoveSince(store, seen));
}

TEST_CASE("on a planet the origin follows by itself, also an eye that flies free", "[scene][world-origin]") {
	OriginScene world;
	ecs::Store &store = world.Store;
	const Entity player = scene::AddPlayer(store, "Ada", true, 1);
	const Entity body = scene::LoadCharacter(store, player, CFrame(Vector3{0.0f, 5.0f, 0.0f}));
	REQUIRE(body != ecs::NULL_ENTITY);
	const Entity ada = store.Get<scene::Character>(body)->Root;
	const Entity camera = store.CreateInstance(ecs::Classes::Find(core::Name("Camera")));
	REQUIRE(store.SetParent(camera, world.Workspace));
	store.SetResource(scene::ActiveCamera{camera});
	const auto put = [&](Entity thing, const world::WorldPoint &at) {
		store.Set(thing, scene::Transform{CFrame(world::LocalPositionOf(store, at))});
	};
	const auto steps = [&] { return world::WorldOriginOf(store).Steps; };
	using Steps = std::array<int64_t, 3>;

	// A flat world goes on as it was: nobody asked.
	put(ada, {30'000.0, 5.0, 0.0});
	put(camera, {30'000.0, 9.0, 0.0});
	CHECK_FALSE(scene::FollowWorldOrigin(store));

	const Entity planet = store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")));
	REQUIRE(store.SetParent(planet, scene::TerrainInstanceOf(store)));
	CHECK(scene::FollowWorldOrigin(store));
	CHECK(steps() == Steps{29, 0, 0});
	put(ada, {31'000.0, 5.0, 0.0});
	put(camera, {31'000.0, 9.0, 0.0});
	CHECK_FALSE(scene::FollowWorldOrigin(store));

	// From orbit the eye has it, and the body it left gets its place back to the bit.
	const Vector3 stood = world.At(ada);
	put(camera, {31'000.0, 500'000.0, 0.0});
	CHECK(scene::FollowWorldOrigin(store));
	CHECK(steps() == Steps{30, 488, 0});
	CHECK(std::abs(world.At(camera).Y) <= 512.0f);
	put(camera, {31'000.0, 9.0, 0.0});
	CHECK(scene::FollowWorldOrigin(store));
	CHECK(steps() == Steps{30, 0, 0});
	CHECK(world.At(ada) == stood - Vector3{1'024.0f, 0.0f, 0.0f});

	// A host that tells where its clients look from: those eyes count, and not this camera. Two that
	// are far apart leave the origin with the body.
	store.SetResource(scene::OriginOnlookers{{{31'000.0, -500'000.0, 0.0}}});
	CHECK(scene::FollowWorldOrigin(store));
	CHECK(steps() == Steps{30, -488, 0});
	store.SetResource(scene::OriginOnlookers{{{31'000.0, -500'000.0, 0.0}, {31'000.0, 500'000.0, 0.0}}});
	CHECK(scene::FollowWorldOrigin(store));
	CHECK(steps() == Steps{30, 0, 0});
	store.SetResource(scene::OriginOnlookers{});
	CHECK_FALSE(scene::FollowWorldOrigin(store));

	// With a second player the bodies have it, wherever this machine looks from.
	const Entity other = scene::AddPlayer(store, "Bea");
	const Entity second = scene::LoadCharacter(store, other, CFrame(world.At(ada)));
	REQUIRE(second != ecs::NULL_ENTITY);
	put(camera, {31'000.0, 500'000.0, 0.0});
	CHECK_FALSE(scene::FollowWorldOrigin(store));
	store.DestroyInstance(other);
	store.DestroyInstance(second);

	// What cannot move is named, with what to do, sooner than in a flat world.
	const Entity sky = store.CreateInstance(ecs::Classes::Find(core::Name("WeatherCompute")));
	put(ada, {40'000.0, 5.0, 0.0});
	put(camera, {40'000.0, 9.0, 0.0});
	CHECK_FALSE(scene::FollowWorldOrigin(store));
	CHECK(steps() == Steps{30, 0, 0});
	const std::string advice = scene::OriginAdviceOf(store);
	CHECK(advice.find("which weather keeps where it is") != std::string::npos);
	CHECK(advice.find("Take weather out of this world") != std::string::npos);
	store.Destroy(sky);
	CHECK(scene::FollowWorldOrigin(store));
	CHECK(scene::OriginAdviceOf(store).empty());

	// Falling past a planet is counted from its ground, and flying over it is no fall.
	put(ada, {40'000.0, 50'000.0, 0.0});
	put(camera, {40'000.0, 50'000.0, 0.0});
	CHECK(scene::FollowWorldOrigin(store));
	CHECK(scene::OriginAdviceOf(store).empty());
	put(ada, {40'000.0, -20'000.0, 0.0});
	CHECK(scene::OriginAdviceOf(store).find("below the zero height of a planet") != std::string::npos);
}
