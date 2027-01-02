// Same-world wormhole traversal: everything `docs/engine/WORMHOLES.md` says
// goes through a mouth inside one world, plus cameras and script-moved parts,
// which the same rule carries.
//
// Every case runs at 30, 60, 144 and 240 ticks a second, with tick counts
// given in seconds, so a test that holds at 60 and breaks at 30 or 240 shows
// a traversal that depends on the frame rate.
//
// Every case uses two mouths with equal frames 100 studs apart along X, so a
// straight pass leaves mouth B exactly as it entered mouth A: the side B chart
// reflection makes a doorway a straight pass. Throat crossings are counted
// from `scene::WormholeCrossingLog`.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/MoveCharacter.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/streaming/StreamingRegions.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/scene/vehicles/Seats.hpp>
#include <engine/testing/CountedWork.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/wormhole/Traverse.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <cmath>
#include <span>
#include <string>

TEST_SUITE_ID("engine.physics.wormholes")
TEST_DEPENDS("engine.wormhole.rider")
TEST_DEPENDS("engine.scene.wormhole")

namespace {
	// Steers a humanoid as a script does: through a `Script` lease.
	void Steer(
		engine::ecs::Store &store,
		engine::ecs::Entity humanoid,
		const engine::core::Vector3 &move,
		bool jump = false
	) {
		const uint32_t lease = engine::scene::ImplicitScriptDriver(store, humanoid);
		REQUIRE(lease != 0);
		REQUIRE(engine::scene::WriteIntent(store, humanoid, lease, move, jump));
	}
}

namespace {
	// A stand-in for the bound Luau controller, which this module cannot run:
	// each character walks at its intent times `WalkSpeed`, jumps when told
	// to on the ground, falls under gravity, and moves through
	// `physics::MoveCharacter` with the result committed as the step does.
	void WalkCharacters(engine::ecs::Store &store) {
		using engine::scene::Humanoid;
		std::vector<std::pair<engine::ecs::Entity, engine::ecs::Entity>> walkers;
		store.Each<const Humanoid>([&](engine::ecs::Entity row, const Humanoid &humanoid) {
			const engine::ecs::Entity root =
				humanoid.RootPart == engine::ecs::NULL_ENTITY ? row : humanoid.RootPart;
			if (store.Has<engine::scene::CharacterRoot>(root) && store.Has<engine::scene::Simulated>(root) &&
				!store.Has<engine::scene::CharacterHold>(root))
				walkers.emplace_back(row, root);
		});
		const float delta = static_cast<float>(store.Time().Delta);
		for (const auto &[row, root] : walkers) {
			Humanoid humanoid = *store.Get<Humanoid>(row);
			const engine::scene::IntentCommand intent = engine::scene::CommandOf(store, row);
			engine::core::Vector3 velocity = intent.Move * humanoid.WalkSpeed;
			const engine::scene::Motion *motion = store.Get<engine::scene::Motion>(root);
			velocity.Y = humanoid.Grounded ? 0.0f : (motion ? motion->Linear.Y : 0.0f) - 9.81f * delta;
			if (intent.Jump && humanoid.Grounded) velocity.Y = humanoid.JumpSpeed;
			engine::physics::CharacterMoveParams params;
			params.GroundEntity = humanoid.Grounded ? humanoid.GroundEntity : engine::ecs::NULL_ENTITY;
			const engine::physics::CharacterMoveResult moved = engine::physics::MoveCharacter(
				store,
				root,
				*store.Get<engine::scene::Collider>(root),
				store.Get<engine::scene::Transform>(root)->Frame,
				velocity,
				delta,
				params
			);
			store.GetMutable<engine::scene::Transform>(root)->Frame = moved.Frame;
			store.Set(root, engine::scene::Motion{moved.Velocity, {}});
			humanoid.Grounded = moved.Grounded;
			humanoid.GroundEntity = moved.GroundEntity;
			humanoid.MoveDirection = intent.Move;
			store.Set(row, humanoid);
			engine::scene::ConsumeJump(store, row);
		}
	}
}

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Phase;
using engine::ecs::Scheduler;
using engine::ecs::Store;
using engine::scene::WormholeCrossingKind;
using engine::scene::WormholeCrossingLog;
using engine::scene::WormholeRider;
using engine::scene::WormholeShape;

namespace {
	const Vector3 MOUTH_B{100.0f, 0.0f, 0.0f};

	struct Shaped {
		const char *Name;
		WormholeShape Shape;
		Vector3 Size;
		// Where a straight pass along +Z goes through the opening.
		float AimX = 0.0f;
	};

	constexpr Shaped SHAPES[] = {
		{"sphere", WormholeShape::Sphere, {0.6f, 0.6f, 0.6f}},
		{"disc", WormholeShape::Disc, {0.6f, 0.6f, 0.03f}},
		{"thin box", WormholeShape::Box, {0.6f, 0.5f, 0.03f}},
		{"thin prism", WormholeShape::Prism, {0.8f, 0.8f, 0.03f}},
		{"torus", WormholeShape::Torus, {0.8f, 0.3f, 0.3f}, 0.8f},
		{"cylinder", WormholeShape::Cylinder, {0.5f, 0.5f, 0.4f}},
	};

	// The frame rates every traversal case runs at, one per Catch2 generator run.
	int FrameRate() {
		return GENERATE(30, 60, 144, 240);
	}

	// A world with a mouth pair, physics, the wormhole systems and no gravity,
	// or with gravity and walking characters when `walkers` is set, ticked at
	// `rate` ticks a second.
	struct Throat {
		Store World{"physics.wormholes"};
		Scheduler Ticks;
		Entity A;
		Entity B;
		int Rate;
		float Step;

		explicit Throat(
			const Shaped &shape, int rate, float depth = 0.15f, float softness = 0.05f, bool walkers = false
		)
			: Rate(rate), Step(1.0f / float(rate)) {
			engine::scene::RegisterSceneClasses();
			if (walkers) {
				engine::scene::InstallServices(World);
				World.SetResource(engine::scene::Gravity{});
			}
			engine::physics::PreparePhysicsWorld(World);
			A = Mouth({0, 0, 0});
			B = Mouth(MOUTH_B);
			REQUIRE(World.SetProperty(A, Name("Destination"), &B, sizeof(B)));
			auto &mouth = *World.GetMutable<engine::scene::Wormhole>(A);
			mouth.Shape = shape.Shape;
			mouth.Size = shape.Size;
			mouth.Depth = depth;
			mouth.Softness = softness;
			Ticks.Add("test.previous", Phase::PreSimulation, engine::scene::CapturePreviousTransforms);
			if (walkers) engine::scene::RegisterGravitySystem(Ticks);
			engine::physics::RegisterPhysicsSystems(Ticks);
			// The character systems register the wormhole systems too.
			if (walkers) {
				engine::physics::RegisterCharacterSystems(Ticks);
				Ticks.Add(
					"test.walk",
					Phase::PreSimulation,
					WalkCharacters,
					engine::ecs::SystemOrder{{}, {}, {}, {"character.link"}}
				);
			} else {
				engine::physics::RegisterWormholeSystems(Ticks);
			}
		}

		Entity Mouth(Vector3 position) {
			const Entity mouth = World.CreateInstance(engine::ecs::Classes::Find(Name("Wormhole")), "Mouth");
			World.Set(mouth, engine::scene::Transform{CFrame{position}});
			// A mouth outside Workspace is storage and opens nothing.
			if (const Entity workspace = engine::scene::WorkspaceOf(World);
				workspace != engine::ecs::NULL_ENTITY)
				REQUIRE(World.SetParent(mouth, workspace));
			return mouth;
		}

		// A simulated ball, moving.
		Entity Ball(Vector3 position, Vector3 velocity, float radius = 0.1f) {
			engine::scene::PartDesc desc;
			desc.Frame = CFrame{position};
			desc.Size = Vector3{2 * radius, 2 * radius, 2 * radius};
			desc.Shape = engine::scene::ShapeKind::Sphere;
			desc.Simulated = true;
			const Entity ball = engine::scene::MakePart(World, desc);
			World.Set(ball, engine::scene::Motion{velocity, {}});
			return ball;
		}

