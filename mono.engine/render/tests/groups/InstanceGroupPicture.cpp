// The points of an `InstanceGroup` against ordinary parts that stand in the same places. A
// group is right when nobody can tell the pictures apart: materials, the shadows of the sun
// and of lamps, mirrors, levels of detail, a shader's own `Vertex` and motion.

#include "../StageFixture.hpp"
#include "../upscale/UpscaleFrame.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "groups/InstanceGroups.hpp"
#include "presentation/InstancePacking.hpp"
#include "raytrace/RayPoints.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/groups/InstanceGroupView.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/presentation/WrittenRows.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/CountedWork.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <random>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.instancegroup")
TEST_DEPENDS("engine.render.upscale")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr uint32_t WIDTH = 320, HEIGHT = 200;

	core::Name Builtin(assets::BuiltinMesh mesh) {
		return core::Name(assets::BuiltinName(mesh));
	}

	// A group as `CollectInstanceGroups` would hand it over.
	struct Group {
		InstanceGroupView View;
		std::vector<scene::InstancePoint> Points;
		std::vector<float> Weights;
		uint64_t Key = 1;

		Group() {
			View.Source = ecs::Entity{900};
			View.Seed = 7;
		}
		InstanceMeshView &Add(const scene::DrawInstance &look, uint32_t index, float weight = 1.0f) {
			InstanceMeshView &mesh = View.Meshes.emplace_back();
			mesh.Look = look;
			mesh.Look.Frame = {};
			mesh.Choice.Index = index;
			Weights.push_back(weight);
			return mesh;
		}
		void Finish() {
			View.Blocks.clear();
			for (size_t first = 0; first < Points.size(); first += scene::INSTANCE_BLOCK_POINTS) {
				const size_t count = std::min(scene::INSTANCE_BLOCK_POINTS, Points.size() - first);
				const auto part = std::span(Points).subspan(first, count);
				scene::InstanceBlock &block = View.Blocks.emplace_back();
				block.Points =
					std::make_shared<const std::vector<scene::InstancePoint>>(part.begin(), part.end());
				block.Minimum = block.Maximum = part[0].Position;
				for (const scene::InstancePoint &point : part) {
					const auto &at = point.Position;
					block.Minimum = {
						std::min(block.Minimum.X, at.X),
						std::min(block.Minimum.Y, at.Y),
						std::min(block.Minimum.Z, at.Z)
					};
					block.Maximum = {
						std::max(block.Maximum.X, at.X),
						std::max(block.Maximum.Y, at.Y),
						std::max(block.Maximum.Z, at.Z)
					};
					const core::Vector3 size =
						point.Scale == core::Vector3{} ? core::Vector3{1, 1, 1} : point.Scale;
					block.LargestScale = std::max({block.LargestScale, size.X, size.Y, size.Z});
				}
				block.Key = ++Key;
			}
			View.Finish(Weights);
		}
		// Every point as a part.
		void AsParts(std::vector<scene::DrawInstance> &rows) const {
			for (size_t at = 0; at < Points.size(); ++at) {
				scene::DrawInstance row;
				if (!InstancePointRow(View, at, row)) continue;
				row.Source = 10'000 + at;
				row.Variant = 0;
				rows.push_back(row);
			}
		}
	};

	// A small world to stand points in, drawn once with parts and once with the group.
	struct GroupStage : Stage {
		Group Many;

		GroupStage() : Stage(WIDTH, HEIGHT) {
			assets::TextureData checker;
			checker.Width = checker.Height = 8;
			checker.Format = assets::TextureFormat::RGBA8;
			for (uint32_t pixel = 0; pixel < 64; ++pixel) {
				const bool dark = (pixel / 8 + pixel) % 2 == 0;
				for (const int value : {dark ? 90 : 255, dark ? 200 : 255, dark ? 160 : 255, 255})
					checker.Pixels.push_back(std::byte(value));
			}
			REQUIRE(Fixture.Render.AddTexture(core::Name("group.checker"), checker));
			for (uint32_t pixel = 0; pixel < 64; ++pixel) {
				const std::array<int, 4> bent{pixel % 8 < 4 ? 90 : 166, 128, 230, 255};
				for (uint32_t channel = 0; channel < 4; ++channel)
					checker.Pixels[pixel * 4 + channel] = std::byte(bent[channel]);
			}
			REQUIRE(Fixture.Render.AddTexture(core::Name("group.normal"), checker));

			scene::DrawInstance floor;
			floor.Source = 1;
			floor.Texture = core::Name("stage.white");
			floor.Frame.Position = {0.0f, -0.5f, 0.0f};
			floor.HalfExtent = {14.0f, 0.5f, 14.0f};
			floor.Tint = {0.7f, 0.7f, 0.68f};
			Rows.push_back(floor);
			// The box of a group is roomier than those of its points, and the map of the sun is
			// fitted round all there is. A post in each picture keeps that the same.
			floor.Source = 2;
			floor.Frame.Position = {-13.5f, 3.0f, 13.5f};
			floor.HalfExtent = {0.2f, 7.0f, 0.2f};
			Rows.push_back(floor);
			View.CameraFrame = core::CFrame::LookAt({0.0f, 6.0f, 11.0f}, {0.0f, 0.5f, 0.0f});
			View.Lighting.Ambient = View.Lighting.OutdoorAmbient = {0.15f, 0.17f, 0.2f};
		}

		void Sun() {
			View.Lighting.Direct = {1.6f, 1.5f, 1.3f};
			View.Lighting.Direction = core::Vector3{0.62f, -0.75f, -0.35f}.Unit();
		}

		// Three looks at `count` places, all turned and sized otherwise.
		void Scatter(size_t count, float reach = 7.0f) {
			scene::DrawInstance ball;
			ball.Mesh = Builtin(assets::BuiltinMesh::Sphere);
			ball.Texture = core::Name("group.checker");
			ball.NormalMap = core::Name("group.normal");
			ball.HalfExtent = {0.35f, 0.5f, 0.35f};
			Many.Add(ball, 1, 2.0f);
			scene::DrawInstance crate = ball;
			crate.Mesh = Builtin(assets::BuiltinMesh::Cube);
			crate.HalfExtent = {0.45f, 0.3f, 0.6f};
			crate.Tint = {0.9f, 0.55f, 0.3f};
			crate.SpecularFactor = 0.4f;
			InstanceMeshView &crates = Many.Add(crate, 2);
			crates.MinimumScale = 0.6f;
			crates.MaximumScale = 1.5f;
			crates.Shade = 0.5f;
			scene::DrawInstance wedge = crate;
			wedge.Mesh = Builtin(assets::BuiltinMesh::Wedge);
			wedge.Texture = core::Name("stage.white");
			wedge.Tint = {0.3f, 0.5f, 0.95f};
			wedge.EmissiveStrength = 0.1f;
			wedge.CastShadow = false;
			Many.Add(wedge, 3);

			std::mt19937 random(5);
			std::uniform_real_distribution<float> share(-1.0f, 1.0f);
			for (size_t at = 0; at < count; ++at) {
				const glm::quat turn =
					glm::normalize(glm::quat(share(random), share(random), share(random), share(random)));
				const core::CFrame frame(
					{share(random) * reach, 1.3f + share(random), share(random) * reach}, turn
				);
				scene::InstancePoint point = scene::MakeInstancePoint(
					frame,
					{1.0f + 0.4f * share(random), 1.0f, 1.0f + 0.3f * share(random)},
					{0.8f + 0.2f * share(random), 0.9f, 0.8f},
					at % 5 == 0 ? uint32_t(1 + at % 3) : 0
				);
				if (at % 11 == 10) point.Mesh = scene::HIDDEN_INSTANCE_POINT;
				if (at % 7 == 6) point.Colour = 0, point.Scale = {};
				Many.Points.push_back(point);
			}
			Many.View.Frame = core::CFrame({0.4f, 0.1f, -0.3f}, glm::angleAxis(0.5f, glm::vec3(0, 1, 0)));
			Many.Finish();
		}

		enum class Shown { Nothing, Parts, Points };
		size_t Own = 0;
		// Frames drawn before a picture is taken. Light that is gathered over time wants more.
		int Settle = 3;
		// Puts the points in the world, or parts in their places.
		void Show(Shown what) {
			if (Own == 0) Own = Rows.size();
			Rows.resize(Own);
			View.Groups = {};
			if (what == Shown::Parts) Many.AsParts(Rows);
			if (what == Shown::Points) View.Groups = {&Many.View, 1};
		}
		HdrImage Take(Shown what, const std::string &name) {
			Show(what);
			for (int frame = 0; frame < Settle; ++frame)
				REQUIRE(Draw().Submitted);
			const HdrImage image = Capture("image-export");
			image.Save("group-" + name);
			return image;
		}
		// Holds the two pictures against each other, and both against one of neither.
		void Compare(const std::string &name, float shown = 0.02f, float apart = 0.004f) {
			const HdrImage nothing = Take(Shown::Nothing, name + "-nothing");
			const HdrImage parts = Take(Shown::Parts, name + "-parts");
			const HdrImage points = Take(Shown::Points, name + "-points");
			const float seen = DisplayError(parts, nothing), wrong = DisplayError(points, parts);
			INFO(name << ": the parts show by " << seen << ", the points are off by " << wrong);
			CHECK(seen > shown);
			CHECK(wrong < apart);
		}
	};
}

