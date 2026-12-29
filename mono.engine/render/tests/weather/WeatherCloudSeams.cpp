// Real-device coverage of the volume consumer across storage and topology changes.

#include "../RenderFixture.hpp"
#include "RenderTypes.hpp"
#include "resources/BuiltInShaders.hpp"
#include "resources/ShaderBinary.hpp"
#include "weather/WeatherGpu.hpp"

#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <glm/packing.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <fstream>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.weathercloudseams")
TEST_DEPENDS("engine.render.weathergpu")

namespace {
	using namespace engine;
	using namespace engine::render;
	constexpr uint32_t EXTENT = 33;
	constexpr uint32_t FIELD_BYTES = 33 * 17 * 33 * 8;
	constexpr float HALF_ALLOWANCE = .001f;
	using Image = std::vector<glm::vec4>;

	struct CloudDevice {
		SDL_GPUDevice *Device;
		std::array<SDL_GPUComputePipeline *, 5> Pipelines{};
		std::array<SDL_GPUBuffer *, 4> Buffers{};
		std::array<SDL_GPUTexture *, 3> Textures{};
		SDL_GPUSampler *Sampler = nullptr;
		// The march's 3D bindings. The seam and fog cases leave them unused and
		// read the field directly.
		WeatherBake Bake{};

		~CloudDevice() {
			ReleaseWeatherBake(Device, Bake);
			for (auto *pipeline : Pipelines)
				if (pipeline) SDL_ReleaseGPUComputePipeline(Device, pipeline);
			for (auto *buffer : Buffers)
				if (buffer) gpu::ReleaseBuffer(Device, buffer);
			for (auto *texture : Textures)
				if (texture) gpu::ReleaseTexture(Device, texture);
			if (Sampler) SDL_ReleaseGPUSampler(Device, Sampler);
		}

		SDL_GPUComputePipeline *Pipeline(
			const char *name,
			uint32_t samplers,
			uint32_t reads,
			uint32_t textureWrites,
			uint32_t bufferWrites,
			uint32_t threadsX,
			uint32_t threadsY
		) {
			const auto binary = ShaderBinaryFor(Device);
			const std::vector<uint8_t> bytes = BuiltInShaderCode(name);
			REQUIRE_FALSE(bytes.empty());
			SDL_GPUComputePipelineCreateInfo info{};
			info.code = bytes.data();
			info.code_size = bytes.size();
			info.entrypoint = binary.EntryPoint;
			info.format = binary.Format;
			info.num_samplers = samplers;
			info.num_readonly_storage_buffers = reads;
			info.num_readwrite_storage_textures = textureWrites;
			info.num_readwrite_storage_buffers = bufferWrites;
			info.num_uniform_buffers = std::string_view(name) == "weather-clouds.comp" ? 3 : 1;
			info.threadcount_x = threadsX;
			info.threadcount_y = threadsY;
			info.threadcount_z = 1;
			return SDL_CreateGPUComputePipeline(Device, &info);
		}

		void Initialise() {
			Pipelines[0] = Pipeline("weather-generate.comp", 0, 2, 0, 1, 64, 1);
			Pipelines[1] = Pipeline("weather-summary.comp", 0, 3, 0, 1, 64, 1);
			Pipelines[2] = Pipeline("weather-clouds.comp", 7, 5, 2, 0, 8, 8);
			Pipelines[3] = Pipeline("weather-bake.comp", 0, 5, 1, 0, 8, 8);
			Pipelines[4] = Pipeline("weather-detail.comp", 1, 0, 1, 0, 8, 8);
			for (auto *pipeline : Pipelines)
				REQUIRE(pipeline);
			const std::array<uint32_t, 4> sizes{FIELD_BYTES, 128 * 16, 64 * 16, 64 * 16};
			for (size_t index = 0; index < Buffers.size(); ++index) {
				SDL_GPUBufferCreateInfo info{};
				info.usage =
					SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
				info.size = sizes[index];
				Buffers[index] = gpu::CreateBuffer(Device, &info);
				REQUIRE(Buffers[index]);
			}
			for (auto &texture : Textures) {
				SDL_GPUTextureCreateInfo info{};
				info.type = SDL_GPU_TEXTURETYPE_2D;
				info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
				info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET |
							 SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
				info.width = info.height = EXTENT;
				info.layer_count_or_depth = info.num_levels = 1;
				info.sample_count = SDL_GPU_SAMPLECOUNT_1;
				texture = gpu::CreateTexture(Device, &info);
				REQUIRE(texture);
			}
			const auto sampler = WeatherSamplerInfo();
			Sampler = SDL_CreateGPUSampler(Device, &sampler);
			REQUIRE(Sampler);
		}

