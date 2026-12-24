// Parts that end in an impostor, inside whole frames on a real device: that they
// look like their mesh, when they change over, what they cost, and that their
// motion and their textures are followed.

#include "impostor/PartImpostors.hpp"

#include "../StageFixture.hpp"
#include "../foliage/FoliageShapes.hpp"
#include "../upscale/UpscaleFrame.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "nodes/SunCasters.hpp"

#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

TEST_SUITE_ID("engine.render.partimpostors");
TEST_DEPENDS("engine.render.impostorpicture")

namespace {
	// The same mesh with its leaves and its wood as two materials, because a part
	// does not read vertex colours.
	FoliageShape Painted(FoliageShape shape) {
		std::array<std::vector<uint32_t>, 2> runs;
		for (size_t at = 0; at + 2 < shape.Mesh.Indices.size(); at += 3) {
			const bool leaf = shape.Mesh.Attributes[1][shape.Mesh.Indices[at]][3] > 0.95f;
			for (size_t corner = 0; corner < 3; ++corner)
				runs[leaf].push_back(shape.Mesh.Indices[at + corner]);
		}
		constexpr std::array<std::array<float, 4>, 2> COLOURS{
			{{0.42f, 0.24f, 0.12f, 1.0f}, {0.16f, 0.42f, 0.07f, 1.0f}}
		};
		shape.Mesh.Indices.clear();
		for (size_t run = 0; run < runs.size(); ++run) {
			if (runs[run].empty()) continue;
			assets::Submesh &part = shape.Mesh.Submeshes.emplace_back();
			part.FirstIndex = uint32_t(shape.Mesh.Indices.size());
			part.IndexCount = uint32_t(runs[run].size());
			std::ranges::copy(COLOURS[run], std::begin(part.BaseColour));
			shape.Mesh.Indices.insert(shape.Mesh.Indices.end(), runs[run].begin(), runs[run].end());
		}
		return shape;
	}

	struct PartImpostorStage : Stage {
		PartImpostorStage(uint32_t width, uint32_t height) : Stage(width, height) {
			if (std::getenv("ATOMIC_STAGE_SHOTS") != nullptr) core::Log::SetLevel(core::LogLevel::Debug);
			View.Lighting.Ambient = View.Lighting.OutdoorAmbient = {0.35f, 0.4f, 0.5f};
			View.Lighting.Direct = {1.3f, 1.2f, 1.0f};
			View.Lighting.Direction = {0.4f, -0.7f, -0.6f};
			View.Camera.FarPlane = 4000.0f;
			Use(graph::Write(graph::DefaultPbrDocument()) + ExportNode("image-export", "wormholed"));
		}

		void Know(const char *name, const FoliageShape &shape) {
			REQUIRE(Fixture.Render.AddMesh(core::Name(name), shape.Mesh));
		}

		scene::DrawInstance &Stand(const char *mesh, glm::vec3 at, glm::quat turn, glm::vec3 half) {
			scene::DrawInstance &row = Add(at, turn, {1.0f, 1.0f}, {1.0f, 1.0f, 1.0f});
			row.Mesh = core::Name(mesh);
			row.HalfExtent = {half.x, half.y, half.z};
			row.CastShadow = false;
			return row;
		}

		const ImpostorLibrary &Library() {
			const auto &library = RendererAccess::State(Fixture.Render)->Impostors;
			REQUIRE(library != nullptr);
			return *library;
		}
		const PartImpostorCounts &Counts() {
			return RendererAccess::State(Fixture.Render)->PartImpostorDraws->Counts();
		}

		// Draws until nothing is asked for that is still to be answered.
		void Settle() {
			Draw();
			for (int frame = 0; frame < 900 && Library().WorkSignature() != 0; ++frame) {
				Draw();
				SDL_Delay(1);
			}
			REQUIRE(Library().WorkSignature() == 0);
			Draw();
		}
	};
}

