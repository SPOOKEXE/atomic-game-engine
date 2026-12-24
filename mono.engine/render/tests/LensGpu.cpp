// `projection.glsl` on a real device: where a pixel's surface is, from the eye to sixty
// kilometres, for every kind of lens a view is drawn through.

#include "RenderFixture.hpp"
#include "RenderTypes.hpp"
#include "SceneDepth.hpp"
#include "upscale/TemporalViews.hpp"

#include <engine/graph/PipelineDocument.hpp>
#include <engine/msl/Translate.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_gpu.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.render.lens")

namespace {
	using namespace engine;
	using namespace engine::render;

	// SDL shows a shader no more than 4096 bytes of a uniform block.
	constexpr uint32_t POINTS = 192;
	constexpr uint32_t ANSWERS = 5;

	struct LensUniforms {
		glm::mat4 ViewProjection, Inverse, FloatInverse;
		glm::vec4 CameraDepth;
		// xy: `LensMiddle`. z: `FarthestDepth`.
		glm::vec4 Lens;
		// xy: where on the picture. z: the camera depth. w: the stored one.
		std::array<glm::vec4, POINTS> Points;
	};

	static_assert(sizeof(LensUniforms) <= 4096);

	std::string ShaderText(const char *name) {
		std::ifstream file(
			std::filesystem::path(MONO_SOURCE_ROOT) / "mono.engine/resources/shaders" / name, std::ios::binary
		);
		REQUIRE(file.good());
		return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	}

