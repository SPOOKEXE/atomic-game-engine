// Impostors under load, inside whole frames on a real device: far more looks than atlases,
// tens of thousands of parts that change over at once, content that changes while it is
// baked, several views that want different things, and shapes at the edge of what a part can
// be. What it costs is for `ImpostorCost.cpp`. Here it is asked that everything in view is
// drawn once, that memory keeps its limit and that nothing is made over and over.

#include "../PictureScenes.hpp"
#include "ImpostorStage.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/render/bodies/GpuBodies.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

TEST_SUITE_ID("engine.render.impostorstress");
TEST_DEPENDS("engine.render.partimpostors")

namespace {
	constexpr glm::quat STRAIGHT{1, 0, 0, 0};

	// How the rows of the last view were drawn.
	struct DrawnRows {
		size_t Meshes = 0, Impostors = 0;
		// In view and drawn as neither, and an impostor that stands alone beside its mesh.
		size_t Missing = 0, Twice = 0;

		void operator+=(const DrawnRows &other) {
			Meshes += other.Meshes, Impostors += other.Impostors;
			Missing += other.Missing, Twice += other.Twice;
		}
	};

	struct StressStage : PartImpostorStage {
		using PartImpostorStage::PartImpostorStage;

		RendererAccess::Impl &State() {
			return *RendererAccess::State(Fixture.Render);
		}

		// A crate that shares no atlas with one of another number.
		static FoliageShape Crate(size_t number) {
			FoliageShape crate = FoliageCrateShape();
			crate.Mesh.Vertices.front().TexCoord[0] += 0.01f * float(number + 1);
			return crate;
		}
		std::string KnowCrate(size_t number) {
			const std::string name = "stress.crate" + std::to_string(number);
			Know(name.c_str(), Crate(number));
			return name;
		}

		// What is far behind everything, so that a hole in a part shows.
		void Backdrop() {
			Add({0, 0, -3000}, STRAIGHT, {9000, 6000}, {0.5f, 0.6f, 0.75f});
		}

		// Looks at every part, and none of the panels.
		DrawnRows Look() {
			RendererAccess::Impl &state = State();
			const std::vector<uint32_t> &residents = state.SlotAt(state.ActiveSlot).InstanceIndices;
			std::vector<uint8_t> mesh(Rows.size()), alone(residents.size() + 1);
			for (const uint32_t row : state.DrawOrder)
				if (row < mesh.size()) mesh[row] = 1;
			for (const uint32_t resident : state.PartImpostorDraws->Alone()) {
				if (resident >= alone.size()) alone.resize(resident + 1);
				alone[resident] = 1;
			}
			const graph::Frustum seen = graph::Frustum::FromViewProjection(
				scene::ResolveCamera(
					View.CameraFrame, View.Camera, float(Target.Width) / float(Target.Height)
				)
					.ViewProjection
			);
			DrawnRows drawn;
			for (size_t row = 0; row < Rows.size(); ++row) {
				if (Rows[row].Mesh == core::Name("stage.panel")) continue;
				const uint32_t slot =
					row < state.SceneSlotOfSource.size() ? state.SceneSlotOfSource[row] : UINT32_MAX;
				const bool replaced = slot < residents.size() && alone[residents[slot]] != 0;
				drawn.Meshes += mesh[row], drawn.Impostors += replaced;
				drawn.Twice += mesh[row] != 0 && replaced;
				// Its middle well inside, so that no rounding decides.
				const float inside = 0.5f * Rows[row].HalfExtent.Magnitude();
				drawn.Missing +=
					mesh[row] == 0 && !replaced && std::ranges::all_of(seen.Planes, [&](const auto &plane) {
						return plane.SignedDistance(Rows[row].Frame.Position) > inside;
					});
			}
			return drawn;
		}

		// Draws until nothing is asked for that is still to be answered, looking at each frame.
		DrawnRows Rest(int frames = 4000) {
			DrawnRows all;
			do {
				Draw();
				all += Look();
				SDL_Delay(1);
			} while (Library().WorkSignature() != 0 && --frames > 0);
			REQUIRE(Library().WorkSignature() == 0);
			Draw();
			return all;
		}