TEST_CASE("a far part is drawn as the impostor of its mesh", "[render][impostor][gpu]") {
	PartImpostorStage stage(640, 360);
	stage.Know("impostor.tree", Painted(FoliageTreeShape(9)));
	stage.Know("impostor.ring", FoliageRingShape());
	stage.Know("impostor.crate", FoliageCrateShape());
	stage.Know("impostor.tower", FoliageTowerShape());
	stage.Add({0, 0, -40}, glm::quat(1, 0, 0, 0), {200, 120}, {0.5f, 0.6f, 0.75f});
	// Every turn, three shapes of box and a few tints of each mesh.
	constexpr int COLUMNS = 8, ROWS = 4;
	FoliageChance chance{17};
	const std::array<const char *, 4> meshes{
		"impostor.tree", "impostor.ring", "impostor.crate", "impostor.tower"
	};
	for (int at = 0; at < COLUMNS * ROWS; ++at) {
		const core::Vector3 axis = chance.Direction();
		const glm::quat turn = glm::angleAxis(chance(0.0f, 6.28f), glm::vec3(axis.X, axis.Y, axis.Z));
		const glm::vec3 half(chance(0.8f, 1.2f), chance(0.8f, 1.5f), chance(0.8f, 1.2f));
		scene::DrawInstance &row = stage.Stand(
			meshes[size_t(at / COLUMNS)],
			{(float(at % COLUMNS) - 3.5f) * 4.4f, (float(at / COLUMNS) - 1.5f) * 4.4f, -14.0f},
			turn,
			half
		);
		row.Tint = {chance(0.4f, 1.0f), chance(0.4f, 1.0f), chance(0.4f, 1.0f)};
		row.LodImpostorDistance = 1.0f;
	}
	stage.Settle();
	const HdrImage drawn = stage.Capture("image-export");
	// The tower was refused, so its row stays a mesh.
	CHECK(stage.Library().Ready() == 3);
	CHECK(stage.Library().Refused() == 1);
	CHECK(stage.Counts().Shown == COLUMNS * 3);
	CHECK(stage.Counts().Changing == 0);
	CHECK(stage.Counts().Looks == 3);
	for (scene::DrawInstance &row : stage.Rows)
		row.LodImpostorDistance = -1.0f;
	const HdrImage mesh = stage.Capture("image-export");
	CHECK(stage.Counts().Shown == 0);
	drawn.Save("part-impostors");
	mesh.Save("part-impostors-mesh");
	// Lines of the picture hold a mesh each, the first at the bottom.
	const auto error = [&](int line) {
		return DisplayError(drawn, mesh, [&](uint32_t, uint32_t y) {
			const float up = (0.5f - (float(y) + 0.5f) / float(drawn.Height)) * 28.0f;
			return int(std::floor(up / 4.4f + 2.0f)) == line;
		});
	};
	INFO("tree " << error(0) << ", ring " << error(1) << ", crate " << error(2) << ", tower " << error(3));
	CHECK(error(0) < 0.09f);
	CHECK(error(1) < 0.06f);
	CHECK(error(2) < 0.06f);
	CHECK(error(3) == 0.0f);

	// While one takes over, both are there, and the picture lies between the two.
	for (scene::DrawInstance &row : stage.Rows)
		row.LodImpostorDistance = row.Frame.Position.Magnitude() / (1.0f - 0.5f * scene::IMPOSTOR_FADE);
	const HdrImage half = stage.Capture("image-export");
	CHECK(stage.Counts().Shown == COLUMNS * 3);
	CHECK(stage.Counts().Changing == COLUMNS * 3);
	CHECK(DisplayError(half, mesh) <= DisplayError(drawn, mesh) + 0.002f);
}

