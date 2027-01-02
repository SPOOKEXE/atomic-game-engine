// The workshop scene: live EditableMesh building and editing, a live painted
// EditableImage, bounded image imports on every texture consumer, and
// automatic LOD with the observer camera switch.

#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/gui/Components.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/editable/EditableImage.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.examples.e2e.workshop")
TEST_TIER("e2e")
TEST_DEPENDS("engine.scripthost.scripting")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;

namespace {
	constexpr float TICK_SECONDS = 1.0f / 60.0f;

	// The scene's vase: three bounds and base vertices, nine rings of sixteen,
	// and the lid's centre. Sixteen base triangles, two per side quad, sixteen
	// in the lid.
	constexpr size_t VASE_VERTICES = 3 + 9 * 16 + 1;
	constexpr size_t VASE_TRIANGLES = 16 + 8 * 16 * 2 + 16;

	struct StagedAssets {
		std::filesystem::path Previous = engine::core::Paths::Assets();

		StagedAssets() {
			engine::core::Paths::SetAssetsOverride(engine::core::Paths::Base().parent_path() / "assets");
		}

		~StagedAssets() {
			engine::core::Paths::SetAssetsOverride(Previous);
		}
	};

	// The workshop loaded as a host that also views it, so the client half runs:
	// it publishes both cameras and makes what moves. Or loaded as the server alone.
	struct Workshop {
		StagedAssets Assets;
		Store World{"examples.workshop"};
		engine::ecs::Scheduler Systems;
		std::shared_ptr<engine::script::Runtime> Runtime;

		explicit Workshop(engine::script::HostRole role = engine::script::HostRole::OfBoth()) {
			engine::script::RuntimeLimits limits;
			limits.Role = role;
			std::string error;
			const bool loaded = engine::examples::LoadScene(
				World, Systems, engine::examples::ExamplePath("Workshop.luau"), error, &Runtime, &limits
			);
			INFO(error);
			REQUIRE(loaded);
			REQUIRE(Runtime != nullptr);
			engine::scene::ResolveMaterials(World);
		}

		void Tick(int ticks) {
			for (int index = 0; index < ticks; ++index)
				Systems.Tick(World, TICK_SECONDS);
			INFO(Runtime->LastError());
			REQUIRE(Runtime->LastError().empty());
		}

		// A part under the workspace, or an editable in ReplicatedStorage.
		Entity Find(std::string_view name) const {
			const Entity child = World.FindFirstChild(engine::scene::WorkspaceOf(World), name);
			if (child != NULL_ENTITY) return child;
			return World.FindFirstChild(World.FindFirstRoot("ReplicatedStorage"), name);
		}

		template <typename T> const T &Required(std::string_view name) const {
			const Entity entity = Find(name);
			INFO(name);
			REQUIRE(entity != NULL_ENTITY);
			const T *component = World.Get<T>(entity);
			REQUIRE(component != nullptr);
			return *component;
		}

		Entity FirstElement(const char *name) {
			Entity found = NULL_ENTITY;
			World.Each<const engine::gui::Element>([&](Entity entity, const engine::gui::Element &) {
				if (found == NULL_ENTITY && World.InstanceNameOf(entity) == Name(name)) found = entity;
			});
			return found;
		}
	};

	bool IsEditableImage(const Name &name) {
		return name.Text().starts_with("editable-image://");
	}

	void CheckAutomaticDecimation(const engine::scene::LODAuto &lod) {
		CHECK(lod.Strategy == engine::scene::LodStrategy::Decimated);
		CHECK(lod.Levels == 3);
		CHECK(lod.Ratios[0] == 0.35f);
		CHECK(lod.Ratios[1] == 0.12f);
		CHECK(lod.TargetQuadArea == 8.0f);
		CHECK_FALSE(lod.Meshes[0].IsValid());
		CHECK_FALSE(lod.Meshes[1].IsValid());
	}
}

