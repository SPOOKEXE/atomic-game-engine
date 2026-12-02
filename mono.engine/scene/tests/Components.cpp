#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Enums.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/portals/PortalCrossing.hpp>
#include <engine/spatial/LayerMask.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <type_traits>

TEST_SUITE_ID("engine.scene.components")
TEST_TIER("fast")
// Collider's two layer fields are spatial::LayerMask, so both its size and its
// defaults move with that type.
TEST_DEPENDS("engine.spatial.layermask")

using engine::core::CFrame;
using engine::core::Color3;
using engine::core::Name;
using engine::core::Vector3;
using engine::scene::BodyIdentity;
using engine::scene::BodyIdentityAuthority;
using engine::scene::BodyKind;
using engine::scene::BoolValue;
using engine::scene::Bounds;
using engine::scene::Camera;
using engine::scene::CFrameValue;
using engine::scene::Collider;
using engine::scene::Color3Value;
using engine::scene::IntValue;
using engine::scene::MaterialRef;
using engine::scene::Motion;
using engine::scene::NormalId;
using engine::scene::NumberValue;
using engine::scene::ObjectValue;
using engine::scene::Portal;
using engine::scene::PortalCrossingState;
using engine::scene::PortalSeamPin;
using engine::scene::PreviousTransform;
using engine::scene::Rendered;
using engine::scene::RenderFeaturePolicy;
using engine::scene::RigidBody;
using engine::scene::ShapeKind;
using engine::scene::Surface;
using engine::scene::SurfaceCamera;
using engine::scene::SurfaceEffect;
using engine::scene::SurfaceLens;
using engine::scene::Transform;
using engine::scene::Vector3Value;
using engine::scene::Visual;
using engine::scene::WorldBounds;
using engine::spatial::LayerMask;

// The storage takes the memcpy path for a trivially copyable component - a
// whole column in one call instead of a call per row - and `replication` copies
// runs of adjacent changed rows the same way. A component that quietly stopped
// being trivially copyable would still work and would cost a function call per
// row on the engine's hottest path.
TEST_CASE("every component is trivially copyable", "[scene][components]") {
	CHECK(std::is_trivially_copyable_v<Transform>);
	CHECK(std::is_trivially_copyable_v<PreviousTransform>);
	CHECK(std::is_trivially_copyable_v<Bounds>);
	CHECK(std::is_trivially_copyable_v<Motion>);
	CHECK(std::is_trivially_copyable_v<RigidBody>);
	CHECK(std::is_trivially_copyable_v<Collider>);
	CHECK(std::is_trivially_copyable_v<Surface>);
	CHECK(std::is_trivially_copyable_v<Visual>);
	CHECK(std::is_trivially_copyable_v<Camera>);
	CHECK(std::is_trivially_copyable_v<Portal>);
	CHECK(std::is_trivially_copyable_v<BodyIdentity>);
	CHECK(std::is_trivially_copyable_v<BodyIdentityAuthority>);
	CHECK(std::is_trivially_copyable_v<PortalCrossingState>);
	CHECK(std::is_trivially_copyable_v<PortalSeamPin>);
	CHECK(std::is_trivially_copyable_v<SurfaceLens>);
	CHECK(std::is_trivially_copyable_v<BoolValue>);
	CHECK(std::is_trivially_copyable_v<CFrameValue>);
	CHECK(std::is_trivially_copyable_v<Color3Value>);
	CHECK(std::is_trivially_copyable_v<IntValue>);
	CHECK(std::is_trivially_copyable_v<NumberValue>);
	CHECK(std::is_trivially_copyable_v<ObjectValue>);
	CHECK(std::is_trivially_copyable_v<Vector3Value>);
}

