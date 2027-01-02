// Where a shadow begins and what it darkens by mistake: things that stand on a floor and on
// rolling ground, in each of the sun's maps and under a high and a low sun, and by a lamp.
// What is in shadow is worked out for every pixel from the shapes themselves.

#include "RenderTypes.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "StageFixture.hpp"

#include <engine/graph/Shadow.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

TEST_SUITE_ID("engine.render.sunmargin")

namespace {
	constexpr uint32_t WIDTH = 400, HEIGHT = 300;
	constexpr float WORLD = 8000.0f;

	// The things that stand there, in units of the ball's radius.
	enum class Ground : uint8_t { Floor, Rolling };
	enum class Thing : uint8_t { Ball, Wall };

	constexpr float WAVE = 0.35f, STEEP = 0.8f;
	constexpr float WALL_LONG = 1.5f, WALL_HIGH = 2.0f, WALL_THIN = 0.125f;

	float HeightOf(Ground ground, float x, float z) {
		if (ground == Ground::Floor) return 0.0f;
		// Level where the thing stands.
		const float away = std::min(1.0f, (x * x + z * z) * 0.04f);
		return STEEP * away * std::sin(x * WAVE + 0.4f) * std::cos(z * WAVE * 1.3f);
	}

	// How far along the ray the thing is met, or a negative number.
	float MeetThing(Thing thing, core::Vector3 from, core::Vector3 way, core::Vector3 &normal) {
		if (thing == Thing::Ball) {
			const core::Vector3 middle{0.0f, 1.0f, 0.0f}, off = from - middle;
			const float along = off.Dot(way), under = along * along - off.Dot(off) + 1.0f;
			if (under < 0.0f) return -1.0f;
			const float root = std::sqrt(under), first = -along - root;
			const float met = first > 1e-4f ? first : -along + root;
			if (met < 1e-4f) return -1.0f;
			normal = from + way * met - middle;
			return met;
		}
		const core::Vector3 low{-WALL_LONG, 0.0f, -WALL_THIN}, high{WALL_LONG, WALL_HIGH, WALL_THIN};
		float enter = 1e-4f, leave = 1e9f;
		const auto clip = [&](float at, float along, float least, float most, core::Vector3 axis) {
			if (std::abs(along) < 1e-9f) {
				if (at < least || at > most) leave = -1.0f;
				return;
			}
			const float one = (least - at) / along, two = (most - at) / along;
			if (std::min(one, two) > enter)
				enter = std::min(one, two), normal = axis * (along > 0 ? -1.0f : 1.0f);
			leave = std::min(leave, std::max(one, two));
		};
		clip(from.X, way.X, low.X, high.X, {1.0f, 0.0f, 0.0f});
		clip(from.Y, way.Y, low.Y, high.Y, {0.0f, 1.0f, 0.0f});
		clip(from.Z, way.Z, low.Z, high.Z, {0.0f, 0.0f, 1.0f});
		return leave > enter ? enter : -1.0f;
	}

	float MeetGround(Ground ground, core::Vector3 from, core::Vector3 way) {
		if (ground == Ground::Floor) return way.Y < 0.0f ? -from.Y / way.Y : -1.0f;
		// Only between the lowest and the highest ground.
		float at = 0.02f, last = 80.0f;
		if (way.Y < 0.0f) {
			at = std::max(at, (STEEP - from.Y) / way.Y);
			last = (-STEEP - from.Y) / way.Y;
		} else
			last = std::min(last, (STEEP - from.Y) / std::max(way.Y, 1e-6f));
		const auto over = [&](float t) {
			const core::Vector3 point = from + way * t;
			return point.Y - HeightOf(ground, point.X, point.Z);
		};
		for (float step = 0.1f; at < last; at += step) {
			if (over(at + step) > 0.0f) continue;
			float low = at, high = at + step;
			for (int half = 0; half < 16; ++half)
				(over((low + high) * 0.5f) > 0.0f ? low : high) = (low + high) * 0.5f;
			return high;
		}
		return -1.0f;
	}

