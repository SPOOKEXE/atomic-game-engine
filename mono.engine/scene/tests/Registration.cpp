#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Invariants.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/ecs/TypeDescriptor.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/materials/SurfaceTable.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.scene.registration")
TEST_DEPENDS("engine.ecs.invariants")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Classes;
using engine::ecs::ComponentId;
using engine::ecs::Components;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::ecs::TypeDescriptor;
using engine::scene::ActiveCamera;
using engine::scene::RegisterSceneClasses;
using engine::scene::RegisterSceneComponents;
using engine::scene::Surface;
using engine::scene::SurfaceProperties;
using engine::scene::SurfaceTable;
using engine::scene::Transform;
using engine::scene::Visual;

namespace registration_test {
	// Every name this module promises. A file, a wire and a recording all carry
	// these strings, so renaming one is a format change and this list is what
	// makes it show up as a failing test rather than as a snapshot that loads
	// into a narrower world.
	const std::vector<std::string_view> EXPECTED{
		"scene.Transform",
		"scene.PreviousTransform",
		"scene.Bounds",
		"scene.Motion",
		"scene.RigidBody",
		"scene.Collider",
		"scene.Surface",
		"scene.PhysicsProperties",
		"scene.Visual",
		"scene.Camera",
		"scene.CameraSubject",
		"scene.SurfaceCamera",
		"scene.Transient",
		"scene.Service",
		"scene.LightingService",
		"scene.Rendered",
		"scene.SurfaceTable",
		"scene.ActiveCamera",
		"scene.WorldBounds",
		"scene.RenderedSignature",
		"scene.SurfaceLens",
		"scene.SurfaceBounces",
		"scene.Team",
		"scene.PlayerTeam",
		"scene.SpawnLocation",
		"scene.Tool",
		"scene.Simulated",

		// The ten declared at v0.19 with nothing in the engine reading them.
		// They are in this list for the reason the list exists: a name crosses a
		// file and a wire, so renaming one is a format change and has to show up
		// as a failing test rather than as a snapshot that loads into a narrower
		// world. `docs/FUTURE_COMPONENTS.md` says what wires each of them.
		"scene.Skeleton",
		"scene.Bone",
		"scene.AnimationClip",
		"scene.Animator",
		"scene.AnimationTrack",
		"scene.LODAuto",
		"scene.LODCustom",
		"scene.RenderEffects",
		"scene.Constraint",
		"scene.Atmosphere",
		"scene.Clouds",
		"scene.Terrain",
		"scene.SkyboxTextures",
		"scene.SkyboxCompute",
		"scene.CloudCompute",
		"scene.AtmosphereProcedural",
		"scene.Gravity",
		"scene.FallHeight",
		"scene.GlobalWind",
		"scene.LODSettings",
		"scene.SmoothTerrain",
		"scene.TerrainGathered",
		"scene.TerrainHeights",
		"scene.TerrainLayer",
		"scene.TerrainIsland",
		"scene.TerrainPlanet",
		"scene.GravityController",
		"scene.OwnGravity",
		"scene.TimeVolume",
		"scene.TimeVolumeClock",
		"scene.LocalTime",
		"scene.TimeField",
		"scene.BodyRate",
		"scene.TerrainPad",
		"scene.TerrainRoad",
		"scene.TerrainRegion",
		"scene.TerrainPack",
		"scene.TerrainRivers",
		"scene.FoliageField",
		"scene.FoliageBuilt",
		"scene.FoliageSpecies",
		"scene.TrampleCalls",
		"scene.TrampleMemory",
		"scene.InstanceGroup",
		"scene.InstanceMesh",
		"scene.GpuBodyField",
		"scene.GpuParticleField",
		"scene.BloomEffect",
		"scene.DepthOfFieldEffect",
		"scene.GodRaysEffect",
		"scene.FogEffect",
		"scene.StarsEffect",
		"scene.AuroraEffect",
		"scene.RaytraceOptions",
		"scene.UpscaleOptions",
		"scene.SunShadowSettings",
		"scene.SunTintSettings",
		"scene.LightEmitter",
		"scene.LODHider",
		"scene.LODImpostor",
		"scene.VehicleController",
		"scene.VehicleWheel",
		"scene.WheelState",
		"scene.VehicleIntent",
		"scene.Seat",
		"scene.CharacterHold",
		"scene.RagdollController",
		"scene.RagdollLimb",
		"scene.RagdollBody",
		"scene.RagdollPose",
	};
}