		// How far the picture is from the one with meshes only.
		float ApartFromMeshes(const std::string &name) {
			const HdrImage drawn = Capture("image-export");
			std::vector<float> asked;
			for (scene::DrawInstance &row : Rows)
				asked.push_back(std::exchange(row.LodImpostorDistance, -1.0f));
			const HdrImage meshes = Capture("image-export");
			for (size_t row = 0; row < Rows.size(); ++row)
				Rows[row].LodImpostorDistance = asked[row];
			drawn.Save(name);
			meshes.Save(name + "-mesh");
			return DisplayError(drawn, meshes);
		}
	};
}

TEST_CASE("more looks than atlases while the camera turns and jumps", "[render][impostor][gpu]") {
	StressStage stage(320, 180);
	constexpr size_t PLACES = 10, LOOKS = 32;
	constexpr int TURNS = 8, FRAMES = 120;
	for (size_t at = 0; at < LOOKS; ++at) {
		const float turn = float(at) * 2.0f * std::numbers::pi_v<float> / float(LOOKS);
		stage
			.Stand(
				stage.KnowCrate(at).c_str(),
				{15.0f * std::sin(turn), 0, -15.0f * std::cos(turn)},
				glm::angleAxis(turn, glm::vec3(0, 1, 0)),
				glm::vec3(1.0f)
			)
			.LodImpostorDistance = 1.0f;
	}
	stage.Draw();
	stage.State().Impostors->Limit(PLACES);
	DrawnRows all = stage.Rest();
	const ImpostorLibrary &library = stage.Library();
	// Every place is taken once, and those that got none do not take them from each other.
	CHECK(library.Held() == PLACES);
	CHECK(library.Bakes() == PLACES);
	CHECK(library.Refused() == 0);
	for (int frame = 0; frame < 60; ++frame)
		stage.Draw();
	CHECK(library.Bakes() == PLACES);

	size_t held = 0;
	const auto look = [&](float turn) {
		stage.View.CameraFrame = core::CFrame::Angles(0, turn, 0);
		stage.Draw();
		all += stage.Look();
		held = std::max(held, library.Held());
	};
	const auto spin = [&](int turns) {
		for (int frame = 0; frame < turns * FRAMES; ++frame)
			look(float(frame) * 2.0f * std::numbers::pi_v<float> / float(FRAMES));
	};
	spin(TURNS);
	// What comes into view for the first time may take the place of what left. Then every look
	// had one, none was in view for long enough to pay for it, and nothing is baked any more.
	const uint64_t settled = library.Bakes();
	INFO(settled << " atlases after " << TURNS << " turns");
	CHECK(settled > PLACES);
	CHECK(settled <= 2 * LOOKS);
	spin(3);
	CHECK(library.Bakes() == settled);
	// Two sides that take turns share the places, and neither takes them from the other.
	look(0.0f);
	stage.Rest();
	const uint64_t before = library.Bakes();
	for (int frame = 0; frame < 60; ++frame)
		look(frame % 2 != 0 ? std::numbers::pi_v<float> : 0.0f);
	INFO(library.Bakes() - before << " atlases for two sides that take turns");
	CHECK(library.Bakes() <= before + PLACES);
	CHECK(held <= PLACES);
	CHECK(all.Impostors > 0);
	CHECK(all.Meshes > 0);
	CHECK(all.Missing == 0);
	CHECK(all.Twice == 0);
	// The side that stays gets them once the other is gone for a moment.
	for (int frame = 0; frame < 20; ++frame)
		look(std::numbers::pi_v<float>);
	stage.Rest();
	CHECK(stage.Counts().Shown >= PLACES - 2);
	CHECK(stage.ApartFromMeshes("stress-turned") < 0.05f);
}

