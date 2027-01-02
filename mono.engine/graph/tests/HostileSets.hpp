#pragma once

// Render graph sets small enough to send and far too large to expand.

#include <engine/graph/PipelineDocument.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <string>

namespace engine::graph::test {
	inline constexpr size_t MULTIPLYING_WIDTH = 4;
	inline constexpr const char *MULTIPLYING_TOP = "many.15";

	// What the subgraphs hand down. A handed parameter ends at a subgraph without one,
	// which a merge has to follow and an expansion refuses at the first it reaches.
	enum class Handing { Nothing, Parameter };

	// Fifteen subgraphs, each placing the one below four times over one image. The last
	// has no pass in it, so nothing is ever added that the node limit would count: four
	// to the fifteenth composites.
	inline PipelineSet MultiplyingSubgraphs(Handing handing) {
		PipelineSet set;
		const auto add = [&set](size_t level, const std::string &body) {
			PipelineDocument document;
			PipelineDocumentError error;
			const auto read = Read(
				"renderpipeline 4\nresource \"x\" colour RGBA16F\ninput \"x\"\n" + body, document, error
			);
			INFO(error.Reason);
			REQUIRE(read == PipelineDocumentStatus::Ok);
			set.Set(core::Name("many." + std::to_string(level)), std::move(document));
		};
		add(0, "");
		for (size_t level = 1; level <= 15; ++level) {
			std::string body, parameters;
			for (size_t copy = 0; copy < MULTIPLYING_WIDTH; ++copy) {
				const std::string name = "\"c" + std::to_string(copy) + '"';
				body += "node " + name + " \"composite\" view\nset \"graph\" \"many." +
						std::to_string(level - 1) + "\"\nreads \"x\" \"x\"\n";
				parameters += "parameter \"p\" " + name + " \"p\"\n";
			}
			add(level, handing == Handing::Parameter ? body + parameters : body);
		}
		return set;
	}

	// A frame that places the largest of them.
	inline PipelineDocument MultiplyingFrame(Handing handing) {
		PipelineDocument document;
		PipelineDocumentError error;
		const auto read = Read(
			"renderpipeline 4\nresource \"lit\" colour RGBA16F external=yes\n"
			"node \"t\" \"composite\" view\nset \"graph\" \"many.15\"\n" +
				std::string(handing == Handing::Parameter ? "set \"p\" \"feed\"\n" : "") +
				"reads \"lit\" \"x\"\n",
			document,
			error
		);
		INFO(error.Reason);
		REQUIRE(read == PipelineDocumentStatus::Ok);
		return document;
	}
}
