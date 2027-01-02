#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/MakeDrawInstance.hpp>
#include <engine/scene/RowFacts.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numeric>
#include <random>
#include <span>
#include <type_traits>
#include <vector>

TEST_SUITE_ID("engine.scene.drawinstance")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::scene::Bounds;
using engine::scene::DrawInstance;
using engine::scene::LocalTransparency;
using engine::scene::MakeDrawInstance;
using engine::scene::MAX_SURFACES;
using engine::scene::OrderScene;
using engine::scene::ScenePlan;
using engine::scene::SurfaceRun;
using engine::scene::Transform;
using engine::scene::Visual;

// A draw instance crosses a process boundary as a block of memory, so a field
// that owned an allocation would pass every in-process test and become a
// use-after-free the day the world moved.
//
// The type is also packed. The signature is field-wise and unaffected by
// padding, but one `double`, pointer or reordering would open a hole that
// anything reading the type as bytes then reads uninitialised. `SkinFirst`
// fills the hole the eight-aligned `Rig` would open.
static_assert(std::is_trivially_copyable_v<DrawInstance>);
static_assert(
	sizeof(DrawInstance) == offsetof(DrawInstance, SkinReserved) + sizeof(DrawInstance::SkinReserved),
	"DrawInstance has grown padding. scene::SignatureOf is field-wise and is unaffected, "
	"but anything reading this type as bytes is now reading uninitialised memory."
);

TEST_CASE("a draw instance survives being copied as bytes", "[scene][drawinstance]") {
	DrawInstance instance;
	instance.Frame = CFrame(Vector3(1.0f, 2.0f, 3.0f));
	instance.HalfExtent = Vector3(2.0f, 0.5f, 2.0f);
	instance.Mesh = Name("drawinstance_test.Mesh");

	DrawInstance copy;
	std::memcpy(&copy, &instance, sizeof(DrawInstance));

	CHECK(copy.Frame.Position == instance.Frame.Position);
	CHECK(copy.HalfExtent == instance.HalfExtent);
	CHECK(copy.Mesh == instance.Mesh);
}

TEST_CASE("MakeDrawInstance carries every authored map and lets a local fade win", "[scene][drawinstance]") {
	engine::scene::SurfaceAppearance appearance;
	appearance.ColourMap = Name("drawinstance_test.Colour");
	appearance.NormalMap = Name("drawinstance_test.Normal");
	appearance.RoughnessMap = Name("drawinstance_test.Roughness");
	appearance.OcclusionMap = Name("drawinstance_test.Occlusion");
	appearance.HeightMap = Name("drawinstance_test.Height");
	appearance.MetalnessMap = Name("drawinstance_test.Metalness");
	appearance.EmissiveMap = Name("drawinstance_test.Emissive");
	appearance.Shader = Name("drawinstance_test.Shader");
	appearance.AlphaCutoff = 0.375f;
	appearance.Mode = engine::scene::AlphaMode::Transparency;
	appearance.Colour = {0.2f, 0.4f, 0.8f};
	appearance.EmissiveTint = {1.0f, 0.25f, 0.1f};
	appearance.EmissiveStrength = 4.0f;
	appearance.Resample = engine::scene::SurfaceResampleMode::Pixelated;

	const DrawInstance instance = MakeDrawInstance(CFrame{}, Bounds{}, Visual{}, &appearance, nullptr, 41);
	CHECK(instance.Texture == appearance.ColourMap);
	CHECK(instance.NormalMap == appearance.NormalMap);
	CHECK(instance.RoughnessMap == appearance.RoughnessMap);
	CHECK(instance.OcclusionMap == appearance.OcclusionMap);
	CHECK(instance.HeightMap == appearance.HeightMap);
	CHECK(instance.MetalnessMap == appearance.MetalnessMap);
	CHECK(instance.EmissiveMap == appearance.EmissiveMap);
	CHECK(instance.Shader == appearance.Shader);
	CHECK(instance.AlphaCutoff == appearance.AlphaCutoff);
	CHECK(instance.Alpha == appearance.Mode);
	CHECK(instance.SurfaceColour == appearance.Colour);
	CHECK(instance.EmissiveTint == appearance.EmissiveTint);
	CHECK(instance.EmissiveStrength == appearance.EmissiveStrength);
	CHECK(instance.Resample == appearance.Resample);
	CHECK(instance.Source == 41);

	// A local override wins over the authored transparency unless it is zero,
	// and no row at all is the same as zero.
	Transform transform;
	Visual visual;
	visual.Transparency = 0.2f;
	LocalTransparency local;
	local.Value = 0.0f;
	CHECK(
		MakeDrawInstance(transform.Frame, Bounds{}, visual, nullptr, nullptr, 41, &local, nullptr)
			.Transparency == 0.2f
	);
	local.Value = 0.9f;
	CHECK(
		MakeDrawInstance(transform.Frame, Bounds{}, visual, nullptr, nullptr, 41, &local, nullptr)
			.Transparency == 0.9f
	);
	CHECK(
		MakeDrawInstance(transform.Frame, Bounds{}, visual, nullptr, nullptr, 41, nullptr, nullptr)
			.Transparency == 0.2f
	);
}

// --- ordering for the transparent pass --------------------------------------

TEST_CASE(
	"OrderForDrawing keeps opaque world order and sorts the blended tail from the eye",
	"[scene][drawinstance]"
) {
	std::vector<uint32_t> order;

	// An opaque list comes out exactly as it went in, which is what makes a
	// recording replay, and the cost is one pass with no comparisons.
	std::vector<DrawInstance> opaque(5);
	for (size_t index = 0; index < opaque.size(); index++) {
		opaque[index].Frame = CFrame{Vector3{static_cast<float>(index), 0.0f, 0.0f}};
	}
	CHECK(engine::scene::OrderForDrawing(opaque, Vector3::Zero, order) == opaque.size());
	CHECK(order == std::vector<uint32_t>{0, 1, 2, 3, 4});

	// Transparent instances move to the back, farthest first: a near pane drawn
	// before a far one blends the far one into a pixel that should hide it.
	// The renderer orders one vector per view every frame, so the storage is
	// reused.
	std::vector<DrawInstance> mixed(4);
	mixed[0].Frame = CFrame{Vector3{1.0f, 0.0f, 0.0f}};
	mixed[0].Transparency = 0.5f;
	mixed[1].Frame = CFrame{Vector3{2.0f, 0.0f, 0.0f}};
	mixed[2].Frame = CFrame{Vector3{9.0f, 0.0f, 0.0f}};
	mixed[2].Transparency = 0.5f;
	mixed[3].Frame = CFrame{Vector3{4.0f, 0.0f, 0.0f}};
	const uint32_t *const storage = order.data();
	CHECK(engine::scene::OrderForDrawing(mixed, Vector3::Zero, order) == 2);
	CHECK(order.data() == storage);
	CHECK(order == std::vector<uint32_t>{1, 3, 2, 0});

	// The order depends on which camera is looking, which is why it is per view
	// rather than baked into the draw list.
	std::vector<DrawInstance> panes(2);
	panes[0].Transparency = 0.5f;
	panes[1].Frame = CFrame{Vector3{10.0f, 0.0f, 0.0f}};
	panes[1].Transparency = 0.5f;
	engine::scene::OrderForDrawing(panes, Vector3{-5.0f, 0.0f, 0.0f}, order);
	CHECK(order == std::vector<uint32_t>{1, 0});
	engine::scene::OrderForDrawing(panes, Vector3{15.0f, 0.0f, 0.0f}, order);
	CHECK(order == std::vector<uint32_t>{0, 1});

	// Equal distances keep world order. An unstable sort would swap them from
	// frame to frame and break replay.
	std::vector<DrawInstance> level(3);
	for (auto &instance : level) {
		instance.Frame = CFrame{Vector3{3.0f, 0.0f, 0.0f}};
		instance.Transparency = 0.5f;
	}
	engine::scene::OrderForDrawing(level, Vector3::Zero, order);
	CHECK(order == std::vector<uint32_t>{0, 1, 2});

	CHECK(engine::scene::OrderForDrawing({}, Vector3::Zero, order) == 0);
	CHECK(order.empty());
}