TEST_CASE("a crowd changes over at once and jumps back and forth", "[render][impostor][gpu]") {
	StressStage stage(320, 180);
	constexpr int SIDE = 141, CROWD = SIDE * SIDE;
	constexpr float CHANGE = 1000.0f;
	const std::array names{stage.KnowCrate(0), stage.KnowCrate(1), stage.KnowCrate(2)};
	stage.View.Camera.FieldOfViewRadians = 0.4f;
	for (int at = 0; at < CROWD; ++at)
		stage
			.Stand(
				names[size_t(at) % names.size()].c_str(),
				{(float(at % SIDE) - 70) * 2.0f, (float(at / SIDE) - 70) * 2.0f, 0},
				glm::angleAxis(float(at), glm::vec3(0, 1, 0)),
				glm::vec3(0.7f)
			)
			.LodImpostorDistance = CHANGE;
	const auto from = [&](float away) {
		stage.View.CameraFrame.Position = {0, 0, away};
		stage.Draw();
		const DrawnRows rows = stage.Look();
		INFO("from " << away);
		CHECK(rows.Missing == 0);
		CHECK(rows.Twice == 0);
		return rows;
	};
	stage.View.CameraFrame.Position = {0, 0, 1.2f * CHANGE};
	stage.Rest();
	CHECK(stage.Library().Ready() == names.size());
	size_t most = 0;
	for (const float away : {1.2f, 0.7f, 1.2f, 0.7f, 0.94f, 1.2f, 0.94f}) {
		const DrawnRows rows = from(away * CHANGE);
		INFO("from " << away);
		if (away > 1.0f) CHECK((rows.Impostors > CROWD / 2 && rows.Meshes == 0));
		if (away < 0.8f) CHECK((rows.Impostors == 0 && rows.Meshes > 0));
		most = std::max(most, size_t(stage.Counts().Changing));
	}
	// All of them change over within one frame.
	CHECK(most > CROWD / 2);
	CHECK(stage.Library().Bakes() == names.size());
}

TEST_CASE("what an atlas shows changes, leaves or closes while it is baked", "[render][impostor][gpu]") {
	StressStage stage(256, 160);
	stage.Backdrop();
	const core::Name texture("stress.paint");
	const auto paint = [&](uint8_t red, uint8_t green) {
		assets::TextureData image;
		image.Width = image.Height = 1;
		image.Format = assets::TextureFormat::RGBA8;
		image.Pixels = {std::byte{red}, std::byte{green}, std::byte{20}, std::byte{255}};
		REQUIRE(stage.Fixture.Render.AddTexture(texture, image));
	};
	// One that is as wide as a crate and has another outline.
	const auto cross = [](size_t number) {
		FoliageShape shape;
		shape.Box({-1.0f, -0.3f, -0.3f}, {1.0f, 0.3f, 0.3f}, {1, 1, 1});
		shape.Box({-0.3f, -1.0f, -0.3f}, {0.3f, 1.0f, 0.3f}, {1, 1, 1});
		shape.Mesh.Vertices.front().TexCoord[0] += 0.01f * float(number + 1);
		return shape.Finish();
	};
	paint(220, 40);
	scene::DrawInstance &row =
		stage.Stand("stage.panel", {0, 0, -4}, glm::angleAxis(0.5f, glm::vec3(0, 1, 0)), glm::vec3(1.0f));
	row.Texture = texture;
	row.LodImpostorDistance = 1.0f;

	enum class Change { Mesh, Texture, Tint, Gone, World, Library };
	constexpr size_t PLACES = 3;
	bool green = false;
	size_t number = 0;
	DrawnRows all;
	// Into its rows of views, its end, its check, what is read back, and just after, with a row
	// in each frame and with four.
	constexpr std::array MOMENTS{2, 5, 7, 8, 10, 12, 15, 20, 27};
	for (const int moment : MOMENTS)
		for (const Change change :
			 {Change::Mesh, Change::Texture, Change::Tint, Change::Gone, Change::World, Change::Library}) {
			// Every other one, and a texture waits for its turn a while.
			if ((moment / 3 + int(change)) % 2 != 0) continue;
			INFO("change " << int(change) << " after " << moment << " frames");
			// Another mesh each time, so that a bake begins from nothing.
			const std::string mesh = "stress.subject" + std::to_string(++number);
			stage.Know(mesh.c_str(), StressStage::Crate(number));
			stage.Rows.back().Mesh = core::Name(mesh);
			stage.Draw();
			stage.State().Impostors->Limit(PLACES);
			const std::vector<scene::DrawInstance> rows = stage.Rows;
			for (int frame = 0; frame < moment; ++frame) {
				stage.Draw();
				all += stage.Look();
			}
			switch (change) {
			case Change::Mesh:
				stage.Know(mesh.c_str(), cross(number));
				break;
			case Change::Texture:
				green = !green;
				paint(green ? 40 : 220, green ? 220 : 40);
				break;
			case Change::Tint:
				stage.Rows.back().Tint = {float(moment % 5) * 0.2f, 0.6f, 1.0f};
				break;
			case Change::Gone:
				stage.Rows.pop_back();
				for (int frame = 0; frame < moment / 2; ++frame)
					stage.Draw();
				stage.Rows = rows;
				break;
			case Change::World:
				stage.Fixture.Render.ForgetWorld(stage.View.World, stage.View.WorldName);
				break;
			case Change::Library:
				ReleaseImpostors(stage.State());
				break;
			}
			all += stage.Rest();
			CHECK(stage.Counts().Shown == 1);
			CHECK(stage.Library().Held() <= PLACES);
			const float apart = stage.ApartFromMeshes(
				"stress-change-" + std::to_string(int(change)) + "-" + std::to_string(moment)
			);
			INFO("apart " << apart);
			CHECK(apart < 0.08f);
		}
	CHECK(all.Missing == 0);
	CHECK(all.Twice == 0);

	// One that is new in every frame is a mesh, however long that goes on, and an impostor
	// once it rests, which it has to do for longer the more it changed.
	stage.Know("stress.moving", StressStage::Crate(0));
	stage.Rows.back().Mesh = core::Name("stress.moving");
	stage.Rest();
	const uint64_t bakes = stage.Library().Bakes();
	for (size_t frame = 0; frame < 90; ++frame) {
		stage.Know("stress.moving", StressStage::Crate(++number));
		stage.Draw();
		const DrawnRows drawn = stage.Look();
		CHECK((drawn.Meshes == 1 && drawn.Impostors == 0));
	}
	CHECK(stage.Library().Bakes() == bakes);
	for (int frame = 0; frame < 2000 && stage.Counts().Shown == 0; ++frame) {
		stage.Draw();
		SDL_Delay(1);
	}
	CHECK(stage.Counts().Shown == 1);
	CHECK(stage.Library().Bakes() == bakes + 1);
	// The device closes in the middle of the next.
	stage.Know("stress.last", cross(0));
	stage.Rows.back().Mesh = core::Name("stress.last");
	for (int frame = 0; frame < 5; ++frame)
		stage.Draw();
	CHECK(stage.Library().WorkBytes() != 0);
}