TEST_CASE(
	"every type registers once under its explicit name and can be snapshotted", "[scene][registration]"
) {
	// A class is a set of component ids, so it cannot be declared before they
	// exist. The class entry point does the ordering so no caller can get it
	// wrong.
	RegisterSceneClasses();
	CHECK(Classes::Find(Name("Part")).IsValid());

	const size_t before = Components::Count();
	const ComponentId transform = Components::Find(Name("scene.Transform"));
	RegisterSceneComponents();
	RegisterSceneComponents();
	CHECK(Components::Count() == before);
	CHECK(Components::Find(Name("scene.Transform")) == transform);

	for (const std::string_view expected : registration_test::EXPECTED) {
		const ComponentId id = Components::Find(Name(expected));
		INFO(expected);
		REQUIRE(id.IsValid());

		// Explicit rather than the compiler's spelling, which differs between
		// compilers and would put `engine::scene::Transform` as GCC happens to
		// print it into a recording.
		const TypeDescriptor &descriptor = Components::Describe(id);
		CHECK(descriptor.Name.Text() == expected);

		// `Store::Save` refuses a world holding one component with bytes and no
		// serialisation, so one missing writer takes out every recording, replay
		// and migration. A tag has no bytes, crosses as presence and needs no
		// writer.
		if (descriptor.Kind == engine::ecs::ComponentKind::Tag)
			CHECK(descriptor.Size == 0);
		else
			CHECK(descriptor.Serialisable);
	}
}

TEST_CASE("a box of fog answers to the name it had once", "[scene][registration]") {
	RegisterSceneClasses();
	const auto fog = Classes::Find(Name("FogVolume"));
	REQUIRE(Classes::Describe(fog).Name == Name("FogVolume"));
	CHECK(Classes::Find(Name("Volume")) == fog);
}

TEST_CASE("built-in scene properties have inspector groups", "[scene][registration][properties]") {
	RegisterSceneClasses();
	const std::vector<std::string_view> classes{
		"Instance",
		"PVInstance",
		"VectorField2D",
		"VectorField3D",
		"FoliageField",
		"FoliageSpecies",
		"InstanceGroup",
		"InstanceMesh",
		"GpuBodyField",
		"GpuParticleField",
		"BasePart",
		"Part",
		"MeshPart",
		"SkinnedMeshPart",
		"SpawnLocation",
		"Camera",
		"SurfaceCamera",
		"Sound",
		"Attachment",
		"Material",
		"Humanoid",
		"Tool",
		"Light",
		"SpotLight",
		"SurfaceLight",
		"ValueBase",
		"StringValue",
		"LocalizationTable",
		"BoolValue",
		"CFrameValue",
		"Color3Value",
		"IntValue",
		"NumberValue",
		"ObjectValue",
		"Vector3Value",
		"Bone",
		"RigKeypoint",
		"AnimationBuffer",
		"Animation",
		"Animator",
		"AnimationTrack",
		"Atmosphere",
		"AtmosphereComponent",
		"AtmosphereProcedural",
		"CloudCompute",
		"FogVolume",
		"ShaderLens",
		"GravitationalLens",
		"SkyboxTextures",
		"SkyboxCompute",
		"Constraint",
		"BallSocketConstraint",
		"HingeConstraint",
		"PrismaticConstraint",
		"CylindricalConstraint",
		"RopeConstraint",
		"SpringConstraint",
		"JointInstance",
		"Weld",
		"WeldConstraint",
		"WheelConstraint",
		"VehicleController",
		"Seat",
		"RagdollController",
		"GravityController",
		"TimeVolume",
		"LocalTime",
		"RagdollLimb",
		"Service",
		"Workspace",
		"Lighting",
		"BloomEffect",
		"DepthOfFieldEffect",
		"GodRaysEffect",
		"FogEffect",
		"StarsEffect",
		"AuroraEffect",
		"RaytraceOptions",
		"LightEmitter",
		"ClothGroup",
		"ClothLattice",
		"ClothSeam",
		"ClothAnchor",
		"MeshTracker",
		"TrackedVertex",
		"TrackedTriangle",
		"SoftBody",
		"SoftBodyLayer",
		"IKHierarchyBoneController",
		"IKCustomBoneController",
		"Wormhole",
		"Players",
		"Player",
		"Team",
		"Terrain",
		"TerrainLayer",
		"TerrainIsland",
		"TerrainPlanet",
		"TerrainPad",
		"TerrainRoad",
		"TerrainRegion",
		"TerrainPack",
		"EditableMesh",
		"EditableImage",
		"ImageGraph",
		"ShaderScript",
		"LensShader"
	};
	for (const std::string_view name : classes) {
		const auto owner = Classes::Find(Name(name));
		INFO(name);
		REQUIRE(owner.IsValid());
		for (const auto &property : Classes::Describe(owner).Properties) {
			INFO(property.Spelling);
			CHECK(property.PropertiesTag.IsValid());
		}
	}
	const auto tagOf = [](std::string_view className, std::string_view propertyName) {
		const auto owner = Classes::Find(Name(className));
		const auto properties = Classes::Describe(owner).Properties;
		const auto found = std::find_if(properties.begin(), properties.end(), [&](const auto &property) {
			return property.Spelling == propertyName;
		});
		return found == properties.end() ? Name{} : found->PropertiesTag;
	};
	CHECK(tagOf("MeshPart", "CustomLod1MeshId") == Name("LOD"));
	CHECK(tagOf("MeshPart", "AutoLodStrategy") == Name("LOD"));
	CHECK(tagOf("Material", "PackedRoughnessChannel") == Name("PBR"));
	CHECK(tagOf("Material", "TransmissionFactor") == Name("PBR"));
	CHECK(tagOf("BasePart", "CanCollide") == Name("Physics"));
	CHECK(tagOf("BasePart", "Anchored") == Name("Physics"));
	CHECK(tagOf("Lighting", "ClockTime") == Name("Lighting"));
	CHECK(tagOf("BloomEffect", "Intensity") == Name("Rendering"));
	CHECK(tagOf("FogEffect", "Color") == Name("Lighting"));
}

