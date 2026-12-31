#include "portal/SurfaceCapturePlan.hpp"

#include "RenderTypes.hpp"
#include "portal/SurfaceCaptureCache.hpp"

#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

TEST_SUITE_ID("engine.render.surfacecaptureplan")

namespace {
	using namespace engine;
	using namespace engine::render;
	// One mirror ahead of the eye at the origin and a second behind it facing
	// the first, so the second shows only inside the first's picture.
	struct MirrorCaptures {
		std::array<SurfaceView, 2> Mirrors;
		SurfaceCaptureRequest Request;
		MirrorCaptures() {
			auto &mirror = Mirrors[0];
			mirror.Index = 0;
			mirror.PaneCentre = {0, 0, -3};
			mirror.PaneNormal = {0, 0, 1};
			mirror.PaneFirst = {2, 0, 0};
			mirror.PaneSecond = {0, 2, 0};
			mirror.Width = 16;
			mirror.Height = 8;
			Mirrors[1] = mirror;
			Mirrors[1].Index = 1;
			Mirrors[1].PaneCentre = {0, 0, 1};
			Mirrors[1].PaneNormal = {0, 0, -1};
			Request.Mirrors = Mirrors;
			scene::Camera camera;
			camera.FieldOfViewRadians = 1.57079632679489661923f;
			Request.Projection = scene::ResolveCamera({}, camera, 2).Projection;
			Request.Width = 32;
			Request.Height = 16;
			Request.Depth = 2;
			Request.PixelBudget = UINT64_MAX;
		}
	};

	std::vector<SurfaceView> MirrorBallViews() {
		const float phi = (1.0f + std::sqrt(5.0f)) * .5f;
		const std::array<core::Vector3, 12> vertices{
			core::Vector3{-1, phi, 0},
			{1, phi, 0},
			{-1, -phi, 0},
			{1, -phi, 0},
			{0, -1, phi},
			{0, 1, phi},
			{0, -1, -phi},
			{0, 1, -phi},
			{phi, 0, -1},
			{phi, 0, 1},
			{-phi, 0, -1},
			{-phi, 0, 1}
		};
		const std::array<std::array<size_t, 3>, 20> indices{
			{{0, 11, 5},  {0, 5, 1},  {0, 1, 7},  {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4},
			 {11, 10, 2}, {10, 7, 6}, {7, 1, 8},  {3, 9, 4},  {3, 4, 2},   {3, 2, 6}, {3, 6, 8},
			 {3, 8, 9},	  {4, 9, 5},  {2, 4, 11}, {6, 2, 10}, {8, 6, 7},   {9, 8, 1}}
		};
		std::vector<std::array<core::Vector3, 3>> faces;
		for (const auto &face : indices) {
			faces.push_back({vertices[face[0]], vertices[face[1]], vertices[face[2]]});
		}
		for (size_t subdivision = 0; subdivision < 2; ++subdivision) {
			std::vector<std::array<core::Vector3, 3>> split;
			for (const auto &face : faces) {
				const auto ab = (face[0] + face[1]) * .5f;
				const auto bc = (face[1] + face[2]) * .5f;
				const auto ca = (face[2] + face[0]) * .5f;
				split.push_back({face[0], ab, ca});
				split.push_back({face[1], bc, ab});
				split.push_back({face[2], ca, bc});
				split.push_back({ab, bc, ca});
			}
			faces = std::move(split);
		}
		std::vector<SurfaceView> mirrors;
		for (auto face : faces) {
			for (auto &vertex : face)
				vertex = vertex.Unit() * 12.0f;
			const auto centre = (face[0] + face[1] + face[2]) / 3.0f;
			auto normal = (face[1] - face[0]).Cross(face[2] - face[0]).Unit();
			if (normal.Dot(centre) < 0) normal = -normal;
			const auto first = (face[1] - face[0]).Unit();
			const auto second = normal.Cross(first);
			float leastX = std::numeric_limits<float>::max(), mostX = -leastX;
			float leastY = leastX, mostY = -leastY;
			for (const auto &vertex : face) {
				const auto offset = vertex - centre;
				leastX = std::min(leastX, offset.Dot(first));
				mostX = std::max(mostX, offset.Dot(first));
				leastY = std::min(leastY, offset.Dot(second));
				mostY = std::max(mostY, offset.Dot(second));
			}
			SurfaceView mirror;
			mirror.Index = static_cast<int16_t>(mirrors.size());
			mirror.PaneCentre = centre + first * ((leastX + mostX) * .5f) +
								second * ((leastY + mostY) * .5f) + core::Vector3{0, 22, 0};
			mirror.PaneNormal = normal;
			mirror.PaneFirst = first * ((mostX - leastX) * .5f);
			mirror.PaneSecond = second * ((mostY - leastY) * .5f);
			mirror.Width = 4;
			mirror.Height = 2;
			mirrors.push_back(mirror);
		}
		return mirrors;
	}
}

