#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/materials/MaterialGraphs.hpp>
#include <engine/scene/materials/MaterialLayers.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scene.materialgraphs")

using namespace engine;
using namespace engine::scene;

namespace {
	// The dissolve the header shows.
	constexpr const char *DISSOLVE = R"(# A dissolve
parameter float amount = 0.3
parameter vec3 edge = 1, 0.45, 0.1
texture pattern
keyword GLOW
base default
node n = noise uv 12
node cut = step amount n
node rim = sub 1 (smoothstep amount (add amount 0.06) n)
output Albedo = mix base.Albedo edge rim
output@GLOW Emissive = mul edge (mul rim 4)
output Sparkle = add base.Sparkle rim
output Scattering = rim
discard cut
)";

	std::string ErrorOf(const char *document) {
		return CompileMaterialGraph(document, "g").Error;
	}
}

TEST_CASE("a dissolve graph compiles to a surface with its declarations", "[scene][material]") {
	const auto compiled = CompileMaterialGraph(DISSOLVE, "dissolve");
	INFO(compiled.Error);
	REQUIRE(compiled.Error.empty());
	const std::string &source = compiled.Source;
	CHECK(source.find("#pragma parameter float amount = 0.3") != std::string::npos);
	CHECK(source.find("#pragma texture pattern") != std::string::npos);
	CHECK(source.find("#pragma keyword GLOW") != std::string::npos);
	CHECK(source.find("void Surface(SurfaceInput i, inout SurfaceOutput o)") != std::string::npos);
	CHECK(source.find("DefaultSurface(i, o)") != std::string::npos);
	CHECK(source.find("#if GLOW") != std::string::npos);
	CHECK(source.find("discard") != std::string::npos);
	CHECK(source.find("o.Sparkle = ") != std::string::npos);
	CHECK(source.find("o.Scattering = ") != std::string::npos);
	// Each statement names its graph line, for compile errors.
	CHECK(source.find("#line 7 \"dissolve\"") != std::string::npos);
}

TEST_CASE("a graph names the line of what is wrong with it", "[scene][material]") {
	CHECK(ErrorOf("node a = add uv normal\n").starts_with("1: "));
	// Noise takes flat coordinates or a place in space.
	CHECK(ErrorOf("node a = noise uv 4\nnode b = noise position 4\n").empty());
	CHECK_FALSE(ErrorOf("node a = noise tint 4\n").empty());
	CHECK_FALSE(ErrorOf("node a = noise position uv\n").empty());
	CHECK(ErrorOf("node a = add uv normal\n").find("vec3") != std::string::npos);
	CHECK(ErrorOf("\nnode a = mul missing 2\n").starts_with("2: nothing called 'missing'"));
	CHECK_FALSE(ErrorOf("node a = uv.xyz\n").empty());
	CHECK_FALSE(ErrorOf("output Albedo = tint.xy\n").empty());
	CHECK_FALSE(ErrorOf("output Shine = 1\n").empty());
	CHECK_FALSE(ErrorOf("discard uv\n").empty());
	CHECK_FALSE(ErrorOf("node a = sample nothing uv\n").empty());
	CHECK_FALSE(ErrorOf("node a = 1\nparameter float late = 1\n").empty());
	CHECK_FALSE(ErrorOf("keyword A\nkeyword B\nkeyword C\nkeyword D\nkeyword E\n").empty());
	CHECK_FALSE(ErrorOf("node a = 1\nnode a = 2\n").empty());
	CHECK(ErrorOf("node a = vec3 uv 1\noutput Albedo = a\n").empty());
	CHECK(ErrorOf("output Roughness = 0.4\n").empty());
	// What a material's layout refuses is on the declaration, not on the whole shader.
	CHECK(ErrorOf("texture a\n\ntexture a\n") == "3: 'a' is declared twice");
	CHECK(ErrorOf("texture a\ntexture b\ntexture c\n").starts_with("3: "));
	CHECK(ErrorOf("parameter vec3 a = 1, 2\nnode b = a\n") == "1: 'a' needs one number per component");
	CHECK(
		ErrorOf("parameter vec4 a\nparameter vec4 b\nparameter vec4 c\nparameter vec4 d\nparameter float e\n")
			.starts_with("5: ")
	);
	CHECK(CompileMaterialGraph("texture a\ntexture a\nnode b = sample a uv\n", "g").Problems.size() == 1);
}

