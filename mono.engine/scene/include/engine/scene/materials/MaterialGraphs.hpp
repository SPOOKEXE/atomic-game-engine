#pragma once

// Material graphs (R03): typed nodes that compile to a `Surface` function, so a
// material is authored without writing GLSL and still goes through the one
// shader compiler and library.
//
// A `MaterialGraph` instance holds its document as `Source`, one statement per
// line; `Material.Shader` names the graph like any `ShaderScript`:
//
//   # A dissolve: noise eats the surface from `amount` upwards.
//   parameter float amount = 0.3
//   parameter vec3 edge = 1, 0.45, 0.1
//   texture pattern
//   keyword GLOW
//   base default                       # start from the Material's maps
//   function float Band float x float at float width
//   node inner = smoothstep at (add at width) x
//   return sub 1 inner
//   node n = noise uv 12
//   node cut = step amount n
//   node rim = call Band n amount 0.06
//   output Albedo = mix base.Albedo edge rim
//   output@GLOW Emissive = mul edge (mul rim 4)
//   discard cut
//
// Nodes take node ids, parameters, inputs (`uv`, `meshuv`, `normal`,
// `position`, `view`, `time`, `tint`, `attribute0` to `attribute3`), the base
// surface's fields (`base.Albedo`), numbers and parenthesised expressions, each
// optionally swizzled (`n.xy`). Types are float and vec2 to vec4; a float
// widens to any vector. Outputs under `@KEYWORD` exist only in that
// permutation; a graph declares at most four keywords.
//
// **One graph, many materials.** Every `Material` naming a graph is an instance
// of it: its `Parameters` and textures are its own values, read from the draw's
// data, and only its `Keywords` pick another shader. So the shaders built are
// the keyword sets in use, which `GraphPermutationsOf` counts.
//
// **Functions.** A `function` runs to its `return` and sees its arguments only.
// `call Band n amount 0.06` calls one of this document's. `call float
// Module.Band n amount 0.06` calls one of a `ShaderModule`'s, or of another
// `MaterialGraph`'s, whose functions make it a module of its name.
//
// **Positions.** `#@ x y` at the end of a statement places its node on Studio's
// canvas, and a further `; x y` each operation in it that is a node of its own
// there, depth first: every bracketed one, and the first of an `output`,
// `discard` or `return`. A `function` places its arguments, and a line
// `#@ inputs x y` the engine's inputs. To everything else it is a comment.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// Most keywords one graph declares, so at most sixteen permutations.
	inline constexpr size_t MAX_GRAPH_KEYWORDS = 4;
	// Most nodes one graph holds, its functions' included.
	inline constexpr size_t MAX_GRAPH_NODES = 512;
	// Most functions one graph holds, and arguments one takes.
	inline constexpr size_t MAX_GRAPH_FUNCTIONS = 64;
	inline constexpr size_t MAX_GRAPH_ARGUMENTS = 8;
	// Deepest one expression nests, so a hostile document cannot exhaust the stack.
	inline constexpr size_t MAX_GRAPH_DEPTH = 64;

	// How an operation types its operands and its result.
	enum class GraphRule : uint8_t {
		// Every operand is widened to the widest, which is the result's type.
		Widest,
		// Vectors of one width in, a float out.
		Scalar,
		// Two vec3 in, a vec3 out.
		Cross,
		// Parts whose widths add up to the vector it is named after.
		Construct,
		// A declared texture and vec2 coordinates in, a vec4 out.
		Sample,
		// vec2 or vec3 coordinates and a float scale in, a float out.
		Noise,
		// A vec3 in 0 to 1 in, a world normal out.
		NormalMap,
		// A function and its arguments in, its declared type out.
		Call,
	};

	// One operation a node may name.
	struct GraphOperation {
		std::string_view Name;
		// Its GLSL function, or the infix operator when one character long.
		std::string_view Code;
		// What each operand is called; empty past the last.
		std::array<std::string_view, 4> Operands;
		GraphRule Rule = GraphRule::Widest;

		// How many operands it takes; a Construct takes up to its width.
		size_t Count() const;
	};

	// Every operation, by name. The compiler and Studio's palette both read this.
	std::span<const GraphOperation> MaterialGraphOperations();
	const GraphOperation *FindGraphOperation(std::string_view name);

	// A value the engine hands a surface, or a field a surface writes.
	struct GraphValue {
		std::string_view Name;
		// Its GLSL.
		std::string_view Code;
		// Components, 1 to 4.
		uint32_t Width = 1;
	};
	std::span<const GraphValue> MaterialGraphInputs();
	std::span<const GraphValue> MaterialGraphFields();

	struct GraphExpression;

	// One operand: a word (`12`, `n.xy`, `base.Albedo`), or a bracketed expression.
	struct GraphOperand {
		std::string Text;
		// Holds one expression when the operand is bracketed, else none.
		std::vector<GraphExpression> Nested;
	};

	// An operation and its operands. An empty Operation is a bare operand.
	struct GraphExpression {
		std::string Operation;
		std::vector<GraphOperand> Operands;
	};

	enum class GraphStatementKind : uint8_t {
		// A blank line or a comment.
		Blank,
		Parameter,
		Texture,
		Keyword,
		Base,
		Function,
		Return,
		Node,
		Output,
		Discard,
	};

	// One line of a document.
	struct GraphStatement {
		GraphStatementKind Kind = GraphStatementKind::Blank;
		// From one, as an editor counts.
		size_t Line = 0;
		// What it declares: a parameter, texture, keyword, function or node. An
		// output's field, or a base's mode.
		std::string Name;
		// A parameter's type, or a function's result.
		std::string Type;
		// A parameter's default, as written.
		std::string Default;
		// The permutation an output belongs to, or empty for all.
		std::string Keyword;
		// A function's arguments, each a type and a name.
		std::vector<std::pair<std::string, std::string>> Arguments;
		GraphExpression Value;
		// What follows it after `#`, for whoever reads the document.
		std::string Remark;
		// From `#@`, in the order the head of this file gives.
		std::vector<core::Vector2> Positions;
		// The line as written.
		std::string Raw;
		// Why it does not read, or empty.
		std::string Error;
	};

	// Reads a document line by line. A line that does not read keeps its Raw text
	// and says why, so an editor can show and keep it.
	std::vector<GraphStatement> ParseMaterialGraph(std::string_view document);

	// One statement as text, positions included. The inverse of parsing one line.
	std::string FormatGraphStatement(const GraphStatement &statement);
	std::string FormatGraphExpression(const GraphExpression &expression);

	// What stands after `#@`: `x y`, and more behind `;`. Empty when it is not that.
	std::vector<core::Vector2> ParseGraphPositions(std::string_view text);
	std::string FormatGraphPosition(core::Vector2 position);

	// One statement that is wrong.
	struct GraphProblem {
		size_t Line = 0;
		std::string Message;
	};

	// What CompileMaterialGraph produced: the GLSL, or what is wrong.
	struct CompiledGraph {
		// GLSL for a `ShaderScript`: declarations then a `Surface` function.
		std::string Source;
		// Its functions alone, for a graph another one includes as a module.
		std::string Functions;
		// `line: reason` for the first statement that is wrong; empty on success.
		std::string Error;
		// Every statement that is wrong. One that only reads a wrong one is not.
		std::vector<GraphProblem> Problems;
	};

	// Compiles a graph document. `name` labels its lines for compile errors, so
	// a mistake the GLSL compiler finds still names the graph's own line.
	CompiledGraph CompileMaterialGraph(std::string_view document, std::string_view name);

	// The `MaterialGraph` class id. Its `Source` is the document.
	ecs::ClassId MaterialGraphClass();

	// The graph in this world with that instance name; the lowest entity wins.
	ecs::Entity MaterialGraphNamed(ecs::Store &store, const core::Name &name);

	// Compiled graphs by entity, rebuilt when a graph's revision moves. Derived
	// and never saved.
	struct CompiledGraphs {
		// One graph's shader text and the source revision it was compiled from.
		struct Entry {
			uint32_t Revision = 0;
			// The last document that compiled. An edit that does not leaves these
			// alone and fills Error, so what was drawn stays drawn.
			std::string Code;
			std::string Functions;
			std::string Error;
		};
		std::unordered_map<uint64_t, Entry> Entries;
	};

	// `graph` compiled at its present revision, or null when it is not one.
	const CompiledGraphs::Entry *CompiledGraphOf(ecs::Store &store, ecs::Entity graph);

	// The shaders a graph may have and the ones its materials ask for.
	struct GraphPermutations {
		// Two to the power of its keywords.
		size_t Declared = 1;
		// The keyword sets some `Material` turns on, as `ShaderKeywordSet` writes them. Only
		// these are built.
		std::vector<std::string> Used;
		// The materials naming the graph, in entity order.
		std::vector<ecs::Entity> Materials;
	};
	GraphPermutations GraphPermutationsOf(ecs::Store &store, ecs::Entity graph);
}