TEST_CASE("surface capture cache reuses only an unchanged retained scene", "[render][surface-capture-plan]") {
	using namespace engine::render;
	MirrorCaptures scene;
	SurfaceCaptureCache cache;
	const uint64_t signature = SurfaceCaptureSignature(scene.Request);
	CHECK(cache.NeedsRefresh(signature));

	cache.Commit(signature, false);
	CHECK_FALSE(cache.NeedsRefresh(signature));
	CHECK_FALSE(cache.BudgetExceeded);

	scene.Request.Frame.Position.X = 1.0f;
	CHECK(cache.NeedsRefresh(SurfaceCaptureSignature(scene.Request)));
	scene.Request.Frame.Position.X = 0.0f;
	scene.Request.Width++;
	CHECK(cache.NeedsRefresh(SurfaceCaptureSignature(scene.Request)));
	scene.Request.Width--;
	scene.Mirrors[1].PaneCentre.Z += 1.0f;
	CHECK(cache.NeedsRefresh(SurfaceCaptureSignature(scene.Request)));
	const uint64_t movedSignature = SurfaceCaptureSignature(scene.Request);
	scene.Request.MirrorDepth = 1;
	CHECK(SurfaceCaptureSignature(scene.Request) != movedSignature);
	const uint64_t depthSignature = SurfaceCaptureSignature(scene.Request);
	scene.Request.RootLimit = 1;
	CHECK(SurfaceCaptureSignature(scene.Request) != depthSignature);

	const uint64_t changedSignature = SurfaceCaptureSignature(scene.Request);
	cache.Commit(changedSignature, true);
	CHECK_FALSE(cache.NeedsRefresh(changedSignature));
	CHECK(cache.BudgetExceeded);
}

TEST_CASE("surface captures preserve all 320 root slots", "[render][surface-capture-plan][surface-wide]") {
	constexpr size_t FACETS = 320;
	REQUIRE(engine::scene::MAX_SURFACES >= FACETS);
	MirrorCaptures scene;
	std::vector<SurfaceView> mirrors(FACETS, scene.Mirrors[0]);
	for (size_t index = 0; index < mirrors.size(); ++index) {
		mirrors[index].Index = static_cast<int16_t>(index);
		mirrors[index].Width = 4;
		mirrors[index].Height = 2;
	}
	scene.Request.Mirrors = mirrors;
	scene.Request.Depth = 1;
	scene.Request.PixelBudget = FACETS * 8;
	SurfaceCapturePlan plan;
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
	CHECK(plan.Entries.size() == FACETS);
	CHECK(plan.Pixels == scene.Request.PixelBudget);
	for (size_t index = 0; index < FACETS; ++index) {
		INFO("surface " << index);
		REQUIRE(plan.Roots[index] != NO_SURFACE_CAPTURE);
		const auto &entry = plan.Entries[plan.Roots[index]];
		CHECK(entry.Slot == static_cast<int16_t>(index));
		CHECK(entry.Arrival == static_cast<int16_t>(index));
		CHECK(entry.RootSlot == static_cast<int16_t>(index));
	}
}

TEST_CASE(
	"a 320-facet mirror ball honors one mirror bounce", "[render][surface-capture-plan][surface-wide]"
) {
	const auto mirrors = MirrorBallViews();
	REQUIRE(mirrors.size() == 320);
	MirrorCaptures scene;
	scene.Request.Mirrors = mirrors;
	scene.Request.Frame = core::CFrame::LookAt({0, 26, 46}, {0, 22, 0});
	scene.Request.PixelBudget = UINT64_MAX;
	SurfaceCapturePlan plan;
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::BudgetExceeded);
	CHECK(plan.Entries.empty());
	scene.Request.MirrorDepth = 1;
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
	REQUIRE(plan.Entries.size() > 100);
	for (const auto &entry : plan.Entries) {
		CHECK(entry.Depth == 1);
		CHECK(plan.Roots[entry.Slot] != NO_SURFACE_CAPTURE);
	}
}

