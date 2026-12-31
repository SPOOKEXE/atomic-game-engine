#include "resources/MaterialSamplerAdmission.hpp"
#include "resources/ShaderAdmission.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/content/StockShaders.hpp>
#include <engine/scene/materials/MaterialGraphs.hpp>
#include <engine/scene/materials/MaterialLayers.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/ScatterStyle.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <span>

TEST_SUITE_ID("engine.render.shaderassembly")

using namespace engine;
using namespace engine::render;

namespace {
	const char *const PLAIN =
		"void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(i.UV, 0.0); }\n";
	const char *const LIT =
		"void Surface(SurfaceInput i, inout SurfaceOutput o) { DefaultSurface(i, o); }\n"
		"vec3 Light(SurfaceOutput s, LightSample l) {\n"
		"	return s.Albedo * l.Colour * l.Shadow * step(0.3, dot(s.Normal, l.Direction));\n"
		"}\n";

	ShaderModuleResolver From(std::map<std::string, std::string> held) {
		return [held = std::move(held)](std::string_view name) -> std::optional<std::string> {
			const auto found = held.find(std::string(name));
			return found == held.end() ? std::nullopt : std::optional(found->second);
		};
	}

	// The inputs the renderer binds for a fragment that shades a surface, and for
	// the vertex stages a `Vertex` hook replaces.
	constexpr ShaderSlots SURFACE_SLOTS{.Samplers = 16, .StorageBuffers = 1, .Uniforms = 3};
	constexpr std::array<ShaderSlots, VERTEX_STAGE_COUNT> VERTEX_SLOTS{{
		{.StorageBuffers = 6, .Uniforms = 2},
		{.StorageBuffers = 5, .Uniforms = 3},
		{.StorageBuffers = 6, .Uniforms = 2},
		{.StorageBuffers = 5, .Uniforms = 3},
		{.StorageBuffers = 8, .Uniforms = 2},
		{.StorageBuffers = 8, .Uniforms = 3},
		{.StorageBuffers = 8, .Uniforms = 2},
		{.StorageBuffers = 8, .Uniforms = 3},
	}};

	// Every program the engine assembles has to pass the check a game's has to.
	void Binds(std::span<const uint32_t> words, ShaderStage stage, const ShaderSlots &slots) {
		const auto refused = AdmitShaderSlots(words, stage, slots);
		INFO(refused.value_or(""));
		CHECK_FALSE(refused.has_value());
	}

	void Compiles(const ShaderAssembly &assembled) {
		REQUIRE(assembled.Error.empty());
		ShaderCompiler compiler;
		compiler.SetOptimise(true);
		for (const std::string *text : {&assembled.Forward, &assembled.GBuffer}) {
			const auto compiled = compiler.Compile(*text, ShaderStage::Fragment, "surface");
			INFO(compiled.Error);
			REQUIRE_FALSE(compiled.Failed);
			const auto refused = AdmitMaterialSamplers(compiled.SpirV);
			INFO(refused.value_or(""));
			CHECK_FALSE(refused.has_value());
			Binds(compiled.SpirV, ShaderStage::Fragment, SURFACE_SLOTS);
		}
	}
}

TEST_CASE("a surface compiles for both passes in every form it takes", "[render][shader]") {
	const auto plain = AssembleShader("plain", PLAIN, {});
	CHECK(plain.Surface);
	CHECK_FALSE(plain.Lit);
	Compiles(plain);
	const auto lit = AssembleShader("lit", LIT, {});
	CHECK(lit.Lit);
	Compiles(lit);

	// Every engine lobe is callable from a Light.
	Compiles(AssembleShader(
		"lobes",
		"#include \"engine/brdf\"\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) { DefaultSurface(i, o); o.Custom[0].x = "
		"SurfaceCurvature(); }\n"
		"vec3 Light(SurfaceOutput s, LightSample l) {\n"
		"	vec3 view = vec3(0, 0, 1);\n"
		"	float cosine = dot(s.Normal, l.Direction);\n"
		"	vec3 total = BrdfPreIntegrated(cosine, vec3(s.Custom[0].x)) + BrdfWrap(cosine, 0.5);\n"
		"	total += BrdfFresnel(view, l.Direction, vec3(0.04)) * BrdfGgx(s.Normal, view, l.Direction, "
		"0.3);\n"
		"	total += BrdfTransmission(s.Normal, l.Direction, 0.01, vec3(0.02));\n"
		"	total += BrdfSheen(s.Normal, view, l.Direction, 0.4) + BrdfStrand(s.Normal, view, l.Direction, "
		"40.0);\n"
		"	return total * l.Colour;\n"
		"}\n",
		{}
	));

	// A texture array is a sampler2DArray the material slots admit.
	const auto arrayed = AssembleShader(
		"arrayed",
		"#pragma texture details[3]\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) {\n"
		"	o.Albedo = texture(details, vec3(i.UV, float(detailsLayers() - 1))).rgb;\n}\n",
		{}
	);
	Compiles(arrayed);

	// A surface bakes into UV space through its own variant.
	const auto baked = AssembleShader("baked", LIT, {});
	REQUIRE_FALSE(baked.Bake.empty());
	ShaderCompiler compiler;
	const auto compiled = compiler.Compile(baked.Bake, ShaderStage::Fragment, "baked");
	INFO(compiled.Error);
	REQUIRE_FALSE(compiled.Failed);
	Binds(compiled.SpirV, ShaderStage::Fragment, SURFACE_SLOTS);

	// A material graph compiles in every permutation.
	constexpr const char *dissolve = R"(parameter float amount = 0.3
parameter vec3 edge = 1, 0.45, 0.1
texture pattern
keyword GLOW
node n = noise uv 12
node p = sample pattern meshuv
node cut = step amount (mul n p.a)
node rim = sub 1 (smoothstep amount (add amount 0.06) n)
output Albedo = mix base.Albedo edge rim
output@GLOW Emissive = mul edge (mul rim 4)
discard cut
)";
	const auto graph = scene::CompileMaterialGraph(dissolve, "dissolve");
	REQUIRE(graph.Error.empty());
	for (const std::string &prefix : {std::string(), std::string("#define GLOW 1\n")})
		Compiles(AssembleShader("dissolve", prefix + graph.Source, {}));
}

