// The Hall of Materials: procedural PBR stone, runtime shaders and two Image
// Composer graphs authored by one scene. The GPU half of the graphs is checked
// by the client's `MaterialsRender` case; this suite checks the inputs every
// exhibit hands the renderer and that the scene keeps moving them.

#include <engine/core/Flags.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/LightingEffects.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/materials/MaterialGraphs.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <numbers>
#include <string>
#include <string_view>
#include <tuple>

TEST_SUITE_ID("engine.examples.materials")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")

using Catch::Approx;
using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Scheduler;
using engine::ecs::Store;
using engine::examples::ExamplePath;

namespace {
	// Loads with both script roles, so the demo camera companion runs as it
	// does in a client.
	bool LoadSceneForViewer(Store &store, Scheduler &systems, const std::string &path, std::string &error) {
		engine::script::RuntimeLimits limits;
		limits.Role = engine::script::HostRole::OfBoth();
		return engine::examples::LoadScene(store, systems, path, error, nullptr, &limits);
	}

	// A workspace child by name.
	Entity InScene(const Store &store, std::string_view name) {
		return store.FindFirstChild(engine::scene::WorkspaceOf(store), name);
	}

	// Points the asset root at the staged examples rather than the test binary, and asks for the
	// hall without the rooms behind its doorways, which have materials of their own.
	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
			Ask("Stage=false");
		}

		~StagedAssets() {
			Ask("");
			engine::core::Paths::SetAssetsOverride(Previous);
		}

		static void Ask(std::string_view attributes) {
			engine::examples::DeclareFlags();
			engine::core::Flags::Set(
				"demo.attributes", attributes, engine::core::FlagSource::CommandLine
			);
		}
	};

	// Each relief orb's `SetGeometry` waits for the deterministic editable mesh
	// barrier, so the builder finishes the exhibits after it one tick per orb.
	void TickPastReliefCommits(Store &store, Scheduler &systems) {
		for (size_t tick = 0; tick < 4; tick++) {
			systems.Tick(store, 1.0f / 60.0f);
		}
	}

	// The hall, loaded and ticked past the editable mesh commits.
	struct Hall {
		const StagedAssets Assets;
		Store World{"materials"};
		Scheduler Systems;
		std::string Error;
		bool Loaded = false;

		Hall() {
			Loaded = LoadSceneForViewer(World, Systems, ExamplePath("Materials.luau"), Error);
			if (Loaded) TickPastReliefCommits(World, Systems);
		}

		void Tick(size_t ticks) {
			for (size_t tick = 0; tick < ticks; tick++) {
				Systems.Tick(World, 1.0f / 60.0f);
			}
		}

		engine::core::CFrame FrameOf(std::string_view name) const {
			const auto *transform = World.Get<engine::scene::Transform>(InScene(World, name));
			REQUIRE(transform != nullptr);
			return transform->Frame;
		}
	};

	// The light under a lamp part.
	const engine::scene::Light *LightUnder(const Store &store, Entity lamp) {
		const engine::scene::Light *found = nullptr;
		store.EachChild(lamp, [&](Entity child) {
			if (const auto *light = store.Get<engine::scene::Light>(child)) found = light;
		});
		return found;
	}
}

