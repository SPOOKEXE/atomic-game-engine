// What a stored depth of the scene says, on every format a device may have.
#include "RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "SceneDepth.hpp"
#include "StageFixture.hpp"
#include "capture/SpatialDepth.hpp"
#include "upscale/UpscaleFrame.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/msl/Translate.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ViewportRay.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_stdinc.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.scene-depth")

namespace {
	using namespace engine;
	using namespace engine::render;

	struct NamedFormat {
		const char *Name;
		SDL_GPUTextureFormat Format;
	};
	constexpr std::array FORMATS{
		NamedFormat{"D32", SDL_GPU_TEXTUREFORMAT_D32_FLOAT},
		NamedFormat{"D24", SDL_GPU_TEXTUREFORMAT_D24_UNORM},
		NamedFormat{"D16", SDL_GPU_TEXTUREFORMAT_D16_UNORM},
	};

	// A device that has no finer depth than `format`, while this lives.
	struct FinestDepth {
		explicit FinestDepth(const char *format) {
			REQUIRE(SDL_setenv_unsafe("ATOMIC_RENDER_DEPTH_FORMAT", format, 1) == 0);
		}
		~FinestDepth() {
			SDL_unsetenv_unsafe("ATOMIC_RENDER_DEPTH_FORMAT");
		}
	};

	// Reads a depth image in each way the engine's shaders do.
	constexpr const char *READS = R"(#version 450
layout(local_size_x = 64) in;
layout(set = 0, binding = 0) uniform sampler2D nearestDepth;
layout(set = 0, binding = 1) uniform sampler2D filteredDepth;
layout(std430, set = 1, binding = 0) writeonly buffer Results { vec4 Values[]; } results;
void main() {
	uint index = gl_GlobalInvocationID.x;
	ivec2 size = textureSize(nearestDepth, 0);
	ivec2 pixel = ivec2(index % uint(size.x), (index / uint(size.x)) % uint(size.y));
	vec2 middle = (vec2(pixel) + 0.5) / vec2(size);
	// Spread evenly, and nearly never on the middle of a texel.
	vec2 between = fract(float(index) * vec2(0.754877666, 0.569840291));
	results.Values[index] = vec4(
		texelFetch(nearestDepth, pixel, 0).r, textureLod(nearestDepth, middle, 0.0).r,
		textureLod(filteredDepth, middle, 0.0).r, textureLod(filteredDepth, between, 0.0).r);
}
)";
	constexpr uint32_t READ_COUNT = 8192;

	// An empty depth image of `format`, read back through `READS`.
	std::vector<std::array<float, 4>> ReadEmpty(Renderer &renderer, SDL_GPUTextureFormat format) {
		auto *device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device);
		const auto formats = SDL_GetGPUShaderFormats(device);
		ShaderCompiler compiler;
		const auto compiled = compiler.Compile(READS, ShaderStage::Compute, "depth-reads.comp");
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
			REQUIRE_FALSE(translated.Failed);
			metal = std::move(translated.Source);
			info.code = reinterpret_cast<const Uint8 *>(metal.data());
			info.code_size = metal.size();
			info.entrypoint = msl::ENTRY_POINT;
			info.format = SDL_GPU_SHADERFORMAT_MSL;
		}
		info.num_samplers = 2;
		info.num_readwrite_storage_buffers = 1;
		info.threadcount_x = 64;
		info.threadcount_y = info.threadcount_z = 1;
		const auto releasePipeline = [device](SDL_GPUComputePipeline *made) {
			SDL_ReleaseGPUComputePipeline(device, made);
		};
		std::unique_ptr<SDL_GPUComputePipeline, decltype(releasePipeline)> pipeline(
			SDL_CreateGPUComputePipeline(device, &info), releasePipeline
		);
		REQUIRE(pipeline);

		SDL_GPUTextureCreateInfo textureInfo{};
		textureInfo.type = SDL_GPU_TEXTURETYPE_2D;
		textureInfo.format = format;
		textureInfo.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		textureInfo.width = 97;
		textureInfo.height = 61;
		textureInfo.layer_count_or_depth = textureInfo.num_levels = 1;
		const auto releaseTexture = [device](SDL_GPUTexture *made) { gpu::ReleaseTexture(device, made); };
		std::unique_ptr<SDL_GPUTexture, decltype(releaseTexture)> depth(
			gpu::CreateTexture(device, &textureInfo), releaseTexture
		);
		constexpr uint32_t BYTES = READ_COUNT * 4 * sizeof(float);
		SDL_GPUBufferCreateInfo bufferInfo{};
		bufferInfo.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
		bufferInfo.size = BYTES;
		const auto releaseBuffer = [device](SDL_GPUBuffer *made) { gpu::ReleaseBuffer(device, made); };
		std::unique_ptr<SDL_GPUBuffer, decltype(releaseBuffer)> rows(
			gpu::CreateBuffer(device, &bufferInfo), releaseBuffer
		);
		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		transferInfo.size = BYTES;
		const auto releaseTransfer = [device](SDL_GPUTransferBuffer *made) {
			gpu::ReleaseTransferBuffer(device, made);
		};
		std::unique_ptr<SDL_GPUTransferBuffer, decltype(releaseTransfer)> download(
			gpu::CreateTransferBuffer(device, &transferInfo), releaseTransfer
		);
		REQUIRE(depth);
		REQUIRE(rows);
		REQUIRE(download);

		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command != nullptr);
		SDL_GPUDepthStencilTargetInfo cleared{};
		cleared.texture = depth.get();
		cleared.clear_depth = SceneDepth::EMPTY;
		cleared.load_op = SDL_GPU_LOADOP_CLEAR;
		cleared.store_op = SDL_GPU_STOREOP_STORE;
		cleared.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		cleared.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		SDL_EndGPURenderPass(SDL_BeginGPURenderPass(command, nullptr, 0, &cleared));
		const SDL_GPUStorageBufferReadWriteBinding written{rows.get(), false, 0, 0, 0};
		SDL_GPUComputePass *pass = SDL_BeginGPUComputePass(command, nullptr, 0, &written, 1);
		REQUIRE(pass != nullptr);
		SDL_BindGPUComputePipeline(pass, pipeline.get());
		// The sky reads through the second, whose filter is linear.
		const auto &state = RendererAccess::State(renderer);
		const std::array samplers{
			SDL_GPUTextureSamplerBinding{depth.get(), state->Textures.PixelSampler()},
			SDL_GPUTextureSamplerBinding{depth.get(), state->SurfaceSampler},
		};
		SDL_BindGPUComputeSamplers(pass, 0, samplers.data(), uint32_t(samplers.size()));
		SDL_DispatchGPUCompute(pass, READ_COUNT / 64, 1, 1);
		SDL_EndGPUComputePass(pass);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		const SDL_GPUBufferRegion source{rows.get(), 0, BYTES};
		const SDL_GPUTransferBufferLocation destination{download.get(), 0};
		SDL_DownloadFromGPUBuffer(copy, &source, &destination);
		SDL_EndGPUCopyPass(copy);
		SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		REQUIRE(fence != nullptr);
		const bool done = SDL_WaitForGPUFences(device, true, &fence, 1);
		SDL_ReleaseGPUFence(device, fence);
		REQUIRE(done);
		const void *mapped = SDL_MapGPUTransferBuffer(device, download.get(), false);
		REQUIRE(mapped != nullptr);
		std::vector<std::array<float, 4>> found(READ_COUNT);
		std::memcpy(found.data(), mapped, BYTES);
		SDL_UnmapGPUTransferBuffer(device, download.get());
		return found;
	}
}

