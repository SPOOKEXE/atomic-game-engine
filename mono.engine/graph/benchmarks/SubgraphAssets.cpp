// What an edit to a shared subgraph costs before a renderer hears of it: expansion of a
// whole frame, and the plan over a set of frames that all use what was edited.

#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/SubgraphAssets.hpp>
#include <engine/testing/Bench.hpp>
#include <engine/testing/Suite.hpp>

#include <cstdlib>
#include <string>

TEST_SUITE_ID("engine.graph.bench.subgraphassets")

namespace {
	using namespace engine::graph;
	using engine::core::Name;

	struct Sets {
		PipelineSet Before;
		// The shared subgraph edited, which reaches every frame.
		PipelineSet After;
		// One frame edited, which reaches nothing else.
		PipelineSet One;
	};

	// Eight frames of the default chain, each through its own copy of one shared subgraph.
	const Sets &Fixture() {
		static const Sets SETS = [] {
			RegisterRenderNodeKinds();
			Sets sets;
			const Name shared("engine.post");
			sets.Before.Set(shared, *BuiltinSubgraph(shared));
			for (int index = 0; index < 8; ++index)
				sets.Before.Set(Name("frame " + std::to_string(index)), DefaultPbrDocument());
			sets.After = sets.Before;
			PipelineDocument edited = *BuiltinSubgraph(shared);
			edited.Record({.Kind = EditKind::Enable, .Name = Name("adornments"), .Enabled = false});
			sets.After.Set(shared, std::move(edited));
			sets.One = sets.Before;
			PipelineDocument frame = DefaultPbrDocument();
			frame.Record({.Kind = EditKind::Enable, .Name = Name("weather"), .Enabled = false});
			sets.One.Set(Name("frame 3"), std::move(frame));
			return sets;
		}();
		return SETS;
	}

	bool Runs(const PipelineDocument &document, const PipelineSet &set, std::string &reason) {
		RenderGraph graph;
		PipelineDocumentError error;
		const PipelineDocumentStatus status = IsSubgraph(document)
												  ? ReplayDocument(document, &set, graph, error)
												  : Build(document, &set, graph, error);
		reason = error.Reason;
		return status == PipelineDocumentStatus::Ok;
	}
}

BENCH("ExpandDocument default frame", 1) {
	const Sets &sets = Fixture();
	PipelineExpansion expansion;
	PipelineDocumentError error;
	if (ExpandDocument(*sets.Before.Find(Name("frame 0")), &sets.Before, expansion, error) !=
		PipelineDocumentStatus::Ok)
		std::abort();
}

BENCH("RevisionOf default frame", 1) {
	const Sets &sets = Fixture();
	if (RevisionOf(*sets.Before.Find(Name("frame 0")), &sets.Before) == 0) std::abort();
}

BENCH("PlanReplacement one subgraph under eight frames", 1) {
	const Sets &sets = Fixture();
	if (PlanReplacement(sets.Before, sets.After, Runs).Frames.size() != 8) std::abort();
}

BENCH("PlanReplacement one frame of eight", 1) {
	const Sets &sets = Fixture();
	if (PlanReplacement(sets.Before, sets.One, Runs).Frames.size() != 1) std::abort();
}