TEST_CASE(
	"nested mirror captures execute in postorder with each parent's fitted lens",
	"[render][surface-capture-plan]"
) {
	MirrorCaptures scene;
	SurfaceCapturePlan plan;
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
	REQUIRE(plan.Entries.size() == 2);
	REQUIRE(plan.Postorder.size() == 2);
	CHECK(plan.Postorder[0] == 1);
	CHECK(plan.Postorder[1] == 0);
	CHECK(plan.Roots[0] == 0);
	CHECK(plan.Roots[1] == NO_SURFACE_CAPTURE);
	const auto &outer = plan.Entries[0];
	const auto &inner = plan.Entries[1];
	CHECK(plan.ChildOf(outer, 1) == 1);
	CHECK(outer.Arrival == 0);
	CHECK(inner.Arrival == 1);
	CHECK(inner.Depth == 2);
	CHECK(plan.ChildOf(inner, 0) == NO_SURFACE_CAPTURE);
	CHECK(outer.Frame.Position.Z == Catch::Approx(-6));
	CHECK(inner.Frame.Position.Z == Catch::Approx(8));
	CHECK(plan.Pixels == uint64_t(outer.Width) * outer.Height + uint64_t(inner.Width) * inner.Height);
	const auto *allocation = plan.Entries.data();
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
	CHECK(plan.Entries.data() == allocation);
}

TEST_CASE("facing mirrors nest to the full path bound and no further", "[render][surface-capture-plan]") {
	MirrorCaptures scene;
	// Two wide mirrors facing each other, with the eye between them, show each
	// other at every level.
	for (auto &mirror : scene.Mirrors) {
		mirror.PaneFirst = {40, 0, 0};
		mirror.PaneSecond = {0, 40, 0};
	}
	scene.Request.Depth = MAX_CAPTURE_DEPTH;
	SurfaceCapturePlan plan;
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
	REQUIRE(plan.Entries.size() == MAX_CAPTURE_DEPTH);
	for (uint32_t index = 0; index < MAX_CAPTURE_DEPTH; ++index) {
		INFO("level " << index);
		const auto &entry = plan.Entries[index];
		CHECK(entry.Depth == index + 1);
		CHECK(entry.Slot == int16_t(index % 2));
		CHECK(entry.RootSlot == 0);
		CHECK(plan.Postorder[index] == MAX_CAPTURE_DEPTH - 1 - index);
		if (index + 1 < MAX_CAPTURE_DEPTH) {
			CHECK(plan.ChildOf(entry, (index + 1) % 2) == index + 1);
		}
	}

	scene.Request.Depth = MAX_CAPTURE_DEPTH + 1;
	CHECK(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Invalid);
	CHECK(plan.Entries.empty());
}

TEST_CASE("a root limit keeps the mirrors that cover most of the view", "[render][surface-capture-plan]") {
	MirrorCaptures scene;
	std::vector<SurfaceView> mirrors(4, scene.Mirrors[0]);
	const std::array<float, 4> distances{20, 5, 10, 5};
	for (size_t index = 0; index < mirrors.size(); ++index) {
		mirrors[index].Index = int16_t(index);
		mirrors[index].PaneCentre.Z = -distances[index];
	}
	// Behind every one of those and facing them, so each picture shows it.
	mirrors.push_back(scene.Mirrors[1]);
	mirrors.back().Index = 4;
	scene.Request.Mirrors = mirrors;
	scene.Request.Width = 1024;
	scene.Request.Height = 512;
	SurfaceCapturePlan plan;
	const auto roots = [&](uint32_t limit) {
		scene.Request.RootLimit = limit;
		REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
		std::vector<int16_t> slots;
		for (size_t slot = 0; slot < plan.Roots.size(); ++slot) {
			if (plan.Roots[slot] != NO_SURFACE_CAPTURE) slots.push_back(int16_t(slot));
		}
		return slots;
	};
	CHECK(roots(4) == std::vector<int16_t>{0, 1, 2, 3});
	CHECK(roots(3) == std::vector<int16_t>{1, 2, 3});
	// The two nearest tie, and the lower slot wins.
	CHECK(roots(1) == std::vector<int16_t>{1});
	// The limit counts the view's own mirrors, not the ones inside a picture.
	CHECK(plan.ChildOf(plan.Entries[plan.Roots[1]], 4) != NO_SURFACE_CAPTURE);
	CHECK(roots(0).empty());
}

TEST_CASE(
	"surface planning refuses exhausted budgets before leaving partial captures",
	"[render][surface-capture-plan]"
) {
	MirrorCaptures scene;
	SurfaceCapturePlan plan;
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
	scene.Request.PixelBudget = plan.Pixels;
	SECTION("one pixel short") {
		scene.Request.PixelBudget--;
	}
	SECTION("zero recursion with a visible mirror") {
		scene.Request.Depth = 0;
	}
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::BudgetExceeded);
	CHECK(plan.Entries.empty());
	CHECK(plan.Postorder.empty());
	CHECK(plan.Pixels == 0);
	CHECK(plan.Roots[0] == NO_SURFACE_CAPTURE);
}

