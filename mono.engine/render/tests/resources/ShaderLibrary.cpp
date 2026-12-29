// The route from a name in a world to SPIR-V, and the order it resolves in.
//
// **No device anywhere in this file, which is what makes the route testable at
// all.** `render/AGENTS.md` is explicit that a header needing a GPU has no unit
// suite, and this one deliberately does not need one: `libshaderc` compiles
// without a driver, a staged `.spv` is a file, and everything in between is a
// name lookup. What a device is needed for is turning the words into a pipeline,
// and that is the one thing `ShaderLibrary` does not do.
//
// The half of D00110 that lives here is the resolution order - a `ShaderScript`
// in the world first, an installed cooked material next, an engine built-in after, a diagnostic last -
// because that is what makes a default shader file reachable by name rather than a file nothing loads.

#include "RenderTypes.hpp"
#include "resources/ShaderPrograms.hpp"

#include <engine/assets/Shader.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/resources/ShaderBake.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/resources/Shaders.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/content/ShaderLens.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/materials/MaterialGraphs.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.render.shaderlibrary")

namespace fs = std::filesystem;

using engine::core::Name;
using engine::core::Paths;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::render::BuiltInShaderNames;
using engine::render::ShaderEdits;
using engine::render::ShaderLibrary;
using engine::render::ShaderModule;
using engine::render::ShaderPrograms;
using engine::scene::LensShaderClass;
using engine::scene::MaterialClass;
using engine::scene::MaterialRef;
using engine::scene::SetShaderSource;
using engine::scene::ShaderScriptClass;

namespace {
	// The first word of a SPIR-V module - what separates "some bytes" from
	// "SPIR-V", the same check `tests/ShaderCompiler.cpp` makes.
	constexpr uint32_t SPIRV_MAGIC = 0x07230203u;

	// A fragment shader that compiles. Deliberately trivial: what is being
	// tested here is the route, and `tests/ShaderCompiler.cpp` owns the
	// compiler's own behaviour.
	constexpr const char *VALID = R"(#version 450
layout(location = 0) out vec4 outColour;
void main() { outColour = vec4(1.0); }
)";

	// The assets override is process-wide state, so a case that leaves it set
	// breaks every later one - `engine.resources.shaders` carries the guard.
	struct Staged {
		fs::path Root;

		explicit Staged(const char *leaf) {
			Root = fs::temp_directory_path() / leaf;
			fs::remove_all(Root);
			fs::create_directories(Root / "shaders" / "resources");
			Paths::SetAssetsOverride(Root);
		}

		~Staged() {
			Paths::SetAssetsOverride({});
			std::error_code ignored;
			fs::remove_all(Root, ignored);
		}

		// Writes a stand-in for what `glslc` stages, so the built-in half of the
		// resolution can be exercised without a build having run.
		void Write(const char *file, uint32_t first) const {
			const std::vector<uint32_t> words{first, 0x00010000u, 0u, 1u};
			std::ofstream out(
				engine::resources::Shader(file, engine::resources::ShaderForm::SpirV), std::ios::binary
			);
			out.write(reinterpret_cast<const char *>(words.data()), 16);
		}
	};

	Store Fresh(const char *name) {
		engine::scene::RegisterSceneComponents();
		engine::scene::RegisterSceneClasses();
		engine::gui::RegisterGuiClasses();
		ShaderScriptClass();
		LensShaderClass();
		return Store(name);
	}

	// A material naming `shader`, so the world asks for it.
	void Select(Store &store, const char *shader) {
		const Entity material = store.CreateInstance(MaterialClass(), "Material");
		REQUIRE(material != NULL_ENTITY);
		store.GetMutable<MaterialRef>(material)->Shader = Name(shader);
	}
	// A surface that is drawn with a shader, as `ResolveMaterials` leaves one.
	Entity Wear(Store &store, const char *shader) {
		const Entity row = store.Create();
		store.Set(row, engine::scene::SurfaceAppearance{.Shader = Name(shader)});
		return row;
	}

	// An `ImageLabel` naming `shader` directly, so the world asks for it the
	// other way `gui::DemandedShaders` covers.
	void SelectImage(Store &store, const char *shader) {
		const Entity label = store.CreateInstance(engine::gui::GuiClass("ImageLabel"), "Picture");
		REQUIRE(label != NULL_ENTITY);
		store.GetMutable<engine::gui::Picture>(label)->Shader = Name(shader);
	}

	// A shader script called `name` holding `code`.
	Entity Author(Store &store, const char *name, const char *code) {
		const Entity script = store.CreateInstance(ShaderScriptClass(), name);
		REQUIRE(script != NULL_ENTITY);
		REQUIRE(SetShaderSource(store, script, code));
		return script;
	}

	engine::assets::ShaderData CookedMaterial(const char *source = VALID) {
		engine::render::ShaderCompiler compiler;
		const auto compiled = compiler.Compile(source, engine::render::ShaderStage::Fragment, "material");
		REQUIRE_FALSE(compiled.Failed);
		engine::assets::ShaderData data;
		data.CompilerVersion = "shaderc.test";
		data.OptimizerVersion = "none";
		data.TranslatorVersion = "none";
		data.ShaderAbi = "atomic.material.v1";
		data.TargetEnvironment = "vulkan1.0";
		engine::assets::ShaderVariant variant;
		variant.Name = "material";
		variant.Stage = "fragment";
		engine::core::ByteWriter bytes;
		for (const auto word : compiled.SpirV)
			bytes.WriteUInt32(word);
		variant.Payloads.push_back({"spirv", "main", "spirv1.0", bytes.TakeBytes()});
		data.Variants.push_back(std::move(variant));
		REQUIRE(data.IsValid());
		return data;
	}
}

TEST_CASE("cooked material variants retain owner scoped last good modules", "[render][shaderlibrary]") {
	ShaderLibrary library;
	Store first = Fresh("shaderlibrary.cooked.first");
	Store second = Fresh("shaderlibrary.cooked.second");
	const Name name("cooked-material.ashader"), owner("cooked-first"), other("cooked-second");
	Select(first, name.Text().data());
	Select(second, name.Text().data());
	auto data = CookedMaterial();
	engine::core::ByteWriter encoded;
	REQUIRE(engine::assets::Shader::Write(encoded, data));
	engine::core::ByteReader encodedReader(encoded.Bytes());
	engine::assets::ShaderData decoded;
	REQUIRE(engine::assets::Shader::Read(encodedReader, decoded));
	REQUIRE(encodedReader.Remaining() == 0);
	data = std::move(decoded);
	REQUIRE_FALSE(library.InstallCooked(name, data, "material", owner));
	CHECK(library.Refresh(first, owner) == 1);
	REQUIRE(library.Find(name, owner));
	const auto accepted = library.Find(name, owner)->CodeHash;
	CHECK(library.Find(name, owner)->Error.empty());
	CHECK(library.Refresh(first, owner) == 0);
	CHECK(library.Refresh(second, other) == 1);
	CHECK_FALSE(library.Find(name, other)->Error.empty());
	CHECK_FALSE(library.Find(name));
	CHECK(library.InstallCooked(name, data, "not-declared", owner));
	data.ShaderAbi = "another.vertex.v1";
	CHECK(library.InstallCooked(name, data, "material", owner));
	CHECK(library.Find(name, owner)->CodeHash == accepted);
	CHECK(library.Refresh(first, owner) == 0);
	const auto replacement =
		CookedMaterial("#version 450\nlayout(location=0)out vec4 c;void main(){c=vec4(0.25);}");
	REQUIRE_FALSE(library.InstallCooked(name, replacement, "material", owner));
	CHECK(library.Refresh(first, owner) == 1);
	CHECK(library.Find(name, owner)->CodeHash != accepted);
	CHECK(library.DropOwner(owner) == 1);
	CHECK_FALSE(library.Find(name, owner));
	CHECK(library.Refresh(first, owner) == 1);
	CHECK_FALSE(library.Find(name, owner)->Error.empty());
}

