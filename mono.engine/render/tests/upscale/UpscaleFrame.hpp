#pragma once

// The default frame with its scene drawn small and built back up, as text.

#include <engine/graph/PipelineDocument.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

namespace engine::render::test {

	inline std::string UpscaledFrame(std::string_view method, float scale, float sharpness = 0.0f) {
		std::string text = graph::Write(graph::DefaultPbrDocument());
		const size_t post = text.find("node \"post\"");
		REQUIRE(post != std::string::npos);
		const std::string_view drawn = "reads \"wormholed\" \"colour\"";
		const size_t reads = text.find(drawn, post);
		REQUIRE(reads != std::string::npos);
		text.replace(reads, drawn.size(), "reads \"upscaled\" \"colour\"");
		text.insert(
			post,
			"node \"temporal\" \"composite\" view\n"
			"set \"graph\" \"engine.upscale\"\n"
			"reads \"wormholed\" \"colour\"\n"
			"reads \"volume-lit\" \"opaque\"\n"
			"reads \"depth\"\n"
			"reads \"ordered-entities\"\n"
			"reads \"lod-instances\"\n"
			"writes \"upscaled\" \"result\"\n"
		);
		text += "set \"method\" \"" + std::string(method) + "\" \"upscale\"\n";
		text += "set \"scale\" \"" + std::to_string(scale) + "\" \"upscale\"\n";
		text += "set \"sharpness\" \"" + std::to_string(sharpness) + "\" \"upscale\"\n";
		return text;
	}
}