// One hall: every exhibit framed from the demo camera under a dusk sky, every
// procedural PBR map bound to its relief orb, and the image graph exhibits fed
// from Luau, then a second of heartbeats moving their inputs and the orbs.
TEST_CASE(
	"the materials hall frames, maps and drives every exhibit",
	"[examples][scene][materials][pbr][imagegraph]"
) {
	Hall hall;
	INFO(hall.Error);
	REQUIRE(hall.Loaded);
	{
		Store &store = hall.World;

		const auto *active = store.Resource<engine::scene::ActiveCamera>();
		REQUIRE(active != nullptr);
		const Entity camera = active->Entity;
		REQUIRE(store.Alive(camera));
		CHECK(store.InstanceNameOf(camera) == Name("MaterialsCamera"));
		CHECK(Store::IsPredicted(camera));
		CHECK(engine::ecs::IsClientLocalInstance(store, camera));
		const auto *lens = store.Get<engine::scene::Camera>(camera);
		REQUIRE(lens != nullptr);
		CHECK(lens->FieldOfViewRadians == Approx(55.0f * std::numbers::pi_v<float> / 180.0f));
		const auto *pose = store.Get<engine::scene::Transform>(camera);
		REQUIRE(pose != nullptr);
		CHECK(pose->Frame.Position == engine::core::Vector3{0, 8.5f, 22});

		// Every exhibit sits in front of the eye, inside the view cone.
		const float halfAngle = lens->FieldOfViewRadians / 2;
		for (const char *exhibit :
			 {"CoolStonePbr",
			  "DefaultPbr",
			  "WarmStonePbr",
			  "FillStonePbr",
			  "ShaderMesh",
			  "ShaderSurface",
			  "GalaxyTriangle",
			  "RuneTablet"}) {
			INFO(exhibit);
			const auto local = pose->Frame.PointToObjectSpace(hall.FrameOf(exhibit).Position);
			REQUIRE(local.Z < 0.0f);
			CHECK(std::abs(local.Y / local.Z) < std::tan(halfAngle));
		}

		const engine::scene::WorldLighting lighting = engine::scene::LightingOf(store);
		CHECK(lighting.EnvironmentState.HasAtmosphereCompute);
		CHECK(lighting.EnvironmentState.Skybox == engine::scene::SkyboxSource::Compute);

		// Cool from the left, warm from the right, a fill and a raking rune light.
		for (const auto &[lampName, kind, brightness] : std::array{
				 std::tuple{"CoolPointLamp", engine::scene::LightKind::Point, 260.0f},
				 std::tuple{"WarmSpotLamp", engine::scene::LightKind::Spot, 100.0f},
				 std::tuple{"StoneFillLamp", engine::scene::LightKind::Point, 110.0f},
				 std::tuple{"RuneLamp", engine::scene::LightKind::Point, 2.0f},
			 }) {
			INFO(lampName);
			const Entity lamp = InScene(store, lampName);
			REQUIRE(lamp != engine::ecs::NULL_ENTITY);
			const auto *light = LightUnder(store, lamp);
			REQUIRE(light != nullptr);
			CHECK(light->Kind == kind);
			CHECK(light->Brightness == Approx(brightness));
			CHECK(light->Enabled);
		}
	}
	{
		Store &store = hall.World;

		// The renderer owns material resolution, so the generic scene loader leaves
		// it unscheduled. Resolve once here to inspect the same derived draw inputs
		// the client's pre-render phase consumes. The four orbs share one
		// Material; the triangle, the tablet, two shader exhibits and two crates have their own.
		REQUIRE(engine::scene::ResolveMaterials(store) == 10);

		// One graph, two materials: each keeps its own values, and only the two keyword
		// sets in use are shaders to build.
		const Entity dissolve = InScene(store, "Dissolve");
		const auto permutations = engine::scene::GraphPermutationsOf(store, dissolve);
		REQUIRE(permutations.Materials.size() == 2);
		CHECK(permutations.Declared == 2);
		CHECK(permutations.Used.size() == 2);
		const auto *ember = store.Get<engine::scene::MaterialRef>(permutations.Materials[0]);
		const auto *frost = store.Get<engine::scene::MaterialRef>(permutations.Materials[1]);
		REQUIRE(ember != nullptr);
		REQUIRE(frost != nullptr);
		CHECK(ember->Shader == frost->Shader);
		CHECK(ember->Keywords == Name("GLOW"));
		CHECK_FALSE(std::ranges::equal(ember->Parameters, frost->Parameters));

		const Entity sharedAssets =
			engine::scene::ServiceOf(store, engine::ecs::Classes::Find(Name("ReplicatedStorage")));
		REQUIRE(sharedAssets != engine::ecs::NULL_ENTITY);
		const std::array maps{
			"PbrDemo_Colour",
			"PbrDemo_Normal",
			"PbrDemo_Roughness",
			"PbrDemo_Occlusion",
			"PbrDemo_Metalness",
			"PbrDemo_Emissive",
		};
		std::array<Name, std::tuple_size_v<decltype(maps)>> contentIds{};
		for (size_t index = 0; index < maps.size(); index++) {
			const Entity image = store.FindFirstChild(sharedAssets, maps[index]);
			REQUIRE(image != engine::ecs::NULL_ENTITY);
			const auto *editable = store.Get<engine::scene::EditableImage>(image);
			REQUIRE(editable != nullptr);
			CHECK(editable->Width == 256);
			CHECK(editable->Height == 256);
			CHECK(editable->Revision > 0);
			// The painted maps vary across the stone; metalness and emissive are flat.
			if (index < 4) {
				const auto stonePixel = editable->Pixels.begin() + (160 * 256 + 160) * 4;
				CHECK_FALSE(std::equal(editable->Pixels.begin(), editable->Pixels.begin() + 4, stonePixel));
			}
			contentIds[index] = engine::scene::EditableImageContentName(store, image);
		}

		for (const char *orb : {"CoolStonePbr", "DefaultPbr", "WarmStonePbr", "FillStonePbr"}) {
			INFO(orb);
			const Entity meshEntity = store.FindFirstChild(sharedAssets, std::string(orb) + "_ReliefMesh");
			REQUIRE(meshEntity != engine::ecs::NULL_ENTITY);
			const auto *mesh = store.Get<engine::scene::EditableMesh>(meshEntity);
			REQUIRE(mesh != nullptr);
			CHECK(mesh->Positions.size() == 85 * 113);
			CHECK(mesh->Indices.size() == 84 * 112 * 6);
			// The relief changes the silhouette, and the winding faces outwards.
			const auto radius = [](const engine::core::Vector3 &point) { return point.Magnitude(); };
			const auto [minimum, maximum] = std::minmax_element(
				mesh->Positions.begin(), mesh->Positions.end(), [&](const auto &left, const auto &right) {
					return radius(left) < radius(right);
				}
			);
			CHECK(radius(*maximum) - radius(*minimum) > 0.07f);
			const auto &a = mesh->Positions[mesh->Indices[29 * 3]];
			const auto &b = mesh->Positions[mesh->Indices[29 * 3 + 1]];
			const auto &c = mesh->Positions[mesh->Indices[29 * 3 + 2]];
			CHECK((b - a).Cross(c - a).Dot(a) > 0.0f);

			const Entity part = InScene(store, orb);
			REQUIRE(part != engine::ecs::NULL_ENTITY);
			CHECK(store.Get<engine::scene::LODAuto>(part) == nullptr);
			const auto *visual = store.Get<engine::scene::Visual>(part);
			REQUIRE(visual != nullptr);
			CHECK(visual->Mesh == engine::scene::EditableMeshContentName(store, meshEntity));
			// The shared Material names no shader: the default deferred route.
			const auto *appearance = store.Get<engine::scene::SurfaceAppearance>(part);
			REQUIRE(appearance != nullptr);
			CHECK(appearance->ColourMap == contentIds[0]);
			CHECK(appearance->NormalMap == contentIds[1]);
			CHECK(appearance->RoughnessMap == contentIds[2]);
			CHECK(appearance->OcclusionMap == contentIds[3]);
			CHECK_FALSE(appearance->HeightMap.IsValid());
			CHECK(appearance->MetalnessMap == contentIds[4]);
			CHECK(appearance->EmissiveMap == contentIds[5]);
			CHECK(appearance->EmissiveStrength == Approx(2.2f));
			CHECK_FALSE(appearance->Shader.IsValid());
		}
	}
	Store &store = hall.World;
	REQUIRE(engine::scene::ResolveMaterials(store) == 10);

	// Each exhibit wears all four outputs of its own script-authored graph, which the server
	// keeps where no client is sent it.
	const Entity storage = store.FindFirstRoot("ServerStorage");
	REQUIRE(storage != engine::ecs::NULL_ENTITY);
	const auto wears = [&](const char *partName, const char *graphName, float emissive) {
		INFO(partName);
		const Entity graph = store.FindFirstChild(storage, graphName);
		REQUIRE(graph != engine::ecs::NULL_ENTITY);
		const auto *row = store.Get<engine::scene::ImageGraph>(graph);
		REQUIRE(row != nullptr);
		CHECK_FALSE(row->Document.empty());
		const auto *appearance = store.Get<engine::scene::SurfaceAppearance>(InScene(store, partName));
		REQUIRE(appearance != nullptr);
		CHECK(appearance->ColourMap == engine::scene::ImageGraphContentName(store, graph, Name("ColorMap")));
		CHECK(
			appearance->EmissiveMap == engine::scene::ImageGraphContentName(store, graph, Name("EmissiveMap"))
		);
		CHECK(appearance->NormalMap == engine::scene::ImageGraphContentName(store, graph, Name("NormalMap")));
		CHECK(
			appearance->RoughnessMap ==
			engine::scene::ImageGraphContentName(store, graph, Name("RoughnessMap"))
		);
		CHECK(appearance->ColourMap.IsValid());
		CHECK(appearance->EmissiveStrength == Approx(emissive));
		return graph;
	};
	const Entity galaxy = wears("GalaxyTriangle", "Galaxy", 1.5f);
	const Entity rune = wears("RuneTablet", "RuneTabletGraph", 1.2f);
	CHECK(store.Get<engine::scene::ImageGraph>(galaxy)->InstanceKey == Name("galaxy"));
	CHECK(store.Get<engine::scene::ImageGraph>(rune)->InstanceKey == Name("rune-tablet"));

	// The rune graph reads this world's Luau-drawn rune and the tablet's own mesh.
	const Entity runeImage = InScene(store, "Rune");
	REQUIRE(runeImage != engine::ecs::NULL_ENTITY);
	const auto *drawn = store.Get<engine::scene::EditableImage>(runeImage);
	REQUIRE(drawn != nullptr);
	CHECK(drawn->Width == 128);
	CHECK(drawn->Height == 128);
	const std::string &document = store.Get<engine::scene::ImageGraph>(rune)->Document;
	CHECK(document.find("@RUNE@") == std::string::npos);
	CHECK(document.find("@MESH@") == std::string::npos);
	CHECK(
		document.find(engine::scene::EditableImageContentName(store, runeImage).Text()) != std::string::npos
	);
	const auto *tabletVisual = store.Get<engine::scene::Visual>(InScene(store, "RuneTablet"));
	REQUIRE(tabletVisual != nullptr);
	REQUIRE(tabletVisual->Mesh.IsValid());
	CHECK(document.find(tabletVisual->Mesh.Text()) != std::string::npos);

	// The heartbeat drives every named input, sways both exhibits and turns
	// the orbs on their pedestals.
	const auto orbBefore = hall.FrameOf("DefaultPbr");
	const auto triangleBefore = hall.FrameOf("GalaxyTriangle");
	const auto tabletBefore = hall.FrameOf("RuneTablet");
	hall.Tick(60);
	for (const auto &[graph, input] : std::array{
			 std::pair{galaxy, "spin"},
			 std::pair{galaxy, "glowspin"},
			 std::pair{galaxy, "swirl"},
			 std::pair{galaxy, "twinkle"},
			 std::pair{rune, "spin"},
			 std::pair{rune, "pulse"},
			 std::pair{rune, "ripple"},
		 }) {
		INFO(input);
		engine::scene::ImageGraphInput value;
		REQUIRE(engine::scene::GetImageGraphInput(store, graph, Name(input), value));
		CHECK(value.Kind == engine::scene::ImageGraphInputKind::Number);
	}
	engine::scene::ImageGraphInput spin;
	REQUIRE(engine::scene::GetImageGraphInput(store, rune, Name("spin"), spin));
	CHECK(spin.Number > 0.0);
	CHECK(hall.FrameOf("GalaxyTriangle").LookVector().Dot(triangleBefore.LookVector()) < 0.9999f);
	CHECK(hall.FrameOf("RuneTablet").LookVector().Dot(tabletBefore.LookVector()) < 0.9999f);
	const auto orbAfter = hall.FrameOf("DefaultPbr");
	CHECK(orbAfter.Position == orbBefore.Position);
	CHECK(orbAfter.LookVector().Dot(orbBefore.LookVector()) < 0.9999f);
}

