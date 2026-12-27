// The half of a shader a world can hold, and the half it cannot.
//
// **What is pinned here is the path `render/ShaderCompiler.hpp` was written
// against and that did not exist.** That header names a `ShaderScript` whose
// revision changed as the reason a runtime compiler ships; `docs/DEFERRED.md`
// D00110 records that there was no class, no property and no route from a world
// to a compile. So the four things a compile needs before it can happen are the
// four things here: an instance that holds GLSL, a counter that moves when it is
// edited, a name a material selects it by, and a resolve that carries the
// selection onto the part the draw path reads.
//
// Nothing here compiles anything. Compilation needs `libshaderc` and lives at
// L12 - `mono.engine/render/tests/resources/ShaderLibrary.cpp` is the other end.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/content/RenderPasses.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.scene.shaders")

using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::PropertyDescriptor;
using engine::ecs::Store;
using engine::scene::DemandedShaders;
using engine::scene::LensShaderClass;
using engine::scene::LensShaderNamed;
using engine::scene::LensShaderTextOf;
using engine::scene::MaterialClass;
using engine::scene::MaterialRef;
using engine::scene::ResolveMaterials;
using engine::scene::SetShaderSource;
using engine::scene::ShaderHeadOf;
using engine::scene::ShaderLayoutOf;
using engine::scene::ShaderScriptClass;
using engine::scene::ShaderScriptNamed;
using engine::scene::ShaderSource;
using engine::scene::ShaderText;
using engine::scene::ShaderTextOf;
using engine::scene::SurfaceAppearance;

namespace {
	// Registered before the store exists - `tests/Materials.cpp` carries the
	// reason: a resource keyed by a component id minted before the explicit
	// registration lands takes the compiler's spelling of the type.
	Store Fresh(const char *name) {
		engine::scene::RegisterSceneComponents();
		engine::scene::RegisterSceneClasses();
		ShaderScriptClass();
		LensShaderClass();
		return Store(name);
	}

	// One property of a class, by name, or null.
	const PropertyDescriptor *PropertyOf(engine::ecs::ClassId owner, const char *name) {
		for (const PropertyDescriptor &property : Classes::Describe(owner).Properties) {
			if (property.Spelling == name) {
				return &property;
			}
		}
		return nullptr;
	}

	// A shader script called `name` holding `code`.
	Entity Author(Store &store, const char *name, const char *code) {
		const Entity script = store.CreateInstance(ShaderScriptClass(), name);
		REQUIRE(script != NULL_ENTITY);
		REQUIRE(SetShaderSource(store, script, code));
		return script;
	}
}

TEST_CASE("a world can hold a shader script and find it by name", "[scene][shaders]") {
	Store store = Fresh("shaders.hold");

	// The class is an `Instance`, not a `PVInstance`: it has no place in the
	// world, so nothing gives it one.
	REQUIRE(Classes::IsA(ShaderScriptClass(), Classes::Find(Name("Instance"))));
	REQUIRE_FALSE(Classes::IsA(ShaderScriptClass(), Classes::Find(Name("PVInstance"))));

	const Entity toon = Author(store, "Toon", "void main() {}");

	REQUIRE(ShaderScriptNamed(store, Name("Toon")) == toon);
	REQUIRE(ShaderScriptNamed(store, Name("Unlit")) == NULL_ENTITY);
	REQUIRE(ShaderScriptNamed(store, Name{}) == NULL_ENTITY);

	// **`Found` and an empty `Code` are different answers.** A script somebody
	// created and has not typed into is a shader to report an error about; no
	// script at all is a name to go looking for a built-in under.
	const ShaderText held = ShaderTextOf(store, Name("Toon"));
	REQUIRE(held.Found);
	REQUIRE(held.Code == "void main() {}");
	CHECK(held.StoreIdentity == store.Identity());
	CHECK(held.Source == toon);
	REQUIRE_FALSE(ShaderTextOf(store, Name("Unlit")).Found);
	CHECK(ShaderTextOf(store, Name("Unlit")).Source == NULL_ENTITY);
}

TEST_CASE("a world reads the engine's shader until it has a script of that name", "[scene][shaders]") {
	Store store = Fresh("shaders.stock");
	const Name name("engine.Burn");
	const ShaderText stock = ShaderTextOf(store, name);
	REQUIRE(stock.Found);
	CHECK(stock.Stock);
	CHECK(stock.Source == NULL_ENTITY);
	// What lets `SetMaterialParameter` set its values.
	CHECK(engine::scene::ParseMaterialLayout(stock.Code).Find("level") != nullptr);

	const Entity own = Author(store, "engine.Burn", "void main() {}");
	CHECK(ShaderTextOf(store, name).Source == own);
	CHECK_FALSE(ShaderTextOf(store, name).Stock);
}