	assets::MeshData BallMesh(const int ROUND = 96) {
		assets::MeshData mesh;
		const int DOWN = ROUND / 2;
		for (int down = 0; down <= DOWN; ++down)
			for (int round = 0; round <= ROUND; ++round) {
				const float a = float(round) / ROUND * 2.0f * std::numbers::pi_v<float>,
							b = float(down) / DOWN * std::numbers::pi_v<float>;
				const core::Vector3 way{std::sin(b) * std::cos(a), std::cos(b), std::sin(b) * std::sin(a)};
				mesh.Vertices.push_back({{way.X, way.Y, way.Z}, {way.X, way.Y, way.Z}, {0, 0}});
			}
		for (uint32_t down = 0; down < uint32_t(DOWN); ++down)
			for (uint32_t round = 0; round < uint32_t(ROUND); ++round) {
				const uint32_t at = down * (ROUND + 1) + round, below = at + ROUND + 1;
				for (const uint32_t index : {at, at + 1, below, at + 1, below + 1, below})
					mesh.Indices.push_back(index);
			}
		mesh.ComputeBounds();
		return mesh;
	}

	// Ground of one side only, 40 units each way.
	assets::MeshData RollingMesh() {
		assets::MeshData mesh;
		constexpr int SIDE = 320;
		constexpr float HALF = 40.0f;
		const auto high = [](float x, float z) { return HeightOf(Ground::Rolling, x, z); };
		for (int row = 0; row <= SIDE; ++row)
			for (int column = 0; column <= SIDE; ++column) {
				const float x = (float(column) / SIDE * 2 - 1) * HALF, z = (float(row) / SIDE * 2 - 1) * HALF;
				const core::Vector3 normal =
					core::Vector3{
						high(x - 0.05f, z) - high(x + 0.05f, z), 0.1f, high(x, z - 0.05f) - high(x, z + 0.05f)
					}
						.Unit();
				mesh.Vertices.push_back({{x, high(x, z), z}, {normal.X, normal.Y, normal.Z}, {0, 0}});
			}
		for (uint32_t row = 0; row < SIDE; ++row)
			for (uint32_t column = 0; column < SIDE; ++column) {
				const uint32_t at = row * (SIDE + 1) + column, below = at + SIDE + 1;
				for (const uint32_t index : {at, below, at + 1, at + 1, below, below + 1})
					mesh.Indices.push_back(index);
			}
		mesh.ComputeBounds();
		return mesh;
	}

	// Which of the sun's maps answers, by how far away and how large the things are.
	enum class Map : uint8_t { Near, Middle, Far, Fine };
	constexpr const char *MAPS[] = {"near", "middle", "far", "fine"};
	// Of the fine map.
	constexpr float FINE_REACH = 12.0f;

	struct Found {
		// Metres of floor behind the foot, away from the sun, that are lit and should not be.
		float Strip = 0.0f;
		float Texel = 0.0f;
		size_t Shadow = 0, Leaked = 0, Lit = 0, Specks = 0;
	};

	struct MarginStage : Stage {
		MarginStage() : Stage(WIDTH, HEIGHT) {
			REQUIRE(Fixture.Render.AddMesh(core::Name("margin.ball"), BallMesh()));
			REQUIRE(Fixture.Render.AddMesh(core::Name("margin.rolling"), RollingMesh()));
			Use(Raster());
		}

		void Put(const char *mesh, core::Vector3 at, core::Vector3 half) {
			scene::DrawInstance row;
			row.Source = Rows.size() + 1;
			if (mesh != nullptr) row.Mesh = core::Name(mesh);
			row.Texture = core::Name("stage.white");
			row.Frame.Position = at;
			row.HalfExtent = half;
			row.Tint = {0.6f, 0.6f, 0.6f};
			row.SpecularFactor = 0.0f;
			Rows.push_back(row);
		}