TEST_CASE("a content hook compiles into every particle, field and cloud program", "[render][shader]") {
	const auto hooked = AssembleShader(
		"tint",
		"vec4 Content(ContentInput i) { return vec4(i.Colour.rgb * vec3(i.UV, 1.0), i.Colour.a); }\n",
		{}
	);
	REQUIRE(hooked.Error.empty());
	CHECK(hooked.Content);
	CHECK_FALSE(hooked.Surface);
	CHECK(hooked.Forward == hooked.ContentPrograms[0]);
	ShaderCompiler compiler;
	// The counts `Renderer::AddContentShader` and `ContentLayerFor` declare.
	constexpr std::array<ShaderSlots, CONTENT_PROGRAM_COUNT> slots{{
		{.Samplers = 3, .Uniforms = 3},
		{.Samplers = 2, .Uniforms = 3},
		{.Samplers = 1, .Uniforms = 1, .WrittenImages = 1},
		{.Samplers = 4, .Uniforms = 1, .WrittenImages = 1},
		{.Samplers = 4, .Uniforms = 4},
		{.Samplers = 9, .Uniforms = 3},
	}};
	for (size_t index = 0; index < hooked.ContentPrograms.size(); ++index) {
		INFO("program " << index);
		const ShaderStage stage = IsContentCompute(index) ? ShaderStage::Compute : ShaderStage::Fragment;
		const auto compiled = compiler.Compile(hooked.ContentPrograms[index], stage, "tint");
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		Binds(compiled.SpirV, stage, slots[index]);
	}
	// The engine program owns every binding, so a hook declares none.
	const auto valued = AssembleShader(
		"valued",
		"#pragma parameter float gain = 1\nvec4 Content(ContentInput i) { return i.Colour * gain; }\n",
		{}
	);
	CHECK_FALSE(valued.Error.empty());
}

TEST_CASE("engine/wrinkle shades folds from a Tension channel anywhere it is named", "[render][shader]") {
	Compiles(AssembleShader(
		"folds",
		"#include \"engine/wrinkle\"\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) {\n"
		"	DefaultSurface(i, o);\n"
		"	vec4 t = i.Attributes[0];\n"
		"	vec3 n = WrinkleNormal(i.MeshUV * 50.0, TensionAxis(t), TensionCompression(t), 1.2, 1.5, 0.0);\n"
		"	float h = WrinkleHeight(i.MeshUV * 50.0, vec2(1, 0), t.x, WrinkleWavelength(1e-4, 1.0), 1.5, "
		"0.0);\n"
		"	o.Albedo = TensionDebugColour(t, 0.25) * (0.5 + 0.5 * n.z) + vec3(TensionStretch(t) + h);\n"
		"}\n",
		{}
	));
	// Named twice, it is pasted once.
	Compiles(AssembleShader(
		"twice",
		"#include \"engine/wrinkle\"\n#include \"engine/wrinkle\"\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(WrinkleNoise(i.UV.x, 1.0)); "
		"}\n",
		{}
	));
}

