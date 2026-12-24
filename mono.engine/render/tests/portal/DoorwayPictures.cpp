// Doorways between worlds held on one machine: which of them get a picture,
// that a picture is what the far world's own eye sees, and that a doorway
// inside a picture shows a picture too, round a loop without an end.

#include "../WormholeGpuFixture.hpp"
#include "portal/DoorwayImage.hpp"
#include "portal/WormholeLens.hpp"

#include <engine/effects/ProjectedDecals.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/portal/DoorwayPictures.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <iostream>
#include <numbers>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.doorwaypictures")
TEST_DEPENDS("engine.render.wormholelens")

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

namespace {
	const core::Name ONE("door.one");
	const core::Name TWO("door.two");
	const core::Name THREE("door.three");

	// A flat door at `at`, facing along +Z before `turn`, into `world`, whose own
	// door stands at `far`. A walk straight through one leaves the other
	// straight ahead.
	scene::WormholeState Door(uint64_t entity, core::CFrame at, core::Name world, core::CFrame far) {
		scene::WormholeState pair;
		pair.FrameA = at;
		pair.FrameB = far;
		pair.EntityA = entity;
		pair.EntityB = entity + 100;
		pair.Shape = scene::WormholeShape::Box;
		pair.Size = {2.0f, 2.5f, 0.05f};
		pair.Depth = 0.001f;
		pair.Softness = 0.001f;
		pair.RemoteSide = 1;
		pair.RemoteWorld = world;
		return pair;
	}

	core::CFrame At(float x, float y, float z) {
		return core::CFrame{core::Vector3{x, y, z}};
	}

	glm::mat4 Lens(const scene::Camera &camera, float aspect) {
		return scene::ResolveCamera(core::CFrame{}, camera, aspect).Projection;
	}
}

