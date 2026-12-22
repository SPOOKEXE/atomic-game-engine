#include "../RenderFixture.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.foliagepicture");

namespace {
	struct FoliagePictures {
		test::FixtureDevice Device;
		core::Name Pipeline{"foliage-picture"};
		SceneTarget Target{320, 240};
		OverlayImage Overlay;

		FoliagePictures() {
			Device.Initialise();
			graph::RenderGraph graph;
			core::Name offender;
			REQUIRE(
				graph::Build(graph::DefaultPbrDocument(), graph, offender) ==
				graph::PipelineDocumentStatus::Ok
			);
			REQUIRE(Device.Render.SetPipeline(Pipeline, graph));
		}

		View Look() {
			View view;
			view.World = 31;
			view.WorldName = core::Name("foliage-picture-world");
			view.Pipeline = Pipeline;
			view.Target = &Target;
			view.CameraFrame = core::CFrame::LookAt({0.0f, 5.0f, 9.0f}, {0.0f, 0.5f, 0.0f});
			return view;
		}

		// The picture after `frames` frames, and in `FOLIAGE_PICTURES` when set.
		std::vector<uint8_t> Take(View view, uint32_t frames, const char *name) {
			for (uint32_t frame = 0; frame + 1 < frames; ++frame)
				REQUIRE(Device.Render.Render({&view, 1}, Overlay, nullptr, false).Submitted);
			if (const char *folder = std::getenv("FOLIAGE_PICTURES"))
				RequestSceneCapture(Device.Render, std::filesystem::path(folder) / name, 0);
			const uint64_t token = RequestSceneCapture(Device.Render, SceneCaptureRequest{.ViewSlot = 0});
			REQUIRE(Device.Render.Render({&view, 1}, Overlay, nullptr, true).Submitted);
			auto taken = TakeSceneCapture(Device.Render, token);
			REQUIRE(taken);
			return std::move(taken->Pixels);
		}
	};

	// Pixels whose channels differ by more than `least`.
	size_t FoliageDiffering(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, int least) {
		REQUIRE(a.size() == b.size());
		size_t count = 0;
		for (size_t pixel = 0; pixel + 3 < a.size(); pixel += 4) {
			int most = 0;
			for (size_t channel = 0; channel < 3; ++channel)
				most = std::max(most, std::abs(int(a[pixel + channel]) - int(b[pixel + channel])));
			count += most > least ? 1 : 0;
		}
		return count;
	}

	// A world with one field and its species, seen through the collector.
	struct FoliageWorld {
		ecs::Store Store{"foliage-picture"};
		ecs::Entity Field, Species;
		std::vector<FoliageFieldView> Views;

		FoliageWorld() {
			scene::RegisterSceneClasses();
			Field = Store.CreateInstance(scene::FoliageFieldClass(), "Field");
			Store.Set(Field, scene::Transform{});
			Species = Store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
			Store.SetParent(Species, Field);
			auto &look = *Store.GetMutable<scene::FoliageSpecies>(Species);
			look.WindStrength = look.WindFlutter = 0.0f;
			look.Roughness = 0.65f;
			look.AlphaCutoff = 0.0f;
		}

		scene::FoliageSpecies &Look() {
			return *Store.GetMutable<scene::FoliageSpecies>(Species);
		}

		std::span<const FoliageFieldView> Collect() {
			CollectFoliage(Store, Views);
			return Views;
		}
	};
}

