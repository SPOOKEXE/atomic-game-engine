// The woods and the low plants of a planet from afar: the shader finds them where the trees stand that others
// place, and hides as much of the ground as it is told, none where it is told none.

#include "../RenderFixture.hpp"
#include "terrain/PlanetClimates.hpp"
#include "terrain/TerrainDevice.hpp"
#include "terrain/TerrainWoods.hpp"

#include <engine/msl/Translate.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/planets/FarWoods.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.farforest")
TEST_DEPENDS("engine.render.planetlayers")

namespace {
	using namespace engine;
	using namespace engine::render;

	constexpr uint32_t PLACES = 4096;

	struct ProbeRow {
		// `WoodedAt`, `GroupedAt` and `ThicketAt`, and how much crowns cover there.
		glm::vec4 Pattern{};
		// What low plants hide of the ground, and their colour.
		glm::vec4 Low{};
		// `GroveAt`, and the mean of what `WoodTreeAt` gives for many trees there.
		glm::vec4 Grove{};
		// `woodStrand` and `woodSand`. A distance, by that of the last tree, and how many of the crowns stand
		// there.
		glm::vec4 Land{};
	};
	struct ProbeInputs {
		// The height of the ground over the anchor, the metres between places and of a pixel, and the part
		// that is wood.
		glm::vec4 Setup{};
		// The axes of the ground, and the share under crowns.
		glm::vec4 Right{}, On{};
	};

	std::string ShaderText(const std::string &name) {
		std::ifstream file(testing::SourceRoot() / "mono.engine/resources/shaders" / name, std::ios::binary);
		REQUIRE(file.good());
		std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
		constexpr std::string_view INCLUDE = "#include \"";
		for (size_t at = text.find(INCLUDE); at != std::string::npos; at = text.find(INCLUDE, at)) {
			const size_t from = at + INCLUDE.size(), to = text.find('"', from);
			text.replace(at, to + 1 - at, ShaderText(text.substr(from, to - from)));
		}
		return text;
	}
	std::string ProbeSource() {
		return R"(#version 450
layout(local_size_x = 64) in;
#define TERRAIN_UNIFORM_SET 2
#define TERRAIN_SAMPLER_SET 0
#define TERRAIN_RULES 0
#define TERRAIN_CLIMATES 0
#define TERRAIN_WOODS 1
#define TERRAIN_WOODS_TABLE 1
)" + ShaderText("terrain-weights.glsl") +
			   R"(
layout(set = 2, binding = 2) uniform Inputs { vec4 Setup; vec4 Right; vec4 On; } inputs;
vec3 probeUp = vec3(0.0);
vec3 CoverTo(vec3 v) { return vec3(dot(v, inputs.Right.xyz), dot(v, probeUp), dot(v, inputs.On.xyz)); }
vec3 CoverBack(vec3 v) { return inputs.Right.xyz * v.x + probeUp * v.y + inputs.On.xyz * v.z; }
struct ProbeScatter { float Bleed; float Spark; };
struct TerrainSurface { vec3 Colour; float Roughness; vec3 Normal; float Openness; float Dullness; ProbeScatter Scatter; };
)" + ShaderText("terrain-woods.glsl") +
			   R"(