TEST_CASE("blended rows come out as a plain stable sort would leave them", "[scene][drawinstance]") {
	// A small grid holds many rows, so most distances are shared, from an eye in its
	// middle and along an axis alike. A quarter of the rows are opaque.
	std::vector<DrawInstance> instances(700);
	uint32_t roll = 7;
	const auto next = [&roll](uint32_t below) {
		roll = roll * 1664525u + 1013904223u;
		return (roll >> 16) % below;
	};
	for (DrawInstance &instance : instances) {
		instance.Frame = CFrame(Vector3(float(next(5)) - 2.0f, float(next(3)) - 1.0f, float(next(5)) - 2.0f));
		instance.Transparency = next(4) == 0 ? 0.0f : 0.5f;
	}
	std::vector<uint32_t> everything(instances.size());
	std::iota(everything.begin(), everything.end(), 0u);
	// A filter's list, in no order of its own and with a row the frame does not hold.
	std::vector<uint32_t> some;
	for (uint32_t step = 0; step < 300; step++)
		some.push_back((step * 37u) % 700u);
	some.insert(some.begin() + 100, 5000u);

	const auto plain = [&](const std::vector<uint32_t> &from, const auto &farness) {
		std::vector<uint32_t> opaque, blended;
		for (const uint32_t index : from) {
			const bool solid = index < instances.size() && !engine::scene::IsTransparent(instances[index]);
			(solid ? opaque : blended).push_back(index);
		}
		const auto far = [&](uint32_t index) {
			return index < instances.size() ? farness(instances[index].Frame.Position)
											: std::numeric_limits<float>::max();
		};
		std::stable_sort(blended.begin(), blended.end(), [&](uint32_t left, uint32_t right) {
			return far(left) > far(right);
		});
		opaque.insert(opaque.end(), blended.begin(), blended.end());
		return opaque;
	};

	std::vector<uint32_t> order;
	for (const Vector3 &eye : {Vector3::Zero, Vector3{9.0f, 1.0f, 0.0f}, Vector3{0.5f, 0.0f, -40.0f}}) {
		const auto distance = [&](const Vector3 &at) { return (at - eye).MagnitudeSquared(); };
		engine::scene::OrderForDrawing(instances, eye, order);
		CHECK(order == plain(everything, distance));
		// Fewer rows after more, so nothing is left over from the sort before.
		engine::scene::OrderSubset(instances, some, eye, order);
		CHECK(order == plain(some, distance));
	}
	for (const Vector3 &along : {Vector3{0.0f, 0.0f, -1.0f}, Vector3{0.0f, 1.0f, 0.0f}}) {
		engine::scene::OrderAlong(instances, some, along, order);
		CHECK(order == plain(some, [&](const Vector3 &at) { return at.Dot(along); }));
	}

	// A row that is nowhere sorts as the farthest and leaves the others alone.
	instances[everything.back()].Frame.Position.X = std::numeric_limits<float>::quiet_NaN();
	instances[everything.back()].Transparency = 0.5f;
	const size_t opaque = engine::scene::OrderForDrawing(instances, Vector3::Zero, order);
	CHECK(order[opaque] == everything.back());
	CHECK(std::ranges::is_permutation(order, everything));
}

TEST_CASE("a hair of transparency is treated as opaque", "[scene][drawinstance]") {
	// A tween settling on "opaque" lands a few millionths off, and paying a
	// sort, a pipeline switch and the loss of depth writes for that is paying
	// for nothing.
	DrawInstance nearlyOpaque;
	nearlyOpaque.Transparency = 1.0f / 100000.0f;
	CHECK_FALSE(engine::scene::IsTransparent(nearlyOpaque));

	DrawInstance glass;
	glass.Transparency = 0.5f;
	CHECK(engine::scene::IsTransparent(glass));

	DrawInstance solid;
	CHECK_FALSE(engine::scene::IsTransparent(solid));

	DrawInstance transmissive;
	transmissive.TransmissionFactor = 0.25f;
	CHECK(engine::scene::IsTransparent(transmissive));

	DrawInstance nearlyOpaqueTransmission;
	nearlyOpaqueTransmission.TransmissionFactor = 1.0f / 100000.0f;
	CHECK_FALSE(engine::scene::IsTransparent(nearlyOpaqueTransmission));
}

TEST_CASE("PartitionCasters moves casters to the front and keeps world order", "[scene][drawinstance]") {
	// A draw list where each entry is identified by its index, so an assertion
	// about an order can name what it expects.
	const auto casters = [](const std::vector<bool> &casts) {
		std::vector<DrawInstance> instances(casts.size());
		for (size_t index = 0; index < casts.size(); index++) {
			instances[index].CastShadow = casts[index];
			instances[index].Frame = CFrame(Vector3(static_cast<float>(index), 0.0f, 0.0f));
		}
		return instances;
	};
	const auto identity = [](size_t count) {
		std::vector<uint32_t> order(count);
		for (size_t index = 0; index < count; index++) {
			order[index] = static_cast<uint32_t>(index);
		}
		return order;
	};

	// Stable on both sides: an unstable partition would shuffle them from frame
	// to frame and break replay.
	std::vector<DrawInstance> instances = casters({false, true, false, true, true});
	std::vector<uint32_t> order = identity(instances.size());
	CHECK(engine::scene::PartitionCasters(instances, order) == 3);
	CHECK(order == std::vector<uint32_t>{1, 3, 4, 0, 2});

	// Everything casting is the common case and reorders nothing.
	instances = casters({true, true, true, true});
	order = identity(instances.size());
	CHECK(engine::scene::PartitionCasters(instances, order) == 4);
	CHECK(order == std::vector<uint32_t>{0, 1, 2, 3});

	// Zero tells the renderer to skip the shadow pass outright.
	instances = casters({false, false, false});
	order = identity(instances.size());
	CHECK(engine::scene::PartitionCasters(instances, order) == 0);
	CHECK(order == std::vector<uint32_t>{0, 1, 2});

	// The empty range is the mirror run of a scene with no mirror in it.
	order.clear();
	CHECK(engine::scene::PartitionCasters(instances, order) == 0);
}

