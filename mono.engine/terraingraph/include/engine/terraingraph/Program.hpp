#pragma once

// A land written as a graph, ready to be asked for heights.
//
// The document is an `ang` graph of the nodes in `Nodes.hpp`. `Build` turns it into a flat list
// of steps. A step reads some rows of numbers, one number a place, and writes some. Whatever two
// nodes ask for at the same place is worked out once, and a node that moves its input (warp,
// turn, slope) is the same steps at other places.
//
// A program is a pure function of the text, the world's seed, the sources it names and the place.
// It never changes, any thread may ask it, and it gives the same bits on every machine and for
// every way of cutting places into blocks.
//
// @code
// BuildResult made = Program::Build(text, {.Seed = 7, .Sources = &resolver});
// if (made.Land == nullptr) Tell(made.Error);
// else made.Land->Heights(x, z, heights);
// @endcode
//
// @tier L6 · shared

#include <engine/terraingraph/Sources.hpp>
#include <engine/terraingraph/Span.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ang {
	class Graph;
}

namespace engine::terraingraph {
	// What a document may hold. All of it is checked before anything of its size is made.
	//@{
	inline constexpr size_t MAXIMUM_TEXT = 256 * 1024;
	inline constexpr size_t MAXIMUM_NODES = 512;
	inline constexpr size_t MAXIMUM_LINKS = 2048;
	// A slope of a slope of a slope asks for its input at ever more places, and ends here.
	inline constexpr size_t MAXIMUM_STEPS = 4096;
	inline constexpr size_t MAXIMUM_MASKS = 8;
	inline constexpr size_t MAXIMUM_BLOCK_RULES = 16;
	//@}

	// What a number that leaves the graph is for.
	enum class OutputKind : uint8_t {
		// Metres over the world's zero, one number for x and z. Every land has exactly one.
		Height,
		// A share from 0 to 1 over the ground, with a name.
		Mask,
		// In space: metres that a place lies inside a hollow, below zero outside of one.
		Cave,
		// In space: where over a half, the place is of the block kind it names.
		Block,
		// The number of any node, for an editor's picture. See `BuildOptions::Preview`.
		Preview,
	};

	// One number that leaves the graph.
	struct Output {
		OutputKind Kind = OutputKind::Height;
		// Of a `Mask` the name layers ask for, of a `Block` its layer. Empty for the others.
		std::string Name;
		// Of two `Block`s at one place the one with the higher order wins.
		int32_t Order = 0;
		// Whether it hangs on the height of a place. Such an output is asked with `Solid`, and the
		// others may be asked with either.
		bool InSpace = false;
		// Of everything it hangs on, so that what is made from one output stands when another
		// changes. Never zero.
		uint64_t Signature = 0;
	};

	struct BuildOptions {
		// Of the world. Each node mixes its own into it.
		uint64_t Seed = 0;
		// Where the nodes that name ground of somebody else find it. Null refuses such nodes.
		const SourceResolver *Sources = nullptr;
		// With a node here the program has one output, `Preview`, the number of that node's output
		// port, and needs no `Height`. Empty for a land.
		//@{
		std::string_view PreviewNode = {};
		// Empty is its first.
		std::string_view PreviewPort = {};
		//@}
	};

	class Program;
	struct BuildResult {
		// Null when the document was refused.
		std::shared_ptr<const Program> Land;
		// Why, in one line for a person.
		std::string Error;
		// The node that is to blame, or empty.
		std::string Node;
	};

	// See the top of the file.
	class Program {
	  public:
		// A word that changes whenever a node comes to give other numbers than it did.
		static constexpr uint32_t VERSION = 1;

		// Reads and builds a document as text. A hostile one is refused, with a reason.
		//
		// @threadsafe
		static BuildResult Build(std::string_view text, const BuildOptions &options);
		// The same of a document that is already read, for an editor.
		static BuildResult Build(const ang::Graph &graph, const BuildOptions &options);

		~Program();
		Program(const Program &) = delete;
		Program &operator=(const Program &) = delete;

		// Whether all of its sources have their numbers. Until then it must not be asked for any,
		// and its signature may change when they come.
		bool Ready() const {
			return Complete;
		}
		// Of everything that leaves it: not of where nodes lie, what they are called, or nodes
		// that nothing reads. The same on every machine. Never zero.
		uint64_t Signature() const {
			return Hash;
		}

		// Height first, where there is one, then masks, caves and blocks in the order of the
		// document.
		std::span<const Output> Outputs() const {
			return Out;
		}
		static constexpr size_t NONE = ~size_t(0);
		// The place of an output in `Outputs`, or `NONE`.
		size_t Find(OutputKind kind, std::string_view name = {}) const;
		bool Has(OutputKind kind) const {
			for (const Output &output : Out)
				if (output.Kind == kind) return true;
			return false;
		}

		// The ground over places, in metres. Spans of one length, as long as you like.
		//
		// @threadsafe
		//@{
		void Heights(std::span<const double> x, std::span<const double> z, std::span<float> out) const;
		float HeightAt(double x, double z) const;
		//@}
		// A rectangle of heights, x fastest. What a chunk, a picture and a script ask for.
		//
		// @param step Metres between two places.
		// @param out  `columns * rows` numbers.
		void HeightGrid(
			double x, double z, double step, size_t columns, size_t rows, std::span<float> out
		) const;

		// Some outputs at once, so that what they share is worked out once.
		//
		// @param outputs Places in `Outputs`, none of them `InSpace`.
		// @param out     As many pointers, each to as many numbers as there are places.
		// @threadsafe
		void Flat(
			std::span<const size_t> outputs,
			std::span<const double> x,
			std::span<const double> z,
			std::span<float *const> out
		) const;
		// The same at places in space, for `Cave` and `Block`.
		//
		// @param y Metres over the world's zero.
		void Solid(
			std::span<const size_t> outputs,
			std::span<const double> x,
			std::span<const double> y,
			std::span<const double> z,
			std::span<float *const> out
		) const;
		// For columns of places, each with the same heights: what hangs on x and z alone is worked
		// out once a column. `out[i]` has `x.size() * layers` numbers, the lowest layer of all
		// columns first.
		void SolidColumns(
			std::span<const size_t> outputs,
			std::span<const double> x,
			std::span<const double> z,
			double y,
			double step,
			size_t layers,
			std::span<float *const> out
		) const;

		// Between which values an output lies for all places of an area, worked out without asking
		// for one. Never too narrow, and narrower for a small area.
		//
		// @threadsafe
		Span RangeOver(size_t output, const Area &area = {}) const;
		// Of the height, or zero to zero without one.
		Span HeightRange(const Area &area = {}) const;

		// How many steps one place takes, and the sources it holds. For reports.
		//@{
		size_t StepCount() const;
		size_t SourceCount() const;
		//@}

	  private:
		friend class Builder;
		struct Tape;
		Program();

		std::unique_ptr<Tape> Steps;
		std::vector<Output> Out;
		uint64_t Hash = 1;
		bool Complete = true;
	};
}
