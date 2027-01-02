#pragma once

// How a node of a land graph is declared, and how it becomes steps.
//
// A node is one row of a table: what an editor shows of it, and a function that says which steps
// give one of its outputs at one place. To add a node, add a row in the file of its group under
// `nodes/`. A node that reads ground of somebody else needs no function: see `SourceNode`.
//
// A step is one `Operation`: a loop over a block of places, and the same reckoned with ranges.
//
// @tier L6 · shared

#include <engine/ang/Registry.hpp>
#include <engine/terraingraph/Sources.hpp>
#include <engine/terraingraph/Span.hpp>

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::terraingraph {
	// Which row of numbers, counted over a program.
	using Row = uint32_t;
	inline constexpr Row NO_ROW = ~Row(0);

	// Where a step is asked. `Y` is `NO_ROW` over the ground, where there is no height to read.
	struct Place {
		Row X = NO_ROW, Z = NO_ROW, Y = NO_ROW;
		auto operator<=>(const Place &) const = default;
	};

	// One step at work on a block.
	struct Work {
		const double *const *In;
		double *const *Out;
		// Set on the node, and the same for all places.
		std::span<const double> Numbers;
		uint64_t Seed;
		const Source *From;
		uint32_t Channel;
		// Places, 1 to `BLOCK_PLACES`.
		size_t Count;
	};
	// The same step over an area: what its inputs lie between, and what it writes lies between.
	struct Bounds {
		const Span *In;
		Span *Out;
		std::span<const double> Numbers;
		uint64_t Seed;
		const Source *From;
		uint32_t Channel;
	};

	struct Operation {
		// Goes into signatures, so a change of what it gives needs another.
		std::string_view Name;
		// Rows it writes, at most `MAXIMUM_OUT`.
		uint8_t Outs = 1;
		// Writes no number that is not finite when its inputs are finite.
		void (*Run)(const Work &) = nullptr;
		// Never narrower than what `Run` gives, rounding included.
		void (*Reckon)(const Bounds &) = nullptr;
	};
	inline constexpr size_t MAXIMUM_IN = 8, MAXIMUM_OUT = 3;

	// One node on its way into steps.
	class NodeContext {
	  public:
		virtual ~NodeContext() = default;

		// An input's number at the place this node is asked at, or at another.
		//@{
		virtual Row Input(std::string_view port) = 0;
		virtual Row InputAt(std::string_view port, const Place &at) = 0;
		//@}
		// Another output of this node, at its place.
		virtual Row Own(size_t output) = 0;
		// Where it is asked. Its `Y` is `NO_ROW` for an output over the ground.
		virtual const Place &At() const = 0;
		// The ground's `Height` output at a place, for a node that asks how deep it lies. Refused
		// under `Height` itself.
		virtual Row Ground(const Place &at) = 0;

		// What is set on the node, in the range its declaration gives.
		//@{
		virtual double Number(std::string_view name) const = 0;
		virtual bool Flag(std::string_view name) const = 0;
		virtual const std::string &Text(std::string_view name) const = 0;
		//@}
		// Of the world, the node's own name and the number `Seed` on it.
		virtual uint64_t Seed() const = 0;
		// Of the world alone, and mixed with the node's `Seed` where that is not zero: what ground
		// that has no node of its own is grown from.
		virtual uint64_t WorldSeed() const = 0;

		// Steps. The same step asked for twice is one, and one that hangs on no place is worked
		// out here. Gives the first row it writes, and the others follow it.
		//@{
		virtual Row Constant(double value) = 0;
		virtual Row
		Do(const Operation &operation,
		   std::initializer_list<Row> in,
		   std::span<const double> numbers = {},
		   uint64_t seed = 0) = 0;
		// A channel of a source, at a place.
		virtual Row From(const SourceRequest &request, uint32_t channel, const Place &at) = 0;
		//@}

		// Refuses the document. What is given after that is not read.
		virtual Row Refuse(std::string reason) = 0;
	};

	struct NodeRow {
		ang::NodeDef Def;
		std::string_view Summary;
		// The first row of output `output` of the node, counted as in `Def.Outputs`.
		Row (*Lower)(NodeContext &node, size_t output) = nullptr;
		// For a node that reads a source, its kind; which text on it is the name, or empty.
		std::string Kind, NameOf;
		// Whether the node is an output of the land.
		bool Leaves = false;
	};

	// Puts a row together, a call a port or a setting.
	class NodeMaker {
	  public:
		NodeMaker(
			std::string_view id, std::string_view label, std::string_view group, std::string_view summary
		);
		// An input, and the number it has while no link reaches it.
		NodeMaker &Field(std::string_view name, double fallback, double low = -1.0e6, double high = 1.0e6);
		// A number that no link can reach.
		NodeMaker &Number(std::string_view name, double fallback, double low, double high);
		NodeMaker &Whole(std::string_view name, int64_t fallback, int64_t low, int64_t high);
		NodeMaker &Share(std::string_view name, double fallback);
		NodeMaker &Flag(std::string_view name, bool fallback);
		NodeMaker &Words(std::string_view name, std::string_view fallback);
		// The number that makes two nodes of one kind different on purpose, or the same.
		NodeMaker &Seeded();
		// An output. The first one is what a switched off node gives, from its first input.
		NodeMaker &Gives(std::string_view name);
		NodeMaker &Leaves();
		NodeRow With(Row (*lower)(NodeContext &, size_t));
		// A node whose outputs are the channels of a source, in order. Its numbers go into the
		// request, and the text called `nameOf` names it.
		NodeRow Reads(std::string_view kind, std::string_view nameOf = {});

	  private:
		NodeRow Made;
	};

	// The groups, each in a file of its own under `nodes/`.
	//@{
	void AddLandNodes(std::vector<NodeRow> &table);
	void AddNoiseNodes(std::vector<NodeRow> &table);
	void AddShapeNodes(std::vector<NodeRow> &table);
	void AddMoveNodes(std::vector<NodeRow> &table);
	void AddCombineNodes(std::vector<NodeRow> &table);
	void AddChangeNodes(std::vector<NodeRow> &table);
	void AddOutNodes(std::vector<NodeRow> &table);
	//@}
	// All of them, in the order of a palette.
	std::span<const NodeRow> NodeTable();
	const NodeRow *FindNodeRow(std::string_view id);
}
