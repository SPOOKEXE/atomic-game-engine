// Travelling through a wormhole, end to end: a body rolled into a shipped
// demo's doorway comes out where that doorway leads, a body carried between
// worlds arrives in the next one at its old speed, and an eye flown through a
// mouth on a device draws every frame on the way with no pop.
//
// Every same-world traversal runs at 30, 60, 144 and 240 ticks a second.

#include "../WormholeGpuFixture.hpp"
#include "WormholeScene.hpp"

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/testing/JoiningThread.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <iostream>
#include <memory>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.e2e.wormholetravel")
TEST_TIER("e2e")
TEST_DEPENDS("engine.examples.scene")
TEST_DEPENDS("engine.physics.wormholes")
TEST_DEPENDS("engine.render.wormholegpu")

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

namespace {
	// One ball rolled into a demo: where it starts, its velocity, and the box
	// (low and high corners, X and Z) it must be in once its demo has run.
	struct Shot {
		const char *Name;
		core::Vector3 Start;
		core::Vector3 Velocity;
		core::Vector3 Low;
		core::Vector3 High;
	};

	// A demo, the wormhole pairs it resolves, and shots rolled together for
	// `Seconds`, colliding with the scene when `Collide` is set.
	struct DemoRun {
		const char *Scene;
		size_t Pairs;
		float Seconds;
		std::vector<Shot> Shots;
		bool Collide = false;
	};

	double WorkspaceNumber(const ecs::Store &store, const std::string &name) {
		ecs::AttributeValue value;
		if (!ecs::GetAttribute(store, scene::WorkspaceOf(store), core::Name(name), value)) return -1.0;
		if (value.Type == ecs::PropertyType::Double) return value.Double;
		if (value.Type == ecs::PropertyType::Int64) return double(value.Int64);
		if (value.Type == ecs::PropertyType::Int32) return double(value.Int32);
		return -1.0;
	}

	// The same orientation, either sign of the quaternion.
	bool SameRotation(const core::CFrame &left, const core::CFrame &right) {
		return std::abs(glm::dot(left.Rotation(), right.Rotation())) > 0.9999f;
	}
}