TEST_CASE("a Material names a graph as it names a script", "[scene][material]") {
	RegisterSceneComponents();
	RegisterSceneClasses();
	ecs::Store store("graphs");
	const auto graph = store.CreateInstance(MaterialGraphClass(), "Dissolve");
	REQUIRE(SetShaderSource(store, graph, DISSOLVE));
	const ShaderText text = ShaderTextOf(store, core::Name("Dissolve"));
	REQUIRE(text.Found);
	CHECK(text.Source == graph);
	CHECK(text.Code.find("void Surface(") != std::string::npos);
	// An edit that does not compile leaves the text it had and says why.
	REQUIRE(SetShaderSource(store, graph, "node a = add uv normal\n"));
	const ShaderText broken = ShaderTextOf(store, core::Name("Dissolve"));
	CHECK(broken.Code == text.Code);
	CHECK(broken.Error.starts_with("1: "));
	CHECK(broken.Revision > text.Revision);
	CHECK(ShaderErrorOf(store, graph) == broken.Error);
	// One that never compiled is a surface that says why.
	const auto never = store.CreateInstance(MaterialGraphClass(), "Never");
	REQUIRE(SetShaderSource(store, never, "node a = add uv normal\n"));
	CHECK(ShaderTextOf(store, core::Name("Never")).Code.starts_with("#error 1: "));
	// Mended, it moves on and has nothing to say.
	REQUIRE(SetShaderSource(store, graph, "output Roughness = 0.4\n"));
	const ShaderText mended = ShaderTextOf(store, core::Name("Dissolve"));
	CHECK(mended.Error.empty());
	CHECK(mended.Code != text.Code);
	CHECK(ShaderErrorOf(store, graph).empty());
}

TEST_CASE("every wrong statement is named once and what reads it is not blamed", "[scene][material]") {
	const auto compiled = CompileMaterialGraph(
		"node a = add uv normal\n"
		"node b = mul a 2\n"
		"node c = nosuch 1 2\n"
		"output Shine = b\n"
		"output Albedo = vec3 b 1\n",
		"g"
	);
	REQUIRE(compiled.Problems.size() == 3);
	CHECK(compiled.Problems[0].Line == 1);
	CHECK(compiled.Problems[1].Line == 3);
	CHECK(compiled.Problems[1].Message.find("nosuch") != std::string::npos);
	CHECK(compiled.Problems[2].Line == 4);
	CHECK(compiled.Error == "1: " + compiled.Problems[0].Message);
	CHECK(compiled.Source.empty());
	// A document from outside cannot exhaust the stack.
	std::string deep = "output Roughness = ";
	for (int level = 0; level < 100000; ++level)
		deep += "(abs ";
	CHECK(ErrorOf(deep.c_str()).find("deep") != std::string::npos);
}

TEST_CASE("a graph's functions see their arguments and nothing else", "[scene][material]") {
	const auto compiled = CompileMaterialGraph(
		"parameter float amount = 0.3\n"
		"function float Band float x float at\n"
		"node inner = smoothstep at (add at 0.06) x\n"
		"return sub 1 inner\n"
		"node inner = noise uv 12\n"
		"node rim = call Band inner amount\n"
		"output Roughness = rim\n",
		"g"
	);
	INFO(compiled.Error);
	REQUIRE(compiled.Error.empty());
	CHECK(compiled.Source.find("float Band(float graph_x, float graph_at) {") != std::string::npos);
	CHECK(compiled.Source.find("Band(graph_inner, amount)") != std::string::npos);
	CHECK(compiled.Source.find("float Band") < compiled.Source.find("void Surface"));
	CHECK(compiled.Functions.find("void Surface") == std::string::npos);

	constexpr const char *HEAD = "parameter float amount = 0.3\nfunction vec3 F vec3 a\n";
	const auto after = [&](const char *rest) { return ErrorOf((std::string(HEAD) + rest).c_str()); };
	CHECK(after("return mul a amount\n").find("arguments only") != std::string::npos);
	CHECK(after("return mul a time\n").find("arguments only") != std::string::npos);
	CHECK(after("return a.xy\n").find("vec3") != std::string::npos);
	CHECK(after("output Albedo = a\n").find("function") != std::string::npos);
	CHECK(after("node b = a\n").find("return") != std::string::npos);
	CHECK(after("return a\noutput Albedo = call F\n").find("takes 1") != std::string::npos);
	CHECK(after("return a\noutput Albedo = call F uv\n").find("vec2") != std::string::npos);
	CHECK(after("return a\noutput Albedo = call G normal\n").find("no function") != std::string::npos);
	// A float widens into an argument as it does into an operand.
	CHECK(after("return a\noutput Albedo = call F amount\n").empty());
	CHECK_FALSE(ErrorOf("return 1\n").empty());
}

