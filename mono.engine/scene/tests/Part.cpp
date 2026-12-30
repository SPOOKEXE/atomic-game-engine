#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/content/RenderFeatures.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/meshes/Skinning.hpp>
#include <engine/spatial/LayerMask.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <string_view>
#include <utility>

TEST_SUITE_ID("engine.scene.part")
TEST_TIER("fast")
// MakePart's collider defaults are spatial::LayerMask values.
TEST_DEPENDS("engine.spatial.layermask")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Classes;
using engine::ecs::ClassId;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::BodyKind;
using engine::scene::Bounds;
using engine::scene::Collider;
using engine::scene::CollisionDetection;
using engine::scene::LocalTransparencyOf;
using engine::scene::MakePart;
using engine::scene::Motion;
using engine::scene::PartClass;
using engine::scene::PartDesc;
using engine::scene::RegisterSceneClasses;
using engine::scene::RigidBody;
using engine::scene::SetLocalTransparency;
using engine::scene::ShapeKind;
using engine::scene::Simulated;
using engine::scene::Surface;
using engine::scene::Transform;
using engine::scene::Visual;

TEST_CASE("the part class inherits the whole set", "[scene][part]") {
	// Inheritance is set inclusion, so a query for `Transform` matches every
	// part without knowing parts exist. If `Part` stopped descending from
	// `PVInstance`, that query would silently stop matching rather than fail to
	// compile.
	const ClassId part = PartClass();
	REQUIRE(part.IsValid());

	const ClassId basePart = Classes::Find(Name("BasePart"));
	const ClassId pvInstance = Classes::Find(Name("PVInstance"));
	const ClassId instance = Classes::Find(Name("Instance"));

	CHECK(Classes::IsA(part, basePart));
	CHECK(Classes::IsA(part, pvInstance));
	CHECK(Classes::IsA(part, instance));
	CHECK_FALSE(Classes::IsA(instance, part));

	CHECK_FALSE(Classes::Describe(instance).Creatable);
	CHECK_FALSE(Classes::Describe(pvInstance).Creatable);
	CHECK_FALSE(Classes::Describe(basePart).Creatable);
	CHECK(Classes::Describe(part).Creatable);
	const ClassId folder = Classes::Find(Name("Folder"));
	REQUIRE(folder.IsValid());
	CHECK(Classes::IsA(folder, instance));
	CHECK(Classes::Describe(folder).Creatable);
}

namespace {
	// Reads a property into a value of the type it says it is.
	template <class T> T Read(const Store &store, Entity instance, const char *property) {
		T value{};
		REQUIRE(store.GetProperty(instance, Name(property), &value, sizeof(T)));
		return value;
	}

	template <class T> bool Write(Store &store, Entity instance, const char *property, const T &value) {
		return store.SetProperty(instance, Name(property), &value, sizeof(T));
	}

	Entity MakeInstance(Store &store, std::string_view className, std::string_view name) {
		RegisterSceneClasses();
		const Entity instance = store.CreateInstance(Classes::Find(Name(className)), name);
		REQUIRE(instance != NULL_ENTITY);
		return instance;
	}
}

TEST_CASE("MakePart writes its description into the five components", "[scene][part]") {
	Store store("part_test.described");

	PartDesc desc;
	desc.Frame = CFrame(Vector3(1.0f, 2.0f, 3.0f));
	desc.Size = Vector3(4.0f, 2.0f, 6.0f);
	desc.Shape = ShapeKind::Cylinder;
	desc.Material = Name("part_test.Oak");
	desc.Mesh = Name("part_test.Barrel");

	const Entity part = MakePart(store, desc);
	REQUIRE(part != NULL_ENTITY);
	CHECK(store.IsA(part, PartClass()));
	CHECK(store.Has<Surface>(part));

	CHECK(store.Get<Transform>(part)->Frame.Position == Vector3(1.0f, 2.0f, 3.0f));
	// A frame drawn before the first tick stands it here and not on its way from
	// the origin.
	REQUIRE(store.Get<engine::scene::PreviousTransform>(part) != nullptr);
	CHECK(store.Get<engine::scene::PreviousTransform>(part)->Frame.Position == Vector3(1.0f, 2.0f, 3.0f));
	CHECK(store.Get<Surface>(part)->Material == desc.Material);
	CHECK(store.Get<Visual>(part)->Mesh == desc.Mesh);

	// `Size` is a full extent because that is what a person types, and it is
	// halved once. A collider twice the size of its bounds collides with things
	// the broad phase never offered it.
	const Bounds *bounds = store.Get<Bounds>(part);
	const Collider *collider = store.Get<Collider>(part);
	REQUIRE(bounds != nullptr);
	REQUIRE(collider != nullptr);
	CHECK(bounds->HalfExtent == Vector3(2.0f, 1.0f, 3.0f));
	CHECK(collider->Extent == bounds->HalfExtent);
	CHECK(collider->Shape == ShapeKind::Cylinder);

	// `MakePart` reads before it writes the two components `PartDesc` only
	// partly describes, so the layer mask and tint the class declared survive.
	CHECK(collider->Layer == engine::spatial::LayerMask::Only(0));
	CHECK(collider->Mask == engine::spatial::LayerMask::All());
	CHECK_FALSE(collider->Trigger);
	CHECK(store.Get<Visual>(part)->Visible);
	CHECK(store.Get<Visual>(part)->Tint.R == 1.0f);

	// `PartDesc::Material` is what a part feels like and lands in `Surface`
	// alone. How it looks comes from a `Material` instance under it, and
	// `MakePart` creates no children.
	CHECK(store.Get<engine::scene::MaterialRef>(part) == nullptr);
}

TEST_CASE("MakePart makes a static part by default and a moving body when asked", "[scene][part]") {
	// Anchoring is presence and not a flag: a static part stores neither
	// `Simulated` nor `Motion`, so the dynamic queries never visit it. A default
	// `PartDesc` is static, which matches `Instance.new("Part")`.
	Store store("part_test.archetypes");

	const Entity fixed = MakePart(store, PartDesc{});
	REQUIRE(fixed != NULL_ENTITY);
	CHECK_FALSE(store.Has<Motion>(fixed));
	CHECK_FALSE(store.Has<Simulated>(fixed));
	// It still has a body, so anchoring does not throw away the mass and drag
	// an author typed.
	CHECK(store.Has<RigidBody>(fixed));

	PartDesc dynamic;
	dynamic.Simulated = true;
	const Entity moving = MakePart(store, dynamic);
	REQUIRE(moving != NULL_ENTITY);
	CHECK(store.Has<Motion>(moving));
	CHECK(store.Has<Simulated>(moving));
	CHECK(store.Has<RigidBody>(moving));

	// The integration query is `<Transform, const Motion>` and must visit
	// exactly the parts that can move, however many anchored ones sit beside.
	for (int index = 0; index < 4; index++) {
		MakePart(store, PartDesc{});
	}
	MakePart(store, dynamic);
	CHECK(store.CountMatching<Transform>() == 7);
	CHECK(store.CountMatching<Transform, Motion>() == 2);
}

