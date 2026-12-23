#include <engine/scene/materials/MaterialGraphs.hpp>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>

// Material graph documents, as a row or a file holds them: parsed, written back as
// Studio does, and compiled to GLSL.
namespace {
	using namespace engine::scene;

	void Require(bool condition, const char *what) {
		if (condition) return;
		std::cerr << what << '\n';
		std::abort();
	}

	std::string Written(std::string_view document) {
		std::string out;
		for (const GraphStatement &statement : ParseMaterialGraph(document))
			out += (statement.Error.empty() ? FormatGraphStatement(statement) : statement.Raw) + '\n';
		return out;
	}

	constexpr std::array<std::pair<const char *, std::string_view>, 3> SEEDS{{
		{"dissolve", R"(# A dissolve
parameter float amount = 0.3
parameter vec3 edge = 1, 0.45, 0.1
texture pattern
keyword GLOW
base default #@ 0 40
node n = noise uv 12
node s = sample pattern (mul meshuv 2)
node cut = step amount n #@ 120 40; 80 20
node rim = sub 1 (smoothstep amount (add amount 0.06) s.x)
output Albedo = mix base.Albedo edge rim
output@GLOW Emissive = mul edge (mul rim 4)
discard cut
)"},
		{"functions", R"(#@ inputs 10 20
function float Band float x float at float width
node inner = smoothstep at (add at width) x
return sub 1 inner
function vec3 Twice vec3 v
return add v v
node wide = call Twice (vec3 uv 1)
output Roughness = call Band wide.x 0.3 0.06
output Normal = normalmap (call vec3 Module.Bump uv)
)"},
		{"wrong", "node a = add uv normal\nnode b = mul a 2\noutput Shine = b\nnode a = ((((1\n"},
	}};
}

extern "C" int LLVMFuzzerInitialize(int *count, char ***arguments) {
	if (*count != 3 || std::string_view((*arguments)[1]) != "--write-seeds") return 0;
	const std::filesystem::path directory((*arguments)[2]);
	std::filesystem::create_directories(directory);
	for (const auto &[name, text] : SEEDS) {
		std::ofstream file(directory / name, std::ios::binary);
		file << text;
		Require(file.good(), "a seed was not written");
	}
	std::cout << "wrote " << SEEDS.size() << " material graph seeds\n";
	std::exit(0);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *input, size_t size) {
	const std::string_view document(reinterpret_cast<const char *>(input), size);
	const CompiledGraph compiled = CompileMaterialGraph(document, "fuzz");
	Require(compiled.Error.empty() == compiled.Problems.empty(), "is wrong and does not say where");
	Require(compiled.Error.empty() || compiled.Source.empty(), "gives a source it says is wrong");

	// Studio writes a document back statement by statement, keeping a line it cannot
	// read, and it means the same.
	const std::string written = Written(document);
	Require(Written(written) == written, "writes something else the second time");
	const CompiledGraph again = CompileMaterialGraph(written, "fuzz");
	Require(again.Source == compiled.Source, "means something else once written");
	return 0;
}
