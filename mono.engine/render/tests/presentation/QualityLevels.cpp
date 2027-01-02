// The player's `scene::QualityLevel` against worlds whose own distances were written by hand as
// far as the level has them. A level is right when nobody can tell the two pictures apart, and
// `Game` when it is as if there were no levels.

#include "../RenderFixture.hpp"
#include "../foliage/FoliageShapes.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "foliage/FoliageDevice.hpp"
#include "impostor/ImpostorLibrary.hpp"
#include "impostor/PartImpostors.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/groups/InstanceGroupView.hpp>
#include <engine/render/presentation/QualityScales.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.qualitylevels")
TEST_DEPENDS("engine.scene.player-graphics")

namespace {
	// The share of pixels a channel of which differs by more than `least`.
	double QualityApart(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, int least) {
		REQUIRE(a.size() == b.size());
		size_t count = 0;
		for (size_t at = 0; at < a.size(); at += 4) {
			int most = 0;
			for (size_t channel = 0; channel < 3; ++channel)
				most = std::max(most, std::abs(int(a[at + channel]) - int(b[at + channel])));
			count += most > least ? 1 : 0;
		}
		return double(count) / double(a.size() / 4);
	}

	// Trees with a colour for each level, low tufts, parts and the points of a group, in rows from
	// close by to far off.
	struct QualityStage {
		test::FixtureDevice Device;
		ecs::Store Store{"quality"};
		ecs::Entity Field, Tree, Tuft;
		std::vector<FoliageFieldView> Fields;
		std::vector<scene::DrawInstance> Rows;
		InstanceGroupView Group;
		SceneTarget Target{640, 400};
		OverlayImage Overlay;
		render::View View;

		QualityStage() {
			Device.Initialise();
			graph::RenderGraph graph;
			core::Name offender;
			const core::Name pipeline("quality");
			REQUIRE(
				graph::Build(graph::DefaultPbrDocument(), graph, offender) ==
				graph::PipelineDocumentStatus::Ok
			);
			REQUIRE(Device.Render.SetPipeline(pipeline, graph));

			scene::RegisterSceneClasses();
			Field = Store.CreateInstance(scene::FoliageFieldClass(), "Field");
			Store.Set(Field, scene::Transform{});
			constexpr std::array<std::array<float, 3>, 3> COLOURS{
				{{1, 1, 1}, {4, 0.7f, 0.3f}, {0.5f, 0.5f, 6}}
			};
			for (size_t level = 0; level < COLOURS.size(); ++level) {
				constexpr std::array<int, 3> KEEP{1, 3, 10};
				assets::MeshData mesh = test::FoliageTreeShape(48, KEEP[level]).Mesh;
				for (auto &colour : mesh.Attributes[0])
					for (size_t channel = 0; channel < 3; ++channel)
						colour[channel] = std::min(colour[channel] * COLOURS[level][channel], 1.0f);
				REQUIRE(Device.Render.AddMesh(core::Name("quality.tree" + std::to_string(level)), mesh));
			}
			REQUIRE(Device.Render.AddMesh(core::Name("quality.tuft"), test::FoliageGrassShape(24).Mesh));
			Tree = Store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
			Tuft = Store.CreateInstance(scene::FoliageSpeciesClass(), "Tuft");
			test::FoliageChance chance{23};
			std::vector<scene::FoliageInstance> trees, tufts;
			for (const ecs::Entity kind : {Tree, Tuft}) {
				Store.SetParent(kind, Field);
				auto &look = *Store.GetMutable<scene::FoliageSpecies>(kind);
				look.WindStrength = look.WindFlutter = look.AlphaCutoff = 0.0f;
			}
			for (int at = 0; at < 14; ++at) {
				const float away = -4.0f - 6.0f * float(at);
				for (const float side : {-9.0f, 9.0f})
					trees.push_back(
						scene::MakeFoliageInstance(
							core::CFrame({side + chance(-1.0f, 1.0f), 0.0f, away}), 0.8f
						)
					);
			}
			for (int at = 0; at < 3000; ++at)
				tufts.push_back(
					scene::MakeFoliageInstance(
						core::CFrame({chance(-5.0f, 5.0f), 0.0f, chance(-60.0f, 2.0f)}), 1.0f
					)
				);
			REQUIRE(scene::AddFoliage(Store, Field, core::Name("Tree"), trees));
			REQUIRE(scene::AddFoliage(Store, Field, core::Name("Tuft"), tufts));

			auto points = std::make_shared<std::vector<scene::InstancePoint>>();
			for (int at = 0; at < 10; ++at)
				points->push_back(
					scene::MakeInstancePoint(core::CFrame({5.5f, 1.0f, -3.0f - 5.0f * float(at)}))
				);
			scene::InstanceBlock &block = Group.Blocks.emplace_back();
			block.Minimum = points->back().Position;
			block.Maximum = points->front().Position;
			block.LargestScale = 1.0f;
			block.Key = 2;
			block.Points = std::move(points);
			Group.Source = ecs::Entity{900};

			View.World = 78;
			View.WorldName = core::Name("quality-world");
			View.Pipeline = pipeline;
			View.Target = &Target;
			View.OverrideLighting = true;
			View.Lighting.Direct = {1.9f, 1.75f, 1.4f};
			View.Lighting.Direction = core::Vector3{-0.62f, -0.55f, -0.35f}.Unit();
			View.Lighting.Ambient = {0.25f, 0.27f, 0.3f};
			View.Camera.FarPlane = 4000.0f;
			View.CameraFrame = core::CFrame::LookAt({0.0f, 6.0f, 9.0f}, {0.0f, 0.0f, -14.0f});
		}

