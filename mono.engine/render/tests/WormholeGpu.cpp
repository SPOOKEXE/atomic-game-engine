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
#include <engine/ecs/Classes.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/View.hpp>
#include <engine/render/portal/PortalImageDemand.hpp>
#include <engine/render/portal/PortalImageRuntime.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>
#include <engine/wormhole/LensTable.hpp>
#include <engine/wormhole/March.hpp>
#include <engine/wormhole/Traverse.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_adapters.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtx/quaternion.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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
	instances[4].Frame = core::CFrame(
		instances[4].Frame.Position, glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0, 1, 0))
	);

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
	std::cout << "wormhole riders: through-unlisted=" << throughUnlisted
			  << " through-listed=" << throughListed << '\n';
	// The same card, unlisted, is in mouth A's cube; listed as a rider it is not.
	CHECK(throughUnlisted > 0);
	CHECK(throughListed == 0);
}

TEST_CASE(
	"an observer sees one copy of a throat rider, shrinking as it sinks", "[render][gpu][wormhole][.]"
) {
	const int rate = GENERATE(30, 60, 144, 240);
	CAPTURE(rate);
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
				const std::array<std::pair<size_t, bool>, 4> next{
					{{at - 1, x > 0},
					 {at + 1, x + 1 < EXTENT},
					 {at - EXTENT, y > 0},
					 {at + EXTENT, y + 1 < EXTENT}}
				};
				for (const auto &[neighbour, valid] : next) {
					if (!valid || isGreen[neighbour] != 1) continue;
					isGreen[neighbour] = 2;
					stack.push_back(neighbour);
				}
			}
		}
		return std::pair{count, blobs};
	};
	// The rider sinks from w = -0.25 to -0.04 in half a second, one render a
	// frame: never two blobs, never larger than the frame before.
	const int frames = rate / 2;
	size_t first = 0;
	size_t previous = std::numeric_limits<size_t>::max();
	for (int frame = 0; frame <= frames; ++frame) {
		const float w = -0.25f * (1.0f - (5.0f / 6.0f) * float(frame) / float(frames));
		const auto [count, blobs] = look(w);
		INFO("w " << w);
		CHECK(count > 0);
		CHECK(blobs == 1);
		CHECK(count <= previous);
		if (frame == 0) first = count;
		previous = count;
	}
	std::cout << "wormhole apparent rider at " << rate << " FPS: green " << first << " to " << previous
			  << " over " << frames << " frames\n";
	CHECK(previous * 2 < first);
}

namespace {
	// The most one frame-to-frame change may exceed the larger of its two
	// neighbours by. A route switch that pops changes the picture in one
	// frame and not the next: an exit that skipped the sphere's half-turn
	// roll measured 11x, smooth flights through every shape stay under 1.2.
	constexpr double FLIGHT_POP_RATIO = 4.0;
	// Added to the neighbours at 60 FPS, so frames that barely change (a far
	// wall sliding a few texels) are not divisors that turn noise into a pop.
	constexpr double FLIGHT_POP_FLOOR = 0.005;
	// Past the ambient light's reach, in lens radii, with a margin for the floor
	// point a pixel centre stands for.
	constexpr double WORMHOLE_AMBIENT_REACH_TEST = 4.5;
	// The share of a near object's on-screen shift (against the reference
	// march) left after the parallax step; measured 0.46 at 64 px.
	constexpr double PARALLAX_REMAINING = 0.6;

	// One eye flown along +Z through mouth A of a pair whose mouth B has the
	// same orientation, stepped the way `physics::TraverseWormholeCameras`
	// steps a camera: straight in world until its segment enters the capture
	// region, then a rider on the surface, then straight again from where it
	// leaves. Returns the per-frame eye for the renderer.
	struct EyeFlight {
		wormhole::WormholeShape Shape;
		core::Vector3 MouthB;
		glm::dvec3 Position;
		glm::dvec3 Velocity;
		bool OnSideB = false;
		std::optional<wormhole::WormholeRider> Rider;
		wormhole::RiderAxes Axes;
		// The trip's turn, applied to the eye's look and up when it leaves,
		// as `TraverseWormholeCameras` does: a sphere's straight pass rolls
		// the view half a turn about the pass axis.
		glm::dmat3 Turn{1.0};

		glm::dvec3 Reflection() const {
			const wormhole::Double3 r = wormhole::ChartReflection(Shape.Kind);
			return {r.X, r.Y, r.Z};
		}

		// World of a chart point on `sideB`.
		glm::dvec3 World(wormhole::Double3 chart, bool sideB) const {
			const glm::dvec3 local{chart.X, chart.Y, chart.Z};
			return sideB ? glm::dvec3(MouthB.X, MouthB.Y, MouthB.Z) + Reflection() * local : local;
		}

		// Advances one frame of `seconds`; false once lost.
		bool Step(double seconds) {
			const wormhole::MarchSettings settings = wormhole::RiderSettings(Shape);
			if (!Rider && !OnSideB) {
				const glm::dvec3 to = Position + Velocity * seconds;
				const auto hit =
					wormhole::FirstCapture(Shape, {Position.x, Position.y, Position.z}, {to.x, to.y, to.z});
				if (!hit) {
					Position = to;
					return true;
				}
				const glm::dvec3 at = Position + (to - Position) * *hit;
				Rider = wormhole::EnterRider(
					Shape, wormhole::MouthSide::A, {at.x, at.y, at.z}, {Velocity.x, Velocity.y, Velocity.z}
				);
				if (!Rider) return false;
				Axes = {};
				wormhole::TransportAxes(Shape, Rider->State, Axes);
				seconds *= 1.0 - *hit;
			}
			if (Rider) {
				const wormhole::RiderStep step =
					wormhole::AdvanceOrientedRider(Shape, *Rider, Axes, seconds, settings);
				if (step.Lost) return false;
				if (!step.Left) return true;
				OnSideB = step.LeftSide == wormhole::MouthSide::B;
				Position = World(step.Position, OnSideB);
				const glm::dvec3 velocity{step.Velocity.X, step.Velocity.Y, step.Velocity.Z};
				Velocity = OnSideB ? Reflection() * velocity : velocity;
				const std::array<wormhole::Double3, 3> rotation = wormhole::AxesRotation(Axes);
				glm::dmat3 carried{1.0};
				for (int axis = 0; axis < 3; ++axis)
					carried[axis] = glm::dvec3(rotation[axis].X, rotation[axis].Y, rotation[axis].Z);
				glm::dmat3 reflect{1.0};
				for (int axis = 0; axis < 3; ++axis)
					reflect[axis][axis] = Reflection()[axis];
				if (OnSideB) Turn = reflect * carried;
				Rider.reset();
				seconds = step.RemainingSeconds;
			}
			Position += Velocity * seconds;
			return true;
		}

		// The camera frame and eye state the renderer is handed this frame.
		void Fill(View &view) const {
			view.Lighting.WormholeEye = {};
			glm::dvec3 at = Position;
			if (Rider) {
				const wormhole::Double4 &p = Rider->State.Position;
				at = World(p.Spatial(), p.W > 0.0);
				scene::WormholeEyeState &eye = view.Lighting.WormholeEye;
				eye.Inside = true;
				eye.Pair = 0;
				eye.EntrySide = 0;
				const double position[4] = {p.X, p.Y, p.Z, p.W};
				for (size_t index = 0; index < 4; ++index)
					eye.Position[index] = float(position[index]);
				for (size_t axis = 0; axis < 3; ++axis) {
					const wormhole::Double4 &value = Axes.Axes[axis];
					const double parts[4] = {value.X, value.Y, value.Z, value.W};
					for (size_t index = 0; index < 4; ++index)
						eye.Axes[4 * axis + index] = float(parts[index]);
				}
			}
			const core::Vector3 eye{float(at.x), float(at.y), float(at.z)};
			const glm::dvec3 look = Turn * glm::dvec3(0.0, 0.0, 1.0);
			const glm::dvec3 up = Turn * glm::dvec3(0.0, 1.0, 0.0);
			view.CameraFrame = core::CFrame::LookAt(
				eye,
				eye + core::Vector3{float(look.x), float(look.y), float(look.z)},
				core::Vector3{float(up.x), float(up.y), float(up.z)}
			);
		}
	};
}