TEST_CASE(
	"mirror depth and a requested recursion bound end mirror-in-mirror recursion",
	"[render][surface-capture-plan]"
) {
	MirrorCaptures scene;
	const auto defaultMirrorDepth = scene.Request.MirrorDepth;
	scene.Request.MirrorDepth = 1;
	SurfaceCapturePlan plan;
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
	REQUIRE(plan.Entries.size() == 1);
	CHECK(plan.ChildOf(plan.Entries[0], 1) == NO_SURFACE_CAPTURE);
	scene.Request.MirrorDepth = 2;
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
	REQUIRE(plan.Entries.size() == 2);
	CHECK(plan.ChildOf(plan.Entries[0], 1) == 1);

	// A requested recursion bound permits an explicit terminal surface.
	scene.Request.MirrorDepth = defaultMirrorDepth;
	scene.Request.Depth = 1;
	scene.Request.PixelBudget = 128;
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
	REQUIRE(plan.Entries.size() == 1);
	CHECK(plan.ChildOf(plan.Entries[0], 1) == NO_SURFACE_CAPTURE);
	CHECK(plan.Pixels == 128);
}

TEST_CASE(
	"surface plans reject ambiguous slots and nonfinite projection inputs", "[render][surface-capture-plan]"
) {
	MirrorCaptures scene;
	SECTION("two mirrors cannot share an input slot") {
		scene.Mirrors[1].Index = 0;
	}
	SECTION("invalid projection") {
		scene.Request.Projection[0][0] = std::numeric_limits<float>::infinity();
	}
	SurfaceCapturePlan plan;
	CHECK(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Invalid);
	CHECK(plan.Entries.empty());
}

TEST_CASE(
	"child mirror resolution fits the parent capture without changing its authored aspect",
	"[render][surface-capture-plan]"
) {
	MirrorCaptures scene;
	for (auto &mirror : scene.Mirrors) {
		mirror.Width = 512;
		mirror.Height = 512;
	}
	SurfaceCapturePlan plan;
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
	REQUIRE(plan.Entries.size() == 2);
	CHECK(plan.Entries[0].Width == 16);
	CHECK(plan.Entries[0].Height == 16);
	CHECK(plan.Entries[1].Width == plan.Entries[1].Height);
	CHECK(plan.Entries[1].Width <= 16);
	CHECK(scene.Mirrors[0].Width == 512);
	CHECK(scene.Mirrors[0].Height == 512);
}
TEST_CASE(
	"child transparency orders existing packed slots from its own eye", "[render][surface-capture-plan]"
) {
	std::array<scene::DrawInstance, 4> instances;
	instances[1].Frame.Position = {20, 0, -4};
	instances[2].Frame.Position = {20, 0, -6};
	instances[3].Frame.Position = instances[1].Frame.Position;
	const std::array<uint32_t, 4> packed{0, 3, 1, 2};
	std::vector<CaptureBlendSlot> order;
	REQUIRE(OrderCaptureTransparency(instances, packed, 1, 3, {0, 0, -6}, order));
	REQUIRE(order.size() == 3);
	CHECK(order[0].Slot == 2);
	CHECK(order[1].Slot == 1);
	CHECK(order[2].Slot == 3);
	const auto *storage = order.data();
	REQUIRE(OrderCaptureTransparency(instances, packed, 1, 3, {20, 0, 4}, order));
	CHECK(order[0].Slot == 3);
	CHECK(order[1].Slot == 2);
	CHECK(order[2].Slot == 1);
	CHECK(order.data() == storage);
	CHECK_FALSE(OrderCaptureTransparency(instances, packed, UINT32_MAX, 3, {}, order));
	CHECK(order.empty());
	const std::array<uint32_t, 2> invalid{1, 99};
	CHECK_FALSE(OrderCaptureTransparency(instances, invalid, 0, 2, {}, order));
	CHECK(order.empty());
}

TEST_CASE(
	"mirror captures shrink to their screen footprint in power-of-two steps", "[render][surface-capture-plan]"
) {
	using engine::render::MIN_MIRROR_CAPTURE_EXTENT;
	using engine::render::MirrorCaptureExtent;
	CHECK(MirrorCaptureExtent(512, 41, 0) == 64);
	CHECK(MirrorCaptureExtent(512, 64, 0) == 64);
	CHECK(MirrorCaptureExtent(512, 65, 0) == 128);
	CHECK(MirrorCaptureExtent(512, 900, 0) == 512);
	CHECK(MirrorCaptureExtent(512, UINT32_MAX, 0) == 512);
	CHECK(MirrorCaptureExtent(512, 2, 0) == MIN_MIRROR_CAPTURE_EXTENT);
	CHECK(MirrorCaptureExtent(8, 2, 0) == 8);

	// A held size is kept until the footprint falls to a quarter of it, and a
	// footprint above it grows at once.
	CHECK(MirrorCaptureExtent(512, 60, 128) == 128);
	CHECK(MirrorCaptureExtent(512, 33, 128) == 128);
	CHECK(MirrorCaptureExtent(512, 32, 128) == 32);
	CHECK(MirrorCaptureExtent(512, 129, 128) == 256);
	CHECK(MirrorCaptureExtent(512, 60, 1024) == 64);
}

