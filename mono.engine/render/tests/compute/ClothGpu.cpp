// Cloth solved on a real device against the CPU solver on the same scenes: it
// hangs, drapes and slides alike, draws where it is, stays with the CPU when a
// script reads it, and comes back to the CPU where the device left it.

#include "../RenderFixture.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"

#include <engine/deform/ClothSystem.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/compute/MeshDeform.hpp>
#include <engine/render/resources/EditableMeshes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/deform/DeviceCloth.hpp>
#include <engine/scene/deform/MeshDeformers.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

TEST_SUITE_ID("engine.render.clothgpu")
TEST_DEPENDS("engine.deform.clothsystem")

namespace {
	using namespace engine;
	using namespace engine::render;
	using core::Vector3;

	const core::Name WORLD("cloth-world");
	constexpr float TICK = 1.0f / 60.0f;
	constexpr uint32_t WIDTH = 256, HEIGHT = 192;

	struct World {
		ecs::Store Store{"cloth-gpu"};
		std::vector<ecs::Entity> Groups, Lattices;

		ecs::Entity Sheet(int32_t side, float size, const core::CFrame &at) {
			const ecs::Entity group = Store.CreateInstance(scene::ClothGroupClass());
			const ecs::Entity lattice = Store.CreateInstance(scene::ClothLatticeClass());
			Store.SetParent(lattice, group);
			auto *row = Store.GetMutable<scene::ClothLattice>(lattice);
			row->Columns = row->Rows = side;
			row->Width = row->Height = size;
			row->Origin = at;
			Store.GetMutable<scene::ClothGroup>(group)->Iterations = 3;
			Groups.push_back(group);
			Lattices.push_back(lattice);
			return lattice;
		}

		ecs::Entity Hold(ecs::Entity lattice, scene::ClothAnchorRegion region) {
			const ecs::Entity anchor = Store.CreateInstance(scene::ClothAnchorClass());
			Store.SetParent(anchor, lattice);
			Store.GetMutable<scene::ClothAnchor>(anchor)->Region = region;
			return anchor;
		}

		ecs::Entity Part(scene::ShapeKind shape, const Vector3 &extent, const core::CFrame &at) {
			const ecs::Entity part = Store.CreateInstance(scene::PartClass());
			Store.GetMutable<scene::Transform>(part)->Frame = at;
			scene::Collider collider = *Store.Get<scene::Collider>(part);
			collider.Shape = shape;
			collider.Extent = extent;
			Store.Set(part, collider);
			Store.GetMutable<scene::Bounds>(part)->HalfExtent = extent;
			return part;
		}

		std::vector<Vector3> Positions(size_t lattice) {
			const auto particles = deform::ParticlesOf(Store, Lattices[lattice]);
			REQUIRE(particles);
			return {particles->Positions.begin(), particles->Positions.end()};
		}
	};

	struct Screen {
		test::FixtureDevice Fixture;
		SceneTarget Target{WIDTH, HEIGHT};
		View Camera;
		// The one lattice a frame draws, if any.
		ecs::Entity Drawn;
		scene::DrawInstance Instance;
		EditableMeshUploader Uploader;

		Screen() {
			Fixture.Initialise();
			Camera.World = 91;
			Camera.WorldName = WORLD;
			Camera.Target = &Target;
		}

		// One frame of a host: publish, step, collect, draw. The box is read after the
		// step, so it holds the margin the device's cloth is given.
		void Frame(World &world, bool step = true) {
			PublishMeshDeformReadbacks(Fixture.Render, world.Store, WORLD);
			if (step) deform::StepCloth(world.Store, TICK, true);
			if (Drawn) {
				Uploader.Refresh(world.Store, Fixture.Render, WORLD);
				Instance.Source = Drawn.Id;
				Instance.Mesh = world.Store.Get<scene::Visual>(Drawn)->Mesh;
				Instance.Frame = world.Store.Get<scene::Transform>(Drawn)->Frame;
				Instance.HalfExtent = world.Store.Get<scene::Bounds>(Drawn)->HalfExtent;
				Camera.Instances = std::span(&Instance, 1);
			}
			scene::MeshDeformRows rows;
			scene::CollectMeshDeformers(world.Store, rows);
			Camera.MeshDeformers = rows.Rows;
			Camera.DeformSeconds += TICK;
			OverlayImage overlay;
			REQUIRE(Fixture.Render.Render(std::span(&Camera, 1), overlay, nullptr, false).Submitted);
			Camera.MeshDeformers = {};
		}

