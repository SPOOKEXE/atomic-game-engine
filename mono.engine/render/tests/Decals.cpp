// What the `decals` node decides before it touches a device: which decals a view
// sees, where they fall on the screen, how a surface point is rebuilt from its
// depth, and which instances each decal may paint.

#include "nodes/DecalPack.hpp"

#include <engine/core/types/CFrame.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <random>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.decals")
TEST_DEPENDS("engine.effects.decals")

namespace {
	using namespace engine;
	using Catch::Approx;

	effects::DecalInstance Decal(const core::Vector3 &place, float half = 0.5f) {
		effects::DecalInstance decal;
		decal.Frame.Position = place;
		decal.HalfExtent = {half, half, half};
		decal.Receivers = effects::DecalReceivers::Everything;
		return decal;
	}

	render::DecalView Looking(const core::Vector3 &eye, bool orthographic = false) {
		const glm::vec3 from{eye.X, eye.Y, eye.Z};
		const glm::mat4 projection = orthographic ? glm::orthoRH_ZO(-8.0f, 8.0f, -4.0f, 4.0f, 0.1f, 200.0f)
												  : glm::perspectiveRH_ZO(1.2f, 2.0f, 0.1f, 200.0f);
		return {
			projection * glm::lookAtRH(from, from + glm::vec3{0.3f, -0.2f, -1.0f}, {0.0f, 1.0f, 0.0f}),
			eye,
			320,
			160,
			{.Position = eye}
		};
	}

	// The class of one row, by the bits a decal carries.
	bool Paints(const render::DecalReceiverPlan &plan, const effects::DecalInstance &decal, size_t row) {
		const std::span<const uint8_t> marks = plan.Marks();
		const uint32_t mark = marks.empty() ? 0 : marks[row];
		return (plan.ClassesOf(decal)[static_cast<int>(mark / 32)] >> (mark % 32) & 1u) != 0;
	}
}

