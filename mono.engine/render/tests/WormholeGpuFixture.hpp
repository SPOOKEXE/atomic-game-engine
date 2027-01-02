#pragma once

// What the wormhole GPU cases share: a device with a test pipeline whose
// `wormholed` image is read back as floats, the shapes they draw, and a world
// whose real mouth pair carries the eye the way Studio and the client do. Used
// by `WormholeGpu.cpp` and the wormhole suites under `e2e/`.

#include "RenderFixture.hpp"
#include "RendererTestHooks.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/View.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/wormhole/LensTable.hpp>
#include <engine/wormhole/March.hpp>
#include <engine/wormhole/Traverse.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtx/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace engine::render::test {

	inline constexpr uint32_t EXTENT = 96;
	inline const core::Name OUTPUT("wormholed");

	struct ShapeCase {
		const char *Name;
		scene::WormholeShape Shape;
		core::Vector3 Size;
		float Depth;
		float Squash;
		float Softness;
	};

	// One case per shape, each thin or squashed somewhere so the rim bends.
	inline constexpr std::array CASES{
		ShapeCase{"sphere", scene::WormholeShape::Sphere, {1.0f, 1.0f, 1.0f}, 0.25f, 1.0f, 0.2f},
		ShapeCase{"disc", scene::WormholeShape::Disc, {1.0f, 1.0f, 0.08f}, 0.3f, 1.0f, 0.1f},
		ShapeCase{"box", scene::WormholeShape::Box, {1.0f, 0.8f, 0.08f}, 0.3f, 1.0f, 0.1f},
		ShapeCase{"prism", scene::WormholeShape::Prism, {1.2f, 1.0f, 0.08f}, 0.3f, 1.0f, 0.1f},
		ShapeCase{"torus", scene::WormholeShape::Torus, {1.0f, 0.35f, 1.0f}, 0.4f, 1.0f, 0.1f},
		ShapeCase{"cylinder", scene::WormholeShape::Cylinder, {0.8f, 1.0f, 0.6f}, 0.4f, 0.7f, 0.15f},
		// The Studio numbers that showed a black sliver, a dotted lens outline
		// and throat speckle; its softness resolves to 0.5.
		ShapeCase{"studio-disc", scene::WormholeShape::Disc, {1.0f, 1.0f, 1.0f}, 1.03f, 0.63f, 0.905f},
	};

	inline void InstallPipeline(Renderer &renderer, core::Name pipeline) {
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
	inline std::vector<glm::vec4>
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

	inline wormhole::WormholeShape LibraryShapeOf(const ShapeCase &shape) {
		const auto floored = [](float length) { return std::max(double(length), wormhole::MINIMUM_LENGTH); };
		return {
			.Kind = static_cast<wormhole::ShapeKind>(shape.Shape),
			.Size = {floored(shape.Size.X), floored(shape.Size.Y), floored(shape.Size.Z)},
			.Depth = floored(shape.Depth),
			.Squash = shape.Squash,
			.Softness = shape.Softness,
		};
	}

	// A unit card mesh facing +Z, for the phase 7 cases.
	inline core::Name AddCard(FixtureDevice &fixture, const char *name) {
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

	inline bool Green(const glm::vec4 &pixel) {
		return pixel.g > 2.0f * pixel.r && pixel.g > 2.0f * pixel.b;
	}

	// A box mesh from -1 to 1 on each axis, faces outward.
	inline core::Name AddBox(FixtureDevice &fixture, const char *name) {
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

	// The most one frame-to-frame change may exceed the larger of its two
	// neighbours by. A route switch that pops changes the picture in one
	// frame and not the next: an exit that skipped the sphere's half-turn
	// roll measured 11x, smooth flights through every shape stay under 1.2.
	inline constexpr double FLIGHT_POP_RATIO = 4.0;
	// Added to the neighbours at 60 FPS, so frames that barely change (a far
	// wall sliding a few texels) are not divisors that turn noise into a pop.
	inline constexpr double FLIGHT_POP_FLOOR = 0.005;

	// One headless device with the test pipeline, a card and a box mesh,
	// shared by every scene a GPU case draws so the device starts once.
	struct WormholeDevice {
		FixtureDevice Fixture;
		const core::Name Pipeline{"wormhole.gpu"};
		core::Name Card;
		core::Name Box;

		WormholeDevice() {
			Fixture.Initialise();
			InstallPipeline(Fixture.Render, Pipeline);
			Card = AddCard(Fixture, "wormhole.gpu.card");
			Box = AddBox(Fixture, "wormhole.gpu.box");
		}
	};

	// Where a ray through a mouth ends in the room beyond: the mouth it left by, 0 for A,
	// the point on the room's wall from that mouth, and the wall's axis.
	struct Landing {
		int Mouth = 0;
		glm::dvec3 At{0.0};
		int Wall = 0;
	};

	// A world holding a real mouth pair (A at the origin facing +Z, B 200 m
	// along X), so the eye is carried by `physics` and the renderer is handed
	// the pairs and eye state `scene::LightingOf` resolves, as Studio and the
	// client do. The drawn scene is a closed room of cards around each mouth,
	// plus whatever the test adds. `world` names the renderer's world, so
	// flights sharing a device keep their caches apart.
	struct CarriedFlight {
		WormholeDevice &Device;
		Renderer &Gpu;
		ecs::Store World{"wormhole.gpu.carried"};
		ecs::Entity A;
		ecs::Entity B;
		std::vector<scene::DrawInstance> Instances;
		SceneTarget Target{64, 64};
		View Frame;
		static constexpr uint32_t SIDE = 64;

		CarriedFlight(WormholeDevice &device, const ShapeCase &shape, uint64_t world)
			: Device(device), Gpu(device.Fixture.Render) {
			test_support::WormholeSynchronousBake.Arm();
			const core::Name card = device.Card;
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
			Frame.World = world;
			Frame.WorldName = core::Name("wormhole.gpu.carried.world");
			Frame.Pipeline = device.Pipeline;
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
			test_support::WormholeSynchronousBake.Disarm();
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
			tile.Mesh = Device.Card;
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

		// Whether a pixel is of the tile a ray lands on, told by its hue, which its light does
		// not change. Nothing at the tiles' edges.
		static std::optional<bool> ShowsTile(const Landing &landing, const glm::vec4 &pixel) {
			constexpr double TILE = 24.0 / 7.0, EDGE = 0.25;
			glm::vec3 out(0.0f);
			out[landing.Wall] = landing.At[landing.Wall] > 0.0 ? 1.0f : -1.0f;
			const glm::dquat turn(glm::rotation(glm::vec3(0, 0, 1), -out));
			const glm::dvec3 on = glm::conjugate(turn) * landing.At / TILE;
			const glm::dvec2 tile = glm::round(glm::dvec2(on));
			const glm::dvec2 off = glm::abs(glm::dvec2(on) - tile);
			if (std::max(off.x, off.y) > 0.5 - EDGE) return std::nullopt;
			const double hue = ((tile.y + 3.0) * 7.0 + tile.x + 3.0) / 49.0;
			const double sum = double(pixel.r) + double(pixel.g);
			return std::abs(double(pixel.r) / sum - (0.2 + 0.8 * hue) / 1.2) < 0.03 &&
				   (double(pixel.b) / sum > 0.5) == (landing.Mouth == 0);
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
			(void)Gpu.Render(std::span(&Frame, 1), overlay, nullptr, false);
			return CaptureHalf(Gpu, OUTPUT, Frame.Target->Width, Frame.Target->Height);
		}
	};

	// Every `apart`th pixel of a `CarriedFlight` view against the CPU library, whose ray
	// from the same eye says what the pixel shows. The mouths stand in rooms from `low` to
	// `high` round them. `shows` answers whether a pixel holds what is at a landing, or
	// nothing where that is too close to call.
	//
	// @return How many pixels were judged, and how many of those were right.
	template <class Shows>
	std::pair<size_t, size_t> AgainstLibrary(
		const View &view,
		const ShapeCase &shapeCase,
		const std::vector<glm::vec4> &pixels,
		size_t apart,
		glm::dvec3 low,
		glm::dvec3 high,
		const Shows &shows
	) {
		const wormhole::WormholeShape shape = wormhole::Sanitized(LibraryShapeOf(shapeCase));
		const double lens = wormhole::DefaultLensRadius(shape);
		const wormhole::MarchSettings settings = wormhole::RenderSettings(shape);
		const scene::WormholeEyeState &inside = view.Lighting.WormholeEye;
		const core::CFrame &eye = view.CameraFrame;
		const auto width = view.Target->Width, height = view.Target->Height;
		const auto wide = [](const core::Vector3 &v) { return glm::dvec3{v.X, v.Y, v.Z}; };
		const double reach = std::tan(double(view.Camera.FieldOfViewRadians) * 0.5);
		const glm::dvec3 across = wide(eye.RightVector()) * (reach * double(width) / double(height));
		const glm::dvec3 above = wide(eye.UpVector()) * reach, ahead = wide(eye.LookVector());
		std::pair<size_t, size_t> count{0, 0};
		for (size_t index = apart / 2; index < pixels.size(); index += apart) {
			const double x = (double(index % width) + 0.5) / width * 2.0 - 1.0;
			const double y = 1.0 - (double(index / width) + 0.5) / height * 2.0;
			const glm::dvec3 ray = glm::normalize(ahead + across * x + above * y);
			wormhole::MarchExit exit;
			if (inside.Inside) {
				// The eye's own axes on the surface carry the ray there.
				double along[4] = {};
				for (int axis = 0; axis < 3; ++axis)
					for (int part = 0; part < 4; ++part)
						along[part] += ray[axis] * double(inside.Axes[axis * 4 + part]);
				const float *const at = inside.Position;
				const auto start = wormhole::Settle(
					shape, {at[0], at[1], at[2], at[3]}, {along[0], along[1], along[2], along[3]}
				);
				if (!start) continue;
				exit = wormhole::MarchFrom(shape, lens, *start, settings);
			} else {
				exit = wormhole::March(
					shape,
					lens,
					{wormhole::MouthSide::A,
					 {eye.Position.X, eye.Position.Y, eye.Position.Z},
					 {ray.x, ray.y, ray.z}},
					settings
				);
			}
			if (exit.Lost) continue;
			Landing landing{.Mouth = exit.Side == wormhole::MouthSide::A ? 0 : 1};
			// The far side's chart is its mouth's frame reflected.
			const wormhole::Double3 mirror = wormhole::ChartReflection(shape.Kind);
			const glm::dvec3 chart =
				landing.Mouth == 0 ? glm::dvec3(1.0) : glm::dvec3{mirror.X, mirror.Y, mirror.Z};
			const glm::dvec3 from = chart * glm::dvec3{exit.Position.X, exit.Position.Y, exit.Position.Z};
			const glm::dvec3 way = chart * glm::dvec3{exit.Direction.X, exit.Direction.Y, exit.Direction.Z};
			double nearest = std::numeric_limits<double>::infinity();
			for (int axis = 0; axis < 3; ++axis) {
				if (way[axis] == 0.0) continue;
				const double run = ((way[axis] > 0.0 ? high : low)[axis] - from[axis]) / way[axis];
				if (run >= nearest) continue;
				nearest = run;
				landing.Wall = axis;
			}
			landing.At = from + way * nearest;
			if (const std::optional<bool> right = shows(landing, pixels[index])) {
				++count.first;
				count.second += *right ? 1 : 0;
			}
		}
		return count;
	}

	// What a frame must not hold: a non-finite or negative channel (garbage),
	// or a black pixel. Every view in these tests is filled by cards, a wall or
	// the clear colour, none of them black.
	struct Defects {
		size_t Garbage = 0;
		size_t Black = 0;
	};

	inline Defects DefectsOf(const std::vector<glm::vec4> &pixels) {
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

	inline double MeanChange(const std::vector<glm::vec4> &a, const std::vector<glm::vec4> &b) {
		double sum = 0.0;
		for (size_t index = 0; index < a.size(); ++index) {
			const glm::vec3 delta = glm::abs(glm::vec3(a[index]) - glm::vec3(b[index]));
			sum += double(delta.r + delta.g + delta.b) / 3.0;
		}
		return sum / double(a.size());
	}

	// The worst frame change over the larger of its neighbours, as the eye
	// flight test measures a pop.
	inline double WorstPop(const std::vector<double> &changes, double floor) {
		double worst = 0.0;
		for (size_t index = 1; index + 1 < changes.size(); ++index)
			worst =
				std::max(worst, changes[index] / (std::max(changes[index - 1], changes[index + 1]) + floor));
		return worst;
	}
}
