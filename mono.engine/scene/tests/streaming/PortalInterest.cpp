// What is asked for behind a wormhole, and when one may be stepped out of.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/streaming/PortalInterest.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

TEST_SUITE_ID("engine.scene.portalinterest")
TEST_DEPENDS("engine.scene.worldstreaming")
TEST_DEPENDS("engine.scene.wormhole")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using namespace engine::scene;
using namespace engine::world;

namespace {
	struct MouthWorld {
		Store World{"Mouths"};
		Entity Workspace;

		MouthWorld() {
			RegisterSceneComponents();
			RegisterSceneClasses();
			Workspace = InstallServices(World);
		}

		Entity Mouth(const std::string &name, Vector3 at, float radius) {
			const Entity mouth = World.CreateInstance(Classes::Find(Name("Wormhole")), name);
			REQUIRE(World.SetParent(mouth, Workspace));
			World.Set(mouth, Transform{CFrame{at}});
			World.GetMutable<Wormhole>(mouth)->Size = {radius, radius, radius};
			return mouth;
		}
		// Two mouths `name`A and `name`B.
		void Pair(const std::string &name, Vector3 from, Vector3 to, float radius = 2.0f, Name far = {}) {
			const Entity a = Mouth(name + "A", from, radius);
			const Entity b = Mouth(name + "B", to, radius);
			World.GetMutable<Wormhole>(a)->Destination = b;
			World.GetMutable<Wormhole>(a)->DestinationWorld = far;
		}
		std::vector<InterestSource> Follow(const InterestSource &root, PortalClosure &closure) {
			std::vector<InterestSource> sources{root};
			AppendPortalInterest(World, StreamingSettings{}, 0, sources, &closure);
			sources.erase(sources.begin());
			return sources;
		}
	};

	InterestSource Eye(Vector3 at, float range) {
		InterestSource eye;
		eye.Kind = InterestKind::Camera;
		eye.Position = at;
		eye.EnterRange = range;
		eye.LeaveRange = range * 1.25f;
		eye.Forward = {0.0f, 0.0f, -1.0f};
		eye.ConeCosine = 0.7f;
		return eye;
	}
}

