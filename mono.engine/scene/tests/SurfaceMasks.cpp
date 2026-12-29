// Painted surface masks: what a brush leaves is what a sample reads, whatever
// the part's shape, size or place, and nothing a file or a peer sends can break
// what the rest of the code relies on.

#include "SurfaceMaskCodec.hpp"
#include "SurfaceMaskGrid.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <spdlog/logger.h>
#include <spdlog/sinks/ringbuffer_sink.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <numbers>
#include <random>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.scene.surface-masks")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::CFrame;
using engine::core::Color3;
using engine::core::Name;
using engine::core::Ray;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using namespace engine::scene;
using Catch::Approx;

namespace {
	const Vector3 UP{0.0f, 1.0f, 0.0f};
	const Name GRASS("surface_masks_test.Grass");
	const Name ROCK("surface_masks_test.Rock");

	// What the log said since this was made, while it lives.
	struct Heard {
		std::shared_ptr<spdlog::sinks::ringbuffer_sink_mt> Sink =
			std::make_shared<spdlog::sinks::ringbuffer_sink_mt>(64);
		Heard() {
			engine::core::Log::Logger().sinks().push_back(Sink);
		}
		~Heard() {
			std::erase(engine::core::Log::Logger().sinks(), Sink);
		}
		size_t Count(std::string_view words) const {
			size_t count = 0;
			for (const std::string &line : Sink->last_formatted())
				count += line.find(words) != std::string::npos ? 1 : 0;
			return count;
		}
	};

	Entity Block(Store &store, const Vector3 &size, const CFrame &frame = {}, Name mesh = {}) {
		RegisterSceneClasses();
		PartDesc desc;
		desc.Size = size;
		desc.Frame = frame;
		desc.Mesh = mesh;
		return MakePart(store, desc);
	}

	MaskBrush Brush(float radius, float strength = 1.0f, float hardness = 0.5f) {
		MaskBrush brush;
		brush.Mask = GRASS;
		brush.Radius = radius;
		brush.Strength = strength;
		brush.Hardness = hardness;
		return brush;
	}

	MaskEdit Press(Store &store, const MaskBrush &brush, const Vector3 &at, const Vector3 &normal = UP) {
		const MaskStamp stamp{at, normal};
		return PaintSurfaces(store, brush, {&stamp, 1});
	}

	// What the brush gives at a distance, as the header says it.
	float Expected(const MaskBrush &brush, float distance) {
		const float place = distance / brush.Radius;
		if (place >= 1.0f) return 0.0f;
		if (place <= brush.Hardness) return brush.Strength;
		const float into = (place - brush.Hardness) / (1.0f - brush.Hardness);
		return brush.Strength * (1.0f - into * into * (3.0f - 2.0f * into));
	}

	std::vector<std::byte> BytesOf(const SurfaceMasks &masks) {
		ByteWriter writer;
		detail::WriteSurfaceMasks(writer, masks, detail::MaskForm::File);
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}
	std::vector<std::byte> PaintOf(const Store &store, Entity part) {
		const SurfaceMasks *masks = store.Get<SurfaceMasks>(part);
		return masks != nullptr ? BytesOf(*masks) : std::vector<std::byte>{};
	}
	bool Decodes(std::span<const std::byte> bytes) {
		ByteReader reader(bytes);
		SurfaceMasks masks;
		return detail::ReadSurfaceMasks(reader, masks, detail::MaskForm::File);
	}

	// A mesh of a hill, `cells` squares a side over `side` metres, on a part of
	// exactly its own size.
	Entity Hill(Store &store, int cells, float side, const CFrame &frame, float (*height)(float, float)) {
		RegisterSceneClasses();
		EditableMesh mesh;
		const float step = side / static_cast<float>(cells);
		for (int z = 0; z <= cells; z++)
			for (int x = 0; x <= cells; x++) {
				const float px = static_cast<float>(x) * step - side * 0.5f;
				const float pz = static_cast<float>(z) * step - side * 0.5f;
				mesh.Positions.push_back({px, height(px, pz), pz});
			}
		for (int z = 0; z < cells; z++)
			for (int x = 0; x < cells; x++) {
				const auto at = static_cast<uint32_t>(z * (cells + 1) + x);
				const auto below = at + static_cast<uint32_t>(cells) + 1;
				for (const uint32_t index : {at, below, at + 1, at + 1, below, below + 1})
					mesh.Indices.push_back(index);
			}
		const Entity holder = store.CreateInstance(EditableMeshClass());
		Vector3 low = mesh.Positions.front(), high = low;
		for (const Vector3 &at : mesh.Positions) {
			low = {std::min(low.X, at.X), std::min(low.Y, at.Y), std::min(low.Z, at.Z)};
			high = {std::max(high.X, at.X), std::max(high.Y, at.Y), std::max(high.Z, at.Z)};
		}
		mesh.Revision = 1;
		store.Set(holder, mesh);
		return Block(store, high - low, frame, EditableMeshContentName(store, holder));
	}
	float Waves(float x, float z) {
		return std::sin(x * 0.35f) * 2.5f + std::cos(z * 0.5f) * 1.5f;
	}
}

TEST_CASE("a brush paints the side it faces and erasing takes it back", "[scene][surface-masks]") {
	Store store("surface_masks.paint");
	const Entity block = Block(store, {20.0f, 2.0f, 20.0f});
	const MaskBrush brush = Brush(4.0f);
	const MaskEdit edit = Press(store, brush, {0.0f, 1.0f, 0.0f});
	CHECK(edit.Surfaces == 1);
	CHECK(edit.Refused == 0);

	// Interpolated between cells half a metre apart, so near and not exact.
	for (float x = -6.0f; x <= 6.0f; x += 0.37f)
		CHECK(
			SampleSurfaceMask(store, block, GRASS, {x, 1.0f, 0.3f}, UP) ==
			Approx(Expected(brush, std::hypot(x, 0.3f))).margin(0.05)
		);
	// The underside and a side are other surfaces.
	CHECK(SampleSurfaceMask(store, block, GRASS, {0.0f, -1.0f, 0.0f}, -UP) == 0.0f);
	CHECK(SampleSurfaceMask(store, block, GRASS, {10.0f, 0.5f, 0.0f}, {1.0f, 0.0f, 0.0f}) == 0.0f);
	CHECK(SampleSurfaceMask(store, block, ROCK, {0.0f, 1.0f, 0.0f}, UP) == 0.0f);
	// Without a normal the nearest side is asked.
	CHECK(SampleSurfaceMask(store, block, GRASS, {0.0f, 1.4f, 0.0f}) == 1.0f);

	// The area is the falloff's integral.
	double area = 0.0;
	for (float r = 0.005f; r < 4.0f; r += 0.01f)
		area += 2.0 * std::numbers::pi * r * 0.01 * Expected(brush, r);
	const MaskMeasure measure = MeasureSurfaceMask(store, block, GRASS);
	CHECK(measure.Area == Approx(area).epsilon(0.02));
	REQUIRE(measure.Bounds);
	CHECK(measure.Bounds->Maximum.X == Approx(4.0f).margin(0.5));
	CHECK(measure.Bounds->Minimum.Y == Approx(1.0f).margin(1e-3));

	// The same press again changes nothing and moves no revision.
	const uint64_t revision = store.Get<SurfaceMasks>(block)->Layers[0].Revision;
	CHECK(Press(store, brush, {0.0f, 1.0f, 0.0f}).Surfaces == 0);
	CHECK(store.Get<SurfaceMasks>(block)->Layers[0].Revision == revision);

	MaskBrush eraser = Brush(1.0f, 1.0f, 1.0f);
	eraser.Mode = MaskBrushMode::Erase;
	CHECK(Press(store, eraser, {0.0f, 1.0f, 0.0f}).Surfaces == 1);
	CHECK(SampleSurfaceMask(store, block, GRASS, {0.0f, 1.0f, 0.0f}, UP) == 0.0f);
	CHECK(SampleSurfaceMask(store, block, GRASS, {1.9f, 1.0f, 0.0f}, UP) > 0.9f);
	eraser.Radius = 30.0f;
	CHECK(Press(store, eraser, {0.0f, 1.0f, 0.0f}).Surfaces == 1);
	// The last of the paint takes the row with it.
	CHECK(store.Get<SurfaceMasks>(block) == nullptr);
	CHECK_FALSE(ClearSurface(store, block));
}