TEST_CASE("engine/ground reads the arrays and rows its user names", "[render][shader]") {
	const std::string head = "#pragma texture colours[4]\n#pragma texture reliefs[4]\n"
							 "#define GROUND_COLOURS colours\n#define GROUND_RELIEFS reliefs\n";
	const std::string body =
		"#include \"engine/ground\"\n"
		"GroundRow GroundRowOf(uint id) { return GroundRow(vec3(1), 4.0, vec3(0)); }\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) {\n"
		"	GroundSample ground = GroundMaterial(i.WorldPosition, dFdx(i.WorldPosition), "
		"dFdy(i.WorldPosition), "
		"i.Normal, uvec4(0, 1, 2, 3), vec4(1));\n"
		"	o.Albedo = ground.Albedo;\n	o.Normal = ground.Normal;\n	o.Roughness = ground.Roughness;\n"
		"	o.Occlusion = ground.Occlusion;\n}\n";
	Compiles(AssembleShader("ground", head + body, {}));
	Compiles(AssembleShader("tile", head + "#define GROUND_TOP_ONLY\n" + body, {}));
	Compiles(AssembleShader(
		"wide",
		head + "#define GROUND_WIDE\n" + body +
			"vec3 GroundWrapsOf(uint id) { return vec3(0); }\n"
			"bool GroundAlikeOf(uint id) { return false; }\nuint GroundSliceOf(uint id) { return id; }\n",
		{}
	));
}

// Which way the engine stores depth has changed once, and a script must not notice. What it reads
// is turned where it stands, what it writes is turned after its own `main`.
TEST_CASE("a script's own depth runs from the near plane to the far one", "[render][shader]") {
	const std::string turned = "vec4(gl_FragCoord.xy, 1.0 - gl_FragCoord.z, gl_FragCoord.w)";
	const std::string head = "#version 450\nlayout(location = 0) out vec4 c;\n";
	ShaderCompiler compiler;
	const auto whole = [&](const std::string &source, const ShaderModuleResolver &modules = {}) {
		const auto assembled = AssembleShader("whole", source, modules);
		REQUIRE(assembled.Error.empty());
		for (const bool optimised : {false, true}) {
			compiler.SetOptimise(optimised);
			const auto compiled = compiler.Compile(assembled.Forward, ShaderStage::Fragment, "whole");
			INFO(assembled.Forward << compiled.Error);
			REQUIRE_FALSE(compiled.Failed);
		}
		return assembled.Forward;
	};
	CHECK(
		whole(head + "void main() { vec4 all = gl_FragCoord; c = vec4(gl_FragCoord . z, all.z, 0, 1); }\n") ==
		head + "void main() { vec4 all = " + turned + "; c = vec4(" + turned + " . z, all.z, 0, 1); }\n"
	);
	// Longer names, comments and a declaration read nothing.
	for (const std::string &same :
		 {head +
			  "void main() { float my_gl_FragCoord = 1.0; c = vec4(my_gl_FragCoord); } // gl_FragCoord.z\n",
		  head + "/* gl_FragDepth */ layout(origin_upper_left) in vec4 gl_FragCoord;\n"
				 "void main() { c = vec4(1); }\n"})
		CHECK(whole(same) == same);
	// Every way out of the author's `main` ends in the engine's, and a promise turns with the value.
	const std::string written = whole(
		head + "layout(depth_less) out float gl_FragDepth;\n#define DEPTH gl_FragDepth\n"
			   "void main(void) { c = vec4(1); if (gl_FragCoord.x < 4.0) return; DEPTH = 0.5; }"
	);
	CHECK(written.find("layout(depth_greater) out float gl_FragDepth;") != std::string::npos);
	CHECK(written.find("void engineAuthorMain(void)") != std::string::npos);
	CHECK(written.find("engineAuthorMain();") > written.find("DEPTH = 0.5"));
	// Through a module, and in a surface for each of its passes.
	const auto modules = From(
		{{"deep", "float Deep() { return gl_FragCoord.z; }\nvoid Sink(float to) { gl_FragDepth = to; }\n"}}
	);
	const std::string through = whole(
		"#version 450\n#include \"deep\"\n" + head.substr(13) +
			"void main() { Sink(Deep()); c = vec4(1); }\n",
		modules
	);
	CHECK(through.find("return " + turned + ".z;") != std::string::npos);
	CHECK(through.find("engineAuthorMain();") != std::string::npos);
	const auto surface = AssembleShader(
		"sunk",
		"#include \"deep\"\nvoid Surface(SurfaceInput i, inout SurfaceOutput o) { Sink(Deep()); }\n",
		modules
	);
	Compiles(surface);
	CHECK(surface.GBuffer.find("engineAuthorMain();") != std::string::npos);
	const auto plain = AssembleShader("plain", PLAIN, {});
	CHECK(plain.Forward.find("engineAuthorMain") == std::string::npos);
	// A pass covers the picture and has no place in the scene.
	const auto pass = AssembleShader("p", "vec4 Pass(PassInput i) { return vec4(gl_FragCoord.z); }\n", {});
	CHECK(pass.Forward.find("return vec4(gl_FragCoord.z);") != std::string::npos);
	// The line in an error is the author's.
	const auto wrong = AssembleShader(
		"mine", head + "void main() {\n	gl_FragDepth = gl_FragCoord.z;\n	c = nope;\n}\n", {}
	);
	const auto failed = compiler.Compile(wrong.Forward, ShaderStage::Fragment, "mine");
	REQUIRE(failed.Failed);
	INFO(failed.Error);
	CHECK(failed.Error.find("mine:5:") != std::string::npos);
}