TEST_CASE("a view picks the decals it can see and the pixels they lie in", "[render][decal]") {
	render::DecalView view{
		glm::perspectiveRH_ZO(1.5707963f, 1.0f, 0.1f, 500.0f), {0.0f, 0.0f, 0.0f}, 200, 200, {}
	};
	effects::DecalFrame frame;
	frame.Instances = {
		Decal({0.0f, 0.0f, -10.0f}),
		Decal({0.0f, 0.0f, 10.0f}),
		Decal({40.0f, 0.0f, -10.0f}),
		Decal({5.0f, 5.0f, -10.0f}),
	};
	std::vector<render::VisibleDecal> visible;
	render::DecalArea area = render::SelectDecals(frame, view, visible);
	// Behind and to the side are left out, and the order is kept.
	REQUIRE(visible.size() == 2);
	CHECK(visible[0].Index == 0);
	CHECK(visible[1].Index == 3);
	CHECK(visible[0].Opacity == Approx(1.0f));
	// From just left and below the first to just right and above the second. A metre
	// covers ten pixels there and up is towards row zero.
	CHECK(area.X >= 90);
	CHECK(area.X <= 95);
	CHECK(area.X + area.Width >= 155);
	CHECK(area.X + area.Width <= 162);
	CHECK(area.Y >= 39);
	CHECK(area.Y <= 45);
	CHECK(area.Y + area.Height >= 105);
	CHECK(area.Y + area.Height <= 110);

	// The camera inside a box sees it over the whole image.
	frame.Instances = {Decal({0.0f, 0.0f, 0.0f}, 2.0f)};
	area = render::SelectDecals(frame, view, visible);
	REQUIRE(visible.size() == 1);
	CHECK(area.Width == 200);
	CHECK(area.Height == 200);

	// The distance fade is whole to four fifths, half at nine tenths, then gone.
	const auto opacityAt = [&](float distance, float fade) {
		frame.Instances = {Decal({0.0f, 0.0f, -distance}, 2.0f)};
		frame.Instances[0].FadeDistance = fade;
		render::SelectDecals(frame, view, visible);
		return visible.empty() ? 0.0f : visible[0].Opacity;
	};
	CHECK(opacityAt(79.0f, 100.0f) == Approx(1.0f));
	CHECK(opacityAt(90.0f, 100.0f) == Approx(0.5f));
	CHECK(opacityAt(101.0f, 100.0f) == 0.0f);
	// With parallel rays the fade goes by how much the picture shows, wherever the
	// camera stands: ten metres high is what a lens of 70 degrees sees from 7.1 metres.
	const render::DecalView solid = view;
	view.ViewProjection = glm::orthoRH_ZO(-5.0f, 5.0f, -5.0f, 5.0f, 0.1f, 5000.0f);
	view.Viewer = scene::ViewerOf(core::CFrame{}, view.ViewProjection);
	for (const float away : {5.0f, 200.0f, 2000.0f}) {
		CHECK(opacityAt(away, 10.0f) == Approx(1.0f));
		CHECK(opacityAt(away, 7.0f) == 0.0f);
	}
	view = solid;
	// Without one it stays until it is a speck, and goes by fading.
	CHECK(opacityAt(150.0f, 0.0f) == Approx(1.0f));
	const auto small = [&](float distance) {
		frame.Instances = {Decal({0.0f, 0.0f, -distance}, 0.5f)};
		render::SelectDecals(frame, view, visible);
		return visible.empty() ? 0.0f : visible[0].Opacity;
	};
	CHECK(small(40.0f) == Approx(1.0f));
	CHECK(small(66.0f) > 0.2f);
	CHECK(small(66.0f) < 0.8f);
	CHECK(small(110.0f) == 0.0f);

	// A turned box: its axes are the frame's, and no corner that is in the picture is
	// outside the pixels.
	size_t outside = 0, corners = 0;
	for (int step = 0; step < 200; ++step) {
		const float turn = static_cast<float>(step);
		effects::DecalInstance turned = Decal({std::sin(turn * 1.7f) * 9.0f, std::cos(turn) * 9.0f, -10.0f});
		turned.HalfExtent = {2.0f, 0.5f, 1.0f + std::sin(turn)};
		turned.Frame = turned.Frame * core::CFrame::Angles(turn, turn * 0.7f, turn * 0.3f);
		frame.Instances = {turned};
		area = render::SelectDecals(frame, view, visible);
		for (int corner = 0; corner < 8; ++corner) {
			const core::Vector3 at = turned.Frame.PointToWorldSpace(
				{(corner & 1) != 0 ? turned.HalfExtent.X : -turned.HalfExtent.X,
				 (corner & 2) != 0 ? turned.HalfExtent.Y : -turned.HalfExtent.Y,
				 (corner & 4) != 0 ? turned.HalfExtent.Z : -turned.HalfExtent.Z}
			);
			const glm::vec4 clip = view.ViewProjection * glm::vec4{at.X, at.Y, at.Z, 1.0f};
			const float x = (clip.x / clip.w * 0.5f + 0.5f) * 200.0f;
			const float y = (0.5f - clip.y / clip.w * 0.5f) * 200.0f;
			if (x < 0.0f || y < 0.0f || x > 200.0f || y > 200.0f) continue;
			corners++;
			outside += visible.empty() || x < static_cast<float>(area.X) || y < static_cast<float>(area.Y) ||
					   x > static_cast<float>(area.X + area.Width) ||
					   y > static_cast<float>(area.Y + area.Height);
		}
		if (visible.empty()) continue;
		const core::Vector3 up = turned.Frame.VectorToWorldSpace({0.0f, 1.0f, 0.0f});
		outside += (visible[0].Axes[1] - up).Magnitude() > 1.0e-4f;
	}
	CHECK(corners > 500);
	CHECK(outside == 0);

	frame.Instances.clear();
	CHECK(render::SelectDecals(frame, view, visible).Width == 0);
	CHECK(visible.empty());
}

