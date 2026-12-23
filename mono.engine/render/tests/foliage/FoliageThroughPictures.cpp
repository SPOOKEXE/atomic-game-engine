#include "../RenderFixture.hpp"
#include "FoliageShapes.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "foliage/FoliageDevice.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/testing/Suite.hpp>

#include <array>
#include <cmath>
#include <cstdlib>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.foliagethroughpictures");

namespace {
	// How two pictures of one thing agree, by what each changed in an empty scene.
	struct Agreement {
		size_t First = 0, Second = 0, Both = 0;
		// Mean difference of a channel where both drew, from 0 to 1.
		double Colour = 0.0;

		double Overlap() const {
			return double(Both) / double(std::max<size_t>(First + Second - Both, 1));
		}
	};

	Agreement Compare(
		const std::vector<uint8_t> &empty,
		const std::vector<uint8_t> &first,
		const std::vector<uint8_t> &second
	) {
		Agreement result;
		const auto apart = [&](const std::vector<uint8_t> &from, const std::vector<uint8_t> &to, size_t at) {
			int most = 0;
			for (size_t channel = 0; channel < 3; ++channel)
				most = std::max(most, std::abs(int(from[at + channel]) - int(to[at + channel])));
			return most;
		};
		for (size_t at = 0; at < empty.size(); at += 4) {
			const bool a = apart(empty, first, at) > 12, b = apart(empty, second, at) > 12;
			result.First += a, result.Second += b, result.Both += a && b;
			if (!a || !b) continue;
			for (size_t channel = 0; channel < 3; ++channel)
				result.Colour +=
					std::abs(int(first[at + channel]) - int(second[at + channel])) / (3.0 * 255.0);
		}
		result.Colour /= double(std::max<size_t>(result.Both, 1));
		return result;
	}
}