TEST_CASE("views of one frame that want different looks", "[render][impostor][gpu]") {
	StressStage stage(320, 180);
	constexpr size_t LOOKS = 9;
	stage.Backdrop();
	// Some before the eye, some behind it for a mirror and the last ones far away for a doorway.
	for (size_t at = 0; at < LOOKS; ++at) {
		const size_t group = at / 3;
		const float across = (float(at % 3) - 1.0f) * 3.0f;
		const std::array<glm::vec3, 3> places{
			glm::vec3(across, 2.6f, -10.0f), glm::vec3(across, 0, 12.0f), glm::vec3(400.0f + across, 0, -9.0f)
		};
		stage
			.Stand(
				stage.KnowCrate(at).c_str(),
				places[group],
				glm::angleAxis(0.5f + float(at), glm::vec3(0, 1, 0)),
				glm::vec3(1.0f)
			)
			.LodImpostorDistance = 6.0f;
	}
	std::array<render::View, 3> views;
	std::array<SceneTarget, 3> targets;
	const MirrorScene mirror({}, {0.0f, -1.0f, -6.0f}, 3.0f, 2.0f, 320, 214, 4000.0f);
	const std::vector<scene::DrawInstance> land = stage.Rows;
	std::vector<scene::DrawInstance> reflecting = land;
	reflecting.push_back(mirror.Part);
	reflecting.back().Source = reflecting.size();
	for (size_t at = 0; at < views.size(); ++at) {
		targets[at] = stage.Target;
		views[at] = stage.View;
		views[at].Slot = at;
		views[at].Target = &targets[at];
		views[at].Damage.Scene = true;
		views[at].Instances = land;
	}
	views[0].Instances = reflecting;
	views[0].Surfaces = {&mirror.Surface, 1};
	views[1].Lighting.WormholeCount = 1;
	views[1].Lighting.Wormholes[0] =
		PassageScene(scene::WormholeShape::Box, {0, -1, -4}, {400, 0, -2}, {3.0f, 2.0f});
	views[2].CameraFrame = core::CFrame::Angles(0, std::numbers::pi_v<float>, 0);
	const auto draw = [&] {
		OverlayImage overlay;
		REQUIRE(stage.Fixture.Render.Render(views, overlay, nullptr, false).Submitted);
	};
	// Whether that took fewer frames than it may.
	const auto rest = [&] {
		for (int frame = 0; frame < 3000; ++frame) {
			draw();
			SDL_Delay(1);
			if (stage.Library().WorkSignature() == 0) return true;
		}
		return false;
	};
	// Fewer places than the views want between them: no view starves for good, and none
	// takes from another what that one shows.
	draw();
	stage.State().Impostors->Limit(LOOKS - 3);
	CHECK(rest());
	for (int frame = 0; frame < 60; ++frame)
		draw();
	CHECK(stage.Library().Held() == LOOKS - 3);
	CHECK(stage.Library().Bakes() == LOOKS - 3);
	ReleaseImpostors(stage.State());
	draw();
	CHECK(rest());
	CHECK(stage.Library().Ready() == LOOKS);
	CHECK(stage.Library().Bakes() == LOOKS);
	for (size_t at = 0; at < views.size(); ++at) {
		stage.View = views[at];
		stage.Rows.assign(views[at].Instances.begin(), views[at].Instances.end());
		const float apart = stage.ApartFromMeshes("stress-view-" + std::to_string(at));
		INFO("view " << at << " apart " << apart);
		CHECK(apart < 0.06f);
		stage.Draw();
		CHECK(stage.Counts().Shown == 3);
		CHECK((stage.Counts().Pictured > 0) == (at < 2));
	}
}