TEST_CASE("a pixel and its depth give back the surface point, near and far", "[render][decal]") {
	for (const bool orthographic : {false, true}) {
		for (const core::Vector3 eye :
			 {core::Vector3{1.0f, 2.0f, 3.0f}, core::Vector3{20000.0f, 50.0f, -8000.0f}}) {
			INFO("orthographic " << orthographic << " eye " << eye.X);
			const render::DecalView view = Looking(eye, orthographic);
			const glm::vec3 look = glm::normalize(glm::vec3{0.3f, -0.2f, -1.0f});
			const glm::vec4 depthAxis{look, -glm::dot(look, glm::vec3{eye.X, eye.Y, eye.Z})};
			const render::PixelRays rays = render::RaysOf(view, depthAxis);
			for (const glm::vec3 offset :
				 {glm::vec3{0.5f, -0.3f, -5.0f},
				  glm::vec3{6.0f, 1.0f, -20.0f},
				  glm::vec3{-1.0f, -1.5f, -8.0f}}) {
				const glm::dvec4 clip = glm::dmat4(view.ViewProjection) *
										glm::dvec4{glm::dvec3{eye.X, eye.Y, eye.Z} + glm::dvec3(offset), 1.0};
				const float x = static_cast<float>((clip.x / clip.w * 0.5 + 0.5) * view.Width);
				const float y = static_cast<float>((0.5 - clip.y / clip.w * 0.5) * view.Height);
				const float depth = glm::dot(look, offset);
				const glm::vec3 point =
					glm::vec3(rays.Origin[0] + x * rays.Origin[1] + y * rays.Origin[2]) +
					depth * glm::vec3(rays.Direction[0] + x * rays.Direction[1] + y * rays.Direction[2]);
				// The matrix is single precision, so far out it holds the place itself
				// to about a millimetre.
				const float slack = eye.X > 100.0f ? 0.02f : 0.0005f;
				CHECK(point.x == Approx(offset.x).margin(slack));
				CHECK(point.y == Approx(offset.y).margin(slack));
				CHECK(point.z == Approx(offset.z).margin(slack));
			}
		}
	}
}