		// Reads the first `extent` texels of `texture`, which holds `texelBytes` a texel.
		std::vector<uint16_t> Read(SDL_GPUTexture *texture, glm::uvec3 extent, uint32_t texelBytes) const {
			const uint32_t rowTexels = (extent.x * texelBytes + 255) / 256 * 256 / texelBytes;
			SDL_GPUTransferBufferCreateInfo info{};
			info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
			info.size = rowTexels * texelBytes * extent.y * extent.z;
			const auto release = [this](SDL_GPUTransferBuffer *buffer) {
				gpu::ReleaseTransferBuffer(Device, buffer);
			};
			std::unique_ptr<SDL_GPUTransferBuffer, decltype(release)> transfer(
				gpu::CreateTransferBuffer(Device, &info), release
			);
			REQUIRE(transfer);
			auto *command = SDL_AcquireGPUCommandBuffer(Device);
			REQUIRE(command);
			auto *copy = SDL_BeginGPUCopyPass(command);
			REQUIRE(copy);
			SDL_GPUTextureRegion source{};
			source.texture = texture;
			source.w = extent.x;
			source.h = extent.y;
			source.d = extent.z;
			SDL_GPUTextureTransferInfo destination{};
			destination.transfer_buffer = transfer.get();
			destination.pixels_per_row = rowTexels;
			destination.rows_per_layer = extent.y;
			SDL_DownloadFromGPUTexture(copy, &source, &destination);
			SDL_EndGPUCopyPass(copy);
			auto *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
			REQUIRE(fence);
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			while (!SDL_QueryGPUFence(Device, fence) && std::chrono::steady_clock::now() < deadline)
				SDL_Delay(1);
			const bool complete = SDL_QueryGPUFence(Device, fence);
			SDL_ReleaseGPUFence(Device, fence);
			REQUIRE(complete);
			const auto *mapped =
				static_cast<const uint16_t *>(SDL_MapGPUTransferBuffer(Device, transfer.get(), false));
			REQUIRE(mapped);
			const size_t halves = texelBytes / 2;
			std::vector<uint16_t> texels;
			texels.reserve(size_t(extent.x) * extent.y * extent.z * halves);
			for (size_t row = 0; row < size_t(extent.y) * extent.z; ++row) {
				const auto *first = mapped + row * rowTexels * halves;
				texels.insert(texels.end(), first, first + extent.x * halves);
			}
			SDL_UnmapGPUTransferBuffer(Device, transfer.get());
			return texels;
		}

		Image ReadImage() const {
			const auto halves = Read(Textures[1], {EXTENT, EXTENT, 1}, 8);
			Image image(EXTENT * EXTENT);
			for (size_t pixel = 0; pixel < image.size(); ++pixel)
				for (uint32_t lane = 0; lane < 4; ++lane)
					image[pixel][lane] = glm::unpackHalf2x16(halves[pixel * 4 + lane]).x;
			return image;
		}

		std::vector<float> ReadVolume(SDL_GPUTexture *texture, glm::uvec3 extent) const {
			const auto halves = Read(texture, extent, 2);
			std::vector<float> voxels(halves.size());
			std::ranges::transform(halves, voxels.begin(), [](uint16_t half) {
				return glm::unpackHalf2x16(half).x;
			});
			return voxels;
		}
	};

	void Clear(SDL_GPUCommandBuffer *command, SDL_GPUTexture *texture, SDL_FColor colour) {
		SDL_GPUColorTargetInfo target{};
		target.texture = texture;
		target.clear_color = colour;
		target.load_op = SDL_GPU_LOADOP_CLEAR;
		target.store_op = SDL_GPU_STOREOP_STORE;
		target.cycle = true;
		auto *pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
		REQUIRE(pass);
		SDL_EndGPURenderPass(pass);
	}

	std::vector<glm::ivec4> Pages(uint32_t lod, bool compact, bool evicted = false) {
		const int side = 8 << lod;
		std::vector<glm::ivec4> pages;
		uint32_t words = 0;
		for (int x = -16; x < 16; x += side)
			for (int y = 0; y < 16; y += side)
				for (int z = -16; z < 16; z += side) {
					if (evicted && x == 0) continue;
					const uint32_t kind = compact && x < 0 ? 1 : 0;
					pages.emplace_back(x, y, z, int(lod | (kind << 5) | (words << 7)));
					words += kind == 1 ? 512 : 1024;
				}
		return pages;
	}

	std::vector<glm::ivec4> Topology(std::span<const glm::ivec4> descriptors) {
		std::vector<glm::ivec4> topology(descriptors.begin(), descriptors.end());
		for (auto &key : topology)
			key.w &= 31;
		return topology;
	}

	Image RenderClouds(
		CloudDevice &gpu,
		WeatherRayUniforms rays,
		std::span<const glm::ivec4> pages,
		std::span<const glm::ivec4> previous = {},
		float transition = 1,
		bool denseReference = false,
		bool bake = false,
		bool detail = false,
		const WeatherLocalLights &local = {}
	) {
		auto *command = SDL_AcquireGPUCommandBuffer(gpu.Device);
		REQUIRE(command);
		Clear(command, gpu.Textures[0], {SceneDepth::EMPTY, 0, 0, 1});
		REQUIRE(RecordWeatherPages(gpu.Device, command, gpu.Buffers[2], pages));
		const std::array dummy{glm::ivec4(0)};
		REQUIRE(RecordWeatherPages(
			gpu.Device,
			command,
			gpu.Buffers[3],
			previous.empty() ? std::span<const glm::ivec4>(dummy) : previous
		));
		if (!denseReference) {
			rays.Field.Grid = {8, 8, 8, uint32_t(pages.size()) * 512};
			rays.Field.Origin.w = 0;
			rays.Field.Bricks = {0, 0, 0, uint32_t(pages.size())};
			rays.Field.Phase.w = uint32_t(pages.back().w) & 31;
		}
		rays.Quality.z = uint32_t(previous.size());
		rays.Quality.w = std::bit_cast<uint32_t>(transition);
		REQUIRE(RecordWeatherField(command, gpu.Pipelines[0], gpu.Buffers[0], gpu.Buffers[2], rays.Field));
		REQUIRE(RecordWeatherSummary(
			command, gpu.Pipelines[1], gpu.Buffers[0], gpu.Buffers[2], gpu.Buffers[1], rays.Field
		));
		if (bake) PlanWeatherBake(rays);
		REQUIRE(EnsureWeatherBake(gpu.Device, gpu.Bake, rays));
		if (bake) {
			REQUIRE(RecordWeatherBake(
				command,
				gpu.Pipelines[3],
				gpu.Buffers[0],
				gpu.Buffers[1],
				gpu.Buffers[2],
				gpu.Buffers[3],
				gpu.Bake.Texture,
				rays
			));
			// Without the clipmap levels every sample reads the baked box
			// through the march's sampler.
			if (detail)
				REQUIRE(
					RecordWeatherDetails(command, gpu.Pipelines[4], gpu.Bake, gpu.Sampler, rays) ==
					WeatherBake::DETAIL_LEVELS
				);
		}
		REQUIRE(RecordWeatherRays(
			command,
			gpu.Pipelines[2],
			gpu.Buffers[0],
			gpu.Buffers[1],
			gpu.Buffers[2],
			gpu.Buffers[3],
			gpu.Textures[0],
			gpu.Textures[1],
			gpu.Textures[2],
			gpu.Sampler,
			EXTENT,
			EXTENT,
			rays,
			nullptr,
			nullptr,
			gpu.Bake.Texture,
			detail ? std::span<SDL_GPUTexture *const>(gpu.Bake.Detail) : std::span<SDL_GPUTexture *const>{},
			local
		));
		REQUIRE(SDL_SubmitGPUCommandBuffer(command));
		return gpu.ReadImage();
	}

