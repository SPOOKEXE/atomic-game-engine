#pragma once

#include <engine/core/Paths.hpp>
#include <engine/graph/PipelineDocument.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace engine::render::test {

	// The staged recipe that a runnable demo selects, with every pass and resource
	// on a line of its own so a test can patch one.
	inline graph::PipelineDocument DemoPipelineAsset(std::string_view name) {
		const std::filesystem::path path =
			core::Paths::Base().parent_path() / "assets" / "examples" / "pipelines" / std::string(name);
		std::ifstream input(path, std::ios::binary);
		REQUIRE(input);
		const std::string text(std::istreambuf_iterator<char>(input), {});
		graph::PipelineDocument document;
		graph::PipelineDocumentError error;
		const graph::PipelineDocumentStatus read = graph::Read(text, document, error);
		INFO(error.Reason);
		REQUIRE(read == graph::PipelineDocumentStatus::Ok);
		return graph::FlatDocument(document);
	}
}