TEST_CASE("receiver rules sort a draw list into what each decal may paint", "[render][decal]") {
	using effects::DecalReceivers;
	constexpr uint64_t WET = 2, DRY = 4;
	const core::Name here("decals.here"), other("decals.other"), decalWorld("decals.edited");
	std::array<scene::DrawInstance, 9> rows;
	for (size_t row = 0; row < rows.size(); ++row) {
		rows[row].Source = row + 1;
		rows[row].Frame.Position = {static_cast<float>(row) * 0.1f, 0.0f, 0.0f};
	}
	rows[1].Rig = 77;
	rows[2].TagMask = WET | 64;
	rows[3].TagMask = DRY;
	rows[4].Rig = 77;
	rows[4].TagMask = WET;
	// The same tag bit and handle in a world the decals are not from.
	rows[5].TagMask = WET;
	rows[5].Source = 7;
	rows[5].SourceWorld = other;
	// Out of every decal's reach.
	rows[7].Rig = 78;
	rows[7].Frame.Position = {500.0f, 0.0f, 0.0f};
	rows[8].TagMask = WET;
	rows[8].SourceWorld = decalWorld;
	const std::array<uint32_t, 9> order{0, 1, 2, 3, 4, 5, 6, 7, 8};

	std::array<effects::DecalInstance, 6> decals;
	decals.fill(Decal({0.0f, 0.0f, 0.0f}, 2.0f));
	decals[0].Receivers = DecalReceivers::Scenery;
	decals[1].Receivers = DecalReceivers::Characters;
	decals[2].ReceiverTags = WET;
	decals[3].IgnoreTags = DRY;
	decals[4].Receivers = DecalReceivers::ParentOnly;
	decals[4].Owner = 7;
	decals[5].Receivers = DecalReceivers::Everything;
	std::vector<render::VisibleDecal> visible;
	const auto see = [&](std::initializer_list<uint32_t> seen) {
		visible.clear();
		for (const uint32_t index : seen)
			visible.push_back(
				{.Index = index,
				 .Opacity = 1.0f,
				 .Axes = {},
				 .Bounds = core::AABB::FromCentre({}, {2.0f, 2.0f, 2.0f})}
			);
	};
	render::DecalReceiverPlan plan;

	see({0, 1, 2, 3, 4, 5});
	plan.Build(decals, visible, rows, order, here, decalWorld);
	REQUIRE(plan.Marks().size() == rows.size());
	const std::array<std::array<bool, 9>, 6> expected{{
		// row:    plain  rig    wet    dry    rigwet foreign owner far    edited
		{true, false, true, true, false, true, true, true, true},
		{false, true, false, false, true, false, false, false, false},
		{false, false, true, false, true, false, false, false, true},
		{true, true, true, false, true, true, true, true, true},
		{false, false, false, false, false, false, true, false, false},
		{true, true, true, true, true, true, true, true, true},
	}};
	for (size_t decal = 0; decal < decals.size(); ++decal)
		for (size_t row = 0; row < rows.size(); ++row) {
			// A row out of reach is never under a decal, so its class is not worked out.
			if (row == 7) continue;
			INFO("decal " << decal << " row " << row);
			CHECK(Paints(plan, decals[decal], row) == expected[decal][row]);
		}
	CHECK(plan.Marks()[0] == 0);
	CHECK(plan.Marks()[7] == 0);
	CHECK(plan.Refused() == 0);

	// Decals that paint everything ask nothing of the draw list.
	see({5});
	plan.Build(decals, visible, rows, order, here, decalWorld);
	CHECK(plan.Marks().empty());
	CHECK(Paints(plan, decals[5], 1));
	// Nor does a scenery decal with no character near it.
	see({0});
	plan.Build(
		decals,
		visible,
		std::span<const scene::DrawInstance>(rows).first(1),
		std::span(order).first(1),
		here,
		{}
	);
	CHECK(plan.Marks().empty());
	CHECK(Paints(plan, decals[0], 0));
	// A decal whose own part is not drawn paints nothing.
	see({4});
	plan.Build(
		decals,
		visible,
		std::span<const scene::DrawInstance>(rows).first(1),
		std::span(order).first(1),
		here,
		{}
	);
	CHECK(plan.ClassesOf(decals[4]) == glm::uvec4{0u});

	// Smooth ground is no row, and the same rules hold for it.
	const auto grounds = [&](const effects::DecalInstance &decal) {
		return (plan.ClassesOf(decal)[int(plan.GroundMark() / 32)] >> (plan.GroundMark() % 32) & 1u) != 0;
	};
	decals[4].Owner = 90;
	see({0, 1, 2, 3, 4, 5});
	const std::array<std::array<bool, 6>, 3> painted{{
		// decal: scenery characters wet-only not-dry its-own everything
		{true, false, false, true, true, true},
		{true, false, true, true, true, true},
		{true, false, false, false, true, true},
	}};
	const std::array<uint64_t, 3> grown{0, WET | 64, DRY};
	for (size_t ground = 0; ground < grown.size(); ++ground) {
		plan.Build(decals, visible, rows, order, here, decalWorld, {.Source = 90, .Tags = grown[ground]});
		for (size_t decal = 0; decal < decals.size(); ++decal) {
			INFO("ground " << ground << " decal " << decal);
			CHECK(grounds(decals[decal]) == painted[ground][decal]);
		}
		CHECK(plan.Refused() == 0);
	}
	// Of parts and ground, a decal of the ground's own paints the ground alone.
	for (size_t row = 0; row < rows.size(); ++row)
		CHECK_FALSE(Paints(plan, decals[4], row));
	// Ground that no decal here tells apart costs no mask, with or without parts.
	see({0, 5});
	plan.Build(decals, visible, {}, {}, here, {}, {.Source = 90, .Tags = WET});
	CHECK(plan.Count() == 0);
	see({2});
	plan.Build(decals, visible, {}, {}, here, {}, {.Source = 90, .Tags = WET});
	CHECK(plan.Count() == 1);
	CHECK(grounds(decals[2]));
}