// The same blocks, once as parts and once as plants, where only a mirror or a
// mouth shows them. Parts there are right already, so plants have to match them
// in place, size and light.
TEST_CASE("mirrors, doorways and mouths show plants where they show parts", "[render][foliage][gpu]") {
	test::FixtureDevice device;
	device.Initialise();
	graph::RenderGraph graph;
	core::Name offender;
	const core::Name pipeline("foliage-pictures");
	REQUIRE(graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(device.Render.SetPipeline(pipeline, graph));

	const core::Name block("foliage-pictures.block"), white("foliage-pictures.white");
	test::FoliageShape shape;
	shape.Box({-0.8f, 0.0f, -0.5f}, {0.8f, 3.0f, 0.5f}, {1.0f, 1.0f, 1.0f});
	shape.Mesh.Attributes = {};
	shape.Mesh.ComputeBounds();
	REQUIRE(device.Render.AddMesh(block, shape.Mesh));
	assets::TextureData texel;
	texel.Width = texel.Height = 1;
	texel.Format = assets::TextureFormat::RGBA8;
	texel.Pixels.assign(4, std::byte{255});
	REQUIRE(device.Render.AddTexture(white, texel));

	scene::RegisterSceneClasses();
	ecs::Store store("foliage-pictures");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Block");
	store.SetParent(species, field);
	{
		auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
		look.Meshes[0] = block;
		look.WindStrength = look.WindFlutter = look.Translucency = look.AlphaCutoff = 0.0f;
		look.ImpostorDistance = -1.0f;
		look.Roughness = 0.65f;
	}

	SceneTarget target{512, 320};
	OverlayImage overlay;
	View view;
	view.World = 61;
	view.WorldName = core::Name("foliage-pictures-world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FarPlane = 400.0f;
	view.CameraFrame = core::CFrame::LookAt({0.0f, 2.0f, 6.0f}, {0.0f, 2.0f, 0.0f});
	view.OverrideLighting = true;
	view.Lighting.Direct = {1.2f, 1.1f, 1.0f};
	view.Lighting.Direction = core::Vector3{-0.4f, -0.8f, -0.45f}.Unit();
	view.Lighting.Ambient = {0.25f, 0.27f, 0.3f};

	const auto ground = [](uint64_t source, float x) {
		scene::DrawInstance row;
		row.Source = source;
		row.Frame.Position = {x, -0.5f, 0.0f};
		row.HalfExtent = {60.0f, 0.5f, 60.0f};
		row.Tint = {0.35f, 0.33f, 0.3f};
		return row;
	};
	constexpr std::array TINTS{
		core::Color3{0.9f, 0.25f, 0.1f}, core::Color3{0.15f, 0.7f, 0.2f}, core::Color3{0.2f, 0.35f, 0.95f}
	};
	// Three blocks in a row across the line of sight, some way past `x`, `z`.
	const auto places = [&](float x, float z) {
		std::array<core::CFrame, TINTS.size()> frames;
		for (size_t at = 0; at < frames.size(); ++at) {
			frames[at] = core::CFrame::Angles(0.0f, 0.5f + float(at), 0.0f);
			frames[at].Position = {x + (float(at) - 1.0f) * 3.2f, 0.0f, z};
		}
		return frames;
	};
	std::vector<FoliageFieldView> fields;
	const auto take = [&](std::vector<scene::DrawInstance> rows, const char *name) {
		view.Instances = rows;
		view.Foliage = fields;
		for (int frame = 0; frame < 3; ++frame)
			REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, false).Submitted);
		if (const char *folder = std::getenv("FOLIAGE_PICTURES"))
			RequestSceneCapture(device.Render, std::filesystem::path(folder) / name, 0);
		const uint64_t token = RequestSceneCapture(device.Render, SceneCaptureRequest{.ViewSlot = 0});
		REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, true).Submitted);
		auto taken = TakeSceneCapture(device.Render, token);
		REQUIRE(taken);
		return std::move(taken->Pixels);
	};
	const auto compare = [&](std::vector<scene::DrawInstance> rows, float x, float z, std::string name) {
		INFO(name);
		const auto at = places(x, z);
		REQUIRE(scene::SetFoliageBatches(store, field, {}));
		CollectFoliage(store, fields);
		const auto empty = take(rows, (name + "-empty.bmp").c_str());

		std::vector<scene::FoliageInstance> plants;
		for (size_t index = 0; index < at.size(); ++index)
			plants.push_back(scene::MakeFoliageInstance(at[index], 1.0f, TINTS[index]));
		REQUIRE(scene::AddFoliage(store, field, core::Name("Block"), plants));
		CollectFoliage(store, fields);
		const auto planted = take(rows, (name + "-plants.bmp").c_str());
		// They are nowhere the camera itself looks.
		const auto &counts = RendererAccess::State(device.Render)->Foliage->Counts();
		CHECK(counts.Draws[size_t(FoliageEye::Camera)] == 0);

		REQUIRE(scene::SetFoliageBatches(store, field, {}));
		CollectFoliage(store, fields);
		for (size_t index = 0; index < at.size(); ++index) {
			scene::DrawInstance row;
			row.Source = 500 + index;
			row.Mesh = block;
			row.Texture = white;
			row.Frame = at[index];
			row.Frame.Position.Y = 1.5f;
			row.HalfExtent = {0.8f, 1.5f, 0.5f};
			row.Tint = TINTS[index];
			rows.push_back(row);
		}
		const auto built = take(rows, (name + "-parts.bmp").c_str());
		const Agreement seen = Compare(empty, planted, built);
		INFO(
			"plants changed " << seen.First << " pixels, parts " << seen.Second << ", overlap "
							  << seen.Overlap() << ", colour " << seen.Colour
		);
		CHECK(seen.Second > 250);
		CHECK(seen.Overlap() > 0.95);
		CHECK(seen.Colour < 0.03);
	};

	SECTION("a mirror shows the ones behind the camera") {
		scene::SurfacePane pane;
		pane.Centre = {0.0f, 2.0f, -3.0f};
		pane.Normal = {0.0f, 0.0f, 1.0f};
		pane.First = {5.0f, 0.0f, 0.0f};
		pane.Second = {0.0f, 2.0f, 0.0f};
		const auto eye = scene::ReflectCamera(pane, view.CameraFrame, {});
		REQUIRE(eye.Renders);
		SurfaceView surface;
		surface.Frame = eye.Frame;
		surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
		surface.PaneCentre = pane.Centre;
		surface.PaneNormal = pane.Normal;
		surface.PaneFirst = pane.First;
		surface.PaneSecond = pane.Second;
		surface.Width = 640;
		surface.Height = 256;
		view.Surfaces = {&surface, 1};
		scene::DrawInstance mirror;
		mirror.Source = 2;
		mirror.Frame.Position = {0.0f, 2.0f, -3.05f};
		mirror.HalfExtent = {5.0f, 2.0f, 0.05f};
		mirror.Surface = 0;
		compare({ground(1, 0.0f), mirror}, 0.0f, 12.0f, "mirror");
	}
	scene::WormholeState pair;
	pair.FrameA = core::CFrame{core::Vector3{0.0f, 2.0f, 0.0f}};
	pair.FrameB = core::CFrame{core::Vector3{200.0f, 2.0f, 0.0f}};
	pair.EntityA = 71;
	pair.EntityB = 72;
	view.Lighting.WormholeCount = 1;
	SECTION("a flat doorway shows the ones past its other side") {
		pair.Shape = scene::WormholeShape::Box;
		pair.Size = {3.0f, 1.9f, 0.01f};
		pair.Depth = 0.01f;
		pair.Softness = 0.01f;
		view.Lighting.Wormholes[0] = pair;
		compare({ground(1, 0.0f), ground(2, 200.0f)}, 200.0f, -5.0f, "doorway");
		// Far as it stands, a flat camera sees them as large as from near.
		view.Camera.Projection = scene::CameraProjection::Orthographic;
		view.Camera.OrthographicSize = 6.0f;
		store.GetMutable<scene::FoliageSpecies>(species)->CullDistance = 20.0f;
		compare({ground(1, 0.0f), ground(2, 200.0f)}, 200.0f, -5.0f, "doorway-flat");
	}
	SECTION("a round mouth shows them in its picture of the other side") {
		pair.Shape = scene::WormholeShape::Sphere;
		pair.Size = {1.7f, 1.7f, 1.7f};
		pair.Depth = 0.3f;
		pair.Softness = 0.1f;
		view.Lighting.Wormholes[0] = pair;
		compare({ground(1, 0.0f), ground(2, 200.0f)}, 200.0f, -6.0f, "mouth");
	}
}