		// Draws without stepping until the last step is back.
		void Settle(World &world) {
			for (int i = 0; i < 12; ++i) {
				Frame(world, false);
				SDL_WaitForGPUIdle(RendererAccess::State(Fixture.Render)->Device);
			}
			// The last read back was asked for by the last step; one more step takes it in.
			PublishMeshDeformReadbacks(Fixture.Render, world.Store, WORLD);
		}
	};

	float Largest(const std::vector<Vector3> &a, const std::vector<Vector3> &b) {
		REQUIRE(a.size() == b.size());
		float most = 0.0f;
		for (size_t p = 0; p < a.size(); ++p)
			most = std::max(most, std::sqrt((a[p] - b[p]).MagnitudeSquared()));
		return most;
	}

	float LongestLink(const std::vector<Vector3> &at, uint32_t side, float rest) {
		float most = 0.0f;
		for (uint32_t r = 0; r < side; ++r)
			for (uint32_t c = 0; c + 1 < side; ++c) {
				most = std::max(
					most, std::sqrt((at[r * side + c + 1] - at[r * side + c]).MagnitudeSquared()) / rest
				);
				most = std::max(
					most, std::sqrt((at[(c + 1) * side + r] - at[c * side + r]).MagnitudeSquared()) / rest
				);
			}
		return most;
	}

	// A sheet hung by its top edge, one held by its corners over a ball, one
	// dropped on a tilted box, and one hung from a part that swings.
	constexpr int32_t SIDE = 16;
	constexpr float SIZE = 4.0f;
	const core::CFrame FLAT(Vector3(), glm::quat(glm::vec3(-1.5707963f, 0.0f, 0.0f)));

	std::unique_ptr<World> Stations() {
		scene::EnsureClassTree();
		auto world = std::make_unique<World>();
		world->Hold(
			world->Sheet(SIDE, SIZE, core::CFrame(Vector3(0, 10, 0))), scene::ClothAnchorRegion::Edge
		);
		const ecs::Entity over = world->Sheet(SIDE, SIZE, core::CFrame(Vector3(20, 6, 0)) * FLAT);
		for (const auto [column, row] :
			 {std::pair(0, 0), {SIDE - 1, 0}, {0, SIDE - 1}, {SIDE - 1, SIDE - 1}}) {
			auto *anchor = world->Store.GetMutable<scene::ClothAnchor>(
				world->Hold(over, scene::ClothAnchorRegion::Point)
			);
			anchor->Column = column;
			anchor->Row = row;
		}
		world->Part(scene::ShapeKind::Sphere, Vector3(1, 1, 1), core::CFrame(Vector3(20, 5.2f, 0)));
		world->Sheet(SIDE, SIZE, core::CFrame(Vector3(40, 5, 0)) * FLAT);
		world->Part(
			scene::ShapeKind::Box,
			Vector3(6, 1, 6),
			core::CFrame(Vector3(40, 2, 0), glm::quat(glm::vec3(0.0f, 0.0f, 0.15f)))
		);
		const ecs::Entity swung = world->Sheet(SIDE, SIZE, core::CFrame(Vector3(60, 10, 0)));
		const ecs::Entity pole =
			world->Part(scene::ShapeKind::Box, Vector3(0.1f, 0.1f, 0.1f), core::CFrame(Vector3(60, 12, 0)));
		world->Store.GetMutable<scene::ClothAnchor>(world->Hold(swung, scene::ClothAnchorRegion::Edge))
			->Target = pole;
		return world;
	}
}

