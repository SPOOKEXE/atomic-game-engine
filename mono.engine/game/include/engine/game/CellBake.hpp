#pragma once

// Cuts an authored world into cell bundles, and gives every authored instance
// the text a bundle names it by.
//
// A baked world is still the whole authored document: the bake writes bundles
// beside it and records each one's name and hash on its `StreamingCell`. Only a
// partitioned document leaves the cells' contents out, and `CellStreamer` puts
// them back.
//
// **An authored name is a path of instance names**, `Workspace/Town/House`. Two
// siblings with one name are told apart by `#2`, `#3` in sibling order, and the
// root of a cell's subtree carries its cell, `House@-1,0,2`. An always-loaded
// instance is numbered among always-loaded siblings only and a cell's among its
// own cell's, so a name is the same whichever cells are live.
//
// @tier L12 · shared

#include <engine/assets/CellBundle.hpp>
#include <engine/assets/ContentHash.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/world/CellGrid.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::assets {
	class Manifest;
}

namespace engine::ecs {
	class Store;
}

namespace engine::game {

	// The authored name of every instance a document may hold.
	class AuthoredNames {
	  public:
		// Reads the whole tree.
		explicit AuthoredNames(const ecs::Store &store);

		// The name of one instance, or empty for one no document holds.
		std::string_view Of(ecs::Entity instance) const;

	  private:
		void
		Walk(const ecs::Store &store, const std::vector<ecs::Entity> &siblings, const std::string &parent);

		std::unordered_map<uint64_t, std::string> Names;
	};

	// The live instance an authored name means, or null. Walks the path, so it
	// reads only the siblings on the way.
	//
	// @param from Where the path starts, or null for the top of the tree.
	ecs::Entity
	FindAuthored(const ecs::Store &store, std::string_view name, ecs::Entity from = ecs::NULL_ENTITY);

	// The authored name of one instance, as `AuthoredNames` gives it, without
	// naming the whole tree. Reads the siblings on the way up.
	//
	// @param below An ancestor the name starts after, or null for all of it.
	// @return Empty for one no document holds, or one not below `below`.
	std::string AuthoredNameOf(const ecs::Store &store, ecs::Entity instance, ecs::Entity below);

	// One cell's encoded bundle.
	struct BakedCell {
		// The `StreamingCell` it belongs to.
		ecs::Entity Row;
		// Where the cell is.
		world::CellCoordinate Coordinate;
		// The content name it is published under.
		std::string Content;
		// The encoded `assets::CellBundle`.
		std::vector<std::byte> Bytes;
		// The hash of `Bytes`, which is what the row records.
		assets::ContentHash Root;
		// What the row recorded before, or zero for a cell never baked.
		assets::ContentHash Before;
		// Instances in it.
		uint32_t Instances = 0;
	};

	// A cell no bundle could be made for.
	struct RefusedCell {
		// The `StreamingCell` it belongs to.
		ecs::Entity Row;
		// Where the cell is.
		world::CellCoordinate Coordinate;
		// Which cell and why, as a person reads it.
		std::string Why;
	};

	// What a bake produced.
	struct CellBakeReport {
		// One for each cell that holds something, in canonical name order.
		std::vector<BakedCell> Cells;
		// The cells that were refused, in the same order.
		std::vector<RefusedCell> Refused;
		// Every instance in every bundle.
		uint64_t Instances = 0;
		// Every encoded byte.
		uint64_t Bytes = 0;
		// Subtrees that stay in the always-loaded part because they have no cell.
		uint64_t Unplaced = 0;
	};

	// Bakes one world a few cells at a time, for an editor that keeps drawing.
	//
	// Reads the tree once, when it is made, so the cells have to be declared
	// before and the world left alone until `Finish`. Nothing is written to the
	// world before `Finish`, so a baker that is dropped, or that refused a cell,
	// leaves the last bake's names where they were.
	class CellBaker {
	  public:
		// @param world     The world's name.
		// @param catalogue As for `BakeCells`. Outlives this.
		CellBaker(ecs::Store &store, std::string_view world, const assets::Manifest *catalogue = nullptr);
		~CellBaker();
		CellBaker(const CellBaker &) = delete;
		CellBaker &operator=(const CellBaker &) = delete;

		// Why this world cannot be baked at all, or empty.
		const std::string &Refusal() const;

		// Cells that hold something, and how many of them are encoded or refused.
		//@{
		size_t Total() const;
		size_t Done() const;
		//@}

		// Encodes the next `cells` of them into the report.
		void Advance(ecs::Store &store, size_t cells);

		// Encodes one declared cell and puts it nowhere.
		//
		// @return False with `error` set when it is empty or may not be baked.
		bool Encode(ecs::Store &store, ecs::Entity row, BakedCell &out, std::string &error);

		// What has been baked so far.
		const CellBakeReport &Report() const;

		// Whether `Finish` would succeed.
		//
		// @return False with `error` set when cells are left or one was refused.
		bool Complete(const ecs::Store &store, std::string &error) const;

		// Writes each bundle's name and hash to its row, and takes them off the
		// rows that hold nothing.
		//
		// @return As `Complete`, and then nothing is written.
		bool Finish(ecs::Store &store, std::string &error);

		// Gives up the report. Call it last.
		CellBakeReport Take();

	  private:
		struct State;
		std::unique_ptr<State> Held;
	};

	// Declares the world's cells and encodes a bundle for each occupied one.
	//
	// Writes each bundle's name and hash to its row and nothing else, so the
	// running world does not change. All or nothing: a refused bake leaves the
	// last bake's names where they were.
	//
	// @param world     The world's name.
	// @param catalogue Where dependency roots are read from, or null to leave
	//                  them out.
	// @param out       Filled on a refusal too, with every cell that was refused.
	// @param error     Which cell was refused and why.
	bool BakeCells(
		ecs::Store &store,
		std::string_view world,
		const assets::Manifest *catalogue,
		CellBakeReport &out,
		std::string &error
	);

	// Encodes one declared cell from the live authored tree, without recording
	// it. The same bytes `BakeCells` gives it.
	//
	// @return False with `error` set when the cell is empty or may not be baked.
	bool BakeCell(
		ecs::Store &store,
		std::string_view world,
		ecs::Entity row,
		const assets::Manifest *catalogue,
		BakedCell &out,
		std::string &error
	);

	// Writes the bundles below a content store's `baked/` folder, where the
	// publisher reads, and removes this world's bundles that are no longer
	// baked.
	bool WriteBakedCells(
		const std::filesystem::path &baked,
		std::string_view world,
		const CellBakeReport &report,
		std::string &error
	);

	// A reference in the always-loaded part of a partitioned world to something
	// inside a cell.
	struct PartitionReference {
		// The instance holding it.
		ecs::Entity Holder;
		// The property, or the field when `Component` is set.
		core::Name Property;
		// The saved script component the field is on, or an invalid name.
		core::Name Component;
		// The target's authored name.
		std::string Target;
	};

	// Resource: this world was read from a partitioned document and its baked
	// cells are not in it yet. Removed when the last one is.
	struct CellPartition {
		// What the always-loaded part refers to inside the cells.
		std::vector<PartitionReference> References;
	};

	// The component above. Called by `RegisterGameClasses`.
	void RegisterCellPartition();
}
