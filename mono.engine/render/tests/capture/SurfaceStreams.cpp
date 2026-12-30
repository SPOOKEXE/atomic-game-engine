#include "../PictureScenes.hpp"
#include "../RenderFixture.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/ext/matrix_clip_space.hpp>

#include <array>
#include <optional>
#include <span>
#include <vector>

TEST_SUITE_ID("engine.render.surfacestreams")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using namespace engine;

namespace {
	// A strip of `length` about `centre`, across the eye.
	std::array<effects::RibbonVertex, 4> StripAt(const Vector3 &centre, float length) {
		const float half = length * 0.5f;
		return {
			effects::RibbonVertex{centre + Vector3{-half, 0.1f, 0}, {0, 0}, 0xFF00FF00},
			effects::RibbonVertex{centre + Vector3{-half, -0.1f, 0}, {0, 1}, 0xFF00FF00},
			effects::RibbonVertex{centre + Vector3{half, 0.1f, 0}, {1, 0}, 0xFF00FF00},
			effects::RibbonVertex{centre + Vector3{half, -0.1f, 0}, {1, 1}, 0xFF00FF00}
		};
	}

	// The strips of a view, each a run of its own with its box measured.
	struct Strips {
		std::vector<effects::RibbonVertex> Vertices;
		std::vector<effects::RibbonRun> Runs;

		void Add(const Vector3 &centre, float length = 1.0f) {
			effects::RibbonRun &run = Runs.emplace_back();
			run.First = uint32_t(Vertices.size());
			run.Count = 4;
			for (const effects::RibbonVertex &vertex : StripAt(centre, length))
				Vertices.push_back(vertex);
			effects::MeasureRibbon(run, Vertices);
		}

		void Show(render::View &view) const {
			view.RibbonVertices = Vertices;
			view.RibbonRuns = Runs;
		}
	};

	// A world whose emitters each let out one short-lived particle that stands where it was born.
	struct Sparks {
		ecs::Store Store{"surface-streams"};
		render::ParticleFrame Frame;

		Sparks() {
			effects::RegisterEffectClasses();
			effects::InstallParticles(Store, 64, 64);
			Store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
		}

		ecs::Entity Add(const Vector3 &at) {
			scene::PartDesc place;
			place.Simulated = false;
			place.Size = {0.001f, 0.001f, 0.001f};
			place.Frame.Position = at;
			const ecs::Entity part = scene::MakePart(Store, place);
			const ecs::Entity emitter = Store.CreateInstance(ecs::Classes::Find(Name("ParticleEmitter")));
			REQUIRE(Store.SetParent(emitter, part));
			auto &settings = *Store.GetMutable<effects::ParticleEmitter>(emitter);
			settings.Rate = 0;
			settings.Lifetime = core::NumberRange{0.1f, 0.1f};
			settings.Speed = core::NumberRange{0, 0};
			settings.Size = core::NumberSequence{1};
			scene::ResolveAttachments(Store);
			effects::RefreshEmitters(Store);
			REQUIRE(effects::EmitParticles(Store, emitter, 1));
			return part;
		}

		void Step(render::View &view) {
			scene::ResolveAttachments(Store);
			effects::RefreshEmitters(Store);
			(void)effects::StepParticles(Store, 1.0f / 60.0f);
			render::CollectParticleBatches(Store, Frame);
			view.Particles = Frame.Batches;
			view.ParticleRevision = Frame.Revision;
			view.ParticleLayoutRevision = Frame.LayoutRevision;
			view.ParticleResidentRevision = Frame.ResidentRevision;
			view.ParticleBlocks = Frame.BlockCount;
			view.ParticlePool = Frame.Pool;
			view.ParticleDelta = 1.0f / 60.0f;
		}
	};

	// Signs on faces in the world, and one line on the screen.
	struct Signs {
		ecs::Store Store{"surface-streams-signs"};
		ecs::Entity Board;
		gui::DrawList List;

