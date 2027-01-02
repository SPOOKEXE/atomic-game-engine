#include "../PictureScenes.hpp"
#include "../RenderFixture.hpp"
#include "FoliageShapes.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "foliage/FoliageDevice.hpp"
#include "impostor/ImpostorLibrary.hpp"
#include "impostor/PartImpostors.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.foliagethroughpictures");

namespace {
	// Whether the pictures of a frame draw impostors. A mouth's own round pictures may do
	// so where the doorway in front does not.
	enum class Impostors : uint8_t { None, Some, Any };

	// How far a channel is from the empty scene where a thing is seen. A doorway also sheds the light
	// of what stands behind it on the ground before it, which is some 14 of 255 over thousands of pixels.
	constexpr int SEEN = 20;

	// How two pictures of one thing agree, by what each changed in an empty scene.
	struct Agreement {
		size_t First = 0, Second = 0, Both = 0;
		// Pixels where one shows a thing and the other something else.
		size_t Apart = 0;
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
			const bool a = apart(empty, first, at) > SEEN, b = apart(empty, second, at) > SEEN;
			result.First += a, result.Second += b, result.Both += a && b;
			result.Apart += apart(first, second, at) > 40;
			if (!a || !b) continue;
			for (size_t channel = 0; channel < 3; ++channel)
				result.Colour +=
					std::abs(int(first[at + channel]) - int(second[at + channel])) / (3.0 * 255.0);
		}
		result.Colour /= double(std::max<size_t>(result.Both, 1));
		return result;
	}

	scene::DrawInstance Ground(uint64_t source, float x) {
		scene::DrawInstance row;
		row.Source = source;
		row.Frame.Position = {x, -0.5f, 0.0f};
		row.HalfExtent = {60.0f, 0.5f, 60.0f};
		row.Tint = {0.35f, 0.33f, 0.3f};
		return row;
	}
}

