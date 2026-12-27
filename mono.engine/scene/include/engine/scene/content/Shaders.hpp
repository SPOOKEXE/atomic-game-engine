#pragma once

// A shader an author wrote, as an instance in a world.
//
// **This is the class `render/ShaderCompiler.hpp` was written for and that did
// not exist.** That header names "a `ShaderScript` whose revision changed" as
// the reason a *runtime* compiler ships at all, and `render/AGENTS.md` repeats
// it - and until this file there was no class, no property and no path from a
// world to a compile. `docs/retired/DEFERRED.md` D00110 is the entry that says so, and
// it also says why the shaders came second: a shader reaches the GPU only by
// being named, so the thing that names one has to exist first.
//
// ## What a `ShaderScript` is
//
// `Instance.new("ShaderScript")` holding GLSL in `Source`, exactly as a
// `Script` holds Luau. It is an `Instance` and not a `PVInstance`, for
// `Attachment`'s reason: it has no place in the world, and a `Transform` on
// this row would be a second opinion about where the thing that uses it is.
//
// **Fragment stage only.** `ShaderSource` carries the argument: a vertex shader
// would have to agree with the renderer's private instance layout, and
// `render/AGENTS.md` says that layout is private and stays private.
//
// ## How one is selected
//
// `Material.Shader` names it - a string, rule 4, so it survives a save file and
// a wire. The name is resolved twice over, and the order is the whole design:
//
// 1. a `ShaderScript` in this world with that instance name, whose GLSL is
//    compiled while the engine runs, and
// 2. failing that, a shader this engine ships: the source of a surface
//    (`content/StockShaders.hpp`), or one `glslc` compiled during the build.
//
// **That order is what makes an author's shader an override rather than a
// separate mechanism.** A world that names `toon` and holds no `ShaderScript`
// draws the built-in one; the same world with a `ShaderScript` called `toon`
// under it draws that instead, and nothing else changes. The resolution itself
// is `render::ShaderLibrary`'s, because step 2 needs a staged file and a
// headless host has neither.
//
// ## Nothing here compiles anything
//
// `scene` is `shared`. This module holds the text, hands out the names, and
// says which shaders a world's materials ask for; `render` at L12 is what turns
// one into SPIR-V. Same split `Visual::Mesh` has against `MeshTable`.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	struct MaterialLayout;

	// The `.ashader` a graph's shaders were baked into, on a `MaterialGraph` that
	// was baked. A machine with the asset installs its words instead of compiling;
	// text the bake does not hold compiles as it always did.
	struct BakedShader {
		core::Name Asset;
	};

	// One shader script's text and how many times it has been written.
	//
	// **A revision beside the code rather than a hash of it.** A library
	// deciding whether to recompile compares identity and revision per script;
	// hashing the source would read every byte of every shader in the world to
	// answer the same question, and the answer is one nobody disputes - the
	// setter is the only thing that writes either field.
	//
	// @since v0.15
	struct ShaderText {
		// The GLSL, or empty when nothing in this world holds that name.
		std::string Code;

		// Store incarnation and generation-bearing entity, local to this process.
		// Replacing a source or restoring a snapshot can reuse its revision.
		uint64_t StoreIdentity = 0;
		// Entity that supplied Code within StoreIdentity, or null when Found is false.
		ecs::Entity Source = ecs::NULL_ENTITY;

		// The script's revision, or zero when there is no script.
		uint32_t Revision = 0;

		// Whether a script was found at all.
		//
		// **Separate from `Code` being empty**, because a `ShaderScript` an
		// author has created and not yet typed into is a real state and is not
		// the same as no script: the first says "compile nothing and say why",
		// the second says "look for a built-in of that name".
		bool Found = false;

		// Why a material graph's present document does not compile, or empty. Code is
		// then the last one that did, so what is drawn stays drawn.
		std::string Error{};

		// The asset its source was baked into (`BakedShader`), or invalid.
		core::Name Baked = {};

		// Whether the text is the engine's own (`StockSurfaceShader`), which a
		// shader installed for the world under the same name comes before.
		bool Stock = false;
	};

	// The `ShaderScript` class id, registering the tree if nobody has yet.
	//
	// @return The class id.
	ecs::ClassId ShaderScriptClass();

	// The `LensShader` class id, registering the tree if nobody has yet.
	//
	// Lens programs deliberately have their own class even though their source
	// text shares `ShaderSource` storage with material programs. The renderer
	// compiles them against a different fixed binding contract, so one instance
	// cannot accidentally be selected as both kinds of program.
	//
	// @return The class id.
	ecs::ClassId LensShaderClass();

	// The `ShaderModule` class id: GLSL a shader `#include`s by instance name.
	//
	// @return The class id.
	ecs::ClassId ShaderModuleClass();

	// The engine's stock layer modules, by name: `Wet` (engine/wet, with a
	// `wetPuddles` parameter for ground water) and `RainDrops`
	// (engine/raindrops, with `dropsMetresPerUv`). Nothing for other names.
	std::optional<std::string_view> StockShaderModule(std::string_view name);

	// The text of the module with that instance name, found as `ShaderScriptNamed`
	// finds a script; else the functions of a `MaterialGraph` of that name; else a
	// stock module's.
	ShaderText ShaderModuleTextOf(ecs::Store &store, const core::Name &name);

	// A value that changes when any module, or graph whose functions make it one,
	// is added, removed, renamed or edited,
	// so a library knows to assemble again.
	uint64_t ShaderModuleStamp(ecs::Store &store);

	// Why each script's latest text did not compile, by entity id. Derived and
	// process-local, so its saved form is empty.
	struct ShaderDiagnostics {
		std::unordered_map<uint64_t, std::string> Errors;
	};

	// Records why a script's latest text did not compile, or clears it. Local to
	// this process: it is never saved or replicated.
	void SetShaderError(ecs::Store &store, ecs::Entity script, std::string_view error);

	// Why a script's latest text did not compile, or empty. A material graph's own
	// mistakes come before what the GLSL compiler said.
	std::string ShaderErrorOf(const ecs::Store &store, ecs::Entity script);

	// The shader script in this world with that instance name.
	//
	// **Names are not unique in an instance tree**, so the first one found in
	// entity order wins and that order is stable - the same rule `ScriptsIn`
	// applies to its own walk. Two shader scripts sharing a name is an authoring
	// mistake this does not try to diagnose.
	//
	// @param store The world.
	// @param name  The script's instance name.
	// @return The instance, or `ecs::NULL_ENTITY`.
	ecs::Entity ShaderScriptNamed(ecs::Store &store, const core::Name &name);

	// The lens shader in this world with that instance name. It follows
	// `ShaderScriptNamed`'s lowest-entity-id rule when an author creates a
	// duplicate name.
	//
	// @param store The world.
	// @param name  The lens shader's instance name.
	// @return The lens shader instance, or `ecs::NULL_ENTITY`.
	ecs::Entity LensShaderNamed(ecs::Store &store, const core::Name &name);

	// The GLSL a world holds under a name, and its revision.
	//
	// **Never creates anything and never compiles anything.** This is what a
	// client-tier library calls once per demanded shader per frame, so it is a
	// lookup and a copy of a string that a compile would have copied anyway.
	//
	// **A mutable `Store &` for a read**, which every walk here takes: `Each` is
	// the only iteration this storage has and it is not `const`. Nothing below
	// writes a row.
	//
	// @param store The world.
	// @param name  The script's instance name.
	// @return The text, with `Found` false when this world holds no such script.
	ShaderText ShaderTextOf(ecs::Store &store, const core::Name &name);

	// The same without the text: `Code` is left empty. Says for nothing but a
	// lookup whether a text somebody holds is still the one the world has.
	//
	// @param store The world.
	// @param name  The script's instance name.
	// @return What `ShaderTextOf` returns, without `Code`.
	// @since v0.28
	ShaderText ShaderHeadOf(ecs::Store &store, const core::Name &name);

	// What that shader's text declares, read once for each revision of it.
	//
	// @param store The world.
	// @param name  The script's instance name.
	// @return The layout, or null when this world holds no such script.
	// @since v0.28
	std::shared_ptr<const MaterialLayout> ShaderLayoutOf(ecs::Store &store, const core::Name &name);

	// The GLSL a world holds on a `LensShader` under a name, and its revision.
	//
	// @param store The world.
	// @param name  The lens shader's instance name.
	// @return The text, with `Found` false when this world holds no such shader.
	ShaderText LensShaderTextOf(ecs::Store &store, const core::Name &name);

	// Writes GLSL onto a shader script and bumps its revision.
	//
	// **The revision moves here and nowhere else**, which is what lets a
	// consumer trust it: a caller that wrote `ShaderSource::Code` directly would
	// leave the counter saying the shader had not changed, and the frame would
	// go on drawing the last compile. The `Source` property goes through this.
	//
	// @param store  The world.
	// @param script The shader script.
	// @param code   The GLSL.
	// @return `false` when the entity holds no `ShaderSource`.
	bool SetShaderSource(ecs::Store &store, ecs::Entity script, std::string_view code);

	// Every shader a surface in this world is drawn with, without duplicates and
	// sorted by id: the materials' own, the stacks layers composed, and the
	// ones `ContentEffect` names for content drawn as part rows.
	size_t DemandedSurfaceShaders(ecs::Store &store, std::vector<core::Name> &out);

	// Every shader the materials in this world name, without duplicates.
	//
	// A mutable `Store &` for a read, for `ShaderTextOf`'s reason.
	//
	// **Walked from the materials rather than from the scripts**, and that is
	// the difference between what a world *holds* and what it *asks for*: a
	// `ShaderScript` nobody selected is text somebody is still writing, and
	// compiling it every frame would charge the frame for an editor's open
	// buffer. A built-in name appears here too, because a material may name one
	// and no world contains those.
	//
	// @param store The world.
	// @param out   Filled with the names, sorted by id. Cleared first.
	// @return How many distinct shaders are named.
	size_t DemandedShaders(ecs::Store &store, std::vector<core::Name> &out);

	// Those of `DemandedShaders` that nothing is drawn with yet, so nobody has to wait for
	// them: a material names them and no row wears it, or their pass is switched off.
	//
	// Walks every surface, so it is for a frame that brings a shader and not for each one.
	size_t IdleShaders(ecs::Store &store, std::vector<core::Name> &out);

	// Which fragment shader draws the final frame, replacing the engine's
	// own tonemap.
	//
	// **A resource, because there is one screen per world** - `ActiveCamera`'s
	// reason. `render::Renderer` resolves the name the same two ways any
	// other shader here is resolved: a `ShaderScript` in the world, else a
	// built-in, else the engine's own ACES tonemap is left running.
	//
	// **Written against `tonemap.frag`'s contract, not `opaque.frag`'s**: one
	// sampler holding the scene's still-linear, still-HDR colour, no bound
	// uniform buffer, one `vec4` out. A shader here decides the whole look of
	// the frame - grading, a vignette, a pixelation, or simply a different
	// tonemap curve - because it *is* what turns the lit scene into the
	// image a player sees, not an effect composited over one already
	// finished.
	//
	// @since v0.18
	struct PostProcessing {
		// Invalid leaves the engine's own tonemap running.
		core::Name Shader;
	};

	// The name `PostProcessing::Shader` holds, or an invalid one.
	//
	// @param store The world.
	// @return The name.
	// @since v0.18
	core::Name PostProcessShaderOf(const ecs::Store &store);

	// Sets which shader draws the final frame.
	//
	// **Creates the resource on first use**, `MaterialsOf`'s own reason: a
	// world that has never called this has nothing to create it in advance.
	//
	// @param store The world.
	// @param name  The shader's name, or an invalid one to go back to the
	//        engine's own tonemap.
	// @since v0.18
	void SetPostProcessShader(ecs::Store &store, const core::Name &name);
}