TEST_CASE("a decal is deeper on ground that is drawn off its true place", "[render][decal]") {
	render::DecalView view = Looking({0.0f, 0.0f, 0.0f});
	view.Ground = {.Source = 90, .Whole = 40.0f, .Coarse = 60.0f, .VoxelSize = 2.0f};
	const core::Vector3 ahead = core::Vector3{0.3f, -0.2f, -1.0f}.Unit();
	effects::DecalFrame frame;
	frame.Instances = {Decal(ahead * 20.0f), Decal(ahead * 130.0f, 4.0f)};
	std::vector<render::VisibleDecal> visible;
	render::SelectDecals(frame, view, visible);
	REQUIRE(visible.size() == 2);
	// Full detail is where it is. Past it, half a cell: four metres wide at 60 m and as
	// much wider as it is further, by the axis it is furthest on.
	CHECK(visible[0].Slack == 0.0f);
	const float furthest = 130.0f * std::abs(ahead.Z);
	CHECK(std::abs(visible[1].Slack - furthest * 2.0f / 60.0f) < 1e-3f);
	CHECK(visible[1].Bounds.Maximum.Z - visible[1].Bounds.Minimum.Z > 8.0f + 1.9f * visible[1].Slack);

	// Only that asks for the ground to be marked, and no class with it.
	render::DecalReceiverPlan plan;
	plan.Build(frame.Instances, visible, {}, {}, {}, {}, view.Ground);
	CHECK(plan.Count() == 0);
	CHECK(plan.GroundMark() == render::DecalReceiverPlan::GROUND_BIT);
	frame.Instances.pop_back();
	render::SelectDecals(frame, view, visible);
	plan.Build(frame.Instances, visible, {}, {}, {}, {}, view.Ground);
	CHECK(plan.GroundMark() == 0);
}

TEST_CASE("many marked parts share a few classes, and too many paint nothing", "[render][decal]") {
	constexpr uint32_t PARTS = 600;
	std::vector<scene::DrawInstance> rows(PARTS);
	std::vector<uint32_t> order(PARTS);
	std::vector<effects::DecalInstance> decals;
	std::vector<render::VisibleDecal> visible;
	const auto build = [&](render::DecalReceiverPlan &plan, float spacing) {
		decals.clear();
		visible.clear();
		for (uint32_t part = 0; part < PARTS; ++part) {
			order[part] = part;
			rows[part].Source = part + 1;
			rows[part].HalfExtent = {0.5f, 0.5f, 0.5f};
			rows[part].Frame.Position = {
				static_cast<float>(part % 30) * spacing, static_cast<float>(part / 30) * spacing, 0.0f
			};
			decals.push_back(Decal(rows[part].Frame.Position, 0.4f));
			decals.back().Receivers = effects::DecalReceivers::ParentOnly;
			decals.back().Owner = part + 1;
			visible.push_back(
				{.Index = part,
				 .Opacity = 1.0f,
				 .Axes = {},
				 .Bounds = core::AABB::FromCentre(rows[part].Frame.Position, {0.4f, 0.4f, 0.4f})}
			);
		}
		plan.Build(decals, visible, rows, order, {}, {});
	};

	// A wall of touching blocks, each with a hole of its own.
	render::DecalReceiverPlan plan;
	build(plan, 1.0f);
	CHECK(plan.Refused() == 0);
	CHECK(plan.Count() >= 2);
	CHECK(plan.Count() <= 16);
	size_t wrong = 0;
	for (uint32_t decal = 0; decal < PARTS; ++decal) {
		wrong += !Paints(plan, decals[decal], decal);
		// Any other part the decal could reach refuses it.
		for (const uint32_t near : {decal + 1, decal + 30})
			if (near < PARTS && (near % 30 != 0 || near != decal + 1))
				wrong += Paints(plan, decals[decal], near);
	}
	CHECK(wrong == 0);

	// All in one place there are not enough classes. The rest refuse every decal
	// rather than take one that is not theirs.
	build(plan, 0.0f);
	CHECK(plan.Count() == render::DecalReceiverPlan::MAXIMUM);
	CHECK(plan.Refused() > 400);
	size_t painted = 0, stray = 0;
	for (uint32_t decal = 0; decal < PARTS; ++decal)
		for (uint32_t part = 0; part < PARTS; ++part)
			(part == decal ? painted : stray) += Paints(plan, decals[decal], part);
	CHECK(painted == render::DecalReceiverPlan::MAXIMUM - 1);
	CHECK(stray == 0);
}