		// The world as its author would have it, every distance by the scales of a level.
		void Author(const QualityScales &scales) {
			auto &tree = *Store.GetMutable<scene::FoliageSpecies>(Tree);
			for (size_t level = 0; level < 3; ++level)
				tree.Meshes[level] = core::Name("quality.tree" + std::to_string(level));
			tree.LodDistances = {24.0f * scales.Detail, 36.0f * scales.Detail, 0.0f};
			tree.ImpostorDistance = 52.0f * scales.Detail;
			tree.CullDistance = 500.0f;
			auto &tuft = *Store.GetMutable<scene::FoliageSpecies>(Tuft);
			tuft.Meshes[0] = core::Name("quality.tuft");
			tuft.CastShadow = false;
			tuft.ImpostorDistance = -1.0f;
			tuft.CullDistance = 50.0f * scales.Cover;
			CollectFoliage(Store, Fields);
			View.Foliage = Fields;

			Rows.clear();
			scene::DrawInstance ground;
			ground.Source = 1;
			ground.Frame.Position = {0.0f, -0.5f, 0.0f};
			ground.HalfExtent = {100.0f, 0.5f, 100.0f};
			ground.Tint = {0.5f, 0.48f, 0.42f};
			Rows.push_back(ground);
			scene::DrawInstance ball;
			ball.Mesh = core::Name(assets::BuiltinName(assets::BuiltinMesh::Sphere));
			ball.HalfExtent = {0.5f, 0.5f, 0.5f};
			ball.LodStrategyMode = scene::LodStrategy::Authored;
			ball.LodLevels = 2;
			ball.LodMeshes[0] = core::Name(assets::BuiltinName(assets::BuiltinMesh::Cube));
			scene::DrawInstance steps = ball;
			steps.LodTargetQuadArea = 0.001f;
			for (size_t level = 0; level < 3; ++level)
				steps.LodMinimumDistances[level] = (30.0f + float(level)) * scales.Detail;
			ball.LodTargetQuadArea = 1.6f / (scales.Detail * scales.Detail);
			scene::DrawInstance tower;
			tower.Mesh = core::Name("quality.tree0");
			tower.HalfExtent = {2.0f, 2.6f, 2.0f};
			tower.LodImpostorDistance = 40.0f * scales.Detail;
			const auto stand = [&](scene::DrawInstance row, const core::Vector3 &at) {
				row.Source = 1 + Rows.size();
				row.Frame.Position = at;
				Rows.push_back(row);
			};
			for (int at = 0; at < 10; ++at) {
				stand(steps, {-5.5f, 1.0f, -3.0f - 5.0f * float(at)});
				stand(ball, {-3.5f, 3.0f, -3.0f - 5.0f * float(at)});
			}
			for (const float away : {-22.0f, -34.0f, -46.0f})
				stand(tower, {0.0f, 2.6f, away});
			View.Instances = Rows;

			Group.Meshes = {};
			steps.Frame = {};
			Group.Meshes.emplace_back().Look = steps;
			Group.Finish(std::array{1.0f});
			View.Groups = {&Group, 1};

			View.Lighting.SunShadows.Distance = 100.0f * scales.Shadows;
			View.Lighting.SunShadows.FineDistance = 16.0f * scales.FineShadows;
		}

		const RendererAccess::Impl &State() {
			return *RendererAccess::State(Device.Render);
		}
		void Frames(int count) {
			for (int frame = 0; frame < count; ++frame)
				REQUIRE(Device.Render.Render({&View, 1}, Overlay, nullptr, false).Submitted);
		}
		// Impostors are baked over some frames, once a view may need them.
		void Bake() {
			Frames(3);
			for (int tries = 0; tries < 900 && State().Impostors->WorkSignature() != 0; ++tries) {
				Frames(1);
				SDL_Delay(1);
			}
		}
		std::vector<uint8_t> Take(const std::string &name) {
			Bake();
			if (const char *folder = std::getenv("QUALITY_PICTURES"))
				RequestSceneCapture(Device.Render, std::filesystem::path(folder) / (name + ".bmp"), 0);
			const uint64_t token = RequestSceneCapture(Device.Render, SceneCaptureRequest{.ViewSlot = 0});
			REQUIRE(Device.Render.Render({&View, 1}, Overlay, nullptr, true).Submitted);
			auto taken = TakeSceneCapture(Device.Render, token);
			REQUIRE(taken);
			return std::move(taken->Pixels);
		}
	};
}

