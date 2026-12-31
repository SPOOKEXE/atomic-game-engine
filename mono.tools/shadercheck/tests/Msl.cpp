#include "SpirvBuilder.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <shadercheck/Msl.hpp>
#include <shadercheck/Spirv.hpp>
#include <string>
#include <vector>

TEST_SUITE_ID("tools.shadercheck.msl")

// The MSL here is written out rather than translated, for the reason
// `SpirvBuilder.hpp` gives about SPIR-V: every case worth checking is a
// translation that has gone wrong, and a suite that had to produce one would
// need SPIRV-Cross on its link line and a way to make it misbehave. Text in and
// findings out is the whole of what `CheckMsl` is.
//
// `GoodFragment()` is one sampled texture at set 2 binding 0 and one uniform
// buffer at set 3 binding 0, so its translation binds `[[texture(0)]]`,
// `[[sampler(0)]]` and `[[buffer(0)]]`.

using shadercheck::CheckMsl;
using shadercheck::Reflect;

namespace {

	using namespace shadercheck::testing;

	std::vector<shadercheck::Finding> Findings(const Builder &builder, const std::string &msl) {
		return CheckMsl(Reflect(builder.Words()), msl);
	}

	bool Mentions(const std::vector<shadercheck::Finding> &findings, const std::string &text) {
		for (const shadercheck::Finding &finding : findings) {
			if (finding.Message.find(text) != std::string::npos) {
				return true;
			}
		}
		return false;
	}

	const std::string PREAMBLE = "#include <metal_stdlib>\n"
								 "#include <simd/simd.h>\n"
								 "\n"
								 "using namespace metal;\n"
								 "\n"
								 "struct main0_out { float4 outColour [[color(0)]]; };\n"
								 "struct main0_in { float2 inTexCoord [[user(locn0)]]; };\n"
								 "\n";

	// What `shadercross` emits for `GoodFragment()`, to the letter that matters.
	std::string GoodFragmentMsl() {
		return PREAMBLE + "fragment main0_out main0(main0_in in [[stage_in]], constant Flipbook& flipbook "
						  "[[buffer(0)]], texture2d<float> interfaceTexture [[texture(0)]], sampler "
						  "interfaceTextureSmplr [[sampler(0)]])\n"
						  "{\n"
						  "    main0_out out = {};\n"
						  "    return out;\n"
						  "}\n";
	}
}

namespace {
	std::string Replaced(std::string text, const std::string &from, const std::string &to) {
		text.replace(text.find(from), from.size(), to);
		return text;
	}
}

// A resource declared and never sampled is dropped by the translator, and that
// is correct rather than a gap: `unlit.frag` declares four textures and reads
// one, and Metal binds by index whatever the shader names. A `fragment` or a
// `[[texture(9)]]` in a comment is neither an entry point nor a binding.
TEST_CASE("an agreeing translation, a dropped resource and comments report nothing", "[shadercheck]") {
	CHECK(Findings(GoodFragment(), GoodFragmentMsl()).empty());

	const std::string dropped = PREAMBLE +
								"fragment main0_out main0(constant Flipbook& flipbook [[buffer(0)]])\n"
								"{\n"
								"}\n";
	CHECK(Findings(GoodFragment(), dropped).empty());

	std::string commented = GoodFragmentMsl();
	commented += "// fragment main0_out main0(texture2d<float> ghost [[texture(9)]])\n";
	commented += "/* fragment void main0() { */\n";
	CHECK(Findings(GoodFragment(), commented).empty());

	// What `layout(early_fragment_tests) in` becomes.
	CHECK(
		Findings(
			GoodFragment(),
			Replaced(GoodFragmentMsl(), "fragment main0_out", "[[ early_fragment_tests ]] fragment main0_out")
		)
			.empty()
	);
}

TEST_CASE("a translation that is not a whole Metal shader is reported", "[shadercheck]") {
	CHECK(Mentions(Findings(GoodFragment(), ""), "wrote a file and no shader"));
	CHECK(Mentions(
		Findings(GoodFragment(), Replaced(GoodFragmentMsl(), "using namespace metal;", "")),
		"Metal will not compile it"
	));

	// The failure a truncated write produces, and the only thing "syntactically
	// valid" can mean without a Metal compiler to ask.
	std::string truncated = GoodFragmentMsl();
	truncated.resize(truncated.size() - 3);
	const std::vector<shadercheck::Finding> findings = Findings(GoodFragment(), truncated);
	CHECK(Mentions(findings, "does not parse"));
	CHECK(Mentions(findings, "never closed"));
}

TEST_CASE("a translation has one main0 entry point qualified for its stage", "[shadercheck]") {
	// MSL reserves `main`, so a translation that kept it is one SDL cannot be
	// asked for the entry point of.
	CHECK(
		Mentions(Findings(GoodFragment(), Replaced(GoodFragmentMsl(), "main0(", "main(")), "asks for 'main0'")
	);
	CHECK(Mentions(
		Findings(GoodFragment(), Replaced(GoodFragmentMsl(), "fragment main0_out", "vertex   main0_out")),
		"not qualified `fragment`"
	));
	CHECK(Mentions(
		Findings(GoodFragment(), GoodFragmentMsl() + "\nvertex void main0()\n{\n}\n"),
		"declares 2 entry points"
	));
}

TEST_CASE("every binding sits at the Metal index the module gives it", "[shadercheck]") {
	// The one that would otherwise be silent. Every texture is bound and none of
	// them to the resource the engine thinks it bound, which on a Mac is a
	// surface sampling its neighbour's map.
	Builder builder;
	builder.Instruction(OpCapability, {CapabilityShader});
	builder.Entry(ModelFragment, "main");
	builder.SampledTexture(10, 2, 0, "colourMap");
	builder.SampledTexture(11, 2, 1, "surfaceMap");
	const std::string swapped = PREAMBLE +
								"fragment main0_out main0(texture2d<float> colourMap [[texture(1)]], "
								"texture2d<float> surfaceMap [[texture(0)]])\n"
								"{\n"
								"}\n";
	const std::vector<shadercheck::Finding> findings = CheckMsl(Reflect(builder.Words()), swapped);
	CHECK(Mentions(findings, "'colourMap' is at [[texture(1)]] and belongs at [[texture(0)]]"));
	CHECK(Mentions(findings, "'surfaceMap' is at [[texture(0)]] and belongs at [[texture(1)]]"));

	// A sampler carries the index of the texture it belongs to.
	CHECK(Mentions(
		Findings(GoodFragment(), Replaced(GoodFragmentMsl(), "[[sampler(0)]]", "[[sampler(2)]]")),
		"'interfaceTextureSmplr' is at [[sampler(2)]]"
	));

	// A translation that renamed a resource is indistinguishable from one that
	// dropped it, unless the question is asked from the emitted side.
	CHECK(Mentions(
		Findings(GoodFragment(), Replaced(GoodFragmentMsl(), "interfaceTexture ", "somethingElse ")),
		"is not a resource the SPIR-V declares"
	));
}