TEST_CASE(
	"cooked material resolution preserves authored precedence and recovers after removal",
	"[render][shaderlibrary]"
) {
	ShaderLibrary library;
	Store store = Fresh("shaderlibrary.cooked.override");
	const Name name("override.ashader"), owner("override-owner");
	Select(store, "override.ashader");
	const auto data = CookedMaterial();
	REQUIRE_FALSE(library.InstallCooked(name, data, "material", owner));
	REQUIRE(library.Refresh(store, owner) == 1);
	const auto cookedHash = library.Find(name, owner)->CodeHash;
	const Entity script = Author(
		store, "override.ashader", "#version 450\nlayout(location=0)out vec4 c;void main(){c=vec4(0.0);}"
	);
	REQUIRE(library.Refresh(store, owner) == 1);
	const auto authoredHash = library.Find(name, owner)->CodeHash;
	CHECK(authoredHash != cookedHash);
	REQUIRE_FALSE(library.InstallCooked(name, data, "material", owner));
	CHECK(library.Refresh(store, owner) == 0);
	CHECK(library.Find(name, owner)->CodeHash == authoredHash);
	store.Destroy(script);
	REQUIRE(library.Refresh(store, owner) == 1);
	CHECK(library.Find(name, owner)->CodeHash == cookedHash);
	CHECK_FALSE(library.Find(name, owner)->Authored);
}

TEST_CASE("cooked material owner retirement releases bounded installed modules", "[render][shaderlibrary]") {
	ShaderLibrary library;
	const Name owner("bounded-cooked-owner");
	const auto data = CookedMaterial();
	for (size_t index = 0; index != 256; ++index) {
		REQUIRE_FALSE(
			library.InstallCooked(Name("bounded-" + std::to_string(index)), data, "material", owner)
		);
	}
	const auto refused = library.InstallCooked(Name("one-too-many"), data, "material", owner);
	REQUIRE(refused);
	CHECK(refused->find("budget") != std::string::npos);
	// A full owner rejects before cloning words or reflecting an incompatible block.
	const auto incompatible = CookedMaterial(
		"#version 450\nlayout(set=3,binding=0)uniform Lighting{vec2 Direction;}lighting;"
		"layout(location=0)out vec4 c;void main(){c=vec4(lighting.Direction,0,1);}"
	);
	const auto preflight = library.InstallCooked(Name("bad-after-budget"), incompatible, "material", owner);
	REQUIRE(preflight);
	CHECK(preflight->find("budget") != std::string::npos);
	CHECK(library.DropOwner(owner) == 0);
	CHECK_FALSE(library.InstallCooked(Name("after-retirement"), data, "material", owner));
}

// A fragment that reads all four editable mesh channels at the locations
// `opaque.vert` writes them.
constexpr const char *CHANNELS = R"(#version 450
layout(location = 11) in vec4 inAttribute0;
layout(location = 12) in vec4 inAttribute1;
layout(location = 13) in vec4 inAttribute2;
layout(location = 14) in vec4 inAttribute3;
layout(location = 0) out vec4 outColour;
void main() { outColour = inAttribute0 + inAttribute1 * 0.5 + inAttribute2 * 0.25 + inAttribute3 * 0.125; }
)";

TEST_CASE(
	"cooked material install checks its fragment against the fixed vertex stage and host blocks",
	"[render][shaderlibrary]"
) {
	ShaderLibrary library;
	const Name owner("owner");

	// An input the fixed vertex stage does not write is refused, naming the location.
	const auto wrongInput = CookedMaterial(
		"#version 450\nlayout(location=4)in vec3 uv;layout(location=0)out vec4 c;void main(){c=vec4(uv,1.0);}"
	);
	const auto inputError = library.InstallCooked(Name("wrong-input.ashader"), wrongInput, "material", owner);
	REQUIRE(inputError);
	CHECK(inputError->find("location 4") != std::string::npos);
	CHECK(library.Size() == 0);

	// The editable mesh channels are interpolated float4s, so a flat read is refused.
	CHECK_FALSE(library.InstallCooked(Name("regions.ashader"), CookedMaterial(CHANNELS), "material", owner));
	const auto flat = CookedMaterial(
		"#version 450\nlayout(location=11)flat in vec4 a;layout(location=0)out vec4 c;void main(){c=a;}"
	);
	CHECK(library.InstallCooked(Name("flat.ashader"), flat, "material", owner));

	const auto wrongLayout = CookedMaterial(
		"#version 450\nlayout(set=3,binding=0)uniform Lighting{vec2 Direction;}lighting;"
		"layout(location=0)out vec4 c;void main(){c=vec4(lighting.Direction,0,1);}"
	);
	const auto layoutError =
		library.InstallCooked(Name("wrong-layout.ashader"), wrongLayout, "material", owner);
	REQUIRE(layoutError);
	CHECK(layoutError->find("uniform") != std::string::npos);

	// A prefix of the host blocks with their array and matrix packing is accepted;
	// the same blocks with row-major matrices are not.
	const std::string source =
		"#version 450\nlayout(set=3,binding=0)uniform Lighting{vec4 Direction;}lighting;"
		"layout(set=3,binding=1)uniform Lights{vec4 Position[" +
		std::to_string(engine::render::MAX_SCENE_LIGHTS) + "];vec4 Colour[" +
		std::to_string(engine::render::MAX_SCENE_LIGHTS) + "];vec4 Direction[" +
		std::to_string(engine::render::MAX_SCENE_LIGHTS) +
		"];vec4 Count;}lights;"
		"layout(set=3,binding=2)uniform Beams{mat4 Light[" +
		std::to_string(engine::render::MAX_PORTAL_BEAMS) + "];mat4 Back[" +
		std::to_string(engine::render::MAX_PORTAL_BEAMS) + "];vec4 Plane[" +
		std::to_string(engine::render::MAX_PORTAL_BEAMS) + "];vec4 Region[" +
		std::to_string(engine::render::MAX_PORTAL_BEAMS) +
		"];vec4 Count;}beams;"
		"layout(location=0)out vec4 c;void "
		"main(){c=lighting.Direction+lights.Position[0]+beams.Light[0]*vec4(1);}";
	CHECK_FALSE(
		library.InstallCooked(Name("packed.ashader"), CookedMaterial(source.c_str()), "material", owner)
	);
	std::string changed = source;
	const auto matrix = changed.find("uniform Beams");
	const auto layout = changed.rfind("layout(set=3,binding=2)", matrix);
	changed.replace(
		layout, std::string("layout(set=3,binding=2)").size(), "layout(set=3,binding=2,row_major)"
	);
	CHECK(library.InstallCooked(Name("packed.ashader"), CookedMaterial(changed.c_str()), "material", owner));
}