TEST_CASE("cloth solved on the device settles where the CPU solves it", "[render][gpu][cloth][.]") {
	Screen screen;
	if (!screen.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	auto device = Stations(), host = Stations();
	constexpr int STEPS = 420;
	for (int i = 0; i < STEPS; ++i) {
		screen.Frame(*device);
		deform::StepCloth(host->Store, TICK, true);
	}
	REQUIRE(LastMeshDeformFrame(screen.Fixture.Render).ClothParticles == 4 * SIDE * SIDE);
	CHECK(scene::DeviceClothOf(host->Store).empty());
	screen.Settle(*device);
	// Takes in the last particles, then asks: these sheets are the CPU's from here.
	screen.Frame(*device);
	screen.Settle(*device);
	deform::StepCloth(device->Store, TICK, true);
	const float rest = SIZE / float(SIDE - 1);
	for (size_t sheet = 0; sheet < 4; ++sheet) {
		const std::vector<Vector3> there = device->Positions(sheet), here = host->Positions(sheet);
		CAPTURE(sheet, Largest(there, here), LongestLink(there, SIDE, rest), LongestLink(here, SIDE, rest));
		for (const Vector3 &p : there)
			REQUIRE(std::isfinite(p.X + p.Y + p.Z));
		CHECK(LongestLink(there, SIDE, rest) < LongestLink(here, SIDE, rest) + 0.02f);
		CHECK(Largest(there, here) < 0.25f);
	}
	// None inside the ball or the box.
	for (const Vector3 &p : device->Positions(1))
		CHECK(std::sqrt((p - Vector3(20, 5.2f, 0)).MagnitudeSquared()) > 1.0f);
	const core::CFrame box(Vector3(40, 2, 0), glm::quat(glm::vec3(0.0f, 0.0f, 0.15f)));
	for (const Vector3 &p : device->Positions(2))
		CHECK(box.PointToObjectSpace(p).Y > 1.0f);
}

TEST_CASE(
	"a script that asks for the cloth gets it back on the CPU without a jump", "[render][gpu][cloth][.]"
) {
	Screen screen;
	if (!screen.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	auto world = Stations();
	for (int i = 0; i < 240; ++i)
		screen.Frame(*world);
	REQUIRE(scene::DeviceClothOf(world->Store).size() == 4);
	screen.Settle(*world);
	screen.Frame(*world);
	const std::vector<Vector3> before = world->Positions(0);
	// Hung at rest, its lowest row is a sheet's height below the top one.
	CHECK(before[0].Y < before[SIDE * (SIDE - 1)].Y - SIZE * 0.95f);
	screen.Frame(*world);
	CHECK(scene::DeviceClothOf(world->Store).size() == 3);
	CHECK(Largest(before, world->Positions(0)) < 0.1f);
}

TEST_CASE("a sheet added beside others leaves them where the device has them", "[render][gpu][cloth][.]") {
	Screen screen;
	if (!screen.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	auto world = Stations();
	for (int i = 0; i < 240; ++i)
		screen.Frame(*world);
	world->Sheet(8, 2.0f, core::CFrame(Vector3(80, 10, 0)));
	screen.Frame(*world);
	screen.Frame(*world);
	REQUIRE(LastMeshDeformFrame(screen.Fixture.Render).ClothParticles == 4 * SIDE * SIDE + 64);
	screen.Settle(*world);
	screen.Frame(*world);
	const std::vector<Vector3> hung = world->Positions(0);
	CHECK(hung[0].Y < hung[SIDE * (SIDE - 1)].Y - SIZE * 0.95f);
}

TEST_CASE("cloth is drawn where the device has it, and faces the way it lies", "[render][gpu][cloth][.]") {
	Screen screen;
	Renderer &renderer = screen.Fixture.Render;
	if (!renderer.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	// A consumer of the normals, so they are kept to be read.
	const core::Name boundary("cloth-capture-boundary"), facing("normal"), pipelineName("cloth");
	graph::PipelineDocument document = graph::DefaultPbrDataCaptureDocument();
	graph::NodeKindSpec capture;
	capture.Kind = boundary;
	capture.Scope = graph::NodeScope::Frame;
	capture.Queue = graph::ExecutionQueue::Cpu;
	capture.Category = graph::NodeCategory::Output;
	capture.Inputs.push_back({.Name = facing, .Kind = graph::ResourceKind::Texture});
	REQUIRE(graph::RegisterNodeKind(std::move(capture)));
	REQUIRE(renderer.InstallNodeHandler(boundary, [](const graph::RunContext &) { return true; }));
	document.Record(
		{.Kind = graph::EditKind::AddNode,
		 .Name = boundary,
		 .NodeKind = boundary,
		 .Scope = graph::NodeScope::Frame}
	);
	document.Record({.Kind = graph::EditKind::Reads, .Target = facing, .Key = facing});
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(graph::Build(document, pipeline, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(renderer.SetPipeline(pipelineName, pipeline));
	screen.Camera.Pipeline = pipelineName;
	screen.Camera.CameraFrame = core::CFrame(Vector3(0, 6, 7));
	screen.Camera.Camera.FieldOfViewRadians = 0.9f;

	// All but flat when the device takes it, in a box with room to spare: its
	// mesh is then stretched far across its thin side, and that shape must not
	// decide how its faces are lit.
	scene::EnsureClassTree();
	World world;
	const ecs::Entity lattice = world.Sheet(32, 6.0f, core::CFrame(Vector3(0, 5, 0)));
	world.Hold(lattice, scene::ClothAnchorRegion::Edge);
	world.Store.GetMutable<scene::ClothGroup>(world.Groups[0])->Wind = Vector3(4, 0, 14);
	world.Store.GetMutable<scene::ClothGroup>(world.Groups[0])->Iterations = 2;
	screen.Drawn = lattice;
	for (int i = 0; i < 300; ++i)
		screen.Frame(world);
	REQUIRE(LastMeshDeformFrame(renderer).ClothParticles == 32 * 32);
	REQUIRE(LastMeshDeformFrame(renderer).Parts == 1);
	const auto image =
		test::CaptureResource(renderer, facing, 0, WIDTH, HEIGHT, test::ImageFormat::Rgba8Unorm);
	// Ten bits a channel, a world normal from -1 to 1.
	const auto at = [&](uint32_t x, uint32_t y) {
		uint32_t word = 0;
		std::memcpy(&word, image.Bytes.data() + y * image.RowStrideBytes + x * 4, sizeof(word));
		return Vector3(float(word & 1023u), float(word >> 10u & 1023u), float(word >> 20u & 1023u)) *
				   (2.0f / 1023.0f) -
			   Vector3(1, 1, 1);
	};
	// The sheet hangs from y = 8 before the eye, across the middle of the
	// picture. It bellies gently in the wind, so it faces the eye throughout
	// and turns little from one pixel to the next, the row of cells under the
	// pins included.
	const uint32_t pins = uint32_t(float(HEIGHT) * 0.5f * (1.0f - 2.0f / (7.0f * std::tan(0.45f))));
	float away = 1.0f, turn = 0.0f;
	for (uint32_t y = pins + 2; y < HEIGHT * 3 / 4; ++y)
		for (uint32_t x = WIDTH * 3 / 8; x < WIDTH * 5 / 8; ++x) {
			away = std::min(away, at(x, y).Z);
			turn = std::max(turn, std::sqrt((at(x, y) - at(x, y + 1)).MagnitudeSquared()));
		}
	CAPTURE(pins, away, turn);
	CHECK(away > 0.7f);
	CHECK(turn < 0.1f);
}
