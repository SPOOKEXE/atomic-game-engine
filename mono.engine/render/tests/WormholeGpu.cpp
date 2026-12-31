// The wormhole lens shader against the CPU reference library, on a device.
//
// The pass writes each lensed pixel's encoded exit (side and direction, see
// `EncodeExit` in wormhole.frag) under a test hook. The same pixel's ray is
// rebuilt here and answered by `engine::wormhole`: the lens table for a sphere,
// `March` with `RenderSettings` for every other shape. A failure points at the
// GLSL port, because the library is checked against its own reference in
// `mono.engine/wormhole/tests`.
//
// The other cases here are still views of one mouth. Eyes flown through,
// around and into a throat are the wormhole suites under `e2e/`.

#include "RendererTestHooks.hpp"
#include "WormholeGpuFixture.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/View.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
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
#include <engine/testing/JoiningThread.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>
#include <engine/wormhole/LensTable.hpp>
#include <engine/wormhole/March.hpp>
#include <engine/wormhole/Traverse.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtx/quaternion.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <future>
#include <iostream>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.wormholegpu")
TEST_DEPENDS("engine.graph.pipelinedocument")
TEST_DEPENDS("engine.wormhole.lenstable")

namespace {

	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	// Past the ambient light's reach, in lens radii, with a margin for the floor
	// point a pixel centre stands for.
	constexpr double WORMHOLE_AMBIENT_REACH_TEST = 4.5;
	// The share of a near object's on-screen shift (against the reference
	// march) left after the parallax step; measured 0.46 at 64 px.
	constexpr double PARALLAX_REMAINING = 0.6;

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

	struct Parity {
		size_t Lensed = 0;
		size_t Compared = 0;
		size_t SideMismatches = 0;
		size_t Lost = 0;
		// Pixels whose CPU exit itself moves more than ILL_CONDITIONED_DEGREES
		// when the ray turns by PERTURBATION_RADIANS: chaotic rays near a sharp
		// edge or the photon ring, where float and double cannot agree.
		size_t IllConditioned = 0;
		// Compared pixels that are off by more than ILL_CONDITIONED_DEGREES. One alone can move
		// the mean of the others a thousandfold, so they are counted and left out of it.
		size_t Off = 0;
		double Mean = 0.0;
		double Worst = 0.0;
		// Every compared pixel, ill-conditioned ones included.
		double RawMean = 0.0;
	};

	// Ten times the float ray's own rounding, so a well-conditioned pixel
	// barely moves under it.
	constexpr double PERTURBATION_RADIANS = 1e-5;
	constexpr double ILL_CONDITIONED_DEGREES = 1.0;
	// Only a pixel that disagrees by more than this is tested for conditioning.
	constexpr double SUSPECT_DEGREES = 0.05;
	// The library's march costs far more than the picture, so one pixel in this many is
	// compared, on slanted lines that cross every row and column.
	constexpr uint32_t PIXELS_APART = 29;
	// The library is pure, so its marches are split over this many threads.
	constexpr uint32_t MARCH_THREADS = 4;

	// A sphere's table while it is baked, and nothing for the other shapes.
	using BakedTable = std::shared_future<std::optional<wormhole::LensTable>>;