TEST_CASE(
	"OrderByLabel gives one order whatever order the world lists its rows in", "[scene][drawinstance]"
) {
	std::vector<DrawInstance> instances(6);
	const uint32_t labels[] = {3, 0, 1, 2, 0, 1};
	for (size_t index = 0; index < instances.size(); index++)
		instances[index].ObjectLabel = labels[index];
	std::vector<uint32_t> order = {0, 1, 2, 3, 4, 5};
	engine::scene::OrderByLabel(instances, order);
	// Rows without a label, and rows that share one, stay in world order.
	CHECK(order == std::vector<uint32_t>{1, 4, 2, 5, 3, 0});

	// An index past the end counts as a row without a label.
	order = {0, 9, 2};
	engine::scene::OrderByLabel(instances, order);
	CHECK(order == std::vector<uint32_t>{9, 2, 0});
}

TEST_CASE("GroupByLook gathers each look and keeps its own order", "[scene][drawinstance]") {
	constexpr uint32_t COUNT = 900;
	std::vector<DrawInstance> instances(COUNT);
	std::vector<uint32_t> order(COUNT);
	engine::scene::LookGrouping storage;
	const engine::core::Name parts[] = {
		engine::core::Name("trunk"), engine::core::Name("leaf"), engine::core::Name("leaf")
	};
	for (uint32_t index = 0; index < COUNT; index++) {
		instances[index].Mesh = parts[index % 3];
		// One mesh in two materials is two looks.
		instances[index].SpecularFactor = index % 3 == 2 ? 0.5f : 1.0f;
		order[index] = index;
	}
	REQUIRE(engine::scene::GroupByLook(instances, order, storage));
	for (uint32_t at = 0; at < COUNT; at++)
		REQUIRE(order[at] == (at % (COUNT / 3)) * 3 + at / (COUNT / 3));

	// Nothing to gather: grouped already, or every entry its own look.
	const std::vector<uint32_t> grouped = order;
	CHECK_FALSE(engine::scene::GroupByLook(instances, order, storage));
	CHECK(order == grouped);
	for (uint32_t index = 0; index < COUNT; index++)
		instances[index].SpecularFactor = static_cast<float>(index);
	CHECK_FALSE(engine::scene::GroupByLook(instances, order, storage));
	CHECK(order == grouped);

	// Shader values are part of a look only while the mask names them.
	std::vector<uint32_t> identity(COUNT);
	for (uint32_t index = 0; index < COUNT; index++) {
		instances[index] = DrawInstance{};
		instances[index].MaterialParameters[3] = static_cast<float>(index % 2);
		identity[index] = index;
	}
	order = identity;
	CHECK_FALSE(engine::scene::GroupByLook(instances, order, storage));
	CHECK(order == identity);
	for (DrawInstance &instance : instances)
		instance.MaterialParameterMask = 1u << 3;
	REQUIRE(engine::scene::GroupByLook(instances, order, storage));
	for (uint32_t at = 0; at < COUNT; at++)
		REQUIRE(order[at] == (at % (COUNT / 2)) * 2 + at / (COUNT / 2));
}

TEST_CASE("kept row facts answer as the rows do", "[scene][drawinstance]") {
	using engine::scene::RowFacts;
	constexpr uint32_t COUNT = 5000;
	std::vector<DrawInstance> instances(COUNT);
	const engine::core::Name meshes[] = {
		engine::core::Name("a"), engine::core::Name("b"), engine::core::Name("c")
	};
	for (uint32_t index = 0; index < COUNT; index++) {
		DrawInstance &row = instances[index];
		row.Frame.Position =
			engine::core::Vector3{float(index * 7919 % 1000), 0.0f, float(index * 104729 % 1000)};
		row.Mesh = meshes[index % 3];
		row.SpecularFactor = index % 5 == 0 ? 0.5f : 1.0f;
		row.Transparency = index % 11 == 0 ? 0.5f : 0.0f;
		row.TransmissionFactor = index % 97 == 0 ? 0.5f : 0.0f;
		row.Surface = index % 401 == 0 ? int16_t(index % 3) : int16_t{-1};
		row.LodImpostorDistance = index % 13 == 0 ? 50.0f : 0.0f;
	}
	RowFacts kept;
	// Not before a promise is given twice, and never without one.
	CHECK(kept.Read(instances, 0) == nullptr);
	CHECK(kept.Read(instances, 0) == nullptr);
	CHECK(kept.Read(instances, 7) == nullptr);
	const RowFacts *facts = kept.Read(instances, 7);
	REQUIRE(facts != nullptr);
	REQUIRE(kept.Read(instances, 7) == facts);
	for (uint32_t index = 0; index < COUNT; index++) {
		REQUIRE(facts->Has(index, RowFacts::TRANSPARENT) == engine::scene::IsTransparent(instances[index]));
		REQUIRE(facts->Has(index, RowFacts::SURFACE) == (instances[index].Surface >= 0));
		REQUIRE(facts->Has(index, RowFacts::IMPOSTOR) == engine::scene::MayEndInImpostor(instances[index]));
	}
	CHECK_FALSE(facts->Has(COUNT, RowFacts::SURFACE));
	for (const auto fact : {RowFacts::TRANSPARENT, RowFacts::SURFACE, RowFacts::IMPOSTOR})
		CHECK(facts->Any(fact));

	std::vector<uint32_t> from;
	for (uint32_t index = 0; index < COUNT; index += 1 + index % 2 * 2)
		from.push_back(index);
	const engine::core::Vector3 eye{500.0f, 3.0f, 500.0f};
	std::vector<uint32_t> asked, known;
	const size_t opaque = engine::scene::OrderSubset(instances, from, eye, asked);
	REQUIRE(engine::scene::OrderSubset(instances, from, eye, known, facts) == opaque);
	REQUIRE(known == asked);
	REQUIRE(
		engine::scene::OrderAlong(instances, from, eye, known, facts) ==
		engine::scene::OrderAlong(instances, from, eye, asked)
	);
	REQUIRE(known == asked);

	const std::span<uint32_t> askedHead(asked.data(), opaque), knownHead(known.data(), opaque);
	const size_t surfaces = engine::scene::PartitionSurfaces(instances, askedHead);
	CHECK(surfaces > 0);
	REQUIRE(engine::scene::PartitionSurfaces(instances, knownHead, facts) == surfaces);
	REQUIRE(known == asked);
	engine::scene::LookGrouping storage;
	for (const size_t count : {opaque, asked.size(), size_t{100}, size_t{400}}) {
		std::vector<uint32_t> left(asked.begin(), asked.begin() + std::ptrdiff_t(count)), right = left;
		const bool grouped = engine::scene::GroupByLook(instances, left, storage);
		CHECK(grouped == (count >= 400));
		REQUIRE(engine::scene::GroupByLook(instances, right, storage, facts) == grouped);
		REQUIRE(left == right);
		REQUIRE(
			engine::scene::GroupByLook(instances, right, storage, facts) ==
			engine::scene::GroupByLook(instances, left, storage)
		);
		REQUIRE(left == right);
	}

	// Another list, a shorter one, or another promise is read anew.
	std::vector<DrawInstance> other = instances;
	other[1].Transparency = 0.9f;
	CHECK(kept.Read(other, 7) == nullptr);
	facts = kept.Read(other, 7);
	REQUIRE(facts != nullptr);
	CHECK(facts->Has(1, RowFacts::TRANSPARENT));
	CHECK(kept.Read(std::span(other).first(10), 7) == nullptr);
	REQUIRE(kept.Read(std::span(other).first(10), 7) != nullptr);
	// Facts of another list are not asked.
	REQUIRE(engine::scene::OrderSubset(instances, from, eye, known, &kept) == opaque);
	CHECK(kept.Read(other, 8) == nullptr);

	// A list without a fact says so, whatever the last one had.
	for (DrawInstance &row : other) {
		row.Surface = -1;
		row.Transparency = row.TransmissionFactor = 0.0f;
	}
	CHECK(kept.Read(other, 9) == nullptr);
	facts = kept.Read(other, 9);
	REQUIRE(facts != nullptr);
	CHECK_FALSE(facts->Any(RowFacts::SURFACE));
	CHECK_FALSE(facts->Any(RowFacts::TRANSPARENT));
	CHECK(facts->Any(RowFacts::IMPOSTOR));
	REQUIRE(engine::scene::OrderSubset(other, from, eye, known, facts) == from.size());
	REQUIRE(known == from);
	REQUIRE(engine::scene::PartitionSurfaces(other, known, facts) == 0);
	REQUIRE(known == from);
}

