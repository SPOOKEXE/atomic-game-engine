// `engine-water-round.glsl` against `water::RoundWavesAt` on a real device: what floats on the sea
// of a planet floats on the one and is drawn on the other. With it goes the anchor that the rows of a
// view are told from, `RoundAnchor`: a place keeps its spot in the pattern of ripples when that rolls.

#include "../RenderFixture.hpp"
#include "water/RoundSea.hpp"
#include "water/WaterGpu.hpp"

#include <engine/msl/Translate.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/RoundWater.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.water-round-gpu")
TEST_DEPENDS("engine.water.roundworld")

namespace {
	using namespace engine;
	using namespace engine::render;

	// SDL shows a shader 4 KB of a uniform block, so there is no room for many more.
	constexpr uint32_t PLACES = 256;

	struct ProbeUniforms {
		RoundWaterRows Rows;
		// x waves.
		glm::vec4 Setup{};
		// Metres along the ground from the anchor, two places a row.
		std::array<glm::vec4, PLACES / 2> From{};
	};
	static_assert(sizeof(ProbeUniforms) <= 4096);
	struct ProbeRow {
		glm::vec4 Offset{};
		glm::vec4 Normal{};
		// xyz where the ground is, w how far along it that is found to be from the anchor.
		glm::vec4 Ground{};
	};

	// A part of the shaders without the names of the others, which are laid before it.
	std::string PartOf(const char *name) {
		std::ifstream file(engine::testing::SourceRoot() / "mono.engine/resources/shaders" / name);
		REQUIRE(file.good());
		std::string text, line;
		while (std::getline(file, line))
			if (!line.starts_with("#include")) text += line + '\n';
		return text;
	}