// `NothingDrawn` takes the cleared value and nothing short of it, so a device that gave back a
// little less would have no sky. A floor of 100 km under an eye 2 km up ends just below the horizon.
TEST_CASE("an empty pixel is sky and far ground is not, on every depth format", "[render][gpu]") {
	constexpr int WIDTH = 320, HEIGHT = 240;
	for (const NamedFormat &format : FORMATS) {
		INFO(format.Name);
		const FinestDepth finest(format.Name);
		test::FixtureDevice fixture;
		fixture.Initialise();
		if (RendererAccess::State(fixture.Render)->DepthFormat != format.Format) {
			WARN(format.Name << " is not a depth format of this device");
			continue;
		}

		graph::RenderGraph graph;
		core::Name offender;
		const core::Name pipeline("scene-depth");
		REQUIRE(
			graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok
		);
		REQUIRE(fixture.Render.SetPipeline(pipeline, graph));
		scene::DrawInstance floor;
		floor.Source = 1;
		floor.Frame.Position = {0.0f, -1.0f, 0.0f};
		floor.HalfExtent = {150'000.0f, 1.0f, 150'000.0f};
		floor.Tint = {0.7f, 0.4f, 0.2f};
		floor.CastShadow = false;
		SceneTarget target{WIDTH, HEIGHT};
		View view;
		view.World = 91;
		view.WorldName = core::Name("scene-depth-world");
		view.Pipeline = pipeline;
		view.Target = &target;
		view.OverrideLighting = true;
		view.Lighting.Direct = {1.6f, 1.6f, 1.6f};
		view.Lighting.Ambient = {0.3f, 0.3f, 0.3f};
		view.Lighting.Direction = core::Vector3{-0.3f, -0.9f, -0.2f}.Unit();
		// The sky pass leaves what it takes for sky empty, so alpha tells the two apart.
		view.TransparentBackground = true;
		view.Camera.NearPlane = 0.1f;
		view.Camera.FarPlane = 100'000.0f;
		view.Camera.FieldOfViewRadians = 0.2f;
		view.CameraFrame = core::CFrame::LookAt({0, 2000, 0}, {0, 2000, -1000});
		view.Instances = std::span(&floor, 1);
		OverlayImage overlay;
		for (int frame = 0; frame < 4; ++frame)
			REQUIRE(fixture.Render.Render({&view, 1}, overlay, nullptr, true).Submitted);
		const uint64_t token = RequestSceneCapture(fixture.Render, SceneCaptureRequest{.ViewSlot = 0});
		REQUIRE(fixture.Render.Render({&view, 1}, overlay, nullptr, true).Submitted);
		const auto taken = TakeSceneCapture(fixture.Render, token);
		REQUIRE(taken);
		REQUIRE(taken->Pixels.size() == size_t(WIDTH) * HEIGHT * 4);

		size_t sky = 0, skyMissed = 0, ground = 0, groundMissed = 0;
		const double scale = std::tan(0.1) / (HEIGHT * 0.5);
		for (int y = 0; y < HEIGHT; ++y) {
			const double down = (y + 0.5 - HEIGHT * 0.5) * scale;
			// The metres to the floor straight ahead. Between 80 and 120 km lies the far plane.
			const double away = down > 0.0 ? 2000.0 / down : INFINITY;
			// Sixteen bits end long before the horizon does.
			const double told = format.Format == SDL_GPU_TEXTUREFORMAT_D16_UNORM ? 0.0 : 80'000.0;
			for (int x = 0; x < WIDTH; ++x) {
				const uint8_t alpha = taken->Pixels[(size_t(y) * WIDTH + size_t(x)) * 4 + 3];
				if (away > 120'000.0) ++sky, skyMissed += alpha != 0;
				if (away < told) ++ground, groundMissed += alpha == 0;
			}
		}
		const auto reads = ReadEmpty(fixture.Render, format.Format);
		constexpr std::array WAYS{"fetched", "nearest", "filtered at texels", "filtered between"};
		std::array<size_t, 4> drawn{};
		std::array<float, 4> most{};
		for (const auto &row : reads)
			for (size_t way = 0; way < 4; ++way) {
				drawn[way] += row[way] != SceneDepth::EMPTY;
				most[way] = std::max(most[way], row[way]);
			}
		if (std::getenv("DEPTH_TABLE") != nullptr) {
			std::printf(
				"%s: %zu of %zu sky pixels not sky, %zu of %zu ground pixels taken for sky\n",
				format.Name,
				skyMissed,
				sky,
				groundMissed,
				ground
			);
			for (size_t way = 0; way < 4; ++way)
				std::printf(
					"%s: %s, %zu of %u not empty, most %.9g\n",
					format.Name,
					WAYS[way],
					drawn[way],
					READ_COUNT,
					double(most[way])
				);
		}
		CHECK(sky > 30'000);
		CHECK(skyMissed == 0);
		CHECK(groundMissed == 0);
		for (size_t way = 0; way < 4; ++way) {
			INFO(WAYS[way] << ", most " << most[way]);
			CHECK(drawn[way] == 0);
		}
	}
}

// A pick asks how deep the picture is at a pixel and compares that with its own projection. So the
// answer runs from 0 at the near plane to 1, however the image itself is stored.
TEST_CASE("a pick reads how deep the picture is, on every depth format", "[render][gpu]") {
	constexpr uint32_t SIZE = 64;
	for (const NamedFormat &format : FORMATS) {
		INFO(format.Name);
		const FinestDepth finest(format.Name);
		test::FixtureDevice fixture;
		fixture.Initialise();
		if (RendererAccess::State(fixture.Render)->DepthFormat != format.Format) {
			WARN(format.Name << " is not a depth format of this device");
			continue;
		}
		graph::RenderGraph graph;
		core::Name offender;
		const core::Name pipeline("pick-depth");
		REQUIRE(
			graph::Build(graph::FlatDocument(graph::DefaultPbrDocument()), graph, offender) ==
			graph::PipelineDocumentStatus::Ok
		);
		REQUIRE(fixture.Render.SetPipeline(pipeline, graph));
		ecs::Store world("pick-depth");
		// A box in front of the left half, a wall behind the lower half, and sky above it.
		std::array<scene::DrawInstance, 2> rows;
		rows[0].Source = 1;
		rows[0].Frame.Position = {-2.0f, 0.0f, -3.0f};
		rows[0].HalfExtent = {2.0f, 4.0f, 0.5f};
		rows[1].Source = 2;
		rows[1].Frame.Position = {0.0f, -40.0f, -31.0f};
		rows[1].HalfExtent = {60.0f, 40.0f, 1.0f};
		const SceneTarget target{SIZE, SIZE};
		View view;
		view.Target = &target;
		view.World = 92;
		view.WorldName = core::Name("pick-depth-world");
		view.SpatialStoreIdentity = world.Identity();
		view.SpatialSnapshotSequence = 7;
		view.SnapshotLayersKnown = true;
		view.CaptureSpatialDepth = true;
		view.Pipeline = pipeline;
		view.Instances = rows;
		view.CameraFrame = core::CFrame::LookAt({0, 0, 0}, {0, 0, -1});
		view.Camera.NearPlane = 0.1f;
		view.Camera.FarPlane = 100.0f;
		view.Camera.FieldOfViewRadians = 1.0f;
		OverlayImage overlay;
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
		REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device)));
		fixture.Render.PumpCompute();
		const SpatialDepthFrameKey key = fixture.Render.SceneFrameResult(0).SpatialDepth;
		const auto info = SpatialDepthInfo(fixture.Render, key);
		REQUIRE(info.has_value());

		struct Pick {
			const char *Name;
			uint32_t X, Y;
			// The distance of the face seen there, and none for the sky.
			float Away;
		};
		for (const Pick &pick :
			 {Pick{"box", 16, 40, 2.5f}, Pick{"wall", 48, 44, 30.0f}, Pick{"sky", 48, 10, 0.0f}}) {
			INFO(pick.Name);
			const uint64_t token = QueueSpatialDepth(fixture.Render, key, pick.X, pick.Y);
			REQUIRE(token != 0);
			auto sample = TakeSpatialDepth(fixture.Render, key, token);
			for (int wait = 0; wait < 5000 && sample.Status == SpatialDepthReadbackStatus::Pending; ++wait) {
				SDL_Delay(1);
				sample = TakeSpatialDepth(fixture.Render, key, token);
			}
			REQUIRE(sample.Status == SpatialDepthReadbackStatus::Ready);
			const glm::vec4 clip = info->ViewProjection * glm::vec4(0.0f, 0.0f, -pick.Away, 1.0f);
			const float expected = pick.Away > 0.0f ? clip.z / clip.w : 1.0f;
			INFO("read " << sample.Depth << ", expected " << expected);
			CHECK(std::abs(sample.Depth - expected) < 2e-5f);
		}
	}
}