TEST_CASE("kept row facts take up written rows alone", "[scene][drawinstance]") {
	using engine::scene::RowFacts;
	constexpr uint32_t COUNT = 3000;
	std::vector<DrawInstance> rows(COUNT);
	const engine::core::Name meshes[] = {
		engine::core::Name("a"), engine::core::Name("b"), engine::core::Name("c")
	};
	uint32_t state = 11;
	const auto below = [&state](uint32_t count) {
		state = state * 1664525u + 1013904223u;
		return (state >> 8) % count;
	};
	const auto write = [&](DrawInstance &row) {
		row.Frame.Position = engine::core::Vector3{float(below(1000)), float(below(9)), float(below(1000))};
		row.Mesh = meshes[below(3)];
		row.SpecularFactor = float(below(5)) * 0.2f;
		row.Transparency = below(11) == 0 ? 0.5f : 0.0f;
		row.Surface = below(400) == 0 ? int16_t{1} : int16_t{-1};
		row.LodImpostorDistance = below(13) == 0 ? 50.0f : 0.0f;
		row.SkinCount = below(50) == 0 ? 4 : 0;
	};
	for (DrawInstance &row : rows)
		write(row);
	const auto agree = [&rows](const RowFacts *kept) {
		RowFacts fresh;
		CHECK(fresh.Read(rows, 1) == nullptr);
		const RowFacts *const asked = fresh.Read(rows, 1);
		REQUIRE(kept != nullptr);
		REQUIRE(kept->Count() == rows.size());
		REQUIRE(std::ranges::equal(kept->AllFacts(), asked->AllFacts()));
		for (const auto fact :
			 {RowFacts::TRANSPARENT, RowFacts::SURFACE, RowFacts::IMPOSTOR, RowFacts::SKINNED})
			REQUIRE(kept->Any(fact) == asked->Any(fact));
		// The numbers of the looks may differ, but not which rows share one.
		std::vector<uint32_t> of(kept->Looks(), UINT32_MAX);
		for (uint32_t row = 0; row < rows.size(); row++) {
			REQUIRE(kept->PlaceOf(row) == rows[row].Frame.Position);
			REQUIRE(kept->LookOf(row) < kept->Looks());
			uint32_t &same = of[kept->LookOf(row)];
			if (same == UINT32_MAX) same = asked->LookOf(row);
			REQUIRE(same == asked->LookOf(row));
		}
		std::ranges::sort(of);
		const auto last = std::ranges::lower_bound(of, UINT32_MAX);
		REQUIRE(std::adjacent_find(of.begin(), last) == last);
	};

	RowFacts kept;
	uint64_t promise = 5;
	CHECK(kept.Read(rows, promise) == nullptr);
	std::vector<uint32_t> written;
	std::vector<DrawInstance> buffers[2];
	for (int step = 0; step < 40; step++) {
		written.clear();
		for (uint32_t count = below(4); count-- > 0;) {
			const uint32_t row = below(uint32_t(rows.size()));
			write(rows[row]);
			written.push_back(row);
			// One may be there twice, and one past the end is no row.
			if (below(5) == 0) written.push_back(row);
			if (below(5) == 0) written.push_back(COUNT + 300);
		}
		// Some rows go, for which the last ones stand in, or others come behind all.
		for (uint32_t count = below(4); count-- > 0;) {
			if (step % 4 < 2) {
				const uint32_t row = below(uint32_t(rows.size()));
				rows[row] = rows.back();
				rows.pop_back();
				written.push_back(row);
			} else {
				written.push_back(uint32_t(rows.size()));
				write(rows.emplace_back());
			}
		}
		const uint64_t from = promise++;
		// All of them may have moved, whoever is listed.
		const bool moved = step % 3 == 2;
		if (moved)
			for (DrawInstance &row : rows)
				row.Frame.Position.Y += 1.5f;
		// Even the first of these is answered, as it goes on from what was given. Each is
		// written into the other of two buffers, as a client's are.
		std::vector<DrawInstance> &next = buffers[step % 2];
		next = rows;
		agree(kept.Read(next, promise, from, written, moved));
	}
	// The last row with a fact loses it.
	written.clear();
	for (uint32_t row = 0; row < rows.size(); row++)
		if (rows[row].Surface >= 0) {
			rows[row].Surface = -1;
			written.push_back(row);
		}
	REQUIRE_FALSE(written.empty());
	CHECK(kept.Any(RowFacts::SURFACE));
	agree(kept.Read(rows, promise + 1, promise, written));
	CHECK_FALSE(kept.Any(RowFacts::SURFACE));
	promise++;

	// Looks that go from value to value do not pile up.
	const std::vector<uint32_t> one{7};
	for (int step = 0; step < 9000; step++) {
		rows[7].SpecularFactor = 2.0f + float(step);
		REQUIRE(kept.Read(rows, promise + 1, promise, one) != nullptr);
		promise++;
	}
	CHECK(kept.Looks() < 8000);
	agree(&kept);

	// What does not go on from the last promise is another list.
	CHECK(kept.Read(rows, promise + 5, promise + 4, one) == nullptr);
	CHECK(kept.Read(rows, promise + 6, 0, one) == nullptr);
	CHECK(kept.Read(std::span(rows).first(9), promise + 7, promise + 5, one) == nullptr);
}

