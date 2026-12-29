#include "weather/WeatherGpu.hpp"

#include "../RenderFixture.hpp"
#include "RendererTestHooks.hpp"
#include "resources/BuiltInShaders.hpp"
#include "resources/ShaderBinary.hpp"
#include "weather/WeatherAssembly.hpp"
#include "weather/WeatherVortexGpu.hpp"

#include <engine/graph/PipelineDocument.hpp>
#include <engine/msl/Translate.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/weather/Clock.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/packing.hpp>

#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.weathergpu")
TEST_DEPENDS("engine.weather.weather")

namespace {
	using namespace engine;
	using namespace engine::render;

	SDL_GPUComputePipeline *RuntimeWeatherOraclePipeline(
		SDL_GPUDevice *device, std::string_view source, std::string_view label, uint32_t uniformBuffers = 0
	) {
		const auto formats = SDL_GetGPUShaderFormats(device);
		if (!(formats & (SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL)))
			SKIP("weather kernel oracles require SPIR-V or runtime-translated MSL");
		ShaderCompiler compiler;
		const auto compiled = compiler.Compile(source, ShaderStage::Compute, label);
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		SDL_GPUComputePipelineCreateInfo info{};
		std::string metalSource;
		if (formats & SDL_GPU_SHADERFORMAT_SPIRV) {
			info.code = reinterpret_cast<const Uint8 *>(compiled.SpirV.data());
			info.code_size = compiled.SpirV.size() * sizeof(uint32_t);
			info.entrypoint = "main";
			info.format = SDL_GPU_SHADERFORMAT_SPIRV;
		} else {
			auto translated = msl::Translate(compiled.SpirV);
			INFO(translated.Error);
			REQUIRE_FALSE(translated.Failed);
			metalSource = std::move(translated.Source);
			info.code = reinterpret_cast<const Uint8 *>(metalSource.data());
			info.code_size = metalSource.size();
			info.entrypoint = msl::ENTRY_POINT;
			info.format = SDL_GPU_SHADERFORMAT_MSL;
		}
		info.num_readwrite_storage_buffers = 1;
		info.num_uniform_buffers = uniformBuffers;
		info.threadcount_x = 64;
		info.threadcount_y = info.threadcount_z = 1;
		return SDL_CreateGPUComputePipeline(device, &info);
	}

	SDL_GPUComputePipeline *FieldPipeline(SDL_GPUDevice *device) {
		const auto binary = ShaderBinaryFor(device);
		const std::vector<uint8_t> bytes = BuiltInShaderCode("weather-generate.comp");
		REQUIRE(!bytes.empty());
		SDL_GPUComputePipelineCreateInfo info{};
		info.code = bytes.data();
		info.code_size = bytes.size();
		info.entrypoint = binary.EntryPoint;
		info.format = binary.Format;
		info.num_readonly_storage_buffers = 2;
		info.num_readwrite_storage_buffers = 1;
		info.num_uniform_buffers = 1;
		info.threadcount_x = 64;
		info.threadcount_y = 1;
		info.threadcount_z = 1;
		return SDL_CreateGPUComputePipeline(device, &info);
	}

	std::vector<std::array<uint32_t, 2>>
	Download(SDL_GPUDevice *device, SDL_GPUBuffer *cells, uint32_t count) {
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = count * 8;
		const auto release = [device](SDL_GPUTransferBuffer *buffer) {
			gpu::ReleaseTransferBuffer(device, buffer);
		};
		std::unique_ptr<SDL_GPUTransferBuffer, decltype(release)> transfer(
			gpu::CreateTransferBuffer(device, &info), release
		);
		REQUIRE(transfer);
		auto *command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command);
		auto *copy = SDL_BeginGPUCopyPass(command);
		REQUIRE(copy);
		SDL_GPUBufferRegion region{cells, 0, info.size};
		SDL_GPUTransferBufferLocation location{transfer.get(), 0};
		SDL_DownloadFromGPUBuffer(copy, &region, &location);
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
		const void *mapped = SDL_MapGPUTransferBuffer(device, transfer.get(), false);
		REQUIRE(mapped);
		std::vector<std::array<uint32_t, 2>> result(count);
		std::memcpy(result.data(), mapped, info.size);
		SDL_UnmapGPUTransferBuffer(device, transfer.get());
		return result;
	}

	// These graph resources must remain live through the fixture's final output node.
	test::CapturedImage CaptureHalfResource(
		Renderer &renderer, core::Name resource, size_t slot, uint32_t width, uint32_t height
	) {
		auto *device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device);
		auto *texture = static_cast<SDL_GPUTexture *>(renderer.ResourceTexture(resource, slot));
		REQUIRE(device);
		REQUIRE(texture);
		REQUIRE(width > 0);
		REQUIRE(height > 0);
		const uint32_t rowBytes = (width * 8 + 255) / 256 * 256;
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = rowBytes * height;
		const auto releaseTransfer = [device](SDL_GPUTransferBuffer *buffer) {
			gpu::ReleaseTransferBuffer(device, buffer);
		};
		std::unique_ptr<SDL_GPUTransferBuffer, decltype(releaseTransfer)> transfer(
			gpu::CreateTransferBuffer(device, &info), releaseTransfer
		);
		REQUIRE(transfer);
		auto *command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command);
		auto *copy = SDL_BeginGPUCopyPass(command);
		REQUIRE(copy);
		SDL_GPUTextureRegion source{};
		source.texture = texture;
		source.w = width;
		source.h = height;
		source.d = 1;
		SDL_GPUTextureTransferInfo destination{};
		destination.transfer_buffer = transfer.get();
		destination.pixels_per_row = rowBytes / 8;
		destination.rows_per_layer = height;
		SDL_DownloadFromGPUTexture(copy, &source, &destination);
		SDL_EndGPUCopyPass(copy);
		const auto releaseFence = [device](SDL_GPUFence *fence) { SDL_ReleaseGPUFence(device, fence); };
		std::unique_ptr<SDL_GPUFence, decltype(releaseFence)> fence(
			SDL_SubmitGPUCommandBufferAndAcquireFence(command), releaseFence
		);
		REQUIRE(fence);
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (!SDL_QueryGPUFence(device, fence.get()) && std::chrono::steady_clock::now() < deadline)
			SDL_Delay(1);
		INFO("half-float capture timeout for " << resource.Text());
		REQUIRE(SDL_QueryGPUFence(device, fence.get()));
		const auto *mapped =
			static_cast<const uint32_t *>(SDL_MapGPUTransferBuffer(device, transfer.get(), false));
		REQUIRE(mapped);
		test::CapturedImage image;
		image.Width = width;
		image.Height = height;
		image.Format = test::ImageFormat::Rgba32Float;
		image.RowStrideBytes = width * sizeof(float) * 4;
		image.Bytes.resize(image.RowStrideBytes * height);
		for (uint32_t y = 0; y < height; ++y)
			for (uint32_t x = 0; x < width; ++x) {
				const size_t offset = y * (rowBytes / 4) + x * 2;
				const auto redGreen = glm::unpackHalf2x16(mapped[offset]);
				const auto blueAlpha = glm::unpackHalf2x16(mapped[offset + 1]);
				const std::array<float, 4> pixel{redGreen.x, redGreen.y, blueAlpha.x, blueAlpha.y};
				std::memcpy(
					image.Bytes.data() + y * image.RowStrideBytes + x * sizeof(pixel),
					pixel.data(),
					sizeof(pixel)
				);
			}
		SDL_UnmapGPUTransferBuffer(device, transfer.get());
		return image;
	}
}

TEST_CASE("cloud rays fit a fixed budget on large windows", "[render][weather]") {
	using engine::render::WeatherRayExtent;
	// Within the budget the whole half-resolution target is marched.
	CHECK(WeatherRayExtent(640, 360) == glm::uvec2(640, 360));
	CHECK(WeatherRayExtent(100, 50) == glm::uvec2(100, 50));
	// Past it, the same aspect at no more than the budget's rays.
	const glm::uvec2 large = WeatherRayExtent(1280, 720);
	CHECK(large == glm::uvec2(640, 360));
	const glm::uvec2 tall = WeatherRayExtent(1000, 3000);
	CHECK(uint64_t(tall.x) * tall.y <= engine::render::WEATHER_RAY_BUDGET);
	CHECK(float(tall.y) / float(tall.x) == Catch::Approx(3.0f).epsilon(0.01));
}

TEST_CASE(
	"the fine cloud level sits on the layer around the eye, inside the coarse bake", "[render][weather]"
) {
	using engine::render::WeatherBake;
	engine::render::WeatherRayUniforms rays;
	// A 64 m cell, a layer from 960 to 1600 m, a 32 km band, the eye far off centre.
	rays.Minimum = {-16000, 960, -16000, 64};
	rays.Maximum = {16000, 1600, 16000, 0};
	rays.Eye = {5000, 2100, -3000, 0};
	engine::render::PlanWeatherBake(rays);
	REQUIRE(rays.BakeVoxels.w == 1.0f);
	REQUIRE(rays.DetailVoxels[0].w == 1.0f);
	const float voxel = rays.DetailOrigin[0].w;
	CHECK(voxel == Catch::Approx(64.0f / WeatherBake::DETAIL_PER_CELL));
	const glm::vec3 low = glm::vec3(rays.DetailOrigin[0]) * voxel;
	const glm::vec3 high = (glm::vec3(rays.DetailOrigin[0]) + glm::vec3(rays.DetailVoxels[0])) * voxel;
	// Centred on the eye horizontally, spanning the whole layer vertically.
	CHECK(low.x < 5000.0f);
	CHECK(high.x > 5000.0f);
	CHECK(low.z < -3000.0f);
	CHECK(high.z > -3000.0f);
	CHECK(low.y <= 960.0f);
	CHECK(high.y >= 1600.0f);
	CHECK(glm::all(glm::lessThanEqual(glm::uvec3(rays.DetailVoxels[0]), WeatherBake::DETAIL_CAPACITY)));
	// Every fine voxel has coarse data under it.
	const glm::vec3 coarseLow = glm::vec3(rays.BakeOrigin) * rays.BakeOrigin.w;
	const glm::vec3 coarseHigh =
		(glm::vec3(rays.BakeOrigin) + glm::vec3(rays.BakeVoxels) - 1.0f) * rays.BakeOrigin.w;
	CHECK(glm::all(glm::greaterThanEqual(low, coarseLow)));
	CHECK(glm::all(glm::lessThanEqual(high - voxel, coarseHigh)));
	// Level 1 doubles the voxel, and its span, around the same eye.
	REQUIRE(rays.DetailVoxels[1].w == 1.0f);
	CHECK(rays.DetailOrigin[1].w == Catch::Approx(2.0f * voxel));
	const float outerLow = rays.DetailOrigin[1].x * rays.DetailOrigin[1].w;
	const float outerHigh = (rays.DetailOrigin[1].x + rays.DetailVoxels[1].x) * rays.DetailOrigin[1].w;
	CHECK(outerLow < low.x);
	CHECK(outerHigh > high.x);
	// The last level is one voxel per canonical cell.
	REQUIRE(rays.DetailVoxels[2].w == 1.0f);
	CHECK(rays.DetailOrigin[2].w == Catch::Approx(64.0f));
}

