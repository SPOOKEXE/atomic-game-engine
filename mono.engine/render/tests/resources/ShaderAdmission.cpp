// Compiled shaders arrive from a server or a file, so each door they come in by
// has to refuse words no driver may be given.

#include "../RenderFixture.hpp"

#include <engine/assets/Shader.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderBake.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.shaderadmission")
TEST_DEPENDS("engine.render.shadercompiler")

namespace {
	using engine::core::Name;
	using engine::render::ShaderStage;
	using Words = std::vector<uint32_t>;

	constexpr std::array STAGES{ShaderStage::Vertex, ShaderStage::Fragment, ShaderStage::Compute};

	const char *SourceOf(ShaderStage stage) {
		switch (stage) {
		case ShaderStage::Vertex:
			return "#version 450\nvoid main() { gl_Position = vec4(0.5) + vec4(gl_VertexIndex); }\n";
		case ShaderStage::Fragment:
			return "#version 450\nlayout(location = 0) out vec4 colour;\n"
				   "void main() { colour = vec4(0.5) + gl_FragCoord; }\n";
		case ShaderStage::Compute:
			break;
		}
		return "#version 450\nlayout(local_size_x = 8, local_size_y = 8) in;\n"
			   "layout(set = 1, binding = 0, rgba16f) uniform writeonly image2D result;\n"
			   "void main() { imageStore(result, ivec2(gl_GlobalInvocationID.xy), vec4(0.5)); }\n";
	}

	Words Compiled(std::string_view source, ShaderStage stage) {
		engine::render::ShaderCompiler compiler;
		const auto built = compiler.Compile(source, stage, "admission");
		INFO(built.Error);
		REQUIRE_FALSE(built.Failed);
		return built.SpirV;
	}

	// The word where the first instruction of `opcode` starts, or the size.
	size_t Find(const Words &words, uint32_t opcode) {
		size_t at = 5;
		while (at < words.size() && (words[at] & 0xffffu) != opcode)
			at += words[at] >> 16;
		return at;
	}

	// Modules a valid header hides: each passes the container's own check.
	std::vector<std::pair<std::string, Words>> Broken(ShaderStage stage) {
		constexpr uint32_t MEMORY_MODEL = 14, ENTRY_POINT = 15, RETURN = 253, FUNCTION_END = 56;
		const Words good = Compiled(SourceOf(stage), stage);
		std::vector<std::pair<std::string, Words>> out;
		out.emplace_back("header alone", Words(good.begin(), good.begin() + 5));
		Words words = good;
		words.resize(Find(good, FUNCTION_END));
		out.emplace_back("no end of its function", words);
		words = good;
		words[Find(good, RETURN)] = (1u << 16) | 0xfffu;
		out.emplace_back("an unknown instruction", words);
		words = good;
		words[3] = 1;
		out.emplace_back("an id past its bound", words);
		words = good;
		words[Find(good, MEMORY_MODEL)] = 0;
		out.emplace_back("an instruction of no length", words);
		words = good;
		words[Find(good, ENTRY_POINT) + 2] = 0x00ffffffu;
		out.emplace_back("an entry point that is not there", words);
		// Valid for some stage, and not the one it is filed under.
		const ShaderStage other =
			stage == ShaderStage::Compute ? ShaderStage::Fragment : ShaderStage::Compute;
		out.emplace_back("another stage", Compiled(SourceOf(other), other));
		return out;
	}

	const char *Spelling(ShaderStage stage) {
		return stage == ShaderStage::Vertex	   ? "vertex"
			   : stage == ShaderStage::Compute ? "compute"
											   : "fragment";
	}

	engine::assets::ShaderData Container(const Words &words, ShaderStage stage, std::string_view abi) {
		engine::assets::ShaderData data;
		data.CompilerVersion = "test";
		data.OptimizerVersion = "none";
		data.TranslatorVersion = "none";
		data.ShaderAbi = std::string(abi);
		data.TargetEnvironment = "vulkan1.0";
		engine::assets::ShaderVariant variant;
		variant.Name = "material";
		variant.Stage = Spelling(stage);
		engine::core::ByteWriter bytes;
		for (const uint32_t word : words)
			bytes.WriteUInt32(word);
		variant.Payloads.push_back({"spirv", "main", "spirv1.0", bytes.TakeBytes()});
		data.Variants.push_back(std::move(variant));
		REQUIRE(data.IsValid());
		return data;
	}
}