TEST_CASE("a ball rolled into each demo doorway comes out where it leads", "[render][wormhole][e2e]") {
	const StagedAssets assets;
	const std::vector<DemoRun> runs{
		// Doors lead along -Z (hub, shed) or -X (hallway); each ball keeps going.
		{"WormholeDoors.luau",
		 5,
		 2.0f,
		 {
			 {"SquareBall", {-20, 3.75f, 10}, {0, 0, -20}, {2475, 0, -150}, {2525, 10, -2.5f}},
			 {"CircleBall", {0, 3.75f, 10}, {0, 0, -20}, {2475, 0, 350}, {2525, 10, 497.5f}},
			 {"TriangleBall", {20, 3.0f, 10}, {0, 0, -20}, {2475, 0, 850}, {2525, 10, 997.5f}},
			 {"ShedBall", {-60, 3.75f, 55}, {0, 0, -20}, {4975, 0, -100}, {5025, 10, -2.5f}},
			 {"HallwayBall", {87.5f, 3.75f, 60}, {-20, 0, 0}, {7475, 0, -5}, {7497.5f, 10, 5}},
		 },
		 true},
		// Into the long corridor's north mouth at z = 16, out of the short
		// corridor's north mouth at x = 20 and z = 2, still heading south.
		{"Hallway.luau", 2, 0.75f, {{"Corridor", {-20, 3, 20}, {0, 0, -8}, {19, 0, -1.5f}, {21, 0, 1.5f}}}},
		// The long tunnel's skip doorway at z = 14 comes out at z = -14.
		{"Tunnels.luau", 3, 1.25f, {{"Skip", {-20, 3, 22}, {0, 0, -8}, {-21, 0, -17}, {-19, 0, -14}}}},
		// The short tunnel's doorway at z = 1 comes out of the interior's at z = 13.
		{"Tunnels.luau", 3, 1.5f, {{"Interior", {20, 3, 6}, {0, 0, -8}, {-1, 0, 4}, {1, 0, 8}}}},
		// The garden's west wall at x = 0 is the hall's south wall at z = 0: a
		// quarter turn, and the wall's middle lands on the wall's middle.
		{"Portals-1-world.luau", 1, 2.0f, {{"Garden", {10, 3, 20}, {-8, 0, 0}, {-21, 0, -8}, {-19, 0, -4}}}},
		// Exhibit 1's mouth at the origin opens onto its short passage 500 away.
		{"NonEuclidean.luau", 13, 1.0f, {{"Exhibit", {0, 3, 4}, {0, 0, -8}, {-1, 0, -506}, {1, 0, -502}}}},
	};
	// Every demo at one rate, and the WormholeBalls demo, which fires its own
	// balls under gravity for 14 seconds.
	struct RateRuns {
		std::vector<std::unique_ptr<WormholeDemo>> Demos;
		std::vector<std::vector<ecs::Entity>> Balls;
		ecs::Store Barrage{"wormhole.balls"};
		ecs::Scheduler BarrageSystems;
	};
	std::array<RateRuns, RATES.size()> all;
	for (size_t index = 0; index < RATES.size(); ++index) {
		const int rate = RATES[index];
		RateRuns &at = all[index];
		for (const DemoRun &run : runs) {
			INFO(run.Scene << " at " << rate << " frames a second");
			WormholeDemo &demo = *at.Demos.emplace_back(std::make_unique<WormholeDemo>(run.Scene, rate));
			CHECK(demo.Pairs() == run.Pairs);
			std::vector<ecs::Entity> &balls = at.Balls.emplace_back();
			for (const Shot &shot : run.Shots)
				balls.push_back(demo.Ball(shot.Name, shot.Start, shot.Velocity, run.Collide));
		}
		physics::PreparePhysicsWorld(at.Barrage);
		physics::RegisterPhysicsSystems(at.BarrageSystems);
		physics::RegisterWormholeSystems(at.BarrageSystems);
		std::string failure;
		const bool loaded = examples::LoadScene(
			at.Barrage, at.BarrageSystems, examples::ExamplePath("WormholeBalls.luau"), failure
		);
		INFO(failure);
		REQUIRE(loaded);
	}

	// No world is shared between rates, so each rate steps on its own thread.
	{
		std::vector<engine::testing::JoiningThread> workers;
		for (size_t index = 0; index < RATES.size(); ++index)
			workers.emplace_back([&runs, &at = all[index], rate = RATES[index]] {
				for (size_t demo = 0; demo < runs.size(); ++demo) {
					at.Demos[demo]->Store.BindToCallingThread();
					at.Demos[demo]->Run(runs[demo].Seconds);
				}
				at.Barrage.BindToCallingThread();
				for (int tick = 0; tick < rate * 14; ++tick)
					at.BarrageSystems.Tick(at.Barrage, 1.0f / float(rate));
			});
	}

	for (size_t rateIndex = 0; rateIndex < RATES.size(); ++rateIndex) {
		const int rate = RATES[rateIndex];
		RateRuns &at = all[rateIndex];
		at.Barrage.BindToCallingThread();
		for (const auto &demo : at.Demos)
			demo->Store.BindToCallingThread();
		for (size_t runIndex = 0; runIndex < runs.size(); ++runIndex) {
			const DemoRun &run = runs[runIndex];
			const WormholeDemo &demo = *at.Demos[runIndex];
			INFO(run.Scene << " at " << rate << " frames a second");
			for (size_t index = 0; index < run.Shots.size(); ++index) {
				const Shot &shot = run.Shots[index];
				const ecs::Entity ball = at.Balls[runIndex][index];
				const core::Vector3 end = demo.At(ball);
				INFO(shot.Name << " at " << end.X << ", " << end.Y << ", " << end.Z);
				CHECK_FALSE(demo.Store.Has<scene::WormholeRider>(ball));
				CHECK(end.X >= shot.Low.X);
				CHECK(end.X <= shot.High.X);
				CHECK(end.Z >= shot.Low.Z);
				CHECK(end.Z <= shot.High.Z);
			}
		}

		// Every shape lets the barrage through, and every doorway's frame
		// turns its frame shots (2 to 40 studs a second) away without one
		// leaking past.
		INFO("WormholeBalls.luau at " << rate << " frames a second");
		for (const std::string_view shape : {"Sphere", "Disc", "Box", "Prism", "Torus", "Cylinder"}) {
			INFO(shape);
			const std::string name(shape);
			CHECK(WorkspaceNumber(at.Barrage, "Arrived" + name) >= 15.0);
			CHECK(WorkspaceNumber(at.Barrage, "Leaked" + name) == 0.0);
			const bool framed = shape == "Disc" || shape == "Box" || shape == "Prism";
			if (framed)
				CHECK(WorkspaceNumber(at.Barrage, "Bounced" + name) >= 2.0);
			else
				CHECK(WorkspaceNumber(at.Barrage, "Bounced" + name) == 0.0);
		}
	}
}

