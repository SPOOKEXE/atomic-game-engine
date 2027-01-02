#include <engine/core/Name.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <random>
#include <resources/InstanceResidency.hpp>
#include <set>
#include <vector>

TEST_SUITE_ID("engine.render.instanceresidency")

using engine::core::Name;
using engine::render::GpuInstance;
using engine::render::InstanceKey;
using engine::render::InstanceResidency;
using engine::render::InstanceUploadRange;
using engine::render::MeshEntry;
using engine::render::ToGpu;
using engine::scene::DrawInstance;

namespace {
	GpuInstance Row(float x) {
		GpuInstance row;
		row.Position.x = x;
		return row;
	}

	InstanceKey Key(uint64_t source, uint64_t variant = 0) {
		return InstanceKey{Name("residency.world"), source, variant, 0};
	}
}

TEST_CASE("an exact source row reuses its slot until a packing input changes", "[render][residency]") {
	InstanceResidency rows;
	DrawInstance source;
	source.Source = 1;
	MeshEntry mesh;

	rows.BeginFrame();
	const uint32_t original = rows.Upsert(Key(1), ToGpu(source, mesh), source, mesh);
	rows.EndFrame();
	rows.AcknowledgeDirty();
	const uint32_t written = rows.WritesOf(original);
	CHECK(written != 0);
	CHECK(rows.WritesOf(original + 1) == 0);

	rows.BeginFrame();
	uint32_t slot = 0;
	CHECK(rows.Reuse(Key(1), source, mesh, slot));
	rows.EndFrame();
	CHECK(slot == original);
	CHECK(rows.DirtyCount() == 0);

	// Metadata the packed row does not hold reuses the row.
	rows.BeginFrame();
	source.Texture = Name("changed.texture");
	CHECK(rows.Reuse(Key(1), source, mesh, slot));
	rows.EndFrame();
	CHECK(slot == original);
	CHECK(rows.DirtyCount() == 0);

	CHECK(rows.WritesOf(original) == written);

	// Each source, mesh, feature and label input invalidates exact reuse and
	// dirties exactly the one row.
	rows.BeginFrame();
	source.Frame.Position.X = 4.0f;
	CHECK_FALSE(rows.Reuse(Key(1), source, mesh, slot));
	CHECK(rows.Upsert(Key(1), ToGpu(source, mesh), source, mesh) == original);
	rows.EndFrame();
	CHECK(rows.DirtyCount() == 1);
	CHECK(rows.WritesOf(original) != written);
	rows.AcknowledgeDirty();

	rows.BeginFrame();
	mesh.Extent.X = 2.0f;
	CHECK_FALSE(rows.Reuse(Key(1), source, mesh, slot));
	CHECK(rows.Upsert(Key(1), ToGpu(source, mesh), source, mesh) == original);
	rows.EndFrame();
	CHECK(rows.DirtyCount() == 1);
	rows.AcknowledgeDirty();

	rows.BeginFrame();
	source.RenderFeatures.Enable = engine::scene::FeatureBit(engine::scene::RenderFeature::PostProcessing);
	CHECK_FALSE(rows.Reuse(Key(1), source, mesh, slot));
	CHECK(rows.Upsert(Key(1), ToGpu(source, mesh), source, mesh) == original);
	rows.EndFrame();
	CHECK(rows.DirtyCount() == 1);
	CHECK(
		rows.Row(original).FeatureEnable ==
		engine::scene::FeatureBit(engine::scene::RenderFeature::PostProcessing)
	);
	rows.AcknowledgeDirty();

	rows.BeginFrame();
	source.ObjectLabel = 2;
	CHECK_FALSE(rows.Reuse(Key(1), source, mesh, slot));
	CHECK(rows.UpsertSlot(original, Key(1), ToGpu(source, mesh), source, mesh) == original);
	rows.EndFrame();
	CHECK(rows.DirtyCount() == 1);
	CHECK(rows.Row(original).ObjectLabel == 2);
	rows.AcknowledgeDirty();

	// A retained slot updates without changing resident identity.
	rows.BeginFrame();
	source.Frame.Position.X = 3.0f;
	CHECK_FALSE(rows.ProbeSlot(original, Key(1), source, mesh));
	CHECK(rows.UpsertSlot(original, Key(1), ToGpu(source, mesh), source, mesh) == original);
	rows.EndFrame();
	CHECK(rows.LiveCount() == 1);
	CHECK(rows.DirtyCount() == 1);
	CHECK(rows.Row(original).Position.x == 3.0f);
	rows.AcknowledgeDirty();

	// Probing an absent source does not touch the resident row, so it retires.
	rows.BeginFrame();
	CHECK_FALSE(rows.Probe(Key(2), source, mesh, slot));
	rows.EndFrame();
	CHECK(rows.LiveCount() == 0);
}
TEST_CASE("residency records mesh rows and staged deltas separately", "[render][residency]") {
	InstanceResidency rows;
	DrawInstance firstSource;
	firstSource.Source = 1;
	firstSource.Mesh = Name("content/first.amesh");
	DrawInstance secondSource;
	secondSource.Source = 2;
	secondSource.Mesh = Name("content/second.amesh");
	MeshEntry mesh;

	rows.BeginFrame();
	rows.Upsert(Key(1), ToGpu(firstSource, mesh), firstSource, mesh);
	rows.Upsert(Key(2), ToGpu(secondSource, mesh), secondSource, mesh);
	rows.EndFrame();
	rows.AcknowledgeDirty();

	const std::vector<engine::render::AssetInstanceRows> staged = rows.AssetRows();
	REQUIRE(staged.size() == 2);
	for (const engine::render::AssetInstanceRows &entry : staged) {
		CHECK(entry.Resident == 1);
		CHECK(entry.Staged == 1);
	}

	rows.BeginFrame();
	rows.Upsert(Key(1), ToGpu(firstSource, mesh), firstSource, mesh);
	rows.Upsert(Key(2), ToGpu(secondSource, mesh), secondSource, mesh);
	rows.EndFrame();
	rows.AcknowledgeDirty();

	const std::vector<engine::render::AssetInstanceRows> steady = rows.AssetRows();
	REQUIRE(steady.size() == 2);
	for (const engine::render::AssetInstanceRows &entry : steady) {
		CHECK(entry.Resident == 1);
		CHECK(entry.Staged == 0);
	}
}

