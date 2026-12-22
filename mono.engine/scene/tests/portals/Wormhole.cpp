#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <vector>

TEST_SUITE_ID("engine.scene.wormhole")

namespace {
	using engine::core::ByteReader;
	using engine::core::ByteWriter;
	using engine::core::CFrame;
	using engine::core::Name;
	using engine::core::Vector3;
	using engine::ecs::Classes;
	using engine::ecs::Components;
	using engine::ecs::Entity;
	using engine::ecs::Store;
	using engine::scene::Transform;
	using engine::scene::Wormhole;
	using engine::scene::WormholeShape;
	using engine::scene::WormholeState;

	Entity Mouth(Store &store, Vector3 position) {
		const Entity mouth = store.CreateInstance(Classes::Find(Name("Wormhole")), "Mouth");
		store.Set(mouth, Transform{.Frame = CFrame{position}});
		return mouth;
	}

	bool SetDestination(Store &store, Entity mouth, Entity target) {
		return store.SetProperty(mouth, Name("Destination"), &target, sizeof(target));
	}
}

TEST_CASE("wormhole pairs resolve once, from the mouth that names the other", "[scene][wormhole]") {
	engine::scene::RegisterSceneClasses();
	Store store("wormhole.resolve");
	const Entity a = Mouth(store, {0, 0, 0});
	const Entity b = Mouth(store, {50, 0, 0});
	const Entity lonely = Mouth(store, {-50, 0, 0});
	REQUIRE(SetDestination(store, a, b));
	REQUIRE(SetDestination(store, b, a));
	store.GetMutable<Wormhole>(a)->Shape = WormholeShape::Torus;
	store.GetMutable<Wormhole>(a)->Depth = 0.3f;

	std::array<WormholeState, engine::scene::MAX_SCENE_WORMHOLES> resolved;
	REQUIRE(engine::scene::ResolveWormholes(store, resolved) == 1);
	const bool aFirst = a.Id < b.Id;
	CHECK(resolved[0].EntityA == (aFirst ? a.Id : b.Id));
	CHECK(resolved[0].EntityB == (aFirst ? b.Id : a.Id));
	CHECK(resolved[0].FrameB.Position == (aFirst ? Vector3{50, 0, 0} : Vector3{0, 0, 0}));
	if (aFirst) {
		CHECK(resolved[0].Shape == WormholeShape::Torus);
		CHECK(resolved[0].Depth == 0.3f);
	}

	// A mouth already in a pair cannot be claimed again, and a disabled end
	// takes the whole pair out.
	REQUIRE(SetDestination(store, lonely, a));
	CHECK(engine::scene::ResolveWormholes(store, resolved) == 1);
	store.GetMutable<Wormhole>(b)->Enabled = false;
	REQUIRE(engine::scene::ResolveWormholes(store, resolved) == 1);
	CHECK(resolved[0].EntityA == lonely.Id);
	CHECK(resolved[0].EntityB == a.Id);

	// The lighting snapshot carries the same pairs.
	CHECK(engine::scene::LightingOf(store).WormholeCount == 1);
}

TEST_CASE("wormhole properties refuse what the march cannot walk", "[scene][wormhole]") {
	engine::scene::RegisterSceneClasses();
	Store store("wormhole.properties");
	const Entity a = Mouth(store, {0, 0, 0});
	const Entity b = Mouth(store, {10, 0, 0});
	const Entity part = store.CreateInstance(engine::scene::PartClass(), "Part");

	CHECK_FALSE(SetDestination(store, a, a));
	CHECK_FALSE(SetDestination(store, a, part));
	CHECK(SetDestination(store, a, b));
	CHECK(SetDestination(store, a, engine::ecs::NULL_ENTITY));

	const Vector3 flat{1, 0, 1};
	CHECK_FALSE(store.SetProperty(a, Name("Size"), &flat, sizeof(flat)));
	const Vector3 box{2, 1, 0.05f};
	CHECK(store.SetProperty(a, Name("Size"), &box, sizeof(box)));
	CHECK(store.Get<Wormhole>(a)->Size == box);

	const Name prism("Prism");
	CHECK(store.SetProperty(a, Name("Shape"), &prism, sizeof(prism)));
	CHECK(store.Get<Wormhole>(a)->Shape == WormholeShape::Prism);
	const Name hexagon("Hexagon");
	CHECK_FALSE(store.SetProperty(a, Name("Shape"), &hexagon, sizeof(hexagon)));

	const float squash = 100.0f;
	CHECK(store.SetProperty(a, Name("Squash"), &squash, sizeof(squash)));
	CHECK(store.Get<Wormhole>(a)->Squash == 3.0f);
}