TEST_CASE("parts and eyes at the edge of what an impostor holds", "[render][impostor][gpu]") {
	StressStage stage(256, 160);
	const std::string crate = stage.KnowCrate(0);
	const glm::quat turn = glm::angleAxis(0.6f, glm::normalize(glm::vec3(0.6f, 1, 0.2f)));
	const auto alone = [&](const char *mesh, glm::vec3 at, glm::vec3 half) {
		stage.Rows.clear();
		stage.Backdrop();
		stage.Stand(mesh, at, turn, half).LodImpostorDistance = 1.0f;
	};
	const auto check = [&](const std::string &name, float most, int impostors) {
		const DrawnRows drawn = stage.Rest();
		INFO(name);
		CHECK(drawn.Missing == 0);
		CHECK(drawn.Twice == 0);
		if (impostors >= 0) CHECK(int(stage.Look().Impostors) == impostors);
		const float apart = stage.ApartFromMeshes("stress-shape-" + name);
		INFO("apart " << apart);
		CHECK(apart < most);
	};
	// What has no thickness stays a mesh, and does not spoil the atlas for the others.
	alone(crate.c_str(), {-1.5f, 0, -6}, {1, 0, 1});
	check("none", 1e-6f, 0);
	CHECK(stage.Library().Held() == 0);
	stage.Stand(crate.c_str(), {1.5f, 0, -6}, turn, {1, 1, 1}).LodImpostorDistance = 1.0f;
	check("none and whole", 0.06f, 1);
	CHECK(stage.Library().Refused() == 0);

	struct Shape {
		const char *Name;
		glm::vec3 Half;
		float Away;
	};
	for (const Shape &shape :
		 {Shape{"flat", {1, 0.01f, 1}, 5},
		  Shape{"bar", {0.02f, 1.5f, 0.02f}, 5},
		  Shape{"long", {200, 1, 1}, 600},
		  // Some two pixels wide here. What spans less than `graph::SMALLEST_PIXELS` is not drawn.
		  Shape{"tiny", {5e-3f, 5e-3f, 5e-3f}, 1.2f},
		  Shape{"huge", {500, 500, 500}, 2500}}) {
		alone(crate.c_str(), {0, 0, -shape.Away}, shape.Half);
		check(shape.Name, 0.06f, 1);
	}
	FoliageShape sliver;
	sliver.Quad({{{-1, -1, 0}, {1, -1, 0}, {0, 1, 0.1f}, {0, 1, 0.1f}}}, {1, 1, 1});
	sliver.Finish();
	sliver.Mesh.Indices.resize(3);
	stage.Know("stress.sliver", sliver);
	alone("stress.sliver", {0, 0, -5}, glm::vec3(1.0f));
	// One triangle has a side that shows nothing, so either is an answer.
	check("triangle", 0.06f, -1);

	// The eye goes through a part that was asked to change over nearer than it is wide.
	alone(crate.c_str(), {0, 0, 0}, glm::vec3(20.0f));
	stage.Rows.back().Frame = core::CFrame{core::Vector3{0, 0, 0}};
	for (const float away : {5.0f, 21.0f, 30.0f, 34.7f, 42.0f, 60.0f}) {
		stage.View.CameraFrame.Position = {0, 0, away};
		check("eye at " + std::to_string(int(away)), 0.06f, away < 40.0f ? 0 : (away > 50.0f ? 1 : -1));
	}
	stage.View.Camera.Projection = scene::CameraProjection::Orthographic;
	stage.View.Camera.OrthographicSize = 60;
	check("flat eye", 0.06f, 1);
	stage.View.CameraFrame.Position = {0, 0, 10};
	check("flat eye inside", 0.06f, 0);
	stage.View.Camera.Projection = scene::CameraProjection::Perspective;
	stage.View.CameraFrame.Position = {0, 0, 2500};
	stage.View.Camera.FieldOfViewRadians = 0.02f;
	check("narrow lens", 0.06f, 1);
}

