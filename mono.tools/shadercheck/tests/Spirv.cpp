#include "SpirvBuilder.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <shadercheck/Spirv.hpp>
#include <vector>

TEST_SUITE_ID("tools.shadercheck.spirv")

using shadercheck::Reflect;
using shadercheck::ReflectBytes;
using shadercheck::ResourceKind;
using shadercheck::Stage;

namespace {

	using namespace shadercheck::testing;

	std::vector<std::byte> Bytes(const std::vector<uint32_t> &words, bool reversed = false) {
		std::vector<std::byte> bytes;
		bytes.reserve(words.size() * 4);
		for (const uint32_t word : words) {
			for (int shift = 0; shift < 4; ++shift) {
				const int byte = reversed ? 3 - shift : shift;
				bytes.push_back(static_cast<std::byte>((word >> (byte * 8)) & 0xFFu));
			}
		}
		return bytes;
	}
}

TEST_CASE("input that is not a whole, well-formed module is not parsed as one", "[shadercheck]") {
	const std::vector<uint32_t> notSpirv = {0x12345678u, 0, 0, 0, 0};
	CHECK_FALSE(Reflect(notSpirv).Parsed());

	// Shorter than the header. A five-word read on a four-word file is how a
	// reader of binaries produces a plausible answer from nothing.
	CHECK_FALSE(Reflect(std::vector<uint32_t>{0x07230203u, 0, 0, 0}).Parsed());

	// An instruction claiming forty words with four left after it is
	// truncation, not a resource.
	Builder builder;
	builder.Entry(ModelFragment, "main");
	std::vector<uint32_t> words = builder.Words();
	words.push_back((40u << 16) | OpCapability);
	words.push_back(CapabilityShader);
	CHECK_FALSE(Reflect(words).Parsed());

	std::vector<std::byte> bytes = Bytes(GoodFragment().Words());
	bytes.pop_back();
	CHECK_FALSE(ReflectBytes(bytes).Parsed());
}

TEST_CASE("the entry point's name, stage and count are read out of the module", "[shadercheck]") {
	Builder vertex;
	vertex.Entry(ModelVertex, "main");
	const shadercheck::Module module = Reflect(vertex.Words());
	REQUIRE(module.Parsed());
	CHECK(module.EntryPointName == "main");
	CHECK(module.EntryStage == Stage::Vertex);
	CHECK(module.EntryPointCount == 1);

	// A stage SDL's GPU API has no slot for is a value rather than a parse
	// failure, because the module is valid SPIR-V and the finding belongs to
	// the contract.
	Builder geometry;
	geometry.Entry(ModelGeometry, "main");
	const shadercheck::Module unsupported = Reflect(geometry.Words());
	CHECK(unsupported.Parsed());
	CHECK(unsupported.EntryStage == Stage::Unsupported);

	// The second entry point is counted rather than ignored, and the first is
	// kept so a report can say which name it saw.
	Builder twice;
	twice.Entry(ModelVertex, "main");
	twice.Entry(ModelFragment, "other");
	const shadercheck::Module both = Reflect(twice.Words());
	CHECK(both.EntryPointCount == 2);
	CHECK(both.EntryPointName == "main");
}

TEST_CASE("resources are read with their kind, layout and order", "[shadercheck]") {
	Builder builder;
	builder.Entry(ModelFragment, "main");
	builder.UniformBuffer(30, 3, 0, "third");
	builder.SampledTexture(20, 2, 1, "second");
	builder.SampledTexture(10, 2, 0, "first");

	// Ordered by set and then by binding, whatever order they were declared in.
	const shadercheck::Module module = Reflect(builder.Words());
	REQUIRE(module.Resources.size() == 3);
	CHECK(module.Resources[0].Name == "first");
	CHECK(module.Resources[1].Name == "second");
	CHECK(module.Resources[2].Name == "third");

	// A combined image sampler is a sampled texture at its set and binding.
	CHECK(module.Resources[0].Kind == ResourceKind::SampledTexture);
	CHECK(module.Resources[0].Set == 2);
	CHECK(module.Resources[0].Binding == 0);
	CHECK(module.Resources[0].HasSet);
	CHECK(module.Resources[0].HasBinding);

	// A Block struct behind a Uniform variable is a uniform buffer.
	CHECK(module.Resources[2].Kind == ResourceKind::UniformBuffer);
	CHECK(module.Resources[2].Set == 3);

	// The failure this distinction exists for: GLSL without a `layout`
	// qualifier compiles, and the missing decoration is invisible in the source.
	Builder undecorated;
	undecorated.Entry(ModelVertex, "main");
	undecorated.UndecoratedUniformBuffer(20, "frame");
	const shadercheck::Module bare = Reflect(undecorated.Words());
	REQUIRE(bare.Resources.size() == 1);
	CHECK_FALSE(bare.Resources[0].HasSet);
	CHECK_FALSE(bare.Resources[0].HasBinding);
}

TEST_CASE("capabilities are kept in the order the module declares them", "[shadercheck]") {
	Builder builder;
	builder.Instruction(OpCapability, {CapabilityShader});
	builder.Instruction(OpCapability, {CapabilityFloat64});
	builder.Entry(ModelFragment, "main");

	const shadercheck::Module module = Reflect(builder.Words());
	REQUIRE(module.Capabilities.size() == 2);
	REQUIRE(module.Capabilities[0] == CapabilityShader);
	REQUIRE(module.Capabilities[1] == CapabilityFloat64);
}

TEST_CASE("bytes are read either way round", "[shadercheck]") {
	const Builder builder = GoodFragment();

	const shadercheck::Module native = ReflectBytes(Bytes(builder.Words()));
	const shadercheck::Module reversed = ReflectBytes(Bytes(builder.Words(), true));

	REQUIRE(native.Parsed());
	REQUIRE(reversed.Parsed());
	REQUIRE(reversed.EntryPointName == native.EntryPointName);
	REQUIRE(reversed.Resources.size() == native.Resources.size());
}
