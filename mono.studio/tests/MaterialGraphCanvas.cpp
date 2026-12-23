// The material graph canvas: a document becomes nodes and wires, and the
// document they write means the same.

#include "MaterialGraphCanvas.hpp"

#include <engine/angview/View.hpp>
#include <engine/scene/materials/MaterialGraphs.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

TEST_SUITE_ID("studio.materialgraphcanvas")
TEST_DEPENDS("engine.ang.graph")

namespace ang = engine::ang;
namespace scene = engine::scene;
using studio::MaterialGraphCanvas;
using studio::MaterialGraphScope;

namespace {
	constexpr std::string_view DISSOLVE = R"(# A dissolve: noise eats the surface.
parameter float amount = 0.3
parameter vec3 edge = 1, 0.45, 0.1
texture pattern
keyword GLOW
# A band of `width` above a value.
function float Band float x float at float width
node inner = smoothstep at (add at width) x
return sub 1 inner
node n = noise uv 12
# Where the surface is gone.
node cut = step amount n.x  # one is kept
node rim = call Band n amount 0.06
output Albedo = mix base.Albedo edge (mul rim (length (sample pattern uv)))
output@GLOW Emissive = mul edge (mul rim 4)
output Roughness = base.Roughness
discard cut
)";

	// The GLSL without the marks that say which line a statement stood on.
	std::string Meaning(std::string_view document) {
		const scene::CompiledGraph compiled = scene::CompileMaterialGraph(document, "graph");
		INFO(document);
		INFO(compiled.Error);
		CHECK(compiled.Error.empty());
		std::string out;
		for (size_t at = 0; at < compiled.Source.size();) {
			const size_t end = std::min(compiled.Source.find('\n', at), compiled.Source.size());
			const std::string_view line = std::string_view(compiled.Source).substr(at, end - at);
			if (!line.starts_with("#line")) out += std::string(line) + "\n";
			at = end + 1;
		}
		return out;
	}

	const ang::NodeInstance &Node(const MaterialGraphScope &scope, std::string_view id) {
		const ang::NodeInstance *found = scope.Nodes.FindNode(id);
		INFO(id);
		REQUIRE(found != nullptr);
		return *found;
	}

	bool Wired(
		const MaterialGraphScope &scope, std::string_view from, std::string_view port, std::string_view to
	) {
		return std::ranges::any_of(scope.Nodes.Links(), [&](const ang::Link &link) {
			return link.FromNode == from && link.FromPort == port && link.ToNode == to;
		});
	}
}

TEST_CASE("a material graph opens on the canvas and is written back meaning the same", "[studio][material]") {
	MaterialGraphCanvas canvas;
	canvas.Load(DISSOLVE);
	REQUIRE(canvas.Scopes().size() == 2);
	const MaterialGraphScope &surface = *canvas.Scopes()[0], &band = *canvas.Scopes()[1];
	CHECK(band.Function.Name == "Band");
	CHECK(band.Function.Arguments.size() == 3);
	CHECK(band.Comment == "# A band of `width` above a value.\n");
	CHECK(Wired(surface, "node:n", "value", "node:cut"));
	CHECK(Wired(surface, "base", "Albedo", "output:Albedo.value"));
	CHECK(Wired(surface, "parameter:amount", "value", "node:rim"));
	CHECK(Wired(surface, "texture:pattern", "value", "output:Albedo.value.t.b.x"));
	CHECK(Wired(band, "arguments", "at", "node:inner"));
	CHECK(MaterialGraphCanvas::Title(Node(surface, "output:Emissive@GLOW")) == "Emissive @GLOW");
	CHECK(Node(surface, "node:cut").Params.at("x.pick") == ang::Value("x"));

	const std::string first = canvas.Save();
	CHECK(Meaning(first) == Meaning(DISSOLVE));
	for (const std::string_view kept :
		 {"# A dissolve: noise eats the surface.\nparameter float amount",
		  "# Where the surface is gone.\nnode cut",
		  "# one is kept"})
		CHECK(first.find(kept) != std::string::npos);

	// What was written opens where it was left, and writes the same bytes.
	MaterialGraphCanvas again;
	again.Load(first);
	REQUIRE(again.Scopes().size() == 2);
	for (size_t scope = 0; scope < 2; ++scope)
		for (const ang::NodeInstance &node : canvas.Scopes()[scope]->Nodes.Nodes())
			CHECK(Node(*again.Scopes()[scope], node.Id).Position == node.Position);
	CHECK(again.Save() == first);

	// Each line knows its node, whether read or written.
	const auto cut = first.find("node cut");
	const size_t line =
		static_cast<size_t>(std::count(first.begin(), first.begin() + static_cast<long>(cut), '\n')) + 1;
	for (const MaterialGraphCanvas *held : {&canvas, &again}) {
		REQUIRE(held->OwnerOf(line) != nullptr);
		CHECK(held->OwnerOf(line)->Node == "node:cut");
	}
	CHECK(canvas.OwnerOf(1) == nullptr);
	CHECK(canvas.OwnerOf(9999) == nullptr);
}