TEST_CASE("a lens shader is selected independently from a material shader", "[scene][shaders]") {
	Store store = Fresh("shaders.lens");
	const Entity material = Author(store, "Shared", "material");
	const Entity lens = store.CreateInstance(LensShaderClass(), "Shared");
	REQUIRE(lens != NULL_ENTITY);
	REQUIRE(SetShaderSource(store, lens, "lens"));

	REQUIRE(LensShaderNamed(store, Name("Shared")) == lens);
	REQUIRE(LensShaderTextOf(store, Name("Shared")).Code == "lens");
	CHECK(LensShaderTextOf(store, Name("Shared")).Source == lens);
	CHECK(LensShaderTextOf(store, Name("Shared")).StoreIdentity == store.Identity());
	CHECK(ShaderScriptNamed(store, Name("Shared")) == material);
}

TEST_CASE("editing a shader script moves its revision", "[scene][shaders]") {
	Store store = Fresh("shaders.revision");
	const Entity toon = Author(store, "Toon", "one");

	const uint32_t first = ShaderTextOf(store, Name("Toon")).Revision;
	REQUIRE(first > 0);

	REQUIRE(SetShaderSource(store, toon, "two"));
	const ShaderText second = ShaderTextOf(store, Name("Toon"));
	REQUIRE(second.Code == "two");

	// **The whole reason the counter exists.** A library holding the revision
	// it last compiled decides whether to recompile with an integer compare; a
	// counter that did not move on an edit is an edit that never reaches a
	// frame, which is a shader somebody debugs by restarting the engine.
	REQUIRE(second.Revision > first);

	// It counts writes rather than differences, so it moves for identical text
	// too. One writer and one meaning - `SetShaderSource` carries the argument.
	REQUIRE(SetShaderSource(store, toon, "two"));
	REQUIRE(ShaderTextOf(store, Name("Toon")).Revision > second.Revision);

	// An entity with no `ShaderSource` is refused rather than given one.
	REQUIRE_FALSE(SetShaderSource(store, store.CreateInstance(MaterialClass(), "Material"), "x"));
}

TEST_CASE("the source property is the only thing that moves the revision", "[scene][shaders]") {
	Store store = Fresh("shaders.property");
	const Entity toon = Author(store, "Toon", "one");

	const PropertyDescriptor *source = PropertyOf(ShaderScriptClass(), "Source");
	REQUIRE(source != nullptr);
	REQUIRE(source->Type == engine::ecs::PropertyType::String);

	// Scriptable, because a generated shader is the runtime case this class
	// exists to represent. The computed setter still owns the revision, so a
	// Luau write and an editor write cannot disagree about whether it changed.
	REQUIRE(source->Scriptable);

	const uint32_t before = ShaderTextOf(store, Name("Toon")).Revision;

	std::string written = "edited";
	REQUIRE(source->Set(store, toon, &written));

	std::string read;
	REQUIRE(source->Get(store, toon, &read));
	REQUIRE(read == "edited");
	REQUIRE(ShaderTextOf(store, Name("Toon")).Revision > before);

	// Readable and not writable: it is what a consumer acts on, so hiding it
	// would make a shader that will not recompile undiagnosable, and writing it
	// would be a way to make the library skip a real edit.
	const PropertyDescriptor *revision = PropertyOf(ShaderScriptClass(), "Revision");
	REQUIRE(revision != nullptr);
	REQUIRE_FALSE(revision->Writable);
	REQUIRE(revision->Set == nullptr);
}

TEST_CASE("a material selects a shader by name and the part reads it", "[scene][shaders]") {
	Store store = Fresh("shaders.select");

	// The property an author uses. `Shader` rather than `ShaderId`, because it
	// is not a name a publisher owns - it may be a script in this very world.
	const PropertyDescriptor *shader = PropertyOf(MaterialClass(), "Shader");
	REQUIRE(shader != nullptr);
	REQUIRE(shader->Type == engine::ecs::PropertyType::Name);

	const Entity part = engine::scene::MakePart(store, {});
	REQUIRE(part != NULL_ENTITY);

	const Entity material = store.CreateInstance(MaterialClass(), "Material");
	REQUIRE(material != NULL_ENTITY);
	REQUIRE(store.SetParent(material, part));

	Name selected("Toon");
	REQUIRE(shader->Set(store, material, &selected));

	// Nothing has resolved yet, so the part still says nothing.
	REQUIRE_FALSE(store.Get<SurfaceAppearance>(part)->Shader.IsValid());

	REQUIRE(ResolveMaterials(store) == 1);
	REQUIRE(store.Get<SurfaceAppearance>(part)->Shader == Name("Toon"));

	// **And it is cleared when the material goes**, exactly as the maps are: a
	// part still drawn by a deleted material's shader is the one thing about it
	// that would remain visible after its textures had gone.
	store.DestroyInstance(material);
	REQUIRE(ResolveMaterials(store) == 0);
	REQUIRE_FALSE(store.Get<SurfaceAppearance>(part)->Shader.IsValid());
}