TEST_CASE("every doorway in sight or behind another gets one picture", "[render][wormhole][doorway]") {
	// A leads from one to two, where C stands 40 past B and leads back to D,
	// and D leads on to C's room. The eye looks at A down -Z.
	const std::array one{
		Door(1, At(0, 3, 0), TWO, At(0, 3, 500)),
		Door(4, At(30, 3, 0), TWO, At(0, 3, 460)),
	};
	const std::array two{
		Door(2, At(0, 3, 500), ONE, At(0, 3, 0)),
		Door(3, At(0, 3, 460), ONE, At(30, 3, 0)),
		Door(5, At(8, 3, 480), THREE, At(0, 3, 0)),
	};
	const std::array worlds{DoorwayWorld{ONE, one}, DoorwayWorld{TWO, two}};
	DoorwayFrame frame;
	frame.Worlds = worlds;
	frame.Camera = core::CFrame::LookAt({0, 3, 10}, {0, 3, 0});
	frame.Lens.FieldOfViewRadians = 1.0f;
	frame.Width = 640;
	frame.Height = 360;
	frame.Projection = Lens(frame.Lens, 640.0f / 360.0f);
	std::array<DoorwayShot, MAX_DOORWAY_PICTURES> shots{};

	const auto plan = [&] { return PlanDoorways(frame, {}, shots); };
	REQUIRE(plan() == 2);
	CHECK(shots[0].Mouth == 1);
	CHECK(shots[0].From == 0);
	CHECK(shots[0].Into == 1);
	CHECK(shots[0].Depth == 0);
	CHECK((shots[0].Eye.Position - core::Vector3{0, 3, 510}).Magnitude() < 1e-3f);
	CHECK(shots[0].Away == Catch::Approx(10.0f));
	// C through A. B, the plane the eye came through, is not looked back into,
	// nor A again behind C, and nobody holds world three.
	CHECK(shots[1].Mouth == 3);
	CHECK(shots[1].From == 1);
	CHECK(shots[1].Into == 0);
	CHECK(shots[1].Depth == 1);
	CHECK((shots[1].Eye.Position - core::Vector3{30, 3, 50}).Magnitude() < 1e-3f);
	CHECK(shots[1].Pixels < shots[0].Pixels / 4);

	// A picture holds the doorway's own pixels of the eye's image: a point of
	// the opening lands in both at the same place.
	for (const DoorwayShot &shot : std::span(shots).first(1)) {
		CHECK(shot.Width < frame.Width);
		CHECK(shot.Width % 64 == 0);
		const auto seen = scene::ResolveSurfaceCamera(frame.Camera, frame.Projection).ViewProjection;
		for (const glm::vec4 point : {glm::vec4{-1.5f, 1.0f, 0, 1}, glm::vec4{1.2f, 5.0f, 0, 1}}) {
			const glm::vec4 screen = seen * point;
			const glm::vec4 picture = shot.FromWorld * point;
			const float x = (0.5f + 0.5f * screen.x / screen.w) * float(frame.Width);
			const float y = (0.5f - 0.5f * screen.y / screen.w) * float(frame.Height);
			const float px = (0.5f + 0.5f * picture.x / picture.w) * float(shot.Width) + float(shot.Left);
			const float py = (0.5f - 0.5f * picture.y / picture.w) * float(shot.Height) + float(shot.Top);
			CHECK(px == Catch::Approx(x).margin(0.01));
			CHECK(py == Catch::Approx(y).margin(0.01));
		}
	}

	// A picture keeps its size until it is far too large.
	const auto width = shots[0].Width;
	const auto held = [&](size_t, uint64_t) { return std::array<uint32_t, 2>{width + 128, 0}; };
	REQUIRE(PlanDoorways(frame, held, shots) == 2);
	CHECK(shots[0].Width == width + 128);
	const auto huge = [&](size_t, uint64_t) { return std::array<uint32_t, 2>{width + 192, 0}; };
	REQUIRE(PlanDoorways(frame, huge, shots) == 2);
	CHECK(shots[0].Width == width);

	// What the eye's frame allows: how many doors deep, how sharp each level is, and
	// how many pixels in all, spent from the screen inward.
	REQUIRE(plan() == 2);
	const std::array full{shots[0], shots[1]};
	CHECK(full[0].DrawnWidth == full[0].Width);
	frame.Recursion.Depth = 1;
	CHECK(plan() == 1);
	frame.Recursion = {};
	frame.Recursion.Scale = 0.5f;
	REQUIRE(plan() == 2);
	CHECK(shots[0].DrawnWidth == full[0].Width / 2);
	CHECK(shots[1].DrawnWidth == full[1].Width / 4);
	CHECK(shots[0].Width == full[0].Width);
	CHECK(shots[0].FromWorld == full[0].FromWorld);
	const auto area = [](const DoorwayShot &shot) { return uint64_t(shot.DrawnWidth) * shot.DrawnHeight; };
	frame.Recursion = {};
	frame.Recursion.Pixels = area(full[0]);
	REQUIRE(plan() == 1);
	CHECK(shots[0].DrawnWidth == full[0].Width);
	frame.Recursion.Pixels = area(full[0]) + area(full[1]) / 2;
	REQUIRE(plan() == 2);
	CHECK(shots[1].DrawnWidth == full[1].Width / 2);
	frame.Recursion.Pixels = area(full[0]) / 2;
	REQUIRE(plan() >= 1);
	CHECK(shots[0].DrawnWidth == full[0].Width / 2);
	CHECK(area(shots[0]) <= frame.Recursion.Pixels);
	frame.Recursion.Pixels = area(full[0]) / 100;
	CHECK(plan() == 0);
	frame.Recursion = {};

	// Looking away sees none, a full list keeps the nearest, an unheld far
	// world gives nothing to draw, and a bent door has no picture.
	CHECK(PlanDoorways(frame, {}, std::span(shots).first(1)) == 1);
	frame.Worlds = std::span(worlds).first(1);
	CHECK(plan() == 0);
	frame.Worlds = worlds;
	frame.Camera = core::CFrame::LookAt({0, 3, 10}, {0, 3, 20});
	CHECK(plan() == 0);
	auto bent = one;
	bent[0].Depth = 0.6f;
	const std::array bentWorlds{DoorwayWorld{ONE, bent}, DoorwayWorld{TWO, two}};
	frame.Worlds = bentWorlds;
	frame.Camera = core::CFrame::LookAt({0, 3, 10}, {0, 3, 0});
	CHECK(plan() == 0);
}