TEST_CASE("the cloud bake holds the whole height of any layer", "[render][weather]") {
	using engine::render::WeatherBake;
	struct Layer {
		float Bottom, Top, Cell;
		// The cells one row of the bake takes.
		float RowCells;
	};
	// A cumulus layer, a storm, the default layer, the tallest one with a row to
	// each cell, one cell more, a storm ten kilometres tall, and the limits.
	for (const Layer layer :
		 {Layer{960, 1600, 64, 1},
		  Layer{896, 1920, 64, 1},
		  Layer{1000, 2600, 64, 1},
		  Layer{0, 59 * 64, 64, 1},
		  Layer{0, 60 * 64, 64, 2},
		  Layer{1000, 11000, 64, 3},
		  Layer{-32768, 32768, 64, 18},
		  Layer{0, 1, 1, 1}}) {
		for (const float eye : {layer.Bottom - 500, (layer.Bottom + layer.Top) / 2, layer.Top + 500}) {
			INFO("layer " << layer.Bottom << " to " << layer.Top << " m, eye at " << eye << " m");
			engine::render::WeatherRayUniforms rays;
			rays.Minimum = {-16000, layer.Bottom, -16000, layer.Cell};
			rays.Maximum = {16000, layer.Top, 16000, 0};
			rays.Eye = {0, eye, 0, 0};
			engine::render::PlanWeatherBake(rays);
			CHECK(rays.BakeVoxels.w == layer.RowCells);
			CHECK(glm::all(glm::lessThanEqual(glm::uvec3(rays.BakeVoxels), WeatherBake::CAPACITY)));
			// Two rows past each end, for the cubic filter.
			const float row = layer.Cell * layer.RowCells;
			const float bottom = rays.BakeOrigin.y * layer.Cell;
			CHECK(bottom + 2 * row <= layer.Bottom);
			CHECK(bottom + (rays.BakeVoxels.y - 3) * row >= layer.Top);
			// Each finer level covers the layer, or as much as it can hold of the
			// part nearest the eye.
			for (size_t level = 0; level < WeatherBake::DETAIL_LEVELS; ++level) {
				REQUIRE(rays.DetailVoxels[level].w == 1.0f);
				const float voxel = rays.DetailOrigin[level].w;
				const float low = rays.DetailOrigin[level].y * voxel;
				const float high = low + rays.DetailVoxels[level].y * voxel;
				if (low > layer.Bottom || high < layer.Top)
					CHECK(rays.DetailVoxels[level].y == float(WeatherBake::DETAIL_CAPACITY.y));
				const float nearest = glm::clamp(eye, layer.Bottom, layer.Top);
				CHECK(low <= nearest);
				CHECK(high >= nearest);
			}
		}
	}
}

TEST_CASE("weather GPU layout bounds the whole authored field", "[render][weather]") {
	scene::WeatherCompute controls;
	const auto grid = WeatherGridOf(controls);
	REQUIRE(grid);
	CHECK(grid->CellCount <= WEATHER_MAX_CELLS);
	CHECK(grid->BrickCount <= WEATHER_MAX_BRICKS);
	CHECK(grid->Dimensions.x * grid->Stride * controls.CellSizeMetres >= controls.ExtentMetres.X);
	CHECK(grid->Dimensions.z * grid->Stride * controls.CellSizeMetres >= controls.ExtentMetres.Z);
	controls.MaximumResidentBricks = 1;
	const auto coarse = WeatherGridOf(controls);
	REQUIRE(coarse);
	CHECK(coarse->BrickCount == 1);
	CHECK(coarse->Stride > grid->Stride);
	controls.CellSizeMetres = 0;
	CHECK_FALSE(WeatherGridOf(controls));
}

TEST_CASE("weather field keys keep integral ticks and explicit canonical controls", "[render][weather]") {
	scene::WeatherCompute controls;
	const auto compiled = weather::Compile(controls);
	const auto grid = WeatherGridOf(controls);
	REQUIRE(compiled);
	REQUIRE(grid);
	const auto time =
		weather::ResolveTime(weather::InitialAnchor(compiled->Definition), (uint64_t{1} << 60) + 7);
	REQUIRE(time);
	const auto uniforms = WeatherUniformsOf(compiled->Definition, *time, *grid);
	CHECK(uniforms.Phase.x == uint32_t(time->PhaseTick));
	CHECK(uniforms.Phase.y == uint32_t(time->PhaseTick >> 32));
	CHECK(
		WeatherSignature(uniforms) == WeatherSignature(WeatherUniformsOf(compiled->Definition, *time, *grid))
	);
	auto changed = uniforms;
	++changed.Phase.x;
	CHECK(WeatherSignature(uniforms) != WeatherSignature(changed));
	changed = uniforms;
	++changed.Identity.x;
	CHECK(WeatherSignature(uniforms) != WeatherSignature(changed));
	auto fractionalTime = *time;
	fractionalTime.PhaseFractionQ16 = 12345;
	CHECK(
		WeatherSignature(WeatherUniformsOf(compiled->Definition, fractionalTime, *grid)) ==
		WeatherSignature(uniforms)
	);
}

TEST_CASE(
	"stateful physical identity ignores the timeline and separates providers and recipes", "[render][weather]"
) {
	{
		scene::WeatherCompute controls;
		controls.Mode = scene::WeatherMode::Stateful;
		controls.CellSizeMetres = 4;
		controls.ExtentMetres = {32, 32, 32};
		controls.BaseHeightMetres = 0;
		controls.ThicknessMetres = 32;
		const auto normal = WeatherSimulationGridOf(controls);
		REQUIRE(normal);
		controls.Paused = true;
		controls.TimeScale = .5f;
		const auto paused = WeatherSimulationGridOf(controls);
		REQUIRE(paused);
		CHECK(paused->Dimensions == normal->Dimensions);
		CHECK(paused->CellCount == normal->CellCount);
		CHECK(paused->Origin == normal->Origin);
	}
	scene::Environment environment;
	environment.Weather.Mode = scene::WeatherMode::Stateful;
	const auto originalLayer = environment.Weather.LayerName;
	const uint64_t original = WeatherPhysicalSignature(environment);
	environment.Weather.Paused = true;
	environment.Weather.TimeScale = .5f;
	CHECK(WeatherPhysicalSignature(environment) == original);
	environment.Weather.DefinitionRevision++;
	environment.Weather.WindMetresPerSecond = {17, -2, 3};
	environment.Weather.IceFraction = .75f;
	environment.Weather.FogStrength = .5f;
	environment.Weather.ExtentMetres.Y += 64;
	environment.CloudLayer.Density *= .5f;
	CHECK(WeatherPhysicalSignature(environment) == original);
	for (unsigned change = 0; change < 7; ++change) {
		auto physicalEdit = environment;
		if (change == 0) physicalEdit.Weather.TerrainRevision++;
		if (change == 1) physicalEdit.Weather.GroundVapourFluxKilogramsPerSquareMetreSecond = .001f;
		if (change == 2) physicalEdit.Weather.RainFallSpeedMetresPerSecond += 1;
		if (change == 3) physicalEdit.Weather.BoundaryX = scene::WeatherBoundary::Open;
		if (change == 4) physicalEdit.Weather.SoundingLevels = 2;
		if (change == 5) physicalEdit.Weather.FrontDropCelsius = 3;
		if (change == 6) physicalEdit.Weather.HailIntensity = .5f;
		CHECK(WeatherPhysicalSignature(physicalEdit) != original);
	}
	environment.Weather.Seed++;
	CHECK(WeatherPhysicalSignature(environment) != original);
	environment.Weather.Seed--;
	environment.Weather.LayerName = core::Name("another-layer");
	CHECK(WeatherPhysicalSignature(environment) != original);
	environment.Weather.LayerName = originalLayer;
	environment.CloudProvider.Id++;
	CHECK(WeatherPhysicalSignature(environment) != original);
}

TEST_CASE("cloud GPU lighting carries scene night and coloured sunlight", "[render][weather]") {
	scene::WorldLighting lighting;
	lighting.Direction = {0, -2, 0};
	lighting.Ambient = {.125f, .25f, .375f};
	lighting.OutdoorAmbient = {.25f, .5f, .75f};
	lighting.Direct = {1, .25f, 0};
	const auto day = WeatherLightingOf(lighting);
	CHECK(day.Direction == glm::vec4(0, -1, 0, 0));
	CHECK(day.Ambient == glm::vec4(.25f, .5f, .75f, 0));
	CHECK(day.Direct == glm::vec4(1, .25f, 0, 0));
	// Cloud that has dimmed the ambient below it is still lit by the whole sky.
	lighting.EnvironmentState.SkyAmbientAboveCloud = lighting.OutdoorAmbient;
	lighting.OutdoorAmbient = {};
	CHECK(WeatherLightingOf(lighting).Ambient == day.Ambient);
	lighting.EnvironmentState.SkyAmbientAboveCloud.reset();
	lighting.Ambient = {};
	lighting.OutdoorAmbient = {};
	lighting.Direct = {};
	lighting.Direction = {};
	const auto night = WeatherLightingOf(lighting);
	CHECK(night.Direct == glm::vec4(0));
	CHECK(night.Ambient == glm::vec4(0));
	CHECK(night.Direction == glm::vec4(0, -1, 0, 0));
}

// Sparse GPU dense pages and compact assembly words match canonical references.
// A sounding, storm cells, cold pools and a front packed into a layer a few cells deep.
static scene::WeatherCompute StormControls() {
	scene::WeatherCompute controls;
	controls.CellSizeMetres = 1;
	controls.ExtentMetres = {17, 17, 17};
	controls.BaseHeightMetres = 0;
	controls.ThicknessMetres = 17;
	controls.WindMetresPerSecond = {-12, 2, -7};
	controls.SoundingLevels = 4;
	controls.Levels[0] = {.AltitudeMetres = 0, .TemperatureCelsius = 12, .VapourMixingRatio = .02f};
	controls.Levels[0].WindMetresPerSecond = {-20, 0, 9};
	controls.Levels[1] = {.AltitudeMetres = 5, .TemperatureCelsius = 1, .VapourMixingRatio = .012f};
	controls.Levels[1].WindMetresPerSecond = {14, 3, -6};
	controls.Levels[2] = {.AltitudeMetres = 10, .TemperatureCelsius = -18, .VapourMixingRatio = .009f};
	controls.Levels[2].WindMetresPerSecond = {40, -2, 11};
	controls.Levels[3] = {.AltitudeMetres = 16, .TemperatureCelsius = -45, .VapourMixingRatio = .002f};
	controls.Levels[3].WindMetresPerSecond = {-3, 1, -50};
	controls.CellStrength = 1;
	controls.CellSpacingMetres = 16;
	controls.CellLifetimeSeconds = 60;
	controls.ColdPoolCelsius = 9;
	controls.ColdPoolDepthMetres = 8;
	controls.FrontDropCelsius = 7;
	controls.FrontHeadingDegrees = 215;
	controls.FrontOffsetMetres = -5;
	controls.FrontSpeedMetresPerSecond = 13;
	controls.FrontWidthMetres = 24;
	return controls;
}

