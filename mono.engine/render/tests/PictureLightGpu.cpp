// A mirror's picture has no surface images, so plants and mesh particles in it are lit by
// shaders of their own. Each is held against a Part of the same material that the camera
// sees directly from the place the mirror's eye has, where the stored surfaces are lit.

#include "StageFixture.hpp"
#include "foliage/FoliageShapes.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/testing/Suite.hpp>

#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.render.picturelight")
TEST_DEPENDS("engine.render.sunhighlight")
TEST_DEPENDS("engine.render.foliagethroughpictures")
TEST_DEPENDS("engine.render.particlemeshesgpu")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr uint32_t SQUARE = 240;
	// The mirror stands at `MIRROR` before the eye at the origin. The cubes stand behind the
	// eye and turn the face at `FACE` to it.
	constexpr float MIRROR = -3.0f, SIDE_OF_CUBE = 1.5f, FACE = 3.25f;
	constexpr float ROUGH = 102.0f / 255.0f;
	constexpr core::Color3 PAINT{0.3f, 0.12f, 0.05f};

	// The mean light of the middle of the face at `x`, `away` metres before the eye.
	glm::vec3 FaceLight(const HdrImage &image, float x, float away) {
		const auto column = int(float(SQUARE) * 0.5f * (1.0f + x / away)), row = int(SQUARE / 2);
		glm::vec3 sum(0.0f);
		for (int y = -3; y < 3; ++y)
			for (int across = -3; across < 3; ++across)
				sum += glm::vec3(image.At(uint32_t(column + across), uint32_t(row + y)));
		return sum / 36.0f;
	}
}