namespace {
	// What a `raster` or a `dispatch` shader of a game does with a depth: finds the place of its
	// pixel with the matrix it is given, and that place's depth again. The first image is the place
	// over 16 m, and one in the last channel where nothing was drawn. The second is the depth, the
	// same read through the node's other input, the corner of the sun's map, and how far the depth
	// lies from that of the place, in thousandths.
	constexpr std::string_view AUTHOR_BLOCK = R"glsl(uniform Pass {
	mat4 ViewProjection; mat4 InverseViewProjection; vec4 Target; vec4 View;
} pass;
void Look(vec2 uv, out vec4 place, out vec4 said) {
	float raw = texture(depth, uv).r;
	vec4 world = pass.InverseViewProjection * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, raw, 1.0);
	vec4 again = pass.ViewProjection * vec4(world.xyz / world.w, 1.0);
	place = vec4(world.xyz / world.w / 16.0, raw >= 1.0 ? 1.0 : 0.0);
	said = vec4(raw, texture(other, uv).r, texture(sun, vec2(0.0)).r, (raw - again.z / again.w) * 1000.0);
}
)glsl";

	std::string AuthorFrame() {
		const std::string raster = std::string(R"glsl(#version 450
layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outPlace;
layout(location = 1) out vec4 outSaid;
layout(set = 2, binding = 0) uniform sampler2D depth;
layout(set = 2, binding = 1) uniform sampler2D sun;
layout(set = 2, binding = 2) uniform sampler2D other;
layout(set = 3, binding = 0, std140) )glsl") +
								   std::string(AUTHOR_BLOCK) +
								   "void main() { Look(inUv, outPlace, outSaid); }\n";
		const std::string dispatch = std::string(R"glsl(#version 450
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2D depth;
layout(set = 0, binding = 1) uniform sampler2D sun;
layout(set = 0, binding = 2) uniform sampler2D other;
layout(set = 1, binding = 0, rgba16f) writeonly uniform image2D outPlace;
layout(set = 1, binding = 1, rgba16f) writeonly uniform image2D outSaid;
layout(set = 2, binding = 0, std140) )glsl") +
									 std::string(AUTHOR_BLOCK) + R"glsl(void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, ivec2(pass.Target.xy)))) return;
	vec4 place, said;
	Look((vec2(pixel) + 0.5) * pass.Target.zw, place, said);
	imageStore(outPlace, pixel, place);
	imageStore(outSaid, pixel, said);
}
)glsl";
		graph::PipelineDocument document;
		core::Name offender;
		REQUIRE(
			graph::Read(graph::Write(graph::DefaultPbrDocument()), document, offender) ==
			graph::PipelineDocumentStatus::Ok
		);
		using Edit = graph::Edit;
		for (const auto &[kind, source, images] :
			 {std::tuple{"raster", &raster, graph::ResourceKind::Colour},
			  std::tuple{"dispatch", &dispatch, graph::ResourceKind::Storage}}) {
			const core::Name place(std::string(kind) + "-place"), said(std::string(kind) + "-said");
			for (const core::Name name : {place, said})
				document.Record(
					Edit{
						.Kind = graph::EditKind::AddResource,
						.Name = name,
						.Resource = images,
						.Format = graph::ResourceFormat::RGBA16F
					}
				);
			document.Record(
				Edit{
					.Kind = graph::EditKind::AddNode,
					.Name = core::Name(std::string("author-") + kind),
					.NodeKind = core::Name(kind),
					.Scope = graph::NodeScope::View
				}
			);
			for (const char *read : {"depth", "shadow", "depth"})
				document.Record(Edit{.Kind = graph::EditKind::Reads, .Target = core::Name(read)});
			for (const core::Name name : {place, said})
				document.Record(Edit{.Kind = graph::EditKind::Writes, .Target = name});
			document.Record(
				Edit{.Kind = graph::EditKind::Set, .Key = core::Name("source"), .Value = *source}
			);
			document.Record(
				Edit{.Kind = graph::EditKind::Set, .Key = core::Name("uniforms"), .Value = "view"}
			);
		}
		// What was added follows the frame, and belongs with the view's own nodes.
		const std::string frame = graph::Write(graph::DefaultPbrDocument()), all = graph::Write(document);
		REQUIRE(all.starts_with(frame));
		std::string text = test::BeforeOutput(frame, all.substr(frame.size()));
		for (const char *image : {"raster-place", "raster-said", "dispatch-place", "dispatch-said"})
			text += test::ExportNode(std::string(image) + "-export", image);
		return text;
	}
}