TEST_CASE("a world reports the shaders its materials ask for", "[scene][shaders]") {
	Store store = Fresh("shaders.demand");

	// **A script nobody selected is not demanded.** It is text somebody is
	// still writing, and compiling it every frame would charge the frame for an
	// editor's open buffer.
	Author(store, "Unused", "void main() {}");

	std::vector<Name> demanded;
	REQUIRE(DemandedShaders(store, demanded) == 0);

	const auto select = [&store](const char *name) {
		const Entity material = store.CreateInstance(MaterialClass(), "Material");
		REQUIRE(material != NULL_ENTITY);
		store.GetMutable<MaterialRef>(material)->Shader = Name(name);
	};

	select("Toon");
	select("Unlit");

	// Two materials naming one shader is one compile, which is why this
	// deduplicates rather than handing back a row per material.
	select("Toon");

	REQUIRE(DemandedShaders(store, demanded) == 2);
	REQUIRE(std::find(demanded.begin(), demanded.end(), Name("Toon")) != demanded.end());
	REQUIRE(std::find(demanded.begin(), demanded.end(), Name("Unlit")) != demanded.end());

	// A name a world holds no script for is still demanded: it may be a shader
	// the engine ships, and only a client-tier library can tell.
	REQUIRE(ShaderScriptNamed(store, Name("Toon")) == NULL_ENTITY);

	// Nobody has to wait for a shader until something is drawn with it.
	std::vector<Name> idle;
	REQUIRE(engine::scene::IdleShaders(store, idle) == 2);
	const Entity part = engine::scene::MakePart(store, {});
	const Entity worn = store.CreateInstance(MaterialClass(), "Material");
	store.GetMutable<MaterialRef>(worn)->Shader = Name("Toon");
	REQUIRE(store.SetParent(worn, part));
	REQUIRE(ResolveMaterials(store) == 1);
	REQUIRE(engine::scene::IdleShaders(store, idle) == 1);
	REQUIRE(idle.front() == Name("Unlit"));
	engine::scene::SetPostProcessShader(store, Name("Unlit"));
	REQUIRE(engine::scene::IdleShaders(store, idle) == 0);

	// So with a pass until it is switched on.
	const Entity pass = store.CreateInstance(engine::scene::RenderPassClass(), "Pass");
	store.GetMutable<engine::scene::RenderPass>(pass)->Shader = Name("Haze");
	store.GetMutable<engine::scene::RenderPass>(pass)->Enabled = false;
	REQUIRE(engine::scene::IdleShaders(store, idle) == 1);
	REQUIRE(idle.front() == Name("Haze"));
	store.GetMutable<engine::scene::RenderPass>(pass)->Enabled = true;
	REQUIRE(engine::scene::IdleShaders(store, idle) == 0);
}

TEST_CASE("many parts with many shaders demand each shader once", "[scene][shaders]") {
	Store store = Fresh("shaders.demand.many");
	// More names than the walk remembers, each of them asked for again and again.
	constexpr size_t NAMES = 600;
	for (size_t index = 0; index < NAMES * 3; index++) {
		const Entity material = store.CreateInstance(MaterialClass(), "Material");
		store.GetMutable<MaterialRef>(material)->Shader = Name("Many" + std::to_string(index * 7 % NAMES));
	}
	std::vector<Name> demanded;
	REQUIRE(DemandedShaders(store, demanded) == NAMES);
	CHECK(std::ranges::is_sorted(demanded, {}, &Name::Id));
	CHECK(std::ranges::adjacent_find(demanded) == demanded.end());
}

TEST_CASE("a pass that is switched off keeps its shader demanded, up to a bound", "[scene][shaders]") {
	using engine::scene::RenderPass;
	Store store = Fresh("shaders.passes");
	std::vector<Name> demanded;
	const auto asks = [&](std::string_view name) {
		(void)DemandedShaders(store, demanded);
		return std::ranges::count(demanded, Name(name)) == 1;
	};
	const auto pass = [&](std::string_view name) {
		const Entity made = store.CreateInstance(engine::scene::RenderPassClass(), "Pass");
		store.GetMutable<RenderPass>(made)->Shader = Name(name);
		return made;
	};
	const Entity blur = pass("Blur"), twin = pass("Blur");
	CHECK(asks("Blur"));
	store.GetMutable<RenderPass>(blur)->Enabled = false;
	CHECK(asks("Blur"));
	store.GetMutable<RenderPass>(twin)->Enabled = false;
	CHECK(asks("Blur"));
	store.DestroyInstance(blur);
	store.DestroyInstance(twin);
	CHECK(DemandedShaders(store, demanded) == 0);

	// Many that are off are held to the bound, and one that runs is never left out for them.
	std::vector<Entity> many;
	for (size_t index = 0; index < engine::scene::MAX_IDLE_PASS_SHADERS + 8; ++index) {
		many.push_back(pass("Idle" + std::to_string(index)));
		store.GetMutable<RenderPass>(many.back())->Enabled = false;
	}
	CHECK(DemandedShaders(store, demanded) == engine::scene::MAX_IDLE_PASS_SHADERS);
	const std::string last = "Idle" + std::to_string(many.size() - 1);
	store.GetMutable<RenderPass>(many.back())->Enabled = true;
	CHECK(asks(last));
	CHECK(demanded.size() == engine::scene::MAX_IDLE_PASS_SHADERS + 1);
	CHECK(std::ranges::is_sorted(demanded, {}, &Name::Id));
}