TEST_CASE("every door that names a shader compiles it once by name", "[render][shaders]") {
	Store store = Fresh("library.doors");
	Author(store, "Toon", VALID);
	Author(store, "Regions", CHANNELS);
	Author(store, "Sepia", VALID);
	ShaderLibrary library;

	// An ImageLabel naming a shader directly is a door of its own.
	SelectImage(store, "Toon");
	REQUIRE(library.Refresh(store) == 1);
	const ShaderModule *module = library.Find(Name("Toon"));
	REQUIRE(module != nullptr);
	REQUIRE(module->Error.empty());
	REQUIRE_FALSE(module->SpirV.empty());
	REQUIRE(module->SpirV.front() == SPIRV_MAGIC);
	REQUIRE_FALSE(module->BuiltIn);
	CHECK(module->Capabilities.Instructions > 0);
	CHECK(module->Optimizations.size() == 2);

	// **One, not two.** A material asking for the shader its interface already
	// asked for shares the module rather than compiling it again.
	Select(store, "Toon");
	REQUIRE(library.Refresh(store) == 0);
	REQUIRE(library.Find(Name("Toon")) != nullptr);

	// A script may read the editable mesh attribute channels `opaque.vert` writes.
	Select(store, "Regions");
	REQUIRE(library.Refresh(store) == 1);
	module = library.Find(Name("Regions"));
	REQUIRE(module != nullptr);
	INFO(module->Error);
	REQUIRE(module->Error.empty());
	REQUIRE_FALSE(module->SpirV.empty());

	// A world's postprocess shader goes through the same door, and switching
	// away stops asking for it exactly as dropping a material's selection does.
	engine::scene::SetPostProcessShader(store, Name("Sepia"));
	REQUIRE(library.Refresh(store) == 1);
	module = library.Find(Name("Sepia"));
	REQUIRE(module != nullptr);
	REQUIRE(module->Error.empty());
	REQUIRE_FALSE(module->SpirV.empty());
	REQUIRE_FALSE(module->BuiltIn);
	engine::scene::SetPostProcessShader(store, Name{});
	REQUIRE(library.Refresh(store) == 1);
	CHECK(library.Find(Name("Sepia")) == nullptr);
}

TEST_CASE("worlds refreshed in turn keep their own shader modules", "[render][shaders]") {
	Store drawing = Fresh("library.owner.drawing");
	Author(drawing, "Toon", VALID);
	Select(drawing, "Toon");
	Store empty = Fresh("library.owner.empty");
	const Name first("world-drawing"), second("world-empty");

	ShaderLibrary library;
	REQUIRE(library.Refresh(drawing, first) == 1);
	// A world that names no shader, refreshed between, takes nothing from the
	// first: no drop, so no recompile when the first is refreshed again.
	CHECK(library.Refresh(empty, second) == 0);
	CHECK(library.Refresh(drawing, first) == 0);
	REQUIRE(library.Find(Name("Toon"), first) != nullptr);
	CHECK(library.Find(Name("Toon"), second) == nullptr);
}

TEST_CASE("a script compiles once per edit, whichever store holds it", "[render][shaders]") {
	Store authority = Fresh("library.authority");
	Store replica = Fresh("library.replica");
	const Entity toon = Author(authority, "Toon", VALID);
	Select(authority, "Toon");

	ShaderLibrary library;
	REQUIRE(library.Refresh(authority) == 1);
	// **The whole reason `ShaderSource::Revision` exists.** A refresh that
	// recompiled every named shader every frame would put a GLSL front end in
	// the frame loop, which is what the revision compare is there to avoid.
	REQUIRE(library.Refresh(authority) == 0);
	REQUIRE(SetShaderSource(authority, toon, VALID));
	REQUIRE(library.Refresh(authority) == 1);

	// A replica holding identical text reuses the authority's compile, however
	// often the two are refreshed in turn.
	const Entity copy = Author(replica, "Toon", VALID);
	Select(replica, "Toon");
	for (int round = 0; round < 3; ++round) {
		CHECK(library.Refresh(replica) == 0);
		CHECK(library.Refresh(authority) == 0);
	}
	// An edit is still an edit, whichever store holds it.
	REQUIRE(SetShaderSource(replica, copy, std::string(VALID) + "\n// edited\n"));
	CHECK(library.Refresh(replica) == 1);
}
// Who edits a shader in the running engine does not stand still for its compile, and never sees a
// text that is gone. Without workers a task runs where the next `Refresh` polls, so every step is sure.
TEST_CASE("a shader that draws stays as it is while its new text compiles", "[render][shaders][reload]") {
	const auto coloured = [](int green) {
		return "#version 450\nlayout(location=0) out vec4 colour;\nvoid main(){ colour=vec4(0," +
			   std::to_string(green) + ",0,1); }\n";
	};
	// What each text gives where it is waited for.
	const auto waited = [&](const std::string &text) {
		Store store = Fresh("library.waited");
		Author(store, "Toon", text.c_str());
		Select(store, "Toon");
		ShaderLibrary library;
		REQUIRE(library.Refresh(store) == 1);
		return library.Find(Name("Toon"))->SpirV;
	};
	const auto second = waited(coloured(2)), third = waited(coloured(3)), fourth = waited(coloured(4));

	Store store = Fresh("library.behind");
	const Name owner("library.behind");
	const Entity toon = Author(store, "Toon", coloured(1).c_str());
	Select(store, "Toon");
	Wear(store, "Toon");
	// Of its own, as a text that any library of the process compiled would be there at once.
	ShaderLibrary library(std::make_shared<ShaderPrograms>());
	const auto refresh = [&] { return library.Refresh(store, owner, ShaderEdits::Behind); };
	const auto shown = [&] { return library.Find(Name("Toon"), owner); };
	// Drawn with and never built, and not waited for either.
	CHECK(refresh() == 0);
	CHECK(shown() == nullptr);
	CHECK(library.Making());
	REQUIRE(refresh() == 1);
	CHECK_FALSE(library.Making());
	const auto first = shown()->SpirV;
	REQUIRE_FALSE(first.empty());
	CHECK(refresh() == 0);

	// The call that finds the edit does not compile it, and the next one takes it.
	REQUIRE(SetShaderSource(store, toon, coloured(2)));
	CHECK(refresh() == 0);
	CHECK(shown()->SpirV == first);
	CHECK(refresh() == 1);
	CHECK(shown()->SpirV == second);
	CHECK(shown()->Revision == shown()->AttemptRevision);
	CHECK(refresh() == 0);

	// The text moved while it was compiled: no call waits for the newer one, and who drags a value
	// still sees it move.
	REQUIRE(SetShaderSource(store, toon, coloured(4)));
	CHECK(refresh() == 0);
	REQUIRE(SetShaderSource(store, toon, coloured(3)));
	CHECK(refresh() == 1);
	CHECK(shown()->SpirV == fourth);
	CHECK(shown()->AttemptRevision != engine::scene::ShaderTextOf(store, Name("Toon")).Revision);
	CHECK(refresh() == 1);
	CHECK(shown()->SpirV == third);
	CHECK(refresh() == 0);

	// A text that was compiled before is there in the call that finds it.
	REQUIRE(SetShaderSource(store, toon, coloured(2)));
	CHECK(refresh() == 1);
	CHECK(shown()->SpirV == second);
	REQUIRE(SetShaderSource(store, toon, coloured(3)));
	CHECK(refresh() == 1);

	// An edit that does not compile is told, once, and the last good one draws on.
	REQUIRE(SetShaderSource(store, toon, "#version 450\nnot a shader\n"));
	CHECK(refresh() == 0);
	CHECK(refresh() == 0);
	CHECK(shown()->SpirV == third);
	CHECK(shown()->Error.empty());
	CHECK_FALSE(shown()->AttemptError.empty());
	CHECK_FALSE(engine::scene::ShaderErrorOf(store, toon).empty());

	// A caller that waits takes an edit at once, on its way or not, and a new shader beside it.
	Author(store, "Fresh", coloured(2).c_str());
	Select(store, "Fresh");
	Wear(store, "Fresh");
	REQUIRE(SetShaderSource(store, toon, coloured(5)));
	CHECK(refresh() == 1);
	REQUIRE(library.Find(Name("Fresh"), owner) != nullptr);
	CHECK(library.Find(Name("Fresh"), owner)->SpirV == second);
	CHECK(shown()->SpirV == third);
	CHECK(library.Refresh(store, owner) == 1);
	CHECK(shown()->SpirV == waited(coloured(5)));
	CHECK(shown()->AttemptError.empty());
	CHECK(engine::scene::ShaderErrorOf(store, toon).empty());

	// A name nobody asks for any more takes its compile along, and so does an owner that is dropped.
	REQUIRE(SetShaderSource(store, toon, coloured(6)));
	CHECK(refresh() == 0);
	store.Destroy(toon);
	(void)refresh();
	CHECK(shown()->SpirV.empty());
	const Entity again = Author(store, "Toon", coloured(1).c_str());
	CHECK(refresh() == 1);
	CHECK(shown()->SpirV == first);
	REQUIRE(SetShaderSource(store, again, coloured(7)));
	CHECK(refresh() == 0);
	CHECK(library.DropOwner(owner) == 2);
	CHECK_FALSE(library.Making());
	REQUIRE(SetShaderSource(store, again, coloured(3)));
	CHECK(refresh() == 2);
	CHECK(shown()->SpirV == third);

	// With workers the drawing goes on meanwhile, and ends with the last text.
	engine::parallel::Jobs::Start(4);
	const auto until = [](const auto &done) {
		const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		while (!done() && std::chrono::steady_clock::now() < end)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		return done();
	};
	for (int round = 0; round < 6; ++round) {
		const auto before = shown()->SpirV;
		const std::string between = coloured(10 + 2 * round), last = coloured(11 + 2 * round);
		REQUIRE(SetShaderSource(store, again, between));
		CHECK(refresh() == 0);
		CHECK(shown()->SpirV == before);
		REQUIRE(SetShaderSource(store, again, last));
		CHECK(until([&] {
			(void)refresh();
			return shown()->SpirV != before && !library.Making();
		}));
		(void)refresh();
		CHECK(shown()->SpirV == waited(last));
	}
	// Left on its way: the library waits for it as it goes.
	{
		ShaderLibrary leaving(std::make_shared<ShaderPrograms>());
		REQUIRE(leaving.Refresh(store) == 2);
		REQUIRE(SetShaderSource(store, again, coloured(3)));
		CHECK(leaving.Refresh(store, {}, ShaderEdits::Behind) == 0);
	}
	engine::parallel::Jobs::Stop();
}