	std::string ProbeSource() {
		return "#version 450\nlayout(local_size_x = 64) in;\n" + PartOf("water-common.glsl") +
			   PartOf("engine-round.glsl") + PartOf("engine-water-round.glsl") +
			   PartOf("water-round-rows.glsl") + R"(
struct Probe { vec4 Offset; vec4 Normal; vec4 Ground; };
layout(std430, set = 1, binding = 0) writeonly buffer Results { Probe Values[]; } results;
layout(set = 2, binding = 0) uniform Inputs { WaterRoundRows Rows; vec4 Setup; vec4 From[128]; } inputs;
struct WaterWaveRows { WaterWaveRow Row[WATER_MAXIMUM_WAVES]; } waves;
#define WATER_WAVE(index) WaterWave(waves.Row[index].Shape, waves.Row[index].Motion)
)" + PartOf("engine-water.glsl") +
			   R"(
void main() {
	uint index = gl_GlobalInvocationID.x;
	vec4 two = inputs.From[index / 2u];
	vec2 from = index % 2u == 0u ? two.xy : two.zw, rest = from + inputs.Rows.Ball.zw;
	int count = int(inputs.Setup.x);
	RoundPlace place = RoundPlaceAt(from, inputs.Rows.Ball.x);
	for (int wave = 0; wave < count; wave++)
		waves.Row[wave] = WaterRoundRow(inputs.Rows.Row[wave], inputs.Rows.Ball.x, place, rest);
	WaterSurface surface = WaterWaves(rest, count, 1.0, 0.0);
	results.Values[index].Offset = vec4(FromLevel(surface.Offset, place.Up), surface.Offset.y);
	results.Values[index].Normal = vec4(FromLevel(surface.Normal, place.Up), 0.0);
	results.Values[index].Ground = vec4(place.Ground, length(RoundFrom(place.Ground, inputs.Rows.Ball.x) - from));
}
)";
	}

	// How `river-silt.glsl` colours water that is clear, from none to all it can carry.
	std::string SiltSource() {
		return "#version 450\nlayout(local_size_x = 64) in;\n" + PartOf("river-silt.glsl") + R"(
struct Probe { vec4 Offset; vec4 Normal; vec4 Ground; };
layout(std430, set = 1, binding = 0) writeonly buffer Results { Probe Values[]; } results;
layout(set = 2, binding = 0) uniform Inputs { vec4 Colour; } inputs;
void main() {
	uint index = gl_GlobalInvocationID.x;
	float silt = float(index) / 255.0;
	results.Values[index].Offset =
		vec4(SiltColour(inputs.Colour.rgb, silt), SiltDensity(inputs.Colour.a, silt));
	results.Values[index].Normal = vec4(SILT_TAKES * silt, 0.0);
	results.Values[index].Ground = vec4(0.0);
}
)";
	}

	SDL_GPUComputePipeline *ProbePipeline(SDL_GPUDevice *device, const std::string &text) {
		const auto formats = SDL_GetGPUShaderFormats(device);
		if (!(formats & (SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL)))
			SKIP("the wave probe needs SPIR-V or translated MSL");
		ShaderCompiler compiler;
		const auto compiled = compiler.Compile(text, ShaderStage::Compute, "water-round-probe.comp");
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
		info.num_readwrite_storage_buffers = 1;
		info.num_uniform_buffers = 1;
		info.threadcount_x = 64;
		info.threadcount_y = info.threadcount_z = 1;
		return SDL_CreateGPUComputePipeline(device, &info);
	}

	std::vector<ProbeRow>
	Probe(SDL_GPUDevice *device, SDL_GPUComputePipeline *pipeline, const ProbeUniforms &uniforms) {
		constexpr uint32_t BYTES = PLACES * sizeof(ProbeRow);
		SDL_GPUBufferCreateInfo bufferInfo{};
		bufferInfo.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
		bufferInfo.size = BYTES;
		const auto releaseBuffer = [device](SDL_GPUBuffer *buffer) { gpu::ReleaseBuffer(device, buffer); };
		const std::unique_ptr<SDL_GPUBuffer, decltype(releaseBuffer)> rows(
			gpu::CreateBuffer(device, &bufferInfo), releaseBuffer
		);
		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		transferInfo.size = BYTES;
		const auto releaseTransfer = [device](SDL_GPUTransferBuffer *buffer) {
			gpu::ReleaseTransferBuffer(device, buffer);
		};
		const std::unique_ptr<SDL_GPUTransferBuffer, decltype(releaseTransfer)> download(
			gpu::CreateTransferBuffer(device, &transferInfo), releaseTransfer
		);
		REQUIRE(rows);
		REQUIRE(download);
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command != nullptr);
		const SDL_GPUStorageBufferReadWriteBinding written{rows.get(), false, 0, 0, 0};
		SDL_GPUComputePass *const pass = SDL_BeginGPUComputePass(command, nullptr, 0, &written, 1);
		REQUIRE(pass != nullptr);
		SDL_BindGPUComputePipeline(pass, pipeline);
		SDL_PushGPUComputeUniformData(command, 0, &uniforms, sizeof(uniforms));
		SDL_DispatchGPUCompute(pass, PLACES / 64, 1, 1);
		SDL_EndGPUComputePass(pass);
		SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
		const SDL_GPUBufferRegion source{rows.get(), 0, BYTES};
		const SDL_GPUTransferBufferLocation destination{download.get(), 0};
		SDL_DownloadFromGPUBuffer(copy, &source, &destination);
		SDL_EndGPUCopyPass(copy);
		const auto releaseFence = [device](SDL_GPUFence *fence) { SDL_ReleaseGPUFence(device, fence); };
		const std::unique_ptr<SDL_GPUFence, decltype(releaseFence)> fence(
			SDL_SubmitGPUCommandBufferAndAcquireFence(command), releaseFence
		);
		REQUIRE(fence);
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (!SDL_QueryGPUFence(device, fence.get()) && std::chrono::steady_clock::now() < deadline)
			SDL_Delay(1);
		REQUIRE(SDL_QueryGPUFence(device, fence.get()));
		const void *const mapped = SDL_MapGPUTransferBuffer(device, download.get(), false);
		REQUIRE(mapped != nullptr);
		std::vector<ProbeRow> found(PLACES);
		std::memcpy(found.data(), mapped, BYTES);
		SDL_UnmapGPUTransferBuffer(device, download.get());
		return found;
	}

	// The way up `from` metres along the ground from an anchor.
	glm::dvec3 UpFrom(const RoundAnchor &anchor, const glm::dvec2 &from, double radius) {
		const double far = glm::length(from), angle = far / radius;
		if (far == 0.0) return anchor.Up;
		const glm::dvec3 way = (anchor.AxisX * from.x + anchor.AxisZ * from.y) / far;
		return anchor.Up * std::cos(angle) + way * std::sin(angle);
	}

	core::Vector3 VectorOf(const glm::dvec3 &way) {
		return {float(way.x), float(way.y), float(way.z)};
	}
}

