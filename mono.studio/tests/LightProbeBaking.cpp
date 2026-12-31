// The bake of light and reflection probes as Studio runs it: a room and a simulated crate in a world with a
// history, a picture on disk and in the volume, and undo.

#include "LightProbeBaking.hpp"

#include "EditSession.hpp"

#include <engine/assets/Texture.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/View.hpp>
#include <engine/render/raytrace/ProbePicture.hpp>
#include <engine/render/raytrace/ReflectionPicture.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL_init.h>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>

TEST_SUITE_ID("studio.lightprobebaking")
TEST_DEPENDS("engine.render.bouncedlightgpu")
TEST_DEPENDS("studio.commands")

namespace {
	using namespace engine;
	using core::Name;
	using core::Vector3;
	using ecs::Entity;
	using ecs::Store;

	scene::DrawInstance Block(Entity entity, Vector3 at, Vector3 half) {
		scene::DrawInstance row;
		row.Source = entity.Id;
		row.Frame.Position = at;
		row.HalfExtent = half;
		row.Tint = {0.8f, 0.8f, 0.8f};
		return row;
	}

	std::string BakedOf(Store &store, Entity volume) {
		return std::string(store.Get<scene::LightProbes>(volume)->Baked.Text());
	}
}

TEST_CASE("Studio bakes the volumes of a world one after another as undo steps", "[studio][bounced][gpu]") {
	REQUIRE(SDL_Init(SDL_INIT_VIDEO));
	render::Renderer renderer;
	REQUIRE(renderer.Initialise(nullptr));
	editsession::Editor editor("Great Hall");
	const std::filesystem::path baked = std::filesystem::temp_directory_path() / "atomic-light-probe-baking";
	std::filesystem::remove_all(baked);

	const Entity floor = editor.Insert(editor.Workspace(), "Floor"),
				 crate = editor.Insert(editor.Workspace(), "Crate");
	Entity first, second;
	editor.Worlds.Enter(editor.Scene, [&](Store &store) {
		store.Set<scene::Simulated>(crate, {});
		first = store.CreateInstance(scene::LightProbeVolumeClass(), "First");
		second = store.CreateInstance(scene::LightProbeVolumeClass(), "Second");
		scene::LightProbes probes;
		probes.Size = {4, 4, 4};
		for (const Entity volume : {first, second}) {
			store.SetParent(volume, scene::WorkspaceOf(store));
			store.Set(volume, probes);
		}
		store.Set(first, scene::Transform{core::CFrame(Vector3{0, 2.5f, 0})});
		store.Set(second, scene::Transform{core::CFrame(Vector3{20, 2.5f, 0})});
	});
	const std::vector<scene::DrawInstance> rows{
		Block(floor, {0, -0.5f, 0}, {40, 0.5f, 40}), Block(crate, {0, 2.5f, 0}, {1.5f, 1.5f, 1.5f})
	};
	render::View view;
	view.World = 5;
	view.WorldName = Name("Great Hall");
	view.Instances = rows;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {0.5f, 0.5f, 0.5f};
	view.Lighting.OutdoorAmbient = view.Lighting.Direct = {0, 0, 0};

	studio::LightProbeBaking baking;
	const auto step = [&] {
		editor.Worlds.Enter(editor.Scene, [&](Store &store) {
			baking.Step(renderer, store, "Great Hall", view);
		});
	};
	const auto land = [&] {
		const auto recording = editor.Log.TryBeginRecording("Bake light probes");
		REQUIRE(recording);
		bool landed = false;
		std::string error;
		editor.Worlds.Enter(editor.Scene, [&](Store &store) {
			landed = baking.Land(store, editor.Log, baked, error);
		});
		INFO(error);
		CHECK(landed);
		CHECK(editor.Log.FinishRecording(*recording, studio::FinishOperation::Commit));
	};
	const auto bake = [&] {
		for (int frame = 0; frame < 5000 && baking.Bytes.empty() && !baking.Queue.empty(); ++frame)
			step();
		INFO(baking.Status);
		REQUIRE_FALSE(baking.Bytes.empty());
	};

	size_t volumes = 0;
	editor.Worlds.Enter(editor.Scene, [&](Store &store) { volumes = baking.AskAll(editor.Scene, store); });
	CHECK(volumes == 2);
	baking.Ask(editor.Scene, first);
	CHECK(baking.Queue.size() == 2);
	CHECK(baking.Wants(editor.Scene));
	CHECK_FALSE(baking.Wants(world::WorldId{}));
	bake();
	// The crate moves, so none of the probes it stands round is taken to be inside of something.
	CHECK(baking.Bake->Buried() == 0);
	const std::string name = baking.Content;
	CHECK(name.starts_with("light/great-hall/"));
	CHECK(name.ends_with(".atex"));
	land();
	bake();
	CHECK(baking.Content != name);
	land();
	CHECK(baking.Queue.empty());
	CHECK(baking.Finished == 2);
	CHECK(baking.Failed == 0);

	std::ifstream file(baked / name, std::ios::binary);
	const std::vector<char> bytes{std::istreambuf_iterator<char>(file), {}};
	core::ByteReader reader(std::as_bytes(std::span(bytes)));
	assets::TextureData picture;
	REQUIRE(assets::Texture::Read(reader, picture));
	CHECK(picture.Width == render::ProbePictureOf(8).Width);

	// Undo takes the last picture away and leaves the one before.
	editor.Worlds.Enter(editor.Scene, [&](Store &store) {
		CHECK(BakedOf(store, first) == name);
		CHECK_FALSE(BakedOf(store, second).empty());
	});
	CHECK(editor.Log.Undo());
	editor.Worlds.Enter(editor.Scene, [&](Store &store) {
		CHECK(BakedOf(store, first) == name);
		CHECK(BakedOf(store, second).empty());
	});

	// The same scene has the same name, and one with another lamp or another floor does not.
	const auto named = [&](const render::View &seen) {
		scene::LightProbes probes;
		probes.Size = {4, 4, 4};
		return render::LightProbeContent("Great Hall", seen, core::CFrame(Vector3{0, 2.5f, 0}), probes);
	};
	std::vector<scene::DrawInstance> still;
	editor.Worlds.Enter(editor.Scene, [&](Store &store) {
		render::StillRows(store, view.WorldName, rows, still);
	});
	REQUIRE(still.size() == 1);
	render::View seen = view;
	seen.Instances = still;
	CHECK(named(seen) == name);
	still[0].Tint.R = 0.7f;
	CHECK(named(seen) != name);

	// A volume that goes away while it waits is passed over.
	baking.Ask(editor.Scene, second);
	editor.Destroy(second, "Second");
	step();
	CHECK(baking.Queue.empty());
	CHECK(baking.Failed == 1);
	CHECK_FALSE(baking.Status.empty());

	// A reflection probe waits in the same line and has a picture of its own kind.
	Entity round;
	editor.Worlds.Enter(editor.Scene, [&](Store &store) {
		round = store.CreateInstance(scene::ReflectionProbeClass(), "Round");
		store.SetParent(round, scene::WorkspaceOf(store));
		scene::ReflectionProbe probe;
		probe.Resolution = 64;
		store.Set(round, probe);
		store.Set(round, scene::Transform{core::CFrame(Vector3{0, 2.5f, 0})});
		volumes = baking.AskAll(editor.Scene, store);
	});
	CHECK(volumes == 2);
	bake();
	land();
	bake();
	CHECK(baking.Bake->Probes() == 1);
	CHECK(baking.Bake->Buried() == 0);
	const std::string mirror = baking.Content;
	CHECK(mirror != name);
	land();
	CHECK(baking.Status.starts_with("reflection probe baked, "));
	editor.Worlds.Enter(editor.Scene, [&](Store &store) {
		CHECK(store.Get<scene::ReflectionProbe>(round)->Baked.Text() == mirror);
	});
	std::ifstream mirrored(baked / mirror, std::ios::binary);
	const std::vector<char> kept{std::istreambuf_iterator<char>(mirrored), {}};
	core::ByteReader again(std::as_bytes(std::span(kept)));
	REQUIRE(assets::Texture::Read(again, picture));
	CHECK(picture.Width == render::ReflectionPictureOf(64).Width);
	CHECK(picture.Height == render::ReflectionPictureOf(64).Height);

	std::filesystem::remove_all(baked);
	renderer.Shutdown();
	SDL_QuitSubSystem(SDL_INIT_VIDEO);
}
