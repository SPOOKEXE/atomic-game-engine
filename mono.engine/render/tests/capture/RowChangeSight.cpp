// A mirror is drawn again for a part that shows in it, or whose shadow does, and for no other.

#include "../PictureScenes.hpp"
#include "../RenderFixture.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/ext/matrix_clip_space.hpp>

#include <algorithm>
#include <array>
#include <capture/RowChangeSight.hpp>
#include <capture/SceneRowWatch.hpp>
#include <cstdint>
#include <optional>
#include <portal/SurfaceCapturePlan.hpp>
#include <random>
#include <span>
#include <vector>

TEST_SUITE_ID("engine.render.rowchangesight")
TEST_DEPENDS("engine.render.fixtures")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using namespace engine;

namespace {
	const Name CUBE("row-change-sight.cube");
	const Name BONED("row-change-sight.boned");

	scene::DrawInstance BoxAt(const Vector3 &at, const Vector3 &half) {
		scene::DrawInstance row;
		row.Mesh = CUBE;
		row.Frame.Position = at;
		row.HalfExtent = half;
		return row;
	}

	// A list that is followed from frame to frame, and an eye at the origin that looks down -Z.
	struct Followed {
		std::vector<scene::DrawInstance> Rows{
			BoxAt({0, -5, -20}, {100, 0.5f, 100}),
			BoxAt({200, 0, -20}, {1, 1, 1}),
			BoxAt({0, 0, -20}, {1, 1, 1})
		};
		std::vector<CFrame> Joints;
		std::optional<render::RowChangeSight::SunFall> Sun;
		bool Everywhere = false;
		uint64_t Revision = 0;
		render::SceneRowWatch Watch;
		render::RowChangeSight Changes;
		render::CaptureSight Sight = render::CaptureSight::Of(
			glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 100.0f), 256, 256
		);

		bool Shows() {
			Changes.Follow(
				{Rows, Joints, Watch.Observe(Rows, Revision, true), Revision != 0, Sun, Everywhere}
			);
			return Changes.ShowsIn(Sight);
		}
	};
}