TEST_CASE("a replica refuses to mint a part or write a property", "[scene][part]") {
	Store store("part_test.replica");
	const Entity part = MakePart(store, PartDesc{});
	REQUIRE(part != NULL_ENTITY);

	store.SetAdoptOnly(true);
	CHECK(MakePart(store, PartDesc{}) == NULL_ENTITY);

	// Refused rather than applied and then overwritten, which a script author
	// could not tell apart from inside the script.
	CHECK_FALSE(Write(store, part, "Position", Vector3{9.0f, 9.0f, 9.0f}));
	CHECK(store.Get<Transform>(part)->Frame.Position.X == 0.0f);
}

// --- the property surface ---------------------------------------------------
//
// The interesting cases here are not "does a setter set". They are the ways a
// property write can look like it worked and not have: a change channel left
// unmarked so no replication delta carries the value, a structural set applied
// in the middle of an iteration, a value of the wrong size accepted, and an
// authoritative write let through on a replica.

TEST_CASE("Position, Orientation and Size each write their own part of the placement", "[scene][part]") {
	Store store("property_test");
	// Change tracking is opt-in per component and the bits belong to the
	// table, so it is observed before the row exists.
	store.Observe<Transform>();
	PartDesc desc;
	desc.Size = Vector3{2.0f, 2.0f, 2.0f};
	const Entity part = MakePart(store, desc);

	// A rotation that is not the identity, so a Position setter that replaced
	// the whole CFrame would be visible.
	REQUIRE(Write(store, part, "Orientation", Vector3{0.0f, 90.0f, 0.0f}));
	store.ClearChanges();
	CHECK_FALSE(store.Changed<Transform>(part));

	REQUIRE(Write(store, part, "Position", Vector3{3.0f, -4.0f, 5.0f}));
	// Replication builds deltas from the change channel, so an unmarked write
	// is a script edit the server never sends.
	CHECK(store.Changed<Transform>(part));
	CHECK(Read<Vector3>(store, part, "Position") == Vector3{3.0f, -4.0f, 5.0f});
	// Through a quaternion and back, so a small margin in degrees.
	CHECK(Read<Vector3>(store, part, "Orientation").Y == Catch::Approx(90.0f).margin(1.0e-2f));

	// Degrees, because Roblox's Orientation is degrees.
	REQUIRE(Write(store, part, "Orientation", Vector3{0.0f, 45.0f, 0.0f}));
	CHECK(Read<Vector3>(store, part, "Position") == Vector3{3.0f, -4.0f, 5.0f});
	CHECK(Read<Vector3>(store, part, "Orientation").Y == Catch::Approx(45.0f).margin(1.0e-2f));

	// Size is a full extent over a stored half, and moves the collider too:
	// drawn at one size and collided at another is the bug this pins.
	CHECK(Read<Vector3>(store, part, "Size").X == 2.0f);
	REQUIRE(Write(store, part, "Size", Vector3{4.0f, 6.0f, 8.0f}));
	CHECK(store.Get<Bounds>(part)->HalfExtent == Vector3{2.0f, 3.0f, 4.0f});
	CHECK(store.Get<Collider>(part)->Extent == Vector3{2.0f, 3.0f, 4.0f});

	// A Vector3 handed to a CFrame property is refused both ways. Truncating
	// would keep whatever rotation was there before.
	const Vector3 wrong{1.0f, 2.0f, 3.0f};
	CHECK_FALSE(store.SetProperty(part, Name("CFrame"), &wrong, sizeof(wrong)));
	CFrame value;
	CHECK_FALSE(store.GetProperty(part, Name("CFrame"), &value, sizeof(Vector3)));

	// And a name nothing declares.
	CHECK_FALSE(Write(store, part, "Reflectance", 0.5f));
}

TEST_CASE("Anchored and Kinematic move a part between archetypes and keep its body", "[scene][part]") {
	Store store("property_test");
	engine::scene::EnsureClassTree();

	PartDesc desc;
	desc.Simulated = true;
	const Entity part = MakePart(store, desc);
	CHECK_FALSE(Read<bool>(store, part, "Anchored"));

	{
		RigidBody *body = store.GetMutable<RigidBody>(part);
		REQUIRE(body != nullptr);
		body->Mass = 42.0f;
		body->LinearDamping = 0.25f;
		body->AngularDamping = 0.125f;
	}

	// The mode is an enum name, and a name nobody registered changes nothing.
	CHECK(Read<Name>(store, part, "CollisionDetection") == Name("Swept"));
	REQUIRE(Write(store, part, "CollisionDetection", Name("Continuous")));
	CHECK_FALSE(Write(store, part, "CollisionDetection", Name("Perfect")));
	CHECK(store.Get<RigidBody>(part)->Detection == CollisionDetection::Continuous);

	// The Roblox property is the negation of the stored tag, and the write is
	// structural: the row moves to another archetype.
	REQUIRE(Write(store, part, "Anchored", true));
	CHECK(Read<bool>(store, part, "Anchored"));
	CHECK_FALSE(store.Has<Simulated>(part));
	CHECK(store.Get<Motion>(part) == nullptr);

	// Anchoring keeps the numbers an author typed: a crate anchored to move it
	// and let go again weighs what it did before. `Mass` reads zero while
	// anchored, which is what the solver takes as immovable, and the drag
	// fields still read rather than raising in a script.
	CHECK(store.Get<RigidBody>(part)->Mass == 42.0f);
	CHECK(Read<float>(store, part, "Mass") == 0.0f);
	CHECK(Read<float>(store, part, "LinearDamping") == 0.25f);
	CHECK(Read<float>(store, part, "AngularDamping") == 0.125f);

	REQUIRE(Write(store, part, "Anchored", false));
	CHECK(store.Has<Simulated>(part));
	CHECK(store.Get<Motion>(part) != nullptr);
	CHECK(store.Get<RigidBody>(part)->Mass == 42.0f);
	CHECK(store.Get<RigidBody>(part)->LinearDamping == 0.25f);
	CHECK(store.Get<RigidBody>(part)->AngularDamping == 0.125f);
	CHECK(Read<Name>(store, part, "CollisionDetection") == Name("Continuous"));

	// Kinematic gives a script-owned part a dynamic broadphase proxy.
	const Entity anchored = MakePart(store, PartDesc{});
	CHECK(Read<bool>(store, anchored, "Anchored"));
	CHECK_FALSE(Read<bool>(store, anchored, "Kinematic"));
	REQUIRE(Write(store, anchored, "Kinematic", true));
	CHECK_FALSE(Read<bool>(store, anchored, "Anchored"));
	CHECK(Read<bool>(store, anchored, "Kinematic"));
	CHECK(store.Has<Simulated>(anchored));
	CHECK(store.Get<RigidBody>(anchored)->Kind == BodyKind::Kinematic);
	CHECK(store.Get<Motion>(anchored)->Linear == Vector3::Zero);

	// `Anchored` owns the Simulated and Motion pair, so writing it removes the
	// kinematic proxy; scripts enable Kinematic after Anchored.
	REQUIRE(Write(store, anchored, "Anchored", true));
	CHECK_FALSE(Read<bool>(store, anchored, "Kinematic"));
	CHECK_FALSE(store.Has<Motion>(anchored));

	REQUIRE(Write(store, anchored, "Kinematic", true));
	REQUIRE(Write(store, anchored, "Kinematic", false));
	CHECK_FALSE(Read<bool>(store, anchored, "Kinematic"));
	CHECK_FALSE(Read<bool>(store, anchored, "Anchored"));
	CHECK(store.Get<RigidBody>(anchored)->Kind == BodyKind::Dynamic);
}