TEST_CASE("the points of a group look as parts in their places do", "[render][groups][gpu]") {
	GroupStage stage;
	if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	stage.Use(Raster());
	SECTION("under the sun, by rows that are the same") {
		stage.Sun();
		stage.Scatter(90);
		stage.Compare("sun");

		// The device's rows are those the packer writes for the parts, but for the last
		// word, and the rounding of the last bit of a colour.
		const std::vector<uint32_t> words =
			ReadInstanceGroupRows(stage.Fixture.Render, stage.Many.View.Source);
		REQUIRE(words.size() == stage.Many.Points.size() * GPU_INSTANCE_WORDS);
		const auto &state = RendererAccess::State(stage.Fixture.Render);
		for (size_t at = 0; at < stage.Many.Points.size(); ++at) {
			INFO("point " << at);
			const uint32_t *const row = &words[at * GPU_INSTANCE_WORDS];
			scene::DrawInstance part;
			if (!InstancePointRow(stage.Many.View, at, part)) {
				CHECK(row[GPU_INSTANCE_WORDS - 1] == 0);
				continue;
			}
			CHECK(row[GPU_INSTANCE_WORDS - 1] != 0);
			const GpuInstance packed = ToGpu(part, state->Meshes.Resolve(part.Mesh));
			uint32_t wanted[GPU_INSTANCE_WORDS];
			std::memcpy(wanted, &packed, sizeof(wanted));
			for (const size_t word : {0, 1, 2, 4, 5, 6, 7, 8, 9, 10})
				CHECK(std::abs(std::bit_cast<float>(row[word]) - std::bit_cast<float>(wanted[word])) < 1e-4f);
			for (int byte = 0; byte < 4; ++byte)
				CHECK(std::abs(int(row[3] >> byte * 8 & 255) - int(wanted[3] >> byte * 8 & 255)) <= 1);
			for (size_t word = 11; word < GPU_INSTANCE_WORDS - 1; ++word)
				CHECK(row[word] == wanted[word]);
		}
	}
	SECTION("in a world so wide that the sun has several maps") {
		stage.Sun();
		stage.Rows[0].HalfExtent = {1500.0f, 0.5f, 1500.0f};
		stage.View.Camera.FarPlane = 5000.0f;
		stage.Scatter(90);
		stage.Compare("cascade");
		// Far from the eye the wide maps have their shadows.
		stage.View.CameraFrame = core::CFrame::LookAt({0.0f, 90.0f, 170.0f}, {0.0f, 0.0f, 0.0f});
		stage.View.Camera.FieldOfViewRadians = 0.09f;
		// There a small part casts a coarse copy or an impostor, and a point its own mesh.
		stage.Compare("cascade far", 0.01f, 0.007f);
	}
	SECTION("by two lamps that throw shadows") {
		SceneLight lamp;
		lamp.Position = {2.0f, 5.0f, 1.0f};
		lamp.Range = 20.0f;
		lamp.Colour = {30.0f, 26.0f, 20.0f};
		lamp.Shadows = true;
		stage.Lights.push_back(lamp);
		lamp.Position = {-6.0f, 2.0f, -4.0f};
		lamp.Colour = {10.0f, 14.0f, 30.0f};
		stage.Lights.push_back(lamp);
		stage.Scatter(90);
		stage.Compare("lamps");
	}
	SECTION("in a mirror, behind the eye") {
		stage.Sun();
		stage.Scatter(90, 5.0f);
		stage.View.CameraFrame = core::CFrame::LookAt({0.0f, 3.0f, -9.0f}, {0.0f, 1.5f, -13.0f});
		scene::SurfacePane pane;
		pane.Centre = {0, 3, -12};
		pane.Normal = {0, 0, 1};
		pane.First = {5, 0, 0};
		pane.Second = {0, 3, 0};
		pane.FarPlane = stage.View.Camera.FarPlane;
		const auto eye = scene::ReflectCamera(pane, stage.View.CameraFrame, {});
		REQUIRE(eye.Renders);
		SurfaceView surface;
		surface.Frame = eye.Frame;
		surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
		surface.PaneCentre = pane.Centre;
		surface.PaneNormal = pane.Normal;
		surface.PaneFirst = pane.First;
		surface.PaneSecond = pane.Second;
		surface.PaneFar = pane.FarPlane;
		surface.Width = 640;
		surface.Height = 400;
		stage.View.Surfaces = {&surface, 1};
		scene::DrawInstance &mirror = stage.Add({0, 3, -12}, glm::quat(1, 0, 0, 0), {10, 6}, {1, 1, 1});
		mirror.Surface = 0;
		mirror.CastShadow = false;
		stage.Compare("mirror");
	}
}