TEST_CASE("resolved wormholes carry the effective values, never the broken ones", "[scene][wormhole]") {
	engine::scene::RegisterSceneClasses();
	Store store("wormhole.effective");
	const Entity a = Mouth(store, {0, 8, 0});
	const Entity b = Mouth(store, {400, 8, 0});
	REQUIRE(SetDestination(store, a, b));
	// The Studio numbers that showed a lens smaller than its distortion: a disc
	// with a lens radius under its own size and softness near its depth.
	Wormhole &mouth = *store.GetMutable<Wormhole>(a);
	mouth.Shape = WormholeShape::Disc;
	mouth.Size = {1, 1, 1};
	mouth.Depth = 1.03f;
	mouth.Squash = 0.63f;
	mouth.Softness = 0.905f;
	mouth.LensRadius = 0.785f;
	std::array<WormholeState, engine::scene::MAX_SCENE_WORMHOLES> resolved;
	REQUIRE(engine::scene::ResolveWormholes(store, resolved) == 1);
	const WormholeState &pair = resolved[0];
	// Depth stands whatever the size. Disc bound 2, so softness caps at a quarter
	// of it, and the lens at least 1.1 bounding radii (bound 2 + 0.5 = 2.5).
	CHECK(pair.Depth == 1.03f);
	CHECK(pair.Softness == 0.5f);
	CHECK(pair.LensRadius >= 1.1f * 2.5f - 1e-4f);

	// Zero softness is the hardest allowed edge, not a crease; zero lens is automatic.
	mouth.Softness = 0.0f;
	mouth.LensRadius = 0.0f;
	REQUIRE(engine::scene::ResolveWormholes(store, resolved) == 1);
	CHECK(resolved[0].Softness > 0.0f);
	CHECK(resolved[0].LensRadius > 0.0f);
	CHECK(resolved[0].LensRadius < 2.0f * (2.0f + resolved[0].Softness));
}

TEST_CASE("wormhole properties refuse NaN and clamp infinity at the boundary", "[scene][wormhole]") {
	engine::scene::RegisterSceneClasses();
	Store store("wormhole.extremes");
	const Entity a = Mouth(store, {0, 0, 0});
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float infinite = std::numeric_limits<float>::infinity();
	for (const char *name : {"Depth", "Squash", "Softness", "LensRadius"}) {
		CHECK_FALSE(store.SetProperty(a, Name(name), &nan, sizeof(nan)));
		CHECK(store.SetProperty(a, Name(name), &infinite, sizeof(infinite)));
	}
	const Wormhole &mouth = *store.Get<Wormhole>(a);
	CHECK(mouth.Depth == 100000.0f);
	CHECK(mouth.Squash == 3.0f);
	CHECK(mouth.LensRadius == 1000000.0f);
	for (const Vector3 size :
		 {Vector3{nan, 1, 1}, Vector3{1, infinite, 1}, Vector3{1, 1, 1e9f}, Vector3{-1, 1, 1}})
		CHECK_FALSE(store.SetProperty(a, Name("Size"), &size, sizeof(size)));
	const float negative = -5.0f;
	CHECK(store.SetProperty(a, Name("Depth"), &negative, sizeof(negative)));
	CHECK(store.Get<Wormhole>(a)->Depth == 0.0f);
}