// An impostor is drawn on a square in front of the sphere round its mesh. A wall between the square
// and the mesh hides the mesh, so it has to hide the impostor too.
TEST_CASE("an impostor is as far as its mesh and not as its square", "[render][impostor][gpu]") {
	PartImpostorStage stage(256, 160);
	stage.Know("impostor.crate", FoliageCrateShape());
	stage.Add({0, 0, -40}, glm::quat(1, 0, 0, 0), {200, 120}, {0.5f, 0.6f, 0.75f});
	// Three quarters of a metre before the middle of a crate whose face is half a metre before it.
	stage.Add({0, 0, -9.25f}, glm::quat(1, 0, 0, 0), {40, 30}, {0.7f, 0.7f, 0.7f});
	stage.Stand("impostor.crate", {0, 0, -10}, glm::quat(1, 0, 0, 0), {0.5f, 0.5f, 0.5f});
	// And one of the same size whose middle the wall cuts.
	stage.Stand("impostor.crate", {2.5f, 0, -9.25f}, glm::quat(1, 0, 0, 0), {0.5f, 0.5f, 0.5f});
	const auto draw = [&](float distance) {
		stage.Rows[2].LodImpostorDistance = stage.Rows[3].LodImpostorDistance = distance;
		stage.Settle();
		return stage.Capture("image-export");
	};
	const HdrImage mesh = draw(-1.0f), drawn = draw(1.0f);
	CHECK(stage.Counts().Shown == 2);
	stage.Rows.resize(2);
	const HdrImage wall = stage.Capture("image-export");
	mesh.Save("impostor-depth-mesh");
	drawn.Save("impostor-depth");
	size_t behind = 0, cutMesh = 0, cutDrawn = 0;
	for (uint32_t y = 0; y < wall.Height; ++y)
		for (uint32_t x = 0; x < wall.Width; ++x) {
			const auto shows = [&](const HdrImage &image) {
				return glm::length(image.At(x, y) - wall.At(x, y)) > 0.02f;
			};
			// The cut crate starts seventeen pixels right of the middle.
			if (x < wall.Width / 2 + 12)
				behind += shows(drawn);
			else
				cutMesh += shows(mesh), cutDrawn += shows(drawn);
		}
	INFO(
		behind << " pixels of the one behind, " << cutDrawn << " of the cut one, " << cutMesh << " as a mesh"
	);
	CHECK(behind == 0);
	CHECK(cutMesh > 30);
	CHECK(cutDrawn > cutMesh * 3 / 4);
	CHECK(cutDrawn < cutMesh * 5 / 4);
}

