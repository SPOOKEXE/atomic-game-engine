// What covers a planet: the climate that shaders read against the one its ground has, layers that
// go over into each other without a line, and planes for pictures that lie level everywhere.

#include "../RenderFixture.hpp"
#include "terrain/PlanetClimates.hpp"
#include "terrain/RoundCover.hpp"
#include "terrain/TerrainDevice.hpp"
#include "terrain/TerrainTiles.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/msl/Translate.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <memory>
#include <random>
#include <span>
#include <vector>

namespace {
	namespace shader {
		using namespace glm;
#include "../../../resources/shaders/terrain-tiles.glsl"
	}
}

TEST_SUITE_ID("engine.render.planetlayers")
TEST_DEPENDS("engine.scene.planetpicture")

namespace {
	using namespace engine;
	using namespace engine::render;

	glm::dvec3 Vector(const scene::PlanetPlace &at) {
		return {at[0], at[1], at[2]};
	}
	scene::PlanetPlace Way(std::mt19937 &random) {
		std::normal_distribution<double> spread;
		const glm::dvec3 way = glm::normalize(glm::dvec3(spread(random), spread(random), spread(random)));
		return {way.x, way.y, way.z};
	}
}

TEST_CASE(
	"pictures of round ground lie on level planes that stay with the body", "[render][terrain][planet]"
) {
	std::mt19937 random(5);
	double tilt = 1.0, apart = 0.0, step = 0.0;
	size_t strange = 0, unknown = 0, faded = 0;
	constexpr int PLACES = 40'000;
	for (int place = 0; place < PLACES; ++place) {
		scene::PlanetPlace way = Way(random);
		// A third of them where three faces of the cube meet, which is the worst place.
		if (place % 3 == 0)
			for (double &part : way)
				part = std::copysign(0.57735 + 0.02 * part, part);
		way = [&] {
			const glm::dvec3 unit = glm::normalize(Vector(way));
			return scene::PlanetPlace{unit.x, unit.y, unit.z};
		}();
		const glm::dvec3 out = Vector(way);
		const shader::TerrainTiles tiles = shader::TilesAt(glm::vec3(out));
		const TerrainTile own = TerrainTileOf(way);
		tilt = std::min(tilt, glm::dot(Vector(own.Axes[1]), out));
		// Floats may take the next tile right on a border, where both show alike.
		if (tiles.First.Index != own.Index) {
			strange += tiles.Share < 0.49f || tiles.Second.Index != own.Index ? 1 : 0;
			continue;
		}
		for (const auto &[seen, axis] :
			 {std::pair{tiles.First.Right, 0}, {tiles.First.Up, 1}, {tiles.First.On, 2}})
			apart = std::max(apart, glm::length(glm::dvec3(seen) - Vector(own.Axes[size_t(axis)])));
		// Whatever shows within two kilometres of the eye on such a body has its offsets in doubles.
		// Further off a pixel is many times as wide as what floats are off by.
		const std::array near = TerrainTilesRound(way);
		const auto held = [&](int index) {
			return std::ranges::any_of(near, [&](const TerrainTile &tile) { return tile.Index == index; });
		};
		const glm::dvec3 aside = glm::normalize(glm::cross(out, Vector(Way(random))));
		for (const double off : {0.0, 0.002}) {
			const shader::TerrainTiles there = shader::TilesAt(glm::vec3(glm::normalize(out + aside * off)));
			unknown += !held(there.First.Index) || (there.Share > 0.0f && !held(there.Second.Index)) ? 1 : 0;
		}
		faded += tiles.Share > 0.0f ? 1 : 0;
		// Ten metres further on a body of a thousand kilometres.
		const shader::TerrainTiles beside = shader::TilesAt(glm::vec3(glm::normalize(out + aside * 1.0e-5)));
		const auto shareOf = [](const shader::TerrainTiles &in, int index) {
			return in.First.Index == index	  ? 1.0 - double(in.Share)
				   : in.Second.Index == index ? double(in.Share)
											  : 0.0;
		};
		step = std::max(step, std::abs(shareOf(tiles, own.Index) - shareOf(beside, own.Index)));
	}
	INFO("tilt " << glm::degrees(std::acos(tilt)) << ", axes " << apart << ", a step of " << step);
	CHECK(glm::degrees(std::acos(tilt)) < 4.5);
	CHECK(apart < 1.0e-6);
	CHECK(strange == 0);
	CHECK(unknown == 0);
	CHECK(faded > PLACES / 10);
	CHECK(step < 0.05);

	// The offsets of the maps are those of the body, wherever the world lies and the eye is.
	scene::PlanetSet planets;
	planets.Count = 1;
	planets.Bodies[0].Planet = {.Radius = 1'000'000.0f};
	const auto land = scene::PlanetGround::Make(planets.Bodies[0].Planet, nullptr);
	scene::TerrainLayer layer;
	layer.TileSize = 3.0f;
	const glm::dvec3 up = glm::normalize(glm::dvec3(0.3, -0.5, 0.7)), at = up * 1'000'100.0;
	const auto seen = [&](const glm::dvec3 &middle, const glm::dvec3 &eye) {
		planets.Bodies[0].Middle = {middle.x, middle.y, middle.z};
		const auto round = scene::RoundGround::Make(planets, {&land, 1});
		const TerrainColoursUniforms colours =
			TerrainColoursFor({&layer, 1}, {}, {eye.x, eye.y, eye.z}, round.get());
		const shader::TerrainTile tile = shader::TileOf(glm::vec3(up));
		int row = 0;
		while (row < 3 && colours.Tiles[row] != tile.Index)
			++row;
		REQUIRE(colours.Tiles[row] == tile.Index);
		// Into the axes of a tile and back is the same way.
		CHECK(
			glm::distance(shader::TileFrom(tile, shader::TileTo(tile, glm::vec3(up))), glm::vec3(up)) <
			1.0e-6f
		);
		const glm::vec3 from = glm::vec3(at + middle - eye);
		return glm::vec3(colours.TilePlaces[size_t(row) * scene::MAXIMUM_TERRAIN_LAYERS]) +
			   shader::TileTo(tile, from) / layer.TileSize;
	};
	const glm::vec3 first = seen({0, 0, 0}, at + glm::dvec3(1, 2, 3));
	for (const auto &[middle, eye] :
		 {std::pair{glm::dvec3(0, -1.0e6, 0), glm::dvec3(40, -9, 13)},
		  {glm::dvec3(7.0e6, 3.0e5, -2.0e6), glm::dvec3(-900, 350, 128)}}) {
		const glm::vec3 gap = seen(middle, at + middle + eye) - first;
		for (int axis = 0; axis < 3; ++axis)
			CHECK(std::abs(gap[axis] - 65.0f * std::round(gap[axis] / 65.0f)) < 1.0e-3f);
	}
}