		void Tick(int count = 1) {
			for (int index = 0; index < count; ++index)
				Ticks.Tick(World, Step);
		}

		// Ticks covering `seconds`, at least one.
		int TicksIn(double seconds) const {
			return std::max(1, int(std::lround(seconds * Rate)));
		}

		void Run(double seconds) {
			Tick(TicksIn(seconds));
		}

		size_t Count(WormholeCrossingKind kind) const {
			const auto *log = World.Resource<WormholeCrossingLog>();
			if (log == nullptr) return 0;
			size_t count = 0;
			for (const auto &event : log->Events)
				count += event.Kind == kind ? 1 : 0;
			return count;
		}

		Vector3 At(Entity entity) const {
			return World.Get<engine::scene::Transform>(entity)->Frame.Position;
		}
	};
}

TEST_CASE("A body passes straight through every shape with one authority change", "[physics][wormhole]") {
	const int rate = FrameRate();
	CAPTURE(rate);
	for (const Shaped &shape : SHAPES) {
		INFO(shape.Name);
		Throat throat(shape, rate);
		const Vector3 velocity{0.0f, 0.0f, 4.0f};
		const Entity ball = throat.Ball({shape.AimX, 0.0f, -2.0f}, velocity);
		bool rode = false;
		for (int tick = 0; tick < throat.TicksIn(1.5); ++tick) {
			throat.Tick();
			rode = rode || throat.World.Has<WormholeRider>(ball);
		}
		CHECK(rode);
		CHECK_FALSE(throat.World.Has<WormholeRider>(ball));
		const Vector3 at = throat.At(ball);
		CHECK(at.X > 50.0f);
		CHECK(at.Z > 0.5f);
		CHECK(throat.Count(WormholeCrossingKind::Offer) == 1);
		CHECK(throat.Count(WormholeCrossingKind::Commit) == 1);
		CHECK(throat.Count(WormholeCrossingKind::Cancel) == 0);
		const auto *motion = throat.World.Get<engine::scene::Motion>(ball);
		REQUIRE(motion != nullptr);
		CHECK(std::abs(motion->Linear.Magnitude() - 4.0f) < 1e-3f);
		// Straight through the middle leaves along the axis it entered on.
		CHECK(motion->Linear.Z > 0.99f * 4.0f);
	}
}

TEST_CASE(
	"A fast body through a 1 mm throat arrives on side B with its velocity mapped", "[physics][wormhole]"
) {
	const int rate = FrameRate();
	CAPTURE(rate);
	Throat throat(SHAPES[1], rate, 0.001f, 0.0f);
	const Vector3 velocity{3.0f, 0.0f, 100.0f};
	const Entity ball = throat.Ball({0.0f, 0.1f, -1.0f}, velocity);
	throat.Run(4.0 / 60.0);
	CHECK_FALSE(throat.World.Has<WormholeRider>(ball));
	CHECK(throat.At(ball).X > 50.0f);
	CHECK(throat.Count(WormholeCrossingKind::Commit) == 1);
	const auto *motion = throat.World.Get<engine::scene::Motion>(ball);
	REQUIRE(motion != nullptr);
	CHECK((motion->Linear - velocity).Magnitude() < 1e-3f * velocity.Magnitude());
}

TEST_CASE("A body that bounces back out of a mouth inside one step still went in", "[physics][wormhole]") {
	const int rate = FrameRate();
	CAPTURE(rate);
	for (const auto mode :
		 {engine::scene::CollisionDetection::Swept, engine::scene::CollisionDetection::Continuous}) {
		INFO("mode " << int(mode));
		Throat throat(SHAPES[1], rate);
		engine::scene::PartDesc desc;
		desc.Frame = CFrame{{0.0f, 0.0f, 1.0f}};
		desc.Size = Vector3{4.0f, 4.0f, 0.1f};
		const Entity wall = engine::scene::MakePart(throat.World, desc);
		engine::scene::PhysicsProperties lively;
		lively.Friction = 0.0f;
		lively.Elasticity = 1.0f;
		lively.Custom = true;
		throat.World.Set(wall, lively);
		throat.Tick();
		const Vector3 velocity{0.0f, 0.0f, 600.0f};
		const Entity ball = throat.Ball({0.0f, 0.0f, -1.0f}, velocity);
		throat.World.Set(ball, lively);
		engine::scene::RigidBody body;
		body.Detection = mode;
		throat.World.Set(ball, body);
		throat.Run(4.0 / 30.0);
		CHECK_FALSE(throat.World.Has<WormholeRider>(ball));
		CHECK(throat.At(ball).X > 50.0f);
		CHECK(throat.At(ball).Z > 0.5f);
		CHECK(throat.Count(WormholeCrossingKind::Commit) == 1);
		const auto *motion = throat.World.Get<engine::scene::Motion>(ball);
		REQUIRE(motion != nullptr);
		CHECK((motion->Linear - velocity).Magnitude() < 1e-3f * velocity.Magnitude());
	}
}

TEST_CASE("A body let go or shoved into the middle of a mouth is not kept there", "[physics][wormhole]") {
	const int rate = FrameRate();
	const float way = GENERATE(-1.0f, 1.0f);
	CAPTURE(rate, way);
	for (const Shaped &shape : SHAPES) {
		INFO(shape.Name);
		Throat throat(shape, rate);
		throat.Tick();
		const Entity ball = throat.Ball({shape.AimX, 0.0f, 0.004f}, {0.0f, 0.0f, 4.0f * way});
		throat.Run(1.5);
		CHECK_FALSE(throat.World.Has<WormholeRider>(ball));
		CHECK(std::abs(throat.At(ball).Z) > 0.5f);
		const auto *motion = throat.World.Get<engine::scene::Motion>(ball);
		REQUIRE(motion != nullptr);
		CHECK(std::abs(motion->Linear.Magnitude() - 4.0f) < 1e-3f);
	}
}

TEST_CASE("A body that hits a doorway's frame bounces and never rides", "[physics][wormhole]") {
	const int rate = FrameRate();
	CAPTURE(rate);
	Throat throat(SHAPES[1], rate);
	throat.Tick();
	// Aimed at the middle of the frame band, beside the opening.
	engine::wormhole::WormholeShape library{
		.Kind = engine::wormhole::ShapeKind::Disc, .Size = {0.6, 0.6, 0.03}, .Depth = 0.15, .Softness = 0.05
	};
	library = engine::wormhole::Sanitized(library);
	const float band = float(0.6 + 0.5 * engine::wormhole::FrameWidth(library));
	const Entity ball = throat.Ball({band, 0.0f, -1.0f}, {0.0f, 0.0f, 3.0f}, 0.05f);
	float furthest = -1.0f;
	for (int tick = 0; tick < throat.TicksIn(1.0); ++tick) {
		throat.Tick();
		CHECK_FALSE(throat.World.Has<WormholeRider>(ball));
		furthest = std::max(furthest, throat.At(ball).Z);
	}
	CHECK(furthest < 0.0f);
	CHECK(throat.At(ball).X < 50.0f);
	CHECK(throat.Count(WormholeCrossingKind::Offer) == 0);
}