struct Probe { vec4 Pattern; vec4 Low; vec4 Grove; vec4 Land; };
layout(std430, set = 1, binding = 0) writeonly buffer Results { Probe Values[]; } results;
void main() {
	uint index = gl_GlobalInvocationID.x;
	vec2 aside = (vec2(float(index % 64u), float(index / 64u)) - 31.5) * inputs.Setup.y;
	probeUp = normalize(cross(inputs.On.xyz, inputs.Right.xyz));
	vec3 at = inputs.Right.xyz * aside.x + inputs.On.xyz * aside.y;
	at += TerrainUp(at) * (inputs.Setup.x - TerrainHeight(at));
	vec3 foot = TerrainPlaceOf(at) - TerrainUp(at) * TerrainHeight(at), wide = WoodWide(at);
	WoodStand wood = WoodAt(at, 1.0, 0.0, vec3(0.0), 0.0);
	LowSeen low = LowSeenOn(
		at, aside + 20000.0, CoverTo(normalize(at)), vec3(0.0, 1.0, 0.0), normalize(vec3(0.5, 0.7, 0.2)), 0.0, 1.0, inputs.Setup.z
	);
	results.Values[index].Pattern =
		vec4(WoodedAt(inputs.Setup.w, foot, wide, 0.0), WoodGrouped(inputs.Right.w, foot, 0.0).x, WoodThicket(foot, 0.0), wood.Cover);
	results.Values[index].Low = vec4(low.Hides, low.Colour);
	float grove = WoodGroveAt(foot);
	vec3 trees = vec3(0.0);
	for (int tree = 0; tree < 1600; ++tree)
		trees += WoodTreeAt(grove, (float(tree % 40) + 0.5) / 40.0, (float(tree / 40) + 0.5) / 40.0).rgb / 1600.0;
	results.Values[index].Grove = vec4(grove, trees);
	WoodStand whole = wood;
	whole.Cover = 1.0;
	whole.Height = 5.0 + 60.0 * fract(float(index) * 0.618);
	whole.Width = 0.5 * whole.Height;
	float away = 1.5 * float(index % 64u) / 63.0;
	results.Values[index].Land = vec4(
		woodStrand, woodSand, away, WoodCrowned(whole, away * terrainWoods.Eye.y, float(index / 64u) / 63.0)
	);
}
)";
	}

	SDL_GPUComputePipeline *ProbePipeline(SDL_GPUDevice *device) {
		const auto formats = SDL_GetGPUShaderFormats(device);
		if (!(formats & (SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL)))
			SKIP("the probe needs SPIR-V or translated MSL");
		ShaderCompiler compiler;
		const auto compiled = compiler.Compile(ProbeSource(), ShaderStage::Compute, "far-forest-probe.comp");
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		SDL_GPUComputePipelineCreateInfo info{};
		std::string metal;
		if (formats & SDL_GPU_SHADERFORMAT_SPIRV) {
			info.code = reinterpret_cast<const Uint8 *>(compiled.SpirV.data());
			info.code_size = compiled.SpirV.size() * sizeof(uint32_t);
			info.entrypoint = "main";
			info.format = SDL_GPU_SHADERFORMAT_SPIRV;
		} else {
			auto translated = msl::Translate(compiled.SpirV);
			INFO(translated.Error);
			REQUIRE_FALSE(translated.Failed);
			metal = std::move(translated.Source);
			info.code = reinterpret_cast<const Uint8 *>(metal.data());
			info.code_size = metal.size();
			info.entrypoint = msl::ENTRY_POINT;
			info.format = SDL_GPU_SHADERFORMAT_MSL;
		}
		info.num_samplers = 2;
		info.num_readwrite_storage_buffers = 1;
		info.num_uniform_buffers = 3;
		info.threadcount_x = 64;
		info.threadcount_y = info.threadcount_z = 1;
		return SDL_CreateGPUComputePipeline(device, &info);
	}

	std::vector<ProbeRow> Probe(
		SDL_GPUDevice *device,
		SDL_GPUComputePipeline *pipeline,
		const std::array<SDL_GPUTextureSamplerBinding, 2> &pictures,
		const TerrainRulesUniforms &rules,
		const TerrainWoodsUniforms &woods,
		const ProbeInputs &inputs
	) {
		constexpr uint32_t BYTES = PLACES * sizeof(ProbeRow);
		SDL_GPUBufferCreateInfo bufferInfo{};
		bufferInfo.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
		bufferInfo.size = BYTES;
		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		transferInfo.size = BYTES;
		SDL_GPUBuffer *const rows = gpu::CreateBuffer(device, &bufferInfo);
		SDL_GPUTransferBuffer *const download = gpu::CreateTransferBuffer(device, &transferInfo);
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE((rows != nullptr && download != nullptr && command != nullptr));
		const SDL_GPUStorageBufferReadWriteBinding written{rows, false, 0, 0, 0};
		SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(command, nullptr, 0, &written, 1);
		REQUIRE(pass != nullptr);
		SDL_BindGPUComputePipeline(pass, pipeline);
		SDL_BindGPUComputeSamplers(pass, 0, pictures.data(), uint32_t(pictures.size()));
		SDL_PushGPUComputeUniformData(command, 0, &rules, sizeof(rules));
		SDL_PushGPUComputeUniformData(command, 1, &woods, sizeof(woods));
		SDL_PushGPUComputeUniformData(command, 2, &inputs, sizeof(inputs));
		SDL_DispatchGPUCompute(pass, PLACES / 64, 1, 1);
		SDL_EndGPUComputePass(pass);
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		REQUIRE(copy != nullptr);
		const SDL_GPUBufferRegion source{rows, 0, BYTES};
		const SDL_GPUTransferBufferLocation destination{download, 0};
		SDL_DownloadFromGPUBuffer(copy, &source, &destination);
		SDL_EndGPUCopyPass(copy);
		SDL_GPUFence *const fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		REQUIRE(fence != nullptr);
		REQUIRE(SDL_WaitForGPUFences(device, true, &fence, 1));
		SDL_ReleaseGPUFence(device, fence);
		std::vector<ProbeRow> found(PLACES);
		const void *const mapped = SDL_MapGPUTransferBuffer(device, download, false);
		REQUIRE(mapped != nullptr);
		std::memcpy(found.data(), mapped, BYTES);
		SDL_UnmapGPUTransferBuffer(device, download);
		gpu::ReleaseTransferBuffer(device, download);
		gpu::ReleaseBuffer(device, rows);
		return found;
	}

	// What one climate and all others have.
	struct Told {
		float Grass = 0.0f, Shrubs = 0.0f, Leaves = 1.0f, Bushes = 0.0f, Part = 0.0f, Crowns = 0.0f;
		float Desert = 0.0f, Beach = 0.0f;
	};
	constexpr std::array<std::array<uint8_t, 4>, scene::FarWoods::KINDS> KIND_COLOURS{
		{{255, 0, 0, 0}, {0, 255, 0, 0}, {0, 0, 255, 0}, {255, 255, 0, 0}, {0, 255, 255, 0}, {51, 0, 102, 0}}
	};
	// Tables for bodies that each have their own.
	scene::FarWoods Table(std::span<const Told> planets, uint64_t signature) {
		using scene::FarWoods;
		const auto part = [](float share) { return uint8_t(std::lround(share * 255.0f)); };
		std::vector<std::array<uint8_t, 4>> pages;
		for (const Told &told : planets) {
			const std::array<std::array<uint8_t, 4>, FarWoods::PAGES> texels{{
				{part(told.Crowns), 0, part(told.Part), part(12.0f / FarWoods::TALLEST)},
				{90, 110, 60, part(6.0f / FarWoods::WIDEST)},
				KIND_COLOURS[0],
				KIND_COLOURS[1],
				KIND_COLOURS[2],
				KIND_COLOURS[3],
				KIND_COLOURS[4],
				KIND_COLOURS[5],
				{part(told.Shrubs),
				 part(0.8f / FarWoods::SHRUB_TALLEST),
				 part(1.4f / FarWoods::SHRUB_WIDEST),
				 part(told.Leaves)},
				{90, 110, 60, part(told.Grass)},
				{90, 110, 60, 128},
				{90, 110, 60, 30},
				{part(told.Desert), part(told.Beach), part(told.Bushes), 0},
				{128, 128, 128, 255},
				{90, 110, 60, part(told.Grass)},
			}};
			for (const std::array<uint8_t, 4> &texel : texels)
				pages.insert(pages.end(), FarWoods::PAGE, texel);
		}
		FarWoods woods;
		woods.From = 400.0f;
		// All of them are drawn by the ground.
		woods.GrassTo = woods.ShrubsTo = 1.0f;
		woods.Shift = scene::WoodShiftOf(7);
		woods.Planets = uint32_t(planets.size());
		woods.Pages = std::make_shared<const std::vector<std::array<uint8_t, 4>>>(std::move(pages));
		woods.Signature = signature;
		return woods;
	}

	struct Workers {
		Workers() {
			parallel::Jobs::Start(4);
		}
		~Workers() {
			parallel::Jobs::Stop();
		}
	};
}