namespace {
	constexpr uint32_t PLACES = 4096, CASES = 4;

	struct ProbeRow {
		glm::uvec4 Ids[CASES + 1]{};
		glm::vec4 Weights[CASES + 1]{};
		glm::vec4 Climate{};
	};
	struct ProbeInputs {
		// The height of the ground over the anchor, and metres between places.
		glm::vec4 Setup{};
		glm::vec4 Right{}, On{};
	};

	std::string Replaced(std::string text, std::string_view what, std::string_view by) {
		for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + by.size()))
			text.replace(at, what.size(), by);
		return text;
	}
	std::string ShaderText(const char *name) {
		const auto path = testing::SourceRoot() / "mono.engine/resources/shaders" / name;
		std::ifstream file(path, std::ios::binary);
		REQUIRE(file.good());
		return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	}
	// The rules of the ground in a kernel: at each place, a metre aside of it four ways, and what the
	// climate is there.
	std::string ProbeSource() {
		std::string rules = ShaderText("terrain-weights.glsl");
		rules = Replaced(rules, "#include \"engine-round.glsl\"", ShaderText("engine-round.glsl"));
		return R"(#version 450
layout(local_size_x = 64) in;
#define TERRAIN_UNIFORM_SET 2
#define TERRAIN_SAMPLER_SET 0
#define TERRAIN_RULES 0
#define TERRAIN_CLIMATES 0
)" + rules + R"(
struct Probe { uvec4 Ids[5]; vec4 Weights[5]; vec4 Climate; };
layout(std430, set = 1, binding = 0) writeonly buffer Results { Probe Values[]; } results;
layout(set = 2, binding = 1) uniform Inputs { vec4 Setup; vec4 Right; vec4 On; } inputs;
void main() {
	uint index = gl_GlobalInvocationID.x;
	vec2 aside = (vec2(float(index % 64u), float(index / 64u)) - 31.5) * inputs.Setup.y;
	const vec2 STEPS[5] = vec2[](vec2(0.0), vec2(1.0, 0.0), vec2(0.0, 1.0), vec2(-0.7, 0.7), vec2(0.7, 0.7));
	for (int way = 0; way < 5; ++way) {
		vec2 off = aside + STEPS[way];
		vec3 at = inputs.Right.xyz * off.x + inputs.On.xyz * off.y;
		// On level ground of one height.
		at += TerrainUp(at) * (inputs.Setup.x - TerrainHeight(at));
		uint farId;
		float farShare;
		TerrainWeights(at, TerrainUp(at), vec4[4](vec4(0.0), vec4(0.0), vec4(0.0), vec4(0.0)),
			results.Values[index].Ids[way], results.Values[index].Weights[way], farId, farShare);
		if (way == 0) results.Values[index].Climate = vec4(TerrainClimateAt(at, TerrainHeight(at), 0.0), 0.0);
	}
}
)";
	}

	SDL_GPUComputePipeline *
	ProbePipeline(SDL_GPUDevice *device, const std::string &source, uint32_t samplers) {
		const auto formats = SDL_GetGPUShaderFormats(device);
		if (!(formats & (SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL)))
			SKIP("the probe needs SPIR-V or translated MSL");
		ShaderCompiler compiler;
		const auto compiled = compiler.Compile(source, ShaderStage::Compute, "planet-probe.comp");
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
		info.num_samplers = samplers;
		info.num_readwrite_storage_buffers = 1;
		info.num_uniform_buffers = 2;
		info.threadcount_x = 64;
		info.threadcount_y = info.threadcount_z = 1;
		return SDL_CreateGPUComputePipeline(device, &info);
	}

	// @param climates Null for a kernel that reads none.
	template <class Row>
	std::vector<Row> Probe(
		SDL_GPUDevice *device,
		SDL_GPUComputePipeline *pipeline,
		const SDL_GPUTextureSamplerBinding *climates,
		const TerrainRulesUniforms &rules,
		const ProbeInputs &inputs
	) {
		constexpr uint32_t BYTES = PLACES * sizeof(Row);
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
		if (climates != nullptr) SDL_BindGPUComputeSamplers(pass, 0, climates, 1);
		SDL_PushGPUComputeUniformData(command, 0, &rules, sizeof(rules));
		SDL_PushGPUComputeUniformData(command, 1, &inputs, sizeof(inputs));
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
		std::vector<Row> found(PLACES);
		const void *const mapped = SDL_MapGPUTransferBuffer(device, download, false);
		REQUIRE(mapped != nullptr);
		std::memcpy(found.data(), mapped, BYTES);
		SDL_UnmapGPUTransferBuffer(device, download);
		gpu::ReleaseTransferBuffer(device, download);
		gpu::ReleaseBuffer(device, rows);
		return found;
	}

	// Land with every climate and rock.
	std::shared_ptr<const scene::PlanetMap> Map() {
		scene::PlanetMapAbout about;
		about.Side = 512, about.Lowest = -4'000.0f, about.Highest = 4'000.0f;
		std::vector<scene::PlanetCell> cells(size_t(scene::PlanetMap::FACES) * about.Side * about.Side);
		const auto empty = scene::PlanetMap::Make(about, cells);
		REQUIRE(empty != nullptr);
		const auto wave = [](double at) { return uint8_t(std::lround(127.5 + 127.0 * std::sin(at))); };
		for (uint32_t cell = 0; cell < cells.size(); ++cell) {
			const scene::PlanetPlace way = empty->WayOf(cell);
			cells[cell].Height = 40'000;
			cells[cell].Moisture = wave(way[0] * 6.0 + way[1] * 9.0);
			cells[cell].Way = uint8_t(wave(way[2] * 11.0) & 0xf0) | scene::PlanetCell::NOWHERE;
		}
		return scene::PlanetMap::Make(about, std::move(cells));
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
	"shaders read the climate the ground has, and its layers have no lines", "[render][gpu][terrain][planet]"
) {
	const Workers workers;
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	auto *const device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	SDL_GPUComputePipeline *const pipeline = ProbePipeline(device, ProbeSource(), 1);
	INFO(SDL_GetError());
	REQUIRE(pipeline != nullptr);
	SDL_GPUSamplerCreateInfo smooth{};
	smooth.min_filter = smooth.mag_filter = SDL_GPU_FILTER_LINEAR;
	smooth.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
	smooth.max_lod = 1000.0f;
	SDL_GPUSampler *const sampler = SDL_CreateGPUSampler(device, &smooth);
	REQUIRE(sampler != nullptr);

	// A planet with a map and a moon without one, whose layers are those nobody chose.
	scene::RegisterSceneClasses();
	ecs::Store store("planet-layers");
	scene::InstallServices(store);
	const ecs::Entity ball = store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Ball");
	REQUIRE(store.SetParent(ball, scene::TerrainInstanceOf(store)));
	const std::vector<scene::TerrainLayer> layers = scene::TerrainLayersOf(store);
	CHECK(layers.size() > 10);
	CHECK(layers.size() <= scene::MAXIMUM_TERRAIN_LAYERS);
	scene::PlanetSet planets;
	planets.Count = 2;
	planets.Bodies[0].Planet = {.Seed = 3};
	planets.Bodies[1].Planet = {.Seed = 8, .Radius = 200'000.0f, .Temperature = -20.0f};
	planets.Bodies[1].Middle = {4'000'000.0, 0.0, 0.0};
	const std::array lands{
		scene::PlanetGround::Make(planets.Bodies[0].Planet, Map()),
		scene::PlanetGround::Make(planets.Bodies[1].Planet, nullptr)
	};
	const auto round = scene::RoundGround::Make(planets, lands);

	PlanetClimates climates;
	PlanetClimates::Bound bound;
	uint32_t coarse = 0;
	for (uint64_t frame = 1; bound.Side == 0 || bound.Arriving; ++frame) {
		REQUIRE(frame < 20'000);
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command != nullptr);
		bound = climates.Get(device, command, round, frame);
		REQUIRE(SDL_SubmitGPUCommandBuffer(command));
		if (coarse == 0) coarse = bound.Side;
		SDL_Delay(1);
	}
	CHECK(coarse == 32);
	CHECK(bound.Side == 256);

	std::mt19937 random(23);
	glm::dvec3 most(0.0), mean(0.0);
	size_t places = 0, tiled = 0;
	double step = 0.0, rayMean = 0.0;
	std::array<uint32_t, scene::MAXIMUM_TERRAIN_LAYERS> shown{};
	size_t rayFar = 0;
	for (int spot = 0; spot < 60; ++spot) {
		const size_t body = spot % 5 == 4 ? 1 : 0;
		const scene::PlanetSet::Body &of = planets.Bodies[body];
		const glm::dvec3 up = Vector(Way(random)), side = glm::normalize(glm::cross(up, Vector(Way(random))));
		const glm::dvec3 on = glm::cross(side, up);
		// The eye is a hundred metres over it.
		const float over = std::array{-3'000.0f, -20.0f, 1.5f, 3.5f, 400.0f, 2'500.0f}[size_t(spot % 6)];
		const glm::dvec3 eye = Vector(of.Middle) + up * (double(of.Planet.Radius) + double(over) + 100.0);
		const TerrainRulesUniforms rules =
			TerrainRulesFor(layers, {eye.x, eye.y, eye.z}, round.get(), bound.Side);
		const float apart = std::array{3.0f, 97.0f, 1'300.0f}[size_t(spot % 3)];
		const SDL_GPUTextureSamplerBinding cubes{bound.Cubes, sampler};
		const std::vector<ProbeRow> rows = Probe<ProbeRow>(
			device,
			pipeline,
			&cubes,
			rules,
			{{over, apart, 0.0f, 0.0f}, glm::vec4(glm::vec3(side), 0.0f), glm::vec4(glm::vec3(on), 0.0f)}
		);
		for (uint32_t index = 0; index < PLACES; ++index) {
			const ProbeRow &row = rows[index];
			const glm::dvec2 aside = (glm::dvec2(index % 64, index / 64) - 31.5) * double(apart);
			const glm::dvec3 way = glm::normalize(eye + side * aside.x + on * aside.y - Vector(of.Middle));
			const scene::PlanetClimate said = lands[body]->ClimateAt({way.x, way.y, way.z}, double(over));
			const glm::dvec3 gap = glm::abs(
				glm::dvec3(row.Climate) -
				glm::dvec3(double(said.Temperature), double(said.Moisture), double(said.Rock))
			);
			most = glm::max(most, gap);
			mean += gap;
			++places;
			std::array<std::array<double, scene::MAXIMUM_TERRAIN_LAYERS>, CASES + 1> shares{};
			for (size_t at = 0; at <= CASES; ++at) {
				const glm::vec4 &weights = row.Weights[at];
				const double sum = double(weights.x + weights.y + weights.z + weights.w);
				for (int rank = 0; rank < 4; ++rank)
					shares[at][row.Ids[at][rank]] += double(weights[rank]) / sum;
			}
			for (size_t layer = 0; layer < shown.size(); ++layer) {
				shown[layer] += shares[0][layer] > 0.5 ? 1 : 0;
				for (size_t at = 1; at <= CASES; ++at)
					step = std::max(step, std::abs(shares[at][layer] - shares[0][layer]));
			}
			tiled += shares[0][row.Ids[0].x] < 0.98 ? 1 : 0;

			// Rays have it from the corners of their triangles, in as much of a colour as those pack.
			const glm::dvec3 at = Vector(of.Middle) + way * (double(of.Planet.Radius) + double(over));
			const glm::uvec2 held(PackRoundCover(RoundCoverAt(
				std::span(rules.Rows).first(size_t(rules.Anchor.w)),
				*round,
				{at.x, at.y, at.z},
				{float(way.x), float(way.y), float(way.z)},
				0.0f,
				UINT32_MAX
			)));
			const double first = (held.y >> 12 & 63) / 63.0, second = (held.y >> 18 & 63) / 63.0;
			const auto colourOf = [&](uint32_t id) {
				const core::Color3 &colour = layers[id].Colour;
				return glm::dvec3(double(colour.R), double(colour.G), double(colour.B));
			};
			glm::dvec3 difference = colourOf(held.y & 15) * first + colourOf(held.y >> 4 & 15) * second +
									colourOf(held.y >> 8 & 15) * (1.0 - first - second);
			for (size_t layer = 0; layer < layers.size(); ++layer)
				difference -= colourOf(uint32_t(layer)) * shares[0][layer];
			const double gone =
				std::max({std::abs(difference.r), std::abs(difference.g), std::abs(difference.b)});
			rayMean += gone;
			rayFar += gone > 0.06 ? 1 : 0;
		}
	}
	mean /= double(places);
	rayMean /= double(places);
	climates.Release(device);
	SDL_ReleaseGPUSampler(device, sampler);
	SDL_ReleaseGPUComputePipeline(device, pipeline);
	WARN(
		"degrees " << mean.x << " to " << most.x << ", moisture " << mean.y << " to " << most.y << ", rock "
				   << mean.z << " to " << most.z << ", the most a layer changes in a metre " << step
	);
	CHECK(most.x < 0.5);
	CHECK(mean.y < 0.02);
	CHECK(most.y < 0.12);
	CHECK(mean.z < 0.03);
	CHECK(most.z < 0.15);
	CHECK(step <= 0.05);
	INFO("rays off by " << rayMean << ", over 0.06 at " << rayFar << " of " << places);
	CHECK(rayMean < 0.008);
	CHECK(rayFar < places / 100);
	// Of the layers for level ground most were seen, and much of it where they go over into others.
	CHECK(std::ranges::count_if(shown, [](uint32_t count) { return count != 0; }) >= 8);
	CHECK(tiled > places / 10);
}

namespace {
	struct StackRow {
		glm::uvec4 Ids{};
		glm::vec4 Weights{};
		// Of the paint and of two roads the layer and how much of it, then the far layer and its share.
		glm::vec4 Paint{}, Works{}, Far{};
	};

	// Level flat ground with some paint and two roads, other ones at each place.
	std::string StackSource() {
		const std::string rules = Replaced(
			ShaderText("terrain-weights.glsl"),
			"#include \"engine-round.glsl\"",
			ShaderText("engine-round.glsl")
		);
		return R"(#version 450
layout(local_size_x = 64) in;
#define TERRAIN_UNIFORM_SET 2
#define TERRAIN_SAMPLER_SET 0
#define TERRAIN_RULES 0
)" + rules + R"(
vec3 TerrainClimateFound(vec3 way, vec4 air, float radius, float width) { return vec3(0.0); }
struct Stack { uvec4 Ids; vec4 Weights; vec4 Paint; vec4 Works; vec4 Far; };
layout(std430, set = 1, binding = 0) writeonly buffer Results { Stack Values[]; } results;
layout(set = 2, binding = 1) uniform Inputs { vec4 Setup; vec4 Right; vec4 On; } inputs;
void main() {
	uint index = gl_GlobalInvocationID.x;
	float luck[6];
	for (int each = 0; each < 6; ++each) luck[each] = TerrainHash(ivec2(int(index), each + int(inputs.Setup.x) * 8));
	float count = TERRAIN_ANCHOR.w;
	int layer = min(int(luck[0] * count), int(count) - 1);
	// None, some or all of the place.
	float amount = clamp(luck[1] * 3.0 - 1.0, 0.0, 1.0);
	vec4 painted[4] = vec4[4](vec4(0.0), vec4(0.0), vec4(0.0), vec4(0.0));
	painted[layer >> 2][layer & 3] = amount;
	TerrainWorkCover works;
	works.Ids = min(uvec2(vec2(luck[2], luck[3]) * count), uvec2(uint(count) - 1u));
	works.Shares = max(vec2(luck[4], luck[5]) * 2.0 - 1.0, 0.0);
	uvec4 ids;
	vec4 weights;
	uint farId;
	float farShare;
	TerrainWeightsWide(vec3(0.0), vec3(0.0, 1.0, 0.0), painted, works, 1e9, 0.0, ids, weights, farId, farShare);
	results.Values[index] =
		Stack(ids, weights, vec4(float(layer), amount, 0.0, 0.0), vec4(vec2(works.Ids), works.Shares), vec4(float(farId), farShare, 0.0, 0.0));
}
)";
	}
}

TEST_CASE("layers of ground lie over each other in their order", "[render][gpu][terrain]") {
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	auto *const device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	SDL_GPUComputePipeline *const pipeline = ProbePipeline(device, StackSource(), 0);
	INFO(SDL_GetError());
	REQUIRE(pipeline != nullptr);

	std::mt19937 random(41);
	const auto luck = [&] { return std::uniform_real_distribution<float>()(random); };
	double off = 0.0;
	size_t otherFar = 0, shut = 0, crowded = 0;
	for (int spot = 0; spot < 32; ++spot) {
		TerrainRulesUniforms rules;
		const size_t count = 1 + size_t(spot) % scene::MAXIMUM_TERRAIN_LAYERS;
		rules.Anchor.w = float(count);
		for (size_t index = 0; index < count; ++index) {
			TerrainRuleRow &row = rules.Rows[index];
			// Ranges that hold everywhere, so that a layer covers what `Slope.w` says.
			const float cover = std::clamp(luck() * 1.6f - 0.3f, 0.0f, 1.0f);
			const bool far = luck() < 0.15f;
			row.Slope = {-1000.0f, 1000.0f, 1.0f, far ? 2.0f : cover};
			row.Height = {-1000.0f, 1000.0f, 1.0f, far ? 500.0f : 0.0f};
		}
		const std::vector<StackRow> rows =
			Probe<StackRow>(device, pipeline, nullptr, rules, {{float(spot), 0.0f, 0.0f, 0.0f}});
		for (const StackRow &row : rows) {
			// One layer after the other, each over all before it.
			const size_t layer = size_t(row.Paint.x);
			std::array<double, scene::MAXIMUM_TERRAIN_LAYERS> shares{};
			double grown = 1.0, farShare = 0.0;
			size_t farId = 0;
			const auto isFar = [&](size_t index) { return rules.Rows[index].Height.w > 0.0f; };
			for (size_t index = 0; index < count; ++index) {
				const double paint = index == layer ? double(row.Paint.y) : 0.0;
				if (isFar(index)) {
					if (farShare < 1.0) farShare = 1.0, farId = index;
					continue;
				}
				const double cover = index == 0 ? 1.0 : double(rules.Rows[index].Slope.w);
				for (size_t under = 0; under < index; ++under)
					shares[under] *= 1.0 - cover;
				shares[index] = cover;
				grown -= paint;
				shut += cover == 1.0 && index != 0 ? 1 : 0;
			}
			if (!isFar(layer))
				for (size_t index = 0; index < count; ++index)
					shares[index] = shares[index] * grown + (index == layer ? double(row.Paint.y) : 0.0);
			const double bare = (1.0 - double(row.Works.z)) * (1.0 - double(row.Works.w));
			for (size_t index = 0; index < count; ++index) {
				shares[index] *= bare;
				if (isFar(index)) continue;
				if (index == size_t(row.Works.x)) shares[index] += double(row.Works.z);
				if (index == size_t(row.Works.y))
					shares[index] += double(row.Works.w) * (1.0 - double(row.Works.z));
			}
			otherFar += size_t(row.Far.x) != farId ? 1 : 0;
			off = std::max(off, std::abs(double(row.Far.y) - farShare * bare));

			std::array<double, scene::MAXIMUM_TERRAIN_LAYERS> sorted = shares;
			std::ranges::sort(sorted, std::greater<>());
			crowded += sorted[4] > 0.0 ? 1 : 0;
			for (size_t index = 0; index < count; ++index) {
				double held = 0.0;
				for (int rank = 0; rank < 4; ++rank)
					if (row.Ids[rank] == index) held += double(row.Weights[rank]);
				off = std::max(off, std::abs(held - std::max(shares[index] - sorted[4], 0.0)));
			}
		}
	}
	SDL_ReleaseGPUComputePipeline(device, pipeline);
	CHECK(off < 2e-4);
	CHECK(otherFar == 0);
	// Of both there were many: ground under a layer that covers all, and more layers than are kept.
	CHECK(shut > 10'000);
	CHECK(crowded > 10'000);
}