TEST_CASE("a lens is compiled behind as a material is", "[render][shaders][reload]") {
	Store store = Fresh("library.lens-behind");
	const Name owner("library.lens-behind");
	const Entity script = store.CreateInstance(LensShaderClass(), "BehindWarp");
	REQUIRE(SetShaderSource(store, script, VALID));
	const Entity lens = store.CreateInstance(Classes::Find(Name("ShaderLens")), "Lens");
	store.GetMutable<engine::scene::ShaderLens>(lens)->Shader = Name("BehindWarp");
	ShaderLibrary library(std::make_shared<ShaderPrograms>());
	const auto refresh = [&] {
		(void)library.Refresh(store, owner, ShaderEdits::Behind);
		return library.RefreshLenses(store, owner, ShaderEdits::Behind);
	};
	const auto shown = [&] { return library.FindLens(Name("BehindWarp"), owner); };
	CHECK(refresh() == 0);
	CHECK(shown() == nullptr);
	CHECK(library.Making());
	CHECK(refresh() == 1);
	REQUIRE(shown() != nullptr);
	const auto first = shown()->SpirV;
	CHECK_FALSE(first.empty());

	// An edit leaves it as it was, and one that does not compile does so for good.
	REQUIRE(SetShaderSource(store, script, "#version 450\nvoid main() {}\n"));
	CHECK(refresh() == 0);
	CHECK(shown()->SpirV == first);
	CHECK(refresh() == 1);
	const auto second = shown()->SpirV;
	CHECK(second != first);
	REQUIRE(SetShaderSource(store, script, "#version 450\nnot a lens\n"));
	CHECK(refresh() == 0);
	CHECK(refresh() == 0);
	CHECK(shown()->SpirV == second);
	CHECK_FALSE(shown()->AttemptError.empty());

	// A caller that waits has it at once, and one nobody asks for any more takes its compile along.
	REQUIRE(SetShaderSource(store, script, "#version 450\nvoid main() { discard; }\n"));
	CHECK(refresh() == 0);
	CHECK(library.RefreshLenses(store, owner) == 1);
	CHECK_FALSE(library.Making());
	CHECK(shown()->AttemptError.empty());
	REQUIRE(
		SetShaderSource(store, script, "#version 450\nvoid main() { if (gl_FragCoord.x > 1.0) discard; }\n")
	);
	CHECK(refresh() == 0);
	store.DestroyInstance(lens);
	(void)refresh();
	CHECK(shown() == nullptr);
	CHECK_FALSE(library.Making());
}

TEST_CASE("a shader's first text is compiled behind, what is drawn first", "[render][shaders][reload]") {
	Store store = Fresh("library.idle");
	const Name owner("library.idle");
	const auto programs = std::make_shared<ShaderPrograms>();
	ShaderLibrary library(programs);
	const auto refresh = [&] { return library.Refresh(store, owner, ShaderEdits::Behind); };
	const auto find = [&](const char *name) { return library.Find(Name(name), owner); };
	const auto material = [&](const char *name, const char *text) {
		const Entity script = Author(store, name, text);
		Select(store, name);
		return script;
	};

	// The call that finds it does not compile it, and the next one takes it.
	const Entity moved = material("Early", VALID);
	CHECK(refresh() == 0);
	CHECK(find("Early") == nullptr);
	CHECK(refresh() == 1);
	REQUIRE(find("Early") != nullptr);
	CHECK_FALSE(find("Early")->SpirV.empty());
	CHECK(refresh() == 0);
	CHECK(programs->Compiled() == 1);

	// The same text under another name needs no compile.
	material("Twin", VALID);
	Wear(store, "Twin");
	CHECK(refresh() == 1);
	REQUIRE(find("Twin") != nullptr);
	CHECK(find("Twin")->SpirV == find("Early")->SpirV);
	CHECK(programs->Compiled() == 1);

	// Nor does another owner, as Studio has for the edited, the served and the played world.
	for (const char *view : {"library.served", "library.played"}) {
		CHECK(library.Refresh(store, Name(view), ShaderEdits::Behind) == 2);
		CHECK(library.Find(Name("Early"), Name(view))->SpirV == find("Early")->SpirV);
	}
	ShaderLibrary beside(programs);
	CHECK(beside.Refresh(store, owner, ShaderEdits::Behind) == 2);
	CHECK(programs->Compiled() == 1);

	// One that does not compile says so once, and one that waits for it all gets it at once.
	const Entity broken = material("Broken", "#version 450\nnot a shader\n");
	CHECK(refresh() == 0);
	CHECK(refresh() == 1);
	REQUIRE(find("Broken") != nullptr);
	CHECK_FALSE(find("Broken")->Error.empty());
	CHECK_FALSE(engine::scene::ShaderErrorOf(store, broken).empty());
	CHECK(refresh() == 0);
	REQUIRE(SetShaderSource(store, moved, "#version 450\nvoid main() {}\n"));
	CHECK(refresh() == 0);
	CHECK(library.Refresh(store, owner) == 1);
	CHECK(find("Early")->SpirV != find("Twin")->SpirV);

	// Its material goes while it is made: nothing comes of it.
	Author(store, "Gone", "#version 450\nvoid main() { discard; }\n");
	const Entity chosen = store.CreateInstance(MaterialClass(), "Material");
	store.GetMutable<MaterialRef>(chosen)->Shader = Name("Gone");
	CHECK(refresh() == 0);
	store.DestroyInstance(chosen);
	const size_t before = programs->Compiled();
	for (int call = 0; call < 3; ++call)
		CHECK(refresh() == 0);
	CHECK(find("Gone") == nullptr);
	CHECK(programs->Compiled() == before);

	// With workers, ones of many stages: each comes whole, as for one that waits from the start.
	engine::parallel::Jobs::Start(4);
	ShaderLibrary waited(std::make_shared<ShaderPrograms>());
	(void)waited.Refresh(store, owner);
	for (int round = 0; round < 6; ++round) {
		const std::string name = "Many" + std::to_string(round);
		const std::string text = "void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(" +
								 std::to_string(round) +
								 ".0e-3); }\nvoid Vertex(inout VertexInput v) { v.Position.x += 1.0; }\n";
		material(name.c_str(), text.c_str());
		Wear(store, name.c_str());
		CHECK(refresh() == 0);
		CHECK(find(name.c_str()) == nullptr);
		const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		while (refresh() == 0 && std::chrono::steady_clock::now() < end)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		REQUIRE(find(name.c_str()) != nullptr);
		CHECK(waited.Refresh(store, owner) == 1);
		const ShaderModule *const whole = waited.Find(Name(name), owner);
		REQUIRE(whole->Error.empty());
		CHECK(find(name.c_str())->SpirV == whole->SpirV);
		CHECK(find(name.c_str())->GBufferSpirV == whole->GBufferSpirV);
		CHECK(find(name.c_str())->VertexSpirV == whole->VertexSpirV);
		CHECK(find(name.c_str())->CodeHash == whole->CodeHash);
	}
	engine::parallel::Jobs::Stop();
}