namespace {
	// Two worlds and the pictures between them, drawn the way a host does.
	struct Rooms {
		WormholeDevice &Device;
		DoorwayPictures Doors;
		std::array<std::vector<scene::DrawInstance>, 2> Rows;
		std::array<std::vector<scene::WormholeState>, 2> Pairs;
		std::array<effects::DecalFrame, 2> Paint;
		View Display;
		SceneTarget Target;
		size_t Drawn = 0;
		// How much of world two is held.
		float Reach = 0.0f;
		graph::RecursionSettings Recursion;
		core::Name Inner;

		Rooms(WormholeDevice &device, uint32_t width, uint32_t height)
			: Device(device), Target{width, height} {
			Display.World = 9100;
			Display.WorldName = ONE;
			Display.Pipeline = device.Pipeline;
			Display.Target = &Target;
			Display.Camera.FieldOfViewRadians = 1.1f;
			Display.Camera.NearPlane = 0.05f;
			Display.Camera.FarPlane = 400.0f;
			Display.OverrideLighting = true;
			Display.Damage.Scene = true;
		}
		~Rooms() {
			Doors.Clear(Device.Fixture.Render);
		}

		void Light(View &view, size_t world, bool pairs = true) const {
			view.Lighting = {};
			view.Lighting.FogColor = {0.5f, 0.5f, 0.5f};
			view.Lighting.WormholeCount = pairs ? Pairs[world].size() : 0;
			std::copy_n(Pairs[world].begin(), view.Lighting.WormholeCount, view.Lighting.Wormholes.begin());
		}

		void Pictures(const core::CFrame &eye) {
			const std::array worlds{DoorwayWorld{ONE, Pairs[0]}, DoorwayWorld{TWO, Pairs[1], Reach}};
			DoorwayFrame frame;
			frame.Worlds = worlds;
			frame.Camera = eye;
			frame.Lens = Display.Camera;
			frame.Width = Target.Width;
			frame.Height = Target.Height;
			frame.Projection = Lens(Display.Camera, float(Target.Width) / float(Target.Height));
			frame.Recursion = Recursion;
			frame.Pipeline = Inner;
			Drawn = Doors.Draw(Device.Fixture.Render, frame, [&](size_t world, View &view) {
				view.World = 9100 + world;
				view.WorldName = world == 0 ? ONE : TWO;
				view.Instances = Rows[world];
				view.Decals = &Paint[world];
				Light(view, world);
				return DoorwayPictures::Bound{true, nullptr, 0.0};
			});
		}

		std::vector<glm::vec4> Shown(const core::CFrame &eye) {
			Display.CameraFrame = eye;
			Display.Instances = Rows[0];
			Display.Decals = &Paint[0];
			Display.DoorwayPictures = Doors.In(ONE);
			Light(Display, 0);
			OverlayImage overlay;
			(void)Device.Fixture.Render.Render(std::span(&Display, 1), overlay, nullptr, false);
			return CaptureHalf(Device.Fixture.Render, OUTPUT, Target.Width, Target.Height);
		}

		// One room without its doors.
		std::vector<glm::vec4> Alone(size_t world, const core::CFrame &eye, const glm::mat4 &projection) {
			View view = Display;
			view.World = 9100 + world;
			view.WorldName = world == 0 ? ONE : TWO;
			view.CameraFrame = eye;
			view.Projection = projection;
			view.Instances = Rows[world];
			view.Decals = &Paint[world];
			view.DoorwayPictures = {};
			Light(view, world, false);
			OverlayImage overlay;
			(void)Device.Fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			return CaptureHalf(Device.Fixture.Render, OUTPUT, Target.Width, Target.Height);
		}