static void CheckSparsePagesMatchCanonical(test::FixtureDevice &fixture) {
	auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	const auto releasePipeline = [device](SDL_GPUComputePipeline *pipeline) {
		SDL_ReleaseGPUComputePipeline(device, pipeline);
	};
	std::unique_ptr<SDL_GPUComputePipeline, decltype(releasePipeline)> pipeline(
		FieldPipeline(device), releasePipeline
	);
	REQUIRE(pipeline);
	scene::WeatherCompute controls;
	controls.CellSizeMetres = 1;
	controls.BaseHeightMetres = 0;
	controls.ThicknessMetres = 64;
	controls.ExtentMetres = {64, 64, 64};
	controls.Coverage = .9f;
	controls.VapourMixingRatio = .025f;
	const auto compiled = weather::Compile(controls);
	const auto grid = WeatherGridOf(controls);
	REQUIRE(compiled);
	REQUIRE(grid);
	const auto releaseBuffer = [device](SDL_GPUBuffer *buffer) { gpu::ReleaseBuffer(device, buffer); };
	SDL_GPUBufferCreateInfo info{};
	info.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
	info.size = 4096 + WEATHER_COMPRESSED_PAGE_BYTES;
	std::unique_ptr<SDL_GPUBuffer, decltype(releaseBuffer)> cells(
		gpu::CreateBuffer(device, &info), releaseBuffer
	);
	info.size = 32;
	std::unique_ptr<SDL_GPUBuffer, decltype(releaseBuffer)> pages(
		gpu::CreateBuffer(device, &info), releaseBuffer
	);
	REQUIRE(cells);
	REQUIRE(pages);
	const std::array<glm::ivec4, 2> descriptors{{{-8, 8, -8, 0}, {-16, 16, -16, 2 | 32 | (1024 << 7)}}};
	for (uint64_t tick : {uint64_t{0}, uint64_t{251}, (uint64_t{1} << 60) + 29}) {
		const auto time = weather::ResolveTime(weather::InitialAnchor(compiled->Definition), tick);
		REQUIRE(time);
		auto uniforms = WeatherUniformsOf(compiled->Definition, *time, *grid);
		uniforms.Grid = {8, 8, 8, 1024};
		uniforms.Origin.w = 0;
		uniforms.Bricks = {0, 0, 0, 2};
		auto *command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command);
		REQUIRE(RecordWeatherPages(device, command, pages.get(), descriptors));
		REQUIRE(RecordWeatherField(command, pipeline.get(), cells.get(), pages.get(), uniforms, 6144));
		REQUIRE(SDL_SubmitGPUCommandBuffer(command));
		const auto actual = Download(device, cells.get(), 768);
		for (uint32_t index = 0; index < 512; ++index) {
			const auto expected = weather::Evaluate(
				compiled->Definition,
				*time,
				{-8 + int32_t(index % 8), 8 + int32_t((index / 8) % 8), -8 + int32_t(index / 64)}
			);
			for (uint32_t lane = 0; lane < 8; ++lane)
				REQUIRE(((actual[index][lane / 4] >> (8 * (lane % 4))) & 255u) == expected.Codes[lane]);
		}
		for (uint32_t group = 0; group < 64; ++group) {
			std::array<weather::EncodedCell, 8> children{};
			for (uint32_t child = 0; child < 8; ++child)
				children[child] = weather::Evaluate(
					compiled->Definition,
					*time,
					{-16 + int32_t((group % 4) * 2 + (child & 1)) * 4,
					 16 + int32_t(((group / 4) % 4) * 2 + ((child >> 1) & 1)) * 4,
					 -16 + int32_t((group / 16) * 2 + ((child >> 2) & 1)) * 4}
				);
			const auto expected = PackWeatherAssembly(children);
			REQUIRE(expected);
			WeatherPackedAssembly packed;
			for (uint32_t word = 0; word < 8; ++word)
				packed.Words[word] = actual[512 + group * 4 + word / 2][word % 2];
			packed.Words[1] &= ~(1u << 23);
			CHECK(packed == *expected);
			REQUIRE(UnpackWeatherAssembly(packed));
		}
	}
}

// Weather GPU generated words agree with canonical CPU samples.
static void CheckGeneratedWordsMatchCanonical(test::FixtureDevice &fixture) {
	auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	const auto releasePipeline = [device](SDL_GPUComputePipeline *pipeline) {
		SDL_ReleaseGPUComputePipeline(device, pipeline);
	};
	std::unique_ptr<SDL_GPUComputePipeline, decltype(releasePipeline)> pipeline(
		FieldPipeline(device), releasePipeline
	);
	REQUIRE(pipeline);
	scene::WeatherCompute controls;
	controls.CellSizeMetres = 1;
	controls.ExtentMetres = {17, 17, 17};
	controls.BaseHeightMetres = -8;
	controls.ThicknessMetres = 17;
	controls.WindMetresPerSecond = {-12, 2, -7};
	controls.Coverage = .9f;
	controls.VapourMixingRatio = .025f;
	const auto compiled = weather::Compile(controls);
	const auto grid = WeatherGridOf(controls);
	REQUIRE(compiled);
	REQUIRE(grid);
	SDL_GPUBufferCreateInfo bufferInfo{};
	bufferInfo.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
	bufferInfo.size = grid->CellCount * 8;
	const auto releaseBuffer = [device](SDL_GPUBuffer *buffer) { gpu::ReleaseBuffer(device, buffer); };
	std::unique_ptr<SDL_GPUBuffer, decltype(releaseBuffer)> cells(
		gpu::CreateBuffer(device, &bufferInfo), releaseBuffer
	);
	REQUIRE(cells);
	SDL_GPUBufferCreateInfo pageInfo{};
	pageInfo.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
	pageInfo.size = 16;
	std::unique_ptr<SDL_GPUBuffer, decltype(releaseBuffer)> pages(
		gpu::CreateBuffer(device, &pageInfo), releaseBuffer
	);
	REQUIRE(pages);
	struct SampleCase {
		uint64_t Tick;
		uint32_t FeatureShift;
		weather::CellCoordinate Origin;
	};
	const uint32_t shift = compiled->Definition.FeatureShift;
	const auto origin = grid->Origin;
	const weather::CellCoordinate lowHigh{INT32_MIN, origin.Y, INT32_MAX - 16};
	const weather::CellCoordinate highLow{INT32_MAX - 16, origin.Y, INT32_MIN};
	for (const auto sample :
		 {SampleCase{0, shift, origin},
		  SampleCase{6, shift, origin},
		  SampleCase{7, shift, origin},
		  SampleCase{128, shift, origin},
		  SampleCase{249, shift, origin},
		  SampleCase{250, shift, origin},
		  SampleCase{251, shift, origin},
		  SampleCase{(uint64_t{1} << 60) + 29, shift, origin},
		  SampleCase{255, shift, origin},
		  SampleCase{256, shift, origin},
		  SampleCase{(uint64_t{1} << 40) - 1, shift, origin},
		  SampleCase{uint64_t{1} << 40, shift, origin},
		  SampleCase{(uint64_t{1} << 40) + 1, shift, origin},
		  SampleCase{std::numeric_limits<uint64_t>::max(), shift, origin},
		  SampleCase{(uint64_t{1} << 40) + 6, 0, lowHigh},
		  SampleCase{(uint64_t{1} << 40) + 7, 0, lowHigh},
		  SampleCase{(uint64_t{1} << 40) + 249, 10, highLow},
		  SampleCase{(uint64_t{1} << 40) + 250, 10, highLow}}) {
		const uint64_t tick = sample.Tick;
		auto definition = compiled->Definition;
		definition.FeatureShift = sample.FeatureShift;
		auto sampleGrid = *grid;
		sampleGrid.Origin = sample.Origin;
		const auto time = weather::ResolveTime(weather::InitialAnchor(compiled->Definition), tick);
		REQUIRE(time);
		auto *command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command);
		REQUIRE(RecordWeatherField(
			command,
			pipeline.get(),
			cells.get(),
			pages.get(),
			WeatherUniformsOf(definition, *time, sampleGrid)
		));
		REQUIRE(SDL_SubmitGPUCommandBuffer(command));
		const auto actual = Download(device, cells.get(), grid->CellCount);
		for (uint32_t index = 0; index < grid->CellCount; ++index) {
			const weather::CellCoordinate coordinate{
				sampleGrid.Origin.X + int32_t(index % grid->Dimensions.x) * int32_t(grid->Stride),
				sampleGrid.Origin.Y +
					int32_t((index / grid->Dimensions.x) % grid->Dimensions.y) * int32_t(grid->Stride),
				sampleGrid.Origin.Z +
					int32_t(index / (grid->Dimensions.x * grid->Dimensions.y)) * int32_t(grid->Stride)
			};
			const auto expected = weather::Evaluate(definition, *time, coordinate);
			for (uint32_t lane = 0; lane < 8; ++lane) {
				INFO(
					"tick=" << tick << " shift=" << sample.FeatureShift << " index=" << index
							<< " lane=" << lane
				);
				REQUIRE(((actual[index][lane / 4] >> (8 * (lane % 4))) & 255u) == expected.Codes[lane]);
			}
		}
	}

	// Each shaping control changes the generated words and still matches the CPU sample.
	const auto generate = [&](const scene::WeatherCompute &edited, uint64_t tick = 0, uint32_t stride = 1) {
		const auto editedCompiled = weather::Compile(edited);
		REQUIRE(editedCompiled);
		const auto time = weather::ResolveTime(weather::InitialAnchor(editedCompiled->Definition), tick);
		REQUIRE(time);
		auto editedGrid = WeatherGridOf(edited);
		REQUIRE(editedGrid);
		REQUIRE(editedGrid->CellCount == grid->CellCount);
		editedGrid->Stride = stride;
		auto *command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command);
		REQUIRE(RecordWeatherField(
			command,
			pipeline.get(),
			cells.get(),
			pages.get(),
			WeatherUniformsOf(editedCompiled->Definition, *time, *editedGrid)
		));
		REQUIRE(SDL_SubmitGPUCommandBuffer(command));
		const auto words = Download(device, cells.get(), grid->CellCount);
		for (uint32_t index = 0; index < grid->CellCount; ++index) {
			const weather::CellCoordinate coordinate{
				editedGrid->Origin.X + int32_t(index % grid->Dimensions.x) * int32_t(stride),
				editedGrid->Origin.Y +
					int32_t((index / grid->Dimensions.x) % grid->Dimensions.y) * int32_t(stride),
				editedGrid->Origin.Z +
					int32_t(index / (grid->Dimensions.x * grid->Dimensions.y)) * int32_t(stride)
			};
			const auto expected = weather::Evaluate(editedCompiled->Definition, *time, coordinate);
			for (uint32_t lane = 0; lane < 8; ++lane)
				REQUIRE(((words[index][lane / 4] >> (8 * (lane % 4))) & 255u) == expected.Codes[lane]);
		}
		return words;
	};
	const auto reference = generate(controls);
	const std::array<void (*)(scene::WeatherCompute &), 8> edits{
		[](scene::WeatherCompute &edited) { edited.VapourMixingRatio = .005f; },
		[](scene::WeatherCompute &edited) { edited.TemperatureVariationCelsius = 24; },
		[](scene::WeatherCompute &edited) { edited.PressureVariationHectopascals = 30; },
		[](scene::WeatherCompute &edited) { edited.TurbulenceMetresPerSecond = 14; },
		[](scene::WeatherCompute &edited) { edited.ShearMetresPerSecond = -20; },
		[](scene::WeatherCompute &edited) { edited.LiftMetresPerSecond = 12; },
		[](scene::WeatherCompute &edited) { edited.FeatureCells = 8; },
		[](scene::WeatherCompute &edited) { edited.GrowthRate = 1; }
	};
	for (size_t edit = 0; edit < edits.size(); ++edit) {
		INFO("edit=" << edit);
		auto edited = controls;
		edits[edit](edited);
		CHECK(generate(edited) != reference);
	}

	// Storm cells grow, rain and die on the GPU exactly as they do on the CPU, near and far.
	const auto storm = StormControls();
	REQUIRE(weather::Compile(storm)->Definition.LevelCount == 4);
	for (const uint32_t stride : {1u, 4u})
		for (const uint64_t tick :
			 {uint64_t{0},
			  uint64_t{255},
			  uint64_t{700},
			  uint64_t{1333},
			  uint64_t{2048},
			  (uint64_t{1} << 40) + 931,
			  UINT64_MAX}) {
			INFO("storm tick=" << tick << " stride=" << stride);
			(void)generate(storm, tick, stride);
		}
	for (const auto edit :
		 {+[](scene::WeatherCompute &edited) { edited.SoundingLevels = 0; },
		  +[](scene::WeatherCompute &edited) { edited.CellStrength = 0; },
		  +[](scene::WeatherCompute &edited) { edited.ColdPoolCelsius = 0; },
		  +[](scene::WeatherCompute &edited) { edited.FrontDropCelsius = -7; }}) {
		auto edited = storm;
		edit(edited);
		CHECK(generate(edited, 1333, 4) != generate(storm, 1333, 4));
	}
}