TEST_CASE("known looks group in long runs and short ones as the rows do", "[scene][drawinstance]") {
	engine::scene::LookGrouping storage;
	uint32_t state = 7;
	const auto below = [&state](uint32_t count) {
		state = state * 1664525u + 1013904223u;
		return (state >> 8) % count;
	};
	size_t grouped = 0, left = 0;
	for (uint32_t round = 0; round < 30; round++) {
		// From runs of one entry to runs of forty, and from few looks to more than can be shared.
		const uint32_t longest = 1 + round % 5 * 10, looks = round % 3 == 0 ? 4000 : 5 + round * 7;
		std::vector<DrawInstance> instances(6000);
		for (uint32_t index = 0; index < instances.size();) {
			const float look = float(below(looks));
			for (uint32_t run = 1 + below(longest); run > 0 && index < instances.size(); run--)
				instances[index++].SpecularFactor = look;
		}
		engine::scene::RowFacts kept;
		kept.Read(instances, 1);
		const engine::scene::RowFacts *facts = kept.Read(instances, 1);
		REQUIRE(facts != nullptr);
		std::vector<uint32_t> asked;
		for (uint32_t index = 0; index < instances.size(); index += 1 + below(2))
			asked.push_back(index);
		std::vector<uint32_t> known = asked;
		const bool shared = engine::scene::GroupByLook(instances, asked, storage);
		INFO("round " << round);
		REQUIRE(engine::scene::GroupByLook(instances, known, storage, facts) == shared);
		REQUIRE(known == asked);
		(shared ? grouped : left)++;
		// A row that is not there has the rows asked instead, wherever its number lies.
		for (const uint32_t row : {uint32_t(instances.size()), 0x8000'0000u, 0xffff'ffffu}) {
			asked[3] = known[3] = row;
			REQUIRE(
				engine::scene::GroupByLook(instances, known, storage, facts) ==
				engine::scene::GroupByLook(instances, asked, storage)
			);
			REQUIRE(known == asked);
			asked.erase(std::ranges::find(asked, row));
			known = asked;
		}
	}
	CHECK(grouped > 5);
	CHECK(left > 5);
}

TEST_CASE("blended rows sort by distance alone, and equal ones stay as they came", "[scene][drawinstance]") {
	constexpr uint32_t COUNT = 3000;
	std::vector<DrawInstance> instances(COUNT);
	const float inf = std::numeric_limits<float>::infinity();
	const float odd[] = {
		0.0f, -0.0f, 1e-40f, -1e-40f, 1e30f, -1e30f, inf, -inf, std::numeric_limits<float>::quiet_NaN()
	};
	for (uint32_t index = 0; index < COUNT; index++) {
		instances[index].Transparency = index % 7 == 0 ? 0.0f : 0.5f;
		// Few places, so that many rows are as far as another, on both sides of nothing.
		const float place = float(int(index * 7919 % 400) - 200) * 0.37f;
		instances[index].Frame.Position = {index % 50 == 1 ? odd[index / 50 % std::size(odd)] : place, 0, 0};
	}
	engine::scene::RowFacts kept;
	kept.Read(instances, 1);
	const engine::scene::RowFacts *facts = kept.Read(instances, 1);
	REQUIRE(facts != nullptr);

	for (const uint32_t count : {0u, 1u, 2u, 40u, COUNT}) {
		std::vector<uint32_t> from(count);
		std::iota(from.begin(), from.end(), 0u);
		// An index past the rows counts as farthest.
		if (count == 40u) from.insert(from.begin() + 20, COUNT + 5);
		for (const bool along : {true, false}) {
			const Vector3 eye{along ? 1.0f : 3.0f, 0.0f, 0.0f};
			const auto farness = [&](uint32_t index) {
				if (index >= COUNT) return std::numeric_limits<float>::max();
				const Vector3 at = instances[index].Frame.Position;
				const float far = along ? at.Dot(eye) : (at - eye).MagnitudeSquared();
				return std::isnan(far) ? std::numeric_limits<float>::max() : far;
			};
			std::vector<uint32_t> expected;
			for (const uint32_t index : from)
				if (index < COUNT && index % 7 == 0) expected.push_back(index);
			const size_t opaque = expected.size();
			for (const uint32_t index : from)
				if (index >= COUNT || index % 7 != 0) expected.push_back(index);
			std::stable_sort(
				expected.begin() + std::ptrdiff_t(opaque),
				expected.end(),
				[&](uint32_t left, uint32_t right) { return farness(left) > farness(right); }
			);
			for (const engine::scene::RowFacts *asked : {facts, static_cast<decltype(facts)>(nullptr)}) {
				std::vector<uint32_t> order;
				const size_t head = along ? engine::scene::OrderAlong(instances, from, eye, order, asked)
										  : engine::scene::OrderSubset(instances, from, eye, order, asked);
				INFO(count << " rows, along " << along);
				CHECK(head == opaque);
				CHECK(order == expected);
			}
		}
	}
}

// The arithmetic the shadow pass performs, exercised through the function the
// renderer calls. Every field of `ScenePlan` becomes a `first_instance` and a
// count on a draw call, and a range short by one loses a caster off screen
// while the frame still looks right.
TEST_CASE("the scene plan divides a view into the runs its passes draw", "[scene][drawinstance]") {
	std::vector<DrawInstance> instances(6);

	// 0: plain opaque caster
	// 1: opaque, does not cast
	// 2: mirror, casts
	// 3: transparent - never reaches the shadow pass whatever it says
	// 4: plain opaque caster
	// 5: mirror, does not cast
	instances[0].CastShadow = true;
	instances[1].CastShadow = false;
	instances[2].CastShadow = true;
	instances[2].Surface = 0;
	instances[3].CastShadow = true;
	instances[3].Transparency = 0.5f;
	instances[4].CastShadow = true;
	instances[5].CastShadow = false;
	instances[5].Surface = 0;

	std::vector<uint32_t> order;
	const ScenePlan plan = OrderScene(instances, Vector3::Zero, order);

	CHECK(plan.Opaque == 5);
	CHECK(plan.Transparent == 1);
	CHECK(plan.Reflected == 3);
	CHECK(plan.Surfaces == 2);
	CHECK(plan.ReflectedCasters == 2);
	CHECK(plan.SurfaceCasters == 1);

	// What the shadow pass's two draws would submit, gathered as the GPU would
	// from `first_instance` and a count.
	std::vector<uint32_t> shadowed;
	for (uint32_t at = 0; at < plan.ReflectedCasters; at++) {
		shadowed.push_back(order[at]);
	}
	for (uint32_t at = 0; at < plan.SurfaceCasters; at++) {
		shadowed.push_back(order[plan.Reflected + at]);
	}
	std::sort(shadowed.begin(), shadowed.end());

	// Every opaque caster, and neither the opaque non-caster, the mirror that
	// does not cast, nor the transparent one that claims to.
	CHECK(shadowed == std::vector<uint32_t>{0, 2, 4});

	// The surface pass's range holds no mirror, which stops a mirror filling
	// its own reflection with itself.
	for (uint32_t at = 0; at < plan.Reflected; at++) {
		INFO(at);
		CHECK(instances[order[at]].Surface < 0);
	}

	// Nothing to draw, and nothing opaque to draw: a world of glass casts no
	// shadow though every pane says it casts.
	const ScenePlan empty = OrderScene({}, Vector3::Zero, order);
	CHECK(empty.Opaque == 0);
	CHECK(empty.Transparent == 0);
	CHECK(empty.Reflected == 0);
	CHECK(empty.Surfaces == 0);
	CHECK(empty.ReflectedCasters == 0);
	CHECK(empty.SurfaceCasters == 0);

	std::vector<DrawInstance> glass(3);
	for (DrawInstance &pane : glass) {
		pane.Transparency = 0.5f;
		pane.CastShadow = true;
	}
	const ScenePlan blended = OrderScene(glass, Vector3::Zero, order);
	CHECK(blended.Opaque == 0);
	CHECK(blended.Transparent == 3);
	CHECK(blended.ReflectedCasters == 0);
	CHECK(blended.SurfaceCasters == 0);
}