TEST_CASE("a root mirror capture follows the pane's projected size", "[render][surface-capture-plan]") {
	MirrorCaptures scene;
	scene.Mirrors[0].Width = 512;
	scene.Mirrors[0].Height = 256;
	scene.Request.Width = 1024;
	scene.Request.Height = 512;
	scene.Request.Depth = 1;
	scene.Request.PixelBudget = UINT64_MAX;
	SurfaceCapturePlan plan;

	const auto captureAt = [&](float distance) {
		scene.Mirrors[0].PaneCentre = {0, 0, -distance};
		REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
		REQUIRE(plan.Roots[0] != NO_SURFACE_CAPTURE);
		const auto &entry = plan.Entries[plan.Roots[0]];
		const uint32_t needed = PaneScreenExtent(
			scene.Request.Projection * glm::inverse(scene.Request.Frame.ToMatrix()),
			scene.Mirrors[0].PaneCentre,
			scene.Mirrors[0].PaneFirst,
			scene.Mirrors[0].PaneSecond,
			scene.Request.Width,
			scene.Request.Height
		);
		INFO(
			"distance " << distance << " needs " << needed << " and got " << entry.Width << "x"
						<< entry.Height
		);
		// Never coarser than the screen, and the authored aspect is kept.
		CHECK(std::max(entry.Width, entry.Height) >= std::min(needed, 512u));
		CHECK(entry.Width == entry.Height * 2);
		return entry.Width;
	};

	const uint32_t near = captureAt(3);
	const uint32_t far = captureAt(60);
	CHECK(near == 512);
	CHECK(far < near);
	CHECK(far >= MIN_MIRROR_CAPTURE_EXTENT);
	CHECK(plan.Pixels == uint64_t(far) * (far / 2));

	// A held larger texture survives a small step back.
	std::array<uint32_t, engine::scene::MAX_SURFACES> held{};
	held[0] = far * 2;
	scene.Request.Held = held;
	CHECK(captureAt(60) == far * 2);
}

TEST_CASE("a pane reaching behind the eye has an unbounded footprint", "[render][surface-capture-plan]") {
	MirrorCaptures scene;
	const glm::mat4 viewProjection = scene.Request.Projection * glm::inverse(scene.Request.Frame.ToMatrix());
	CHECK(PaneScreenExtent(viewProjection, {0, 0, -3}, {2, 0, 0}, {0, 2, 0}, 32, 16) == 11);
	CHECK(PaneScreenExtent(viewProjection, {0, 0, 0}, {0, 0, 2}, {0, 2, 0}, 32, 16) == UINT32_MAX);
}

