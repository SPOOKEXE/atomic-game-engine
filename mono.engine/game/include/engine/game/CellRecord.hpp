#pragma once

// What a streamed world keeps of its cells between two runs of a server.
//
// A cell that may leave the world is written down when it does, and once more
// when the server stops. What is written is the difference from the world file:
// each subtree that is new or not as it was authored, whole, and the name of each
// authored one that is gone. The next start reads the world file and lays the
// records over it, before any script runs.
//
// **A subtree the records do not name is as the world file has it.** Something is
// gone only when a record says so.
//
// A subtree is named by its origin: its authored name in the world file, or
// `#<serial>` for one the game made. It keeps that name wherever it goes. Two
// records may name the same one after it changed cells; the later revision is
// what happened.
//
// Kept is what a world file can say: instances, properties, attributes, tags and
// saved script components. Velocities and running scripts are not.
//
// @tier L12 · server

#include <engine/assets/ContentHash.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/world/CellGrid.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::core {
	class ByteWriter;
}

namespace engine::ecs {
	class Store;
}

namespace engine::game {

	// An instance named so another run finds it.
	struct CellRecordTarget {
		// The subtree it is in, or empty for something that is always loaded.
		std::string Origin;
		// Its path below that subtree's root, or its whole authored name. Empty
		// for the root itself.
		std::string Path;

		auto operator<=>(const CellRecordTarget &) const = default;
	};

	// A reference from a recorded subtree to something outside it.
	struct CellRecordReference {
		// The document-local number of the instance holding it.
		uint32_t Item = 0;
		// The property, or the field when `Component` is set.
		std::string Property;
		// The saved script component the field is on, or empty.
		std::string Component;
		// What it refers to.
		CellRecordTarget Target;

		auto operator<=>(const CellRecordReference &) const = default;
	};

	// One subtree as it was.
	struct CellRecordEntry {
		// Its origin.
		std::string Origin;
		// The authored name of its parent.
		std::string Parent;
		// The instance document.
		std::string Document;
		// References leaving it, sorted.
		std::vector<CellRecordReference> References;

		bool operator==(const CellRecordEntry &) const = default;
	};

	// Why a record was refused.
	enum class CellRecordStatus : uint8_t {
		Ok,
		// Truncated, trailing, out of order or inconsistent.
		Malformed,
		// Written by a format this build does not know.
		UnsupportedVersion,
		// The contents are not the ones the header was written for.
		RootMismatch,
		// A count or length past its limit.
		OverLimit,
	};

	// Returns a stable, human-readable name for a status.
	const char *Describe(CellRecordStatus status);

	// What one cell adds to the world file.
	struct CellRecord {
		// "ACRD".
		static constexpr uint32_t MAGIC = 0x44524341;
		static constexpr uint16_t VERSION = 2;
		// The same without `Origin`, which is how a record relative to the
		// world's own zero is written, and the only way it may be.
		static constexpr uint16_t VERSION_AT_ZERO = 1;

		// Hard ceilings, checked before anything is allocated for them.
		static constexpr size_t MAXIMUM_BYTES = 64u * 1024u * 1024u;
		static constexpr size_t MAXIMUM_NAME_BYTES = 4'096;
		static constexpr size_t MAXIMUM_ENTRIES = 65'536;
		static constexpr size_t MAXIMUM_REFERENCES = 65'536;
		static constexpr double MAXIMUM_ORIGIN = static_cast<double>(uint64_t{1} << 48);

		// The cell's place on the grid.
		world::CellCoordinate Coordinate;
		// Counts up over the whole world, so the later of two records is known.
		uint64_t Revision = 0;
		// The world's tick when it was written.
		uint64_t SavedTick = 0;
		// The version of the instance documents inside.
		uint32_t DocumentVersion = 0;
		// What every position in the documents is relative to, in metres from
		// the world's zero.
		std::array<double, 3> Origin{};
		// The cell's bundle at the time, or zero. For whoever reads a record by
		// hand: the entries name what they replace.
		assets::ContentHash Base;
		// The origins of subtrees that are gone, sorted.
		std::vector<std::string> Removed;
		// The subtrees that are there, sorted by origin.
		std::vector<CellRecordEntry> Entries;