TEST_CASE(
	"a doorway between worlds pairs with its partner and carries a ball across", "[render][wormhole][e2e]"
) {
	const StagedAssets assets;

	// Two-world scenes: each real mouth names the other world, and its
	// stand-in sits exactly on the other world's real mouth.
	struct Pairing {
		const char *Scene;
		std::array<core::Name, 2> Worlds;
	};
	for (const Pairing &row : {
			 Pairing{"WormholeWorlds.luau", {core::Name("wormhole.near"), core::Name("wormhole.far")}},
			 Pairing{"CrossWorldSeam.luau", {core::Name("client.world"), core::Name("client.world.1")}},
			 Pairing{
				 "ImmersivePortals.luau",
				 {core::Name("immersive-portals-demo-1"), core::Name("immersive-portals-demo-2")}
			 },
		 }) {
		CAPTURE(row.Scene);
		world::Universe worlds;
		std::array<scene::WormholeRoute, 2> routes;
		for (size_t index = 0; index < row.Worlds.size(); ++index) {
			const auto id = worlds.Create({.Name = row.Worlds[index]});
			REQUIRE(id.IsValid());
			worlds.Enter(id, [&](ecs::Store &store, ecs::Scheduler &systems) {
				std::string failure;
				const bool loaded =
					examples::LoadScene(store, systems, examples::ExamplePath(row.Scene), failure);
				INFO(failure);
				REQUIRE(loaded);
				std::vector<scene::WormholeRoute> found;
				scene::GatherWormholeRoutes(store, found);
				REQUIRE(found.size() == 1);
				routes[index] = found.front();
			});
		}
		for (size_t index = 0; index < routes.size(); ++index) {
			CAPTURE(index);
			CHECK(routes[index].DestinationWorld == row.Worlds[1 - index]);
			CHECK(
				(routes[index].StandInFrame.Position - routes[1 - index].MouthFrame.Position).Magnitude() <
				1e-4f
			);
			CHECK(routes[index].Reach > 0.0f);
		}
	}

	// WormholeHub.luau as each of its four worlds, under the client's and the
	// server's names: three gates a world, each naming one of the others with
	// its stand-in on the partner's mouth, and no two mouths in one place.
	const std::array<const char *, 4> clientNames{
		"client.world", "client.world.1", "client.world.2", "client.world.3"
	};
	const std::array<const char *, 4> serverNames{"hub.meadow", "hub.dunes", "hub.lagoon", "hub.starfield"};
	for (const auto &names : {clientNames, serverNames}) {
		CAPTURE(names[0]);
		std::array<std::unique_ptr<WormholeDemo>, 4> hub;
		std::array<std::vector<scene::WormholeRoute>, 4> routes;
		for (size_t index = 0; index < hub.size(); ++index) {
			hub[index] = std::make_unique<WormholeDemo>("WormholeHub.luau", 60, names[index]);
			scene::GatherWormholeRoutes(hub[index]->Store, routes[index]);
			CAPTURE(index);
			REQUIRE(routes[index].size() == 3);
		}
		const auto leads = [&](size_t world, size_t destination) -> const scene::WormholeRoute * {
			for (const auto &route : routes[world])
				if (route.DestinationWorld == core::Name(names[destination])) return &route;
			return nullptr;
		};
		std::vector<core::Vector3> mouths;
		for (size_t from = 0; from < hub.size(); ++from) {
			for (size_t to = 0; to < hub.size(); ++to) {
				if (from == to) continue;
				CAPTURE(from, to);
				const scene::WormholeRoute *out = leads(from, to);
				const scene::WormholeRoute *back = leads(to, from);
				REQUIRE(out != nullptr);
				REQUIRE(back != nullptr);
				CHECK((out->StandInFrame.Position - back->MouthFrame.Position).Magnitude() < 1e-4f);
				CHECK(SameRotation(out->StandInFrame, back->MouthFrame));
				CHECK(out->Reach > 0.0f);
				mouths.push_back(out->MouthFrame.Position);
			}
		}
		for (size_t left = 0; left < mouths.size(); ++left)
			for (size_t right = left + 1; right < mouths.size(); ++right)
				CHECK((mouths[left] - mouths[right]).Magnitude() > 10.0f);
	}

	// A ball through the meadow's dunes gate, at z = 16 looking out along +Z.
	// It reaches the mouth in three quarters of a second and is held at the
	// far edge of the throat for the dunes to finish.
	WormholeDemo meadow("WormholeHub.luau", 60, clientNames[0]);
	WormholeDemo dunes("WormholeHub.luau", 60, clientNames[1]);
	const ecs::Entity ball = meadow.Ball("Traveller", {0.3f, 3.0f, 10.0f}, {0.0f, 0.0f, 8.0f}, false, 0.4f);
	meadow.Run(1.5);
	REQUIRE(meadow.Store.Has<scene::WormholeRider>(ball));
	scene::WormholeCarry carry;
	REQUIRE(scene::CaptureWormholeCarry(meadow.Store, ball, carry));
	const ecs::Entity arrival = dunes.Ball("Arrival", {0.0f, 50.0f, 0.0f}, {}, false, 0.4f);
	REQUIRE(scene::AdmitWormholeCarry(dunes.Store, arrival, carry, core::Name(clientNames[0])));
	// The dunes' gate to the meadow is at x = 16 on the island 100 below,
	// looking in along -X: the ball rolls on into the plaza at its old speed.
	dunes.Run(0.5);
	CHECK_FALSE(dunes.Store.Has<scene::WormholeRider>(arrival));
	const core::Vector3 first = dunes.At(arrival);
	dunes.Run(0.5);
	const core::Vector3 second = dunes.At(arrival);
	INFO("arrived at " << first.X << ", " << first.Y << ", " << first.Z);
	CHECK(first.X < 16.0f);
	CHECK(first.X > 8.0f);
	CHECK(std::abs(first.Y - (-97.0f)) < 0.5f);
	CHECK(std::abs(first.Z) < 1.0f);
	// Heading and momentum carried: 8 a second along -X.
	CHECK(std::abs((first.X - second.X) - 4.0f) < 0.5f);
	CHECK(std::abs(second.Z - first.Z) < 0.1f);

	// The worlds a traveller arrives in are alive: each hub world's landmark
	// turns and its rover rolls under its own sky and bloom.
	for (const char *name : clientNames) {
		CAPTURE(name);
		WormholeDemo world("WormholeHub.luau", 60, name);
		const auto find = [&](const char *folder, const char *child) {
			const ecs::Entity parent = world.Store.FindFirstChild(scene::WorkspaceOf(world.Store), folder);
			return parent == ecs::NULL_ENTITY ? ecs::NULL_ENTITY : world.Store.FindFirstChild(parent, child);
		};
		const ecs::Entity spinner = find("Landmark", "Spinner");
		const ecs::Entity rover = find("Landmark", "Rover");
		REQUIRE(spinner != ecs::NULL_ENTITY);
		REQUIRE(rover != ecs::NULL_ENTITY);
		REQUIRE(world.Runtime->Run(
			"local Lighting = game:GetService('Lighting') "
			"assert(Lighting:FindFirstChildWhichIsA('SkyboxCompute'), 'no sky') "
			"assert(Lighting:FindFirstChildWhichIsA('BloomEffect'), 'no bloom')"
		));
		world.Run(0.1);
		const core::CFrame spinStart = world.Store.Get<scene::Transform>(spinner)->Frame;
		const core::Vector3 roverStart = world.At(rover);
		world.Run(1.0);
		CHECK(!SameRotation(spinStart, world.Store.Get<scene::Transform>(spinner)->Frame));
		CHECK((world.At(rover) - roverStart).Magnitude() > 2.0f);
	}
}