TEST_CASE("plants are drawn, shaded and shadowed as parts are", "[render][foliage][gpu]") {
	FoliagePictures pictures;
	const core::Name cube(assets::BuiltinName(assets::BuiltinMesh::Cube));
	const core::Name sphere(assets::BuiltinName(assets::BuiltinMesh::Sphere));
	scene::DrawInstance floor;
	floor.Source = 1;
	floor.Frame.Position = {0.0f, -0.5f, 0.0f};
	floor.HalfExtent = {8.0f, 0.5f, 8.0f};

	// Two turned cubes, once as parts and once as plants of a turned field.
	std::vector<scene::DrawInstance> parts{floor, floor, floor};
	parts[1].Source = 2;
	parts[1].Mesh = cube;
	parts[1].Frame = core::CFrame::Angles(0.0f, 0.5f, 0.2f);
	parts[1].Frame.Position = {-1.6f, 1.4f, 0.0f};
	parts[1].HalfExtent = {1.0f, 1.0f, 1.0f};
	parts[1].Tint = {0.8f, 0.1f, 0.1f};
	parts[2] = parts[1];
	parts[2].Source = 3;
	parts[2].Frame.Position = {1.8f, 1.2f, 1.0f};
	parts[2].HalfExtent = {0.6f, 0.6f, 0.6f};
	parts[2].Tint = {0.1f, 0.2f, 0.8f};

	FoliageWorld world;
	world.Look().Meshes[0] = cube;
	core::CFrame home = core::CFrame::Angles(0.0f, 0.7f, 0.0f);
	home.Position = {0.4f, 0.3f, -0.2f};
	world.Store.Set(world.Field, scene::Transform{home});
	std::vector<scene::FoliageInstance> plants;
	for (size_t part : {1, 2})
		plants.push_back(
			scene::MakeFoliageInstance(
				home.Inverse() * parts[part].Frame, parts[part].HalfExtent.X * 2.0f, parts[part].Tint
			)
		);
	REQUIRE(scene::AddFoliage(world.Store, world.Field, core::Name("Tree"), plants));

	View view = pictures.Look();
	view.Instances = std::span(parts).first(1);
	const auto bare = pictures.Take(view, 3, "bare.bmp");
	view.Instances = parts;
	const auto asParts = pictures.Take(view, 3, "parts.bmp");
	view.Instances = std::span(parts).first(1);
	view.Foliage = world.Collect();
	const auto asPlants = pictures.Take(view, 3, "plants.bmp");
	const size_t seen = FoliageDiffering(bare, asParts, 12);
	CHECK(seen > 2000);
	CHECK(FoliageDiffering(bare, asPlants, 12) > seen * 95 / 100);
	CHECK(FoliageDiffering(asParts, asPlants, 24) < seen / 50);

	SECTION("the same picture is kept until something asks for another") {
		Renderer &renderer = pictures.Device.Render;
		CHECK(renderer.TextureAnimationSignature(1.0) == renderer.TextureAnimationSignature(2.0));
		world.Look().WindStrength = 1.0f;
		view.Foliage = world.Collect();
		view.Wind = core::Vector3{12.0f, 0.0f, 0.0f};
		const auto blown = pictures.Take(view, 2, "wind.bmp");
		// The wind bends them, and a retained picture is drawn again while it blows.
		CHECK(FoliageDiffering(asPlants, blown, 12) > 100);
		CHECK(renderer.TextureAnimationSignature(1.0) != renderer.TextureAnimationSignature(2.0));
		view.Wind = core::Vector3{};
		CHECK(FoliageDiffering(asPlants, pictures.Take(view, 2, "calm.bmp"), 2) == 0);
		CHECK(renderer.TextureAnimationSignature(1.0) == renderer.TextureAnimationSignature(2.0));
	}

	SECTION("a level takes over at its distance and a plant ends at its own") {
		// Shadows are cast by a coarser level than the eye sees, so they stay out.
		world.Look().CastShadow = false;
		view.Foliage = world.Collect();
		const auto unshadowed = pictures.Take(view, 2, "unshadowed.bmp");
		world.Look().Meshes[1] = sphere;
		world.Look().LodDistances[0] = 1.0f;
		view.Foliage = world.Collect();
		const auto coarse = pictures.Take(view, 2, "coarse.bmp");
		CHECK(FoliageDiffering(unshadowed, coarse, 12) > 300);
		// The first level again, by asking for it from further away.
		world.Look().LodDistances[0] = 500.0f;
		view.Foliage = world.Collect();
		CHECK(FoliageDiffering(unshadowed, pictures.Take(view, 2, "fine.bmp"), 2) == 0);
		// Partway through a change the two levels share the pixels between them, so
		// a plant whose levels are one mesh never shows it.
		world.Look().Meshes[1] = cube;
		for (const float start : {3.0f, 5.0f, 7.0f, 9.0f, 11.0f, 13.0f, 17.0f, 23.0f}) {
			INFO("second level from " << start);
			world.Look().LodDistances[0] = start;
			view.Foliage = world.Collect();
			CHECK(FoliageDiffering(unshadowed, pictures.Take(view, 2, "between.bmp"), 2) == 0);
		}
		world.Look().CullDistance = 0.5f;
		view.Foliage = world.Collect();
		CHECK(FoliageDiffering(bare, pictures.Take(view, 2, "culled.bmp"), 2) == 0);
	}

	SECTION("erased plants go, and a world without a field draws none") {
		CHECK(scene::EraseFoliage(world.Store, world.Field, parts[2].Frame.Position, 0.1f) == 1);
		view.Foliage = world.Collect();
		const auto one = pictures.Take(view, 2, "erased.bmp");
		CHECK(FoliageDiffering(one, asPlants, 12) > 300);
		CHECK(FoliageDiffering(one, bare, 12) > 1000);
		view.Foliage = {};
		CHECK(FoliageDiffering(bare, pictures.Take(view, 2, "gone.bmp"), 0) == 0);
		// Behind the camera there is nothing to draw, and nothing breaks.
		view.Foliage = world.Collect();
		view.CameraFrame = core::CFrame::LookAt({0.0f, 5.0f, 9.0f}, {0.0f, 5.0f, 30.0f});
		(void)pictures.Take(view, 2, "behind.bmp");
	}
}