// The text of an included engine module is turned with the script around it. One that read or wrote
// its pixel's depth the engine's own way would come out wrong, so none may.
TEST_CASE("no engine module a script includes names the depth of its pixel", "[render][shader]") {
	const std::regex depth(R"(\bgl_FragDepth\b|\bgl_FragCoord\b(?!\.(x|y|xy)\b))");
	for (const char *named : {"gl_FragCoord.z", "gl_FragCoord.xyz", "gl_FragCoord;", "gl_FragDepth = 1.0;"})
		CHECK(std::regex_search(named, depth));
	size_t modules = 0;
	for (const auto &file : std::filesystem::directory_iterator(
			 engine::testing::SourceRoot() / "mono.engine/resources/shaders"
		 )) {
		const std::string stem = file.path().stem().string();
		if (!stem.starts_with("engine-")) continue;
		const auto text = EngineShaderModule("engine/" + stem.substr(7));
		if (!text) continue;
		++modules;
		std::match_results<std::string_view::const_iterator> found;
		INFO(stem);
		CHECK_FALSE(std::regex_search(text->begin(), text->end(), found, depth));
	}
	CHECK(modules >= 9);
}

TEST_CASE("includes resolve world modules once and name the author's file and line", "[render][shader]") {
	const auto modules = From(
		{{"a", "#include \"b\"\nfloat A() { return B(); }\n"},
		 {"b", "float B() { return 0.5; }\n"},
		 {"loop", "#include \"loop\"\n"}}
	);
	const std::string head = "#include \"b\"\n#include \"a\"\n";
	const auto good = AssembleShader(
		"s", head + "void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Roughness = A(); }\n", modules
	);
	Compiles(good);
	const auto refused = [&](std::string source) {
		return AssembleShader("s", source + PLAIN, modules).Error;
	};
	CHECK(refused("#include \"loop\"\n").find("includes itself") != std::string::npos);
	CHECK(refused("\n#include \"gone\"\n").starts_with("s:2: "));
	CHECK(refused("#include <b>\n").find("quoted") != std::string::npos);
	// A commented include is not one.
	CHECK(refused("// #include \"gone\"\n").empty());
	CHECK_FALSE(
		AssembleShader("s", "#version 450\n#include \"engine/brdf\"\nvoid main() {}\n", modules).Error.empty()
	);

	// A whole program is untouched without includes and expands them with.
	const std::string program =
		"#version 450\nlayout(location = 0) out vec4 c;\nvoid main() { c = vec4(1); }\n";
	const auto same = AssembleShader("p", program, {});
	CHECK(same.Forward == program);
	CHECK(same.GBuffer.empty());
	const auto expanded = AssembleShader(
		"p",
		"#version 450\n#include \"b\"\nlayout(location = 0) out vec4 c;\nvoid main() { c = vec4(B()); }\n",
		From({{"b", "float B() { return 0.5; }\n"}})
	);
	REQUIRE(expanded.Error.empty());
	ShaderCompiler compiler;
	const auto compiled = compiler.Compile(expanded.Forward, ShaderStage::Fragment, "p");
	INFO(compiled.Error);
	CHECK_FALSE(compiled.Failed);

	// Compile errors name the author's file and line.
	const auto own = AssembleShader(
		"mine", "\n\nvoid Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = nope; }\n", {}
	);
	const auto first = compiler.Compile(own.Forward, ShaderStage::Fragment, "mine");
	REQUIRE(first.Failed);
	INFO(first.Error);
	CHECK(first.Error.find("mine:3:") != std::string::npos);
	const auto other = AssembleShader(
		"mine", std::string("#include \"bad\"\n") + PLAIN, From({{"bad", "\nfloat Bad() { return nope; }\n"}})
	);
	const auto second = compiler.Compile(other.Forward, ShaderStage::Fragment, "mine");
	REQUIRE(second.Failed);
	INFO(second.Error);
	CHECK(second.Error.find("bad:2:") != std::string::npos);
}