TEST_CASE("a stale retained slot falls back to stable-key lookup", "[render][residency]") {
	InstanceResidency rows;
	DrawInstance source;
	MeshEntry mesh;

	rows.BeginFrame();
	const uint32_t first = rows.Upsert(Key(1), ToGpu(source, mesh), source, mesh);
	const uint32_t second = rows.Upsert(Key(2), ToGpu(source, mesh), source, mesh);
	rows.EndFrame();
	rows.AcknowledgeDirty();

	rows.BeginFrame();
	CHECK_FALSE(rows.ProbeSlot(first, Key(2), source, mesh));
	CHECK(rows.UpsertSlot(first, Key(2), ToGpu(source, mesh), source, mesh) == second);
	rows.EndFrame();
	CHECK(rows.LiveCount() == 1);
}

TEST_CASE("resident slots stay put while their rows change and membership moves", "[render][residency]") {
	InstanceResidency rows;
	rows.BeginFrame();
	const uint32_t first = rows.Upsert(Key(1), Row(1.0f));
	const uint32_t second = rows.Upsert(Key(2), Row(2.0f));
	const uint32_t last = rows.Upsert(Key(3), Row(3.0f));
	rows.EndFrame();
	REQUIRE(rows.DirtyCount() == 3);
	REQUIRE(rows.PackedRows().size() == rows.SlotCount());
	CHECK(&rows.Row(first) == rows.PackedRows().data() + first);
	CHECK(&rows.Row(last) == rows.PackedRows().data() + last);

	// Reordering keeps resident slots and only changes indices.
	rows.BeginFrame();
	CHECK(rows.Upsert(Key(3), Row(3.0f)) == last);
	CHECK(rows.Upsert(Key(2), Row(2.0f)) == second);
	CHECK(rows.Upsert(Key(1), Row(1.0f)) == first);
	rows.EndFrame();
	CHECK(rows.DirtyCount() == 0);

	// One changed entity dirties one row.
	rows.BeginFrame();
	rows.Upsert(Key(1), Row(1.0f));
	rows.Upsert(Key(2), Row(3.0f));
	rows.Upsert(Key(3), Row(3.0f));
	rows.EndFrame();
	REQUIRE(rows.DirtyCount() == 1);
	REQUIRE(rows.DirtyRanges().size() == 1);
	CHECK(rows.DirtyRanges()[0].First == second);
	CHECK(rows.DirtyRanges()[0].Count == 1);
	rows.AcknowledgeDirty();

	// Separated edits keep their narrow upload ranges.
	rows.BeginFrame();
	rows.Upsert(Key(1), Row(4.0f));
	rows.Upsert(Key(2), Row(3.0f));
	rows.Upsert(Key(3), Row(5.0f));
	rows.EndFrame();
	std::span<const InstanceUploadRange> ranges = rows.DirtyRanges();
	REQUIRE(ranges.size() == 2);
	CHECK(ranges[0].First == first);
	CHECK(ranges[0].Count == 1);
	CHECK(ranges[1].First == last);
	CHECK(ranges[1].Count == 1);
	rows.AcknowledgeDirty();

	// Marking every row dirty rebuilds a replaced device buffer.
	rows.BeginFrame();
	rows.Upsert(Key(1), Row(4.0f));
	rows.Upsert(Key(2), Row(3.0f));
	rows.Upsert(Key(3), Row(5.0f));
	rows.MarkAllDirty();
	rows.EndFrame();
	CHECK(rows.DirtyCount() == 3);
	rows.AcknowledgeDirty();

	// A removed row does not shift the survivors, and a new row takes its slot.
	rows.BeginFrame();
	CHECK(rows.Upsert(Key(3), Row(5.0f)) == last);
	CHECK(rows.Upsert(Key(1), Row(4.0f)) == first);
	rows.EndFrame();
	CHECK(rows.LiveCount() == 2);
	CHECK(rows.DirtyCount() == 0);
	rows.BeginFrame();
	CHECK(rows.Upsert(Key(1), Row(4.0f)) == first);
	CHECK(rows.Upsert(Key(3), Row(5.0f)) == last);
	CHECK(rows.Upsert(Key(4), Row(4.0f)) == second);
	rows.EndFrame();
	CHECK(rows.DirtyCount() == 1);

	// World and synthetic variant are part of row identity.
	rows.BeginFrame();
	const uint32_t original = rows.Upsert(Key(1), Row(4.0f));
	const uint32_t portalHalf = rows.Upsert(Key(1, 7), Row(2.0f));
	const uint32_t otherWorld = rows.Upsert(InstanceKey{Name("residency.other"), 1, 0, 0}, Row(3.0f));
	rows.EndFrame();
	CHECK(original == first);
	CHECK(original != portalHalf);
	CHECK(original != otherWorld);
	CHECK(portalHalf != otherWorld);
}
TEST_CASE(
	"cameras in one renderer frame share residency until the next frame retires", "[render][residency]"
) {
	InstanceResidency rows;
	rows.BeginFrame(1);
	const uint32_t first = rows.Upsert(Key(1), Row(1.0f));
	REQUIRE(rows.DirtyCount() == 1);
	rows.AcknowledgeDirty();

	// A second camera in the same frame sees the first row and contributes a
	// second one. It does not reopen the residency frame or redirty the first.
	rows.BeginFrame(1);
	CHECK(rows.Upsert(Key(1), Row(1.0f)) == first);
	const uint32_t second = rows.Upsert(Key(2), Row(2.0f));
	CHECK(rows.DirtyCount() == 1);
	rows.AcknowledgeDirty();

	rows.BeginFrame(2);
	CHECK(rows.Upsert(Key(2), Row(2.0f)) == second);
	CHECK(rows.Upsert(Key(1), Row(1.0f)) == first);
	CHECK(rows.LiveCount() == 2);
	CHECK(rows.DirtyCount() == 0);

	rows.BeginFrame(3);
	rows.Upsert(Key(1), Row(1.0f));
	CHECK(rows.LiveCount() == 2);

	// Retirement happens when the next renderer frame proves the row was absent
	// from every camera in frame three.
	rows.BeginFrame(4);
	CHECK(rows.LiveCount() == 1);
	CHECK(rows.PackedRows().size() == 1);
}
TEST_CASE("materialized upload ranges follow later camera edits and resets", "[render][residency]") {
	InstanceResidency rows;
	rows.BeginFrame(1);
	for (uint64_t source = 1; source <= 4; source++)
		rows.Upsert(Key(source), Row(1.0f));
	REQUIRE(rows.DirtyRanges().size() == 1);
	CHECK(rows.DirtyRanges()[0].Count == 4);
	rows.AcknowledgeDirty();
	CHECK(rows.DirtyRanges().empty());

	rows.Upsert(Key(1), Row(2.0f));
	REQUIRE(rows.DirtyRanges().size() == 1);
	CHECK(rows.DirtyRanges()[0].Count == 1);
	rows.BeginFrame(1);
	rows.Upsert(Key(4), Row(2.0f));
	REQUIRE(rows.DirtyRanges().size() == 2);
	CHECK(rows.DirtyRanges()[1].First == 3);
	rows.Upsert(Key(2), Row(2.0f));
	REQUIRE(rows.DirtyRanges().size() == 2);
	CHECK(rows.DirtyRanges()[0].Count == 2);
	rows.Upsert(Key(3), Row(2.0f));
	REQUIRE(rows.DirtyRanges().size() == 1);
	CHECK(rows.DirtyRanges()[0].Count == 4);
	rows.Upsert(Key(3), Row(3.0f));
	CHECK(rows.DirtyRanges()[0].Count == 4);
	rows.AcknowledgeDirty();
	CHECK(rows.DirtyRanges().empty());
	rows.MarkAllDirty();
	REQUIRE(rows.DirtyRanges().size() == 1);
	CHECK(rows.DirtyRanges()[0].Count == 4);
	rows.BeginFrame();
	CHECK(rows.DirtyRanges().empty());
}