	void Compare(const Image &reference, const Image &actual, float opticalError, const char *phase) {
		REQUIRE(actual.size() == reference.size());
		float maximumError = 0;
		for (size_t pixel = 0; pixel < actual.size(); ++pixel)
			for (uint32_t lane = 0; lane < 4; ++lane) {
				REQUIRE(std::isfinite(actual[pixel][lane]));
				maximumError = std::max(maximumError, std::abs(actual[pixel][lane] - reference[pixel][lane]));
			}
		INFO(phase << " maximum RGBA error=" << maximumError << " optical budget=" << opticalError);
		CHECK(maximumError <= opticalError + HALF_ALLOWANCE);
	}
}

// Weather volume preserves sharp clouds across packed page seams eviction and refill.
static void CheckPackedPageSeams(test::FixtureDevice &fixture) {
	CloudDevice gpu{static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device)};
	gpu.Initialise();
	scene::WeatherCompute controls;
	controls.Seed = 38172;
	controls.CellSizeMetres = 1;
	controls.BaseHeightMetres = 0;
	controls.ThicknessMetres = 16;
	controls.ExtentMetres = {32, 16, 32};
	controls.Coverage = 1;
	controls.CondensateScale = .0003f;
	controls.VapourMixingRatio = controls.VapourScale;
	controls.BaseTemperatureCelsius = -50;
	controls.TemperatureVariationCelsius = controls.PressureVariationHectopascals = 0;
	controls.TurbulenceMetresPerSecond = controls.ShearMetresPerSecond = controls.LiftMetresPerSecond = 0;
	controls.WindMetresPerSecond = {};
	controls.FrontContrast = controls.GrowthRate = 0;
	controls.FeatureCells = 4;
	controls.LodError = .002f;
	const auto compiled = weather::Compile(controls);
	REQUIRE(compiled);
	const auto time = weather::ResolveTime(weather::InitialAnchor(compiled->Definition), 251);
	REQUIRE(time);
	WeatherGpuGrid referenceGrid;
	referenceGrid.Origin = {-16, 0, -16};
	referenceGrid.Dimensions = {33, 17, 33};
	referenceGrid.BrickDimensions = {5, 3, 5};
	referenceGrid.CellCount = 33 * 17 * 33;
	referenceGrid.BrickCount = 75;
	const auto dense = Pages(0, false);
	const auto compact = Pages(0, true);
	const auto coarse = Pages(1, true);
	const auto evicted = Pages(0, true, true);
	const auto compactTopology = Topology(compact);
	const auto coarseTopology = Topology(coarse);
	const auto evictedTopology = Topology(evicted);
	for (float cameraX : {-.125f, .125f}) {
		scene::Camera camera;
		camera.NearPlane = .1f;
		camera.FarPlane = 100;
		camera.FieldOfViewRadians = .55f;
		const auto frame = core::CFrame::LookAt({cameraX, 8, 24}, {cameraX, 8, 0});
		const auto matrices = scene::ResolveCamera(frame, camera, 1);
		WeatherRayUniforms rays{};
		rays.Eye = {cameraX, 8, 24, 0};
		rays.ClipToEye = PassUnclip::OfScene(matrices.ViewProjection, glm::vec3(rays.Eye));
		rays.Minimum = {-16, 0, -16, 1};
		rays.Maximum = {16, 16, 16, 100};
		rays.ColourExtinction = {.75f, .5f, .25f, weather::ExtinctionPerMetre(controls.CondensateScale)};
		rays.Sun = {0, -1, 0, 0};
		rays.SunColour = {0, 0, 0, 0};
		rays.Ambient = {1, 1, 1, 0};
		rays.Quality = {64, std::bit_cast<uint32_t>(controls.LodError), 0, std::bit_cast<uint32_t>(1.0f)};
		rays.Field = WeatherUniformsOf(compiled->Definition, *time, referenceGrid);
		const auto reference = RenderClouds(gpu, rays, dense, {}, 1, true);
		size_t visible = 0;
		float minimumTransmittance = 1;
		float maximumTransmittance = 0;
		for (const auto &pixel : reference) {
			REQUIRE(std::isfinite(pixel.w));
			visible += pixel.w < .99f && pixel.x > .005f;
			minimumTransmittance = std::min(minimumTransmittance, pixel.w);
			maximumTransmittance = std::max(maximumTransmittance, pixel.w);
		}
		REQUIRE(visible > reference.size() / 4);
		REQUIRE(maximumTransmittance - minimumTransmittance > .02f);
		Compare(reference, RenderClouds(gpu, rays, dense), 0, "dense page seams");
		Compare(reference, RenderClouds(gpu, rays, compact), controls.LodError, "compact/dense seams");
		Compare(reference, RenderClouds(gpu, rays, coarse), controls.LodError, "coarse compact topology");
		for (float alpha : {0.0f, .5f, 1.0f})
			Compare(
				reference,
				RenderClouds(gpu, rays, evicted, compactTopology, alpha),
				controls.LodError,
				"evicted fine pages"
			);
		for (float alpha : {0.0f, .5f, 1.0f})
			Compare(
				reference,
				RenderClouds(gpu, rays, compact, evictedTopology, alpha),
				controls.LodError,
				"refilled fine pages"
			);
		Compare(
			reference,
			RenderClouds(gpu, rays, compact, coarseTopology, .5f),
			controls.LodError,
			"coarse to fine refill"
		);
	}
}