TEST_CASE("editing a module recompiles the scripts that include it and no others", "[render][shader]") {
	scene::RegisterSceneComponents();
	scene::RegisterSceneClasses();
	gui::RegisterGuiClasses();
	ecs::Store store("modules");
	const auto select = [&](const char *name) {
		const auto material = store.CreateInstance(scene::MaterialClass(), "Material");
		store.GetMutable<scene::MaterialRef>(material)->Shader = core::Name(name);
	};
	const auto user = store.CreateInstance(scene::ShaderScriptClass(), "user");
	const auto alone = store.CreateInstance(scene::ShaderScriptClass(), "alone");
	const auto module = store.CreateInstance(scene::ShaderModuleClass(), "lib");
	REQUIRE(scene::SetShaderSource(store, module, "float Rough() { return 0.2; }\n"));
	REQUIRE(
		scene::SetShaderSource(
			store,
			user,
			"#include \"lib\"\nvoid Surface(SurfaceInput i, inout SurfaceOutput o) { o.Roughness = Rough(); "
			"}\n"
		)
	);
	REQUIRE(scene::SetShaderSource(store, alone, PLAIN));
	select("user");
	select("alone");
	ShaderLibrary library;
	CHECK(library.Refresh(store) == 2);
	REQUIRE(library.Find(core::Name("user")) != nullptr);
	CHECK_FALSE(library.Find(core::Name("user"))->GBufferSpirV.empty());
	CHECK(library.Refresh(store) == 0);

	REQUIRE(scene::SetShaderSource(store, module, "float Rough() { return 0.7; }\n"));
	CHECK(library.Refresh(store) == 1);
	CHECK(library.Changed().front() == core::Name("user"));

	// A broken module keeps the last good words and reports on the script.
	REQUIRE(scene::SetShaderSource(store, module, "float Rough() { return nope; }\n"));
	CHECK(library.Refresh(store) == 0);
	CHECK_FALSE(library.Find(core::Name("user"))->SpirV.empty());
	CHECK(scene::ShaderErrorOf(store, user).find("lib:1") != std::string::npos);
	CHECK(scene::ShaderErrorOf(store, alone).empty());
	// A world with a broken shader still saves.
	core::ByteWriter image;
	CHECK(store.Save(image));
	REQUIRE(scene::SetShaderSource(store, module, "float Rough() { return 0.4; }\n"));
	CHECK(library.Refresh(store) == 1);
	CHECK(scene::ShaderErrorOf(store, user).empty());
}

TEST_CASE("declared values compile and bad declarations name their line", "[render][shader]") {
	Compiles(AssembleShader(
		"declared",
		"#pragma parameter float a = 0.5 // half\n#pragma parameter vec4 b = 1, 2, 3, -4e-2\n"
		"#pragma parameter vec3 c\n#pragma texture one\n#pragma texture two\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) {\n"
		"	o.Albedo = c * a + b.rgb + texture(one, i.UV).rgb * texture(two, i.UV).rgb;\n}\n",
		{}
	));
	const auto refused = [](const char *line) {
		return AssembleShader("s", std::string("\n") + line + "\n" + PLAIN, {}).Error;
	};
	CHECK(refused("#pragma parameter vec5 a").starts_with("s:2: "));
	CHECK(refused("#pragma parameter vec2 a = 1").starts_with("s:2: "));
	CHECK(refused("#pragma parameter float a = 1, 2").starts_with("s:2: "));
	CHECK(refused("#pragma texture").starts_with("s:2: "));
	CHECK(refused("#pragma texture a\n#pragma texture b\n#pragma texture c").starts_with("s:4: "));
	CHECK(refused("#pragma optimize(off)").empty());
}

TEST_CASE("a composed layer stack compiles over maps, a Surface and a Light", "[render][shader]") {
	const std::string mud = "#pragma parameter float dirt = 0.5\n#pragma texture masks\n"
							"float Helper() { return dirt; }\n"
							"void Layer(SurfaceInput i, inout SurfaceOutput o) { o.Roughness = Helper(); }\n";
	const std::string paint =
		"void Layer(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(1, 0, 0); }\n";
	const auto modules = From({{"mud", mud}, {"paint", paint}});
	std::vector<scene::LayerSource> layers{
		{"mud", mud, "masks.g"},
		{"paint", paint, "", 1.0f, scene::LayerBlend::Multiply, scene::LAYER_ALBEDO},
		{"mud", mud, "masks.b", 1.0f, scene::LayerBlend::Screen},
		{"paint", paint, "", 1.0f, scene::LayerBlend::Add},
		{"mud", mud, "masks.r@attribute1", 1.0f, scene::LayerBlend::Height},
	};
	for (const std::string &base : {std::string(), std::string(PLAIN), std::string(LIT)}) {
		const auto composed = scene::ComposeLayers(base, layers);
		REQUIRE(composed.Error.empty());
		const auto assembled = AssembleShader("layered", composed.Source, modules);
		CHECK(assembled.Surface);
		CHECK(assembled.Lit == (base == LIT));
		Compiles(assembled);
	}
}