TEST_CASE("upload ranges cover the written rows, few or many of them", "[render][residency]") {
	constexpr uint32_t ROWS = 3000;
	InstanceResidency rows;
	std::vector<float> at(ROWS, 1.0f);
	const auto pack = [&](uint32_t row) { return rows.Upsert(Key(row + 1), Row(at[row])); };
	rows.BeginFrame(1);
	for (uint32_t row = 0; row < ROWS; row++)
		REQUIRE(pack(row) == row);
	rows.AcknowledgeDirty();
	uint32_t random = 11;
	for (const uint32_t each : {2000u, 300u, 40u, 5u, 2u, 1u}) {
		std::vector<uint8_t> written(ROWS, 0);
		// From the back, so that they do not come in the order of their slots.
		for (uint32_t row = ROWS; row-- > 0;) {
			random = random * 1664525u + 1013904223u;
			if ((random >> 8) % each != 0) continue;
			at[row] += 1.0f;
			written[row] = 1;
			pack(row);
		}
		std::vector<uint8_t> covered(ROWS, 0);
		uint32_t behind = 0;
		for (const InstanceUploadRange &range : rows.DirtyRanges()) {
			// Apart from the one before it, or they would be one.
			REQUIRE((range.First > behind || behind == 0));
			REQUIRE(range.Count > 0);
			behind = range.First + range.Count;
			REQUIRE(behind <= ROWS);
			std::fill_n(covered.begin() + range.First, range.Count, uint8_t{1});
		}
		CHECK(covered == written);
		CHECK(rows.DirtyCount() == uint32_t(std::ranges::count(written, 1)));
		rows.AcknowledgeDirty();
	}
}