TEST_CASE("canvas edits write statements a graph compiles", "[studio][material]") {
	MaterialGraphCanvas canvas;
	canvas.Load("node a = noise uv 4\noutput Albedo = (add a 1)\n");
	MaterialGraphScope &surface = *canvas.Scopes()[0];
	engine::angview::View view(surface.Nodes, surface.Types, studio::MaterialGraphTheme());

	// An unnamed node read once is written in place, and named once two read it.
	CHECK(canvas.Save().find("output Albedo = add a 1") != std::string::npos);
	REQUIRE(
		view.Apply(ang::edit::AddNode{{.Id = "r", .Def = "graph.output", .Params = {{"field", "Emissive"}}}})
	);
	REQUIRE(view.Apply(ang::edit::AddLink{{"output:Albedo.value", "value", "r", "value"}}));
	std::string text = canvas.Save();
	CHECK(text.find("node add1 = add a 1") < text.find("output Albedo = add1"));
	CHECK(text.find("output Emissive = add1") != std::string::npos);
	(void)Meaning(text);

	// A new parameter is named for good, and a node may be drawn before what it
	// reads and is still written after it.
	REQUIRE(view.Apply(ang::edit::AddNode{{.Id = "p", .Def = "graph.parameter"}}));
	REQUIRE(view.Apply(ang::edit::AddLink{{"p", "value", "node:a", "scale"}}));
	text = canvas.Save();
	CHECK(text.find("parameter float parameter1") < text.find("node a = noise uv parameter1"));
	CHECK(Node(surface, "p").Params.at(MaterialGraphCanvas::NAME) == ang::Value("parameter1"));
	(void)Meaning(text);
	REQUIRE(view.Apply(ang::edit::AddNode{{.Id = "late", .Def = "op.vec2"}}));
	REQUIRE(view.Apply(ang::edit::RemoveLink{{"inputs", "uv", "node:a", "at"}}));
	REQUIRE(view.Apply(ang::edit::AddLink{{"late", "value", "node:a", "at"}}));
	REQUIRE(view.Apply(ang::edit::SetParam{"late", "x", ang::Value("3) # nasty")}));
	text = canvas.Save();
	CHECK(text.find("node a = noise (vec2 3nasty) parameter1") != std::string::npos);

	// A run of unnamed nodes deeper than a line should hold is broken into named ones.
	canvas.Load("output Albedo = uv.x\n");
	MaterialGraphScope &deep = *canvas.Scopes()[0];
	std::string from = "output:Albedo", port = "value";
	REQUIRE(deep.Nodes.Apply(ang::edit::RemoveLink{{"inputs", "uv", from, port}}).Ok);
	REQUIRE(deep.Nodes.Apply(ang::edit::SetParam{from, "value.pick", {}}).Ok);
	for (int count = 0; count < 100; ++count) {
		const std::string id = "s" + std::to_string(count);
		REQUIRE(deep.Nodes.Apply(ang::edit::AddNode{{.Id = id, .Def = "op.sin"}}).Ok);
		REQUIRE(deep.Nodes.Apply(ang::edit::AddLink{{id, "value", from, port}}).Ok);
		from = id;
		port = "x";
	}
	(void)Meaning(canvas.Save());
}

