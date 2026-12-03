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
#include <engine/scene/LevelOfDetail.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/SurfaceTable.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.scene.registration")
TEST_DEPENDS("engine.ecs.invariants")

TEST_CASE(
	"portal wire fields preserve named worlds and crossing flags", "[scene][registration][portal-wire]"
) {
	using namespace engine;
	scene::RegisterSceneComponents();
	const auto &type = ecs::Components::Describe(ecs::Components::Of<scene::Portal>());
	const scene::Portal authored[] = {
		{ecs::Entity{73}, core::Name("portal-wire-other-world"), false, .125f, true, {12, 34}},
		{ecs::NULL_ENTITY, {}, true, .25f, false, {56, 78}}
	};
	core::ByteWriter writer;
	type.Write(writer, authored, 2);
	core::ByteReader wire(writer.Bytes());
	CHECK(wire.ReadUInt64() == 73);
	CHECK(wire.ReadString() == "portal-wire-other-world");
	CHECK_FALSE(wire.ReadBool());
	CHECK(wire.ReadBool());
	CHECK(wire.ReadFloat() == .125f);
	CHECK(wire.ReadUInt64() == 0);
	CHECK(wire.ReadString().empty());
	CHECK(wire.ReadBool());
	CHECK_FALSE(wire.ReadBool());
	CHECK(wire.ReadFloat() == .25f);
	REQUIRE_FALSE(wire.Failed());
	CHECK(wire.AtEnd());
	scene::Portal restored[2];
	core::ByteReader reader(writer.Bytes());
	type.Read(reader, restored, 2);
	REQUIRE_FALSE(reader.Failed());
	CHECK(reader.AtEnd());
	for (size_t index = 0; index < 2; ++index) {
		CHECK(restored[index].Destination == authored[index].Destination);
		CHECK(restored[index].DestinationWorld == authored[index].DestinationWorld);
		CHECK(restored[index].Enabled == authored[index].Enabled);
		CHECK(restored[index].Bidirectional == authored[index].Bidirectional);
		CHECK(restored[index].RimThickness == authored[index].RimThickness);
		CHECK(restored[index].Reserved[0] == 0);
		CHECK(restored[index].Reserved[1] == 0);
	}
	for (size_t length = 0; length < writer.Bytes().size(); ++length) {
		core::ByteReader truncated(writer.Bytes().first(length));
		type.Read(truncated, restored, 2);
		CHECK(truncated.Failed());
	}
}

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
		"scene.Portal",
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
		"scene.LODSettings",
		"scene.GpuParticleField",
		"scene.BloomEffect",
		"scene.DepthOfFieldEffect",
		"scene.GodRaysEffect",
		"scene.FogEffect",
		"scene.StarsEffect",
		"scene.LightEmitter",
		"scene.LODHider",
	};
}

TEST_CASE("every type is registered under its explicit name", "[scene][registration]") {
	RegisterSceneComponents();

	for (const std::string_view expected : registration_test::EXPECTED) {
		const ComponentId id = Components::Find(Name(expected));
		INFO(expected);
		REQUIRE(id.IsValid());

		// Explicit rather than the compiler's spelling, which differs between
		// compilers and would put `engine::scene::Transform` as GCC happens to
		// print it into a recording.
		CHECK(Components::Describe(id).Name.Text() == expected);
	}
}

TEST_CASE("registering twice mints nothing new", "[scene][registration]") {
	RegisterSceneComponents();

	const size_t before = Components::Count();
	const ComponentId transform = Components::Find(Name("scene.Transform"));

	RegisterSceneComponents();
	RegisterSceneComponents();

	CHECK(Components::Count() == before);
	CHECK(Components::Find(Name("scene.Transform")) == transform);
}

TEST_CASE("registering classes registers the components first", "[scene][registration]") {
	// A class is a set of component ids, so it cannot be declared before they
	// exist. Making the class entry point do the ordering is what stops a
	// caller getting it wrong.
	RegisterSceneClasses();

	CHECK(Classes::Find(Name("Part")).IsValid());
	CHECK(Components::Find(Name("scene.Collider")).IsValid());
}