TEST_CASE("a world's plants reach its view, read again only when they change", "[render][foliage]") {
	FoliageWorld world;
	const core::Name tree("Tree");
	std::vector<scene::FoliageInstance> plants;
	for (int at = 0; at < 40; ++at)
		plants.push_back(
			scene::MakeFoliageInstance(core::CFrame(core::Vector3{float(at) * 5.0f, 0.0f, 0.0f}))
		);
	REQUIRE(scene::AddFoliage(world.Store, world.Field, tree, plants));
	const auto first = world.Collect();
	REQUIRE(first.size() == 1);
	CHECK(first[0].Source == world.Field);
	CHECK(first[0].Batches.size() == 4);
	REQUIRE(first[0].Species.size() == 1);
	CHECK(first[0].Casts);
	CHECK(first[0].Maximum.X == 195.0f);
	const uint64_t revision = first[0].Revision;

	// Another instance in the world changes nothing, so the picture is kept.
	View view;
	view.WorldName = core::Name("foliage-view");
	const auto signature = [&] {
		view.Foliage = world.Collect();
		return ScenePresentationSignature(view, {});
	};
	const uint64_t still = signature();
	const ecs::Entity other = world.Store.CreateInstance(scene::FoliageFieldClass(), "Other");
	CHECK(world.Collect()[0].Revision == revision);
	world.Store.DestroyInstance(other);
	CHECK(signature() == still);

	// A species that goes leaves its batches waiting, and one of that name
	// anywhere brings them back.
	const scene::FoliageSpecies look = world.Look();
	world.Store.DestroyInstance(world.Species);
	const uint64_t without = signature();
	CHECK(world.Views[0].Batches.size() == 4);
	CHECK_FALSE(world.Views[0].Casts);
	CHECK(without != still);
	const ecs::Entity again = world.Store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
	world.Store.Set(again, look);
	CHECK(signature() == still);

	// A generated field is built by being shown.
	scene::RegisterFoliageGenerator(core::Name("foliage-picture-row"), [&](const scene::FoliageRequest &) {
		return scene::BatchFoliage(tree, plants);
	});
	const ecs::Entity made = world.Store.CreateInstance(scene::FoliageFieldClass(), "Made");
	world.Store.Set(made, scene::Transform{});
	world.Store.GetMutable<scene::FoliageField>(made)->Generator = core::Name("foliage-picture-row");
	const auto both = world.Collect();
	REQUIRE(both.size() == 2);
	CHECK(both[1].Batches.size() == 4);
	scene::RegisterFoliageGenerator(core::Name("foliage-picture-row"), {});

	world.Store.GetMutable<scene::FoliageField>(world.Field)->Enabled = false;
	REQUIRE(world.Collect().size() == 1);
	CHECK(world.Views[0].Source == made);
}