TEST_CASE("functions are added, changed and removed with their calls", "[studio][material]") {
	MaterialGraphCanvas canvas;
	canvas.Load(DISSOLVE.substr(0, DISSOLVE.find("output Albedo")));
	CHECK(canvas.AddFunction("Band") == nullptr);
	CHECK(canvas.AddFunction("not a name") == nullptr);
	MaterialGraphScope *added = canvas.AddFunction("Twice");
	REQUIRE(added != nullptr);
	REQUIRE(added->Nodes.Apply(ang::edit::AddNode{{.Id = "b", .Def = "call.Band"}}).Ok);
	(void)Meaning(canvas.Save());

	// The first argument is renamed, the last goes, and calls follow.
	REQUIRE(canvas.SetFunction(1, {{}, "Edge", "float", {{"float", "value"}, {"float", "at"}}}));
	CHECK_FALSE(canvas.SetFunction(1, {{}, "Twice", "float", {}}));
	CHECK_FALSE(canvas.SetFunction(1, {{}, "Edge", "float", {{"float", "a"}, {"float", "a"}}}));
	const std::string text = canvas.Save();
	CHECK(text.find("function float Edge float value float at") != std::string::npos);
	CHECK(text.find("node rim = call Edge n amount") != std::string::npos);
	CHECK(text.find("call Band") == std::string::npos);
	(void)Meaning(text);

	canvas.RemoveFunction(1);
	CHECK(canvas.Scopes().size() == 2);
	// A call to nothing is still written, and compiling names its node.
	const scene::CompiledGraph broken = scene::CompileMaterialGraph(canvas.Save(), "graph");
	REQUIRE_FALSE(broken.Problems.empty());
	const auto *owner = canvas.OwnerOf(broken.Problems.back().Line);
	REQUIRE(owner != nullptr);
	CHECK(owner->Node == "node:rim");
}

TEST_CASE("an argument may be called what a node keeps for itself", "[studio][material]") {
	MaterialGraphCanvas canvas;
	const std::string_view document = "function float Odd float name float comment float remark\n"
									  "return add name (mul comment remark)\n"
									  "# kept\n"
									  "node a = call Odd 1 2 3  # too\n"
									  "output Albedo = a\n";
	canvas.Load(document);
	const std::string text = canvas.Save();
	CHECK(text.find("# kept\nnode a = call Odd 1 2 3  # too") != std::string::npos);
	CHECK(Meaning(text) == Meaning(document));
	REQUIRE(canvas.SetFunction(1, {{}, "Odd", "float", {{"float", "x"}, {"float", "y"}, {"float", "z"}}}));
	CHECK(canvas.Save().find("node a = call Odd 1 2 3") != std::string::npos);
}

TEST_CASE("a document that does not read opens with its lines kept", "[studio][material]") {
	MaterialGraphCanvas canvas;
	const std::string document = "parameter floot amount\n"
								 "wibble wobble\n"
								 "node a = mix 1 2\n"
								 "node b = add a later\n"
								 "node later = add b 1\n"
								 "output Albedo = call vec3 Noise.Turbulence uv 4\n"
								 "function float Open float x\n"
								 "node y = sin x\n";
	canvas.Load(document);
	const std::string text = canvas.Save();
	for (const std::string_view kept :
		 {"parameter floot amount\n",
		  "wibble wobble\n",
		  "node a = mix 1 2\n",
		  "node b = add a later",
		  "call vec3 Noise.Turbulence uv 4"})
		CHECK(text.find(kept) != std::string::npos);
	// The function that never returned does now, and nothing is written twice.
	CHECK(text.find("return 0") != std::string::npos);
	CHECK(text.find("node y") == text.rfind("node y"));
	canvas.Load("");
	CHECK(canvas.Scopes().size() == 1);
	(void)Meaning(canvas.Save());
}

TEST_CASE("a module's functions are offered as nodes", "[studio][material]") {
	const auto functions = studio::MaterialGraphModuleFunctions(
		"Noise",
		"float Turbulence(vec2 at, float graph_scale) {\n\treturn 0.0;\n}\n"
		"vec3 Tint(in vec3 colour)\n{\n}\n"
		"void Hidden(vec2 a) {\n}\n"
		"float Out(out float a) {\n}\n"
		"float Declared(float a);\n"
		"\treturn vec3(1.0);\n"
	);
	REQUIRE(functions.size() == 2);
	CHECK(
		functions[0].Arguments ==
		std::vector<std::pair<std::string, std::string>>{{"vec2", "at"}, {"float", "scale"}}
	);
	CHECK(functions[1].Name == "Tint");

	MaterialGraphCanvas canvas;
	canvas.Load("output Albedo = 1\n", functions);
	MaterialGraphScope &surface = *canvas.Scopes()[0];
	const std::string def = "call.float Noise.Turbulence/2";
	REQUIRE(surface.Types.FindNode(def) != nullptr);
	REQUIRE(surface.Nodes.Apply(ang::edit::AddNode{{.Id = "t", .Def = def}}).Ok);
	REQUIRE(surface.Nodes.Apply(ang::edit::AddLink{{"t", "value", "output:Albedo", "value"}}).Ok);
	CHECK(canvas.Save().find("output Albedo = call float Noise.Turbulence 0 0") != std::string::npos);
}