// Three eyes flown through mouths on one device, two seconds each at 3 m/s
// from 3 m in front of mouth A to 3 m past mouth B:
// - stepped by the CPU library through every shape, against card walls;
// - Studio's free camera carried by `physics::RideFreeEye`, the panel handing
//   the renderer `WormholeEyeOf` its ride, in closed rooms where a black pixel
//   can only be a fault;
// - a third-person camera whose arm sweeps through a doorway while its
//   subject never does, carried by `physics::TraverseWormholeCameras`.
// A pop is a frame change much larger than both of its neighbours.
TEST_CASE("an eye flown through a mouth draws every frame with no pop", "[render][gpu][wormhole][e2e][.]") {
	test_support::WormholeSynchronousBake.Arm();
	struct Reset {
		~Reset() {
			test_support::WormholeSynchronousBake.Disarm();
		}
	} reset;
	WormholeDevice device;

	// A grid of coloured cards on a wall ahead of each mouth, facing it, so
	// any jump in the picture shows as a large change in many pixels.
	std::vector<scene::DrawInstance> walls;
	for (int world = 0; world < 2; ++world) {
		for (int row = -3; row <= 3; ++row) {
			for (int column = -3; column <= 3; ++column) {
				scene::DrawInstance tile;
				tile.Source = 100 + walls.size();
				tile.Mesh = device.Card;
				tile.Frame = core::CFrame(
					core::Vector3{float(world * 200 + column * 3), float(row * 3), 12.0f},
					glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0, 1, 0))
				);
				tile.HalfExtent = {1.5f, 1.5f, 0.01f};
				const float hue = float((row + 3) * 7 + column + 3) / 49.0f;
				tile.Tint = {0.2f + 0.8f * hue, 0.2f + 0.8f * (1.0f - hue), world == 0 ? 0.9f : 0.1f};
				tile.CastShadow = false;
				walls.push_back(tile);
			}
		}
	}
	constexpr uint32_t SIDE = 64;
	SceneTarget target{SIDE, SIDE};
	uint64_t world = 4340;

	// A frame's change scales with its length, so the noise floor does too.
	const auto floorAt = [](int rate) { return FLIGHT_POP_FLOOR * 60.0 / rate; };

	View view;
	view.WorldName = core::Name("wormhole.e2e.travel.library");
	view.Pipeline = device.Pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.2f;
	view.Camera.NearPlane = 0.02f;
	view.Camera.FarPlane = 400.0f;
	view.Instances = std::span(walls);
	view.OverrideLighting = true;

	// Shape by shape, so the sphere's flights follow each other and its lens
	// table, dropped after two idle seconds, is baked once for all of them.
	for (const ShapeCase &shapeCase : CASES) {
		const std::string_view name = shapeCase.Name;
		if (name == "studio-disc") continue;
		for (const int rate : RATES) {
			INFO("library eye through " << shapeCase.Name << " at " << rate << " FPS");
			view.World = ++world;
			scene::WormholeState pair;
			pair.FrameB = core::CFrame{core::Vector3{200.0f, 0.0f, 0.0f}};
			pair.EntityA = 1;
			pair.EntityB = 2;
			pair.Size = shapeCase.Size;
			pair.Depth = shapeCase.Depth;
			pair.Squash = shapeCase.Squash;
			pair.Softness = shapeCase.Softness;
			pair.Shape = shapeCase.Shape;
			view.Lighting.Wormholes[0] = pair;
			view.Lighting.WormholeCount = 1;
			const wormhole::WormholeShape shape = wormhole::Sanitized(LibraryShapeOf(shapeCase));
			const bool torus = shape.Kind == wormhole::ShapeKind::Torus;
			EyeFlight flight{
				.Shape = shape,
				.MouthB = pair.FrameB.Position,
				.Position = {torus ? shape.Size.X : 0.0, 0.05, -3.0},
				.Velocity = {0.0, 0.0, 3.0},
				.Rider = std::nullopt,
				.Axes = {},
			};
			std::vector<glm::vec4> previous;
			std::vector<double> changes;
			bool rode = false;
			for (int frame = 0; frame < 2 * rate; ++frame) {
				REQUIRE(flight.Step(1.0 / rate));
				rode = rode || flight.Rider.has_value();
				flight.Fill(view);
				view.Damage.Scene = true;
				OverlayImage overlay;
				(void)device.Fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
				std::vector<glm::vec4> pixels = CaptureHalf(device.Fixture.Render, OUTPUT, SIDE, SIDE);
				if (!previous.empty()) changes.push_back(MeanChange(pixels, previous));
				previous = std::move(pixels);
			}
			REQUIRE(rode);
			CHECK(flight.OnSideB);
			const double pop = WorstPop(changes, floorAt(rate));
			std::cout << "wormhole flight at " << rate << " FPS " << shapeCase.Name << ": pop=" << pop
					  << '\n';
			CHECK(pop <= FLIGHT_POP_RATIO);
		}
		if (name != "sphere" && name != "disc" && name != "box") continue;
		for (const int rate : RATES) {
			INFO("Studio eye through " << shapeCase.Name << " at " << rate << " FPS");
			CarriedFlight flight(device, shapeCase, ++world);
			scene::FreeEyeRide ride;
			const core::Vector3 start{0.0f, 0.05f, -3.0f};
			core::CFrame eye = physics::RideFreeEye(
				flight.World, ride, core::CFrame::LookAt(start, start + core::Vector3{0, 0, 1})
			);
			const float step = 3.0f / float(rate);
			std::vector<glm::vec4> previous;
			std::vector<double> changes;
			Defects worst;
			bool rode = false;
			for (int frame = 0; frame < 2 * rate; ++frame) {
				eye = physics::RideFreeEye(
					flight.World, ride, core::CFrame(eye.Position + eye.LookVector() * step, eye.Rotation())
				);
				rode = rode || ride.Rider.has_value();
				std::vector<glm::vec4> pixels = flight.Render(eye, ride.Rider ? &*ride.Rider : nullptr);
				const Defects found = DefectsOf(pixels);
				worst.Garbage = std::max(worst.Garbage, found.Garbage);
				worst.Black = std::max(worst.Black, found.Black);
				if (!previous.empty()) changes.push_back(MeanChange(pixels, previous));
				previous = std::move(pixels);
			}
			REQUIRE(rode);
			REQUIRE_FALSE(ride.Rider.has_value());
			CHECK(eye.Position.X > 150.0f);
			const double pop = WorstPop(changes, floorAt(rate));
			// Past mouth B, looking away from it: the plain scene from the same pose.
			const double after = MeanChange(previous, flight.Render(eye, nullptr, false));
			std::cout << "wormhole studio eye at " << rate << " FPS " << shapeCase.Name << ": pop=" << pop
					  << " garbage=" << worst.Garbage << " black=" << worst.Black << " after=" << after
					  << '\n';
			CHECK(worst.Garbage == 0);
			CHECK(worst.Black == 0);
			CHECK(pop <= FLIGHT_POP_RATIO);
			CHECK(after < 0.01);
		}
	}

	for (const int rate : RATES) {
		INFO("follow camera swept through a box doorway at " << rate << " FPS");
		CarriedFlight flight(device, CASES[2], ++world);
		// The subject part, and an eye 4 m behind its head along +Z (the
		// camera script's head is 1.5 m above the root).
		constexpr float HEAD = 1.5f;
		constexpr float DISTANCE = 4.0f;
		scene::PartDesc desc;
		desc.Frame = core::CFrame{core::Vector3{0.0f, 0.05f - HEAD, -6.0f}};
		desc.Size = {0.4f, 0.4f, 0.4f};
		const ecs::Entity subject = scene::MakePart(flight.World, desc);
		flight.World.SetParent(subject, scene::WorkspaceOf(flight.World));
		const ecs::Entity camera = flight.World.CreateInstance(scene::CameraClass(), "Eye");
		flight.World.Set(camera, scene::Transform{});
		flight.World.Set(camera, scene::CameraSubject{.Target = subject});
		flight.World.SetResource(scene::ActiveCamera{camera});
		flight.Reindex();
		std::vector<glm::vec4> previous;
		std::vector<double> changes;
		Defects worst;
		bool rode = false;
		bool out = false;
		for (int frame = 0; frame <= 2 * rate; ++frame) {
			const core::Vector3 head{0.0f, 0.05f, -6.0f + 2.5f * float(frame) / float(rate)};
			flight.World.Set(subject, scene::Transform{core::CFrame{head - core::Vector3{0.0f, HEAD, 0.0f}}});
			flight.Reindex();
			flight.World.Set(
				camera, scene::Transform{core::CFrame{head + core::Vector3{0.0f, 0.0f, DISTANCE}}}
			);
			(void)physics::TraverseWormholeCameras(flight.World);
			const core::CFrame eye = flight.World.Get<scene::Transform>(camera)->Frame;
			const bool riding = flight.World.Has<scene::WormholeRider>(camera);
			rode = rode || riding;
			out = out || (!riding && eye.Position.X > 150.0f);
			std::vector<glm::vec4> pixels = flight.Render(eye, nullptr);
			const Defects found = DefectsOf(pixels);
			worst.Garbage = std::max(worst.Garbage, found.Garbage);
			worst.Black = std::max(worst.Black, found.Black);
			if (!previous.empty()) changes.push_back(MeanChange(pixels, previous));
			previous = std::move(pixels);
		}
		// The subject never reached the mouth; only the eye went through.
		CHECK(flight.World.Get<scene::Transform>(subject)->Frame.Position.X < 50.0f);
		const double pop = WorstPop(changes, floorAt(rate));
		std::cout << "wormhole follow sweep at " << rate << " FPS: pop=" << pop
				  << " garbage=" << worst.Garbage << " black=" << worst.Black << '\n';
		CHECK(rode);
		CHECK(out);
		CHECK(worst.Garbage == 0);
		CHECK(worst.Black == 0);
		CHECK(pop <= FLIGHT_POP_RATIO);
	}
}