TEST_CASE("materialized upload ranges remove retired rows before slot reuse", "[render][residency]") {
	InstanceResidency rows;
	rows.BeginFrame(1);
	const uint32_t first = rows.Upsert(Key(1), Row(1.0f));
	rows.Upsert(Key(2), Row(2.0f));
	rows.Upsert(Key(3), Row(3.0f));
	REQUIRE(rows.DirtyRanges().size() == 1);
	CHECK(rows.DirtyRanges()[0].Count == 3);
	rows.BeginFrame(2);
	rows.Touch(first);
	rows.BeginFrame(3);
	REQUIRE(rows.DirtyRanges().size() == 1);
	CHECK(rows.DirtyRanges()[0].First == first);
	CHECK(rows.DirtyRanges()[0].Count == 1);
	CHECK(rows.PackedRows().size() == 1);
	rows.Touch(first);
	CHECK(rows.Upsert(Key(4), Row(4.0f)) == 1);
	CHECK(rows.DirtyRanges()[0].Count == 2);
	rows.BeginFrame(4);
	rows.BeginFrame(5);
	CHECK(rows.DirtyRanges().empty());
	CHECK(rows.DirtyRanges().empty());
}

TEST_CASE("prefix eligibility retains every unacknowledged tail edit", "[render][residency]") {
	InstanceResidency rows;
	auto first = Row(1);
	auto second = Row(2);
	rows.BeginFrame(1);
	rows.Upsert(Key(1), first);
	rows.Upsert(Key(2), second);
	CHECK_FALSE(rows.PrefixesOnly());
	rows.AcknowledgeDirty();

	rows.BeginFrame(2);
	first.Position.x = 3;
	rows.Upsert(Key(1), first);
	CHECK(rows.PrefixesOnly());
	second.Scale.y = 2;
	rows.Upsert(Key(2), second);
	CHECK_FALSE(rows.PrefixesOnly());
	second.Scale.y = 1;
	rows.Upsert(Key(2), second);
	first.Position.x = 4;
	rows.Upsert(Key(1), first);
	rows.BeginFrame(2);
	CHECK_FALSE(rows.PrefixesOnly());
	rows.AcknowledgeDirty();

	first.Rotation.Words[0] = 1;
	rows.Upsert(Key(1), first);
	CHECK(rows.PrefixesOnly());
	rows.MarkAllDirty();
	CHECK_FALSE(rows.PrefixesOnly());
	rows.AcknowledgeDirty();
	first.Position.x = 5;
	rows.Upsert(Key(1), first);
	CHECK(rows.PrefixesOnly());
}

