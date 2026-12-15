#pragma once

// Where the cells that left a running world are kept: files in a directory that
// belongs to one run of one world and is gone when that run ends.
//
// It exists to free memory. **Nothing in it is a save**: no other run reads it,
// and a directory a crash left behind is deleted by the next run that looks.
//
// A cell's bytes stay in memory until they are on the disk, so whatever goes
// wrong there loses nothing. Files are written and read ahead by background
// tasks. A cell nobody read ahead is read where it is asked for, so whether it
// is back in time never depends on the disk.
//
// @tier L4 · shared

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

namespace engine::world {

	// Where a spill may go and how large it may be.
	struct CellSpillSettings {
		// The directory each run makes its own in. Empty for the machine's
		// place for large temporary files. From whoever runs the process, never
		// from a game or a world file.
		std::filesystem::path Root;
		// Most bytes one run keeps on the disk.
		uint64_t MaximumBytes = 8ull * 1024 * 1024 * 1024;
	};

	// A limit in mebibytes as bytes, from a setting somebody typed. Zero or less
	// keeps every cell loaded.
	uint64_t CellSpillBytes(int64_t mebibytes);

	// What a spill holds.
	struct CellSpillStatistics {
		// Cells held, and their bytes.
		uint64_t Cells = 0;
		uint64_t Bytes = 0;
		// Writes that failed since the run began.
		uint64_t Failures = 0;
	};

	// One cell's bytes. Letting go of it deletes the file.
	class SpilledCell {
	  public:
		virtual ~SpilledCell() = default;

		// How many bytes it has.
		virtual size_t Size() const = 0;

		// Whether it could not be written. The bytes are still here, and the
		// cell should go back into the world.
		virtual bool Failed() const = 0;

		// Has a background task read it into memory, because it is likely to be
		// asked for soon.
		virtual void ReadAhead() = 0;

		// Forgets what `ReadAhead` brought in, when nobody came after all.
		virtual void Cool() = 0;

		// The bytes, from memory or else from the file, on this thread.
		//
		// @return False when the file cannot be read back.
		virtual bool Read(std::vector<std::byte> &out) const = 0;
	};

	// The cells one world run has put away. Cheap until the first one is.
	class CellSpill {
	  public:
		// The first one in a process also deletes what crashed runs left in the
		// same place.
		explicit CellSpill(CellSpillSettings settings = {});
		~CellSpill();
		CellSpill(const CellSpill &) = delete;
		CellSpill &operator=(const CellSpill &) = delete;

		// Whether another cell may be put away. False for a while after a
		// failed write, and while the last one refused for its size would still
		// not fit.
		bool Accepts() const;

		// Takes a cell's bytes and starts writing them. The result keeps the
		// files it needs alive for as long as it is held.
		//
		// @param bytes Moved from, unless it is refused.
		// @return Null, with `bytes` untouched, when they do not fit or there is
		//         nowhere to put them.
		std::shared_ptr<SpilledCell> Put(std::vector<std::byte> &bytes);

		// Lets the owner's thread write and read when the process has no workers
		// to. Costs nothing otherwise.
		void Poll();

		// What it holds now.
		CellSpillStatistics Statistics() const;

		// The run's own directory, or empty before the first cell.
		std::filesystem::path Directory() const;

		// Deletes what runs that crashed left under `root`.
		//
		// Only a directory with the name this class gives, its lock file in it
		// and nobody holding that lock, and nothing in it but that lock and
		// cell files. Links are not followed.
		//
		// @param root As `CellSpillSettings::Root`.
		// @return How many directories are gone.
		static size_t WipeLeftovers(const std::filesystem::path &root = {});

	  private:
		struct Area;
		struct Cell;
		std::shared_ptr<Area> Held;
	};
}