// A stale cloud shadow map waits one frame before it rebuilds.
static void CheckStaleShadowMapWaitsOneFrame(test::FixtureDevice &fixture) {
	using namespace engine;
	using namespace engine::render;
	const core::Name pipeline("weather.gpu.profiles");
	const core::Name boundary("weather-test-profiles");
	graph::PipelineDocument document = graph::DefaultPbrDocument();
	graph::NodeKindSpec spec;
	spec.Kind = boundary;
	spec.Scope = graph::NodeScope::Frame;
	spec.Queue = graph::ExecutionQueue::Cpu;
	spec.Category = graph::NodeCategory::Output;
	spec.Inputs.push_back({.Name = core::Name("tonemapped"), .Kind = graph::ResourceKind::Texture});
	REQUIRE(graph::RegisterNodeKind(std::move(spec)));
	REQUIRE(fixture.Render.InstallNodeHandler(boundary, [](const graph::RunContext &) { return true; }));
	document.Record(
		{.Kind = graph::EditKind::AddNode,
		 .Name = boundary,
		 .NodeKind = boundary,
		 .Scope = graph::NodeScope::Frame}
	);
	document.Record(
		{.Kind = graph::EditKind::Reads, .Target = core::Name("tonemapped"), .Key = core::Name("tonemapped")}
	);
	graph::RenderGraph graph;
	core::Name offender;
	REQUIRE(graph::Build(document, graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(fixture.Render.SetPipeline(pipeline, graph));
	constexpr uint32_t EXTENT = 65;
	SceneTarget target{EXTENT, EXTENT};
	View view;
	view.World = 774;
	view.WorldName = core::Name("weather.gpu.profiles.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {.1f, .1f, .1f};
	view.Lighting.Direct = {1, 1, 1};
	view.Lighting.FogStart = 1000;
	view.Lighting.FogEnd = 1001;
	auto &environment = view.Lighting.EnvironmentState;
	environment.HasClouds = true;
	environment.HasWeatherCompute = true;
	environment.CloudLayer.Colour = {1, 1, 1};
	environment.CloudLayer.Density = .4f;
	environment.Weather.CellSizeMetres = 1;
	environment.Weather.ExtentMetres = {16, 16, 16};
	environment.Weather.BaseHeightMetres = -8;
	environment.Weather.ThicknessMetres = 16;
	environment.Weather.Coverage = .6f;
	environment.Weather.VapourMixingRatio = .029f;
	environment.Weather.BaseTemperatureCelsius = -50;
	environment.Weather.FeatureCells = 8;
	environment.Weather.WindMetresPerSecond = {};
	environment.Weather.Seed = 17;
	// A shadow range near the layer's size, so the cloud shadow map resolves
	// this 16 metre layer instead of spreading it over one texel.
	environment.Weather.ShadowDistanceMetres = 32;
	view.Camera.FarPlane = 64;
	view.CameraFrame = core::CFrame::LookAt({0, -14, 10}, {0, 0, -6});
	OverlayImage overlay;
	RenderCounterReader work(fixture.Render);
	// Every frame is a millisecond, so an LOD transition (half a second) lasts for
	// the whole check.
	struct LiveClock {
		~LiveClock() {
			test_support::WeatherPresentationClock.Disarm();
		}
	} live;
	int64_t frames = 0;
	const auto render = [&] {
		test_support::WeatherPresentationClock.Arm(++frames * 1'000'000);
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
	};
	// Build the map and let it become ready.
	for (int frame = 0; frame < 4; ++frame)
		render();
	const uint64_t rebuilds = work[RenderCounter::WeatherShadowRebuilds];
	const uint64_t staggered = work[RenderCounter::WeatherShadowStaggered];

	// The clouds change: the frame that made the map stale keeps the ready one.
	environment.CloudLayer.Density = .45f;
	render();
	CHECK(work[RenderCounter::WeatherShadowStaggered] == staggered + 1);
	CHECK(work[RenderCounter::WeatherShadowRebuilds] == rebuilds);

	// The next frame rebuilds, even though nothing new went stale.
	render();
	CHECK(work[RenderCounter::WeatherShadowRebuilds] == rebuilds + 1);
	CHECK(work[RenderCounter::WeatherShadowStaggered] == staggered + 1);

	// Cover eased by a fraction of a percent keeps the map until the next motion step.
	environment.CloudLayer.Density = .451f;
	render();
	render();
	CHECK(work[RenderCounter::WeatherShadowRebuilds] == rebuilds + 1);
	CHECK(work[RenderCounter::WeatherShadowStaggered] == staggered + 1);

	// The same weather tick marches again from the density it already baked, once
	// the pages have stopped changing. Weather moves by its tick, so an LOD
	// transition that a frame moved on bakes nothing.
	for (int frame = 0; frame < 96; ++frame)
		render();
	REQUIRE(work[RenderCounter::WeatherUnsettledGenerations] > 0);
	const uint64_t marches = work[RenderCounter::WeatherRayDispatches];
	const uint64_t bakes = work[RenderCounter::WeatherBakeDispatches];
	const uint64_t details = work[RenderCounter::WeatherDetailDispatches];
	render();
	CHECK(work[RenderCounter::WeatherRayDispatches] == marches + 1);
	CHECK(work[RenderCounter::WeatherBakeDispatches] == bakes);
	CHECK(work[RenderCounter::WeatherDetailDispatches] == details);
	// A new look reshapes the clipmap levels from the same coarse bake.
	environment.CloudVolume.Detail *= 2.0f;
	render();
	CHECK(work[RenderCounter::WeatherBakeDispatches] == bakes);
	CHECK(work[RenderCounter::WeatherDetailDispatches] > details);
	environment.CloudVolume.Detail *= 0.5f;
}

// Each cloud preset draws its own body profile.
static void CheckCloudPresetProfiles(test::FixtureDevice &fixture) {
	using namespace engine;
	using namespace engine::render;
	const core::Name pipeline("weather.gpu.profiles");
	const core::Name boundary("weather-test-profiles");
	graph::PipelineDocument document = graph::DefaultPbrDocument();
	graph::NodeKindSpec spec;
	spec.Kind = boundary;
	spec.Scope = graph::NodeScope::Frame;
	spec.Queue = graph::ExecutionQueue::Cpu;
	spec.Category = graph::NodeCategory::Output;
	spec.Inputs.push_back({.Name = core::Name("tonemapped"), .Kind = graph::ResourceKind::Texture});
	REQUIRE(graph::RegisterNodeKind(std::move(spec)));
	REQUIRE(fixture.Render.InstallNodeHandler(boundary, [](const graph::RunContext &) { return true; }));
	document.Record(
		{.Kind = graph::EditKind::AddNode,
		 .Name = boundary,
		 .NodeKind = boundary,
		 .Scope = graph::NodeScope::Frame}
	);
	document.Record(
		{.Kind = graph::EditKind::Reads, .Target = core::Name("tonemapped"), .Key = core::Name("tonemapped")}
	);
	graph::RenderGraph graph;
	core::Name offender;
	REQUIRE(graph::Build(document, graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(fixture.Render.SetPipeline(pipeline, graph));
	constexpr uint32_t EXTENT = 65;
	SceneTarget target{EXTENT, EXTENT};
	View view;
	// The same world and pipeline name as the stale shadow check before it:
	// reinstalling the pipeline must drop that world's weather state, not
	// hand this view the old pipeline's freed field and shadow resources.
	view.World = 774;
	view.WorldName = core::Name("weather.gpu.presets.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {.1f, .1f, .1f};
	view.Lighting.Direct = {1, 1, 1};
	view.Lighting.FogStart = 1000;
	view.Lighting.FogEnd = 1001;
	auto &environment = view.Lighting.EnvironmentState;
	environment.HasClouds = true;
	environment.HasWeatherCompute = true;
	environment.CloudLayer.Colour = {1, 1, 1};
	environment.CloudLayer.Density = .4f;
	environment.Weather.CellSizeMetres = 1;
	environment.Weather.ExtentMetres = {16, 16, 16};
	environment.Weather.BaseHeightMetres = -8;
	environment.Weather.ThicknessMetres = 16;
	environment.Weather.Coverage = .6f;
	environment.Weather.VapourMixingRatio = .029f;
	environment.Weather.BaseTemperatureCelsius = -50;
	environment.Weather.FeatureCells = 8;
	environment.Weather.WindMetresPerSecond = {};
	environment.Weather.Seed = 17;
	// A shadow range near the layer's size, so the cloud shadow map resolves
	// this 16 metre layer instead of spreading it over one texel.
	environment.Weather.ShadowDistanceMetres = 32;
	view.Camera.FarPlane = 64;
	// Below the layer and looking obliquely up through it, so every height
	// band of every profile is crossed by some ray.
	view.CameraFrame = core::CFrame::LookAt({0, -14, 10}, {0, 0, -6});
	OverlayImage overlay;
	std::vector<test::CapturedImage> images;
	for (const scene::CloudComputeShader preset :
		 {scene::CloudComputeShader::Cumulus,
		  scene::CloudComputeShader::Stratus,
		  scene::CloudComputeShader::Storm,
		  scene::CloudComputeShader::Voxel}) {
		environment.CloudVolume.Shader = preset;
		// One frame: a preset switch resets temporal history, so nothing of
		// the previous preset is blended in.
		const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(frame.Submitted);
		CHECK(frame.Ran(core::Name("weather-integrate")));
		images.push_back(
			test::CaptureResource(
				fixture.Render,
				core::Name("tonemapped"),
				view.Slot,
				EXTENT,
				EXTENT,
				test::ImageFormat::Rgba8Unorm
			)
		);
		if (const char *directory = std::getenv("MONO_WEATHER_PROFILE_PREVIEW"))
			test::WriteImagePreview(
				std::filesystem::path(directory) / (std::string(scene::Describe(preset)) + ".ppm"),
				images.back().View(),
				4
			);
	}
	for (size_t first = 0; first < images.size(); ++first)
		for (size_t second = first + 1; second < images.size(); ++second) {
			INFO("presets " << first << " and " << second);
			CHECK(
				test::CompareImages(images[first].View(), images[second].View()).MismatchedPixels >
				EXTENT * EXTENT / 20
			);
		}

	// No ray ends early inside a cloud: that draws a lone pixel darker than all its neighbours.
	for (const auto &image : images) {
		const auto red = [&](uint32_t x, uint32_t y) {
			return std::to_integer<int>(image.Bytes[y * image.RowStrideBytes + x * 4]);
		};
		uint32_t holes = 0;
		for (uint32_t y = 1; y + 1 < EXTENT; ++y)
			for (uint32_t x = 1; x + 1 < EXTENT; ++x)
				holes +=
					std::min({red(x - 1, y), red(x + 1, y), red(x, y - 1), red(x, y + 1)}) - red(x, y) > 4;
		INFO("preset " << &image - images.data());
		CHECK(holes == 0);
	}

	// Each sample is lit by the sun transmittance the cloud shadow map cached:
	// with that map switched off the same Cumulus body is lit differently.
	REQUIRE(environment.Weather.ShadowsEnabled);
	environment.CloudVolume.Shader = scene::CloudComputeShader::Cumulus;
	environment.Weather.ShadowsEnabled = false;
	REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
	const auto unshadowed = test::CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, test::ImageFormat::Rgba8Unorm
	);
	CHECK(test::CompareImages(images[0].View(), unshadowed.View()).MismatchedPixels > EXTENT * EXTENT / 20);
	environment.Weather.ShadowsEnabled = true;

	// A content hook that paints the cloud blue, as the shader library builds it.
	const auto hook = AssembleShader(
		"weather.blue", "vec4 Content(ContentInput i) { return vec4(0.0, 0.0, 1.0, i.Colour.a); }\n", {}
	);
	REQUIRE(hook.Error.empty());
	ShaderCompiler compiler;
	std::vector<std::vector<uint32_t>> words;
	for (size_t index = 0; index < hook.ContentPrograms.size(); ++index) {
		const auto compiled = compiler.Compile(
			hook.ContentPrograms[index],
			IsContentCompute(index) ? ShaderStage::Compute : ShaderStage::Fragment,
			"weather.blue"
		);
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		words.push_back(compiled.SpirV);
	}
	std::array<std::span<const uint32_t>, CONTENT_PROGRAM_COUNT> programs{};
	for (size_t index = 0; index < programs.size(); ++index)
		programs[index] = words[index];
	REQUIRE(fixture.Render.AddContentShader(core::Name("weather.blue"), programs));

	// Every control of the drawing cloud reshapes, regrades or reshades the drawn body.
	const scene::CloudCompute volume = environment.CloudVolume;
	const scene::Clouds layer = environment.CloudLayer;
	const std::pair<const char *, std::function<void()>> controls[]{
		{"CellSize", [&] { environment.CloudVolume.CellSize = volume.CellSize * 3; }},
		{"Detail", [&] { environment.CloudVolume.Detail = 0; }},
		{"Height", [&] { environment.CloudVolume.Height = volume.Height * 2; }},
		{"Thickness", [&] { environment.CloudVolume.Thickness = volume.Thickness * 2; }},
		{"Seed", [&] { environment.CloudVolume.Seed = volume.Seed + 41; }},
		{"Wind",
		 [&] {
			 environment.CloudLayer.WindSpeed = 3;
			 environment.CloudTime = 1;
		 }},
		{"Effect", [&] { environment.CloudEffect = scene::SurfaceEffect::NightVision; }},
		{"Shader", [&] { environment.CloudShader = core::Name("weather.blue"); }},
	};
	for (const auto &[name, apply] : controls) {
		INFO("control " << name);
		environment.CloudVolume = volume;
		environment.CloudLayer = layer;
		environment.CloudTime = 0;
		environment.CloudEffect = scene::SurfaceEffect::None;
		environment.CloudShader = {};
		apply();
		// A preset round trip resets temporal history, so only this look draws.
		environment.CloudVolume.Shader = scene::CloudComputeShader::Stratus;
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
		environment.CloudVolume.Shader = scene::CloudComputeShader::Cumulus;
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
		const auto changed = test::CaptureResource(
			fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, test::ImageFormat::Rgba8Unorm
		);
		CHECK(test::CompareImages(images[0].View(), changed.View()).MismatchedPixels > EXTENT * EXTENT / 50);
	}
}

TEST_CASE("a cloud's look over weather is relative to the default cloud", "[render][weather]") {
	using namespace engine;
	using namespace engine::render;
	scene::Environment environment;
	scene::WeatherCompute controls;
	controls.CellSizeMetres = 50;
	controls.BaseHeightMetres = 1000;
	controls.ThicknessMetres = 2000;
	environment.CloudLayer.WindSpeed = 0;

	// The default cloud draws the field as it is.
	const WeatherLook unchanged = WeatherLookOf(environment, controls);
	CHECK(unchanged.Vertical.x == Catch::Approx(1));
	CHECK(unchanged.Vertical.y == Catch::Approx(0).margin(.01));
	CHECK(unchanged.Vertical.z == Catch::Approx(1000));
	CHECK(unchanged.Vertical.w == Catch::Approx(3000));
	CHECK(unchanged.Texture.x == Catch::Approx(1));
	CHECK(unchanged.Texture.y == Catch::Approx(1));
	CHECK(unchanged.Texture.z == 0);
	CHECK(unchanged.Texture.w == 0);
	CHECK(unchanged.SeedKey == 0);

	// Twice the height and thickness draw the layer from 2000 to 6000 metres,
	// which reads the canonical layer from 1000 to 3000.
	environment.CloudVolume.Height *= 2;
	environment.CloudVolume.Thickness *= 2;
	environment.CloudVolume.CellSize *= 3;
	environment.CloudVolume.Detail = 0;
	environment.CloudVolume.Seed = 9;
	environment.CloudVolume.Shader = scene::CloudComputeShader::Storm;
	const WeatherLook look = WeatherLookOf(environment, controls);
	CHECK(look.Vertical.z == Catch::Approx(2000));
	CHECK(look.Vertical.w == Catch::Approx(6000));
	CHECK(look.Canonical(2000) == Catch::Approx(1000));
	CHECK(look.Canonical(6000) == Catch::Approx(3000));
	CHECK(look.Texture.x == Catch::Approx(3));
	CHECK(look.Texture.y == 0);
	CHECK(look.SeedKey != 0);
	CHECK(look.Profile == uint32_t(scene::CloudComputeShader::Storm));

	// The cloud's wind drifts the texture, wrapped where the texture repeats.
	environment.CloudLayer.WindSpeed = 10;
	environment.CloudLayer.WindDirection = {0, 2};
	environment.CloudTime = 5;
	const WeatherLook drifting = WeatherLookOf(environment, controls);
	CHECK(drifting.Texture.z == Catch::Approx(0));
	CHECK(drifting.Texture.w == Catch::Approx(50));
	const double wrap = 1024.0 * 840.0 * 0.05 * 50 * 3;
	environment.CloudTime = 5 + wrap / 10;
	CHECK(WeatherLookOf(environment, controls).Texture.w == Catch::Approx(50).margin(.01));
}

// Weather GPU world rays clip outside the layer and retain same-tick cells. With diagnostics the
// pipeline also pins the half-float sky and cloud products so they can be read back.
static void CheckWorldRaysClip(test::FixtureDevice &fixture, bool captureDiagnostics) {
	using namespace engine;
	using namespace engine::render;
	INFO("pinned half-float diagnostics=" << captureDiagnostics);
	const core::Name pipeline(captureDiagnostics ? "weather.gpu.diagnostic" : "weather.gpu.capture");
	const core::Name boundary(captureDiagnostics ? "weather-test-diagnostic" : "weather-test-output");
	graph::PipelineDocument document = graph::DefaultPbrDocument();
	graph::NodeKindSpec spec;
	spec.Kind = boundary;
	spec.Scope = graph::NodeScope::Frame;
	spec.Queue = graph::ExecutionQueue::Cpu;
	spec.Category = graph::NodeCategory::Output;
	std::vector<core::Name> capturedResources{core::Name("tonemapped")};
	if (captureDiagnostics)
		for (const auto resource : {"sky-lit", "weather-lit", "weather-clouds", "weather-cloud-depth"})
			capturedResources.emplace_back(resource);
	for (const auto resource : capturedResources)
		spec.Inputs.push_back({.Name = resource, .Kind = graph::ResourceKind::Texture});
	REQUIRE(graph::RegisterNodeKind(std::move(spec)));
	REQUIRE(fixture.Render.InstallNodeHandler(boundary, [](const graph::RunContext &) { return true; }));
	document.Record(
		{.Kind = graph::EditKind::AddNode,
		 .Name = boundary,
		 .NodeKind = boundary,
		 .Scope = graph::NodeScope::Frame}
	);
	for (const auto resource : capturedResources)
		document.Record({.Kind = graph::EditKind::Reads, .Target = resource, .Key = resource});
	graph::RenderGraph graph;
	core::Name offender;
	REQUIRE(graph::Build(document, graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(fixture.Render.SetPipeline(pipeline, graph));
	constexpr uint32_t EXTENT = 33;
	SceneTarget target{EXTENT, EXTENT};
	View view;
	view.World = 773;
	view.WorldName = core::Name("weather.gpu.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {.1f, .1f, .1f};
	view.Lighting.OutdoorAmbient = {};
	view.Lighting.Direct = {1, 1, 1};
	view.Lighting.FogStart = 1000;
	view.Lighting.FogEnd = 1001;
	auto &environment = view.Lighting.EnvironmentState;
	environment.HasClouds = true;
	environment.HasWeatherCompute = true;
	environment.CloudLayer.Colour = {1, .1f, .05f};
	environment.CloudLayer.Density = 1;
	environment.Weather.CellSizeMetres = 1;
	environment.Weather.ExtentMetres = {16, 16, 16};
	environment.Weather.BaseHeightMetres = -8;
	environment.Weather.ThicknessMetres = 16;
	environment.Weather.Coverage = 1;
	environment.Weather.VapourMixingRatio = .029f;
	environment.Weather.BaseTemperatureCelsius = -50;
	environment.Weather.FeatureCells = 8;
	environment.Weather.WindMetresPerSecond = {};
	environment.Weather.Seed = 17;
	view.Camera.FarPlane = 32;
	view.CameraFrame.Position = {};
	OverlayImage overlay;
	const auto insideFrame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(insideFrame.Submitted);
	CHECK(insideFrame.Ran(core::Name("weather-integrate")));
	const auto inside = test::CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, test::ImageFormat::Rgba8Unorm
	);
	view.CameraFrame.Position = {0, 0, -20};
	view.Camera.FarPlane = 8;
	const auto clippedFrame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(clippedFrame.Submitted);
	const auto clipped = test::CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, test::ImageFormat::Rgba8Unorm
	);
	CHECK(test::CompareImages(clipped.View(), inside.View()).MismatchedPixels > 0);
	view.CameraFrame.Position = {};
	view.Camera.FarPlane = 32;
	view.Lighting.Ambient = {};
	view.Lighting.Direct = {};
	REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
	const auto night = test::CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, test::ImageFormat::Rgba8Unorm
	);
	CHECK(test::CompareImages(inside.View(), night.View()).MismatchedPixels > 0);
	view.Lighting.Direct = {0, 1, 0};
	REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
	const auto greenSun = test::CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, test::ImageFormat::Rgba8Unorm
	);
	CHECK(test::CompareImages(night.View(), greenSun.View()).MismatchedPixels > 0);
	CHECK(test::CompareImages(inside.View(), greenSun.View()).MismatchedPixels > 0);
	view.Lighting.Ambient = {.1f, .1f, .1f};
	view.Lighting.Direct = {1, 1, 1};
	RenderCounterReader work(fixture.Render);
	const uint64_t generatedBeforeWarm = work[RenderCounter::WeatherFieldDispatches];
	const auto warmFrame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(warmFrame.Submitted);
	CHECK(warmFrame.ComputeDispatches <= insideFrame.ComputeDispatches);
	CHECK(work[RenderCounter::WeatherFieldDispatches] == generatedBeforeWarm);
	environment.HasWeatherClock = true;
	environment.Clock.Tick = 1;
	environment.Clock.WindQ20 = {};
	const auto changedTickFrame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(changedTickFrame.Submitted);
	CHECK(work[RenderCounter::WeatherFieldDispatches] == generatedBeforeWarm + 1);
	environment.Clock.Tick = 0;
	environment.Weather.Enabled = false;
	const auto disabledFrame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(disabledFrame.Submitted);
	const auto disabled = test::CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, test::ImageFormat::Rgba8Unorm
	);
	CHECK(test::CompareImages(clipped.View(), disabled.View()).Passed());
	environment.Weather.Enabled = true;
	REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
	const auto restored = test::CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, test::ImageFormat::Rgba8Unorm
	);
	CHECK(test::CompareImages(inside.View(), restored.View()).Passed());

	// Both images start with empty renderer-owned weather history.
	const uint64_t beforeDeviceRecreation = work[RenderCounter::WeatherFieldDispatches];
	fixture.Render.Shutdown();
	REQUIRE(fixture.Render.Initialise(nullptr));
	REQUIRE(fixture.Render.IsHeadless());
	REQUIRE(fixture.Render.SetPipeline(pipeline, graph));
	const auto recreatedFrame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(recreatedFrame.Submitted);
	CHECK(recreatedFrame.Ran(core::Name("weather-integrate")));
	CHECK(work[RenderCounter::WeatherFieldDispatches] == beforeDeviceRecreation + 1);
	const auto recreated = test::CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, test::ImageFormat::Rgba8Unorm
	);
	CHECK(test::CompareImages(inside.View(), recreated.View()).Passed());

	environment.Weather.ShadowsEnabled = false;
	view.CameraFrame.Position = {0, 0, 12};
	scene::DrawInstance occluder;
	occluder.Frame.Position = {0, 0, 10};
	occluder.HalfExtent = {20, 20, .1f};
	occluder.EmissiveTint = {.2f, .4f, .7f};
	occluder.EmissiveStrength = 1;
	view.Instances = std::span(&occluder, 1);
	REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
	const auto opaqueWeather = test::CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, test::ImageFormat::Rgba8Unorm
	);
	if (captureDiagnostics) {
		const auto halfExtent =
			render::ResourceTextureExtent(fixture.Render, core::Name("weather-clouds"), view.Slot);
		const auto rawClouds = CaptureHalfResource(
			fixture.Render,
			core::Name("weather-clouds"),
			view.Slot,
			halfExtent.DrawnWidth,
			halfExtent.DrawnHeight
		);
		const auto cloudDepth = CaptureHalfResource(
			fixture.Render,
			core::Name("weather-cloud-depth"),
			view.Slot,
			halfExtent.DrawnWidth,
			halfExtent.DrawnHeight
		);
		const auto opaqueSky =
			CaptureHalfResource(fixture.Render, core::Name("sky-lit"), view.Slot, EXTENT, EXTENT);
		const auto opaqueWeatherLit =
			CaptureHalfResource(fixture.Render, core::Name("weather-lit"), view.Slot, EXTENT, EXTENT);
		auto neutralClouds = rawClouds;
		const std::array<float, 4> neutralPixel{0, 0, 0, 1};
		for (size_t offset = 0; offset < neutralClouds.Bytes.size(); offset += sizeof(neutralPixel))
			std::memcpy(neutralClouds.Bytes.data() + offset, neutralPixel.data(), sizeof(neutralPixel));
		test::CheckImage(
			fixture.Render,
			"weather-opaque-wall",
			"raw-clouds",
			"opaque wall fully occludes cloud bounds",
			neutralClouds.View(),
			rawClouds.View()
		);
		REQUIRE(test::CompareImages(neutralClouds.View(), rawClouds.View()).Passed());
		for (size_t offset = 3 * sizeof(float); offset < cloudDepth.Bytes.size();
			 offset += 4 * sizeof(float)) {
			float hit = -1;
			std::memcpy(&hit, cloudDepth.Bytes.data() + offset, sizeof(hit));
			REQUIRE(hit == 0);
		}
		test::CheckImage(
			fixture.Render,
			"weather-opaque-wall",
			"neutral-reconstruction",
			"expected: sky-lit FP16; actual: weather-lit FP16 with all raw clouds neutral",
			opaqueSky.View(),
			opaqueWeatherLit.View()
		);
	}
	environment.Weather.Enabled = false;
	const uint64_t beforeDisabled = work[RenderCounter::WeatherFieldDispatches];
	REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
	const auto opaqueClear = test::CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, test::ImageFormat::Rgba8Unorm
	);
	test::CheckImage(
		fixture.Render,
		"weather-opaque-wall",
		"tonemapped",
		"33x33 camera=(0,0,12), emissive wall z=10 halfExtent=(20,20,.1), weather "
		"bounds=(-8,-8,-8)..(8,8,8); "
		"expected: weather disabled; actual: weather enabled after inside-cloud history and device "
		"recreation",
		opaqueClear.View(),
		opaqueWeather.View()
	);
	CHECK(work[RenderCounter::WeatherFieldDispatches] == beforeDisabled);
	CHECK_FALSE(fixture.Render.HasPendingWeatherWork(view.World));
	view.Instances = {};
	view.CameraFrame.Position = {};
	environment.Weather.Coverage = 0;
	environment.Weather.Enabled = true;
	const uint64_t beforeEmpty = work[RenderCounter::WeatherFieldDispatches];
	const uint64_t beforeEmptyCopies = work[RenderCounter::WeatherEmptyBindingInitializedBytes];
	REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
	CHECK(work[RenderCounter::WeatherFieldDispatches] == beforeEmpty);
	CHECK(work[RenderCounter::WeatherEmptyBindingInitializedBytes] == beforeEmptyCopies + 8);
	REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
	CHECK(work[RenderCounter::WeatherFieldDispatches] == beforeEmpty);
	CHECK(work[RenderCounter::WeatherEmptyBindingInitializedBytes] == beforeEmptyCopies + 8);
}