// One workshop, checked as it runs: images imported onto every consumer,
// editables and generated LOD as built, the editables edited and painted every
// heartbeat, and the active camera switching from the main view (first four
// seconds) to the observer (next four) and back.
TEST_CASE(
	"the workshop imports, builds, edits and paints its editables and switches cameras",
	"[examples][workshop][lod]"
) {
	Workshop workshop;
	auto &world = workshop.World;

	const auto &raw = workshop.Required<engine::scene::EditableImage>("RawBuffer");
	CHECK(raw.Width == 64);
	CHECK(raw.Height == 64);
	CHECK(raw.Space == engine::scene::EditableImageSpace::SRGB);
	for (const char *name : {"PngBase64", "PngBuffer"}) {
		const auto &png = workshop.Required<engine::scene::EditableImage>(name);
		CHECK(png.Width == 2);
		CHECK(png.Height == 1);
		CHECK(png.Space == engine::scene::EditableImageSpace::SRGB);
	}
	for (const char *name : {"JpegBase64", "JpegBuffer"}) {
		const auto &jpeg = workshop.Required<engine::scene::EditableImage>(name);
		CHECK(jpeg.Width == 16);
		CHECK(jpeg.Height == 16);
		CHECK(jpeg.Space == engine::scene::EditableImageSpace::SRGB);
	}

	for (const char *name : {"RGBA export", "PNG Base64", "PNG buffer", "JPEG Base64", "JPEG buffer"}) {
		INFO(name);
		const Entity imageLabel = workshop.FirstElement(name);
		REQUIRE(imageLabel != NULL_ENTITY);
		const auto *picture = workshop.World.Get<engine::gui::Picture>(imageLabel);
		REQUIRE(picture != nullptr);
		CHECK(IsEditableImage(picture->Image));
	}

	CHECK(IsEditableImage(workshop.Required<engine::scene::SurfaceAppearance>("PngMeshPart").ColourMap));

	const Entity rawTile = workshop.Find("RawTexturePart");
	REQUIRE(rawTile != NULL_ENTITY);
	const Entity texture = workshop.World.FindFirstChild(rawTile, "RawRGBA");
	REQUIRE(texture != NULL_ENTITY);
	Name textureContent;
	REQUIRE(workshop.World.GetProperty(texture, Name("Texture"), &textureContent, sizeof(textureContent)));
	CHECK(IsEditableImage(textureContent));

	const Entity kiln = workshop.Find("JpegParticleHost");
	REQUIRE(kiln != NULL_ENTITY);
	const Entity emitter = workshop.World.FindFirstChild(kiln, "JpegParticles");
	REQUIRE(emitter != NULL_ENTITY);
	const auto *particles = workshop.World.Get<engine::effects::ParticleEmitter>(emitter);
	REQUIRE(particles != nullptr);
	CHECK(IsEditableImage(particles->Texture));

	const Entity mainCamera = workshop.Find("WorkshopMainCamera");
	const Entity observerCamera = workshop.Find("WorkshopObserverCamera");
	REQUIRE(mainCamera != NULL_ENTITY);
	REQUIRE(observerCamera != NULL_ENTITY);

	const auto &normalVisual = workshop.Required<engine::scene::Visual>("NormalMeshLodSource");
	const auto &editableVisual = workshop.Required<engine::scene::Visual>("EditableMeshLodSource");
	const auto &normalLod = workshop.Required<engine::scene::LODAuto>("NormalMeshLodSource");
	const auto &editableLod = workshop.Required<engine::scene::LODAuto>("EditableMeshLodSource");
	CHECK(normalVisual.Mesh == Name("engine.Sphere"));
	CHECK(editableVisual.Mesh.IsValid());
	CHECK(editableVisual.Mesh != normalVisual.Mesh);
	CheckAutomaticDecimation(normalLod);
	CheckAutomaticDecimation(editableLod);

	const engine::scene::LevelOfDetail normalLevels =
		engine::scene::ResolveMeshLOD(normalVisual.Mesh, &normalLod, nullptr);
	const engine::scene::LevelOfDetail editableLevels =
		engine::scene::ResolveMeshLOD(editableVisual.Mesh, &editableLod, nullptr);
	CHECK(normalLevels.Levels == 3);
	CHECK(editableLevels.Levels == 3);
	CHECK(normalLevels.Meshes[0] != normalVisual.Mesh);
	CHECK(editableLevels.Meshes[0] != editableVisual.Mesh);

	const auto &relief = workshop.Required<engine::scene::EditableMesh>("ReliefMesh");
	const size_t reliefTriangles = relief.Indices.size() / 3;
	CHECK(reliefTriangles == 24 * 24 * 2);

	engine::scene::MeshCatalogue catalogue;
	catalogue.Triangles[normalVisual.Mesh.Id()] = 720;
	catalogue.Triangles[editableVisual.Mesh.Id()] = static_cast<uint32_t>(reliefTriangles);
	CHECK(engine::scene::SelectLevel(normalLevels, catalogue, normalVisual.Mesh, 50000.0f) == 0);
	CHECK(engine::scene::SelectLevel(editableLevels, catalogue, editableVisual.Mesh, 50000.0f) == 0);
	CHECK(engine::scene::SelectLevel(normalLevels, catalogue, normalVisual.Mesh, 1000.0f) == 2);
	CHECK(engine::scene::SelectLevel(editableLevels, catalogue, editableVisual.Mesh, 1000.0f) == 2);

	const auto *main = world.Get<engine::scene::Camera>(mainCamera);
	const auto *observer = world.Get<engine::scene::Camera>(observerCamera);
	const auto *observerFrame = world.Get<engine::scene::Transform>(observerCamera);
	REQUIRE(main != nullptr);
	REQUIRE(observer != nullptr);
	REQUIRE(observerFrame != nullptr);
	CHECK(main->FieldOfViewRadians < observer->FieldOfViewRadians);
	CHECK(observer->FarPlane == 400.0f);
	CHECK(observerFrame->Frame.Position.Z == 110.0f);

	// Main for the first four seconds, observer for the next four.
	const auto *active = world.Resource<engine::scene::ActiveCamera>();
	REQUIRE(active != nullptr);
	CHECK(active->Entity == mainCamera);

	// Fetched afresh after every tick: a component may move in its pool.
	const auto pyramid = [&] { return workshop.Required<engine::scene::EditableMesh>("PyramidMesh"); };
	const auto vase = [&] { return workshop.Required<engine::scene::EditableMesh>("VaseMesh"); };
	const auto target = [&] { return workshop.Required<engine::scene::EditableImage>("TargetImage"); };
	const auto vaseYaw = [&] {
		return workshop.Required<engine::scene::Transform>("Vase").Frame.QuaternionY;
	};

	// Every editable is drawn by a part under its own content id.
	CHECK(workshop.Required<engine::scene::Visual>("Pyramid").Mesh.Text().starts_with("editable-mesh://"));
	CHECK(workshop.Required<engine::scene::Visual>("Vase").Mesh.Text().starts_with("editable-mesh://"));
	CHECK(IsEditableImage(workshop.Required<engine::scene::SurfaceAppearance>("Target").ColourMap));

	CHECK(pyramid().Positions.size() == 6);
	CHECK(pyramid().Indices.size() == 6 * 3);
	CHECK(target().Width == 128);
	CHECK(target().Height == 128);

	// Three rings are turned before the first frame.
	const size_t turnedVertices = vase().Positions.size();
	CHECK(turnedVertices == 3 + 3 * 16);
	CHECK(vase().Indices.size() / 3 == 16 + 2 * 16 * 2);

	// The apex moves, the crosshair crosses the centre, the vase grows and turns.
	workshop.Tick(1);
	const float apexBefore = pyramid().Positions[4].Y;
	const uint32_t pyramidRevision = pyramid().Revision;
	const uint32_t targetRevision = target().Revision;
	const float yawBefore = vaseYaw();
	workshop.Tick(30);
	CHECK(pyramid().Positions[4].Y != apexBefore);
	CHECK(pyramid().Revision > pyramidRevision);
	CHECK(target().Revision > targetRevision);
	const size_t centre = (64 * size_t{128} + 64) * 4;
	CHECK(target().Pixels[centre] == 0);
	CHECK(target().Pixels[centre + 1] == 0);
	CHECK(target().Pixels[centre + 2] == 0);
	CHECK(vase().Positions.size() > turnedVertices);
	CHECK(vase().Positions.size() < VASE_VERTICES);
	CHECK(vaseYaw() != yawBefore);

	// Finished at about 2.4 seconds, then glazed while it is held.
	workshop.Tick(150);
	CHECK(vase().Positions.size() == VASE_VERTICES);
	CHECK(vase().Indices.size() / 3 == VASE_TRIANGLES);
	const engine::core::Color3 glaze{70.0f / 255.0f, 150.0f / 255.0f, 190.0f / 255.0f};
	const auto colours = vase().Colours;
	CHECK(std::any_of(colours.begin(), colours.end(), [&](const engine::core::Color3 &colour) {
		return std::abs(colour.R - glaze.R) < 0.01f && std::abs(colour.G - glaze.G) < 0.01f &&
			   std::abs(colour.B - glaze.B) < 0.01f;
	}));

	// Cleared after the hold and turned again from the base.
	workshop.Tick(150);
	CHECK(vase().Positions.size() < VASE_VERTICES);
	CHECK(vase().Positions.size() > 3);
	// 331 ticks in: the observer's four seconds; 240 later, the main view again.
	CHECK(active->Entity == observerCamera);
	workshop.Tick(240);
	CHECK(active->Entity == mainCamera);
}