TEST_CASE("rays meet the points of a group where parts would stand", "[render][groups][raytrace][gpu]") {
	GroupStage stage;
	if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	stage.Sun();
	stage.Scatter(90);
	// With the frame that is read, as many as the places within a pixel go round in.
	stage.Settle = 47;
	const char *const name = GENERATE("RayTracedQuality", "PathTraced");
	stage.Use(Preset(name, "set \"scale\" \"1\" \"upscale\"\n"));
	// The same parts drawn twice are as far apart: light gathered over time has its grain.
	constexpr float GRAIN = 0.018f;
	stage.Compare(name, 0.02f, GRAIN);

	// More points than rays meet: the nearest ones are still there.
	std::vector<scene::InstancePoint> far(MAXIMUM_RAY_POINTS);
	for (size_t at = 0; at < far.size(); ++at)
		far[at].Position = {float(at % 128) * 3.0f - 190.0f, -40.0f, 200.0f + float(at / 128) * 3.0f};
	const HdrImage few = stage.Take(GroupStage::Shown::Points, std::string(name) + "-few");
	stage.Many.Points.insert(stage.Many.Points.end(), far.begin(), far.end());
	stage.Many.Finish();
	const HdrImage many = stage.Take(GroupStage::Shown::Points, std::string(name) + "-many");
	CHECK(DisplayError(many, few) < GRAIN);
}

