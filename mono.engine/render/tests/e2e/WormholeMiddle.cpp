// Sitting in the middle of a wormhole, end to end: a body stopped at w = 0
// stays there, held on the surface through a live resize of its mouth, and
// leaves forward when it moves again; the WormholeFlythrough demo's camera
// stops in its throat's middle and turns; and on a device, a body in a throat
// is drawn once, shrinking as it sinks, and an eye in the middle draws one
// view.

#include "../WormholeGpuFixture.hpp"
#include "WormholeScene.hpp"

#include <engine/physics/Wormholes.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <iostream>
#include <limits>
#include <vector>

TEST_SUITE_ID("engine.render.e2e.wormholemiddle")
TEST_TIER("e2e")
TEST_DEPENDS("engine.examples.scene")
TEST_DEPENDS("engine.physics.wormholes")
TEST_DEPENDS("engine.render.wormholegpu")

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;
using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {
	// Steers a humanoid as a script does: through a `Script` lease.
	void Steer(ecs::Store &store, ecs::Entity humanoid, const core::Vector3 &move) {
		const uint32_t lease = scene::ImplicitScriptDriver(store, humanoid);
		REQUIRE(lease != 0);
		REQUIRE(scene::WriteIntent(store, humanoid, lease, move, false));
	}
}

TEST_CASE(
	"a body stopped in the middle of a throat stays there through a resize and leaves forward",
	"[render][wormhole][e2e]"
) {
	for (const int rate : RATES) {
		CAPTURE(rate);
		Throat throat(scene::WormholeShape::Disc, {0.6f, 0.6f, 0.03f}, rate, 0.3f, 0.05f);
		const ecs::Entity body = throat.Ball({0.0f, 0.0f, -1.0f}, {0.0f, 0.0f, 4.0f});
		scene::Humanoid humanoid;
		humanoid.WalkSpeed = 4.0f;
		throat.World.Set(body, humanoid);
		Steer(throat.World, body, {0.0f, 0.0f, 1.0f});
		// Walk in, slow to a creep once riding, and stop on the first tick past
		// w = 0. A 4 stud a second walk moves 0.13 along w in a 30 Hz tick, past
		// the whole band (a quarter of the 0.3 depth), so only a creep
		// stops inside it at every rate.
		for (int tick = 0; tick < throat.TicksIn(4.0); ++tick) {
			throat.Tick();
			if (throat.World.Has<scene::WormholeRider>(body))
				throat.World.GetMutable<scene::Humanoid>(body)->WalkSpeed = 0.5f;
			if (throat.Count(scene::WormholeCrossingKind::Offer) != 0) break;
		}
		REQUIRE(throat.World.Has<scene::WormholeRider>(body));
		Steer(throat.World, body, core::Vector3{});
		throat.Run(1.0 / 3.0);

		// Sitting: two seconds pass with the body on the surface at the middle,
		// offered to side B but never committed, and not moving at all.
		// The rider steps on the authored depth, and the band is a quarter of it.
		const double depth = throat.World.Get<scene::WormholeRider>(body)->Depth;
		REQUIRE_THAT(depth, WithinAbs(0.3, 1e-6));
		const double band = 0.25 * depth;
		const double stopped = throat.World.Get<scene::WormholeRider>(body)->Position[3];
		CHECK(std::abs(stopped) < band);
		for (int tick = 0; tick < throat.TicksIn(2.0); ++tick) {
			throat.Tick();
			REQUIRE(throat.World.Has<scene::WormholeRider>(body));
			// A rider at rest is not stepped; only settling rounding could move it.
			CHECK_THAT(throat.World.Get<scene::WormholeRider>(body)->Position[3], WithinAbs(stopped, 1e-9));
		}
		CHECK(throat.Count(scene::WormholeCrossingKind::Offer) == 1);
		CHECK(throat.Count(scene::WormholeCrossingKind::Commit) == 0);
		CHECK(throat.Count(scene::WormholeCrossingKind::Cancel) == 0);

		// The mouth is made shallower, under the cap, while the body sits in it:
		// the body stays the same share of the way through.
		const double share = stopped / depth;
		throat.World.GetMutable<scene::Wormhole>(throat.A)->Depth = 0.1f;
		throat.Run(0.5);
		REQUIRE(throat.World.Has<scene::WormholeRider>(body));
		const scene::WormholeRider &resized = *throat.World.Get<scene::WormholeRider>(body);
		CHECK_THAT(resized.Depth, WithinAbs(0.1, 1e-6));
		// Depth is a float on the component, so the share holds to float rounding.
		CHECK_THAT(resized.Position[3] / double(resized.Depth), WithinRel(share, 1e-5));
		CHECK(throat.Count(scene::WormholeCrossingKind::Commit) == 0);

		// And forward again: out of mouth B, committed once.
		Steer(throat.World, body, core::Vector3{0.0f, 0.0f, 1.0f});
		throat.World.GetMutable<scene::Humanoid>(body)->WalkSpeed = 4.0f;
		throat.Run(2.0);
		CHECK_FALSE(throat.World.Has<scene::WormholeRider>(body));
		CHECK(throat.At(body).X > 50.0f);
		CHECK(throat.Count(scene::WormholeCrossingKind::Commit) == 1);
	}
}