TEST_CASE("walking away, nothing shows where impostors take over", "[render][impostor][gpu]") {
	constexpr int STEPS = 48;
	PartImpostorStage stage(640, 360);
	const FoliageShape tree = FoliageTreeShape(24);
	stage.Know("impostor.painted", Painted(tree));
	stage.Know("impostor.tree", tree);
	stage.Add({0, 0, -160}, glm::quat(1, 0, 0, 0), {900, 500}, {0.45f, 0.6f, 0.8f});
	stage.Add({0, -3, -60}, UPWARDS, {400, 260}, {0.3f, 0.33f, 0.2f});

	// A wood in rows, once as parts and once as plants of a field.
	scene::RegisterSceneClasses();
	ecs::Store store("impostor-walk");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
	store.SetParent(species, field);
	{
		auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
		look.Meshes[0] = core::Name("impostor.tree");
		look.AlphaCutoff = look.WindStrength = look.WindFlutter = 0.0f;
	}
	FoliageChance chance{23};
	std::vector<scene::FoliageInstance> plants;
	const size_t ground = stage.Rows.size();
	const core::Vector3 centre = tree.Centre;
	core::Vector3 extent;
	for (const assets::MeshVertex &vertex : tree.Mesh.Vertices) {
		extent.X = std::max(extent.X, std::abs(vertex.Position[0] - centre.X));
		extent.Y = std::max(extent.Y, std::abs(vertex.Position[1] - centre.Y));
		extent.Z = std::max(extent.Z, std::abs(vertex.Position[2] - centre.Z));
	}
	for (int at = 0; at < 60; ++at) {
		core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
		frame.Position = {
			(float(at % 10) - 4.5f) * 5.0f + chance(-1.0f, 1.0f),
			-3.0f,
			-14.0f - float(at / 10) * 5.0f + chance(-1.0f, 1.0f)
		};
		const float size = chance(0.8f, 1.2f);
		plants.push_back(scene::MakeFoliageInstance(frame, size));
		const core::Vector3 middle = frame.PointToWorldSpace(centre * size);
		scene::DrawInstance &row = stage.Stand(
			"impostor.painted",
			{middle.X, middle.Y, middle.Z},
			frame.Rotation(),
			glm::vec3(extent.X, extent.Y, extent.Z) * size
		);
		row.CastShadow = true;
		// Each its own green, so one that reads another's shows.
		row.Tint = {chance(0.6f, 1.6f), chance(0.7f, 1.3f), chance(0.6f, 1.6f)};
		row.LodStrategyMode = scene::LodStrategy::Decimated;
	}
	REQUIRE(scene::AddFoliage(store, field, core::Name("Tree"), plants));
	std::vector<FoliageFieldView> fields;

	for (const bool asPlants : {false, true}) {
		if (asPlants) stage.Rows.resize(ground);
		const auto allow = [&](bool impostors) {
			for (scene::DrawInstance &row : stage.Rows)
				row.LodImpostorDistance = impostors ? 0.0f : -1.0f;
			if (!asPlants) return;
			store.GetMutable<scene::FoliageSpecies>(species)->ImpostorDistance = impostors ? 30.0f : -1.0f;
			CollectFoliage(store, fields);
			stage.View.Foliage = fields;
		};
		const auto walk = [&](bool impostors) {
			allow(impostors);
			stage.View.CameraFrame.Position = {0.0f, 0.5f, 40.0f};
			stage.Settle();
			std::vector<HdrImage> seen;
			for (int step = 0; step < STEPS; ++step) {
				stage.View.CameraFrame.Position.Z = float(step) * 0.6f;
				seen.push_back(stage.Capture("image-export"));
			}
			return seen;
		};
		const std::vector<HdrImage> mesh = walk(false), drawn = walk(true);
		float jumpMesh = 0.0f, jumpDrawn = 0.0f, apart = 0.0f;
		for (int step = 0; step < STEPS; ++step) {
			const std::string name = std::string(asPlants ? "walk-plants-" : "walk-parts-");
			mesh[size_t(step)].Save(name + "mesh-" + std::to_string(step));
			drawn[size_t(step)].Save(name + "impostor-" + std::to_string(step));
			apart = std::max(apart, DisplayError(drawn[size_t(step)], mesh[size_t(step)]));
			if (step == 0) continue;
			jumpMesh = std::max(jumpMesh, DisplayError(mesh[size_t(step)], mesh[size_t(step - 1)]));
			jumpDrawn = std::max(jumpDrawn, DisplayError(drawn[size_t(step)], drawn[size_t(step - 1)]));
		}
		INFO(
			(asPlants ? "plants" : "parts") << ": largest change " << jumpDrawn << " against " << jumpMesh
											<< " of meshes, most apart " << apart
		);
		if (std::getenv("ATOMIC_STAGE_SHOTS") != nullptr)
			std::printf(
				"%s: jump %.4f mesh %.4f apart %.4f\n",
				asPlants ? "plants" : "parts",
				jumpDrawn,
				jumpMesh,
				apart
			);
		CHECK(mesh.back().Pixels != drawn.back().Pixels);
		CHECK(jumpDrawn <= 1.1f * jumpMesh);
		CHECK(apart < 0.12f);
	}
}