		std::vector<glm::vec4> Frame(const core::CFrame &eye) {
			Pictures(eye);
			return Shown(eye);
		}
	};

	scene::DrawInstance
	Block(core::Name box, uint64_t id, core::Vector3 at, core::Vector3 half, core::Color3 tint) {
		scene::DrawInstance row;
		row.Source = id;
		row.Mesh = box;
		row.Frame = core::CFrame{at};
		row.HalfExtent = half;
		row.Tint = tint;
		row.CastShadow = false;
		return row;
	}

	size_t Count(const std::vector<glm::vec4> &pixels, const auto &is) {
		return size_t(std::count_if(pixels.begin(), pixels.end(), is));
	}
}

TEST_CASE("a doorway to another world shows that world", "[render][gpu][wormhole][doorway][.]") {
	WormholeDevice device;
	Rooms rooms(device, 320, 192);
	const core::CFrame here = At(0, 3, 0);
	const core::CFrame there = At(300, 3, 40) * core::CFrame::Angles(0.0f, 0.7f, 0.0f);
	rooms.Pairs[0] = {Door(1, here, TWO, there)};
	rooms.Pairs[1] = {Door(2, there, ONE, here)};
	// The near room, and pillars, a floor and a wall round the far door.
	rooms.Rows[0] = {
		Block(device.Box, 1, {0, -0.1f, 0}, {30, 0.1f, 30}, {0.6f, 0.6f, 0.2f}),
		Block(device.Box, 2, {3.0f, 1.5f, 4}, {0.3f, 1.5f, 0.3f}, {0.9f, 0.2f, 0.2f}),
	};
	uint64_t id = 10;
	rooms.Rows[1].push_back(Block(device.Box, id++, {300, -0.1f, 40}, {60, 0.1f, 60}, {0.2f, 0.4f, 0.7f}));
	for (int ring = 0; ring < 12; ++ring) {
		const float turn = float(ring) * 0.52f;
		const float reach = 6.0f + float(ring % 4) * 5.0f;
		rooms.Rows[1].push_back(Block(
			device.Box,
			id++,
			{300 + reach * std::cos(turn), 2.0f, 40 + reach * std::sin(turn)},
			{0.4f, 2.0f, 0.4f},
			{0.2f + 0.06f * float(ring), 0.9f - 0.06f * float(ring), 0.3f}
		));
	}
	size_t worst = 0;
	size_t opened = 0;
	for (int pose = 0; pose < 64; ++pose) {
		const float turn = float(pose) * 0.61f;
		const float away = 0.4f + float(pose % 8) * 1.3f;
		const core::Vector3 eye{
			std::sin(turn) * away * 0.7f, 2.2f + 0.2f * float(pose % 5), (pose & 1 ? -1.0f : 1.0f) * away
		};
		const core::CFrame look = core::CFrame::LookAt(eye, {0.4f * std::cos(turn), 3.0f, 0});
		const auto shown = rooms.Frame(look);
		CHECK(rooms.Drawn == 1);
		// Pixel for pixel: the far room as its own eye sees it inside the
		// opening, and the near room outside. The rim's own pixels are left out.
		const auto &pair = rooms.Pairs[0][0];
		const glm::mat4 projection = Lens(rooms.Display.Camera, 320.0f / 192.0f);
		const DoorwayView through = ViewThroughDoorway(pair, 0, look, projection, 320, 192);
		const auto near = rooms.Alone(0, look, projection);
		const auto far = rooms.Alone(1, through.Camera, through.Projection);
		const glm::mat4 back = glm::inverse(scene::ResolveSurfaceCamera(look, projection).ViewProjection);
		size_t wrong = 0;
		for (size_t index = 0; index < shown.size(); ++index) {
			const float x = (float(index % 320) + 0.5f) / 160.0f - 1.0f;
			const float y = 1.0f - (float(index / 320) + 0.5f) / 96.0f;
			const glm::vec4 point = back * glm::vec4(x, y, 0.5f, 1.0f);
			const glm::vec3 from{eye.X, eye.Y, eye.Z};
			const glm::vec3 ray = glm::vec3(point) / point.w - from;
			const float meet = -from.z / ray.z;
			const glm::vec2 at = glm::vec2(from + ray * meet) - glm::vec2(0.0f, 3.0f);
			const float past = std::max(std::abs(at.x) - 2.0f, std::abs(at.y) - 2.5f);
			if (meet > 0.0f && std::abs(past) < 0.05f) continue;
			// The near post stands on the +Z side, before the door or behind it.
			const bool post = eye.Z > 0.0f && near[index].r > 2.0f * near[index].g;
			const bool inside = meet > 0.0f && past < 0.0f && !post;
			opened += inside;
			const glm::vec3 delta =
				glm::abs(glm::vec3(shown[index]) - glm::vec3((inside ? far : near)[index]));
			wrong += std::max({delta.r, delta.g, delta.b}) > 2.0f / 255.0f;
		}
		INFO("pose " << pose << " has " << wrong << " wrong pixels");
		CHECK(wrong <= 80);
		worst = std::max(worst, wrong);
	}
	CHECK(opened > 10000);
	std::cout << "doorway picture: at most " << worst << " wrong pixels over 64 eyes\n";
}