TEST_CASE("scene rows and resources survive a snapshot with their names as text", "[scene][registration]") {
	// A name's id is a counter this process assigned in first-seen order;
	// written raw it would restore in another process as whatever string took
	// the same number, which is a file that loads and is wrong. That is why
	// `Surface`, `Visual`, the LOD rows, the environment rows and the resources
	// below have explicit writers.
	using namespace engine;
	RegisterSceneComponents();

	Store source("registration_test.source");
	const Entity entity = source.Create();
	source.Set(entity, Transform{CFrame(Vector3(1.0f, 2.0f, 3.0f))});
	source.Set(entity, Surface{Name("registration_test.Granite")});
	Visual visual;
	visual.Mesh = Name("registration_test.Column");
	visual.Visible = false;
	source.Set(entity, visual);

	const Entity lod = source.Create();
	scene::LODAuto automatic;
	automatic.Meshes[0] = Name("registration_test.auto-half");
	automatic.Meshes[1] = Name("registration_test.auto-quarter");
	automatic.Ratios[1] = 0.2f;
	automatic.TargetQuadArea = 7.0f;
	automatic.Billboard = Name("registration_test.auto-impostor");
	automatic.Strategy = scene::LodStrategy::Reduced;
	automatic.Levels = 3;
	source.Set(lod, automatic);
	scene::LODCustom custom;
	custom.Meshes[0] = Name("registration_test.custom-half");
	custom.Ratios[0] = 0.4f;
	custom.TargetQuadArea = 11.0f;
	custom.Billboard = Name("registration_test.custom-impostor");
	custom.Levels = 4;
	source.Set(lod, custom);
	scene::LODSettings settings;
	settings.MinimumDistances[0] = 17.0f;
	settings.MinimumDistances[1] = 43.0f;
	settings.MinimumDistances[2] = 91.0f;
	source.Set(lod, settings);

	const Entity sky = source.Create();
	scene::SkyboxTextures textures;
	textures.Front = Name("sky/front.atex");
	textures.Up = Name("sky/up.atex");
	source.Set(sky, textures);
	scene::SkyboxCompute skyCompute;
	skyCompute.Shader = scene::SkyboxComputeShader::Nebula;
	source.Set(sky, skyCompute);
	scene::CloudCompute clouds;
	clouds.Shader = scene::CloudComputeShader::Voxel;
	source.Set(sky, clouds);
	scene::Clouds cloudLayer;
	cloudLayer.WindDirection = {0.25f, -0.75f};
	source.Set(sky, cloudLayer);
	scene::AtmosphereProcedural atmosphere;
	atmosphere.Shader = scene::AtmosphereProceduralShader::Mars;
	source.Set(sky, atmosphere);

	// The surface table is stored in program order so two runs agree, and a
	// restore that reordered it would break that quietly.
	SurfaceTable table;
	table.Set(Name("registration_test.Ice"), SurfaceProperties{0.02f, 0.1f});
	table.Set(Name("registration_test.Tar"), SurfaceProperties{1.4f, 0.0f});
	source.SetResource(table);

	// A resource is keyed by a component id too; one never named here would be
	// minted by the first `SetResource` under the compiler's spelling.
	ActiveCamera active;
	active.AspectRatio = 16.0f / 9.0f;
	source.SetResource(active);

	ByteWriter writer;
	REQUIRE(source.Save(writer));

	// Interning a fresh string between the two halves shifts every id assigned
	// afterwards, so a snapshot that had written ids would come back naming
	// something else. This line is what makes the case prove anything.
	const Name shifter("registration_test.ShiftsTheIdSpace");
	CHECK(shifter.IsValid());

	Store restored("registration_test.restored");
	ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));

	const Surface *surface = restored.Get<Surface>(entity);
	REQUIRE(surface != nullptr);
	CHECK(surface->Material.Text() == "registration_test.Granite");
	const Visual *back = restored.Get<Visual>(entity);
	REQUIRE(back != nullptr);
	CHECK(back->Mesh.Text() == "registration_test.Column");
	CHECK_FALSE(back->Visible);

	const auto *automaticBack = restored.Get<scene::LODAuto>(lod);
	const auto *customBack = restored.Get<scene::LODCustom>(lod);
	const auto *settingsBack = restored.Get<scene::LODSettings>(lod);
	REQUIRE(automaticBack != nullptr);
	REQUIRE(customBack != nullptr);
	REQUIRE(settingsBack != nullptr);
	CHECK(automaticBack->Meshes[0].Text() == "registration_test.auto-half");
	CHECK(automaticBack->Meshes[1].Text() == "registration_test.auto-quarter");
	CHECK(automaticBack->Ratios[1] == 0.2f);
	CHECK(automaticBack->TargetQuadArea == 7.0f);
	CHECK(automaticBack->Billboard.Text() == "registration_test.auto-impostor");
	CHECK(automaticBack->Strategy == scene::LodStrategy::Reduced);
	CHECK(automaticBack->Levels == 3);
	CHECK(customBack->Meshes[0].Text() == "registration_test.custom-half");
	CHECK_FALSE(customBack->Meshes[1].IsValid());
	CHECK(customBack->Ratios[0] == 0.4f);
	CHECK(customBack->TargetQuadArea == 11.0f);
	CHECK(customBack->Billboard.Text() == "registration_test.custom-impostor");
	CHECK(customBack->Levels == 4);
	CHECK(settingsBack->MinimumDistances[0] == 17.0f);
	CHECK(settingsBack->MinimumDistances[1] == 43.0f);
	CHECK(settingsBack->MinimumDistances[2] == 91.0f);

	REQUIRE(restored.Get<scene::SkyboxTextures>(sky) != nullptr);
	REQUIRE(restored.Get<scene::SkyboxCompute>(sky) != nullptr);
	REQUIRE(restored.Get<scene::CloudCompute>(sky) != nullptr);
	REQUIRE(restored.Get<scene::Clouds>(sky) != nullptr);
	REQUIRE(restored.Get<scene::AtmosphereProcedural>(sky) != nullptr);
	CHECK(restored.Get<scene::SkyboxTextures>(sky)->Front == Name("sky/front.atex"));
	CHECK(restored.Get<scene::SkyboxTextures>(sky)->Up == Name("sky/up.atex"));
	CHECK(restored.Get<scene::SkyboxCompute>(sky)->Shader == scene::SkyboxComputeShader::Nebula);
	CHECK(restored.Get<scene::CloudCompute>(sky)->Shader == scene::CloudComputeShader::Voxel);
	CHECK(restored.Get<scene::Clouds>(sky)->WindDirection == core::Vector2{0.25f, -0.75f});
	CHECK(restored.Get<scene::AtmosphereProcedural>(sky)->Shader == scene::AtmosphereProceduralShader::Mars);

	const SurfaceTable *tableBack = restored.Resource<SurfaceTable>();
	REQUIRE(tableBack != nullptr);
	REQUIRE(tableBack->Rows.size() == 2);
	CHECK(tableBack->Rows[0].Material.Text() == "registration_test.Ice");
	CHECK(tableBack->Rows[1].Material.Text() == "registration_test.Tar");
	CHECK(tableBack->Rows[1].Properties.Friction == 1.4f);

	const ActiveCamera *camera = restored.Resource<ActiveCamera>();
	REQUIRE(camera != nullptr);
	CHECK(camera->AspectRatio == 16.0f / 9.0f);
}