// Whichever way the depth of a scene is stored, a shader a game brought reads 0 at the near plane
// and 1 at the far one, and the matrices it is given agree with that.
TEST_CASE("a game's own shader reads the depth it was promised", "[render][gpu]") {
	// Whole tiles of 64, or the image is larger than the picture, which a game has to know.
	constexpr uint32_t WIDTH = 320, HEIGHT = 192;
	test::Stage stage(WIDTH, HEIGHT);
	stage.Use(AuthorFrame());
	stage.View.Camera.NearPlane = 0.5f, stage.View.Camera.FarPlane = 1000.0f;
	stage.View.Lighting.Direct = {1, 1, 1};
	stage.View.Lighting.Direction = core::Vector3{0.2f, -0.9f, -0.3f}.Unit();
	// A floor at nought and a wall across it, with sky over the wall.
	stage.Add({0, 0, 0}, test::UPWARDS, {60, 60}, {0.5f, 0.5f, 0.5f});
	stage.Add({0, 1.5f, -8}, glm::quat(1, 0, 0, 0), {60, 3}, {0.5f, 0.5f, 0.5f});
	const core::CFrame eye = core::CFrame::LookAt({1, 3, 4}, {0, 2.2f, -8});
	stage.View.CameraFrame = eye;
	for (int frame = 0; frame < 3; ++frame)
		REQUIRE(stage.Draw().Submitted);
	for (const char *kind : {"raster", "dispatch"}) {
		INFO(kind);
		const test::HdrImage place = stage.Capture((std::string(kind) + "-place-export").c_str());
		const test::HdrImage said = stage.Capture((std::string(kind) + "-said-export").c_str());
		REQUIRE(place.Width == WIDTH);
		size_t floor = 0, wall = 0, sky = 0, wrong = 0;
		for (uint32_t y = 0; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x) {
				const size_t pixel = size_t(y) * WIDTH + x;
				const glm::vec4 found = place.Pixels[pixel], told = said.Pixels[pixel];
				if (found.w > 0.5f) {
					++sky;
					wrong += told.x != 1.0f || told.y != 1.0f;
					continue;
				}
				const core::Vector3 at{found.x * 16, found.y * 16, found.z * 16};
				const bool stands = at.Y > 0.05f;
				++(stands ? wall : floor);
				const float ahead = (at - eye.Position).Dot(eye.LookVector());
				const float promised = 1000.0f / 999.5f * (1.0f - 0.5f / ahead);
				wrong += std::abs(stands ? at.Z + 8.0f : at.Y) > 0.05f ||
						 std::abs(told.x - promised) > 0.002f || std::abs(told.w) > 0.01f || told.y != told.x;
			}
		INFO(floor << " floor, " << wall << " wall, " << sky << " sky, " << wrong << " wrong");
		CHECK(floor > 5000);
		CHECK(wall > 5000);
		CHECK(sky > 5000);
		CHECK(wrong == 0);
		// The sun's map is nobody's scene, and nothing stands in its corner.
		CHECK(said.Pixels[0].z == 1.0f);
	}
}

// The Studio shows a depth as a grey somebody can read: darker is nearer, the sky is white, and a
// wall twice as far off is lighter by the same step wherever it stands.
TEST_CASE("the preview of a depth is a grey that grows with the distance", "[render][gpu][preview]") {
	constexpr uint32_t WIDTH = 256, HEIGHT = 128;
	test::Stage stage(WIDTH, HEIGHT);
	stage.Use(AuthorFrame());
	scene::Camera &lens = stage.View.Camera;
	lens.NearPlane = 0.5f, lens.FarPlane = 512.0f;
	lens.OrthographicSize = 40.0f;
	stage.View.Lighting.Direct = {1, 1, 1};
	stage.View.Lighting.Direction = core::Vector3{0.0f, -0.6f, -0.8f}.Unit();
	const core::Name depth("depth");
	Renderer &renderer = stage.Fixture.Render;
	const bool encoded = test::PresentationIsSrgb(renderer);
	scene::DrawInstance &wall = stage.Add({0, 0, -8}, glm::quat(1, 0, 0, 0), {4, 4}, {0.5f, 0.5f, 0.5f});
	for (int frame = 0; frame < 3; ++frame)
		REQUIRE(stage.Draw().Submitted);
	for (const bool parallel : {false, true}) {
		lens.Projection =
			parallel ? scene::CameraProjection::Orthographic : scene::CameraProjection::Perspective;
		for (const float away : {2.0f, 8.0f, 32.0f, 128.0f}) {
			INFO((parallel ? "parallel rays, " : "a lens, ") << away << " m");
			wall.Frame.Position = {0, 0, -away};
			const float half = parallel ? 5.0f : away * 0.5f;
			wall.HalfExtent = {half, half, 0.5f};
			const auto shown = [&](bool reversed) {
				RefreshResourcePreview(renderer, stage.View.Pipeline, depth, stage.View.Slot, reversed);
				REQUIRE(stage.Draw().Submitted);
				auto *const texture = static_cast<SDL_GPUTexture *>(
					renderer.ResourcePreviewTexture(stage.View.Pipeline, depth, stage.View.Slot)
				);
				const test::CapturedImage image = test::CaptureTexture(
					renderer, texture, depth, WIDTH, HEIGHT, test::ImageFormat::Rgba8Unorm
				);
				const auto grey = [&](uint32_t x, uint32_t y) {
					const std::byte *const pixel = &image.Bytes[y * image.RowStrideBytes + x * size_t(4)];
					CHECK(pixel[0] == pixel[1]);
					CHECK(pixel[1] == pixel[2]);
					const float value = std::to_integer<int>(pixel[0]) / 255.0f;
					return encoded ? std::pow((value + 0.055f) / 1.055f, 2.4f) : value;
				};
				return std::pair(grey(WIDTH / 2, HEIGHT / 2), grey(4, 4));
			};
			const auto [middle, corner] = shown(false);
			const float wanted = parallel ? (away - 0.5f) / 511.5f : std::log2(away / 0.5f) / 10.0f;
			CHECK(std::abs(middle - wanted) < 0.012f);
			CHECK(corner == 1.0f);
			if (away == 8.0f) CHECK(std::abs(shown(true).first - (1.0f - wanted)) < 0.012f);
		}
	}
}