TEST_CASE("a changed row shows where it was, where it is and where its shadow falls", "[render][row-sight]") {
	Followed list;
	CHECK(list.Shows());
	CHECK_FALSE(list.Shows());
	CHECK(list.Changes.Empty());

	scene::DrawInstance &far = list.Rows[1], &near = list.Rows[2];
	far.Frame.Position.X = 150;
	CHECK_FALSE(list.Shows());
	CHECK_FALSE(list.Changes.Empty());
	far.Frame.Position.X = 5;
	CHECK(list.Shows());
	// Gone again, which has to be seen as well.
	far.Frame.Position.X = 150;
	CHECK(list.Shows());
	CHECK_FALSE(list.Shows());
	near.Tint = {1, 0, 0};
	CHECK(list.Shows());
	// Too small to be drawn, until it shines.
	near.HalfExtent = {0.001f, 0.001f, 0.001f};
	CHECK(list.Shows());
	near.Frame.Position.X = 1;
	CHECK_FALSE(list.Shows());
	near.EmissiveStrength = 1;
	CHECK(list.Shows());

	SECTION("shadows") {
		// Beside the picture and above the ground, with the sun behind it.
		far.Frame.Position = {30, 20, -30};
		list.Sun = render::RowChangeSight::SunFall{Vector3{-1, -1, 0}.Unit(), 0.1f, 500.0f, std::nullopt};
		(void)list.Shows();
		far.Frame.Position.Z = -31;
		CHECK(list.Shows());
		far.CastShadow = false;
		CHECK(list.Shows());
		far.Frame.Position.Z = -30;
		CHECK_FALSE(list.Shows());
		far.CastShadow = true;
		far.Transparency = 1;
		CHECK_FALSE(list.Shows());
		far.Transparency = 0;
		CHECK(list.Shows());

		// The other way it falls off the edge of the world.
		list.Sun->Way = Vector3{1, -1, 0}.Unit();
		far.Frame.Position.Z = -31;
		CHECK_FALSE(list.Shows());

		// Its way leads through the picture only under the ground.
		list.Sun->Way = Vector3{-1, -1, 0}.Unit();
		far.Frame.Position = {60, 0, -80};
		CHECK(list.Shows());
		far.Frame.Position.Z = -79;
		CHECK(list.Shows());
		list.Sun->Ground = core::AABB{{-100, -5.5f, -120}, {250, 60, 80}};
		far.Frame.Position.Z = -80;
		CHECK_FALSE(list.Shows());

		// A coarse map draws it wider than it is.
		far.Frame.Position = {48, 0, -20};
		(void)list.Shows();
		list.Sun->Way = {0, -1, 0};
		far.Tint.R += 0.1f;
		CHECK_FALSE(list.Shows());
		list.Sun->Margin = 40;
		far.Tint.R += 0.1f;
		CHECK(list.Shows());
	}

	SECTION("bones") {
		list.Joints.assign(4, {});
		far.SkinFirst = 0;
		far.SkinCount = 2;
		near.SkinFirst = 2;
		near.SkinCount = 2;
		CHECK(list.Shows());
		CHECK_FALSE(list.Shows());
		list.Joints[1].Position.Y += 1;
		CHECK_FALSE(list.Shows());
		CHECK_FALSE(list.Changes.Empty());
		list.Joints[3].Position.Y += 1;
		CHECK(list.Shows());
		CHECK_FALSE(list.Shows());
		// Bones that are not all there may be anything.
		list.Joints.pop_back();
		CHECK(list.Shows());
	}

	SECTION("rows that come and go") {
		for (size_t row = 0; row < list.Rows.size(); ++row)
			list.Rows[row].Source = row + 1;
		(void)list.Shows();
		const auto add = [&](size_t place, const Vector3 &at) {
			const auto row = list.Rows.insert(list.Rows.begin() + ptrdiff_t(place), BoxAt(at, {1, 1, 1}));
			row->Source = 77;
		};
		const auto drop = [&](size_t place) { list.Rows.erase(list.Rows.begin() + ptrdiff_t(place)); };
		for (const size_t place : {size_t{0}, size_t{2}, size_t{3}}) {
			add(place, {150, 0, 0});
			CHECK_FALSE(list.Shows());
			CHECK_FALSE(list.Changes.Empty());
			drop(place);
			CHECK_FALSE(list.Shows());
			CHECK_FALSE(list.Changes.Empty());
			add(place, {2, 0, -20});
			CHECK(list.Shows());
			CHECK_FALSE(list.Shows());
			drop(place);
			CHECK(list.Shows());
			CHECK_FALSE(list.Shows());
		}
		// One goes and another one moves in the same frame.
		add(1, {150, 0, 0});
		(void)list.Shows();
		drop(1);
		list.Rows[2].Frame.Position.X += 1;
		CHECK(list.Shows());

		// Bones of one that stays, while one before it goes.
		list.Joints.assign(2, {});
		add(1, {150, 0, 0});
		list.Rows[3].SkinCount = 2;
		(void)list.Shows();
		drop(1);
		CHECK_FALSE(list.Shows());
		list.Joints[1].Position.Y += 1;
		CHECK(list.Shows());
	}

	SECTION("what nobody can tell") {
		list.Everywhere = true;
		CHECK_FALSE(list.Shows());
		list.Rows[1].Frame.Position.X += 1;
		CHECK(list.Shows());
		CHECK_FALSE(list.Shows());

		// Too many rows to compare are signed instead.
		list.Rows.resize(render::SceneRowWatch::MAXIMUM_ROWS + 1, BoxAt({150, 0, 0}, {1, 1, 1}));
		CHECK(list.Shows());
		CHECK_FALSE(list.Shows());
		list.Rows.back().Frame.Position.X += 1;
		CHECK(list.Shows());
		CHECK_FALSE(list.Shows());

		// Or are what their revision says.
		list.Revision = 5;
		CHECK(list.Shows());
		CHECK_FALSE(list.Shows());
		list.Revision = 6;
		CHECK(list.Shows());
		CHECK_FALSE(list.Shows());
	}
}