TEST_CASE("A character stopped at w = 0 turns round, and walks through after", "[physics][wormhole]") {
	const int rate = FrameRate();
	CAPTURE(rate);
	Throat throat(SHAPES[1], rate, 0.3f, 0.05f);
	const Entity body = throat.Ball({0.0f, 0.0f, -1.0f}, {0.0f, 0.0f, 4.0f});
	engine::scene::Humanoid humanoid;
	humanoid.WalkSpeed = 4.0f;
	throat.World.Set(body, humanoid);
	Steer(throat.World, body, {0.0f, 0.0f, 1.0f});
	const double band = 0.25 * 0.3;
	// Walk in, slow to a creep once riding, and stop on the first tick past
	// w = 0. A 4 stud a second walk moves 0.13 along w in a 30 Hz tick, past
	// the whole 0.075 band, so only a creep stops inside it at every rate.
	for (int tick = 0; tick < throat.TicksIn(4.0); ++tick) {
		throat.Tick();
		if (throat.World.Has<WormholeRider>(body))
			throat.World.GetMutable<engine::scene::Humanoid>(body)->WalkSpeed = 0.5f;
		if (throat.Count(WormholeCrossingKind::Offer) != 0) break;
	}
	REQUIRE(throat.World.Has<WormholeRider>(body));
	CHECK(throat.Count(WormholeCrossingKind::Commit) == 0);
	Steer(throat.World, body, engine::core::Vector3{});
	throat.Run(1.0 / 3.0);
	REQUIRE(throat.World.Has<WormholeRider>(body));
	const double stopped = throat.World.Get<WormholeRider>(body)->Position[3];
	CHECK(std::abs(stopped) < band);
	// Back the way it came: whatever was offered is withdrawn, never committed.
	Steer(throat.World, body, engine::core::Vector3{0.0f, 0.0f, -1.0f});
	throat.World.GetMutable<engine::scene::Humanoid>(body)->WalkSpeed = 4.0f;
	throat.Run(1.0);
	CHECK_FALSE(throat.World.Has<WormholeRider>(body));
	CHECK(throat.At(body).X < 50.0f);
	CHECK(throat.At(body).Z < 0.0f);
	CHECK(throat.Count(WormholeCrossingKind::Commit) == 0);
	CHECK(throat.Count(WormholeCrossingKind::Offer) == throat.Count(WormholeCrossingKind::Cancel));
	// And forward again: a new crossing, committed once.
	Steer(throat.World, body, engine::core::Vector3{0.0f, 0.0f, 1.0f});
	if (auto *motion = throat.World.GetMutable<engine::scene::Motion>(body))
		motion->Linear = {0.0f, 0.0f, 4.0f};
	throat.Run(2.0);
	CHECK(throat.At(body).X > 50.0f);
	CHECK(throat.Count(WormholeCrossingKind::Commit) == 1);
}

TEST_CASE("Only parts that may enter a mouth are watched for one", "[physics][wormhole]") {
	Throat throat(SHAPES[2], 60);
	for (int index = 0; index < 20; ++index)
		(void)throat.Ball({0.0f, 20.0f + float(index), 0.0f}, {});
	engine::scene::PartDesc desc;
	desc.Frame = CFrame{Vector3{0.0f, 0.0f, -20.0f}};
	desc.Size = Vector3{0.1f, 0.1f, 0.1f};
	const Entity part = engine::scene::MakePart(throat.World, desc);
	throat.Tick(2);
	// The balls and the pieces of the mouths' own frames are no parts an owner moves.
	const auto far = engine::testing::CountWork([&] { throat.Tick(); });
	CHECK(far["physics.wormholes.watch"].Visited == 1);
	CHECK(far["physics.wormholes.watch"].Changed == 0);
	CHECK_FALSE(throat.World.Has<engine::scene::WormholeTraveller>(part));

	throat.World.Set(part, engine::scene::Transform{CFrame{Vector3{0.0f, 0.0f, -0.4f}}});
	const auto near = engine::testing::CountWork([&] { throat.Tick(); });
	CHECK(near["physics.wormholes.watch"].Changed == 1);
	CHECK(throat.World.Has<engine::scene::WormholeTraveller>(part));
}

TEST_CASE("A part a script moves passes through and keeps moving smoothly", "[physics][wormhole]") {
	const int rate = FrameRate();
	CAPTURE(rate);
	Throat throat(SHAPES[2], rate);
	engine::scene::PartDesc desc;
	desc.Frame = CFrame{Vector3{0.0f, 0.0f, -2.0f}};
	desc.Size = Vector3{0.1f, 0.1f, 0.1f};
	const Entity part = engine::scene::MakePart(throat.World, desc);
	// The script writes absolute positions in the chart it started in.
	// Three studs a second.
	const float stride = 3.0f * throat.Step;
	Vector3 previous = throat.At(part);
	for (int tick = 1; tick <= throat.TicksIn(2.0); ++tick) {
		throat.World.Set(
			part, engine::scene::Transform{CFrame{Vector3{0.0f, 0.0f, -2.0f + stride * float(tick)}}}
		);
		throat.Tick();
		const Vector3 now = throat.At(part);
		const bool riding = throat.World.Has<WormholeRider>(part);
		// Away from the throat the part moves exactly one script step a tick.
		const bool nowPast = now.X > 50.0f;
		const bool previousPast = previous.X > 50.0f;
		if (!riding && nowPast == previousPast) CHECK((now - previous).Magnitude() < 1.002f * stride);
		previous = now;
	}
	CHECK(throat.At(part).X > 50.0f);
	CHECK(throat.At(part).Z > 3.0f);
	CHECK(throat.Count(WormholeCrossingKind::Commit) == 1);
}

namespace {
	// A free camera flown by a relative controller: each frame adds `step`
	// along its own look vector, then the traversal runs.
	struct Flight {
		Throat &Place;
		Entity Camera;

		explicit Flight(Throat &place, Vector3 start) : Place(place) {
			Camera = place.World.Create();
			place.World.Set(
				Camera, engine::scene::Transform{CFrame::LookAt(start, start + Vector3{0, 0, 1})}
			);
			place.World.Set(Camera, engine::scene::Camera{});
			place.World.SetResource(engine::scene::ActiveCamera{Camera});
			(void)engine::physics::TraverseWormholeCameras(place.World);
		}

		// One frame; returns the largest jump in the eye's continuous position
		// (4D on the surface while riding, world otherwise).
		double Fly(float step) {
			const auto *before = Place.World.Get<WormholeRider>(Camera);
			const WormholeRider was = before != nullptr ? *before : WormholeRider{};
			const bool rodeBefore = before != nullptr;
			const CFrame frame = Place.World.Get<engine::scene::Transform>(Camera)->Frame;
			Place.World.Set(
				Camera,
				engine::scene::Transform{CFrame(frame.Position + frame.LookVector() * step, frame.Rotation())}
			);
			(void)engine::physics::TraverseWormholeCameras(Place.World);
			const auto *after = Place.World.Get<WormholeRider>(Camera);
			if (rodeBefore && after != nullptr) {
				double squared = 0.0;
				for (int axis = 0; axis < 4; ++axis)
					squared += std::pow(after->Position[axis] - was.Position[axis], 2.0);
				return std::sqrt(squared);
			}
			if (rodeBefore || after != nullptr) return std::abs(step);
			return (Place.World.Get<engine::scene::Transform>(Camera)->Frame.Position - frame.Position)
				.Magnitude();
		}

		CFrame Frame() const {
			return Place.World.Get<engine::scene::Transform>(Camera)->Frame;
		}
	};
}

TEST_CASE("A free camera flown into each shape comes out of mouth B with no pop", "[physics][wormhole]") {
	const int rate = FrameRate();
	CAPTURE(rate);
	for (const Shaped &shape : SHAPES) {
		INFO(shape.Name);
		Throat throat(shape, rate);
		Flight flight(throat, {shape.AimX, 0.0f, -2.0f});
		const Vector3 look = flight.Frame().LookVector();
		// Three studs a second.
		const float step = 3.0f * throat.Step;
		double worst = 0.0;
		bool rode = false;
		for (int frame = 0; frame < throat.TicksIn(5.0 / 3.0); ++frame) {
			worst = std::max(worst, flight.Fly(step));
			rode = rode || throat.World.Has<WormholeRider>(flight.Camera);
		}
		CHECK(rode);
		CHECK_FALSE(throat.World.Has<WormholeRider>(flight.Camera));
		// Never more than one frame's step along the surface.
		CHECK(worst < 1.01 * step);
		const CFrame out = flight.Frame();
		CHECK(out.Position.X > 50.0f);
		CHECK(out.Position.Z > 0.5f);
		CHECK((out.LookVector() - look).Magnitude() < 1e-3f);
	}
}