// The same three trees in one place, as plants and as parts, as meshes and as impostors,
// where only a mirror, a doorway or a mouth shows them. The trees are not the same from their
// left and their right, and each has a colour of its own, so one that is flipped or swapped
// shows. Nothing else wants their atlases, so a picture has to ask for them: a mouth
// first, which is drawn after the impostors have been worked on.
TEST_CASE(
	"mirrors, doorways and mouths show plants and parts, also as impostors",
	"[render][foliage][impostor][gpu]"
) {
	test::FixtureDevice device;
	device.Initialise();
	graph::RenderGraph graph;
	core::Name offender;
	const core::Name pipeline("foliage-pictures"), tree("foliage-pictures.tree"),
		white("foliage-pictures.white");
	REQUIRE(graph::Build(graph::DefaultPbrDocument(), graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(device.Render.SetPipeline(pipeline, graph));
	test::FoliageShape shape = test::FoliageTreeShape(9);
	// A part does not read a vertex's colour, so neither has one.
	shape.Mesh.Attributes = {};
	REQUIRE(device.Render.AddMesh(tree, shape.Mesh));
	assets::TextureData texel;
	texel.Width = texel.Height = 1;
	texel.Format = assets::TextureFormat::RGBA8;
	texel.Pixels.assign(4, std::byte{255});
	REQUIRE(device.Render.AddTexture(white, texel));

	scene::RegisterSceneClasses();
	ecs::Store store("foliage-pictures");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
	store.SetParent(species, field);
	{
		auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
		look.Meshes[0] = tree;
		look.WindStrength = look.WindFlutter = look.Translucency = look.AlphaCutoff = 0.0f;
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
	auto &state = *RendererAccess::State(device.Render);

	constexpr std::array TINTS{
		core::Color3{0.9f, 0.25f, 0.1f}, core::Color3{0.15f, 0.7f, 0.2f}, core::Color3{0.2f, 0.35f, 0.95f}
	};
	// A mouth is drawn at least every fourth frame.
	constexpr int STILL_FRAMES = 5;
	std::vector<FoliageFieldView> fields;
	const auto take =
		[&](const std::vector<scene::DrawInstance> &rows, Impostors expected, const std::string &name) {
			view.Instances = rows;
			view.Foliage = fields;
			// The most parts and species a frame drew as impostors in its pictures. A still
			// mirror is not drawn again, and draws none in the frames after.
			uint32_t drawn = 0;
			for (int still = 0, frame = 0; still < STILL_FRAMES; ++frame) {
				REQUIRE(frame < 900);
				REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, false).Submitted);
				drawn = std::max(drawn, state.PartImpostorDraws->Counts().Pictured);
				if (!fields.empty()) drawn = std::max(drawn, state.Foliage->Counts().PictureImpostors);
				const bool done =
					state.Impostors->WorkSignature() == 0 && (drawn != 0 || expected != Impostors::Some);
				still = done ? still + 1 : 0;
				if (!done) SDL_Delay(1);
			}
			if (expected != Impostors::Any) CHECK((drawn != 0) == (expected == Impostors::Some));
			if (const char *folder = std::getenv("FOLIAGE_PICTURES"))
				RequestSceneCapture(device.Render, std::filesystem::path(folder) / (name + ".bmp"), 0);
			const uint64_t token = RequestSceneCapture(device.Render, SceneCaptureRequest{.ViewSlot = 0});
			REQUIRE(device.Render.Render({&view, 1}, overlay, nullptr, true).Submitted);
			auto taken = TakeSceneCapture(device.Render, token);
			REQUIRE(taken);
			return std::move(taken->Pixels);
		};
	// The trees stand in a row with `middle` in it. `away` is how far the eye is from
	// there when a hand-over is to be looked at too. `cut` says that the plane of the
	// picture goes through all of them, so all stay meshes.
	const auto compare = [&](const std::vector<scene::DrawInstance> &land,
							 core::Vector3 middle,
							 float size,
							 const std::string &name,
							 float away = 0.0f,
							 bool cut = false) {
		INFO(name);
		std::array<core::CFrame, TINTS.size()> at;
		for (size_t index = 0; index < at.size(); ++index) {
			at[index] = core::CFrame::Angles(0.0f, 0.5f + float(index), 0.0f);
			at[index].Position = middle + core::Vector3{(float(index) - 1.0f) * 3.6f * size, 0.0f, 0.0f};
		}
		// With an impostor from `distance` on, or never.
		const auto seen = [&](bool planted, float distance, const char *what) {
			std::vector<scene::DrawInstance> rows = land;
			REQUIRE(scene::SetFoliageBatches(store, field, {}));
			if (planted) {
				std::vector<scene::FoliageInstance> plants;
				for (size_t index = 0; index < at.size(); ++index)
					plants.push_back(scene::MakeFoliageInstance(at[index], size, TINTS[index]));
				store.GetMutable<scene::FoliageSpecies>(species)->ImpostorDistance = distance;
				REQUIRE(scene::AddFoliage(store, field, core::Name("Tree"), plants));
			}
			const core::Vector3 centre = (shape.Mesh.Minimum + shape.Mesh.Maximum) * 0.5f;
			for (size_t index = 0; index < at.size() && !planted; ++index) {
				scene::DrawInstance &row = rows.emplace_back();
				row.Source = 500 + index;
				row.Mesh = tree;
				row.Texture = white;
				row.Tint = TINTS[index];
				row.Frame = at[index];
				row.Frame.Position = at[index].PointToWorldSpace(centre * size);
				row.HalfExtent = (shape.Mesh.Maximum - shape.Mesh.Minimum) * (0.5f * size);
				row.LodImpostorDistance = distance;
			}
			CollectFoliage(store, fields);
			const Impostors expected = distance <= 0.0f ? Impostors::None
									   : cut			? Impostors::Any
														: Impostors::Some;
			return take(rows, expected, name + (planted ? "-plants" : "-parts") + what);
		};
		REQUIRE(scene::SetFoliageBatches(store, field, {}));
		CollectFoliage(store, fields);
		const auto empty = take(land, Impostors::None, name + "-empty");
		const auto agree = [&](const char *what,
							   const std::vector<uint8_t> &first,
							   const std::vector<uint8_t> &second,
							   double overlap,
							   double colour) {
			const Agreement both = Compare(empty, first, second);
			if (std::getenv("FOLIAGE_PICTURES") != nullptr)
				std::printf(
					"%s, %s: %zu and %zu pixels, overlap %.3f, colour %.3f, apart %zu\n",
					name.c_str(),
					what,
					both.First,
					both.Second,
					both.Overlap(),
					both.Colour,
					both.Apart
				);
			INFO(
				what << " changed " << both.First << " and " << both.Second << " pixels, overlap "
					 << both.Overlap() << ", colour " << both.Colour
			);
			CHECK(both.First > 250);
			CHECK(both.Overlap() > overlap);
			CHECK(both.Colour < colour);
			return both;
		};
		std::array<std::vector<uint8_t>, 2> meshes;
		for (const bool planted : {false, true}) {
			std::vector<uint8_t> &mesh = meshes[planted];
			mesh = seen(planted, -1.0f, "-mesh");
			const auto impostor = seen(planted, 0.5f, "-impostor");
			const char *const what = planted ? "plants, mesh and impostor" : "parts, mesh and impostor";
			const Agreement whole =
				cut ? agree(what, mesh, impostor, 0.0, 0.03) : agree(what, mesh, impostor, 0.75, 0.12);
			// Only their shadows, and what the camera itself sees of a part that comes
			// through, may be drawn from an atlas. A tree with holes is 1100 pixels or more.
			if (cut) CHECK(whole.Apart < 700);
			if (away > 0.0f) {
				// A plant counts its distances in its own size.
				const float middle = away / (1.0f - 0.5f * scene::IMPOSTOR_FADE) / (planted ? size : 1.0f);
				const auto changing = seen(planted, middle, "-changing");
				CHECK(Compare(empty, impostor, changing).Colour > 0.002);
				CHECK(Compare(empty, mesh, changing).Colour > 0.002);
				agree("mesh and hand-over", mesh, changing, whole.Overlap() - 0.02, whole.Colour + 0.005);
			}
			// The switch of Studio's View menu marks the pixels an impostor drew.
			device.Render.SetImpostorView(true, false);
			const auto marked = seen(planted, 0.5f, "-marked");
			device.Render.SetImpostorView(false, false);
			INFO((planted ? "plants" : "parts") << " marked");
			CHECK((cut && planted ? Compare(empty, impostor, marked).Apart < 20
								  : Compare(empty, impostor, marked).Colour > (cut ? 0.0 : 0.1)));
		}
		// A doorway shows the front of a part that goes through it another way.
		if (!cut) agree("plants and parts", meshes[1], meshes[0], 0.75, 0.09);
		// A world without a field does not show the plants of the frame before.
		fields.clear();
		CHECK(Compare(empty, take(land, Impostors::None, name + "-gone"), empty).First == 0);
	};

	const std::vector<scene::DrawInstance> lands{Ground(1, 0.0f), Ground(2, 200.0f)};
	view.Lighting.WormholeCount = 1;
	view.Lighting.Wormholes[0] = test::PassageScene(
		scene::WormholeShape::Sphere, {0.0f, 2.0f, 0.0f}, {200.0f, 2.0f, 0.0f}, {1.7f, 1.7f}
	);
	compare(lands, {200.0f, 0.0f, -3.5f}, 0.7f, "mouth");
	view.Lighting.Wormholes[0] =
		test::PassageScene(scene::WormholeShape::Box, {0.0f, 2.0f, 0.0f}, {200.0f, 2.0f, 0.0f}, {3.0f, 1.9f});
	compare(lands, {200.0f, 0.0f, -5.0f}, 0.7f, "doorway", 11.2f);
	// The doorway's plane goes through them.
	compare(lands, {200.0f, 0.0f, -0.2f}, 0.5f, "doorway-cut", 0.0f, true);
	{
		view.Lighting.WormholeCount = 0;
		const test::MirrorScene mirror(view.CameraFrame, {0.0f, 2.0f, -3.0f}, 5.0f, 2.0f, 640, 256);
		view.Surfaces = {&mirror.Surface, 1};
		// A mesh that arrives anew has a new atlas, so a mirror asks for one by itself too.
		REQUIRE(device.Render.AddMesh(tree, shape.Mesh));
		compare({Ground(1, 0.0f), mirror.Part}, {0.0f, 0.0f, 9.0f}, 0.8f, "mirror");
		view.Surfaces = {};
		view.Lighting.WormholeCount = 1;
	}
	// Far as it stands, a flat camera sees them as large as from near.
	view.Camera.Projection = scene::CameraProjection::Orthographic;
	view.Camera.OrthographicSize = 6.0f;
	store.GetMutable<scene::FoliageSpecies>(species)->CullDistance = 20.0f;
	compare(lands, {200.0f, 0.0f, -5.0f}, 0.7f, "doorway-flat");
}