TEST_CASE("a mouth in view asks for what is left of the range behind it", "[scene][streaming][wormhole]") {
	MouthWorld mouths;
	PortalClosure closure;
	CHECK(mouths.Follow(Eye({}, 100.0f), closure).empty());

	mouths.Pair("Door", {0.0f, 0.0f, -40.0f}, {1000.0f, 0.0f, 0.0f});
	mouths.Pair("Elsewhere", {0.0f, 0.0f, -30.0f}, {2000.0f, 0.0f, 0.0f}, 2.0f, Name("OtherWorld"));
	const auto seen = mouths.Follow(Eye({}, 100.0f), closure);
	REQUIRE(seen.size() == 1);
	CHECK(seen[0].Name == Name("DoorB"));
	CHECK(seen[0].Kind == InterestKind::Portal);
	CHECK(seen[0].Class == CellPriority::PortalView);
	CHECK(seen[0].Needs == CellNeed::Presentation);
	CHECK(seen[0].Position.X == 1000.0f);
	// Forty metres to the mouth, less the three its lens reaches.
	CHECK(seen[0].EnterRange == Catch::Approx(63.0f).margin(0.5));
	CHECK(seen[0].LeaveRange == Catch::Approx(88.0f).margin(0.5));
	CHECK(seen[0].Forward.Z == Catch::Approx(-1.0f));

	// Behind the viewer it is only a guess, and out of range or too small to
	// make out it is nothing.
	InterestSource away = Eye({}, 100.0f);
	away.Forward = {0.0f, 0.0f, 1.0f};
	CHECK(mouths.Follow(away, closure).at(0).Class == CellPriority::Speculative);
	CHECK(mouths.Follow(Eye({}, 30.0f), closure).empty());
	closure = {};
	CHECK(mouths.Follow(Eye({0.0f, 0.0f, 500.0f}, 2'000.0f), closure).empty());
	CHECK(closure.Hidden != 0);

	// Seen from the other world, this one is what is around that mouth.
	std::vector<InterestSource> window;
	AppendWindowInterest(mouths.World, StreamingSettings{}, window);
	REQUIRE(window.size() == 2);
	CHECK(window[0].Position.Z == -30.0f);
	CHECK(window[0].EnterRange == StreamingSettings{}.StreamingRange);
	CHECK(window[1].Name == Name("DoorB"));
	for (const InterestSource &source : window) {
		CHECK(source.Kind == InterestKind::Portal);
		CHECK(source.Class == CellPriority::PortalView);
	}

	// A listener hears nothing through one.
	InterestSource ears = Eye({}, 100.0f);
	ears.Kind = InterestKind::Audio;
	CHECK(mouths.Follow(ears, closure).empty());
}

TEST_CASE("a hall of mouths ends", "[scene][streaming][wormhole]") {
	MouthWorld mouths;
	// Two doors facing each other across a room, and a chain of rooms after.
	mouths.Pair("Loop", {0.0f, 0.0f, -10.0f}, {0.0f, 0.0f, 10.0f}, 4.0f);
	for (int room = 0; room < 6; room++)
		mouths.Pair(
			"Room" + std::to_string(room),
			{1000.0f * static_cast<float>(room), 0.0f, -12.0f},
			{1000.0f * static_cast<float>(room + 1), 0.0f, 0.0f},
			4.0f
		);
	PortalClosure closure;
	const auto seen = mouths.Follow(Eye({}, 400.0f), closure);
	CHECK(closure.Deepest == PORTAL_INTEREST_DEPTH);
	CHECK(closure.Cycles != 0);
	CHECK(seen.size() <= PORTAL_INTEREST_VIEWS);
	CHECK(seen.size() == closure.Views);
	float furthest = 0.0f;
	for (const InterestSource &source : seen) {
		CHECK(source.EnterRange <= 400.0f);
		furthest = std::max(furthest, source.Position.X);
	}
	CHECK(furthest == 1000.0f * static_cast<float>(PORTAL_INTEREST_DEPTH));
	// No mouth is asked about twice.
	for (size_t left = 0; left < seen.size(); left++)
		for (size_t right = left + 1; right < seen.size(); right++)
			CHECK(seen[left].Name != seen[right].Name);
}

TEST_CASE("a body about to go through asks for the floor it lands on", "[scene][streaming][wormhole]") {
	MouthWorld mouths;
	mouths.Pair("Door", {0.0f, 0.0f, -150.0f}, {1000.0f, 0.0f, 0.0f}, 20.0f);
	InterestSource body;
	body.Kind = InterestKind::Character;
	body.Class = CellPriority::Gameplay;
	body.NearRange = 50.0f;
	body.EnterRange = 400.0f;
	body.LeaveRange = 500.0f;
	body.HorizonSeconds = 1.5f;

	PortalClosure closure;
	const auto far = mouths.Follow(body, closure);
	REQUIRE(far.size() == 1);
	CHECK(far[0].Class == CellPriority::PortalView);
	CHECK(far[0].ConeCosine == -1.0f);
	CHECK(Includes(far[0].Needs, CellNeed::Replication));
	CHECK_FALSE(Includes(far[0].Needs, CellNeed::Collision));

	const auto arrivals = [&] {
		size_t count = 0;
		for (const InterestSource &source : mouths.Follow(body, closure))
			if (source.Class == CellPriority::Gameplay && Includes(source.Needs, CellNeed::Collision) &&
				source.Position.X == 1000.0f && source.EnterRange >= StreamingSettings{}.NearRange)
				count++;
		return count;
	};
	CHECK(arrivals() == 0);
	// Close, or so fast that it will be.
	body.Velocity = {0.0f, 0.0f, -90.0f};
	CHECK(arrivals() == 1);
	body.Velocity = {};
	body.Position.Z = -80.0f;
	CHECK(arrivals() == 1);
}

TEST_CASE("a place is ready when everything that reaches it is here", "[scene][streaming][wormhole]") {
	MouthWorld mouths;
	Store &store = mouths.World;
	const Entity service = WorldStreamingServiceOf(store);
	const auto cell = [&](CellCoordinate at, CellPolicy policy) {
		const Entity row = store.CreateInstance(StreamingCellClass(), "Cell");
		REQUIRE(store.SetParent(row, service));
		store.GetMutable<StreamingCellDeclaration>(row)->Coordinate = at;
		store.GetMutable<StreamingCellDeclaration>(row)->Reach = {at, at};
		store.GetMutable<StreamingCellDeclaration>(row)->Policy = policy;
		store.Set(row, CellResidency{});
		return row;
	};
	const Entity here = cell({0, 0, 0}, CellPolicy::Streamed);
	const Entity wide = cell({3, 0, 0}, CellPolicy::Streamed);
	(void)cell({0, 0, 1}, CellPolicy::PresentationOnly);
	const auto become = [&](Entity row, bool live) {
		CellResidency state;
		if (live)
			for (const CellState to :
				 {CellState::Requested, CellState::Preparing, CellState::Staged, CellState::Active})
				REQUIRE(state.Life.Advance(to));
		store.Set(row, state);
	};
	const Vector3 at{10.0f, 10.0f, 250.0f};
	CHECK(IsRegionLoaded(store, at, 5.0f));

	store.GetMutable<StreamingSettings>(service)->Enabled = true;
	CHECK_FALSE(IsRegionLoaded(store, at, 5.0f));
	become(here, true);
	CHECK(IsRegionLoaded(store, at, 20.0f));
	// Something in another cell that stands here too.
	store.GetMutable<StreamingCellDeclaration>(wide)->Reach = {{0, 0, 0}, {3, 0, 0}};
	CHECK_FALSE(IsRegionLoaded(store, at, 5.0f));
	become(wide, true);
	CHECK(IsRegionLoaded(store, at, 5.0f));
}