// Stateful GPU shares one physical owner across two graph pipelines.
static void CheckStatefulSharesPhysicalOwner(test::FixtureDevice &fixture) {
	graph::RenderGraph graph;
	core::Name offender;
	REQUIRE(graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok);
	const std::array<core::Name, 2> pipelines{
		core::Name("weather.stateful.first"), core::Name("weather.stateful.second")
	};
	for (auto pipeline : pipelines)
		REQUIRE(fixture.Render.SetPipeline(pipeline, graph));
	scene::WeatherCompute controls;
	controls.Mode = scene::WeatherMode::Stateful;
	controls.CellSizeMetres = 64;
	controls.BaseHeightMetres = 0;
	controls.ThicknessMetres = 256;
	controls.ExtentMetres = {256, 256, 256};
	controls.TickRate = 20;
	controls.TurbulenceMetresPerSecond = 0;
	controls.ShearMetresPerSecond = 0;
	controls.LiftMetresPerSecond = 0;
	controls.PressureVariationHectopascals = 0;
	controls.TemperatureVariationCelsius = 0;
	controls.WindMetresPerSecond = {4, 0, 0};
	controls.ShadowsEnabled = false;
	const auto definition = weather::MakeSimulationDefinition(controls, "weather");
	REQUIRE(definition);
	weather::SolverCell initial;
	initial.VapourKilogramsPerKilogram = .012f;
	initial.CondensateKilogramsPerCubicMetre = .004f;
	initial.TemperatureCelsius = 15;
	initial.AtmosphericPressurePascals = 101325;
	initial.VelocityMetresPerSecond = {4, 0, 0};
	weather::SimulationForcing forcing;
	forcing.WindTargetMetresPerSecond = {4, 0, 0};
	forcing.WindRelaxationPerSecond = 1;
	forcing.Inflow = initial;
	const auto simulation = weather::CreateSimulation(*definition, initial, forcing);
	REQUIRE(simulation);
	const auto checkpoint = weather::EncodeCheckpoint(*simulation);
	REQUIRE(checkpoint);
	std::array<SceneTarget, 2> targets{{{16, 16}, {16, 16}}};
	std::array<View, 2> views;
	for (size_t index = 0; index < views.size(); ++index) {
		auto &view = views[index];
		view.World = 974;
		view.WorldName = core::Name("weather.shared.physical.world");
		view.Pipeline = pipelines[index];
		view.Target = &targets[index];
		view.Slot = index;
		view.OverrideLighting = true;
		view.Lighting.EnvironmentState.HasClouds = true;
		view.Lighting.EnvironmentState.HasWeatherCompute = true;
		view.Lighting.EnvironmentState.HasWeatherClock = true;
		view.Lighting.EnvironmentState.Weather = controls;
		view.Lighting.EnvironmentState.Clock.Epoch = definition->WorldEpoch;
		view.CameraFrame.Position = {0, 128, 0};
		view.WeatherCheckpoint = *checkpoint;
		view.WeatherSimulationLayer = core::Name("weather");
		view.WeatherCheckpointVersion = 1;
		view.WeatherCheckpointEpoch = definition->WorldEpoch;
		view.WeatherCheckpointRevision = definition->Revision;
	}
	RenderCounterReader work(fixture.Render);
	const uint64_t beforeQueues = work[RenderCounter::WeatherStatefulQueueSubmissions];
	const uint64_t beforeAllocations = work[RenderCounter::WeatherStatefulAllocatedBytes];
	OverlayImage overlay;
	REQUIRE(fixture.Render.Render(views, overlay, nullptr, false).Submitted);
	const auto settle = [&] {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (fixture.Render.HasPendingWeatherWork(views[0].World) &&
			   std::chrono::steady_clock::now() < deadline) {
			SDL_Delay(1);
			REQUIRE(fixture.Render.Render(views, overlay, nullptr, false).Submitted);
		}
		REQUIRE_FALSE(fixture.Render.HasPendingWeatherWork(views[0].World));
	};
	settle();
	// Per-cell buffers, one diagnostic block, and the 16 byte hail and storm placeholders of a calm
	// definition.
	const uint64_t residentBytes = 260 * 64 + 32 + 3 * 16 + 16;
	CHECK(work[RenderCounter::WeatherStatefulQueueSubmissions] == beforeQueues + 1);
	CHECK(work[RenderCounter::WeatherStatefulAllocatedBytes] == beforeAllocations + residentBytes);
	CHECK(work[RenderCounter::WeatherStatefulPhysicalOwners] == 1);
	for (auto &view : views)
		view.Lighting.EnvironmentState.Clock.Tick = 1;
	REQUIRE(fixture.Render.Render(views, overlay, nullptr, false).Submitted);
	settle();
	CHECK(work[RenderCounter::WeatherStatefulQueueSubmissions] == beforeQueues + 2);
	CHECK(work[RenderCounter::WeatherStatefulAllocatedBytes] == beforeAllocations + residentBytes);
	for (auto &view : views) {
		view.Lighting.EnvironmentState.Clock.Paused = true;
		view.Lighting.EnvironmentState.Clock.AnchorTick = 1;
		view.Lighting.EnvironmentState.Clock.PhaseTick = 1;
		view.Lighting.EnvironmentState.Weather.Paused = true;
		view.Lighting.EnvironmentState.Weather.TimeScale = .5f;
	}
	REQUIRE(fixture.Render.Render(views, overlay, nullptr, false).Submitted);
	CHECK(work[RenderCounter::WeatherStatefulQueueSubmissions] == beforeQueues + 2);
	const uint64_t residentAllocations = work[RenderCounter::WeatherStatefulAllocatedBytes];
	const uint64_t residentCopies = work[RenderCounter::WeatherStatefulPackedCopyBytes];
	for (auto &view : views) {
		auto &environment = view.Lighting.EnvironmentState;
		environment.Weather.DefinitionRevision++;
		environment.Weather.WindMetresPerSecond = {8, 0, 0};
		environment.Weather.IceFraction = .75f;
		environment.Weather.FogStrength = .5f;
		environment.CloudLayer.Colour = {.25f, .5f, .75f};
		environment.CloudLayer.Density *= .5f;
	}
	REQUIRE(fixture.Render.Render(views, overlay, nullptr, false).Submitted);
	CHECK(work[RenderCounter::WeatherStatefulPhysicalOwners] == 1);
	CHECK(work[RenderCounter::WeatherStatefulAllocatedBytes] == residentAllocations);
	CHECK(work[RenderCounter::WeatherStatefulQueueSubmissions] == beforeQueues + 2);
	CHECK(work[RenderCounter::WeatherStatefulPackedCopyBytes] == residentCopies);
	auto updated = *simulation;
	REQUIRE(weather::StepSimulation(updated) == weather::SimulationStatus::Success);
	updated.Definition.Revision = views[0].Lighting.EnvironmentState.Weather.DefinitionRevision;
	forcing.Tick = updated.Tick;
	forcing.WindTargetMetresPerSecond = {8, 0, 0};
	REQUIRE(weather::AddSimulationForcing(updated, forcing));
	const auto forcingCheckpoint = weather::EncodeCheckpoint(updated);
	REQUIRE(forcingCheckpoint);
	for (auto &view : views) {
		view.WeatherCheckpoint = *forcingCheckpoint;
		view.WeatherCheckpointVersion++;
		view.WeatherCheckpointRevision = updated.Definition.Revision;
		view.WeatherCheckpointTick = updated.Tick;
		view.Lighting.EnvironmentState.Clock.Paused = false;
		view.Lighting.EnvironmentState.Clock.Tick = 2;
		view.Lighting.EnvironmentState.Weather.Paused = false;
		view.Lighting.EnvironmentState.Weather.TimeScale = 1;
	}
	REQUIRE(fixture.Render.Render(views, overlay, nullptr, false).Submitted);
	settle();
	CHECK(work[RenderCounter::WeatherStatefulQueueSubmissions] == beforeQueues + 3);
	CHECK(work[RenderCounter::WeatherStatefulPhysicalOwners] == 1);
	CHECK(work[RenderCounter::WeatherStatefulAllocatedBytes] == residentAllocations);
	for (auto &view : views)
		view.Lighting.EnvironmentState.Weather.Enabled = false;
	REQUIRE(fixture.Render.Render(views, overlay, nullptr, false).Submitted);
	CHECK(work[RenderCounter::WeatherStatefulPhysicalOwners] == 0);
	CHECK_FALSE(fixture.Render.HasPendingWeatherWork(views[0].World));
}