// A replica's camera starts at the origin, which can be inside a mouth. A step
// that starts inside the capture region is no entry: the eye follows its owner
// out, a relative flyer along +Z and an editor eye along -Z.
TEST_CASE("A camera first placed inside a mouth follows its owner out", "[physics][wormhole]") {
	const int rate = FrameRate();
	CAPTURE(rate);
	Throat throat(SHAPES[0], rate);
	Flight flight(throat, {0.0f, 0.0f, 0.0f});
	const float step = 3.0f * throat.Step;
	for (int frame = 0; frame < throat.TicksIn(1.0); ++frame)
		(void)flight.Fly(step);
	CHECK_FALSE(throat.World.Has<WormholeRider>(flight.Camera));
	CHECK(flight.Frame().Position.Z > 2.5f);
	CHECK(std::abs(flight.Frame().Position.X) < 1e-3f);
	engine::scene::FreeEyeRide ride;
	CFrame eye = engine::physics::RideFreeEye(throat.World, ride, CFrame{});
	for (int frame = 0; frame < throat.TicksIn(1.0); ++frame)
		eye = engine::physics::RideFreeEye(
			throat.World, ride, CFrame(eye.Position + eye.LookVector() * step, eye.Rotation())
		);
	CHECK_FALSE(ride.Rider.has_value());
	CHECK(eye.Position.Z < -2.5f);
}

TEST_CASE(
	"An eye that leaves by a stand-in is away in the far world until it is back", "[physics][wormhole]"
) {
	const int rate = FrameRate();
	CAPTURE(rate);
	const Shaped door{"door", WormholeShape::Box, {2.5f, 3.5f, 0.05f}};
	Throat throat(door, rate, 0.001f, 0.001f);
	throat.World.GetMutable<engine::scene::Wormhole>(throat.A)->DestinationWorld = Name("far");
	const auto away = [&] {
		const auto *eye = throat.World.Resource<engine::scene::EyeWorld>();
		return eye != nullptr && eye->StandIn == throat.B && eye->World == Name("far");
	};
	const auto here = [&] { return !throat.World.HasResource<engine::scene::EyeWorld>(); };

	SECTION("a free camera flown out and back") {
		Flight flight(throat, {0.0f, 0.0f, -2.0f});
		const float step = 3.0f * throat.Step;
		CHECK(here());
		for (int frame = 0; frame < throat.TicksIn(5.0 / 3.0); ++frame)
			(void)flight.Fly(step);
		CHECK(away());
		CHECK(flight.Frame().Position.X > 50.0f);
		// Only the stand-in takes it back: this world's own mouths are not there.
		for (int frame = 0; frame < throat.TicksIn(5.0 / 3.0); ++frame)
			(void)flight.Fly(-step);
		CHECK(here());
		CHECK(flight.Frame().Position.X < 50.0f);
		CHECK(flight.Frame().Position.Z < -1.0f);
		// A cut is an arrival in this world, wherever the eye was.
		for (int frame = 0; frame < throat.TicksIn(5.0 / 3.0); ++frame)
			(void)flight.Fly(step);
		REQUIRE(away());
		throat.World.Set(flight.Camera, engine::scene::Transform{CFrame{Vector3{0.0f, 500.0f, 0.0f}}});
		(void)engine::physics::TraverseWormholeCameras(throat.World);
		CHECK(here());
	}

	SECTION("the arm behind a body") {
		// It looks back through the door from in front of it, so its arm ends beyond.
		const Entity body = throat.Ball({0.0f, 0.0f, -2.0f}, {});
		const Entity camera = throat.World.Create();
		const CFrame arm = CFrame::LookAt({0.0f, 0.0f, 4.0f}, {0.0f, 0.0f, -2.0f});
		throat.World.Set(camera, engine::scene::Camera{});
		throat.World.Set(camera, engine::scene::CameraSubject{.Target = body, .Automatic = false});
		throat.World.SetResource(engine::scene::ActiveCamera{camera});
		throat.World.Set(camera, engine::scene::Transform{arm});
		(void)engine::physics::TraverseWormholeCameras(throat.World);
		CHECK(away());
		const Vector3 beyond = throat.At(camera);
		CHECK(std::abs(beyond.X - 100.0f) < 1e-2f);
		CHECK(std::abs(beyond.Z - 4.0f) < 0.1f);
		// A frame in which nobody places it folds the same arm, not the fold.
		(void)engine::physics::TraverseWormholeCameras(throat.World);
		CHECK(away());
		CHECK((throat.At(camera) - beyond).Magnitude() < 1e-4f);
		CHECK((engine::scene::OwnerPoseOf(throat.World, camera).Position - arm.Position).Magnitude() < 1e-4f);
		// The body walks on before anybody places it again: the pose is still the
		// one placed for where the body stood, so the arm keeps its length.
		const auto placedFor = [&] {
			return throat.World.Get<engine::scene::WormholeTraveller>(camera)->Chart.Position.Z;
		};
		throat.World.Set(body, engine::scene::Transform{CFrame{Vector3{0.0f, 0.0f, -1.5f}}});
		(void)engine::physics::TraverseWormholeCameras(throat.World);
		CHECK(placedFor() == -2.0f);
		throat.World.Set(camera, engine::scene::Transform{CFrame{arm.Position + Vector3{0.0f, 0.0f, 0.5f}}});
		(void)engine::physics::TraverseWormholeCameras(throat.World);
		CHECK(placedFor() == -1.5f);
		// Its owner shortens it, and it is back.
		throat.World.Set(camera, engine::scene::Transform{CFrame{Vector3{0.0f, 0.0f, -1.0f}}});
		(void)engine::physics::TraverseWormholeCameras(throat.World);
		CHECK(here());
		CHECK((throat.At(camera) - Vector3{0.0f, 0.0f, -1.0f}).Magnitude() < 1e-4f);
	}
}

TEST_CASE("A free camera that turns round at w = 0 returns to side A", "[physics][wormhole]") {
	const int rate = FrameRate();
	CAPTURE(rate);
	Throat throat(SHAPES[0], rate, 0.3f, 0.05f);
	Flight flight(throat, {0.0f, 0.0f, -2.0f});
	const Vector3 look = flight.Frame().LookVector();
	// 1.2 studs a second; it turns round within one frame's step of w = 0.
	const float step = 1.2f * throat.Step;
	for (int frame = 0; frame < throat.TicksIn(10.0 / 3.0); ++frame) {
		(void)flight.Fly(step);
		const auto *rider = throat.World.Get<WormholeRider>(flight.Camera);
		if (rider != nullptr && std::abs(rider->Position[3]) < step) break;
	}
	REQUIRE(throat.World.Has<WormholeRider>(flight.Camera));
	double worst = 0.0;
	for (int frame = 0; frame < throat.TicksIn(10.0 / 3.0); ++frame)
		worst = std::max(worst, flight.Fly(-step));
	CHECK(worst < 1.025 * step);
	CHECK_FALSE(throat.World.Has<WormholeRider>(flight.Camera));
	CHECK(flight.Frame().Position.X < 50.0f);
	CHECK(flight.Frame().Position.Z < -0.5f);
	CHECK((flight.Frame().LookVector() - look).Magnitude() < 1e-3f);
}