TEST_CASE("built-in scene properties have inspector groups", "[scene][registration][properties]") {
	RegisterSceneClasses();
	const std::vector<std::string_view> classes{
		"Instance",
		"PVInstance",
		"VectorField2D",
		"VectorField3D",
		"GpuParticleField",
		"BasePart",
		"Part",
		"MeshPart",
		"SkinnedMeshPart",
		"SpawnLocation",
		"Camera",
		"SurfaceCamera",
		"Portal",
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
		"Volume",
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
		"Service",
		"Workspace",
		"Lighting",
		"BloomEffect",
		"DepthOfFieldEffect",
		"GodRaysEffect",
		"FogEffect",
		"StarsEffect",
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
	CHECK(tagOf("MeshPart", "PackedRoughnessChannel") == Name("PBR"));
	CHECK(tagOf("MeshPart", "TransmissionFactor") == Name("PBR"));
	CHECK(tagOf("BasePart", "CanCollide") == Name("Physics"));
	CHECK(tagOf("BasePart", "Anchored") == Name("Physics"));
	CHECK(tagOf("Lighting", "ClockTime") == Name("Lighting"));
	CHECK(tagOf("BloomEffect", "Intensity") == Name("Rendering"));
	CHECK(tagOf("FogEffect", "Color") == Name("Lighting"));
}

TEST_CASE("everything registered here can be snapshotted", "[scene][registration]") {
	// `Store::Save` refuses outright when a world holds one component with no
	// serialisation, so a single unregistered writer here takes out every
	// recording, replay and world migration rather than just its own type.
	RegisterSceneComponents();

	for (const std::string_view expected : registration_test::EXPECTED) {
		const TypeDescriptor &descriptor = Components::Describe(Components::Find(Name(expected)));
		INFO(expected);

		// **A tag is exempt, and `Store::Save` agrees.** It refuses a component
		// with bytes and no serialisation; a tag has no bytes, crosses as
		// presence, and is restored by being in the archetype at all. Requiring
		// a writer for one would be asking for a function that writes nothing.
		if (descriptor.Kind == engine::ecs::ComponentKind::Tag) {
			CHECK(descriptor.Size == 0);
			continue;
		}

		CHECK(descriptor.Serialisable);
	}
}

TEST_CASE("a name-carrying component crosses as text, not as an id", "[scene][registration]") {
	// The reason `Surface` and `Visual` are registered with explicit writers. A
	// name's id is a counter this process assigned in first-seen order; written
	// raw it would restore in another process as whatever string happened to
	// take the same number, which is a file that loads and is wrong.
	RegisterSceneComponents();

	Store source("registration_test.source");
	const Entity entity = source.Create();
	source.Set(entity, Transform{CFrame(Vector3(1.0f, 2.0f, 3.0f))});
	source.Set(entity, Surface{Name("registration_test.Granite")});

	Visual visual;
	visual.Mesh = Name("registration_test.Column");
	visual.Visible = false;
	source.Set(entity, visual);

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
}

TEST_CASE("automatic and custom mesh lod components survive a snapshot", "[scene][registration][lod]") {
	using namespace engine;
	scene::RegisterSceneComponents();

	ecs::Store source("registration_test.lod.source");
	const ecs::Entity entity = source.Create();
	scene::LODAuto automatic;
	automatic.Meshes[0] = core::Name("registration_test.auto-half");
	automatic.Meshes[1] = core::Name("registration_test.auto-quarter");
	automatic.Ratios[1] = 0.2f;
	automatic.TargetQuadArea = 7.0f;
	automatic.Billboard = core::Name("registration_test.auto-impostor");
	automatic.Strategy = scene::LodStrategy::Reduced;
	automatic.Levels = 3;
	source.Set(entity, automatic);
	scene::LODCustom custom;
	custom.Meshes[0] = core::Name("registration_test.custom-half");
	custom.Ratios[0] = 0.4f;
	custom.TargetQuadArea = 11.0f;
	custom.Billboard = core::Name("registration_test.custom-impostor");
	custom.Levels = 4;
	source.Set(entity, custom);
	scene::LODSettings settings;
	settings.MinimumDistances[0] = 17.0f;
	settings.MinimumDistances[1] = 43.0f;
	settings.MinimumDistances[2] = 91.0f;
	source.Set(entity, settings);

	core::ByteWriter writer;
	REQUIRE(source.Save(writer));
	const core::Name shifter("registration_test.LodShiftsTheIdSpace");
	CHECK(shifter.IsValid());

	ecs::Store restored("registration_test.lod.restored");
	core::ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));
	const auto *automaticBack = restored.Get<scene::LODAuto>(entity);
	const auto *customBack = restored.Get<scene::LODCustom>(entity);
	const auto *settingsBack = restored.Get<scene::LODSettings>(entity);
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
}