TEST_CASE("the workshop's server makes none of what moves in it", "[examples][workshop]") {
	Workshop server{engine::script::HostRole::OfServer()};
	server.Tick(60);
	for (const char *name : {"Pyramid", "Vase", "Target", "PyramidMesh", "VaseMesh", "TargetImage"}) {
		INFO(name);
		CHECK(server.Find(name) == NULL_ENTITY);
	}

	// What it keeps is as it was built, so no tick has a mesh or a picture to send.
	const auto relief = server.Required<engine::scene::EditableMesh>("ReliefMesh").Revision;
	server.Tick(60);
	CHECK(server.Required<engine::scene::EditableMesh>("ReliefMesh").Revision == relief);
}

TEST_CASE("a client that joins the workshop late sees what the others see", "[examples][workshop]") {
	// The late one makes the exhibits at a moment the early one has turned its way to:
	// inside the second vase, after one was finished and cleared.
	constexpr int LATER = 372;
	Workshop early, late;
	early.Tick(LATER);
	const Entity library = late.Find("WorkshopLive");
	REQUIRE(library != NULL_ENTITY);
	engine::ecs::AttributeValue start;
	REQUIRE(engine::ecs::GetAttribute(late.World, library, Name("Start"), start));
	start.Double -= double(LATER) / 60;
	engine::ecs::SetAttribute(late.World, library, Name("Start"), start);
	early.Tick(1);
	late.Tick(1);

	const auto &one = early.Required<engine::scene::EditableMesh>("VaseMesh");
	const auto &other = late.Required<engine::scene::EditableMesh>("VaseMesh");
	CHECK(one.Positions.size() > 3);
	CHECK(one.Positions.size() < VASE_VERTICES);
	CHECK(one.Positions == other.Positions);
	CHECK(one.Indices == other.Indices);
	CHECK(
		std::abs(
			early.Required<engine::scene::EditableMesh>("PyramidMesh").Positions[4].Y -
			late.Required<engine::scene::EditableMesh>("PyramidMesh").Positions[4].Y
		) < 1e-4f
	);
	// The ends of the crosshair are rounded to a pixel from a time that is not exact to the bit.
	const auto &painted = early.Required<engine::scene::EditableImage>("TargetImage").Pixels;
	const auto &repainted = late.Required<engine::scene::EditableImage>("TargetImage").Pixels;
	REQUIRE(painted.size() == repainted.size());
	size_t differing = 0;
	for (size_t byte = 0; byte < painted.size(); ++byte)
		differing += painted[byte] != repainted[byte];
	CHECK(differing < painted.size() / 100);
}