TEST_CASE("a view with too many decals draws the nearest and does not waver", "[render][decal]") {
	constexpr size_t MOST = render::MAXIMUM_VISIBLE_DECALS;
	render::DecalView view{glm::perspectiveRH_ZO(1.5707963f, 1.0f, 0.1f, 5000.0f), {}, 4000, 4000, {}};
	effects::DecalFrame frame;
	const auto add = [&](float x, float away) {
		frame.Instances.push_back(Decal({x, 0.0f, -away}));
		frame.Instances.back().Id = 1000 + frame.Instances.size();
	};
	// Far to near, so that the nearest are not simply the first.
	for (size_t index = 0; index < MOST; ++index)
		add(0.0f, 300.0f - float(index) * 0.05f);
	std::vector<render::VisibleDecal> visible;
	render::DecalChoice choice;
	(void)render::SelectDecals(frame, view, visible, &choice);
	CHECK(visible.size() == MOST);
	CHECK(choice.Drawn.empty());

	// A hundred more in front push the furthest hundred out, and the order stays.
	for (size_t index = 0; index < 100; ++index)
		add(0.0f, 20.0f);
	(void)render::SelectDecals(frame, view, visible, &choice);
	REQUIRE(visible.size() == MOST);
	CHECK(choice.Drawn.size() == MOST);
	CHECK(visible.front().Index == 100);
	CHECK(visible.back().Index == MOST + 99);
	CHECK(std::ranges::is_sorted(visible, {}, &render::VisibleDecal::Index));

	// Two left and right with room for one of them. The camera sways between them:
	// with what it drew last it keeps to one, and without it changes every time.
	frame.Instances.resize(MOST - 1);
	for (effects::DecalInstance &decal : frame.Instances)
		decal.Frame.Position = {0.0f, 0.0f, -20.0f};
	add(-50.0f, 400.0f);
	add(50.0f, 400.0f);
	const auto drawn = [&](float eye, render::DecalChoice *known) {
		view.Viewer.Position.X = eye;
		(void)render::SelectDecals(frame, view, visible, known);
		REQUIRE(visible.size() == MOST);
		return visible.back().Index;
	};
	size_t changes = 0, wavers = 0;
	uint32_t before = drawn(-1.0f, &choice), loose = drawn(-1.0f, nullptr);
	CHECK(before == MOST - 1);
	for (int step = 0; step < 20; ++step) {
		const float eye = step % 2 == 0 ? 1.0f : -1.0f;
		changes += std::exchange(before, drawn(eye, &choice)) != before;
		wavers += std::exchange(loose, drawn(eye, nullptr)) != loose;
	}
	CHECK(changes == 0);
	CHECK(wavers == 20);
	// One that is nearer by more than the margin does take the place.
	frame.Instances.back().Frame.Position.Z = -300.0f;
	CHECK(drawn(0.0f, &choice) == MOST);

	// Many in one place: which are drawn does not depend on the order they come in.
	for (effects::DecalInstance &decal : frame.Instances)
		decal.Frame.Position = {0.0f, 0.0f, -20.0f};
	for (size_t index = 0; index < 500; ++index)
		add(0.0f, 20.0f);
	const auto ids = [&] {
		(void)render::SelectDecals(frame, view, visible);
		std::vector<uint64_t> found;
		for (const render::VisibleDecal &seen : visible)
			found.push_back(frame.Instances[seen.Index].Id);
		std::ranges::sort(found);
		return found;
	};
	const std::vector<uint64_t> first = ids();
	CHECK(first.size() == MOST);
	std::ranges::reverse(frame.Instances);
	CHECK(ids() == first);

	// One whose place is no number is not drawn at all.
	frame.Instances = {Decal({NAN, 0.0f, -10.0f}), Decal({0.0f, 0.0f, -10.0f})};
	(void)render::SelectDecals(frame, view, visible);
	REQUIRE(visible.size() == 1);
	CHECK(visible[0].Index == 1);
}