TEST_CASE("a broken script keeps its diagnostic and does not stop the rest", "[render][shaders]") {
	Store store = Fresh("library.broken");
	Author(store, "Broken", "#version 450\nvoid main() { this is not glsl }\n");
	Author(store, "Fine", VALID);
	Select(store, "Broken");
	Select(store, "Fine");

	ShaderLibrary library;
	REQUIRE(library.Refresh(store) == 2);

	// **A user shader failing is a diagnostic string, not a fatal**, which is
	// `render/AGENTS.md`'s split between the two compilers stated as a test. The
	// assertion that matters is that the error is non-empty: a compiler that
	// reported success unconditionally would pass every other case here.
	const ShaderModule *broken = library.Find(Name("Broken"));
	REQUIRE(broken != nullptr);
	REQUIRE_FALSE(broken->Error.empty());
	REQUIRE(broken->SpirV.empty());

	const ShaderModule *fine = library.Find(Name("Fine"));
	REQUIRE(fine != nullptr);
	REQUIRE(fine->Error.empty());
	REQUIRE_FALSE(fine->SpirV.empty());
}

TEST_CASE("failed shader edits preserve accepted material and lens modules", "[render][shaders][reload]") {
	for (const bool lens : {false, true}) {
		INFO("lens=" << lens);
		Store store = Fresh("library.failed-edit");
		const Name name("KeepAccepted");
		const Entity source =
			store.CreateInstance(lens ? LensShaderClass() : ShaderScriptClass(), name.Text());
		REQUIRE(source != NULL_ENTITY);
		REQUIRE(SetShaderSource(store, source, VALID));
		if (lens) {
			const Entity effect = store.CreateInstance(Classes::Find(Name("ShaderLens")), "Lens");
			REQUIRE(effect != NULL_ENTITY);
			store.GetMutable<engine::scene::ShaderLens>(effect)->Shader = name;
		} else {
			Select(store, "KeepAccepted");
		}
		ShaderLibrary library;
		const auto refresh = [&] { return lens ? library.RefreshLenses(store) : library.Refresh(store); };
		const auto find = [&] { return lens ? library.FindLens(name) : library.Find(name); };
		REQUIRE(refresh() == 1);
		REQUIRE(find() != nullptr);
		const auto acceptedWords = find()->SpirV;
		const auto acceptedHash = find()->CodeHash;
		REQUIRE_FALSE(acceptedHash.IsZero());
		const auto acceptedRevision = find()->Revision;
		const auto acceptedInstructions = find()->Capabilities.Instructions;
		const auto acceptedOptimizationSteps = find()->Optimizations.size();
		REQUIRE(SetShaderSource(store, source, "#version 450\nnot a shader\n"));
		CHECK(refresh() == 0);
		REQUIRE(find() != nullptr);
		CHECK(find()->SpirV == acceptedWords);
		CHECK(find()->CodeHash == acceptedHash);
		CHECK(find()->Capabilities.Instructions == acceptedInstructions);
		CHECK(find()->Optimizations.size() == acceptedOptimizationSteps);
		CHECK(find()->Revision == acceptedRevision);
		CHECK(find()->Error.empty());
		CHECK_FALSE(find()->AttemptError.empty());
		CHECK(find()->AttemptRevision > acceptedRevision);
		CHECK(refresh() == 0);
		REQUIRE(SetShaderSource(
			store,
			source,
			"#version 450\nlayout(location=0) out vec4 colour;\nvoid main(){ colour=vec4(0,1,0,1); }\n"
		));
		CHECK(refresh() == 1);
		REQUIRE(find() != nullptr);
		CHECK(find()->Error.empty());
		CHECK(find()->AttemptError.empty());
		CHECK(find()->Revision == find()->AttemptRevision);
		CHECK(find()->SpirV != acceptedWords);
		CHECK(find()->CodeHash != acceptedHash);
		store.Destroy(source);
		CHECK(refresh() == 1);
		REQUIRE(find() != nullptr);
		CHECK_FALSE(find()->Error.empty());
		CHECK(find()->SpirV.empty());
		CHECK(find()->CodeHash.IsZero());
		CHECK(refresh() == 0);
	}
}

TEST_CASE(
	"source replacement invalidates shader attempts at the same revision",
	"[render][shaders][source-identity]"
) {
	for (const bool lens : {false, true}) {
		for (const bool failed : {false, true}) {
			for (const bool duplicate : {false, true}) {
				INFO("lens=" << lens << " failed=" << failed << " duplicate=" << duplicate);
				Store store = Fresh("library.source-identity");
				const Name name("ReplaceSource");
				const auto sourceClass = lens ? LensShaderClass() : ShaderScriptClass();
				const Entity source = store.CreateInstance(sourceClass, name.Text());
				REQUIRE(SetShaderSource(store, source, failed ? "not a shader" : VALID));
				if (lens) {
					const Entity effect = store.CreateInstance(Classes::Find(Name("ShaderLens")), "Lens");
					REQUIRE(effect != NULL_ENTITY);
					store.GetMutable<engine::scene::ShaderLens>(effect)->Shader = name;
				} else {
					Select(store, "ReplaceSource");
				}
				ShaderLibrary library;
				const auto refresh = [&] {
					return lens ? library.RefreshLenses(store) : library.Refresh(store);
				};
				const auto find = [&] { return lens ? library.FindLens(name) : library.Find(name); };
				REQUIRE(refresh() == 1);
				REQUIRE(find() != nullptr);
				const auto oldWords = find()->SpirV;
				const auto oldHash = find()->CodeHash;
				const auto oldRevision = find()->AttemptRevision;
				if (!duplicate) {
					store.Destroy(source);
				}
				const Entity replacement = store.CreateInstance(sourceClass, name.Text());
				REQUIRE(replacement != source);
				REQUIRE(SetShaderSource(
					store,
					replacement,
					"#version 450\nlayout(location=0) out vec4 colour;\nvoid main(){ colour=vec4(0,1,0,1); "
					"}\n"
				));
				REQUIRE(store.Get<engine::scene::ShaderSource>(replacement)->Revision == oldRevision);
				if (duplicate) {
					CHECK(refresh() == 0);
					CHECK(find()->SpirV == oldWords);
					store.Destroy(source);
				}
				// No refresh observes a missing source between the two selected entities.
				CHECK(refresh() == 1);
				REQUIRE(find() != nullptr);
				CHECK(find()->Error.empty());
				CHECK(find()->AttemptError.empty());
				CHECK(find()->SpirV != oldWords);
				CHECK(find()->CodeHash != oldHash);
				CHECK(find()->AttemptSource == replacement);
				CHECK(find()->StoreIdentity == store.Identity());
				CHECK(refresh() == 0);
				const auto replacementWords = find()->SpirV;
				store.Destroy(replacement);
				const Entity badReplacement = store.CreateInstance(sourceClass, name.Text());
				REQUIRE(SetShaderSource(store, badReplacement, "not a shader"));
				CHECK(refresh() == 0);
				REQUIRE(find() != nullptr);
				CHECK(find()->SpirV == replacementWords);
				CHECK(find()->Error.empty());
				CHECK_FALSE(find()->AttemptError.empty());
				CHECK(find()->AttemptSource == badReplacement);
				CHECK(refresh() == 0);
			}
		}
	}
}