		bool operator==(const CellRecord &) const = default;

		// Whether every list is sorted, unique and inside its limits.
		CellRecordStatus Validate() const;

		// Writes the record.
		//
		// @return `false`, writing nothing, when `Validate` refuses it.
		static bool Write(core::ByteWriter &writer, const CellRecord &record);

		// Reads exactly one record out of `bytes`. `out` is written only on `Ok`.
		static CellRecordStatus Read(std::span<const std::byte> bytes, CellRecord &out);
	};

	// One record under the key it is kept by.
	struct CellRecordBytes {
		// `<world>/cell/<x>/<y>/<z>`.
		std::string Key;
		// The encoded `CellRecord`.
		std::vector<std::byte> Bytes;

		bool operator==(const CellRecordBytes &) const = default;
	};

	// One subtree this world keeps an eye on.
	struct TrackedSubtree {
		// The live root.
		ecs::Entity Root;
		// Its name in records.
		std::string Origin;
		// The cell whose record speaks for it, or nothing while none does.
		std::optional<world::CellCoordinate> Recorded;
		// The hash of what it was authored as. Zero for one the game made.
		assets::ContentHash Authored;
		// Whether another cell's record may still name it, so that this one has
		// to say what became of it.
		bool Moved = false;

		bool operator==(const TrackedSubtree &) const = default;
	};

	// Resource: this world's cells are written down. Absent in a world nobody
	// persists, which stores its cells in memory only. Saved with the world, so a
	// copy of it goes on naming the same things the same way.
	struct CellLedger {
		// The world's name, which every key starts with.
		std::string World;
		// The last revision written or read.
		uint64_t Revision = 0;
		// The last serial given to something the game made.
		uint64_t Serial = 0;
		// Every subtree with an origin, sorted by root id.
		std::vector<TrackedSubtree> Tracked;
		// Cells with a record, sorted.
		std::vector<world::CellCoordinate> Written;
		// Cells whose record could not be read. They stay loaded, so that the
		// record is not written over.
		std::vector<world::CellCoordinate> Unreadable;
		// Records nobody has taken yet, sorted by key.
		std::vector<CellRecordBytes> Waiting;
	};

	// What laying the records over a world did.
	struct CellRecordReport {
		// Records read.
		size_t Records = 0;
		// Records that could not be read. Their cells stay loaded.
		size_t Unreadable = 0;
		// Subtrees put back as they were.
		size_t Restored = 0;
		// Authored subtrees taken out because they were gone.
		size_t Removed = 0;
		// Subtrees left out because the world file no longer has what they came
		// from.
		size_t Orphaned = 0;
	};

	// Starts keeping records of a world that has just been opened, and lays the
	// saved ones over it. Call after `OpenStreamedWorld` and before any script
	// runs. Does nothing to a world that does not stream.
	//
	// All or nothing: on failure the world is not fit to run and the records are
	// as they were.
	//
	// @param world The world's own name. Two servers of one place have two.
	// @param saved Every record of this world. Others are ignored.
	bool OpenCellRecords(
		ecs::Store &store,
		std::string_view world,
		std::span<const CellRecordBytes> saved,
		CellRecordReport &report,
		std::string &error
	);

	// Writes one cell down, as a `scene::CellSimulationHost::Record`. The record
	// waits in the ledger for `TakeCellRecords`. Does nothing without a ledger.
	//
	// @param roots Every streamed subtree in the cell.
	// @return Whether the cell may leave the world.
	bool RecordCell(ecs::Store &store, const world::CellCoordinate &cell, std::span<const ecs::Entity> roots);

	// Takes the records written since the last call, sorted by key.
	std::vector<CellRecordBytes> TakeCellRecords(ecs::Store &store);

	// The resource above. Called by `RegisterGameClasses`.
	void RegisterCellLedger();
}
