// Travelling around a wormhole without entering it, end to end: a part
// scripted around a mouth's rim, a camera orbiting it and a body skimming
// past it are never captured, never moved and never logged as crossing, at
// every frame rate; and on a device, an eye orbiting a mouth just outside its
// throat sees the lens bend the view on every frame, with no pop and no fault.

#include "../WormholeGpuFixture.hpp"
#include "WormholeScene.hpp"

#include <engine/physics/Wormholes.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <iostream>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.e2e.wormholecircumference")
TEST_TIER("e2e")
TEST_DEPENDS("engine.physics.wormholes")
TEST_DEPENDS("engine.render.wormholegpu")

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

namespace {
	constexpr double TAU = 2.0 * std::numbers::pi;

	// The radius of the ring a traveller follows around `shape` in its mouth
	// plane: just past where the surface bends, and checked to stay out of the
	// capture region the whole way round.
	double RingRadius(const wormhole::WormholeShape &shape) {
		const double radius = wormhole::BoundingRadius(shape) + wormhole::EffectiveSoftness(shape) + 0.02;
		for (int index = 0; index < 360; ++index) {
			const double angle = index * TAU / 360.0;
			const wormhole::Double3 at{radius * std::cos(angle), radius * std::sin(angle), 0.0};
			REQUIRE(wormhole::CaptureDistance(shape, at) > 0.0);
		}
		return radius;
	}

	core::Vector3 OnRing(double radius, double angle, float z = 0.0f) {
		return {float(radius * std::cos(angle)), float(radius * std::sin(angle)), z};
	}
}

TEST_CASE("a body travelling around a mouth's rim is never taken in", "[render][wormhole][e2e]") {
	for (const ShapeCase &shapeCase : CASES) {
		INFO(shapeCase.Name);
		const wormhole::WormholeShape shape = wormhole::Sanitized(LibraryShapeOf(shapeCase));
		const double ring = RingRadius(shape);
		// The ring is inside the lens, so the light around it bends even though
		// nothing on it is moved.
		REQUIRE(ring < wormhole::DefaultLensRadius(shape));
		for (const int rate : RATES) {
			CAPTURE(rate);
			Throat throat(
				shapeCase.Shape, shapeCase.Size, rate, shapeCase.Depth, shapeCase.Softness, shapeCase.Squash
			);

			// A part a script moves once round the ring in two seconds, and a
			// free camera flown the other way round it looking at the mouth.
			scene::PartDesc desc;
			desc.Frame = core::CFrame{OnRing(ring, 0.0)};
			desc.Size = core::Vector3{0.05f, 0.05f, 0.05f};
			const ecs::Entity part = scene::MakePart(throat.World, desc);
			REQUIRE(throat.World.SetParent(part, scene::WorkspaceOf(throat.World)));
			const ecs::Entity camera = throat.World.Create();
			throat.World.Set(camera, scene::Camera{});
			throat.World.SetResource(scene::ActiveCamera{camera});

			const int ticks = throat.TicksIn(2.0);
			for (int tick = 1; tick <= ticks; ++tick) {
				const double turned = TAU * double(tick) / double(ticks);
				const core::Vector3 partAt = OnRing(ring, turned);
				throat.World.Set(part, scene::Transform{core::CFrame{partAt}});
				const core::Vector3 eyeAt = OnRing(ring, -turned, 0.1f);
				const core::CFrame eye = core::CFrame::LookAt(eyeAt, {0.0f, 0.0f, 0.0f});
				throat.World.Set(camera, scene::Transform{eye});
				throat.Tick();
				CHECK_FALSE(physics::TraverseWormholeCameras(throat.World));
				CHECK_FALSE(throat.World.Has<scene::WormholeRider>(part));
				CHECK_FALSE(throat.World.Has<scene::WormholeRider>(camera));
				// Left where the script and the controller put them.
				CHECK((throat.At(part) - partAt).Magnitude() < 1e-5f);
				CHECK((throat.At(camera) - eyeAt).Magnitude() < 1e-5f);
			}

			// A simulated ball skimming past along Z, beside the rim and any
			// doorway frame, keeps its straight line and its speed.
			const double clear = ring + wormhole::FrameClearance(shape) + wormhole::FrameWidth(shape) + 0.1;
			const core::Vector3 start{float(clear), 0.0f, -2.0f};
			const core::Vector3 velocity{0.0f, 0.0f, 4.0f};
			const ecs::Entity ball = throat.Ball(start, velocity, 0.05f);
			for (int tick = 0; tick < throat.TicksIn(1.0); ++tick) {
				throat.Tick();
				CHECK_FALSE(throat.World.Has<scene::WormholeRider>(ball));
			}
			const core::Vector3 at = throat.At(ball);
			CHECK(std::abs(at.X - start.X) < 1e-4f);
			CHECK(std::abs(at.Y) < 1e-4f);
			// One second at 4 studs a second; the integrator's step is exact for
			// a body with no forces, so only float rounding of the sum remains.
			CHECK(std::abs(at.Z - 2.0f) < 1e-3f);
			const auto *motion = throat.World.Get<scene::Motion>(ball);
			REQUIRE(motion != nullptr);
			CHECK((motion->Linear - velocity).Magnitude() < 1e-4f);

			CHECK(throat.Crossings() == 0);
		}
	}
}