TEST_CASE("a capture keeps only the world slots its frustum can see", "[render][surface-capture-plan]") {
	// A row of unit cubes along X in front of a camera at the origin looking
	// down -Z, packed in reverse so the packed order is not the source order.
	constexpr uint32_t COUNT = 40;
	std::vector<scene::DrawInstance> instances(COUNT);
	std::vector<uint32_t> packed(COUNT);
	for (uint32_t index = 0; index < COUNT; ++index) {
		instances[index].Frame = core::CFrame(core::Vector3{float(index) * 4.0f - 80.0f, 0.0f, -10.0f});
		packed[index] = COUNT - 1 - index;
	}
	scene::Camera camera;
	camera.FieldOfViewRadians = 1.57079632679489661923f;
	const auto matrices = scene::ResolveCamera({}, camera, 1);
	CaptureSight sight = CaptureSight::Of(matrices.ViewProjection, 0, 0);

	CaptureSlotBounds bounds;
	REQUIRE(bounds.Build(instances, packed, COUNT));
	CHECK(bounds.Slots.size() == COUNT);
	CHECK(bounds.Blocks.size() == (COUNT + CaptureSlotBounds::BLOCK - 1) / CaptureSlotBounds::BLOCK);
	std::vector<uint8_t> mask;
	const uint32_t seen = CullCaptureSlots(bounds, sight, mask);
	REQUIRE(mask.size() == COUNT);
	uint32_t marked = 0;
	for (uint32_t slot = 0; slot < COUNT; ++slot) {
		// A 90 degree lens at distance 10 sees x in [-10, 10], plus half a cube.
		const float x = instances[packed[slot]].Frame.Position.X;
		INFO("slot " << slot << " at x " << x);
		if (std::abs(x) < 10.0f) {
			CHECK(mask[slot] == 1);
		}
		if (std::abs(x) > 11.5f) {
			CHECK(mask[slot] == 0);
		}
		marked += mask[slot];
	}
	CHECK(seen == marked);
	CHECK(seen < COUNT / 2);

	// The lens has cubes of 0.1 at a distance of 10 cover half a pixel of a picture 100 high, and a
	// whole one of a picture 200 wide. What glows shows at any size.
	for (scene::DrawInstance &row : instances)
		row.HalfExtent = core::Vector3{0.0289f, 0.0289f, 0.0289f};
	instances[20].EmissiveStrength = 1.0f;
	REQUIRE(bounds.Build(instances, packed, COUNT));
	std::vector<CaptureBlendSlot> order;
	const auto kept = [&](uint32_t width, uint32_t height) {
		sight = CaptureSight::Of(matrices.ViewProjection, width, height);
		REQUIRE(OrderCaptureTransparency(instances, packed, 0, COUNT, {}, order));
		KeepSeen(instances, sight, order);
		const uint32_t count = CullCaptureSlots(bounds, sight, mask);
		CHECK(order.size() == count);
		for (const CaptureBlendSlot &slot : order)
			CHECK(mask[slot.Slot] == 1);
		return count;
	};
	const uint32_t all = kept(0, 0);
	CHECK(all >= 4);
	CHECK(kept(100, 100) == 1);
	CHECK(mask[COUNT - 1 - 20] == 1);
	CHECK(kept(200, 100) == all);
	CHECK(kept(200, 200) == all);

	// Bones may raise an arm out of the box, so a skinned row beside the frustum stays.
	instances[0].Frame.Position = {10.9f, 0.0f, -10.0f};
	instances[0].HalfExtent = {0.4f, 0.4f, 0.4f};
	packed[0] = 0;
	REQUIRE(bounds.Build(instances, packed, 1));
	CHECK(CullCaptureSlots(bounds, sight, mask) == 0);
	instances[0].SkinCount = 1;
	REQUIRE(bounds.Build(instances, packed, 1));
	CHECK(CullCaptureSlots(bounds, sight, mask) == 1);

	// A packed slot naming no instance builds nothing.
	packed[3] = COUNT;
	CHECK_FALSE(bounds.Build(instances, packed, COUNT));
	CHECK(bounds.Slots.empty());
	CHECK(bounds.Blocks.empty());
}

TEST_CASE("a pane box reaches a pixel only if it covers a pixel centre", "[render][surface-capture-plan]") {
	// An identity projection onto a 4x4 image: world x and y in [-1, 1] land
	// on pixels [0, 4], so the centres sit at world -0.75, -0.25, 0.25, 0.75.
	const glm::mat4 flat{1.0f};
	const auto at = [](float x, float y) { return core::CFrame(core::Vector3{x, y, 0.5f}); };

	// Between four centres, and on one.
	CHECK_FALSE(BoxReachesPixelCentre(flat, at(0, 0), {0.1f, 0.1f, 0.1f}, 4, 4));
	CHECK(BoxReachesPixelCentre(flat, at(0.25f, 0.25f), {0.01f, 0.01f, 0.01f}, 4, 4));
	// Within the sixteenth-of-a-pixel margin of a centre.
	CHECK(BoxReachesPixelCentre(flat, at(0.25f + 0.03f, 0.25f), {0.01f, 0.01f, 0.01f}, 4, 4));
	// Outside the image.
	CHECK_FALSE(BoxReachesPixelCentre(flat, at(1.5f, 0), {0.2f, 0.2f, 0.2f}, 4, 4));

	// A diagonal sliver whose bounds hold several centres but whose outline,
	// on the pixel line y = x + 0.5, passes between them.
	const core::CFrame turned = core::CFrame::FromAxisAngle(core::Vector3{0, 0, 1}, 0.78539816f);
	const core::Vector3 sliver{0.6f, 0.02f, 0.02f};
	CHECK_FALSE(BoxReachesPixelCentre(flat, at(0, 0.25f) * turned, sliver, 4, 4));
	CHECK(BoxReachesPixelCentre(flat, at(0.25f, 0.25f) * turned, sliver, 4, 4));

	// A corner behind the eye has no bounded footprint.
	scene::Camera camera;
	const glm::mat4 viewProjection = scene::ResolveCamera({}, camera, 1).ViewProjection;
	CHECK(BoxReachesPixelCentre(viewProjection, core::CFrame(core::Vector3{0, 0, 0}), {1, 1, 1}, 4, 4));
}