TEST_CASE("an automatic part changes over by its size, once enough of them do", "[render][impostor][gpu]") {
	PartImpostorStage stage(320, 180);
	const FoliageShape crate = FoliageCrateShape();
	stage.Know("impostor.crate", crate);
	const size_t triangles = crate.Mesh.Indices.size() / 3;
	const size_t enough = 8192 / triangles + 1;
	// A pixel of this view is a 90th of a metre one metre away.
	const float gone = scene::ImpostorDistance(
		std::sqrt(3.0f), scene::ImpostorPixels(uint32_t(triangles), scene::DEFAULT_TARGET_QUAD_AREA), 90.0f
	);
	const auto fill = [&](size_t count, float away) {
		stage.Rows.clear();
		// Round the middle of the view, so a few are all about as far as `away`.
		const float side = float(std::min<size_t>(count, 10) - 1) * 0.5f;
		const float up = float((count - 1) / 10) * 0.5f;
		for (size_t at = 0; at < count; ++at)
			stage
				.Stand(
					"impostor.crate",
					{(float(at % 10) - side) * 3.0f, (float(at / 10) - up) * 3.0f, -away},
					glm::quat(1, 0, 0, 0),
					glm::vec3(1.0f)
				)
				.LodStrategyMode = scene::LodStrategy::Decimated;
	};
	fill(enough / 2, gone * 1.5f);
	for (int frame = 0; frame < 40; ++frame)
		stage.Draw();
	// Too few of them to be worth an atlas.
	CHECK(stage.Library().Held() == 0);
	CHECK(stage.Counts().Shown == 0);
	// Nor is one worth it that nothing asked an automatic level of.
	fill(enough, gone * 1.5f);
	for (scene::DrawInstance &row : stage.Rows)
		row.LodStrategyMode = scene::LodStrategy::None;
	for (int frame = 0; frame < 40; ++frame)
		stage.Draw();
	CHECK(stage.Library().Held() == 0);

	fill(enough, gone * 1.5f);
	stage.Settle();
	CHECK(stage.Library().Ready() == 1);
	CHECK(stage.Counts().Shown == enough);
	CHECK(stage.Counts().Spared == enough * triangles);
	// The atlas stays when fewer are left, and near ones are meshes.
	fill(3, gone * 1.5f);
	stage.Draw();
	CHECK(stage.Counts().Shown == 3);
	fill(3, gone * 0.5f);
	stage.Draw();
	CHECK(stage.Counts().Shown == 0);
	// Unless somebody wants to look at one from near, coloured or not.
	const glm::vec3 plain = stage.Capture("image-export").At(160, 90);
	stage.Fixture.Render.SetImpostorView(false, true);
	stage.Draw();
	CHECK(stage.Counts().Shown == 3);
	stage.Fixture.Render.SetImpostorView(true, true);
	stage.Rows[0].Frame.Position = {0.0f, 0.0f, -gone * 0.5f};
	const glm::vec3 marked = stage.Capture("image-export").At(160, 90);
	CHECK(marked.r > 3.0f * marked.g);
	CHECK(plain.r < 3.0f * std::max(plain.g, 1e-3f) + 1e-3f);
	stage.Fixture.Render.SetImpostorView(false, false);
	stage.Draw();
	CHECK(stage.Counts().Shown == 0);
	// What an author forbids stays a mesh at any distance.
	fill(3, gone * 1.5f);
	for (scene::DrawInstance &row : stage.Rows)
		row.LodImpostorDistance = -1.0f;
	stage.Draw();
	CHECK(stage.Counts().Shown == 0);
	// And a part that glows is not what its picture shows.
	fill(3, gone * 1.5f);
	for (scene::DrawInstance &row : stage.Rows)
		row.EmissiveStrength = 1.0f;
	stage.Draw();
	CHECK(stage.Counts().Shown == 0);
}

TEST_CASE("impostors stay within their memory, and the unused give way", "[render][impostor][gpu]") {
	PartImpostorStage stage(320, 180);
	constexpr size_t MESHES = MAXIMUM_IMPOSTORS + 2;
	const FoliageShape crate = FoliageCrateShape();
	std::vector<std::string> names;
	for (size_t mesh = 0; mesh < MESHES; ++mesh) {
		names.push_back("impostor.crate" + std::to_string(mesh));
		stage.Know(names.back().c_str(), crate);
	}
	const auto fill = [&](size_t first, size_t last) {
		stage.Rows.clear();
		for (size_t mesh = first; mesh < last; ++mesh)
			stage
				.Stand(
					names[mesh].c_str(),
					{(float(mesh % 6) - 2.5f) * 4.0f, (float(mesh / 6) - 1.0f) * 4.0f, -14.0f},
					glm::angleAxis(0.4f, glm::vec3(0, 1, 0)),
					glm::vec3(1.0f)
				)
				.LodImpostorDistance = 1.0f;
	};
	fill(0, MESHES);
	// Two of them never get one while all are in view.
	stage.Draw();
	for (int frame = 0; frame < 1200 && stage.Counts().Shown < MAXIMUM_IMPOSTORS; ++frame) {
		stage.Draw();
		SDL_Delay(1);
	}
	CHECK(stage.Counts().Shown == MAXIMUM_IMPOSTORS);
	for (int frame = 0; frame < 60; ++frame)
		stage.Draw();
	CHECK(stage.Library().Held() == MAXIMUM_IMPOSTORS);
	// Those two do not keep a still picture being drawn again.
	CHECK(stage.Library().WorkSignature() == 0);
	CHECK(stage.Library().Bytes() <= uint64_t(256) << 20);
	CHECK(stage.Library().WorkBytes() <= uint64_t(32) << 20);
	// Every mesh is on the picture all the same.
	const HdrImage full = stage.Capture("image-export");
	for (scene::DrawInstance &row : stage.Rows)
		row.LodImpostorDistance = -1.0f;
	CHECK(DisplayError(full, stage.Capture("image-export")) < 0.05f);

	// Once the others leave, those two get their turn in the memory of the longest
	// unused, and the rest keep theirs.
	fill(MESHES - 4, MESHES);
	stage.Settle();
	CHECK(stage.Counts().Shown == 4);
	CHECK(stage.Library().Held() == MAXIMUM_IMPOSTORS);
	// The working images go once there has been nothing to bake for a while.
	for (int frame = 0; frame < 300; ++frame)
		stage.Draw();
	CHECK(stage.Library().WorkBytes() == 0);
	CHECK(stage.Counts().Shown == 4);
}