// A camera inside a cloud sees it on the first frame across a long layer.
static void CheckCameraInsideCloud(test::FixtureDevice &fixture) {
	CloudDevice gpu{static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device)};
	gpu.Initialise();
	scene::WeatherCompute controls;
	controls.Seed = 38172;
	controls.CellSizeMetres = 1;
	controls.BaseHeightMetres = 0;
	controls.ThicknessMetres = 16;
	controls.ExtentMetres = {32, 16, 32};
	controls.Coverage = 1;
	controls.CondensateScale = .0003f;
	controls.VapourMixingRatio = controls.VapourScale;
	controls.BaseTemperatureCelsius = -50;
	controls.TemperatureVariationCelsius = controls.PressureVariationHectopascals = 0;
	controls.TurbulenceMetresPerSecond = controls.ShearMetresPerSecond = controls.LiftMetresPerSecond = 0;
	controls.WindMetresPerSecond = {};
	controls.FrontContrast = controls.GrowthRate = 0;
	controls.FeatureCells = 4;
	controls.LodError = .002f;
	const auto compiled = weather::Compile(controls);
	REQUIRE(compiled);
	const auto time = weather::ResolveTime(weather::InitialAnchor(compiled->Definition), 251);
	REQUIRE(time);
	WeatherGpuGrid grid;
	grid.Origin = {-16, 0, -16};
	grid.Dimensions = {33, 17, 33};
	grid.BrickDimensions = {5, 3, 5};
	grid.CellCount = 33 * 17 * 33;
	grid.BrickCount = 75;
	scene::Camera camera;
	camera.NearPlane = .1f;
	camera.FarPlane = 4000;
	camera.FieldOfViewRadians = .55f;
	const auto frame = core::CFrame::LookAt({0, 8, 0}, {1, 8, 0});
	const auto matrices = scene::ResolveCamera(frame, camera, 1);
	WeatherRayUniforms rays{};
	rays.Eye = {0, 8, 0, 0};
	rays.ClipToEye = PassUnclip::OfScene(matrices.ViewProjection, glm::vec3(rays.Eye));
	// The layer runs two kilometres past the cloud the camera stands in, as a
	// storm deck does, so evenly spaced steps would be over 30 m apart.
	rays.Minimum = {-2000, -2000, -2000, 1};
	rays.Maximum = {2000, 2000, 2000, 4000};
	// Ten times the seams case's density, so a camera inside reads as fog.
	rays.ColourExtinction = {.75f, .5f, .25f, weather::ExtinctionPerMetre(controls.CondensateScale) * 10};
	rays.Sun = {0, -1, 0, 0};
	rays.SunColour = {0, 0, 0, 0};
	rays.Ambient = {1, 1, 1, 0};
	rays.Quality = {64, std::bit_cast<uint32_t>(controls.LodError), 0, std::bit_cast<uint32_t>(1.0f)};
	rays.Field = WeatherUniformsOf(compiled->Definition, *time, grid);
	const auto image = RenderClouds(gpu, rays, Pages(0, false));
	float mean = 0, worst = 0;
	for (const auto &pixel : image) {
		REQUIRE(std::isfinite(pixel.w));
		mean += pixel.w;
		worst = std::max(worst, pixel.w);
	}
	mean /= float(image.size());
	// Evenly spaced steps left whole pixels clear here (worst 1.0, mean 0.045):
	// their only samples fell past the cloud. Spacing steps by distance keeps
	// every pixel in the fog (worst 0.08, mean 0.009).
	INFO("mean transmittance=" << mean << " worst=" << worst);
	CHECK(worst < .25f);
	CHECK(mean < .03f);
}

namespace {
	// Adjacent pixels in a row or a column: the largest colour step between them.
	float LargestStep(const Image &image) {
		float largest = 0;
		for (uint32_t y = 0; y < EXTENT; ++y)
			for (uint32_t x = 0; x < EXTENT; ++x) {
				const auto &pixel = image[y * EXTENT + x];
				if (x + 1 < EXTENT)
					largest = std::max(largest, glm::length(image[y * EXTENT + x + 1] - pixel));
				if (y + 1 < EXTENT)
					largest = std::max(largest, glm::length(image[(y + 1) * EXTENT + x] - pixel));
			}
		return largest;
	}
}