TEST_CASE("a world's postprocess shader is demanded the same way a material's is", "[scene][shaders]") {
	Store store = Fresh("shaders.postprocess");

	CHECK_FALSE(engine::scene::PostProcessShaderOf(store).IsValid());

	std::vector<Name> demanded;
	REQUIRE(DemandedShaders(store, demanded) == 0);

	engine::scene::SetPostProcessShader(store, Name("Grade"));
	CHECK(engine::scene::PostProcessShaderOf(store) == Name("Grade"));

	REQUIRE(DemandedShaders(store, demanded) == 1);
	CHECK(demanded.front() == Name("Grade"));

	// The same name a material asks for is still one entry, not two.
	const Entity material = store.CreateInstance(MaterialClass(), "Material");
	store.GetMutable<MaterialRef>(material)->Shader = Name("Grade");
	REQUIRE(DemandedShaders(store, demanded) == 1);

	// Setting it back to invalid stops asking for it.
	engine::scene::SetPostProcessShader(store, Name{});
	CHECK_FALSE(engine::scene::PostProcessShaderOf(store).IsValid());
}

TEST_CASE("a shader is found by name through every change that could move the answer", "[scene][shaders]") {
	Store store = Fresh("shaders.names");
	Store other = Fresh("shaders.names.other");
	const Name glow("Glow"), dusk("Dusk");

	CHECK(ShaderScriptNamed(store, glow) == NULL_ENTITY);
	const Entity first = Author(store, "Glow", "#pragma parameter float heat = 1");
	const Entity second = Author(store, "Glow", "#pragma parameter vec3 tint = 1, 1, 1");
	const Entity low = first.Id < second.Id ? first : second, high = first.Id < second.Id ? second : first;
	CHECK(ShaderScriptNamed(store, glow) == low);
	CHECK(LensShaderNamed(store, glow) == NULL_ENTITY);

	// Another world with the same names answers with its own, in turns with this one.
	const Entity foreign = Author(other, "Glow", "#pragma parameter float cold = 1");
	for (int turn = 0; turn < 2; turn++) {
		CHECK(ShaderScriptNamed(other, glow) == foreign);
		CHECK(ShaderScriptNamed(store, glow) == low);
		CHECK(ShaderLayoutOf(other, glow)->Find("cold") != nullptr);
		CHECK(ShaderLayoutOf(store, glow)->Find("cold") == nullptr);
	}

	// Renamed, renamed back, and gone.
	store.SetInstanceName(low, "Dusk");
	CHECK(ShaderScriptNamed(store, glow) == high);
	CHECK(ShaderScriptNamed(store, dusk) == low);
	store.SetInstanceName(low, "Glow");
	CHECK(ShaderScriptNamed(store, glow) == low);
	CHECK(ShaderScriptNamed(store, dusk) == NULL_ENTITY);
	store.DestroyInstance(low);
	CHECK(ShaderScriptNamed(store, glow) == high);

	// The head says what the text says, without it.
	const ShaderText head = ShaderHeadOf(store, glow), text = ShaderTextOf(store, glow);
	CHECK(head.Code.empty());
	CHECK_FALSE(text.Code.empty());
	CHECK(head.Found);
	CHECK(head.Source == text.Source);
	CHECK(head.Revision == text.Revision);
	CHECK_FALSE(ShaderHeadOf(store, dusk).Found);

	// A layout stands until its text is edited.
	const auto layout = ShaderLayoutOf(store, glow);
	REQUIRE(layout != nullptr);
	CHECK(ShaderLayoutOf(store, glow) == layout);
	REQUIRE(SetShaderSource(store, high, "#pragma parameter vec2 drift = 0, 0"));
	CHECK(ShaderLayoutOf(store, glow)->Find("drift") != nullptr);
	CHECK(layout->Find("drift") == nullptr);
	store.DestroyInstance(high);
	CHECK(ShaderLayoutOf(store, glow) == nullptr);
}