TEST_CASE("environment shader names and texture faces survive a snapshot", "[scene][registration]") {
	RegisterSceneComponents();

	Store source("registration_test.environment.source");
	const Entity entity = source.Create();
	engine::scene::SkyboxTextures textures;
	textures.Front = Name("sky/front.atex");
	textures.Up = Name("sky/up.atex");
	source.Set(entity, textures);

	engine::scene::SkyboxCompute sky;
	sky.Shader = engine::scene::SkyboxComputeShader::Nebula;
	source.Set(entity, sky);
	engine::scene::CloudCompute clouds;
	clouds.Shader = engine::scene::CloudComputeShader::Voxel;
	source.Set(entity, clouds);
	engine::scene::Clouds cloudLayer;
	cloudLayer.WindDirection = {0.25f, -0.75f};
	source.Set(entity, cloudLayer);
	engine::scene::AtmosphereProcedural atmosphere;
	atmosphere.Shader = engine::scene::AtmosphereProceduralShader::Mars;
	source.Set(entity, atmosphere);

	ByteWriter writer;
	REQUIRE(source.Save(writer));
	const Name shifter("registration_test.EnvironmentShiftsTheIdSpace");
	CHECK(shifter.IsValid());

	Store restored("registration_test.environment.restored");
	ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));
	REQUIRE(restored.Get<engine::scene::SkyboxTextures>(entity) != nullptr);
	REQUIRE(restored.Get<engine::scene::SkyboxCompute>(entity) != nullptr);
	REQUIRE(restored.Get<engine::scene::CloudCompute>(entity) != nullptr);
	REQUIRE(restored.Get<engine::scene::Clouds>(entity) != nullptr);
	REQUIRE(restored.Get<engine::scene::AtmosphereProcedural>(entity) != nullptr);
	CHECK(restored.Get<engine::scene::SkyboxTextures>(entity)->Front == Name("sky/front.atex"));
	CHECK(restored.Get<engine::scene::SkyboxTextures>(entity)->Up == Name("sky/up.atex"));
	CHECK(
		restored.Get<engine::scene::SkyboxCompute>(entity)->Shader ==
		engine::scene::SkyboxComputeShader::Nebula
	);
	CHECK(
		restored.Get<engine::scene::CloudCompute>(entity)->Shader == engine::scene::CloudComputeShader::Voxel
	);
	CHECK(restored.Get<engine::scene::Clouds>(entity)->WindDirection == engine::core::Vector2{0.25f, -0.75f});
	CHECK(
		restored.Get<engine::scene::AtmosphereProcedural>(entity)->Shader ==
		engine::scene::AtmosphereProceduralShader::Mars
	);
}

