// `WaterWaves` in `engine-water.glsl` against `water::EvaluateWaves`, and
// `WaterShoreWaves` in `engine-water-shore.glsl` against `water::EvaluateShore`, on a
// real device: a boat floats on one and is drawn on the other. The noise their foam is
// made of is tried on the way.

#include "../RenderFixture.hpp"
#include "water/WaterGpu.hpp"

#include <engine/msl/Translate.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/ShoreSurface.hpp>
#include <engine/water/Waves.hpp>

#include <array>
#include <chrono>
#include <cmath>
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
		// x waves, y the wave share, z the shore fade's width, w metres of water at sea.
		glm::vec4 Setup{};
		WaterShoreRow Shore;
	};
	struct ProbeRow {
		glm::vec4 Offset{};
		glm::vec4 Normal{};
		glm::vec4 Velocity{};
	};

	std::string ShaderText(const char *name) {
		const auto path = engine::testing::SourceRoot() / "mono.engine/resources/shaders" / name;
		std::ifstream file(path, std::ios::binary);
		REQUIRE(file.good());
		return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	}

	// The shared parts under test, wrapped in a kernel that walks a lattice of places: from
	// -512 to 512 m at sea, and an eighth of that over a shore.
	std::string ProbeSource() {
		return R"(#version 450
layout(local_size_x = 64) in;
struct Row { vec4 Shape; vec4 Motion; };
struct Probe { vec4 Offset; vec4 Normal; vec4 Velocity; };
layout(set = 0, binding = 0) uniform sampler2DArray shoreNow;
layout(set = 0, binding = 1) uniform sampler2DArray shoreLast;
layout(std430, set = 1, binding = 0) writeonly buffer Results { Probe Values[]; } results;
layout(set = 2, binding = 0) uniform Inputs { Row Waves[16]; vec4 Setup; vec4 Box; vec4 Maps; vec4 Last; } inputs;
#define WATER_WAVE(index) WaterWave(inputs.Waves[index].Shape, inputs.Waves[index].Motion)
#define WATER_SHORE_NOW shoreNow
#define WATER_SHORE_LAST shoreLast
)" + ShaderText("engine-water.glsl") +
			   ShaderText("engine-water-shore.glsl") + ShaderText("engine-noise.glsl") + R"(
// How far apart the corner that eight cells of noise share comes out in them. Each of the
// seven before it is read a thousandth short of its end, where that corner is all it has.
float NoiseGap(uint index) {
	vec3 corner = vec3(float(index % 64u), float(index / 64u) + 130.0, -20.0);
	float here = LookNoise(corner), gap = 0.0;
	// And it is that corner's hash. The two add up in another order, which the hash makes much of,
	// and next to 1 is 0.
	float off = abs(here - LookHash(corner));
	if (min(off, 1.0 - off) > 0.02) gap = 1.0;
	for (int side = 1; side < 8; side++) {
		vec3 before = vec3(ivec3(side, side >> 1, side >> 2) & 1) / 1024.0;
		gap = max(gap, abs(LookNoise(corner - before) - here));
	}
	return gap;
}