TEST_CASE("doorways inside a picture show pictures, round a loop", "[render][gpu][wormhole][doorway][.]") {
	WormholeDevice device;
	Rooms rooms(device, 384, 256);
	// A at the origin leads to B at z 500; C stands 12 past B and leads to D,
	// which stands 12 behind the eye's side of A: straight on for ever. Each
	// room has one post beside the path, red in one, blue in two.
	rooms.Pairs[0] = {Door(1, At(0, 3, 0), TWO, At(0, 3, 500)), Door(4, At(0, 3, 12), TWO, At(0, 3, 488))};
	rooms.Pairs[1] = {Door(2, At(0, 3, 500), ONE, At(0, 3, 0)), Door(3, At(0, 3, 488), ONE, At(0, 3, 12))};
	rooms.Rows[0] = {
		Block(device.Box, 1, {0, -0.1f, 6}, {8, 0.1f, 5.9f}, {0.3f, 0.3f, 0.3f}),
		Block(device.Box, 2, {-1.2f, 2.0f, 3}, {0.25f, 2.0f, 0.25f}, {0.95f, 0.05f, 0.05f}),
	};
	rooms.Rows[1] = {
		Block(device.Box, 3, {0, -0.1f, 494}, {8, 0.1f, 5.9f}, {0.3f, 0.3f, 0.3f}),
		Block(device.Box, 4, {1.2f, 2.0f, 494}, {0.25f, 2.0f, 0.25f}, {0.05f, 0.1f, 0.95f}),
	};
	const core::CFrame eye = core::CFrame::LookAt({0, 3, 5.5f}, {0, 3, 0});
	const auto red = [](const glm::vec4 &p) { return p.r > 3.0f * p.g && p.r > 3.0f * p.b; };
	const auto blue = [](const glm::vec4 &p) { return p.b > 3.0f * p.g && p.b > 3.0f * p.r; };

	// With no copy of the other world the doorway is closed: no black hole, one
	// even colour.
	const auto closed = rooms.Shown(eye);
	CHECK(Count(closed, blue) == 0);
	CHECK(DefectsOf(closed).Garbage == 0);

	const auto first = rooms.Frame(eye);
	CHECK(rooms.Drawn == 2);
	CHECK(Count(first, blue) > 100);
	std::vector<glm::vec4> settled;
	for (int frame = 0; frame < 8; ++frame) {
		settled = rooms.Frame(eye);
		CHECK(rooms.Drawn == 2);
	}
	// Runs of post along a row through the posts: red here, blue behind A, red
	// behind C, and more of both behind A again, smaller each time.
	const auto runs = [&](const auto &is, uint32_t y) {
		size_t count = 0;
		for (uint32_t x = 1; x < rooms.Target.Width; ++x)
			count += is(settled[y * rooms.Target.Width + x]) && !is(settled[y * rooms.Target.Width + x - 1]);
		return count;
	};
	size_t reds = 0;
	size_t blues = 0;
	for (uint32_t y = 0; y < rooms.Target.Height; ++y) {
		reds = std::max(reds, runs(red, y));
		blues = std::max(blues, runs(blue, y));
	}
	std::cout << "doorway loop: " << reds << " red and " << blues << " blue posts in one row\n";
	CHECK(reds >= 3);
	CHECK(blues >= 2);
	CHECK(DefectsOf(settled).Garbage == 0);
}

