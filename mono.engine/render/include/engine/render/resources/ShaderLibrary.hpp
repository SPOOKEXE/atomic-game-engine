#pragma once

// From a name a world holds, to SPIR-V.
//
// **This is the consumer `ShaderCompiler` was written for.** That header exists
// because a `ShaderScript`'s revision can change while the engine runs, and
// until this file nothing in the engine ever asked it to compile anything -
// `docs/retired/DEFERRED.md` D00110 is the entry that records the gap, and the order it
// insists on: the thing that names a shader has to exist before the shaders do,
// or a library of defaults is a directory nothing loads.
//
// ## The resolution order, which is the whole design
//
// A `Material` names a shader - `scene::MaterialRef::Shader` - and that one
// name resolves four ways:
//
// | what the world holds | what the library gets |
// | --- | --- |
// | a `ShaderScript` of that name | its GLSL, compiled here, now |
// | no script, and this owner installed a cooked material variant | its admitted SPIR-V |
// | no script, and the engine ships one | the staged SPIR-V `glslc` built |
// | neither | no module and a diagnostic saying so |
//
// **A script overrides a built-in rather than sitting beside it**, which is
// what makes the engine's own shaders defaults instead of a second mechanism: a
// world naming `toon` and holding no script draws the built-in, and the same
// world with a valid `ShaderScript` called `toon` draws that. A failed override
// keeps the accepted built-in and reports its attempted-source diagnostic.
//
// **The final row is a diagnostic and not silence**, for `MissingTexture`'s
// reason one layer along: a misspelled shader and a part somebody deliberately
// left on the engine's default look identical from the frame, so the one that
// is a mistake has to say so somewhere.
//
// ## What this does not do
//
// **It never touches a device.** It holds words, and turning words into an
// `SDL_GPUShader` and a pipeline is `Renderer::AddShader`'s job - which is what
// lets the whole route above be tested without a GPU, as `render/AGENTS.md`
// requires of anything that can be.
//
// **It compiles what a world asks for, not what it holds.** A `ShaderScript`
// nobody selected is text somebody is still writing; compiling it every frame
// would charge the frame for an editor's open buffer.
//
// @tier L12 · client

#include <engine/assets/ContentHash.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::assets {
	struct ShaderData;
}

namespace engine::render {

	// What one name resolved to.
	//
	// @since v0.15
	struct ShaderModule {
		// Accepted SPIR-V, retained when a later edit fails. Error describes
		// whether an accepted module exists; AttemptError describes the last edit.
		std::vector<uint32_t> SpirV;

		// The same surface written for the G-buffer pass, or empty for a whole
		// program, which is drawn lit before that pass.
		std::vector<uint32_t> GBufferSpirV;

		// A surface's `Vertex` hook in each engine vertex stage, in
		// `VertexStage` order; empty where `ShaderAssembly::Vertex` is.
		std::array<std::vector<uint32_t>, VERTEX_STAGE_COUNT> VertexSpirV;

		// A `bake/` surface written into UV space; see `ShaderAssembly::Bake`.
		std::vector<uint32_t> BakeSpirV;

		// Whether this is a `Pass`, which `Renderer::AddPassShader` takes.
		bool Pass = false;

		// Whether the pass is compiled for the compute stage.
		bool Compute = false;

		// Whether this is a `Content` hook, which `Renderer::AddContentShader`
		// takes. `SpirV` is the particle program; the rest follow in
		// `ContentProgram` order from the second.
		bool Content = false;
		std::array<std::vector<uint32_t>, 5> ContentSpirV;

		// The named images a pass reads, in binding order.
		std::vector<core::Name> Images;

		// Whether its pictures may change with the clock alone; see `ShaderAssembly::Timed`.
		bool Timed = true;

		// How the surface is drawn in layers; see `ShaderAssembly::Shells`.
		scene::SurfaceShells Shells;

		// Identity of accepted words, independent of source identity and revision.
		// Zero when no program is accepted; failed edits preserve this with SpirV.
		assets::ContentHash CodeHash;

		// Resolution failure when no accepted module is available. A failed edit
		// of a working shader reports AttemptError while this remains empty.
		std::string Error;

		// Diagnostic from the latest source attempt, cleared by a successful edit.
		std::string AttemptError;