TEST_CASE("the surface table crosses a snapshot in order", "[scene][registration]") {
	// A resource holding a vector and a name has no raw representation worth
	// writing, and `Save` refuses a world containing one without a writer. Its
	// order has to survive too: the table is stored in program order precisely
	// so two runs agree, and a restore that reordered it would break that
	// quietly.
	RegisterSceneComponents();

	SurfaceTable table;
	table.Set(Name("registration_test.Ice"), SurfaceProperties{0.02f, 0.1f});
	table.Set(Name("registration_test.Tar"), SurfaceProperties{1.4f, 0.0f});

	Store source("registration_test.table.source");
	source.SetResource(table);

	ByteWriter writer;
	REQUIRE(source.Save(writer));

	Store restored("registration_test.table.restored");
	ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));

	const SurfaceTable *back = restored.Resource<SurfaceTable>();
	REQUIRE(back != nullptr);
	REQUIRE(back->Rows.size() == 2);
	CHECK(back->Rows[0].Material.Text() == "registration_test.Ice");
	CHECK(back->Rows[1].Material.Text() == "registration_test.Tar");
	CHECK(back->Rows[1].Properties.Friction == 1.4f);
}

TEST_CASE("the active camera resource survives a snapshot", "[scene][registration]") {
	// Registered because a resource is keyed by a component id too - one that
	// is never named here would be minted by the first `SetResource` under the
	// compiler's spelling, and would abort once the table is sealed.
	RegisterSceneComponents();

	Store source("registration_test.camera.source");
	ActiveCamera active;
	active.AspectRatio = 16.0f / 9.0f;
	source.SetResource(active);

	ByteWriter writer;
	REQUIRE(source.Save(writer));

	Store restored("registration_test.camera.restored");
	ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));

	const ActiveCamera *back = restored.Resource<ActiveCamera>();
	REQUIRE(back != nullptr);
	CHECK(back->AspectRatio == 16.0f / 9.0f);
}

// **The test that catches the field somebody forgets, rather than the field
// somebody already forgot.**
//
// `Visual` is registered with a hand-written writer and reader, because it
// holds `core::Name`s that have to cross as text. The cost of that pair is that
// a field added to the struct crosses only if a person remembers to add two
// lines, and nothing in the build checks - so the field silently resets to its
// default on every load, which looks like a bug in whatever reads it.
//
// This has happened three times. `Transparency` and `Surface` were both added
// at v0.6 and neither was written, so a glass pane turned solid and a mirror
// went blank the first time a world was saved and reopened. `CastShadow`
// arrived at v0.7 and was written the same day, because of this.
//
// The check is per field and it is a *difference* rather than a round trip: two
// visuals that differ in exactly one field must produce different bytes. A
// round-trip test passes for a field the writer skips whenever the reader
// leaves the default in place, which is exactly the case that goes wrong.
//
// Adding a field to `Visual` and not adding a case here leaves it untested -
// which is why `engine.scene.components` pins `sizeof(Visual)`. That assertion
// fails first, and it fails in a file whose comment points back at this one.
TEST_CASE("every field of Visual reaches the wire", "[scene][registration]") {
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
}

// **A field's *width* is as easy to forget as the field, and this is the case
// that says so.**
//
// `Visual::Surface` was widened from `int8_t` to `int16_t` at v0.17 expressly to
// lift a ceiling of a hundred and twenty-seven mirrors, and its serialiser went
// on writing and reading eight bits until v0.19. Every slot index from 128 up
// was truncated on the way into an `.agame` and came back as a different pane or
// as -1, in a world that had gone to the trouble of authoring that many.
//
// The case above never caught it because it used slot 3. This one uses the whole
// range: the two extremes an `int16_t` reaches, the first value an `int8_t`
// cannot hold, and the sentinel.
TEST_CASE("a surface slot survives the whole width of its field", "[scene][registration]") {
	RegisterSceneComponents();

	const TypeDescriptor &descriptor = Components::Describe(Components::Find(Name("scene.Visual")));

	for (const int16_t slot :
		 {int16_t(-1),
		  int16_t(0),
		  int16_t(127),
		  int16_t(128),
		  int16_t(4096),
		  int16_t(32767),
		  int16_t(-32768)}) {
		INFO("slot " << slot);

		Visual authored;
		authored.Surface = slot;

		ByteWriter writer;
		descriptor.Write(writer, &authored, 1);
		ByteReader reader(writer.Bytes());

		Visual restored;
		restored.Surface = 9;
		descriptor.Read(reader, &restored, 1);

		CHECK(restored.Surface == slot);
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
