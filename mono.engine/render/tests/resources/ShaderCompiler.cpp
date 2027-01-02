#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>

TEST_SUITE_ID("engine.render.shadercompiler")

using engine::render::ShaderCompilation;
using engine::render::ShaderCompiler;
using engine::render::ShaderOptimizationKind;
using engine::render::ShaderResourceKind;
using engine::render::ShaderStage;

namespace {
	constexpr const char *VALID_FRAGMENT = R"(#version 450
layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;
layout(set = 2, binding = 0) uniform sampler2D SceneColour;
void main() { outColour = vec4(texture(SceneColour, inUv).rgb * 0.5, 1.0); }
)";

	constexpr const char *VALID_VERTEX = R"(#version 450
layout(location = 0) out vec2 outUv;
void main() {
	outUv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
	gl_Position = vec4(outUv * 2.0 - 1.0, 0.0, 1.0);
}
)";

	// The first word of a SPIR-V module. Checking it is what distinguishes
	// "returned some bytes" from "returned SPIR-V".
	constexpr uint32_t SPIRV_MAGIC = 0x07230203u;
}

TEST_CASE("a valid fragment shader compiles to SPIR-V", "[shaderc]") {
	ShaderCompiler compiler;
	const ShaderCompilation result = compiler.Compile(VALID_FRAGMENT, ShaderStage::Fragment, "valid.frag");

	REQUIRE_FALSE(result.Failed);
	REQUIRE(result.Error.empty());
	REQUIRE_FALSE(result.SpirV.empty());
	REQUIRE(result.SpirV.front() == SPIRV_MAGIC);
	CHECK(result.Capabilities.Stage == ShaderStage::Fragment);
	CHECK(result.Capabilities.SpirVBytes == result.SpirV.size() * sizeof(uint32_t));
	CHECK(result.Capabilities.Instructions > 0);
	CHECK(result.Capabilities.TextureInstructions > 0);
	REQUIRE_FALSE(result.Capabilities.RequiredCapabilities.empty());
	CHECK_FALSE(
		engine::render::ShaderCapabilityName(result.Capabilities.RequiredCapabilities.front()).empty()
	);
	REQUIRE(result.Capabilities.Resources.size() == 1);
	CHECK(result.Capabilities.Resources[0].Kind == ShaderResourceKind::SampledTexture);
	CHECK(result.Capabilities.Resources[0].Set == 2);
	CHECK(result.Capabilities.Resources[0].Binding == 0);
}

TEST_CASE("a failed compile says why and where, and the compiler stays usable", "[shaderc]") {
	ShaderCompiler compiler;
	const ShaderCompilation result = compiler.Compile(
		"#version 450\nvoid main() { this is not glsl }\n", ShaderStage::Fragment, "broken.frag"
	);
	// An empty error on invalid input means nothing compiled it. A stub that
	// reports success unconditionally passes every other test in this file and
	// fails only this one.
	REQUIRE(result.Failed);
	REQUIRE_FALSE(result.Error.empty());
	REQUIRE(result.SpirV.empty());

	// The name is what a script author sees to locate the failure, so it has
	// to survive into the message along with the line.
	const ShaderCompilation named = compiler.Compile(
		"#version 450\nvoid main() {\n\tundeclared_function();\n}\n", ShaderStage::Fragment, "named.frag"
	);
	REQUIRE(named.Failed);
	REQUIRE(named.Error.find("named.frag") != std::string::npos);
	REQUIRE(named.Error.find("3") != std::string::npos);

	// An empty source fails rather than returning nothing.
	const ShaderCompilation empty = compiler.Compile("", ShaderStage::Fragment, "empty");
	REQUIRE(empty.Failed);
	REQUIRE_FALSE(empty.Error.empty());

	// Construction builds glslang's tables, so one compiler serves every
	// compile, failed or not; one per shader would make a live edit noticeably
	// slower than the compile it pays for.
	for (int index = 0; index < 8; index++) {
		REQUIRE_FALSE(compiler.Compile(VALID_FRAGMENT, ShaderStage::Fragment, "f").Failed);
		REQUIRE(compiler.Compile("garbage", ShaderStage::Fragment, "g").Failed);
	}
}

TEST_CASE("each stage compiles its own kind and the stage is honoured", "[shaderc]") {
	ShaderCompiler compiler;
	REQUIRE_FALSE(compiler.Compile(VALID_VERTEX, ShaderStage::Vertex, "v").Failed);
	REQUIRE_FALSE(compiler.Compile(VALID_FRAGMENT, ShaderStage::Fragment, "f").Failed);
	REQUIRE_FALSE(
		compiler
			.Compile(
				"#version 450\nlayout(local_size_x = 8) in;\nvoid main() {}\n", ShaderStage::Compute, "c"
			)
			.Failed
	);

	// Not "the fragment shader as a vertex shader": that pair compiles, because
	// a `in vec2` / `out vec4` pass-through is legal GLSL in either stage. These
	// two are genuinely stage-specific. If the stage were dropped on the way
	// through, both would compile and the mismatch would surface later as a
	// pipeline that will not create, much further from the cause.
	REQUIRE(compiler.Compile(VALID_VERTEX, ShaderStage::Fragment, "no-gl-position").Failed);
	REQUIRE(
		compiler.Compile("#version 450\nvoid main() { discard; }\n", ShaderStage::Vertex, "no-discard").Failed
	);
}