// A texture per mirror means a draw per mirror, so each surface index has to be
// one contiguous run. A run that overlapped another would bind one surface's
// texture and draw another's panes: a mirror showing the wrong room.
TEST_CASE(
	"mirrors are grouped by the surface they show, casters first in each run", "[scene][drawinstance]"
) {
	std::vector<DrawInstance> instances(7);
	for (DrawInstance &instance : instances) {
		instance.CastShadow = true;
	}

	// Interleaved on purpose, with plain instances between them: a list that
	// arrived already sorted would pass without exercising anything.
	instances[0].Surface = 2;
	instances[1].Surface = -1;
	instances[2].Surface = 0;
	instances[3].Surface = 2;
	instances[4].Surface = -1;
	instances[5].Surface = 0;
	instances[6].Surface = 2;
	instances[2].CastShadow = false;

	std::vector<uint32_t> order;
	const ScenePlan plan = OrderScene(instances, Vector3::Zero, order);

	REQUIRE(plan.Opaque == 7);
	REQUIRE(plan.Reflected == 2);
	REQUIRE(plan.Surfaces == 5);
	CHECK(plan.SurfaceCasters == 4);

	CHECK(plan.Runs[0].OpaqueCount == 2);
	CHECK(plan.Runs[1].OpaqueCount == 0);
	CHECK(plan.Runs[2].OpaqueCount == 3);

	// `OpaqueFirst` is a `first_instance`, so a run that started before
	// `Reflected` would draw the world through a mirror's sampler.
	CHECK(plan.Runs[0].OpaqueFirst == plan.Reflected);
	CHECK(plan.Runs[2].OpaqueFirst == plan.Reflected + plan.Runs[0].OpaqueCount);

	for (uint8_t surface : {uint8_t{0}, uint8_t{2}}) {
		const SurfaceRun &run = plan.Runs[surface];
		INFO("surface " << static_cast<int>(surface));
		for (uint32_t step = 0; step < run.OpaqueCount; step++) {
			CHECK(instances[order[run.OpaqueFirst + step]].Surface == static_cast<int16_t>(surface));
		}
	}

	// Casters are partitioned inside each run, caster first, so
	// `OpaqueCasters` is a count from `OpaqueFirst`. One range for all
	// mirrors' casters cannot also be grouped by surface.
	CHECK(plan.Runs[0].OpaqueCasters == 1);
	CHECK(instances[order[plan.Runs[0].OpaqueFirst]].CastShadow);
	CHECK_FALSE(instances[order[plan.Runs[0].OpaqueFirst + 1]].CastShadow);
	CHECK(plan.Runs[2].OpaqueCasters == 3);

	// The non-mirrors stay at the front, untouched by the grouping.
	CHECK(instances[order[0]].Surface == -1);
	CHECK(instances[order[1]].Surface == -1);

	// A script may name any surface index, and the arrays are sized by the
	// renderer's texture budget, so an index past the cap is still a mirror by
	// the partition but belongs to no group rather than writing past the end.
	std::vector<DrawInstance> capped(2);
	capped[0].Surface = static_cast<int16_t>(MAX_SURFACES);
	capped[1].Surface = 0;
	const ScenePlan cappedPlan = OrderScene(capped, Vector3::Zero, order);
	CHECK(cappedPlan.Surfaces == 2);
	CHECK(cappedPlan.Runs[0].OpaqueCount == 1);
}

