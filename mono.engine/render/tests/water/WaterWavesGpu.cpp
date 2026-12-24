// `WaterWaves` in `engine-water.glsl` against `water::EvaluateWaves`, on a real
// device: a boat floats on one and is drawn on the other.

#include "../RenderFixture.hpp"
#include "water/WaterGpu.hpp"

#include <engine/msl/Translate.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/Waves.hpp>

#include <chrono>
#include <cstring>
#include <fstream>
#include <memory>
#include <span>
#include <vector>

TEST_SUITE_ID("engine.render.water-waves-gpu")
TEST_DEPENDS("engine.water.waves")

namespace {
	using namespace engine;
	using namespace engine::render;

	constexpr uint32_t PLACES = 4096;

	struct ProbeUniforms {
		WaterWaveRows Waves{};
		// x waves, y the wave share, z the shore fade's width.
		glm::vec4 Setup{};
	};
	struct ProbeRow {
		glm::vec4 Offset{};
		glm::vec4 Normal{};
		glm::vec4 Velocity{};
	};

	// The shared part under test, wrapped in a kernel that walks a lattice of
	// places from -512 to 512 m.
	std::string ProbeSource() {
		const auto path = engine::testing::SourceRoot() / "mono.engine/resources/shaders/engine-water.glsl";
		std::ifstream file(path, std::ios::binary);
		REQUIRE(file.good());
		const std::string waves{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
		return R"(#version 450
layout(local_size_x = 64) in;
struct Row { vec4 Shape; vec4 Motion; };
struct Probe { vec4 Offset; vec4 Normal; vec4 Velocity; };
layout(std430, set = 1, binding = 0) writeonly buffer Results { Probe Values[]; } results;
layout(set = 2, binding = 0) uniform Inputs { Row Waves[16]; vec4 Setup; } inputs;
#define WATER_WAVE(index) WaterWave(inputs.Waves[index].Shape, inputs.Waves[index].Motion)
)" + waves +
			   R"(
void main() {
	uint index = gl_GlobalInvocationID.x;
	vec2 rest = vec2(float(index % 64u), float(index / 64u)) * 16.25 - 511.875;
	WaterSurface surface = WaterWaves(rest, int(inputs.Setup.x), inputs.Setup.y, 0.0);
	results.Values[index].Offset = vec4(surface.Offset, surface.Crowding);
	results.Values[index].Normal = vec4(surface.Normal, WaterShoreFade(float(index) * 0.001, inputs.Setup.z));
	results.Values[index].Velocity = vec4(surface.Velocity, 0.0);
}
)";
	}

	SDL_GPUComputePipeline *ProbePipeline(SDL_GPUDevice *device) {
		const auto formats = SDL_GetGPUShaderFormats(device);
		if (!(formats & (SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL)))
			SKIP("the wave probe needs SPIR-V or translated MSL");
		ShaderCompiler compiler;
		const auto compiled = compiler.Compile(ProbeSource(), ShaderStage::Compute, "water-probe.comp");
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
		std::unique_ptr<SDL_GPUBuffer, decltype(releaseBuffer)> rows(
			gpu::CreateBuffer(device, &bufferInfo), releaseBuffer
		);
		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		transferInfo.size = BYTES;
		const auto releaseTransfer = [device](SDL_GPUTransferBuffer *buffer) {
			gpu::ReleaseTransferBuffer(device, buffer);
		};
		std::unique_ptr<SDL_GPUTransferBuffer, decltype(releaseTransfer)> download(
			gpu::CreateTransferBuffer(device, &transferInfo), releaseTransfer
		);
		REQUIRE(rows);
		REQUIRE(download);
		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command != nullptr);
		const SDL_GPUStorageBufferReadWriteBinding written{rows.get(), false, 0, 0, 0};
		SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(command, nullptr, 0, &written, 1);
		REQUIRE(pass != nullptr);
		SDL_BindGPUComputePipeline(pass, pipeline);
		SDL_PushGPUComputeUniformData(command, 0, &uniforms, sizeof(uniforms));
		SDL_DispatchGPUCompute(pass, PLACES / 64, 1, 1);
		SDL_EndGPUComputePass(pass);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		REQUIRE(copy != nullptr);
		const SDL_GPUBufferRegion source{rows.get(), 0, BYTES};
		const SDL_GPUTransferBufferLocation destination{download.get(), 0};
		SDL_DownloadFromGPUBuffer(copy, &source, &destination);
		SDL_EndGPUCopyPass(copy);
		const auto releaseFence = [device](SDL_GPUFence *fence) { SDL_ReleaseGPUFence(device, fence); };
		std::unique_ptr<SDL_GPUFence, decltype(releaseFence)> fence(
			SDL_SubmitGPUCommandBufferAndAcquireFence(command), releaseFence
		);
		REQUIRE(fence);
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (!SDL_QueryGPUFence(device, fence.get()) && std::chrono::steady_clock::now() < deadline)
			SDL_Delay(1);
		REQUIRE(SDL_QueryGPUFence(device, fence.get()));
		const void *mapped = SDL_MapGPUTransferBuffer(device, download.get(), false);
		REQUIRE(mapped != nullptr);
		std::vector<ProbeRow> found(PLACES);
		std::memcpy(found.data(), mapped, BYTES);
		SDL_UnmapGPUTransferBuffer(device, download.get());
		return found;
	}
}