	std::string ProbeSource() {
		// The compiler of a test has no folder to include from, so the text goes in by hand.
		constexpr std::string_view INCLUDE = "#include \"scene-depth.glsl\"";
		std::string shared = ShaderText("projection.glsl");
		const size_t at = shared.find(INCLUDE);
		REQUIRE(at != std::string::npos);
		shared.replace(at, INCLUDE.size(), ShaderText("scene-depth.glsl"));
		return R"(#version 450
layout(local_size_x = 64) in;
layout(std430, set = 1, binding = 0) writeonly buffer Results { vec4 Values[]; } results;
layout(set = 2, binding = 0) uniform Inputs {
	mat4 ViewProjection;
	mat4 Inverse;
	mat4 FloatInverse;
	vec4 CameraDepth;
	vec4 Lens;
	vec4 Points[192];
} inputs;
)" + shared + R"(
void main() {
	uint index = gl_GlobalInvocationID.x;
	vec4 at = inputs.Points[index];
	uint row = index * 5u;
	results.Values[row] = vec4(WorldAtLinearDepth(inputs.Inverse, inputs.CameraDepth, inputs.Lens.xy, at.xy, at.z), 0.0);
	results.Values[row + 1u] = vec4(WorldAtLinearDepth(inputs.FloatInverse, inputs.CameraDepth, at.xy, at.z), 0.0);
	results.Values[row + 2u] = vec4(
		CameraDepthAt(inputs.Inverse, inputs.CameraDepth, inputs.Lens.xy, inputs.Lens.z, at.xy, at.w),
		dot(inputs.CameraDepth, vec4(WorldAtHardwareDepth(inputs.FloatInverse, at.xy, at.w), 1.0)), 0.0, 0.0);
	results.Values[row + 3u] = vec4(PixelDirection(inputs.Inverse, inputs.CameraDepth, inputs.Lens.xy, at.xy), 0.0);
	results.Values[row + 4u] = vec4(LensMiddle(inputs.ViewProjection),
		DepthSlack(inputs.Inverse, 0.0, at.xy, at.z), DepthSlack(inputs.Inverse, 1.0 / 65535.0, at.xy, at.z));
}
)";
	}

	SDL_GPUComputePipeline *ProbePipeline(SDL_GPUDevice *device) {
		const auto formats = SDL_GetGPUShaderFormats(device);
		if (!(formats & (SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL)))
			SKIP("the lens probe needs SPIR-V or translated MSL");
		ShaderCompiler compiler;
		const auto compiled = compiler.Compile(ProbeSource(), ShaderStage::Compute, "lens-probe.comp");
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

	std::vector<glm::vec4>
	Probe(SDL_GPUDevice *device, SDL_GPUComputePipeline *pipeline, const LensUniforms &uniforms) {
		constexpr uint32_t BYTES = POINTS * ANSWERS * sizeof(glm::vec4);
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
		SDL_DispatchGPUCompute(pass, POINTS / 64, 1, 1);
		SDL_EndGPUComputePass(pass);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		REQUIRE(copy != nullptr);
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
		std::vector<glm::vec4> found(POINTS * ANSWERS);
		std::memcpy(found.data(), mapped, BYTES);
		SDL_UnmapGPUTransferBuffer(device, download.get());
		return found;
	}

	// A lens to look through, and whether its near plane is cut by a pane.
	struct Lens {
		const char *Name;
		glm::mat4 Projection;
		bool Cut = false;
	};

	std::vector<Lens> LensesOf(const core::CFrame &eye, float nearPlane) {
		scene::Camera camera;
		camera.NearPlane = nearPlane;
		camera.FarPlane = 100'000.0f;
		const auto drawn = [&](const scene::Camera &through) {
			return scene::ResolveCamera(eye, through, 16.0f / 9.0f).Projection;
		};
		std::vector<Lens> lenses{{"plain", drawn(camera)}};
		lenses.push_back({"jittered", JitterProjection(lenses[0].Projection, {0.31f, -0.44f}, 1280, 720)});
		lenses.push_back({"shifted off centre", lenses[0].Projection});
		lenses.back().Projection[2][0] = 0.37f;
		lenses.back().Projection[2][1] = -0.22f;
		// A pane five metres ahead, leaning from the eye: a portal keeps the lens of the
		// screen, a mirror has one fitted to the pane.
		const core::Vector3 look = eye.LookVector();
		const core::Vector3 across = (look + eye.RightVector() * 0.4f + eye.UpVector() * 0.2f).Unit();
		const float distance = across.Dot(eye.Position + look * 5.0f);
		lenses.push_back(
			{"portal", scene::ObliqueProjection(lenses[1].Projection, eye, across, distance), true}
		);
		scene::SurfaceLens pane;
		pane.Left = -0.4f * nearPlane, pane.Right = 1.1f * nearPlane;
		pane.Bottom = -0.9f * nearPlane, pane.Top = 0.2f * nearPlane;
		pane.NearPlane = nearPlane, pane.FarPlane = 100'000.0f;
		pane.ClipNormal = across, pane.ClipDistance = distance;
		lenses.push_back({"mirror", scene::SurfaceProjection(pane, eye), true});
		camera.OrthographicSize = 4000.0f;
		camera.Projection = scene::CameraProjection::Orthographic;
		lenses.push_back({"orthographic", drawn(camera)});
		camera.Projection = scene::CameraProjection::Oblique;
		lenses.push_back({"oblique", drawn(camera)});
		return lenses;
	}

	glm::dvec3 Wide(const core::Vector3 &value) {
		return {value.X, value.Y, value.Z};
	}
}