TEST_CASE("the collision flags map onto the collider without touching its mask", "[scene][part]") {
	Store store("property_test");
	const Entity part = MakePart(store, PartDesc{});

	// CanCollide is the inverse of Trigger. Mapping it onto the mask instead
	// would lose whatever layers a game had configured.
	CHECK(Read<bool>(store, part, "CanCollide"));
	REQUIRE(Write(store, part, "CanCollide", false));
	CHECK(store.Get<Collider>(part)->Trigger);
	CHECK(store.Get<Collider>(part)->Mask == engine::spatial::LayerMask::All());

	CHECK(Read<bool>(store, part, "CanQuery"));
	REQUIRE(Write(store, part, "CanQuery", false));
	CHECK_FALSE(store.Get<Collider>(part)->CanQuery);

	// CanTouch is on by default, which is also what the zeroed padding of an
	// older raw save reads as.
	CHECK(Read<bool>(store, part, "CanTouch"));
	CHECK_FALSE(store.Get<Collider>(part)->TouchDisabled);
	REQUIRE(Write(store, part, "CanTouch", false));
	CHECK(store.Get<Collider>(part)->TouchDisabled);
	CHECK_FALSE(Read<bool>(store, part, "CanTouch"));
}

// --- the two opacities ------------------------------------------------------

TEST_CASE("Transparency keeps what a script wrote and LocalTransparency has its own door", "[scene][part]") {
	Store store("transparency_test");
	const Entity part = MakePart(store, PartDesc{});

	// Not clamped, as in Roblox: a script that drives a fade by arithmetic and
	// reads the value back expects what it wrote. The renderer is where the
	// range has to hold.
	for (const float value : {2.5f, -3.0f, 0.0f, 1.0f, 0.25f}) {
		REQUIRE(Write(store, part, "Transparency", value));
		CHECK(Read<float>(store, part, "Transparency") == value);
	}

	CHECK(LocalTransparencyOf(store, part) == 0.0f);
	CHECK(Read<float>(store, part, "LocalTransparency") == 0.0f);

	// The ordinary property door refuses it as it refuses any read-only
	// property.
	CHECK_FALSE(Write(store, part, "LocalTransparency", 0.7f));
	CHECK(LocalTransparencyOf(store, part) == 0.0f);

	REQUIRE(SetLocalTransparency(store, part, 0.7f));
	CHECK(LocalTransparencyOf(store, part) == 0.7f);
	CHECK(Read<float>(store, part, "LocalTransparency") == 0.7f);

	// Unlike every other write it works on a replica too: a viewer fades their
	// own character inside a world they do not own. The ordinary door stays
	// refused there.
	store.SetAdoptOnly(true);
	REQUIRE(SetLocalTransparency(store, part, 1.0f));
	CHECK(LocalTransparencyOf(store, part) == 1.0f);
	CHECK_FALSE(Write(store, part, "LocalTransparency", 0.2f));

	// A replicated part arrives without the row, since it is never sent; it
	// reads as unfaded and the door adds the row. Something that is not a part
	// has no fade.
	store.Remove<engine::scene::LocalTransparency>(part);
	CHECK(Read<float>(store, part, "LocalTransparency") == 0.0f);
	REQUIRE(SetLocalTransparency(store, part, 0.6f));
	CHECK(LocalTransparencyOf(store, part) == 0.6f);
	store.SetAdoptOnly(false);
	const Entity folder = MakeInstance(store, "Folder", "Folder");
	CHECK_FALSE(SetLocalTransparency(store, folder, 0.6f));
}

TEST_CASE(
	"a SurfaceCamera clamps its opacity, refuses a misspelt face and survives a resize", "[scene][part]"
) {
	Store store("surface_camera_test");
	const Entity camera = MakeInstance(store, "SurfaceCamera", "Reflection");

	// Two opacities, because a mirror is two things: the part's Transparency is
	// how much of the world shows through the glass, this is how much of the
	// glass shows through the reflection. It is not Roblox's, so it clamps.
	CHECK(Read<float>(store, camera, "ImageTransparency") == 0.0f);
	CHECK(Read<float>(store, camera, "FPS") == 60.0f);
	REQUIRE(Write(store, camera, "ImageTransparency", 4.0f));
	CHECK(Read<float>(store, camera, "ImageTransparency") == 1.0f);
	REQUIRE(Write(store, camera, "ImageTransparency", -1.0f));
	CHECK(Read<float>(store, camera, "ImageTransparency") == 0.0f);

	// Face is an enum read back as a name. A misspelling is refused rather
	// than defaulted, since a face nobody chose projects off the wrong side of
	// a pane. "Up" is not Roblox's spelling.
	CHECK(Read<Name>(store, camera, "Face") == Name("Front"));
	REQUIRE(Write(store, camera, "Face", Name("Top")));
	CHECK_FALSE(Write(store, camera, "Face", Name("Frnot")));
	CHECK_FALSE(Write(store, camera, "Face", Name("Up")));
	CHECK(Read<Name>(store, camera, "Face") == Name("Top"));

	// A resize keeps everything on the component that is not the size. The
	// setter once replaced the whole component and reset all of these.
	REQUIRE(Write(store, camera, "Effect", Name("Thermal")));
	REQUIRE(Write(store, camera, "Face", Name("Left")));
	REQUIRE(Write(store, camera, "ImageTransparency", 0.5f));
	REQUIRE(Write(store, camera, "SurfaceSize", Vector3{512.0f, 256.0f, 0.0f}));

	const engine::scene::SurfaceCamera *surface = store.Get<engine::scene::SurfaceCamera>(camera);
	REQUIRE(surface != nullptr);
	CHECK(surface->Width == 512);
	CHECK(surface->Height == 256);
	CHECK(Read<Name>(store, camera, "Effect") == Name("Thermal"));
	CHECK(Read<Name>(store, camera, "Face") == Name("Left"));
	CHECK(Read<float>(store, camera, "ImageTransparency") == 0.5f);
}

