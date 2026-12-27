// The post-skin deformation stage on a real device: a skinned capsule draws
// the same depth and colour with and without an empty deformer, rows copied
// from another world deform under the world that names them, a MeshDeformer
// program that lifts every vertex moves the capsule's shadow with it, a
// deformed part that stands still leaves the camera's motion vectors at zero,
// one that goes before it was drawn takes its waiting uploads with it, and what
// a script reads back is what the program wrote.

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "compute/MeshDeformStage.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/computegraph/Program.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/compute/MeshDeform.hpp>
#include <engine/render/resources/EditableMeshes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/characters/Faces.hpp>
#include <engine/scene/deform/MeshDeformers.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/meshes/MorphTargets.hpp>
#include <engine/scene/meshes/PosedMesh.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/script/ComputeBridge.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/packing.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <vector>

TEST_SUITE_ID("engine.render.meshdeformgpu")
TEST_DEPENDS("engine.scene.meshdeformkernels")

namespace {
	using namespace engine;
	using namespace engine::render;
	namespace cg = engine::computegraph;

	constexpr uint32_t WIDTH = 96, HEIGHT = 72;
	const core::Name PIPELINE("deform-fixture"), CAPSULE("deform-capsule"), BACKDROP("deform-backdrop");
	const core::Name WORLD("deform-world");
	constexpr uint64_t PART = 7;

	// A capsule along Y skinned to two joints that meet at its middle.
	assets::MeshData Capsule() {
		assets::MeshData mesh;
		mesh.JointCount = 2;
		constexpr int SIDES = 24, RINGS = 24;
		constexpr float PI = std::numbers::pi_v<float>;
		for (int ring = 0; ring <= RINGS; ++ring) {
			const float polar = PI * float(ring) / RINGS;
			const float y = -std::cos(polar) * 1.2f, radius = std::sin(polar) * 0.45f;
			for (int side = 0; side <= SIDES; ++side) {
				const float turn = 2 * PI * float(side) / SIDES;
				assets::MeshVertex vertex{};
				const glm::vec3 p(radius * std::cos(turn), y, radius * std::sin(turn));
				const glm::vec3 n = glm::normalize(glm::vec3(p.x / 0.45f, p.y / 1.2f, p.z / 0.45f));
				for (int axis = 0; axis < 3; ++axis) {
					vertex.Position[axis] = p[axis];
					vertex.Normal[axis] = n[axis];
				}
				vertex.TexCoord[0] = float(side) / SIDES;
				vertex.TexCoord[1] = float(ring) / RINGS;
				const float upper = std::clamp((y + 0.3f) / 0.6f, 0.0f, 1.0f);
				vertex.Joints[0] = 0;
				vertex.Joints[1] = 1;
				vertex.Weights[1] = static_cast<uint16_t>(std::lround(upper * 65535.0f));
				vertex.Weights[0] = static_cast<uint16_t>(65535 - vertex.Weights[1]);
				mesh.Vertices.push_back(vertex);
			}
		}
		const auto at = [](int ring, int side) { return uint32_t(ring * (SIDES + 1) + side); };
		for (int ring = 0; ring < RINGS; ++ring)
			for (int side = 0; side < SIDES; ++side)
				mesh.Indices.insert(
					mesh.Indices.end(),
					{at(ring, side),
					 at(ring + 1, side),
					 at(ring, side + 1),
					 at(ring, side + 1),
					 at(ring + 1, side),
					 at(ring + 1, side + 1)}
				);
		mesh.ComputeBounds();
		return mesh;
	}

	assets::MeshData Backdrop() {
		assets::MeshData mesh;
		mesh.Vertices = {
			{{-0.5f, -0.5f, 0}, {0, 0, 1}, {0, 1}},
			{{0.5f, -0.5f, 0}, {0, 0, 1}, {1, 1}},
			{{0.5f, 0.5f, 0}, {0, 0, 1}, {1, 0}},
			{{-0.5f, 0.5f, 0}, {0, 0, 1}, {0, 0}},
		};
		mesh.Indices = {0, 1, 2, 0, 2, 3};
		mesh.ComputeBounds();
		return mesh;
	}