TEST_CASE("a lamp asks for what may throw a shadow near it", "[render][row-sight]") {
	Followed room;
	(void)room.Shows();
	CHECK_FALSE(room.Shows());
	CHECK_FALSE(room.Changes.ShadesIn({200, 0, -20}, 10.0f));

	room.Rows[1].Frame.Position.X = 210;
	CHECK_FALSE(room.Shows());
	// Where it was and where it is, and only as far as the lamp shines.
	CHECK(room.Changes.ShadesIn({195, 0, -20}, 4.5f));
	CHECK_FALSE(room.Changes.ShadesIn({195, 0, -20}, 3.5f));
	CHECK(room.Changes.ShadesIn({215, 0, -20}, 4.5f));
	CHECK_FALSE(room.Changes.ShadesIn({0, 0, -20}, 50.0f));

	room.Rows[1].CastShadow = false;
	(void)room.Shows();
	room.Rows[1].Frame.Position.X = 211;
	CHECK_FALSE(room.Shows());
	CHECK_FALSE(room.Changes.ShadesIn({215, 0, -20}, 10.0f));
}

TEST_CASE("a row that moves by itself shows wherever it is in sight", "[render][row-sight]") {
	Followed room;
	(void)room.Shows();
	const auto shows = [&](uint32_t row) {
		room.Changes.Follow(
			{.Rows = room.Rows,
			 .Joints = {},
			 .Changes = room.Watch.Observe(room.Rows, 0, true),
			 .Revised = false,
			 .Sun = room.Sun,
			 .Everywhere = false,
			 .Moving = std::span(&row, 1)}
		);
		return room.Changes.ShowsIn(room.Sight);
	};
	CHECK(shows(2));
	CHECK_FALSE(shows(1));
	CHECK_FALSE(room.Changes.Empty());
}

TEST_CASE("a stretch of changed rows is looked through where one of it may show", "[render][row-sight]") {
	Followed list;
	for (int row = 0; row < 900; ++row)
		list.Rows.push_back(BoxAt({150.0f + float(row % 30), float(row / 30), -20}, {0.4f, 0.4f, 0.4f}));
	(void)list.Shows();
	for (size_t row = 3; row < list.Rows.size(); ++row)
		list.Rows[row].Frame.Position.Y += 1;
	CHECK_FALSE(list.Shows());
	for (size_t row = 3; row < list.Rows.size(); ++row)
		list.Rows[row].Frame.Position.Y += 1;
	list.Rows[700].Frame.Position.X = 0;
	list.Rows[700].Frame.Position.Y = 0;
	CHECK(list.Shows());
}

namespace {
	// A mirror ahead of an eye at the origin, which shows what is behind the eye: a wall and the
	// floor before it. At `z` it sees half of `z + 8` to either side.
	struct Room {
		render::test::FixtureDevice Fixture;
		render::test::MirrorScene Mirror{{}, {0, 0, -4}, 2, 2, 128, 128};
		std::vector<scene::DrawInstance> Rows;
		std::vector<CFrame> Joints{2};
		render::SceneTarget Target{128, 128};
		render::View View;

		Room() {
			Fixture.Initialise();
			graph::RenderGraph pipeline;
			Name offender;
			REQUIRE(
				graph::Build(graph::DefaultWorldHdrDocument(), pipeline, offender) ==
				graph::PipelineDocumentStatus::Ok
			);
			REQUIRE(Fixture.Render.SetPipeline(Name("row-change-sight"), pipeline));
			assets::MeshData cube = assets::MakeBuiltin(assets::BuiltinMesh::Cube);
			REQUIRE(Fixture.Render.AddMesh(CUBE, cube));
			cube.JointCount = 1;
			for (assets::MeshVertex &vertex : cube.Vertices)
				vertex.Weights[0] = 65535;
			REQUIRE(Fixture.Render.AddMesh(BONED, cube));
			Mirror.Part.Mesh = CUBE;
			Rows = {
				BoxAt({0, 0, 30}, {60, 40, 0.5f}),
				Mirror.Part,
				BoxAt({0, -3.5f, 10}, {60, 0.5f, 25}),
				BoxAt({40, 0, 10}, {1, 1, 1})
			};
			Rows[0].Source = 1;
			for (size_t row = 2; row < Rows.size(); ++row)
				Rows[row].Source = row + 1;
			View.Pipeline = Name("row-change-sight");
			View.Target = &Target;
			View.Surfaces = std::span(&Mirror.Surface, 1);
			View.OverrideLighting = true;
			View.Lighting.Ambient = {0.3f, 0.3f, 0.3f};
			View.Lighting.Direction = Vector3{0, -1, 0.2f}.Unit();
		}