// A species may be told to change over nearer than its crown is wide.
TEST_CASE("an eye inside a crown sees the plant", "[render][impostor][foliage][gpu]") {
	StressStage stage(256, 160);
	stage.Backdrop();
	scene::RegisterSceneClasses();
	ecs::Store store("impostor-inside");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
	store.SetParent(species, field);
	const FoliageShape crate = FoliageCrateShape();
	stage.Know("stress.plant", crate);
	auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
	look.Meshes[0] = core::Name("stress.plant");
	look.AlphaCutoff = look.WindStrength = look.WindFlutter = 0.0f;
	look.CastShadow = false;
	const std::vector plants{scene::MakeFoliageInstance(core::CFrame{}, 20.0f)};
	REQUIRE(scene::AddFoliage(store, field, core::Name("Tree"), plants));
	std::vector<FoliageFieldView> fields;
	const auto take = [&](float distance, float away) {
		store.GetMutable<scene::FoliageSpecies>(species)->ImpostorDistance = distance;
		CollectFoliage(store, fields);
		stage.View.Foliage = fields;
		stage.View.CameraFrame.Position = {0, 0, away};
		stage.Settle();
		const HdrImage image = stage.Capture("image-export");
		image.Save("stress-plant-" + std::to_string(int(away)) + (distance > 0.0f ? "" : "-mesh"));
		return image;
	};
	for (const float away : {21.0f, 34.0f, 60.0f, 120.0f}) {
		const float apart = DisplayError(take(0.5f, away), take(-1.0f, away));
		INFO("from " << away << " apart " << apart);
		CHECK(apart < (away < 40.0f ? 1e-6f : 0.06f));
		CHECK(stage.Library().Ready() == 1);
	}
}

// Its square touches the front of its crown, and one behind another would come before it there.
TEST_CASE("a plant's impostor stands where the middle of the plant is", "[render][impostor][foliage][gpu]") {
	StressStage stage(256, 160);
	stage.Backdrop();
	// Between the middle of the crate and its near face, and between the middle and its far face.
	scene::DrawInstance &wall = stage.Add({0, 0, 4}, STRAIGHT, {400, 300}, {0.7f, 0.2f, 0.2f});
	scene::RegisterSceneClasses();
	ecs::Store store("impostor-middle");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
	store.SetParent(species, field);
	stage.Know("stress.middle", FoliageCrateShape());
	auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
	look.Meshes[0] = core::Name("stress.middle");
	look.AlphaCutoff = look.WindStrength = look.WindFlutter = 0.0f;
	look.CastShadow = false;
	look.ImpostorDistance = 0.5f;
	const std::vector plants{scene::MakeFoliageInstance(core::CFrame{}, 10.0f)};
	REQUIRE(scene::AddFoliage(store, field, core::Name("Tree"), plants));
	std::vector<FoliageFieldView> fields;
	CollectFoliage(store, fields);
	stage.View.CameraFrame.Position = {0, 0, 120};
	const auto shown = [&](float z) {
		wall.Frame.Position.Z = z;
		stage.View.Foliage = {};
		const HdrImage bare = stage.Capture("image-export");
		stage.View.Foliage = fields;
		stage.Settle();
		const HdrImage image = stage.Capture("image-export");
		size_t pixels = 0;
		for (size_t at = 0; at < image.Pixels.size(); ++at)
			pixels += glm::length(image.Pixels[at] - bare.Pixels[at]) > 0.02f ? 1 : 0;
		return pixels;
	};
	const size_t behind = shown(4.0f), before = shown(-4.0f);
	INFO(behind << " pixels behind the wall, " << before << " before it");
	CHECK(stage.Library().Ready() == 1);
	CHECK(behind == 0);
	// Fourteen pixels a side.
	CHECK(before > 150);
}