	// A program that lifts every vertex half a stud: it reads the stage's
	// `Deformed` and writes its `Result`, which replaces it.
	cg::Program Lift() {
		cg::Program program;
		constexpr uint32_t CAPACITY = 4096;
		program.Definition.Buffers = {
			{.Name = "Active",
			 .Capacity = CAPACITY,
			 .LogicalCount = CAPACITY,
			 .Permission = cg::Access::Read,
			 .External = true},
			{.Name = "Deformed",
			 .Type = cg::ElementType::F32x4,
			 .Stride = 16,
			 .Capacity = 3 * CAPACITY,
			 .LogicalCount = 3 * CAPACITY,
			 .Permission = cg::Access::Read,
			 .External = true},
			{.Name = "Result",
			 .Type = cg::ElementType::F32x4,
			 .Stride = 16,
			 .Capacity = 3 * CAPACITY,
			 .LogicalCount = 3 * CAPACITY},
		};
		const auto rows = [](std::string name, cg::Access access, uint32_t set, uint32_t binding) {
			return cg::KernelPort{
				.Name = std::move(name),
				.Type = cg::ElementType::F32x4,
				.Stride = 16,
				.Permission = access,
				.Set = set,
				.Binding = binding,
			};
		};
		program.Definition.Kernels = {
			{.Name = "lift",
			 .Ports = {
				 {.Name = "Active"},
				 rows("Deformed", cg::Access::Read, 0, 1),
				 rows("Result", cg::Access::Write, 1, 0)
			 }}
		};
		program.Definition.Passes = {
			{.Name = "lift",
			 .Kernel = "lift",
			 .DispatchBuffer = "Active",
			 .Bindings = {{"Active", "Active"}, {"Deformed", "Deformed"}, {"Result", "Result"}}}
		};
		program.Kernels = {{.Name = "lift", .Source = R"(#version 450
layout(local_size_x = 64) in;
layout(set = 0, binding = 0, std430) readonly buffer Active { uint Data[]; } activeVertices;
layout(set = 0, binding = 1, std430) readonly buffer Deformed { vec4 Data[]; } deformed;
layout(set = 1, binding = 0, std430) writeonly buffer Result { vec4 Data[]; } result;
layout(set = 2, binding = 0) uniform Parameters { uvec4 Dispatch; uvec4 Buffers[32]; } parameters;
void main() {
	uint i = gl_GlobalInvocationID.x;
	if (i >= parameters.Dispatch.x) return;
	uint row = activeVertices.Data[i] * 3u;
	result.Data[row] = deformed.Data[row] + vec4(0.0, 0.5, 0.0, 0.0);
	result.Data[row + 1u] = deformed.Data[row + 1u];
	result.Data[row + 2u] = deformed.Data[row + 2u];
}
)"}};
		return program;
	}

	// Lift, and one channel (OutputAttribute 2) set to a marker colour.
	cg::Program LiftAndMark() {
		cg::Program program = Lift();
		program.Definition.Buffers.push_back(
			{.Name = "AttributeResult",
			 .Type = cg::ElementType::F32x4,
			 .Stride = 16,
			 .Capacity = 4096,
			 .LogicalCount = 4096}
		);
		program.Definition.Kernels[0].Ports.push_back(
			{.Name = "AttributeResult",
			 .Type = cg::ElementType::F32x4,
			 .Stride = 16,
			 .Permission = cg::Access::Write,
			 .Set = 1,
			 .Binding = 1}
		);
		program.Definition.Passes[0].Bindings.push_back({"AttributeResult", "AttributeResult"});
		program.Kernels[0].Source = R"(#version 450
layout(local_size_x = 64) in;
layout(set = 0, binding = 0, std430) readonly buffer Active { uint Data[]; } activeVertices;
layout(set = 0, binding = 1, std430) readonly buffer Deformed { vec4 Data[]; } deformed;
layout(set = 1, binding = 0, std430) writeonly buffer Result { vec4 Data[]; } result;
layout(set = 1, binding = 1, std430) writeonly buffer AttributeResult { vec4 Data[]; } channel;
layout(set = 2, binding = 0) uniform Parameters { uvec4 Dispatch; uvec4 Buffers[32]; } parameters;
void main() {
	uint i = gl_GlobalInvocationID.x;
	if (i >= parameters.Dispatch.x) return;
	uint vertex = activeVertices.Data[i];
	uint row = vertex * 3u;
	result.Data[row] = deformed.Data[row] + vec4(0.0, 0.5, 0.0, 0.0);
	result.Data[row + 1u] = deformed.Data[row + 1u];
	result.Data[row + 2u] = deformed.Data[row + 2u];
	channel.Data[vertex] = vec4(0.25, 0.5, 0.75, 1.0);
}
)";
		return program;
	}