TEST_CASE("the stock Wet and RainDrops layers compile and bring the rain modules once", "[render][shader]") {
	const std::string wet(*scene::StockShaderModule("Wet"));
	const std::string drops(*scene::StockShaderModule("RainDrops"));
	const auto modules = From({{"Wet", wet}, {"RainDrops", drops}});
	// RainDrops alone has to bring engine/wet and, through it, engine/rain.
	scene::LayerSource wetLayer, dropsLayer;
	wetLayer.Module = "Wet";
	wetLayer.Code = wet;
	dropsLayer.Module = "RainDrops";
	dropsLayer.Code = drops;
	const std::vector<std::vector<scene::LayerSource>> stacks{{wetLayer, dropsLayer}, {dropsLayer}};
	for (const auto &layers : stacks)
		for (const std::string &base : {std::string(), std::string(LIT)}) {
			const auto composed = scene::ComposeLayers(base, layers);
			REQUIRE(composed.Error.empty());
			const auto assembled = AssembleShader("rained", composed.Source, modules);
			INFO(assembled.Error);
			Compiles(assembled);
			// engine/raindrops brings engine/wet, which brings engine/rain, once each.
			const auto count = [&](std::string_view text) {
				size_t found = 0;
				for (size_t at = assembled.GBuffer.find(text); at != std::string::npos;
					 at = assembled.GBuffer.find(text, at + 1))
					++found;
				return found;
			};
			CHECK(count("uniform sampler2D rainExposureImage") == 1);
			CHECK(count("uniform sampler2DArray surfaceWetnessImage") == 1);
		}
	// A surface that never asks for them declares neither sampler.
	const auto plain = AssembleShader("plain", PLAIN, {});
	CHECK(plain.GBuffer.find("rainExposureImage") == std::string::npos);
	// They need a surface, like every engine module.
	CHECK_FALSE(AssembleShader("whole", "#include \"engine/wet\"\nvoid main() {}\n", {}).Error.empty());
	CHECK(EngineModuleNeeds("engine/raindrops") == std::optional<std::string_view>("engine/wet"));
	CHECK(AlwaysPresentEngineModule("engine/brdf"));
	CHECK_FALSE(AlwaysPresentEngineModule("engine/rain"));
}

TEST_CASE("every surface shader the engine ships compiles for each stage it draws in", "[render][shader]") {
	ShaderCompiler compiler;
	REQUIRE_FALSE(scene::StockShaderFiles().empty());
	for (const scene::StockShaderFile &file : scene::StockShaderFiles()) {
		INFO(file.Name());
		const auto assembled = AssembleShader(file.Name(), file.Source, {});
		INFO(assembled.Error);
		CHECK(assembled.Surface);
		Compiles(assembled);
		for (size_t stage = 0; stage < assembled.Vertex.size(); ++stage) {
			// The motion image and the maps of shadows draw one that moves nothing with the
			// engine's own stage, and only a coat of layers has fins.
			if (stage >= size_t(VertexStage::Shadow) && assembled.Vertex[stage].empty()) continue;
			REQUIRE_FALSE(assembled.Vertex[stage].empty());
			const auto compiled = compiler.Compile(assembled.Vertex[stage], ShaderStage::Vertex, file.Name());
			INFO(compiled.Error);
			REQUIRE_FALSE(compiled.Failed);
			Binds(compiled.SpirV, ShaderStage::Vertex, VERTEX_SLOTS[stage]);
		}
	}
}

TEST_CASE("a pass names the images it reads and compiles for its stage", "[render][shader]") {
	const auto pass = AssembleShader(
		"reader",
		"#pragma image blur\n#pragma image mask\n"
		"vec4 Pass(PassInput i) { return blur(i.UV) * mask(i.UV).a; }\n",
		{}
	);
	REQUIRE(pass.Error.empty());
	CHECK(pass.Images == std::vector<std::string>{"blur", "mask"});
	ShaderCompiler compiler;
	const auto compiled = compiler.Compile(pass.Forward, ShaderStage::Fragment, "reader");
	INFO(compiled.Error);
	REQUIRE_FALSE(compiled.Failed);
	Binds(compiled.SpirV, ShaderStage::Fragment, {.Samplers = 10, .Uniforms = 1});
	CHECK_FALSE(
		AssembleShader(
			"surface", "#pragma image blur\nvoid Surface(SurfaceInput i, inout SurfaceOutput o) {}\n", {}
		)
			.Error.empty()
	);
	CHECK_FALSE(AssembleShader(
					"many",
					"#pragma image a\n#pragma image b\n#pragma image c\n#pragma image d\n#pragma image e\n"
					"vec4 Pass(PassInput i) { return vec4(0); }\n",
					{}
	)
					.Error.empty());

	const auto scatter = AssembleShader(
		"scatter",
		"#pragma image source\n"
		"void Compute(PassInput i, ivec2 pixel) { Store(pixel.yx, source(i.UV) + Colour(i.UV)); }\n",
		{}
	);
	REQUIRE(scatter.Error.empty());
	CHECK(scatter.Pass);
	CHECK(scatter.Compute);
	const auto computed = compiler.Compile(scatter.Forward, ShaderStage::Compute, "scatter");
	INFO(computed.Error);
	REQUIRE_FALSE(computed.Failed);
	Binds(computed.SpirV, ShaderStage::Compute, {.Samplers = 10, .Uniforms = 1, .WrittenImages = 1});
}

