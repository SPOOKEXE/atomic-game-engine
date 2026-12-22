#include "resources/ShaderAdmission.hpp"

#include "resources/MaterialSamplerAdmission.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstring>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.shaderadmission")
TEST_DEPENDS("engine.render.shadercompiler")

using namespace engine::render;

namespace {
	constexpr std::string_view TEXTURED = "#version 450\nlayout(location=0) out vec4 colour;\n"
										  "layout(set=2,binding=2) uniform sampler2D colourMap;\n"
										  "layout(set=3,binding=0) uniform Values{vec4 tint;}values;\n"
										  "void main(){colour=texture(colourMap,vec2(.5))*values.tint;}\n";

	std::vector<uint32_t> Words(std::string_view source, ShaderStage stage) {
		ShaderCompiler compiler;
		const auto compiled = compiler.Compile(source, stage, "admission");
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		return compiled.SpirV;
	}
}

TEST_CASE("a compiled module from outside is checked before a driver reads it", "[render][shader]") {
	const std::vector<uint32_t> valid = Words(TEXTURED, ShaderStage::Fragment);
	CHECK_FALSE(AdmitShaderModule(valid, ShaderStage::Fragment, "main").has_value());
	// A driver handed a name or a stage the module lacks looks it up unchecked.
	CHECK(AdmitShaderModule(valid, ShaderStage::Fragment, "other").has_value());
	CHECK(AdmitShaderModule(valid, ShaderStage::Compute, "main").has_value());
	CHECK(AdmitShaderModule({}, ShaderStage::Fragment, "main").has_value());

	// `RuntimeDescriptorArray` with its extension: legal SPIR-V, and a device
	// feature the renderer never turns on.
	std::vector<uint32_t> extended(valid.begin(), valid.begin() + 5);
	extended.insert(extended.end(), {(2u << 16) | 17u, 5302u});
	// Capabilities first, then the extension's name, then the rest.
	size_t at = 5;
	while (at < valid.size() && (valid[at] & 0xFFFFu) == 17u) {
		extended.insert(extended.end(), valid.begin() + at, valid.begin() + at + (valid[at] >> 16));
		at += valid[at] >> 16;
	}
	constexpr std::string_view EXTENSION = "SPV_EXT_descriptor_indexing";
	std::vector<uint32_t> name(EXTENSION.size() / 4 + 1, 0);
	std::memcpy(name.data(), EXTENSION.data(), EXTENSION.size());
	extended.push_back((static_cast<uint32_t>(name.size() + 1) << 16) | 10u);
	extended.insert(extended.end(), name.begin(), name.end());
	extended.insert(extended.end(), valid.begin() + at, valid.end());
	const auto refused = AdmitShaderModule(extended, ShaderStage::Fragment, "main");
	REQUIRE(refused.has_value());
	INFO(*refused);
	CHECK(refused->find("device extension") != std::string::npos);

	// Damaged at every length and at random words, a module is refused or is
	// still one that reflection can read. A fixed seed, so a failure replays.
	for (size_t length = 0; length < valid.size(); ++length)
		CHECK(AdmitShaderModule(std::span(valid).first(length), ShaderStage::Fragment, "main").has_value());
	std::minstd_rand random(20260721);
	size_t admitted = 0;
	for (size_t round = 0; round < 2000; ++round) {
		std::vector<uint32_t> damaged = valid;
		damaged[random() % damaged.size()] = round % 2 == 0 ? random() % 64 : random();
		if (AdmitShaderModule(damaged, ShaderStage::Fragment, "main")) continue;
		++admitted;
		(void)AdmitCookedMaterialInterface(damaged);
		(void)AdmitShaderBindings(damaged, {.Samplers = 16, .Uniforms = 3});
	}
	CHECK(admitted < 2000);
}

TEST_CASE("a shader reaches only the resources its pipeline binds", "[render][shader]") {
	const auto fragment = [](std::string_view declaration, std::string_view value) {
		return Words(
			"#version 450\nlayout(location=0) out vec4 colour;\n" + std::string(declaration) +
				";\nvoid main(){colour=" + std::string(value) + ";}\n",
			ShaderStage::Fragment
		);
	};
	constexpr ShaderSlots ONE{.Samplers = 1, .Uniforms = 1};
	CHECK_FALSE(AdmitShaderBindings(
					fragment("layout(set=2,binding=0) uniform sampler2D image", "texture(image,vec2(0))"), ONE
	)
					.has_value());
	// Declared and never read is no resource at all.
	CHECK_FALSE(
		AdmitShaderBindings(fragment("layout(set=9,binding=9) uniform sampler2D image", "vec4(1)"), ONE)
			.has_value()
	);
	constexpr std::array<std::array<std::string_view, 2>, 8> OUTSIDE{{
		{"layout(set=2,binding=1) uniform sampler2D image", "texture(image,vec2(0))"},
		{"layout(set=31,binding=0) uniform sampler2D image", "texture(image,vec2(0))"},
		{"layout(set=2,binding=0) uniform sampler2D image[64]", "texture(image[63],vec2(0))"},
		{"layout(set=3,binding=1) uniform Values{vec4 value;}values", "values.value"},
		{"layout(set=0,binding=0) uniform Values{vec4 value;}values", "values.value"},
		{"layout(std430,set=2,binding=1) readonly buffer Values{vec4 value[];}values", "values.value[7]"},
		{"layout(push_constant) uniform Values{vec4 value;}values", "values.value"},
		{"layout(rgba8,set=2,binding=0) uniform readonly image2D image", "imageLoad(image,ivec2(0))"},
	}};
	for (const auto &[declaration, value] : OUTSIDE) {
		INFO(declaration);
		const auto refused = AdmitShaderBindings(fragment(declaration, value), ONE);
		REQUIRE(refused.has_value());
		CHECK(refused->find("not bound") != std::string::npos);
	}

	// A compute stage writes in its second set and nowhere else.
	const auto kernel = [](int set, int binding) {
		return Words(
			"#version 450\nlayout(local_size_x=8,local_size_y=8) in;\nlayout(rgba16f,set=" +
				std::to_string(set) + ",binding=" + std::to_string(binding) +
				") uniform writeonly image2D target;\n"
				"void main(){imageStore(target,ivec2(gl_GlobalInvocationID.xy),vec4(1));}\n",
			ShaderStage::Compute
		);
	};
	constexpr ShaderSlots WRITES{.WriteTextures = 1};
	CHECK_FALSE(AdmitShaderBindings(kernel(1, 0), WRITES).has_value());
	CHECK(AdmitShaderBindings(kernel(1, 1), WRITES).has_value());
	CHECK(AdmitShaderBindings(kernel(0, 0), WRITES).has_value());
}