TEST_CASE("a document reads into statements and writes back as it was", "[scene][material]") {
	const std::string document =
		"# Kept as it is\n"
		"parameter vec3 edge = 1, 0.45, 0.1 #@ 10 20\n"
		"\n"
		"node rim = sub 1 (smoothstep edge.x (add edge.y 0.06) uv.x) #@ 200 -40.5; 100 0; 50 60\n"
		"output@GLOW Emissive = mul edge (mul rim 4)\n"
		"function vec2 Turn vec2 at float angle\n"
		"return add at angle\n"
		"discard rim  # where it is gone #@ 3 4\n";
	const auto statements = ParseMaterialGraph(document);
	REQUIRE(statements.size() == 8);
	std::string written;
	for (const GraphStatement &statement : statements) {
		INFO(statement.Raw);
		CHECK(statement.Error.empty());
		written += FormatGraphStatement(statement) + "\n";
	}
	CHECK(written == document);
	const GraphStatement &rim = statements[3];
	CHECK(rim.Kind == GraphStatementKind::Node);
	CHECK(rim.Line == 4);
	REQUIRE(rim.Positions.size() == 3);
	CHECK(rim.Positions[0].Y == -40.5f);
	REQUIRE(rim.Value.Operands.size() == 2);
	REQUIRE(rim.Value.Operands[1].Nested.size() == 1);
	CHECK(rim.Value.Operands[1].Nested[0].Operation == "smoothstep");
	CHECK(statements[4].Keyword == "GLOW");
	CHECK(statements[7].Remark == "where it is gone");
	// A line that does not read is kept with its reason.
	const auto wrong = ParseMaterialGraph("node = 3\nwibble\n");
	REQUIRE(wrong.size() == 2);
	CHECK_FALSE(wrong[0].Error.empty());
	CHECK(wrong[1].Raw == "wibble");
}

TEST_CASE("one graph is many materials, built once for each keyword set in use", "[scene][material]") {
	RegisterSceneComponents();
	RegisterSceneClasses();
	ecs::Store store("instances");
	const auto graph = store.CreateInstance(MaterialGraphClass(), "Dissolve");
	REQUIRE(SetShaderSource(store, graph, DISSOLVE));
	const auto worn = [&](const char *keywords, float amount) {
		const auto part = store.CreateInstance(ecs::Classes::Find(core::Name("Part")), "part");
		const auto material = store.CreateInstance(MaterialClass(), "material");
		auto *held = store.GetMutable<MaterialRef>(material);
		held->Shader = core::Name("Dissolve");
		held->Keywords = core::Name(keywords);
		held->Parameters[0] = amount;
		held->ParameterMask = 1;
		REQUIRE(store.SetParent(material, part));
		return part;
	};
	const auto low = worn("", 0.2f), high = worn("", 0.8f), glowing = worn("GLOW", 0.5f);
	(void)worn("GLOW", 0.6f);
	SyncMaterials(store);
	const auto look = [&](ecs::Entity part) { return *store.Get<SurfaceAppearance>(part); };
	// Two instances with their own values are one shader.
	CHECK(look(low).Shader == look(high).Shader);
	CHECK(look(low).SharedParameters[0] == 0.2f);
	CHECK(look(high).SharedParameters[0] == 0.8f);
	const core::Name lit = look(glowing).Shader;
	CHECK(lit != look(low).Shader);
	// Two permutations, both asked for, are the two shaders built.
	const GraphPermutations use = GraphPermutationsOf(store, graph);
	CHECK(use.Declared == 2);
	CHECK(use.Used == std::vector<std::string>{"", "GLOW"});
	CHECK(use.Materials.size() == 4);
	std::vector<core::Name> demanded;
	CHECK(DemandedShaders(store, demanded) == 2);

	// A bad edit leaves the text and the name of both as they were.
	const ShaderText before = ShaderTextOf(store, lit);
	REQUIRE(SetShaderSource(store, graph, "keyword GLOW\nnode a = add uv normal\n"));
	SyncMaterials(store);
	CHECK(look(glowing).Shader == lit);
	CHECK(ShaderTextOf(store, lit).Code == before.Code);
	CHECK(ShaderTextOf(store, lit).Revision == before.Revision);
	CHECK_FALSE(ShaderErrorOf(store, graph).empty());

	// A graph with functions is a module of its name, and an edit moves the stamp.
	const auto library = store.CreateInstance(MaterialGraphClass(), "Lib");
	const uint64_t plain = ShaderModuleStamp(store);
	REQUIRE(SetShaderSource(store, library, "function float Half float x\nreturn mul x 0.5\n"));
	const uint64_t held = ShaderModuleStamp(store);
	CHECK(held != plain);
	const ShaderText module = ShaderModuleTextOf(store, core::Name("Lib"));
	REQUIRE(module.Found);
	CHECK(module.Code.find("float Half(") != std::string::npos);
	CHECK(module.Code.find("Surface") == std::string::npos);
	CHECK_FALSE(ShaderModuleTextOf(store, core::Name("Dissolve")).Found);
}