TEST_CASE("a MeshPart is a BasePart with Roblox's mesh and surface vocabulary", "[scene][part]") {
	Store store("meshpart_test");
	const Entity part = MakeInstance(store, "MeshPart", "Fox");
	CHECK(Classes::IsA(Classes::Find(Name("MeshPart")), Classes::Find(Name("BasePart"))));

	// Every drawable carries both components, so the draw-list pass reads them
	// as columns rather than joining them per row.
	REQUIRE(store.Get<engine::scene::SurfaceAppearance>(part) != nullptr);
	REQUIRE(store.Get<engine::scene::Tags>(part) != nullptr);

	REQUIRE(Write(store, part, "MeshId", Name("props/fox.amesh")));
	CHECK(Read<Name>(store, part, "MeshId") == Name("props/fox.amesh"));
	REQUIRE(Write(store, part, "ResampleMode", Name("Pixelated")));
	CHECK(Read<Name>(store, part, "ResampleMode") == Name("Pixelated"));

	// AlphaMode is an enum, so a misspelling is refused. AlphaCutoff clamps:
	// outside zero to one a surface is entirely there or entirely gone.
	CHECK(Read<Name>(store, part, "AlphaMode") == Name("Overlay"));
	REQUIRE(Write(store, part, "AlphaMode", Name("Transparency")));
	CHECK_FALSE(Write(store, part, "AlphaMode", Name("Clpi")));
	CHECK(Read<Name>(store, part, "AlphaMode") == Name("Transparency"));
	REQUIRE(Write(store, part, "AlphaCutoff", 4.0f));
	CHECK(Read<float>(store, part, "AlphaCutoff") == 1.0f);

	const engine::core::Color3 surfaceColour{0.2f, 0.4f, 0.8f};
	REQUIRE(Write(store, part, "SurfaceColor", surfaceColour));
	CHECK(Read<engine::core::Color3>(store, part, "SurfaceColor") == surfaceColour);

	// One spelling and not two: `Mesh` and `ColorMap` are not aliases.
	Name unused;
	CHECK_FALSE(store.GetProperty(part, Name("Mesh"), &unused, sizeof(unused)));
	CHECK_FALSE(store.GetProperty(part, Name("ColorMap"), &unused, sizeof(unused)));
}

TEST_CASE("a Material holds the maps and bounded factors of a surface", "[scene][part]") {
	Store store("material_vocabulary");
	const Entity material = MakeInstance(store, "Material", "Fur");
	for (const auto &[property, value] : std::array<std::pair<const char *, const char *>, 8>{{
			 {"ColorMap", "props/fox.atex"},
			 {"NormalMap", "props/fox_normal.atex"},
			 {"RoughnessMap", "props/fox_roughness.atex"},
			 {"MetalnessMap", "props/fox_metalness.atex"},
			 {"OcclusionMap", "props/fox_occlusion.atex"},
			 {"HeightMap", "props/fox_height.atex"},
			 {"EmissiveMap", "props/fox_emissive.atex"},
			 {"PackedPbrMap", "props/fox_orm.atex"},
		 }}) {
		INFO(property);
		REQUIRE(Write(store, material, property, Name(value)));
		CHECK(Read<Name>(store, material, property) == Name(value));
	}

	// A packed channel is an RGBA index or 255 for none.
	REQUIRE(Write(store, material, "PackedRoughnessChannel", int32_t{2}));
	REQUIRE(Write(store, material, "PackedHeightChannel", int32_t{255}));
	CHECK(Read<int32_t>(store, material, "PackedRoughnessChannel") == 2);
	CHECK(Read<int32_t>(store, material, "PackedHeightChannel") == 255);
	CHECK_FALSE(Write(store, material, "PackedRoughnessChannel", int32_t{4}));
	CHECK_FALSE(Write(store, material, "PackedRoughnessChannel", int32_t{-1}));
	CHECK(Read<int32_t>(store, material, "PackedRoughnessChannel") == 2);

	// The PBR factors refuse values outside their physical range.
	REQUIRE(Write(store, material, "SpecularFactor", 0.35f));
	REQUIRE(Write(store, material, "IndexOfRefraction", 2.4f));
	CHECK(Read<float>(store, material, "SpecularFactor") == 0.35f);
	CHECK(Read<float>(store, material, "IndexOfRefraction") == 2.4f);
	CHECK_FALSE(Write(store, material, "SpecularFactor", 1.1f));
	CHECK_FALSE(Write(store, material, "TransmissionFactor", -0.1f));
	CHECK_FALSE(Write(store, material, "IndexOfRefraction", 0.99f));
	CHECK_FALSE(Write(store, material, "IndexOfRefraction", 3.01f));
	CHECK_FALSE(Write(store, material, "Thickness", -0.1f));
}

TEST_CASE("a plain Part names no mesh and no texture", "[scene][part]") {
	// A `Part` is one of the built-in shapes, so a mesh reference on it would
	// be a property that does nothing. It is textured by a `Material` under it.
	Store store("plain_part_vocabulary");
	const Entity part = MakeInstance(store, "Part", "Plain");

	Name unused;
	CHECK_FALSE(store.GetProperty(part, Name("Mesh"), &unused, sizeof(unused)));
	CHECK_FALSE(store.GetProperty(part, Name("MeshId"), &unused, sizeof(unused)));
	CHECK_FALSE(store.GetProperty(part, Name("ColorMap"), &unused, sizeof(unused)));

	// The storage stays dense for the renderer, and the alpha pair stays
	// because a `Material` texture's alpha still has to be interpreted.
	CHECK(store.Get<engine::scene::SurfaceAppearance>(part) != nullptr);
	CHECK(Read<Name>(store, part, "AlphaMode") == Name("Overlay"));
}