TEST_CASE("points choose levels and hide by distance as parts do", "[render][groups][lod][gpu]") {
	GroupStage stage;
	if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	stage.Use(Raster());
	stage.Sun();
	// Near a ball, further off a box, and past that nothing.
	scene::DrawInstance ball;
	ball.Mesh = Builtin(assets::BuiltinMesh::Sphere);
	ball.Texture = core::Name("group.checker");
	ball.HalfExtent = {0.5f, 0.5f, 0.5f};
	ball.LodStrategyMode = scene::LodStrategy::Authored;
	ball.LodLevels = 2;
	ball.LodMeshes[0] = Builtin(assets::BuiltinMesh::Cube);
	ball.LodTargetQuadArea = 0.001f;
	for (int level = 0; level < 3; ++level)
		ball.LodMinimumDistances[level] = 12.0f + float(level);
	ball.LodHideDistance = 17.0f;
	// In a map of the sun a part is always its finest level, and a point the one it is drawn as.
	ball.CastShadow = false;
	stage.Many.Add(ball, 1);
	for (const float z : {3.0f, 0.0f, -2.5f, -5.0f, -9.0f})
		for (int x = -2; x <= 2; ++x)
			stage.Many.Points.push_back(scene::MakeInstancePoint(core::CFrame({float(x) * 1.7f, 0.8f, z})));
	stage.Many.Finish();
	stage.Compare("levels");

	// The group's own distance hides sooner.
	const HdrImage whole = stage.Take(GroupStage::Shown::Points, "levels-whole");
	stage.Many.View.CullDistance = 9.0f;
	stage.Many.Finish();
	const HdrImage near = stage.Take(GroupStage::Shown::Points, "levels-near");
	CHECK(DisplayError(whole, near) > 0.02f);

	// Dust of a third of a pixel and less is left out, unless it glows.
	stage.Many.View.CullDistance = 0.0f;
	stage.Many.Points.clear();
	for (int at = 0; at < 4000; ++at)
		stage.Many.Points.push_back(
			scene::MakeInstancePoint(
				core::CFrame({float(at % 80) * 0.1f - 4.0f, 0.8f, 3.0f - float(at / 80) * 0.2f})
			)
		);
	ball.HalfExtent = {0.009f, 0.009f, 0.009f};
	ball.LodStrategyMode = scene::LodStrategy::None;
	ball.LodHideDistance = 0.0f;
	const HdrImage empty = stage.Take(GroupStage::Shown::Nothing, "dust-nothing");
	const auto dust = [&](float glow) {
		ball.EmissiveStrength = glow;
		stage.Many.View.Meshes = {};
		stage.Many.Weights.clear();
		stage.Many.Add(ball, 1);
		stage.Many.Finish();
		return DisplayError(
			stage.Take(GroupStage::Shown::Points, glow > 0.0f ? "dust-glows" : "dust"), empty
		);
	};
	CHECK(dust(0.0f) == 0.0f);
	CHECK(dust(20.0f) > 0.0001f);
}