namespace {
	// One owner of a random layout: its part, and a decal of its own beside it.
	struct Marked {
		core::Vector3 Place, Half, Decal, DecalHalf;
		uint64_t Tags = 0;
	};

	// The rule `PlaceOwners` keeps, written out pair by pair: in the order they start
	// on X, each takes the first class of its kind that nobody in reach of it has.
	std::vector<uint32_t> ClassesByPairs(const std::vector<Marked> &marked) {
		struct Box {
			core::AABB Painted, Bounds;
		};
		std::vector<Box> boxes;
		for (const Marked &one : marked) {
			const float radius = one.Half.Magnitude();
			boxes.push_back(
				{core::AABB::FromCentre(one.Decal, one.DecalHalf),
				 core::AABB::FromCentre(one.Place, {radius, radius, radius})}
			);
		}
		std::vector<uint32_t> order(marked.size());
		for (uint32_t index = 0; index < order.size(); ++index)
			order[index] = index;
		std::ranges::stable_sort(order, {}, [&](uint32_t index) {
			return std::min(boxes[index].Painted.Minimum.X, boxes[index].Bounds.Minimum.X);
		});
		std::vector<uint32_t> classes(marked.size());
		std::vector<uint64_t> kinds{0};
		for (size_t at = 0; at < order.size(); ++at) {
			const uint32_t own = order[at];
			std::vector<bool> taken(render::DecalReceiverPlan::MAXIMUM + 2);
			for (size_t before = 0; before < at; ++before) {
				const Box &other = boxes[order[before]];
				if (other.Painted.Overlaps(boxes[own].Bounds) || boxes[own].Painted.Overlaps(other.Bounds))
					taken[classes[order[before]]] = true;
			}
			uint32_t held = 1;
			while (held < kinds.size() && (taken[held] || kinds[held] != marked[own].Tags))
				++held;
			if (held == kinds.size() && held <= render::DecalReceiverPlan::MAXIMUM)
				kinds.push_back(marked[own].Tags);
			// The refused wear the last class, which then paints nothing.
			classes[own] = held;
		}
		return classes;
	}
}

