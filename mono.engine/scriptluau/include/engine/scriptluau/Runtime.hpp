#pragma once

// Opening a Luau VM over a world.
//
// **The whole public surface of this module is one function**, and that is what
// the split bought. Everything a script can name - the class tree, the property
// surface, the services, the signals, the tick - is `script`'s and has no VM in
// it; what lives here is the part that meets a `lua_State *`, and nothing
// outside this directory ever holds one.
//
// A caller that wants "a runtime of whichever language this file is written in"
// wants `engine/scripthost/Runtime.hpp` instead. This header is for a caller
// that has already decided, and for that factory.
//
// @tier L10 · shared
// @since v0.19

#include <engine/script/Runtime.hpp>
#include <engine/script/SourceDiagnostic.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::script {

	// Opens a Luau VM over `store`.
	//
	// @param store  The world scripts create instances in. Outlives the result.
	// @param limits What bounds a script.
	// @return The runtime.
	std::unique_ptr<Runtime> MakeLuauRuntime(ecs::Store &store, const RuntimeLimits &limits = {});

	// How many programs this process has compiled. Runtimes share byte code, so a
	// program a second world starts leaves this where it was.
	//
	// @threadsafe
	// @since v0.28
	uint64_t CompiledLuauChunks();

	// Type-checks one bounded package source under the package-only vocabulary.
	// The check never opens a VM or reaches a world, so a refusal can happen
	// before a caller begins an atomic world transaction.
	bool
	CheckLuauDataScriptPackageSource(std::string_view source, std::string_view entry, std::string &error);

	// Parses and type-checks one game script, nonstrict, against the engine's
	// declarations, without running it. Syntax errors alone are returned while
	// the source does not parse; an unknown name carries the closest known one.
	// The first call loads the declarations, later calls reuse them.
	std::vector<SourceDiagnostic> LintLuauSource(std::string_view source);
}