// `Visual` has a hand-written writer and reader because it holds `core::Name`s
// that cross as text, so a field added to the struct crosses only if somebody
// adds it to both. A skipped field silently resets to its default on every
// load, which looks like a bug in whatever reads it.
//
// The check is per field and it is a *difference* rather than a round trip: two
// visuals that differ in exactly one field must produce different bytes. A
// round-trip test passes for a field the writer skips whenever the reader leaves
// the default in place. `engine.scene.components` pins `sizeof(Visual)`, so a
// new field fails there first and points back here. A field's width is as easy
// to get wrong as the field, so `Surface` is checked across its whole range.
TEST_CASE("every field of Visual reaches the wire at its full width", "[scene][registration]") {
	RegisterSceneComponents();

	const TypeDescriptor &descriptor = Components::Describe(Components::Find(Name("scene.Visual")));
	REQUIRE(descriptor.Write != nullptr);
	REQUIRE(descriptor.Read != nullptr);

	const auto written = [&descriptor](const Visual &visual) {
		ByteWriter writer;
		descriptor.Write(writer, &visual, 1);
		return std::vector<std::byte>(writer.Bytes().begin(), writer.Bytes().end());
	};

	const Visual base;
	const std::vector<std::byte> reference = written(base);

	// One mutation per field, each away from the default so that a writer which
	// skipped it would produce the reference bytes unchanged.
	struct Case {
		std::string_view Field;
		Visual Value;
	};

	std::vector<Case> cases;
	{
		Visual tint = base;
		tint.Tint = engine::core::Color3{0.1f, 0.2f, 0.3f};
		cases.push_back({"Tint", tint});

		Visual mesh = base;
		mesh.Mesh = Name("registration_test.Mesh");
		cases.push_back({"Mesh", mesh});

		Visual transparency = base;
		transparency.Transparency = 0.5f;
		cases.push_back({"Transparency", transparency});

		Visual featureEnable = base;
		featureEnable.RenderFeatures.Enable = 1u;
		cases.push_back({"RenderFeatures.Enable", featureEnable});

		Visual featureDisable = base;
		featureDisable.RenderFeatures.Disable = 2u;
		cases.push_back({"RenderFeatures.Disable", featureDisable});

		Visual visible = base;
		visible.Visible = !base.Visible;
		cases.push_back({"Visible", visible});

		Visual surface = base;
		surface.Surface = 3;
		cases.push_back({"Surface", surface});

		Visual fitted = base;
		fitted.Fitted = Name("registration_test.Fitted");
		cases.push_back({"Fitted", fitted});

		Visual shadow = base;
		shadow.CastShadow = !base.CastShadow;
		cases.push_back({"CastShadow", shadow});

		Visual locked = base;
		locked.Locked = !base.Locked;
		cases.push_back({"Locked", locked});
	}

	for (const Case &one : cases) {
		INFO(one.Field);
		CHECK(written(one.Value) != reference);
	}

	// And the whole thing survives the round trip, which is the half the
	// difference check cannot make on its own: bytes that change are not
	// necessarily bytes that come back.
	Visual authored;
	authored.Tint = engine::core::Color3{0.1f, 0.2f, 0.3f};
	authored.Mesh = Name("registration_test.Mesh");
	authored.Transparency = 0.5f;
	authored.Visible = false;
	authored.Surface = 3;
	authored.CastShadow = false;
	authored.RenderFeatures = {.Enable = 3u, .Disable = 4u};

	const std::vector<std::byte> bytes = written(authored);
	ByteReader reader(bytes);

	Visual restored;
	descriptor.Read(reader, &restored, 1);

	CHECK(restored.Tint.R == authored.Tint.R);
	CHECK(restored.Tint.G == authored.Tint.G);
	CHECK(restored.Tint.B == authored.Tint.B);
	CHECK(restored.Mesh == authored.Mesh);
	CHECK(restored.Transparency == authored.Transparency);
	CHECK(restored.Visible == authored.Visible);
	CHECK(restored.Surface == authored.Surface);
	CHECK(restored.CastShadow == authored.CastShadow);
	CHECK(restored.RenderFeatures.Enable == authored.RenderFeatures.Enable);
	CHECK(restored.RenderFeatures.Disable == authored.RenderFeatures.Disable);
	CHECK(restored.Fitted == authored.Fitted);
	CHECK(restored.Locked == authored.Locked);

	// The two extremes an `int16_t` reaches, the first value an `int8_t` cannot
	// hold, and the sentinel.
	for (const int16_t slot :
		 {int16_t(-1),
		  int16_t(0),
		  int16_t(127),
		  int16_t(128),
		  int16_t(4096),
		  int16_t(32767),
		  int16_t(-32768)}) {
		INFO("slot " << slot);

		Visual slotted;
		slotted.Surface = slot;

		ByteWriter writer;
		descriptor.Write(writer, &slotted, 1);
		ByteReader slotReader(writer.Bytes());

		Visual widened;
		widened.Surface = 9;
		descriptor.Read(slotReader, &widened, 1);

		CHECK(widened.Surface == slot);
	}
}