TEST_CASE("a pixel's surface is where it was drawn, through every lens", "[render][gpu]") {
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

	// As far from the origin as `OriginDistance` lets a player get.
	const core::CFrame eye = core::CFrame::LookAt({885.0f, 300.0f, 400.0f}, {1485.0f, -100.0f, 1100.0f});
	const glm::dvec3 from = Wide(eye.Position), look = Wide(eye.LookVector());
	for (const float nearPlane : {0.1f, 0.5f})
		for (const Lens &lens : LensesOf(eye, nearPlane)) {
			const glm::mat4 viewProjection = scene::ResolveSurfaceCamera(eye, lens.Projection).ViewProjection;
			// What a pass draws the depth with, see `PassClip`.
			const glm::mat4 drawn(SceneDepth::Turned(viewProjection));
			const glm::dmat4 exact = glm::inverse(glm::dmat4(drawn));
			LensUniforms uniforms{
				.ViewProjection = drawn,
				.Inverse = PassUnclip::OfScene(viewProjection).Matrix(),
				.FloatInverse = glm::inverse(drawn),
				.CameraDepth = {glm::vec3(look), -eye.LookVector().Dot(eye.Position)},
				.Lens = {LensMiddle(viewProjection), FarthestDepth(viewProjection), 0.0f},
				.Points = {},
			};
			const bool flat = lens.Projection[2][3] == 0.0f;
			for (const double away : {20.0, 500.0, 5000.0, 60'000.0}) {
				INFO(lens.Name << ", near plane " << nearPlane << ", " << away << " m off");
				std::array<glm::dvec3, POINTS> places;
				for (uint32_t index = 0; index < POINTS; ++index) {
					// Spread evenly over the picture and a tenth of the distance.
					const auto part = [&](double step) { return std::fmod(double(index) * step, 1.0); };
					const glm::dvec2 uv = glm::dvec2(part(0.754877666), part(0.569840291)) * 0.9 + 0.05;
					const double depth = away * (0.95 + 0.1 * part(0.6180339887));
					// Two points of the pixel's ray, and the one between or beyond at that depth.
					const auto at = [&](double raw) {
						const glm::dvec4 point =
							exact * glm::dvec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, raw, 1.0);
						return glm::dvec3(point) / point.w;
					};
					const glm::dvec3 first = at(0.0), way = at(0.5) - first;
					places[index] =
						first + way * ((depth - glm::dot(first - from, look)) / glm::dot(way, look));
					const glm::dvec4 clip = glm::dmat4(drawn) * glm::dvec4(places[index], 1.0);
					uniforms.Points[index] = {uv, depth, clip.z / clip.w};
				}
				const std::vector<glm::vec4> found = Probe(device, pipeline.get(), uniforms);
				double place = 0.0, placeBefore = 0.0, depth = 0.0, depthBefore = 0.0, turned = 0.0;
				double uncovered = 0.0, slack = 0.0;
				for (uint32_t index = 0; index < POINTS; ++index) {
					const glm::vec4 *row = &found[size_t(index) * ANSWERS];
					const double real = uniforms.Points[index].z;
					place = std::max(place, glm::length(glm::dvec3(row[0]) - places[index]));
					placeBefore = std::max(placeBefore, glm::length(glm::dvec3(row[1]) - places[index]));
					depth = std::max(depth, std::abs(double(row[2].x) - real));
					depthBefore = std::max(depthBefore, std::abs(double(row[2].y) - real));
					if (!flat)
						turned = std::max(
							turned, glm::length(glm::dvec3(row[3]) - glm::normalize(places[index] - from))
						);
					uncovered = std::max(uncovered, std::abs(double(row[2].x) - real) - double(row[4].z));
					slack = std::max(slack, double(row[4].z));
					// An image of 16 bits is 256 times coarser than one of floats is at its far end.
					if (!flat && away > 1000.0) CHECK(row[4].w > row[4].z * (lens.Cut ? 20.0f : 200.0f));
					CHECK(glm::length(glm::vec2(row[4]) - glm::vec2(uniforms.Lens)) < 1e-6f);
				}
				INFO("place " << place << " m, before " << placeBefore << " m");
				INFO("depth " << depth << " m, before " << depthBefore << " m");
				INFO("direction " << turned);
				if (std::getenv("LENS_TABLE") != nullptr)
					std::printf(
						"lens %-18s near %.1f %6.0f m: place %.3f (was %.3f), depth %.3f (was %.3f)\n",
						lens.Name,
						double(nearPlane),
						away,
						place,
						placeBefore,
						depth,
						depthBefore
					);
				// A pane's cut leaves the eye in the first columns too, and takes some digits.
				CHECK(place < 0.02 + away * (lens.Cut ? 3e-5 : 1e-6));
				CHECK(place < placeBefore + 0.02);
				// A matrix of floats keeps an eye a kilometre from zero to a few hundredths of a
				// millimetre, which turns the way to something near.
				CHECK(turned < (lens.Cut ? 3e-5 : 1e-6) + 6e-5 / away);
				// The stored depth of a plain lens is as fine as a float, however far off. A pane's cut
				// leaves the far end somewhere between nought and one, and `DepthSlack` says what is lost.
				const double furthest = away * 1.05;
				if (!flat && !lens.Cut) CHECK(depth < 0.01 + furthest * 1e-6);
				if (!lens.Cut) CHECK(depth < depthBefore * 1.05 + 0.02);
				// What `DepthSlack` allows for is what is lost, and not much more.
				INFO("slack " << slack << " m, not covered " << uncovered << " m");
				CHECK(uncovered < 0.01 + away * 1e-6);
				if (flat)
					CHECK(slack == 0.0);
				else
					CHECK(slack < (lens.Cut ? 0.01 + furthest * furthest * 1e-6 : 0.01 + furthest * 2e-6));
			}
		}

	// With the fine end of the depth at the far plane next to nothing is lost, and the slack
	// follows by itself.
	scene::Camera camera;
	camera.NearPlane = 0.1f, camera.FarPlane = 100'000.0f;
	glm::mat4 turnedRound{1.0f};
	turnedRound[2][2] = -1.0f, turnedRound[3][2] = 1.0f;
	const glm::mat4 reversed = turnedRound * scene::ResolveCamera(eye, camera, 16.0f / 9.0f).ViewProjection;
	LensUniforms uniforms{
		.ViewProjection = reversed,
		.Inverse = glm::mat4(glm::inverse(glm::dmat4(reversed))),
		.FloatInverse = glm::inverse(reversed),
		.CameraDepth = {glm::vec3(look), -eye.LookVector().Dot(eye.Position)},
		.Lens = {LensMiddle(reversed), FarthestDepth(reversed), 0.0f},
		.Points = {},
	};
	uniforms.Points.fill({0.5f, 0.5f, 60'000.0f, 0.0f});
	const std::vector<glm::vec4> found = Probe(device, pipeline.get(), uniforms);
	INFO("slack " << found[4].z << " m at 60 km with a reversed depth");
	CHECK(found[4].z > 0.0f);
	CHECK(found[4].z < 0.05f);
}

// Houses two kilometres off on a floor, and their shadows. Moved a kilometre together with the
// eye, or seen through a lens shifted off centre, they have to look the same.
TEST_CASE("a shadow far off stays under its house wherever the world lies", "[render][gpu]") {
	constexpr int WIDTH = 640, HEIGHT = 360;
	test::FixtureDevice fixture;
	fixture.Initialise();
	graph::RenderGraph graph;
	core::Name offender;
	const core::Name pipeline("lens-picture");
	REQUIRE(graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(fixture.Render.SetPipeline(pipeline, graph));
	SceneTarget target{WIDTH, HEIGHT};
	const auto picture = [&](const char *name, const core::Vector3 &moved, float shift) {
		std::vector<scene::DrawInstance> rows;
		const auto box = [&](core::Vector3 at, core::Vector3 half) {
			scene::DrawInstance row;
			row.Source = rows.size() + 1;
			row.Frame.Position = at + moved;
			row.HalfExtent = half;
			row.Tint = {0.7f, 0.7f, 0.7f};
			rows.push_back(row);
		};
		box({0, -1, -1000}, {600, 1, 1600});
		for (int house = 0; house < 5; ++house)
			box({float(house - 2) * 90.0f, 25, -2000.0f - float(house % 2) * 80.0f}, {18, 25, 18});
		View view;
		view.World = 7;
		view.WorldName = core::Name("lens-picture-world");
		view.Pipeline = pipeline;
		view.Target = &target;
		view.OverrideLighting = true;
		view.Lighting.Direct = {1.6f, 1.6f, 1.6f};
		view.Lighting.Ambient = {0.15f, 0.15f, 0.15f};
		view.Lighting.Direction = core::Vector3{-0.5f, -0.6f, 0.4f}.Unit();
		view.Camera.NearPlane = 0.5f;
		view.Camera.FarPlane = 20'000.0f;
		view.Camera.FieldOfViewRadians = 0.16f;
		view.CameraFrame =
			core::CFrame::LookAt(core::Vector3{0, 900, 0} + moved, core::Vector3{0, 0, -2000} + moved);
		glm::mat4 projection =
			scene::ResolveCamera(view.CameraFrame, view.Camera, float(WIDTH) / float(HEIGHT)).Projection;
		projection[2][0] = shift;
		view.Projection = projection;
		view.Instances = rows;
		OverlayImage overlay;
		for (int frame = 0; frame < 4; ++frame)
			REQUIRE(fixture.Render.Render({&view, 1}, overlay, nullptr, true).Submitted);
		if (const char *folder = std::getenv("TERRAIN_PICTURES"))
			RequestSceneCapture(fixture.Render, std::filesystem::path(folder) / name, 0);
		const uint64_t token = RequestSceneCapture(fixture.Render, SceneCaptureRequest{.ViewSlot = 0});
		REQUIRE(fixture.Render.Render({&view, 1}, overlay, nullptr, true).Submitted);
		auto taken = TakeSceneCapture(fixture.Render, token);
		REQUIRE(taken);
		return std::move(taken->Pixels);
	};
	// Pixels darker than any lit side of a house or the floor.
	const auto dark = [&](const std::vector<uint8_t> &pixels, int x, int y) {
		const size_t at = (size_t(y) * WIDTH + size_t(x)) * 4;
		return int(pixels[at]) + pixels[at + 1] + pixels[at + 2] < 330;
	};
	// Pixels that are dark in one picture and not in the other, `right` pixels further along.
	const auto differ = [&](const std::vector<uint8_t> &one, const std::vector<uint8_t> &other, int right) {
		size_t found = 0;
		for (int y = 0; y < HEIGHT; ++y)
			for (int x = 0; x + right < WIDTH; ++x)
				found += dark(one, x + right, y) != dark(other, x, y);
		return found;
	};
	// Pixels whose light is another one, however little: bands of false shade on a wall.
	const auto stepped = [&](const std::vector<uint8_t> &one, const std::vector<uint8_t> &other) {
		size_t found = 0;
		for (size_t at = 0; at + 4 <= one.size(); at += 4)
			found += std::abs(
						 int(one[at]) + one[at + 1] + one[at + 2] - other[at] - other[at + 1] - other[at + 2]
					 ) > 15;
		return found;
	};
	const std::vector<uint8_t> plain = picture("lens-plain.bmp", {}, 0.0f);
	size_t shadow = 0;
	for (int y = 0; y < HEIGHT; ++y)
		for (int x = 0; x < WIDTH; ++x)
			shadow += dark(plain, x, y);
	INFO(shadow << " dark pixels");
	CHECK(shadow > 5'000);
	CHECK(shadow < 60'000);
	const std::vector<uint8_t> away = picture("lens-moved.bmp", {768, 512, -832}, 0.0f);
	const size_t moved = differ(plain, away, 0), bands = stepped(plain, away);
	// A fifth of half the picture is 64 pixels.
	const size_t shifted = differ(plain, picture("lens-shifted.bmp", {}, 0.2f), 64);
	const size_t both = differ(plain, picture("lens-both.bmp", {768, 512, -832}, 0.2f), 64);
	INFO(moved << " pixels differ when moved, " << shifted << " when shifted, " << both << " with both");
	INFO(bands << " pixels have another light when moved");
	CHECK(moved < shadow / 20);
	// The edges alone. Places rebuilt in single floats gave 5,551 here.
	CHECK(bands < shadow / 6);
	CHECK(shifted < shadow / 20);
	CHECK(both < shadow / 20);
}

// A roof and a wall a fifth of a metre thick, looked at from further and further off. The slack of
// a coarse depth moves what is asked for its shadow towards the sun, and must not move it through.
TEST_CASE("a thin roof and a thin wall keep their shadows far off", "[render][gpu]") {
	constexpr int WIDTH = 640, HEIGHT = 360;
	test::FixtureDevice fixture;
	fixture.Initialise();
	graph::RenderGraph graph;
	core::Name offender;
	const core::Name pipeline("lens-thin");
	REQUIRE(graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(fixture.Render.SetPipeline(pipeline, graph));
	SceneTarget target{WIDTH, HEIGHT};
	std::vector<scene::DrawInstance> rows;
	const auto box = [&](core::Vector3 at, core::Vector3 half) {
		scene::DrawInstance row;
		row.Source = rows.size() + 1;
		row.Frame.Position = at;
		row.HalfExtent = half;
		row.Tint = {0.7f, 0.7f, 0.7f};
		rows.push_back(row);
	};
	box({0, -1, 0}, {60, 1, 60});
	box({-7, 3.5f, 0}, {6, 0.1f, 6});
	box({7, 2, 2}, {6, 2, 0.1f});
	const auto picture = [&](float away, float nearPlane, const std::string &name) {
		View view;
		view.World = 9;
		view.WorldName = core::Name("lens-thin-world");
		view.Pipeline = pipeline;
		view.Target = &target;
		view.OverrideLighting = true;
		view.Lighting.Direct = {1.6f, 1.6f, 1.6f};
		view.Lighting.Ambient = {0.15f, 0.15f, 0.15f};
		view.Lighting.Direction = core::Vector3{-0.2f, -0.8f, -0.5f}.Unit();
		view.Camera.NearPlane = nearPlane;
		view.Camera.FarPlane = 20'000.0f;
		view.Camera.FieldOfViewRadians = 2.0f * std::atan(10.0f / away);
		// Low enough to see the floor below the roof.
		view.CameraFrame = core::CFrame::LookAt(
			core::Vector3{0.0f, 0.3f, 0.95f}.Unit() * away, core::Vector3{0.0f, 1.0f, 0.0f}
		);
		view.Instances = rows;
		OverlayImage overlay;
		for (int frame = 0; frame < 4; ++frame)
			REQUIRE(fixture.Render.Render({&view, 1}, overlay, nullptr, true).Submitted);
		if (const char *folder = std::getenv("TERRAIN_PICTURES"))
			RequestSceneCapture(fixture.Render, std::filesystem::path(folder) / name, 0);
		const uint64_t token = RequestSceneCapture(fixture.Render, SceneCaptureRequest{.ViewSlot = 0});
		REQUIRE(fixture.Render.Render({&view, 1}, overlay, nullptr, true).Submitted);
		auto taken = TakeSceneCapture(fixture.Render, token);
		REQUIRE(taken);
		return std::move(taken->Pixels);
	};
	for (const float away : {20.0f, 100.0f, 200.0f, 500.0f, 2000.0f}) {
		const std::string name = "lens-thin-" + std::to_string(int(away));
		const auto dark = [](const std::vector<uint8_t> &pixels, size_t at) {
			return int(pixels[at]) + pixels[at + 1] + pixels[at + 2] < 330;
		};
		// A tenth of the way to the near plane leaves the depth nothing to lose.
		const std::vector<uint8_t> fine = picture(away, away * 0.1f, name + "-fine.bmp");
		for (const float nearPlane : {0.5f, 0.1f}) {
			const std::vector<uint8_t> coarse =
				picture(away, nearPlane, name + (nearPlane < 0.3f ? "-01.bmp" : "-05.bmp"));
			size_t shadow = 0, leaked = 0, specks = 0;
			for (size_t at = 0; at < fine.size(); at += 4) {
				shadow += dark(fine, at);
				leaked += dark(fine, at) && !dark(coarse, at);
				specks += !dark(fine, at) && dark(coarse, at);
			}
			std::ostringstream said;
			said << away << " m, near plane " << nearPlane << ": " << shadow << " in shadow, " << leaked
				 << " leaked, " << specks << " specks";
			INFO(said.str());
			if (std::getenv("TERRAIN_PICTURES") != nullptr) WARN(said.str());
			CHECK(shadow > 5'000);
			// Two kilometres off a place itself is metres wrong, and so are the edges of a shadow.
			CHECK(leaked < shadow / (away < 1000.0f ? 50 : 5));
			CHECK(specks < shadow / (away < 1000.0f ? 50 : 20));
		}
	}
}