TEST_CASE("an eye flown through each shape has no frame-to-frame pop", "[render][gpu][wormhole][.]") {
	test_support::SetWormholeSynchronousBakeForTests(true);
	struct Reset {
		~Reset() {
			test_support::SetWormholeSynchronousBakeForTests(false);
		}
	} reset;
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.flight");
	InstallPipeline(fixture.Render, pipeline);
	const core::Name card("wormhole.gpu.flight.card");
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

	// A grid of coloured cards on a wall ahead of each mouth, facing it, so
	// any jump in the picture shows as a large change in many pixels.
	std::vector<scene::DrawInstance> instances;
	for (int world = 0; world < 2; ++world) {
		for (int row = -3; row <= 3; ++row) {
			for (int column = -3; column <= 3; ++column) {
				scene::DrawInstance tile;
				tile.Source = 100 + instances.size();
				tile.Mesh = card;
				tile.Frame = core::CFrame(
					core::Vector3{float(world * 200 + column * 3), float(row * 3), 12.0f},
					glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0, 1, 0))
				);
				tile.HalfExtent = {1.5f, 1.5f, 0.01f};
				const float hue = float((row + 3) * 7 + column + 3) / 49.0f;
				tile.Tint = {0.2f + 0.8f * hue, 0.2f + 0.8f * (1.0f - hue), world == 0 ? 0.9f : 0.1f};
				tile.CastShadow = false;
				instances.push_back(tile);
			}
		}
	}
	constexpr uint32_t SIDE = 64;
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = 434;
	view.WorldName = core::Name("wormhole.gpu.flight.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.2f;
	view.Camera.NearPlane = 0.02f;
	view.Camera.FarPlane = 400.0f;
	view.Instances = std::span(instances);
	view.OverrideLighting = true;

	// Two seconds of flight at each frame rate. A frame's change scales with
	// its length, so the noise floor does too.
	const int rate = GENERATE(30, 60, 144, 240);
	CAPTURE(rate);
	const double floor = FLIGHT_POP_FLOOR * 60.0 / rate;
	for (const ShapeCase &shapeCase : CASES) {
		if (std::string_view(shapeCase.Name) == "studio-disc") continue;
		INFO(shapeCase.Name);
		scene::WormholeState pair;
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
		const wormhole::WormholeShape shape = wormhole::Sanitized(LibraryShapeOf(shapeCase));
		const bool torus = shape.Kind == wormhole::ShapeKind::Torus;
		EyeFlight flight{
			.Shape = shape,
			.MouthB = pair.FrameB.Position,
			.Position = {torus ? shape.Size.X : 0.0, 0.05, -3.0},
			.Velocity = {0.0, 0.0, 3.0},
			.Rider = std::nullopt,
			.Axes = {},
		};
		std::vector<glm::vec4> previous;
		std::vector<double> changes;
		bool rode = false;
		for (int frame = 0; frame < 2 * rate; ++frame) {
			REQUIRE(flight.Step(1.0 / rate));
			rode = rode || flight.Rider.has_value();
			flight.Fill(view);
			view.Damage.Scene = true;
			OverlayImage overlay;
			(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			std::vector<glm::vec4> pixels = CaptureHalf(fixture.Render, OUTPUT, SIDE, SIDE);
			if (!previous.empty()) {
				double sum = 0.0;
				for (size_t index = 0; index < pixels.size(); ++index) {
					const glm::vec3 delta = glm::abs(glm::vec3(pixels[index]) - glm::vec3(previous[index]));
					sum += double(delta.r + delta.g + delta.b) / 3.0;
				}
				changes.push_back(sum / double(pixels.size()));
			}
			previous = std::move(pixels);
		}
		REQUIRE(rode);
		CHECK(flight.OnSideB);
		// A pop is a change much larger than both of its neighbours: approaching
		// the lens changes the picture fast, but smoothly.
		double worst = 0.0;
		for (size_t index = 1; index + 1 < changes.size(); ++index) {
			const double around = std::max(changes[index - 1], changes[index + 1]);
			worst = std::max(worst, changes[index] / (around + floor));
		}
		std::cout << "wormhole flight at " << rate << " FPS " << shapeCase.Name
				  << ": worst change over its neighbours=" << worst << '\n';
		CHECK(worst <= FLIGHT_POP_RATIO);
	}
}

TEST_CASE("a far world's cube faces land the same way up as a local cube", "[render][gpu][wormhole][.]") {
	// Two worlds: the far one holds a room of six coloured walls around its
	// mouth. The near view looks into mouth A once with a stand-in B whose
	// six faces come from the far world's renderer, and once with a local B
	// in a copy of that room. Each lensed pixel's wall colour must agree.
	scene::RegisterSceneClasses();
	world::Universe universe;
	const world::WorldId near = universe.Create({.Name = core::Name("wormhole.far-cube.near")});
	const world::WorldId far = universe.Create({.Name = core::Name("wormhole.far-cube.far")});
	world::PresentationLimits limits;
	limits.MessagesPerEndpoint = 16;
	REQUIRE(universe.ConfigurePresentation(710, limits));
	const auto replies = universe.OpenPresentation(near, core::Name(PORTAL_REPLY_CHANNEL)).Address;
	const auto requests = universe.OpenPresentation(far, core::Name(PORTAL_REQUEST_CHANNEL)).Address;

	// The far mouth, turned so a face order or axis mistake cannot cancel out.
	const core::CFrame mouthB(
		core::Vector3{3.0f, 1.0f, -2.0f}, glm::angleAxis(0.6f, glm::normalize(glm::vec3(1.0f, 2.0f, 0.5f)))
	);
	const std::array<core::Color3, 6> colours{{
		{1.0f, 0.1f, 0.1f},
		{0.1f, 1.0f, 0.1f},
		{0.1f, 0.1f, 1.0f},
		{1.0f, 1.0f, 0.1f},
		{0.1f, 1.0f, 1.0f},
		{1.0f, 0.1f, 1.0f},
	}};
	std::vector<scene::DrawInstance> room;
	universe.Enter(far, [&](ecs::Store &store) {
		const auto workspace = scene::InstallServices(store);
		const std::array<core::Vector3, 6> normals{{
			{1, 0, 0},
			{-1, 0, 0},
			{0, 1, 0},
			{0, -1, 0},
			{0, 0, 1},
			{0, 0, -1},
		}};
		for (size_t index = 0; index < 6; ++index) {
			scene::PartDesc wall;
			const core::Vector3 normal = normals[index];
			wall.Frame.Position = mouthB.Position + normal * 12.0f;
			wall.Size = core::Vector3{
				normal.X != 0.0f ? 0.2f : 24.0f,
				normal.Y != 0.0f ? 0.2f : 24.0f,
				normal.Z != 0.0f ? 0.2f : 24.0f
			};
			const auto part = scene::MakePart(store, wall);
			REQUIRE(store.SetParent(part, workspace));
			store.GetMutable<scene::Visual>(part)->Tint = colours[index];
		}
		// A white marker up and to the side, so a mirrored face is not symmetric.
		scene::PartDesc marker;
		marker.Frame.Position = mouthB.Position + core::Vector3{4.0f, 6.0f, 11.5f};
		marker.Size = {3.0f, 3.0f, 0.5f};
		const auto part = scene::MakePart(store, marker);
		REQUIRE(store.SetParent(part, workspace));
		store.GetMutable<scene::Visual>(part)->Tint = {1.0f, 1.0f, 1.0f};
		scene::CapturePreviousTransforms(store);
		store.SetResource(scene::Sun{{0.3f, 0.8f, 0.5f}, {0.6f, 0.6f, 0.6f}});
		RegisterPresentationComponents();
		store.SetResource(DrawList{});
		scene::SyncRendered(store);
		CollectInstances(store);
		const auto *draws = store.Resource<DrawList>();
		REQUIRE(draws != nullptr);
		room.assign(draws->Instances.begin(), draws->Instances.end());
	});
	REQUIRE(room.size() == 7);

	FixtureDevice nearDevice;
	FixtureDevice farDevice;
	nearDevice.Initialise();
	farDevice.Initialise();
	const core::Name pipeline("wormhole.gpu.far-cube");
	InstallPipeline(nearDevice.Render, pipeline);
	PortalImageSource source(universe, nearDevice.Render, near, replies);
	PortalImageProducer producer(universe, farDevice.Render, far, requests);
	constexpr uint32_t SIDE = 64;
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = near.Index;
	view.WorldName = universe.NameOf(near);
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.0f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 200.0f;
	view.OverrideLighting = true;
	scene::WormholeState pair;
	pair.FrameA = core::CFrame{core::Vector3{100.0f, 0.0f, 0.0f}};
	pair.FrameB = mouthB;
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Size = {1.0f, 1.0f, 1.0f};
	pair.Depth = 0.25f;
	pair.Softness = 0.1f;
	view.Lighting.Wormholes[0] = pair;
	view.Lighting.WormholeCount = 1;
	view.CameraFrame = core::CFrame::LookAt({100.3f, 0.4f, 3.2f}, {100.0f, 0.0f, 0.0f});

	// The far faces, asked for the way the client asks.
	const auto started = std::chrono::steady_clock::now();
	const auto now = [&] { return PortalImageInbox::Time{} + (std::chrono::steady_clock::now() - started); };
	constexpr uint32_t FACE = 64;
	std::vector<WormholeImportedFace> faces;
	for (uint8_t face = 0; face < CUBE_FACE_COUNT; ++face) {
		View camera;
		camera.CameraFrame = WormholeCubeFaceFrame(mouthB, face);
		camera.Camera.FieldOfViewRadians = std::numbers::pi_v<float> * 0.5f;
		camera.Camera.NearPlane = 0.05f;
		camera.Camera.FarPlane = 200.0f;
		const core::Name key("wormhole-2-" + std::to_string(face));
		PortalImageDemand demand;
		REQUIRE(
			BuildPortalEyeDemand(
				key,
				camera,
				{.Width = FACE,
				 .Height = FACE,
				 .MaximumExtent = FACE,
				 .RecursionDepth = 0,
				 .PixelBudget = FACE * FACE},
				demand
			) == PortalDemandStatus::Ready
		);
		demand.Binding.World = near.Index;
		demand.Binding.WorldName = view.WorldName;
		demand.Binding.ViewSlot = 0;
		demand.Binding.Portal = key;
		REQUIRE(
			source.Issue(requests, demand.Request, demand.Binding, now()).Status == PortalInboxStatus::Issued
		);
		faces.push_back({pair.EntityB, face, 0, key});
	}
	size_t landed = 0;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (landed < CUBE_FACE_COUNT && std::chrono::steady_clock::now() < deadline) {
		producer.Pump(0, 1, now());
		for (const PortalRuntimeCompletion &done : source.Poll(now())) {
			INFO(done.Diagnostic);
			REQUIRE(done.Status == PortalImageStatus::Ok);
			++landed;
		}
		if (landed < CUBE_FACE_COUNT) SDL_Delay(1);
	}
	REQUIRE(landed == CUBE_FACE_COUNT);
	for (WormholeImportedFace &face : faces) {
		face.Image = source.CurrentImage(face.Key.Text());
		REQUIRE(face.Image != 0);
	}

	// The wall a lensed colour shows, by its largest channels; -1 for none.
	const auto wallOf = [&](const glm::vec4 &pixel) {
		const glm::vec3 colour = glm::vec3(pixel) / std::max(1e-4f, std::max({pixel.r, pixel.g, pixel.b}));
		int best = -1;
		float bestDistance = 0.35f;
		for (size_t index = 0; index < colours.size(); ++index) {
			const glm::vec3 wall{colours[index].R, colours[index].G, colours[index].B};
			const float distance = glm::length(colour - wall);
			if (distance < bestDistance) {
				bestDistance = distance;
				best = int(index);
			}
		}
		return best;
	};
	const auto render = [&](bool remote) {
		view.Lighting.Wormholes[0].RemoteSide = remote ? 1 : scene::WORMHOLE_LOCAL_PAIR;
		view.Lighting.Wormholes[0].RemoteWorld = remote ? universe.NameOf(far) : core::Name{};
		view.Instances =
			remote ? std::span<const scene::DrawInstance>{} : std::span<const scene::DrawInstance>(room);
		view.WormholeFaces =
			remote ? std::span<const WormholeImportedFace>(faces) : std::span<const WormholeImportedFace>{};
		view.Damage.Scene = true;
		OverlayImage overlay;
		for (int frame = 0; frame < 3; ++frame)
			(void)nearDevice.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		return CaptureHalf(nearDevice.Render, OUTPUT, SIDE, SIDE);
	};
	const auto local = render(false);
	const auto remote = render(true);
	size_t compared = 0;
	size_t agreed = 0;
	for (size_t index = 0; index < local.size(); ++index) {
		const int expected = wallOf(local[index]);
		if (expected < 0) continue;
		++compared;
		agreed += wallOf(remote[index]) == expected ? 1 : 0;
	}
	std::cout << "wormhole far cube: compared=" << compared << " agreed=" << agreed << '\n';
	CHECK(compared > SIDE * SIDE / 4);
	// Face edges and filtering differ by a texel; a flipped or swapped face
	// disagrees on whole regions.
	CHECK(agreed * 100 >= compared * 95);
}

TEST_CASE("a mouth's cube shows the sky and transparent parts beyond it", "[render][gpu][wormhole][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.sky");
	InstallPipeline(fixture.Render, pipeline);
	const core::Name card("wormhole.gpu.sky.card");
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

	// A half-transparent red card far beyond mouth B, on the axis a ray
	// straight through mouth A's centre leaves B along; nothing else but sky.
	scene::DrawInstance glass;
	glass.Source = 50;
	glass.Mesh = card;
	glass.Frame = core::CFrame(core::Vector3{200.0f, 0.0f, -40.0f});
	glass.HalfExtent = {6.0f, 6.0f, 0.01f};
	glass.Tint = {1.0f, 0.05f, 0.05f};
	glass.Transparency = 0.5f;
	glass.CastShadow = false;

	constexpr uint32_t SIDE = 48;
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = 435;
	view.WorldName = core::Name("wormhole.gpu.sky.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 0.6f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 400.0f;
	view.OverrideLighting = true;
	view.Lighting.EnvironmentState.Skybox = scene::SkyboxSource::Compute;
	view.CameraFrame = core::CFrame::LookAt({0.0f, 0.0f, 6.0f}, {0.0f, 0.0f, 0.0f});
	scene::WormholeState pair;
	pair.FrameB = core::CFrame{core::Vector3{200.0f, 0.0f, 0.0f}};
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Size = {1.0f, 1.0f, 1.0f};
	pair.Depth = 0.25f;
	pair.Softness = 0.1f;

	const auto centre = [&](bool mouth, bool withGlass) {
		view.Lighting.Wormholes[0] = pair;
		view.Lighting.WormholeCount = mouth ? 1 : 0;
		view.Instances = withGlass ? std::span<const scene::DrawInstance>(&glass, 1)
								   : std::span<const scene::DrawInstance>{};
		view.Damage.Scene = true;
		OverlayImage overlay;
		for (int frame = 0; frame < 3; ++frame)
			(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		const auto pixels = CaptureHalf(fixture.Render, OUTPUT, SIDE, SIDE);
		glm::vec3 sum{0.0f};
		for (uint32_t y = SIDE / 2 - 2; y < SIDE / 2 + 2; ++y)
			for (uint32_t x = SIDE / 2 - 2; x < SIDE / 2 + 2; ++x)
				sum += glm::vec3(pixels[y * SIDE + x]);
		return sum / 16.0f;
	};
	const glm::vec3 open = centre(false, false);
	const glm::vec3 through = centre(true, false);
	const glm::vec3 tinted = centre(true, true);
	std::cout << "wormhole cube sky: open=" << open.r << "," << open.g << "," << open.b
			  << " through=" << through.r << "," << through.g << "," << through.b << " tinted=" << tinted.r
			  << "," << tinted.g << "," << tinted.b << '\n';
	// The lens magnifies a few degrees either side of the horizon into the
	// centre, so the colour is not the open view's, but it is sky: blue, where
	// an empty cube showed the grey fog clear colour.
	CHECK(through.b - through.r > 0.5f * (open.b - open.r));
	// The transparent card shows through and reddens the sky behind it; an
	// opaque-only cube left it out entirely.
	CHECK(glm::length(tinted - through) > 0.1f * glm::length(through));
	CHECK(tinted.r / std::max(tinted.b, 1e-4f) > 1.15f * through.r / std::max(through.b, 1e-4f));
}

namespace {
	// A unit card mesh facing +Z, for the phase 7 cases.
	core::Name AddCard(FixtureDevice &fixture, const char *name) {
		const core::Name card(name);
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
		return card;
	}

	bool Green(const glm::vec4 &pixel) {
		return pixel.g > 2.0f * pixel.r && pixel.g > 2.0f * pixel.b;
	}
}

TEST_CASE(
	"an object near the far mouth is seen through the lens where the reference march puts it",
	"[render][gpu][wormhole][.]"
) {
	test_support::SetWormholeSynchronousBakeForTests(true);
	struct Reset {
		~Reset() {
			test_support::SetWormholeSynchronousBakeForTests(false);
		}
	} reset;
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.parallax");
	InstallPipeline(fixture.Render, pipeline);
	const core::Name card = AddCard(fixture, "wormhole.gpu.parallax.card");

	// A green card, both faces, 2 studs behind mouth B and off its axis,
	// and grey walls far behind both mouths.
	const core::Vector3 mouthB{200.0f, 0.0f, 0.0f};
	const core::Vector3 cardCentre = mouthB + core::Vector3{0.8f, 0.0f, -2.0f};
	const float cardHalf = 0.6f;
	std::array<scene::DrawInstance, 4> instances{};
	for (size_t index = 0; index < 2; ++index) {
		scene::DrawInstance &wall = instances[index];
		wall.Source = 10 + index;
		wall.Mesh = card;
		wall.Frame.Position = {index == 0 ? 0.0f : 200.0f, 0.0f, -60.0f};
		wall.HalfExtent = {120.0f, 120.0f, 0.01f};
		wall.Tint = {0.5f, 0.5f, 0.5f};
		wall.CastShadow = false;
	}
	for (size_t face = 0; face < 2; ++face) {
		scene::DrawInstance &near = instances[2 + face];
		near.Source = 20 + face;
		near.Mesh = card;
		near.Frame = core::CFrame(
			cardCentre,
			face == 0 ? glm::quat(1, 0, 0, 0) : glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0, 1, 0))
		);
		near.HalfExtent = {cardHalf, cardHalf, 0.01f};
		near.Tint = {0.05f, 1.0f, 0.05f};
		near.CastShadow = false;
	}
	constexpr uint32_t SIDE = 64;
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = 436;
	view.WorldName = core::Name("wormhole.gpu.parallax.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 0.5f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 400.0f;
	view.Instances = std::span(instances);
	view.OverrideLighting = true;
	const core::Vector3 eye{1.5f, 0.1f, 3.0f};
	view.CameraFrame = core::CFrame::LookAt(eye, {0.0f, 0.0f, 0.0f});
	scene::WormholeState pair;
	pair.FrameB = core::CFrame{mouthB};
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Size = {1.0f, 1.0f, 1.0f};
	pair.Depth = 0.25f;
	pair.Softness = 0.1f;
	view.Lighting.Wormholes[0] = pair;
	view.Lighting.WormholeCount = 1;
	const auto render = [&](bool parallax) {
		test_support::SetWormholeParallaxDisabledForTests(!parallax);
		view.Damage.Scene = true;
		OverlayImage overlay;
		for (int frame = 0; frame < 3; ++frame)
			(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		test_support::SetWormholeParallaxDisabledForTests(false);
		return CaptureHalf(fixture.Render, OUTPUT, SIDE, SIDE);
	};
	const auto corrected = render(true);
	const auto uncorrected = render(false);

	// The reference: march each pixel's ray, carry it on from where it leaves
	// on side B, and see whether it meets the card.
	const wormhole::WormholeShape shape = wormhole::Sanitized(
		{.Kind = wormhole::ShapeKind::Sphere, .Size = {1.0, 1.0, 1.0}, .Depth = 0.25, .Softness = 0.1}
	);
	const double lens = wormhole::DefaultLensRadius(shape);
	const glm::mat4 inverse =
		glm::inverse(scene::ResolveCamera(view.CameraFrame, view.Camera, 1.0f).ViewProjection);
	std::vector<uint8_t> reference(SIDE * SIDE, 0);
	size_t expected = 0;
	for (uint32_t y = 0; y < SIDE; ++y) {
		for (uint32_t x = 0; x < SIDE; ++x) {
			const glm::vec2 uv{(float(x) + 0.5f) / SIDE, (float(y) + 0.5f) / SIDE};
			const glm::vec4 far = inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
			const glm::dvec3 origin{eye.X, eye.Y, eye.Z};
			const glm::dvec3 direction = glm::normalize(glm::dvec3(far) / double(far.w) - origin);
			const wormhole::MarchExit exit = wormhole::March(
				shape,
				lens,
				{wormhole::MouthSide::A,
				 {origin.x, origin.y, origin.z},
				 {direction.x, direction.y, direction.z}},
				wormhole::ReferenceSettings(shape)
			);
			if (exit.Lost || exit.Side != wormhole::MouthSide::B) continue;
			// Side B's chart is mouth B's frame reflected by `ChartReflection`.
			const wormhole::Double3 reflection = wormhole::ChartReflection(shape.Kind);
			const glm::dvec3 flip{reflection.X, reflection.Y, reflection.Z};
			const glm::dvec3 start = glm::dvec3(mouthB.X, mouthB.Y, mouthB.Z) +
									 flip * glm::dvec3(exit.Position.X, exit.Position.Y, exit.Position.Z);
			const glm::dvec3 heading =
				flip * glm::dvec3(exit.Direction.X, exit.Direction.Y, exit.Direction.Z);
			if (!(std::abs(heading.z) > 1e-6)) continue;
			const double t = (double(cardCentre.Z) - start.z) / heading.z;
			const glm::dvec3 at = start + heading * t;
			const bool hit = t > 0.0 && std::abs(at.x - cardCentre.X) <= cardHalf &&
							 std::abs(at.y - cardCentre.Y) <= cardHalf;
			reference[y * SIDE + x] = hit ? 1 : 0;
			expected += hit ? 1 : 0;
		}
	}
	// Where the card is drawn: the centre of its pixels.
	const auto centroid = [&](auto &&inside) {
		glm::dvec2 sum{0.0};
		size_t count = 0;
		for (size_t index = 0; index < reference.size(); ++index) {
			if (!inside(index)) continue;
			sum += glm::dvec2(double(index % SIDE), double(index / SIDE));
			++count;
		}
		return count ? sum / double(count) : glm::dvec2(-1000.0);
	};
	const glm::dvec2 expectedAt = centroid([&](size_t index) { return reference[index] != 0; });
	const double correctedError =
		glm::length(centroid([&](size_t index) { return Green(corrected[index]); }) - expectedAt);
	const double uncorrectedError =
		glm::length(centroid([&](size_t index) { return Green(uncorrected[index]); }) - expectedAt);
	std::cout << "wormhole parallax: expected=" << expected << " centre error corrected=" << correctedError
			  << " px, uncorrected=" << uncorrectedError << " px\n";
	REQUIRE(expected > 20);
	// One step corrects most of the shift a cube at the mouth centre makes
	// for something two studs away; the rest is the step's own error.
	CHECK(correctedError < PARALLAX_REMAINING * uncorrectedError);
	CHECK(correctedError < 2.0);
}

TEST_CASE("geometry near a mouth is lit by the far world's light", "[render][gpu][wormhole][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.ambient");
	InstallPipeline(fixture.Render, pipeline);
	const core::Name card = AddCard(fixture, "wormhole.gpu.ambient.card");
	// A grey floor under mouth A; a red room around mouth B.
	std::vector<scene::DrawInstance> instances;
	scene::DrawInstance floor;
	floor.Source = 30;
	floor.Mesh = card;
	floor.Frame = core::CFrame(
		core::Vector3{0.0f, -2.5f, 0.0f}, glm::angleAxis(-std::numbers::pi_v<float> / 2, glm::vec3(1, 0, 0))
	);
	floor.HalfExtent = {30.0f, 30.0f, 0.01f};
	floor.Tint = {0.6f, 0.6f, 0.6f};
	floor.CastShadow = false;
	instances.push_back(floor);
	const std::array<core::Vector3, 6> normals{
		{{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}
	};
	for (const core::Vector3 &normal : normals) {
		scene::DrawInstance wall;
		wall.Source = 40 + instances.size();
		wall.Mesh = card;
		const glm::vec3 inward(-normal.X, -normal.Y, -normal.Z);
		const glm::quat facing = glm::rotation(glm::vec3(0, 0, 1), inward);
		wall.Frame = core::CFrame(core::Vector3{200.0f, 0.0f, 0.0f} + normal * 8.0f, facing);
		wall.HalfExtent = {8.0f, 8.0f, 0.01f};
		wall.Tint = {1.0f, 0.05f, 0.05f};
		wall.EmissiveTint = {1.0f, 0.05f, 0.05f};
		wall.EmissiveStrength = 2.0f;
		wall.CastShadow = false;
		instances.push_back(wall);
	}
	constexpr uint32_t SIDE = 64;
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = 437;
	view.WorldName = core::Name("wormhole.gpu.ambient.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.0f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 400.0f;
	view.Instances = std::span(instances);
	view.OverrideLighting = true;
	view.CameraFrame = core::CFrame::LookAt({0.0f, 3.0f, 8.0f}, {0.0f, -2.5f, 0.0f});
	scene::WormholeState pair;
	pair.FrameB = core::CFrame{core::Vector3{200.0f, 0.0f, 0.0f}};
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Size = {1.0f, 1.0f, 1.0f};
	pair.Depth = 0.25f;
	pair.Softness = 0.1f;
	view.Lighting.Wormholes[0] = pair;

	const auto render = [&](bool mouth) {
		view.Lighting.WormholeCount = mouth ? 1 : 0;
		view.Damage.Scene = true;
		OverlayImage overlay;
		for (int frame = 0; frame < 3; ++frame)
			(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		return CaptureHalf(fixture.Render, OUTPUT, SIDE, SIDE);
	};
	const auto plain = render(false);
	const auto lit = render(true);
	// Floor pixels whose ray misses the lens, by how far their floor point is
	// from the mouth in lens radii.
	const wormhole::WormholeShape shape = wormhole::Sanitized(
		{.Kind = wormhole::ShapeKind::Sphere, .Size = {1.0, 1.0, 1.0}, .Depth = 0.25, .Softness = 0.1}
	);
	const double lens = wormhole::DefaultLensRadius(shape);
	const glm::mat4 inverse =
		glm::inverse(scene::ResolveCamera(view.CameraFrame, view.Camera, 1.0f).ViewProjection);
	const glm::dvec3 origin{0.0, 3.0, 8.0};
	size_t near = 0;
	size_t nearRedder = 0;
	size_t far = 0;
	size_t farSame = 0;
	for (uint32_t y = 0; y < SIDE; ++y) {
		for (uint32_t x = 0; x < SIDE; ++x) {
			const glm::vec2 uv{(float(x) + 0.5f) / SIDE, (float(y) + 0.5f) / SIDE};
			const glm::vec4 clip = inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
			const glm::dvec3 ray = glm::normalize(glm::dvec3(clip) / double(clip.w) - origin);
			const double along = -glm::dot(origin, ray);
			if (glm::length(origin + ray * along) < lens * 1.05 && along > 0.0) continue;
			if (!(ray.y < -1e-3)) continue;
			const glm::dvec3 point = origin + ray * ((-2.5 - origin.y) / ray.y);
			const double distance = glm::length(point) / lens;
			const glm::vec3 before(plain[y * SIDE + x]);
			const glm::vec3 after(lit[y * SIDE + x]);
			if (distance < 2.0) {
				++near;
				nearRedder += after.r > before.r * 1.05f && after.r / std::max(after.g, 1e-4f) >
																before.r / std::max(before.g, 1e-4f)
								  ? 1
								  : 0;
			} else if (distance > WORMHOLE_AMBIENT_REACH_TEST) {
				++far;
				farSame += glm::length(after - before) <= 1e-3f + 0.01f * glm::length(before) ? 1 : 0;
			}
		}
	}
	std::cout << "wormhole ambient: near=" << near << " redder=" << nearRedder << " far=" << far
			  << " unchanged=" << farSame << '\n';
	REQUIRE(near > 10);
	REQUIRE(far > 10);
	// Red light from the far room reddens the floor near the mouth, and only there.
	CHECK(nearRedder * 10 >= near * 9);
	CHECK(farSame == far);
}

TEST_CASE(
	"the light a mouth lets onto the ground beside it is seen through another mouth",
	"[render][gpu][wormhole][.]"
) {
	// A green floor under mouth A at the origin, and mouth C beside it. The
	// eye stands in a lit room around mouth B and looks through it at A's
	// floor. That floor takes A's light from B's room, and C's from the room
	// around D, though C is nowhere on screen. Two renders differ only in one
	// room's colour, red or blue; the floor seen through B must follow it.
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.glow");
	InstallPipeline(fixture.Render, pipeline);
	const core::Name card = AddCard(fixture, "wormhole.gpu.glow.card");
	const core::Vector3 roomB{200.0f, 0.0f, 0.0f};
	const core::Vector3 roomD{400.0f, 0.0f, 0.0f};
	std::vector<scene::DrawInstance> instances;
	scene::DrawInstance floor;
	floor.Source = 30;
	floor.Mesh = card;
	floor.Frame = core::CFrame(
		core::Vector3{0.0f, -2.5f, 0.0f}, glm::angleAxis(-std::numbers::pi_v<float> / 2, glm::vec3(1, 0, 0))
	);
	floor.HalfExtent = {30.0f, 30.0f, 0.01f};
	floor.Tint = {0.1f, 0.6f, 0.1f};
	floor.CastShadow = false;
	instances.push_back(floor);
	// Six emissive walls facing in around `centre`; returns the first row.
	const auto addRoom = [&](core::Vector3 centre) {
		const size_t first = instances.size();
		const std::array<core::Vector3, 6> normals{
			{{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}
		};
		for (const core::Vector3 &normal : normals) {
			scene::DrawInstance wall;
			wall.Source = 40 + instances.size();
			wall.Mesh = card;
			const glm::quat facing =
				glm::rotation(glm::vec3(0, 0, 1), glm::vec3(-normal.X, -normal.Y, -normal.Z));
			wall.Frame = core::CFrame(centre + normal * 8.0f, facing);
			wall.HalfExtent = {8.0f, 8.0f, 0.01f};
			wall.EmissiveStrength = 2.0f;
			wall.CastShadow = false;
			instances.push_back(wall);
		}
		return first;
	};
	const size_t wallsB = addRoom(roomB);
	const size_t wallsD = addRoom(roomD);
	const auto paint = [&](size_t first, core::Color3 colour) {
		for (size_t row = first; row < first + 6; ++row) {
			instances[row].Tint = colour;
			instances[row].EmissiveTint = colour;
		}
	};

	constexpr uint32_t SIDE = 96;
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = 438;
	view.WorldName = core::Name("wormhole.gpu.glow.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.0f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 400.0f;
	view.Instances = std::span(instances);
	view.OverrideLighting = true;
	view.CameraFrame = core::CFrame::LookAt(roomB + core::Vector3{0.0f, 1.0f, 5.0f}, roomB);
	scene::WormholeState pair;
	pair.FrameB = core::CFrame{roomB};
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Size = {1.0f, 1.0f, 1.0f};
	pair.Depth = 0.25f;
	pair.Softness = 0.1f;
	scene::WormholeState second = pair;
	second.FrameA = core::CFrame{core::Vector3{0.0f, -1.0f, -5.0f}};
	second.FrameB = core::CFrame{roomD};
	second.EntityA = 3;
	second.EntityB = 4;
	view.Lighting.Wormholes[0] = pair;
	view.Lighting.Wormholes[1] = second;

	const core::Color3 red{1.0f, 0.05f, 0.05f};
	const core::Color3 blue{0.05f, 0.05f, 1.0f};
	const core::Color3 white{1.0f, 1.0f, 1.0f};
	const auto render = [&](core::Color3 colourB, core::Color3 colourD, size_t pairs) {
		paint(wallsB, colourB);
		paint(wallsD, colourD);
		view.Lighting.WormholeCount = pairs;
		view.Damage.Scene = true;
		OverlayImage overlay;
		for (int frame = 0; frame < 6; ++frame)
			(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		return CaptureHalf(fixture.Render, OUTPUT, SIDE, SIDE);
	};
	// Floor pixels, green in both renders, whose red over blue ratio is at
	// least a fifth higher in the first: where the room's light falls.
	const auto tinted = [](const std::vector<glm::vec4> &redder, const std::vector<glm::vec4> &bluer) {
		std::pair<size_t, size_t> counts{0, 0};
		for (size_t index = 0; index < redder.size(); ++index) {
			const glm::vec4 &red = redder[index];
			const glm::vec4 &blue = bluer[index];
			if (!Green(red) || !Green(blue)) continue;
			++counts.first;
			if (red.r * blue.b > 1.2f * blue.r * red.b) ++counts.second;
		}
		return counts;
	};

	const auto [ownFloor, own] = tinted(render(red, white, 1), render(blue, white, 1));
	const auto [otherFloor, other] = tinted(render(white, red, 2), render(white, blue, 2));
	std::cout << "wormhole light through a mouth: own floor=" << ownFloor << " tinted=" << own
			  << ", other floor=" << otherFloor << " tinted=" << other << '\n';
	REQUIRE(ownFloor > 100);
	REQUIRE(otherFloor > 100);
	// Without the light the floor seen through B is the same in both renders.
	CHECK(own * 4 > ownFloor);
	CHECK(other >= 20);
}

TEST_CASE("a far world's floor beside its mouth takes the near world's light", "[render][gpu][wormhole][.]") {
	// Two worlds: the far one holds a grey floor under mouth B and nothing
	// else. The near view stands in a lit room around mouth A and looks down
	// through it at that floor, whose six cube faces come from the far
	// world's renderer. The floor seen through A takes the near room's light
	// coming back out of B, as it does for a local pair: two renders differ
	// only in the room's colour, red or blue, and the floor must follow it.
	scene::RegisterSceneClasses();
	world::Universe universe;
	const world::WorldId near = universe.Create({.Name = core::Name("wormhole.far-glow.near")});
	const world::WorldId far = universe.Create({.Name = core::Name("wormhole.far-glow.far")});
	world::PresentationLimits limits;
	limits.MessagesPerEndpoint = 16;
	REQUIRE(universe.ConfigurePresentation(711, limits));
	const auto replies = universe.OpenPresentation(near, core::Name(PORTAL_REPLY_CHANNEL)).Address;
	const auto requests = universe.OpenPresentation(far, core::Name(PORTAL_REQUEST_CHANNEL)).Address;

	const core::CFrame mouthB{core::Vector3{3.0f, 1.0f, -2.0f}};
	universe.Enter(far, [&](ecs::Store &store) {
		const auto workspace = scene::InstallServices(store);
		scene::PartDesc floor;
		floor.Frame.Position = mouthB.Position + core::Vector3{0.0f, -1.6f, 0.0f};
		floor.Size = {60.0f, 0.2f, 60.0f};
		const auto part = scene::MakePart(store, floor);
		REQUIRE(store.SetParent(part, workspace));
		store.GetMutable<scene::Visual>(part)->Tint = {0.6f, 0.6f, 0.6f};
		scene::CapturePreviousTransforms(store);
		store.SetResource(scene::Sun{{0.3f, 0.8f, 0.5f}, {0.4f, 0.4f, 0.4f}});
		RegisterPresentationComponents();
		store.SetResource(DrawList{});
		scene::SyncRendered(store);
		CollectInstances(store);
	});

	FixtureDevice nearDevice;
	FixtureDevice farDevice;
	nearDevice.Initialise();
	farDevice.Initialise();
	const core::Name pipeline("wormhole.gpu.far-glow");
	InstallPipeline(nearDevice.Render, pipeline);
	const core::Name card = AddCard(nearDevice, "wormhole.gpu.far-glow.card");
	PortalImageSource source(universe, nearDevice.Render, near, replies);
	PortalImageProducer producer(universe, farDevice.Render, far, requests);

	// Six emissive walls facing in around mouth A.
	const core::Vector3 roomA{100.0f, 0.0f, 0.0f};
	std::vector<scene::DrawInstance> room;
	const std::array<core::Vector3, 6> normals{
		{{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}
	};
	for (const core::Vector3 &normal : normals) {
		scene::DrawInstance wall;
		wall.Source = 40 + room.size();
		wall.Mesh = card;
		const glm::quat facing =
			glm::rotation(glm::vec3(0, 0, 1), glm::vec3(-normal.X, -normal.Y, -normal.Z));
		wall.Frame = core::CFrame(roomA + normal * 8.0f, facing);
		wall.HalfExtent = {8.0f, 8.0f, 0.01f};
		wall.EmissiveStrength = 2.0f;
		wall.CastShadow = false;
		room.push_back(wall);
	}

	constexpr uint32_t SIDE = 64;
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = near.Index;
	view.WorldName = universe.NameOf(near);
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 0.5f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 200.0f;
	view.OverrideLighting = true;
	view.Instances = std::span(room);
	const core::Vector3 eye = roomA + core::Vector3{0.0f, 4.0f, 2.5f};
	view.CameraFrame = core::CFrame::LookAt(eye, roomA);
	scene::WormholeState pair;
	pair.FrameA = core::CFrame{roomA};
	pair.FrameB = mouthB;
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Size = {1.0f, 1.0f, 1.0f};
	pair.Depth = 0.25f;
	pair.Softness = 0.1f;
	pair.RemoteSide = 1;
	pair.RemoteWorld = universe.NameOf(far);
	view.Lighting.Wormholes[0] = pair;
	view.Lighting.WormholeCount = 1;

	// The far faces, asked for the way the client asks.
	const auto started = std::chrono::steady_clock::now();
	const auto now = [&] { return PortalImageInbox::Time{} + (std::chrono::steady_clock::now() - started); };
	constexpr uint32_t FACE = 64;
	std::vector<WormholeImportedFace> faces;
	for (uint8_t face = 0; face < CUBE_FACE_COUNT; ++face) {
		View camera;
		camera.CameraFrame = WormholeCubeFaceFrame(mouthB, face);
		camera.Camera.FieldOfViewRadians = std::numbers::pi_v<float> * 0.5f;
		camera.Camera.NearPlane = 0.05f;
		camera.Camera.FarPlane = 200.0f;
		const core::Name key("wormhole-2-" + std::to_string(face));
		PortalImageDemand demand;
		REQUIRE(
			BuildPortalEyeDemand(
				key,
				camera,
				{.Width = FACE,
				 .Height = FACE,
				 .MaximumExtent = FACE,
				 .RecursionDepth = 0,
				 .PixelBudget = FACE * FACE},
				demand
			) == PortalDemandStatus::Ready
		);
		demand.Binding.World = near.Index;
		demand.Binding.WorldName = view.WorldName;
		demand.Binding.ViewSlot = 0;
		demand.Binding.Portal = key;
		REQUIRE(
			source.Issue(requests, demand.Request, demand.Binding, now()).Status == PortalInboxStatus::Issued
		);
		faces.push_back({pair.EntityB, face, 0, key});
	}
	size_t landed = 0;
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (landed < CUBE_FACE_COUNT && std::chrono::steady_clock::now() < deadline) {
		producer.Pump(0, 1, now());
		for (const PortalRuntimeCompletion &done : source.Poll(now())) {
			INFO(done.Diagnostic);
			REQUIRE(done.Status == PortalImageStatus::Ok);
			++landed;
		}
		if (landed < CUBE_FACE_COUNT) SDL_Delay(1);
	}
	REQUIRE(landed == CUBE_FACE_COUNT);
	for (WormholeImportedFace &face : faces) {
		face.Image = source.CurrentImage(face.Key.Text());
		REQUIRE(face.Image != 0);
	}
	view.WormholeFaces = std::span<const WormholeImportedFace>(faces);

	const auto render = [&](core::Color3 colour) {
		for (scene::DrawInstance &wall : room) {
			wall.Tint = colour;
			wall.EmissiveTint = colour;
		}
		view.Damage.Scene = true;
		OverlayImage overlay;
		for (int frame = 0; frame < 4; ++frame)
			(void)nearDevice.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		return CaptureHalf(nearDevice.Render, OUTPUT, SIDE, SIDE);
	};
	const auto red = render({1.0f, 0.05f, 0.05f});
	const auto blue = render({0.05f, 0.05f, 1.0f});
	// Pixels whose ray passes well inside mouth A's lens and heads down: the
	// far floor near B, as the stand-in's cube shows it.
	const wormhole::WormholeShape shape = wormhole::Sanitized(
		{.Kind = wormhole::ShapeKind::Sphere, .Size = {1.0, 1.0, 1.0}, .Depth = 0.25, .Softness = 0.1}
	);
	const double lens = wormhole::DefaultLensRadius(shape);
	const glm::mat4 inverse =
		glm::inverse(scene::ResolveCamera(view.CameraFrame, view.Camera, 1.0f).ViewProjection);
	const glm::dvec3 origin{eye.X, eye.Y, eye.Z};
	const glm::dvec3 centre{roomA.X, roomA.Y, roomA.Z};
	size_t floor = 0;
	size_t tinted = 0;
	glm::vec3 redSum{0.0f};
	glm::vec3 blueSum{0.0f};
	for (uint32_t y = 0; y < SIDE; ++y) {
		for (uint32_t x = 0; x < SIDE; ++x) {
			const glm::vec2 uv{(float(x) + 0.5f) / SIDE, (float(y) + 0.5f) / SIDE};
			const glm::vec4 clip = inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
			const glm::dvec3 ray = glm::normalize(glm::dvec3(clip) / double(clip.w) - origin);
			const double along = glm::dot(centre - origin, ray);
			if (glm::length(origin + ray * along - centre) > 0.5 * lens || ray.y > -0.5) continue;
			const glm::vec4 &r = red[y * SIDE + x];
			const glm::vec4 &b = blue[y * SIDE + x];
			// The rays that leave B below the floor's top see nothing.
			if (b.g < 0.02f) continue;
			++floor;
			redSum += glm::vec3(r);
			blueSum += glm::vec3(b);
			if (r.r * b.b > 1.05f * b.r * r.b) ++tinted;
		}
	}
	redSum /= float(std::max<size_t>(floor, 1));
	blueSum /= float(std::max<size_t>(floor, 1));
	std::cout << "wormhole far floor light: floor=" << floor << " tinted=" << tinted
			  << " red room=" << redSum.r << "," << redSum.g << "," << redSum.b << " blue room=" << blueSum.r
			  << "," << blueSum.g << "," << blueSum.b << '\n';
	REQUIRE(floor > 50);
	// Without the light the far floor is the same grey in both renders (none
	// tinted); with it, all but the floor at the edge of the light's reach.
	CHECK(tinted * 10 >= floor * 6);
}

TEST_CASE("the view through a mouth along its axis is upright", "[render][gpu][wormhole][.]") {
	// Mouths A and B face +Z the same way. Beyond B, a green card above the
	// axis and a blue one below it; the eye looks through A along the axis,
	// so the green card must be drawn above the blue one.
	// A torus is crossed through its tube, so its axis sees no far side.
	const ShapeCase shapeCase = GENERATE(filter(
		[](const ShapeCase &shape) { return shape.Shape != scene::WormholeShape::Torus; }, from_range(CASES)
	));
	CAPTURE(shapeCase.Name);
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.upright");
	InstallPipeline(fixture.Render, pipeline);
	const core::Name card = AddCard(fixture, "wormhole.gpu.upright.card");
	const core::Vector3 mouthB{200.0f, 0.0f, 0.0f};
	std::vector<scene::DrawInstance> instances;
	for (const auto &[height, colour] :
		 {std::pair{3.0f, core::Color3{0.05f, 1.0f, 0.05f}},
		  std::pair{-3.0f, core::Color3{0.05f, 0.05f, 1.0f}}}) {
		scene::DrawInstance row;
		row.Source = 60 + instances.size();
		row.Mesh = card;
		row.Frame = core::CFrame(
			mouthB + core::Vector3{0.0f, height, 12.0f},
			glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0, 1, 0))
		);
		row.HalfExtent = {2.5f, 2.5f, 0.01f};
		row.Tint = colour;
		row.EmissiveTint = colour;
		row.EmissiveStrength = 2.0f;
		row.CastShadow = false;
		instances.push_back(row);
	}
	constexpr uint32_t SIDE = 96;
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = 439;
	view.WorldName = core::Name("wormhole.gpu.upright.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.0f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 400.0f;
	view.Instances = std::span(instances);
	view.OverrideLighting = true;
	view.CameraFrame = core::CFrame::LookAt({0.0f, 0.0f, -4.0f}, {0.0f, 0.0f, 0.0f});
	scene::WormholeState pair;
	pair.FrameB = core::CFrame{mouthB};
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Shape = shapeCase.Shape;
	pair.Size = shapeCase.Size;
	pair.Depth = shapeCase.Depth;
	pair.Squash = shapeCase.Squash;
	pair.Softness = shapeCase.Softness;
	view.Lighting.Wormholes[0] = pair;
	view.Lighting.WormholeCount = 1;
	OverlayImage overlay;
	for (int frame = 0; frame < 4; ++frame)
		(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const auto image = CaptureHalf(fixture.Render, OUTPUT, SIDE, SIDE);

	// Mean row of each card's pixels, 0 at the top.
	const auto meanRow = [&](auto &&inside) {
		double sum = 0.0;
		size_t count = 0;
		for (size_t index = 0; index < image.size(); ++index) {
			if (!inside(image[index])) continue;
			sum += double(index / SIDE);
			++count;
		}
		return std::pair{count, count != 0 ? sum / double(count) : 0.0};
	};
	const auto [greenCount, greenRow] = meanRow(Green);
	const auto [blueCount, blueRow] =
		meanRow([](const glm::vec4 &pixel) { return pixel.b > 2.0f * pixel.r && pixel.b > 2.0f * pixel.g; });
	std::cout << "wormhole upright " << shapeCase.Name << ": green=" << greenCount << " at row " << greenRow
			  << ", blue=" << blueCount << " at row " << blueRow << '\n';
	REQUIRE(greenCount > 10);
	REQUIRE(blueCount > 10);
	CHECK(greenRow < blueRow);
}

TEST_CASE(
	"a nearer mouth's ambient light leaves a farther mouth's lens alone", "[render][gpu][wormhole][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.overlap");
	InstallPipeline(fixture.Render, pipeline);
	const core::Name card = AddCard(fixture, "wormhole.gpu.overlap.card");
	// A grey wall behind the far mouth, close enough for the near mouth's
	// ambient sphere to reach it; a red room behind each far side.
	std::vector<scene::DrawInstance> instances;
	scene::DrawInstance wall;
	wall.Source = 30;
	wall.Mesh = card;
	wall.Frame = core::CFrame(core::Vector3{0.0f, 0.0f, -3.5f});
	wall.HalfExtent = {30.0f, 30.0f, 0.01f};
	wall.Tint = {0.6f, 0.6f, 0.6f};
	wall.CastShadow = false;
	instances.push_back(wall);
	const std::array<core::Vector3, 6> normals{
		{{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}
	};
	for (const float room : {200.0f, -200.0f}) {
		for (const core::Vector3 &normal : normals) {
			scene::DrawInstance side;
			side.Source = 40 + instances.size();
			side.Mesh = card;
			const glm::vec3 inward(-normal.X, -normal.Y, -normal.Z);
			side.Frame = core::CFrame(
				core::Vector3{room, 0.0f, 0.0f} + normal * 8.0f, glm::rotation(glm::vec3(0, 0, 1), inward)
			);
			side.HalfExtent = {8.0f, 8.0f, 0.01f};
			side.Tint = {1.0f, 0.05f, 0.05f};
			side.EmissiveTint = {1.0f, 0.05f, 0.05f};
			side.EmissiveStrength = 2.0f;
			side.CastShadow = false;
			instances.push_back(side);
		}
	}
	constexpr uint32_t SIDE = 64;
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = 438;
	view.WorldName = core::Name("wormhole.gpu.overlap.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.0f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 400.0f;
	view.Instances = std::span(instances);
	view.OverrideLighting = true;
	const glm::dvec3 origin{0.0, 0.0, 10.0};
	view.CameraFrame = core::CFrame::LookAt({0.0f, 0.0f, 10.0f}, {0.0f, 0.0f, 0.0f});
	const glm::dvec3 farCentre{0.0, 0.0, -1.5};
	const glm::dvec3 nearCentre{2.5, 0.0, 0.5};
	const auto pairAt = [](const glm::dvec3 &centre, float room, uint64_t entity) {
		scene::WormholeState pair;
		pair.FrameA = core::CFrame{core::Vector3{float(centre.x), float(centre.y), float(centre.z)}};
		pair.FrameB = core::CFrame{core::Vector3{room, 0.0f, 0.0f}};
		pair.EntityA = entity;
		pair.EntityB = entity + 1;
		pair.Size = {1.0f, 1.0f, 1.0f};
		pair.Depth = 0.25f;
		pair.Softness = 0.1f;
		return pair;
	};
	view.Lighting.Wormholes[0] = pairAt(farCentre, 200.0f, 1);
	view.Lighting.Wormholes[1] = pairAt(nearCentre, -200.0f, 3);

	const auto render = [&](size_t count) {
		view.Lighting.WormholeCount = count;
		view.Damage.Scene = true;
		OverlayImage overlay;
		for (int frame = 0; frame < 3; ++frame)
			(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		return CaptureHalf(fixture.Render, OUTPUT, SIDE, SIDE);
	};
	const auto alone = render(1);
	const auto both = render(2);
	const wormhole::WormholeShape shape = wormhole::Sanitized(
		{.Kind = wormhole::ShapeKind::Sphere, .Size = {1.0, 1.0, 1.0}, .Depth = 0.25, .Softness = 0.1}
	);
	const double lens = wormhole::DefaultLensRadius(shape);
	const glm::mat4 inverse =
		glm::inverse(scene::ResolveCamera(view.CameraFrame, view.Camera, 1.0f).ViewProjection);
	const auto hits = [&](const glm::dvec3 &ray, const glm::dvec3 &centre, double radius) {
		const double along = glm::dot(centre - origin, ray);
		return along > 0.0 && glm::length(origin + ray * along - centre) < radius;
	};
	// The ambient reach in lens radii (WORMHOLE_AMBIENT_REACH).
	constexpr double AMBIENT_REACH = 4.0;
	// Far-lens pixels outside the near lens whose wall point is in the near
	// mouth's ambient sphere: before the fix its ambient draw wrote the grey
	// wall over them.
	size_t checked = 0;
	size_t same = 0;
	for (uint32_t y = 0; y < SIDE; ++y) {
		for (uint32_t x = 0; x < SIDE; ++x) {
			const glm::vec2 uv{(float(x) + 0.5f) / SIDE, (float(y) + 0.5f) / SIDE};
			const glm::vec4 clip = inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
			const glm::dvec3 ray = glm::normalize(glm::dvec3(clip) / double(clip.w) - origin);
			if (!hits(ray, farCentre, lens * 0.9) || hits(ray, nearCentre, lens * 1.3)) continue;
			const glm::dvec3 point = origin + ray * ((-3.5 - origin.z) / ray.z);
			if (glm::length(point - nearCentre) > AMBIENT_REACH * lens * 0.95) continue;
			++checked;
			const glm::vec3 before(alone[y * SIDE + x]);
			const glm::vec3 after(both[y * SIDE + x]);
			same += glm::length(after - before) <= 1e-3f + 0.02f * glm::length(before) ? 1 : 0;
		}
	}
	std::cout << "wormhole overlap: checked=" << checked << " same=" << same << '\n';
	REQUIRE(checked > 10);
	CHECK(same == checked);
}

namespace {
	// A box mesh from -1 to 1 on each axis, faces outward.
	core::Name AddBox(FixtureDevice &fixture, const char *name) {
		const core::Name box(name);
		assets::MeshData mesh;
		for (int axis = 0; axis < 3; ++axis) {
			for (const float sign : {-1.0f, 1.0f}) {
				glm::vec3 normal(0.0f);
				normal[axis] = sign;
				const glm::vec3 u =
					glm::vec3(normal[1] != 0.0f ? 1.0f : 0.0f, normal[1] != 0.0f ? 0.0f : 1.0f, 0.0f);
				const glm::vec3 v = glm::cross(normal, u);
				const uint32_t base = uint32_t(mesh.Vertices.size());
				for (const glm::vec2 corner :
					 {glm::vec2(-1, -1), glm::vec2(1, -1), glm::vec2(1, 1), glm::vec2(-1, 1)}) {
					const glm::vec3 at = normal + u * corner.x + v * corner.y;
					mesh.Vertices.push_back(
						{{at.x, at.y, at.z},
						 {normal.x, normal.y, normal.z},
						 {corner.x * 0.5f + 0.5f, corner.y * 0.5f + 0.5f}}
					);
				}
				// Counter-clockwise seen from outside: u x v = normal.
				mesh.Indices.insert(mesh.Indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
			}
		}
		mesh.ComputeBounds();
		REQUIRE(fixture.Render.AddMesh(box, mesh));
		return box;
	}

	// What a pixel of the no-seam scenes shows.
	enum class SeamClass : uint8_t { Other, Light, Dark, Wall };

	// `darkest` is the dark band's luminance: half of it is not floor.
	SeamClass ClassOf(const glm::vec4 &pixel, float threshold, float darkest) {
		if (pixel.r > 2.0f * pixel.g && pixel.r > 2.0f * pixel.b) return SeamClass::Wall;
		const float spread = std::max({pixel.r, pixel.g, pixel.b}) - std::min({pixel.r, pixel.g, pixel.b});
		const float luminance = (pixel.r + pixel.g + pixel.b) / 3.0f;
		if (spread > 0.25f * luminance + 1e-3f || luminance < 0.5f * darkest) return SeamClass::Other;
		return luminance > threshold ? SeamClass::Light : SeamClass::Dark;
	}
}

// The no-seam gate (docs/system-plans/wormholes.md, Acceptance): a square
// doorway with a 1 mm throat against one continuous room. A striped floor
// runs up to mouth A on side A and on from mouth B on side B; the reference
// is the same floor unbroken. Seen through the opening, every row of the
// floor must be where the reference has it: a gap row (a floor band missing
// at the doorway) or a duplicate row (one drawn on both sides) shifts every
// band transition past it.
TEST_CASE(
	"a square doorway with a 1 mm throat shows the far floor with no gap or duplicate row",
	"[render][gpu][wormhole][.]"
) {
	const int rate = GENERATE(30, 60, 144, 240);
	const auto [WIDTH, HEIGHT] =
		GENERATE(std::pair<uint32_t, uint32_t>{512, 512}, std::pair<uint32_t, uint32_t>{1920, 1080});
	CAPTURE(rate, WIDTH, HEIGHT);
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.noseam");
	InstallPipeline(fixture.Render, pipeline);
	const core::Name card = AddCard(fixture, "wormhole.gpu.noseam.card");
	const core::Name block = AddBox(fixture, "wormhole.gpu.noseam.box");
	constexpr float STRIPE = 0.25f;
	constexpr int STRIPES = 48;
	const core::Vector3 far{200.0f, 0.0f, 0.0f};
	// Floor stripes from z = `from` toward -Z (sign -1) or +Z (sign +1), with
	// the colour of the stripe's global index so both halves keep one phase.
	const auto floor = [&](std::vector<scene::DrawInstance> &out, core::Vector3 offset, int first, int last) {
		for (int index = first; index < last; ++index) {
			scene::DrawInstance stripe;
			stripe.Source = 100 + out.size();
			stripe.Mesh = block;
			stripe.Frame = core::CFrame(offset + core::Vector3{0.0f, -0.05f, (float(index) + 0.5f) * STRIPE});
			stripe.HalfExtent = {4.0f, 0.05f, STRIPE / 2};
			const float shade = (index & 1) ? 0.85f : 0.2f;
			stripe.Tint = {shade, shade, shade};
			stripe.EmissiveTint = {shade, shade, shade};
			stripe.EmissiveStrength = 1.0f;
			stripe.CastShadow = false;
			out.push_back(stripe);
		}
	};
	const auto wall = [&](std::vector<scene::DrawInstance> &out, core::Vector3 offset) {
		scene::DrawInstance back;
		back.Source = 90;
		back.Mesh = card;
		back.Frame = core::CFrame(offset + core::Vector3{0.0f, 4.0f, -STRIPE * STRIPES / 2});
		back.HalfExtent = {8.0f, 8.0f, 0.01f};
		back.Tint = {0.9f, 0.1f, 0.1f};
		back.CastShadow = false;
		out.push_back(back);
	};
	std::vector<scene::DrawInstance> reference;
	floor(reference, {}, -STRIPES / 2, STRIPES / 2);
	wall(reference, {});
	std::vector<scene::DrawInstance> doorway;
	floor(doorway, {}, -4, STRIPES / 2);
	floor(doorway, far, -STRIPES / 2, 4);
	wall(doorway, far);

	SceneTarget target{WIDTH, HEIGHT};
	View view;
	view.World = 439;
	view.WorldName = core::Name("wormhole.gpu.noseam.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 0.9f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 400.0f;
	view.OverrideLighting = true;
	const glm::dvec3 eye{0.3, 2.2, 5.0};
	view.CameraFrame = core::CFrame::LookAt({0.3f, 2.2f, 5.0f}, {0.0f, 0.6f, -2.0f});
	// A square doorway two studs wide and three high, standing on the floor.
	constexpr float HALF_WIDTH = 1.0f;
	constexpr float HALF_HEIGHT = 1.5f;
	scene::WormholeState pair;
	pair.FrameA = core::CFrame{core::Vector3{0.0f, HALF_HEIGHT, 0.0f}};
	pair.FrameB = core::CFrame{far + core::Vector3{0.0f, HALF_HEIGHT, 0.0f}};
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Shape = scene::WormholeShape::Box;
	pair.Size = {HALF_WIDTH, HALF_HEIGHT, 0.05f};
	pair.Depth = 0.001f;
	pair.Softness = 0.0f;
	view.Lighting.Wormholes[0] = pair;

	// The eye walks the last half second to the gate view at 1.5 studs a
	// second, one render a frame at `rate`, so the image measured is the one
	// a walking player sees on arrival, with cubes refreshed per frame.
	const core::CFrame gate = view.CameraFrame;
	const core::Vector3 back = gate.LookVector() * -0.75f;
	const auto render = [&](std::vector<scene::DrawInstance> &instances, size_t mouths) {
		view.Instances = std::span(instances);
		view.Lighting.WormholeCount = mouths;
		OverlayImage overlay;
		const int frames = rate / 2;
		for (int frame = 0; frame <= frames; ++frame) {
			const float left = 1.0f - float(frame) / float(frames);
			view.CameraFrame = core::CFrame(gate.Position + back * left, gate.Rotation());
			view.Damage.Scene = true;
			(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		}
		return CaptureHalf(fixture.Render, OUTPUT, WIDTH, HEIGHT);
	};
	const auto flat = render(reference, 0);
	const auto through = render(doorway, 1);

	// The floor bands' brightness split, from the reference.
	float darkest = 1e9f;
	float brightest = 0.0f;
	for (const glm::vec4 &pixel : flat) {
		if (pixel.r > 2.0f * pixel.g) continue;
		const float luminance = (pixel.r + pixel.g + pixel.b) / 3.0f;
		darkest = std::min(darkest, luminance);
		brightest = std::max(brightest, luminance);
	}
	const float threshold = 0.5f * (darkest + brightest);
	// The seam: floor pixels seen through the opening whose floor point is
	// within one band of the doorway plane. In front of it the main pass
	// draws side A's floor, behind it the lens draws side B's. A gap row
	// shows neither (sky, Other); a duplicate row shows the band on the wrong
	// side of the plane. Points within a twentieth of a band of a band edge
	// are left out: which side a pixel centre falls is rasterisation, not seam.
	const glm::mat4 inverse = glm::inverse(
		scene::ResolveCamera(view.CameraFrame, view.Camera, float(WIDTH) / float(HEIGHT)).ViewProjection
	);
	size_t seam = 0;
	size_t gaps = 0;
	size_t duplicates = 0;
	size_t opening = 0;
	size_t openingSame = 0;
	for (uint32_t y = 0; y < HEIGHT; ++y) {
		for (uint32_t x = 0; x < WIDTH; ++x) {
			const glm::vec2 uv{(float(x) + 0.5f) / WIDTH, (float(y) + 0.5f) / HEIGHT};
			const glm::vec4 clip = inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
			const glm::dvec3 ray = glm::normalize(glm::dvec3(clip) / double(clip.w) - eye);
			if (!(ray.y < -1e-6) || !(ray.z < -1e-6)) continue;
			const glm::dvec3 floorAt = eye + ray * (-eye.y / ray.y);
			const glm::dvec3 planeAt = eye + ray * (-eye.z / ray.z);
			// Through the opening, clear of its frame.
			if (!(std::abs(planeAt.x) < 0.8 * HALF_WIDTH && planeAt.y > -1e-3 &&
				  planeAt.y < 1.8 * HALF_HEIGHT))
				continue;
			const SeamClass expected = ClassOf(flat[y * WIDTH + x], threshold, darkest);
			const SeamClass seen = ClassOf(through[y * WIDTH + x], threshold, darkest);
			++opening;
			openingSame += expected == seen ? 1 : 0;
			if (std::abs(floorAt.z) > STRIPE || std::abs(floorAt.x) > 0.8 * HALF_WIDTH) continue;
			const double band = floorAt.z / STRIPE - std::floor(floorAt.z / STRIPE);
			if (band < 0.05 || band > 0.95) continue;
			++seam;
			gaps += seen == SeamClass::Other ? 1 : 0;
			duplicates += seen != SeamClass::Other && seen != expected ? 1 : 0;
		}
	}
	std::cout << "wormhole no seam at " << rate << " FPS " << WIDTH << "x" << HEIGHT
			  << ": seam pixels=" << seam << " gap=" << gaps << " duplicate=" << duplicates
			  << " opening pixels=" << opening << " matching the reference=" << openingSame << '\n';
	REQUIRE(seam > 20);
	CHECK(gaps == 0);
	CHECK(duplicates == 0);
	// Away from the seam the far side is a cube image, so only most of it matches.
	CHECK(openingSame * 10 >= opening * 7);
}

// Parallax at a grazing wall: a doorway as wide as the room behind it, seen
// from well back, so the far room's side wall runs out from the doorway's
// edge. Its cube sees that wall edge-on from the mouth centre, and only the
// parallax search puts the stripes where the eye would see them. A search
// that stops short bends the stripes into arcs (Portals-1-world's garden).
TEST_CASE(
	"a side wall running out from a wide doorway's edge keeps straight stripes", "[render][gpu][wormhole][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.grazing");
	InstallPipeline(fixture.Render, pipeline);
	const core::Name block = AddBox(fixture, "wormhole.gpu.grazing.box");
	constexpr float HALF_WIDTH = 4.0f;
	constexpr float HALF_HEIGHT = 3.0f;
	constexpr float STRIPE = 0.5f;
	constexpr int STRIPES = 24;
	const core::Vector3 far{200.0f, 0.0f, 0.0f};
	// Vertical stripes on the plane x = HALF_WIDTH, from the doorway to -Z.
	const auto sideWall = [&](std::vector<scene::DrawInstance> &out, core::Vector3 offset) {
		for (int index = 0; index < STRIPES; ++index) {
			scene::DrawInstance stripe;
			stripe.Source = 100 + out.size();
			stripe.Mesh = block;
			stripe.Frame = core::CFrame(
				offset + core::Vector3{HALF_WIDTH + 0.05f, HALF_HEIGHT, -(float(index) + 0.5f) * STRIPE}
			);
			stripe.HalfExtent = {0.05f, HALF_HEIGHT, STRIPE / 2};
			const float shade = (index & 1) ? 0.85f : 0.2f;
			stripe.Tint = {shade, shade, shade};
			stripe.EmissiveTint = {shade, shade, shade};
			stripe.EmissiveStrength = 1.0f;
			stripe.CastShadow = false;
			out.push_back(stripe);
		}
		// The room's end, so the cube sees something near along every ray.
		scene::DrawInstance back;
		back.Source = 90;
		back.Mesh = block;
		back.Frame = core::CFrame(offset + core::Vector3{0.0f, HALF_HEIGHT, -STRIPE * STRIPES - 0.05f});
		back.HalfExtent = {HALF_WIDTH, HALF_HEIGHT, 0.05f};
		back.Tint = {0.9f, 0.1f, 0.1f};
		back.EmissiveTint = {0.9f, 0.1f, 0.1f};
		back.EmissiveStrength = 1.0f;
		back.CastShadow = false;
		out.push_back(back);
	};
	std::vector<scene::DrawInstance> reference;
	sideWall(reference, {});
	std::vector<scene::DrawInstance> doorway;
	sideWall(doorway, far);

	constexpr uint32_t SIDE = 512;
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = 441;
	view.WorldName = core::Name("wormhole.gpu.grazing.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 0.9f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 400.0f;
	view.OverrideLighting = true;
	const glm::dvec3 eye{0.0, HALF_HEIGHT, 12.0};
	view.CameraFrame = core::CFrame::LookAt({0.0f, HALF_HEIGHT, 12.0f}, {0.0f, HALF_HEIGHT, 0.0f});
	scene::WormholeState pair;
	pair.FrameA = core::CFrame{core::Vector3{0.0f, HALF_HEIGHT, 0.0f}};
	pair.FrameB = core::CFrame{far + core::Vector3{0.0f, HALF_HEIGHT, 0.0f}};
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Shape = scene::WormholeShape::Box;
	pair.Size = {HALF_WIDTH, HALF_HEIGHT, 0.05f};
	pair.Depth = 0.001f;
	pair.Softness = 0.0f;
	view.Lighting.Wormholes[0] = pair;

	const auto render = [&](std::vector<scene::DrawInstance> &instances, size_t mouths) {
		view.Instances = std::span(instances);
		view.Lighting.WormholeCount = mouths;
		view.Damage.Scene = true;
		OverlayImage overlay;
		for (int frame = 0; frame < 4; ++frame)
			(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		return CaptureHalf(fixture.Render, OUTPUT, SIDE, SIDE);
	};
	const auto flat = render(reference, 0);
	const auto through = render(doorway, 1);

	float darkest = 1e9f;
	float brightest = 0.0f;
	for (const glm::vec4 &pixel : flat) {
		const float luminance = (pixel.r + pixel.g + pixel.b) / 3.0f;
		if (luminance < 0.05f || pixel.r > 2.0f * pixel.g) continue;
		darkest = std::min(darkest, luminance);
		brightest = std::max(brightest, luminance);
	}
	const float threshold = 0.5f * (darkest + brightest);
	const glm::mat4 inverse =
		glm::inverse(scene::ResolveCamera(view.CameraFrame, view.Camera, 1.0f).ViewProjection);
	size_t wall = 0;
	size_t same = 0;
	for (uint32_t y = 0; y < SIDE; ++y) {
		for (uint32_t x = 0; x < SIDE; ++x) {
			const glm::vec2 uv{(float(x) + 0.5f) / SIDE, (float(y) + 0.5f) / SIDE};
			const glm::vec4 clip = inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
			const glm::dvec3 ray = glm::normalize(glm::dvec3(clip) / double(clip.w) - eye);
			if (!(ray.x > 1e-6) || !(ray.z < -1e-6)) continue;
			const glm::dvec3 planeAt = eye + ray * (-eye.z / ray.z);
			const glm::dvec3 wallAt = eye + ray * ((HALF_WIDTH - eye.x) / ray.x);
			// Through the opening, onto the wall, clear of stripe edges.
			if (!(std::abs(planeAt.x) < 0.95 * HALF_WIDTH && planeAt.y > 0.1 &&
				  planeAt.y < 1.9 * HALF_HEIGHT))
				continue;
			if (!(wallAt.z < -0.1 && wallAt.z > -STRIPE * STRIPES + 0.1 && wallAt.y > 0.1 &&
				  wallAt.y < 1.9 * HALF_HEIGHT))
				continue;
			const double band = -wallAt.z / STRIPE - std::floor(-wallAt.z / STRIPE);
			if (band < 0.1 || band > 0.9) continue;
			const auto lit = [&](const glm::vec4 &pixel) {
				return (pixel.r + pixel.g + pixel.b) / 3.0f > threshold;
			};
			++wall;
			same += lit(flat[y * SIDE + x]) == lit(through[y * SIDE + x]) ? 1 : 0;
		}
	}
	std::cout << "wormhole grazing wall: pixels=" << wall << " matching the reference=" << same << '\n';
	REQUIRE(wall > 2000);
	CHECK(same * 100 >= wall * 95);
}

// Parallax at a depth edge: a pillar stands in front of a far wall behind a
// wide doorway, and the eye looks through from off to one side, so it sees
// wall the mouth centre's cube saw only as pillar. The parallax search finds
// no wall there and lands on the pillar's silhouette, which smeared the
// pillar's edge across the wall in streaks (Portals-1-world's garden). The
// streak pixels are those inside the opening, clear of every colour edge of
// the unbroken room, that do not show what the room shows there.
TEST_CASE(
	"a pillar in front of a far wall leaves no streaks through a doorway", "[render][gpu][wormhole][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.pillar");
	InstallPipeline(fixture.Render, pipeline);
	const core::Name block = AddBox(fixture, "wormhole.gpu.pillar.box");
	constexpr float HALF_WIDTH = 3.0f;
	constexpr float HALF_HEIGHT = 3.0f;
	const core::Vector3 far{200.0f, 0.0f, 0.0f};
	const auto room = [&](std::vector<scene::DrawInstance> &out, core::Vector3 offset) {
		const auto add = [&](core::Vector3 at, core::Vector3 half, core::Color3 colour) {
			scene::DrawInstance part;
			part.Source = 100 + out.size();
			part.Mesh = block;
			part.Frame = core::CFrame(offset + at);
			part.HalfExtent = half;
			part.Tint = colour;
			part.EmissiveTint = colour;
			part.EmissiveStrength = 1.0f;
			part.CastShadow = false;
			out.push_back(part);
		};
		add({0.0f, HALF_HEIGHT, -10.0f}, {12.0f, 8.0f, 0.1f}, {0.1f, 0.8f, 0.1f});
		add({-0.8f, HALF_HEIGHT, -3.0f}, {0.4f, 6.0f, 0.4f}, {0.9f, 0.1f, 0.1f});
	};
	std::vector<scene::DrawInstance> reference;
	room(reference, {});
	std::vector<scene::DrawInstance> doorway;
	room(doorway, far);

	constexpr uint32_t SIDE = 256;
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = 444;
	view.WorldName = core::Name("wormhole.gpu.pillar.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 0.9f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 400.0f;
	view.OverrideLighting = true;
	const glm::dvec3 eye{2.5, HALF_HEIGHT, 7.0};
	view.CameraFrame = core::CFrame::LookAt({2.5f, HALF_HEIGHT, 7.0f}, {0.0f, HALF_HEIGHT, -3.0f});
	scene::WormholeState pair;
	pair.FrameA = core::CFrame{core::Vector3{0.0f, HALF_HEIGHT, 0.0f}};
	pair.FrameB = core::CFrame{far + core::Vector3{0.0f, HALF_HEIGHT, 0.0f}};
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Shape = scene::WormholeShape::Box;
	pair.Size = {HALF_WIDTH, HALF_HEIGHT, 0.05f};
	pair.Depth = 0.001f;
	pair.Softness = 0.0f;
	view.Lighting.Wormholes[0] = pair;

	const auto render = [&](std::vector<scene::DrawInstance> &instances, size_t mouths) {
		view.Instances = std::span(instances);
		view.Lighting.WormholeCount = mouths;
		view.Damage.Scene = true;
		OverlayImage overlay;
		for (int frame = 0; frame < 4; ++frame)
			(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		return CaptureHalf(fixture.Render, OUTPUT, SIDE, SIDE);
	};
	const auto flat = render(reference, 0);
	const auto through = render(doorway, 1);

	// 1 pillar, 2 wall, 0 anything else.
	const auto kind = [](const glm::vec4 &pixel) {
		if (pixel.r > 2.0f * pixel.g && pixel.r > 0.2f) return 1;
		if (pixel.g > 2.0f * pixel.r && pixel.g > 0.2f) return 2;
		return 0;
	};
	const glm::mat4 inverse =
		glm::inverse(scene::ResolveCamera(view.CameraFrame, view.Camera, 1.0f).ViewProjection);
	constexpr int CLEAR = 3;
	size_t inside = 0;
	size_t streaks = 0;
	for (uint32_t y = CLEAR; y + CLEAR < SIDE; ++y) {
		for (uint32_t x = CLEAR; x + CLEAR < SIDE; ++x) {
			const glm::vec2 uv{(float(x) + 0.5f) / SIDE, (float(y) + 0.5f) / SIDE};
			const glm::vec4 clip = inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
			const glm::dvec3 ray = glm::normalize(glm::dvec3(clip) / double(clip.w) - eye);
			if (!(ray.z < -1e-6)) continue;
			const glm::dvec3 planeAt = eye + ray * (-eye.z / ray.z);
			if (!(std::abs(planeAt.x) < 0.9 * HALF_WIDTH &&
				  std::abs(planeAt.y - HALF_HEIGHT) < 0.9 * HALF_HEIGHT))
				continue;
			const int expected = kind(flat[y * SIDE + x]);
			if (expected == 0) continue;
			bool edge = false;
			for (int dy = -CLEAR; dy <= CLEAR && !edge; ++dy)
				for (int dx = -CLEAR; dx <= CLEAR && !edge; ++dx)
					edge = kind(flat[(y + dy) * SIDE + (x + dx)]) != expected;
			if (edge) continue;
			++inside;
			const int seen = kind(through[y * SIDE + x]);
			streaks += seen != expected ? 1 : 0;
		}
	}
	std::cout << "wormhole pillar: pixels=" << inside << " streaks=" << streaks << '\n';
	REQUIRE(inside > 5000);
	// 3196 of 33536 before the depth edge test, 1502 after: what is left is a
	// band beside the silhouette that the cube never saw.
	CHECK(streaks * 100 <= inside * 6);
}

// Parallax through a doorway seen from above: the WormholeDoors hub's view of
// its triangle door, onto a garden floor 60 m across. Every ray through the
// opening falls to that floor, farther along its line than the cube saw
// straight down it, so the first
// estimate lands short of the hit. A search that stops there reads the sky
// above the floor and draws black rows across the opening.
TEST_CASE("a doorway seen from above shows the far floor in every row", "[render][gpu][wormhole][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.above");
	InstallPipeline(fixture.Render, pipeline);
	const core::Name block = AddBox(fixture, "wormhole.gpu.above.box");
	constexpr float HALF_SIDE = 2.2f;
	const float inradius = HALF_SIDE / std::sqrt(3.0f);
	const core::Vector3 mouthA{0.0f, inradius, 0.0f};
	const core::Vector3 mouthB{1000.0f, inradius, 0.0f};
	scene::DrawInstance floor;
	floor.Source = 50;
	floor.Mesh = block;
	floor.Frame = core::CFrame(core::Vector3{1000.0f, -0.5f, -20.0f});
	floor.HalfExtent = {30.0f, 0.5f, 30.0f};
	floor.Tint = {0.5f, 0.25f, 0.8f};
	floor.EmissiveTint = {0.5f, 0.25f, 0.8f};
	floor.EmissiveStrength = 1.0f;
	floor.CastShadow = false;

	constexpr uint32_t SIDE = 256;
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = 443;
	view.WorldName = core::Name("wormhole.gpu.above.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 0.3f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 1000.0f;
	view.Instances = std::span(&floor, 1);
	view.OverrideLighting = true;
	const glm::dvec3 eye{-8.0, 4.0, 16.0};
	view.CameraFrame = core::CFrame::LookAt({-8.0f, 4.0f, 16.0f}, mouthA);
	scene::WormholeState pair;
	pair.FrameA = core::CFrame{mouthA};
	pair.FrameB = core::CFrame{mouthB};
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Shape = scene::WormholeShape::Prism;
	pair.Size = {HALF_SIDE, HALF_SIDE, 0.05f};
	pair.Depth = 0.001f;
	pair.Softness = 0.02f;
	view.Lighting.Wormholes[0] = pair;
	view.Lighting.WormholeCount = 1;
	OverlayImage overlay;
	for (int frame = 0; frame < 4; ++frame)
		(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const auto image = CaptureHalf(fixture.Render, OUTPUT, SIDE, SIDE);

	const glm::mat4 inverse =
		glm::inverse(scene::ResolveCamera(view.CameraFrame, view.Camera, 1.0f).ViewProjection);
	size_t opening = 0;
	size_t floorSeen = 0;
	for (uint32_t y = 0; y < SIDE; ++y) {
		for (uint32_t x = 0; x < SIDE; ++x) {
			const glm::vec2 uv{(float(x) + 0.5f) / SIDE, (float(y) + 0.5f) / SIDE};
			const glm::vec4 clip = inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
			const glm::dvec3 ray = glm::normalize(glm::dvec3(clip) / double(clip.w) - eye);
			if (!(ray.z < -1e-6)) continue;
			// Where the ray crosses the doorway, in the mouth's frame, well
			// inside the triangle (apex up, centred on the incentre).
			const glm::dvec3 at = eye + ray * (-eye.z / ray.z) - glm::dvec3(mouthA.X, mouthA.Y, mouthA.Z);
			const double margin = 0.25;
			if (at.y < -inradius + margin || at.y > 2.0 * inradius - 2.0 * margin) continue;
			const double halfWidth = HALF_SIDE * (2.0 * inradius - at.y) / (3.0 * inradius);
			if (std::abs(at.x) > halfWidth - 2.0 * margin) continue;
			++opening;
			const glm::vec4 &pixel = image[y * SIDE + x];
			floorSeen += pixel.b > 0.1f && pixel.b > pixel.g * 1.5f ? 1 : 0;
		}
	}
	std::cout << "wormhole doorway from above: opening pixels=" << opening
			  << " showing the floor=" << floorSeen << '\n';
	REQUIRE(opening > 4000);
	CHECK(floorSeen * 1000 >= opening * 998);
}

TEST_CASE(
	"a body in front of a doorway, inside the lens sphere, stays in front of the view through it",
	"[render][gpu][wormhole][.]"
) {
	// The lens sphere around a 6 by 7 doorway bulges far in front of the
	// opening, but a thin mouth bends a ray only near its surface: a body
	// standing 1.5 studs in front of the doorway must not be painted over.
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.blocker");
	InstallPipeline(fixture.Render, pipeline);
	const core::Name block = AddBox(fixture, "wormhole.gpu.blocker.box");
	const core::Vector3 mouthA{0.0f, 3.5f, 0.0f};
	const core::Vector3 mouthB{1000.0f, 3.5f, 0.0f};
	std::array<scene::DrawInstance, 2> instances{};
	scene::DrawInstance &floor = instances[0];
	floor.Source = 60;
	floor.Mesh = block;
	floor.Frame = core::CFrame(core::Vector3{1000.0f, -0.5f, -20.0f});
	floor.HalfExtent = {30.0f, 0.5f, 30.0f};
	floor.Tint = {0.1f, 0.2f, 0.9f};
	floor.EmissiveTint = {0.1f, 0.2f, 0.9f};
	floor.EmissiveStrength = 1.0f;
	floor.CastShadow = false;
	scene::DrawInstance &blocker = instances[1];
	const glm::dvec3 blockerCentre{0.0, 2.5, 1.5};
	const glm::dvec3 blockerHalf{0.75, 2.5, 0.5};
	blocker.Source = 61;
	blocker.Mesh = block;
	blocker.Frame = core::CFrame(core::Vector3{0.0f, 2.5f, 1.5f});
	blocker.HalfExtent = {0.75f, 2.5f, 0.5f};
	blocker.Tint = {0.9f, 0.1f, 0.1f};
	blocker.EmissiveTint = {0.9f, 0.1f, 0.1f};
	blocker.EmissiveStrength = 1.0f;
	blocker.CastShadow = false;

	constexpr uint32_t SIDE = 256;
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = 444;
	view.WorldName = core::Name("wormhole.gpu.blocker.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 0.6f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 1000.0f;
	view.Instances = std::span(instances);
	view.OverrideLighting = true;
	const glm::dvec3 eye{2.0, 4.0, 12.0};
	view.CameraFrame = core::CFrame::LookAt({2.0f, 4.0f, 12.0f}, mouthA);
	scene::WormholeState pair;
	pair.FrameA = core::CFrame{mouthA};
	pair.FrameB = core::CFrame{mouthB};
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Shape = scene::WormholeShape::Box;
	pair.Size = {3.0f, 3.5f, 0.05f};
	pair.Depth = 0.001f;
	pair.Softness = 0.02f;
	view.Lighting.Wormholes[0] = pair;
	view.Lighting.WormholeCount = 1;
	OverlayImage overlay;
	for (int frame = 0; frame < 4; ++frame)
		(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const auto image = CaptureHalf(fixture.Render, OUTPUT, SIDE, SIDE);

	const glm::mat4 inverse =
		glm::inverse(scene::ResolveCamera(view.CameraFrame, view.Camera, 1.0f).ViewProjection);
	size_t blocked = 0;
	size_t red = 0;
	for (uint32_t y = 0; y < SIDE; ++y) {
		for (uint32_t x = 0; x < SIDE; ++x) {
			const glm::vec2 uv{(float(x) + 0.5f) / SIDE, (float(y) + 0.5f) / SIDE};
			const glm::vec4 clip = inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
			const glm::dvec3 ray = glm::normalize(glm::dvec3(clip) / double(clip.w) - eye);
			if (!(ray.z < -1e-6)) continue;
			// Rays that cross the opening well inside it...
			const glm::dvec3 at = eye + ray * (-eye.z / ray.z) - glm::dvec3(mouthA.X, mouthA.Y, mouthA.Z);
			if (std::abs(at.x) > 2.7 || std::abs(at.y) > 3.2) continue;
			// ...and meet the block well inside its silhouette on the way.
			double nearest = 0.0, farthest = 1e9;
			bool hits = true;
			for (int axis = 0; axis < 3 && hits; ++axis) {
				const double low = blockerCentre[axis] - blockerHalf[axis] * 0.8;
				const double high = blockerCentre[axis] + blockerHalf[axis] * 0.8;
				if (std::abs(ray[axis]) < 1e-9) {
					hits = eye[axis] >= low && eye[axis] <= high;
					continue;
				}
				double t0 = (low - eye[axis]) / ray[axis], t1 = (high - eye[axis]) / ray[axis];
				if (t0 > t1) std::swap(t0, t1);
				nearest = std::max(nearest, t0);
				farthest = std::min(farthest, t1);
				hits = nearest <= farthest;
			}
			if (!hits) continue;
			++blocked;
			const glm::vec4 &pixel = image[y * SIDE + x];
			red += pixel.r > 0.1f && pixel.r > pixel.b * 2.0f ? 1 : 0;
		}
	}
	std::cout << "wormhole doorway blocker: blocked pixels=" << blocked << " red=" << red << '\n';
	REQUIRE(blocked > 500);
	CHECK(red * 1000 >= blocked * 995);
}

namespace {
	// A world holding a real mouth pair (A at the origin facing +Z, B 200 m
	// along X), so the eye is carried by `physics` and the renderer is handed
	// the pairs and eye state `scene::LightingOf` resolves, as Studio and the
	// client do. The drawn scene is the flight test's two walls of cards, one
	// ahead of each mouth, plus whatever the test adds.
	struct CarriedFlight {
		FixtureDevice Fixture;
		ecs::Store World{"wormhole.gpu.carried"};
		ecs::Entity A;
		ecs::Entity B;
		std::vector<scene::DrawInstance> Instances;
		SceneTarget Target{64, 64};
		View Frame;
		static constexpr uint32_t SIDE = 64;

		explicit CarriedFlight(const ShapeCase &shape) {
			test_support::SetWormholeSynchronousBakeForTests(true);
			Fixture.Initialise();
			const core::Name pipeline("wormhole.gpu.carried");
			InstallPipeline(Fixture.Render, pipeline);
			const core::Name card("wormhole.gpu.carried.card");
			assets::MeshData mesh;
			mesh.Vertices = {
				{{-1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
				{{1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
				{{1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
				{{-1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}},
			};
			mesh.Indices = {0, 1, 2, 0, 2, 3};
			mesh.ComputeBounds();
			REQUIRE(Fixture.Render.AddMesh(card, mesh));
			// A closed room of cards 24 m across around each mouth, every face
			// turned inward, so every ray (lensed or not) ends on a card and a
			// black pixel can only be a fault. Room A is blue-tinted, room B not.
			constexpr std::array<glm::vec3, 6> FACES{
				glm::vec3(0, 0, 1),
				glm::vec3(0, 0, -1),
				glm::vec3(1, 0, 0),
				glm::vec3(-1, 0, 0),
				glm::vec3(0, 1, 0),
				glm::vec3(0, -1, 0),
			};
			for (int world = 0; world < 2; ++world) {
				for (size_t face = 0; face < FACES.size(); ++face) {
					const glm::vec3 out = FACES[face];
					const glm::quat turn = glm::rotation(glm::vec3(0, 0, 1), -out);
					for (int row = -3; row <= 3; ++row) {
						for (int column = -3; column <= 3; ++column) {
							const glm::vec3 local =
								turn *
									glm::vec3(float(column) * 24.0f / 7.0f, float(row) * 24.0f / 7.0f, 0.0f) +
								out * 12.0f;
							scene::DrawInstance tile;
							tile.Source = 100 + Instances.size();
							tile.Mesh = card;
							tile.Frame = core::CFrame(
								core::Vector3{local.x + float(world * 200), local.y, local.z}, turn
							);
							// A little over half the spacing, so neighbours overlap and leave no crack.
							tile.HalfExtent = {12.2f / 7.0f, 12.2f / 7.0f, 0.01f};
							const float hue = float((row + 3) * 7 + column + 3) / 49.0f;
							const float shade = 0.4f + 0.1f * float(face);
							tile.Tint = {
								shade * (0.2f + 0.8f * hue),
								shade * (0.2f + 0.8f * (1.0f - hue)),
								world == 0 ? 0.9f : 0.1f
							};
							tile.CastShadow = false;
							Instances.push_back(tile);
						}
					}
				}
			}
			Card = card;
			Frame.World = 435;
			Frame.WorldName = core::Name("wormhole.gpu.carried.world");
			Frame.Pipeline = pipeline;
			Frame.Target = &Target;
			Frame.Camera.FieldOfViewRadians = 1.2f;
			Frame.Camera.NearPlane = 0.02f;
			Frame.Camera.FarPlane = 400.0f;
			Frame.OverrideLighting = true;

			scene::RegisterSceneClasses();
			scene::InstallServices(World);
			physics::PreparePhysicsWorld(World);
			A = Mouth({0.0f, 0.0f, 0.0f}, shape);
			B = Mouth({200.0f, 0.0f, 0.0f}, shape);
			REQUIRE(World.SetProperty(A, core::Name("Destination"), &B, sizeof(B)));
			(void)physics::PlaceWormholeFrames(World);
			Reindex();
		}

		~CarriedFlight() {
			test_support::SetWormholeSynchronousBakeForTests(false);
		}

		ecs::Entity Mouth(core::Vector3 at, const ShapeCase &shape) {
			const ecs::Entity mouth =
				World.CreateInstance(ecs::Classes::Find(core::Name("Wormhole")), "Mouth");
			World.Set(mouth, scene::Transform{core::CFrame{at}});
			auto &value = *World.GetMutable<scene::Wormhole>(mouth);
			value.Shape = shape.Shape;
			value.Size = shape.Size;
			value.Depth = shape.Depth;
			value.Squash = shape.Squash;
			value.Softness = shape.Softness;
			return mouth;
		}

		void Reindex() {
			physics::SyncBroadphase(World);
			physics::BroadPhase(World);
		}

		// A solid wall that is also drawn, one tile in `Instances`.
		ecs::Entity Wall(core::CFrame frame, core::Vector3 size, size_t &drawn) {
			scene::PartDesc desc;
			desc.Size = size;
			desc.Frame = frame;
			const ecs::Entity wall = scene::MakePart(World, desc);
			World.SetParent(wall, scene::WorkspaceOf(World));
			scene::DrawInstance tile;
			tile.Source = 9000;
			tile.Mesh = Card;
			tile.Frame =
				core::CFrame(frame.Position, glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0, 1, 0)));
			tile.HalfExtent = {size.X * 0.5f, size.Y * 0.5f, 0.01f};
			tile.Tint = {0.95f, 0.95f, 0.1f};
			tile.CastShadow = false;
			drawn = Instances.size();
			Instances.push_back(tile);
			Reindex();
			return wall;
		}

		// Renders from `eye` with the world's resolved pairs. `throat` is the
		// eye's own rider, if it has one and no entity carries it; otherwise
		// the active camera's rider is used. `wormholes` off draws the plain
		// scene with no lens, the reference a view past mouth B must match.
		std::vector<glm::vec4>
		Render(core::CFrame eye, const scene::WormholeRider *throat, bool wormholes = true) {
			const scene::WorldLighting lighting = scene::LightingOf(World);
			Frame.Lighting.Wormholes = lighting.Wormholes;
			Frame.Lighting.WormholeCount = wormholes ? lighting.WormholeCount : 0;
			Frame.Lighting.WormholeEye = wormholes ? lighting.WormholeEye : scene::WormholeEyeState{};
			if (wormholes && throat != nullptr)
				REQUIRE(
					scene::WormholeEyeOf(
						*throat,
						std::span<const scene::WormholeState>(
							lighting.Wormholes.data(), lighting.WormholeCount
						),
						Frame.Lighting.WormholeEye
					)
				);
			Frame.CameraFrame = eye;
			Frame.Instances = std::span(Instances);
			Frame.Damage.Scene = true;
			OverlayImage overlay;
			(void)Fixture.Render.Render(std::span(&Frame, 1), overlay, nullptr, false);
			return CaptureHalf(Fixture.Render, OUTPUT, SIDE, SIDE);
		}

		core::Name Card;
	};

	// What a frame must not hold: a non-finite or negative channel (garbage),
	// or a black pixel. Every view in these tests is filled by cards, a wall or
	// the clear colour, none of them black.
	struct Defects {
		size_t Garbage = 0;
		size_t Black = 0;
	};

	Defects DefectsOf(const std::vector<glm::vec4> &pixels) {
		Defects found;
		for (const glm::vec4 &pixel : pixels) {
			const glm::vec3 colour(pixel);
			if (!std::isfinite(colour.r) || !std::isfinite(colour.g) || !std::isfinite(colour.b) ||
				glm::any(glm::lessThan(colour, glm::vec3(0.0f))))
				++found.Garbage;
			else if (colour.r + colour.g + colour.b < 0.003f)
				++found.Black;
		}
		return found;
	}

	double MeanChange(const std::vector<glm::vec4> &a, const std::vector<glm::vec4> &b) {
		double sum = 0.0;
		for (size_t index = 0; index < a.size(); ++index) {
			const glm::vec3 delta = glm::abs(glm::vec3(a[index]) - glm::vec3(b[index]));
			sum += double(delta.r + delta.g + delta.b) / 3.0;
		}
		return sum / double(a.size());
	}

	// The worst frame change over the larger of its neighbours, as the eye
	// flight test measures a pop.
	double WorstPop(const std::vector<double> &changes, double floor) {
		double worst = 0.0;
		for (size_t index = 1; index + 1 < changes.size(); ++index)
			worst =
				std::max(worst, changes[index] / (std::max(changes[index - 1], changes[index + 1]) + floor));
		return worst;
	}
}

// Studio's free camera: `physics::RideFreeEye` carries it, the panel hands
// the renderer `WormholeEyeOf` its ride. Two seconds at 3 m/s from 3 m in
// front of mouth A to 3 m past mouth B, looking ahead the whole way.
TEST_CASE(
	"a Studio eye flown through a mouth draws every frame and matches the far side after",
	"[render][gpu][wormhole][.]"
) {
	const int rate = GENERATE(30, 60, 144, 240);
	CAPTURE(rate);
	const double floor = FLIGHT_POP_FLOOR * 60.0 / rate;
	for (const ShapeCase &shapeCase : CASES) {
		const std::string_view name = shapeCase.Name;
		if (name != "sphere" && name != "disc" && name != "box") continue;
		INFO(shapeCase.Name);
		CarriedFlight flight(shapeCase);
		scene::FreeEyeRide ride;
		const core::Vector3 start{0.0f, 0.05f, -3.0f};
		core::CFrame eye = physics::RideFreeEye(
			flight.World, ride, core::CFrame::LookAt(start, start + core::Vector3{0, 0, 1})
		);
		const float step = 3.0f / float(rate);
		std::vector<glm::vec4> previous;
		std::vector<double> changes;
		Defects worst;
		bool rode = false;
		for (int frame = 0; frame < 2 * rate; ++frame) {
			eye = physics::RideFreeEye(
				flight.World, ride, core::CFrame(eye.Position + eye.LookVector() * step, eye.Rotation())
			);
			rode = rode || ride.Rider.has_value();
			std::vector<glm::vec4> pixels = flight.Render(eye, ride.Rider ? &*ride.Rider : nullptr);
			const Defects found = DefectsOf(pixels);
			worst.Garbage = std::max(worst.Garbage, found.Garbage);
			worst.Black = std::max(worst.Black, found.Black);
			if (!previous.empty()) changes.push_back(MeanChange(pixels, previous));
			previous = std::move(pixels);
		}
		REQUIRE(rode);
		REQUIRE_FALSE(ride.Rider.has_value());
		CHECK(eye.Position.X > 150.0f);
		const double pop = WorstPop(changes, floor);
		// Past mouth B, looking away from it: the plain scene from the same pose.
		const double after = MeanChange(previous, flight.Render(eye, nullptr, false));
		std::cout << "wormhole studio eye at " << rate << " FPS " << shapeCase.Name << ": pop=" << pop
				  << " garbage=" << worst.Garbage << " black=" << worst.Black << " after=" << after << '\n';
		CHECK(worst.Garbage == 0);
		CHECK(worst.Black == 0);
		CHECK(pop <= FLIGHT_POP_RATIO);
		CHECK(after < 0.01);
	}
}

namespace {
	// A following camera on a subject part: the arm along +Z, as the camera
	// script places it, then carried by `TraverseWormholeCameras`.
	struct Follow {
		CarriedFlight &Place;
		ecs::Entity Subject;
		ecs::Entity Eye;
		float Distance = 0.0f;
		// Where `TraverseWormholeCameras` starts the arm above a followed root.
		static constexpr float HEAD = 1.5f;

		Follow(CarriedFlight &place, core::Vector3 at, float distance) : Place(place) {
			scene::PartDesc desc;
			desc.Frame = core::CFrame{at};
			desc.Size = {0.4f, 0.4f, 0.4f};
			Subject = scene::MakePart(place.World, desc);
			place.World.SetParent(Subject, scene::WorkspaceOf(place.World));
			Eye = place.World.CreateInstance(scene::CameraClass(), "Eye");
			place.World.Set(Eye, scene::Transform{});
			place.World.Set(Eye, scene::CameraSubject{.Target = Subject});
			place.World.SetResource(scene::ActiveCamera{Eye});
			Distance = distance;
			place.Reindex();
		}

		// One frame: the subject's head at `at` (the camera script's head is
		// 1.5 m above the root), the eye `Distance` behind it, then the march.
		core::CFrame Frame(core::Vector3 at) {
			Place.World.Set(Subject, scene::Transform{core::CFrame{at - core::Vector3{0.0f, HEAD, 0.0f}}});
			Place.Reindex();
			Place.World.Set(Eye, scene::Transform{core::CFrame{at + core::Vector3{0.0f, 0.0f, Distance}}});
			(void)physics::TraverseWormholeCameras(Place.World);
			return Place.World.Get<scene::Transform>(Eye)->Frame;
		}

		bool Riding() const {
			return Place.World.Has<scene::WormholeRider>(Eye);
		}
	};
}

// A third-person camera whose arm sweeps through a doorway as its subject
// walks up to mouth A: the eye goes in, through, and out of mouth B while the
// subject never does, and every frame draws.
TEST_CASE(
	"a follow camera swept through a doorway draws every frame with no pop", "[render][gpu][wormhole][.]"
) {
	const int rate = GENERATE(30, 60, 144, 240);
	CAPTURE(rate);
	const double floor = FLIGHT_POP_FLOOR * 60.0 / rate;
	CarriedFlight flight(CASES[2]);
	Follow follow(flight, {0.0f, 0.05f, -6.0f}, 4.0f);
	std::vector<glm::vec4> previous;
	std::vector<double> changes;
	Defects worst;
	bool rode = false;
	bool out = false;
	for (int frame = 0; frame <= 2 * rate; ++frame) {
		const float z = -6.0f + 2.5f * float(frame) / float(rate);
		const core::CFrame eye = follow.Frame({0.0f, 0.05f, z});
		rode = rode || follow.Riding();
		out = out || (!follow.Riding() && eye.Position.X > 150.0f);
		std::vector<glm::vec4> pixels = flight.Render(eye, nullptr);
		const Defects found = DefectsOf(pixels);
		worst.Garbage = std::max(worst.Garbage, found.Garbage);
		worst.Black = std::max(worst.Black, found.Black);
		if (!previous.empty()) changes.push_back(MeanChange(pixels, previous));
		previous = std::move(pixels);
	}
	const double pop = WorstPop(changes, floor);
	std::cout << "wormhole follow sweep at " << rate << " FPS: pop=" << pop << " garbage=" << worst.Garbage
			  << " black=" << worst.Black << '\n';
	CHECK(rode);
	CHECK(out);
	CHECK(worst.Garbage == 0);
	CHECK(worst.Black == 0);
	CHECK(pop <= FLIGHT_POP_RATIO);
}

// The WormholeFlythrough demo's camera: a scripted (absolute) eye flown along
// a straight line into a pinched sphere throat, stopped near its middle and
// turned a quarter turn in place, carried by `TraverseWormholeCameras`. Its
// checker tiles are flat colours, so one view of them is those four colours
// except along tile edges, while two views blended (the lit frame under a
// cube seen from the mouth centre) fill whole areas with colours between.
TEST_CASE(
	"a scripted eye flown into a pinched throat and turned draws one view", "[render][gpu][wormhole][.]"
) {
	const ShapeCase shape{"flythrough", scene::WormholeShape::Sphere, {3.0f, 3.0f, 3.0f}, 0.75f, 0.6f, 0.3f};
	CarriedFlight flight(shape);
	// The demo's closed checker rooms, mouth 8 m above each floor: room A
	// red, room B blue, 40 m across in 5 m tiles, flat (emissive) colours.
	const core::Name block = AddBox(flight.Fixture, "wormhole.gpu.flythrough.box");
	flight.Instances.clear();
	for (int world = 0; world < 2; ++world) {
		const glm::vec3 dark = world == 0 ? glm::vec3(0.85f, 0.08f, 0.06f) : glm::vec3(0.06f, 0.12f, 0.85f);
		const glm::vec3 light = world == 0 ? glm::vec3(1.0f, 0.55f, 0.5f) : glm::vec3(0.5f, 0.6f, 1.0f);
		const glm::vec3 origin{float(world * 200), -8.0f, 0.0f};
		const auto tile = [&](glm::vec3 at, glm::vec3 half, bool useDark) {
			scene::DrawInstance part;
			part.Source = 100 + flight.Instances.size();
			part.Mesh = block;
			const glm::vec3 placed = origin + at;
			part.Frame = core::CFrame(core::Vector3{placed.x, placed.y, placed.z});
			part.HalfExtent = {half.x, half.y, half.z};
			const glm::vec3 colour = useDark ? dark : light;
			part.Tint = {0.0f, 0.0f, 0.0f};
			part.EmissiveTint = {colour.r, colour.g, colour.b};
			part.EmissiveStrength = 1.0f;
			part.CastShadow = false;
			flight.Instances.push_back(part);
		};
		for (int row = 0; row < 8; ++row) {
			for (int column = 0; column < 8; ++column) {
				const float a = -20.0f + (float(row) + 0.5f) * 5.0f;
				const float b = -20.0f + (float(column) + 0.5f) * 5.0f;
				const bool up = (row + column) % 2 == 0;
				tile({a, -0.5f, b}, {2.5f, 0.5f, 2.5f}, up);
				tile({a, 20.5f, b}, {2.5f, 0.5f, 2.5f}, !up);
			}
		}
		for (int row = 0; row < 4; ++row) {
			for (int column = 0; column < 8; ++column) {
				const float height = (float(row) + 0.5f) * 5.0f;
				const float along = -20.0f + (float(column) + 0.5f) * 5.0f;
				const bool up = (row + column) % 2 == 0;
				tile({along, height, -20.5f}, {2.5f, 2.5f, 0.5f}, up);
				tile({along, height, 20.5f}, {2.5f, 2.5f, 0.5f}, !up);
				tile({-20.5f, height, along}, {0.5f, 2.5f, 2.5f}, up);
				tile({20.5f, height, along}, {0.5f, 2.5f, 2.5f}, !up);
			}
		}
	}
	constexpr uint32_t WIDE = 192;
	constexpr uint32_t HIGH = 112;
	SceneTarget wide{WIDE, HIGH};
	flight.Frame.Target = &wide;
	const ecs::Entity eye = flight.World.CreateInstance(scene::CameraClass(), "Flythrough");
	flight.World.GetMutable<scene::Camera>(eye)->Type = scene::CameraType::Scriptable;
	flight.World.SetResource(scene::ActiveCamera{eye});
	// The demo client's pose: in along -Z at 4 m/s to the throat's middle,
	// then a quarter turn about up over 2.5 s, eased.
	const core::Vector3 start{0.0f, 0.0f, 18.0f};
	const float capture = 3.0f + 0.3f;
	const float stop = 18.0f - capture + (capture - 3.0f * 0.6f) + 0.3f * 0.75f;
	float travelled = 0.0f;
	float turned = 0.0f;
	const auto pose = [&] {
		const float eased = turned * turned * (3.0f - 2.0f * turned);
		const core::Vector3 at = start + core::Vector3{0.0f, 0.0f, -travelled};
		return core::CFrame::LookAt(at, at + core::Vector3{0.0f, 0.0f, -1.0f}) *
			   core::CFrame::Angles(0.0f, eased * std::numbers::pi_v<float> * 0.5f, 0.0f);
	};
	flight.World.Set(eye, scene::Transform{pose()});
	(void)physics::TraverseWormholeCameras(flight.World);

	const std::array<glm::vec3, 4> palette{
		glm::vec3(0.85f, 0.08f, 0.06f),
		glm::vec3(1.0f, 0.55f, 0.5f),
		glm::vec3(0.06f, 0.12f, 0.85f),
		glm::vec3(0.5f, 0.6f, 1.0f),
	};
	// The share of pixels that are no tile colour and have no tile colour
	// beside them: an edge between tiles is a pixel or two wide, a blend of
	// two views is not.
	const auto blended = [&](const std::vector<glm::vec4> &pixels) {
		std::vector<uint8_t> off(pixels.size());
		for (size_t index = 0; index < pixels.size(); ++index) {
			float nearest = std::numeric_limits<float>::max();
			for (const glm::vec3 &colour : palette)
				nearest = std::min(nearest, glm::distance(glm::vec3(pixels[index]), colour));
			off[index] = nearest > 0.12f ? 1 : 0;
		}
		size_t count = 0;
		for (uint32_t y = 1; y + 1 < HIGH; ++y) {
			for (uint32_t x = 1; x + 1 < WIDE; ++x) {
				bool core = true;
				for (int dy = -1; dy <= 1 && core; ++dy)
					for (int dx = -1; dx <= 1 && core; ++dx)
						core = off[(y + dy) * WIDE + (x + dx)] != 0;
				count += core ? 1 : 0;
			}
		}
		return double(count) / double(pixels.size());
	};

	constexpr int RATE = 60;
	std::vector<glm::vec4> previous;
	std::vector<double> changes;
	double worst = 0.0;
	int worstFrame = 0;
	bool rode = false;
	for (int frame = 0; frame < RATE * 9; ++frame) {
		const float seconds = 1.0f / float(RATE);
		if (travelled < stop)
			travelled = std::min(travelled + 4.0f * seconds, stop);
		else if (turned < 1.0f)
			turned = std::min(turned + seconds / 2.5f, 1.0f);
		flight.World.Set(eye, scene::Transform{pose()});
		rode = physics::TraverseWormholeCameras(flight.World) || rode;
		const scene::WorldLighting lighting = scene::LightingOf(flight.World);
		flight.Frame.Lighting.Wormholes = lighting.Wormholes;
		flight.Frame.Lighting.WormholeCount = lighting.WormholeCount;
		flight.Frame.Lighting.WormholeEye = lighting.WormholeEye;
		flight.Frame.CameraFrame = flight.World.Get<scene::Transform>(eye)->Frame;
		flight.Frame.Instances = std::span(flight.Instances);
		flight.Frame.Damage.Scene = true;
		OverlayImage overlay;
		(void)flight.Fixture.Render.Render(std::span(&flight.Frame, 1), overlay, nullptr, false);
		std::vector<glm::vec4> pixels = CaptureHalf(flight.Fixture.Render, OUTPUT, WIDE, HIGH);
		const double share = blended(pixels);
		if (share > worst) {
			worst = share;
			worstFrame = frame;
		}
		if (!previous.empty()) changes.push_back(MeanChange(pixels, previous));
		previous = std::move(pixels);
	}
	REQUIRE(rode);
	REQUIRE(flight.World.Has<scene::WormholeRider>(eye));
	const double pop = WorstPop(changes, FLIGHT_POP_FLOOR);
	std::cout << "wormhole flythrough: worst blended share=" << worst << " at frame " << worstFrame
			  << " pop=" << pop << '\n';
	// 0.14 when the lens blended the frame under the pixel with the cube's
	// view of another point; 0.03 at the blurred capture frame since.
	CHECK(worst < 0.06);
	CHECK(pop <= FLIGHT_POP_RATIO);
}

TEST_CASE(
	"a body standing in a doorway's far mouth shows through it at its own size", "[render][gpu][wormhole][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.doorway-body");
	InstallPipeline(fixture.Render, pipeline);
	const core::Name card("wormhole.gpu.doorway-body.card");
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

	// A green body a third of a stud past mouth B, nearly on the cube's
	// centre, in front of a grey wall. Through mouth A the eye should see
	// exactly what it sees with the same scene moved to A and no doorway.
	const auto scene = [&](float x) {
		std::array<scene::DrawInstance, 2> rows{};
		rows[0].Source = 10;
		rows[0].Mesh = card;
		rows[0].Frame = core::CFrame(core::Vector3{x, 0.0f, -20.0f});
		rows[0].HalfExtent = {40.0f, 40.0f, 0.01f};
		rows[0].Tint = {0.5f, 0.5f, 0.5f};
		rows[0].EmissiveTint = {0.5f, 0.5f, 0.5f};
		rows[0].EmissiveStrength = 1.0f;
		rows[0].CastShadow = false;
		rows[1].Source = 11;
		rows[1].Rig = 12;
		rows[1].Mesh = card;
		rows[1].Frame = core::CFrame(core::Vector3{x, 0.0f, -0.3f});
		rows[1].HalfExtent = {0.8f, 1.0f, 0.01f};
		rows[1].Tint = {0.05f, 1.0f, 0.05f};
		rows[1].EmissiveTint = {0.05f, 1.0f, 0.05f};
		rows[1].EmissiveStrength = 1.0f;
		rows[1].CastShadow = false;
		return rows;
	};
	constexpr uint32_t SIDE = 128;
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = 444;
	view.WorldName = core::Name("wormhole.gpu.doorway-body.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 0.5f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 1000.0f;
	view.OverrideLighting = true;
	view.CameraFrame = core::CFrame::LookAt({0.3f, 0.2f, 8.0f}, {0.0f, 0.0f, 0.0f});
	scene::WormholeState pair;
	pair.FrameB = core::CFrame{core::Vector3{1000.0f, 0.0f, 0.0f}};
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Shape = scene::WormholeShape::Box;
	pair.Size = {1.5f, 2.0f, 0.05f};
	pair.Depth = 0.001f;
	pair.Softness = 0.02f;

	const auto greenOf = [&](float x, size_t pairs) {
		const auto rows = scene(x);
		view.Instances = std::span(rows);
		view.Lighting.Wormholes[0] = pair;
		view.Lighting.WormholeCount = pairs;
		view.Damage.Scene = true;
		OverlayImage overlay;
		for (int frame = 0; frame < 4; ++frame)
			(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		const auto pixels = CaptureHalf(fixture.Render, OUTPUT, SIDE, SIDE);
		std::vector<uint8_t> green(pixels.size());
		for (size_t index = 0; index < pixels.size(); ++index)
			green[index] =
				pixels[index].g > 2.0f * pixels[index].r && pixels[index].g > 2.0f * pixels[index].b;
		return green;
	};
	const std::vector<uint8_t> direct = greenOf(0.0f, 0);
	const std::vector<uint8_t> through = greenOf(1000.0f, 1);
	size_t seen = 0;
	size_t differ = 0;
	for (size_t index = 0; index < direct.size(); ++index) {
		seen += direct[index];
		differ += direct[index] != through[index] ? 1 : 0;
	}
	std::cout << "wormhole doorway body: direct=" << seen << " differ=" << differ << '\n';
	REQUIRE(seen > 500);
	// The cube alone sees the body from a third of a stud and spreads it over
	// most of the opening; drawn through the doorway it lines up but for its
	// edge pixels.
	CHECK(differ * 10 <= seen);
}

TEST_CASE(
	"glass beside a doorway's far mouth blends over the bodies and the cube in depth order",
	"[render][gpu][wormhole][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("wormhole.gpu.doorway-glass");
	InstallPipeline(fixture.Render, pipeline);
	const core::Name card = AddCard(fixture, "wormhole.gpu.doorway-glass.card");

	// Past mouth B, far to near: a grey wall, blue glass, a green body with a
	// see-through cyan limb, and red glass across the body and the wall
	// beside it. Through mouth A the eye should see what it sees with the
	// same scene moved to A and no doorway: the blue glass only beside the
	// body, the red over both, the limb over the wall.
	const auto scene = [&](float x) {
		std::array<scene::DrawInstance, 5> rows{};
		const auto row = [&](size_t index, core::Vector3 at, core::Vector3 half, core::Color3 colour) {
			rows[index].Source = 10 + index;
			rows[index].Mesh = card;
			rows[index].Frame = core::CFrame(core::Vector3{x + at.X, at.Y, at.Z});
			rows[index].HalfExtent = half;
			rows[index].Tint = colour;
			rows[index].EmissiveTint = colour;
			rows[index].EmissiveStrength = 1.0f;
			rows[index].CastShadow = false;
		};
		row(0, {0.0f, 0.0f, -20.0f}, {40.0f, 40.0f, 0.01f}, {0.5f, 0.5f, 0.5f});
		row(1, {0.0f, -0.4f, -0.6f}, {1.2f, 0.5f, 0.01f}, {0.05f, 0.05f, 1.0f});
		rows[1].Transparency = 0.5f;
		row(2, {0.0f, 0.0f, -0.3f}, {0.5f, 0.7f, 0.01f}, {0.05f, 1.0f, 0.05f});
		rows[2].Rig = 30;
		row(3, {0.0f, 1.1f, -0.3f}, {0.3f, 0.3f, 0.01f}, {0.05f, 1.0f, 1.0f});
		rows[3].Rig = 30;
		rows[3].Transparency = 0.5f;
		row(4, {0.4f, 0.3f, -0.15f}, {0.4f, 1.2f, 0.01f}, {1.0f, 0.05f, 0.05f});
		rows[4].Transparency = 0.5f;
		return rows;
	};
	constexpr uint32_t SIDE = 128;
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = 445;
	view.WorldName = core::Name("wormhole.gpu.doorway-glass.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 0.5f;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 1000.0f;
	view.OverrideLighting = true;
	const glm::dvec3 origin{0.3, 0.2, 8.0};
	view.CameraFrame = core::CFrame::LookAt({0.3f, 0.2f, 8.0f}, {0.0f, 0.0f, 0.0f});
	scene::WormholeState pair;
	pair.FrameB = core::CFrame{core::Vector3{1000.0f, 0.0f, 0.0f}};
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Shape = scene::WormholeShape::Box;
	pair.Size = {1.5f, 2.0f, 0.05f};
	pair.Depth = 0.001f;
	pair.Softness = 0.02f;

	const auto render = [&](float x, size_t pairs) {
		const auto rows = scene(x);
		view.Instances = std::span(rows);
		view.Lighting.Wormholes[0] = pair;
		view.Lighting.WormholeCount = pairs;
		view.Damage.Scene = true;
		OverlayImage overlay;
		for (int frame = 0; frame < 4; ++frame)
			(void)fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		return CaptureHalf(fixture.Render, OUTPUT, SIDE, SIDE);
	};
	const auto direct = render(0.0f, 0);
	const auto through = render(1000.0f, 1);
	// Pixels whose straight ray crosses the opening a little inside its rim.
	const glm::mat4 inverse =
		glm::inverse(scene::ResolveCamera(view.CameraFrame, view.Camera, 1.0f).ViewProjection);
	size_t compared = 0;
	size_t agreed = 0;
	for (uint32_t y = 0; y < SIDE; ++y) {
		for (uint32_t x = 0; x < SIDE; ++x) {
			const glm::vec2 uv{(float(x) + 0.5f) / SIDE, (float(y) + 0.5f) / SIDE};
			const glm::vec4 clip = inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
			const glm::dvec3 ray = glm::normalize(glm::dvec3(clip) / double(clip.w) - origin);
			const glm::dvec3 crossing = origin + ray * (-origin.z / ray.z);
			if (std::abs(crossing.x) > 1.4 || std::abs(crossing.y) > 1.9) continue;
			const glm::vec3 want(direct[y * SIDE + x]);
			const glm::vec3 seen(through[y * SIDE + x]);
			++compared;
			agreed += glm::length(seen - want) <= 0.02f + 0.08f * glm::length(want) ? 1 : 0;
		}
	}
	std::cout << "wormhole doorway glass: compared=" << compared << " agreed=" << agreed << '\n';
	REQUIRE(compared > 2000);
	// Edge pixels of each card differ by a texel; a pane left in the cube,
	// dropped, or drawn in front of the body disagrees over whole regions.
	CHECK(agreed * 100 >= compared * 95);
}