TEST_CASE("wormhole rows round trip and invalid rows are refused", "[scene][wormhole]") {
	engine::scene::RegisterSceneClasses();
	const auto &type = Components::Describe(Components::Of<Wormhole>());
	REQUIRE(type.Write != nullptr);
	REQUIRE(type.Read != nullptr);

	Wormhole mouth{
		.Destination = Entity{42},
		.DestinationWorld = Name("far"),
		.Size = {1.5f, 2.0f, 0.1f},
		.Depth = 0.25f,
		.Squash = 0.6f,
		.Softness = 0.05f,
		.LensRadius = 9.0f,
		.Shape = WormholeShape::Box,
		.Enabled = false,
	};
	ByteWriter writer;
	type.Write(writer, &mouth, 1);
	Wormhole decoded;
	ByteReader reader(writer.Bytes());
	type.Read(reader, &decoded, 1);
	REQUIRE_FALSE(reader.Failed());
	CHECK(decoded.Destination == Entity{42});
	CHECK(decoded.DestinationWorld == Name("far"));
	CHECK(decoded.Size == mouth.Size);
	CHECK(decoded.Depth == mouth.Depth);
	CHECK(decoded.Squash == mouth.Squash);
	CHECK(decoded.Softness == mouth.Softness);
	CHECK(decoded.LensRadius == mouth.LensRadius);
	CHECK(decoded.Shape == WormholeShape::Box);
	CHECK_FALSE(decoded.Enabled);

	for (const auto corrupt :
		 {+[](Wormhole &row) { row.Depth = std::numeric_limits<float>::quiet_NaN(); },
		  +[](Wormhole &row) { row.Squash = 0.0f; },
		  +[](Wormhole &row) { row.Size.Y = -1.0f; },
		  +[](Wormhole &row) { row.Shape = static_cast<WormholeShape>(9); }}) {
		Wormhole bad = mouth;
		corrupt(bad);
		ByteWriter badWriter;
		type.Write(badWriter, &bad, 1);
		ByteReader badReader(badWriter.Bytes());
		Wormhole ignored;
		type.Read(badReader, &ignored, 1);
		CHECK(badReader.Failed());
	}
}

TEST_CASE(
	"a cross-world pair marks its stand-in remote and takes its throat from the real mouth",
	"[scene][wormhole]"
) {
	engine::scene::RegisterSceneClasses();
	Store store("wormhole.remote");
	const Entity standIn = Mouth(store, {50, 0, 0});
	const Entity real = Mouth(store, {0, 0, 0});
	REQUIRE(SetDestination(store, real, standIn));
	REQUIRE(SetDestination(store, standIn, real));
	store.GetMutable<Wormhole>(real)->DestinationWorld = Name("far");
	store.GetMutable<Wormhole>(real)->Depth = 0.2f;
	store.GetMutable<Wormhole>(standIn)->Depth = 0.4f;

	std::array<WormholeState, engine::scene::MAX_SCENE_WORMHOLES> resolved;
	REQUIRE(engine::scene::ResolveWormholes(store, resolved) == 1);
	// The stand-in has the lower id, so it is side A, and A is the remote side.
	CHECK(resolved[0].EntityA == standIn.Id);
	CHECK(resolved[0].RemoteSide == 0);
	CHECK(resolved[0].RemoteWorld == Name("far"));
	CHECK(resolved[0].Depth == 0.2f);

	std::vector<engine::scene::WormholeRoute> routes;
	engine::scene::GatherWormholeRoutes(store, routes);
	REQUIRE(routes.size() == 1);
	CHECK(routes[0].Mouth == real);
	CHECK(routes[0].StandIn == standIn);
	CHECK(routes[0].Reach == resolved[0].LensRadius);

	// An eye away beyond the stand-in hears this world from the real mouth.
	const Vector3 eye{52, 1, 2};
	CHECK((engine::scene::EarOf(store, eye) - eye).Magnitude() == 0.0f);
	store.SetResource(engine::scene::EyeWorld{standIn, Name("far")});
	CHECK(engine::scene::EarOf(store, eye).Magnitude() == 0.0f);
	store.RemoveResource<engine::scene::EyeWorld>();

	// Two real mouths naming worlds is not a pair.
	store.GetMutable<Wormhole>(standIn)->DestinationWorld = Name("other");
	CHECK(engine::scene::ResolveWormholes(store, resolved) == 0);
}