TEST_CASE(
	"visual render policy, authored LOD, and effect nodes use the property surface", "[scene][part][lod]"
) {
	using namespace engine::scene;
	Store store("meshpart_render_policy");
	const Entity part = MakeInstance(store, "MeshPart", "LodProp");

	const uint32_t everyBit = UINT32_MAX;
	const uint32_t shadows = FeatureBit(RenderFeature::Shadows);
	REQUIRE(Write(store, part, "RenderFeatureEnableMask", everyBit));
	REQUIRE(Write(store, part, "RenderFeatureDisableMask", shadows));
	CHECK(Read<uint32_t>(store, part, "RenderFeatureEnableMask") == ALL_RENDER_FEATURES);
	CHECK(Read<uint32_t>(store, part, "RenderFeatureDisableMask") == shadows);

	REQUIRE(Write(store, part, "AutoLod1MeshId", Name("lod/auto-half.amesh")));
	REQUIRE(Write(store, part, "AutoLod2MeshId", Name("lod/auto-quarter.amesh")));
	REQUIRE(Write(store, part, "CustomLod1MeshId", Name("lod/custom-half.amesh")));
	REQUIRE(Write(store, part, "CustomLod2MeshId", Name{}));
	REQUIRE(Write(store, part, "Lod1Ratio", 1.5f));
	REQUIRE(Write(store, part, "Lod2Ratio", -0.5f));
	REQUIRE(Write(store, part, "LodTargetQuadArea", -4.0f));
	const LODAuto *automatic = store.Get<LODAuto>(part);
	const LODCustom *custom = store.Get<LODCustom>(part);
	REQUIRE(automatic != nullptr);
	REQUIRE(custom != nullptr);
	CHECK(automatic->Meshes[0] == Name("lod/auto-half.amesh"));
	CHECK(automatic->Meshes[1] == Name("lod/auto-quarter.amesh"));
	CHECK(automatic->Ratios[0] == 1.0f);
	CHECK(automatic->Ratios[1] == 0.0f);
	CHECK(automatic->TargetQuadArea == 0.0f);
	CHECK(custom->Meshes[0] == Name("lod/custom-half.amesh"));
	CHECK_FALSE(custom->Meshes[1].IsValid());

	REQUIRE(Write(store, part, "Lod1Distance", 17.0f));
	REQUIRE(Write(store, part, "Lod2Distance", 43.0f));
	REQUIRE(Write(store, part, "Lod3Distance", 91.0f));
	const LODSettings *settings = store.Get<LODSettings>(part);
	REQUIRE(settings != nullptr);
	CHECK(settings->MinimumDistances[0] == 17.0f);
	CHECK(settings->MinimumDistances[1] == 43.0f);
	CHECK(settings->MinimumDistances[2] == 91.0f);

	const LevelOfDetail resolved = ResolveMeshLOD(automatic, custom);
	CHECK(resolved.Strategy == LodStrategy::Authored);
	CHECK(resolved.Levels == 3);
	CHECK(resolved.Meshes[0] == Name("lod/custom-half.amesh"));
	CHECK(resolved.Meshes[1] == Name("lod/auto-quarter.amesh"));

	REQUIRE(Write(store, part, "ComputeEffectNode", Name("waves")));
	REQUIRE(Write(store, part, "PostProcessEffectNode", Name("outline")));
	const RenderEffects *effects = store.Get<RenderEffects>(part);
	REQUIRE(effects != nullptr);
	CHECK(effects->Count == 2);
	CHECK(effects->Attachments[0].Node == Name("waves"));
	CHECK(effects->Attachments[0].Stage == RenderEffectStage::Compute);
	CHECK(effects->Attachments[0].Enabled);
	CHECK(effects->Attachments[1].Node == Name("outline"));
	CHECK(effects->Attachments[1].Stage == RenderEffectStage::PostProcess);
	CHECK(effects->Attachments[1].Enabled);

	// A camera takes the same feature mask, and records the frame a portal
	// crossing starts from.
	const Entity camera = MakeInstance(store, "Camera", "View");
	REQUIRE(Write(store, camera, "RenderFeatureEnableMask", shadows));
	CHECK(Read<uint32_t>(store, camera, "RenderFeatureEnableMask") == shadows);
	CHECK(store.Get<PreviousTransform>(camera) != nullptr);
}

TEST_CASE("rig joint properties are bounded by the skeleton they name", "[scene][part]") {
	Store store("rig_joint_property_test");

	// A SkinnedMeshPart always carries its skeleton.
	const Entity rig = MakeInstance(store, "SkinnedMeshPart", "Rig");
	CHECK(Classes::IsA(Classes::Find(Name("SkinnedMeshPart")), Classes::Find(Name("MeshPart"))));
	REQUIRE(store.Get<engine::scene::Skeleton>(rig) != nullptr);
	REQUIRE(Write(store, rig, "RigId", Name("examples.SwingRig")));
	REQUIRE(Write(store, rig, "JointCount", int32_t{1}));
	CHECK(Read<Name>(store, rig, "RigId") == Name("examples.SwingRig"));
	CHECK(Read<int32_t>(store, rig, "JointCount") == 1);
	CHECK_FALSE(Write(store, rig, "JointCount", int32_t{-1}));
	CHECK_FALSE(Write(store, rig, "JointCount", int32_t{engine::scene::MAX_JOINTS + 1}));

	// A RigKeypoint's joint uses minus one to clear its optional slot. Alone it
	// is bounded by MAX_JOINTS; under a rig, by that rig's joint count.
	const Entity keypoint = store.CreateInstance(engine::scene::RigKeypointClass(), "Wrist");
	REQUIRE(keypoint != NULL_ENTITY);
	CHECK(Read<int32_t>(store, keypoint, "Joint") == -1);
	CHECK_FALSE(Write(store, keypoint, "Joint", int32_t{-2}));
	REQUIRE(Write(store, keypoint, "Joint", int32_t{0}));
	CHECK(Read<int32_t>(store, keypoint, "Joint") == 0);
	CHECK_FALSE(Write(store, keypoint, "Joint", int32_t{engine::scene::MAX_JOINTS}));

	const Entity part = MakeInstance(store, "Part", "TwoJoints");
	store.Set(part, engine::scene::Skeleton{Name("test.rig"), 2, {}});
	REQUIRE(store.SetParent(keypoint, part));
	REQUIRE(Write(store, keypoint, "Joint", int32_t{1}));
	CHECK_FALSE(Write(store, keypoint, "Joint", int32_t{2}));
	CHECK(Read<int32_t>(store, keypoint, "Joint") == 1);
	REQUIRE(Write(store, keypoint, "Joint", int32_t{-1}));
	CHECK(Read<int32_t>(store, keypoint, "Joint") == -1);
}