TEST_CASE("optimising changes the output but not the outcome", "[shaderc]") {
	ShaderCompiler compiler;
	const ShaderCompilation unoptimised = compiler.Compile(VALID_FRAGMENT, ShaderStage::Fragment, "f");

	compiler.SetOptimise(true);
	const ShaderCompilation optimised = compiler.Compile(VALID_FRAGMENT, ShaderStage::Fragment, "f");

	REQUIRE_FALSE(optimised.Failed);
	REQUIRE(optimised.SpirV.front() == SPIRV_MAGIC);
	REQUIRE(optimised.Optimizations.size() == 2);
	CHECK(optimised.Optimizations[0].Kind == ShaderOptimizationKind::ConstantFolding);
	CHECK(optimised.Optimizations[1].Kind == ShaderOptimizationKind::CommonSubexpressionElimination);
	CHECK(optimised.Optimizations[0].AfterInstructions <= optimised.Optimizations[0].BeforeInstructions);
	CHECK(optimised.Optimizations[1].AfterInstructions <= optimised.Optimizations[1].BeforeInstructions);
	// A trivial module may already be folded by the GLSL front end, but the
	// explicit passes must never make its binary larger.
	REQUIRE(optimised.SpirV.size() <= unoptimised.SpirV.size());
}

TEST_CASE("capabilities estimate buffers and compute workgroups", "[shaderc][capabilities]") {
	constexpr const char *source = R"(#version 450
layout(local_size_x = 8, local_size_y = 4, local_size_z = 2) in;
layout(set = 1, binding = 0) uniform Parameters { vec4 scale; } parameters;
layout(set = 1, binding = 1, rgba16f) uniform image2D outputImage;
void main() { imageStore(outputImage, ivec2(gl_GlobalInvocationID.xy), parameters.scale); }
)";
	ShaderCompiler compiler;
	const ShaderCompilation result = compiler.Compile(source, ShaderStage::Compute, "estimate.comp");

	REQUIRE_FALSE(result.Failed);
	CHECK(result.Capabilities.Stage == ShaderStage::Compute);
	CHECK(result.Capabilities.WorkgroupX == 8);
	CHECK(result.Capabilities.WorkgroupY == 4);
	CHECK(result.Capabilities.WorkgroupZ == 2);
	CHECK(result.Capabilities.DeclaredBufferBytes >= 16);
	CHECK(result.Capabilities.MemoryInstructions > 0);
	CHECK(
		std::any_of(
			result.Capabilities.Resources.begin(),
			result.Capabilities.Resources.end(),
			[](const auto &resource) { return resource.Kind == ShaderResourceKind::UniformBuffer; }
		)
	);
	CHECK(
		std::any_of(
			result.Capabilities.Resources.begin(),
			result.Capabilities.Resources.end(),
			[](const auto &resource) { return resource.Kind == ShaderResourceKind::StorageTexture; }
		)
	);
}

TEST_CASE("a shader cannot name a file or a memory address", "[shaderc]") {
	ShaderCompiler compiler;
	const ShaderCompilation included = compiler.Compile(
		"#version 450\n#extension GL_GOOGLE_include_directive : require\n#include \"/etc/hostname\"\n"
		"void main() {}\n",
		ShaderStage::Fragment,
		"include.frag"
	);
	CHECK(included.Failed);

	constexpr const char *ADDRESS = R"(#version 450
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
layout(local_size_x = 1) in;
layout(buffer_reference, std430) buffer Anything { uint word; };
layout(set = 1, binding = 0) buffer Out { uint word; } result;
layout(set = 2, binding = 0) uniform In { uvec2 address; };
void main() { result.word = Anything(address).word; }
)";
	const ShaderCompilation raw = compiler.Compile(ADDRESS, ShaderStage::Compute, "address.comp");
	CHECK(raw.Failed);
	CHECK(raw.SpirV.empty());
	CHECK(raw.Error.find("address.comp") != std::string::npos);
	CHECK(raw.Error.find("buffer references") != std::string::npos);

	// Legal GLSL for a device feature the renderer never turns on.
	const ShaderCompilation extended = compiler.Compile(
		R"(#version 450
#extension GL_EXT_nonuniform_qualifier : require
layout(set = 2, binding = 0) uniform sampler2D pictures[4];
layout(location = 0) flat in int which;
layout(location = 0) out vec4 colour;
void main() { colour = texture(pictures[nonuniformEXT(which)], vec2(0.5)); }
)",
		ShaderStage::Fragment,
		"extended.frag"
	);
	CHECK(extended.Failed);
	CHECK(extended.SpirV.empty());
	CHECK(extended.Error.find("extended.frag") != std::string::npos);
	CHECK(extended.Error.find("device extension") != std::string::npos);
}