TEST_CASE("an order kept row by row has the runs of a new one", "[scene][drawinstance]") {
	std::mt19937 random(20270101);
	const auto below = [&](uint32_t end) { return uint32_t(random() % end); };
	const auto dress = [&](DrawInstance &row, uint32_t surfaces) {
		row.Source = random();
		row.CastShadow = below(3) != 0;
		row.Transparency = below(4) == 0 ? 0.5f : 0.0f;
		row.Surface =
			surfaces != 0 && row.Transparency == 0.0f && below(6) == 0 ? int16_t(below(surfaces)) : -1;
	};
	const Vector3 eye(1.0f, 2.0f, 3.0f);
	size_t kept = 0, refused = 0;
	// Without surfaces, with a few, and with runs that are often empty.
	for (const auto &[count, surfaces] : {std::pair{300u, 0u}, {300u, 4u}, {5u, 0u}, {6u, 2u}}) {
		std::vector<DrawInstance> rows(count);
		for (DrawInstance &row : rows)
			dress(row, surfaces);
		std::vector<uint32_t> order, places, fresh, written;
		ScenePlan plan = OrderScene(rows, eye, order);
		const auto place = [&] {
			places.resize(order.size());
			for (uint32_t at = 0; at < order.size(); at++)
				places[order[at]] = at;
		};
		place();
		for (int step = 0; step < 800; step++) {
			CAPTURE(count, surfaces, step);
			written.clear();
			const size_t had = rows.size();
			for (uint32_t edits = below(6); edits > 0 && !rows.empty(); edits--) {
				const uint32_t row = below(uint32_t(rows.size()));
				// One of a surface stays in its range, or the whole order is made anew.
				if (rows[row].Surface >= 0 && below(20) != 0)
					rows[row].Tint.R += 1.0f;
				else
					dress(rows[row], below(20) == 0 ? surfaces : 0);
				written.push_back(row);
			}
			// The last row takes the place of one that goes, and new ones come behind it.
			if (below(2) == 0)
				for (uint32_t gone = below(4); gone > 0 && !rows.empty(); gone--) {
					const uint32_t row = below(uint32_t(rows.size()));
					rows[row] = rows.back();
					rows.pop_back();
					written.push_back(row);
				}
			else
				for (uint32_t came = below(4); came > 0; came--) {
					written.push_back(uint32_t(rows.size()));
					dress(rows.emplace_back(), 0);
				}
			std::erase_if(written, [&](uint32_t row) { return row >= rows.size(); });
			std::sort(written.begin(), written.end());
			written.erase(std::unique(written.begin(), written.end()), written.end());

			const std::vector<uint32_t> orderBefore = order, placesBefore = places;
			const ScenePlan now = OrderScene(rows, eye, fresh);
			if (!engine::scene::KeepSceneOrder(rows, written, plan, order, places)) {
				refused++;
				REQUIRE(surfaces != 0);
				REQUIRE(order == orderBefore);
				REQUIRE(places == placesBefore);
				plan = OrderScene(rows, eye, order);
				place();
				continue;
			}
			kept++;
			REQUIRE(order.size() == rows.size());
			REQUIRE(places.size() == rows.size());
			for (uint32_t at = 0; at < order.size(); at++)
				REQUIRE(places[order[at]] == at);
			// Each row that was not written goes at most to the end of its own run, and there are
			// five of them for each that was.
			size_t went = 0;
			for (size_t at = 0; at < std::min(order.size(), orderBefore.size()); at++)
				went += order[at] != orderBefore[at] ? 1 : 0;
			const size_t surfaceRows = plan.Surfaces;
			REQUIRE(
				went <= (written.size() + (had > rows.size() ? had - rows.size() : 0)) * (5 + surfaceRows)
			);

			REQUIRE(plan.Opaque == now.Opaque);
			REQUIRE(plan.Transparent == now.Transparent);
			REQUIRE(plan.Reflected == now.Reflected);
			REQUIRE(plan.Surfaces == now.Surfaces);
			REQUIRE(plan.ReflectedCasters == now.ReflectedCasters);
			REQUIRE(plan.SurfaceCasters == now.SurfaceCasters);
			const auto sameRows = [&](size_t first, size_t size) {
				std::vector<uint32_t> left(order.begin() + first, order.begin() + first + size);
				std::vector<uint32_t> right(fresh.begin() + first, fresh.begin() + first + size);
				std::sort(left.begin(), left.end());
				std::sort(right.begin(), right.end());
				return left == right;
			};
			REQUIRE(sameRows(0, plan.ReflectedCasters));
			REQUIRE(sameRows(plan.ReflectedCasters, plan.Reflected - plan.ReflectedCasters));
			REQUIRE(sameRows(plan.Opaque, plan.Transparent));
			for (uint32_t surface = 0; surface < surfaces; surface++) {
				const SurfaceRun &run = plan.Runs[surface], &other = now.Runs[surface];
				REQUIRE(run.OpaqueCount == other.OpaqueCount);
				REQUIRE(run.OpaqueCasters == other.OpaqueCasters);
				if (run.OpaqueCount == 0) continue;
				REQUIRE(run.OpaqueFirst == other.OpaqueFirst);
				REQUIRE(sameRows(run.OpaqueFirst, run.OpaqueCasters));
				REQUIRE(sameRows(run.OpaqueFirst, run.OpaqueCount));
			}
		}
	}
	CHECK(kept > 2000);
	CHECK(refused > 20);
}

TEST_CASE("surface runs retain every facet of a 320-pane scene", "[scene][drawinstance][surface-wide]") {
	constexpr size_t FACETS = 320;
	REQUIRE(MAX_SURFACES >= FACETS);
	std::vector<DrawInstance> instances(FACETS * 2);
	for (size_t index = 0; index < FACETS; ++index) {
		const auto surface = static_cast<int16_t>(FACETS - index - 1);
		instances[index].Surface = surface;
		instances[index].CastShadow = true;
		instances[FACETS + index].Surface = surface;
		instances[FACETS + index].Transparency = .5f;
	}
	std::vector<uint32_t> order;
	const auto plan = OrderScene(instances, Vector3::Zero, order);
	CHECK(plan.Surfaces == FACETS);
	CHECK(plan.TransparentSurfaces == FACETS);
	for (size_t index = 0; index < FACETS; ++index) {
		INFO("surface " << index);
		const auto &run = plan.Runs[index];
		REQUIRE(run.OpaqueCount == 1);
		CHECK(run.OpaqueCasters == 1);
		REQUIRE(run.BlendedCount == 1);
		CHECK(instances[order[run.OpaqueFirst]].Surface == static_cast<int16_t>(index));
		CHECK(instances[order[run.BlendedFirst]].Surface == static_cast<int16_t>(index));
	}
}

// --- the signature a surface pass is skipped on -------------------------------

