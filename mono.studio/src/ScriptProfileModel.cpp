#include "ScriptProfileModel.hpp"

#include <engine/ecs/Store.hpp>

#include <algorithm>
#include <studio/Widgets.hpp>

namespace studio {

	ScriptCostTable ScriptCostsOf(const engine::ecs::Store &store, const engine::script::Runtime &runtime) {
		ScriptCostTable table;
		table.Rows.reserve(runtime.Costs().size());
		for (const engine::script::ScriptCost &cost : runtime.Costs()) {
			table.Rows.push_back(
				{store.Alive(cost.Instance) ? std::string(Label(store.InstanceNameOf(cost.Instance)))
											: std::string("(deleted)"),
				 cost.Steps,
				 cost.Completed}
			);
			table.Total += cost.Steps;
		}
		// Sorted here, because `Costs` promises the order the scripts ran in.
		std::ranges::stable_sort(table.Rows, std::ranges::greater{}, &ScriptCostRow::Steps);
		return table;
	}

	const char *NoScriptCosts(bool client) {
		return client ? "No LocalScript has run in this client yet. They start when its join is done."
					  : "No Script ran in this world. Scripts for the player run in the client's world.";
	}

	const char *NoScriptSamples(const engine::script::Runtime &runtime) {
		if (!runtime.Profile().Nodes().empty()) return nullptr;
		if (runtime.Which() == engine::script::Language::JavaScript)
			return "JavaScript is not sampled by line. Its steps are in the list above.";
		if (runtime.Costs().empty()) return "No script has run here yet.";
		return "No script code has run here since this panel opened. Press Stop, then Play with the panel "
			   "open to sample what the scripts do as they start.";
	}
}