TEST_CASE(
	"a doorway shows the far world's decals, and no decal reaches through it",
	"[render][gpu][wormhole][doorway][decal][.]"
) {
	WormholeDevice device;
	Rooms rooms(device, 320, 192);
	// Both doors stand at the same place of their worlds, so a decal's box covers the
	// same metres on either side and only the opening keeps it out.
	const core::CFrame door = At(0, 3, 0);
	rooms.Pairs[0] = {Door(1, door, TWO, door)};
	rooms.Pairs[1] = {Door(2, door, ONE, door)};
	const auto floor = [&](uint64_t id) {
		return Block(device.Box, id, {0, -0.1f, 0}, {30, 0.1f, 30}, {0.4f, 0.4f, 0.4f});
	};
	rooms.Rows[0] = {floor(1)};
	rooms.Rows[1] = {floor(2), Block(device.Box, 3, {0, 3, -8}, {10, 3, 0.2f}, {0.4f, 0.4f, 0.4f})};
	const core::CFrame eye = core::CFrame::LookAt({0, 3, 7}, {0, 2.4f, 0});
	const auto red = [](const glm::vec4 &p) { return p.r > 0.05f && p.r > 3.0f * p.g; };

	const auto mark = [](const core::CFrame &frame, const core::Vector3 &half) {
		effects::DecalFrame paint;
		paint.Revision = 1;
		effects::DecalInstance &row = paint.Instances.emplace_back();
		row.Id = 1;
		row.Frame = frame;
		row.HalfExtent = half;
		row.Colour = {1, 0, 0};
		row.Emission = {0, 0, 0};
		row.DepthFade = 0;
		return paint;
	};
	// One lies on the floor from five metres before the door to five behind it. The
	// other hangs upright and is as deep, so the pane of the door is inside it too.
	const effects::DecalFrame lying =
		mark(core::CFrame::LookAt({0, 0, 0}, {0, 1, 0}, {0, 0, -1}), {1.5f, 5.0f, 0.5f});
	const effects::DecalFrame upright =
		mark(core::CFrame::LookAt({0, 3, 0}, {0, 3, 1}, {0, 1, 0}), {1.5f, 2.0f, 5.0f});
	const effects::DecalFrame onWall =
		mark(core::CFrame::LookAt({0, 3, -7.8f}, {0, 3, 0}, {0, 1, 0}), {1, 1, 0.5f});
	const effects::DecalFrame none;

	struct Seen {
		size_t Before = 0, Behind = 0;
	};
	// Red pixels of the near floor and of what the opening shows. Its lower edge is half
	// a metre up, so the floor before the door lies under it.
	const auto look = [&](const effects::DecalFrame &near, const effects::DecalFrame &far) {
		rooms.Paint = {near, far};
		const auto pixels = rooms.Frame(eye);
		REQUIRE(rooms.Drawn == 1);
		CHECK(DefectsOf(pixels).Garbage == 0);
		const glm::mat4 projection = Lens(rooms.Display.Camera, 320.0f / 192.0f);
		const glm::mat4 seen = scene::ResolveSurfaceCamera(eye, projection).ViewProjection;
		const auto edge = [&](float x, float y) {
			const glm::vec4 at = seen * glm::vec4(x, y, 0, 1);
			return glm::vec2((0.5f + 0.5f * at.x / at.w) * 320.0f, (0.5f - 0.5f * at.y / at.w) * 192.0f);
		};
		const glm::vec2 low = edge(-2.0f, 5.5f), high = edge(2.0f, 0.5f);
		Seen counted;
		for (size_t index = 0; index < pixels.size(); ++index) {
			const float x = float(index % 320) + 0.5f, y = float(index / 320) + 0.5f;
			const bool inside = x > low.x && x < high.x && y > low.y && y < high.y;
			(inside ? counted.Behind : counted.Before) += red(pixels[index]);
		}
		return counted;
	};

	const Seen bare = look(none, none);
	CHECK(bare.Before == 0);
	CHECK(bare.Behind == 0);
	const Seen wall = look(none, onWall);
	CHECK(wall.Before == 0);
	CHECK(wall.Behind > 100);
	const Seen near = look(lying, none);
	CHECK(near.Before > 100);
	CHECK(near.Behind == 0);
	const Seen far = look(none, lying);
	CHECK(far.Before == 0);
	CHECK(far.Behind > 100);
	const Seen pane = look(upright, none);
	CHECK(pane.Before == 0);
	CHECK(pane.Behind == 0);
	std::cout << "doorway decals: wall " << wall.Behind << ", near floor " << near.Before << ", far floor "
			  << far.Behind << " red pixels\n";
}