TEST_CASE("the order and the spacing of stamps change no byte", "[scene][surface-masks]") {
	Store store("surface_masks.order");
	const Entity one = Block(store, {30.0f, 1.0f, 30.0f});
	const Entity other = Block(store, {30.0f, 1.0f, 30.0f}, CFrame(Vector3{0.0f, 50.0f, 0.0f}));
	std::mt19937 random(7);
	std::uniform_real_distribution<float> place(-14.0f, 14.0f);
	std::vector<MaskStamp> stamps;
	for (int stamp = 0; stamp < 200; stamp++)
		stamps.push_back({{place(random), 0.5f, place(random)}, UP});
	const MaskBrush brush = Brush(1.7f, 0.8f, 0.2f);
	CHECK(PaintSurfaces(store, brush, stamps, {&one, 1}).Surfaces == 1);

	std::ranges::shuffle(stamps, random);
	for (MaskStamp &stamp : stamps) {
		stamp.Position.Y += 50.0f;
		(void)PaintSurfaces(store, brush, {&stamp, 1}, {&other, 1});
	}
	REQUIRE_FALSE(PaintOf(store, one).empty());
	CHECK(PaintOf(store, one) == PaintOf(store, other));
}

TEST_CASE("the two sides of a thin wall are painted apart", "[scene][surface-masks]") {
	Store store("surface_masks.wall");
	const Entity wall = Block(store, {10.0f, 6.0f, 0.05f});
	const Vector3 front{0.0f, 0.0f, 1.0f};
	CHECK(Press(store, Brush(2.0f), {0.0f, 0.0f, 0.025f}, front).Surfaces == 1);
	CHECK(SampleSurfaceMask(store, wall, GRASS, {0.2f, 0.2f, 0.025f}, front) == 1.0f);
	CHECK(SampleSurfaceMask(store, wall, GRASS, {0.2f, 0.2f, -0.025f}, -front) == 0.0f);

	MaskBrush both = Brush(2.0f);
	both.AllSides = true;
	CHECK(Press(store, both, {0.0f, 0.0f, 0.025f}, front).Surfaces == 1);
	CHECK(SampleSurfaceMask(store, wall, GRASS, {0.2f, 0.2f, -0.025f}, -front) == 1.0f);
}

TEST_CASE("paint follows a turned part, stretches with it and is laid anew", "[scene][surface-masks]") {
	Store store("surface_masks.follow");
	const Entity block = Block(store, {12.0f, 2.0f, 12.0f});
	CHECK(Press(store, Brush(2.0f, 1.0f, 1.0f), {3.0f, 1.0f, 0.0f}).Surfaces == 1);

	const CFrame frame = CFrame(Vector3{100.0f, 40.0f, -7.0f}) * CFrame::Angles(0.4f, 1.1f, -0.7f);
	store.Set(block, Transform{frame});
	const auto ask = [&](const Vector3 &local) {
		return SampleSurfaceMask(
			store, block, GRASS, frame.PointToWorldSpace(local), frame.VectorToWorldSpace(UP)
		);
	};
	CHECK(ask({3.0f, 1.0f, 0.0f}) == 1.0f);
	CHECK(ask({-3.0f, 1.0f, 0.0f}) == 0.0f);

	store.Set(block, Bounds{{12.0f, 1.0f, 6.0f}});
	CHECK(ask({6.0f, 1.0f, 0.0f}) == 1.0f);
	CHECK(ask({9.0f, 1.0f, 0.0f}) > 0.9f);
	CHECK(ask({0.5f, 1.0f, 0.0f}) == 0.0f);
	const float stretched = MeasureSurfaceMask(store, block, GRASS).Area;
	CHECK(stretched == Approx(2.0 * std::numbers::pi * 4.0).epsilon(0.08));

	// Painting elsewhere, even with another mask, lays every layer's cells anew at
	// the new size. What was there stays where it is, and readers are told.
	const auto revision = [&](const Name &mask) {
		return store.Get<SurfaceMasks>(block)->Find(mask)->Revision;
	};
	uint64_t seen = revision(GRASS);
	const MaskStamp far{frame.PointToWorldSpace({-9.0f, 1.0f, 0.0f}), frame.VectorToWorldSpace(UP)};
	MaskBrush rock = Brush(1.0f);
	rock.Mask = ROCK;
	CHECK(PaintSurfaces(store, rock, {&far, 1}).Surfaces == 1);
	CHECK(revision(GRASS) > seen);
	CHECK(revision(ROCK) > seen);
	CHECK(PaintSurfaces(store, Brush(1.0f), {&far, 1}).Surfaces == 1);
	seen = revision(GRASS);
	CHECK(store.Get<SurfaceMasks>(block)->PaintedSize == Vector3{24.0f, 2.0f, 12.0f});
	CHECK(ask({6.0f, 1.0f, 0.0f}) == Approx(1.0f).margin(0.01));
	CHECK(ask({0.5f, 1.0f, 0.0f}) == 0.0f);
	CHECK(ask({-9.0f, 1.0f, 0.0f}) == Approx(1.0f).margin(0.01));

	CHECK(SetMaskCellSize(store, block, 0.25f));
	CHECK(store.Get<SurfaceMasks>(block)->CellSize == 0.25f);
	CHECK(revision(GRASS) > seen);
	CHECK(ask({6.0f, 1.0f, 0.0f}) == Approx(1.0f).margin(0.01));
	CHECK_FALSE(SetMaskCellSize(store, block, 0.0f));
	CHECK_FALSE(SetMaskCellSize(store, block, NAN));
}

TEST_CASE("paint on a hill reads back at every place a ray can find", "[scene][surface-masks]") {
	Store store("surface_masks.hill");
	const int cells = GENERATE(6, 40, 160);
	CAPTURE(cells);
	const Entity hill = Hill(store, cells, 40.0f, CFrame(Vector3{5.0f, 3.0f, -2.0f}), Waves);
	const auto top = RaycastSurface(store, Ray{{5.0f, 50.0f, -2.0f}, -UP}, 100.0f);
	REQUIRE(top);
	CHECK(top->Surface == hill);
	const MaskBrush brush = Brush(9.0f, 1.0f, 0.6f);
	const MaskStamp stamp{top->Position, top->Normal};
	CHECK(PaintSurfaces(store, brush, {&stamp, 1}).Surfaces == 1);

	std::mt19937 random(11);
	std::uniform_real_distribution<float> place(-11.0f, 11.0f);
	float worst = 0.0f;
	// A ray walks every triangle of a mesh no physics has baked, and the finest
	// hill has 51,200.
	for (int sample = 0; sample < (cells > 100 ? 200 : 2000); sample++) {
		const Vector3 above{5.0f + place(random), 50.0f, -2.0f + place(random)};
		const auto hit = RaycastSurface(store, Ray{above, -UP}, 100.0f, hill);
		REQUIRE(hit);
		const float expected = Expected(brush, (hit->Position - top->Position).Magnitude());
		const float read = SampleSurfaceMask(store, hill, GRASS, hit->Position, hit->Normal);
		worst = std::max(worst, std::abs(read - expected));
	}
	CHECK(worst < 0.08f);
}