// An eye flown once round each of three mouths in eighty steps, just outside the
// throat on side A, always looking at the mouth's centre, carried by
// `physics::RideFreeEye` as Studio's free camera is. The view through the lens
// changes as the eye goes round, so it differs from the plain scene, but never
// pops and never shows garbage or black, and what it shows is where the CPU
// library's rays end.
TEST_CASE(
	"an eye orbiting a mouth sees the lens bend the view with no pop", "[render][gpu][wormhole][e2e][.]"
) {
	WormholeDevice device;
	constexpr int STEPS = 80;
	uint64_t world = 4370;
	for (const ShapeCase &shapeCase : CASES) {
		const std::string_view name = shapeCase.Name;
		if (name != "sphere" && name != "disc" && name != "box") continue;
		INFO(shapeCase.Name);
		const wormhole::WormholeShape shape = wormhole::Sanitized(LibraryShapeOf(shapeCase));
		const double ring = RingRadius(shape);
		CarriedFlight flight(device, shapeCase, ++world);
		scene::FreeEyeRide ride;
		std::vector<glm::vec4> previous;
		std::vector<double> changes;
		Defects worst;
		double bent = 0.0, leastRight = 1.0;
		for (int step = 0; step <= STEPS; ++step) {
			const core::Vector3 at = OnRing(ring, TAU * double(step) / double(STEPS), 0.3f);
			const core::CFrame eye = physics::RideFreeEye(flight.World, ride, core::CFrame::LookAt(at, {}));
			REQUIRE_FALSE(ride.Rider.has_value());
			CHECK((eye.Position - at).Magnitude() < 1e-5f);
			std::vector<glm::vec4> pixels = flight.Render(eye, nullptr);
			const Defects found = DefectsOf(pixels);
			worst.Garbage = std::max(worst.Garbage, found.Garbage);
			worst.Black = std::max(worst.Black, found.Black);
			// Every step, so that no part of the way round can show the view turned.
			const auto [judged, right] = AgainstLibrary(
				flight.Frame,
				shapeCase,
				pixels,
				23,
				glm::dvec3(-12.0),
				glm::dvec3(12.0),
				CarriedFlight::ShowsTile
			);
			INFO(
				"step " << step << ": " << right << " of " << judged
						<< " tiles are where the library has them"
			);
			CHECK(judged >= 15);
			CHECK(right * 2 >= judged);
			leastRight = std::min(leastRight, double(right) / double(std::max<size_t>(judged, 1)));
			if (step % 16 == 0) bent = std::max(bent, MeanChange(pixels, flight.Render(eye, nullptr, false)));
			if (!previous.empty()) changes.push_back(MeanChange(pixels, previous));
			previous = std::move(pixels);
		}
		const double pop = WorstPop(changes, FLIGHT_POP_FLOOR);
		std::cout << "wormhole orbit " << shapeCase.Name << ": pop=" << pop << " garbage=" << worst.Garbage
				  << " black=" << worst.Black << " bent=" << bent << " right=" << leastRight << '\n';
		CHECK(worst.Garbage == 0);
		CHECK(worst.Black == 0);
		CHECK(pop <= FLIGHT_POP_RATIO);
		// The plain scene and the lensed one differ by far more than noise.
		CHECK(bent > 0.01);
	}
}