void main() {
	uint index = gl_GlobalInvocationID.x;
	vec2 rest = vec2(float(index % 64u), float(index / 64u)) * 16.25 - 511.875;
	if (inputs.Maps.z > 0.0) {
		WaterShore shore = WaterShore(inputs.Box.xy, ivec2(inputs.Maps.xy), inputs.Box.z,
			ivec2(inputs.Maps.zw), inputs.Box.w, inputs.Last.xy, greaterThan(inputs.Last.zw, vec2(0.5)), inputs.Setup.w);
		rest *= 0.125;
		WaterShoreSurface over = WaterShoreWaves(shore, rest, int(inputs.Setup.x), vec4(0.0), 0.0);
		if (!WaterOverShore(shore, rest)) over.Film = -1e9;
		results.Values[index].Offset = vec4(over.Wave.Offset, over.Wave.Crowding);
		results.Values[index].Normal = vec4(over.Wave.Normal, over.Film);
		results.Values[index].Velocity = vec4(over.Wave.Velocity, over.Broken);
		return;
	}
	WaterSurface surface = WaterWaves(rest, int(inputs.Setup.x), inputs.Setup.y, 0.0);
	results.Values[index].Offset = vec4(surface.Offset, surface.Crowding);
	results.Values[index].Normal = vec4(surface.Normal, WaterShoreFade(float(index) * 0.001, inputs.Setup.z));
	results.Values[index].Velocity = vec4(surface.Velocity, NoiseGap(index));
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
		info.num_samplers = 2;
		info.num_readwrite_storage_buffers = 1;
		info.num_uniform_buffers = 1;
		info.threadcount_x = 64;
		info.threadcount_y = info.threadcount_z = 1;
		return SDL_CreateGPUComputePipeline(device, &info);
	}

	// Fills `uniforms` with the waves of `set`.
	void PackWaves(ProbeUniforms &uniforms, const water::WaveSet &set) {
		uniforms.Setup.x = static_cast<float>(set.Count);
		uniforms.Setup.w = water::ShoreGathering(set);
		for (size_t index = 0; index < static_cast<size_t>(set.Count); index++) {
			const water::Wave &wave = set.Waves[index];
			uniforms.Waves[index] = {
				{wave.DirectionX, wave.DirectionZ, wave.WaveNumber, wave.Amplitude},
				{wave.Sharpness, wave.AngularFrequency, wave.Phase, wave.FacedPhase}
			};
		}
	}

	std::vector<ProbeRow> Probe(
		SDL_GPUDevice *device,
		SDL_GPUComputePipeline *pipeline,
		const ProbeUniforms &uniforms,
		SDL_GPUSampler *sampler,
		const std::array<SDL_GPUTexture *, 2> &shore
	) {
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
		const std::array<SDL_GPUTextureSamplerBinding, 2> images{{{shore[0], sampler}, {shore[1], sampler}}};
		SDL_BindGPUComputeSamplers(pass, 0, images.data(), 2);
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

	WaterResources resources;
	resources.Device = device;
	// Fills the images of what `field` has, one each time.
	uint64_t frame = 1;
	const auto upload = [&](const water::WaterField &field) {
		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command != nullptr);
		REQUIRE(resources.UploadShores(command, field, frame++));
		REQUIRE(SDL_SubmitGPUCommandBuffer(command));
	};
	upload({});
	const auto releaseSampler = [device](SDL_GPUSampler *made) { SDL_ReleaseGPUSampler(device, made); };
	const SDL_GPUSamplerCreateInfo nearest{};
	std::unique_ptr<SDL_GPUSampler, decltype(releaseSampler)> sampler(
		SDL_CreateGPUSampler(device, &nearest), releaseSampler
	);
	REQUIRE(sampler);
	std::array<SDL_GPUTexture *, 2> images{};
	CHECK(resources.ShoreRowOf({}, images).Maps.z == 0.0f);

	struct Sea {
		const char *Name;
		scene::WaterWaveModel Model;
		float Height, Length, Steepness, Wind;
		int32_t Count;
		double Seconds;
		float Share;
	};
	const auto apart = [](const glm::vec4 &a, const core::Vector3 &b) {
		return (core::Vector3{a.x, a.y, a.z} - b).Magnitude();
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
		uniforms.Setup = {0.0f, sea.Share, 3.0f, 0.0f};
		PackWaves(uniforms, set);
		const std::vector<ProbeRow> drawn = Probe(device, pipeline.get(), uniforms, sampler.get(), images);
		float offset = 0.0f, normal = 0.0f, velocity = 0.0f, crowding = 0.0f, fade = 0.0f, tallest = 0.0f,
			  noise = 0.0f;
		for (uint32_t index = 0; index < PLACES; index++) {
			const float x = static_cast<float>(index % 64) * 16.25f - 511.875f;
			const float z = static_cast<float>(index / 64) * 16.25f - 511.875f;
			const water::WavePoint point = water::EvaluateWaves(set, x, z, sea.Share);
			const ProbeRow &row = drawn[index];
			offset = std::max(offset, apart(row.Offset, point.Offset));
			normal = std::max(normal, apart(row.Normal, point.Normal));
			velocity = std::max(velocity, apart(row.Velocity, point.Velocity));
			crowding = std::max(crowding, std::fabs(row.Offset.w - point.Crowding));
			fade = std::max(
				fade, std::fabs(row.Normal.w - water::ShoreFadeAt(static_cast<float>(index) * 0.001f, 3.0f))
			);
			tallest = std::max(tallest, point.Offset.Y);
			noise = std::max(noise, row.Velocity.w);
		}
		INFO(
			"tallest " << tallest << " m; apart: offset " << offset << " m, normal " << normal
					   << ", velocity " << velocity << " m/s, crowding " << crowding << ", fade " << fade
					   << "; noise jumps by " << noise << " at the corner of a cell"
		);
		CHECK(offset < 0.001f);
		CHECK(normal < 0.001f);
		CHECK(velocity < 0.002f);
		CHECK(crowding < 0.001f);
		CHECK(fade < 0.0001f);
		// Any bit the cells differ in is a line in the foam sooner or later.
		CHECK(noise < 0.0001f);
		CHECK((sea.Model == scene::WaterWaveModel::Calm) == (tallest == 0.0f));
	}

	// The same over a round island with a cliff on one side, for a swell and for a sea of
	// the wind: each map alone, taking over from the open sea, and one from the other.
	constexpr int32_t CELLS = 110;
	constexpr float DEPTH = 12.0f;
	water::ShoreGround ground{CELLS, CELLS, 1.0f, DEPTH, {}};
	for (int32_t cell = 0; cell < CELLS * CELLS; cell++) {
		const float x = static_cast<float>(cell % CELLS) - 54.5f,
					z = static_cast<float>(cell / CELLS) - 54.5f;
		const float inland = 25.0f - std::hypot(x, z);
		// One half has a beach and the other a cliff in deep water.
		const float height = std::clamp(
			z > 0.0f		? inland * 0.2f
			: inland > 0.0f ? 8.0f
							: inland * 1.5f,
			-DEPTH,
			20.0f
		);
		ground.Steps.push_back(static_cast<uint16_t>((height + DEPTH) / scene::WATER_TILE_STEP));
	}
	struct Coast {
		water::WaveSet Set;
		std::shared_ptr<const water::ShoreMap> Map;
	};
	const auto coastOf = [&](scene::WaterWaveModel model, int32_t headings) {
		scene::WaterWaves settings;
		settings.Model = model;
		settings.Height = 1.2f;
		settings.Length = 30.0f;
		settings.WindSpeed = 9.0f;
		settings.Fetch = 40000.0f;
		water::WaveConditions conditions;
		conditions.Depth = DEPTH;
		conditions.Seconds = 731.25;
		// Waves so long that the box has room for them to turn toward the cliff.
		water::ShoreBake bake(ground, {20.0f, 1.2f, DEPTH, 0.0f, 25.0f, headings});
		while (!bake.Step(4096)) {}
		return Coast{water::MakeWaves(settings, conditions), bake.Map()};
	};
	const Coast swell = coastOf(scene::WaterWaveModel::Swell, 1);
	const Coast wind = coastOf(scene::WaterWaveModel::WindSea, water::SHORE_HEADINGS);
	const core::Vector3 corner{-55.0f, 0.0f, -55.0f};
	struct Change {
		const char *Name;
		const Coast *Now;
		std::shared_ptr<const water::ShoreMap> Last;
		float Share;
		core::Vector3 LastShift{};
	};
	for (const Change &change : {
			 Change{"swell", &swell, nullptr, 1.0f},
			 Change{"wind", &wind, nullptr, 1.0f},
			 Change{"open sea to wind", &wind, nullptr, 0.3f},
			 Change{"wind to swell", &swell, wind.Map, 0.6f},
			 // As of a box that moved along: each map has a strip of its own on two sides.
			 Change{"from another place", &wind, swell.Map, 0.45f, {16.0f, 0.0f, -8.0f}},
		 }) {
		INFO(change.Name);
		const water::ShoreView view{corner, change.Now->Map, change.Last, change.Share, change.LastShift};
		water::WaterField field;
		field.Bodies.emplace_back().Shore = view;
		// Until its images are all there a map is not drawn with.
		if (&swell == change.Now && change.Last == nullptr) {
			upload(field);
			CHECK(resources.ShoreRowOf(view, images).Maps.z == 0.0f);
		}
		for (int image = 0; image < 10; image++)
			upload(field);
		ProbeUniforms uniforms;
		uniforms.Shore = resources.ShoreRowOf(view, images);
		REQUIRE(uniforms.Shore.Maps.z == static_cast<float>(change.Now->Map->Ways.size()));
		PackWaves(uniforms, change.Now->Set);
		const std::vector<ProbeRow> drawn = Probe(device, pipeline.get(), uniforms, sampler.get(), images);
		float offset = 0.0f, normal = 0.0f, velocity = 0.0f, film = 0.0f, other = 0.0f;
		int wet = 0, dry = 0, walled = 0;
		for (uint32_t index = 0; index < PLACES; index++) {
			const float x = (static_cast<float>(index % 64) * 16.25f - 511.875f) * 0.125f;
			const float z = (static_cast<float>(index / 64) * 16.25f - 511.875f) * 0.125f;
			const ProbeRow &row = drawn[index];
			REQUIRE(water::OverShore(view, x, z) == (row.Normal.w > -1.0e8f));
			if (!water::OverShore(view, x, z)) continue;
			const water::ShorePoint point = water::EvaluateShore(view, change.Now->Set, x, z);
			(point.Film > 0.0f ? wet : dry)++;
			walled += change.Now->Map->WallAt(x - corner.X, z - corner.Z).Share > 0.3f;
			offset = std::max(offset, apart(row.Offset, point.Offset));
			normal = std::max(normal, apart(row.Normal, point.Normal));
			velocity = std::max(velocity, apart(row.Velocity, point.Velocity));
			film = std::max(film, std::fabs(row.Normal.w - point.Film));
			other = std::max(other, std::fabs(row.Velocity.w - point.Broken));
			other = std::max(other, std::fabs(row.Offset.w - point.Crowding));
		}
		INFO(
			"apart: offset " << offset << " m, normal " << normal << ", velocity " << velocity
							 << " m/s, film " << film << " m, broken or crowding " << other
		);
		CHECK(wet > 1000);
		CHECK(walled > 100);
		// Land stands from the first of a change, also of one from the open sea.
		CHECK(dry > 300);
		CHECK(offset < 0.002f);
		CHECK(film < 0.002f);
		CHECK(normal < 0.01f);
		CHECK(velocity < 0.02f);
		CHECK(other < 0.01f);
	}
}