		Signs() {
			gui::RegisterGuiClasses();
			Board = Store.CreateInstance(gui::GuiClass("SurfaceGui"), "Board");
			gui::SpatialCanvas canvas;
			canvas.Size = {100, 100};
			canvas.Origin = {-2, 4, 3};
			canvas.AxisX = {4, 0, 0};
			canvas.AxisY = {0, -4, 0};
			canvas.Normal = {0, 0, -1};
			Store.Set(Board, canvas);
			const ecs::Entity screen = Store.CreateInstance(gui::GuiClass("ScreenGui"), "Screen");
			for (const bool spatial : {false, true}) {
				gui::DrawCommand &command = List.Commands.emplace_back();
				command.Collector = spatial ? Board : screen;
				command.Spatial = spatial;
				command.Bounds = {{0, 0}, {50, 50}};
				command.Clip = {{0, 0}, {100, 100}};
				command.Tint = {1, 0, 0};
			}
		}
	};
}

TEST_CASE("a picture is signed by the ribbons in its sight", "[render][surface-streams]") {
	const std::array ahead{
		graph::Frustum::FromViewProjection(glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 100.0f))
	};
	render::View view;
	CHECK(render::SeenRibbonsSignature(view, ahead) == 0);

	Strips strips;
	strips.Add({0, 0, 20});
	strips.Show(view);
	CHECK(render::SeenRibbonsSignature(view, ahead) == 0);

	strips.Add({0, 0, -20});
	strips.Show(view);
	const std::optional<uint64_t> shown = render::SeenRibbonsSignature(view, ahead);
	REQUIRE(shown.has_value());
	CHECK(*shown != 0);

	// One behind the eye may move, and be gone, which moves the other in the stream.
	Strips others;
	others.Add({0, 0, -20});
	others.Show(view);
	CHECK(render::SeenRibbonsSignature(view, ahead) == shown);
	others.Vertices[0].Position.Y += 0.01f;
	others.Show(view);
	CHECK(render::SeenRibbonsSignature(view, ahead) != shown);

	// The grain of a graded one moves on a clock.
	others.Runs[0].Effect = scene::SurfaceEffect::NightVision;
	others.Show(view);
	CHECK_FALSE(render::SeenRibbonsSignature(view, ahead).has_value());
	others.Runs[0].Box = strips.Runs[0].Box;
	others.Show(view);
	CHECK(render::SeenRibbonsSignature(view, ahead) == 0);

	// So does a run that is not all there.
	others.Add({0, 0, -20});
	others.Runs[1].Count = 6;
	others.Show(view);
	CHECK_FALSE(render::SeenRibbonsSignature(view, ahead).has_value());
}