TEST_CASE("new and recycled resident slots require complete rows", "[render][residency]") {
	InstanceResidency rows;
	rows.BeginFrame();
	const uint32_t original = rows.Upsert(Key(1), Row(1));
	rows.EndFrame();
	rows.AcknowledgeDirty();
	rows.BeginFrame();
	rows.Upsert(Key(1), Row(2));
	CHECK(rows.PrefixesOnly());
	rows.Upsert(Key(2), Row(3));
	CHECK_FALSE(rows.PrefixesOnly());
	rows.EndFrame();
	rows.AcknowledgeDirty();
	rows.BeginFrame();
	rows.EndFrame();
	rows.BeginFrame();
	CHECK(rows.Upsert(Key(3), Row(4)) == original);
	CHECK_FALSE(rows.PrefixesOnly());
}

TEST_CASE("a release changes the generation that vouches for retained slots", "[render][residency]") {
	InstanceResidency rows;
	InstanceResidency other;
	CHECK(rows.Generation() != other.Generation());

	rows.BeginFrame(1);
	const uint32_t first = rows.Upsert(Key(1), Row(1));
	const uint32_t second = rows.Upsert(Key(2), Row(2));
	const uint64_t recorded = rows.Generation();
	CHECK(rows.Holds(first, Key(1)));
	CHECK(rows.Holds(second, Key(2)));

	// A frame that sees every row releases nothing.
	rows.BeginFrame(2);
	rows.Touch(first);
	rows.Touch(second);
	rows.BeginFrame(3);
	CHECK(rows.Generation() == recorded);

	// A frame that misses the tail row frees it and shrinks the table, so a
	// slot retained from before is past the end.
	rows.Touch(first);
	rows.BeginFrame(4);
	CHECK(rows.Generation() != recorded);
	CHECK(rows.Holds(first, Key(1)));
	CHECK_FALSE(rows.Holds(second, Key(2)));
	CHECK(second >= rows.SlotCount());
}

