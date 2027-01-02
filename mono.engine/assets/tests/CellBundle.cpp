#include <engine/assets/CellBundle.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <functional>
#include <limits>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.assets.cellbundle")
TEST_DEPENDS("engine.assets.contenthash")

using namespace engine;
using assets::CellBundle;
using assets::CellBundleStatus;

namespace {
	constexpr size_t CELL_PAYLOAD = 16 + assets::ContentHash::BYTES;

	CellBundle Town() {
		CellBundle bundle;
		bundle.Cell = "Town/cell/-1/0/2";
		bundle.Coordinate = {-1, 0, 2};
		bundle.CellSize = {64.0f, 32.0f, 64.0f};
		bundle.DocumentVersion = 7;
		bundle.EntityCount = 3;
		bundle.RequiredCells = {"Town/cell/0/0/2", "Town/cell/1/0/2"};
		bundle.Assets = {
			{"mesh/house.amesh",
			 assets::Hasher::Of(std::as_bytes(std::span("house", 5))),
			 assets::CellDependencyClass::FirstFrame},
			{"sound/bell.ogg", {}, assets::CellDependencyClass::Optional}
		};
		bundle.Roots = {{1, "Workspace/House", "Workspace", 4, {-1, 0, 2}, {0, 0, 2}}};
		bundle.Anchors = {{2, "Workspace/House/Door"}};
		bundle.References = {{3, "Target", "", "Workspace/Gate"}, {3, "Leaf", "Hinge", "Workspace/Gate"}};
		bundle.Document = "<Forest>\xC3\xA9</Forest>";
		return bundle;
	}