TEST_CASE(
	"the flythrough demo's camera stops in its throat's middle, looks sideways and stays",
	"[render][wormhole][e2e]"
) {
	const StagedAssets assets;
	WormholeDemo demo("WormholeFlythrough.luau", 60, "wormhole.flythrough", true);
	const auto *active = demo.Store.Resource<scene::ActiveCamera>();
	REQUIRE(active != nullptr);
	const ecs::Entity camera = active->Entity;
	REQUIRE(demo.Store.Get<scene::Transform>(camera) != nullptr);
	const core::Vector3 look = demo.Store.Get<scene::Transform>(camera)->Frame.LookVector();
	// Long enough to fly in (about four seconds) and turn.
	demo.Run(9.0);
	const auto *rider = demo.Store.Get<scene::WormholeRider>(camera);
	REQUIRE(rider != nullptr);
	std::cout << "wormhole flythrough: w=" << rider->Position[3] << " of depth " << rider->Depth << '\n';
	// Near the middle of the throat, well inside either half.
	const double w = rider->Position[3];
	CHECK(std::abs(w) < 0.35 * rider->Depth);
	// Looking sideways: a quarter turn from the way it flew in.
	const core::Vector3 now = demo.Store.Get<scene::Transform>(camera)->Frame.LookVector();
	CHECK(std::abs(now.Dot(look)) < 0.2f);
	// Its script is done: two more seconds leave it where it stopped.
	demo.Run(2.0);
	rider = demo.Store.Get<scene::WormholeRider>(camera);
	REQUIRE(rider != nullptr);
	CHECK_THAT(rider->Position[3], WithinAbs(w, 1e-6));
}