// **The one that catches a real bug rather than a design opinion.** A
// trivially copyable component is serialised as its object representation,
// padding included, and padding is never initialised - so a hole here makes two
// runs of one scene produce different snapshot bytes, and `just determinism`
// reports it from `mono.server` with no clue which type is at fault.
//
// Every component's size is checked against the sum of its members, so a field
// added in the middle fails here instead.
TEST_CASE("no component carries unnamed padding", "[scene][components]") {
	CHECK(sizeof(Transform) == sizeof(CFrame));
	CHECK(sizeof(PreviousTransform) == sizeof(CFrame));
	CHECK(sizeof(Bounds) == sizeof(Vector3));
	CHECK(sizeof(Motion) == 2 * sizeof(Vector3));
	CHECK(sizeof(BodyIdentity) == 3 * sizeof(uint64_t));
	CHECK(sizeof(BodyIdentityAuthority) == 2 * sizeof(uint64_t));
	CHECK(
		sizeof(PortalSeamPin) == 2 * sizeof(engine::ecs::Entity) + 2 * sizeof(CFrame) + 3 * sizeof(Vector3) +
									 sizeof(Name) + sizeof(float) + sizeof(uint32_t) + sizeof(int16_t) +
									 2 * sizeof(bool) + sizeof(PortalSeamPin::Reserved)
	);
	CHECK(
		sizeof(PortalCrossingState) ==
		sizeof(PortalSeamPin) + 3 * sizeof(engine::ecs::Entity) + 3 * sizeof(uint64_t) + 2 * sizeof(int8_t) +
			sizeof(engine::scene::PortalCrossingPhase) + sizeof(PortalCrossingState::Reserved)
	);
	CHECK(sizeof(Surface) == sizeof(Name));
	CHECK(sizeof(Camera) == 7 * sizeof(float) + sizeof(RenderFeaturePolicy));
	// **`ImageTransparency` widened this one and the two bytes it needed came
	// out of the named padding**, which is the same trade `Visual` records
	// above: a float needs four-byte alignment, so it could not sit in the three
	// bytes after `Surface` - the struct grew - while `Face` is a byte-wide enum
	// and took one of them for nothing. Two are left.
	//
	// **`TagFilter` widened it again, by four**, and it could not have been
	// paid for out of those two: a `uint32_t` needs four-byte alignment and the
	// remaining padding is a tail after a pair of bytes. That is a real cost on
	// a component every mirror in a world carries, and it is worth it because
	// the alternative - a name resolved per instance per pass - is a lookup in
	// the draw loop rather than four bytes in a row that is already sixteen.
	//
	// **`Effect` widened nothing**, and that is the point of a named reserve: a
	// byte-wide addition to a component every mirror carries came out of the two
	// spare bytes rather than out of a fourth word. One was left after it.
	//
	// **`Surface` widening to sixteen bits at v0.17 took that last byte, and the
	// row did not grow.** The field moved up above `Effect` so its two-byte
	// alignment came from the member order rather than from a fourth word, which
	// is why the sum below is the same twenty it was. There is no `Reserved` any
	// more because there is no padding to name - `AuditComponents` in
	// `tests/Registration.cpp` is what proves that rather than this line, and it
	// is what fails if a byte-wide field is appended without paying for it.
	//
	// `DoubleSided` paid for its byte with a named three-byte reserve, so the
	// row is a whole word longer and still has no hole.
	CHECK(
		sizeof(SurfaceCamera) == 2 * sizeof(uint16_t) + 2 * sizeof(float) + sizeof(uint32_t) +
									 sizeof(int16_t) + sizeof(NormalId) + sizeof(SurfaceEffect) + sizeof(bool) +
									 3 * sizeof(uint8_t)
	);

	// **A portal is a handle, a world, two flags, a rim width and a reserve.** Which
	// part the hole leads to decides where the camera stands; which world decides
	// what it draws; and the activation byte decides whether either path runs.
	// An `Entity` is eight bytes and a `Name` is four. The rim starts at the next
	// four-byte boundary, and its trailing flags and reserve fill the final word.
	CHECK(
		sizeof(Portal) == sizeof(engine::ecs::Entity) + sizeof(Name) + sizeof(float) + 2 * sizeof(bool) + 6
	);
	CHECK(offsetof(Portal, Reserved) + sizeof(Portal::Reserved) == sizeof(Portal));
	CHECK(Portal{}.Enabled);

	// **Fourteen floats and a `CFrame`, and not one byte more.** A fitted
	// frustum is four extents, two distances and a plane, and the map the pane
	// was taken through rides with it - a portal's frustum is fitted to the
	// *mapped* source pane, so the transform that mapped it is part of the
	// answer rather than something to look up again. That map is a similarity
	// rather than a rigid motion, so it is a `CFrame`, the centre its scale is
	// taken about, and the scale: four floats past the ten the frustum needs.
	// All of them are four-byte aligned and so is a `CFrame`, so nothing here
	// opens a hole. A member of another width added here would, and a hole in a
	// component is uninitialised bytes in a snapshot.
	CHECK(sizeof(SurfaceLens) == 14 * sizeof(float) + sizeof(engine::core::CFrame));
	CHECK(offsetof(SurfaceLens, MappingScale) + sizeof(float) == sizeof(SurfaceLens));

	// A face is one byte, so a component can hold one without the row noticing.
	CHECK(sizeof(NormalId) == sizeof(uint8_t));

	// And so is an effect, which is what let it come out of the reserve.
	CHECK(sizeof(SurfaceEffect) == sizeof(uint8_t));

	CHECK(sizeof(RigidBody) == 3 * sizeof(float) + 2 * sizeof(Vector3) + sizeof(BodyKind) + 3);
	// **`Geometry` widened this by exactly its own four bytes at v0.17**, and
	// could not have been paid for out of the reserve: a `core::Name` needs
	// four-byte alignment and the reserve is a two-byte tail after a pair of
	// one-byte fields. Placed before `Shape` rather than after it, so the cost
	// is four and not eight.
	CHECK(
		sizeof(Collider) == sizeof(Vector3) + 2 * sizeof(LayerMask) + sizeof(Name) + sizeof(ShapeKind) +
								sizeof(bool) + sizeof(uint16_t)
	);
	// **Three fields added since v0.6, and only one of them widened the
	// struct.** `Transparency` is a float and needed four-byte alignment, so it
	// could not live in the three named bytes after `Visible` and the row got
	// wider. `Surface` is an `int16_t` since v0.17 and `CastShadow` is a `bool`, so each took
	// one of those bytes and cost nothing - which is what named padding is
	// *for*, and what this check is here to keep honest. One byte is left.
	//
	// **Two `Name`s, and both of the changes that got it there are v0.10's.**
	// `Material` came off - a material is content named by a `Material`
	// instance, not a word on every drawable, `scene/Materials.hpp` - and
	// `Fitted` went on, which records the mesh `Bounds` was last shaped to fit.
	//
	// **The second one is paid for on every part in the world**, including every
	// plain `Part` that will never name a mesh, and that is the honest cost of
	// keeping `engine::render::CollectInstances` a batched walk over fixed columns: the
	// same trade `SurfaceAppearance` makes one component over. Four bytes an
	// entity buys a fit rule with nothing to keep in step - see `Visual::Fitted`
	// for why a bool would have been cheaper and wrong.
	//
	// **Four bytes of room again, as of v0.12.** `Surface`, `CastShadow` and
	// `Locked` used the original three; the hole was then empty and the next
	// `bool` would have widened the row anyway, so it was widened once on
	// purpose. This line is what makes the *next* growth visible in a diff
	// rather than discovered in a profile.
	CHECK(
		sizeof(Visual) == sizeof(Color3) + 2 * sizeof(Name) + sizeof(RenderFeaturePolicy) + sizeof(float) +
							  sizeof(int16_t) + 3 * sizeof(bool) + sizeof(Visual::Reserved)
	);

	CHECK(sizeof(Rendered) == sizeof(uint8_t) + 3);

	// The named padding is the last thing in each, so a member appended after
	// it would reopen the hole silently.
	//
	// Written as `sizeof(T::Reserved)` rather than as a literal, because the
	// literal is the thing that goes stale: `Visual::Reserved` shrank from two
	// bytes to one when `CastShadow` moved into the hole, and a hand-written 2
	// here would have failed for a struct that was in fact still exactly
	// packed.
	CHECK(offsetof(RigidBody, Reserved) + sizeof(RigidBody::Reserved) == sizeof(RigidBody));
	CHECK(offsetof(Collider, TouchDisabled) + sizeof(Collider::TouchDisabled) == sizeof(Collider));
	CHECK(offsetof(Visual, Reserved) + sizeof(Visual::Reserved) == sizeof(Visual));
	CHECK(offsetof(Rendered, Reserved) + sizeof(Rendered::Reserved) == sizeof(Rendered));
	CHECK(sizeof(BoolValue) == sizeof(bool) + sizeof(BoolValue::Reserved));
	CHECK(offsetof(BoolValue, Reserved) + sizeof(BoolValue::Reserved) == sizeof(BoolValue));
}