		// @param behind Looks from the shaded side and not from the sun's.
		Found Look(Map map, Ground ground, Thing thing, float degrees, bool behind) {
			const float high = degrees * std::numbers::pi_v<float> / 180.0f;
			// Off the axes, so no edge lies along the map's own rows.
			const core::Vector3 flat = core::Vector3{0.35f, 0.0f, 0.94f}.Unit();
			const core::Vector3 toSun = (flat * -std::cos(high) + core::Vector3{0, std::sin(high), 0}).Unit();
			const float half = WORLD * std::sqrt(2.0f);
			Found found;
			found.Texel = map == Map::Fine ? 2.0f * FINE_REACH / float(SHADOW_RESOLUTION)
						  : map == Map::Near
							  ? 2.0f * graph::DIRECTIONAL_SHADOW_REACH / float(SHADOW_RESOLUTION)
						  : map == Map::Middle
							  ? 2.0f * SUN_MIDDLE_REACH / float(SUN_CASCADE_TILES * SUN_CASCADE_RESOLUTION)
							  : 2.0f * half / float(SUN_CASCADE_TILES * SUN_CASCADE_RESOLUTION);
			View.Lighting.SunShadows.FineDistance = map == Map::Fine ? FINE_REACH : 0.0f;
			// The ball of the near map is 1.6 m across, and in the others as many texels.
			const float unit =
				0.8f * found.Texel / (2.0f * graph::DIRECTIONAL_SHADOW_REACH / SHADOW_RESOLUTION);
			Rows.clear();
			Put(nullptr, {0, ground == Ground::Floor ? -1.0f : -4.0f * unit - 1.0f, 0}, {WORLD, 1.0f, WORLD});
			if (ground == Ground::Rolling) {
				float most = 0.0f;
				for (const auto &vertex : RollingMesh().Vertices)
					most = std::max(most, std::abs(vertex.Position[1]));
				Put("margin.rolling", {0, 0, 0}, {40.0f * unit, most * unit, 40.0f * unit});
			}
			if (thing == Thing::Ball)
				Put("margin.ball", {0, unit, 0}, {unit, unit, unit});
			else
				Put(nullptr,
					{0, WALL_HIGH * 0.5f * unit, 0},
					core::Vector3{WALL_LONG, WALL_HIGH * 0.5f, WALL_THIN} * unit);
			const float away = (map == Map::Near || map == Map::Fine ? 20.0f : 25.0f) * unit;
			const core::Vector3 aim =
				flat * ((behind ? 2.0f : -1.0f) * unit) + core::Vector3{0, 0.5f * unit, 0};
			const core::Vector3 eye =
				aim + (flat * (behind ? 0.8f : -0.8f) + core::Vector3{0, 0.6f, 0}).Unit() * away;
			View.CameraFrame = core::CFrame::LookAt(eye, aim);
			View.Camera.FieldOfViewRadians = 0.32f;
			View.Camera.NearPlane = away * 0.2f;
			View.Camera.FarPlane = away * 20.0f;
			View.Lighting.Direction = toSun * -1.0f;
			View.Lighting.Direct = {1.5f, 1.5f, 1.5f};
			const auto picture = [&](bool casts) {
				for (scene::DrawInstance &row : Rows)
					row.CastShadow = casts;
				for (int frame = 0; frame < 3; ++frame)
					Draw();
				return Capture("image-export");
			};
			const HdrImage plain = picture(false), lit = picture(true);
			const std::string name = std::string("margin-") + MAPS[size_t(map)] +
									 (ground == Ground::Floor ? "-floor" : "-rolling") +
									 (thing == Thing::Ball ? "-ball-" : "-wall-") +
									 std::to_string(int(degrees)) + (behind ? "-behind" : "-before");
			lit.Save(name);
			const glm::mat4 back = glm::inverse(
				scene::ResolveCamera(View.CameraFrame, View.Camera, float(WIDTH) / float(HEIGHT))
					.ViewProjection
			);
			const auto place = [&](float x, float y, float depth) {
				const glm::vec4 at = back * glm::vec4(x / WIDTH * 2 - 1, 1 - y / HEIGHT * 2, depth, 1.0f);
				return core::Vector3{at.x, at.y, at.z} * (1.0f / at.w);
			};
			// Whether the sun is hidden from a place, in units of the ball.
			const auto hidden = [&](core::Vector3 at) {
				core::Vector3 unused;
				return MeetThing(thing, at, toSun, unused) >= 0.0f ||
					   (ground == Ground::Rolling && MeetGround(ground, at, toSun) >= 0.0f);
			};
			// An edge may be this far off: the taps reach a texel to each side.
			const float soft = 1.6f * found.Texel / unit;
			const core::Vector3 side = core::Vector3{flat.Z, 0, -flat.X}, up = toSun.Cross(side).Unit();
			HdrImage marks = lit;
			// Where behind the foot the floor comes into view, and where it is first in shade.
			float visible = 1e9f, shaded = 1e9f;
			for (uint32_t y = 0; y < HEIGHT; ++y)
				for (uint32_t x = 0; x < WIDTH; ++x) {
					const core::Vector3 from = place(float(x) + 0.5f, float(y) + 0.5f, 0.0f) * (1.0f / unit);
					const core::Vector3 way =
						(place(float(x) + 0.5f, float(y) + 0.5f, 0.5f) * (1.0f / unit) - from).Unit();
					core::Vector3 normal{0, 1, 0};
					const float met = MeetThing(thing, from, way, normal),
								floor = MeetGround(ground, from, way);
					if (met < 0.0f && floor < 0.0f) continue;
					const bool onThing = met >= 0.0f && (floor < 0.0f || met < floor);
					core::Vector3 at = from + way * (onThing ? met : floor);
					if (!onThing && ground == Ground::Rolling)
						normal =
							core::Vector3{
								HeightOf(ground, at.X - 0.02f, at.Z) - HeightOf(ground, at.X + 0.02f, at.Z),
								0.04f,
								HeightOf(ground, at.X, at.Z - 0.02f) - HeightOf(ground, at.X, at.Z + 0.02f)
							}
								.Unit();
					else if (!onThing)
						normal = {0, 1, 0};
					// Where the sun hardly shines there is nothing to see of either fault.
					const float before = plain.At(x, y).x;
					if (normal.Dot(toSun) < 0.03f || before < 0.005f) continue;
					at = at + normal * 0.003f;
					const bool dark = hidden(at);
					const float seen = lit.At(x, y).x / before;
					bool edge = false;
					for (int turn = 0; turn < 8 && !edge; ++turn) {
						const float angle = float(turn) * std::numbers::pi_v<float> / 4.0f;
						core::Vector3 beside = at + (side * std::cos(angle) + up * std::sin(angle)) * soft;
						// Back onto the surface the place is on, along the light.
						const float off = (at - beside).Dot(normal) / toSun.Dot(normal);
						beside = beside + toSun * off + normal * 0.003f;
						edge = hidden(beside) != dark;
					}
					if (dark && !onThing) {
						const float behindFoot = at.Dot(flat), across = std::abs(at.Dot(side));
						const float foot = thing == Thing::Ball ? 0.0f : WALL_THIN;
						if (across < 0.1f && behindFoot > foot) {
							visible = std::min(visible, behindFoot);
							if (seen <= 0.5f) shaded = std::min(shaded, behindFoot);
						}
					}
					if (dark) {
						++found.Shadow;
						if (seen > 0.5f && !edge)
							++found.Leaked, marks.Pixels[size_t(y) * WIDTH + x] = {1, 0, 0, 1};
					} else if (!edge) {
						++found.Lit;
						if (seen < 0.7f)
							++found.Specks, marks.Pixels[size_t(y) * WIDTH + x] = {0, 0.3f, 1, 1};
					}
				}
			if (visible < 1e9f) found.Strip = (std::min(shaded, 1e6f) - visible) * unit;
			marks.Save(name + "-marks");
			return found;
		}
	};
}