TEST_CASE("an impostor follows its texture and says how far it moved", "[render][impostor][gpu]") {
	constexpr uint32_t WIDTH = 256, HEIGHT = 160;
	PartImpostorStage stage(WIDTH, HEIGHT);
	stage.Know("impostor.crate", FoliageCrateShape());
	stage.Add({0, 0, -20}, glm::quat(1, 0, 0, 0), {120, 80}, {0.5f, 0.5f, 0.5f});
	scene::DrawInstance &crate =
		stage.Stand("impostor.crate", {-2, 0, -6}, glm::angleAxis(0.5f, glm::vec3(0, 1, 0)), glm::vec3(1.0f));
	const auto paint = [&](uint8_t red, uint8_t green) {
		assets::TextureData texture;
		texture.Width = texture.Height = 1;
		texture.Format = assets::TextureFormat::RGBA8;
		texture.Pixels = {std::byte{red}, std::byte{green}, std::byte{20}, std::byte{255}};
		REQUIRE(stage.Fixture.Render.AddTexture(core::Name("impostor.paint"), texture));
	};
	paint(220, 40);
	crate.Texture = core::Name("impostor.paint");
	crate.LodImpostorDistance = 1.0f;
	stage.Settle();
	REQUIRE(stage.Counts().Shown == 1);
	const float aspect = float(WIDTH) / float(HEIGHT);
	const auto middle = [&](const HdrImage &image) {
		const float across = 0.5f + crate.Frame.Position.X / (2 * 6 * aspect);
		return image.At(uint32_t(across * float(image.Width)), image.Height / 2);
	};
	const glm::vec3 red = middle(stage.Capture("image-export"));
	CHECK(red.x > 2.0f * red.y);
	paint(40, 220);
	// The old picture is shown until the new one is done, and never none.
	for (int frame = 0; frame < 400; ++frame) {
		stage.Draw();
		REQUIRE(stage.Counts().Shown == 1);
		SDL_Delay(1);
	}
	const glm::vec3 green = middle(stage.Capture("image-export"));
	INFO(green.x << " " << green.y);
	CHECK(green.y > 2.0f * green.x);

	stage.Use(UpscaledFrame("temporal", 0.5f) + ExportNode("velocity-export", "velocity"));
	for (int frame = 0; frame < 3; ++frame)
		stage.Draw();
	CHECK(glm::length(middle(stage.Capture("velocity-export"))) < 1e-4f);
	crate.Frame.Position.X += 0.4f;
	const HdrImage moved = stage.Capture("velocity-export");
	REQUIRE(stage.Counts().Shown == 1);
	// The crate's near side is a metre and a bit nearer than its middle.
	const float least = 0.4f / (2 * 6 * aspect), most = 0.4f / (2 * 4.5f * aspect);
	const glm::vec3 motion = middle(moved);
	INFO(motion.x << " from " << least << " to " << most);
	CHECK(motion.x > least);
	CHECK(motion.x < most);
	CHECK(std::abs(motion.y) < 2e-3f);
	CHECK(glm::length(moved.At(moved.Width - 4, 4)) < 1e-4f);
}