TEST_CASE("a default transform is the identity at the origin", "[scene][components]") {
	// The prototype row a class copies from is default-constructed, so these
	// defaults are what `Instance.new` hands back before anything writes to it.
	const Transform transform;
	CHECK(transform.Frame.Position == Vector3::Zero);
	CHECK(transform.Frame.QuaternionW == 1.0f);

	const PreviousTransform previous;
	CHECK(previous.Frame.Position == Vector3::Zero);
}

TEST_CASE("a default body is dynamic and unit mass", "[scene][components]") {
	const RigidBody body;
	CHECK(body.Kind == BodyKind::Dynamic);
	CHECK(body.Mass == 1.0f);

	// **There is no `Sleeping` here and there must not be one.** Whether a
	// body is at rest is the solver's, held in `physics::PhysicsWorld` and
	// expressed to the ECS by the row losing its `Motion` - the archetype move
	// itself. A flag on this row would be that same state a second time, and
	// readable only by making the visit the move exists to avoid.
	STATIC_REQUIRE(sizeof(RigidBody) == 40);

	// Damping defaults to a vacuum rather than to a guess, so a scene that
	// wants drag has to say so and one that does not is not silently slowed.
	CHECK(body.LinearDamping == 0.0f);
	CHECK(body.AngularDamping == 0.0f);
	CHECK(body.AppliedForce == Vector3::Zero);
	CHECK(body.AppliedTorque == Vector3::Zero);
}