	// The same cell, baked while the world's origin was elsewhere.
	CellBundle FarTown() {
		CellBundle bundle = Town();
		bundle.Origin = {1'048'576.0, 0.0, -4'096.0};
		return bundle;
	}

	std::vector<std::byte> Encoded(CellBundle bundle) {
		bundle.Sort();
		core::ByteWriter writer;
		REQUIRE(CellBundle::Write(writer, bundle));
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}

	// The payload behind a header that matches it, for reaching a field a writer
	// would never produce.
	std::vector<std::byte> Sealed(std::span<const std::byte> payload, uint16_t version) {
		core::ByteWriter writer;
		writer.WriteUInt32(CellBundle::MAGIC);
		writer.WriteUInt16(version);
		writer.WriteUInt16(0);
		writer.WriteUInt64(payload.size());
		const assets::ContentHash root = assets::Hasher::Of(payload);
		writer.WriteRaw(root.Digest.data(), root.Digest.size());
		writer.WriteRaw(payload.data(), payload.size());
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}

	// Reads into a filled bundle and fails if a refusal touched it.
	CellBundleStatus ReadInto(std::span<const std::byte> bytes) {
		const CellBundle before = Town();
		CellBundle out = before;
		const CellBundleStatus status = CellBundle::Read(bytes, out);
		if (status != CellBundleStatus::Ok) CHECK(out == before);
		return status;
	}
}

TEST_CASE("a cell bundle has one encoding and comes back whole", "[assets][cell]") {
	CellBundle town = Town();
	town.Sort();
	const std::vector<std::byte> bytes = Encoded(town);
	CellBundle read;
	REQUIRE(CellBundle::Read(bytes, read) == CellBundleStatus::Ok);
	CHECK(read == town);
	CHECK(Encoded(read) == bytes);

	// Discovery order is not part of the cell.
	CellBundle shuffled = Town();
	std::swap(shuffled.Assets[0], shuffled.Assets[1]);
	std::swap(shuffled.RequiredCells[0], shuffled.RequiredCells[1]);
	std::swap(shuffled.References[0], shuffled.References[1]);
	core::ByteWriter refused;
	CHECK_FALSE(CellBundle::Write(refused, shuffled));
	CHECK(refused.Size() == 0);
	CHECK(Encoded(shuffled) == bytes);

	// Where it is relative to is written only when that is not the world's
	// zero, so a bake from before there was an origin is this one's bytes.
	CHECK(std::to_integer<int>(bytes[4]) == CellBundle::VERSION_AT_ZERO);
	CellBundle far = FarTown();
	far.Sort();
	const std::vector<std::byte> away = Encoded(far);
	CHECK(std::to_integer<int>(away[4]) == CellBundle::VERSION);
	CHECK(away.size() == bytes.size() + 24);
	REQUIRE(CellBundle::Read(away, read) == CellBundleStatus::Ok);
	CHECK(read == far);
	// Either one's payload under the other's version is another cell or none.
	const auto under = [](std::span<const std::byte> file, uint16_t version) {
		CellBundle out;
		return CellBundle::Read(Sealed(file.subspan(CELL_PAYLOAD), version), out);
	};
	CHECK(under(away, CellBundle::VERSION_AT_ZERO) != CellBundleStatus::Ok);
	CHECK(under(bytes, CellBundle::VERSION) != CellBundleStatus::Ok);

	CHECK(assets::CellBundleName("Town", {-12, 0, 7}) == "cells/Town/-12_0_7.acell");
	CHECK(assets::CellBundleName("../a b", {0, 0, 0}) == "cells/%2E%2E%2Fa%20b/0_0_0.acell");

	// A group region's own cell is off the grid, and nothing else that far is.
	const std::array<int32_t, 3> group{CellBundle::GROUP_AXIS, 3, 0};
	CHECK(assets::CellBundleName("Town", group) == "cells/Town/group_3.acell");

	// A baked one also says which bytes it holds, and is still of the same cell.
	const std::string baked = assets::BakedCellName("Town", {-12, 0, 7}, assets::ContentHash{});
	CHECK(baked == "cells/Town/-12_0_7.0000000000000000.acell");
	CHECK(assets::CellContentPlace(baked) == assets::CellBundleName("Town", {-12, 0, 7}));
	CHECK(
		assets::CellContentPlace("cells/Town/0_0_0.far.0123456789abcdef.amesh") ==
		"cells/Town/0_0_0.far.amesh"
	);
	CHECK(assets::CellContentPlace("cells/Town/0_0_0.far.amesh") == "cells/Town/0_0_0.far.amesh");
	CHECK(assets::CellContentPlace("props/a.0123456789abcdef.amesh").empty());
	CHECK(assets::CellBundleBlock(baked) == "cells/Town/-6_0_3");
	CHECK(
		assets::CellBundleBlock(assets::BakedCellName("Town", group, assets::ContentHash{})) ==
		"cells/Town/group_3"
	);

	// Eight cells are downloaded together, a group alone, and nothing else is a block.
	const auto blockOf = [](const std::array<int32_t, 3> &cell) {
		return assets::CellBundleBlock(assets::CellBundleName("Town", cell));
	};
	CHECK(blockOf({0, 0, 0}) == "cells/Town/0_0_0");
	CHECK(blockOf({1, 1, 1}) == blockOf({0, 0, 0}));
	CHECK(blockOf({-1, 0, 0}) == "cells/Town/-1_0_0");
	CHECK(blockOf({-2, 1, 0}) == blockOf({-1, 0, 0}));
	CHECK(blockOf({2, 0, 0}) != blockOf({0, 0, 0}));
	CHECK(blockOf(group) == "cells/Town/group_3");
	for (const char *name :
		 {"",
		  "0_0_0.acell",
		  "cells/0_0_0.acell",
		  "cells/Town/0_0.acell",
		  "cells/Town/0_0_0_0.acell",
		  "cells/Town/a_0_0.acell",
		  "cells/Town/99999999999_0_0.acell",
		  "cells/Town/0_0_0.12.acell",
		  "cells/Town/0_0_0.00000000000000zz.acell",
		  "cells/Town/0_0_0.amesh"})
		CHECK(assets::CellBundleBlock(name).empty());
	town.Coordinate = group;
	CHECK(town.Validate() == CellBundleStatus::Malformed);
	for (assets::CellRoot &root : town.Roots)
		root.CoverageMinimum = root.CoverageMaximum = group;
	CHECK(town.Validate() == CellBundleStatus::Ok);
	town.Coordinate[1] = 0;
	CHECK(town.Validate() == CellBundleStatus::OverLimit);
}

TEST_CASE("a damaged cell bundle is refused with its reason", "[assets][cell]") {
	const std::vector<std::byte> whole = Encoded(Town());
	for (size_t length = 0; length < whole.size(); ++length)
		REQUIRE(ReadInto(std::span(whole).first(length)) == CellBundleStatus::Malformed);

	std::vector<std::byte> damaged = whole;
	damaged.push_back(std::byte{0});
	CHECK(ReadInto(damaged) == CellBundleStatus::Malformed);
	damaged = whole;
	damaged[4] = std::byte{9};
	CHECK(ReadInto(damaged) == CellBundleStatus::UnsupportedVersion);
	damaged = whole;
	damaged[6] = std::byte{1};
	CHECK(ReadInto(damaged) == CellBundleStatus::Malformed);
	damaged = whole;
	damaged.back() ^= std::byte{1};
	CHECK(ReadInto(damaged) == CellBundleStatus::RootMismatch);

	const std::vector<std::byte> away = Encoded(FarTown());
	for (const auto &[file, version] :
		 {std::pair{&whole, CellBundle::VERSION_AT_ZERO}, std::pair{&away, CellBundle::VERSION}}) {
		CAPTURE(version);
		// Every prefix of the payload behind a header that agrees with it.
		const std::span<const std::byte> payload = std::span(*file).subspan(CELL_PAYLOAD);
		for (size_t length = 0; length < payload.size(); ++length)
			REQUIRE(ReadInto(Sealed(payload.first(length), version)) == CellBundleStatus::Malformed);

		// Every byte of the payload set to each extreme. Nothing may crash, and
		// what is accepted has to be canonical.
		for (size_t index = 0; index < payload.size(); ++index) {
			for (const std::byte value : {std::byte{0}, std::byte{0xFF}}) {
				std::vector<std::byte> hostile(payload.begin(), payload.end());
				hostile[index] = value;
				const std::vector<std::byte> sealed = Sealed(hostile, version);
				CellBundle read;
				if (CellBundle::Read(sealed, read) == CellBundleStatus::Ok) REQUIRE(Encoded(read) == sealed);
			}
		}
	}
}

TEST_CASE("a cell bundle refuses fields past their limits or out of order", "[assets][cell]") {
	using enum CellBundleStatus;
	const struct {
		const char *Name;
		CellBundleStatus Expected;
		std::function<void(CellBundle &)> Break;
	} CASES[] = {
		{"no name", Malformed, [](CellBundle &cell) { cell.Cell.clear(); }},
		{"long name", OverLimit, [](CellBundle &cell) { cell.Cell.assign(1'025, 'a'); }},
		{"invalid UTF-8", Malformed, [](CellBundle &cell) { cell.Cell = "\xC0\x80"; }},
		{"surrogate", Malformed, [](CellBundle &cell) { cell.Cell = "\xED\xA0\x80"; }},
		{"embedded zero", Malformed, [](CellBundle &cell) { cell.Cell = std::string("a\0b", 3); }},
		{"far coordinate", OverLimit, [](CellBundle &cell) { cell.Coordinate[0] = (1 << 20) + 1; }},
		{"NaN size",
		 Malformed,
		 [](CellBundle &cell) { cell.CellSize[1] = std::numeric_limits<float>::quiet_NaN(); }},
		{"origin not a number",
		 Malformed,
		 [](CellBundle &cell) { cell.Origin[2] = std::numeric_limits<double>::quiet_NaN(); }},
		{"origin past the edge", OverLimit, [](CellBundle &cell) { cell.Origin[0] = 1e18; }},
		{"zero size", Malformed, [](CellBundle &cell) { cell.CellSize[1] = 0.0f; }},
		{"too many entities", OverLimit, [](CellBundle &cell) { cell.EntityCount = 65'537; }},
		{"requires itself", Malformed, [](CellBundle &cell) { cell.RequiredCells = {cell.Cell}; }},
		{"too many required", OverLimit, [](CellBundle &cell) { cell.RequiredCells.resize(65); }},
		{"duplicate asset", Malformed, [](CellBundle &cell) { cell.Assets.push_back(cell.Assets.back()); }},
		{"unknown class",
		 Malformed,
		 [](CellBundle &cell) { cell.Assets[0].Class = static_cast<assets::CellDependencyClass>(4); }},
		{"root item zero", Malformed, [](CellBundle &cell) { cell.Roots[0].Item = 0; }},
		{"root item past the end", Malformed, [](CellBundle &cell) { cell.Roots[0].Item = 4; }},
		{"inverted coverage", Malformed, [](CellBundle &cell) { cell.Roots[0].CoverageMaximum[0] = -2; }},
		{"anchor without a name", Malformed, [](CellBundle &cell) { cell.Anchors[0].Name.clear(); }},
		{"two targets for one property", Malformed, [](CellBundle &cell) {
			 cell.References = {{3, "Target", "", "Workspace/A"}, {3, "Target", "", "Workspace/B"}};
		 }},
	};
	for (const auto &row : CASES) {
		INFO(row.Name);
		CellBundle bundle = Town();
		bundle.Sort();
		REQUIRE(bundle.Validate() == Ok);
		row.Break(bundle);
		CHECK(bundle.Validate() == row.Expected);
		core::ByteWriter writer;
		CHECK_FALSE(CellBundle::Write(writer, bundle));
		CHECK(writer.Size() == 0);
	}
}