TEST_CASE("the shade of a ball under a low sun begins at its foot", "[render][shadow][gpu]") {
	MarginStage stage;
	// An edge may be off by some of the texels of the map that is asked for, so the fine map has to be read.
	const Map map = GENERATE(Map::Near, Map::Fine);
	const Found found = stage.Look(map, Ground::Floor, Thing::Ball, 15.0f, true);
	CHECK((RendererAccess::State(stage.Fixture.Render)->Beams.SunFineRegion.x > 0.0f) == (map == Map::Fine));
	INFO("lit for " << found.Strip << " m behind the foot, a texel is " << found.Texel << " m");
	INFO(found.Leaked << " of " << found.Shadow << " pixels in shadow are lit");
	INFO(found.Specks << " of " << found.Lit << " pixels in the sun are dark");
	CHECK(found.Shadow > 5'000);
	CHECK(found.Strip < 4.0f * found.Texel);
	CHECK(found.Specks < found.Lit / 1'000);
}

// A ball of few faces is shaded by smooth normals. Close to where its day ends a face may look away from
// the sun while its normals do not yet, and lies in its own shade. That may cost no light worth seeing.
TEST_CASE("a large ball of few faces does not shade its own day", "[render][shadow][gpu]") {
	MarginStage stage;
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("margin.coarse"), BallMesh(24)));
	const float half = GENERATE(1.0f, 4.0f);
	stage.Put("margin.coarse", {0, 0, 0}, {half, half, half});
	const core::Vector3 toSun = core::Vector3{0.8f, 0.5f, 0.33f}.Unit();
	stage.View.Lighting.Direction = toSun * -1.0f;
	stage.View.Lighting.Direct = {1.5f, 1.5f, 1.5f};
	stage.View.CameraFrame = core::CFrame::LookAt({0, 0, half * 6}, {0, 0, 0});
	stage.View.Camera.FieldOfViewRadians = 0.4f;
	const auto picture = [&](bool casts) {
		stage.Rows.back().CastShadow = casts;
		for (int frame = 0; frame < 3; ++frame)
			stage.Draw();
		return stage.Capture("image-export");
	};
	const HdrImage plain = picture(false), lit = picture(true);
	lit.Save("margin-coarse-" + std::to_string(int(half)));
	float brightest = 0.0f, most = 0.0f;
	size_t seen = 0, lost = 0;
	for (size_t index = 0; index < plain.Pixels.size(); ++index) {
		const float before = plain.Pixels[index].x, gone = before - lit.Pixels[index].x;
		brightest = std::max(brightest, before);
		most = std::max(most, gone);
		seen += before > 0.0f;
		lost += gone > 0.02f;
	}
	INFO(
		"a ball of " << half * 2 << " m, brightest " << brightest << ", most lost " << most << ", " << lost
					 << " of " << seen << " pixels"
	);
	CHECK(seen > 10'000);
	CHECK(most < brightest * 0.15f);
	CHECK(lost < seen / 16);
}

// The sun stands over a shut room with walls and a roof of one slab each. The near map's texel is about
// 9 cm, so a slab of 20 cm is as thin as they come.
TEST_CASE("a shut room of single slabs lets no sun in at its joints", "[render][shadow][gpu]") {
	const float thick = GENERATE(0.2f, 0.4f);
	const float degrees = GENERATE(20.0f, 45.0f, 70.0f);
	Stage stage(WIDTH, HEIGHT);
	stage.Use(Raster());
	stage.View.Lighting.SunShadows.FineDistance = GENERATE(0.0f, FINE_REACH);
	const auto slab = [&](core::Vector3 low, core::Vector3 high) {
		scene::DrawInstance row;
		row.Source = stage.Rows.size() + 1;
		row.Texture = core::Name("stage.white");
		row.Frame.Position = (low + high) * 0.5f;
		row.HalfExtent = (high - low) * 0.5f;
		row.Tint = {0.6f, 0.6f, 0.6f};
		row.SpecularFactor = 0.0f;
		stage.Rows.push_back(row);
	};
	constexpr float X = 4, Y = 3, Z = 3;
	slab({-40, -1, -40}, {40, 0, 40});
	slab({-X - thick, Y, -Z - thick}, {X + thick, Y + thick, Z + thick});
	slab({-X - thick, 0, -Z - thick}, {-X, Y, Z + thick});
	slab({X, 0, -Z - thick}, {X + thick, Y, Z + thick});
	slab({-X, 0, -Z - thick}, {X, Y, -Z});
	slab({-X, 0, Z}, {X, Y, Z + thick});
	const float high = degrees * std::numbers::pi_v<float> / 180.0f;
	const core::Vector3 flat = core::Vector3{0.35f, 0.0f, 0.94f}.Unit();
	stage.View.Lighting.Direction = flat * -std::cos(high) + core::Vector3{0, -std::sin(high), 0};
	stage.View.Lighting.Direct = {4, 4, 4};
	stage.View.Camera.FieldOfViewRadians = 1.4f;
	size_t lit = 0;
	for (const core::Vector3 aim : {core::Vector3{-3, 1.5f, -3}, core::Vector3{3, 1.5f, 3}}) {
		stage.View.CameraFrame = core::CFrame::LookAt(aim * -0.8f + core::Vector3{0, 2.7f, 0}, aim);
		for (int frame = 0; frame < 3; ++frame)
			stage.Draw();
		const HdrImage picture = stage.Capture("image-export");
		picture.Save("margin-room-" + std::to_string(int(degrees)) + (aim.X < 0 ? "-far" : "-near"));
		for (const glm::vec4 &pixel : picture.Pixels)
			lit += pixel.g > 0.02f;
	}
	INFO("slabs of " << thick << " m under a sun at " << degrees << " degrees, " << lit << " pixels lit");
	// Of 240 thousand.
	CHECK(lit < 5);
}

// A lamp stands `away` units from a ball or a wall, one unit being the ball's radius, or hangs over a shut
// room of slabs a hand thick.
TEST_CASE(
	"a lamp's shadow begins at the foot of a thing and stays out of a shut room", "[render][lamp][gpu]"
) {
	MarginStage stage;
	const float away = GENERATE(2.5f, 8.0f, 25.0f);
	SceneLight &lamp = stage.Lights.emplace_back();
	lamp.Range = away * 3.0f;
	lamp.Shadows = true;
	stage.View.Lighting.Direct = {0, 0, 0};
	stage.View.Camera.FieldOfViewRadians = 0.5f;
	const core::Vector3 flat = core::Vector3{0.35f, 0.0f, 0.94f}.Unit();
	const auto place = [&](const glm::mat4 &back, float x, float y, float depth) {
		const glm::vec4 at = back * glm::vec4(x / WIDTH * 2 - 1, 1 - y / HEIGHT * 2, depth, 1.0f);
		return core::Vector3{at.x, at.y, at.z} * (1.0f / at.w);
	};
	const auto look = [&](bool shadows) {
		lamp.Shadows = shadows;
		for (int frame = 0; frame < 3; ++frame)
			stage.Draw();
		return stage.Capture("image-export");
	};
	for (const Thing thing : {Thing::Ball, Thing::Wall})
		for (const float degrees : {25.0f, 60.0f})
			for (const bool behind : {false, true}) {
				const float high = degrees * std::numbers::pi_v<float> / 180.0f;
				lamp.Position = (flat * -std::cos(high) + core::Vector3{0, std::sin(high), 0}) * away +
								core::Vector3{0, 0.5f, 0};
				const float strong = away * away * 1.5f;
				lamp.Colour = {strong, strong, strong};
				stage.Rows.clear();
				stage.Put(nullptr, {0, -1, 0}, {60, 1, 60});
				if (thing == Thing::Ball)
					stage.Put("margin.ball", {0, 1, 0}, {1, 1, 1});
				else
					stage.Put(nullptr, {0, WALL_HIGH * 0.5f, 0}, {WALL_LONG, WALL_HIGH * 0.5f, WALL_THIN});
				const core::Vector3 aim = flat * (behind ? 1.0f : -0.6f) + core::Vector3{0, 0.5f, 0};
				stage.View.CameraFrame = core::CFrame::LookAt(
					aim + (flat * (behind ? 0.8f : -0.8f) + core::Vector3{0.3f, 0.7f, 0}).Unit() * 9.0f, aim
				);
				const HdrImage plain = look(false), lit = look(true);
				lit.Save(
					std::string("margin-lamp-") + (thing == Thing::Ball ? "ball-" : "wall-") +
					std::to_string(int(away)) + "-" + std::to_string(int(degrees)) +
					(behind ? "-behind" : "-before")
				);
				const glm::mat4 back = glm::inverse(
					scene::ResolveCamera(stage.View.CameraFrame, stage.View.Camera, float(WIDTH) / HEIGHT)
						.ViewProjection
				);
				const float texel = 2.0f * away / float(SHADOW_RESOLUTION);
				size_t shade = 0, leaked = 0, open = 0, specks = 0;
				for (uint32_t y = 0; y < HEIGHT; ++y)
					for (uint32_t x = 0; x < WIDTH; ++x) {
						const core::Vector3 from = place(back, float(x) + 0.5f, float(y) + 0.5f, 0.0f);
						const core::Vector3 way =
							(place(back, float(x) + 0.5f, float(y) + 0.5f, 0.5f) - from).Unit();
						core::Vector3 normal{0, 1, 0}, unused;
						const float met = MeetThing(thing, from, way, normal),
									floor = MeetGround(Ground::Floor, from, way);
						const bool onThing = met >= 0.0f && (floor < 0.0f || met < floor);
						if (!onThing && floor < 0.0f) continue;
						if (!onThing) normal = {0, 1, 0};
						const core::Vector3 at = from + way * (onThing ? met : floor) + normal * 0.002f;
						const core::Vector3 toLamp = (lamp.Position - at).Unit();
						const float before = plain.At(x, y).x;
						if (normal.Dot(toLamp) < 0.08f || before < 0.01f) continue;
						const auto hidden = [&](core::Vector3 point) {
							return MeetThing(thing, point, (lamp.Position - point).Unit(), unused) >= 0.0f;
						};
						const bool dark = hidden(at);
						const core::Vector3 side = normal.Cross(toLamp).Unit(), up = side.Cross(normal);
						// Two texels and a half, longer on what the light grazes, and the ball's own faces.
						const float soft = 0.02f + 2.5f * texel / normal.Dot(toLamp);
						bool edge = false;
						for (int turn = 0; turn < 8 && !edge; ++turn) {
							const float angle = float(turn) * std::numbers::pi_v<float> / 4.0f;
							const core::Vector3 beside =
								at + (side * std::cos(angle) + up * std::sin(angle)) * soft;
							edge = hidden(beside) != dark;
						}
						if (edge) continue;
						const float seen = lit.At(x, y).x / before;
						(dark ? shade : open)++;
						if (dark && seen > 0.05f) ++leaked;
						if (!dark && seen < 0.95f) ++specks;
					}
				INFO(
					(thing == Thing::Ball ? "ball" : "wall")
					<< " lamp " << away << " off at " << degrees << (behind ? " behind" : " before")
					<< ", leaked " << leaked << " of " << shade << ", specks " << specks << " of " << open
				);
				CHECK(open > 5'000);
				CHECK(leaked <= shade / 500);
				CHECK(specks <= open / 2'000);
			}

	constexpr float X = 4, Y = 3, Z = 3, THICK = 0.1f;
	stage.Rows.clear();
	const auto slab = [&](core::Vector3 low, core::Vector3 high) {
		stage.Put(nullptr, (low + high) * 0.5f, (high - low) * 0.5f);
	};
	slab({-60, -1, -60}, {60, 0, 60});
	slab({-X - THICK, Y, -Z - THICK}, {X + THICK, Y + THICK, Z + THICK});
	slab({-X - THICK, 0, -Z - THICK}, {-X, Y, Z + THICK});
	slab({X, 0, -Z - THICK}, {X + THICK, Y, Z + THICK});
	slab({-X, 0, -Z - THICK}, {X, Y, -Z});
	slab({-X, 0, Z}, {X, Y, Z + THICK});
	lamp.Position = core::Vector3{1.0f, Y, 1.5f} + core::Vector3{0.3f, 0.5f, 0.6f}.Unit() * away;
	stage.View.Camera.FieldOfViewRadians = 1.4f;
	size_t lit = 0;
	for (const core::Vector3 aim : {core::Vector3{-3, 1.5f, -3}, core::Vector3{3, 1.5f, 3}}) {
		stage.View.CameraFrame = core::CFrame::LookAt(aim * -0.8f + core::Vector3{0, 2.7f, 0}, aim);
		const HdrImage picture = look(true);
		picture.Save("margin-lamp-room-" + std::to_string(int(away)) + (aim.X < 0 ? "-far" : "-near"));
		for (const glm::vec4 &pixel : picture.Pixels)
			lit += pixel.g > 0.02f;
	}
	INFO("a lamp " << away << " m from a shut room, " << lit << " pixels lit");
	CHECK(lit == 0);
}

TEST_CASE("the margin of the sun's maps, in every one of them", "[.][margin-table]") {
	MarginStage stage;
	for (const Map map : {Map::Fine, Map::Near, Map::Middle, Map::Far})
		for (const Ground ground : {Ground::Floor, Ground::Rolling})
			for (const Thing thing : {Thing::Ball, Thing::Wall})
				for (const float degrees : {5.0f, 15.0f, 45.0f, 80.0f}) {
					const Found behind = stage.Look(map, ground, thing, degrees, true);
					const Found before = stage.Look(map, ground, thing, degrees, false);
					std::printf(
						"%-6s %-7s %-4s %2.0f  strip %7.3f m %5.1f texels  leaked %6zu of %6zu  "
						"specks %5zu of %6zu\n",
						MAPS[size_t(map)],
						ground == Ground::Floor ? "floor" : "rolling",
						thing == Thing::Ball ? "ball" : "wall",
						double(degrees),
						double(behind.Strip),
						double(behind.Strip / behind.Texel),
						behind.Leaked + before.Leaked,
						behind.Shadow + before.Shadow,
						behind.Specks + before.Specks,
						behind.Lit + before.Lit
					);
					std::fflush(stdout);
				}
}