TEST_CASE(
	"shader attempts and accepted modules belong to their source store", "[render][shaders][source-identity]"
) {
	for (const bool lens : {false, true}) {
		Store first = Fresh("library.same-world-name");
		Store second = Fresh("library.same-world-name");
		const Name name("WorldShader");
		const auto author = [&](Store &store, const char *code) {
			const Entity source =
				store.CreateInstance(lens ? LensShaderClass() : ShaderScriptClass(), name.Text());
			REQUIRE(SetShaderSource(store, source, code));
			if (lens) {
				const Entity effect = store.CreateInstance(Classes::Find(Name("ShaderLens")), "Lens");
				REQUIRE(effect != NULL_ENTITY);
				store.GetMutable<engine::scene::ShaderLens>(effect)->Shader = name;
			} else {
				Select(store, "WorldShader");
			}
			return source;
		};
		const Entity firstSource = author(first, VALID);
		const Entity secondSource = author(second, "not a shader");
		REQUIRE(firstSource == secondSource);
		ShaderLibrary library;
		const auto refresh = [&](Store &store) {
			return lens ? library.RefreshLenses(store) : library.Refresh(store);
		};
		const auto find = [&] { return lens ? library.FindLens(name) : library.Find(name); };
		REQUIRE(refresh(first) == 1);
		REQUIRE(find() != nullptr);
		const auto acceptedWords = find()->SpirV;
		const auto acceptedHash = find()->CodeHash;
		REQUIRE_FALSE(acceptedHash.IsZero());
		REQUIRE_FALSE(acceptedWords.empty());
		CHECK(refresh(second) == 1);
		REQUIRE(find() != nullptr);
		CHECK_FALSE(find()->Error.empty());
		CHECK(find()->SpirV.empty());
		CHECK(find()->CodeHash.IsZero());
		CHECK(refresh(second) == 0);
		CHECK(refresh(first) == 1);
		REQUIRE(find() != nullptr);
		CHECK(find()->Error.empty());
		CHECK(find()->SpirV == acceptedWords);
		CHECK(find()->CodeHash == acceptedHash);
		CHECK(refresh(first) == 0);

		engine::core::ByteWriter validImage;
		engine::core::ByteWriter invalidImage;
		REQUIRE(first.Save(validImage));
		REQUIRE(second.Save(invalidImage));
		for (const int operation : {0, 1, 2}) {
			INFO("snapshot operation=" << operation << " lens=" << lens);
			engine::core::ByteReader invalidReader(invalidImage.Bytes());
			REQUIRE(
				(operation == 0	  ? first.Load(invalidReader)
				 : operation == 1 ? first.LoadContents(invalidReader)
								  : first.Apply(invalidReader, engine::ecs::ApplyMode::Authoritative))
			);
			CHECK(refresh(first) == 1);
			REQUIRE(find() != nullptr);
			CHECK_FALSE(find()->Error.empty());
			CHECK(find()->SpirV.empty());
			CHECK(find()->CodeHash.IsZero());
			engine::core::ByteReader validReader(validImage.Bytes());
			REQUIRE(first.Load(validReader));
			CHECK(refresh(first) == 1);
			CHECK(find()->SpirV == acceptedWords);
			CHECK(find()->CodeHash == acceptedHash);
		}
		engine::core::ByteReader broken(std::span<const std::byte>{});
		CHECK_FALSE(first.Load(broken));
		CHECK(refresh(first) == 1);
		CHECK(find() == nullptr);
	}
}

TEST_CASE("a built-in is the fallback for a name no script holds", "[render][shaders][reload]") {
	const Staged staged("atomic-shaderlibrary-builtin");

	// Every name the engine ships has a file, and the list is what makes those
	// files reachable rather than staged and unloaded. A default nothing can
	// name is the trap `resources/AGENTS.md` refuses.
	REQUIRE_FALSE(BuiltInShaderNames().empty());
	for (const std::string_view name : BuiltInShaderNames()) {
		staged.Write((std::string(name) + ".frag").c_str(), SPIRV_MAGIC);
	}

	Store store = Fresh("library.builtin");
	const std::string first(BuiltInShaderNames().front());
	Select(store, first.c_str());

	ShaderLibrary library;
	REQUIRE(library.Refresh(store) == 1);
	const ShaderModule *module = library.Find(Name(first));
	REQUIRE(module != nullptr);
	REQUIRE(module->BuiltIn);
	REQUIRE(module->Error.empty());
	REQUIRE(module->SpirV.front() == SPIRV_MAGIC);
	const auto accepted = module->SpirV;
	// `glslc` compiled the built-in during the build, so a second refresh reloads nothing.
	REQUIRE(library.Refresh(store) == 0);

	// A failed override keeps the built-in and caches the attempt.
	const Entity source = Author(store, first.c_str(), "#version 450\ninvalid source\n");
	CHECK(library.Refresh(store) == 0);
	module = library.Find(Name(first));
	REQUIRE(module != nullptr);
	CHECK(module->BuiltIn);
	CHECK(module->Authored);
	CHECK(module->Error.empty());
	CHECK_FALSE(module->AttemptError.empty());
	CHECK(module->SpirV == accepted);
	CHECK(library.Refresh(store) == 0);

	// **The order is the design.** An author's script replaces the engine's
	// shader of that name and nothing else changes, which is what makes a
	// built-in a default rather than a separate mechanism.
	REQUIRE(SetShaderSource(store, source, VALID));
	REQUIRE(library.Refresh(store) == 1);
	module = library.Find(Name(first));
	REQUIRE(module != nullptr);
	REQUIRE_FALSE(module->BuiltIn);
	REQUIRE(module->SpirV.front() == SPIRV_MAGIC);

	store.Destroy(source);
	CHECK(library.Refresh(store) == 1);
	module = library.Find(Name(first));
	REQUIRE(module != nullptr);
	CHECK(module->BuiltIn);
	CHECK_FALSE(module->Authored);
	CHECK(module->AttemptError.empty());
	CHECK(module->SpirV == accepted);
	CHECK(library.Refresh(store) == 0);

	// **A misspelled shader is a diagnostic, not silence.** A typo and a shader
	// deliberately left as the engine's default look identical from the frame,
	// so the one that is a mistake has to say so, and only once: a refresh per
	// frame that re-reported it would be a log line per frame for one typo.
	Select(store, "Nonexistent");
	REQUIRE(library.Refresh(store) == 1);
	module = library.Find(Name("Nonexistent"));
	REQUIRE(module != nullptr);
	REQUIRE(module->SpirV.empty());
	REQUIRE_FALSE(module->Error.empty());
	REQUIRE(library.Refresh(store) == 0);
}
TEST_CASE("the library holds what the world asks for and nothing else", "[render][shaders]") {
	Store store = Fresh("library.demand");
	Author(store, "Toon", VALID);

	// A script nobody selected is text somebody is still writing.
	ShaderLibrary library;
	REQUIRE(library.Refresh(store) == 0);
	REQUIRE(library.Size() == 0);

	Select(store, "Toon");
	REQUIRE(library.Refresh(store) == 1);
	REQUIRE(library.Size() == 1);

	// **Dropped when nothing names it any more**, so the library is a picture of
	// what the world wants rather than of everything it has ever wanted. The
	// alternative grows for the life of a session on a world somebody is
	// editing.
	store.Each<const MaterialRef>([&store](Entity entity, const MaterialRef &) {
		store.GetMutable<MaterialRef>(entity)->Shader = Name{};
	});
	REQUIRE(library.Refresh(store) == 1);
	REQUIRE(library.Size() == 0);
	REQUIRE(library.Find(Name("Toon")) == nullptr);
}