TEST_CASE("many places are read as one is, and measure the mesh once", "[scene][surface-masks]") {
	Store store("surface_masks.many");
	const Entity hill = Hill(store, 60, 40.0f, CFrame(Vector3{5.0f, 3.0f, -2.0f}), Waves);
	(void)Press(store, Brush(9.0f, 0.8f), {7.0f, 3.0f + Waves(2.0f, 0.0f), -2.0f});
	std::vector<Vector3> places;
	for (float z = -19.0f; z <= 19.0f; z += 1.9f)
		for (float x = -19.0f; x <= 19.0f; x += 1.9f)
			places.push_back({5.0f + x, 3.0f + Waves(x, z), z - 2.0f});

	using Clock = std::chrono::steady_clock;
	const auto since = [](Clock::time_point start) {
		return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
	};
	const Clock::time_point one = Clock::now();
	std::vector<float> each;
	for (const Vector3 &place : places)
		each.push_back(SampleSurfaceMask(store, hill, GRASS, place, UP));
	const double apart = since(one);
	const Clock::time_point all = Clock::now();
	const std::vector<float> together = SampleSurfaceMask(store, hill, GRASS, places, UP);
	const double atOnce = since(all);
	CHECK(together == each);
	CHECK(std::ranges::count_if(each, [](float weight) { return weight > 0.0f; }) > 20);
	// Measured for each place it would be about as slow, whatever the machine.
	INFO(apart << " ms apart, " << atOnce << " ms at once");
	CHECK(atOnce * 4.0 < apart);

	// Without a normal each is asked at the nearest place of the surface.
	places.resize(12);
	each.clear();
	for (const Vector3 &place : places)
		each.push_back(SampleSurfaceMask(store, hill, GRASS, place));
	CHECK(SampleSurfaceMask(store, hill, GRASS, places) == each);
	CHECK(SampleSurfaceMask(store, hill, ROCK, places, UP) == std::vector<float>(places.size(), 0.0f));
}

TEST_CASE("a ray through a shared edge or corner meets the surface", "[scene][surface-masks]") {
	Store store("surface_masks.edges");
	const Entity hill = Hill(store, 12, 12.0f, CFrame(Vector3{5.0f, 3.0f, -2.0f}), Waves);
	const Entity floor = Block(store, {40.0f, 1.0f, 40.0f}, CFrame(Vector3{100.0f, -0.5f, 0.0f}));
	// Eyes at odd angles, and one straight above each part.
	for (const Vector3 &eye : {Vector3{0.0f, 30.0f, 0.0f}, {3.7f, 41.3f, -9.1f}, {-13.0f, 25.0f, 6.0f}}) {
		CAPTURE(eye.X, eye.Y, eye.Z);
		size_t missed = 0;
		// The floor's two triangles share one of its diagonals.
		for (int step = -190; step <= 190; step++)
			for (const float across : {1.0f, -1.0f}) {
				const float along = static_cast<float>(step) * 0.1f;
				const Vector3 at{100.0f + along, 0.0f, along * across};
				const Vector3 from = eye + Vector3{100.0f, 0.0f, 0.0f};
				const auto hit = RaycastSurface(store, Ray{from, (at - from).Unit()}, 200.0f, floor);
				if (!hit || (hit->Position - at).Magnitude() > 0.01f) missed++;
			}
		CHECK(missed == 0);
	}
	// Corners and the middles of edges of the hill's metre grid.
	size_t missed = 0;
	for (int x = -11; x <= 11; x++)
		for (int z = -11; z <= 11; z++) {
			const Vector3 over{
				5.0f + static_cast<float>(x) * 0.5f, 60.0f, static_cast<float>(z) * 0.5f - 2.0f
			};
			missed += RaycastSurface(store, Ray{over, -UP}, 200.0f, hill) ? 0 : 1;
		}
	CHECK(missed == 0);
}

TEST_CASE("an overlay gets the cells of the box it asked for", "[scene][surface-masks]") {
	Store store("surface_masks.cells");
	const Entity floor = Block(store, {80.0f, 1.0f, 80.0f}, CFrame(Vector3{10.0f, 0.0f, 0.0f}));
	REQUIRE(FillSurface(store, floor, GRASS, 1.0f, UP).Surfaces == 1);
	std::vector<MaskCell> cells;
	const engine::core::AABB box{{8.0f, -5.0f, -2.0f}, {12.0f, 5.0f, 2.0f}};
	CollectMaskCells(store, floor, GRASS, box, 1u << 20, cells);
	// Four metres by four in cells of half a metre, each on one of the two
	// triangles.
	CHECK(cells.size() == 64);
	for (const MaskCell &cell : cells)
		CHECK(box.Contains((cell.Corners[0] + cell.Corners[2]) * 0.5f));
	CollectMaskCells(store, floor, GRASS, {{8.0f, 2.0f, -2.0f}, {12.0f, 5.0f, 2.0f}}, 1u << 20, cells);
	CHECK(cells.empty());
}