TEST_CASE(
	"a carried rider continues on the far pair at the same place, either side order", "[scene][wormhole]"
) {
	using engine::scene::WormholeCarry;
	using engine::scene::WormholeRider;
	engine::scene::RegisterSceneClasses();
	// Near: real mouth A at the origin, stand-in B where far's mouth is.
	Store near("wormhole.near");
	const Entity nearReal = Mouth(near, {0, 0, 0});
	const Entity nearStandIn = Mouth(near, {100, 0, 0});
	REQUIRE(SetDestination(near, nearReal, nearStandIn));
	near.GetMutable<Wormhole>(nearReal)->DestinationWorld = Name("far");
	near.GetMutable<Wormhole>(nearReal)->Shape = WormholeShape::Disc;
	near.GetMutable<Wormhole>(nearReal)->Size = {0.6f, 0.6f, 0.03f};

	const Entity body = near.Create();
	near.Set(body, Transform{.Frame = CFrame{Vector3{0, 0, 0}}});
	WormholeRider rider;
	rider.MouthA = nearReal;
	rider.MouthB = nearStandIn;
	const double position[4] = {0.1, 0.05, 0.02, 0.04};
	const double direction[4] = {0.0, 0.6, 0.0, 0.8};
	std::copy(std::begin(position), std::end(position), rider.Position);
	std::copy(std::begin(direction), std::end(direction), rider.Direction);
	rider.Speed = 3.0;
	rider.Shape = WormholeShape::Disc;
	rider.Size = {0.6f, 0.6f, 0.03f};
	rider.AuthoritySide = 1;
	near.Set(body, rider);

	WormholeCarry carry;
	REQUIRE(engine::scene::CaptureWormholeCarry(near, body, carry));
	ByteWriter writer;
	engine::scene::WriteWormholeCarry(writer, carry);
	ByteReader reader(writer.Bytes());
	WormholeCarry decoded;
	REQUIRE(engine::scene::ReadWormholeCarry(reader, decoded));
	CHECK(reader.AtEnd());
	CHECK(decoded.Position[3] == carry.Position[3]);

	for (const bool standInFirst : {false, true}) {
		INFO("stand-in first " << standInFirst);
		Store far("wormhole.far");
		const Entity first = Mouth(far, standInFirst ? Vector3{0, 0, 0} : Vector3{100, 0, 0});
		const Entity second = Mouth(far, standInFirst ? Vector3{100, 0, 0} : Vector3{0, 0, 0});
		const Entity farReal = standInFirst ? second : first;
		const Entity farStandIn = standInFirst ? first : second;
		REQUIRE(SetDestination(far, farReal, farStandIn));
		if (standInFirst) REQUIRE(SetDestination(far, farStandIn, farReal));
		far.GetMutable<Wormhole>(farReal)->DestinationWorld = Name("near");
		far.GetMutable<Wormhole>(farReal)->Shape = WormholeShape::Disc;
		far.GetMutable<Wormhole>(farReal)->Size = {0.6f, 0.6f, 0.03f};
		const Entity arrived = far.Create();
		far.Set(arrived, Transform{});
		REQUIRE(engine::scene::AdmitWormholeCarry(far, arrived, decoded, Name("near")));
		const auto *landed = far.Get<WormholeRider>(arrived);
		REQUIRE(landed != nullptr);
		// The same point of the same surface: equal |w|, and authority on far's real side.
		CHECK(std::abs(landed->Position[3]) == std::abs(position[3]));
		const uint8_t farRealSide = landed->MouthA == farReal ? 0 : 1;
		CHECK(landed->AuthoritySide == farRealSide);
		CHECK(far.Has<engine::scene::WormholeRiding>(arrived));
		// Shared frame: the body is drawn where near drew it through the stand-in.
		CHECK(
			(far.Get<Transform>(arrived)->Frame.Position - Vector3{100.1f, 0.05f, -0.02f}).Magnitude() < 1e-4f
		);

		// Carried back, side 0 is far's real mouth: the disc's side swap
		// (z and w negated) of what near sent, whichever order far used.
		WormholeCarry again;
		REQUIRE(engine::scene::CaptureWormholeCarry(far, arrived, again));
		const double swapped[4] = {
			decoded.Position[0], decoded.Position[1], -decoded.Position[2], -decoded.Position[3]
		};
		for (size_t index = 0; index < 4; ++index)
			CHECK(again.Position[index] == swapped[index]);
	}

	// No pair to the source world: refused, body untouched.
	Store lonely("wormhole.lonely");
	const Entity nobody = lonely.Create();
	CHECK_FALSE(engine::scene::AdmitWormholeCarry(lonely, nobody, decoded, Name("near")));
	CHECK_FALSE(lonely.Has<WormholeRider>(nobody));
}
