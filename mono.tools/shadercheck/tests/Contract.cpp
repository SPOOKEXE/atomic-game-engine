#include "SpirvBuilder.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <shadercheck/Contract.hpp>
#include <shadercheck/Spirv.hpp>
#include <string>
#include <vector>

TEST_SUITE_ID("tools.shadercheck.contract")

using shadercheck::Check;
using shadercheck::MetalIndices;
using shadercheck::Reflect;
using shadercheck::Stage;

namespace {

	using namespace shadercheck::testing;

	std::vector<shadercheck::Finding> Findings(const Builder &builder, Stage expected) {
		return Check(Reflect(builder.Words()), expected);
	}

	// Every finding is a sentence somebody reads in a build log, so the suites
	// match on the words that make it useful rather than on the whole string.
	bool Mentions(const std::vector<shadercheck::Finding> &findings, const std::string &text) {
		for (const shadercheck::Finding &finding : findings) {
			if (finding.Message.find(text) != std::string::npos) {
				return true;
			}
		}
		return false;
	}
}

TEST_CASE("a shader in the sets SDL documents has nothing to report", "[shadercheck]") {
	REQUIRE(Findings(GoodFragment(), Stage::Fragment).empty());

	Builder vertex;
	vertex.Instruction(OpCapability, {CapabilityShader});
	vertex.Entry(ModelVertex, "main");
	vertex.UniformBuffer(20, 1, 0, "frame");
	REQUIRE(Findings(vertex, Stage::Vertex).empty());
}

namespace {
	Builder Shader(uint32_t model, const char *entry = "main") {
		Builder builder;
		builder.Instruction(OpCapability, {CapabilityShader});
		builder.Entry(model, entry);
		return builder;
	}
}

TEST_CASE("a resource outside its stage's sets, layout or binding order is reported", "[shadercheck]") {
	// The bug this catches does not look like a binding bug. A fragment shader
	// authored against a vertex shader's sets binds nothing at all, and the
	// symptom is a black draw with no error anywhere.
	Builder wrongStage = Shader(ModelFragment);
	wrongStage.SampledTexture(10, 0, 0, "wrongSet");
	CHECK(Mentions(Findings(wrongStage, Stage::Fragment), "belongs in set 2"));

	Builder bufferInTextures = Shader(ModelFragment);
	bufferInTextures.UniformBuffer(20, 2, 0, "flipbook");
	CHECK(Mentions(Findings(bufferInTextures, Stage::Fragment), "belongs in set 3"));

	Builder undecorated = Shader(ModelVertex);
	undecorated.UndecoratedUniformBuffer(20, "frame");
	CHECK(Mentions(Findings(undecorated, Stage::Vertex), "no explicit layout"));

	// Contiguity is what makes the translated index space match the SPIR-V
	// one, so this is the rule that keeps `MetalIndices` from being a guess.
	Builder gap = Shader(ModelFragment);
	gap.SampledTexture(10, 2, 0, "first");
	gap.SampledTexture(20, 2, 2, "third");
	CHECK(Mentions(Findings(gap, Stage::Fragment), "jumps from binding 1 to 2"));

	Builder late = Shader(ModelFragment);
	late.SampledTexture(10, 2, 1, "only");
	CHECK(Mentions(Findings(late, Stage::Fragment), "jumps from binding 0 to 1"));

	Builder unordered = Shader(ModelFragment);
	unordered.StorageBuffer(10, 2, 0, "storage");
	unordered.SampledTexture(20, 2, 1, "texture");
	CHECK(Mentions(Findings(unordered, Stage::Fragment), "comes after a storage buffer"));
}

TEST_CASE("the stage and entry point must be the ones the renderer asks for", "[shadercheck]") {
	// The same module, checked as what the name on disk claims it is.
	CHECK(Mentions(Findings(GoodFragment(), Stage::Vertex), "its name says vertex"));

	Builder geometry;
	geometry.Instruction(OpCapability, {CapabilityGeometry});
	geometry.Entry(ModelGeometry, "main");
	CHECK(Mentions(Findings(geometry, Stage::Vertex), "a stage SDL's GPU API does not have"));

	// More than one entry point is reported and stops the rest.
	Builder twice = Shader(ModelFragment);
	twice.Entry(ModelFragment, "second");
	const std::vector<shadercheck::Finding> findings = Findings(twice, Stage::Fragment);
	CHECK(findings.size() == 1);
	CHECK(Mentions(findings, "has 2 entry points"));

	CHECK(Mentions(Findings(Shader(ModelFragment, "main0"), Stage::Fragment), "entry point is 'main0'"));
}

// The capability list is an allowlist, and this is why: `double` in GLSL
// compiles to SPIR-V that runs on Vulkan and cannot be expressed in MSL at all.
TEST_CASE("a capability Metal cannot express is refused by name", "[shadercheck]") {
	Builder builder;
	builder.Instruction(OpCapability, {CapabilityShader});
	builder.Instruction(OpCapability, {CapabilityFloat64});
	builder.Entry(ModelFragment, "main");

	const std::vector<shadercheck::Finding> findings = Findings(builder, Stage::Fragment);
	REQUIRE(Mentions(findings, "Float64"));
	REQUIRE(Mentions(findings, "MSL has no double"));
}

TEST_CASE("a module that will not parse reports the parse failure and nothing else", "[shadercheck]") {
	const shadercheck::Module module = Reflect(std::vector<uint32_t>{0x12345678u, 0, 0, 0, 0});
	const std::vector<shadercheck::Finding> findings = Check(module, Stage::Fragment);

	REQUIRE(findings.size() == 1);
	REQUIRE(Mentions(findings, "not SPIR-V"));
}

// The derived half. Nothing here proves a Mac accepts the result; it proves the
// assignment is a property of the SPIR-V and can therefore be read from a
// machine that has no Metal.
TEST_CASE("textures and buffers are numbered in separate spaces", "[shadercheck]") {
	Builder builder;
	builder.Instruction(OpCapability, {CapabilityShader});
	builder.Entry(ModelFragment, "main");
	builder.SampledTexture(10, 2, 0, "albedo");
	builder.SampledTexture(20, 2, 1, "shadow");
	builder.StorageBuffer(30, 2, 2, "instances");
	builder.UniformBuffer(40, 3, 0, "frame");

	const shadercheck::Module module = Reflect(builder.Words());
	REQUIRE(Check(module, Stage::Fragment).empty());

	const std::vector<uint32_t> indices = MetalIndices(module.Resources);
	REQUIRE(indices.size() == 4);
	// Sorted by set then binding, so the order is albedo, shadow, instances, frame.
	REQUIRE(indices[0] == 0); // [[texture(0)]]
	REQUIRE(indices[1] == 1); // [[texture(1)]]
	// Uniform buffers come before storage buffers whatever set they sit in,
	// which is the one place the Metal order is not the descriptor order.
	REQUIRE(indices[2] == 1); // [[buffer(1)]]
	REQUIRE(indices[3] == 0); // [[buffer(0)]]
}