		scene::DrawInstance &Mover() {
			return Rows[3];
		}

		render::FrameResult Draw(std::span<render::View> views) {
			for (render::View &view : views) {
				view.Instances = Rows;
				view.JointFrames = Joints;
			}
			render::OverlayImage overlay;
			const auto result = Fixture.Render.Render(views, overlay, nullptr, false);
			REQUIRE(result.Submitted);
			return result;
		}

		uint32_t Pictures() {
			return Draw(std::span(&View, 1)).SurfacePasses;
		}
	};
}

TEST_CASE(
	"a mirror keeps its picture while only what it does not show moves", "[render][gpu][mirror][row-sight]"
) {
	Room room;
	scene::DrawInstance &mover = room.Mover();
	for (int frame = 0; frame < 4; ++frame)
		(void)room.Pictures();
	REQUIRE(room.Pictures() == 0);
	// Moves the part and says how many pictures that and the frame after it took.
	const auto to = [&](const Vector3 &place) {
		mover.Frame.Position = place;
		const uint32_t moved = room.Pictures();
		CHECK(room.Pictures() == 0);
		return moved;
	};

	SECTION("out of sight and into it") {
		for (float x = 39; x > 34; x -= 1)
			CHECK(to({x, 0, 10}) == 0);
		CHECK(to({5, 0, 10}) == 1);
		CHECK(to({6, 0, 10}) == 1);
		CHECK(to({40, 0, 10}) == 1);
		CHECK(to({39, 0, 10}) == 0);
		// Colours count as well.
		mover.Tint = {1, 0, 0};
		CHECK(room.Pictures() == 0);
		CHECK(to({5, 0, 10}) == 1);
		mover.Tint = {0, 1, 0};
		CHECK(room.Pictures() == 1);
	}

	SECTION("a shadow alone") {
		room.View.Lighting.Direction = Vector3{-1, -0.5f, 0}.Unit();
		CHECK(room.Pictures() == 1);
		// The shadow of the one lands beside the mirror's sight, that of the other in it.
		CHECK(to({40, 0, 11}) == 0);
		CHECK(to({22, 9, 10}) == 1);
		CHECK(to({22, 9, 11}) == 1);
		mover.CastShadow = false;
		CHECK(room.Pictures() == 1);
		CHECK(to({22, 9, 10}) == 0);
	}

	SECTION("a mirror that is not due") {
		// A second goes by between two pictures. What was there in between shows in neither, and
		// what is still gone after it does.
		room.Mirror.Surface.FPS = 1;
		double clock = 10;
		const auto after = [&](double seconds) {
			clock += seconds;
			room.Fixture.Render.SetAnimationTime(clock);
			return room.Pictures();
		};
		(void)after(2);
		(void)after(2);
		REQUIRE(after(2) == 0);
		mover.Frame.Position = {5, 0, 10};
		CHECK(after(0.01) == 1);
		mover.Frame.Position = {40, 0, 10};
		CHECK(after(0.01) == 0);
		CHECK(after(0.01) == 0);
		CHECK(after(2) == 1);
		CHECK(after(2) == 0);
	}

	SECTION("bones") {
		mover.Mesh = BONED;
		mover.SkinFirst = 0;
		mover.SkinCount = 1;
		(void)to({40, 0, 11});
		room.Joints[0].Position.Y = 0.5f;
		CHECK(room.Pictures() == 0);
		CHECK(to({5, 0, 10}) == 1);
		room.Joints[0].Position.Y = 0;
		CHECK(room.Pictures() == 1);
		CHECK(room.Pictures() == 0);
		// Nobody has the other bone.
		room.Joints[1].Position.Y = 1;
		CHECK(room.Pictures() == 0);
	}

	SECTION("the world grows") {
		// The map of the sun is fitted anew, and with it every shadow.
		CHECK(to({90, 0, 10}) == 1);
		room.Rows.push_back(BoxAt({40, 0, 14}, {1, 1, 1}));
		room.Rows.back().Source = 9;
		CHECK(room.Pictures() == 0);
	}

	SECTION("parts that come and go") {
		const auto add = [&](const Vector3 &at) {
			// Before the others, so that all of them are elsewhere in the list.
			room.Rows.insert(room.Rows.begin() + 2, BoxAt(at, {1, 1, 1}));
			room.Rows[2].Source = 9;
		};
		add({40, 0, 14});
		CHECK(room.Pictures() == 0);
		room.Rows.erase(room.Rows.begin() + 2);
		CHECK(room.Pictures() == 0);
		add({5, 0, 10});
		CHECK(room.Pictures() == 1);
		CHECK(room.Pictures() == 0);
		room.Rows.erase(room.Rows.begin() + 2);
		CHECK(room.Pictures() == 1);
		CHECK(room.Pictures() == 0);
	}
}