TEST_CASE("a part that is half shown moves the pixels it shows", "[render][reveal][gpu]") {
	PartImpostorStage stage(256, 160);
	stage.Know("impostor.crate", FoliageCrateShape());
	stage.Add({0, 0, -20}, glm::quat(1, 0, 0, 0), {120, 80}, {0.5f, 0.5f, 0.5f});
	scene::DrawInstance &crate =
		stage.Stand("impostor.crate", {0, 0, -6}, glm::quat(1, 0, 0, 0), glm::vec3(1.5f));
	stage.Use(UpscaledFrame("temporal", 0.5f) + ExportNode("velocity-export", "velocity"));
	const auto moving = [&](float share) {
		crate.Reveal = share;
		for (int frame = 0; frame < 3; ++frame)
			stage.Draw();
		crate.Frame.Position.X += 0.4f;
		const HdrImage motion = stage.Capture("velocity-export");
		crate.Frame.Position.X -= 0.4f;
		size_t count = 0;
		for (uint32_t y = 0; y < motion.Height; ++y)
			for (uint32_t x = 0; x < motion.Width; ++x)
				count += glm::length(motion.At(x, y)) > 1e-3f;
		return count;
	};
	const size_t whole = moving(0.0f), half = moving(0.5f);
	INFO(half << " of " << whole << " pixels");
	CHECK(whole > 500);
	CHECK(half > whole * 2 / 5);
	CHECK(half < whole * 3 / 5);
}

// A town so wide that one texel of the sun's far map is metres across, and its parts
// a few texels.
TEST_CASE("a far part casts its impostor into the sun's far map", "[render][impostor][shadow][gpu]") {
	PartImpostorStage stage(800, 450);
	stage.Know("impostor.ring", FoliageRingShape());
	stage.Know("impostor.crate", FoliageCrateShape());
	stage.View.CameraFrame = core::CFrame::LookAt({0.0f, 160.0f, 500.0f}, {0.0f, 0.0f, 60.0f});
	stage.View.Camera.FarPlane = 6000.0f;
	stage.View.Lighting.Direction = core::Vector3{0.62f, -0.55f, -0.35f}.Unit();
	stage.Add({0, 0, 0}, UPWARDS, {2400, 2400}, {0.55f, 0.6f, 0.5f});
	FoliageChance chance{23};
	uint32_t parts = 0;
	for (float z = -1140.0f; z < 1150.0f; z += 60.0f)
		for (float x = -1140.0f; x < 1150.0f; x += 60.0f) {
			scene::DrawInstance &row = stage.Stand(
				++parts % 2 == 0 ? "impostor.ring" : "impostor.crate",
				{x, 8.0f, z},
				glm::angleAxis(chance(0.0f, 6.28f), glm::vec3(0, 1, 0)),
				{8.0f, 8.0f, 8.0f}
			);
			row.CastShadow = true;
			row.LodImpostorDistance = 1.0f;
		}
	stage.Settle();
	REQUIRE(stage.Library().Ready() == 2);
	const auto &state = RendererAccess::State(stage.Fixture.Render);
	const auto rowsOf = [&] {
		const SlotPicks &far = state->SunPicks->Picks(SunMap::Far);
		return far.Before.back() - far.Before.front();
	};
	const HdrImage drawn = stage.Capture("image-export");
	// The ground is all that is left of the meshes.
	CHECK(rowsOf() == 1);
	CHECK(state->PartImpostorDraws->CastsShadows(uint32_t(SunMap::Far)));

	state->SunPicks->FarTexels = 0.0f;
	const HdrImage mesh = stage.Capture("image-export");
	CHECK(rowsOf() == 1 + parts);
	for (scene::DrawInstance &row : stage.Rows)
		row.CastShadow = false;
	const HdrImage bare = stage.Capture("image-export");
	drawn.Save("part-far-shadow");
	mesh.Save("part-far-shadow-mesh");
	bare.Save("part-far-shadow-none");
	const float apart = DisplayError(drawn, mesh), shadows = DisplayError(bare, mesh);
	INFO("impostors " << apart << ", all shadows " << shadows);
	CHECK(shadows > 0.02f);
	// Most of it is a pale hole the mesh of a crate on the ground leaves in its own
	// shadow, because its far faces are what a map holds. The impostor leaves none.
	CHECK(apart < shadows * 0.4f);
}