TEST_CASE("kept cells are the ones collected anew after every edit", "[scene][surface-masks]") {
	Store store("surface_masks.kept");
	const Entity floor = Block(store, {30.0f, 1.0f, 30.0f}, CFrame(Vector3{0.0f, -0.5f, 0.0f}));
	const Entity hill = Hill(store, 40, 20.0f, CFrame(Vector3{40.0f, 3.0f, 0.0f}), Waves);
	// More than a part keeps, so it is asked for each box.
	const Entity wide = Block(store, {140.0f, 1.0f, 140.0f}, CFrame(Vector3{200.0f, -0.5f, 0.0f}));
	for (const Entity part : {floor, hill, wide})
		REQUIRE(FillSurface(store, part, GRASS, 0.8f, UP).Surfaces == 1);
	REQUIRE(FillSurface(store, floor, ROCK).Surfaces == 1);

	MaskCellCache cache;
	const std::array masks{GRASS, ROCK};
	const auto before = [](const MaskCell &one, const MaskCell &other) {
		const auto key = [](const MaskCell &cell) {
			return std::array{cell.Middle.X, cell.Middle.Y, cell.Middle.Z, cell.Normal.X, cell.Normal.Y};
		};
		return key(one) < key(other);
	};
	const auto matches = [&](bool changed) {
		CHECK(cache.Refresh(store, masks) == changed);
		CHECK_FALSE(cache.Refresh(store, masks));
		size_t seen = 0;
		for (const engine::core::AABB &box :
			 {engine::core::AABB{{-500.0f, -50.0f, -500.0f}, {190.0f, 50.0f, 500.0f}},
			  engine::core::AABB{{3.0f, -9.0f, -4.0f}, {47.0f, 9.0f, 6.0f}},
			  engine::core::AABB{{180.0f, -9.0f, -9.0f}, {195.0f, 9.0f, 6.0f}}}) {
			std::vector<MaskCellCache::Run> runs;
			const size_t count = cache.Collect(store, box, 1u << 20, runs);
			std::vector<MaskCell> kept, fresh, cells;
			for (const Name &mask : masks) {
				for (const MaskCellCache::Run &run : runs)
					if (run.Mask == mask) kept.insert(kept.end(), run.Cells.begin(), run.Cells.end());
				for (const Entity surface : PaintedSurfaces(store, mask)) {
					CollectMaskCells(store, surface, mask, box, 1u << 20, cells);
					fresh.insert(fresh.end(), cells.begin(), cells.end());
				}
			}
			CHECK(count == kept.size());
			REQUIRE(kept.size() == fresh.size());
			std::ranges::stable_sort(kept, before);
			std::ranges::stable_sort(fresh, before);
			CHECK(std::ranges::equal(kept, fresh, [](const MaskCell &one, const MaskCell &other) {
				return one.Corners == other.Corners && one.Middle == other.Middle &&
					   one.Normal == other.Normal && one.Weight == other.Weight;
			}));
			seen += count;
			// The cap gives as many as were asked for.
			if (count > 100) CHECK(cache.Collect(store, box, 100, runs) == 100);
		}
		return seen;
	};

	CHECK(matches(true) > 40'000);
	const MaskStamp stamp{{4.0f, 0.0f, 1.0f}, UP};
	MaskBrush brush = Brush(3.0f);
	brush.Mode = MaskBrushMode::Erase;
	REQUIRE(PaintSurfaces(store, brush, {&stamp, 1}).Surfaces == 1);
	matches(true);
	store.Set(floor, Transform{CFrame(Vector3{2.0f, 0.5f, -1.0f}) * CFrame::Angles(0.2f, 0.4f, 0.0f)});
	matches(true);
	store.Set(floor, Bounds{{12.0f, 0.5f, 17.0f}});
	matches(true);
	// The hill's own mesh, reshaped where it is.
	uint64_t mesh = 0;
	REQUIRE(EditableMeshInstanceOf(store.Get<Visual>(hill)->Mesh, mesh));
	EditableMesh shape = *store.Get<EditableMesh>(Entity{mesh});
	for (Vector3 &position : shape.Positions.Edit())
		position.Y *= 0.9f;
	shape.Revision++;
	store.Set(Entity{mesh}, shape);
	matches(true);
	// Something without paint changes nothing.
	(void)Block(store, {1.0f, 1.0f, 1.0f});
	matches(false);
	store.Destroy(hill);
	matches(true);
	REQUIRE(ForgetSurfaceMask(store, GRASS) == 2);
	matches(true);

	// Another world is not the one before it.
	Store other("surface_masks.kept.other");
	CHECK(cache.Refresh(other, masks));
	std::vector<MaskCellCache::Run> runs;
	CHECK(cache.Collect(other, {{-900.0f, -900.0f, -900.0f}, {900.0f, 900.0f, 900.0f}}, 100, runs) == 0);
}

TEST_CASE("filling, clearing and forgetting masks", "[scene][surface-masks]") {
	Store store("surface_masks.fill");
	const Entity block = Block(store, {8.0f, 2.0f, 6.0f});
	CHECK(FillSurface(store, block, GRASS, 1.0f, UP).Surfaces == 1);
	CHECK(MeasureSurfaceMask(store, block, GRASS).Area == Approx(48.0f).epsilon(1e-3));
	CHECK(FillSurface(store, block, ROCK, 0.5f).Surfaces == 1);
	CHECK(MeasureSurfaceMask(store, block, ROCK).Area == Approx(152.0f * 0.5f).epsilon(0.01));
	CHECK(PaintedSurfaces(store, GRASS) == std::vector<Entity>{block});
	CHECK(NamedSurfaceMasks(store) == std::vector<Name>{GRASS, ROCK});

	const Color3 named = SurfaceMaskColour(store, GRASS);
	CHECK(SetSurfaceMaskColour(store, GRASS, {1.0f, 0.0f, 0.0f}));
	CHECK(SurfaceMaskColour(store, GRASS) == Color3{1.0f, 0.0f, 0.0f});
	CHECK(ClearSurface(store, block, GRASS));
	CHECK(PaintedSurfaces(store, GRASS).empty());
	CHECK(ForgetSurfaceMask(store, ROCK) == 1);
	CHECK(ForgetSurfaceMask(store, GRASS) == 0);
	CHECK(NamedSurfaceMasks(store).empty());
	CHECK(SurfaceMaskColour(store, GRASS) == named);

	// Refused whole: a part far past what one instance holds.
	const Entity vast = Block(store, {60000.0f, 1.0f, 60000.0f}, CFrame(Vector3{0.0f, -50.0f, 0.0f}));
	CHECK(FillSurface(store, vast, GRASS).Refused == 1);
	CHECK(store.Get<SurfaceMasks>(vast) == nullptr);
	const Entity ghost = store.Create();
	CHECK_FALSE(CanWearMasks(store, ghost));
	CHECK(FillSurface(store, ghost, GRASS).Surfaces == 0);
	CHECK(Press(store, Brush(NAN), {0.0f, 1.0f, 0.0f}).Surfaces == 0);
	CHECK(Press(store, Brush(1.0f), {NAN, 1.0f, 0.0f}).Surfaces == 0);
	CHECK_FALSE(RegisterSurfaceMask(store, Name(std::string(200, 'x'))));
}

TEST_CASE("the bytes of paint round trip and hostile ones are refused", "[scene][surface-masks]") {
	Store store("surface_masks.codec");
	const Entity block = Block(store, {30.0f, 2.0f, 30.0f});
	(void)Press(store, Brush(6.0f), {2.0f, 1.0f, 3.0f});
	(void)FillSurface(store, block, ROCK, 0.25f);
	const std::vector<std::byte> good = PaintOf(store, block);
	{
		ByteReader reader(good);
		SurfaceMasks back;
		REQUIRE(detail::ReadSurfaceMasks(reader, back, detail::MaskForm::File));
		CHECK(reader.Remaining() == 0);
		CHECK(BytesOf(back) == good);
	}
	// Cut anywhere, it is refused.
	for (size_t length = 0; length < good.size(); length++)
		CHECK_FALSE(Decodes(std::span(good).first(length)));

	// Whatever a flipped byte still decodes to is paint a writer makes. The fuzz
	// target goes on where this stops.
	std::mt19937 random(3);
	size_t accepted = 0;
	for (int round = 0; round < 3000; round++) {
		std::vector<std::byte> bad = good;
		for (uint32_t flips = random() % 3 + 1; flips > 0; flips--)
			bad[random() % bad.size()] = static_cast<std::byte>(random());
		ByteReader reader(bad);
		SurfaceMasks masks;
		if (!detail::ReadSurfaceMasks(reader, masks, detail::MaskForm::File)) {
			CHECK(masks.Layers.empty());
			continue;
		}
		accepted++;
		const std::vector<std::byte> again = BytesOf(masks);
		REQUIRE(std::ranges::equal(again, std::span(bad).first(bad.size() - reader.Remaining())));
	}
	CHECK(accepted > 0);

	SurfaceMasks masks;
	masks.Layers.push_back({GRASS, 0, {*detail::TileKey(2, 0, 0, 0)}, {MaskTile{}}});
	masks.Layers[0].Tiles[0].Weights[5] = 9;
	CHECK(Decodes(BytesOf(masks)));
	const auto refused = [&](auto &&spoil) {
		SurfaceMasks spoilt = masks;
		spoil(spoilt);
		return !Decodes(BytesOf(spoilt));
	};
	CHECK(refused([](SurfaceMasks &at) { at.CellSize = 0.0f; }));
	CHECK(refused([](SurfaceMasks &at) { at.CellSize = NAN; }));
	CHECK(refused([](SurfaceMasks &at) { at.PaintedSize.Y = INFINITY; }));
	CHECK(refused([](SurfaceMasks &at) { at.Layers.push_back(at.Layers[0]); }));
	CHECK(refused([](SurfaceMasks &at) { at.Layers[0].Keys[0] = ~uint64_t{0}; }));
	CHECK(refused([](SurfaceMasks &at) {
		at.Layers[0].Keys.push_back(at.Layers[0].Keys[0]);
		at.Layers[0].Tiles.push_back(at.Layers[0].Tiles[0]);
	}));
	CHECK(refused([](SurfaceMasks &at) { at.Layers[0].Tiles[0] = {}; }));
	CHECK(refused([](SurfaceMasks &at) { at.Layers[0] = {GRASS, 0, {}, {}}; }));
}

TEST_CASE("paint that lies about its part's size costs what its tiles do", "[scene][surface-masks]") {
	// Every size here is one a file or a peer may send. The bounds in time are far
	// over what the work takes and far under what a walk of the whole grid would.
	using Clock = std::chrono::steady_clock;
	const auto began = Clock::now();
	const auto painted = [](Store &store, const Vector3 &claimed) {
		const Entity block = Block(store, {4.0f, 1.0f, 4.0f});
		REQUIRE(FillSurface(store, block, GRASS, 1.0f, UP).Surfaces == 1);
		SurfaceMasks masks = *store.Get<SurfaceMasks>(block);
		masks.PaintedSize = claimed;
		ByteReader reader(BytesOf(masks));
		REQUIRE(detail::ReadSurfaceMasks(reader, masks, detail::MaskForm::File));
		store.Set(block, masks);
		return block;
	};

	// Shown and measured. What was a cell of the part is now one as many times
	// smaller as the part says it was larger, and each painted one is found.
	Store vast("surface_masks.vast");
	const Entity block = painted(vast, {1000.0f, 1.0f, 1000.0f});
	const SurfaceMasks &held = *vast.Get<SurfaceMasks>(block);
	size_t weights = 0;
	for (const MaskTile &tile : held.Find(GRASS)->Tiles)
		weights += static_cast<size_t>(std::ranges::count(tile.Weights, 255));
	REQUIRE(weights >= 64);
	const float side = held.CellSize * 4.0f / 1000.0f;
	CHECK(
		MeasureSurfaceMask(vast, block, GRASS).Area ==
		Approx(static_cast<float>(weights) * side * side).epsilon(1e-3)
	);
	std::vector<MaskCell> cells;
	const engine::core::AABB around{{-8.0f, -8.0f, -8.0f}, {8.0f, 8.0f, 8.0f}};
	CollectMaskCells(vast, block, GRASS, around, 100000, cells);
	CHECK(cells.size() == weights);
	Store most("surface_masks.most");
	const Entity widest = painted(most, {1e6f, 1e6f, 1e6f});
	(void)MeasureSurfaceMask(most, widest, GRASS);
	CollectMaskCells(most, widest, GRASS, around, 100000, cells);

	// Laid anew from no size, from the largest, and onto sides of the least.
	for (const Vector3 &claimed :
		 {Vector3{0.0f, 1.0f, 4.0f},
		  Vector3{0.0f, 0.0f, 0.0f},
		  Vector3{1e6f, 1e6f, 1e6f},
		  Vector3{4.0f, 1e6f, 4.0f}}) {
		CAPTURE(claimed.X, claimed.Y, claimed.Z);
		Store store("surface_masks.anew");
		const Entity part = painted(store, claimed);
		(void)SetMaskCellSize(store, part, 1.0f);
		(void)Press(store, Brush(1.0f), {0.0f, 0.5f, 0.0f});
		(void)FillSurface(store, part, GRASS, 1.0f, UP);
		(void)MeasureSurfaceMask(store, part, GRASS);
	}
	// Paint in every slice there is, on a part now as flat as one can be.
	Store deep("surface_masks.deep");
	const Entity sheet = Block(deep, {4.0f, 0.0f, 4.0f});
	SurfaceMasks layers;
	layers.PaintedSize = {4.0f, 1e6f, 4.0f};
	SurfaceMaskLayer &layer = layers.Layers.emplace_back();
	layer.Mask = GRASS;
	MaskTile full;
	full.Weights.fill(200);
	for (int64_t slice = -500000; slice < 500000; slice += 100) {
		layer.Keys.push_back(*detail::TileKey(2, slice, 0, 0));
		layer.Tiles.push_back(full);
	}
	deep.Set(sheet, layers);
	(void)SetMaskCellSize(deep, sheet, 0.5f);

	// Nowhere is near nothing.
	Store store("surface_masks.nowhere");
	const Entity part = Block(store, {4.0f, 1.0f, 4.0f});
	(void)FillSurface(store, part, GRASS, 1.0f, UP);
	for (const float none : {NAN, INFINITY, -INFINITY}) {
		CHECK_FALSE(ClosestSurface(store, part, {none, 0.0f, 0.0f}));
		CHECK(SampleSurfaceMask(store, part, GRASS, {none, 0.0f, 0.0f}) == 0.0f);
	}
	CHECK(SampleSurfaceMask(store, part, GRASS, {0.0f, 0.5f, 0.0f}) == 1.0f);
	CHECK(Clock::now() - began < std::chrono::seconds(20));
}

TEST_CASE("paint that cannot be laid anew stays, and the log names its part", "[scene][surface-masks]") {
	Store store("surface_masks.kept");
	const Entity block = Block(store, {4.0f, 1.0f, 4.0f});
	store.SetInstanceName(block, "Lawn");
	REQUIRE(FillSurface(store, block, GRASS, 1.0f, UP).Surfaces == 1);
	const Heard heard;
	REQUIRE(SetMaskCellSize(store, block, 1.0f));
	CHECK(heard.Count("stays as it was") == 0);

	// Painted at the least size there is, so each cell would now cover thousands.
	SurfaceMasks masks = *store.Get<SurfaceMasks>(block);
	masks.PaintedSize = {};
	store.Set(block, masks);
	CHECK_FALSE(SetMaskCellSize(store, block, 0.25f));
	CHECK(heard.Count("Lawn' stays as it was: it cannot be laid out for the new cell size") == 1);
	CHECK(FillSurface(store, block, GRASS, 1.0f, UP).Refused == 1);
	CHECK(heard.Count("Lawn' stays as it was: it cannot be laid out for the part's new size") == 1);
	CHECK(heard.Count("stays as it was") == 2);
	CHECK(BytesOf(*store.Get<SurfaceMasks>(block)) == BytesOf(masks));
}

TEST_CASE("a side of no thickness is painted, resized and measured", "[scene][surface-masks]") {
	Store store("surface_masks.flat");
	const Entity sheet = Block(store, {4.0f, 0.0f, 4.0f});
	REQUIRE(FillSurface(store, sheet, GRASS, 1.0f, UP).Surfaces == 1);
	CHECK(MeasureSurfaceMask(store, sheet, GRASS).Area == Approx(16.0f));
	// As a file written before sides were held has it.
	SurfaceMasks masks = *store.Get<SurfaceMasks>(sheet);
	masks.PaintedSize.Y = 0.0f;
	store.Set(sheet, masks);
	CHECK(MeasureSurfaceMask(store, sheet, GRASS).Area == Approx(16.0f));
	CHECK(SampleSurfaceMask(store, sheet, GRASS, {1.0f, 0.0f, 1.0f}, UP) == 1.0f);
	REQUIRE(SetMaskCellSize(store, sheet, 0.5f));
	CHECK(MeasureSurfaceMask(store, sheet, GRASS).Area == Approx(16.0f));
}

TEST_CASE("a peer cannot bring the count of paint revisions to its end", "[scene][surface-masks][hostile]") {
	const auto read = [](uint64_t next) {
		SurfaceMaskTable sent;
		sent.Rows.push_back({GRASS, {0.0f, 1.0f, 0.0f}});
		sent.NextRevision = next;
		ByteWriter writer;
		detail::WriteSurfaceMaskRows(writer, sent);
		ByteReader reader(writer.Bytes());
		SurfaceMaskTable back;
		const bool taken = detail::ReadSurfaceMaskRows(reader, back);
		CHECK(taken == !back.Rows.empty());
		CHECK(back.NextRevision == (taken ? next : 1));
		return taken;
	};
	CHECK(read(1));
	CHECK(read(uint64_t{1} << 62));
	// Two changes on, this one gives out 0 and 1 again.
	CHECK_FALSE(read(~uint64_t{0}));
	CHECK_FALSE(read(0));
}

TEST_CASE("changes name the mask and the instance once each", "[scene][surface-masks]") {
	Store store("surface_masks.changes");
	InstallServices(store);
	const Entity workspace = WorkspaceOf(store);
	const Entity block = Block(store, {10.0f, 2.0f, 10.0f});
	store.SetParent(block, workspace);
	(void)Press(store, Brush(2.0f), {0.0f, 1.0f, 0.0f});
	MaskCursor all;
	CHECK(TakeMaskChanges(store, all).size() == 1);
	MaskCursor cursor = FirstMaskChange(store);
	CHECK(TakeMaskChanges(store, cursor).empty());

	(void)FillSurface(store, block, ROCK);
	(void)FillSurface(store, block, ROCK, 1.0f);
	auto changes = TakeMaskChanges(store, cursor);
	REQUIRE(changes.size() == 1);
	CHECK(changes[0].Mask == ROCK);
	CHECK(changes[0].Surface == block);

	CHECK(ClearSurface(store, block, GRASS));
	changes = TakeMaskChanges(store, cursor);
	REQUIRE(changes.size() == 1);
	CHECK(changes[0].Mask == GRASS);
	CHECK(changes[0].Surface == block);

	store.SetParent(block, NULL_ENTITY);
	changes = TakeMaskChanges(store, cursor);
	REQUIRE(changes.size() == 1);
	CHECK(changes[0].Mask == ROCK);
	CHECK(changes[0].Surface == NULL_ENTITY);
	CHECK(PaintedSurfaces(store, ROCK).empty());
	store.SetParent(block, workspace);
	CHECK(TakeMaskChanges(store, cursor).size() == 1);
	store.Destroy(block);
	changes = TakeMaskChanges(store, cursor);
	REQUIRE(changes.size() == 1);
	CHECK(changes[0].Surface == NULL_ENTITY);
	CHECK(TakeMaskChanges(store, cursor).empty());
}

// Replication compares the revision in place of the bytes, so a change it missed would never
// reach a client.
TEST_CASE(
	"the content revision of paint moves with its bytes and stays with them", "[scene][surface-masks]"
) {
	Store store("surface_masks.revision");
	const Entity block = Block(store, {10.0f, 2.0f, 10.0f});
	const auto &descriptor = engine::ecs::Components::Describe(engine::ecs::Components::Of<SurfaceMasks>());
	REQUIRE(descriptor.ContentRevision != nullptr);
	const auto state = [&] {
		const SurfaceMasks *masks = store.Get<SurfaceMasks>(block);
		REQUIRE(masks != nullptr);
		return std::pair{descriptor.ContentRevision(masks), PaintOf(store, block)};
	};
	std::vector<std::pair<uint64_t, std::vector<std::byte>>> seen;
	const auto changed = [&] {
		const auto now = state();
		for (const auto &[revision, bytes] : seen) {
			CHECK(now.first != revision);
			CHECK(now.second != bytes);
		}
		seen.push_back(now);
	};
	(void)Press(store, Brush(2.0f), {0.0f, 1.0f, 0.0f});
	changed();
	(void)Press(store, Brush(2.0f), {3.0f, 1.0f, 0.0f});
	changed();
	(void)FillSurface(store, block, ROCK);
	changed();
	CHECK(ClearSurface(store, block, GRASS));
	changed();
	REQUIRE(SetMaskCellSize(store, block, 1.0f));
	changed();
	// Somebody who holds a pointer and writes nothing.
	(void)store.GetMutable<SurfaceMasks>(block);
	(void)Press(store, Brush(2.0f, 0.0f), {0.0f, 1.0f, 0.0f});
	CHECK(state() == seen.back());
}

TEST_CASE("terrain chunks are painted on the terrain and outlive a rebuild", "[scene][surface-masks]") {
	RegisterSceneClasses();
	Store store("surface_masks.terrain");
	Terrain &recipe = TerrainOf(store);
	recipe.Seed = 7;
	recipe.Generator = Name("Hills");
	recipe.ChunkExtent = 64.0f;
	recipe.ChunkResolution = 16;
	recipe.VerticalExtent = 20.0f;
	recipe.ViewDistance = 80.0f;
	recipe.Enabled = true;
	const Entity eye = store.Create();
	store.Set(eye, Transform{});
	store.SetResource(ActiveCamera{eye});
	REQUIRE(StreamTerrain(store, 1000) > 0);

	// On the corner of four chunks.
	const auto top = RaycastSurface(store, Ray{{0.01f, 200.0f, 0.01f}, -UP}, 400.0f);
	REQUIRE(top);
	const Entity terrain = MaskHolderOf(store, top->Surface);
	CHECK(terrain != top->Surface);
	const MaskStamp stamp{top->Position, top->Normal};
	CHECK(PaintSurfaces(store, Brush(6.0f, 1.0f, 0.9f), {&stamp, 1}).Surfaces == 1);
	CHECK(store.Get<SurfaceMasks>(top->Surface) == nullptr);
	REQUIRE(store.Get<SurfaceMasks>(terrain) != nullptr);
	CHECK(PaintedSurfaces(store, GRASS) == std::vector<Entity>{terrain});
	const auto read = [&](float x, float z) {
		const auto hit = RaycastSurface(store, Ray{{x, 200.0f, z}, -UP}, 400.0f);
		return hit ? SampleSurfaceMask(store, hit->Surface, GRASS, hit->Position, hit->Normal) : -1.0f;
	};
	const auto check = [&] {
		for (const float x : {-2.0f, 2.0f})
			for (const float z : {-2.0f, 2.0f})
				CHECK(read(x, z) == Approx(1.0f).margin(0.01));
		CHECK(read(12.0f, 0.5f) == 0.0f);
	};
	check();
	const std::vector<std::byte> paint = PaintOf(store, terrain);
	TerrainOf(store).Enabled = false;
	(void)StreamTerrain(store, 1000);
	TerrainOf(store).Enabled = true;
	(void)StreamTerrain(store, 1000);
	CHECK(PaintOf(store, terrain) == paint);
	check();
}

TEST_CASE("the boxes of changed tiles hold every place whose weight changed", "[scene][surface-masks]") {
	Store store("surface_masks.tiles");
	const CFrame frame = CFrame(Vector3{60.0f, 8.0f, -20.0f}) * CFrame::Angles(0.5f, 0.8f, -0.3f);
	const Entity hill = Hill(store, 40, 40.0f, CFrame(), Waves);
	(void)Press(store, Brush(5.0f), {8.0f, Waves(8.0f, 0.0f), 0.0f});
	const SurfaceMasks *held = store.Get<SurfaceMasks>(hill);
	REQUIRE(held != nullptr);
	const SurfaceMasks first = *held;

	// Four places on every triangle, in the hill's own space. They come from the
	// mesh and once, because a ray walks all of it and painting moves none.
	struct Spot {
		Vector3 Place, Normal;
	};
	std::vector<Spot> spots;
	{
		Entity made;
		store.Each<const EditableMesh>([&](Entity holder, const EditableMesh &) { made = holder; });
		const EditableMesh &mesh = *store.Get<EditableMesh>(made);
		const auto [low, high] = std::ranges::minmax(mesh.Positions, {}, &Vector3::Y);
		const Vector3 centre{0.0f, (low.Y + high.Y) * 0.5f, 0.0f};
		std::mt19937 random(5);
		std::uniform_real_distribution<float> share(0.0f, 1.0f);
		for (size_t at = 0; at + 2 < mesh.Indices.size(); at += 3) {
			const Vector3 a = mesh.Positions[mesh.Indices[at]] - centre;
			const Vector3 ab = mesh.Positions[mesh.Indices[at + 1]] - centre - a;
			const Vector3 ac = mesh.Positions[mesh.Indices[at + 2]] - centre - a;
			for (int spot = 0; spot < 4; spot++) {
				float u = share(random), v = share(random);
				if (u + v > 1.0f) u = 1.0f - u, v = 1.0f - v;
				spots.push_back({a + ab * u + ac * v, ab.Cross(ac).Unit()});
			}
		}
	}
	REQUIRE(ClosestSurface(store, hill, spots.back().Place)->Distance < 1e-3f);

	// Their weights and where they are now.
	struct Read {
		Vector3 Place;
		float Weight;
	};
	const auto weights = [&] {
		std::vector<Read> reads;
		const CFrame at = store.Get<Transform>(hill)->Frame;
		for (const Spot &spot : spots) {
			const Vector3 place = at.PointToWorldSpace(spot.Place);
			reads.push_back(
				{place, SampleSurfaceMask(store, hill, GRASS, place, at.VectorToWorldSpace(spot.Normal))}
			);
		}
		return reads;
	};
	// The boxes of every tile that differs between two copies, asked of the
	// copy that has it.
	const auto boxes = [&](const SurfaceMasks &before, const SurfaceMasks &after) {
		std::vector<engine::core::AABB> found;
		const auto differing = [&](const SurfaceMasks &one, const SurfaceMasks &other) {
			const SurfaceMaskLayer *layer = one.Find(GRASS), *against = other.Find(GRASS);
			for (size_t at = 0; layer != nullptr && at < layer->Keys.size(); at++) {
				if (against != nullptr) {
					const auto same = std::ranges::lower_bound(against->Keys, layer->Keys[at]);
					if (same != against->Keys.end() && *same == layer->Keys[at] &&
						against->Tiles[static_cast<size_t>(same - against->Keys.begin())] == layer->Tiles[at])
						continue;
				}
				const auto box = MaskTileBounds(store, hill, one, layer->Keys[at]);
				REQUIRE(box);
				found.push_back(*box);
			}
			// The box of all tiles at once is the one round each of them.
			if (layer == nullptr) return;
			std::optional<engine::core::AABB> each;
			for (const uint64_t key : layer->Keys) {
				const auto box = MaskTileBounds(store, hill, one, key);
				REQUIRE(box);
				each = each ? each->Union(*box) : *box;
			}
			const auto all = MaskTileBounds(store, hill, one, layer->Keys);
			REQUIRE(all.has_value() == each.has_value());
			if (all) CHECK((all->Minimum == each->Minimum && all->Maximum == each->Maximum));
		};
		differing(before, after);
		differing(after, before);
		return found;
	};
	const auto covered = [&](const std::vector<Read> &before, const std::vector<engine::core::AABB> &found) {
		const std::vector<Read> after = weights();
		REQUIRE(after.size() == before.size());
		size_t changed = 0, missed = 0;
		for (size_t at = 0; at < after.size(); at++) {
			if (after[at].Weight == before[at].Weight) continue;
			changed++;
			missed += std::ranges::none_of(found, [&](const engine::core::AABB &box) {
				return (box.ClosestPoint(after[at].Place) - after[at].Place).Magnitude() < 1e-3f;
			});
		}
		CHECK(changed > 100);
		CHECK(missed == 0);
	};

	for (const CFrame &at : {CFrame(), frame}) {
		store.Set(hill, Transform{at});
		const SurfaceMasks before = *store.Get<SurfaceMasks>(hill);
		const std::vector<Read> was = weights();
		const Vector3 place = at.PointToWorldSpace({-6.0f, Waves(-6.0f, 4.0f), 4.0f});
		MaskBrush brush = Brush(3.0f);
		brush.AllSides = true;
		REQUIRE(Press(store, brush, place, {}).Surfaces == 1);
		covered(was, boxes(before, *store.Get<SurfaceMasks>(hill)));

		// All of it erased: the row is gone and the kept copy still says where.
		const SurfaceMasks full = *store.Get<SurfaceMasks>(hill);
		const std::vector<Read> painted = weights();
		REQUIRE(ClearSurface(store, hill, GRASS));
		covered(painted, boxes(full, SurfaceMasks{}));
		store.Set(hill, first);
	}

	const uint64_t key = first.Layers[0].Keys[0];
	CHECK_FALSE(MaskTileBounds(store, hill, first, ~uint64_t{0}));
	CHECK_FALSE(MaskTileBounds(store, store.Create(), first, key));
	SurfaceMasks flat = first;
	flat.PaintedSize.X = 0.0f;
	CHECK_FALSE(MaskTileBounds(store, hill, flat, key));
	store.Destroy(hill);
	CHECK_FALSE(MaskTileBounds(store, hill, first, key));
}

TEST_CASE("the saved text carries paint, its removal and its colours", "[scene][surface-masks]") {
	RegisterSceneClasses();
	Store store("surface_masks.properties");
	InstallServices(store);
	const Entity block = Block(store, {20.0f, 2.0f, 20.0f});
	store.SetParent(block, WorkspaceOf(store));
	const Name paint("SurfaceMasks"), names("SurfaceMaskNames"), size("MaskCellSize"),
		colours("SurfaceMaskColors");
	const auto text = [](const Store &from, Entity instance, const Name &property) {
		std::string value = "unread";
		CHECK(from.GetProperty(instance, property, &value, sizeof(value)));
		return value;
	};
	const auto put = [](Store &into, Entity instance, const Name &property, const std::string &value) {
		return into.SetProperty(instance, property, &value, sizeof(value));
	};
	const std::string bare = text(store, block, paint);
	CHECK(bare.empty());

	REQUIRE(SetMaskCellSize(store, block, 0.25f));
	(void)Press(store, Brush(3.0f), {1.0f, 1.0f, 2.0f});
	const std::string one = text(store, block, paint);
	const std::vector<std::byte> first = PaintOf(store, block);
	(void)FillSurface(store, block, ROCK, 0.5f, UP);
	const std::string two = text(store, block, paint);
	CHECK(text(store, block, names) == "surface_masks_test.Grass, surface_masks_test.Rock");
	CHECK(SetSurfaceMaskColour(store, ROCK, {0.25f, 0.5f, 0.75f}));

	// What an undo record does: the text before goes back, then the text after.
	// Only the mask that differs is reported.
	MaskCursor cursor = FirstMaskChange(store);
	REQUIRE(put(store, block, paint, one));
	CHECK(PaintOf(store, block) == first);
	auto changes = TakeMaskChanges(store, cursor);
	REQUIRE(changes.size() == 1);
	CHECK(changes[0].Mask == ROCK);
	REQUIRE(put(store, block, paint, two));
	CHECK(text(store, block, paint) == two);
	REQUIRE(put(store, block, paint, bare));
	CHECK(store.Get<SurfaceMasks>(block) == nullptr);
	REQUIRE(put(store, block, paint, two));

	const Entity copy = store.CloneInstance(block);
	CHECK(PaintOf(store, copy) == PaintOf(store, block));
	(void)ClearSurface(store, copy, ROCK);
	CHECK(text(store, block, paint) == two);

	// Another world opening the file.
	Store other("surface_masks.opened");
	InstallServices(other);
	const Entity opened = Block(other, {20.0f, 2.0f, 20.0f});
	REQUIRE(put(other, WorkspaceOf(other), colours, text(store, WorkspaceOf(store), colours)));
	REQUIRE(put(other, opened, paint, two));
	CHECK(PaintOf(other, opened) == PaintOf(store, block));
	CHECK(SurfaceMaskColour(other, ROCK) == Color3{0.25f, 0.5f, 0.75f});
	CHECK(text(other, opened, paint) == two);
	float cell = 0.0f;
	CHECK(other.GetProperty(opened, size, &cell, sizeof(cell)));
	CHECK(cell == 0.25f);

	for (const std::string &bad :
		 {std::string("nonsense"), two.substr(0, two.size() / 2), std::string("surface-masks:AAAA")})
		CHECK_FALSE(put(other, opened, paint, bad));
	CHECK(text(other, opened, paint) == two);
	CHECK_FALSE(put(other, opened, names, std::string("Mine")));
}

TEST_CASE("a patch carries one edit there and back and leaves other tiles alone", "[scene][surface-masks]") {
	Store store("surface_masks.patch");
	InstallServices(store);
	const Entity block = Block(store, {40.0f, 2.0f, 40.0f});
	store.SetParent(block, WorkspaceOf(store));
	const Name property("SurfaceMasks");
	const auto text = [&] {
		std::string held;
		REQUIRE(store.GetProperty(block, property, &held, sizeof(held)));
		return held;
	};
	const auto write = [&](const std::string &value) {
		return store.SetPropertyAuthored(block, property, &value, sizeof(value));
	};
	const auto press = [&](const MaskBrush &brush, const Vector3 &at, MaskHistory &history) {
		const MaskStamp stamp{at, UP};
		return PaintSurfaces(store, brush, {&stamp, 1}, {}, &history);
	};
	const auto patches = [&](const MaskHistory &history) {
		REQUIRE(history.Rows.size() == 1);
		REQUIRE(history.Rows[0].Holder == block);
		const SurfaceMasks *before = history.Rows[0].Before ? &*history.Rows[0].Before : nullptr;
		const SurfaceMasks *after = store.Get<SurfaceMasks>(block);
		return std::pair{SurfaceMaskPatch(after, before), SurfaceMaskPatch(before, after)};
	};

	// The first stroke on a bare part, taken off and put back.
	MaskHistory first;
	(void)press(Brush(3.0f), {-10.0f, 1.0f, 0.0f}, first);
	const auto [undoFirst, redoFirst] = patches(first);
	const std::string one = text();
	CHECK(write(undoFirst));
	CHECK(store.Get<SurfaceMasks>(block) == nullptr);
	CHECK(write(redoFirst));
	CHECK(text() == one);

	// Two presses of one stroke keep what was there before both.
	MaskHistory second;
	(void)press(Brush(3.0f), {10.0f, 1.0f, 0.0f}, second);
	(void)press(Brush(3.0f), {10.0f, 1.0f, 4.0f}, second);
	const auto [undoSecond, redoSecond] = patches(second);
	const std::string both = text();
	// Half its radius has full strength, which covers the stroke's 7 metres and
	// stops short of the first one, 17 metres off.
	MaskBrush erase = Brush(16.0f);
	erase.Mode = MaskBrushMode::Erase;
	MaskHistory third;
	(void)press(erase, {10.0f, 1.0f, 0.0f}, third);
	const auto [undoThird, redoThird] = patches(third);
	const std::string erased = text();
	CHECK(erased == one);
	CHECK(write(undoThird));
	CHECK(text() == both);
	CHECK(write(redoThird));
	CHECK(text() == erased);
	CHECK(write(undoThird));

	// Somebody else's stroke, on other tiles, stays when this one is undone.
	MaskBrush rock = Brush(2.0f);
	rock.Mask = ROCK;
	(void)Press(store, rock, {10.0f, 1.0f, 0.0f});
	(void)Press(store, Brush(2.0f), {0.0f, 1.0f, -15.0f});
	const uint64_t rockRevision = store.Get<SurfaceMasks>(block)->Find(ROCK)->Revision;
	CHECK(write(undoSecond));
	CHECK(SampleSurfaceMask(store, block, GRASS, {10.0f, 1.0f, 0.0f}, UP) == 0.0f);
	CHECK(SampleSurfaceMask(store, block, GRASS, {0.0f, 1.0f, -15.0f}, UP) == Approx(1.0f));
	CHECK(SampleSurfaceMask(store, block, GRASS, {-10.0f, 1.0f, 0.0f}, UP) == Approx(1.0f));
	CHECK(SampleSurfaceMask(store, block, ROCK, {10.0f, 1.0f, 0.0f}, UP) == Approx(1.0f));
	CHECK(store.Get<SurfaceMasks>(block)->Find(ROCK)->Revision == rockRevision);

	// A patch says places on one grid, so on another it is refused. Between two
	// grids the text is all of the paint.
	const SurfaceMasks coarse = *store.Get<SurfaceMasks>(block);
	REQUIRE(SetMaskCellSize(store, block, 1.0f));
	const std::string anew = text();
	CHECK_FALSE(write(redoSecond));
	CHECK(text() == anew);
	CHECK(SurfaceMaskPatch(&coarse, store.Get<SurfaceMasks>(block)) == anew);
	CHECK(write(SurfaceMaskPatch(store.Get<SurfaceMasks>(block), &coarse)));
	CHECK(store.Get<SurfaceMasks>(block)->CellSize == coarse.CellSize);
	CHECK(SurfaceMaskPatch(nullptr, nullptr).empty());
}
