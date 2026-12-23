#pragma once

// A material graph document as node graph canvases, and back.
//
// The document stays the saved form (`scene/materials/MaterialGraphs.hpp`):
// `Load` reads it into one ang graph for the surface and one for each function,
// and `Save` writes the same language from them. So a graph typed by hand and
// one drawn here are one kind of file, and undo is the world's own.
//
// **What a node holds.** Its name, the words typed into unlinked operands (each
// under its port's name) and the swizzle a linked one takes (`<port>.pick`).
// An expression nested in another is a node of its own with no name; it goes
// back inside when one operand reads it whole, and is named when more do.
//
// **What is kept as it was.** Comments, positions, and any line that does not
// read, which is shown as a text node so a broken document can still be opened.

#include <engine/ang/Graph.hpp>
#include <engine/ang/Registry.hpp>
#include <engine/angview/Theme.hpp>

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace studio {
	// A function a graph may call: one of its own, or one of a module's.
	struct MaterialGraphFunction {
		// Empty for the document's own.
		std::string Module;
		std::string Name;
		std::string Type;
		// Each argument's type and name.
		std::vector<std::pair<std::string, std::string>> Arguments;

		friend bool operator==(const MaterialGraphFunction &, const MaterialGraphFunction &) = default;
	};

	// The functions some GLSL defines that a graph can call: those taking and
	// returning float and vec2 to vec4 by value.
	std::vector<MaterialGraphFunction>
	MaterialGraphModuleFunctions(std::string_view module, std::string_view glsl);

	// One canvas: the surface, or the inside of a function.
	struct MaterialGraphScope {
		// The function, or an empty Name for the surface.
		MaterialGraphFunction Function;
		// The comment lines above `function`, and the remark after it.
		std::string Comment;
		std::string Remark;
		// The node types it may hold.
		engine::ang::Registry Types;
		engine::ang::Graph Nodes;
	};

	// `text` as a name a graph can declare, or empty when nothing of it is left.
	std::string MaterialGraphIdentifier(std::string_view text);

	// How the canvas draws. Unplaced nodes are arranged with it.
	engine::angview::Theme MaterialGraphTheme();

	class MaterialGraphCanvas {
	  public:
		// Node type names a panel asks about.
		static constexpr std::string_view PARAMETER = "graph.parameter";
		static constexpr std::string_view TEXTURE = "graph.texture";
		static constexpr std::string_view KEYWORD = "graph.keyword";
		static constexpr std::string_view OUTPUT = "graph.output";
		static constexpr std::string_view RETURN = "graph.return";

		// What a node holds beside its operands, under keys no argument can have.
		static constexpr const char *NAME = "#name";
		static constexpr const char *COMMENT = "#comment";
		static constexpr const char *REMARK = "#remark";

		// Replaces everything with what `document` says. `library` is what it may
		// call from other modules.
		void Load(std::string_view document, std::vector<MaterialGraphFunction> library = {});

		// The document as it now stands. Refreshes OwnerOf.
		std::string Save();

		// The node written on `line`, counted from one.
		struct Owner {
			// Index into Scopes().
			size_t Scope = 0;
			// Empty for the `function` line itself.
			std::string Node;
		};
		const Owner *OwnerOf(size_t line) const;

		// The surface first, then the functions in the document's order. A scope
		// keeps its address until the next Load or RemoveFunction.
		const std::vector<std::unique_ptr<MaterialGraphScope>> &Scopes() const {
			return ScopeList;
		}

		// Adds a function that returns its one argument, or null when the name is
		// taken, not a name, or there are MAX_GRAPH_FUNCTIONS.
		MaterialGraphScope *AddFunction(std::string_view name);
		void RemoveFunction(size_t scope);
		// Changes what a function is called, takes and returns. Calls follow a new
		// name, and an argument at the same place keeps its wires.
		// False when it would not be a function the document can hold.
		bool SetFunction(size_t scope, MaterialGraphFunction function);

		// What a node shows as its title.
		static std::string Title(const engine::ang::NodeInstance &node);

	  private:
		void DefineTypes();
		// The scope a function call names, or null.
		MaterialGraphScope *FunctionNamed(std::string_view name);

		std::vector<std::unique_ptr<MaterialGraphScope>> ScopeList;
		// What the library offers, then what the document calls beyond it.
		std::vector<MaterialGraphFunction> External;
		// Comment lines after the last statement.
		std::string Tail;
		std::vector<Owner> Lines;
	};
}