TEST_CASE("a mirror's picture lights plants and particles as the frame lights parts", "[render][gpu][.]") {
	Stage stage(SQUARE, SQUARE);
	if (!stage.Fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	stage.Use(Raster());
	const core::Name cube("picture.cube"), block("picture.block"), rough("picture.rough");
	REQUIRE(stage.Fixture.Render.AddMesh(cube, assets::MakeBuiltin(assets::BuiltinMesh::Cube)));
	FoliageShape shape;
	constexpr float HALF = SIDE_OF_CUBE * 0.5f;
	shape.Box({-HALF, -HALF, -HALF}, {HALF, HALF, HALF}, {1.0f, 1.0f, 1.0f});
	shape.Mesh.Attributes = {};
	shape.Mesh.ComputeBounds();
	REQUIRE(stage.Fixture.Render.AddMesh(block, shape.Mesh));
	assets::TextureData even;
	even.Width = even.Height = 1;
	even.Format = assets::TextureFormat::RGBA8_LINEAR;
	even.Pixels.assign(4, std::byte{102});
	REQUIRE(stage.Fixture.Render.AddTexture(rough, even));

	scene::RegisterSceneClasses();
	effects::RegisterEffectClasses();
	ecs::Store store("picture-light");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Block");
	store.SetParent(species, field);
	{
		auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
		look.Meshes[0] = block;
		look.WindStrength = look.WindFlutter = look.Translucency = look.AlphaCutoff = 0.0f;
		look.ImpostorDistance = -1.0f;
		look.Roughness = ROUGH;
	}

	effects::InstallParticles(store, 4096, 4096);
	store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
	scene::PartDesc description;
	description.Simulated = false;
	description.Frame.Position = {0, 0, FACE + HALF};
	description.Size = {0.01f, 0.01f, 0.01f};
	const ecs::Entity part = scene::MakePart(store, description);
	const ecs::Entity emitter = store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
	REQUIRE(store.SetParent(emitter, part));
	{
		auto &start = *store.GetMutable<effects::ParticleEmitter>(emitter);
		start.Rate = 0;
		start.Lifetime = core::NumberRange{1000, 1000};
		start.Speed = core::NumberRange{0, 0};
		start.Size = core::NumberSequence{SIDE_OF_CUBE};
		start.Shape = effects::ParticleShape::Box;
		start.Colour = core::ColorSequence{PAINT};
	}
	const auto write = [&](const char *name, const auto &value) {
		REQUIRE(store.SetProperty(emitter, core::Name(name), &value, sizeof(value)));
	};
	write("Mesh", cube);
	write("MeshRoughness", ROUGH);
	write("MeshMetalness", 0.0f);
	// With an axis the mesh does not tumble and has its face to the eye.
	write("MeshSpinAxis", core::Vector3{0, 1, 0});

	std::vector<FoliageFieldView> fields;
	ParticleFrame particles;
	const auto shown = [&](bool plant, bool particle, float seconds = 0.0f) {
		std::vector<scene::FoliageInstance> plants;
		if (plant) {
			core::CFrame at;
			at.Position = {0, 0, FACE + HALF};
			plants.push_back(scene::MakeFoliageInstance(at, 1.0f, PAINT));
		}
		REQUIRE(scene::SetFoliageBatches(store, field, {}));
		if (plant) REQUIRE(scene::AddFoliage(store, field, core::Name("Block"), plants));
		CollectFoliage(store, fields);
		stage.View.Foliage = fields;
		scene::ResolveAttachments(store);
		effects::RefreshEmitters(store);
		(void)effects::StepParticles(store, seconds);
		store.ClearChanges();
		CollectParticleBatches(store, particles);
		stage.View.Particles = particle ? particles.Batches : decltype(stage.View.Particles){};
		stage.View.ParticleRevision = particles.Revision;
		stage.View.ParticleLayoutRevision = particles.LayoutRevision;
		stage.View.ParticleResidentRevision = particles.ResidentRevision;
		stage.View.ParticleBlocks = particles.BlockCount;
		stage.View.ParticlePool = particles.Pool;
		stage.View.ParticleOrigin = particles.Origin;
		stage.View.ParticleDelta = seconds;
	};

	const auto addCube = [&stage, rough](float specular) {
		scene::DrawInstance &row =
			stage.Add({0, 0, FACE + HALF}, glm::quat(1, 0, 0, 0), {SIDE_OF_CUBE, SIDE_OF_CUBE}, PAINT);
		row.Mesh = core::Name("picture.cube");
		row.HalfExtent = {HALF, HALF, HALF};
		row.RoughnessMap = rough;
		row.MetalnessMap = core::Name("stage.black");
		row.SpecularFactor = specular;
	};

	const core::CFrame eye = core::CFrame::LookAt({0, 0, 0}, {0, 0, -1});
	scene::SurfacePane pane;
	pane.Centre = {0.0f, 0.0f, MIRROR};
	pane.Normal = {0.0f, 0.0f, 1.0f};
	pane.First = {2.0f, 0.0f, 0.0f};
	pane.Second = {0.0f, 2.0f, 0.0f};
	const auto reflected = scene::ReflectCamera(pane, eye, {});
	REQUIRE(reflected.Renders);
	SurfaceView surface;
	surface.Frame = reflected.Frame;
	surface.Projection = scene::SurfaceProjection(reflected.Lens, reflected.Frame);
	surface.PaneCentre = pane.Centre;
	surface.PaneNormal = pane.Normal;
	surface.PaneFirst = pane.First;
	surface.PaneSecond = pane.Second;
	surface.Width = surface.Height = 512;
	const auto lookIntoMirror = [&](const char *name) {
		stage.View.CameraFrame = eye;
		stage.View.Surfaces = {&surface, 1};
		scene::DrawInstance &mirror =
			stage.Add({0, 0, MIRROR - 0.05f}, glm::quat(1, 0, 0, 0), {4, 4}, core::Color3{1, 1, 1});
		mirror.Mesh = core::Name("picture.cube");
		mirror.HalfExtent = {2.0f, 2.0f, 0.05f};
		mirror.Surface = 0;
		mirror.CastShadow = false;
		for (int frame = 0; frame < 3; ++frame)
			stage.Draw();
		const HdrImage image = stage.Capture("image-export");
		image.Save(name);
		return FaceLight(image, 0.0f, FACE - 2.0f * MIRROR);
	};
	const auto lookAtPart = [&](float specular) {
		stage.Rows.clear();
		shown(false, false);
		addCube(specular);
		stage.View.CameraFrame = core::CFrame::LookAt({0, 0, 2.0f * MIRROR}, {0, 0, 0});
		stage.View.Surfaces = {};
		for (int frame = 0; frame < 3; ++frame)
			stage.Draw();
		return FaceLight(stage.Capture("image-export"), 0.0f, FACE - 2.0f * MIRROR);
	};
	const auto alike = [](const char *name, const glm::vec3 &light, const glm::vec3 &wanted) {
		INFO(
			name << ": " << light.r << ", " << light.g << ", " << light.b << " for " << wanted.r << ", "
				 << wanted.g << ", " << wanted.b
		);
		for (int channel = 0; channel < 3; ++channel)
			CHECK(std::abs(light[channel] / wanted[channel] - 1.0f) < 0.05f);
	};

	stage.View.Lighting.Direct = {1.0f, 0.8f, 0.5f};
	bool emitted = false;
	for (const auto &[name, sun] :
		 {std::pair{"into the eye", core::Vector3{0.15f, -0.2f, 1.0f}},
		  {"from the side", core::Vector3{-0.8f, -0.3f, 0.6f}}}) {
		INFO("the sun shines " << name);
		stage.View.Lighting.Direction = sun.Unit();
		// A plant returns half of what a plain Part does straight on.
		const glm::vec3 matt = lookAtPart(0.5f), plain = lookAtPart(1.0f);
		CHECK(plain.b > matt.b);

		stage.Rows.clear();
		shown(false, false);
		addCube(1.0f);
		alike("a part", lookIntoMirror("picture-part"), plain);
		stage.Rows.clear();
		shown(true, false);
		alike("a plant", lookIntoMirror("picture-plant"), matt);
		stage.Rows.clear();
		if (!emitted) REQUIRE(effects::EmitParticles(store, emitter, 1));
		shown(false, true, emitted ? 0.0f : 1.0f / 60.0f);
		emitted = true;
		alike("a mesh particle", lookIntoMirror("picture-particle"), plain);
	}
}