// A client that joins 128 ticks after the checkpoint shows that at once and catches up over frames, while
// its clock runs on. No frame gives the device more than one full submission of it.
static void CheckLateClientCatchesUp(test::FixtureDevice &fixture) {
	scene::WeatherCompute controls;
	controls.Mode = scene::WeatherMode::Stateful;
	controls.CellSizeMetres = 64;
	controls.BaseHeightMetres = 0;
	controls.ThicknessMetres = 256;
	controls.ExtentMetres = {256, 256, 256};
	controls.WindMetresPerSecond = {4, 0, 0};
	controls.ShadowsEnabled = false;
	const auto definition = weather::MakeSimulationDefinition(controls, "weather");
	REQUIRE(definition);
	const auto simulation = weather::CreateSimulation(*definition, {}, {});
	REQUIRE(simulation);
	const auto checkpoint = weather::EncodeCheckpoint(*simulation);
	REQUIRE(checkpoint);
	SceneTarget target{16, 16};
	View view;
	view.World = 975;
	view.WorldName = core::Name("weather.late.client.world");
	view.Target = &target;
	view.OverrideLighting = true;
	auto &environment = view.Lighting.EnvironmentState;
	environment.HasClouds = environment.HasWeatherCompute = environment.HasWeatherClock = true;
	environment.Weather = controls;
	environment.Clock.Epoch = definition->WorldEpoch;
	environment.Clock.Tick = 128;
	view.CameraFrame.Position = {0, 128, 0};
	view.WeatherCheckpoint = *checkpoint;
	view.WeatherSimulationLayer = core::Name("weather");
	view.WeatherCheckpointVersion = 1;
	view.WeatherCheckpointEpoch = definition->WorldEpoch;
	view.WeatherCheckpointRevision = definition->Revision;
	RenderCounterReader work(fixture.Render);
	OverlayImage overlay;
	const uint64_t most = SIMULATION_SUBMISSION_WORK / (SIMULATION_DISPATCH_WORK + 64);
	uint64_t dispatches = 0, largest = 0, frames = 0;
	const uint64_t published = work[RenderCounter::WeatherStatefulPublished];
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
	do {
		const uint64_t before = work[RenderCounter::WeatherStatefulDispatches];
		REQUIRE(fixture.Render.Render({&view, 1}, overlay, nullptr, false).Submitted);
		const uint64_t added = work[RenderCounter::WeatherStatefulDispatches] - before;
		dispatches += added;
		largest = std::max(largest, added);
		// A clock tick every third frame, as 20 of them do in a second of 60.
		if (++frames % 3 == 0) ++environment.Clock.Tick;
		SDL_Delay(1);
	} while (fixture.Render.HasPendingWeatherWork(view.World) && std::chrono::steady_clock::now() < deadline);
	REQUIRE_FALSE(fixture.Render.HasPendingWeatherWork(view.World));
	CHECK(environment.Clock.Tick > 128);
	CHECK(largest <= most);
	CHECK(largest * 2 > most);
	// Every tick since the checkpoint, at 128 iterations and four more dispatches.
	CHECK(dispatches >= uint64_t(128) * 132);
	// The checkpoint, the 128 ticks, and what the clock went on meanwhile.
	CHECK(work[RenderCounter::WeatherStatefulPublished] - published >= 3);
	view.Lighting.EnvironmentState.Weather.Enabled = false;
	REQUIRE(fixture.Render.Render({&view, 1}, overlay, nullptr, false).Submitted);
}