TEST_CASE("a signature holds for an unchanged list and moves with count and order", "[scene][drawinstance]") {
	// `render::Renderer` skips a surface pass when this number matches the one
	// its texture was drawn with, so a signature that drifted on its own would
	// silently render every mirror every frame.
	std::vector<DrawInstance> instances(3);
	instances[0].Frame = CFrame(Vector3(1.0f, 2.0f, 3.0f));
	instances[1].Frame = CFrame(Vector3(-4.0f, 0.5f, 9.0f));
	instances[1].Surface = 2;
	instances[2].Mesh = Name("drawinstance_test.Pane");
	instances[2].Transparency = 0.5f;

	const uint64_t first = engine::scene::SignatureOf(instances);
	CHECK(engine::scene::SignatureOf(instances) == first);

	// Equality is over what a list says, not where it lives.
	std::vector<DrawInstance> twin(instances.begin(), instances.end());
	CHECK(engine::scene::SignatureOf(twin) == first);

	// Order counts because the blended tail is drawn in it, and a list is not
	// its own prefix: a mirror must not hold its image through something
	// leaving the scene.
	std::swap(twin[0], twin[1]);
	CHECK(engine::scene::SignatureOf(twin) != first);
	instances.pop_back();
	CHECK(engine::scene::SignatureOf(instances) != first);

	// An empty list is not zero, which is what an uninitialised slot holds.
	CHECK(engine::scene::SignatureOf({}) != 0u);

	// A list long enough to be signed across the job pool holds and moves the same way.
	std::vector<DrawInstance> many(40'000);
	for (size_t index = 0; index < many.size(); index++)
		many[index].Frame = CFrame(Vector3(static_cast<float>(index), 0.0f, 0.0f));
	const uint64_t manyFirst = engine::scene::SignatureOf(many);
	CHECK(engine::scene::SignatureOf(many) == manyFirst);
	many[30'000].Tint.R = 0.5f;
	CHECK(engine::scene::SignatureOf(many) != manyFirst);

	// The renderer folds its own terms on top, so mixing is an ordered fold
	// rather than a reset.
	const uint64_t base = engine::scene::SignatureOf({});
	CHECK(engine::scene::MixSignature(base, 1u) != base);
	CHECK(engine::scene::MixSignature(base, 1u) != engine::scene::MixSignature(base, 2u));
	CHECK(
		engine::scene::MixSignature(engine::scene::MixSignature(base, 1u), 2u) !=
		engine::scene::MixSignature(engine::scene::MixSignature(base, 2u), 1u)
	);

	// Where zero means none, only zero moves: two flags that differ in the lowest bit of the
	// last word stay two signatures.
	CHECK(engine::scene::NonzeroSignature(0) != 0);
	for (uint64_t word = 0; word < 16; word += 2)
		CHECK(
			engine::scene::NonzeroSignature(engine::scene::MixSignature(base, word)) !=
			engine::scene::NonzeroSignature(engine::scene::MixSignature(base, word + 1))
		);
}

TEST_CASE("every field a surface can see moves the signature", "[scene][drawinstance]") {
	// A signature that missed `Tint` would hold a mirror's image through a
	// recolour, and nothing else in the frame would look wrong.
	const DrawInstance base;
	const uint64_t unchanged = engine::scene::SignatureOf(std::span(&base, 1));

	auto moved = [&](auto edit) {
		DrawInstance instance = base;
		edit(instance);
		return engine::scene::SignatureOf(std::span(&instance, 1));
	};

	CHECK(moved([](DrawInstance &i) { i.Frame = CFrame(Vector3(0.0f, 0.0f, 1.0f)); }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.HalfExtent = Vector3(1.0f, 0.5f, 0.5f); }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.Tint = engine::core::Color3{1.0f, 1.0f, 0.0f}; }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.Transparency = 0.5f; }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.Mesh = Name("drawinstance_test.Other"); }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.Texture = Name("drawinstance_test.Steel"); }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.NormalMap = Name("drawinstance_test.Normal"); }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.RoughnessMap = Name("drawinstance_test.Roughness"); }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.OcclusionMap = Name("drawinstance_test.Occlusion"); }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.HeightMap = Name("drawinstance_test.Height"); }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.MetalnessMap = Name("drawinstance_test.Metalness"); }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.EmissiveMap = Name("drawinstance_test.Emissive"); }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.ScatterMap = Name("drawinstance_test.Scatter"); }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.Scattering = 0.5f; }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.Sparkle = 0.5f; }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.SparkleGrains = 900.0f; }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.AlphaCutoff = 0.25f; }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.Alpha = engine::scene::AlphaMode::Transparency; }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.Shader = Name("drawinstance_test.Shader"); }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.Surface = 0; }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.CastShadow = false; }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.SkinFirst = 1; }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.SkinCount = 1; }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.ObjectLabel = 1; }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.LodMeshes[0] = Name("drawinstance_test.Lod"); }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.LodBillboard = Name("drawinstance_test.Impostor"); }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.LodRatios[0] = 0.25f; }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.LodMinimumDistances[0] = 20.0f; }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.LodTargetQuadArea = 8.0f; }) != unchanged);
	CHECK(moved([](DrawInstance &i) {
			  i.LodStrategyMode = engine::scene::LodStrategy::Decimated;
		  }) != unchanged);
	CHECK(moved([](DrawInstance &i) { i.LodLevels = 2; }) != unchanged);

	// A rotation with the same position, because a position-only hash would
	// miss the quaternion, and a mirror on a turntable would expose it.
	CHECK(moved([](DrawInstance &i) { i.Frame = CFrame::Angles(0.0f, 1.0f, 0.0f); }) != unchanged);

	// The surface slot is hashed at its full width, not as a byte.
	DrawInstance wide;
	wide.Surface = 0;
	const uint64_t zero = engine::scene::SignatureOf(std::span(&wide, 1));
	wide.Surface = 256;
	CHECK(engine::scene::SignatureOf(std::span(&wide, 1)) != zero);
	wide.Surface = 255;
	const uint64_t positive = engine::scene::SignatureOf(std::span(&wide, 1));
	wide.Surface = -1;
	CHECK(engine::scene::SignatureOf(std::span(&wide, 1)) != positive);
}

// --- what is ready to be drawn --------------------------------------------------
//
// The rule that decides whether a mesh part appears at all lives here rather
// than in the renderer, because the renderer is the one module a test cannot
// exercise.

TEST_CASE("KeepLoaded draws only what has arrived, and an unnamed mesh always", "[scene][drawinstance]") {
	const Name loaded("tree.amesh");
	const Name missing("rock.amesh");

	std::vector<DrawInstance> instances(4);
	instances[0].Mesh = missing;
	instances[1].Mesh = loaded;
	// No mesh named at all is an ordinary `Part`, kept because the default cube
	// is what a part is rather than a stand-in for something not yet loaded.
	instances[2].Mesh = Name{};
	instances[3].Mesh = missing;

	std::vector<DrawInstance> drawable;
	const std::array<uint32_t, 4> marked{0, 2, 3, 99};
	std::vector<uint32_t> retained{42};
	engine::scene::KeepLoaded(
		instances,
		[&loaded](const DrawInstance &row) { return row.Mesh == loaded; },
		drawable,
		marked,
		&retained
	);

	// Which two survived, not only how many.
	REQUIRE(drawable.size() == 2);
	CHECK(retained == std::vector<uint32_t>{1});
	CHECK(drawable[0].Mesh == loaded);
	CHECK_FALSE(drawable[1].Mesh.IsValid());

	engine::scene::KeepLoaded({}, [](const DrawInstance &) { return false; }, drawable, marked, &retained);
	CHECK(drawable.empty());
	CHECK(retained.empty());

	// Residency is asked per source world, so one mesh can be loaded in one
	// world and pending in another.
	const Name loadedWorld("loaded.world");
	std::array<DrawInstance, 2> worlds;
	worlds[0].Mesh = worlds[1].Mesh = loaded;
	worlds[0].SourceWorld = loadedWorld;
	worlds[1].SourceWorld = Name("pending.world");
	engine::scene::KeepLoaded(
		worlds, [&](const DrawInstance &row) { return row.SourceWorld == loadedWorld; }, drawable
	);
	REQUIRE(drawable.size() == 1);
	CHECK(drawable[0].SourceWorld == loadedWorld);

	// A mesh arriving makes its parts appear with nothing else changing, and
	// the buffer is cleared and refilled rather than rebuilt, since this runs
	// once a frame over every drawable.
	std::vector<DrawInstance> forest(64);
	for (DrawInstance &instance : forest) {
		instance.Mesh = loaded;
	}
	engine::scene::KeepLoaded(forest, [](const DrawInstance &) { return true; }, drawable);
	const size_t capacity = drawable.capacity();
	REQUIRE(drawable.size() == 64);

	engine::scene::KeepLoaded(forest, [](const DrawInstance &) { return false; }, drawable);
	CHECK(drawable.empty());
	CHECK(drawable.capacity() == capacity);

	engine::scene::KeepLoaded(forest, [](const DrawInstance &) { return true; }, drawable);
	CHECK(drawable.size() == 64);
	CHECK(drawable.capacity() == capacity);
}