TEST_CASE("the edge of a world held in part fades into its sky", "[render][gpu][wormhole][doorway][.]") {
	WormholeDevice device;
	Rooms rooms(device, 320, 192);
	rooms.Pairs[0] = {Door(1, At(0, 3, 0), TWO, At(0, 3, 500))};
	rooms.Pairs[1] = {Door(2, At(0, 3, 500), ONE, At(0, 3, 0))};
	// Three slabs side by side, 60, 112 and 140 past the far door.
	const auto slab = [&](uint64_t id, float x, float past) {
		return Block(device.Box, id, {x * past, 3, 500 - past}, {past * 0.05f, 20, 0.5f}, {0.2f, 0.9f, 0.3f});
	};
	rooms.Rows[1] = {slab(1, -0.25f, 60), slab(2, 0, 112), slab(3, 0.25f, 140)};
	const core::CFrame eye = core::CFrame::LookAt({0, 3, 4}, {0, 3, 0});
	const auto across = [&] {
		const auto pixels = rooms.Frame(eye);
		std::array<float, 3> greens{};
		const float focal = 96.0f / std::tan(0.5f * rooms.Display.Camera.FieldOfViewRadians);
		size_t index = 0;
		for (const auto &[x, past] : {std::pair{-0.25f, 60.0f}, {0.0f, 112.0f}, {0.25f, 140.0f}})
			greens[index++] = pixels[96 * 320 + size_t(160.0f + focal * x * past / (past + 4.0f))].g;
		return greens;
	};
	const auto whole = across();
	CHECK(whole[0] > 0.1f);
	CHECK(whole[2] > 0.1f);
	rooms.Reach = 128.0f;
	const auto part = across();
	std::cout << "world's edge: " << part[0] / whole[0] << ' ' << part[1] / whole[1] << ' '
			  << part[2] / whole[2] << " of the light at 60, 112 and 140\n";
	CHECK(part[0] == Catch::Approx(whole[0]).margin(0.005));
	CHECK(part[1] < whole[1] * 0.8f);
	CHECK(part[1] > whole[1] * 0.2f);
	CHECK(part[2] == Catch::Approx(0.0f).margin(0.01));
}