		// Resolution owner and last attempted entity, including its generation.
		// Same-name sources can share a revision across entities or stores.
		uint64_t StoreIdentity = 0;
		// Entity whose shader source was last compiled or rejected.
		ecs::Entity AttemptSource = ecs::NULL_ENTITY;

		// Last attempted source revision, including a failure. Gates retries so
		// an unchanged bad edit does not compile again every frame.
		uint32_t AttemptRevision = 0;

		// Hash of the GLSL last attempted. Identical text compiles to the same
		// result, so a different store holding the same source (a Play replica
		// of the authority) reuses the attempt instead of compiling again.
		assets::ContentHash AttemptCodeHash;

		// `scene::ShaderModuleStamp` at the last attempt.
		uint64_t AttemptModuleStamp = 0;

		// The `ShaderSource::Revision` these words were built from.
		//
		// Zero for a built-in, which has no script and cannot change while the
		// engine runs.
		uint32_t Revision = 0;

		// Whether this came from the engine's staged SPIR-V rather than from a
		// script in the world.
		bool BuiltIn = false;

		// Whether the latest resolution attempted a world-local source. This can
		// coexist with a retained built-in after an unsuccessful override. Source
		// removal restores the built-in or a missing-source diagnostic.
		bool Authored = false;

		// Static requirements and cost indicators reflected from the compiled
		// module. Present for authored and built-in shaders alike.
		ShaderCapabilities Capabilities;

		// Explicit optimization passes applied to an authored module.
		std::vector<ShaderOptimizationStep> Optimizations;
	};

	// The shaders this engine ships, by the name a material selects them with.
	//
	// **The list is what makes those files reachable.** `resources/AGENTS.md`
	// refuses a default nothing consumes, and a `.frag` staged into
	// `shaders/resources/` that no name resolves to is exactly that - so a
	// shader added to that directory is added here in the same change or it is
	// not added at all.
	//
	// The file is the name plus `.frag`; the stage is fixed for the reason
	// `scene::ShaderSource` gives.
	//
	// @return The names, in declaration order.
	std::span<const std::string_view> BuiltInShaderNames();

	// Whether the engine ships a shader under this name.
	//
	// @param name The name a material selects.
	// @return `true` when `BuiltInShaderNames` contains it.
	bool IsBuiltInShader(std::string_view name);

	// The built-in lens shaders are listed by `scene::BuiltInLensShaderNames`,
	// beside `ShaderLens`, so scripts can read the list without the renderer.

	class ShaderPrograms;

	// Keeps what this process compiles, the engine's own shaders and a game's alike, and reads
	// there what an earlier run or another program of this build compiled. For a program with a
	// person before it, called once as it starts; without it nothing is kept past the process.
	//
	// @return `~/Documents/atomic-game-engine/shaders-compiled`. It may be deleted at any time.
	std::filesystem::path KeepShaderPrograms();

	// What `ShaderLibrary::Refresh` does about the text of a shader that is not compiled yet.
	enum class ShaderEdits : uint8_t {
		// It is compiled when the call returns. For tests, captures and whoever draws one picture.
		Finish,
		// Background tasks compile it and a later call takes it. Until then an edited shader stays
		// as it was, and one never built is not there: a material draws as the engine's own
		// surface, a pass, a lens or a grade is left out. So whoever draws goes on calling. A text
		// that this process compiled before, for any world, is there at once.
		Behind,
	};

	// Every shader a world's materials name, resolved and kept.
	//
	// All libraries of a process share one compiler and what it compiled, so a text that
	// several worlds draw with is compiled once. Each owner retains its own named modules;
	// refreshing one world cannot evict or replace another world's accepted code.
	// The empty owner preserves the single-world shared namespace.
	//
	// @since v0.15
	class ShaderLibrary {
	  public:
		// Builds a library that shares what the process compiled.
		ShaderLibrary();

		// Builds one that shares it with those given the same `programs`, and no others.
		explicit ShaderLibrary(std::shared_ptr<ShaderPrograms> programs);

		// Releases the compiler and every module.
		~ShaderLibrary();

		// Compiler state is non-copyable.
		ShaderLibrary(const ShaderLibrary &) = delete;

		// Compiler state is non-copyable.
		ShaderLibrary &operator=(const ShaderLibrary &) = delete;