// Three looks at a throat on one device:
// - a green card riding mouth A's throat, seen through mouth B: its cube must
//   not hold the rider, though the same card unlisted is in it;
// - an observer outside the lens watching the rider sink toward the middle,
//   one render a frame at every rate: never two copies, never larger;
// - the WormholeFlythrough demo's scripted eye flown into a pinched throat,
//   stopped near its middle and turned, drawing one view (its checker tiles
//   are flat colours, so a blend of two views shows as colours between).
TEST_CASE(
	"a throat's middle is drawn as one view with one copy of its rider", "[render][gpu][wormhole][e2e][.]"
) {
	WormholeDevice device;

	{
		INFO("a rider is never drawn into a mouth's cube");
		// Grey walls in both worlds, and a green rider card (both faces) inside
		// mouth A's lens, which a view through mouth B looks straight at.
		std::array<scene::DrawInstance, 5> instances{};
		for (size_t index = 0; index < 2; ++index) {
			scene::DrawInstance &wall = instances[index];
			wall.Source = 10 + index;
			wall.Mesh = device.Card;
			wall.Frame.Position = {index == 0 ? 0.0f : 200.0f, 0.0f, -30.0f};
			wall.HalfExtent = {60.0f, 60.0f, 0.01f};
			wall.Tint = {0.5f, 0.5f, 0.5f};
			wall.CastShadow = false;
		}
		for (size_t face = 0; face < 2; ++face) {
			scene::DrawInstance &rider = instances[2 + face];
			rider.Source = 7;
			rider.Mesh = device.Card;
			rider.Frame = core::CFrame(
				core::Vector3{0.0f, 0.0f, -1.0f},
				face == 0 ? glm::quat(1, 0, 0, 0)
						  : glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0, 1, 0))
			);
			rider.HalfExtent = {0.25f, 0.25f, 0.01f};
			rider.Tint = {0.05f, 1.0f, 0.05f};
			rider.CastShadow = false;
		}
		// A grey wall behind the rider in mouth A's own world, seen through B.
		instances[4] = instances[0];
		instances[4].Source = 12;
		instances[4].Frame.Position = {0.0f, 0.0f, 30.0f};
		instances[4].Frame = core::CFrame(
			instances[4].Frame.Position, glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0, 1, 0))
		);

		SceneTarget target{EXTENT, EXTENT};
		View view;
		view.World = 432;
		view.WorldName = core::Name("wormhole.gpu.riders.world");
		view.Pipeline = device.Pipeline;
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.0f;
		view.Camera.NearPlane = 0.05f;
		view.Camera.FarPlane = 400.0f;
		view.Instances = std::span(instances);
		view.OverrideLighting = true;
		scene::WormholeState pair;
		pair.FrameB = core::CFrame{core::Vector3{200.0f, 0.0f, 0.0f}};
		pair.EntityA = 1;
		pair.EntityB = 2;
		pair.Size = {1.0f, 1.0f, 1.0f};
		pair.Depth = 0.25f;
		pair.Softness = 0.1f;
		view.Lighting.Wormholes[0] = pair;
		view.Lighting.WormholeCount = 1;

		const auto green = [&](core::Vector3 eye, core::Vector3 at, bool listed) {
			view.Lighting.WormholeRiders[0] = {.Entity = 7, .Pair = 0};
			view.Lighting.WormholeRiderCount = listed ? 1 : 0;
			view.CameraFrame = core::CFrame::LookAt(eye, at);
			view.Damage.Scene = true;
			OverlayImage overlay;
			for (int frame = 0; frame < 2; ++frame)
				(void)device.Fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			size_t count = 0;
			const auto pixels = CaptureHalf(device.Fixture.Render, OUTPUT, EXTENT, EXTENT);
			for (const glm::vec4 &pixel : pixels)
				count += pixel.g > 2.0f * pixel.r && pixel.g > 2.0f * pixel.b ? 1 : 0;
			return count;
		};
		// Through mouth B into mouth A's world: its cube must not hold the rider.
		const size_t throughUnlisted = green({200.0f, 0.3f, 6.0f}, {200.0f, 0.0f, 0.0f}, false);
		const size_t throughListed = green({200.0f, 0.3f, 6.0f}, {200.0f, 0.0f, 0.0f}, true);
		std::cout << "wormhole riders: through-unlisted=" << throughUnlisted
				  << " through-listed=" << throughListed << '\n';
		// The same card, unlisted, is in mouth A's cube; listed as a rider it is not.
		CHECK(throughUnlisted > 0);
		CHECK(throughListed == 0);
	}

	{
		INFO("an observer sees one copy of a throat rider, shrinking as it sinks");
		// Grey walls behind both mouths and a green card riding mouth A's throat,
		// facing an observer outside the lens.
		std::array<scene::DrawInstance, 3> instances{};
		for (size_t index = 0; index < 2; ++index) {
			scene::DrawInstance &wall = instances[index];
			wall.Source = 10 + index;
			wall.Mesh = device.Card;
			wall.Frame.Position = {index == 0 ? 0.0f : 200.0f, 0.0f, -30.0f};
			wall.HalfExtent = {60.0f, 60.0f, 0.01f};
			wall.Tint = {0.5f, 0.5f, 0.5f};
			wall.CastShadow = false;
		}
		SceneTarget target{EXTENT, EXTENT};
		View view;
		view.World = 4330;
		view.WorldName = core::Name("wormhole.gpu.apparent.world");
		view.Pipeline = device.Pipeline;
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.0f;
		view.Camera.NearPlane = 0.05f;
		view.Camera.FarPlane = 400.0f;
		view.Instances = std::span(instances);
		view.OverrideLighting = true;
		view.CameraFrame = core::CFrame::LookAt({0.0f, 0.3f, 6.0f}, {0.0f, 0.0f, 0.0f});
		scene::WormholeState pair;
		pair.FrameB = core::CFrame{core::Vector3{200.0f, 0.0f, 0.0f}};
		pair.EntityA = 1;
		pair.EntityB = 2;
		pair.Size = {1.0f, 1.0f, 1.0f};
		pair.Depth = 0.25f;
		pair.Softness = 0.1f;
		view.Lighting.Wormholes[0] = pair;
		view.Lighting.WormholeCount = 1;

		// Green pixels and how many separate blobs they form.
		const auto look = [&](float w) {
			scene::DrawInstance &rider = instances[2];
			rider.Source = 7;
			rider.Mesh = device.Card;
			rider.Frame = core::CFrame(core::Vector3{0.0f, 0.0f, 0.2f});
			rider.HalfExtent = {0.4f, 0.4f, 0.01f};
			rider.Tint = {0.05f, 1.0f, 0.05f};
			rider.CastShadow = false;
			view.Lighting.WormholeRiders[0] = {.Entity = 7, .Pair = 0, .Position = {0.0f, 0.0f, 0.2f, w}};
			view.Lighting.WormholeRiderCount = 1;
			view.Damage.Scene = true;
			OverlayImage overlay;
			for (int frame = 0; frame < 2; ++frame)
				(void)device.Fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			const auto pixels = CaptureHalf(device.Fixture.Render, OUTPUT, EXTENT, EXTENT);
			std::vector<uint8_t> isGreen(pixels.size());
			size_t count = 0;
			for (size_t index = 0; index < pixels.size(); ++index) {
				const glm::vec4 &pixel = pixels[index];
				isGreen[index] = pixel.g > 2.0f * pixel.r && pixel.g > 2.0f * pixel.b ? 1 : 0;
				count += isGreen[index];
			}
			size_t blobs = 0;
			std::vector<size_t> stack;
			for (size_t start = 0; start < isGreen.size(); ++start) {
				if (isGreen[start] != 1) continue;
				++blobs;
				stack.push_back(start);
				isGreen[start] = 2;
				while (!stack.empty()) {
					const size_t at = stack.back();
					stack.pop_back();
					const size_t x = at % EXTENT;
					const size_t y = at / EXTENT;
					const std::array<std::pair<size_t, bool>, 4> next{
						{{at - 1, x > 0},
						 {at + 1, x + 1 < EXTENT},
						 {at - EXTENT, y > 0},
						 {at + EXTENT, y + 1 < EXTENT}}
					};
					for (const auto &[neighbour, valid] : next) {
						if (!valid || isGreen[neighbour] != 1) continue;
						isGreen[neighbour] = 2;
						stack.push_back(neighbour);
					}
				}
			}
			return std::pair{count, blobs};
		};
		// The rider sinks from w = -0.25 to -0.04: never two blobs, never larger
		// than the step before. What is drawn depends on where it is, not on how
		// long it took, so one row of steps stands for every frame rate.
		constexpr int STEPS = 30;
		size_t first = 0;
		size_t previous = std::numeric_limits<size_t>::max();
		for (int step = 0; step <= STEPS; ++step) {
			const float w = -0.25f * (1.0f - (5.0f / 6.0f) * float(step) / float(STEPS));
			const auto [count, blobs] = look(w);
			INFO("w " << w);
			CHECK(count > 0);
			CHECK(blobs == 1);
			CHECK(count <= previous);
			if (step == 0) first = count;
			previous = count;
		}
		std::cout << "wormhole apparent rider: green " << first << " to " << previous << " over " << STEPS
				  << " steps\n";
		CHECK(previous * 2 < first);
	}

	{
		INFO("a scripted eye flown into a pinched throat and turned draws one view");
		const ShapeCase shape{
			"flythrough", scene::WormholeShape::Sphere, {3.0f, 3.0f, 3.0f}, 0.75f, 0.6f, 0.3f
		};
		CarriedFlight flight(device, shape, 4360);
		// The demo's closed checker rooms, mouth 8 m above each floor: room A
		// red, room B blue, 40 m across in 5 m tiles, flat (emissive) colours.
		const core::Name block = device.Box;
		flight.Instances.clear();
		for (int world = 0; world < 2; ++world) {
			const glm::vec3 dark =
				world == 0 ? glm::vec3(0.85f, 0.08f, 0.06f) : glm::vec3(0.06f, 0.12f, 0.85f);
			const glm::vec3 light = world == 0 ? glm::vec3(1.0f, 0.55f, 0.5f) : glm::vec3(0.5f, 0.6f, 1.0f);
			const glm::vec3 origin{float(world * 200), -8.0f, 0.0f};
			const auto tile = [&](glm::vec3 at, glm::vec3 half, bool useDark) {
				scene::DrawInstance part;
				part.Source = 100 + flight.Instances.size();
				part.Mesh = block;
				const glm::vec3 placed = origin + at;
				part.Frame = core::CFrame(core::Vector3{placed.x, placed.y, placed.z});
				part.HalfExtent = {half.x, half.y, half.z};
				const glm::vec3 colour = useDark ? dark : light;
				part.Tint = {0.0f, 0.0f, 0.0f};
				part.EmissiveTint = {colour.r, colour.g, colour.b};
				part.EmissiveStrength = 1.0f;
				part.CastShadow = false;
				flight.Instances.push_back(part);
			};
			for (int row = 0; row < 8; ++row) {
				for (int column = 0; column < 8; ++column) {
					const float a = -20.0f + (float(row) + 0.5f) * 5.0f;
					const float b = -20.0f + (float(column) + 0.5f) * 5.0f;
					const bool up = (row + column) % 2 == 0;
					tile({a, -0.5f, b}, {2.5f, 0.5f, 2.5f}, up);
					tile({a, 20.5f, b}, {2.5f, 0.5f, 2.5f}, !up);
				}
			}
			for (int row = 0; row < 4; ++row) {
				for (int column = 0; column < 8; ++column) {
					const float height = (float(row) + 0.5f) * 5.0f;
					const float along = -20.0f + (float(column) + 0.5f) * 5.0f;
					const bool up = (row + column) % 2 == 0;
					tile({along, height, -20.5f}, {2.5f, 2.5f, 0.5f}, up);
					tile({along, height, 20.5f}, {2.5f, 2.5f, 0.5f}, !up);
					tile({-20.5f, height, along}, {0.5f, 2.5f, 2.5f}, up);
					tile({20.5f, height, along}, {0.5f, 2.5f, 2.5f}, !up);
				}
			}
		}
		constexpr uint32_t WIDE = 192;
		constexpr uint32_t HIGH = 112;
		SceneTarget wide{WIDE, HIGH};
		flight.Frame.Target = &wide;
		const ecs::Entity eye = flight.World.CreateInstance(scene::CameraClass(), "Flythrough");
		flight.World.GetMutable<scene::Camera>(eye)->Type = scene::CameraType::Scriptable;
		flight.World.SetResource(scene::ActiveCamera{eye});
		// The demo client's pose: in along -Z at 4 m/s to the throat's middle,
		// then a quarter turn about up, eased. It starts a little before the mouth
		// takes it in, turns in half the demo's time and then stands still a moment.
		constexpr float START = 6.0f, TURN_SECONDS = 1.25f;
		const core::Vector3 start{0.0f, 0.0f, START};
		const float capture = 3.0f + 0.3f;
		const float stop = START - capture + (capture - 3.0f * 0.6f) + 0.3f * 0.75f;
		float travelled = 0.0f;
		float turned = 0.0f;
		const auto pose = [&] {
			const float eased = turned * turned * (3.0f - 2.0f * turned);
			const core::Vector3 at = start + core::Vector3{0.0f, 0.0f, -travelled};
			return core::CFrame::LookAt(at, at + core::Vector3{0.0f, 0.0f, -1.0f}) *
				   core::CFrame::Angles(0.0f, eased * std::numbers::pi_v<float> * 0.5f, 0.0f);
		};
		flight.World.Set(eye, scene::Transform{pose()});
		(void)physics::TraverseWormholeCameras(flight.World);

		const std::array<glm::vec3, 4> palette{
			glm::vec3(0.85f, 0.08f, 0.06f),
			glm::vec3(1.0f, 0.55f, 0.5f),
			glm::vec3(0.06f, 0.12f, 0.85f),
			glm::vec3(0.5f, 0.6f, 1.0f),
		};
		// The share of pixels that are no tile colour and have no tile colour
		// beside them: an edge between tiles is a pixel or two wide, a blend of
		// two views is not.
		const auto blended = [&](const std::vector<glm::vec4> &pixels) {
			std::vector<uint8_t> off(pixels.size());
			for (size_t index = 0; index < pixels.size(); ++index)
				off[index] = std::none_of(palette.begin(), palette.end(), [&](const glm::vec3 &colour) {
					const glm::vec3 apart = glm::vec3(pixels[index]) - colour;
					return glm::dot(apart, apart) <= 0.12f * 0.12f;
				});
			size_t count = 0;
			for (uint32_t y = 1; y + 1 < HIGH; ++y) {
				for (uint32_t x = 1; x + 1 < WIDE; ++x) {
					bool core = off[y * WIDE + x] != 0;
					for (int dy = -1; dy <= 1 && core; ++dy)
						for (int dx = -1; dx <= 1 && core; ++dx)
							core = off[(y + dy) * WIDE + (x + dx)] != 0;
					count += core ? 1 : 0;
				}
			}
			return double(count) / double(pixels.size());
		};

		// Whether a pixel has the colour of the tile a ray lands on, as `tile` above laid
		// them out. Nothing at the tiles' edges.
		const auto showsTile = [&](const Landing &landing, const glm::vec4 &pixel) -> std::optional<bool> {
			const glm::dvec3 at = (landing.At + glm::dvec3(20.0, 8.0, 20.0)) / 5.0;
			const glm::dvec2 on = landing.Wall == 0	  ? glm::dvec2(at.y, at.z)
								  : landing.Wall == 1 ? glm::dvec2(at.x, at.z)
													  : glm::dvec2(at.y, at.x);
			const glm::dvec2 tile = glm::floor(on), off = glm::abs(on - tile - 0.5);
			if (std::max(off.x, off.y) > 0.3) return std::nullopt;
			const bool low = landing.At[landing.Wall] < 0.0;
			const bool dark = (int(tile.x + tile.y) % 2 == 0) == low;
			const glm::vec3 colour = palette[size_t(landing.Mouth) * 2 + (dark ? 0 : 1)];
			return glm::distance(glm::vec3(pixel), colour) < 0.2f;
		};

		constexpr int RATE = 60;
		std::vector<glm::vec4> previous;
		std::vector<double> changes;
		double worst = 0.0;
		int worstFrame = 0;
		bool rode = false;
		double leastRight = 1.0;
		size_t held = 0;
		constexpr int STILL = 5;
		for (int frame = 0, still = 0; still < STILL; ++frame) {
			const float seconds = 1.0f / float(RATE);
			if (travelled < stop)
				travelled = std::min(travelled + 4.0f * seconds, stop);
			else if (turned < 1.0f)
				turned = std::min(turned + seconds / TURN_SECONDS, 1.0f);
			else
				++still;
			flight.World.Set(eye, scene::Transform{pose()});
			rode = physics::TraverseWormholeCameras(flight.World) || rode;
			const scene::WorldLighting lighting = scene::LightingOf(flight.World);
			flight.Frame.Lighting.Wormholes = lighting.Wormholes;
			flight.Frame.Lighting.WormholeCount = lighting.WormholeCount;
			flight.Frame.Lighting.WormholeEye = lighting.WormholeEye;
			flight.Frame.CameraFrame = flight.World.Get<scene::Transform>(eye)->Frame;
			flight.Frame.Instances = std::span(flight.Instances);
			flight.Frame.Damage.Scene = true;
			OverlayImage overlay;
			(void)device.Fixture.Render.Render(std::span(&flight.Frame, 1), overlay, nullptr, false);
			std::vector<glm::vec4> pixels = CaptureHalf(device.Fixture.Render, OUTPUT, WIDE, HIGH);
			const double share = blended(pixels);
			// While the eye flies in and while it turns, and from both sides of the middle.
			if (rode && flight.Frame.Lighting.WormholeEye.Inside && frame % 8 == 0) {
				const auto [judged, right] = AgainstLibrary(
					flight.Frame, shape, pixels, 101, {-20.0, -8.0, -20.0}, {20.0, 12.0, 20.0}, showsTile
				);
				INFO("frame " << frame << ": " << right << " of " << judged << " tiles");
				CHECK(judged >= 15);
				CHECK(right * 2 >= judged);
				leastRight = std::min(leastRight, double(right) / double(std::max<size_t>(judged, 1)));
				++held;
			}
			if (share > worst) {
				worst = share;
				worstFrame = frame;
			}
			if (!previous.empty()) changes.push_back(MeanChange(pixels, previous));
			previous = std::move(pixels);
		}
		REQUIRE(rode);
		REQUIRE(flight.World.Has<scene::WormholeRider>(eye));
		const double pop = WorstPop(changes, FLIGHT_POP_FLOOR);
		std::cout << "wormhole flythrough: worst blended share=" << worst << " at frame " << worstFrame
				  << " pop=" << pop << " right=" << leastRight << " in " << held << " frames\n";
		CHECK(held >= 8);
		// 0.14 when the lens blended the frame under the pixel with the cube's
		// view of another point; 0.03 at the blurred capture frame since.
		CHECK(worst < 0.06);
		CHECK(pop <= FLIGHT_POP_RATIO);
	}
}