// An eye that comes down past the height from which its horizon is as far as the grid goes evenly
// saw no sea for as long as that took.
TEST_CASE("a grid of water ends at its reach, however little that is past an even one", "[water][planets]") {
	// `Stretched` of the vertex shaders.
	const auto stretched = [](float unit, const glm::vec2 &stretch) {
		return stretch.y < 1e-3f ? unit * stretch.x : stretch.x * (std::exp(unit * stretch.y) - 1.0f);
	};
	for (const uint32_t side : engine::render::WATER_GRID_SIDES)
		for (const float spacing : {0.125f, 4.0f, 16384.0f}) {
			const float even = spacing * float(side) * 0.5f;
			std::vector<float> reaches{0.5f * even, even, std::nextafter(even, 2.0f * even)};
			for (float past = 1e-7f; past < 20.0f; past *= 1.5f)
				reaches.push_back(even * (1.0f + past));
			for (const float reach : reaches) {
				const glm::vec2 stretch = engine::render::WaterStretch(spacing, float(side), reach);
				CAPTURE(side, spacing, reach, stretch.x, stretch.y);
				CHECK(std::abs(stretched(1.0f, stretch) - reach) < 0.001f * reach);
				CHECK(stretched(0.5f, stretch) < 0.501f * reach);
				// Its first quad is about as wide as it was asked to be.
				CHECK(stretched(2.0f / float(side), stretch) < 1.2f * spacing);
			}
		}
}