	// Renders mouth A at the origin from `eye` and compares some of the lensed pixels.
	Parity Measure(
		Renderer &renderer,
		View &view,
		const ShapeCase &shapeCase,
		const core::Vector3 &eye,
		const BakedTable &baked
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
		const wormhole::LensTable *table = nullptr;
		if (baked.valid()) {
			REQUIRE(baked.get());
			table = &*baked.get();
		}

		const wormhole::WormholeShape shape = LibraryShapeOf(shapeCase);
		const double lens = wormhole::DefaultLensRadius(shape);
		const auto answer = [&](const wormhole::WormholeRay &ray) {
			return table ? wormhole::LookupLens(*table, ray)
						 : wormhole::March(shape, lens, ray, wormhole::RenderSettings(shape));
		};
		// From the camera's axes in doubles. An inverted float matrix turns each ray by about as
		// much as this test lets the shader be off.
		const auto axis = [](const core::Vector3 &way) {
			return glm::normalize(glm::dvec3{way.X, way.Y, way.Z});
		};
		const glm::dvec3 ahead = axis(view.CameraFrame.LookVector());
		const double reach = std::tan(double(view.Camera.FieldOfViewRadians) * 0.5);
		const glm::dvec3 across = axis(view.CameraFrame.RightVector()) * reach;
		const glm::dvec3 above = axis(view.CameraFrame.UpVector()) * reach;
		const auto compareRow = [&](uint32_t y, Parity &parity, double &sum, double &rawSum) {
			for (uint32_t x = (3 * y) % PIXELS_APART; x < EXTENT; x += PIXELS_APART) {
				const DecodedExit gpu = Decode(pixels[y * EXTENT + x]);
				if (!gpu.Lensed) continue;
				++parity.Lensed;
				const glm::dvec3 origin{eye.X, eye.Y, eye.Z};
				const glm::dvec3 direction = glm::normalize(
					ahead + across * ((x + 0.5) / EXTENT * 2.0 - 1.0) +
					above * (1.0 - (y + 0.5) / EXTENT * 2.0)
				);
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
					const glm::dvec3 aside = glm::normalize(glm::cross(direction, glm::dvec3(0.0, 1.0, 0.0)));
					const glm::dvec3 up = glm::cross(aside, direction);
					double spread = 0.0;
					for (const glm::dvec3 turn : {aside, up, -aside, -up}) {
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
				rawSum += error;
				parity.Worst = std::max(parity.Worst, error);
				++parity.Compared;
				if (error > ILL_CONDITIONED_DEGREES)
					++parity.Off;
				else
					sum += error;
			}
		};
		// One tally a row, added in row order, so the sums do not depend on the threads.
		struct Row {
			Parity Tally;
			double Sum = 0.0;
			double RawSum = 0.0;
		};
		std::vector<Row> rows(EXTENT);
		{
			std::vector<engine::testing::JoiningThread> workers;
			for (uint32_t worker = 0; worker < MARCH_THREADS; ++worker)
				workers.emplace_back([&, worker] {
					for (uint32_t y = worker; y < EXTENT; y += MARCH_THREADS)
						compareRow(y, rows[y].Tally, rows[y].Sum, rows[y].RawSum);
				});
		}
		Parity parity;
		double sum = 0.0;
		double rawSum = 0.0;
		for (const Row &row : rows) {
			parity.Lensed += row.Tally.Lensed;
			parity.Compared += row.Tally.Compared;
			parity.SideMismatches += row.Tally.SideMismatches;
			parity.Lost += row.Tally.Lost;
			parity.IllConditioned += row.Tally.IllConditioned;
			parity.Off += row.Tally.Off;
			parity.Worst = std::max(parity.Worst, row.Tally.Worst);
			sum += row.Sum;
			rawSum += row.RawSum;
		}
		parity.Mean = parity.Compared > parity.Off ? sum / double(parity.Compared - parity.Off) : 0.0;
		const size_t raw = parity.Compared + parity.IllConditioned;
		parity.RawMean = raw ? rawSum / double(raw) : 0.0;
		return parity;
	}

	// A far world's cube faces land the same way up as a local cube.
	void FarCubeFaces(FixtureDevice &nearDevice, FixtureDevice &farDevice, core::Name pipeline) {
		INFO("a far world's cube faces land the same way up as a local cube");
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
			core::Vector3{3.0f, 1.0f, -2.0f},
			glm::angleAxis(0.6f, glm::normalize(glm::vec3(1.0f, 2.0f, 0.5f)))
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
		const auto now = [&] {
			return PortalImageInbox::Time{} + (std::chrono::steady_clock::now() - started);
		};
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
				source.Issue(requests, demand.Request, demand.Binding, now()).Status ==
				PortalInboxStatus::Issued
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
			const glm::vec3 colour =
				glm::vec3(pixel) / std::max(1e-4f, std::max({pixel.r, pixel.g, pixel.b}));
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
			view.WormholeFaces = remote ? std::span<const WormholeImportedFace>(faces)
										: std::span<const WormholeImportedFace>{};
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

	// A mouth's cube shows the sky and transparent parts beyond it.
	void SkyAndGlass(WormholeDevice &device) {
		INFO("a mouth's cube shows the sky and transparent parts beyond it");
		Renderer &renderer = device.Fixture.Render;
		const core::Name card = device.Card;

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
		view.Pipeline = device.Pipeline;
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
				(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			const auto pixels = CaptureHalf(renderer, OUTPUT, SIDE, SIDE);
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
				  << " through=" << through.r << "," << through.g << "," << through.b
				  << " tinted=" << tinted.r << "," << tinted.g << "," << tinted.b << '\n';
		// The lens magnifies a few degrees either side of the horizon into the
		// centre, so the colour is not the open view's, but it is sky: blue, where
		// an empty cube showed the grey fog clear colour.
		CHECK(through.b - through.r > 0.5f * (open.b - open.r));
		// The transparent card shows through and reddens the sky behind it; an
		// opaque-only cube left it out entirely.
		CHECK(glm::length(tinted - through) > 0.1f * glm::length(through));
		CHECK(tinted.r / std::max(tinted.b, 1e-4f) > 1.15f * through.r / std::max(through.b, 1e-4f));
	}

	// An object near the far mouth is seen through the lens where the reference march puts it.
	void Parallax(WormholeDevice &device) {
		INFO("an object near the far mouth is seen through the lens where the reference march puts it");
		test_support::WormholeSynchronousBake.Arm();
		struct Reset {
			~Reset() {
				test_support::WormholeSynchronousBake.Disarm();
			}
		} reset;
		Renderer &renderer = device.Fixture.Render;
		const core::Name card = device.Card;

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
				face == 0 ? glm::quat(1, 0, 0, 0)
						  : glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0, 1, 0))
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
		view.Pipeline = device.Pipeline;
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
			if (!parallax) test_support::WormholeParallaxOff.Arm();
			view.Damage.Scene = true;
			OverlayImage overlay;
			for (int frame = 0; frame < 3; ++frame)
				(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			test_support::WormholeParallaxOff.Disarm();
			return CaptureHalf(renderer, OUTPUT, SIDE, SIDE);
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
		std::cout << "wormhole parallax: expected=" << expected
				  << " centre error corrected=" << correctedError << " px, uncorrected=" << uncorrectedError
				  << " px\n";
		REQUIRE(expected > 20);
		// One step corrects most of the shift a cube at the mouth centre makes
		// for something two studs away; the rest is the step's own error.
		CHECK(correctedError < PARALLAX_REMAINING * uncorrectedError);
		CHECK(correctedError < 2.0);
	}

	// Geometry near a mouth is lit by the far world's light.
	void AmbientLight(WormholeDevice &device) {
		INFO("geometry near a mouth is lit by the far world's light");
		Renderer &renderer = device.Fixture.Render;
		const core::Name card = device.Card;
		// A grey floor under mouth A; a red room around mouth B.
		std::vector<scene::DrawInstance> instances;
		scene::DrawInstance floor;
		floor.Source = 30;
		floor.Mesh = card;
		floor.Frame = core::CFrame(
			core::Vector3{0.0f, -2.5f, 0.0f},
			glm::angleAxis(-std::numbers::pi_v<float> / 2, glm::vec3(1, 0, 0))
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
		view.Pipeline = device.Pipeline;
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
				(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			return CaptureHalf(renderer, OUTPUT, SIDE, SIDE);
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
				const glm::vec4 clip =
					inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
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

	// One bright wall beside the far mouth lights the ground on the side of the near mouth its light
	// comes out at: through a flat opening it goes straight on, and a ball lets it out on the
	// side of X it went in at.
	void AmbientLightSide(WormholeDevice &device) {
		INFO("light leaves a mouth on the side it goes to");
		Renderer &renderer = device.Fixture.Render;
		constexpr uint32_t SIDE = 64;
		SceneTarget target{SIDE, SIDE};
		View view;
		view.World = 439;
		view.WorldName = core::Name("wormhole.gpu.ambient-side.world");
		view.Pipeline = device.Pipeline;
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.0f;
		view.Camera.NearPlane = 0.05f;
		view.Camera.FarPlane = 400.0f;
		view.OverrideLighting = true;
		// From above, so both sides of the floor are in the picture. Its right is +X, its foot +Z.
		view.CameraFrame = core::CFrame::LookAt({0.0f, 12.0f, 0.05f}, {0.0f, -2.5f, 0.0f});
		const auto light = [&](scene::WormholeShape shape, bool nearIsB, core::Vector3 toWall) {
			const core::Vector3 far{200.0f, 0.0f, 0.0f};
			std::vector<scene::DrawInstance> instances(2);
			scene::DrawInstance &floor = instances[0];
			floor.Source = 30;
			floor.Mesh = device.Card;
			floor.Frame = core::CFrame(
				core::Vector3{0.0f, -2.5f, 0.0f},
				glm::angleAxis(-std::numbers::pi_v<float> / 2, glm::vec3(1, 0, 0))
			);
			floor.HalfExtent = {30.0f, 30.0f, 0.01f};
			floor.Tint = {0.6f, 0.6f, 0.6f};
			floor.CastShadow = false;
			scene::DrawInstance &wall = instances[1];
			wall = floor;
			wall.Source = 40;
			wall.Frame = core::CFrame(
				far + toWall * 6.0f,
				glm::rotation(glm::vec3(0, 0, 1), glm::vec3(-toWall.X, -toWall.Y, -toWall.Z))
			);
			wall.HalfExtent = {6.0f, 6.0f, 0.01f};
			wall.Tint = wall.EmissiveTint = {1.0f, 0.05f, 0.05f};
			wall.EmissiveStrength = 4.0f;
			view.Instances = std::span(instances);
			scene::WormholeState pair;
			(nearIsB ? pair.FrameA : pair.FrameB) = core::CFrame{far};
			pair.EntityA = 1;
			pair.EntityB = 2;
			pair.Shape = shape;
			const bool ball = shape == scene::WormholeShape::Sphere;
			pair.Size = {1.0f, 1.0f, ball ? 1.0f : 0.05f};
			pair.Depth = ball ? 0.25f : 0.001f;
			pair.Softness = ball ? 0.1f : 0.001f;
			view.Lighting.Wormholes[0] = pair;
			view.Lighting.WormholeCount = 1;
			view.Damage.Scene = true;
			OverlayImage overlay;
			for (int frame = 0; frame < 3; ++frame)
				(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			return CaptureHalf(renderer, OUTPUT, SIDE, SIDE);
		};
		// How much redder than green the floor is over one part of the picture.
		const auto red = [](const std::vector<glm::vec4> &pixels, uint32_t x, uint32_t y) {
			float sum = 0.0f;
			for (uint32_t row = y; row < y + 8; ++row)
				for (uint32_t column = x; column < x + 8; ++column)
					sum += pixels[row * SIDE + column].r - pixels[row * SIDE + column].g;
			return sum / 64.0f;
		};
		for (const scene::WormholeShape shape : {scene::WormholeShape::Box, scene::WormholeShape::Sphere})
			for (const bool nearIsB : {false, true}) {
				const bool ball = shape == scene::WormholeShape::Sphere;
				INFO((ball ? "ball" : "opening") << ", the near mouth is " << (nearIsB ? "B" : "A"));
				const auto ahead = light(shape, nearIsB, {0.0f, 0.0f, -1.0f});
				const float front = red(ahead, 28, 42), back = red(ahead, 28, 14);
				INFO("in front " << front << ", behind " << back);
				CHECK(front > 0.004f);
				CHECK(front > 3.0f * back);
				if (!ball) continue;
				const auto beside = light(shape, nearIsB, {1.0f, 0.0f, 0.0f});
				const float right = red(beside, 42, 28), left = red(beside, 14, 28);
				INFO("right " << right << ", left " << left);
				CHECK(right > 0.004f);
				CHECK(right > 3.0f * left);
			}
	}

	// The light a mouth lets onto the ground beside it is seen through another mouth.
	void LightThroughMouth(WormholeDevice &device) {
		INFO("the light a mouth lets onto the ground beside it is seen through another mouth");
		// A green floor under mouth A at the origin, and mouth C beside it. The
		// eye stands in a lit room around mouth B and looks through it at A's
		// floor. That floor takes A's light from B's room, and C's from the room
		// around D, though C is nowhere on screen. Two renders differ only in one
		// room's colour, red or blue; the floor seen through B must follow it.
		Renderer &renderer = device.Fixture.Render;
		const core::Name card = device.Card;
		const core::Vector3 roomB{200.0f, 0.0f, 0.0f};
		const core::Vector3 roomD{400.0f, 0.0f, 0.0f};
		std::vector<scene::DrawInstance> instances;
		scene::DrawInstance floor;
		floor.Source = 30;
		floor.Mesh = card;
		floor.Frame = core::CFrame(
			core::Vector3{0.0f, -2.5f, 0.0f},
			glm::angleAxis(-std::numbers::pi_v<float> / 2, glm::vec3(1, 0, 0))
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
		view.Pipeline = device.Pipeline;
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
				(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			return CaptureHalf(renderer, OUTPUT, SIDE, SIDE);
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

	// A far world's floor beside its mouth takes the near world's light.
	void FarFloorLight(FixtureDevice &nearDevice, FixtureDevice &farDevice, core::Name pipeline) {
		INFO("a far world's floor beside its mouth takes the near world's light");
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
		const auto now = [&] {
			return PortalImageInbox::Time{} + (std::chrono::steady_clock::now() - started);
		};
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
				source.Issue(requests, demand.Request, demand.Binding, now()).Status ==
				PortalInboxStatus::Issued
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
				const glm::vec4 clip =
					inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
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
				  << " red room=" << redSum.r << "," << redSum.g << "," << redSum.b
				  << " blue room=" << blueSum.r << "," << blueSum.g << "," << blueSum.b << '\n';
		REQUIRE(floor > 50);
		// Without the light the far floor is the same grey in both renders (none
		// tinted); with it, all but the floor at the edge of the light's reach.
		CHECK(tinted * 10 >= floor * 6);
	}

	// The view through a mouth along its axis is upright.
	void Upright(WormholeDevice &device, const ShapeCase &shapeCase, uint64_t world) {
		INFO("the view through a mouth along its axis is upright");
		// Mouths A and B face +Z the same way. Beyond B, a green card above the
		// axis and a blue one below it; the eye looks through A along the axis,
		// so the green card must be drawn above the blue one.
		CAPTURE(shapeCase.Name);
		Renderer &renderer = device.Fixture.Render;
		const core::Name card = device.Card;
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
		view.World = world;
		view.WorldName = core::Name("wormhole.gpu.upright.world");
		view.Pipeline = device.Pipeline;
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
			(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		const auto image = CaptureHalf(renderer, OUTPUT, SIDE, SIDE);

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
		const auto [blueCount, blueRow] = meanRow([](const glm::vec4 &pixel) {
			return pixel.b > 2.0f * pixel.r && pixel.b > 2.0f * pixel.g;
		});
		std::cout << "wormhole upright " << shapeCase.Name << ": green=" << greenCount << " at row "
				  << greenRow << ", blue=" << blueCount << " at row " << blueRow << '\n';
		REQUIRE(greenCount > 10);
		REQUIRE(blueCount > 10);
		CHECK(greenRow < blueRow);
	}

	// A marched mouth's half-resolution exits are geometry alone, so a still
	// camera on a still mouth keeps last frame's instead of marching again,
	// whatever else moves, and the kept exits are the ones a march writes.
	// Read through the exit output, which reports each pixel's exit.
	void KeptExits(WormholeDevice &device) {
		INFO("a still camera on a still mouth keeps its exits");
		test_support::WormholeExitOutput.Arm();
		struct Reset {
			~Reset() {
				test_support::WormholeExitOutput.Disarm();
			}
		} reset;
		Renderer &renderer = device.Fixture.Render;
		const ShapeCase &shapeCase = CASES[1];
		REQUIRE(shapeCase.Shape == scene::WormholeShape::Disc);
		const core::Vector3 mouthB{200.0f, 0.0f, 0.0f};
		// A card beyond mouth B, moved between frames: its cube changes, the
		// exits do not.
		scene::DrawInstance card;
		card.Source = 70;
		card.Mesh = device.Card;
		card.Frame = core::CFrame(
			mouthB + core::Vector3{0.0f, 0.0f, 12.0f},
			glm::angleAxis(std::numbers::pi_v<float>, glm::vec3(0, 1, 0))
		);
		card.HalfExtent = {4.0f, 4.0f, 0.01f};
		card.Tint = {0.05f, 1.0f, 0.05f};
		card.CastShadow = false;
		SceneTarget target{EXTENT, EXTENT};
		View view;
		view.World = 4480;
		view.WorldName = core::Name("wormhole.gpu.kept-exits.world");
		view.Pipeline = device.Pipeline;
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.0f;
		view.Camera.NearPlane = 0.05f;
		view.Camera.FarPlane = 400.0f;
		view.Instances = std::span(&card, 1);
		view.OverrideLighting = true;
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

		const core::CFrame still = core::CFrame::LookAt({0.3f, 0.2f, -4.0f}, {0.0f, 0.0f, 0.0f});
		const core::CFrame moved = core::CFrame::LookAt({0.35f, 0.2f, -4.0f}, {0.0f, 0.0f, 0.0f});
		RenderCounterReader work(renderer);
		OverlayImage overlay;
		// One frame from `camera`: how many mouths kept their exits, and the
		// exit image.
		const auto frame = [&](const core::CFrame &camera) {
			view.CameraFrame = camera;
			work.Reset();
			(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			const uint64_t kept = work[RenderCounter::WormholeExitsKept];
			return std::pair{kept, CaptureHalf(renderer, OUTPUT, EXTENT, EXTENT)};
		};
		const auto [firstKept, marched] = frame(still);
		CHECK(firstKept == 0);
		const size_t lensed = size_t(std::count_if(marched.begin(), marched.end(), [](const glm::vec4 &exit) {
			return exit.x > -8.0f;
		}));
		REQUIRE(lensed > EXTENT * EXTENT / 20);

		card.Frame.Position = card.Frame.Position + core::Vector3{1.5f, 0.5f, 0.0f};
		const auto [stillKept, kept] = frame(still);
		CHECK(stillKept == 1);
		CHECK(std::memcmp(kept.data(), marched.data(), kept.size() * sizeof(glm::vec4)) == 0);

		const auto [movedKept, elsewhere] = frame(moved);
		CHECK(movedKept == 0);
		CHECK(std::memcmp(elsewhere.data(), marched.data(), elsewhere.size() * sizeof(glm::vec4)) != 0);
		const auto [backKept, back] = frame(still);
		CHECK(backKept == 0);
		CHECK(std::memcmp(back.data(), marched.data(), back.size() * sizeof(glm::vec4)) == 0);

		pair.FrameA = core::CFrame{core::Vector3{0.0f, 0.02f, 0.0f}};
		view.Lighting.Wormholes[0] = pair;
		CHECK(frame(still).first == 0);
		std::cout << "wormhole kept exits: lensed=" << lensed << '\n';
	}

	// A nearer mouth's ambient light leaves a farther mouth's lens alone and adds to its light.
	void OverlappingMouths(WormholeDevice &device) {
		INFO("a nearer mouth's ambient light leaves a farther mouth's lens alone");
		Renderer &renderer = device.Fixture.Render;
		const core::Name card = device.Card;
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
		view.World = 440;
		view.WorldName = core::Name("wormhole.gpu.overlap.world");
		view.Pipeline = device.Pipeline;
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
				(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			return CaptureHalf(renderer, OUTPUT, SIDE, SIDE);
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
		// Far-lens pixels outside the near lens that show the far red room, whose
		// straight ray ends on wall inside the near mouth's ambient sphere: that
		// light belongs to the wall, so it must not reach them. Lens pixels that
		// show the wall are left out, because the wall there is lit by both.
		size_t checked = 0;
		size_t same = 0;
		for (uint32_t y = 0; y < SIDE; ++y) {
			for (uint32_t x = 0; x < SIDE; ++x) {
				const glm::vec2 uv{(float(x) + 0.5f) / SIDE, (float(y) + 0.5f) / SIDE};
				const glm::vec4 clip =
					inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
				const glm::dvec3 ray = glm::normalize(glm::dvec3(clip) / double(clip.w) - origin);
				if (!hits(ray, farCentre, lens * 0.9) || hits(ray, nearCentre, lens * 1.3)) continue;
				const glm::dvec3 point = origin + ray * ((-3.5 - origin.z) / ray.z);
				if (glm::length(point - nearCentre) > AMBIENT_REACH * lens * 0.95) continue;
				const glm::vec3 before(alone[y * SIDE + x]);
				if (before.r < 2.0f * before.g) continue;
				++checked;
				const glm::vec3 after(both[y * SIDE + x]);
				same += glm::length(after - before) <= 1e-3f + 0.02f * glm::length(before) ? 1 : 0;
			}
		}
		std::cout << "wormhole overlap: checked=" << checked << " same=" << same << '\n';
		REQUIRE(checked > 10);
		CHECK(same == checked);

		// On the wall beside both lenses the two mouths' light adds up, so no
		// edge shows where one mouth's reach or bounds end on the other's light.
		const auto dark = render(0);
		std::swap(view.Lighting.Wormholes[0], view.Lighting.Wormholes[1]);
		const auto nearAlone = render(1);
		size_t shared = 0;
		size_t added = 0;
		for (uint32_t y = 0; y < SIDE; ++y) {
			for (uint32_t x = 0; x < SIDE; ++x) {
				const glm::vec2 uv{(float(x) + 0.5f) / SIDE, (float(y) + 0.5f) / SIDE};
				const glm::vec4 clip =
					inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
				const glm::dvec3 ray = glm::normalize(glm::dvec3(clip) / double(clip.w) - origin);
				if (hits(ray, farCentre, lens * 1.1) || hits(ray, nearCentre, lens * 1.1)) continue;
				const size_t pixel = y * SIDE + x;
				const glm::vec3 base(dark[pixel]);
				const glm::vec3 far = glm::vec3(alone[pixel]) - base;
				const glm::vec3 near = glm::vec3(nearAlone[pixel]) - base;
				if (far.r < 0.02f * base.r || near.r < 0.02f * base.r) continue;
				++shared;
				const glm::vec3 wanted = base + far + near;
				added += glm::length(glm::vec3(both[pixel]) - wanted) <= 0.01f * glm::length(wanted) ? 1 : 0;
			}
		}
		std::cout << "wormhole overlap: shared=" << shared << " added=" << added << '\n';
		REQUIRE(shared > 10);
		CHECK(added == shared);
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

	// A ball beyond a flat doorway is there for an eye a centimetre before the opening as it is for
	// one a centimetre past it, in one place and with the same world in it.
	void BallPastDoorway(WormholeDevice &device) {
		constexpr uint32_t SIDE = 256;
		const core::Vector3 far{200.0f, 0.0f, 0.0f};
		const core::Vector3 elsewhere{0.0f, 0.0f, 400.0f};
		std::vector<scene::DrawInstance> rows;
		const auto card = [&](core::Vector3 at, core::Color3 colour) {
			scene::DrawInstance row;
			row.Source = 10 + rows.size();
			row.Mesh = device.Card;
			row.Frame.Position = at;
			row.HalfExtent = {60.0f, 60.0f, 0.01f};
			row.Tint = colour;
			row.CastShadow = false;
			rows.push_back(row);
		};
		// Red behind the ball, green on the side it leads to, and blue behind the doorway itself.
		card(far + core::Vector3{0.0f, 0.0f, -20.0f}, {1.0f, 0.05f, 0.05f});
		card(elsewhere + core::Vector3{0.0f, 0.0f, -10.0f}, {0.05f, 1.0f, 0.05f});
		card({0.0f, 0.0f, -20.0f}, {0.05f, 0.05f, 1.0f});
		SceneTarget target{SIDE, SIDE};
		View view;
		view.World = 4470;
		view.WorldName = core::Name("wormhole.gpu.ball-past-door.world");
		view.Pipeline = device.Pipeline;
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.0f;
		view.Camera.NearPlane = 0.02f;
		view.Camera.FarPlane = 400.0f;
		view.Instances = std::span(rows);
		view.OverrideLighting = true;
		view.Lighting.Ambient = {1.0f, 1.0f, 1.0f};
		scene::WormholeState door;
		door.FrameB = core::CFrame{far};
		door.EntityA = 1;
		door.EntityB = 2;
		door.Shape = scene::WormholeShape::Box;
		door.Size = {2.0f, 2.0f, 0.05f};
		door.Depth = 0.001f;
		door.Softness = 0.0f;
		scene::WormholeState ball;
		ball.FrameA = core::CFrame{far + core::Vector3{0.6f, 0.3f, -7.0f}};
		ball.FrameB = core::CFrame{elsewhere};
		ball.EntityA = 3;
		ball.EntityB = 4;
		ball.Size = {1.0f, 1.0f, 1.0f};
		ball.Depth = 0.25f;
		ball.Softness = 0.1f;
		view.Lighting.Wormholes[0] = door;
		view.Lighting.Wormholes[1] = ball;
		view.Lighting.WormholeCount = 2;
		const auto render = [&](core::Vector3 eye) {
			view.CameraFrame = core::CFrame{eye};
			OverlayImage overlay;
			for (int frame = 0; frame < 6; ++frame) {
				view.Damage.Scene = true;
				(void)device.Fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			}
			return CaptureHalf(device.Fixture.Render, OUTPUT, SIDE, SIDE);
		};
		const auto before = render({0.0f, 0.0f, 0.01f});
		const auto after = render(far + core::Vector3{0.0f, 0.0f, -0.01f});
		size_t inBall = 0, missing = 0, apart = 0;
		for (size_t pixel = 0; pixel < after.size(); ++pixel) {
			const bool green = after[pixel].g > 2.0f * after[pixel].r;
			inBall += green ? 1 : 0;
			missing += green && !(before[pixel].g > 2.0f * before[pixel].r) ? 1 : 0;
			const glm::vec3 off = glm::abs(glm::vec3(before[pixel]) - glm::vec3(after[pixel]));
			apart += std::max({off.r, off.g, off.b}) > 0.05f ? 1 : 0;
		}
		std::cout << "wormhole ball past a doorway: in-ball=" << inBall << " missing=" << missing
				  << " apart=" << apart << '\n';
		REQUIRE(inBall > 1000);
		// The two centimetres between the eyes move its edge by less than a pixel.
		CHECK(missing <= inBall / 20);
		CHECK(apart <= inBall / 5);
	}

	// Another ball stands in what a ball shows, and an eye that is inside a ball sees it as one that
	// has just come out does.
	void BallsSeenByBalls(WormholeDevice &device) {
		constexpr uint32_t SIDE = 256;
		const core::Vector3 elsewhere{0.0f, 0.0f, 400.0f};
		const core::Vector3 mouthA{0.0f, 0.0f, 0.0f}, mouthB{8.0f, 0.0f, -14.0f}, green{8.5f, 0.0f, -26.0f};
		std::vector<scene::DrawInstance> rows;
		for (const bool there : {false, true}) {
			scene::DrawInstance row;
			row.Source = 10 + rows.size();
			row.Mesh = device.Card;
			row.Frame.Position =
				there ? elsewhere + core::Vector3{0.0f, 0.0f, -10.0f} : core::Vector3{0.0f, 0.0f, -45.0f};
			row.HalfExtent = {90.0f, 90.0f, 0.01f};
			row.Tint = there ? core::Color3{0.05f, 1.0f, 0.05f} : core::Color3{1.0f, 0.05f, 0.05f};
			row.CastShadow = false;
			rows.push_back(row);
		}
		SceneTarget target{SIDE, SIDE};
		View view;
		view.World = 4471;
		view.WorldName = core::Name("wormhole.gpu.balls.world");
		view.Pipeline = device.Pipeline;
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.0f;
		view.Camera.NearPlane = 0.02f;
		view.Camera.FarPlane = 400.0f;
		view.Instances = std::span(rows);
		view.OverrideLighting = true;
		view.Lighting.Ambient = {1.0f, 1.0f, 1.0f};
		const auto pairOf = [](core::Vector3 from, core::Vector3 to, uint64_t entity) {
			scene::WormholeState pair;
			pair.FrameA = core::CFrame{from};
			pair.FrameB = core::CFrame{to};
			pair.EntityA = entity;
			pair.EntityB = entity + 1;
			pair.Size = {1.0f, 1.0f, 1.0f};
			pair.Depth = 0.25f;
			pair.Softness = 0.1f;
			return pair;
		};
		view.Lighting.Wormholes[0] = pairOf(mouthA, mouthB, 1);
		view.Lighting.Wormholes[1] = pairOf(green, elsewhere, 3);
		// Large, for the first ball shows it many times smaller.
		view.Lighting.Wormholes[1].Size = {2.5f, 2.5f, 2.5f};
		// Green pixels within `within` pixels of the middle.
		const auto count = [&](core::Vector3 eye, size_t pairs, float within) {
			view.CameraFrame = core::CFrame{eye};
			view.Lighting.WormholeCount = pairs;
			OverlayImage overlay;
			for (int frame = 0; frame < 10; ++frame) {
				view.Damage.Scene = true;
				(void)device.Fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			}
			const auto picture = CaptureHalf(device.Fixture.Render, OUTPUT, SIDE, SIDE);
			size_t found = 0;
			for (uint32_t y = 0; y < SIDE; ++y)
				for (uint32_t x = 0; x < SIDE; ++x) {
					const glm::vec4 &pixel = picture[size_t(y) * SIDE + x];
					const float away = glm::length(glm::vec2(x, y) + 0.5f - 0.5f * float(SIDE));
					found += away < within && pixel.g > 2.0f * pixel.r ? 1 : 0;
				}
			return found;
		};
		// Straight into the first ball, whose image reaches some 50 pixels to either side.
		const size_t none = count({0.0f, 0.0f, 4.5f}, 1, 40.0f);
		const size_t beyond = count({0.0f, 0.0f, 4.5f}, 2, 40.0f);
		// From the green ball's side of the second mouth, inside its lens and out of it.
		const auto lens = float(wormhole::DefaultLensRadius(
			wormhole::Sanitized(
				{.Kind = wormhole::ShapeKind::Sphere, .Size = {1.0, 1.0, 1.0}, .Depth = 0.25, .Softness = 0.1}
			)
		));
		const size_t inside = count(mouthB + core::Vector3{0.0f, 0.0f, -0.9f * lens}, 2, 1e6f);
		const size_t outside = count(mouthB + core::Vector3{0.0f, 0.0f, -1.02f * lens}, 2, 1e6f);
		std::cout << "wormhole balls seen by balls: none=" << none << " beyond=" << beyond
				  << " inside=" << inside << " outside=" << outside << '\n';
		CHECK(none == 0);
		CHECK(beyond > 20);
		REQUIRE(outside > 500);
		CHECK(inside > outside * 4 / 5);
		CHECK(inside < outside * 6 / 5);
	}

	// The no-seam gate (docs/system-plans/wormholes.md, Acceptance): a square
	// doorway with a 1 mm throat against one continuous room. A striped floor
	// runs up to mouth A on side A and on from mouth B on side B; the reference
	// is the same floor unbroken. Seen through the opening, every row of the
	// floor must be where the reference has it: a gap row (a floor band missing
	// at the doorway) or a duplicate row (one drawn on both sides) shifts every
	// band transition past it.
	// A square doorway with a 1 mm throat shows the far floor with no gap or duplicate row.
	void DoorwaySeam(WormholeDevice &device, uint32_t WIDTH, uint32_t HEIGHT, uint64_t world) {
		INFO("a square doorway with a 1 mm throat shows the far floor with no gap or duplicate row");
		CAPTURE(WIDTH, HEIGHT);
		Renderer &renderer = device.Fixture.Render;
		const core::Name card = device.Card;
		const core::Name block = device.Box;
		constexpr float STRIPE = 0.25f;
		constexpr int STRIPES = 48;
		const core::Vector3 far{200.0f, 0.0f, 0.0f};
		// Floor stripes from z = `from` toward -Z (sign -1) or +Z (sign +1), with
		// the colour of the stripe's global index so both halves keep one phase.
		const auto floor =
			[&](std::vector<scene::DrawInstance> &out, core::Vector3 offset, int first, int last) {
				for (int index = first; index < last; ++index) {
					scene::DrawInstance stripe;
					stripe.Source = 100 + out.size();
					stripe.Mesh = block;
					stripe.Frame =
						core::CFrame(offset + core::Vector3{0.0f, -0.05f, (float(index) + 0.5f) * STRIPE});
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
		view.World = world;
		view.WorldName = core::Name("wormhole.gpu.noseam.world");
		view.Pipeline = device.Pipeline;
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

		// The eye walks the last steps to the gate view at 1.5 studs a second and
		// 30 frames a second, so the image measured is the one a walking player
		// sees on arrival, with cubes refreshed per frame.
		const core::CFrame gate = view.CameraFrame;
		const core::Vector3 back = gate.LookVector() * -0.05f;
		const auto render = [&](std::vector<scene::DrawInstance> &instances, size_t mouths) {
			view.Instances = std::span(instances);
			view.Lighting.WormholeCount = mouths;
			OverlayImage overlay;
			for (int left = 5; left >= 0; --left) {
				view.CameraFrame = core::CFrame(gate.Position + back * float(left), gate.Rotation());
				view.Damage.Scene = true;
				(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			}
			return CaptureHalf(renderer, OUTPUT, WIDTH, HEIGHT);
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
				const glm::vec4 clip =
					inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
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
		std::cout << "wormhole no seam " << WIDTH << "x" << HEIGHT << ": seam pixels=" << seam
				  << " gap=" << gaps << " duplicate=" << duplicates << " opening pixels=" << opening
				  << " matching the reference=" << openingSame << '\n';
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
	// A side wall running out from a wide doorway's edge keeps straight stripes.
	void GrazingWall(WormholeDevice &device) {
		INFO("a side wall running out from a wide doorway's edge keeps straight stripes");
		Renderer &renderer = device.Fixture.Render;
		const core::Name block = device.Box;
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
		view.Pipeline = device.Pipeline;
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
				(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			return CaptureHalf(renderer, OUTPUT, SIDE, SIDE);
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
				const glm::vec4 clip =
					inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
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

	// A pillar stands in front of a far wall behind a wide doorway, and the eye
	// looks through from off to one side, so it sees wall and pillar sides that
	// the mouth's centre cannot. A picture taken from the centre has nothing to
	// show there and draws streaks (WormholeDoors' gardens). The streak pixels are
	// those inside the opening, clear of every colour edge of the unbroken room,
	// that do not show what the room shows there.
	// A pillar in front of a far wall leaves no streaks through a doorway.
	void PillarStreaks(WormholeDevice &device) {
		INFO("a pillar in front of a far wall leaves no streaks through a doorway");
		Renderer &renderer = device.Fixture.Render;
		const core::Name block = device.Box;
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
		view.World = 442;
		view.WorldName = core::Name("wormhole.gpu.pillar.world");
		view.Pipeline = device.Pipeline;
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
				(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			return CaptureHalf(renderer, OUTPUT, SIDE, SIDE);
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
				const glm::vec4 clip =
					inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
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
		CHECK(streaks == 0);
	}

	// Parallax through a doorway seen from above: the WormholeDoors hub's view of
	// its triangle door, onto a garden floor 60 m across. Every ray through the
	// opening falls to that floor, farther along its line than the cube saw
	// straight down it, so the first
	// estimate lands short of the hit. A search that stops there reads the sky
	// above the floor and draws black rows across the opening.
	// A doorway seen from above shows the far floor in every row.
	void DoorwayFromAbove(WormholeDevice &device) {
		INFO("a doorway seen from above shows the far floor in every row");
		Renderer &renderer = device.Fixture.Render;
		const core::Name block = device.Box;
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
		view.Pipeline = device.Pipeline;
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
			(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		const auto image = CaptureHalf(renderer, OUTPUT, SIDE, SIDE);

		const glm::mat4 inverse =
			glm::inverse(scene::ResolveCamera(view.CameraFrame, view.Camera, 1.0f).ViewProjection);
		size_t opening = 0;
		size_t floorSeen = 0;
		for (uint32_t y = 0; y < SIDE; ++y) {
			for (uint32_t x = 0; x < SIDE; ++x) {
				const glm::vec2 uv{(float(x) + 0.5f) / SIDE, (float(y) + 0.5f) / SIDE};
				const glm::vec4 clip =
					inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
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

	// A body in front of a doorway, inside the lens sphere, stays in front of the view through it.
	void BodyInFront(WormholeDevice &device) {
		INFO("a body in front of a doorway, inside the lens sphere, stays in front of the view through it");
		// The lens sphere around a 6 by 7 doorway bulges far in front of the
		// opening, but a thin mouth bends a ray only near its surface: a body
		// standing 1.5 studs in front of the doorway must not be painted over.
		Renderer &renderer = device.Fixture.Render;
		const core::Name block = device.Box;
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
		view.World = 446;
		view.WorldName = core::Name("wormhole.gpu.blocker.world");
		view.Pipeline = device.Pipeline;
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
			(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		const auto image = CaptureHalf(renderer, OUTPUT, SIDE, SIDE);

		const glm::mat4 inverse =
			glm::inverse(scene::ResolveCamera(view.CameraFrame, view.Camera, 1.0f).ViewProjection);
		size_t blocked = 0;
		size_t red = 0;
		for (uint32_t y = 0; y < SIDE; ++y) {
			for (uint32_t x = 0; x < SIDE; ++x) {
				const glm::vec2 uv{(float(x) + 0.5f) / SIDE, (float(y) + 0.5f) / SIDE};
				const glm::vec4 clip =
					inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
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

	// A body standing in a doorway's far mouth shows through it at its own size.
	void BodyInFarMouth(WormholeDevice &device) {
		INFO("a body standing in a doorway's far mouth shows through it at its own size");
		Renderer &renderer = device.Fixture.Render;
		const core::Name card = device.Card;

		// A green body a third of a stud past mouth B, nearly on the cube's
		// centre, in front of a grey wall. Through mouth A the eye should see
		// exactly what it sees with the same scene moved to A and no doorway. So
		// too when the body is still on its way out, half of it behind mouth B.
		const auto scene = [&](float x, bool leaving) {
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
			if (leaving)
				rows[1].Frame =
					core::CFrame{core::Vector3{x, 0.0f, 0.0f}} * core::CFrame::Angles(0.0f, -1.2f, 0.0f);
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
		view.World = 447;
		view.WorldName = core::Name("wormhole.gpu.doorway-body.world");
		view.Pipeline = device.Pipeline;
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

		const auto greenOf = [&](float x, size_t pairs, bool leaving) {
			const auto rows = scene(x, leaving);
			view.Instances = std::span(rows);
			view.Lighting.Wormholes[0] = pair;
			view.Lighting.WormholeCount = pairs;
			view.Damage.Scene = true;
			OverlayImage overlay;
			for (int frame = 0; frame < 4; ++frame)
				(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			const auto pixels = CaptureHalf(renderer, OUTPUT, SIDE, SIDE);
			std::vector<uint8_t> green(pixels.size());
			for (size_t index = 0; index < pixels.size(); ++index)
				green[index] =
					pixels[index].g > 2.0f * pixels[index].r && pixels[index].g > 2.0f * pixels[index].b;
			return green;
		};
		for (const bool leaving : {false, true}) {
			CAPTURE(leaving);
			const std::vector<uint8_t> direct = greenOf(0.0f, 0, leaving);
			const std::vector<uint8_t> through = greenOf(1000.0f, 1, leaving);
			size_t seen = 0;
			size_t differ = 0;
			for (size_t index = 0; index < direct.size(); ++index) {
				seen += direct[index];
				differ += direct[index] != through[index] ? 1 : 0;
			}
			std::cout << "wormhole doorway body: leaving=" << leaving << " direct=" << seen
					  << " differ=" << differ << '\n';
			REQUIRE(seen > 500);
			// Drawn from the eye through the doorway it lines up but for a few
			// edge pixels.
			CHECK(differ * 50 <= seen);
		}
	}

	// A part halfway through a doorway shows whole from both mouths.
	void PartHalfwayThrough(WormholeDevice &device) {
		INFO("a part halfway through a doorway shows whole from both mouths");
		Renderer &renderer = device.Fixture.Render;
		const core::Name card = device.Card;

		// A green part seen at an angle, as two crossed cards that poke out of
		// both faces of the opening, in front of a grey wall. With the part in
		// mouth A (seen directly) or in mouth B (its twin seen at A), the eye
		// should see what it sees with no doorway.
		const auto scene = [&](float x) {
			std::array<scene::DrawInstance, 3> rows{};
			rows[0].Source = 10;
			rows[0].Mesh = card;
			rows[0].Frame = core::CFrame(core::Vector3{0.0f, 0.0f, -20.0f});
			rows[0].HalfExtent = {40.0f, 40.0f, 0.01f};
			rows[0].Tint = {0.5f, 0.5f, 0.5f};
			rows[0].EmissiveTint = {0.5f, 0.5f, 0.5f};
			rows[0].EmissiveStrength = 1.0f;
			rows[0].CastShadow = false;
			rows[1].Source = 11;
			rows[1].Mesh = card;
			rows[1].Frame =
				core::CFrame{core::Vector3{x, 0.0f, 0.0f}} * core::CFrame::Angles(0.0f, -1.2f, 0.0f);
			rows[1].HalfExtent = {0.8f, 1.0f, 0.01f};
			rows[1].Tint = {0.05f, 1.0f, 0.05f};
			rows[1].EmissiveTint = {0.05f, 1.0f, 0.05f};
			rows[1].EmissiveStrength = 1.0f;
			rows[1].CastShadow = false;
			rows[2] = rows[1];
			rows[2].Source = 12;
			rows[2].Frame =
				core::CFrame{core::Vector3{x, 0.0f, 0.0f}} * core::CFrame::Angles(-1.2f, 0.0f, 0.0f);
			return rows;
		};
		constexpr uint32_t SIDE = 128;
		SceneTarget target{SIDE, SIDE};
		View view;
		view.World = 448;
		view.WorldName = core::Name("wormhole.gpu.doorway-halfway.world");
		view.Pipeline = device.Pipeline;
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 0.5f;
		view.Camera.NearPlane = 0.05f;
		view.Camera.FarPlane = 1000.0f;
		view.OverrideLighting = true;
		view.CameraFrame = core::CFrame::LookAt({2.0f, 1.5f, 7.0f}, {0.0f, 0.0f, 0.0f});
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
				(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			const auto pixels = CaptureHalf(renderer, OUTPUT, SIDE, SIDE);
			std::vector<uint8_t> green(pixels.size());
			for (size_t index = 0; index < pixels.size(); ++index)
				green[index] =
					pixels[index].g > 2.0f * pixels[index].r && pixels[index].g > 2.0f * pixels[index].b;
			return green;
		};
		const std::vector<uint8_t> direct = greenOf(0.0f, 0);
		for (const float at : {0.0f, 1000.0f}) {
			CAPTURE(at);
			const std::vector<uint8_t> through = greenOf(at, 1);
			size_t seen = 0;
			size_t differ = 0;
			for (size_t index = 0; index < direct.size(); ++index) {
				seen += direct[index];
				differ += direct[index] != through[index] ? 1 : 0;
			}
			std::cout << "wormhole doorway halfway: at=" << at << " direct=" << seen << " differ=" << differ
					  << '\n';
			REQUIRE(seen > 300);
			CHECK(differ * 50 <= seen);
		}
	}

	// Glass beside a doorway's far mouth blends over the bodies and the cube in depth order.
	void GlassBesideFarMouth(WormholeDevice &device) {
		INFO("glass beside a doorway's far mouth blends over the bodies and the cube in depth order");
		Renderer &renderer = device.Fixture.Render;
		const core::Name card = device.Card;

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
		view.Pipeline = device.Pipeline;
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
				(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			return CaptureHalf(renderer, OUTPUT, SIDE, SIDE);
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
				const glm::vec4 clip =
					inverse * glm::vec4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 0.5f, 1.0f);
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
}

TEST_CASE("the wormhole shader matches the CPU library per pixel", "[render][gpu][wormhole][.]") {
	test_support::WormholeExitOutput.Arm();
	test_support::WormholeSynchronousBake.Arm();
	struct Reset {
		~Reset() {
			test_support::WormholeExitOutput.Disarm();
			test_support::WormholeSynchronousBake.Disarm();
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
	// The mouths as they are, then each with the longest throat there is.
	std::vector<ShapeCase> shapes(CASES.begin(), CASES.end());
	for (ShapeCase shape : CASES) {
		shape.Depth = float(wormhole::MAXIMUM_DEPTH);
		shapes.push_back(shape);
	}
	for (const ShapeCase &shape : shapes) {
		const bool longest = shape.Depth == float(wormhole::MAXIMUM_DEPTH);
		const wormhole::WormholeShape library = LibraryShapeOf(shape);
		// The table of a long throat takes seconds to bake, here and in the renderer, so the
		// two bakes run side by side.
		BakedTable table;
		if (library.Kind == wormhole::ShapeKind::Sphere)
			table = std::async(std::launch::async, [library] {
				return wormhole::BakeLensTable(library, wormhole::DefaultLensRadius(library), 256, 256);
			});
		for (const auto &[eyeName, eye] : eyes) {
			const Parity parity = Measure(fixture.Render, view, shape, eye, table);
			std::cout << "wormhole parity " << shape.Name << (longest ? " longest " : " ") << eyeName
					  << ": lensed=" << parity.Lensed << " compared=" << parity.Compared
					  << " side-mismatches=" << parity.SideMismatches << " lost=" << parity.Lost
					  << " ill-conditioned=" << parity.IllConditioned << " off=" << parity.Off
					  << " mean-deg=" << parity.Mean << " raw-mean-deg=" << parity.RawMean
					  << " worst-deg=" << parity.Worst << '\n';
			INFO(shape.Name << " " << eyeName << " depth " << shape.Depth);
			CHECK(parity.Compared > parity.Lensed / 2);
			CHECK(parity.Mean < 0.02);
			// A ray winds many times round a long throat, so float error grows
			// and a few of its neighbours part.
			CHECK(parity.Off <= 1 + parity.Compared / 200);
			// Chaotic rays are a thin set: the photon ring and the sharp edges.
			// The torus measures up to 1.2 percent and every other mouth under 0.2.
			// With the longest throat the torus measures 8.3 and the cylinder 4.6. One more is
			// allowed where a mouth covers few pixels.
			CHECK(parity.IllConditioned <= 1 + parity.Lensed * (longest ? 12 : 2) / 100);
			// Nearly every ray gets through, however long the throat. One is allowed where a
			// mouth covers few pixels.
			CHECK(parity.Lost <= 1 + parity.Lensed * (longest ? 8 : 1) / 100);
			// Side choice flips only on the critical rim, a pixel ring at most.
			CHECK(parity.SideMismatches <= parity.Lensed / 50 + 2);
		}
	}
}

// The far-world scenes share a near and a far device, so each compiles its
// pipelines and bakes the sphere's lens table once.
TEST_CASE(
	"a far world seen through a mouth lands the right way up and takes the near light",
	"[render][gpu][wormhole][.]"
) {
	FixtureDevice nearDevice;
	FixtureDevice farDevice;
	nearDevice.Initialise();
	farDevice.Initialise();
	const core::Name pipeline("wormhole.gpu.far");
	InstallPipeline(nearDevice.Render, pipeline);
	FarCubeFaces(nearDevice, farDevice, pipeline);
	FarFloorLight(nearDevice, farDevice, pipeline);
}

// Every scene draws the same sphere on one device, so its lens table is baked
// once. Each is its own renderer world, so no cube or exit carries over.
TEST_CASE(
	"a sphere mouth shows, places and lights what is beyond it in every scene", "[render][gpu][wormhole][.]"
) {
	WormholeDevice device;
	SkyAndGlass(device);
	Parallax(device);
	AmbientLight(device);
	AmbientLightSide(device);
	LightThroughMouth(device);
	OverlappingMouths(device);
}

// Every shape seen along its axis, then the doorways, on one device. The
// doorway walk runs at a square and a wide size.
TEST_CASE("a doorway shows the far side where an unbroken room has it", "[render][gpu][wormhole][.]") {
	WormholeDevice device;
	uint64_t world = 4390;
	for (const ShapeCase &shape : CASES)
		// A torus is crossed through its tube, so its axis sees no far side.
		if (shape.Shape != scene::WormholeShape::Torus) Upright(device, shape, ++world);
	for (const auto &[width, height] : {std::pair{512u, 512u}, std::pair{640u, 360u}})
		DoorwaySeam(device, width, height, ++world);
	BallPastDoorway(device);
	BallsSeenByBalls(device);
	GrazingWall(device);
	PillarStreaks(device);
	DoorwayFromAbove(device);
	BodyInFront(device);
	BodyInFarMouth(device);
	PartHalfwayThrough(device);
	GlassBesideFarMouth(device);
}

TEST_CASE("a still camera on a still marched mouth keeps its exits", "[render][gpu][wormhole][.]") {
	WormholeDevice device;
	KeptExits(device);
}

// Every ray of a flat camera starts at its own place on the near plane, so a mouth is as large on
// the picture from ten metres as from a hundred and shows the same far wall.
TEST_CASE("a mouth is as large and shows the same however far a flat camera stands", "[render][gpu]") {
	WormholeDevice device;
	Renderer &renderer = device.Fixture.Render;
	constexpr uint32_t SIDE = 64;
	constexpr float ACROSS = 12.0f;
	const core::Vector3 mouthB{200.0f, 0.0f, 0.0f};
	// Grey behind the near mouth, green all round the far one.
	std::array<scene::DrawInstance, 2> rows{};
	for (size_t row = 0; row < rows.size(); ++row) {
		rows[row].Source = 10 + row;
		rows[row].CastShadow = false;
	}
	rows[0].Mesh = device.Card;
	rows[0].Frame.Position = {0.0f, 0.0f, -20.0f};
	rows[0].HalfExtent = {60.0f, 60.0f, 0.01f};
	rows[0].Tint = {0.5f, 0.5f, 0.5f};
	rows[1].Mesh = device.Card;
	rows[1].Frame.Position = mouthB + core::Vector3{0.0f, 0.0f, -10.0f};
	rows[1].HalfExtent = {80.0f, 80.0f, 0.01f};
	rows[1].Tint = {0.05f, 1.0f, 0.05f};
	SceneTarget target{SIDE, SIDE};
	View view;
	view.World = 4490;
	view.WorldName = core::Name("wormhole.gpu.flat.world");
	view.Pipeline = device.Pipeline;
	view.Target = &target;
	view.Camera.Projection = scene::CameraProjection::Orthographic;
	view.Camera.OrthographicSize = ACROSS;
	view.Camera.NearPlane = 0.05f;
	view.Camera.FarPlane = 400.0f;
	view.Instances = std::span(rows);
	view.OverrideLighting = true;
	view.Lighting.Ambient = {1.0f, 1.0f, 1.0f};
	scene::WormholeState pair;
	pair.FrameB = core::CFrame{mouthB};
	pair.EntityA = 1;
	pair.EntityB = 2;
	pair.Size = {1.0f, 1.0f, 1.0f};
	pair.Depth = 0.25f;
	pair.Softness = 0.1f;
	view.Lighting.Wormholes[0] = pair;
	const auto render = [&](float away, bool mouth) {
		view.CameraFrame = core::CFrame::LookAt({0.0f, 0.0f, away}, {0.0f, 0.0f, 0.0f});
		view.Lighting.WormholeCount = mouth ? 1 : 0;
		view.Damage.Scene = true;
		OverlayImage overlay;
		for (int frame = 0; frame < 3; ++frame)
			(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		return CaptureHalf(renderer, OUTPUT, SIDE, SIDE);
	};
	const wormhole::WormholeShape shape = wormhole::Sanitized(
		{.Kind = wormhole::ShapeKind::Sphere, .Size = {1.0, 1.0, 1.0}, .Depth = 0.25, .Softness = 0.1}
	);
	const double lens = wormhole::DefaultLensRadius(shape);
	REQUIRE(lens < ACROSS / 2);
	// Which pixels see the green wall, by the CPU's own march of a ray that starts beside the lens.
	std::vector<uint8_t> green(size_t(SIDE) * SIDE);
	size_t expected = 0;
	const wormhole::Double3 reflection = wormhole::ChartReflection(shape.Kind);
	for (uint32_t y = 0; y < SIDE; ++y)
		for (uint32_t x = 0; x < SIDE; ++x) {
			const double metres = double(ACROSS) / SIDE;
			const wormhole::MarchExit exit = wormhole::March(
				shape,
				lens,
				{wormhole::MouthSide::A,
				 {(x + 0.5 - SIDE / 2.0) * metres, (SIDE / 2.0 - y - 0.5) * metres, 10.0},
				 {0.0, 0.0, -1.0}},
				wormhole::ReferenceSettings(shape)
			);
			if (exit.Lost || exit.Side != wormhole::MouthSide::B) continue;
			const double heading = reflection.Z * exit.Direction.Z;
			const double t = heading < -1e-6 ? (-10.0 - reflection.Z * exit.Position.Z) / heading : -1.0;
			if (t < 0.0 || std::abs(exit.Position.X + exit.Direction.X * t) > 80.0 ||
				std::abs(exit.Position.Y + exit.Direction.Y * t) > 80.0)
				continue;
			green[size_t(y) * SIDE + x] = 1, ++expected;
		}
	REQUIRE(expected > 20);
	std::vector<glm::vec4> first;
	for (const float away : {10.0f, 40.0f, 100.0f}) {
		INFO(away << " metres away");
		const auto bare = render(away, false), seen = render(away, true);
		if (first.empty()) first = seen;
		size_t through = 0, wrong = 0, outside = 0, apart = 0;
		for (uint32_t y = 0; y < SIDE; ++y)
			for (uint32_t x = 0; x < SIDE; ++x) {
				const size_t at = size_t(y) * SIDE + x;
				const double metre = double(SIDE) / double(ACROSS);
				const double off = std::hypot(x + 0.5 - SIDE / 2.0, y + 0.5 - SIDE / 2.0) / metre;
				through += Green(seen[at]);
				wrong += Green(seen[at]) != (green[at] != 0);
				outside += off > lens + 2 / metre && glm::length(seen[at] - bare[at]) > 0.02f;
				apart += glm::length(glm::vec3(seen[at] - first[at])) > 0.1f;
			}
		INFO(
			through << " pixels through the mouth of " << expected << ", " << wrong << " of them wrong, "
					<< outside << " changed beside it, " << apart << " apart"
		);
		// The ring where one sees past the edge of the wall is a pixel wide.
		CHECK(wrong <= expected / 4);
		CHECK(outside == 0);
		CHECK(apart < 20);
	}
}