TEST_CASE("a kept picture is the one that would be drawn", "[render][gpu][mirror][row-sight]") {
	Room room;
	for (int part = 0; part < 6; ++part) {
		room.Rows.push_back(BoxAt({}, {1, 0.4f + 0.3f * float(part), 1}));
		room.Rows.back().Source = 10 + uint64_t(part);
		room.Rows.back().Tint = {float(part % 2), float(part % 3) * 0.5f, 0.4f};
	}
	// The same room twice. The mirror of the second one is drawn in every frame.
	const std::array targets{room.Target, room.Target};
	std::array<render::SurfaceView, 2> mirrors{room.Mirror.Surface, room.Mirror.Surface};
	std::array<render::View, 2> views{room.View, room.View};
	for (size_t view = 0; view < views.size(); ++view) {
		views[view].Slot = view;
		views[view].Target = &targets[view];
		views[view].Surfaces = std::span(&mirrors[view], 1);
	}
	std::mt19937 random(11);
	const auto between = [&](float low, float high) {
		return std::uniform_real_distribution<float>(low, high)(random);
	};
	uint32_t kept = 0, drawn = 0;
	bool odd = false;
	for (int frame = 0; frame < 240; ++frame) {
		if (frame % 40 == 0) {
			const Vector3 way{between(-1, 1), -0.6f, between(-0.4f, 0.4f)};
			for (render::View &view : views)
				view.Lighting.Direction = way.Unit();
		}
		// One part at a time, anywhere in the room.
		room.Rows[4 + size_t(frame) % 6].Frame =
			CFrame::FromAxisAngle(Vector3{between(-1, 1), 1, between(-1, 1)}.Unit(), between(0, 3));
		room.Rows[4 + size_t(frame) % 6].Frame.Position = {
			between(-55, 55), between(-2, 35), between(-8, 28)
		};
		odd = !odd;
		// It is signed, and in a dry world no pixel reads it.
		views[1].RainExposureExtentMetres = odd ? 20.0f : 30.0f;
		const uint32_t passes = room.Draw(views).SurfacePasses;
		REQUIRE(passes >= 1);
		if (frame < 4) continue;
		(passes == 1 ? kept : drawn)++;
		if (passes != 1) continue;
		const auto one = render::test::CaptureSlot(room.Fixture.Render, 0, 128, 128);
		const auto other = render::test::CaptureSlot(room.Fixture.Render, 1, 128, 128);
		INFO("frame " << frame);
		const auto apart = std::ranges::mismatch(one.Bytes, other.Bytes);
		INFO("byte " << apart.in1 - one.Bytes.begin());
		CHECK(apart.in1 == one.Bytes.end());
	}
	// Both have to have come up often, or nothing was asked.
	CHECK(kept > 40);
	CHECK(drawn > 40);
}