// --- pivots and moving many at once -------------------------------------------

TEST_CASE("a pivot is a handle that PivotTo places and a part's offset moves", "[scene][part]") {
	Store store("pivot_test");

	// Identity means the centre, so a part nobody gave a pivot behaves as if
	// pivots did not exist, and PivotTo with no offset is a plain move.
	const Entity plain = MakeInstance(store, "Part", "Plain");
	REQUIRE(Write(store, plain, "Position", Vector3{3.0f, 4.0f, 5.0f}));
	CHECK(engine::scene::PivotOf(store, plain).Position == Vector3{3.0f, 4.0f, 5.0f});
	REQUIRE(engine::scene::PivotTo(store, plain, CFrame(Vector3(7.0f, 0.0f, -3.0f))));
	CHECK(Read<Vector3>(store, plain, "Position") == Vector3{7.0f, 0.0f, -3.0f});

	// A door's hinge: the offset moves the handle and not the part.
	const Entity door = MakeInstance(store, "Part", "Door");
	REQUIRE(Write(store, door, "PivotOffset", CFrame(Vector3(-2.0f, 0.0f, 0.0f))));
	CHECK(engine::scene::PivotOf(store, door).Position.X == Catch::Approx(-2.0f));
	CHECK(Read<Vector3>(store, door, "Position").X == Catch::Approx(0.0f));

	// PivotTo places the handle on the target, so the part lands at
	// `target * Offset` inverted rather than on the target itself.
	REQUIRE(engine::scene::PivotTo(store, door, CFrame(Vector3(10.0f, 1.0f, 0.0f))));
	CHECK(engine::scene::PivotOf(store, door).Position.X == Catch::Approx(10.0f));
	CHECK(engine::scene::PivotOf(store, door).Position.Y == Catch::Approx(1.0f));
	CHECK(Read<Vector3>(store, door, "Position").X == Catch::Approx(12.0f));

	// A model carries what is inside it, however deep, turning about its handle.
	const Entity model = MakeInstance(store, "Model", "Model");
	REQUIRE(Write(store, model, "Position", Vector3{1.0f, 0.0f, 0.0f}));
	const Entity group = MakeInstance(store, "Folder", "Group");
	REQUIRE(store.SetParent(group, model));
	const Entity inside = MakeInstance(store, "Part", "Inside");
	REQUIRE(store.SetParent(inside, group));
	REQUIRE(Write(store, inside, "Position", Vector3{3.0f, 0.0f, 0.0f}));
	REQUIRE(
		engine::scene::PivotTo(
			store,
			model,
			CFrame(Vector3(0.0f, 5.0f, 0.0f)) * CFrame::FromAxisAngle({0.0f, 1.0f, 0.0f}, 3.14159265f)
		)
	);
	CHECK(Read<Vector3>(store, inside, "Position").X == Catch::Approx(-2.0f));
	CHECK(Read<Vector3>(store, inside, "Position").Y == Catch::Approx(5.0f));

	// A Folder is not a PVInstance: it answers the identity rather than
	// raising, so a script can ask any instance, and has nothing to move.
	const Entity folder = MakeInstance(store, "Instance", "Folder");
	CHECK(engine::scene::PivotOf(store, folder).Position == Vector3(0.0f, 0.0f, 0.0f));
	CHECK_FALSE(engine::scene::PivotTo(store, folder, CFrame(Vector3(5.0f, 0.0f, 0.0f))));
}