TEST_CASE(
	"the materials hall authors and selects runtime shaders from Luau",
	"[examples][scene][materials][shaders]"
) {
	const StagedAssets assets;
	Store store("materials.shaders");
	Scheduler systems;

	std::string error;
	const bool loaded = LoadSceneForViewer(store, systems, ExamplePath("Materials.luau"), error);
	INFO(error);
	REQUIRE(loaded);
	TickPastReliefCommits(store, systems);

	const engine::scene::ShaderText surface = engine::scene::ShaderTextOf(store, Name("ExampleSurface"));
	const engine::scene::ShaderText post = engine::scene::ShaderTextOf(store, Name("ExamplePost"));
	REQUIRE(surface.Found);
	REQUIRE(post.Found);
	CHECK(surface.Code.find("surfaceMap") != std::string::npos);
	CHECK(post.Code.find("colourImage") != std::string::npos);
	CHECK(surface.Revision > 0);
	CHECK(post.Revision > 0);

	const Entity mesh = InScene(store, "ShaderMesh");
	const Entity meshMaterial = store.FindFirstChild(mesh, "ShaderMaterial");
	REQUIRE(meshMaterial != engine::ecs::NULL_ENTITY);
	const auto *meshSelection = store.Get<engine::scene::MaterialRef>(meshMaterial);
	REQUIRE(meshSelection != nullptr);
	CHECK(meshSelection->Shader == Name("ExampleSurface"));

	const Entity pane = InScene(store, "ShaderSurface");
	const Entity paneMaterial = store.FindFirstChild(pane, "SurfaceMaterial");
	const Entity surfaceCamera = store.FindFirstChild(pane, "ShaderSurfaceCamera");
	REQUIRE(paneMaterial != engine::ecs::NULL_ENTITY);
	REQUIRE(surfaceCamera != engine::ecs::NULL_ENTITY);
	const auto *surfaceSelection = store.Get<engine::scene::MaterialRef>(paneMaterial);
	REQUIRE(surfaceSelection != nullptr);
	CHECK(surfaceSelection->Shader == Name("ExampleSurface"));
	CHECK(store.Get<engine::scene::SurfaceCamera>(surfaceCamera) != nullptr);

	// The pane's front face, where its surface camera draws, turns to the visitor.
	const auto *active = store.Resource<engine::scene::ActiveCamera>();
	REQUIRE(active != nullptr);
	const auto *eye = store.Get<engine::scene::Transform>(active->Entity);
	const auto *panePose = store.Get<engine::scene::Transform>(pane);
	REQUIRE(eye != nullptr);
	REQUIRE(panePose != nullptr);
	CHECK(panePose->Frame.LookVector().Dot(eye->Frame.Position - panePose->Frame.Position) > 0.0f);

	CHECK(engine::scene::PostProcessShaderOf(store) == Name("ExamplePost"));
	CHECK(active->Entity == InScene(store, "MaterialsCamera"));
	const auto starter = store.FindFirstRoot("StarterPlayer");
	const auto scripts = store.FindFirstChild(starter, "StarterPlayerScripts");
	const auto templateCamera = store.FindFirstChild(scripts, "DemoCamera");
	REQUIRE(templateCamera != engine::ecs::NULL_ENTITY);
	CHECK(
		engine::script::ActiveSourceOf(store, templateCamera) ==
		Name("examples/Materials/Materials.client.luau")
	);

	// The shader sphere bobs and turns on the heartbeat.
	const auto *sphere = store.Get<engine::scene::Transform>(mesh);
	REQUIRE(sphere != nullptr);
	const auto start = sphere->Frame;
	for (size_t tick = 0; tick < 30; tick++) {
		systems.Tick(store, 1.0f / 60.0f);
	}
	sphere = store.Get<engine::scene::Transform>(mesh);
	REQUIRE(sphere != nullptr);
	CHECK(sphere->Frame.Position.Y != Approx(start.Position.Y));
	CHECK(sphere->Frame.LookVector().Dot(start.LookVector()) < 0.9999f);

	// Reloading replaces the scene and its one private viewer camera.
	const Entity oldCamera = active->Entity;
	REQUIRE(LoadSceneForViewer(store, systems, ExamplePath("Materials.luau"), error));
	CHECK_FALSE(store.Alive(oldCamera));
	active = store.Resource<engine::scene::ActiveCamera>();
	REQUIRE(active != nullptr);
	CHECK(store.Alive(active->Entity));
	CHECK(active->Entity != oldCamera);
	size_t viewerCount = 0;
	store.Each<const engine::scene::Camera>([&](Entity entity, const engine::scene::Camera &) {
		if (store.ClassOf(entity) == engine::scene::CameraClass()) ++viewerCount;
	});
	CHECK(viewerCount == 1);
}