TEST_CASE("a one-sided mirror seen from behind gets no capture", "[render][surface-capture-plan]") {
	MirrorCaptures scene;
	scene.Request.Depth = 1;
	// The pane at z = -3 faces away from the eye at the origin.
	scene.Mirrors[0].PaneNormal = {0, 0, -1};
	SurfaceCapturePlan plan;
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
	CHECK(plan.Roots[0] != NO_SURFACE_CAPTURE);
	scene.Mirrors[0].DoubleSided = false;
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
	CHECK(plan.Roots[0] == NO_SURFACE_CAPTURE);
	CHECK(plan.Entries.empty());
	// Facing the eye, the same one-sided mirror captures.
	scene.Mirrors[0].PaneNormal = {0, 0, 1};
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
	CHECK(plan.Roots[0] != NO_SURFACE_CAPTURE);
}

TEST_CASE("a mirror outside every shown frustum gets no capture", "[render][surface-capture-plan]") {
	MirrorCaptures scene;
	scene.Request.MirrorDepth = 2;
	SurfaceCapturePlan plan;
	SECTION("behind the eye") {
		scene.Mirrors[0].PaneCentre = {0, 0, 6};
		scene.Mirrors[0].PaneNormal = {0, 0, -1};
	}
	SECTION("beside the view") {
		scene.Mirrors[0].PaneCentre = {40, 0, -3};
	}
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
	CHECK(plan.Entries.empty());
	CHECK(plan.Roots[0] == NO_SURFACE_CAPTURE);
}

TEST_CASE(
	"a mirror seen only through another mirror is captured inside it", "[render][surface-capture-plan]"
) {
	MirrorCaptures scene;
	scene.Request.PixelBudget = UINT64_MAX;
	scene.Request.MirrorDepth = 2;
	// The second mirror is behind the eye, facing the first, so only the
	// first mirror's picture shows it.
	std::array mirrors{scene.Mirrors[0], scene.Mirrors[0]};
	mirrors[1].Index = 1;
	mirrors[1].PaneCentre = {0, 0, 3};
	mirrors[1].PaneNormal = {0, 0, -1};
	scene.Request.Mirrors = mirrors;
	SurfaceCapturePlan plan;
	REQUIRE(PlanSurfaceCaptures(scene.Request, plan) == SurfaceCaptureStatus::Ok);
	CHECK(plan.Roots[1] == NO_SURFACE_CAPTURE);
	REQUIRE(plan.Roots[0] != NO_SURFACE_CAPTURE);
	const uint16_t child = plan.ChildOf(plan.Entries[plan.Roots[0]], 1);
	REQUIRE(child != NO_SURFACE_CAPTURE);
	CHECK(plan.Entries[child].Depth == 2);
	CHECK(plan.Entries[child].Slot == 1);
}

TEST_CASE("a surface's rate cap drops frames rather than queueing them", "[render][surface-capture-plan]") {
	using engine::render::DueToDraw;
	// Never drawn draws now, whatever the cap says: a pane walked up to must
	// not show its own tint for an interval before the picture arrives.
	CHECK(DueToDraw(-1.0, 120.0f, 0.0));
	CHECK_FALSE(DueToDraw(1.0, 120.0f, 1.0 + 1.0 / 240.0));
	CHECK(DueToDraw(1.0, 120.0f, 1.0 + 1.0 / 60.0));
	// Zero asks for every frame, a negative rate must not black a surface out,
	// and a clock that has not advanced must not freeze every capped one.
	CHECK(DueToDraw(1.0, 0.0f, 1.0));
	CHECK(DueToDraw(1.0, -30.0f, 1.0));
	CHECK(DueToDraw(1.0, 120.0f, 1.0));
}