TEST_CASE("a cut puts all that is held together elsewhere with no way between", "[scene][part][cut]") {
	using engine::scene::Bone;
	using engine::scene::PlacementCut;
	using engine::scene::PreviousTransform;
	using engine::scene::WeldConstraint;

	// A ship with a hull and a rigged pilot. Outside it a crate is welded to the hull,
	// a lamp to the crate, a hat hangs off the pilot, and a dock that is anchored is
	// welded too.
	Store store("cut_test");
	const auto part = [&](std::string_view name, const Vector3 &at, bool anchored) {
		const Entity made = MakeInstance(store, "Part", name);
		REQUIRE(Write(store, made, "Anchored", anchored));
		REQUIRE(Write(store, made, "Position", at));
		return made;
	};
	const Entity ship = MakeInstance(store, "Model", "Ship");
	const Entity deck = MakeInstance(store, "Folder", "Deck");
	REQUIRE(store.SetParent(deck, ship));
	const Entity hull = part("Hull", {0, 0, 0}, true), pilot = part("Pilot", {1, 0, 0}, true);
	REQUIRE(store.SetParent(hull, deck));
	REQUIRE(store.SetParent(pilot, deck));
	const Entity crate = part("Crate", {0, 2, 0}, false), lamp = part("Lamp", {0, 3, 0}, false);
	const Entity hat = part("Hat", {1, 1, 0}, true), dock = part("Dock", {0, -2, 0}, true);
	const Entity loose = part("Loose", {5, 0, 0}, false);
	store.Set(MakeInstance(store, "WeldConstraint", "Lashing"), WeldConstraint{crate, hull});
	store.Set(MakeInstance(store, "WeldConstraint", "Mooring"), WeldConstraint{hull, dock});
	engine::scene::JointInstance weld;
	weld.Part0 = lamp, weld.Part1 = crate;
	store.Set(MakeInstance(store, "Weld", "Hook"), weld);
	engine::scene::CharacterLimb worn;
	worn.Root = pilot;
	store.Set(hat, worn);
	store.Set(pilot, engine::scene::Skeleton{Name("cut_test.Pilot"), 1, {}});
	const Entity head = store.CreateInstance(engine::scene::BoneClass(), "Head");
	REQUIRE(store.SetParent(head, pilot));
	Bone neck;
	neck.Rest = CFrame(Vector3(0, 1, 0));
	neck.Joint = 0;
	store.Set(head, neck);
	(void)engine::scene::ResolveBones(store);

	const Vector3 speed{3, 0, 0};
	REQUIRE(store.Has<Motion>(crate));
	store.GetMutable<Motion>(crate)->Linear = speed;

	const auto placed = [&](Entity entity, const Vector3 &at) {
		INFO(store.InstanceNameOf(entity).Text());
		CHECK((store.Get<Transform>(entity)->Frame.Position - at).Magnitude() < 1e-4f);
		CHECK((store.Get<PreviousTransform>(entity)->Frame.Position - at).Magnitude() < 1e-4f);
	};
	const auto cuts = [&](Entity entity) {
		const auto *row = store.Get<PlacementCut>(entity);
		return row == nullptr ? 0u : row->Count;
	};

	// A hundred metres off and a quarter turn, so +X becomes -Z.
	const CFrame there = CFrame(Vector3(100, 0, 0)) * CFrame::FromAxisAngle({0.0f, 1.0f, 0.0f}, 1.57079633f);
	REQUIRE(engine::scene::CutTo(store, ship, there));
	placed(hull, {100, 0, 0});
	placed(pilot, {100, 0, -1});
	placed(crate, {100, 2, 0});
	placed(lamp, {100, 3, 0});
	placed(hat, {100, 1, -1});
	for (const Entity moved : {hull, pilot, crate, lamp, hat})
		CHECK(cuts(moved) == 1);
	CHECK(store.Get<Motion>(crate)->Linear == speed);
	(void)engine::scene::ResolveBones(store);
	CHECK((store.Get<Bone>(head)->WorldFrame.Position - Vector3(100, 1, -1)).Magnitude() < 1e-4f);

	// What is anchored or not held stays, and still has its own way to go.
	CHECK(store.Get<Transform>(dock)->Frame.Position == Vector3(0, -2, 0));
	CHECK(store.Get<Transform>(loose)->Frame.Position == Vector3(5, 0, 0));
	CHECK(cuts(dock) + cuts(loose) == 0);

	// One anchored part on its own, by its handle, and once more to where it is.
	REQUIRE(Write(store, dock, "PivotOffset", CFrame(Vector3(-2, 0, 0))));
	REQUIRE(engine::scene::CutTo(store, dock, CFrame(Vector3(0, 0, 50))));
	placed(dock, {2, 0, 50});
	REQUIRE(engine::scene::CutTo(store, dock, CFrame(Vector3(0, 0, 50))));
	placed(dock, {2, 0, 50});
	CHECK(cuts(dock) == 2);
	// The hull it is welded to is anchored as well.
	placed(hull, {100, 0, 0});

	// A pose that is none, and something with no place, change nothing.
	CHECK_FALSE(engine::scene::CutTo(store, dock, CFrame(Vector3(std::nanf(""), 0, 0))));
	CHECK_FALSE(engine::scene::CutTo(store, dock, CFrame({0, 0, 0}, glm::quat(2, 0, 0, 0))));
	CHECK_FALSE(engine::scene::CutTo(store, MakeInstance(store, "Instance", "Nowhere"), there));
	placed(dock, {2, 0, 50});
	CHECK(cuts(dock) == 2);
}

TEST_CASE("BulkMoveTo and BulkPivotTo leave the world a per-part write would leave", "[scene][part]") {
	Store store("bulk_move");
	// Observed before the rows exist, as change bits belong to the table.
	store.Observe<Transform>();

	const Entity singly = MakeInstance(store, "Part", "Singly");
	const Entity first = MakeInstance(store, "Part", "First");
	const Entity second = MakeInstance(store, "Part", "Second");
	const Entity folder = MakeInstance(store, "Instance", "Folder");
	store.ClearChanges();

	REQUIRE(Write(store, singly, "CFrame", CFrame(Vector3(1.0f, 0.0f, 0.0f))));

	// A batch is a cheaper boundary, not a cheaper write: each moved row is in
	// the changed set, which `physics::SyncBroadphase` reads to re-index a
	// static collider. A Folder in a script-built list is skipped and the
	// count says so.
	{
		const std::array<Entity, 3> instances{folder, first, second};
		const std::array<CFrame, 3> frames{
			CFrame(Vector3(9.0f, 0.0f, 0.0f)),
			CFrame(Vector3(1.0f, 0.0f, 0.0f)),
			CFrame(Vector3(2.0f, 0.0f, 0.0f))
		};
		CHECK(engine::scene::BulkMoveTo(store, instances, frames) == 2);
	}
	CHECK(Read<Vector3>(store, first, "Position") == Read<Vector3>(store, singly, "Position"));
	CHECK(Read<Vector3>(store, second, "Position").X == 2.0f);
	size_t marked = 0;
	store.EachChanged<Transform>([&](Entity, const Transform &) { marked++; });
	CHECK(marked == 3);

	// The C++ contract moves as many as the shorter list names; a script that
	// built two tables of different lengths is told so in `script` instead.
	{
		const std::array<Entity, 2> instances{first, second};
		const std::array<CFrame, 1> frames{CFrame(Vector3(5.0f, 0.0f, 0.0f))};
		CHECK(engine::scene::BulkMoveTo(store, instances, frames) == 1);
	}
	CHECK(Read<Vector3>(store, first, "Position").X == 5.0f);
	CHECK(Read<Vector3>(store, second, "Position").X == 2.0f);

	// BulkPivotTo is PivotTo over a list, so each part's offset counts.
	REQUIRE(Write(store, first, "PivotOffset", CFrame(Vector3(-2.0f, 0.0f, 0.0f))));
	{
		const std::array<Entity, 2> instances{first, second};
		const std::array<CFrame, 2> targets{
			CFrame(Vector3(10.0f, 0.0f, 0.0f)), CFrame(Vector3(10.0f, 0.0f, 0.0f))
		};
		CHECK(engine::scene::BulkPivotTo(store, instances, targets) == 2);
	}
	CHECK(engine::scene::PivotOf(store, first).Position.X == Catch::Approx(10.0f));
	CHECK(Read<Vector3>(store, first, "Position").X == Catch::Approx(12.0f));
	CHECK(Read<Vector3>(store, second, "Position").X == Catch::Approx(10.0f));
}

// --- what a part is made of ---------------------------------------------------

