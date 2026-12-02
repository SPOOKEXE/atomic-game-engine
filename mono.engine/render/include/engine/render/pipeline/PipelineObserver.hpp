#pragma once

// Pipeline observation on a renderer.
//
// Times every node of one installed render pipeline through the engine
// executor's hooks, for the studio's pipeline graph.
//
//     render::ObservePipeline(renderer, pipeline);
//     ...render a frame...
//     for (const auto &node : render::ObservedRun(renderer).Nodes) ...
//
// @tier L12 · client

#include <engine/ang/Runner.hpp>
#include <engine/core/Name.hpp>

#include <vector>

namespace engine::render {

	class Renderer;

	// What one observed frame did with one render node.
	struct PipelineNodeRun {
		// Authored node name.
		core::Name Node;
		// Ran, or Failed when its handler refused.
		ang::NodeStatus Status = ang::NodeStatus::Idle;
		// CPU recording time, from the start of the observed frame.
		double BeginMilliseconds = 0.0;
		double Milliseconds = 0.0;
	};

	// One frame of an observed pipeline, in execution order. A node that runs
	// per view or per world appears once for each.
	struct PipelineRun {
		core::Name Pipeline;
		std::vector<PipelineNodeRun> Nodes;
		double Milliseconds = 0.0;
	};

	// Records every execution of one installed pipeline through the engine
	// executor's hooks. An invalid name stops, and costs nothing per node.
	void ObservePipeline(Renderer &renderer, core::Name pipeline);

	// The last frame that finished for the observed pipeline.
	const PipelineRun &ObservedRun(const Renderer &renderer);
}