TEST_CASE("a doorway draws with the frame its document names", "[render][gpu][wormhole][doorway][.]") {
	WormholeDevice device;
	Renderer &renderer = device.Fixture.Render;
	Rooms rooms(device, 320, 192);
	const core::CFrame here = At(0, 3, 0);
	const core::CFrame there = At(300, 3, 40);
	rooms.Pairs[0] = {Door(1, here, TWO, there)};
	rooms.Pairs[1] = {Door(2, there, ONE, here)};
	rooms.Rows[0] = {Block(device.Box, 1, {0, -0.1f, 0}, {30, 0.1f, 30}, {0.6f, 0.6f, 0.2f})};
	rooms.Rows[1] = {
		Block(device.Box, 2, {300, -0.1f, 40}, {60, 0.1f, 60}, {0.2f, 0.4f, 0.7f}),
		Block(device.Box, 3, {300, 3.0f, 30}, {1.0f, 1.0f, 1.0f}, {0.9f, 0.1f, 0.1f}),
	};
	const core::CFrame eye = core::CFrame::LookAt({0.5f, 3, 6}, {0, 3, 0});
	const auto usual = rooms.Frame(eye);
	REQUIRE(rooms.Drawn == 1);

	// The forward frame is the cheap one. It has no lens pass, so the picture is what
	// its tone mapper reads.
	const core::Name main("Main"), inner("Inner");
	graph::PipelineDocument outer = graph::DefaultPbrDocument();
	const auto set = [&](const char *part, const char *value) {
		outer.Record(
			{.Kind = graph::EditKind::Set,
			 .Name = core::Name("wormholes"),
			 .Key = core::Name(std::string("recursion.doorway.") + part),
			 .Value = value}
		);
	};
	set("graph", "Inner");
	set("scale", "0.5");
	graph::PipelineSet documents;
	REQUIRE(documents.Set(main, outer));
	REQUIRE(documents.Set(inner, graph::DefaultPbrTierBDocument()));
	const core::Name key = InstallWorldPipeline(documents, renderer, 9100, main);
	REQUIRE(key == WorldPipelineKey(main, 9100));
	constexpr auto DOORWAY = graph::RecursionSource::Doorway;
	rooms.Recursion = renderer.RecursionOf(key)[size_t(DOORWAY)];
	rooms.Inner = renderer.InnerPipeline(key, DOORWAY);
	CHECK(rooms.Recursion.Scale == 0.5f);
	REQUIRE(rooms.Inner == InnerPipelineKey(key, DOORWAY, inner));

	RenderHookScope hooks(renderer);
	const uint64_t before = LatestRenderRecord(renderer);
	const auto cheap = rooms.Frame(eye);
	CHECK(rooms.Drawn == 1);
	size_t drewInner = 0;
	for (const RenderNodeRecord &record : RenderNodeRecords(renderer, before))
		drewInner += record.Source.Pipeline == rooms.Inner;
	CHECK(drewInner > 0);
	// The red block beyond the door is where it was.
	const auto red = [](const glm::vec4 &pixel) { return pixel.r > 2.0f * pixel.g && pixel.r > 0.1f; };
	const size_t sharp = Count(usual, red), soft = Count(cheap, red);
	INFO("red pixels " << sharp << " then " << soft);
	CHECK(sharp > 200);
	CHECK(soft > sharp * 8 / 10);
	CHECK(soft < sharp * 12 / 10);

	// A still picture is kept until the frame it draws with is edited.
	rooms.Frame(eye);
	CHECK(rooms.Drawn == 0);
	graph::PipelineDocument edited = *documents.Find(inner);
	edited.Record({.Kind = graph::EditKind::Enable, .Name = core::Name("fog"), .Enabled = false});
	REQUIRE(documents.Set(inner, edited));
	REQUIRE(InstallWorldPipeline(documents, renderer, 9100, main) == key);
	rooms.Frame(eye);
	CHECK(rooms.Drawn == 1);

	// A frame that is gone leaves the picture to the engine's own.
	documents.Remove(inner);
	REQUIRE(InstallWorldPipeline(documents, renderer, 9100, main) == key);
	CHECK_FALSE(renderer.InnerPipeline(key, DOORWAY).IsValid());
}