TEST_CASE("a quality level scales what a world asks for and writes nothing into it", "[render][quality]") {
	using scene::QualityLevel;
	CHECK(QualityScalesOf(QualityLevel::Game) == QualityScales{});
	const QualityScales &low = QualityScalesOf(QualityLevel::Low),
						&medium = QualityScalesOf(QualityLevel::Medium),
						&high = QualityScalesOf(QualityLevel::High);
	for (const auto scale :
		 {&QualityScales::Detail,
		  &QualityScales::Cover,
		  &QualityScales::Shadows,
		  &QualityScales::FineShadows}) {
		CHECK(low.*scale < medium.*scale);
		CHECK(medium.*scale <= high.*scale);
		CHECK(medium.*scale <= 1.0f);
	}
	// Nothing grows past where a layer of vegetation ends, so there is nothing to draw there.
	CHECK(high.Cover == 1.0f);
	CHECK(low.FarGrass < medium.FarGrass);
	CHECK(low.Thinned > medium.Thinned);
	CHECK(high.Thinned == 0.0f);

	scene::RegisterSceneClasses();
	ecs::Store store("quality-world");
	const ecs::Entity lighting = store.CreateInstance(ecs::Classes::Find(core::Name("Lighting")), "Lighting");
	const scene::WorldLighting before = scene::LightingOf(store);
	CHECK(before.Quality == QualityLevel::Game);
	CHECK(QualityScalesOf(scene::QualityLevel(99)) == high);
	store.SetResource(scene::PlayerGraphics{.Quality = QualityLevel::Low});
	const scene::WorldLighting after = scene::LightingOf(store);
	CHECK(after.Quality == QualityLevel::Low);
	CHECK(after.SunShadows.Distance == before.SunShadows.Distance);
	CHECK(store.Get<scene::PlayerGraphics>(lighting) == nullptr);
	// A picture that stood still is drawn again at another level.
	CHECK(LightingPresentationSignature(before, {}) != LightingPresentationSignature(after, {}));
	store.SetResource(scene::PlayerGraphics{});
	CHECK(
		LightingPresentationSignature(before, {}) ==
		LightingPresentationSignature(scene::LightingOf(store), {})
	);
}

TEST_CASE("each quality level draws what a world of such distances would", "[render][quality][gpu]") {
	using scene::QualityLevel;
	QualityStage stage;
	if (!stage.Device.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	stage.Author({});
	const std::vector<uint8_t> asked = stage.Take("game");
	const auto impostors = [&] { return stage.State().PartImpostorDraws->Counts().Shown; };
	const uint32_t few = impostors();

	for (const QualityLevel level : {QualityLevel::Medium, QualityLevel::High, QualityLevel::Low}) {
		INFO(scene::NameOf(level));
		const QualityScales &scales = QualityScalesOf(level);
		// Live, with everything of the level before still held.
		stage.Author({});
		stage.View.Lighting.Quality = level;
		const std::vector<uint8_t> scaled = stage.Take(std::string(scene::NameOf(level)));
		CHECK(QualityApart(asked, scaled, 8) > 0.002);
		if (level == QualityLevel::Low) CHECK(impostors() > few);

		// Nobody can write down that every second tuft ends early, so those are compared apart.
		const ecs::Entity thinned = scales.Thinned > 0.0f ? stage.Tuft : ecs::NULL_ENTITY;
		const auto without = [&](const QualityScales &author, QualityLevel drawn, const std::string &name) {
			stage.Author(author);
			if (thinned != ecs::NULL_ENTITY) {
				stage.Store.GetMutable<scene::FoliageSpecies>(thinned)->CullDistance = 0.01f;
				CollectFoliage(stage.Store, stage.Fields);
				stage.View.Foliage = stage.Fields;
			}
			stage.View.Lighting.Quality = drawn;
			return stage.Take(name);
		};
		const std::string name(scene::NameOf(level));
		const auto alone = without({}, level, name + "-alone");
		const auto authored = without(scales, QualityLevel::Game, name + "-authored");
		CHECK(QualityApart(alone, authored, 8) < 0.001);
		if (thinned != ecs::NULL_ENTITY) {
			// Fewer tufts than without the thinning, but still some.
			stage.Author(scales);
			const auto full = stage.Take(name + "-full");
			const double all = QualityApart(full, authored, 12), some = QualityApart(scaled, authored, 12);
			INFO("tufts show by " << all << ", thinned by " << some);
			CHECK(some < 0.95 * all);
			CHECK(some > 0.4 * all);
		}
	}

	// Nothing of a level stays behind.
	stage.Author({});
	stage.View.Lighting.Quality = QualityLevel::Game;
	CHECK(QualityApart(asked, stage.Take("game-again"), 0) == 0.0);
}