TEST_CASE("a default collider is a solid box on layer one", "[scene][components]") {
	const Collider collider;
	CHECK(collider.Shape == ShapeKind::Box);
	CHECK_FALSE(collider.Trigger);
	CHECK(collider.Layer == LayerMask::Only(0));

	// Everything by default: a collider that tested against nothing would look
	// exactly like a broken broad phase. `LayerMask` itself defaults to empty,
	// so this default is a decision made here rather than one inherited.
	CHECK(collider.Mask == LayerMask::All());
}

TEST_CASE("a default visual is a visible untinted default mesh", "[scene][components]") {
	const Visual visual;
	CHECK(visual.Visible);
	CHECK(visual.Tint.R == 1.0f);
	CHECK(visual.Tint.G == 1.0f);
	CHECK(visual.Tint.B == 1.0f);

	// Invalid rather than a name like "Cube": the consumer owns what its
	// default mesh is, and a name interned here would be a second place that
	// decides.
	CHECK_FALSE(visual.Mesh.IsValid());

	// **A `Visual` no longer carries a material at all**, which is the change
	// v0.10 made and this is where it is pinned. It used to default to
	// `Plastic` so a properties panel had something to show and a script had
	// something to compare against - both real problems with a seventeen-name
	// enum nothing sampled. A material is content now: a `Material` instance
	// under the part names one, and a part with none draws
	// `render::DefaultTexture`. See `scene/Materials.hpp`.
	//
	// **Nothing asserts the absence, and there is no way to.** A `requires`
	// expression naming a member of a concrete type is a hard error rather than
	// a substitution failure, so the check that "`Visual` has no `Material`" is
	// the compiler refusing every call site - which it does, loudly, and which is
	// what the rest of this change is. The test below is the positive half.
}

TEST_CASE("a material reference starts at none", "[scene][components]") {
	// **`None` and not `Plastic`, which is the whole shape of the change.** The
	// enum defaulted to a value the renderer could not act on; this defaults to
	// "nothing chosen yet", which is a state the renderer draws - the engine's
	// own white plastic - and a state an author can read as unfinished.
	const MaterialRef material;
	CHECK_FALSE(material.Asset.IsValid());
}

TEST_CASE("a default surface names nothing", "[scene][components]") {
	// Not "default", which would resolve against the SurfaceTable and give a
	// mistyped material name the same behaviour as a correct one.
	const Surface surface;
	CHECK_FALSE(surface.Material.IsValid());
}

TEST_CASE("bounds and half extents agree on halves", "[scene][components]") {
	// A unit cube is a half-extent of 0.5 on each axis, not 1.0. The default is
	// the place that convention is easiest to get backwards, and every world
	// AABB in the engine is derived from it.
	const Bounds bounds;
	CHECK(bounds.HalfExtent.X == 0.5f);
	CHECK(bounds.HalfExtent.Y == 0.5f);
	CHECK(bounds.HalfExtent.Z == 0.5f);
}

TEST_CASE("world bounds are a half extent, once per world", "[scene][components]") {
	// Half, not full: the containment test compares an absolute coordinate
	// against this radius directly.
	const WorldBounds bounds;
	CHECK(bounds.HalfExtent == 64.0f);
}