TEST_CASE("a part weighs its density times its volume, when it has one", "[scene][part]") {
	using engine::scene::MassOf;
	using engine::scene::PhysicsProperties;
	using engine::scene::VolumeOf;

	// Half-extents, as every other consumer of `Collider::Extent` reads them.
	Collider box;
	box.Shape = ShapeKind::Box;
	box.Extent = Vector3{1.0f, 0.5f, 2.0f};
	CHECK(VolumeOf(box) == Catch::Approx(8.0f));

	Collider sphere;
	sphere.Shape = ShapeKind::Sphere;
	sphere.Extent = Vector3{2.0f, 2.0f, 2.0f};
	CHECK(VolumeOf(sphere) == Catch::Approx(33.5103f).epsilon(0.001));

	Collider cylinder;
	cylinder.Shape = ShapeKind::Cylinder;
	cylinder.Extent = Vector3{1.0f, 3.0f, 1.0f};
	CHECK(VolumeOf(cylinder) == Catch::Approx(18.8496f).epsilon(0.001));

	// Without the flag the authored mass stands, which is what makes the
	// component free to be on every part.
	RigidBody body;
	body.Mass = 3.0f;
	PhysicsProperties properties;
	CHECK(MassOf(box, body, nullptr) == Catch::Approx(3.0f));
	CHECK(MassOf(box, body, &properties) == Catch::Approx(3.0f));

	properties.Custom = true;
	properties.Density = 2.0f;
	CHECK(MassOf(box, body, &properties) == Catch::Approx(16.0f));

	// Resizing changes what it weighs, which is why this is density and not
	// mass.
	box.Extent = Vector3{2.0f, 0.5f, 2.0f};
	CHECK(MassOf(box, body, &properties) == Catch::Approx(32.0f));

	// No volume or no density keeps the authored mass: a zero mass is what the
	// solver reads as immovable.
	Collider flat = box;
	flat.Extent = Vector3{0.0f, 0.5f, 2.0f};
	CHECK(MassOf(flat, body, &properties) == Catch::Approx(3.0f));
	properties.Density = 0.0f;
	CHECK(MassOf(box, body, &properties) == Catch::Approx(3.0f));
}

TEST_CASE("the physical properties are on every part and readable by name", "[scene][part]") {
	using engine::scene::PhysicsProperties;

	Store store("physical_test");
	const Entity part = MakeInstance(store, "Part", "Crate");

	// On the class, so a properties panel can show the rows on any part.
	REQUIRE(store.Get<PhysicsProperties>(part) != nullptr);
	CHECK_FALSE(Read<bool>(store, part, "CustomPhysicalProperties"));

	REQUIRE(Write(store, part, "CustomPhysicalProperties", true));
	REQUIRE(Write(store, part, "Density", 4.0f));
	REQUIRE(Write(store, part, "Friction", 0.9f));
	REQUIRE(Write(store, part, "Elasticity", 0.25f));

	const PhysicsProperties *stored = store.Get<PhysicsProperties>(part);
	REQUIRE(stored != nullptr);
	CHECK(stored->Custom);
	CHECK(stored->Density == Catch::Approx(4.0f));
	CHECK(stored->Friction == Catch::Approx(0.9f));
	CHECK(stored->Elasticity == Catch::Approx(0.25f));

	// A part made by `Instance.new` is anchored, so it weighs nothing until it
	// is unanchored, which is also what a script does.
	CHECK(Read<float>(store, part, "Mass") == Catch::Approx(0.0f));
	REQUIRE(Write(store, part, "Anchored", false));

	// Mass is read-only: writing it would mean choosing whether density or
	// size moves. A default part is one cubic metre, so four is its density.
	CHECK(Read<float>(store, part, "Mass") == Catch::Approx(4.0f));
	CHECK_FALSE(Write(store, part, "Mass", 99.0f));
}

TEST_CASE("light classes expose only controls their render path consumes", "[scene][part]") {
	RegisterSceneClasses();
	Store store("part_test.light_surface");

	const auto has = [&](std::string_view className, std::string_view propertyName) {
		const Entity light = store.CreateInstance(Classes::Find(Name(className)), className);
		for (const auto &property : store.PropertiesOf(light)) {
			if (property.Name == Name(propertyName)) {
				return true;
			}
		}
		return false;
	};

	// Point shadows use six depth views; points still have no cone or face.
	CHECK(has("PointLight", "Shadows"));
	CHECK_FALSE(has("PointLight", "Angle"));
	CHECK_FALSE(has("PointLight", "Face"));

	CHECK(has("SpotLight", "Angle"));
	CHECK(has("SpotLight", "Face"));
	CHECK(has("SurfaceLight", "Angle"));
	CHECK(has("SurfaceLight", "Face"));
	CHECK(has("PointLight", "Brightness"));
}

// A script that restates a part's look every frame must not send it, file it
// again or have it drawn anew.
TEST_CASE("a property write of the value already there marks nothing", "[scene][part]") {
	RegisterSceneClasses();
	Store store("scene_test.part.equal");
	const Entity part = MakePart(store, PartDesc{});
	store.Observe<Visual>();
	store.Observe<Bounds>();
	store.Observe<Collider>();
	store.Observe<Transform>();
	const auto writes = [&store] {
		return std::array{
			store.ComponentChangeVersion<Visual>(),
			store.ComponentChangeVersion<Bounds>(),
			store.ComponentChangeVersion<Collider>(),
			store.ComponentChangeVersion<Transform>()
		};
	};
	const auto write = [&](std::string_view name, const auto &value) {
		const auto before = writes();
		REQUIRE(store.SetProperty(part, Name(name), &value, sizeof(value)));
		return writes() != before;
	};
	const engine::core::Color3 red(1.0f, 0.0f, 0.0f);
	const Vector3 size(3.0f, 2.0f, 1.0f);
	CHECK(write("Color", red));
	CHECK_FALSE(write("Color", red));
	CHECK(write("Size", size));
	CHECK_FALSE(write("Size", size));
	const CFrame place(Vector3(1.0f, 2.0f, 3.0f));
	CHECK(write("CFrame", place));
	CHECK_FALSE(write("CFrame", place));
	CHECK_FALSE(write("Position", place.Position));
	CHECK(write("Position", size));
	CHECK(store.Get<Transform>(part)->Frame.Position == size);
	CHECK(write("CanCollide", false));
	CHECK_FALSE(write("CanCollide", false));
	CHECK(write("CanCollide", true));
	CHECK(write("Transparency", 0.5f));
	CHECK_FALSE(write("Transparency", 0.5f));
	CHECK(write("CastShadow", false));
	CHECK_FALSE(write("CastShadow", false));
	CHECK(write("Visible", false));
	CHECK_FALSE(write("Visible", false));

	CHECK(store.Get<Bounds>(part)->HalfExtent == size * 0.5f);
	CHECK(store.Get<Collider>(part)->Extent == size * 0.5f);
	// The two halves of a size can disagree, and a restated size mends that.
	store.GetMutable<Collider>(part)->Extent = Vector3(9.0f, 9.0f, 9.0f);
	CHECK(write("Size", size));
	CHECK(store.Get<Collider>(part)->Extent == size * 0.5f);
}