TEST_CASE("a frame's scale and pixel goal shrink a capture plan in steps", "[render][surface-capture-plan]") {
	MirrorCaptures fixture;
	for (SurfaceView &mirror : fixture.Mirrors) {
		mirror.Width = 512;
		mirror.Height = 512;
	}
	fixture.Request.Width = 1024;
	fixture.Request.Height = 1024;
	fixture.Request.Depth = 3;
	fixture.Request.MirrorDepth = 3;
	const auto plan = [&] {
		SurfaceCapturePlan made;
		REQUIRE(PlanSurfaceCaptures(fixture.Request, made) == SurfaceCaptureStatus::Ok);
		CHECK(made.Postorder.size() == made.Entries.size());
		return made;
	};
	const auto deepest = [](const SurfaceCapturePlan &made) {
		uint32_t depth = 0;
		for (const SurfaceCaptureEntry &entry : made.Entries)
			depth = std::max(depth, entry.Depth);
		return depth;
	};
	const SurfaceCapturePlan full = plan();
	REQUIRE(deepest(full) == 3);
	const uint64_t whole = SurfaceCaptureSignature(fixture.Request);

	// Each level is half of the one that shows it, so its pixels fall by powers of
	// four, and the geometry is the same.
	fixture.Request.Scale = 0.5f;
	const SurfaceCapturePlan halved = plan();
	REQUIRE(halved.Entries.size() == full.Entries.size());
	for (size_t index = 0; index < full.Entries.size(); ++index) {
		const SurfaceCaptureEntry &before = full.Entries[index];
		const SurfaceCaptureEntry &after = halved.Entries[index];
		CHECK(after.Slot == before.Slot);
		CHECK(after.Matrices.ViewProjection == before.Matrices.ViewProjection);
		CHECK(after.Width <= std::max(1u, before.Width >> before.Depth));
	}
	CHECK(halved.Pixels < full.Pixels / 3);
	CHECK(SurfaceCaptureSignature(fixture.Request) != whole);
	// The same for mirrors whose own size is what limits them.
	{
		std::array<SurfaceView, 2> small = fixture.Mirrors;
		for (SurfaceView &mirror : small)
			mirror.Width = mirror.Height = 64;
		SurfaceCaptureRequest request = fixture.Request;
		request.Mirrors = small;
		SurfaceCapturePlan made;
		REQUIRE(PlanSurfaceCaptures(request, made) == SurfaceCaptureStatus::Ok);
		REQUIRE(deepest(made) == 3);
		for (const SurfaceCaptureEntry &entry : made.Entries)
			CHECK(entry.Width == 64u >> entry.Depth);
	}

	// A goal gives up the deepest level first, then resolution, and never refuses
	// what it can shrink. A plan that fits is the plan without a goal.
	fixture.Request.Scale = 1.0f;
	fixture.Request.PixelGoal = full.Pixels;
	CHECK(plan().Pixels == full.Pixels);
	uint32_t last = 3;
	uint64_t shown = 0;
	for (const SurfaceCaptureEntry &entry : full.Entries)
		if (entry.Depth == 1) shown += uint64_t(entry.Width) * entry.Height;
	// Down to a thirtieth of what the eye sees at once; an eighth a side is the least.
	for (uint64_t goal = full.Pixels - 1; goal > shown / 30; goal = goal * 2 / 3) {
		fixture.Request.PixelGoal = goal;
		const SurfaceCapturePlan fitted = plan();
		CHECK(fitted.Pixels <= goal);
		REQUIRE_FALSE(fitted.Entries.empty());
		CHECK(deepest(fitted) <= last);
		last = deepest(fitted);
		if (last > 1) CHECK(fitted.Entries.front().Width == full.Entries.front().Width);
	}
	CHECK(last == 1);
	// Past that, the largest mirrors that fit are kept and the rest are left out.
	{
		std::array<SurfaceView, 6> row;
		for (size_t index = 0; index < row.size(); ++index) {
			row[index] = fixture.Mirrors[0];
			row[index].Index = int16_t(index);
			const float size = 0.3f + 0.1f * float(index);
			row[index].PaneFirst = row[index].PaneFirst * size;
			row[index].PaneSecond = row[index].PaneSecond * size;
		}
		SurfaceCaptureRequest crowded = fixture.Request;
		crowded.Mirrors = row;
		crowded.PixelGoal = 0;
		crowded.Depth = crowded.MirrorDepth = 1;
		crowded.Scale = 0.125f;
		SurfaceCapturePlan all;
		REQUIRE(PlanSurfaceCaptures(crowded, all) == SurfaceCaptureStatus::Ok);
		REQUIRE(all.Entries.size() == row.size());
		crowded.Scale = 1.0f;
		crowded.PixelGoal = all.Pixels - 1;
		SurfaceCapturePlan fitted;
		REQUIRE(PlanSurfaceCaptures(crowded, fitted) == SurfaceCaptureStatus::Ok);
		CHECK(fitted.Entries.size() == 5);
		CHECK(fitted.Roots[0] == NO_SURFACE_CAPTURE);
		CHECK(fitted.Pixels <= crowded.PixelGoal);
	}
	// One no plan can meet is reported, as a hard budget is.
	fixture.Request.PixelGoal = 1;
	SurfaceCapturePlan none;
	CHECK(PlanSurfaceCaptures(fixture.Request, none) == SurfaceCaptureStatus::BudgetExceeded);
	CHECK(none.Entries.empty());
	fixture.Request.PixelGoal = 0;
	fixture.Request.Scale = 0.0f;
	CHECK(PlanSurfaceCaptures(fixture.Request, none) == SurfaceCaptureStatus::Invalid);
}