TEST_CASE("lens shaders use a separate demand and source namespace", "[render][shaders]") {
	Store store = Fresh("library.lens");
	const Entity lens = store.CreateInstance(Classes::Find(Name("ShaderLens")), "Lens");
	REQUIRE(lens != NULL_ENTITY);
	store.GetMutable<engine::scene::ShaderLens>(lens)->Shader = Name("Warp");

	const Entity source = store.CreateInstance(LensShaderClass(), "Warp");
	REQUIRE(source != NULL_ENTITY);
	REQUIRE(SetShaderSource(store, source, VALID));

	ShaderLibrary library;
	REQUIRE(library.Refresh(store) == 0);
	REQUIRE(library.RefreshLenses(store) == 1);
	const ShaderModule *module = library.FindLens(Name("Warp"));
	REQUIRE(module != nullptr);
	CHECK(module->Error.empty());
	CHECK_FALSE(module->BuiltIn);
	CHECK(module->Authored);

	store.Destroy(source);
	REQUIRE(library.RefreshLenses(store) == 1);
	module = library.FindLens(Name("Warp"));
	REQUIRE(module != nullptr);
	CHECK_FALSE(module->Error.empty());
	CHECK_FALSE(module->Authored);
	CHECK(library.RefreshLenses(store) == 0);

	store.GetMutable<engine::scene::ShaderLens>(lens)->Enabled = false;
	REQUIRE(library.RefreshLenses(store) == 1);
	CHECK(library.FindLens(Name("Warp")) == nullptr);
}

TEST_CASE("shader owners retain independent material and lens modules", "[render][shaders][shader-owner]") {
	Store first = Fresh("library.owner-first");
	Store second = Fresh("library.owner-second");
	ShaderLibrary library;
	const Name name("OwnerProgram"), firstOwner("owner:first"), secondOwner("owner:second");
	for (const bool lens : {false, true}) {
		INFO("lens=" << lens);
		const auto author = [&](Store &store, const char *code) {
			const Entity source =
				store.CreateInstance(lens ? LensShaderClass() : ShaderScriptClass(), name.Text());
			REQUIRE(SetShaderSource(store, source, code));
			if (lens) {
				const Entity effect = store.CreateInstance(Classes::Find(Name("ShaderLens")), "Lens");
				REQUIRE(effect != NULL_ENTITY);
				store.GetMutable<engine::scene::ShaderLens>(effect)->Shader = name;
			} else
				Select(store, "OwnerProgram");
			return source;
		};
		const Entity firstSource = author(first, VALID);
		author(
			second, "#version 450\nlayout(location=0) out vec4 colour;\nvoid main(){colour=vec4(0,1,0,1);}\n"
		);
		const auto refresh = [&](Store &store, Name owner) {
			return lens ? library.RefreshLenses(store, owner) : library.Refresh(store, owner);
		};
		const auto find = [&](Name owner) {
			return lens ? library.FindLens(name, owner) : library.Find(name, owner);
		};
		REQUIRE(refresh(first, firstOwner) == 1);
		REQUIRE(find(firstOwner));
		const auto firstWords = find(firstOwner)->SpirV;
		REQUIRE_FALSE(firstWords.empty());
		REQUIRE(refresh(second, secondOwner) == 1);
		REQUIRE(find(secondOwner));
		const auto secondWords = find(secondOwner)->SpirV;
		CHECK(secondWords != firstWords);
		CHECK(find(firstOwner)->SpirV == firstWords);
		CHECK(refresh(first, firstOwner) == 0);
		CHECK(refresh(second, secondOwner) == 0);
		CHECK(find({}) == nullptr);
		REQUIRE(refresh(first, {}) == 1);
		CHECK(find(Name("owner:absent")) == nullptr);
		CHECK_FALSE((lens ? library.FindLens({}, firstOwner) : library.Find({}, firstOwner)));

		REQUIRE(SetShaderSource(first, firstSource, "not a shader"));
		CHECK(refresh(first, firstOwner) == 0);
		CHECK_FALSE(find(firstOwner)->AttemptError.empty());
		CHECK(find(firstOwner)->SpirV == firstWords);
		CHECK(find(secondOwner)->AttemptError.empty());
		CHECK(find(secondOwner)->SpirV == secondWords);
		CHECK(find({})->AttemptError.empty());
		CHECK(refresh(second, secondOwner) == 0);

		// An empty demand set drops only its owner's module family.
		Store empty = Fresh("library.owner-empty");
		CHECK(refresh(empty, firstOwner) == 1);
		CHECK(find(firstOwner) == nullptr);
		CHECK(find(secondOwner)->SpirV == secondWords);
		CHECK(find({})->SpirV == firstWords);
		CHECK(refresh(first, firstOwner) == 1);
		REQUIRE(find(firstOwner));
		CHECK(find(firstOwner)->SpirV.empty());
		CHECK_FALSE(find(firstOwner)->Error.empty());
	}
	CHECK(library.Size() == 3);
	CHECK(library.LensSize() == 3);
	CHECK(library.DropOwner({}) == 0);
	CHECK(library.Changed().empty());
	CHECK(library.ChangedLenses().empty());
	CHECK(library.DropOwner(firstOwner) == 2);
	CHECK(library.Changed().size() == 1);
	CHECK(library.ChangedLenses().size() == 1);
	CHECK(library.Find(name, firstOwner) == nullptr);
	CHECK(library.FindLens(name, firstOwner) == nullptr);
	CHECK(library.Find(name, secondOwner) != nullptr);
	CHECK(library.FindLens(name, secondOwner) != nullptr);
	CHECK(library.DropOwner(firstOwner) == 0);
	CHECK(library.Changed().empty());
	CHECK(library.ChangedLenses().empty());
	CHECK(library.DropOwner(secondOwner) == 2);
	CHECK(library.Size() == 1);
	CHECK(library.LensSize() == 1);
	CHECK(library.Find(name) != nullptr);
	CHECK(library.FindLens(name) != nullptr);
}

TEST_CASE("a material graph keeps its last good shader after a bad edit", "[render][shader]") {
	Store store = Fresh("library.graph");
	const Name name("Dissolve");
	const Entity graph = store.CreateInstance(engine::scene::MaterialGraphClass(), name.Text());
	REQUIRE(graph != NULL_ENTITY);
	REQUIRE(SetShaderSource(
		store, graph, "parameter float amount = 0.3\nnode n = noise uv 8\ndiscard step amount n\n"
	));
	Select(store, "Dissolve");
	ShaderLibrary library;
	REQUIRE(library.Refresh(store) == 1);
	REQUIRE(library.Find(name) != nullptr);
	const auto accepted = library.Find(name)->SpirV;
	REQUIRE_FALSE(accepted.empty());
	// A type error: the old shader stays, and the graph says what is wrong.
	REQUIRE(SetShaderSource(store, graph, "node a = add uv normal\n"));
	CHECK(library.Refresh(store) == 0);
	CHECK(library.Find(name)->SpirV == accepted);
	CHECK(library.Find(name)->AttemptError.find("1: ") != std::string::npos);
	CHECK_FALSE(engine::scene::ShaderErrorOf(store, graph).empty());
}

namespace {
	constexpr const char *DISSOLVE = "keyword GLOW\n"
									 "parameter float amount = 0.3\n"
									 "node n = noise uv 8\n"
									 "discard step amount n\n"
									 "output Roughness = 0.4\n"
									 "output@GLOW Emissive = n\n";

	// A world with a dissolve graph and three parts in three materials of it: two
	// that differ by a value, and one that turns GLOW on.
	struct DissolveWorld {
		Store Held;
		Entity Graph;
		std::vector<Entity> Parts;

