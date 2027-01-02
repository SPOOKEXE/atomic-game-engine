// Checked-in render pipelines run through the shared document reader and the
// ang-backed engine executor, compared with the recorded text and pass order.

#include <engine/core/Paths.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/RenderStage.hpp>
#include <engine/graph/Schedule.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.examples.nodegraphgoldens")
TEST_DEPENDS("engine.graph.pipelinedocument")
TEST_DEPENDS("engine.graph.renderstage")

namespace {
	using engine::core::Name;
	using namespace engine::graph;

	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	uint64_t Fnv(std::string_view text) {
		uint64_t hash = 0xcbf29ce484222325ull;
		for (const char character : text) {
			hash ^= static_cast<unsigned char>(character);
			hash *= 0x100000001b3ull;
		}
		return hash;
	}

	std::string LoadText(std::string_view name) {
		const std::filesystem::path path = engine::core::Paths::Assets() / "examples" / name;
		std::ifstream input(path, std::ios::binary);
		REQUIRE(input);
		return std::string(std::istreambuf_iterator<char>(input), {});
	}

	// Every invocation as "name@view/world", in executor order.
	struct Trace final : NodeRunner {
		std::string Text;
		size_t Calls = 0;
		bool Run(const RunContext &context) override {
			Text += context.Name.Text();
			Text += '@' + std::to_string(static_cast<int64_t>(context.View)) + '/' +
					std::to_string(static_cast<int64_t>(context.World)) + ';';
			++Calls;
			return true;
		}
	};

	struct Golden {
		std::string_view File;
		size_t Edits = 0;
		uint64_t Written = 0;
		size_t Calls = 0;
		uint64_t Executed = 0;
	};

	// `Edits` and `Written` follow the checked-in text. `Calls` and `Executed` were
	// recorded with every pass written out by hand, so a composite that stops
	// expanding to the same passes in the same order shows up here.
	constexpr Golden GOLDENS[] = {
		{"RenderFeaturesDemo/RenderFeatures.pipeline",
		 135,
		 0x3aa9c12e33ed24d8ull,
		 250,
		 0x2880fb3d6c0034d3ull},
		{"RenderFeaturesDemo/CompositorDemo.pipeline",
		 163,
		 0xb5a742b76198fefdull,
		 268,
		 0x8a8643c65de7253bull},
		{"RenderFeaturesDemo/RaytraceDemo.pipeline", 59, 0x3058f04bce4853f4ull, 44, 0x90a8e5d92b9d1d59ull},
		{"RenderFeaturesDemo/PathtraceDemo.pipeline", 68, 0x784c35e8ec4a444bull, 50, 0x5d4309735188f0ddull},
		{"Lighting/MirrorRoom.pipeline", 25, 0x5b5aa3fe3b758663ull, 42, 0x146b580fef3c1c45ull},
		{"BlockValley/BlockValley.pipeline", 156, 0x64c8df92773bafb2ull, 262, 0x6a09c24a91e65841ull},
	};
}

TEST_CASE("checked-in render pipelines read, write and execute as recorded", "[examples][graph][golden]") {
	const StagedAssets assets;
	RegisterRenderNodeKinds();
	for (const Golden &golden : GOLDENS) {
		INFO(golden.File);
		const std::string text = LoadText(golden.File);
		PipelineDocument document;
		Name offender;
		REQUIRE(Read(text, document, offender) == PipelineDocumentStatus::Ok);
		const std::string written = Write(document);
		CHECK(written == text);

		RenderGraph graph;
		REQUIRE(Build(document, graph, offender) == PipelineDocumentStatus::Ok);
		CompiledGraph compiled;
		REQUIRE(graph.Compile(compiled, offender) == GraphStatus::Ok);
		ExecutionSchedule schedule;
		REQUIRE(CompileSchedule(graph, schedule, offender) == ScheduleStatus::Ok);
		RenderStageProjection authored;
		RenderStageProjection scheduled;
		REQUIRE(ProjectRenderStage(graph, compiled, authored, offender) == EngineGraphStatus::Ok);
		REQUIRE(ProjectRenderStage(graph, compiled, schedule, scheduled, offender) == EngineGraphStatus::Ok);

		const std::vector<uint64_t> worlds{7, 7, 9};
		Trace trace;
		REQUIRE(ExecuteRenderStage(graph, authored, trace, worlds));
		REQUIRE(ExecuteRenderStage(graph, scheduled, trace, worlds));
		CHECK(document.Count() == golden.Edits);
		CHECK(Fnv(written) == golden.Written);
		CHECK(trace.Calls == golden.Calls);
		CHECK(Fnv(trace.Text) == golden.Executed);
	}
}