// A click is a ray worked out on the CPU, and a screenshot of the depth is metres worked out on the GPU
// from what the picture stored. So what the ray of a pixel hits is as far ahead as the screenshot says,
// from a hand's breadth to eighteen kilometres, and a click on the sky hits nothing.
TEST_CASE("a click reaches what the picture and its depth show there", "[render][gpu]") {
	constexpr uint32_t WIDTH = 320, HEIGHT = 192;
	test::Stage stage(WIDTH, HEIGHT);
	stage.Use(
		graph::Write(graph::DefaultPbrDocument()) +
		"node \"click-export\" \"capture\" frame\nreads \"wormholed\" \"source\"\n"
		"reads \"linear-depth\" \"depth\"\nset \"capture.mode\" \"every-frame\"\n"
	);
	struct Box {
		core::Vector3 Middle, Half;
	};
	const std::array boxes{
		Box{{-0.2f, 0.1f, -0.7f}, {0.1f, 0.1f, 0.1f}},
		Box{{3, 0, -30}, {4, 5, 2}},
		Box{{-140, 0, -1000}, {110, 150, 40}},
		Box{{4000, 500, -18000}, {3000, 2500, 300}},
	};
	for (const Box &box : boxes) {
		scene::DrawInstance row;
		row.Source = stage.Rows.size() + 1;
		row.Frame.Position = box.Middle;
		row.HalfExtent = box.Half;
		stage.Rows.push_back(row);
	}
	const core::CFrame eye = core::CFrame::LookAt({0.1f, 0.4f, 0.2f}, {0.6f, 0.2f, -9});
	stage.View.CameraFrame = eye;
	for (const scene::CameraProjection projection :
		 {scene::CameraProjection::Perspective, scene::CameraProjection::Orthographic}) {
		const bool parallel = projection == scene::CameraProjection::Orthographic;
		INFO((parallel ? "parallel rays" : "an eye"));
		scene::Camera &lens = stage.View.Camera;
		lens.FieldOfViewRadians = 1.0f;
		lens.NearPlane = 0.1f, lens.FarPlane = 100'000.0f;
		lens.Projection = projection, lens.OrthographicSize = 12.0f;
		for (int frame = 0; frame < 3; ++frame)
			REQUIRE(stage.Draw().Submitted);
		const uint64_t token = QueueResourceImage(
			stage.Fixture.Render, stage.View.Pipeline, core::Name("click-export"), stage.View.Slot
		);
		REQUIRE(token != 0);
		REQUIRE(stage.Draw().Submitted);
		std::optional<ResourceImage> shot;
		for (int tries = 0; tries < 10000 && !shot; ++tries) {
			shot = TakeResourceImage(stage.Fixture.Render, token);
			if (!shot) SDL_Delay(1);
		}
		REQUIRE(shot);
		REQUIRE(shot->Status == ResourceImageStatus::Ok);
		REQUIRE(shot->Depth.size() == size_t(WIDTH) * HEIGHT * sizeof(float));
		std::vector<float> metres(size_t(WIDTH) * HEIGHT);
		std::memcpy(metres.data(), shot->Depth.data(), shot->Depth.size());

		const scene::CameraViewport viewport{eye, lens, {float(WIDTH), float(HEIGHT)}};
		// The box a point of the image shows, none for the sky, and how far ahead it is.
		const auto click = [&](float x, float y) {
			const core::Ray ray = scene::ViewportPointToRay(viewport, {x, y});
			std::pair<size_t, float> hit{boxes.size(), lens.FarPlane};
			for (size_t index = 0; index < boxes.size(); ++index) {
				const core::Vector3 from = boxes[index].Middle - ray.Origin;
				float enter = 0.0f, leave = 1e9f;
				for (const auto &[middle, half, way] :
					 {std::array{from.X, boxes[index].Half.X, ray.Direction.X},
					  std::array{from.Y, boxes[index].Half.Y, ray.Direction.Y},
					  std::array{from.Z, boxes[index].Half.Z, ray.Direction.Z}}) {
					const float one = (middle - half) / way, other = (middle + half) / way;
					enter = std::max(enter, std::min(one, other));
					leave = std::min(leave, std::max(one, other));
				}
				const float ahead = (ray.Origin + ray.Direction * enter - eye.Position).Dot(eye.LookVector());
				if (enter < leave && ahead > lens.NearPlane && ahead < hit.second) hit = {index, ahead};
			}
			return hit;
		};
		std::array<size_t, boxes.size() + 1> seen{};
		size_t wrong = 0;
		float worst = 0.0f;
		for (uint32_t y = 0; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x) {
				const float left = float(x), top = float(y);
				const auto [box, ahead] = click(left + 0.5f, top + 0.5f);
				// An edge that runs through the pixel is for neither to say.
				if (click(left - 0.5f, top - 0.5f).first != box ||
					click(left + 1.5f, top - 0.5f).first != box ||
					click(left - 0.5f, top + 1.5f).first != box ||
					click(left + 1.5f, top + 1.5f).first != box)
					continue;
				++seen[box];
				const float off = std::abs(metres[size_t(y) * WIDTH + x] - ahead);
				worst = std::max(worst, off / ahead);
				// Parallel rays have the same steps everywhere, a hundred kilometres of them.
				wrong += off > ahead * 1e-4f + (parallel ? 0.02f : 0.001f);
			}
		INFO(
			"pixels of each box and the sky " << seen[0] << ' ' << seen[1] << ' ' << seen[2] << ' ' << seen[3]
											  << ' ' << seen[4] << ", " << wrong
											  << " wrong, the worst off by " << worst << " of its distance"
		);
		CHECK(wrong == 0);
		CHECK(seen[1] > 1000);
		CHECK(seen[3] > 1000);
		CHECK(seen[4] > 1000);
		// Parallel rays show the hand's box three pixels wide, and pass the hill beside the third.
		if (!parallel) {
			CHECK(seen[0] > 50);
			CHECK(seen[2] > 1000);
		}
	}
}

// Eighteen kilometres off, with the usual near plane, two walls a metre apart are drawn in the order
// they stand in, and a lamp between a wall and the eye lights the circle in front of it. The lamp is
// found from the stored depth, so the circle is gone where that is hundreds of metres out.
TEST_CASE("walls eighteen kilometres off sort and take the light of their lamp", "[render][gpu]") {
	constexpr uint32_t WIDTH = 240, HEIGHT = 160;
	constexpr float AWAY = 18'000.0f, METRES = 320.0f;
	for (const bool nearFirst : {true, false}) {
		INFO((nearFirst ? "the nearer wall first" : "the farther wall first"));
		test::Stage stage(WIDTH, HEIGHT);
		stage.Use(test::Raster());
		stage.View.Camera.NearPlane = 0.1f, stage.View.Camera.FarPlane = 100'000.0f;
		stage.View.Camera.FieldOfViewRadians = 2.0f * std::atan(METRES / 2 / AWAY);
		stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.2f, 0.2f, 0.2f};
		// The eye is as far from the origin as the walls are, so neither has the finer places.
		stage.View.CameraFrame = core::CFrame::LookAt({0, 0, AWAY / 2}, {0, 0, 0});
		for (const bool nearer : {nearFirst, !nearFirst})
			stage.Add(
				{0, 0, -AWAY / 2 - (nearer ? 0.0f : 1.0f)},
				glm::quat(1, 0, 0, 0),
				{2 * METRES, 2 * METRES},
				nearer ? core::Color3{0.8f, 0.1f, 0.1f} : core::Color3{0.1f, 0.8f, 0.1f}
			);
		const auto look = [&](const char *name) {
			for (int frame = 0; frame < 3; ++frame)
				REQUIRE(stage.Draw().Submitted);
			const test::HdrImage image = stage.Capture("image-export");
			image.Save(std::string("far-walls-") + name + (nearFirst ? "-near-first" : "-far-first"));
			return image;
		};
		const test::HdrImage dark = look("dark");
		stage.Lights.push_back(
			SceneLight{.Position = {0, 0, -AWAY / 2 + 20}, .Range = 80.0f, .Colour = {1000, 1000, 1000}}
		);
		const test::HdrImage lit = look("lit");
		size_t wrongWall = 0, inside = 0, unlit = 0, outside = 0, stray = 0;
		for (uint32_t y = 0; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x) {
				const glm::vec3 before = dark.At(x, y), after = lit.At(x, y);
				wrongWall += before.r < 2 * before.g;
				const float metre = METRES / float(HEIGHT);
				const float off =
					metre * glm::length(
								glm::vec2(float(x) + 0.5f, float(y) + 0.5f) - glm::vec2(WIDTH, HEIGHT) * 0.5f
							);
				// The lamp's ball cuts the wall in a circle of 77 metres, and is faint at its edge.
				if (off < 40.0f) ++inside, unlit += after.r < before.r * 1.2f;
				if (off > 82.0f) ++outside, stray += after.r > before.r * 1.02f;
			}
		INFO(
			wrongWall << " pixels of the farther wall, " << unlit << " of " << inside << " unlit, " << stray
					  << " of " << outside << " lit from nowhere"
		);
		CHECK(wrongWall == 0);
		CHECK(unlit == 0);
		CHECK(stray == 0);
	}
}