// Weather GPU compact density decode agrees for every legal sum child and unsafe marker.
static void CheckCompactDensityDecode(test::FixtureDevice &fixture) {
	auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	const auto sourcePath =
		engine::testing::SourceRoot() / "mono.engine/resources/shaders/weather-assembly.glsl";
	REQUIRE(sourcePath.is_absolute());
	std::ifstream includeFile(sourcePath, std::ios::binary);
	REQUIRE(includeFile.good());
	const std::string assembly{std::istreambuf_iterator<char>(includeFile), std::istreambuf_iterator<char>()};
	REQUIRE_FALSE(assembly.empty());
	const std::string source = "#version 450\n" + assembly + R"(
layout(local_size_x = 64) in;
layout(set = 1, binding = 0, std430) writeonly buffer Results { uvec2 values[]; } outputBuffer;
void main() {
	uint index = gl_GlobalInvocationID.x;
	if (index >= 2041u * 8u * 2u) return;
	uint sum = index / 16u;
	uint child = (index / 2u) & 7u;
	uint unsafe = index & 1u;
	uint remaining = sum;
	uvec2 children[8];
	for (uint i = 0u; i < 8u; ++i) {
		uint density = min(remaining, 255u);
		remaining -= density;
		uint varied = index * 0x9e3779b9u + i * 0x85ebca6bu;
		uint temperature = varied % 255u;
		uint vapour = (varied >> 7u) & 255u;
		uint pressure = (varied >> 13u) % 255u;
		uint windX = (varied >> 3u) % 255u;
		uint windY = (varied >> 11u) % 255u;
		uint windZ = (varied >> 19u) % 255u;
		uint ice = (varied >> 24u) & 255u;
		children[i] = uvec2(density | (temperature << 8u) | (vapour << 16u) | (pressure << 24u),
			windX | (windY << 8u) | (windZ << 16u) | (ice << 24u));
	}
	uint words[8];
	WeatherAssemblyPack(children, words);
	words[1] = (words[1] & ~(1u << 23u)) | (unsafe << 23u);
	uvec2 scalarWords = uvec2(words[0], words[1]);
	uint specialized = WeatherAssemblyDensityCode(scalarWords, child) |
		(uint(WeatherAssemblyUnsafe(scalarWords)) << 8u);
	uint generic = (WeatherAssemblyDecode(words, child).x & 255u) |
		(uint(WeatherAssemblyUnsafe(words)) << 8u);
	outputBuffer.values[index] = uvec2(specialized, generic);
}
)";
	const auto releasePipeline = [device](SDL_GPUComputePipeline *pipeline) {
		SDL_ReleaseGPUComputePipeline(device, pipeline);
	};
	std::unique_ptr<SDL_GPUComputePipeline, decltype(releasePipeline)> pipeline(
		RuntimeWeatherOraclePipeline(device, source, "weather-assembly-oracle.comp"), releasePipeline
	);
	INFO(SDL_GetError());
	REQUIRE(pipeline);
	constexpr uint32_t CASES = 2041 * 8 * 2;
	SDL_GPUBufferCreateInfo bufferInfo{};
	bufferInfo.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
	bufferInfo.size = CASES * sizeof(std::array<uint32_t, 2>);
	const auto releaseBuffer = [device](SDL_GPUBuffer *buffer) { gpu::ReleaseBuffer(device, buffer); };
	std::unique_ptr<SDL_GPUBuffer, decltype(releaseBuffer)> output(
		gpu::CreateBuffer(device, &bufferInfo), releaseBuffer
	);
	REQUIRE(output);
	const auto cancelCommand = [](SDL_GPUCommandBuffer *command) {
		(void)SDL_CancelGPUCommandBuffer(command);
	};
	std::unique_ptr<SDL_GPUCommandBuffer, decltype(cancelCommand)> command(
		SDL_AcquireGPUCommandBuffer(device), cancelCommand
	);
	REQUIRE(command);
	SDL_GPUStorageBufferReadWriteBinding binding{};
	binding.buffer = output.get();
	auto *pass = SDL_BeginGPUComputePass(command.get(), nullptr, 0, &binding, 1);
	REQUIRE(pass);
	SDL_BindGPUComputePipeline(pass, pipeline.get());
	SDL_DispatchGPUCompute(pass, (CASES + 63) / 64, 1, 1);
	SDL_EndGPUComputePass(pass);
	REQUIRE(SDL_SubmitGPUCommandBuffer(command.release()));
	const auto actual = Download(device, output.get(), CASES);
	for (uint32_t index = 0; index < CASES; ++index) {
		const uint32_t sum = index / 16;
		const uint32_t child = (index / 2) & 7;
		const uint32_t unsafe = index & 1;
		const uint32_t expected = (sum / 8 + uint32_t(child < sum % 8)) | (unsafe << 8);
		CAPTURE(sum, child, unsafe);
		REQUIRE(actual[index][0] == expected);
		REQUIRE(actual[index][1] == expected);
	}
}

