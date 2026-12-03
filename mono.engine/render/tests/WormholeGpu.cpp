// The wormhole lens shader against the CPU reference library, on a device.
//
// The pass writes each lensed pixel's encoded exit (side and direction, see
// `EncodeExit` in wormhole.frag) under a test hook. The same pixel's ray is
// rebuilt here and answered by `engine::wormhole`: the lens table for a sphere,
// `March` with `RenderSettings` for every other shape. A failure points at the
// GLSL port, because the library is checked against its own reference in
// `mono.engine/wormhole/tests`.

#include "RenderFixture.hpp"
#include "RendererTestHooks.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/wormhole/LensTable.hpp>
#include <engine/wormhole/March.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/packing.hpp>

#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <numbers>
#include <optional>
#include <span>

TEST_SUITE_ID("engine.render.wormholegpu")
TEST_DEPENDS("engine.graph.pipelinedocument")
TEST_DEPENDS("engine.wormhole.lenstable")

namespace {

	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr uint32_t EXTENT = 96;
	const core::Name OUTPUT("wormholed");

	struct ShapeCase {
		const char *Name;
		scene::WormholeShape Shape;
		core::Vector3 Size;
		float Depth;
		float Squash;
		float Softness;
	};

	// One case per shape, each thin or squashed somewhere so the rim bends.
	constexpr std::array CASES{
		ShapeCase{"sphere", scene::WormholeShape::Sphere, {1.0f, 1.0f, 1.0f}, 0.5f, 1.0f, 0.2f},
		ShapeCase{"disc", scene::WormholeShape::Disc, {1.0f, 1.0f, 0.08f}, 0.3f, 1.0f, 0.1f},
		ShapeCase{"box", scene::WormholeShape::Box, {1.0f, 0.8f, 0.08f}, 0.3f, 1.0f, 0.1f},
		ShapeCase{"prism", scene::WormholeShape::Prism, {1.2f, 1.0f, 0.08f}, 0.3f, 1.0f, 0.1f},
		ShapeCase{"torus", scene::WormholeShape::Torus, {1.0f, 0.35f, 1.0f}, 0.4f, 1.0f, 0.1f},
		ShapeCase{"cylinder", scene::WormholeShape::Cylinder, {0.8f, 1.0f, 0.6f}, 0.4f, 0.7f, 0.15f},
		// The Studio numbers that showed a black sliver, a dotted lens outline
		// and throat speckle; they resolve to depth 0.5, softness 0.5.
		ShapeCase{"studio-disc", scene::WormholeShape::Disc, {1.0f, 1.0f, 1.0f}, 1.03f, 0.63f, 0.905f},
	};