TEST_CASE(
	"a mirror keeps its picture until something it sees changes", "[render][gpu][mirror][surface-streams]"
) {
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	auto &renderer = fixture.Render;
	graph::RenderGraph pipeline;
	Name offender;
	REQUIRE(
		graph::Build(graph::DefaultWorldHdrDocument(), pipeline, offender) ==
		graph::PipelineDocumentStatus::Ok
	);
	REQUIRE(renderer.SetPipeline(Name("surface-streams"), pipeline));
	const Name cube("surface-streams.cube");
	REQUIRE(renderer.AddMesh(cube, assets::MakeBuiltin(assets::BuiltinMesh::Cube)));

	// The mirror stands ahead of the eye, so what it shows is behind the eye.
	render::test::MirrorScene mirror({}, {0, 0, -4}, 2, 2, 64, 64);
	mirror.Part.Mesh = cube;
	scene::DrawInstance wall;
	wall.Source = 1;
	wall.Mesh = cube;
	wall.Frame.Position = {0, 0, 30};
	wall.HalfExtent = {20, 20, 0.5f};
	const std::array rows{wall, mirror.Part};
	render::SceneTarget target{64, 64};
	render::View view;
	view.Pipeline = Name("surface-streams");
	view.Target = &target;
	view.Instances = rows;
	view.Surfaces = std::span(&mirror.Surface, 1);
	view.OverrideLighting = true;
	view.Lighting.Ambient = {1, 1, 1};

	const Vector3 seen{0, 0, 4}, unseen{0, 0, -40};
	render::OverlayImage overlay;
	render::InterfacePass interface;
	render::FrameOverlayHook *hook = nullptr;
	const auto pictures = [&] {
		const auto result = renderer.Render(std::span(&view, 1), overlay, hook, false);
		REQUIRE(result.Submitted);
		return result.SurfacePasses;
	};
	// The first pictures, and the one drawn before anybody asked what was in it.
	const auto settle = [&] {
		for (int frame = 0; frame < 4; ++frame)
			(void)pictures();
	};
	settle();
	REQUIRE(pictures() == 0);

	SECTION("particles") {
		Sparks sparks;
		(void)sparks.Add(unseen);
		const auto frame = [&] {
			sparks.Step(view);
			return pictures();
		};
		for (int warm = 0; warm < 4; ++warm)
			(void)frame();
		for (int still = 0; still < 3; ++still)
			CHECK(frame() == 0);

		// One it sees moves on its own, so each picture is another one.
		const ecs::Entity near = sparks.Add(seen);
		for (int moving = 0; moving < 3; ++moving)
			CHECK(frame() == 1);

		// The picture without it has to be drawn once, when the last of it is gone.
		sparks.Store.DestroyInstance(near);
		uint32_t after = 0;
		for (int gone = 0; gone < 30; ++gone)
			after += frame();
		CHECK(after >= 1);
		CHECK(frame() == 0);
	}

	SECTION("ribbons") {
		Strips strips;
		strips.Add(unseen);
		strips.Show(view);
		CHECK(pictures() == 0);
		for (int step = 0; step < 3; ++step) {
			strips.Vertices[0].Position.X += 0.1f;
			strips.Show(view);
			CHECK(pictures() == 0);
		}
		// One that it sees is drawn when it comes, when it moves and when it goes.
		Strips both = strips;
		both.Add(seen);
		both.Show(view);
		CHECK(pictures() == 1);
		CHECK(pictures() == 0);
		both.Vertices[4].Position.X += 0.1f;
		both.Show(view);
		CHECK(pictures() == 1);
		CHECK(pictures() == 0);
		strips.Show(view);
		CHECK(pictures() == 1);
		CHECK(pictures() == 0);
	}

	SECTION("signs") {
		const auto backend = renderer.Backend();
		REQUIRE(interface.Initialise(backend.Device, backend.ColourFormat));
		hook = &interface;
		Signs signs;
		const auto submit = [&] {
			interface.Submit(signs.List, {64, 64}, {64, 64}, signs.Store);
			return pictures();
		};
		CHECK(submit() == 1);
		CHECK(submit() == 0);

		// The screen is in no mirror, though it shares the mesh.
		signs.List.Commands[0].Bounds.Max.X = 60;
		signs.List.Commands.insert(signs.List.Commands.begin(), signs.List.Commands[0]);
		CHECK(submit() == 0);

		signs.List.Commands.back().Tint = {0, 1, 0};
		CHECK(submit() == 1);
		CHECK(submit() == 0);
		signs.Store.GetMutable<gui::SpatialCanvas>(signs.Board)->Origin.X += 0.1f;
		CHECK(submit() == 1);
		CHECK(submit() == 0);
		// How far the eye is from it is measured anew for each picture.
		signs.Store.GetMutable<gui::SpatialCanvas>(signs.Board)->CurrentDistance += 1.0f;
		CHECK(submit() == 0);
		signs.Store.GetMutable<gui::SpatialCanvas>(signs.Board)->Visible = false;
		CHECK(submit() == 1);
		CHECK(submit() == 0);
	}

	SECTION("a hook that cannot tell what it draws") {
		struct Unknown final : render::FrameOverlayHook {
			bool Prepare(void *) override {
				return true;
			}
			void Record(void *, void *) override {}
		} unknown;
		hook = &unknown;
		CHECK(pictures() == 1);
		CHECK(pictures() == 1);
	}
}