		explicit DissolveWorld(const char *name) : Held(Fresh(name)) {
			Graph = Held.CreateInstance(engine::scene::MaterialGraphClass(), "Dissolve");
			REQUIRE(SetShaderSource(Held, Graph, DISSOLVE));
			for (int index = 0; index < 3; ++index) {
				const Entity part = Held.CreateInstance(Classes::Find(Name("MeshPart")), "part");
				const Entity material = Held.CreateInstance(MaterialClass(), "Material");
				MaterialRef &row = *Held.GetMutable<MaterialRef>(material);
				row.Shader = Name("Dissolve");
				if (index == 2) row.Keywords = Name("GLOW");
				REQUIRE(Held.SetParent(material, part));
				Parts.push_back(part);
			}
			(void)engine::scene::ResolveMaterials(Held);
		}

		Name ShaderOf(size_t part) {
			(void)engine::scene::ResolveMaterials(Held);
			return Held.Get<engine::scene::SurfaceAppearance>(Parts[part])->Shader;
		}
	};
}

TEST_CASE(
	"a graph builds one shader per keyword set in use and keeps each after a bad edit", "[render][shader]"
) {
	DissolveWorld world("library.graph.keywords");
	ShaderLibrary library;
	// Three materials, two shaders.
	REQUIRE(library.Refresh(world.Held) == 2);
	CHECK(library.Size() == 2);
	const Name plain = world.ShaderOf(0), glowing = world.ShaderOf(2);
	CHECK(world.ShaderOf(1) == plain);
	CHECK(glowing != plain);
	const auto accepted = library.Find(plain)->SpirV, lit = library.Find(glowing)->SpirV;
	REQUIRE_FALSE(accepted.empty());
	REQUIRE_FALSE(lit.empty());
	CHECK(accepted != lit);

	// Neither material loses its shader to an edit that does not compile, whether
	// the graph or only the GLSL behind it refuses.
	REQUIRE(SetShaderSource(world.Held, world.Graph, "keyword GLOW\nnode a = add uv normal\n"));
	CHECK(world.ShaderOf(0) == plain);
	CHECK(world.ShaderOf(2) == glowing);
	CHECK(library.Refresh(world.Held) == 0);
	CHECK(library.Find(plain)->SpirV == accepted);
	CHECK(library.Find(glowing)->SpirV == lit);
	CHECK(engine::scene::ShaderErrorOf(world.Held, world.Graph).starts_with("2: "));

	// And both take the next one that does.
	std::string better(DISSOLVE);
	better.replace(better.find("0.4"), 3, "0.6");
	REQUIRE(SetShaderSource(world.Held, world.Graph, better));
	(void)world.ShaderOf(0);
	CHECK(library.Refresh(world.Held) == 2);
	CHECK(library.Find(plain)->SpirV != accepted);
	CHECK(library.Find(glowing)->SpirV != lit);
	CHECK(engine::scene::ShaderErrorOf(world.Held, world.Graph).empty());
}

TEST_CASE("a baked graph is drawn from its bake until its text moves", "[render][shader][bake]") {
	DissolveWorld world("library.graph.baked");
	// Not optimised, so its words cannot be mistaken for the library's own.
	engine::render::ShaderCompiler compiler;
	compiler.SetOptimise(false);
	const auto baked = engine::render::BakeMaterialGraph(world.Held, world.Graph, compiler);
	INFO(baked.Error);
	REQUIRE(baked.Error.empty());
	CHECK(baked.Surfaces == 2);
	CHECK(baked.Declared == 2);
	// Lit and G-buffer, for each of the two.
	CHECK(baked.Data.Variants.size() == 4);

	// Written, read back, and installed for the world that draws it.
	engine::core::ByteWriter file;
	REQUIRE(engine::assets::Shader::Write(file, baked.Data));
	engine::core::ByteReader reader(file.Bytes());
	engine::assets::ShaderData arrived;
	REQUIRE(engine::assets::Shader::Read(reader, arrived));
	engine::render::BakedPrograms programs;
	REQUIRE_FALSE(engine::render::ReadBakedPrograms(arrived, programs));
	const auto isBaked = [&programs](const std::vector<uint32_t> &words) {
		return std::ranges::any_of(programs, [&](const auto &program) {
			return program.second.SpirV == words;
		});
	};

	const Name asset("Dissolve.ashader"), owner("dissolve-world");
	const auto properties = world.Held.PropertiesOf(world.Graph);
	const auto property =
		std::ranges::find(properties, Name("BakedShader"), &engine::ecs::PropertyDescriptor::Name);
	REQUIRE(property != properties.end());
	REQUIRE(property->Set(world.Held, world.Graph, &asset));
	const Name plain = world.ShaderOf(0), glowing = world.ShaderOf(2);

	// Named and not here yet: nothing is compiled in the meantime.
	ShaderLibrary library;
	CHECK(library.Refresh(world.Held, owner) == 0);
	CHECK(library.Find(plain, owner) == nullptr);
	REQUIRE_FALSE(library.InstallBaked(asset, arrived, owner));
	REQUIRE(library.Refresh(world.Held, owner) == 2);
	for (const Name &shader : {plain, glowing}) {
		REQUIRE(library.Find(shader, owner) != nullptr);
		CHECK(library.Find(shader, owner)->Error.empty());
		CHECK(isBaked(library.Find(shader, owner)->SpirV));
		CHECK(isBaked(library.Find(shader, owner)->GBufferSpirV));
		CHECK(library.Find(shader, owner)->Capabilities.Instructions > 0);
	}
	const auto shown = library.Find(plain, owner)->SpirV;

	// A broken edit draws on with the bake.
	REQUIRE(SetShaderSource(world.Held, world.Graph, "keyword GLOW\nnode a = add uv normal\n"));
	(void)world.ShaderOf(0);
	CHECK(library.Refresh(world.Held, owner) == 0);
	CHECK(library.Find(plain, owner)->SpirV == shown);

	// A good one is compiled here, as the bake does not hold it.
	std::string better(DISSOLVE);
	better.replace(better.find("0.4"), 3, "0.6");
	REQUIRE(SetShaderSource(world.Held, world.Graph, better));
	(void)world.ShaderOf(0);
	CHECK(library.Refresh(world.Held, owner) == 2);
	CHECK_FALSE(isBaked(library.Find(plain, owner)->SpirV));

	// The bake goes with the world, and a bake is refused for a document that does
	// not compile and for a container that is not one.
	(void)library.DropOwner(owner);
	CHECK(library.Refresh(world.Held, owner) == 0);
	REQUIRE(SetShaderSource(world.Held, world.Graph, "node a = add uv normal\n"));
	CHECK(engine::render::BakeMaterialGraph(world.Held, world.Graph, compiler).Error.starts_with("1: "));

	// A program filed under another stage's text is not taken for it.
	engine::assets::ShaderData misfiled = arrived;
	const auto vertex = compiler.Compile(
		"#version 450\nvoid main() { gl_Position = vec4(0.5); }\n", engine::render::ShaderStage::Vertex, "v"
	);
	REQUIRE_FALSE(vertex.Failed);
	for (engine::assets::ShaderVariant &variant : misfiled.Variants) {
		engine::core::ByteWriter words;
		for (const uint32_t word : vertex.SpirV)
			words.WriteUInt32(word);
		variant.Stage = "vertex";
		variant.Payloads.front().Bytes = words.TakeBytes();
	}
	REQUIRE(SetShaderSource(world.Held, world.Graph, DISSOLVE));
	const Name again = world.ShaderOf(0);
	const auto misfile = library.InstallBaked(asset, misfiled, owner);
	INFO(misfile.value_or(""));
	REQUIRE_FALSE(misfile);
	(void)library.Refresh(world.Held, owner);
	REQUIRE(library.Find(again, owner) != nullptr);
	CHECK(library.Find(again, owner)->Error.empty());
	CHECK(library.Find(again, owner)->SpirV != vertex.SpirV);

	arrived.ShaderAbi = "atomic.material.v1";
	CHECK(library.InstallBaked(asset, arrived, owner));
}