TEST_CASE(
	"An observer draws a rider once, from its riding, and a predicting replica adopts it",
	"[physics][wormhole]"
) {
	const int rate = FrameRate();
	CAPTURE(rate);
	Throat throat(SHAPES[0], rate);
	const Entity ball = throat.Ball({0.0f, 0.0f, -2.0f}, {0.0f, 0.0f, 2.0f});
	for (int tick = 0; tick < throat.TicksIn(2.0) && !throat.World.Has<WormholeRider>(ball); ++tick)
		throat.Tick();
	REQUIRE(throat.World.Has<WormholeRider>(ball));
	REQUIRE(throat.World.Has<engine::scene::WormholeRiding>(ball));

	std::array<engine::scene::WormholeState, engine::scene::MAX_SCENE_WORMHOLES> pairs;
	const size_t count = engine::scene::ResolveWormholes(throat.World, pairs);
	std::array<engine::scene::WormholeRiderState, engine::scene::MAX_SCENE_WORMHOLE_RIDERS> riders;
	engine::scene::WormholeEyeState eye;
	const auto drawn = [&] {
		return engine::scene::ResolveWormholeRiders(
			throat.World, std::span(pairs.data(), count), riders, eye
		);
	};
	// The authority holds both a rider and its riding: still one drawn copy.
	CHECK(drawn() == 1);
	const float w = riders[0].Position[3];

	// An observer has only the riding, and draws it at the same point.
	const WormholeRider held = *throat.World.Get<WormholeRider>(ball);
	throat.World.Remove<WormholeRider>(ball);
	REQUIRE(drawn() == 1);
	CHECK(riders[0].Entity == ball.Id);
	CHECK(riders[0].Position[3] == w);

	// A replica simulating the body itself takes the riding as its own rider.
	throat.World.SetAdoptOnly(true);
	REQUIRE(throat.World.Has<engine::scene::Simulated>(ball) == false);
	throat.World.Set(ball, engine::scene::Simulated{});
	CHECK(engine::physics::StepWormholeRiders(throat.World) >= 1);
	const auto *adopted = throat.World.Get<WormholeRider>(ball);
	REQUIRE(adopted != nullptr);
	CHECK(adopted->MouthA == held.MouthA);
	CHECK_FALSE(throat.World.Has<engine::scene::Simulated>(ball));
	throat.World.SetAdoptOnly(false);
	// Back on the authority, a riding without a rider is dropped with it.
	throat.World.Remove<WormholeRider>(ball);
	(void)engine::physics::StepWormholeRiders(throat.World);
	CHECK_FALSE(throat.World.Has<engine::scene::WormholeRiding>(ball));
}

TEST_CASE("Fast balls aimed at a doorway's frame bounce off it at every speed", "[physics][wormhole]") {
	// The WormholeBalls demo's doorways and frame shots.
	struct Door {
		Shaped Shape;
		float FrameX;
	};
	const std::array<Door, 3> doors{{
		{{"disc", WormholeShape::Disc, {1.5f, 1.5f, 0.05f}}, 1.75f},
		{{"box", WormholeShape::Box, {1.5f, 1.2f, 0.05f}}, 1.75f},
		{{"prism", WormholeShape::Prism, {1.8f, 1.8f, 0.05f}}, 1.4f},
	}};
	const int rate = FrameRate();
	CAPTURE(rate);
	for (const Door &door : doors) {
		for (const float speed : {2.0f, 10.0f, 40.0f, 120.0f}) {
			INFO(door.Shape.Name << " at " << speed);
			Throat throat(door.Shape, rate, 0.2f, 0.08f);
			throat.Tick();
			const Entity ball = throat.Ball({door.FrameX, 0.0f, -3.0f}, {0.0f, 0.0f, speed}, 0.15f);
			float furthest = -3.0f;
			bool rode = false;
			for (int tick = 0; tick < throat.TicksIn(2.0); ++tick) {
				throat.Tick();
				rode = rode || throat.World.Has<WormholeRider>(ball);
				furthest = std::max(furthest, throat.At(ball).Z);
			}
			CHECK_FALSE(rode);
			CHECK(furthest < 0.0f);
			CHECK(throat.At(ball).Z < 0.0f);
		}
	}
}

// The WormholeBalls pile-up: two frame shots settled in a line against a
// doorway's frame, and a third at 20 or 40 studs a second into their back, for
// each framed shape and frame shot offset of the demo. Every ball ends in front
// of the frame's face: continuous collision stops the second ball at the first
// and the first at the frame instead of driving either through.
TEST_CASE(
	"Three balls in a line against a doorway's frame stay in front of the doorway",
	"[slow][physics][wormhole]"
) {
	const int rate = FrameRate();
	CAPTURE(rate);
	struct Framed {
		Shaped Shape;
		engine::wormhole::ShapeKind Kind;
		float FrameX;
	};
	const Framed framed = GENERATE(
		Framed{{"disc", WormholeShape::Disc, {1.5f, 1.5f, 0.05f}}, engine::wormhole::ShapeKind::Disc, 1.75f},
		Framed{
			{"thin box", WormholeShape::Box, {1.5f, 1.2f, 0.05f}}, engine::wormhole::ShapeKind::Box, 1.75f
		},
		Framed{
			{"thin prism", WormholeShape::Prism, {1.8f, 1.8f, 0.05f}},
			engine::wormhole::ShapeKind::Prism,
			1.4f
		}
	);
	CAPTURE(framed.Shape.Name);
	const Vector3 size = framed.Shape.Size;
	engine::wormhole::WormholeShape library{
		.Kind = framed.Kind, .Size = {size.X, size.Y, size.Z}, .Depth = 0.2, .Softness = 0.08
	};
	std::array<engine::wormhole::FramePiece, engine::wormhole::MAX_FRAME_PIECES> pieces;
	REQUIRE(engine::wormhole::FramePieces(engine::wormhole::Sanitized(library), pieces) > 0);
	const float face = -float(pieces[0].HalfExtent.Z);
	constexpr float RADIUS = 0.15f;
	// The third ball's start moves through one tick of travel, so the impact
	// lands at every phase of a tick.
	const float speed = GENERATE(20.0f, 40.0f);
	CAPTURE(speed);
	for (int phase = 0; phase < 12; ++phase) {
		CAPTURE(phase);
		Throat throat(framed.Shape, rate, 0.2f, 0.08f);
		throat.Tick();
		const Entity first = throat.Ball({framed.FrameX, 0.0f, face - RADIUS}, {}, RADIUS);
		const Entity second = throat.Ball({framed.FrameX, 0.0f, face - 3.0f * RADIUS}, {}, RADIUS);
		// Long enough for the two at rest to settle, as the demo's do.
		throat.Run(2.0);
		const float start = -4.0f - speed * throat.Step * float(phase) / 12.0f;
		const std::array balls{
			first, second, throat.Ball({framed.FrameX, 0.0f, start}, {0.0f, 0.0f, speed}, RADIUS)
		};
		for (int tick = 0; tick < throat.TicksIn(2.0); ++tick) {
			throat.Tick();
			for (const Entity ball : balls)
				CHECK_FALSE(throat.World.Has<WormholeRider>(ball));
		}
		for (const Entity ball : balls) {
			CAPTURE(throat.At(ball).Z, face);
			// Within a centimetre of touching the face, never into the frame.
			CHECK(throat.At(ball).Z < face - RADIUS + 0.01f);
		}
	}
}

namespace {
	// Moves `mouth` by `velocity` and turns it by `spin` (radians per second
	// about Y) every tick, during the simulation, the way a script would.
	void Drive(Throat &throat, Entity mouth, Vector3 velocity, float spin = 0.0f) {
		const float step = throat.Step;
		throat.Ticks.Add(
			"test.drive." + std::to_string(mouth.Id),
			Phase::Simulation,
			[mouth, velocity, spin, step](Store &world) {
				const CFrame frame = world.Get<engine::scene::Transform>(mouth)->Frame;
				const glm::quat turn = glm::angleAxis(spin * step, glm::vec3(0.0f, 1.0f, 0.0f));
				world.Set(
					mouth,
					engine::scene::Transform{
						CFrame(frame.Position + velocity * step, glm::normalize(turn * frame.Rotation()))
					}
				);
			}
		);
	}
}