// Baked clouds stay smooth across voxel borders up close.
static void CheckBakedCloudsSmooth(test::FixtureDevice &fixture) {
	CloudDevice gpu{static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device)};
	gpu.Initialise();
	scene::WeatherCompute controls;
	controls.Seed = 38172;
	controls.CellSizeMetres = 1;
	controls.BaseHeightMetres = 0;
	controls.ThicknessMetres = 16;
	controls.ExtentMetres = {32, 16, 32};
	controls.Coverage = 1;
	controls.CondensateScale = .0003f;
	controls.VapourMixingRatio = controls.VapourScale;
	controls.BaseTemperatureCelsius = -50;
	controls.TemperatureVariationCelsius = controls.PressureVariationHectopascals = 0;
	controls.TurbulenceMetresPerSecond = controls.ShearMetresPerSecond = controls.LiftMetresPerSecond = 0;
	controls.WindMetresPerSecond = {};
	controls.FrontContrast = controls.GrowthRate = 0;
	controls.FeatureCells = 4;
	controls.LodError = .002f;
	const auto compiled = weather::Compile(controls);
	REQUIRE(compiled);
	const auto time = weather::ResolveTime(weather::InitialAnchor(compiled->Definition), 251);
	REQUIRE(time);
	WeatherGpuGrid grid;
	grid.Origin = {-16, 0, -16};
	grid.Dimensions = {33, 17, 33};
	grid.BrickDimensions = {5, 3, 5};
	grid.CellCount = 33 * 17 * 33;
	grid.BrickCount = 75;
	// A narrow view, so each cell spans several pixels and a voxel border
	// sits between neighbouring pixels the way it does on a distant cloud
	// seen through a long lens.
	scene::Camera camera;
	camera.NearPlane = .1f;
	camera.FarPlane = 100;
	camera.FieldOfViewRadians = .05f;
	const auto frame = core::CFrame::LookAt({.3f, 8.2f, 24}, {.3f, 8.2f, 0});
	const auto matrices = scene::ResolveCamera(frame, camera, 1);
	WeatherRayUniforms rays{};
	rays.Eye = {.3f, 8.2f, 24, 0};
	rays.ClipToEye = PassUnclip::OfScene(matrices.ViewProjection, glm::vec3(rays.Eye));
	rays.Minimum = {-16, 0, -16, 1};
	rays.Maximum = {16, 16, 16, 100};
	rays.ColourExtinction = {.75f, .5f, .25f, weather::ExtinctionPerMetre(controls.CondensateScale) * 4};
	rays.Sun = {0, -1, 0, 0};
	rays.SunColour = {0, 0, 0, 0};
	rays.Ambient = {1, 1, 1, 0};
	rays.Quality = {256, std::bit_cast<uint32_t>(controls.LodError), 0, std::bit_cast<uint32_t>(1.0f)};
	rays.Field = WeatherUniformsOf(compiled->Definition, *time, grid);
	const auto direct = RenderClouds(gpu, rays, Pages(0, false), {}, 1, true);
	const auto baked = RenderClouds(gpu, rays, Pages(0, false), {}, 1, true, true);
	float contrast = 0;
	for (const auto &pixel : direct)
		contrast = std::max(contrast, 1.0f - pixel.w);
	REQUIRE(contrast > .05f);
	// The direct read interpolates the field per sample, so its steps are the
	// cloud's own gradient. A nearest-filtered bake turns each voxel into a
	// flat block and puts the whole cell-to-cell change into one pixel step:
	// three times the direct step here, against 1.3 times through a linear
	// sampler.
	const float directStep = LargestStep(direct);
	const float bakedStep = LargestStep(baked);
	INFO("direct largest step=" << directStep << " baked largest step=" << bakedStep);
	CHECK(bakedStep <= directStep * 2);
}

namespace {
	uint32_t ProfileHash(uint32_t value) {
		value ^= value >> 16;
		value *= 0x7feb352du;
		value ^= value >> 15;
		value *= 0x846ca68bu;
		return value ^ (value >> 16);
	}

	// `ProfileNoise` of weather-profile.glsl.
	float ProfileNoise(glm::vec3 position, uint32_t seed) {
		const glm::ivec3 cell(glm::floor(position));
		glm::vec3 fraction = position - glm::vec3(cell);
		fraction = fraction * fraction * (3.0f - 2.0f * fraction);
		float result = 0;
		for (int index = 0; index < 8; ++index) {
			const glm::ivec3 high(index & 1, (index >> 1) & 1, index >> 2);
			const glm::uvec3 corner = glm::uvec3(cell + high) & 1023u;
			const uint32_t key = corner.x * 73856093u ^ corner.y * 19349663u ^ corner.z * 83492791u ^ seed;
			const glm::vec3 weight = glm::mix(1.0f - fraction, fraction, glm::vec3(high));
			result += weight.x * weight.y * weight.z * float(double(ProfileHash(key)) / 4294967295.0);
		}
		return result;
	}

	// Cumulus `ProfileDetail` at the default look for a quarter cell voxel.
	float CumulusDetail(float density, glm::vec3 world, uint32_t seed) {
		float detail = 0;
		for (const auto [weight, period] :
			 {std::pair{.3f, 2.0f}, std::pair{.45f, .75f}, std::pair{.25f, .4f}}) {
			const float keep = 1.0f - glm::smoothstep(.5f, 1.0f, .25f / period);
			detail += weight * keep * (2.0f * ProfileNoise(world / period, seed) - 1.0f);
		}
		return density * std::max(0.0f, 1.0f + .45f * detail);
	}

	// The cubic B-spline of `cells` at `point`, whose whole coordinates are cells.
	float SmoothCells(std::span<const float> cells, glm::ivec3 counts, glm::vec3 point) {
		const glm::ivec3 cell(glm::floor(point));
		const glm::vec3 f = point - glm::vec3(cell);
		const glm::vec3 one(1);
		const std::array<glm::vec3, 4> weights{
			(one - f) * (one - f) * (one - f) / 6.0f,
			(4.0f - 6.0f * f * f + 3.0f * f * f * f) / 6.0f,
			(1.0f + 3.0f * f + 3.0f * f * f - 3.0f * f * f * f) / 6.0f,
			f * f * f / 6.0f
		};
		float result = 0;
		for (int z = 0; z < 4; ++z)
			for (int y = 0; y < 4; ++y)
				for (int x = 0; x < 4; ++x) {
					const auto at = glm::clamp(cell + glm::ivec3(x, y, z) - 1, glm::ivec3(0), counts - 1);
					result += weights[x].x * weights[y].y * weights[z].z *
							  cells[at.x + counts.x * (at.y + counts.y * at.z)];
				}
		return result;
	}
}