TEST_CASE("points that change are drawn anew, and only where they changed", "[render][groups][gpu]") {
	GroupStage stage;
	if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	stage.Use(Raster());
	stage.Sun();
	stage.Scatter(90);
	using Shown = GroupStage::Shown;
	const auto same = [&](const char *what) {
		const HdrImage parts = stage.Take(Shown::Parts, std::string(what) + "-parts");
		const HdrImage points = stage.Take(Shown::Points, std::string(what) + "-points");
		INFO(what);
		CHECK(DisplayError(points, parts) < 0.004f);
	};
	same("first");
	// More of them than there was room for.
	for (int more = 0; more < 60; ++more) {
		scene::InstancePoint point = stage.Many.Points[size_t(more)];
		point.Position.Y += 1.0f;
		stage.Many.Points.push_back(point);
	}
	stage.Many.Finish();
	same("more");
	stage.Many.Points.resize(20);
	stage.Many.Finish();
	same("fewer");
	stage.Many.View.Meshes[0].Look.Tint = {1.0f, 0.1f, 0.1f};
	stage.Many.Finish();
	same("another colour");
	stage.Many.View.Meshes[0].Look.Mesh = Builtin(assets::BuiltinMesh::Cube);
	stage.Many.Finish();
	same("another mesh");
	stage.Many.View.Frame.Position.X += 1.0f;
	same("moved");
	// And one that is gone leaves nothing behind.
	const HdrImage nothing = stage.Take(Shown::Nothing, "gone");
	stage.Many.View.Meshes.clear();
	stage.Many.Weights.clear();
	stage.Many.Finish();
	CHECK(DisplayError(stage.Take(Shown::Points, "empty"), nothing) < 0.001f);
}

// The rows and the carriers behind them are kept as one list, of which only what was written is
// read again.
TEST_CASE("rows that are promised beside a group draw as those that are not", "[render][groups][gpu]") {
	const auto course = [](bool promised) {
		GroupStage stage;
		if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
		stage.Use(Raster());
		stage.Sun();
		stage.Scatter(90);
		for (int at = 0; at < 40; ++at) {
			scene::DrawInstance box;
			box.Source = uint64_t(100 + at);
			box.Texture = core::Name("stage.white");
			box.Frame.Position = {float(at % 8) * 2.5f - 9.0f, 0.4f, float(at / 8) * 2.5f - 7.0f};
			box.HalfExtent = {0.4f, 0.4f, 0.4f};
			box.Tint = {float(at % 5) / 5.0f, 0.5f, float(at % 3) / 3.0f};
			stage.Rows.push_back(box);
		}
		stage.View.Groups = {&stage.Many.View, 1};
		uint64_t revision = 1;
		WrittenRows written;
		std::vector<HdrImage> pictures;
		const auto shoot = [&] {
			stage.View.InstanceRevision = promised ? revision : 0;
			stage.View.Written = promised ? &written : nullptr;
			for (int frame = 0; frame < 3; ++frame)
				REQUIRE(stage.Draw().Submitted);
			pictures.push_back(stage.Capture("image-export"));
		};
		const auto tell = [&](std::initializer_list<uint32_t> rows, size_t had) {
			written = {};
			written.From = revision;
			written.To = ++revision;
			written.Had = uint32_t(had);
			written.Replaced = had != stage.Rows.size();
			for (const uint32_t row : rows)
				written.Add(row);
		};
		shoot();
		stage.Rows[20].Tint = {1.0f, 0.0f, 0.0f};
		tell({20}, stage.Rows.size());
		shoot();
		const size_t all = stage.Rows.size();
		stage.Rows[12] = stage.Rows.back();
		stage.Rows.pop_back();
		tell({12}, all);
		shoot();
		// One comes while the group has another mesh, and so another number of carriers.
		scene::DrawInstance tower = stage.Rows[20];
		tower.Source = 500;
		tower.Frame.Position = {0.0f, 2.0f, 4.0f};
		tower.HalfExtent = {0.3f, 2.0f, 0.3f};
		stage.Rows.push_back(tower);
		stage.Many.View.Meshes[1].Look.Mesh = Builtin(assets::BuiltinMesh::Sphere);
		stage.Many.Finish();
		tell({uint32_t(stage.Rows.size() - 1)}, stage.Rows.size() - 1);
		shoot();
		stage.Rows.back().Frame.Position.X = 2.0f;
		stage.Many.View.Frame.Position.X += 1.0f;
		tell({uint32_t(stage.Rows.size() - 1)}, stage.Rows.size());
		shoot();
		stage.View.Groups = {};
		shoot();
		stage.Rows[21].Transparency = 0.5f;
		tell({21}, stage.Rows.size());
		stage.View.Groups = {&stage.Many.View, 1};
		shoot();
		// Nobody says what was written.
		stage.Rows[22].Tint = {0.0f, 1.0f, 0.0f};
		written = {};
		++revision;
		shoot();
		return pictures;
	};
	const std::vector<HdrImage> promised = course(true), plain = course(false);
	REQUIRE(promised.size() == plain.size());
	for (size_t at = 0; at < plain.size(); ++at) {
		INFO("picture " << at);
		CHECK(DisplayError(promised[at], plain[at]) < 0.0005f);
		if (at > 0) CHECK(DisplayError(plain[at], plain[at - 1]) > 0.0005f);
	}
}