TEST_CASE("A moving exit mouth adds its velocity to a body leaving it", "[physics][wormhole]") {
	const int rate = FrameRate();
	CAPTURE(rate);
	Throat throat(SHAPES[1], rate);
	const Vector3 carried{0.0f, 2.0f, 0.0f};
	Drive(throat, throat.B, carried);
	const Entity ball = throat.Ball({0.0f, 0.0f, -2.0f}, {0.0f, 0.0f, 4.0f});
	bool rode = false;
	for (int tick = 0; tick < throat.TicksIn(1.5); ++tick) {
		throat.Tick();
		rode = rode || throat.World.Has<WormholeRider>(ball);
	}
	REQUIRE(rode);
	REQUIRE_FALSE(throat.World.Has<WormholeRider>(ball));
	CHECK(throat.At(ball).X > 50.0f);
	const auto *motion = throat.World.Get<engine::scene::Motion>(ball);
	REQUIRE(motion != nullptr);
	// vB = uB + R (vA - uA): a straight doorway pass, mouth A still.
	CHECK((motion->Linear - Vector3{0.0f, 2.0f, 4.0f}).Magnitude() < 0.05f);
}

TEST_CASE(
	"A mouth moving onto a body at rest sweeps it up and it leaves with the relative speed",
	"[physics][wormhole]"
) {
	const int rate = FrameRate();
	CAPTURE(rate);
	Throat throat(SHAPES[1], rate);
	throat.Tick();
	Drive(throat, throat.A, {0.0f, 0.0f, -3.0f});
	const Entity ball = throat.Ball({0.0f, 0.0f, -2.0f}, {0.0f, 0.0f, 0.0f});
	bool rode = false;
	for (int tick = 0; tick < throat.TicksIn(2.0) && !(rode && !throat.World.Has<WormholeRider>(ball));
		 ++tick) {
		throat.Tick();
		rode = rode || throat.World.Has<WormholeRider>(ball);
	}
	REQUIRE(rode);
	REQUIRE_FALSE(throat.World.Has<WormholeRider>(ball));
	CHECK(throat.At(ball).X > 50.0f);
	const auto *motion = throat.World.Get<engine::scene::Motion>(ball);
	REQUIRE(motion != nullptr);
	// Relative to mouth A the ball came in at +3 along Z; mouth B is still.
	CHECK((motion->Linear - Vector3{0.0f, 0.0f, 3.0f}).Magnitude() < 0.05f);
}

TEST_CASE("A rider follows its moving mouth, and a spinning exit adds its spin", "[physics][wormhole]") {
	const int rate = FrameRate();
	CAPTURE(rate);
	Throat throat(SHAPES[0], rate, 0.6f, 0.1f);
	const float spin = 1.5f;
	Drive(throat, throat.B, {0.0f, 0.0f, 0.0f}, spin);
	Drive(throat, throat.A, {0.3f, 0.0f, 0.0f});
	const Entity ball = throat.Ball({0.0f, 0.0f, -2.0f}, {0.0f, 0.0f, 1.5f});
	bool rode = false;
	for (int tick = 0; tick < throat.TicksIn(4.0) && !rode; ++tick) {
		throat.Tick();
		rode = throat.World.Has<WormholeRider>(ball);
	}
	REQUIRE(rode);
	// While it rides on side A, it is drawn where its surface point is
	// through mouth A's frame of this tick: it moves along with the mouth.
	for (int tick = 0; tick < throat.TicksIn(1.0 / 6.0) && throat.World.Has<WormholeRider>(ball); ++tick) {
		const auto &rider = *throat.World.Get<WormholeRider>(ball);
		if (rider.Position[3] >= 0.0) break;
		const Vector3 local = throat.At(ball) - throat.At(throat.A);
		CHECK(std::abs(local.X - float(rider.Position[0])) < 1e-3f);
		CHECK(std::abs(local.Z - float(rider.Position[2])) < 1e-3f);
		throat.Tick();
	}
	for (int tick = 0; tick < throat.TicksIn(4.0) && throat.World.Has<WormholeRider>(ball); ++tick)
		throat.Tick();
	REQUIRE_FALSE(throat.World.Has<WormholeRider>(ball));
	const auto *motion = throat.World.Get<engine::scene::Motion>(ball);
	REQUIRE(motion != nullptr);
	// wB = omegaB + R (wA - omegaA): the ball did not spin, mouth A did not turn.
	CHECK(std::abs(motion->Angular.Y - spin) < 0.05f);
}

// The demos' walkable doorways, each with its opening's centre above the
// floor's top. A character is 4 wide at its arms and 5 tall, with a 2 by 5
// collider; each doorway leaves it room on every side. The circle is sunk
// half a stud into the floor: one that only touches the floor narrows to a
// point there and its frame stops the collider's bottom corners.
TEST_CASE("A character walks through each demo doorway on a flush floor", "[physics][wormhole]") {
	struct Doorway {
		Shaped Shape;
		float Centre;
	};
	const std::array<Doorway, 6> doorways{{
		{{"WormholeLight, WormholeWorlds and WormholeBreath", WormholeShape::Box, {2.5f, 3.5f, 0.05f}}, 3.5f},
		{{"WormholeDoors square", WormholeShape::Box, {2.5f, 3.75f, 0.05f}}, 3.75f},
		{{"WormholeDoors circle", WormholeShape::Disc, {3.75f, 3.75f, 0.05f}}, 3.25f},
		{{"WormholeDoors triangle", WormholeShape::Prism, {5.5f, 5.5f, 0.05f}}, 5.5f / std::sqrt(3.0f)},
		{{"NonEuclidean house", WormholeShape::Box, {2.5f, 4.0f, 0.05f}}, 4.0f},
		{{"Tunnels and Hallway", WormholeShape::Box, {3.0f, 4.0f, 0.05f}}, 4.0f},
	}};
	const int rate = FrameRate();
	CAPTURE(rate);
	for (const Doorway &doorway : doorways) {
		DYNAMIC_SECTION(doorway.Shape.Name) {
			Throat throat(doorway.Shape, rate, 0.001f, 0.0f, true);
			for (const Entity mouth : {throat.A, throat.B}) {
				const Vector3 at = throat.At(mouth) + Vector3{0.0f, doorway.Centre, 0.0f};
				throat.World.Set(mouth, engine::scene::Transform{CFrame{at}});
				engine::scene::PartDesc floor;
				floor.Size = Vector3{30.0f, 2.0f, 30.0f};
				floor.Frame = CFrame{Vector3{at.X, -1.0f, 0.0f}};
				throat.World.SetParent(
					engine::scene::MakePart(throat.World, floor), engine::scene::WorkspaceOf(throat.World)
				);
			}
			const Entity model = engine::scene::MakeCharacter(
				throat.World, engine::scene::CharacterDesc{.Frame = CFrame{Vector3{0.0f, 0.0f, -4.0f}}}
			);
			const auto *rig = throat.World.Get<engine::scene::Character>(model);
			REQUIRE(rig != nullptr);
			const Entity root = rig->Root;
			const Entity steering = rig->Humanoid;
			float furthest = -10.0f;
			for (int tick = 0; tick < throat.TicksIn(4.0) && throat.At(root).X < 50.0f; ++tick) {
				Steer(throat.World, steering, engine::core::Vector3{0.0f, 0.0f, 1.0f});
				throat.Tick();
				furthest = std::max(furthest, throat.At(root).Z);
			}
			CAPTURE(furthest);
			CHECK(throat.At(root).X > 50.0f);
			CHECK(throat.Count(WormholeCrossingKind::Commit) == 1);
			// It keeps walking on the floor beyond mouth B.
			Steer(throat.World, steering, engine::core::Vector3{0.0f, 0.0f, 1.0f});
			throat.Run(0.5);
			CHECK(throat.At(root).Z > 1.0f);
			CHECK(std::abs(throat.At(root).Y - 0.5f * engine::scene::CHARACTER_HEIGHT) < 0.1f);
		}
	}
}

namespace {
	// A character standing on a floor in a walking `Throat`, with its root
	// and humanoid.
	struct Walker {
		Entity Root;
		Entity Humanoid;
	};