// Weather GPU density shortcut preserves canonical boundary and phase samples.
static void CheckDensityShortcut(test::FixtureDevice &fixture) {
	auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	const auto sourcePath =
		engine::testing::SourceRoot() / "mono.engine/resources/shaders/weather-common.glsl";
	REQUIRE(sourcePath.is_absolute());
	std::ifstream includeFile(sourcePath, std::ios::binary);
	REQUIRE(includeFile.good());
	const std::string common{std::istreambuf_iterator<char>(includeFile), std::istreambuf_iterator<char>()};
	REQUIRE_FALSE(common.empty());
	const std::string source = "#version 450\n" + common + R"(
layout(local_size_x = 64) in;
layout(set = 1, binding = 0, std430) writeonly buffer Results { uvec2 values[]; } outputBuffer;
layout(set = 2, binding = 0) uniform Pass { WeatherField Field; } pass;
void main() {
	uint index = gl_GlobalInvocationID.x;
	if (index >= 74u) return;
	const ivec2 horizontal[8] = ivec2[8](ivec2(0), ivec2(-1, 1),
		ivec2(int(0x80000000u), 0x7fffffff), ivec2(0x7fffffff, int(0x80000000u)),
		ivec2(16777215, -16777216), ivec2(-16777216, 16777215),
		ivec2(-33, 17), ivec2(29, -47));
	ivec3 coordinate;
	if (index < 72u) {
		ivec2 xz = horizontal[index / 9u];
		coordinate = ivec3(xz.x, int(pass.Field.Shape.x) + int(index % 9u) - 1, xz.y);
	} else {
		coordinate = index == 72u ? ivec3(int(0x80000000u)) : ivec3(0x7fffffff);
	}
	outputBuffer.values[index] = uvec2(
		WeatherDensityCode(pass.Field, coordinate) | (WeatherPrecipitationCode(pass.Field, coordinate.xz) << 8u),
		WeatherEvaluate(pass.Field, coordinate).x);
}
)";
	const auto releasePipeline = [device](SDL_GPUComputePipeline *pipeline) {
		SDL_ReleaseGPUComputePipeline(device, pipeline);
	};
	std::unique_ptr<SDL_GPUComputePipeline, decltype(releasePipeline)> pipeline(
		RuntimeWeatherOraclePipeline(device, source, "weather-density-oracle.comp", 1), releasePipeline
	);
	INFO(SDL_GetError());
	REQUIRE(pipeline);
	constexpr uint32_t CASES = 74;
	SDL_GPUBufferCreateInfo bufferInfo{};
	bufferInfo.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
	bufferInfo.size = CASES * sizeof(std::array<uint32_t, 2>);
	const auto releaseBuffer = [device](SDL_GPUBuffer *buffer) { gpu::ReleaseBuffer(device, buffer); };
	std::unique_ptr<SDL_GPUBuffer, decltype(releaseBuffer)> output(
		gpu::CreateBuffer(device, &bufferInfo), releaseBuffer
	);
	REQUIRE(output);
	scene::WeatherCompute controls;
	const std::array fields{weather::Compile(controls), weather::Compile(StormControls())};
	const auto grid = WeatherGridOf(controls);
	REQUIRE(fields[0]);
	REQUIRE(fields[1]);
	REQUIRE(grid);
	const std::array<std::array<int32_t, 2>, 8> horizontal{
		{{0, 0},
		 {-1, 1},
		 {INT32_MIN, INT32_MAX},
		 {INT32_MAX, INT32_MIN},
		 {16777215, -16777216},
		 {-16777216, 16777215},
		 {-33, 17},
		 {29, -47}}
	};
	const auto check = [&](weather::WeatherDefinition definition, uint32_t shift, uint64_t tick) {
		definition.BaseCell = -3;
		definition.ThicknessCells = 7;
		definition.FeatureShift = shift;
		definition.Coverage = 255;
		definition.Vapour = 255;
		definition.SaturationBase = 0;
		definition.SaturationLapseQ8 = 0;
		definition.TemperatureSaturationQ8 = 0;
		const auto time = weather::ResolveTime(weather::InitialAnchor(definition), tick);
		REQUIRE(time);
		const auto uniforms = WeatherUniformsOf(definition, *time, *grid);
		const auto cancelCommand = [](SDL_GPUCommandBuffer *command) {
			(void)SDL_CancelGPUCommandBuffer(command);
		};
		std::unique_ptr<SDL_GPUCommandBuffer, decltype(cancelCommand)> command(
			SDL_AcquireGPUCommandBuffer(device), cancelCommand
		);
		REQUIRE(command);
		SDL_GPUStorageBufferReadWriteBinding binding{};
		binding.buffer = output.get();
		auto *pass = SDL_BeginGPUComputePass(command.get(), nullptr, 0, &binding, 1);
		REQUIRE(pass);
		SDL_BindGPUComputePipeline(pass, pipeline.get());
		SDL_PushGPUComputeUniformData(command.get(), 0, &uniforms, sizeof(uniforms));
		SDL_DispatchGPUCompute(pass, (CASES + 63) / 64, 1, 1);
		SDL_EndGPUComputePass(pass);
		REQUIRE(SDL_SubmitGPUCommandBuffer(command.release()));
		const auto actual = Download(device, output.get(), CASES);
		bool hasPositiveDensity = false;
		bool hasZeroEnvelope = false;
		for (uint32_t index = 0; index < CASES; ++index) {
			const weather::CellCoordinate coordinate =
				index < 72
					? weather::
						  CellCoordinate{horizontal[index / 9][0], -4 + int32_t(index % 9), horizontal[index / 9][1]}
				: index == 72 ? weather::CellCoordinate{INT32_MIN, INT32_MIN, INT32_MIN}
							  : weather::CellCoordinate{INT32_MAX, INT32_MAX, INT32_MAX};
			const auto expected = weather::Evaluate(definition, *time, coordinate);
			hasPositiveDensity |= expected.Codes[0] > 0;
			const int64_t altitude = int64_t(coordinate.Y) - definition.BaseCell;
			hasZeroEnvelope |= altitude < 0 || uint64_t(altitude) >= definition.ThicknessCells;
			uint32_t expectedWord = 0;
			for (uint32_t lane = 0; lane < 4; ++lane)
				expectedWord |= uint32_t(expected.Codes[lane]) << (lane * 8);
			CAPTURE(shift, tick, index);
			REQUIRE(
				actual[index][0] ==
				(expected.Codes[0] | weather::PrecipitationCode(definition, *time, coordinate.X, coordinate.Z)
										 << 8)
			);
			REQUIRE(actual[index][1] == expectedWord);
		}
		CAPTURE(shift, tick);
		REQUIRE(hasPositiveDensity);
		REQUIRE(hasZeroEnvelope);
	};
	for (const auto &field : fields)
		for (const uint32_t shift : {0u, 10u})
			for (const uint64_t tick :
				 {uint64_t{0}, uint64_t{128}, uint64_t{250}, uint64_t{256}, uint64_t{1333}, UINT64_MAX})
				check(field->Definition, shift, tick);
}

// The tornado the shaders compute is the one gameplay samples, up to a device's sine and exponential.
static void CheckVortexMatchesGameplay(test::FixtureDevice &fixture) {
	auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	std::ifstream includeFile(
		engine::testing::SourceRoot() / "mono.engine/resources/shaders/weather-vortex.glsl", std::ios::binary
	);
	REQUIRE(includeFile.good());
	const std::string vortexSource{std::istreambuf_iterator<char>(includeFile), {}};
	const std::string source = "#version 450\n" + vortexSource + R"(
layout(local_size_x = 64) in;
layout(set = 1, binding = 0, std430) writeonly buffer Results { vec2 values[]; } outputBuffer;
layout(set = 2, binding = 0) uniform Pass { VortexField Field; vec4 Positions[64]; } pass;
void main() {
	uint index = gl_GlobalInvocationID.x;
	VortexSample air = SampleVortex(pass.Field, pass.Positions[index].xyz);
	outputBuffer.values[index * 4u] = air.Wind.xy;
	outputBuffer.values[index * 4u + 1u] = vec2(air.Wind.z, air.PressureDeficit);
	outputBuffer.values[index * 4u + 2u] = vec2(air.Condensation, air.Debris);
	outputBuffer.values[index * 4u + 3u] = vec2(air.Influence, 0.0);
}
)";
	const auto releasePipeline = [device](SDL_GPUComputePipeline *pipeline) {
		SDL_ReleaseGPUComputePipeline(device, pipeline);
	};
	std::unique_ptr<SDL_GPUComputePipeline, decltype(releasePipeline)> pipeline(
		RuntimeWeatherOraclePipeline(device, source, "weather-vortex-oracle.comp", 1), releasePipeline
	);
	INFO(SDL_GetError());
	REQUIRE(pipeline);
	constexpr uint32_t CASES = 64;
	SDL_GPUBufferCreateInfo bufferInfo{};
	bufferInfo.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
	bufferInfo.size = CASES * 4 * sizeof(std::array<uint32_t, 2>);
	const auto releaseBuffer = [device](SDL_GPUBuffer *buffer) { gpu::ReleaseBuffer(device, buffer); };
	std::unique_ptr<SDL_GPUBuffer, decltype(releaseBuffer)> output(
		gpu::CreateBuffer(device, &bufferInfo), releaseBuffer
	);
	REQUIRE(output);

	scene::WeatherVortex weak;
	weak.Energy = 0.3f;
	weak.CounterClockwise = false;
	weak.UpperWindMetresPerSecond = {};
	weak.GroundFriction = 0;
	// A funnel out of a cloud base, bent and with small whirls round its foot.
	scene::WeatherVortex born;
	born.CloudBaseMetres = 300;
	born.LeanMetres = {60, 0, -25};
	born.SwayMetres = 30;
	born.SuctionVortices = 3;
	born.FunnelFlare = 0.4f;
	born.DebrisHeightMetres = 90;
	for (const auto &vortex : {scene::WeatherVortex{}, weak, born}) {
		const auto field = scene::PrepareVortex(vortex, 4321.75);
		struct {
			VortexUniform Field;
			std::array<glm::vec4, CASES> Positions{};
		} uniforms{.Field = VortexUniformOf(field)};
		std::array<core::Vector3, CASES> positions;
		for (uint32_t index = 0; index < CASES; ++index) {
			// A spiral out to four influence radii, from under the foot to over the top.
			const float radius = index == 0 ? 0 : 0.5f * std::pow(1.13f, float(index));
			const float angle = float(index) * 2.4f;
			const float height = float(index % 9) * 55 - 10;
			positions[index] = field.CentreMetres +
							   core::Vector3{std::cos(angle) * radius, height, std::sin(angle) * radius};
			uniforms.Positions[index] = {positions[index].X, positions[index].Y, positions[index].Z, 0};
		}
		const auto cancelCommand = [](SDL_GPUCommandBuffer *command) {
			(void)SDL_CancelGPUCommandBuffer(command);
		};
		std::unique_ptr<SDL_GPUCommandBuffer, decltype(cancelCommand)> command(
			SDL_AcquireGPUCommandBuffer(device), cancelCommand
		);
		REQUIRE(command);
		SDL_GPUStorageBufferReadWriteBinding binding{};
		binding.buffer = output.get();
		auto *pass = SDL_BeginGPUComputePass(command.get(), nullptr, 0, &binding, 1);
		REQUIRE(pass);
		SDL_BindGPUComputePipeline(pass, pipeline.get());
		SDL_PushGPUComputeUniformData(command.get(), 0, &uniforms, sizeof(uniforms));
		SDL_DispatchGPUCompute(pass, 1, 1, 1);
		SDL_EndGPUComputePass(pass);
		REQUIRE(SDL_SubmitGPUCommandBuffer(command.release()));
		const auto words = Download(device, output.get(), CASES * 4);
		float strongest = 0, thickest = 0;
		for (uint32_t index = 0; index < CASES; ++index) {
			const auto value = [&](uint32_t lane) {
				return std::bit_cast<float>(words[index * 4 + lane / 2][lane % 2]);
			};
			const auto expected = scene::SampleVortex(field, positions[index]);
			CAPTURE(index, positions[index].X, positions[index].Y, positions[index].Z);
			const core::Vector3 wind{value(0), value(1), value(2)};
			CHECK((wind - expected.WindMetresPerSecond).Magnitude() < 0.1f);
			CHECK(std::abs(value(3) - expected.PressureDeficitHectopascals) < 0.05f);
			CHECK(std::abs(value(4) - expected.Condensation) < 0.005f);
			CHECK(std::abs(value(5) - expected.Debris) < 0.005f);
			CHECK(std::abs(value(6) - expected.Influence) < 0.001f);
			strongest = std::max(strongest, wind.Magnitude());
			thickest = std::max(thickest, value(4));
		}
		CHECK(strongest > 30);
		CHECK(thickest > 0.1f);
	}
}

TEST_CASE(
	"weather GPU fields, clouds and shadows match their canonical references", "[render][gpu][weather][.]"
) {
	test::FixtureDevice fixture;
	fixture.Initialise();
	CheckStaleShadowMapWaitsOneFrame(fixture);
	CheckCloudPresetProfiles(fixture);
	CheckWorldRaysClip(fixture, true);
	CheckWorldRaysClip(fixture, false);
	CheckStatefulSharesPhysicalOwner(fixture);
	CheckSparsePagesMatchCanonical(fixture);
	CheckGeneratedWordsMatchCanonical(fixture);
	CheckCompactDensityDecode(fixture);
	CheckDensityShortcut(fixture);
	CheckVortexMatchesGameplay(fixture);
}

TEST_CASE("a client late for its weather catches up in short submissions", "[render][gpu][weather][.]") {
	test::FixtureDevice fixture;
	fixture.Initialise();
	CheckLateClientCatchesUp(fixture);
}