// The bake holds the canonical density of every cell of its box, or of every few up a
// column where a layer `thickness` cells tall has too many, and the finest clipmap
// level holds that density smoothed and textured.
static void CheckBakesMatchCanonical(test::FixtureDevice &fixture, float thickness) {
	INFO("layer of " << thickness << " cells");
	CloudDevice gpu{static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device)};
	gpu.Initialise();
	scene::WeatherCompute controls;
	controls.Seed = 17;
	controls.CellSizeMetres = 1;
	controls.BaseHeightMetres = -8;
	controls.ThicknessMetres = thickness;
	controls.ExtentMetres = {16, 16, 16};
	controls.Coverage = .6f;
	controls.VapourMixingRatio = .029f;
	controls.BaseTemperatureCelsius = -50;
	controls.FeatureCells = 8;
	controls.WindMetresPerSecond = {};
	const auto compiled = weather::Compile(controls);
	REQUIRE(compiled);
	const auto time = weather::ResolveTime(weather::InitialAnchor(compiled->Definition), 251);
	REQUIRE(time);
	WeatherGpuGrid grid;
	grid.Origin = {-16, -16, -16};
	grid.Dimensions = {33, 17, 33};
	grid.BrickDimensions = {5, 3, 5};
	grid.CellCount = 33 * 17 * 33;
	grid.BrickCount = 75;
	WeatherRayUniforms rays{};
	rays.Eye = {0, -14, 10, 0};
	rays.ClipToEye = PassUnclip::OfScene(glm::mat4(1), glm::vec3(rays.Eye));
	rays.Minimum = {-8, -8, -8, 1};
	rays.Maximum = {8, -8 + thickness, 8, 100};
	rays.Quality = {64, 0, 0, std::bit_cast<uint32_t>(1.0f)};
	rays.Field = WeatherUniformsOf(compiled->Definition, *time, grid);
	rays.LookKeys.x = 90210;
	(void)RenderClouds(gpu, rays, Pages(0, false), {}, 1, false, true, true);

	WeatherRayUniforms planned = rays;
	PlanWeatherBake(planned);
	const glm::ivec3 counts(planned.BakeVoxels), origin(planned.BakeOrigin);
	const int rowCells = int(planned.BakeVoxels.w);
	REQUIRE(rowCells == (thickness > 59 ? 2 : 1));
	const auto baked = gpu.ReadVolume(gpu.Bake.Texture, glm::uvec3(counts));
	std::vector<float> cells(baked.size());
	size_t cloudy = 0, wrong = 0;
	for (size_t index = 0; index < cells.size(); ++index) {
		const glm::ivec3 cell = origin + glm::ivec3(
											 index % counts.x,
											 index / counts.x % counts.y * rowCells,
											 index / (size_t(counts.x) * counts.y)
										 );
		cells[index] =
			float(weather::Evaluate(compiled->Definition, *time, {cell.x, cell.y, cell.z}).Codes[0]) / 255;
		cloudy += cells[index] > 0;
		if (std::abs(baked[index] - cells[index]) <= .001f) continue;
		if (++wrong > 8) continue;
		UNSCOPED_INFO(
			"cell " << cell.x << ' ' << cell.y << ' ' << cell.z << " baked " << baked[index] << " canonical "
					<< cells[index]
		);
	}
	REQUIRE(cloudy > cells.size() / 20);
	CHECK(wrong == 0);

	const glm::ivec3 voxels(planned.DetailVoxels[0]);
	const auto detail = gpu.ReadVolume(gpu.Bake.Detail[0], glm::uvec3(voxels));
	size_t wrongDetail = 0;
	float largest = 0;
	glm::ivec3 low = voxels, high(-1);
	for (size_t index = 0; index < detail.size(); ++index) {
		const glm::ivec3 voxel(
			index % voxels.x, index / voxels.x % voxels.y, index / (size_t(voxels.x) * voxels.y)
		);
		const glm::vec3 world =
			(glm::vec3(planned.DetailOrigin[0]) + glm::vec3(voxel) + .5f) * planned.DetailOrigin[0].w;
		const glm::vec3 coarse = (world - glm::vec3(origin)) / glm::vec3(1, rowCells, 1);
		const bool inside = glm::all(glm::lessThanEqual(coarse, glm::vec3(counts - 1)));
		const float expected =
			inside ? CumulusDetail(SmoothCells(cells, counts, coarse), world, rays.LookKeys.x) : -1.0f;
		// The sampler's filter weights have eight bits of fraction.
		const float error = std::abs(detail[index] - expected);
		if (error <= .01f) continue;
		++wrongDetail;
		largest = std::max(largest, error);
		low = glm::min(low, voxel);
		high = glm::max(high, voxel);
		if (wrongDetail > 24) continue;
		UNSCOPED_INFO(
			"voxel " << voxel.x << ' ' << voxel.y << ' ' << voxel.z << " holds " << detail[index]
					 << " expected " << expected
		);
	}
	INFO(
		wrongDetail << " of " << detail.size() << " voxels, largest error " << largest << ", from " << low.x
					<< ' ' << low.y << ' ' << low.z << " to " << high.x << ' ' << high.y << ' ' << high.z
	);
	CHECK(wrongDetail == 0);
}