// Two sheets as far apart as an eyelid and its eye, seen from as near as a face is and as far from the
// origin as a world is used. A 32 bit place has steps of half a millimetre there, and each corner is
// rounded by itself. A depth that is nought at the near plane makes that as many times worse as the
// sheets are farther off than the near plane, which is 23 here.
TEST_CASE("sheets two millimetres apart stay whole kilometres from the origin", "[render][gpu]") {
	constexpr uint32_t WIDTH = 320, HEIGHT = 200;
	constexpr int ACROSS = 12, DOWN = 7;
	constexpr float AWAY = 2.3f, LENS = 0.87f;
	const glm::vec3 eye(7680.0f, 41.3f, 317.7f);
	test::Stage stage(WIDTH, HEIGHT);
	stage.Use(test::Raster());
	stage.View.Camera.NearPlane = 0.1f, stage.View.Camera.FarPlane = 100'000.0f;
	stage.View.Camera.FieldOfViewRadians = LENS;
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.2f, 0.2f, 0.2f};
	struct Seen {
		size_t Upper = 0, Lower = 0;
	};
	const auto look = [&](glm::vec3 towards, float gap, bool covered) {
		const glm::quat turn = glm::quatLookAt(glm::normalize(towards), glm::vec3(0, 1, 0));
		stage.View.CameraFrame = core::CFrame({eye.x, eye.y, eye.z}, turn);
		stage.Rows.clear();
		const float high = 2.0f * AWAY * std::tan(LENS / 2), wide = high * float(WIDTH) / float(HEIGHT);
		for (int pair = 0; pair < ACROSS * DOWN; ++pair) {
			const glm::vec3 middle(
				(float(pair % ACROSS) + 0.5f) / float(ACROSS) * wide - wide / 2,
				(float(pair / ACROSS) + 0.5f) / float(DOWN) * high - high / 2,
				-AWAY
			);
			// No two lean the same way, so no two are rounded the same way.
			const float way = 2.4f * float(pair), much = 0.6f * glm::fract(0.618f * float(pair));
			const glm::quat leans =
				turn * glm::angleAxis(much, glm::vec3(std::cos(way), std::sin(way), 0.0f));
			const glm::vec3 place = eye + turn * middle, under = leans * glm::vec3(0, 0, -gap);
			if (covered) stage.Add(place, leans, {0.16f, 0.16f}, {0.8f, 0.05f, 0.05f});
			// Smaller, so that nothing of it shows beside the upper one.
			stage.Add(place + under, leans, {0.1f, 0.1f}, {0.05f, 0.8f, 0.05f});
		}
		REQUIRE(stage.Draw().Submitted);
		const test::HdrImage image = stage.Capture("image-export");
		image.Save("sheets-" + std::to_string(int(gap * 1e5f)) + (covered ? "" : "-lower"));
		Seen seen;
		for (uint32_t y = 0; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x) {
				const glm::vec3 light = image.At(x, y);
				seen.Upper += light.r > 3 * light.g && light.r > 3 * light.b;
				seen.Lower += light.g > 3 * light.r && light.g > 3 * light.b;
			}
		return seen;
	};
	// Along the way the origin lies, nearly across it, and with no axis alike.
	const std::array ways{glm::vec3(1, -0.2f, 0.3f), glm::vec3(0.3f, -0.4f, -1), glm::vec3(1, 1, 1)};
	constexpr float WANTED = 0.00225f;
	CHECK(look(ways[0], WANTED, false).Lower > 4000);
	std::string told;
	size_t torn = 0;
	// The other gaps say how much room there is, or how much is missing.
	for (const float gap : {0.008f, 0.004f, WANTED, 0.0015f, 0.001f}) {
		size_t through = 0;
		for (const glm::vec3 &way : ways) {
			const Seen seen = look(way, gap, true);
			CHECK(seen.Upper > 10000);
			through += seen.Lower;
		}
		if (gap == WANTED) torn = through;
		told += "\n" + std::to_string(gap * 1000.0f) + " mm apart: " + std::to_string(through);
	}
	INFO("pixels of the lower sheets through the upper ones, in three pictures" << told);
	CHECK(torn == 0);
}