TEST_CASE("every scene component obeys the serialisation rules", "[scene][registration]") {
	// **The sweep rather than a list**, because the components that have gone
	// wrong here were the ones nobody thought to name: a limb carrying eight
	// indeterminate bytes into every save, a controller with four. Both were
	// registered years apart from the check that would have caught them, and
	// both are in `EXPECTED` above without that having helped.
	//
	// `engine.ecs.invariants` is where the rules are and where each one is
	// proved to fire. This is the same sweep pointed at this module's registry,
	// so a scene component that breaks one is a red suite here rather than a
	// determinism failure somebody bisects later.
	RegisterSceneComponents();

	CHECK(engine::ecs::Describe(engine::ecs::AuditComponents("scene.")) == "");
}

TEST_CASE("a camera from before projections loads as the camera it was", "[scene][registration]") {
	using namespace engine;
	RegisterSceneComponents();
	const auto &lens = ecs::Components::Describe(ecs::Components::Of<scene::Camera>());
	REQUIRE(lens.Write != nullptr);

	scene::Camera cameras[3];
	cameras[0].FieldOfViewRadians = 0.9f;
	cameras[1].FarPlane = 77.0f;
	cameras[1].Projection = scene::CameraProjection::Oblique;
	cameras[1].OrthographicSize = 12.0f;
	cameras[1].ObliqueDepth = 0.25f;
	cameras[1].HideTags = uint64_t{1} << 40;
	cameras[2].ImageWidth = 320;

	// The plain ones are still the forty bytes a snapshot always held for them.
	ByteWriter plain;
	lens.Write(plain, &cameras[0], 1);
	CHECK(plain.Bytes().size() == 40);
	CHECK(std::memcmp(plain.Bytes().data(), &cameras[0], 40) == 0);

	ByteWriter writer;
	lens.Write(writer, cameras, 3);
	CHECK(writer.Bytes().size() == 40 + sizeof(scene::Camera) + 40);
	scene::Camera back[3];
	ByteReader reader(writer.Bytes());
	lens.Read(reader, back, 3);
	CHECK_FALSE(reader.Failed());
	for (int index = 0; index < 3; ++index) {
		INFO("camera " << index);
		CHECK(scene::SameLens(back[index], cameras[index]));
		CHECK(back[index].Reserved[0] == 0);
	}

	// A projection nobody has, or a cut row, is refused rather than drawn.
	cameras[1].Projection = static_cast<scene::CameraProjection>(9);
	ByteWriter wrong;
	lens.Write(wrong, &cameras[1], 1);
	ByteReader strange(wrong.Bytes());
	lens.Read(strange, back, 1);
	CHECK(strange.Failed());
	ByteReader cut(writer.Bytes().subspan(0, 90));
	lens.Read(cut, back, 2);
	CHECK(cut.Failed());
	CHECK(scene::SameLens(back[1], scene::Camera{}));
}