// A clipmap level whose box stops inside the cloud never shows what its texture
// held outside that box.
static void CheckDetailIgnoresStaleVoxels(test::FixtureDevice &fixture) {
	CloudDevice gpu{static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device)};
	gpu.Initialise();
	scene::WeatherCompute controls;
	controls.Seed = 38172;
	controls.CellSizeMetres = 1;
	controls.BaseHeightMetres = 0;
	controls.ThicknessMetres = 16;
	controls.ExtentMetres = {32, 16, 32};
	controls.Coverage = 1;
	controls.CondensateScale = .0003f;
	controls.VapourMixingRatio = controls.VapourScale;
	controls.BaseTemperatureCelsius = -50;
	controls.WindMetresPerSecond = {};
	controls.FeatureCells = 4;
	const auto compiled = weather::Compile(controls);
	REQUIRE(compiled);
	const auto time = weather::ResolveTime(weather::InitialAnchor(compiled->Definition), 251);
	REQUIRE(time);
	WeatherGpuGrid grid;
	grid.Origin = {-16, 0, -16};
	grid.Dimensions = {33, 17, 33};
	grid.BrickDimensions = {5, 3, 5};
	grid.CellCount = 33 * 17 * 33;
	grid.BrickCount = 75;
	scene::Camera camera;
	camera.NearPlane = .1f;
	camera.FarPlane = 100;
	camera.FieldOfViewRadians = .9f;
	// Below the layer, whose height is more than the finest level holds, so its
	// box ends under the layer's top.
	const glm::vec3 eye(0, -6, 14);
	const auto matrices =
		scene::ResolveCamera(core::CFrame::LookAt({eye.x, eye.y, eye.z}, {0, 12, 0}), camera, 1);
	WeatherRayUniforms rays{};
	rays.Eye = glm::vec4(eye, 0);
	rays.ClipToEye = PassUnclip::OfScene(matrices.ViewProjection, glm::vec3(rays.Eye));
	rays.Minimum = {-16, 0, -16, 1};
	rays.Maximum = {16, 16, 16, 100};
	rays.ColourExtinction = {.75f, .5f, .25f, weather::ExtinctionPerMetre(controls.CondensateScale)};
	rays.Sun = {0, -1, 0, 0};
	rays.Ambient = {1, 1, 1, 0};
	rays.Quality = {64, std::bit_cast<uint32_t>(controls.LodError), 0, std::bit_cast<uint32_t>(1.0f)};
	rays.Field = WeatherUniformsOf(compiled->Definition, *time, grid);
	WeatherRayUniforms planned = rays;
	PlanWeatherBake(planned);
	REQUIRE(
		(planned.DetailOrigin[0].y + planned.DetailVoxels[0].y) * planned.DetailOrigin[0].w < rays.Maximum.y
	);
	const auto reference = RenderClouds(gpu, rays, Pages(0, false), {}, 1, true, true, true);
	float contrast = 0;
	for (const auto &pixel : reference)
		contrast = std::max(contrast, 1.0f - pixel.w);
	REQUIRE(contrast > .2f);
	for (const bool cloudy : {false, true}) {
		// Every voxel of every level: empty, or far denser than any cloud, as
		// memory another resource used can read.
		WeatherRayUniforms stale = planned;
		// The detail noise of a cell this wide is -1 everywhere, so a negative
		// strength multiplies the density.
		stale.Texture.y = -1e4f;
		stale.BakeOrigin = glm::vec4(glm::vec3(cloudy ? -8.0f : 1000.0f), 1e6f);
		auto *command = SDL_AcquireGPUCommandBuffer(gpu.Device);
		REQUIRE(command);
		for (size_t level = 0; level < WeatherBake::DETAIL_LEVELS; ++level) {
			stale.DetailVoxels[level] = glm::vec4(glm::vec3(WeatherBake::DETAIL_CAPACITY), 1);
			REQUIRE(RecordWeatherDetail(
				command, gpu.Pipelines[4], gpu.Bake.Texture, gpu.Bake.Detail[level], gpu.Sampler, stale, level
			));
		}
		REQUIRE(SDL_SubmitGPUCommandBuffer(command));
		REQUIRE(SDL_WaitForGPUIdle(gpu.Device));
		Compare(
			reference,
			RenderClouds(gpu, rays, Pages(0, false), {}, 1, true, true, true),
			0,
			cloudy ? "cloud left outside the box" : "nothing left outside the box"
		);
	}
}