// Five kilometres out a world place has steps of half a millimetre. The vertices of one thing are placed
// finer than that, so the layers of one mesh keep their order, a thing drawn a second time for its motion
// covers itself, and a lamp close by lights and shades as it does at the origin.
TEST_CASE(
	"a mesh, a plant and a sign keep their layers, motion and lamp light five kilometres out",
	"[render][foliage][gpu]"
) {
	constexpr uint32_t WIDTH = 256, HEIGHT = 160;
	constexpr float LENS = 0.87f;
	// Places on a grid of 1/1024 are as exact here as at the origin.
	const glm::vec3 far(4608.0f, 32.0f, -2048.0f);
	test::Stage stage(WIDTH, HEIGHT);
	stage.Use(
		test::UpscaledFrame("temporal", 1.0f) + test::ExportNode("velocity-export", "velocity") +
		test::ExportNode("image-export", "wormholed")
	);
	stage.View.Camera.NearPlane = 0.1f, stage.View.Camera.FarPlane = 100'000.0f;
	stage.View.Camera.FieldOfViewRadians = LENS;
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.2f, 0.2f, 0.2f};
	const auto counted = [&](const test::HdrImage &image, const auto &of) {
		return size_t(std::ranges::count_if(image.Pixels, of));
	};
	const auto red = [](const glm::vec4 &light) { return light.r > 3 * light.g && light.r > 3 * light.b; };
	const auto green = [](const glm::vec4 &light) { return light.g > 3 * light.r && light.g > 3 * light.b; };

	// Two sheets in one mesh: a red one and a smaller green one under it. Vertices of their own, so
	// they are rounded apart from each other.
	assets::TextureData colours;
	colours.Width = 2, colours.Height = 1;
	colours.Format = assets::TextureFormat::RGBA8;
	for (const int channel : {204, 13, 13, 255, 13, 204, 13, 255})
		colours.Pixels.push_back(std::byte(channel));
	REQUIRE(stage.Fixture.Render.AddTexture(core::Name("far.colours"), colours));
	assets::MeshData sheets;
	for (const bool upper : {true, false}) {
		const float half = upper ? 0.5f : 0.31f, high = upper ? 0.5f : -0.5f, across = upper ? 0.25f : 0.75f;
		const auto first = uint32_t(sheets.Vertices.size());
		for (const glm::vec2 corner : {glm::vec2(-1, -1), {1, -1}, {1, 1}, {-1, 1}})
			sheets.Vertices.push_back({{corner.x * half, corner.y * half, high}, {0, 0, 1}, {across, 0.5f}});
		for (const uint32_t index : {0, 1, 2, 0, 2, 3})
			sheets.Indices.push_back(first + index);
	}
	sheets.ComputeBounds();
	REQUIRE(stage.Fixture.Render.AddMesh(core::Name("far.sheets"), sheets));

	// The same two as a plant, painted and swayed by the wind.
	constexpr float SIZE = 0.15f, GAP = 0.0003f;
	const core::Name leaf("far.leaf");
	{
		assets::MeshData leaves = sheets;
		for (size_t at = 0; at < leaves.Vertices.size(); ++at) {
			leaves.Vertices[at].Position[2] *= GAP / SIZE;
			leaves.Attributes[0].push_back(
				at < 4 ? std::array{0.6f, 0.003f, 0.003f, 1.0f} : std::array{0.003f, 0.6f, 0.003f, 1.0f}
			);
			leaves.Attributes[1].push_back({1.0f, 0.0f, 0.0f, 0.5f});
		}
		leaves.ComputeBounds();
		REQUIRE(stage.Fixture.Render.AddMesh(leaf, leaves));
	}
	scene::RegisterSceneClasses();
	ecs::Store store("far-sheets");
	scene::InstallServices(store);
	const ecs::Entity bed = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(bed, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Leaf");
	store.SetParent(species, bed);
	{
		auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
		look.Meshes[0] = leaf;
		look.WindStrength = 1.0f;
		look.WindFlutter = look.Translucency = look.AlphaCutoff = 0.0f;
		look.ImpostorDistance = -1.0f;
	}
	std::vector<FoliageFieldView> beds;
	double seconds = 40.0;

	// A field of them over the whole picture, no two leaning alike.
	constexpr int ACROSS = 10, DOWN = 6;
	constexpr float AWAY = 1.2f;
	// Or signs: a red canvas over a green board, a millimetre off it, which is how far a
	// `SurfaceGui` lies.
	enum class Kind : uint8_t { Parts, Plants, Signs };
	gui::RegisterGuiClasses();
	std::vector<ecs::Entity> hosts;
	InterfacePass signs;
	const auto backend = stage.Fixture.Render.Backend();
	REQUIRE(signs.Initialise(backend.Device, backend.ColourFormat));
	const auto field = [&](Kind kind, glm::vec3 towards, float gap, float moved) {
		gui::DrawList paint;
		const glm::quat turn = glm::quatLookAt(glm::normalize(towards), glm::vec3(0, 1, 0));
		stage.View.CameraFrame = core::CFrame({far.x, far.y, far.z}, turn);
		stage.Rows.clear();
		std::vector<scene::FoliageInstance> plants;
		const float high = 2.0f * AWAY * std::tan(LENS / 2), wide = high * float(WIDTH) / float(HEIGHT);
		for (int at = 0; at < ACROSS * DOWN; ++at) {
			const glm::vec3 middle(
				(float(at % ACROSS) + 0.5f) / float(ACROSS) * wide - wide / 2 + moved,
				(float(at / ACROSS) + 0.5f) / float(DOWN) * high - high / 2,
				-AWAY
			);
			const float way = 2.4f * float(at), much = 0.6f * glm::fract(0.618f * float(at));
			const glm::quat leans =
				turn * glm::angleAxis(much, glm::vec3(std::cos(way), std::sin(way), 0.0f));
			const glm::vec3 place = far + turn * middle;
			if (kind == Kind::Signs) {
				stage.Add(place, leans, {0.62f * SIZE, 0.62f * SIZE}, {0.05f, 0.8f, 0.05f});
				if (hosts.size() <= size_t(at))
					hosts.push_back(store.CreateInstance(gui::GuiClass("SurfaceGui"), "Sign"));
				const glm::vec3 across = leans * glm::vec3(SIZE, 0, 0), down = leans * glm::vec3(0, -SIZE, 0);
				const glm::vec3 out = leans * glm::vec3(0, 0, 1);
				const glm::vec3 corner = place - 0.5f * (across + down) + out * std::copysign(0.001f, gap);
				gui::SpatialCanvas canvas;
				canvas.Size = {100, 100};
				canvas.Origin = {corner.x, corner.y, corner.z};
				canvas.AxisX = {across.x, across.y, across.z};
				canvas.AxisY = {down.x, down.y, down.z};
				canvas.Normal = {out.x, out.y, out.z};
				store.Set(hosts[size_t(at)], canvas);
				gui::DrawCommand &fill = paint.Commands.emplace_back();
				fill.Collector = hosts[size_t(at)];
				fill.Spatial = true;
				fill.Bounds = {{0, 0}, {100, 100}};
				fill.Clip = fill.Bounds;
				fill.Tint = {0.8f, 0.05f, 0.05f};
				continue;
			}
			if (kind == Kind::Plants) {
				const glm::quat faces =
					gap > 0 ? leans : leans * glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0, 1, 0));
				plants.push_back(
					scene::MakeFoliageInstance(core::CFrame({place.x, place.y, place.z}, faces), SIZE)
				);
				continue;
			}
			scene::DrawInstance &row = stage.Add(place, leans, {SIZE, SIZE}, {1.0f, 1.0f, 1.0f});
			row.Mesh = core::Name("far.sheets");
			row.Texture = core::Name("far.colours");
			row.HalfExtent.Z = gap / 2;
		}
		REQUIRE(scene::SetFoliageBatches(store, bed, {}));
		if (kind == Kind::Plants)
			REQUIRE(scene::AddFoliage(store, bed, core::Name("Leaf"), std::move(plants)));
		CollectFoliage(store, beds);
		signs.Submit(paint, {WIDTH, HEIGHT}, {WIDTH, HEIGHT}, store);
		stage.Interface = kind == Kind::Signs ? &signs : nullptr;
		stage.View.Foliage = beds;
		stage.View.Wind = core::Vector3{18.0f, 0.0f, 7.0f};
		stage.Fixture.Render.SetAnimationTime(seconds += 1.0 / 60.0);
	};
	std::string told;
	size_t torn = 0, holes = 0;
	const auto look = [&](Kind kind, glm::vec3 towards) {
		const std::string name = kind == Kind::Parts ? "parts" : kind == Kind::Plants ? "plants" : "signs";
		INFO(name << " towards " << towards.x << ' ' << towards.y << ' ' << towards.z);
		// The lower sheets are there: from behind they are what one sees.
		field(kind, towards, -GAP, 0.0f);
		REQUIRE(stage.Draw().Submitted);
		CHECK(counted(stage.Capture("image-export"), green) > 1000);
		field(kind, towards, GAP, 0.0f);
		REQUIRE(stage.Draw().Submitted);
		const test::HdrImage image = stage.Capture("image-export");
		image.Save("far-" + name + "-" + std::to_string(int(towards.x * 10)));
		CHECK(counted(image, red) > 6000);
		const size_t lower = counted(image, green);
		torn += lower;
		told += "\n" + name + ": " + std::to_string(lower) + " pixels of a lower sheet";
		// A canvas has no motion of its own.
		if (kind == Kind::Signs) return;
		// Every pixel of a thing that moves is drawn again with its motion, or it tears there too.
		// Plants move with the wind.
		const float along = kind == Kind::Plants ? 0.0f : 0.02f;
		field(kind, towards, GAP, along);
		const test::HdrImage motion = stage.Capture("velocity-export");
		field(kind, towards, GAP, along);
		const test::HdrImage moved = stage.Capture("image-export");
		size_t still = 0, whole = 0;
		// Inside the things only: their edges are blended with what lies behind.
		const auto coloured = [&](uint32_t x, uint32_t y) { return red(moved.Pixels[y * WIDTH + x]); };
		for (uint32_t y = 2; y + 2 < HEIGHT; ++y)
			for (uint32_t x = 2; x + 2 < WIDTH; ++x) {
				bool inside = true;
				for (uint32_t near = 0; near < 25 && inside; ++near)
					inside = coloured(x + near % 5 - 2, y + near / 5 - 2);
				whole += inside;
				still += inside && glm::length(glm::vec2(motion.Pixels[y * WIDTH + x])) < 1e-6f;
			}
		CHECK(whole > 1000);
		holes += still;
		told += ", " + std::to_string(still) + " without their motion";
	};
	for (const Kind kind : {Kind::Parts, Kind::Plants, Kind::Signs})
		for (const glm::vec3 &towards :
			 {glm::vec3(1, -0.2f, 0.3f), glm::vec3(0.3f, -0.4f, -1), glm::vec3(1, 1, 1)})
			look(kind, towards);
	stage.View.Foliage = {};
	stage.Interface = nullptr;
	INFO("in three directions" << told);
	CHECK(torn == 0);
	CHECK(holes == 0);

	// A lamp a metre off with its own shadow map, once at the origin and once out here.
	const auto lit = [&](glm::vec3 place, bool shadows = true) {
		stage.Rows.clear();
		stage.Lights = {SceneLight{
			.Position = {place.x + 0.9f, place.y + 0.6f, place.z - 1.0f},
			.Range = 8.0f,
			.Colour = {3, 3, 3},
			.Shadows = shadows
		}};
		stage.View.CameraFrame = core::CFrame({place.x, place.y + 0.5f, place.z}, glm::quat(1, 0, 0, 0));
		stage.Add(place + glm::vec3(0, -0.5f, -2.5f), test::UPWARDS, {6, 6}, {0.7f, 0.7f, 0.7f});
		stage.Add(place + glm::vec3(0, 0, -3.0f), glm::quat(1, 0, 0, 0), {6, 4}, {0.7f, 0.7f, 0.7f});
		scene::DrawInstance &box = stage.Add(
			place + glm::vec3(0.25f, 0.125f, -2.0f),
			glm::angleAxis(0.7f, glm::normalize(glm::vec3(1, 2, 0))),
			{0.5f, 0.5f},
			{0.7f, 0.3f, 0.2f}
		);
		box.Mesh = core::Name(assets::BuiltinName(assets::BuiltinMesh::Cube));
		box.HalfExtent.Z = 0.25f;
		for (int frame = 0; frame < 3; ++frame)
			REQUIRE(stage.Draw().Submitted);
		return stage.Capture("image-export");
	};
	const test::HdrImage near = lit(glm::vec3(0)), open = lit(glm::vec3(0), false), away = lit(far);
	near.Save("far-lamp-origin");
	away.Save("far-lamp-away");
	size_t apart = 0, shaded = 0;
	for (size_t pixel = 0; pixel < near.Pixels.size(); ++pixel)
		apart += glm::length(glm::vec3(near.Pixels[pixel] - away.Pixels[pixel])) >
				 0.02f + 0.1f * glm::length(glm::vec3(near.Pixels[pixel]));
	for (size_t pixel = 0; pixel < near.Pixels.size(); ++pixel)
		shaded += near.Pixels[pixel].g < 0.7f * open.Pixels[pixel].g;
	CHECK(shaded > 1000);
	INFO(apart << " pixels under the lamp are another colour than at the origin");
	CHECK(test::DisplayError(away, near) < 0.01f);
	// The edges of the shadow and of the things.
	CHECK(apart < near.Pixels.size() / 200);
}