	Walker PlaceWalker(Throat &throat, Vector3 at) {
		const Entity model =
			engine::scene::MakeCharacter(throat.World, engine::scene::CharacterDesc{.Frame = CFrame{at}});
		const auto *rig = throat.World.Get<engine::scene::Character>(model);
		REQUIRE(rig != nullptr);
		return {rig->Root, rig->Humanoid};
	}

	void Floor(Throat &throat, Vector3 centre, Vector3 size) {
		engine::scene::PartDesc floor;
		floor.Size = size;
		floor.Frame = CFrame{centre};
		throat.World.SetParent(
			engine::scene::MakePart(throat.World, floor), engine::scene::WorkspaceOf(throat.World)
		);
	}
}

TEST_CASE("A character that strafes inside a doorway is not caught on its jamb", "[physics][wormhole]") {
	const int rate = FrameRate();
	const float side = GENERATE(-1.0f, 1.0f);
	// Before the middle of the throat, or past it.
	const bool past = GENERATE(false, true);
	CAPTURE(rate, side, past);
	Throat throat(
		{"doorway", WormholeShape::Box, {2.5f, 3.5f, 0.05f}}, rate, past ? 4.0f : 0.25f, 0.08f, true
	);
	for (const Entity mouth : {throat.A, throat.B}) {
		const Vector3 at = throat.At(mouth) + Vector3{0.0f, 3.51f, 0.0f};
		throat.World.Set(mouth, engine::scene::Transform{CFrame{at}});
		Floor(throat, {at.X, -1.0f, 0.0f}, {30.0f, 2.0f, 30.0f});
	}
	const Walker walker = PlaceWalker(throat, {side * 0.8f, 0.0f, -3.0f});
	const Vector3 forward{0.0f, 0.0f, 1.0f};
	const auto rider = [&] { return throat.World.Get<WormholeRider>(walker.Root); };
	for (int tick = 0; tick < throat.TicksIn(2.0); ++tick) {
		if (rider() != nullptr && (!past || rider()->Position[3] > 0.0)) break;
		Steer(throat.World, walker.Humanoid, forward);
		throat.Tick();
	}
	REQUIRE(rider() != nullptr);
	// Into the jamb for longer than it takes to get there.
	for (int tick = 0; tick < throat.TicksIn(0.5) && rider() != nullptr; ++tick) {
		Steer(throat.World, walker.Humanoid, {side, 0.0f, 0.0f});
		throat.Tick();
		// It stays as far from the jamb as the frame outside holds it.
		if (rider() != nullptr) CHECK(std::abs(rider()->Position[0]) < 1.7);
	}
	for (int tick = 0; tick < throat.TicksIn(1.5) && throat.At(walker.Root).Z < 2.0f; ++tick) {
		Steer(throat.World, walker.Humanoid, forward);
		throat.Tick();
	}
	CHECK(rider() == nullptr);
	CHECK(throat.At(walker.Root).X > 50.0f);
	CHECK(throat.At(walker.Root).Z >= 2.0f);
	CHECK(throat.Count(WormholeCrossingKind::Commit) == 1);
}

TEST_CASE(
	"A character that strafes while it waits in a thin doorway to another world stays in it",
	"[physics][wormhole]"
) {
	const int rate = FrameRate();
	CAPTURE(rate);
	Throat throat({"doorway", WormholeShape::Box, {2.5f, 3.5f, 0.05f}}, rate, 0.001f, 0.001f, true);
	const Vector3 at = throat.At(throat.A) + Vector3{0.0f, 3.51f, 0.0f};
	throat.World.Set(throat.A, engine::scene::Transform{CFrame{at}});
	throat.World.GetMutable<engine::scene::Wormhole>(throat.A)->DestinationWorld = Name("far");
	Floor(throat, {at.X, -1.0f, 0.0f}, {30.0f, 2.0f, 30.0f});
	const Walker walker = PlaceWalker(throat, {0.0f, 0.0f, -3.0f});
	const auto rider = [&] { return throat.World.Get<WormholeRider>(walker.Root); };
	for (int tick = 0; tick < throat.TicksIn(2.0) && (rider() == nullptr || rider()->Position[3] < 0.0);
		 ++tick) {
		Steer(throat.World, walker.Humanoid, {0.0f, 0.0f, 1.0f});
		throat.Tick();
	}
	REQUIRE(rider() != nullptr);
	// To and fro at walking speed, all of it along the opening.
	const double pace = 16.0 / rate;
	for (int tick = 0; tick < throat.TicksIn(3.0); ++tick) {
		const double before = rider()->Position[0];
		const float way = tick % throat.TicksIn(0.2) < throat.TicksIn(0.1) ? 1.0f : -1.0f;
		Steer(throat.World, walker.Humanoid, {way, 0.0f, 0.0f});
		throat.Tick();
		REQUIRE(rider() != nullptr);
		if (std::abs(before) < 1.0)
			CHECK(std::abs(std::abs(rider()->Position[0] - before) - pace) < 0.01 * pace);
	}
}

TEST_CASE("A seated character goes through with its seat and never by itself", "[physics][wormhole]") {
	const int rate = FrameRate();
	CAPTURE(rate);
	Throat throat({"tall door", WormholeShape::Box, {3.0f, 4.0f, 0.05f}}, rate, 0.001f, 0.0f, true);
	const Walker walker = PlaceWalker(throat, {0.0f, 0.0f, -20.0f});
	const Entity carrier = throat.Ball({0.0f, 0.0f, -4.0f}, {0.0f, 1.0f, 30.0f});
	REQUIRE(throat.World.SetParent(carrier, engine::scene::WorkspaceOf(throat.World)));
	const Entity seat = throat.World.CreateInstance(engine::ecs::Classes::Find(Name("Seat")), "Seat");
	REQUIRE(throat.World.SetParent(seat, carrier));
	REQUIRE(engine::scene::Sit(throat.World, seat, walker.Humanoid));
	for (int tick = 0; tick < throat.TicksIn(0.4); ++tick) {
		throat.Tick();
		CHECK_FALSE(throat.World.Has<WormholeRider>(walker.Root));
	}
	CHECK(throat.At(carrier).X > 50.0f);
	CHECK((throat.At(walker.Root) - throat.At(carrier)).Magnitude() < 2.0f);
	CHECK(engine::scene::SeatOf(throat.World, walker.Humanoid) == seat);
}

// A wall doorway 8 tall on a flush floor: the character runs at it and jumps
// a stud or two before the plane, so its root crosses the opening airborne.
// The floors run 40 studs on, past where the jump lands.
TEST_CASE(
	"A character jumping through a wall doorway rides it and lands beyond mouth B", "[physics][wormhole]"
) {
	const int rate = FrameRate();
	CAPTURE(rate);
	const Shaped door{"tall door", WormholeShape::Box, {3.0f, 4.0f, 0.05f}};
	Throat throat(door, rate, 0.001f, 0.0f, true);
	for (const Entity mouth : {throat.A, throat.B}) {
		const Vector3 at = throat.At(mouth) + Vector3{0.0f, 4.0f, 0.0f};
		throat.World.Set(mouth, engine::scene::Transform{CFrame{at}});
		Floor(throat, {at.X, -1.0f, 15.0f}, {30.0f, 2.0f, 80.0f});
	}
	const float jumpAt = GENERATE(-2.5f, -1.5f, -0.6f);
	CAPTURE(jumpAt);
	const Walker walker = PlaceWalker(throat, {0.0f, 0.0f, -6.0f});
	bool jumped = false;
	bool airborneOnEntry = false;
	for (int tick = 0; tick < throat.TicksIn(4.0) && throat.At(walker.Root).X < 50.0f; ++tick) {
		const bool jump = !jumped && throat.At(walker.Root).Z > jumpAt;
		Steer(throat.World, walker.Humanoid, {0.0f, 0.0f, 1.0f}, jump);
		jumped = jumped || jump;
		throat.Tick();
		// The tick it came out of mouth B, it is still in the air.
		if (throat.At(walker.Root).X > 50.0f)
			airborneOnEntry = throat.At(walker.Root).Y > 0.5f * engine::scene::CHARACTER_HEIGHT + 0.2f;
	}
	CHECK(jumped);
	CHECK(airborneOnEntry);
	CHECK(throat.At(walker.Root).X > 50.0f);
	CHECK(throat.Count(WormholeCrossingKind::Commit) == 1);
	throat.Run(1.5);
	CHECK(throat.At(walker.Root).Z > 1.0f);
	CHECK(std::abs(throat.At(walker.Root).Y - 0.5f * engine::scene::CHARACTER_HEIGHT) < 0.1f);
}