TEST_CASE(
	"the ground hides what the woods and low plants of its planet do", "[render][gpu][terrain][planet]"
) {
	const Workers workers;
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	auto *const device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	SDL_GPUComputePipeline *const pipeline = ProbePipeline(device);
	INFO(SDL_GetError());
	REQUIRE(pipeline != nullptr);
	SDL_GPUSamplerCreateInfo smooth{};
	smooth.min_filter = smooth.mag_filter = SDL_GPU_FILTER_LINEAR;
	smooth.address_mode_u = smooth.address_mode_v = smooth.address_mode_w =
		SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
	SDL_GPUSampler *const sampler = SDL_CreateGPUSampler(device, &smooth);
	REQUIRE(sampler != nullptr);

	scene::PlanetSet planets;
	planets.Count = 2;
	planets.Bodies[0].Planet = {.Seed = 3};
	planets.Bodies[1].Planet = {.Seed = 8, .Radius = 600'000.0f};
	planets.Bodies[1].Middle = {4'000'000.0, 0.0, 0.0};
	const std::array lands{
		scene::PlanetGround::Make(planets.Bodies[0].Planet, nullptr),
		scene::PlanetGround::Make(planets.Bodies[1].Planet, nullptr)
	};
	const auto round = scene::RoundGround::Make(planets, lands);
	PlanetClimates climates;
	PlanetClimates::Bound bound;
	for (uint64_t frame = 1; bound.Side == 0 || bound.Arriving; ++frame) {
		REQUIRE(frame < 20'000);
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command != nullptr);
		bound = climates.Get(device, command, round, frame);
		REQUIRE(SDL_SubmitGPUCommandBuffer(command));
		SDL_Delay(1);
	}

	TerrainWoodPages pages;
	uint64_t signature = 1;
	std::mt19937 random(31);
	std::normal_distribution<double> spread;
	const auto way = [&] {
		return glm::normalize(glm::dvec3(spread(random), spread(random), spread(random)));
	};
	// Square pieces of ground on one of the bodies, from straight above, some 200 m high.
	const auto seen = [&](size_t body,
						  std::span<const Told> told,
						  float pixel,
						  int spots,
						  const auto &each,
						  double over = 20.0) {
		const scene::FarWoods woods = Table(told, ++signature);
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command != nullptr);
		SDL_GPUTexture *const table = pages.Get(device, command, woods, signature);
		REQUIRE(SDL_SubmitGPUCommandBuffer(command));
		REQUIRE(table != nullptr);
		const scene::PlanetSet::Body &of = planets.Bodies[body];
		const glm::dvec3 middle(of.Middle[0], of.Middle[1], of.Middle[2]);
		for (int spot = 0; spot < spots; ++spot) {
			const glm::dvec3 up = way(), side = glm::normalize(glm::cross(up, way())),
							 on = glm::cross(side, up);
			const double radius = double(of.Planet.Radius);
			const glm::dvec3 eye = middle + up * (radius + over + 200.0);
			const TerrainRulesUniforms rules =
				TerrainRulesFor({}, {eye.x, eye.y, eye.z}, round.get(), bound.Side);
			const TerrainWoodsUniforms uniforms =
				TerrainWoodsFor(&woods, {}, round.get(), {eye.x, eye.y, eye.z}, 600.0f, {0.4f, 0.8f, 0.3f});
			constexpr double APART = 2.7;
			const std::vector<ProbeRow> rows = Probe(
				device,
				pipeline,
				{{{bound.Cubes, sampler}, {table, sampler}}},
				rules,
				uniforms,
				{{float(over), float(APART), pixel, told[body % told.size()].Part},
				 glm::vec4(glm::vec3(side), told[body % told.size()].Crowns),
				 glm::vec4(glm::vec3(on), 0.0f)}
			);
			for (uint32_t index = 0; index < PLACES; ++index) {
				const glm::dvec2 aside = (glm::dvec2(index % 64, index / 64) - 31.5) * APART;
				const glm::dvec3 foot = glm::normalize(eye - middle + side * aside.x + on * aside.y) * radius;
				each(woods, rows[index], scene::PlanetPlace{foot.x, foot.y, foot.z});
			}
		}
	};

	// Trees near by stand by the same patterns.
	for (const float part : {0.1f, 0.35f, 0.8f}) {
		const std::array told{Told{.Part = part, .Crowns = 0.3f}};
		double most = 0.0, mean = 0.0, kinds = 0.0;
		size_t places = 0, strange = 0;
		seen(0, told, 0.1f, 6, [&](const scene::FarWoods &woods, const ProbeRow &row, const auto &foot) {
			const std::array gaps{
				std::abs(double(row.Pattern.x) - double(scene::WoodedAt(part, foot, woods.Shift))),
				std::abs(double(row.Pattern.y) - double(scene::GroupedAt(0.3f, foot, woods.Shift))),
				std::abs(double(row.Pattern.z) - double(scene::ThicketAt(foot, woods.Shift)))
			};
			// Right at the edge of a grove it may be either.
			if (std::abs(double(row.Grove.x) - double(scene::GroveAt(foot, woods.Shift))) > 1e-4) ++strange;
			for (const double gap : gaps) {
				most = std::max(most, gap);
				mean += gap / double(gaps.size());
			}
			// Each kind of tree has the part of a grove that it has near by.
			for (glm::length_t channel = 0; channel < 3; ++channel) {
				float trees = 0.0f;
				for (size_t kind = 0; kind < KIND_COLOURS.size(); ++kind)
					trees += float(KIND_COLOURS[kind][size_t(channel)]) / 255.0f *
							 scene::GroveShare(
								 row.Grove.x,
								 float(kind) / float(KIND_COLOURS.size()),
								 float(kind + 1) / float(KIND_COLOURS.size())
							 );
				kinds = std::max(kinds, std::abs(double(row.Grove[channel + 1]) - double(trees)));
			}
			++places;
		});
		INFO("part " << part << ": off by " << mean / double(places) << ", at most " << most);
		CHECK(mean / double(places) < 0.005);
		INFO(strange << " of " << places << " places are in another grove");
		CHECK(double(strange) < 0.001 * double(places));
		INFO("the trees of a grove are off by " << kinds);
		CHECK(kinds < 0.04);
		CHECK(most < 0.25);
	}

	// No crown stands where trees do, however few of those have come yet, and from there on as many as
	// wanted.
	size_t early = 0, late = 0;
	seen(0, std::array{Told{}}, 0.1f, 1, [&](const auto &, const ProbeRow &row, const auto &) {
		if (row.Land.z <= 0.55f && row.Land.w != 0.0f) ++early;
		if (row.Land.z >= 1.0f && row.Land.z < 1.1f && row.Land.w < 0.99f) ++late;
	});
	CHECK(early == 0);
	CHECK(late == 0);

	// Bare stretches of a hot beach and of a desert are where nothing is planted either.
	const std::array shores{Told{.Desert = 0.8f, .Beach = 1.0f}};
	for (const double over : {1.0, 20.0}) {
		double strand = 0.0, sand = 0.0;
		const auto shore = [&](const scene::FarWoods &woods,
							   const ProbeRow &row,
							   const scene::PlanetPlace &foot) {
			const auto thicket = [&](double by) {
				return double(scene::ThicketAt({foot[0] * by, foot[1] * by, foot[2] * by}, woods.Shift));
			};
			strand += std::abs(double(row.Land.x) - (over < 1.5 ? thicket(0.25) : 1.0)) / double(4 * PLACES);
			sand += std::abs(double(row.Land.y) - 0.8 * (1.0 - thicket(0.125))) / double(4 * PLACES);
		};
		seen(0, shores, 0.1f, 4, shore, over);
		INFO(over << " m over the sea: beaches off by " << strand << ", sand by " << sand);
		CHECK(strand < 0.005);
		CHECK(sand < 0.005);
	}

	// As much of the ground is hidden as is told, with tufts and shrubs wider and narrower than a pixel.
	for (const float pixel : {0.05f, 0.21f, 0.9f, 6.0f}) {
		for (const float grass : {0.0f, 0.03f, 0.1f, 0.3f, 0.6f, 0.9f}) {
			double hidden = 0.0, most = 0.0;
			const std::array told{Told{.Grass = grass}};
			seen(0, told, pixel, 8, [&](const scene::FarWoods &, const ProbeRow &row, const auto &) {
				hidden += double(row.Low.x) / double(8 * PLACES);
				most = std::max(most, double(row.Low.x));
			});
			// Blades stand up, and are seen a little from their side.
			const double blades = 1.0 - std::pow(1.0 - double(grass), 1.25);
			INFO("ground cover, a pixel of " << pixel << " m: hides " << hidden << ", told " << blades);
			CHECK(std::abs(hidden - blades) < 0.05);
			if (grass == 0.0f) CHECK(most == 0.0);
		}
		for (const Told &one :
			 {Told{},
			  Told{.Shrubs = 0.05f},
			  Told{.Shrubs = 0.15f},
			  Told{.Shrubs = 0.15f, .Leaves = 0.4f},
			  Told{.Shrubs = 0.15f, .Leaves = 0.7f, .Bushes = 1.0f}}) {
			double hidden = 0.0, most = 0.0;
			seen(0, {&one, 1}, pixel, 40, [&](const scene::FarWoods &, const ProbeRow &row, const auto &) {
				hidden += double(row.Low.x) / double(40 * PLACES);
				most = std::max(most, double(row.Low.x));
			});
			// They stand up, and are seen a little from their side.
			const double leaves = 1.15 * double(one.Shrubs) * double(one.Leaves);
			INFO("shrubs, a pixel of " << pixel << " m: hides " << hidden << ", told " << leaves);
			CHECK(std::abs(hidden - leaves) < 0.025);
			if (one.Shrubs == 0.0f) CHECK(most == 0.0);
		}
	}

	// Each planet has its own, and one that nobody told of has none.
	const std::array two{Told{.Grass = 0.8f, .Part = 0.9f, .Crowns = 0.5f}, Told{}};
	const std::array three{two[0], two[0], two[0]};
	std::array<double, 3> hidden{}, wooded{};
	for (const size_t run : {0, 1, 2})
		seen(
			run == 1 ? 1 : 0,
			run == 2 ? std::span<const Told>(three) : two,
			0.3f,
			2,
			[&](const auto &, const ProbeRow &row, const auto &) {
				hidden[run] += double(row.Low.x) / double(2 * PLACES);
				wooded[run] += double(row.Pattern.w) / double(2 * PLACES);
			}
		);
	CHECK(hidden[0] > 0.7);
	CHECK(wooded[0] > 0.2);
	for (const size_t bare : {1, 2}) {
		CHECK(hidden[bare] == 0.0);
		CHECK(wooded[bare] == 0.0);
	}

	pages.Release(device);
	climates.Release(device);
	SDL_ReleaseGPUSampler(device, sampler);
	SDL_ReleaseGPUComputePipeline(device, pipeline);
}