TEST_CASE("marked parts get the classes a search of every pair gives them", "[render][decal]") {
	std::mt19937 random(28);
	const auto between = [&](float low, float high) {
		return std::uniform_real_distribution<float>(low, high)(random);
	};
	size_t refused = 0, shared = 0, wrong = 0;
	for (int layout = 0; layout < 400; ++layout) {
		// From a few parts to hundreds, from far apart to all in one heap, flat along
		// one axis or not, of like sizes or not, with their decals on them or away.
		const auto count = static_cast<uint32_t>(between(0.0f, layout % 8 == 0 ? 600.0f : 80.0f));
		const float side = layout % 16 == 0 ? 2.0f : 40.0f;
		const core::Vector3 room{
			between(0.0f, side) * float(layout % 3 != 0),
			between(0.0f, side) * float(layout % 5 != 0),
			between(0.0f, side) * float(layout % 7 != 0)
		};
		const float away = layout % 4 == 1 ? 12.0f : 0.2f;
		const float grid = layout % 6 == 0 ? 1.0f : 0.0f;
		std::vector<Marked> marked(count);
		std::vector<scene::DrawInstance> rows(count);
		std::vector<uint32_t> order(count);
		std::vector<effects::DecalInstance> decals;
		std::vector<render::VisibleDecal> visible;
		for (uint32_t index = 0; index < count; ++index) {
			Marked &one = marked[index];
			one.Place = {between(0.0f, room.X), between(0.0f, room.Y), between(0.0f, room.Z)};
			// Many equal starts and boxes that only touch.
			if (grid > 0.0f)
				one.Place = {std::round(one.Place.X), std::round(one.Place.Y), std::round(one.Place.Z)};
			one.Half = grid > 0.0f ? core::Vector3{0.5f, 0.0f, 0.0f}
								   : core::Vector3{between(0.1f, 2.0f), between(0.1f, 2.0f), 0.1f};
			one.Decal = one.Place + core::Vector3{between(-away, away), between(-away, away), 0.0f};
			one.DecalHalf = {between(0.1f, 2.0f), between(0.1f, 2.0f), between(0.1f, 8.0f)};
			one.Tags = layout % 2 == 0 ? 0 : uint64_t{1} << (random() % 3);

			order[index] = index;
			rows[index].Source = index + 1;
			rows[index].HalfExtent = one.Half;
			rows[index].Frame.Position = one.Place;
			rows[index].TagMask = one.Tags;
			// Every part is within the reach of all decals, so each is judged.
			decals.push_back(Decal(one.Decal));
			decals.back().Receivers = effects::DecalReceivers::ParentOnly;
			decals.back().Owner = index + 1;
			decals.back().IgnoreTags = 8;
			decals.back().ReceiverTags = one.Tags;
			visible.push_back(
				{.Index = index,
				 .Opacity = 1.0f,
				 .Axes = {},
				 .Bounds = core::AABB::FromCentre(one.Decal, one.DecalHalf)}
			);
		}
		if (count == 0) continue;
		core::AABB reach = visible.front().Bounds;
		for (const render::VisibleDecal &seen : visible)
			reach = {reach.Minimum.Min(seen.Bounds.Minimum), reach.Maximum.Max(seen.Bounds.Maximum)};
		// One the decals together do not reach has no class and is in nobody's way.
		std::vector<uint32_t> judged;
		std::vector<Marked> met;
		for (uint32_t index = 0; index < count; ++index) {
			const float radius = marked[index].Half.Magnitude();
			if (!core::AABB::FromCentre(marked[index].Place, {radius, radius, radius}).Overlaps(reach))
				continue;
			judged.push_back(index);
			met.push_back(marked[index]);
		}
		render::DecalReceiverPlan plan;
		plan.Build(decals, visible, rows, order, {}, {});
		const std::vector<uint32_t> expected = ClassesByPairs(met);
		const std::span<const uint8_t> marks = plan.Marks();
		REQUIRE(marks.size() == (met.empty() ? 0 : count));
		size_t without = 0;
		for (size_t at = 0; at < met.size(); ++at) {
			const bool none = expected[at] > render::DecalReceiverPlan::MAXIMUM;
			without += none;
			wrong += marks[judged[at]] != (none ? render::DecalReceiverPlan::MAXIMUM : expected[at]);
		}
		CHECK(plan.Refused() == without);
		refused += without;
		shared += met.size() - without - std::min<size_t>(plan.Count(), met.size() - without);
	}
	CHECK(wrong == 0);
	// The layouts have both ends: classes worn by many, and too few of them.
	CHECK(refused > 100);
	CHECK(shared > 1000);
}