// At night a lamp brightens the cloud around it in its own colour, the cloud
// shades its far side, and a caster in front of the lamp shades the cloud.
static void CheckLocalLightsShadeClouds(test::FixtureDevice &fixture) {
	CloudDevice gpu{static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device)};
	gpu.Initialise();
	scene::WeatherCompute controls;
	controls.Seed = 38172;
	controls.CellSizeMetres = 1;
	controls.BaseHeightMetres = 0;
	controls.ThicknessMetres = 16;
	controls.ExtentMetres = {32, 16, 32};
	controls.Coverage = 1;
	controls.CondensateScale = .0003f;
	controls.VapourMixingRatio = controls.VapourScale;
	controls.BaseTemperatureCelsius = -50;
	controls.TemperatureVariationCelsius = controls.PressureVariationHectopascals = 0;
	controls.TurbulenceMetresPerSecond = controls.ShearMetresPerSecond = controls.LiftMetresPerSecond = 0;
	controls.WindMetresPerSecond = {};
	controls.FrontContrast = controls.GrowthRate = 0;
	controls.FeatureCells = 4;
	const auto compiled = weather::Compile(controls);
	REQUIRE(compiled);
	const auto time = weather::ResolveTime(weather::InitialAnchor(compiled->Definition), 251);
	REQUIRE(time);
	WeatherGpuGrid grid;
	grid.Origin = {-16, 0, -16};
	grid.Dimensions = {33, 17, 33};
	grid.BrickDimensions = {5, 3, 5};
	grid.CellCount = 33 * 17 * 33;
	grid.BrickCount = 75;
	scene::Camera camera;
	camera.NearPlane = .1f;
	camera.FarPlane = 100;
	camera.FieldOfViewRadians = .55f;
	const auto matrices = scene::ResolveCamera(core::CFrame::LookAt({0, 8, 24}, {0, 8, 0}), camera, 1);
	WeatherRayUniforms rays{};
	rays.Eye = {0, 8, 24, 0};
	rays.ClipToEye = PassUnclip::OfScene(matrices.ViewProjection, glm::vec3(rays.Eye));
	rays.Minimum = {-16, 0, -16, 1};
	rays.Maximum = {16, 16, 16, 100};
	rays.Sun = {0, -1, 0, 0};
	rays.Quality = {64, std::bit_cast<uint32_t>(controls.LodError), 0, std::bit_cast<uint32_t>(1.0f)};
	rays.Field = WeatherUniformsOf(compiled->Definition, *time, grid);
	const auto pages = Pages(0, false);
	const float extinction = weather::ExtinctionPerMetre(controls.CondensateScale);
	// Scattered light over a band of rows, of which row zero is the top.
	const auto lit = [&](const WeatherLocalLights &local, uint32_t from = 0, uint32_t to = EXTENT) {
		const auto image = RenderClouds(gpu, rays, pages, {}, 1, true, false, false, local);
		glm::vec3 total{};
		for (size_t pixel = size_t(from) * EXTENT; pixel < size_t(to) * EXTENT; ++pixel)
			total += glm::vec3(image[pixel]);
		return total;
	};
	LightUniforms lights{};
	lights.Count.x = 1;
	lights.Position[0] = {0, 8, 10, 30};
	lights.Colour[0] = {40, 20, 0, 0};
	lights.Direction[0].w = -1;
	LocalShadowUniforms shadows{};
	WeatherLocalLights local{&lights, &shadows, {}};
	rays.ColourExtinction = {1, 1, 1, extinction};
	CHECK(lit({}) == glm::vec3(0));
	const glm::vec3 lamp = lit(local);
	REQUIRE(lamp.x > 1);
	CHECK(lamp.y == Catch::Approx(lamp.x * .5f).epsilon(.01));
	CHECK(lamp.z == 0);

	// Out of reach, and a spot pointed away from the cloud.
	lights.Position[0] = {0, 80, 10, 30};
	CHECK(lit(local) == glm::vec3(0));
	lights.Position[0] = {0, 17, 0, 60};
	lights.Direction[0] = {0, 1, 0, .8f};
	CHECK(lit(local) == glm::vec3(0));
	lights.Direction[0] = {0, -1, 0, .8f};
	const float spot = lit(local).x;
	CHECK(spot > 0);
	lights.Direction[0] = {0, 0, 0, -1};
	CHECK(lit(local).x > spot);

	// A lamp over the cloud: the thicker the cloud, the darker its underside is
	// beside its top, because the light crosses the cloud to reach it.
	lights.Position[0] = {0, 40, 0, 200};
	const auto topOverBottom = [&] { return lit(local, 0, 11).x / lit(local, 22, EXTENT).x; };
	rays.ColourExtinction.w = extinction * .05f;
	const float thin = topOverBottom();
	rays.ColourExtinction.w = extinction * 10;
	const float thick = topOverBottom();
	INFO("top over bottom: thin=" << thin << " thick=" << thick);
	CHECK(thick > thin * 1.25f);

	// An atlas cleared to the near plane is a caster right in front of the lamp.
	rays.ColourExtinction.w = extinction;
	auto *command = SDL_AcquireGPUCommandBuffer(gpu.Device);
	REQUIRE(command);
	SDL_GPUTextureCreateInfo atlasInfo{};
	atlasInfo.type = SDL_GPU_TEXTURETYPE_2D;
	atlasInfo.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
	atlasInfo.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
	atlasInfo.width = atlasInfo.height = 16;
	atlasInfo.layer_count_or_depth = atlasInfo.num_levels = 1;
	const auto release = [&gpu](SDL_GPUTexture *texture) { gpu::ReleaseTexture(gpu.Device, texture); };
	std::unique_ptr<SDL_GPUTexture, decltype(release)> atlas(
		gpu::CreateTexture(gpu.Device, &atlasInfo), release
	);
	REQUIRE(atlas);
	Clear(command, atlas.get(), {0, 0, 0, 1});
	REQUIRE(SDL_SubmitGPUCommandBuffer(command));
	shadows.Atlas = {1, 1.0f / 16, 1.0f / 16 / 16, 0};
	local.Atlas = {atlas.get(), gpu.Sampler};
	CHECK(lit(local).x > 0);
	shadows.Near[0] = {.1f, 1, 0, 0};
	CHECK(lit(local) == glm::vec3(0));
}

TEST_CASE(
	"weather clouds stay sharp and smooth across page seams, voxel borders and long layers",
	"[render][gpu][weather][cloud-seams][.]"
) {
	test::FixtureDevice fixture;
	fixture.Initialise();
	CheckPackedPageSeams(fixture);
	CheckCameraInsideCloud(fixture);
	CheckBakedCloudsSmooth(fixture);
	CheckDetailIgnoresStaleVoxels(fixture);
	for (const float thickness : {10.0f, 80.0f})
		CheckBakesMatchCanonical(fixture, thickness);
}

TEST_CASE("local lights brighten weather clouds and are shadowed", "[render][gpu][weather][.]") {
	test::FixtureDevice fixture;
	fixture.Initialise();
	CheckLocalLightsShadeClouds(fixture);
}