TEST_CASE("a compiled shader is validated before anything reads it", "[render][shader][hostile]") {
	using namespace engine::render;
	ShaderLibrary library;
	Renderer renderer;
	const Name owner("admission-owner");
	std::string failure;
	for (const ShaderStage stage : STAGES) {
		INFO(Spelling(stage));
		const Words good = Compiled(SourceOf(stage), stage);
		CHECK_FALSE(library.InstallBaked(Name("good"), Container(good, stage, BAKED_SURFACE_ABI), owner));
		CHECK(renderer.AddGraphShader(Name("good"), Container(good, stage, "graph"), failure));
		for (const auto &[what, words] : Broken(stage)) {
			INFO(what);
			CHECK(library.InstallBaked(Name("bad"), Container(words, stage, BAKED_SURFACE_ABI), owner));
			CHECK_FALSE(renderer.AddGraphShader(Name("bad"), Container(words, stage, "graph"), failure));
			CHECK_FALSE(renderer.HasGraphShader(Name("bad")));
			if (stage == ShaderStage::Fragment)
				CHECK(library.InstallCooked(
					Name("bad"), Container(words, stage, "atomic.material.v1"), "material", owner
				));
		}
	}
}

TEST_CASE("a shader may read only the slots its draw binds", "[render][shader][hostile][gpu][.]") {
	using namespace engine::render;
	test::FixtureDevice fixture;
	fixture.Initialise();
	Renderer &renderer = fixture.Render;
	const auto fragment = [](std::string_view declared, std::string_view read) {
		return Compiled(
			"#version 450\nlayout(location = 0) out vec4 colour;\n" + std::string(declared) +
				"\nvoid main() { colour = " + std::string(read) + "; }\n",
			ShaderStage::Fragment
		);
	};
	const Words plain = fragment("", "vec4(0.5)");
	const std::array<Words, 5> beyond{
		fragment("layout(set = 3, binding = 9) uniform Far { vec4 A; } far;", "far.A"),
		fragment("layout(set = 0, binding = 0) uniform Stray { vec4 A; } stray;", "stray.A"),
		fragment("layout(set = 2, binding = 40) uniform sampler2D far;", "texture(far, vec2(0.5))"),
		fragment("layout(set = 2, binding = 0) uniform sampler2D all[4];", "texture(all[3], vec2(0.5))"),
		fragment("layout(set = 2, binding = 0) readonly buffer Rows { vec4 A[]; } rows;", "rows.A[0]"),
	};
	const Words compute = Compiled(SourceOf(ShaderStage::Compute), ShaderStage::Compute);
	const Name good("within"), bad("beyond");
	CHECK(renderer.AddMaterialShader(good, plain, {}, plain));
	CHECK(renderer.AddLensShader(good, plain));
	CHECK(renderer.AddPassShader(good, plain));
	CHECK(renderer.SetPostProcessShader(good, plain));
	for (size_t index = 0; index < beyond.size(); ++index) {
		INFO(index);
		const Words &words = beyond[index];
		CHECK_FALSE(renderer.AddMaterialShader(bad, words, {}, plain));
		CHECK_FALSE(renderer.AddMaterialShader(bad, plain, {}, words));
		CHECK_FALSE(renderer.AddLensShader(bad, words));
		CHECK_FALSE(renderer.AddPassShader(bad, words));
		CHECK_FALSE(renderer.SetPostProcessShader(bad, words));
		const std::array<std::span<const uint32_t>, CONTENT_PROGRAM_COUNT> content{
			words, plain, compute, compute, plain, plain
		};
		CHECK_FALSE(renderer.AddContentShader(bad, content));
	}
	const Words image = Compiled(
		"#version 450\nlayout(local_size_x = 8, local_size_y = 8) in;\n"
		"layout(set = 1, binding = 3, rgba16f) uniform writeonly image2D result;\n"
		"void main() { imageStore(result, ivec2(gl_GlobalInvocationID.xy), vec4(0.5)); }\n",
		ShaderStage::Compute
	);
	CHECK(renderer.AddPassShader(good, compute, {}, {}, true));
	CHECK_FALSE(renderer.AddPassShader(bad, image, {}, {}, true));
}