TEST_CASE("a parallel refresh of held slots matches serial updates", "[render][residency]") {
	InstanceResidency rows;
	DrawInstance moving;
	DrawInstance still;
	MeshEntry mesh;

	rows.BeginFrame();
	const uint32_t first = rows.Upsert(Key(1), ToGpu(moving, mesh), moving, mesh);
	const uint32_t second = rows.Upsert(Key(2), ToGpu(still, mesh), still, mesh);
	const uint32_t third = rows.Upsert(Key(3), ToGpu(still, mesh), still, mesh);
	rows.EndFrame();
	rows.AcknowledgeDirty();

	rows.BeginFrame();
	moving.Frame.Position.X = 4.0f;
	rows.BeginClaims();
	CHECK(rows.ClaimHeld(first));
	CHECK(rows.ClaimHeld(second));
	// A slot two rows name is claimed once; the second row finishes serially.
	CHECK_FALSE(rows.ClaimHeld(second));
	CHECK_FALSE(rows.ClaimHeld(rows.SlotCount()));

	const auto passes = rows.HeldPasses(2);
	rows.RefreshHeld(first, ToGpu(moving, mesh), moving, mesh, passes[0]);
	rows.TouchHeld(second, passes[1]);
	for (InstanceResidency::HeldPass &pass : passes) {
		rows.MergeHeld(pass);
	}
	CHECK(rows.Row(first).Position.x == 4.0f);
	CHECK(rows.ProbeSlot(first, Key(1), moving, mesh));
	CHECK(rows.DirtyCount() == 1);
	CHECK(rows.PrefixesOnly());
	const auto ranges = rows.DirtyRanges();
	REQUIRE(ranges.size() == 1);
	CHECK(ranges[0].First == first);
	CHECK(ranges[0].Count == 1);

	// Both refreshed rows count as seen, so only the untouched one is released.
	rows.EndFrame();
	CHECK(rows.LiveCount() == 2);
	CHECK(rows.Holds(first, Key(1)));
	CHECK(rows.Holds(second, Key(2)));
	CHECK_FALSE(rows.Holds(third, Key(3)));
}

TEST_CASE("touching a whole view keeps its rows and releases what it left out", "[render][residency]") {
	InstanceResidency rows;
	std::vector<uint32_t> slots;
	uint64_t covered = 0;
	rows.BeginFrame(1);
	for (uint64_t source = 1; source <= 4; source++)
		slots.push_back(rows.Upsert(Key(source), Row(static_cast<float>(source))));

	const auto view = [&](uint64_t frame) {
		rows.BeginFrame(frame);
		rows.TouchAll(slots, rows.SeenNone(), covered);
	};
	view(2);
	CHECK(covered != 0);
	const uint64_t remembered = covered;
	const uint64_t generation = rows.Generation();
	for (uint64_t frame = 3; frame < 6; frame++)
		view(frame);
	CHECK(covered == remembered);
	CHECK(rows.LiveCount() == 4);
	CHECK(rows.Generation() == generation);

	// A row another view added is not this view's, so it goes once nobody shows it.
	rows.Upsert(Key(9), Row(9.0f));
	view(6);
	CHECK(rows.LiveCount() == 5);
	CHECK(covered == 0);
	view(7);
	CHECK(rows.LiveCount() == 4);
	CHECK(rows.Holds(slots[0], Key(1)));
	view(8);
	CHECK(rows.LiveCount() == 4);
	CHECK(covered != 0);

	// A slot the view no longer has, of which the caller tells by setting `covered` back.
	slots.pop_back();
	covered = 0;
	view(9);
	CHECK(covered == 0);
	view(10);
	CHECK(rows.LiveCount() == 3);
	CHECK(covered != 0);

	// A second view of the frame that shows only some rows does not pass for all of them.
	const std::vector<uint32_t> few{slots[0]};
	uint64_t coveredFew = 0;
	rows.TouchAll(few, rows.SeenNone(), coveredFew);
	CHECK(coveredFew == 0);
	rows.BeginFrame(11);
	rows.TouchAll(few, rows.SeenNone(), coveredFew);
	CHECK(coveredFew == 0);
	rows.BeginFrame(12);
	CHECK(rows.LiveCount() == 1);
	CHECK(rows.Holds(slots[0], Key(1)));

	// What one table was covered by says nothing about another.
	InstanceResidency other;
	other.BeginFrame(1);
	const std::vector<uint32_t> theirs{other.Upsert(Key(1), Row(1.0f)), other.Upsert(Key(2), Row(2.0f))};
	uint64_t mixed = remembered;
	other.BeginFrame(2);
	other.TouchAll(few, other.SeenNone(), mixed);
	other.BeginFrame(3);
	CHECK(other.LiveCount() == 1);
}