	void InstallPipeline(Renderer &renderer, core::Name pipeline) {
		graph::PipelineDocument document = graph::DefaultPbrDocument();
		const core::Name boundaryKind("wormhole-test-boundary");
		graph::NodeKindSpec boundary;
		boundary.Kind = boundaryKind;
		boundary.Scope = graph::NodeScope::Frame;
		boundary.Queue = graph::ExecutionQueue::Cpu;
		boundary.Category = graph::NodeCategory::Output;
		boundary.Inputs.push_back({.Name = OUTPUT, .Kind = graph::ResourceKind::Texture});
		graph::RegisterNodeKind(std::move(boundary));
		REQUIRE(renderer.InstallNodeHandler(boundaryKind, [](const graph::RunContext &) { return true; }));
		document.Record({
			.Kind = graph::EditKind::AddNode,
			.Name = boundaryKind,
			.NodeKind = boundaryKind,
			.Scope = graph::NodeScope::Frame,
		});
		document.Record({.Kind = graph::EditKind::Reads, .Target = OUTPUT, .Key = OUTPUT});
		graph::RenderGraph graph;
		core::Name offender;
		REQUIRE(graph::Build(document, graph, offender) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(renderer.SetPipeline(pipeline, graph));
	}

	// Reads an RGBA16F graph image back as floats.
	std::vector<glm::vec4>
	CaptureHalf(Renderer &renderer, core::Name resource, uint32_t width, uint32_t height) {
		auto *device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device);
		auto *texture = static_cast<SDL_GPUTexture *>(renderer.ResourceTexture(resource, 0));
		REQUIRE(device != nullptr);
		REQUIRE(texture != nullptr);
		const size_t stride = (size_t(width) * 8 + 255) / 256 * 256;
		SDL_GPUTransferBufferCreateInfo info{};
		info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		info.size = uint32_t(stride * height);
		SDL_GPUTransferBuffer *transfer = gpu::CreateTransferBuffer(device, &info);
		REQUIRE(transfer != nullptr);
		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command != nullptr);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		SDL_GPUTextureRegion source{};
		source.texture = texture;
		source.w = width;
		source.h = height;
		source.d = 1;
		SDL_GPUTextureTransferInfo destination{};
		destination.transfer_buffer = transfer;
		destination.pixels_per_row = uint32_t(stride / 8);
		destination.rows_per_layer = height;
		SDL_DownloadFromGPUTexture(copy, &source, &destination);
		SDL_EndGPUCopyPass(copy);
		SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		REQUIRE(fence != nullptr);
		REQUIRE(SDL_WaitForGPUFences(device, true, &fence, 1));
		SDL_ReleaseGPUFence(device, fence);
		const auto *mapped =
			static_cast<const std::byte *>(SDL_MapGPUTransferBuffer(device, transfer, false));
		REQUIRE(mapped != nullptr);
		std::vector<glm::vec4> pixels(size_t(width) * height);
		for (uint32_t y = 0; y < height; ++y) {
			for (uint32_t x = 0; x < width; ++x) {
				std::array<uint16_t, 4> halves{};
				std::memcpy(halves.data(), mapped + y * stride + x * 8, 8);
				pixels[y * width + x] = glm::vec4(
					glm::unpackHalf1x16(halves[0]),
					glm::unpackHalf1x16(halves[1]),
					glm::unpackHalf1x16(halves[2]),
					glm::unpackHalf1x16(halves[3])
				);
			}
		}
		SDL_UnmapGPUTransferBuffer(device, transfer);
		gpu::ReleaseTransferBuffer(device, transfer);
		return pixels;
	}

	struct DecodedExit {
		bool Lensed = false;
		// -1 A, +1 B, 0 lost.
		int Side = 0;
		glm::dvec3 Direction{0.0};
	};

	// The inverse of `EncodeExit` in wormhole.frag.
	DecodedExit Decode(const glm::vec4 &pixel) {
		DecodedExit exit;
		if (pixel.x < -8.0f) return exit;
		exit.Lensed = true;
		const double code = std::round(double(pixel.x) / 4.0);
		exit.Side = code == 0.0 ? -1 : (code == 1.0 ? 1 : 0);
		if (exit.Side == 0) return exit;
		glm::dvec2 octahedral{double(pixel.x) - 4.0 * code + pixel.y, double(pixel.z) + pixel.w};
		glm::dvec3 direction{
			octahedral.x, octahedral.y, 1.0 - std::abs(octahedral.x) - std::abs(octahedral.y)
		};
		if (direction.z < 0.0) {
			const glm::dvec2 folded =
				(1.0 - glm::abs(glm::dvec2(direction.y, direction.x))) *
				glm::dvec2(direction.x >= 0.0 ? 1.0 : -1.0, direction.y >= 0.0 ? 1.0 : -1.0);
			direction.x = folded.x;
			direction.y = folded.y;
		}
		exit.Direction = glm::normalize(direction);
		return exit;
	}

	double AngleDegrees(glm::dvec3 a, glm::dvec3 b) {
		return std::atan2(glm::length(glm::cross(a, b)), glm::dot(a, b)) * 180.0 / std::numbers::pi;
	}

	wormhole::WormholeShape LibraryShapeOf(const ShapeCase &shape) {
		const auto floored = [](float length) { return std::max(double(length), wormhole::MINIMUM_LENGTH); };
		return {
			.Kind = static_cast<wormhole::ShapeKind>(shape.Shape),
			.Size = {floored(shape.Size.X), floored(shape.Size.Y), floored(shape.Size.Z)},
			.Depth = floored(shape.Depth),
			.Squash = shape.Squash,
			.Softness = shape.Softness,
		};
	}

	struct Parity {
		size_t Lensed = 0;
		size_t Compared = 0;
		size_t SideMismatches = 0;
		size_t Lost = 0;
		// Pixels whose CPU exit itself moves more than ILL_CONDITIONED_DEGREES
		// when the ray turns by PERTURBATION_RADIANS: chaotic rays near a sharp
		// edge or the photon ring, where float and double cannot agree.
		size_t IllConditioned = 0;
		double Mean = 0.0;
		double Worst = 0.0;
		// Every compared pixel, ill-conditioned ones included.
		double RawMean = 0.0;
		// The GPU against the library's fine reference march, every
		// REFERENCE_STRIDE-th pixel: the render step's own discretisation.
		double ReferenceMean = 0.0;
	};

	// Ten times the float ray's own rounding, so a well-conditioned pixel
	// barely moves under it.
	constexpr double PERTURBATION_RADIANS = 1e-5;
	constexpr double ILL_CONDITIONED_DEGREES = 1.0;
	// Only a pixel that disagrees by more than this is tested for conditioning.
	constexpr double SUSPECT_DEGREES = 0.05;
	constexpr uint32_t REFERENCE_STRIDE = 7;

	// Renders mouth A at the origin from `eye` and compares every lensed pixel.
	Parity Measure(
		Renderer &renderer,
		View &view,
		const ShapeCase &shapeCase,
		const core::Vector3 &eye,
		const std::optional<wormhole::LensTable> &table
	) {
		scene::WormholeState pair;
		pair.FrameA = core::CFrame{};
		pair.FrameB = core::CFrame{core::Vector3{200.0f, 0.0f, 0.0f}};
		pair.EntityA = 1;
		pair.EntityB = 2;
		pair.Size = shapeCase.Size;
		pair.Depth = shapeCase.Depth;
		pair.Squash = shapeCase.Squash;
		pair.Softness = shapeCase.Softness;
		pair.Shape = shapeCase.Shape;
		view.Lighting.Wormholes[0] = pair;
		view.Lighting.WormholeCount = 1;
		view.CameraFrame = core::CFrame::LookAt(eye, {0.0f, 0.0f, 0.0f});
		view.Damage.Scene = true;
		OverlayImage overlay;
		REQUIRE(renderer.Render(std::span(&view, 1), overlay, nullptr, false).Ran(core::Name("wormholes")));
		const auto pixels = CaptureHalf(renderer, OUTPUT, EXTENT, EXTENT);

		const wormhole::WormholeShape shape = LibraryShapeOf(shapeCase);
		const double lens = wormhole::DefaultLensRadius(shape);
		const auto answer = [&](const wormhole::WormholeRay &ray) {
			return table ? wormhole::LookupLens(*table, ray)
						 : wormhole::March(shape, lens, ray, wormhole::RenderSettings(shape));
		};
		const glm::mat4 inverse =
			glm::inverse(scene::ResolveCamera(view.CameraFrame, view.Camera, 1.0f).ViewProjection);
		Parity parity;
		double sum = 0.0;
		double rawSum = 0.0;
		double referenceSum = 0.0;
		size_t referenceCount = 0;
		for (uint32_t y = 0; y < EXTENT; ++y) {
			for (uint32_t x = 0; x < EXTENT; ++x) {
				const DecodedExit gpu = Decode(pixels[y * EXTENT + x]);
				if (!gpu.Lensed) continue;
				++parity.Lensed;
				const glm::vec2 uv{(float(x) + 0.5f) / EXTENT, (float(y) + 0.5f) / EXTENT};
				const glm::vec4 far = inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
				const glm::dvec3 origin{eye.X, eye.Y, eye.Z};
				const glm::dvec3 direction = glm::normalize(glm::dvec3(far) / double(far.w) - origin);
				const auto rayAlong = [&](glm::dvec3 heading) {
					return wormhole::WormholeRay{
						wormhole::MouthSide::A,
						{origin.x, origin.y, origin.z},
						{heading.x, heading.y, heading.z}
					};
				};
				const wormhole::WormholeRay ray = rayAlong(direction);
				const wormhole::MarchExit cpu = answer(ray);
				if (cpu.Lost || gpu.Side == 0) {
					++parity.Lost;
					if (cpu.Lost != (gpu.Side == 0)) ++parity.SideMismatches;
					continue;
				}
				const int cpuSide = cpu.Side == wormhole::MouthSide::A ? -1 : 1;
				const glm::dvec3 expected =
					glm::normalize(glm::dvec3{cpu.Direction.X, cpu.Direction.Y, cpu.Direction.Z});
				const double error = cpuSide == gpu.Side ? AngleDegrees(expected, gpu.Direction) : 180.0;
				// A disagreeing pixel is excused only when the library itself
				// cannot hold its answer under a turn far below float rounding.
				if (error > SUSPECT_DEGREES) {
					const glm::dvec3 across =
						glm::normalize(glm::cross(direction, glm::dvec3(0.0, 1.0, 0.0)));
					const glm::dvec3 up = glm::cross(across, direction);
					double spread = 0.0;
					for (const glm::dvec3 turn : {across, up, -across, -up}) {
						const wormhole::MarchExit moved =
							answer(rayAlong(glm::normalize(direction + turn * PERTURBATION_RADIANS)));
						spread = std::max(
							spread,
							moved.Lost || moved.Side != cpu.Side
								? 180.0
								: AngleDegrees(
									  expected,
									  glm::dvec3{moved.Direction.X, moved.Direction.Y, moved.Direction.Z}
								  )
						);
					}
					if (spread > ILL_CONDITIONED_DEGREES) {
						++parity.IllConditioned;
						rawSum += error;
						continue;
					}
				}
				if (cpuSide != gpu.Side) {
					++parity.SideMismatches;
					continue;
				}
				sum += error;
				rawSum += error;
				parity.Worst = std::max(parity.Worst, error);
				++parity.Compared;
				if ((x + y * EXTENT) % REFERENCE_STRIDE != 0) continue;
				const wormhole::MarchExit reference =
					wormhole::March(shape, lens, ray, wormhole::ReferenceSettings(shape));
				if (reference.Lost || reference.Side != cpu.Side) continue;
				referenceSum += AngleDegrees(
					glm::dvec3{reference.Direction.X, reference.Direction.Y, reference.Direction.Z},
					gpu.Direction
				);
				++referenceCount;
			}
		}
		parity.Mean = parity.Compared ? sum / double(parity.Compared) : 0.0;
		const size_t raw = parity.Compared + parity.IllConditioned;
		parity.RawMean = raw ? rawSum / double(raw) : 0.0;
		parity.ReferenceMean = referenceCount ? referenceSum / double(referenceCount) : 0.0;
		return parity;
	}
}