	void Define(Renderer &renderer, const char *name, cg::Program program) {
		auto factory = renderer.ComputeForWorld(std::string(WORLD.Text()));
		auto bridge = factory(1, 1);
		REQUIRE(bridge);
		uint64_t ticket = 0;
		std::string detail;
		REQUIRE(bridge->Define(name, std::move(program), ticket, detail) == cg::Status::Ok);
		script::ComputePoll reply;
		for (int attempt = 0; attempt < 2000 && !reply.Ready; ++attempt) {
			renderer.PumpCompute();
			REQUIRE(bridge->Poll(ticket, reply) == cg::Status::Ok);
			if (!reply.Ready) SDL_Delay(1);
		}
		INFO(reply.Detail);
		REQUIRE(reply.Ready);
		REQUIRE(reply.Code == cg::Status::Ok);
	}

	graph::PipelineDocument Install(Renderer &renderer) {
		graph::PipelineDocument document = graph::DefaultPbrDataCaptureDocument();
		// A final consumer keeps the captured intermediates alive through every write.
		const core::Name boundary("deform-capture-boundary");
		graph::NodeKindSpec capture;
		capture.Kind = boundary;
		capture.Scope = graph::NodeScope::Frame;
		capture.Queue = graph::ExecutionQueue::Cpu;
		capture.Category = graph::NodeCategory::Output;
		const std::array resources{"albedo", "linear-depth", "composed-image", "camera-motion-vectors"};
		for (const auto resource : resources)
			capture.Inputs.push_back({.Name = core::Name(resource), .Kind = graph::ResourceKind::Texture});
		REQUIRE(graph::RegisterNodeKind(std::move(capture)));
		REQUIRE(renderer.InstallNodeHandler(boundary, [](const graph::RunContext &) { return true; }));
		document.Record(
			{.Kind = graph::EditKind::AddNode,
			 .Name = boundary,
			 .NodeKind = boundary,
			 .Scope = graph::NodeScope::Frame}
		);
		for (const auto resource : resources)
			document.Record(
				{.Kind = graph::EditKind::Reads, .Target = core::Name(resource), .Key = core::Name(resource)}
			);
		graph::RenderGraph pipeline;
		core::Name offender;
		REQUIRE(graph::Build(document, pipeline, offender) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(renderer.SetPipeline(PIPELINE, pipeline));
		REQUIRE(renderer.AddMesh(CAPSULE, Capsule()));
		REQUIRE(renderer.AddMesh(BACKDROP, Backdrop()));
		return document;
	}

	struct Scene {
		assets::MeshData Mesh = Capsule();
		std::array<scene::DrawInstance, 2> Rows;
		std::array<core::CFrame, 2> Joints{
			core::CFrame(), core::CFrame(core::Vector3(0, 0, 0), glm::quat(glm::vec3(0.0f, 0.0f, 0.5f)))
		};
		scene::MeshDeformRow Deformers;
		SceneTarget Target{WIDTH, HEIGHT};
		View Camera;

		Scene() {
			scene::DrawInstance &capsule = Rows[0];
			capsule.Source = PART;
			capsule.Mesh = CAPSULE;
			capsule.Frame.Position = {0.0f, -0.2f, -4.0f};
			capsule.HalfExtent = (Mesh.Maximum - Mesh.Minimum) * 0.5f;
			capsule.Tint = {0.8f, 0.3f, 0.1f};
			capsule.SkinCount = 2;
			scene::DrawInstance &backdrop = Rows[1];
			backdrop.Source = PART + 1;
			backdrop.Mesh = BACKDROP;
			backdrop.Frame.Position = {0.0f, 0.0f, -6.0f};
			backdrop.HalfExtent = {4.0f, 3.0f, 0.01f};
			backdrop.Tint = {0.9f, 0.9f, 0.9f};
			Deformers.Part = PART;
			Camera.World = 77;
			Camera.WorldName = WORLD;
			Camera.Target = &Target;
			Camera.Pipeline = PIPELINE;
			Camera.Camera.FieldOfViewRadians = 1.0f;
			Camera.OverrideLighting = true;
			Camera.Lighting.Ambient = {0.2f, 0.2f, 0.2f};
			Camera.Lighting.OutdoorAmbient = Camera.Lighting.Ambient;
			Camera.Lighting.Direction = core::Vector3(0.45f, -0.35f, -0.82f).Unit();
			Camera.Lighting.Direct = {1.0f, 1.0f, 1.0f};
			Camera.Instances = Rows;
			Camera.JointFrames = Joints;
		}

		// An enabled deformer step that changes nothing: a program nothing defined.
		void Empty() {
			scene::DeformStep step;
			step.Kind = scene::DeformStepKind::Program;
			step.Source = PART + 10;
			step.Program.Program = core::Name("nothing-defined");
			Deformers.Steps = {step};
			Camera.MeshDeformers = std::span(&Deformers, 1);
		}

		void Lifting() {
			scene::DeformStep step;
			step.Kind = scene::DeformStepKind::Program;
			step.Source = PART + 11;
			step.Program.Program = core::Name("lift");
			Deformers.Steps = {step};
			Camera.MeshDeformers = std::span(&Deformers, 1);
		}

		void Plain() {
			Deformers.Steps.clear();
			Camera.MeshDeformers = {};
		}
	};

	// Renders a few frames: the stage skips a part the frame its mesh lands.
	void Draw(Renderer &renderer, Scene &scene, int frames = 3) {
		OverlayImage overlay;
		for (int frame = 0; frame < frames; ++frame) {
			scene.Camera.DeformSeconds += 1.0 / 60.0;
			REQUIRE(renderer.Render(std::span(&scene.Camera, 1), overlay, nullptr, false).Submitted);
		}
	}

	test::CapturedImage Capture(Renderer &renderer, const char *resource, test::ImageFormat format) {
		return test::CaptureResource(renderer, core::Name(resource), 0, WIDTH, HEIGHT, format);
	}
}

TEST_CASE(
	"a skinned capsule draws the same depth and colour with and without an empty deformer",
	"[render][gpu][mesh-deform][.]"
) {
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	Install(fixture.Render);
	Scene scene;
	scene.Plain();
	Draw(fixture.Render, scene);
	CHECK(LastMeshDeformFrame(fixture.Render).Parts == 0);
	const auto plainAlbedo = Capture(fixture.Render, "albedo", test::ImageFormat::Rgba8Unorm);
	const auto plainDepth = Capture(fixture.Render, "linear-depth", test::ImageFormat::R32Float);

	scene.Empty();
	Draw(fixture.Render, scene);
	CHECK(LastMeshDeformFrame(fixture.Render).Parts == 1);
	const auto deformedAlbedo = Capture(fixture.Render, "albedo", test::ImageFormat::Rgba8Unorm);
	const auto deformedDepth = Capture(fixture.Render, "linear-depth", test::ImageFormat::R32Float);
	test::CheckImage(
		fixture.Render,
		"mesh-deform-empty",
		"albedo",
		"skinned capsule, two joints, empty MeshDeformer against none",
		plainAlbedo.View(),
		deformedAlbedo.View(),
		{.Absolute = 1.0 / 255.0, .Region = {}}
	);
	test::CheckImage(
		fixture.Render,
		"mesh-deform-empty",
		"linear-depth",
		"skinned capsule, two joints, empty MeshDeformer against none",
		plainDepth.View(),
		deformedDepth.View(),
		{.Absolute = 0.001, .Region = {}}
	);
}

TEST_CASE(
	"rows copied from another world deform only under the world their deformers came from",
	"[render][gpu][mesh-deform][.]"
) {
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	Install(fixture.Render);
	// Studio's Play client: the replica's rows, drawn by a view named for the authority.
	const core::Name replica("deform-replica");
	Scene scene;
	scene.Rows[0].SourceWorld = replica;
	scene.Rows[1].SourceWorld = replica;
	scene.Empty();
	Draw(fixture.Render, scene);
	CHECK(LastMeshDeformFrame(fixture.Render).Parts == 0);
	scene.Camera.MeshDeformWorld = replica;
	Draw(fixture.Render, scene);
	CHECK(LastMeshDeformFrame(fixture.Render).Parts == 1);
}

TEST_CASE(
	"a deformed part may leave the frame after it was made and come back", "[render][gpu][mesh-deform][.]"
) {
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	Install(fixture.Render);
	Scene scene;
	// One frame gathers the part's uploads and has nothing to draw yet, so they wait.
	scene.Empty();
	Draw(fixture.Render, scene, 1);
	REQUIRE(LastMeshDeformFrame(fixture.Render).Parts == 0);
	const auto waiting = [&] {
		return RendererAccess::State(fixture.Render)->MeshDeform->Statistics().WaitingUploads;
	};
	scene.Plain();
	Draw(fixture.Render, scene, 1);
	CHECK(waiting() > 0);
	// The part's buffers are given back by now, and nothing may still be copied into them.
	Draw(fixture.Render, scene, 130);
	CHECK(waiting() == 0);
	scene.Empty();
	Draw(fixture.Render, scene);
	CHECK(LastMeshDeformFrame(fixture.Render).Parts == 1);
}

TEST_CASE("a deformer that lifts every vertex moves the shadow with it", "[render][gpu][mesh-deform][.]") {
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	Install(fixture.Render);
	Define(fixture.Render, "lift", Lift());

	Scene scene;
	scene.Empty();
	Draw(fixture.Render, scene);
	const auto still = Capture(fixture.Render, "composed-image", test::ImageFormat::Rgba8Unorm);
	const auto stillAlbedo = Capture(fixture.Render, "albedo", test::ImageFormat::Rgba8Unorm);
	scene.Lifting();
	Draw(fixture.Render, scene);
	const auto lifted = Capture(fixture.Render, "composed-image", test::ImageFormat::Rgba8Unorm);
	const auto liftedAlbedo = Capture(fixture.Render, "albedo", test::ImageFormat::Rgba8Unorm);

	// Backdrop pixels (neither image covers them with the capsule) whose light changed:
	// only the shadow can change them.
	const auto capsule = [](const test::CapturedImage &image, uint32_t x, uint32_t y) {
		const auto *pixel =
			reinterpret_cast<const uint8_t *>(image.Bytes.data() + y * image.RowStrideBytes + x * 4);
		return pixel[0] > pixel[2] + 60;
	};
	size_t moved = 0, covered = 0;
	for (uint32_t y = 0; y < HEIGHT; ++y)
		for (uint32_t x = 0; x < WIDTH; ++x) {
			if (capsule(stillAlbedo, x, y) || capsule(liftedAlbedo, x, y)) {
				covered++;
				continue;
			}
			const auto *a =
				reinterpret_cast<const uint8_t *>(still.Bytes.data() + y * still.RowStrideBytes + x * 4);
			const auto *b =
				reinterpret_cast<const uint8_t *>(lifted.Bytes.data() + y * lifted.RowStrideBytes + x * 4);
			if (std::abs(int(a[0]) - int(b[0])) + std::abs(int(a[1]) - int(b[1])) +
					std::abs(int(a[2]) - int(b[2])) >
				24)
				moved++;
		}
	CHECK(covered > 200);
	CHECK(moved > 40);
	// And the capsule itself rose: its coverage moved up the image.
	const auto top = [&](const test::CapturedImage &image) {
		for (uint32_t y = 0; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x)
				if (capsule(image, x, y)) return y;
		return HEIGHT;
	};
	CHECK(top(liftedAlbedo) + 3 < top(stillAlbedo));
}

TEST_CASE(
	"a deformed part that stands still leaves the motion vectors at zero", "[render][gpu][mesh-deform][.]"
) {
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	Install(fixture.Render);
	Scene scene;
	scene.Empty();
	Draw(fixture.Render, scene, 5);
	REQUIRE(LastMeshDeformFrame(fixture.Render).Parts == 1);
	// RG16F, read as raw words and unpacked.
	const auto motion = Capture(fixture.Render, "camera-motion-vectors", test::ImageFormat::R32Uint);
	float largest = 0.0f;
	for (uint32_t y = 0; y < HEIGHT; ++y)
		for (uint32_t x = 0; x < WIDTH; ++x) {
			uint32_t word;
			std::memcpy(&word, motion.Bytes.data() + y * motion.RowStrideBytes + x * 4, 4);
			const glm::vec2 velocity = glm::unpackHalf2x16(word);
			largest = std::max({largest, std::abs(velocity.x), std::abs(velocity.y)});
		}
	CHECK(largest < 1e-3f);
}

TEST_CASE("a script reads back the shape and the channel a program wrote", "[render][gpu][mesh-deform][.]") {
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	Install(fixture.Render);
	Define(fixture.Render, "mark", LiftAndMark());
	scene::RegisterSceneClasses();
	ecs::Store store{"deform-readback"};
	const ecs::Entity part = store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")), "Capsule");
	const ecs::Entity contact = store.CreateInstance(scene::SkinContactClass(), "Unused");
	(void)contact;

	Scene scene;
	scene.Rows[0].Source = part.Id;
	scene.Deformers.Part = part.Id;
	scene::DeformStep step;
	step.Kind = scene::DeformStepKind::Program;
	step.Source = part.Id + 100;
	step.Program.Program = core::Name("mark");
	step.Program.OutputAttribute = 2;
	scene.Deformers.Steps = {step};
	scene.Deformers.WantPositions = true;
	scene.Camera.MeshDeformers = std::span(&scene.Deformers, 1);
	const scene::DeformReadback *readback = nullptr;
	for (int frame = 0; frame < 200 && readback == nullptr; ++frame) {
		Draw(fixture.Render, scene, 1);
		PublishMeshDeformReadbacks(fixture.Render, store, WORLD);
		readback = store.Get<scene::DeformReadback>(part);
		if (readback == nullptr) SDL_Delay(2);
	}
	REQUIRE(readback != nullptr);
	const assets::MeshData mesh = Capsule();
	REQUIRE(readback->Positions.size() == mesh.Vertices.size());
	REQUIRE(readback->Attributes.size() == mesh.Vertices.size() * 16);
	CHECK(readback->ReadAt > 0.0);
	// The lowest vertex (joint 0, unmoved) is the capsule's bottom pole, lifted 0.5.
	const float bottom = scene.Rows[0].Frame.Position.Y + mesh.Vertices[0].Position[1];
	CHECK(std::abs(readback->Positions[0].Y - (bottom + 0.5f)) < 1e-3f);
	for (size_t vertex = 0; vertex < mesh.Vertices.size(); vertex += 37) {
		CHECK(readback->Attributes[vertex * 16 + 8] == 0.25f);
		CHECK(readback->Attributes[vertex * 16 + 9] == 0.5f);
		CHECK(readback->Attributes[vertex * 16 + 10] == 0.75f);
		// The channels the program did not name keep the mesh's (none: zero).
		CHECK(readback->Attributes[vertex * 16 + 0] == 0.0f);
	}
}

TEST_CASE(
	"morph targets bend a skinned mesh on the device as they do on the host",
	"[render][gpu][mesh-deform][morph][.]"
) {
	test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	Install(fixture.Render);
	scene::RegisterSceneClasses();
	ecs::Store store{"deform-morph"};

	// The capsule as an EditableMesh a rigged part draws, its upper joint bent,
	// with one target that swells it and one that shears it.
	const assets::MeshData mesh = Capsule();
	const ecs::Entity editable = store.CreateInstance(ecs::Classes::Find(core::Name("EditableMesh")), "Body");
	scene::EditableMesh geometry;
	std::vector<scene::MorphVertex> swell, shear;
	for (uint32_t index = 0; index < mesh.Vertices.size(); ++index) {
		const assets::MeshVertex &vertex = mesh.Vertices[index];
		const core::Vector3 at{vertex.Position[0], vertex.Position[1], vertex.Position[2]};
		const core::Vector3 out{vertex.Normal[0], vertex.Normal[1], vertex.Normal[2]};
		geometry.Positions.push_back(at);
		geometry.Normals.push_back(out);
		geometry.UVs.push_back({vertex.TexCoord[0], vertex.TexCoord[1]});
		geometry.Joints.push_back({vertex.Joints[0], vertex.Joints[1], vertex.Joints[2], vertex.Joints[3]});
		geometry.Weights.push_back(
			{vertex.Weights[0] / 65535.0f,
			 vertex.Weights[1] / 65535.0f,
			 vertex.Weights[2] / 65535.0f,
			 vertex.Weights[3] / 65535.0f}
		);
		if (index % 3 != 0) swell.push_back({index, out * 0.2f, {}});
		if (at.Y > 0.0f) shear.push_back({index, {at.Y * 0.5f, 0.0f, 0.1f}, {}});
	}
	geometry.Indices = mesh.Indices;
	geometry.Revision = 1;
	store.Set(editable, geometry);
	REQUIRE(scene::SetMorphShape(store, editable, core::Name("Swell"), swell));
	REQUIRE(scene::SetMorphShape(store, editable, core::Name("Shear"), shear));
	// The vertices already hold a quarter of this one.
	store.GetMutable<scene::MorphTargets>(editable)->Shapes[1].DefaultWeight = 0.25f;

	Scene scene;
	const ecs::Entity part =
		store.CreateInstance(ecs::Classes::Find(core::Name("SkinnedMeshPart")), "Capsule");
	store.Set(part, scene::Transform{scene.Rows[0].Frame});
	store.Set(part, scene::Bounds{scene.Rows[0].HalfExtent});
	scene::Visual visual;
	visual.Mesh = scene::EditableMeshContentName(store, editable);
	store.Set(part, visual);
	store.Set(part, scene::Skeleton{core::Name("deform.rig"), 2, {}});
	for (uint16_t joint = 0; joint < 2; ++joint) {
		const ecs::Entity bone = store.CreateInstance(scene::BoneClass(), joint == 0 ? "Low" : "High");
		scene::Bone row;
		row.Joint = joint;
		row.Rest = scene.Joints[joint];
		store.Set(bone, row);
		REQUIRE(store.SetParent(bone, part));
	}
	REQUIRE(fixture.Render.AddMesh(
		CAPSULE,
		BuildMeshData(
			*store.Get<scene::EditableMesh>(editable), nullptr, store.Get<scene::MorphTargets>(editable)
		)
	));
	scene.Rows[0].Source = part.Id;

	scene::MeshDeformRows rows;
	const auto compare = [&](std::optional<float> swollen, std::optional<float> sheared) {
		REQUIRE(scene::SetMorphWeight(store, part, core::Name("Swell"), swollen));
		REQUIRE(scene::SetMorphWeight(store, part, core::Name("Shear"), sheared));
		scene::CollectMeshDeformers(store, rows);
		REQUIRE(rows.Rows.size() == 1);
		CHECK(rows.Rows[0].Steps.empty());
		rows.Rows[0].WantPositions = true;
		scene.Camera.MeshDeformers = rows.Rows;
		Draw(fixture.Render, scene);
		if (store.Has<scene::DeformReadback>(part)) store.Remove<scene::DeformReadback>(part);
		// Readbacks in flight were of the last weights: take one after them.
		const double from = scene.Camera.DeformSeconds;
		const scene::DeformReadback *readback = nullptr;
		for (int frame = 0; frame < 400 && (readback == nullptr || readback->ReadAt < from); ++frame) {
			Draw(fixture.Render, scene, 1);
			PublishMeshDeformReadbacks(fixture.Render, store, WORLD);
			readback = store.Get<scene::DeformReadback>(part);
			SDL_Delay(1);
		}
		REQUIRE(readback != nullptr);
		REQUIRE(readback->ReadAt >= from);
		std::vector<core::Vector3> host;
		REQUIRE(scene::PoseMesh(store, part, host));
		REQUIRE(readback->Positions.size() == host.size());
		float worst = 0.0f;
		for (size_t vertex = 0; vertex < host.size(); ++vertex)
			worst = std::max(worst, (readback->Positions[vertex] - host[vertex]).Magnitude());
		CHECK(worst < 1e-3f);
		return host;
	};
	const auto apart = [](const std::vector<core::Vector3> &a, const std::vector<core::Vector3> &b) {
		float most = 0.0f;
		for (size_t vertex = 0; vertex < a.size(); ++vertex)
			most = std::max(most, (a[vertex] - b[vertex]).Magnitude());
		return most;
	};
	// Every target where the mesh was made, then one, then both ways at once.
	const auto rest = compare(0.0f, 0.25f);
	const auto swollen = compare(1.0f, 0.25f);
	CHECK(apart(rest, swollen) == Catch::Approx(0.2f).epsilon(0.05));
	const auto both = compare(-0.5f, 1.0f);
	CHECK(apart(rest, both) > 0.2f);
	CHECK(apart(rest, compare(0.0f, 0.25f)) == 0.0f);
	// The part leaves the stage with its last weight.
	REQUIRE(scene::SetMorphWeight(store, part, core::Name("Swell"), std::nullopt));
	REQUIRE(scene::SetMorphWeight(store, part, core::Name("Shear"), std::nullopt));
	scene::CollectMeshDeformers(store, rows);
	CHECK(rows.Rows.empty());
}