TEST_CASE("the shader's waves are the ones bodies float on", "[render][gpu][water][.]") {
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	const auto release = [device](SDL_GPUComputePipeline *made) {
		SDL_ReleaseGPUComputePipeline(device, made);
	};
	std::unique_ptr<SDL_GPUComputePipeline, decltype(release)> pipeline(ProbePipeline(device), release);
	INFO(SDL_GetError());
	REQUIRE(pipeline);

	struct Sea {
		const char *Name;
		scene::WaterWaveModel Model;
		float Height, Length, Steepness, Wind;
		int32_t Count;
		double Seconds;
		float Share;
	};
	// A pond, a steep swell, a full gale ten hours into a world, and a flat body.
	for (const Sea &sea : {
			 Sea{"pond", scene::WaterWaveModel::Swell, 0.05f, 3.0f, 0.3f, 0.0f, 4, 12.5, 0.4f},
			 Sea{"swell", scene::WaterWaveModel::Swell, 1.5f, 24.0f, 1.0f, 0.0f, 8, 731.25, 1.0f},
			 Sea{"gale", scene::WaterWaveModel::WindSea, 0.0f, 90.0f, 0.8f, 22.0f, 16, 36000.0, 1.0f},
			 Sea{"calm", scene::WaterWaveModel::Calm, 0.0f, 0.0f, 0.0f, 0.0f, 1, 5.0, 1.0f},
		 }) {
		INFO(sea.Name);
		scene::WaterWaves settings;
		settings.Model = sea.Model;
		settings.Height = sea.Height;
		settings.Length = sea.Length;
		settings.Steepness = sea.Steepness;
		settings.WindSpeed = sea.Wind;
		settings.Count = sea.Count;
		settings.Fetch = 80.0f;
		water::WaveConditions conditions;
		conditions.Depth = 60.0f;
		conditions.Seconds = sea.Seconds;
		const water::WaveSet set = water::MakeWaves(settings, conditions);
		ProbeUniforms uniforms;
		uniforms.Setup = {static_cast<float>(set.Count), sea.Share, 3.0f, 0.0f};
		for (size_t index = 0; index < static_cast<size_t>(set.Count); index++) {
			const water::Wave &wave = set.Waves[index];
			uniforms.Waves[index] = {
				{wave.DirectionX, wave.DirectionZ, wave.WaveNumber, wave.Amplitude},
				{wave.Sharpness, wave.AngularFrequency, wave.Phase, 0.0f}
			};
		}
		const std::vector<ProbeRow> drawn = Probe(device, pipeline.get(), uniforms);
		float offset = 0.0f, normal = 0.0f, velocity = 0.0f, crowding = 0.0f, fade = 0.0f, tallest = 0.0f;
		for (uint32_t index = 0; index < PLACES; index++) {
			const float x = static_cast<float>(index % 64) * 16.25f - 511.875f;
			const float z = static_cast<float>(index / 64) * 16.25f - 511.875f;
			const water::WavePoint point = water::EvaluateWaves(set, x, z, sea.Share);
			const auto apart = [](const glm::vec4 &a, const core::Vector3 &b) {
				return (core::Vector3{a.x, a.y, a.z} - b).Magnitude();
			};
			const ProbeRow &row = drawn[index];
			offset = std::max(offset, apart(row.Offset, point.Offset));
			normal = std::max(normal, apart(row.Normal, point.Normal));
			velocity = std::max(velocity, apart(row.Velocity, point.Velocity));
			crowding = std::max(crowding, std::fabs(row.Offset.w - point.Crowding));
			fade = std::max(
				fade, std::fabs(row.Normal.w - water::ShoreFadeAt(static_cast<float>(index) * 0.001f, 3.0f))
			);
			tallest = std::max(tallest, point.Offset.Y);
		}
		INFO(
			"tallest " << tallest << " m; apart: offset " << offset << " m, normal " << normal
					   << ", velocity " << velocity << " m/s, crowding " << crowding << ", fade " << fade
		);
		CHECK(offset < 0.001f);
		CHECK(normal < 0.001f);
		CHECK(velocity < 0.002f);
		CHECK(crowding < 0.001f);
		CHECK(fade < 0.0001f);
		CHECK((sea.Model == scene::WaterWaveModel::Calm) == (tallest == 0.0f));
	}
}