TEST_CASE("views that let go of rows keep the ones a walk over all keeps", "[render][residency]") {
	// Rows come and go in two views of one table, of which the second one is not always drawn.
	// Each frame has what was shown in it, no more and no less.
	std::mt19937 random(7);
	for (const bool second : {false, true}) {
		InstanceResidency rows;
		struct View {
			std::map<uint64_t, uint32_t> Slots;
			uint64_t Covered = 0;
			uint64_t Generation = 0;
			bool Drawn = false;
		};
		std::array<View, 2> views;
		uint64_t frame = 1;
		size_t named = 0;
		rows.BeginFrame(frame);
		for (int step = 0; step < 1500; step++) {
			CAPTURE(second, step);
			std::set<uint64_t> shown;
			for (size_t at = 0; at < views.size(); at++) {
				View &view = views[at];
				view.Drawn = at == 0 || (second && random() % 3 != 0);
				if (!view.Drawn) continue;
				const bool alone = rows.SeenNone();
				// What a view knows of its slots, by the few that went since or by all of them.
				bool remade = false;
				if (view.Generation != rows.Generation()) {
					const bool held = std::ranges::all_of(view.Slots, [&](const auto &row) {
						return rows.Holds(row.second, Key(row.first));
					});
					if (const auto released = rows.ReleasedSince(view.Generation)) {
						const bool free = std::ranges::none_of(view.Slots, [&](const auto &row) {
							return std::ranges::find(*released, row.second) != released->end();
						});
						CHECK(free == held);
					}
					if (!held) {
						remade = true;
						view.Covered = 0;
						for (auto &[source, slot] : view.Slots)
							slot = rows.Upsert(Key(source), Row(float(source)));
					}
				}
				const bool covers = rows.Covers(view.Covered);
				std::vector<uint32_t> left;
				std::set<uint64_t> edited;
				const size_t edits = remade ? 0 : random() % 4;
				for (size_t edit = 0; edit < edits; edit++) {
					const uint64_t source = 1 + random() % 40;
					if (!edited.insert(source).second) continue;
					if (const auto held = view.Slots.find(source); held != view.Slots.end()) {
						left.push_back(held->second);
						view.Slots.erase(held);
					} else
						view.Slots[source] = rows.Upsert(Key(source), Row(float(source)));
				}
				if (covers) {
					rows.TouchAllBut(left, view.Covered);
					named += left.size();
				} else {
					std::vector<uint32_t> slots;
					for (const auto &[source, slot] : view.Slots)
						slots.push_back(slot);
					if (edits != 0) view.Covered = 0;
					rows.TouchAll(slots, alone, view.Covered);
				}
				view.Generation = rows.Generation();
				for (const auto &[source, slot] : view.Slots)
					shown.insert(source);
			}
			rows.BeginFrame(++frame);
			REQUIRE(rows.LiveCount() == shown.size());
			for (const View &view : views)
				for (const auto &[source, slot] : view.Slots)
					REQUIRE((!view.Drawn || rows.KeyOf(slot) == Key(source)));
		}
		// Without that the rest says nothing about `TouchAllBut`.
		CHECK(named > 50);
	}
}
