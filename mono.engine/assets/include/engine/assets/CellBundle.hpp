#pragma once

// The cooked artifact one streaming cell is delivered as: `.acell`.
//
// A bundle holds the cell's entities as a `game` instance document and, beside
// it, what a loader has to know before it opens that document: which cell this
// is, what it depends on, where each root goes in the tree and which references
// leave the cell. Nothing here parses the document. `game` owns that format.
//
// No entity id, component id or other process-local number is in the file. An
// item is named by its document-local number, which means something only beside
// the document it is stored with, and everything that leaves the cell is named
// by text.
//
// The bytes are canonical: one bundle has one encoding, and a reader refuses any
// other. That is what lets the content root of the file be the signature of the
// cell.
//
// @tier L8 · shared

#include <engine/assets/ContentHash.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::core {
	class ByteWriter;
}

namespace engine::assets {

	// Why a cell is not complete without one named asset.
	enum class CellDependencyClass : uint8_t {
		// Simulation reads it. A cell missing it does not activate.
		Simulation = 0,
		// The first visible frame wants it.
		FirstFrame = 1,
		// Quality only. A stated fallback stands in.
		Optional = 2,
		// Wanted soon, such as the next level of detail.
		Speculative = 3,
	};

	// One asset a cell uses.
	struct CellAssetDependency {
		// The content name, as the catalogue holds it.
		std::string Name;
		// Its content root when the cell was baked. Zero when the bake had no
		// catalogue to read it from.
		ContentHash Root;
		// What is missing without it.
		CellDependencyClass Class = CellDependencyClass::FirstFrame;

		bool operator==(const CellAssetDependency &) const = default;
	};

	// One authored subtree whose home is this cell.
	struct CellRoot {
		// The root's document-local number.
		uint32_t Item = 0;
		// Its stable authored name, unique in the world.
		std::string Name;
		// The stable name of the instance it is parented to. Never in a cell.
		std::string Parent;
		// Where it stood among that parent's children.
		uint32_t Order = 0;
		// The cells its bounds reach, inclusive, as X, Y, Z. Equal to the home
		// cell for anything that fits in it.
		std::array<int32_t, 3> CoverageMinimum{};
		std::array<int32_t, 3> CoverageMaximum{};

		bool operator==(const CellRoot &) const = default;
	};

	// An instance in this cell that something outside it refers to.
	struct CellAnchor {
		// Its document-local number.
		uint32_t Item = 0;
		// Its stable authored name, unique in the world.
		std::string Name;

		bool operator==(const CellAnchor &) const = default;
	};

	// A reference from this cell to an instance outside it.
	struct CellReference {
		// The document-local number of the instance holding the reference.
		uint32_t Item = 0;
		// The property, or the field when `Component` is set.
		std::string Property;
		// The saved script component the field is on, or empty.
		std::string Component;
		// The target's stable authored name.
		std::string Target;

		bool operator==(const CellReference &) const = default;
	};

	// Why a bundle was refused.
	enum class CellBundleStatus : uint8_t {
		Ok,
		// Truncated, trailing, out of canonical order or inconsistent.
		Malformed,
		// Written by a format this build does not know.
		UnsupportedVersion,
		// The payload is not the one the header was written for.
		RootMismatch,
		// A count, length or coordinate past its hard limit.
		OverLimit,
	};

	// Returns a stable, human-readable name for a status.
	const char *Describe(CellBundleStatus status);

	// One cell, as it is written and read.
	struct CellBundle {
		// "ACEL", so a wrong file fails on its first four bytes.
		static constexpr uint32_t MAGIC = 0x4C454341;
		// The layout below. An unknown one is refused whole.
		static constexpr uint16_t VERSION = 2;
		// The same without `Origin`, which is how a cell baked at the world's
		// own zero is written, and the only way it may be.
		static constexpr uint16_t VERSION_AT_ZERO = 1;

