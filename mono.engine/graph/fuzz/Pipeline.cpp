#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/RenderGraph.hpp>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>

// Pipeline files, as a downloaded game holds them: text to a set, and each of its
// documents through the walks and into a graph.
namespace {
	using namespace engine::graph;

	void Require(bool condition, const char *what) {
		if (condition) return;
		std::cerr << what << '\n';
		std::abort();
	}

	// Its own text is what a document keeps, whatever it was read from.
	template <class Document> void RoundTrip(const Document &document) {
		const std::string text = Write(document);
		Document again;
		PipelineDocumentError error;
		if (Read(text, again, error) != PipelineDocumentStatus::Ok) {
			std::cerr << error.Reason << '\n';
			Require(false, "refuses what it wrote");
		}
		Require(Write(again) == text, "writes something else the second time");
	}

	void Follow(const PipelineDocument &document, const PipelineSet *library) {
		(void)IsSubgraph(document);
		(void)BoundaryOf(document, library);
		(void)PositionsOf(document);
		PipelineDocumentError error;
		PipelineExpansion expansion;
		const bool expands =
			ExpandDocument(document, library, expansion, error) == PipelineDocumentStatus::Ok;
		RenderGraph graph;
		const PipelineDocumentStatus built = Build(document, library, graph, error);
		Require(expands || built != PipelineDocumentStatus::Ok, "builds what does not expand");
	}
}

extern "C" int LLVMFuzzerInitialize(int *count, char ***arguments) {
	if (*count != 3 || std::string_view((*arguments)[1]) != "--write-seeds") return 0;
	const std::filesystem::path directory((*arguments)[2]);
	std::filesystem::create_directories(directory);
	const std::filesystem::path source(MONO_SOURCE_DIRECTORY);
	size_t seeds = 0;
	const auto keep = [&](const std::string &name, const std::string &text) {
		std::ofstream file(directory / name, std::ios::binary);
		file << text;
		Require(file.good(), "a seed was not written");
		++seeds;
	};
	for (const char *folder : {"mono.engine/examples/assets/pipelines", "mono.engine/graph/tests/golden"})
		for (const auto &entry : std::filesystem::directory_iterator(source / folder)) {
			if (!entry.path().extension().string().starts_with(".pipeline")) continue;
			std::ifstream file(entry.path(), std::ios::binary);
			keep(entry.path().filename().string(), {std::istreambuf_iterator<char>(file), {}});
		}
	for (const engine::core::Name name : BuiltinSubgraphs())
		keep(std::string(name.Text()) + ".subgraph", Write(*BuiltinSubgraph(name)));
	// Small ones as well: a change in ten lines is worth more than one in a thousand.
	keep(
		"walk.pipelines",
		"renderpipelines 4\n"
		"pipeline \"frame\"\nnode \"a\" \"composite\" view\nset \"graph\" \"inner\"\n"
		"pipeline \"inner\"\nnode \"b\" \"composite\" view\nset \"graph\" \"frame\"\n"
	);
	std::cout << "wrote " << seeds << " pipeline seeds\n";
	std::exit(0);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *input, size_t size) {
	const std::string_view text(reinterpret_cast<const char *>(input), size);
	PipelineDocumentError error;
	PipelineDocument document;
	if (Read(text, document, error) == PipelineDocumentStatus::Ok) {
		RoundTrip(document);
		Follow(document, nullptr);
	}
	PipelineSet set;
	if (Read(text, set, error) != PipelineDocumentStatus::Ok) return 0;
	RoundTrip(set);
	(void)FrameNames(set);
	for (const engine::core::Name name : set.Names())
		if (const PipelineDocument *held = set.Find(name)) Follow(*held, &set);
	PipelineSet merged = set;
	(void)MergePipelines(merged, set, "again");
	return 0;
}