TEST_CASE("a shader that never names the clock is known to draw the same at any time", "[render][shader]") {
	const auto timed = [](const char *source, const ShaderModuleResolver &modules = {}) {
		const auto assembled = AssembleShader("look", source, modules);
		INFO(source << ": " << assembled.Error);
		CHECK(assembled.Error.empty());
		return assembled.Timed;
	};
	CHECK_FALSE(timed("vec4 Pass(PassInput i) { return Colour(i.UV).gbra; } // Time\n"));
	CHECK_FALSE(timed("void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(1); }\n"));
	CHECK(timed("vec4 Pass(PassInput i) { return vec4(fract(i.Time)); }\n"));
	CHECK(timed("vec4 Pass(PassInput i) { return vec4(lighting.View.x); }\n"));
	const ShaderModuleResolver modules = [](std::string_view name) -> std::optional<std::string> {
		if (name != "grain") return std::nullopt;
		return "float Grain(PassInput i) { return fract(i.Time); }\n";
	};
	CHECK(timed("#include \"grain\"\nvec4 Pass(PassInput i) { return vec4(Grain(i)); }\n", modules));
	// A whole program is not looked into.
	CHECK(timed("#version 450\nlayout(location = 0) out vec4 c;\nvoid main() { c = vec4(1); }\n"));
}

TEST_CASE("a surface's Vertex runs in every engine vertex stage", "[render][shader]") {
	const auto assembled = AssembleShader(
		"swaying",
		"#pragma parameter float sway = 0.1\n"
		"void Vertex(inout VertexInput v) {\n"
		"	v.Position.x += sin(v.Time + v.Origin.y) * sway * v.Attribute[0].x;\n"
		"}\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(sway); }\n",
		{}
	);
	REQUIRE(assembled.Error.empty());
	ShaderCompiler compiler;
	for (size_t index = 0; index < assembled.Vertex.size(); ++index) {
		const std::string &stage = assembled.Vertex[index];
		if (index == size_t(VertexStage::Fin) || index == size_t(VertexStage::PackedFin)) {
			CHECK(stage.empty());
			continue;
		}
		REQUIRE_FALSE(stage.empty());
		const auto compiled = compiler.Compile(stage, ShaderStage::Vertex, "swaying");
		INFO(compiled.Error);
		CHECK_FALSE(compiled.Failed);
	}
	// One that leaves the vertices where they are needs no motion of its own, and no shadow
	// if it leaves the picture as well.
	bool outlines = false;
	const auto placing = [&](const std::string &body) {
		const auto one = AssembleShader(
			"placing",
			"void Vertex(inout VertexInput v) { " + body +
				"\n}\nvoid Surface(SurfaceInput i, inout SurfaceOutput o) {}\n",
			{}
		);
		REQUIRE_FALSE(one.Vertex[size_t(VertexStage::PackedOpaque)].empty());
		outlines = !one.Vertex[size_t(VertexStage::Shadow)].empty();
		CHECK(outlines == !one.Vertex[size_t(VertexStage::PackedShadow)].empty());
		const bool moves = !one.Vertex[size_t(VertexStage::Velocity)].empty();
		CHECK(moves == !one.Vertex[size_t(VertexStage::PackedVelocity)].empty());
		return moves;
	};
	CHECK(placing("Inflate(v, 0.1);"));
	CHECK(placing("MoveLocal(v, vec3(1.0));"));
	CHECK(placing("Blow(v, v.Origin, 2.0, 0.3, 0.1);"));
	CHECK(outlines);
	CHECK_FALSE(placing("PassObjectSpace(v); // not its Position"));
	CHECK_FALSE(outlines);
	CHECK_FALSE(placing("v.UV.x += v.Time;"));
	CHECK(outlines);
	// A coat casts no shadow, and reading where the vertex is moves nothing.
	CHECK(
		placing("vec3 skin = v.Position; GrowShell(v, 0.1 + 0.01 * sin(dot(v.Position, skin)), vec3(0.0));")
	);
	CHECK_FALSE(outlines);
	for (const char *moved : {
			 "v.Position.y += 0.1;",
			 "v.Position = v.Origin;",
			 "v . Position . xz *= 1.1;",
			 "v.Position[1] = 0.0;",
			 "v.Shell = 1.0;",
			 "MoveLocal(v, vec3(0.1));",
		 }) {
		INFO(moved);
		CHECK(placing(std::string(moved) + " GrowShell(v, 0.1, vec3(0.0));"));
		CHECK(outlines);
	}
	// The fragment stages are untouched by it.
	Compiles(assembled);
	// A mistake in Vertex names the author's line.
	const auto broken = AssembleShader(
		"broken",
		"void Surface(SurfaceInput i, inout SurfaceOutput o) {}\n\n"
		"void Vertex(inout VertexInput v) {\n	v.Position += nothing;\n}\n",
		{}
	);
	REQUIRE(broken.Error.empty());
	const auto failed = compiler.Compile(broken.Vertex[0], ShaderStage::Vertex, "broken");
	CHECK(failed.Failed);
	CHECK(failed.Error.find("broken:4") != std::string::npos);
	// Without one there is nothing to place.
	CHECK(AssembleShader("plain", "void Surface(SurfaceInput i, inout SurfaceOutput o) {}", {})
			  .Vertex[0]
			  .empty());
}