		// Hard ceilings. Checked before anything is allocated for them.
		static constexpr size_t MAXIMUM_BYTES = 64u * 1024u * 1024u;
		static constexpr size_t MAXIMUM_NAME_BYTES = 1'024;
		static constexpr size_t MAXIMUM_ENTITIES = 65'536;
		static constexpr size_t MAXIMUM_ROOTS = 16'384;
		static constexpr size_t MAXIMUM_ASSETS = 4'096;
		static constexpr size_t MAXIMUM_REQUIRED_CELLS = 64;
		static constexpr size_t MAXIMUM_ANCHORS = 16'384;
		static constexpr size_t MAXIMUM_REFERENCES = 65'536;
		static constexpr int32_t MAXIMUM_COORDINATE = 1 << 20;
		// The first axis of a group region's own cell, which is off the grid. The
		// second is its number and the third is zero.
		static constexpr int32_t GROUP_AXIS = 1 << 30;
		static constexpr double MAXIMUM_ORIGIN = static_cast<double>(uint64_t{1} << 48);

		// The cell's canonical name, `<World>/cell/<x>/<y>/<z>` or
		// `<World>/group/<number>`.
		std::string Cell;
		// Its grid position, X, Y, Z, or a group's (`GROUP_AXIS`).
		std::array<int32_t, 3> Coordinate{};
		// The grid it was cut by, so a resized world cannot load an old bake.
		std::array<float, 3> CellSize{};
		// What every position in the document is relative to, in metres from
		// the world's zero.
		std::array<double, 3> Origin{};
		// The version of the document format inside. `game` decides what it reads.
		uint32_t DocumentVersion = 0;
		// Instances in the document.
		uint32_t EntityCount = 0;
		// Cells that have to be live before this one, by canonical name, sorted.
		std::vector<std::string> RequiredCells;
		// Assets the cell uses, sorted by name.
		std::vector<CellAssetDependency> Assets;
		// Its authored subtrees, sorted by stable name.
		std::vector<CellRoot> Roots;
		// What others may refer to, sorted by stable name.
		std::vector<CellAnchor> Anchors;
		// What it refers to outside itself, sorted.
		std::vector<CellReference> References;
		// The instance forest document.
		std::string Document;

		bool operator==(const CellBundle &) const = default;

		// Puts every list into the order `Write` needs.
		void Sort();

		// Whether the header fields are in canonical order and inside every
		// limit. Says nothing about the document's own contents.
		CellBundleStatus Validate() const;

		// Writes the bundle.
		//
		// @return `false`, writing nothing, when `Validate` refuses it.
		static bool Write(core::ByteWriter &writer, const CellBundle &bundle);

		// Reads exactly one bundle out of `bytes`.
		//
		// Every field is hostile. `out` is written only on `Ok`.
		static CellBundleStatus Read(std::span<const std::byte> bytes, CellBundle &out);
	};

	// The content name a cell's bundle is published under.
	//
	// The world half is escaped, so a world called `../x` stays one path
	// component below `cells/`.
	//
	// @return The name, `cells/<world>/<x>_<y>_<z>.acell`, or `group_<number>.acell` there.
	std::string CellBundleName(std::string_view world, const std::array<int32_t, 3> &coordinate);

	// The content name of a baked bundle: `CellBundleName` with the start of the
	// bytes' hash before the extension. One name never means two contents, whichever
	// game or bake they came from.
	//
	// @param contents The hash of the bundle's bytes.
	std::string BakedCellName(
		std::string_view world, const std::array<int32_t, 3> &coordinate, const ContentHash &contents
	);

	// What a baked file below `cells/` is of, a bundle or a proxy's mesh or picture:
	// its name without the hash. The same for every bake of it.
	//
	// @return Empty for a name that is not below `cells/`.
	std::string CellContentPlace(std::string_view name);

	// Which cells are downloaded together: the eight of one block of two by two by
	// two. A group is a block of its own.
	//
	// Alone, the cells around a viewer would be a round trip each. All of a world
	// together, the first of them would bring the rest.
	//
	// @param name What `CellBundleName` or `BakedCellName` made.
	// @return The block's name, or empty for any other name.
	std::string CellBundleBlock(std::string_view name);
}
