#pragma once

// What the wormhole GPU cases share: a device with a test pipeline whose
// `wormholed` image is read back as floats, the shapes they draw, an eye flown
// by the CPU library, and a world whose real mouth pair carries the eye the way
// Studio and the client do. Used by `WormholeGpu.cpp` and the wormhole suites
// under `e2e/`.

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
#include <engine/wormhole/Traverse.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtx/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <numbers>
#include <optional>
#include <span>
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
			test_support::SetWormholeSynchronousBakeForTests(true);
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