TEST_CASE("the shader numbers the choices of a stack as the engine does", "[render][shader]") {
	std::ifstream file(testing::SourceRoot() / "mono.engine/resources/shaders/engine-scatter-stack.glsl");
	const std::string stack((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	REQUIRE_FALSE(stack.empty());
	size_t named = 0;
	for (const scene::StyleEnum *const choice : scene::ShellEnums())
		for (size_t at = 0; at < choice->Members.size(); ++at, ++named) {
			// `Dome` of `ShellShape` is `SHELL_SHAPE_DOME`.
			REQUIRE(choice->Name.starts_with("Shell"));
			std::string name = "SHELL_" + std::string(choice->Name.substr(5)) + "_";
			name += choice->Members[at];
			for (char &letter : name)
				letter = static_cast<char>(std::toupper(static_cast<unsigned char>(letter)));
			INFO(name);
			CHECK(stack.find(name + " = " + std::to_string(at)) != std::string::npos);
		}
	const std::regex constant("SHELL_(SHAPE|NOISE|MIX)_[A-Z]+ = ");
	const std::sregex_iterator first(stack.begin(), stack.end(), constant), last;
	CHECK(static_cast<size_t>(std::distance(first, last)) == named);
}

TEST_CASE("a surface of shells knows its layer in every stage and stands up fins", "[render][shader]") {
	const std::string body =
		"#pragma shells 12 height\n#pragma parameter float height = 0.2\n"
		"#include \"engine/shell\"\n"
		"void Vertex(inout VertexInput v) { GrowShell(v, height, vec3(0.0)); }\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) {\n"
		"	Shell k = ReadShell(i);\n	if (!ReadStrand(k, EvenCoat(40.0)).Solid) discard;\n"
		"	o.Albedo = vec3(i.Shell);\n}\n";
	const auto assembled = AssembleShader("coat", body, {});
	Compiles(assembled);
	CHECK(assembled.Shells.Count == 12);
	CHECK(assembled.Shells.Default[0] == 0.2f);
	ShaderCompiler compiler;
	for (size_t stage = 0; stage < assembled.Vertex.size(); ++stage) {
		INFO("stage " << stage);
		// Its shadow is that of the skin.
		if (stage == size_t(VertexStage::Shadow) || stage == size_t(VertexStage::PackedShadow)) {
			CHECK(assembled.Vertex[stage].empty());
			continue;
		}
		REQUIRE_FALSE(assembled.Vertex[stage].empty());
		const auto compiled = compiler.Compile(assembled.Vertex[stage], ShaderStage::Vertex, "coat");
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		Binds(compiled.SpirV, ShaderStage::Vertex, VERTEX_SLOTS[stage]);
	}
	// Both of the modules with noise in them fit one script.
	Compiles(AssembleShader("both", "#include \"engine/look\"\n" + body, {}));
	// One whose pieces are found ahead can ask whether its program draws them.
	Compiles(AssembleShader(
		"grown",
		"#pragma shells 12 height\n#pragma points height off\n#pragma parameter float height = 0.2\n"
		"#pragma parameter float off = 0\n#include \"engine/shell\"\n"
		"void Vertex(inout VertexInput v) { GrowShell(v, height, vec3(0.0)); }\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) {\n"
		"	if (surfacePoint) o.Albedo = vec3(i.Attributes[2].xyz);\n}\n",
		{}
	));
	// Layers that nothing moves apart would be drawn over one another.
	const auto still = AssembleShader(
		"still",
		"#pragma shells 12 height\n#pragma parameter float height = 0.2\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) {}\n",
		{}
	);
	CHECK_FALSE(still.Error.empty());
}
