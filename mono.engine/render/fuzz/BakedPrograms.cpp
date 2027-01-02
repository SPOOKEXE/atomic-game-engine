#include "resources/MaterialSamplerAdmission.hpp"
#include "resources/ShaderAdmission.hpp"

#include <engine/assets/Shader.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/render/resources/ShaderBake.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Compiled programs, as a baked `.ashader` or a server hands them over.
//
// The first byte says what follows: a whole container, or the words of one program
// for a stage. The second form is what lets a change reach the module itself, since a
// container is refused for most changes to its own fields.
namespace {
	using namespace engine;
	using namespace engine::render;

	void Require(bool condition, const char *what) {
		if (condition) return;
		std::cerr << what << '\n';
		std::abort();
	}

	constexpr std::array<std::pair<ShaderStage, std::string_view>, 3> SOURCES{{
		{ShaderStage::Vertex, R"(#version 450
layout(set = 1, binding = 0) uniform Camera { mat4 ViewProjection; } camera;
layout(location = 0) in vec3 position;
layout(location = 0) out vec2 uv;
void main() { uv = position.xy * 0.5; gl_Position = camera.ViewProjection * vec4(position, 1.0); }
)"},
		{ShaderStage::Fragment, R"(#version 450
layout(set = 2, binding = 2) uniform sampler2D colourMap;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 colour;
void main() {
	vec4 sum = vec4(0.0);
	for (int at = 0; at < 4; ++at) sum += texture(colourMap, uv + vec2(float(at) * 0.01, 0.0));
	if (sum.a < 0.5) discard;
	colour = sum * 0.25;
}
)"},
		{ShaderStage::Compute, R"(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) readonly buffer Values { vec4 values[]; };
layout(set = 1, binding = 0, rgba8) uniform writeonly image2D target;
void main() {
	ivec2 at = ivec2(gl_GlobalInvocationID.xy);
	imageStore(target, at, values[at.x & 7]);
}
)"},
	}};

	assets::ShaderVariant VariantOf(ShaderStage stage, std::span<const std::byte> words) {
		assets::ShaderVariant variant;
		variant.Name = variant.Stage = Describe(stage);
		if (stage == ShaderStage::Compute) variant.WorkgroupX = variant.WorkgroupY = 8;
		variant.Payloads.push_back({"spirv", "main", "spirv1.0", {words.begin(), words.end()}});
		return variant;
	}

	assets::ShaderData ContainerOf(std::vector<assets::ShaderVariant> variants) {
		assets::ShaderData data;
		data.CompilerVersion = data.OptimizerVersion = data.TranslatorVersion = "fuzz.seed";
		data.ShaderAbi = BAKED_SURFACE_ABI;
		data.TargetEnvironment = "vulkan1.0";
		data.Variants = std::move(variants);
		return data;
	}
}

extern "C" int LLVMFuzzerInitialize(int *count, char ***arguments) {
	if (*count != 3 || std::string_view((*arguments)[1]) != "--write-seeds") return 0;
	const std::filesystem::path directory((*arguments)[2]);
	std::filesystem::create_directories(directory);
	const auto keep = [&](const std::string &name, uint8_t form, std::span<const std::byte> bytes) {
		std::ofstream file(directory / name, std::ios::binary);
		file.put(static_cast<char>(form));
		file.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		Require(file.good(), "a seed was not written");
	};
	ShaderCompiler compiler;
	std::vector<assets::ShaderVariant> variants;
	for (size_t index = 0; index < SOURCES.size(); ++index) {
		const auto [stage, source] = SOURCES[index];
		const ShaderCompilation built = compiler.Compile(source, stage, "seed");
		if (built.Failed) std::cerr << built.Error << '\n';
		Require(!built.Failed, "a seed does not compile");
		core::ByteWriter words;
		for (const uint32_t word : built.SpirV)
			words.WriteUInt32(word);
		keep(std::string(Describe(stage)) + ".spv", static_cast<uint8_t>(index + 1), words.Bytes());
		variants.push_back(VariantOf(stage, words.Bytes()));
	}
	std::ranges::sort(variants, {}, &assets::ShaderVariant::Name);
	core::ByteWriter container;
	Require(assets::Shader::Write(container, ContainerOf(std::move(variants))), "the container is not valid");
	keep("baked.ashader", 0, container.Bytes());
	std::cout << "wrote " << SOURCES.size() + 1 << " baked program seeds\n";
	std::exit(0);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *input, size_t size) {
	if (size == 0) return 0;
	const auto rest = std::as_bytes(std::span(input + 1, size - 1));
	assets::ShaderData data;
	if (input[0] % 4 == 0) {
		core::ByteReader reader(rest);
		if (!assets::Shader::Read(reader, data)) return 0;
	} else
		data = ContainerOf({VariantOf(SOURCES[input[0] % 4 - 1].first, rest)});

	BakedPrograms programs;
	if (ReadBakedPrograms(data, programs)) {
		Require(programs.empty(), "hands over programs of a bake it refuses");
		return 0;
	}
	// What the library and the passes ask of a program that was let in.
	for (const auto &[name, program] : programs) {
		Require(!AdmitShaderModule(program.SpirV, program.Stage), "accepts what it would refuse alone");
		(void)InspectShaderCapabilities(program.SpirV);
		(void)AdmitShaderSlots(program.SpirV, program.Stage, {16, 8, 4, 8});
		if (program.Stage == ShaderStage::Fragment) (void)AdmitCookedMaterialInterface(program.SpirV);
	}
	return 0;
}