TEST_CASE("the wormhole shader matches the CPU library per pixel", "[render][gpu][wormhole][.]") {
	test_support::SetWormholeExitOutputForTests(true);
	test_support::SetWormholeSynchronousBakeForTests(true);
	struct Reset {
		~Reset() {
			test_support::SetWormholeExitOutputForTests(false);
			test_support::SetWormholeSynchronousBakeForTests(false);
		}
	} reset;
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.parity");
	InstallPipeline(fixture.Render, pipeline);

	// A far wall, so the frame has geometry and every lensed pixel's scene
	// depth lies behind the lens.
	const core::Name wall("wormhole.gpu.wall");
	assets::MeshData mesh;
	mesh.Vertices = {
		{{-1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
		{{1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
		{{1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
		{{-1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}},
	};
	mesh.Indices = {0, 1, 2, 0, 2, 3};
	mesh.ComputeBounds();
	REQUIRE(fixture.Render.AddMesh(wall, mesh));
	scene::DrawInstance instance;
	instance.Source = 1;
	instance.Mesh = wall;
	instance.Frame.Position = {0.0f, 0.0f, -60.0f};
	instance.HalfExtent = {200.0f, 200.0f, 0.01f};
	instance.Tint = {0.5f, 0.5f, 0.5f};
	instance.CastShadow = false;

	SceneTarget target{EXTENT, EXTENT};
	View view;
	view.World = 431;
	view.WorldName = core::Name("wormhole.gpu.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.0f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 400.0f;
	view.Instances = std::span(&instance, 1);
	view.OverrideLighting = true;

	// Outside the lens, inside it, and grazing the rim.
	const std::array<std::pair<const char *, core::Vector3>, 3> eyes{{
		{"outside", {0.4f, 1.1f, 9.0f}},
		{"inside", {0.2f, 0.5f, 2.6f}},
		{"rim", {2.2f, 0.3f, 3.0f}},
	}};
	for (const ShapeCase &shape : CASES) {
		const wormhole::WormholeShape library = LibraryShapeOf(shape);
		std::optional<wormhole::LensTable> table;
		if (library.Kind == wormhole::ShapeKind::Sphere) {
			table = wormhole::BakeLensTable(library, wormhole::DefaultLensRadius(library), 256, 256);
			REQUIRE(table);
		}
		for (const auto &[eyeName, eye] : eyes) {
			const Parity parity = Measure(fixture.Render, view, shape, eye, table);
			std::cout << "wormhole parity " << shape.Name << " " << eyeName << ": lensed=" << parity.Lensed
					  << " compared=" << parity.Compared << " side-mismatches=" << parity.SideMismatches
					  << " lost=" << parity.Lost << " ill-conditioned=" << parity.IllConditioned
					  << " mean-deg=" << parity.Mean << " raw-mean-deg=" << parity.RawMean
					  << " worst-deg=" << parity.Worst << " reference-mean-deg=" << parity.ReferenceMean
					  << '\n';
			INFO(shape.Name << " " << eyeName);
			CHECK(parity.Compared > parity.Lensed / 2);
			CHECK(parity.Mean < 0.1);
			// Chaotic rays are a thin set: the photon ring and the sharp edges.
			// The inside views of the thin box and prism and the cylinder measure
			// 2.2 to 2.6 percent; every outside view stays under 0.7.
			CHECK(parity.IllConditioned * 100 <= parity.Lensed * 3);
			// Side choice flips only on the critical rim, a pixel ring at most.
			CHECK(parity.SideMismatches <= parity.Lensed / 50 + 2);
		}
	}
}

TEST_CASE("a throat rider is never drawn into a mouth's cube", "[render][gpu][wormhole][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.riders");
	InstallPipeline(fixture.Render, pipeline);
	const core::Name card("wormhole.gpu.card");
	assets::MeshData mesh;
	mesh.Vertices = {
		{{-1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
		{{1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
		{{1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
		{{-1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}},
	};
	mesh.Indices = {0, 1, 2, 0, 2, 3};
	mesh.ComputeBounds();
	REQUIRE(fixture.Render.AddMesh(card, mesh));

	// Grey walls in both worlds, and a green rider card (both faces) inside
	// mouth A's lens, which a view through mouth B looks straight at.
	std::array<scene::DrawInstance, 5> instances{};
	for (size_t index = 0; index < 2; ++index) {
		scene::DrawInstance &wall = instances[index];
		wall.Source = 10 + index;
		wall.Mesh = card;
		wall.Frame.Position = {index == 0 ? 0.0f : 200.0f, 0.0f, -30.0f};
		wall.HalfExtent = {60.0f, 60.0f, 0.01f};
		wall.Tint = {0.5f, 0.5f, 0.5f};
		wall.CastShadow = false;
	}
	for (size_t face = 0; face < 2; ++face) {
		scene::DrawInstance &rider = instances[2 + face];
		rider.Source = 7;
		rider.Mesh = card;
		rider.Frame = core::CFrame(
			core::Vector3{0.0f, 0.0f, -1.0f},
			face == 0 ? glm::quat(1, 0, 0, 0) : glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0, 1, 0))
		);
		rider.HalfExtent = {0.25f, 0.25f, 0.01f};
		rider.Tint = {0.05f, 1.0f, 0.05f};
		rider.CastShadow = false;
	}
	// A grey wall behind the rider in mouth A's own world, seen through B.
	instances[4] = instances[0];
	instances[4].Source = 12;
	instances[4].Frame.Position = {0.0f, 0.0f, 30.0f};
	instances[4].Frame = core::CFrame(instances[4].Frame.Position, glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0, 1, 0)));

	SceneTarget target{EXTENT, EXTENT};
	View view;
	view.World = 432;
	view.WorldName = core::Name("wormhole.gpu.riders.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.0f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 400.0f;
	view.Instances = std::span(instances);
	view.OverrideLighting = true;
	scene::WormholeState pair;
	pair.FrameB = core::CFrame{core::Vector3{200.0f, 0.0f, 0.0f}};
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Size = {1.0f, 1.0f, 1.0f};
	pair.Depth = 0.25f;
	pair.Softness = 0.1f;
	view.Lighting.Wormholes[0] = pair;
	view.Lighting.WormholeCount = 1;

	const auto green = [&](core::Vector3 eye, core::Vector3 at, bool listed) {
		view.Lighting.WormholeRiders[0] = {.Entity = 7, .Pair = 0};
		view.Lighting.WormholeRiderCount = listed ? 1 : 0;
		view.CameraFrame = core::CFrame::LookAt(eye, at);
		view.Damage.Scene = true;
		OverlayImage overlay;
		for (int frame = 0; frame < 2; ++frame)
			(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		size_t count = 0;
		const auto pixels = CaptureHalf(fixture.Render, OUTPUT, EXTENT, EXTENT);
		for (const glm::vec4 &pixel : pixels)
			count += pixel.g > 2.0f * pixel.r && pixel.g > 2.0f * pixel.b ? 1 : 0;
		return count;
	};
	// Through mouth B into mouth A's world: its cube must not hold the rider.
	const size_t throughUnlisted = green({200.0f, 0.3f, 6.0f}, {200.0f, 0.0f, 0.0f}, false);
	const size_t throughListed = green({200.0f, 0.3f, 6.0f}, {200.0f, 0.0f, 0.0f}, true);
	std::cout << "wormhole riders: through-unlisted=" << throughUnlisted << " through-listed=" << throughListed
			  << '\n';
	// The same card, unlisted, is in mouth A's cube; listed as a rider it is not.
	CHECK(throughUnlisted > 0);
	CHECK(throughListed == 0);
}

TEST_CASE("an observer sees one copy of a throat rider, shrinking as it sinks", "[render][gpu][wormhole][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.apparent");
	InstallPipeline(fixture.Render, pipeline);
	const core::Name card("wormhole.gpu.apparent.card");
	assets::MeshData mesh;
	mesh.Vertices = {
		{{-1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
		{{1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
		{{1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
		{{-1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}},
	};
	mesh.Indices = {0, 1, 2, 0, 2, 3};
	mesh.ComputeBounds();
	REQUIRE(fixture.Render.AddMesh(card, mesh));

	// Grey walls behind both mouths and a green card riding mouth A's throat,
	// facing an observer outside the lens.
	std::array<scene::DrawInstance, 3> instances{};
	for (size_t index = 0; index < 2; ++index) {
		scene::DrawInstance &wall = instances[index];
		wall.Source = 10 + index;
		wall.Mesh = card;
		wall.Frame.Position = {index == 0 ? 0.0f : 200.0f, 0.0f, -30.0f};
		wall.HalfExtent = {60.0f, 60.0f, 0.01f};
		wall.Tint = {0.5f, 0.5f, 0.5f};
		wall.CastShadow = false;
	}
	SceneTarget target{EXTENT, EXTENT};
	View view;
	view.World = 433;
	view.WorldName = core::Name("wormhole.gpu.apparent.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.0f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 400.0f;
	view.Instances = std::span(instances);
	view.OverrideLighting = true;
	view.CameraFrame = core::CFrame::LookAt({0.0f, 0.3f, 6.0f}, {0.0f, 0.0f, 0.0f});
	scene::WormholeState pair;
	pair.FrameB = core::CFrame{core::Vector3{200.0f, 0.0f, 0.0f}};
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Size = {1.0f, 1.0f, 1.0f};
	pair.Depth = 0.25f;
	pair.Softness = 0.1f;
	view.Lighting.Wormholes[0] = pair;
	view.Lighting.WormholeCount = 1;

	// Green pixels and how many separate blobs they form.
	const auto look = [&](float w) {
		scene::DrawInstance &rider = instances[2];
		rider.Source = 7;
		rider.Mesh = card;
		rider.Frame = core::CFrame(core::Vector3{0.0f, 0.0f, 0.2f});
		rider.HalfExtent = {0.4f, 0.4f, 0.01f};
		rider.Tint = {0.05f, 1.0f, 0.05f};
		rider.CastShadow = false;
		view.Lighting.WormholeRiders[0] = {.Entity = 7, .Pair = 0, .Position = {0.0f, 0.0f, 0.2f, w}};
		view.Lighting.WormholeRiderCount = 1;
		view.Damage.Scene = true;
		OverlayImage overlay;
		for (int frame = 0; frame < 2; ++frame)
			(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		const auto pixels = CaptureHalf(fixture.Render, OUTPUT, EXTENT, EXTENT);
		std::vector<uint8_t> isGreen(pixels.size());
		size_t count = 0;
		for (size_t index = 0; index < pixels.size(); ++index) {
			const glm::vec4 &pixel = pixels[index];
			isGreen[index] = pixel.g > 2.0f * pixel.r && pixel.g > 2.0f * pixel.b ? 1 : 0;
			count += isGreen[index];
		}
		size_t blobs = 0;
		std::vector<size_t> stack;
		for (size_t start = 0; start < isGreen.size(); ++start) {
			if (isGreen[start] != 1) continue;
			++blobs;
			stack.push_back(start);
			isGreen[start] = 2;
			while (!stack.empty()) {
				const size_t at = stack.back();
				stack.pop_back();
				const size_t x = at % EXTENT;
				const size_t y = at / EXTENT;
				const std::array<std::pair<size_t, bool>, 4> next{{
					{at - 1, x > 0}, {at + 1, x + 1 < EXTENT}, {at - EXTENT, y > 0}, {at + EXTENT, y + 1 < EXTENT}
				}};
				for (const auto &[neighbour, valid] : next) {
					if (!valid || isGreen[neighbour] != 1) continue;
					isGreen[neighbour] = 2;
					stack.push_back(neighbour);
				}
			}
		}
		return std::pair{count, blobs};
	};
	size_t previous = std::numeric_limits<size_t>::max();
	for (int step = 0; step < 6; ++step) {
		const float w = -0.25f * (1.0f - float(step) / 6.0f);
		const auto [count, blobs] = look(w);
		std::cout << "wormhole apparent rider: w=" << w << " green=" << count << " blobs=" << blobs << '\n';
		INFO("w " << w);
		CHECK(count > 0);
		CHECK(blobs == 1);
		CHECK(count < previous);
		previous = count;
	}
}