// Many groups go to the device together, so what is wrong with one shows in another's rows.
TEST_CASE("groups that change are sent as one, each to its own place", "[render][groups][gpu]") {
	GroupStage stage;
	if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	stage.Use(Raster());
	stage.Sun();
	std::vector<Group> groups(16);
	std::vector<InstanceGroupView> views;
	const auto fill = [&](size_t which, size_t count, float high) {
		Group &group = groups[which];
		group.Points.clear();
		for (size_t at = 0; at < count; ++at)
			group.Points.push_back(
				scene::MakeInstancePoint(
					core::CFrame(
						{float(which) * 0.8f - 6.0f,
						 high + float(at % 7) * 0.1f,
						 float(at % 40) * 0.25f - 5.0f}
					),
					{1.0f, 1.0f, 1.0f},
					{0.05f * float(which + 1), 0.5f, 0.7f}
				)
			);
		group.Finish();
	};
	scene::DrawInstance look;
	look.Texture = core::Name("stage.white");
	look.HalfExtent = {0.1f, 0.1f, 0.1f};
	for (size_t which = 0; which < groups.size(); ++which) {
		look.Mesh = Builtin(which % 2 == 0 ? assets::BuiltinMesh::Cube : assets::BuiltinMesh::Sphere);
		groups[which].Add(look, 1);
		groups[which].View.Source = ecs::Entity{900 + which};
		fill(which, 10 + which * 9, 0.5f);
	}
	size_t gone = groups.size();
	const auto &state = RendererAccess::State(stage.Fixture.Render);
	uint64_t sends = 0;
	// Draws a frame and holds the rows of every group against its points.
	const auto right = [&](const char *what, uint64_t sent) {
		views.clear();
		for (size_t which = 0; which < groups.size(); ++which)
			if (which != gone) views.push_back(groups[which].View);
		stage.View.Groups = views;
		const auto work =
			engine::testing::CountWork([&] { REQUIRE(stage.Draw().Submitted); })["render.groups.fields.sync"];
		INFO(what);
		CHECK(work.Visited == views.size());
		CHECK((work.Changed == 0) == (sent == 0));
		CHECK(state->Groups->Sends - sends == sent);
		sends = state->Groups->Sends;
		size_t wrong = 0;
		for (size_t which = 0; which < groups.size(); ++which) {
			if (which == gone) continue;
			const Group &group = groups[which];
			const std::vector<uint32_t> words =
				ReadInstanceGroupRows(stage.Fixture.Render, group.View.Source);
			REQUIRE(words.size() == group.Points.size() * GPU_INSTANCE_WORDS);
			for (size_t at = 0; at < group.Points.size(); ++at) {
				scene::DrawInstance part;
				REQUIRE(InstancePointRow(group.View, at, part));
				const core::Vector3 &place = part.Frame.Position;
				const uint32_t *const row = &words[at * GPU_INSTANCE_WORDS];
				const core::Vector3 found{
					std::bit_cast<float>(row[0]), std::bit_cast<float>(row[1]), std::bit_cast<float>(row[2])
				};
				wrong += (found - place).Magnitude() > 1e-4f || row[3] != group.Points[at].Colour ? 1 : 0;
			}
		}
		CHECK(wrong == 0);
	};
	right("all are new", 1);
	right("nothing changed", 0);
	fill(3, 500, 1.0f);
	fill(9, 4, 0.7f);
	fill(12, groups[12].Points.size(), 1.2f);
	right("one grew, one shrank, one moved", 1);
	right("and nothing after", 0);
	gone = 5;
	fill(6, 70, 0.9f);
	right("one is gone", 1);
	// Until its room is given back, and somebody else takes it.
	for (int frame = 0; frame < 250; ++frame)
		REQUIRE(stage.Draw().Submitted);
	CHECK(state->Groups->Fields.size() == groups.size() - 1);
	fill(7, 300, 1.1f);
	right("another has its room", 1);
	gone = groups.size();
	right("it is back", 1);
	// More than the buffer that stays may hold, and then again little.
	fill(2, 100'000, 0.4f);
	right("a crowd", 1);
	CHECK(state->Groups->StagingBytes < 100'000 * scene::INSTANCE_POINT_BYTES);
	fill(2, 20, 0.6f);
	right("and few again", 1);
	// What never arrived is sent again.
	for (const auto &field : state->Groups->Fields)
		field->Forget();
	right("after the device refused", 1);

	const HdrImage first = stage.Capture("image-export");
	for (int frame = 0; frame < 3; ++frame)
		REQUIRE(stage.Draw().Submitted);
	const HdrImage points = stage.Capture("image-export");
	points.Save("groups-as-one-points");
	CHECK(DisplayError(first, points) < 0.001f);
	stage.View.Groups = {};
	const size_t own = stage.Rows.size();
	for (const Group &group : groups)
		group.AsParts(stage.Rows);
	for (size_t row = own; row < stage.Rows.size(); ++row)
		stage.Rows[row].Source = 10'000 + row;
	for (int frame = 0; frame < 3; ++frame)
		REQUIRE(stage.Draw().Submitted);
	const HdrImage parts = stage.Capture("image-export");
	parts.Save("groups-as-one-parts");
	CHECK(DisplayError(points, parts) < 0.004f);
}

TEST_CASE(
	"points move in the motion image as parts do, by their shader too", "[render][groups][upscale][gpu]"
) {
	GroupStage stage;
	if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	const char *const source = "#pragma parameter float shift = 0\n"
							   "void Vertex(inout VertexInput v) {\n"
							   "	v.Position.y += shift * (1.0 + v.Value) + 0.3 * sin(v.Time * 2.0);\n"
							   "	if (v.Value > 0.0 && v.Random == 0.0) v.Position.y += 3.0;\n"
							   "}\n"
							   "void Surface(SurfaceInput i, inout SurfaceOutput o) {}\n";
	const ShaderAssembly assembled = AssembleShader("group.lift", source, {});
	INFO(assembled.Error);
	REQUIRE(assembled.Error.empty());
	ShaderCompiler compiler;
	const auto words = [&](const std::string &text, ShaderStage of) {
		if (text.empty()) return std::vector<uint32_t>{};
		ShaderCompilation compiled = compiler.Compile(text, of, "group.lift");
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		return std::move(compiled.SpirV);
	};
	std::vector<std::vector<uint32_t>> stages;
	for (const std::string &text : assembled.Vertex)
		stages.push_back(words(text, ShaderStage::Vertex));
	REQUIRE(stage.Fixture.Render.AddMaterialShader(
		core::Name("group.lift"),
		words(assembled.Forward, ShaderStage::Fragment),
		{},
		words(assembled.GBuffer, ShaderStage::Fragment),
		stages
	));
	stage.Sun();
	stage.Scatter(60);
	const bool lifted = GENERATE(false, true);
	const float value = 0.5f;
	if (lifted) {
		for (InstanceMeshView &mesh : stage.Many.View.Meshes) {
			mesh.Look.Shader = core::Name("group.lift");
			mesh.Look.MaterialParameterMask = 1;
			mesh.Look.MaterialParameters[0] = 0.4f;
		}
		for (scene::InstancePoint &point : stage.Many.Points)
			point.Value = value;
	}
	stage.Many.Finish();
	const std::vector<scene::InstancePoint> first = stage.Many.Points;
	const core::CFrame at = stage.Many.View.Frame;
	stage.Use(
		UpscaledFrame("temporal", 1.0f) + ExportNode("velocity-export", "velocity") +
		ExportNode("image-export", "upscaled")
	);

	// Some points move, then all do with their group, and each step is a frame.
	const auto film = [&](GroupStage::Shown what) {
		std::vector<HdrImage> steps;
		stage.Many.Points = first;
		stage.Many.View.Frame = at;
		stage.Many.Finish();
		double seconds = 0.25;
		const auto take = [&] {
			stage.Fixture.Render.SetAnimationTime(seconds);
			stage.Show(what);
			// A part has no value of its own, so its shift is what the points' comes to.
			if (what == GroupStage::Shown::Parts && lifted)
				for (size_t row = stage.Own; row < stage.Rows.size(); ++row)
					stage.Rows[row].MaterialParameters[0] *= 1.0f + value;
		};
		take();
		// Eight frames a film, so both films stand at the same places within a pixel.
		for (int frame = 0; frame < 5; ++frame)
			stage.Draw();
		for (int step = 0; step < 3; ++step) {
			if (step == 0)
				for (size_t point = 0; point < stage.Many.Points.size(); point += 2)
					stage.Many.Points[point].Position.X += 0.25f;
			else
				stage.Many.View.Frame =
					core::CFrame({0.1f, 0.05f, 0.0f}, glm::angleAxis(0.03f, glm::vec3(0, 1, 0))) *
					stage.Many.View.Frame;
			for (InstanceMeshView &mesh : stage.Many.View.Meshes)
				mesh.Look.MaterialParameters[0] += lifted ? 0.1f : 0.0f;
			stage.Many.Finish();
			seconds += 0.1;
			take();
			steps.push_back(stage.Capture("velocity-export"));
		}
		for (InstanceMeshView &mesh : stage.Many.View.Meshes)
			mesh.Look.MaterialParameters[0] -= lifted ? 0.3f : 0.0f;
		return steps;
	};
	const auto parts = film(GroupStage::Shown::Parts), points = film(GroupStage::Shown::Points);
	for (size_t step = 0; step < parts.size(); ++step) {
		size_t moving = 0, wrong = 0, still = 0;
		HdrImage apart = parts[step];
		for (size_t pixel = 0; pixel < parts[step].Pixels.size(); ++pixel) {
			const glm::vec2 size{float(WIDTH), float(HEIGHT)};
			const glm::vec2 wanted = glm::vec2(parts[step].Pixels[pixel]) * size;
			const glm::vec2 found = glm::vec2(points[step].Pixels[pixel]) * size;
			moving += glm::length(wanted) > 0.5f ? 1 : 0;
			wrong += glm::length(wanted - found) > 0.1f ? 1 : 0;
			still += glm::length(wanted - found) > 0.1f && glm::length(found) < 0.05f ? 1 : 0;
			apart.Pixels[pixel] =
				glm::vec4(glm::length(wanted), glm::length(found), glm::length(wanted - found), 0.0f) * 0.1f;
		}
		apart.Save(std::string("group-motion-") + (lifted ? "bent-" : "plain-") + std::to_string(step));
		INFO(
			(lifted ? "bent" : "plain") << ", step " << step << ": " << moving << " pixels move, " << wrong
										<< " wrongly, " << still << " of them not at all"
		);
		CHECK(moving > 1500);
		CHECK(wrong < moving / 100);
	}
}

TEST_CASE("a world's groups reach its view as handles", "[render][groups]") {
	scene::RegisterSceneClasses();
	ecs::Store store("instance-groups");
	const auto make = [&](const char *type, const char *name) {
		return store.CreateInstance(ecs::Classes::Find(core::Name(type)), name);
	};
	const ecs::Entity group = make("InstanceGroup", "School"), look = make("InstanceMesh", "Fish");
	store.SetParent(look, group);
	store.Set(group, scene::Transform{core::CFrame({3.0f, 0.0f, 0.0f})});
	std::vector<scene::InstancePoint> points(5000);
	for (size_t at = 0; at < points.size(); ++at)
		points[at].Position = {float(at), 0.0f, 0.0f};
	REQUIRE(scene::SetInstancePoints(store, group, points));
	std::vector<InstanceGroupView> groups;
	CollectInstanceGroups(store, groups);
	// Nothing to draw without a template.
	CHECK(groups.empty());

	scene::PartDesc description;
	description.Simulated = false;
	const ecs::Entity fish = scene::MakePart(store, description);
	auto mesh = *store.Get<scene::InstanceMesh>(look);
	mesh.Template = fish;
	store.Set(look, mesh);
	CollectInstanceGroups(store, groups);
	REQUIRE(groups.size() == 1);
	CHECK(groups[0].Source == group);
	CHECK(groups[0].Count() == points.size());
	CHECK(groups[0].Frame.Position == core::Vector3{3.0f, 0.0f, 0.0f});
	CHECK(groups[0].Bounds.Maximum.X == 4999.0f);
	REQUIRE(groups[0].Meshes.size() == 1);

	View view;
	view.WorldName = core::Name("instance-groups");
	const auto signature = [&] {
		view.Groups = groups;
		return ScenePresentationSignature(view, {});
	};
	const uint64_t still = signature();
	const auto kept = groups[0].Blocks[0].Points;
	CollectInstanceGroups(store, groups);
	CHECK(signature() == still);
	// One point in the second block moves, and the first block stays the same one.
	points[4500].Position.Y = 2.0f;
	REQUIRE(scene::WriteInstancePoints(store, group, 4500, std::span(points).subspan(4500, 1)));
	CollectInstanceGroups(store, groups);
	CHECK(signature() != still);
	CHECK(groups[0].Blocks[0].Points == kept);

	// A mesh that no point can be costs nothing.
	CHECK(groups[0].Draws(0));
	for (scene::InstancePoint &point : points)
		point.Mesh = 40;
	REQUIRE(scene::SetInstancePoints(store, group, points));
	CollectInstanceGroups(store, groups);
	CHECK_FALSE(groups[0].Draws(0));
	mesh.Index = 40;
	mesh.Weight = 0.0f;
	store.Set(look, mesh);
	CollectInstanceGroups(store, groups);
	CHECK(groups[0].Draws(0));

	auto off = *store.Get<scene::InstanceGroup>(group);
	off.Enabled = false;
	store.Set(group, off);
	CollectInstanceGroups(store, groups);
	CHECK(groups.empty());
}