		// Installs one explicitly selected cooked material fragment for this owner.
		// The ABI is atomic.material.v1 and the renderer supplies its fixed vertex stage.
		// Invalid replacements retain accepted code. Authored ShaderScripts take precedence.
		// Refresh publishes demanded installations; DropOwner retires their backing bytes.
		// No source compiler is called. Each owner admits at most 256 cooked backing
		// modules and 64 MiB of their SPIR-V payloads. Refresh owns additional module copies.
		std::optional<std::string> InstallCooked(
			core::Name name, const assets::ShaderData &data, std::string_view variant, core::Name owner
		);

		// Installs what `BakeMaterialGraph` wrote. A shader whose graph names this
		// asset (`scene::BakedShader`) takes every program it holds for the exact
		// text it would compile, and compiles the rest, so an old bake is slow and
		// never wrong. A graph whose bake has not arrived waits up to three
		// seconds for it before it is compiled.
		// @param name The asset's name.
		// @param owner The world it serves, or empty for all of them.
		// @return Why it was refused; what was installed before stands.
		std::optional<std::string>
		InstallBaked(core::Name name, const assets::ShaderData &data, core::Name owner = {});

		// Resolves everything this world's materials name.
		//
		// **Idempotent, and that is the property the frame loop depends on.** A
		// source whose identity and revision have not moved is not recompiled and a built-in
		// is never reloaded, so a steady world costs one walk over its
		// materials and identity/revision comparisons per distinct shader.
		//
		// Names this owner no longer asks for are dropped, so this holds a picture
		// of what the world wants rather than of everything it ever wanted.
		//
		// @param store The world.
		// @param owner Residency namespace. Use a distinct name for each live world.
		// @param edits Whether new text may be compiled behind.
		// @return How many modules changed - compiled, loaded, or dropped.
		//         Zero is the steady state, and is what a caller checks before
		//         handing anything to a device.
		size_t Refresh(ecs::Store &store, core::Name owner = {}, ShaderEdits edits = ShaderEdits::Finish);

		// Resolves every lens program named by an enabled `ShaderLens`. Lens
		// modules live in a separate cache because their fragment interface has
		// depth and fixed pass data rather than the material interface.
		//
		// @param store The world.
		// @param owner Residency namespace. Use a distinct name for each live world.
		// @param edits Whether new text may be compiled behind.
		// @return How many lens modules changed, compiled, loaded or dropped.
		size_t
		RefreshLenses(ecs::Store &store, core::Name owner = {}, ShaderEdits edits = ShaderEdits::Finish);

		// Whether any shader is being compiled behind the frame.
		bool Making() const;

		// The module a name resolved to, or null.
		//
		// **Null means "nothing has asked for it"**, which is not the same as a
		// module carrying an `Error` - that one was asked for and could not be
		// produced.
		//
		// @param name The shader's name.
		// @param owner The exact namespace; scoped lookups never fall back to shared.
		// @return The module, valid until this owner is refreshed or dropped.
		const ShaderModule *Find(const core::Name &name, core::Name owner = {}) const;

		// The lens module a name resolved to, or null when no enabled lens asks
		// for it. The owner lookup and lifetime match `Find`.
		const ShaderModule *FindLens(const core::Name &name, core::Name owner = {}) const;

		// Retires both module families for one nonempty owner. Shared modules remain.
		// Changed lists contain this owner's removed names after the call.
		// @return The total number of removed material and lens modules.
		size_t DropOwner(core::Name owner);

		// The names whose modules changed during the last `Refresh` or `DropOwner`.
		//
		// **What a caller hands to a device.** A renderer rebuilds a pipeline
		// for these and leaves the rest alone; walking every module every frame
		// would rebuild every pipeline every frame.
		//
		// A dropped name appears here too, and `Find` answers null for it -
		// which is how a caller knows to release whatever it built.
		//
		// @return The names in the last owner scope, valid until `Refresh` or `DropOwner`.
		std::span<const core::Name> Changed() const;

		// The lens modules changed by the last `RefreshLenses` or `DropOwner`.
		std::span<const core::Name> ChangedLenses() const;

		// How many modules the library holds.
		//
		// @return The count.
		size_t Size() const;

		// How many lens modules the library holds.
		size_t LensSize() const;

	  private:
		struct Impl;

		// Incomplete here so `shaderc` stays out of this header, which is
		// `ShaderCompiler`'s rule and the reason it has a pimpl of its own.
		std::unique_ptr<Impl> State;
	};
}