// A floor-facing disc floating 3 studs up with nothing under it: a character
// dropped from above falls in. Mouth B faces the same way 10 studs over a
// floor, so it falls out of B's underside and lands there.
TEST_CASE(
	"A character falling into a floor-facing mouth comes out of mouth B and lands", "[physics][wormhole]"
) {
	const int rate = FrameRate();
	CAPTURE(rate);
	const Shaped hole{"floor disc", WormholeShape::Disc, {3.75f, 3.75f, 0.05f}};
	Throat throat(hole, rate, 0.001f, 0.0f, true);
	const glm::quat up = glm::angleAxis(-0.5f * glm::pi<float>(), glm::vec3(1.0f, 0.0f, 0.0f));
	throat.World.Set(throat.A, engine::scene::Transform{CFrame(Vector3{0.0f, 3.0f, 0.0f}, up)});
	throat.World.Set(throat.B, engine::scene::Transform{CFrame(MOUTH_B + Vector3{0.0f, 10.0f, 0.0f}, up)});
	Floor(throat, MOUTH_B + Vector3{0.0f, -1.0f, 0.0f}, {30.0f, 2.0f, 30.0f});
	// Dropped from rest, or stepping off a ledge with a little forward speed.
	const float drift = GENERATE(0.0f, 1.0f);
	CAPTURE(drift);
	const Walker walker = PlaceWalker(throat, {0.0f, 9.0f, 0.0f});
	if (auto *motion = throat.World.GetMutable<engine::scene::Motion>(walker.Root))
		motion->Linear = {0.0f, 0.0f, drift};
	for (int tick = 0; tick < throat.TicksIn(3.0) && throat.At(walker.Root).X < 50.0f; ++tick)
		throat.Tick();
	CHECK(throat.At(walker.Root).X > 50.0f);
	CHECK(throat.Count(WormholeCrossingKind::Commit) == 1);
	throat.Run(2.0);
	CHECK_FALSE(throat.World.Has<WormholeRider>(walker.Root));
	CHECK(std::abs(throat.At(walker.Root).Y - 0.5f * engine::scene::CHARACTER_HEIGHT) < 0.1f);
}

// Studio's free camera: no entity, the owner stores what `RideFreeEye`
// hands back and moves relative to it, three studs a second along its look.
TEST_CASE(
	"An editor eye flown into each shape rides the throat and leaves mouth B with no pop",
	"[physics][wormhole]"
) {
	const int rate = FrameRate();
	CAPTURE(rate);
	for (const Shaped &shape : SHAPES) {
		INFO(shape.Name);
		Throat throat(shape, rate);
		engine::scene::FreeEyeRide ride;
		const Vector3 start{shape.AimX, 0.0f, -2.0f};
		CFrame eye =
			engine::physics::RideFreeEye(throat.World, ride, CFrame::LookAt(start, start + Vector3{0, 0, 1}));
		const Vector3 look = eye.LookVector();
		const float step = 3.0f * throat.Step;
		double worst = 0.0;
		bool rode = false;
		for (int frame = 0; frame < throat.TicksIn(5.0 / 3.0); ++frame) {
			const std::optional<WormholeRider> before = ride.Rider;
			const Vector3 was = eye.Position;
			eye = engine::physics::RideFreeEye(
				throat.World, ride, CFrame(eye.Position + eye.LookVector() * step, eye.Rotation())
			);
			rode = rode || ride.Rider.has_value();
			// 4D distance while riding, world distance outside.
			double moved = std::abs(step);
			if (before && ride.Rider) {
				double squared = 0.0;
				for (int axis = 0; axis < 4; ++axis)
					squared += std::pow(ride.Rider->Position[axis] - before->Position[axis], 2.0);
				moved = std::sqrt(squared);
			} else if (!before && !ride.Rider) {
				moved = (eye.Position - was).Magnitude();
			}
			worst = std::max(worst, moved);
		}
		CHECK(rode);
		CHECK_FALSE(ride.Rider.has_value());
		CHECK(worst < 1.01 * step);
		CHECK(eye.Position.X > 50.0f);
		CHECK(eye.Position.Z > 0.5f);
		CHECK((eye.LookVector() - look).Magnitude() < 1e-3f);
	}
}

TEST_CASE("Nothing comes out of a mouth whose cells are not loaded", "[physics][wormhole][streaming]") {
	using namespace engine::scene;
	using engine::world::CellState;
	const int rate = FrameRate();
	CAPTURE(rate);
	Throat throat(SHAPES[2], rate, 0.15f, 0.05f, true);
	Store &store = throat.World;
	const Entity service = WorldStreamingServiceOf(store);
	store.GetMutable<StreamingSettings>(service)->Enabled = true;
	store.GetMutable<StreamingSettings>(service)->CellSize = {50.0f, 50.0f, 50.0f};
	const Entity row = store.CreateInstance(StreamingCellClass(), "Far");
	REQUIRE(store.SetParent(row, service));
	store.GetMutable<StreamingCellDeclaration>(row)->Coordinate = {2, 0, 0};
	store.Set(row, CellResidency{});

	const Entity ball = throat.Ball({0.0f, 0.0f, -0.6f}, {0.0f, 0.0f, 8.0f});
	REQUIRE(store.SetParent(ball, WorkspaceOf(store)));
	throat.Run(1.5);
	REQUIRE(store.Has<WormholeRider>(ball));
	CHECK(store.Get<WormholeRider>(ball)->AuthoritySide == 1);

	CellResidency loaded;
	for (const CellState to :
		 {CellState::Requested, CellState::Preparing, CellState::Staged, CellState::Active})
		REQUIRE(loaded.Life.Advance(to));
	store.Set(row, loaded);
	throat.Run(0.5);
	CHECK_FALSE(store.Has<WormholeRider>(ball));
	store.Set(row, loaded);
	throat.Run(0.5);
	CHECK_FALSE(store.Has<WormholeRider>(ball));
	CHECK(throat.At(ball).X > 50.0f);
	CHECK(throat.At(ball).Z > 0.5f);

	// A mouth in a group region waits for that one, however ready the ground
	// around it is.
	const Entity room = store.CreateInstance(StreamingRegionClass(), "Room");
	REQUIRE(store.SetParent(room, WorkspaceOf(store)));
	store.Set(room, Transform{CFrame(store.Get<Transform>(throat.B)->Frame.Position)});
	StreamingRegion settings;
	settings.Group = true;
	settings.Load = RegionLoad::Inside;
	store.Set(room, settings);
	REQUIRE(NumberRegions(store));
	CellActivities activities;
	CellActivity stored;
	stored.Coordinate = engine::world::GroupCell(store.Get<StreamingRegion>(room)->Number);
	stored.Ring = CellRing::Stored;
	activities.Cells.push_back(stored);
	store.SetResource(activities);
	const Entity second = throat.Ball({0.0f, 0.0f, -0.6f}, {0.0f, 0.0f, 8.0f});
	REQUIRE(store.SetParent(second, WorkspaceOf(store)));
	throat.Run(1.5);
	REQUIRE(store.Has<WormholeRider>(second));
	CHECK(store.Get<WormholeRider>(second)->AuthoritySide == 1);
	store.ResourceMutable<CellActivities>()->Cells.clear();
	throat.Run(0.5);
	CHECK_FALSE(store.Has<WormholeRider>(second));
}