// A `ShaderScript` from before the engine turned its depth round draws the picture it always drew.
TEST_CASE("a script drawn into a scene keeps the depth it was written for", "[render][gpu]") {
	constexpr uint32_t WIDTH = 120, HEIGHT = 80;
	constexpr float NEAR_PLANE = 0.5f, FAR_PLANE = 50.0f;
	test::Stage stage(WIDTH, HEIGHT);
	stage.Use(test::Raster());
	stage.View.Camera.NearPlane = NEAR_PLANE, stage.View.Camera.FarPlane = FAR_PLANE;
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {1, 1, 1};
	ShaderCompiler compiler;
	const auto script = [&](const char *name, const std::string &source) {
		const ShaderAssembly assembled = AssembleShader(name, source, {});
		REQUIRE(assembled.Error.empty());
		const auto forward = compiler.Compile(assembled.Forward, ShaderStage::Fragment, name);
		INFO(forward.Error);
		REQUIRE_FALSE(forward.Failed);
		std::vector<uint32_t> gbuffer;
		if (assembled.Surface) {
			const auto compiled = compiler.Compile(assembled.GBuffer, ShaderStage::Fragment, name);
			INFO(compiled.Error);
			REQUIRE_FALSE(compiled.Failed);
			gbuffer = compiled.SpirV;
		}
		REQUIRE(stage.Fixture.Render.AddMaterialShader(core::Name(name), forward.SpirV, {}, gbuffer));
	};
	const std::string head = "#version 450\nlayout(location = 0) out vec4 c;\n";
	script("reads", head + "void main() { vec4 at = gl_FragCoord; c = vec4(gl_FragCoord.z, at.z, 0, 1); }\n");
	// From behind the wall: its left third comes to the front, its middle returns early and stays, and
	// its right third says the depth it has.
	script(
		"writes",
		head + "layout(depth_less) out float gl_FragDepth;\nvoid main() {\n	c = vec4(0, 0, 1, 1);\n"
			   "	if (gl_FragCoord.x < 40.0) { gl_FragDepth = 0.1; return; }\n"
			   "	if (gl_FragCoord.x < 80.0) return;\n	gl_FragDepth = gl_FragCoord.z;\n}\n"
	);
	// From in front of it: its lower half sinks behind.
	script(
		"sinks",
		"void Surface(SurfaceInput i, inout SurfaceOutput o) {\n	o.Albedo = vec3(0);\n"
		"	o.Emissive = vec3(0, 1, 0);\n	if (gl_FragCoord.y > 40.0) gl_FragDepth = 0.99;\n}\n"
	);
	const glm::quat facing(1, 0, 0, 0);
	const auto draw = [&](const char *name) {
		for (int frame = 0; frame < 3; ++frame)
			REQUIRE(stage.Draw().Submitted);
		const test::HdrImage image = stage.Capture("image-export");
		image.Save(name);
		return image;
	};
	const auto promised = [](float ahead) {
		return FAR_PLANE / (FAR_PLANE - NEAR_PLANE) * (1.0f - NEAR_PLANE / ahead);
	};
	for (const float ahead : {1.0f, 2.0f, 10.0f, 40.0f}) {
		stage.Rows.clear();
		stage.Add({0, 0, -ahead}, facing, {4 * ahead, 4 * ahead}, {1, 1, 1}).Shader = core::Name("reads");
		const glm::vec3 found = draw("script-reads").At(WIDTH / 2, HEIGHT / 2);
		INFO(ahead << " m: " << found.r << " and " << found.g << " for " << promised(ahead));
		CHECK(std::abs(found.r - promised(ahead)) < 0.001f);
		CHECK(found.g == found.r);
	}
	const auto wall = [&] {
		stage.Rows.clear();
		stage.Add({0, 0, -5}, facing, {40, 40}, {1, 0.05f, 0.05f});
	};
	wall();
	stage.Add({0, 0, -8}, facing, {60, 60}, {1, 1, 1}).Shader = core::Name("writes");
	const test::HdrImage written = draw("script-writes");
	wall();
	stage.Add({0, 0, -3}, facing, {30, 30}, {1, 1, 1}).Shader = core::Name("sinks");
	const test::HdrImage sunk = draw("script-sinks");
	size_t wrongWritten = 0, wrongSunk = 0;
	for (uint32_t y = 0; y < HEIGHT; ++y)
		for (uint32_t x = 0; x < WIDTH; ++x) {
			// The colour of the edge between two parts is for neither to say.
			const glm::vec3 one = written.At(x, y), other = sunk.At(x, y);
			if (x != 39 && x != 40) wrongWritten += (one.b > 2 * one.r) != (x < 40);
			if (y != 39 && y != 40) wrongSunk += (other.g > 2 * other.r) != (y < 40);
		}
	CHECK(wrongWritten == 0);
	CHECK(wrongSunk == 0);
}