TEST_CASE("bodies of the device are never one impostor", "[render][impostor][bodies][gpu]") {
	StressStage stage(256, 160);
	stage.Backdrop();
	stage.Rows.back().LodImpostorDistance = -1.0f;
	GpuBodyFieldView field;
	field.Source = ecs::Entity{9};
	field.DefinitionRevision = 1;
	field.Field.MaxBodies = 64;
	field.Field.HalfExtent = {8.0f, 8.0f, 8.0f};
	field.Field.Shapes[0].Kind = scene::GpuBodyShapeKind::Sphere;
	field.Field.Shapes[0].HalfExtent = {0.5f, 0.5f, 0.5f};
	for (int body = 0; body < 5; ++body) {
		scene::GpuBodyCommand command;
		command.Count = 1;
		command.Sequence = field.Field.NextCommand++;
		command.Frame.Position = {float(body) * 2.0f - 4.0f, 3.0f, 0.0f};
		field.Field.Commands.push_back(command);
	}
	stage.View.CameraFrame.Position = {0, 2, 90};
	stage.View.Camera.FieldOfViewRadians = 0.3f;
	stage.View.ParticleDelta = GPU_BODY_STEP_SECONDS;
	stage.View.Bodies = {&field, 1};
	stage.Fixture.Render.SetImpostorView(false, true);
	for (int frame = 0; frame < 60; ++frame) {
		stage.Draw();
		SDL_Delay(1);
	}
	// One row of the view carries all of them, and only what it stands for is drawn.
	CHECK(stage.Counts().Shown == 0);
	CHECK(stage.Library().Held() == 0);
	const HdrImage bodies = stage.Capture("image-export");
	stage.View.Bodies = {};
	stage.Draw();
	CHECK(DisplayError(bodies, stage.Capture("image-export")) > 0.005f);
}

TEST_CASE("two pairs of a mesh and a texture never share a look", "[render][impostor][gpu]") {
	StressStage stage(320, 180);
	// Names are numbers in the order they came. A sum of two of them comes out alike for the
	// next mesh and a texture some way before.
	constexpr int MESHES = 4, TEXTURES = 80;
	std::vector<std::string> meshes;
	std::vector<core::Name> textures;
	for (int mesh = 0; mesh < MESHES; ++mesh)
		meshes.push_back(stage.KnowCrate(size_t(mesh)));
	for (int texture = 0; texture < TEXTURES; ++texture)
		textures.emplace_back("stress.texture" + std::to_string(texture));
	std::array<std::pair<int, int>, 2> twins{};
	bool found = false;
	for (int mesh = 0; mesh + 1 < MESHES && !found; ++mesh)
		for (int one = 0; one < TEXTURES && !found; ++one)
			for (int other = 0; other < TEXTURES && !found; ++other) {
				const auto sum = [&](int which, int worn) {
					return scene::MixSignature(
						core::Name(meshes[size_t(which)]).Id(), textures[size_t(worn)].Id()
					);
				};
				if (one == other || sum(mesh, one) != sum(mesh + 1, other)) continue;
				twins = {{{mesh, one}, {mesh + 1, other}}};
				found = true;
			}
	if (!found) twins = {{{0, 0}, {1, 1}}};
	for (size_t at = 0; at < twins.size(); ++at) {
		assets::TextureData image;
		image.Width = image.Height = 1;
		image.Format = assets::TextureFormat::RGBA8;
		image.Pixels = {
			std::byte(at == 0 ? 220 : 30), std::byte(at == 0 ? 30 : 220), std::byte{20}, std::byte{255}
		};
		const core::Name texture = textures[size_t(twins[at].second)];
		REQUIRE(stage.Fixture.Render.AddTexture(texture, image));
		scene::DrawInstance &row = stage.Stand(
			meshes[size_t(twins[at].first)].c_str(), {at == 0 ? -2 : 2, 0, -5}, STRAIGHT, glm::vec3(1.0f)
		);
		row.Texture = texture;
		row.LodImpostorDistance = 1.0f;
	}
	stage.Rest();
	CHECK(stage.Library().Ready() == 2);
	CHECK(stage.Counts().Looks == 2);
	CHECK(stage.ApartFromMeshes("stress-twins") < 0.05f);
}