TEST_CASE(
	"the shader's waves of a round sea are the ones bodies float on", "[render][gpu][water][planets][.]"
) {
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	const auto release = [device](SDL_GPUComputePipeline *made) {
		SDL_ReleaseGPUComputePipeline(device, made);
	};
	const std::unique_ptr<SDL_GPUComputePipeline, decltype(release)> pipeline(
		ProbePipeline(device, ProbeSource()), release
	);
	INFO(SDL_GetError());
	REQUIRE(pipeline);

	scene::WaterWaves settings;
	settings.Model = scene::WaterWaveModel::WindSea;
	settings.WindSpeed = 12.0f;
	settings.Fetch = 20.0f;
	settings.Length = 40.0f;
	settings.Count = 16;
	water::WaveConditions conditions;
	conditions.Depth = 200.0f;
	conditions.Seconds = 731.25;
	const water::WaveSet waves = water::MakeWaves(settings, conditions);

	for (const double radius : {500.0, 60'000.0, 6'371'000.0})
		for (const glm::dvec3 way :
			 {glm::dvec3{0, 1, 0}, {0, -1, 0}, {1, 0, 0}, {0, 0, -1}, {0.4, -0.7, 0.59}}) {
			INFO("a ball of " << radius << " m, over " << way.x << " " << way.y << " " << way.z);
			// The eye has gone round a little, so that the pattern does not begin here.
			RoundAnchor anchor;
			const glm::dvec3 up = glm::normalize(way);
			anchor = anchor.For(glm::normalize(up + glm::dvec3{0.31, 0.22, -0.17}), radius).For(up, radius);
			REQUIRE(glm::length(anchor.Up - up) < 1.0e-9);

			ProbeUniforms uniforms;
			uniforms.Setup.x = float(waves.Count);
			uniforms.Rows.Ball = {float(radius), 0.0f, float(anchor.Pattern.x), float(anchor.Pattern.y)};
			const core::CFrame frame =
				core::CFrame::FromMatrix(core::Vector3::Zero, VectorOf(anchor.AxisX), VectorOf(anchor.Up));
			for (int32_t index = 0; index < waves.Count; ++index) {
				const water::Wave &wave = waves.Waves[size_t(index)];
				const water::RoundWave here = water::RoundWaveAt(
					wave, radius, {anchor.Up.x, anchor.Up.y, anchor.Up.z}, frame, water::RoundWaveRise(index)
				);
				uniforms.Rows.Waves[size_t(index)] = {
					{here.AxisX, here.AxisZ, wave.WaveNumber, wave.Amplitude},
					{wave.Sharpness, wave.AngularFrequency, here.Phase, here.Sine}
				};
			}
			// Round the anchor to where waves are still drawn as shapes, and never past a quarter turn.
			const double furthest = std::min(3000.0, 1.4 * radius);
			std::vector<glm::dvec2> places;
			for (uint32_t index = 0; index < PLACES; ++index) {
				const double far = furthest * std::pow(double(index) / PLACES, 2.0), angle = 2.399963 * index;
				const glm::vec2 from{float(far * std::cos(angle)), float(far * std::sin(angle))};
				places.emplace_back(from);
				glm::vec4 &row = uniforms.From[index / 2];
				(index % 2 == 0 ? row.x : row.z) = from.x;
				(index % 2 == 0 ? row.y : row.w) = from.y;
			}
			const std::vector<ProbeRow> drawn = Probe(device, pipeline.get(), uniforms);
			double offset = 0.0, normal = 0.0, ground = 0.0, back = 0.0;
			float tallest = 0.0f;
			for (uint32_t index = 0; index < PLACES; ++index) {
				const glm::dvec3 at = UpFrom(anchor, places[index], radius);
				const scene::PlanetPlace place{at.x, at.y, at.z};
				const core::CFrame level = water::LevelFrame(core::Vector3::Zero, place);
				const water::WavePoint point =
					water::EvaluateWaves(water::RoundWavesAt(waves, radius, place, level), 0.0f, 0.0f);
				const core::Vector3 moved = frame.VectorToObjectSpace(level.VectorToWorldSpace(point.Offset));
				const core::Vector3 faces = frame.VectorToObjectSpace(level.VectorToWorldSpace(point.Normal));
				const ProbeRow &row = drawn[index];
				offset = std::max(
					offset,
					double((core::Vector3{row.Offset.x, row.Offset.y, row.Offset.z} - moved).Magnitude())
				);
				normal = std::max(
					normal,
					double((core::Vector3{row.Normal.x, row.Normal.y, row.Normal.z} - faces).Magnitude())
				);
				const glm::dvec3 lies = (at - anchor.Up) * radius;
				const glm::dvec3 there{
					glm::dot(lies, anchor.AxisX), glm::dot(lies, anchor.Up), glm::dot(lies, anchor.AxisZ)
				};
				ground = std::max(ground, glm::length(glm::dvec3(row.Ground) - there));
				back = std::max(back, double(row.Ground.w));
				tallest = std::max(tallest, point.Offset.Y);
			}
			INFO(
				"tallest " << tallest << " m; apart: offset " << offset << " m, normal " << normal
						   << ", ground " << ground << " m, way back " << back << " m"
			);
			CHECK(tallest > 0.1f);
			CHECK(offset < 0.01 * double(waves.Reach));
			CHECK(normal < 0.01);
			CHECK(ground < 0.002);
			CHECK(back < 0.002);
		}
}

TEST_CASE("river water has one colour from above and from within", "[render][gpu][water][planets][.]") {
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	const auto release = [device](SDL_GPUComputePipeline *made) {
		SDL_ReleaseGPUComputePipeline(device, made);
	};
	const std::unique_ptr<SDL_GPUComputePipeline, decltype(release)> pipeline(
		ProbePipeline(device, SiltSource()), release
	);
	REQUIRE(pipeline);

	ProbeUniforms uniforms;
	WaterBodyRow clear;
	clear.Colour = uniforms.Rows.Waves[0].Shape = {0.02f, 0.11f, 0.13f, 0.21f};
	clear.Absorption = {0.35f, 0.07f, 0.04f, 0.6f};
	clear.Drying.w = 0.8f;
	const std::vector<ProbeRow> drawn = Probe(device, pipeline.get(), uniforms);
	float apart = 0.0f, net = clear.Drying.w;
	for (uint32_t index = 0; index < PLACES; ++index) {
		WaterBodyRow row = clear;
		AddSilt(row, float(index) / 255.0f);
		const glm::vec4 colour = glm::abs(row.Colour - drawn[index].Offset),
						takes = glm::abs(row.Absorption - clear.Absorption - drawn[index].Normal);
		apart = std::max({apart, colour.r, colour.g, colour.b, colour.a, takes.r, takes.g, takes.b, takes.a});
		CHECK(row.Drying.w <= net);
		net = row.Drying.w;
	}
	CHECK(apart < 1.0e-5f);
	// No light dances on a bed that nobody sees.
	CHECK(net == 0.0f);
	WaterBodyRow shallow = clear, deep = clear;
	AddSiltWithin(shallow, 0.8f, 1.0f, 0.5f);
	AddSiltWithin(deep, 0.8f, 1.0f, 6.0f);
	CHECK(deep.Colour.r < 0.5f * shallow.Colour.r);
	// An eye in it sees as far as one over it, whatever it carries, and no mud glows.
	for (const float silt : {0.1f, 0.4f, 0.8f, 1.0f}) {
		WaterBodyRow above = clear, within = clear;
		AddSilt(above, silt), AddSiltWithin(within, silt, 1.0f, 0.0f);
		CAPTURE(silt);
		CHECK(within.Colour.a == above.Colour.a);
		CHECK(within.Absorption == above.Absorption);
		CHECK(within.Colour.r <= above.Colour.r);
		if (silt >= 0.4f) CHECK(std::abs(3.0f * within.Colour.r - above.Colour.r) < 1.0e-5f);
	}
	// Where a river has gone over into the sea, the sea keeps its own colour.
	WaterBodyRow sea = clear;
	AddSiltWithin(sea, 0.8f, 0.0f, 3.0f);
	CHECK(std::memcmp(&sea, &clear, sizeof(sea)) == 0);
}

TEST_CASE(
	"an anchor that rolls after the eye keeps the pattern of ripples in its place", "[render][water][planets]"
) {
	for (const double radius : {500.0, 60'000.0, 6'371'000.0}) {
		INFO("a ball of " << radius << " m");
		RoundAnchor anchor;
		glm::dvec3 up = glm::normalize(glm::dvec3{0.3, 0.8, -0.5}),
				   way = glm::normalize(glm::cross(up, {0, 0, 1}));
		anchor = anchor.For(up, radius);
		const double step = 0.0013 * radius;
		int rolled = 0;
		double worst = 0.0;
		for (int index = 0; index < 6000; ++index) {
			// Once round the ball and more, not along a great circle.
			const double turn = step / radius;
			const glm::dvec3 next = glm::normalize(up * std::cos(turn) + way * std::sin(turn));
			way = glm::normalize(way + glm::cross(next, way) * 0.002 - next * glm::dot(way, next));
			up = next;
			const RoundAnchor after = anchor.For(up, radius);
			if (after.Up != anchor.Up) {
				++rolled;
				// Places a stone's throw from the eye, where ripples are seen one by one.
				for (const glm::dvec2 &off : {glm::dvec2{0, 0}, {0.02, 0.0}, {-0.01, 0.017}}) {
					const glm::dvec2 from = off * std::min(radius, 1000.0);
					const glm::dvec3 place = UpFrom(after, from, radius);
					glm::dvec2 moved = after.Pattern + from - anchor.Pattern - anchor.To(place, radius);
					// The pattern begins again now and then.
					moved -= 8192.0 * glm::round(moved / 8192.0);
					worst = std::max(worst, glm::length(moved));
				}
				CHECK(std::abs(glm::dot(after.AxisX, after.Up)) < 1.0e-12);
				CHECK(glm::length(glm::cross(after.AxisX, after.Up) - after.AxisZ) < 1.0e-12);
			}
			anchor = after;
			CHECK(glm::length(anchor.To(up, radius)) <= std::min(2048.0, 0.02 * radius) + 1.0e-6);
		}
		INFO(rolled << " times, moved by " << worst << " m at most");
		CHECK(rolled > 100);
		CHECK(worst < 0.005);
	}
}
