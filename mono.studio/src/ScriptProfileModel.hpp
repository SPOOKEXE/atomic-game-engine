#pragma once

// What the script profiler panels show, worked out before anything is drawn.
//
// A run has several runtimes: the authority's, and one for each Play client.
// The panels read them all, because a game's continuing script work is often in
// its clients alone.
//
// @tier L13 · client

#include <engine/script/Runtime.hpp>
#include <engine/world/Universe.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace studio {

	// One runtime of a run, with the world it is bound to.
	struct ProfiledRuntime {
		engine::world::WorldId World;
		std::string Name;
		// Held for the pass over the panel; the world's scheduler owns it.
		std::shared_ptr<engine::script::Runtime> Runtime;
		// Whether this is a Play client's own runtime.
		bool Client = false;
	};

	// One script's top level.
	struct ScriptCostRow {
		std::string Name;
		uint64_t Steps = 0;
		bool Completed = true;
	};

	// The scripts of one runtime, most steps first.
	struct ScriptCostTable {
		std::vector<ScriptCostRow> Rows;
		uint64_t Total = 0;
	};

	// Reads the costs and names them from `store`, the runtime's own world.
	ScriptCostTable ScriptCostsOf(const engine::ecs::Store &store, const engine::script::Runtime &runtime);

	// Why a runtime has no scripts to list, in words that say what to do.
	const char *NoScriptCosts(bool client);

	// Why a runtime has no source samples, or null when it has some.
	const char *NoScriptSamples(const engine::script::Runtime &runtime);
}
