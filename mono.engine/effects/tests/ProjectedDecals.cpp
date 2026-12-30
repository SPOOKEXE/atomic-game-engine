// Where projected decals and their stamps are, how long they last, which one goes
// when a limit is reached, and what reaches the renderer. What a decal does to a
// pixel is `engine.render.decals`.

#include "HostileRows.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.effects.decals")
TEST_DEPENDS("engine.scene.attachments")

using Catch::Approx;
using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Classes;
using engine::ecs::Components;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::effects::ClearDecalStamps;
using engine::effects::CollectDecals;
using engine::effects::DecalFrame;
using engine::effects::DecalInstance;
using engine::effects::DecalPool;
using engine::effects::DecalReceivers;
using engine::effects::ProjectedDecal;
using engine::effects::StampDecal;
using engine::effects::StepDecals;

namespace {
	struct World {
		Store Data{"decals"};

		World() {
			engine::effects::RegisterEffectClasses();
		}

		Entity Decal(const char *name = "Decal") {
			const Entity decal = Data.CreateInstance(Classes::Find(Name("ProjectedDecal")), name);
			REQUIRE(decal != NULL_ENTITY);
			return decal;
		}

		ProjectedDecal &Row(Entity decal) {
			return *Data.GetMutable<ProjectedDecal>(decal);
		}

		Entity Part(const Vector3 &where) {
			const Entity part = Data.CreateInstance(engine::scene::PartClass(), "Part");
			Move(part, CFrame(where));
			return part;
		}

		// Puts a part somewhere for two steps, so it is drawn there at any blend.
		void Move(Entity part, const CFrame &frame) {
			Data.GetMutable<engine::scene::Transform>(part)->Frame = frame;
			Data.Set(part, engine::scene::PreviousTransform{frame});
		}

		std::vector<DecalInstance> Drawn() {
			DecalFrame frame;
			CollectDecals(Data, frame);
			CHECK((frame.Revision == 0) == frame.Instances.empty());
			return frame.Instances;
		}

		// The X of every stamp left, oldest first.
		std::vector<float> Places() {
			std::vector<float> places;
			if (const auto *pool = Data.Resource<DecalPool>())
				for (const auto &stamp : pool->Stamps)
					places.push_back(stamp.Frame.Position.X);
			return places;
		}
	};

	CFrame At(float x) {
		return CFrame(Vector3{x, 0.0f, 0.0f});
	}
}

TEST_CASE("a decal is where its attachment is and follows the part it is on", "[effects][decals]") {
	World world;
	const Entity decal = world.Decal();
	world.Data.GetMutable<engine::scene::Attachment>(decal)->Frame = At(3.0f);
	world.Row(decal).Size = Vector3{4.0f, 2.0f, 1.0f};
	REQUIRE(world.Drawn().size() == 1);
	CHECK(world.Drawn()[0].Frame.Position.X == 3.0f);
	CHECK(world.Drawn()[0].HalfExtent == Vector3{2.0f, 1.0f, 0.5f});
	CHECK(world.Drawn()[0].Owner == 0);

	const Entity part = world.Part({10.0f, 0.0f, 0.0f});
	REQUIRE(world.Data.SetParent(decal, part));
	CHECK(world.Drawn()[0].Frame.Position.X == 13.0f);
	CHECK(world.Drawn()[0].Owner == part.Id);
	world.Move(part, At(20.0f));
	CHECK(world.Drawn()[0].Frame.Position.X == 23.0f);

	// It is drawn between two ticks with its part, and not between two places a
	// cut has parted.
	world.Data.Set(part, engine::scene::Rendered{});
	world.Data.GetMutable<engine::scene::Transform>(part)->Frame = At(24.0f);
	world.Data.SetFrame(1.0f / 240.0f, 0.25f);
	CHECK(world.Drawn()[0].Frame.Position.X == Approx(24.0f));
	REQUIRE(engine::scene::CutTo(world.Data, part, At(60.0f)));
	CHECK(world.Drawn()[0].Frame.Position.X == Approx(63.0f));
	world.Move(part, At(20.0f));

	// Inside an effect on the part, it is still on the part.
	const Entity effect = world.Data.CreateInstance(Classes::Find(Name("VisualEffect")), "Effect");
	world.Data.GetMutable<engine::scene::Attachment>(effect)->Frame = At(100.0f);
	REQUIRE(world.Data.SetParent(effect, part));
	REQUIRE(world.Data.SetParent(decal, effect));
	CHECK(world.Drawn()[0].Frame.Position.X == 123.0f);
	CHECK(world.Drawn()[0].Owner == part.Id);
	REQUIRE(world.Data.SetParent(decal, part));

	// Equal rows have one revision, and any change another.
	DecalFrame first;
	DecalFrame second;
	CollectDecals(world.Data, first);
	CollectDecals(world.Data, second);
	CHECK(first.Revision == second.Revision);
	world.Row(decal).Roughness = 0.75f;
	CollectDecals(world.Data, second);
	CHECK(first.Revision != second.Revision);

	// `ParentOnly` with no part to paint paints nothing.
	world.Row(decal).Receivers = DecalReceivers::ParentOnly;
	CHECK(world.Drawn().size() == 1);
	REQUIRE(world.Data.SetParent(decal, NULL_ENTITY));
	CHECK(world.Drawn().empty());
}

TEST_CASE("a decal that would change no pixel is not drawn", "[effects][decals]") {
	World world;
	const Entity decal = world.Decal();
	CHECK(world.Drawn().size() == 1);
	const auto drawn = [&](auto change) {
		const ProjectedDecal before = world.Row(decal);
		change(world.Row(decal));
		const size_t count = world.Drawn().size();
		world.Row(decal) = before;
		return count;
	};
	CHECK(drawn([](ProjectedDecal &row) { row.Enabled = false; }) == 0);
	CHECK(drawn([](ProjectedDecal &row) { row.Transparency = 1.0f; }) == 0);
	CHECK(drawn([](ProjectedDecal &row) { row.Size.Z = 0.0f; }) == 0);
	// A normal weight without a normal map is no channel at all.
	CHECK(drawn([](ProjectedDecal &row) { row.ColourWeight = 0.0f; }) == 0);
	CHECK(drawn([](ProjectedDecal &row) {
			  row.ColourWeight = 0.0f;
			  row.Flatness = 1.0f;
		  }) == 1);
	// A tag no instance has ever carried cannot be on a surface.
	CHECK(drawn([](ProjectedDecal &row) { row.ReceiverTag = Name("Wall"); }) == 0);
	CHECK(drawn([](ProjectedDecal &row) { row.IgnoreTag = Name("Wall"); }) == 1);

	const Entity wall = world.Part({});
	REQUIRE(engine::scene::AddTag(world.Data, wall, Name("Wall")));
	world.Row(decal).ReceiverTag = Name("Wall");
	REQUIRE(world.Drawn().size() == 1);
	CHECK(world.Drawn()[0].ReceiverTags == engine::scene::TagsOf(world.Data).Find(Name("Wall")));
	CHECK(world.Drawn()[0].IgnoreTags == 0);
}

TEST_CASE("a decal fades in, lives, fades out, and starts over when enabled again", "[effects][decals]") {
	World world;
	const Entity decal = world.Decal();
	world.Row(decal).FadeInTime = 1.0f;
	world.Row(decal).FadeOutTime = 0.5f;
	world.Row(decal).Lifetime = 2.0f;
	const auto opacity = [&] {
		const auto drawn = world.Drawn();
		return drawn.empty() ? 0.0f : drawn[0].Opacity;
	};
	// An editor that never steps shows the whole decal.
	CHECK(opacity() == 1.0f);
	StepDecals(world.Data, 0.25f);
	CHECK(opacity() == Approx(0.25f));
	StepDecals(world.Data, 0.75f);
	CHECK(opacity() == Approx(1.0f));
	StepDecals(world.Data, 0.75f);
	CHECK(opacity() == Approx(1.0f));
	StepDecals(world.Data, 0.25f);
	CHECK(opacity() == Approx(0.5f));
	StepDecals(world.Data, 0.25f);
	CHECK(world.Drawn().empty());
	StepDecals(world.Data, 5.0f);
	CHECK(world.Drawn().empty());

	world.Row(decal).Enabled = false;
	StepDecals(world.Data, 0.1f);
	world.Row(decal).Enabled = true;
	StepDecals(world.Data, 0.5f);
	CHECK(opacity() == Approx(0.5f));
}

TEST_CASE("the oldest stamp goes first, at a decal's limit and at the world's", "[effects][decals][pool]") {
	World world;
	const Entity hole = world.Decal("Hole");
	const Entity scorch = world.Decal("Scorch");
	world.Row(hole).MaxStamps = 3;
	for (int shot = 0; shot < 2; shot++)
		REQUIRE(StampDecal(world.Data, scorch, At(100.0f + float(shot))));
	for (int shot = 0; shot < 5; shot++)
		REQUIRE(StampDecal(world.Data, hole, At(float(shot))));
	// The decal at its own limit loses its own and not the older ones of another.
	CHECK(world.Places() == std::vector<float>{100.0f, 101.0f, 2.0f, 3.0f, 4.0f});

	world.Data.ResourceMutable<DecalPool>()->Limit = 4;
	REQUIRE(StampDecal(world.Data, scorch, At(102.0f)));
	CHECK(world.Places() == std::vector<float>{2.0f, 3.0f, 4.0f, 102.0f});

	world.Row(hole).MaxStamps = 0;
	CHECK_FALSE(StampDecal(world.Data, hole, At(9.0f)));
	CHECK_FALSE(StampDecal(world.Data, world.Part({}), At(9.0f)));
	CHECK(ClearDecalStamps(world.Data, hole) == 3);
	CHECK(world.Places() == std::vector<float>{102.0f});

	// Ten thousand shots keep the world inside its limit.
	world.Data.ResourceMutable<DecalPool>()->Limit = engine::effects::MAX_DECAL_STAMPS;
	world.Row(hole).MaxStamps = engine::effects::MAX_DECAL_STAMPS;
	for (int shot = 0; shot < 10000; shot++)
		REQUIRE(StampDecal(world.Data, hole, At(float(shot))));
	CHECK(world.Places().size() == engine::effects::MAX_DECAL_STAMPS);
	CHECK(world.Places().back() == 9999.0f);
}

TEST_CASE("steady fire never makes a visible stamp vanish at once", "[effects][decals][pool]") {
	World world;
	const Entity hole = world.Decal();
	// The stamps alone, told apart by where they are.
	world.Row(hole).Enabled = false;
	world.Row(hole).MaxStamps = 32;
	world.Row(hole).FadeOutTime = 0.25f;
	float worst = 0.0f;
	std::vector<DecalInstance> before;
	for (int tick = 0; tick < 600; tick++) {
		if (tick % 6 == 0) REQUIRE(StampDecal(world.Data, hole, At(float(tick))));
		StepDecals(world.Data, 1.0f / 60.0f);
		const auto now = world.Drawn();
		CHECK(now.size() <= 32);
		for (const DecalInstance &was : before) {
			float left = 0.0f;
			for (const DecalInstance &is : now)
				if (is.Frame.Position.X == was.Frame.Position.X) left = is.Opacity;
			worst = std::max(worst, was.Opacity - left);
		}
		before = now;
	}
	// One tick of a quarter-second fade is a fifteenth.
	CHECK(worst < 0.07f);
	CHECK(world.Data.Resource<DecalPool>()->Evicted == 0);
}

TEST_CASE("a stamp sticks to its part and goes with it or with its decal", "[effects][decals][pool]") {
	World world;
	const Entity hole = world.Decal();
	const Entity crate = world.Part({5.0f, 0.0f, 0.0f});
	// A template kept only to stamp from.
	world.Row(hole).Enabled = false;
	REQUIRE(StampDecal(world.Data, hole, At(6.0f), crate));
	REQUIRE(StampDecal(world.Data, hole, At(1.0f)));
	world.Move(crate, CFrame(Vector3{0.0f, 8.0f, 0.0f}) * CFrame::FromAxisAngle(Vector3::YAxis, 1.5707963f));
	StepDecals(world.Data, 0.1f);
	const auto drawn = world.Drawn();
	REQUIRE(drawn.size() == 2);
	// A metre along the crate's X, which a quarter turn about Y points along -Z.
	CHECK(drawn[0].Frame.Position.X == Approx(0.0f).margin(1e-5f));
	CHECK(drawn[0].Frame.Position.Y == Approx(8.0f));
	CHECK(drawn[0].Frame.Position.Z == Approx(-1.0f));
	CHECK(drawn[0].Owner == crate.Id);
	CHECK(drawn[1].Frame.Position.X == 1.0f);

	world.Row(hole).Receivers = DecalReceivers::ParentOnly;
	CHECK(world.Drawn().size() == 1);

	world.Data.DestroyInstance(crate);
	CHECK(world.Drawn().empty());
	CHECK(StepDecals(world.Data, 0.1f) == 1);
	CHECK_FALSE(StampDecal(world.Data, hole, At(0.0f), crate));
	world.Data.DestroyInstance(hole);
	CHECK(StepDecals(world.Data, 0.1f) == 0);
}

// What a ray meets is one piece of the ground, and a script stamps on what the ray met.
TEST_CASE("a stamp on smooth ground outlives the piece it was made on", "[effects][decals][pool][terrain]") {
	using namespace engine::scene;
	World world;
	Store &data = world.Data;
	InstallServices(data);
	const Entity ground = TerrainInstanceOf(data);
	data.GetMutable<SmoothTerrain>(ground)->Smooth = true;
	data.GetMutable<Terrain>(ground)->ViewDistance = 64.0f;
	REQUIRE(
		EditTerrain(data, {.Shape = TerrainBrushShape::Box, .Centre = {16, -4, 16}, .Extent = {40, 4, 40}})
	);
	const Entity eye = data.CreateInstance(Classes::Find(Name("Camera")), "Eye");
	REQUIRE(data.SetParent(eye, WorkspaceOf(data)));
	data.GetMutable<Transform>(eye)->Frame = CFrame(Vector3{16.0f, 2.0f, 16.0f});
	data.SetResource(ActiveCamera{eye});
	const auto settle = [&] {
		for (int round = 0; round < 64 && StreamTerrain(data, 64) != 0; ++round) {}
	};
	const auto under = [&] {
		Entity found = NULL_ENTITY;
		data.Each<const TerrainChunk>([&](Entity piece, const TerrainChunk &chunk) {
			if (chunk.X == 0 && chunk.Z == 0) found = piece;
		});
		return found;
	};
	settle();
	const Entity piece = under();
	REQUIRE(piece != NULL_ENTITY);

	const Entity hole = world.Decal();
	world.Row(hole).Enabled = false;
	const CFrame place = CFrame::LookAt(Vector3{16.0f, 0.0f, 16.0f}, Vector3{16.0f, 1.0f, 16.001f});
	REQUIRE(StampDecal(data, hole, place, piece));
	const auto stays = [&](const Vector3 &at) {
		StepDecals(data, 0.1f);
		const auto drawn = world.Drawn();
		REQUIRE(drawn.size() == 1);
		CHECK((drawn[0].Frame.Position - at).Magnitude() < 1e-3f);
		CHECK(drawn[0].Owner == ground.Id);
	};
	stays({16.0f, 0.0f, 16.0f});

	// Digging in the far corner of the piece makes it again.
	REQUIRE(EditTerrain(data, {.Kind = TerrainEditKind::Subtract, .Centre = {3, 0, 3}, .Extent = {2, 2, 2}}));
	settle();
	CHECK_FALSE(data.Alive(piece));
	CHECK(under() != NULL_ENTITY);
	stays({16.0f, 0.0f, 16.0f});

	// Walking off takes it away.
	data.GetMutable<Transform>(eye)->Frame = CFrame(Vector3{4000.0f, 2.0f, 16.0f});
	settle();
	CHECK(under() == NULL_ENTITY);
	stays({16.0f, 0.0f, 16.0f});

	// It keeps its place in the world when the origin moves.
	REQUIRE(engine::world::ShiftWorldOrigin(data, {1, 0, 0}));
	stays({16.0f - engine::world::WorldOriginOf(data).Step, 0.0f, 16.0f});

	// The ground is a parent like a part is, for a stamp and for a decal in the tree.
	world.Row(hole).Receivers = DecalReceivers::ParentOnly;
	CHECK(world.Drawn().size() == 1);
	ClearDecalStamps(data, hole);
	REQUIRE(StampDecal(data, hole, place, ground));
	CHECK(world.Drawn().size() == 1);
	ClearDecalStamps(data, hole);
	REQUIRE(StampDecal(data, hole, place));
	CHECK(world.Drawn().empty());
	ClearDecalStamps(data, hole);
	world.Row(hole).Enabled = true;
	StepDecals(data, 0.1f);
	CHECK(world.Drawn().empty());
	REQUIRE(data.SetParent(hole, ground));
	const auto drawn = world.Drawn();
	REQUIRE(drawn.size() == 1);
	CHECK(drawn[0].Owner == ground.Id);
}

TEST_CASE("stamps end with their lifetime and vary within the size asked", "[effects][decals][pool]") {
	World world;
	const Entity hole = world.Decal();
	auto &row = world.Row(hole);
	row.Enabled = false;
	row.Lifetime = 1.0f;
	row.FadeOutTime = 1.0f;
	row.SizeVariation = 0.25f;
	row.RandomSpin = true;
	for (int shot = 0; shot < 50; shot++)
		REQUIRE(StampDecal(world.Data, hole, At(float(shot))));
	float least = 10.0f;
	float most = 0.0f;
	bool turned = false;
	for (const DecalInstance &instance : world.Drawn()) {
		least = std::min(least, instance.HalfExtent.X);
		most = std::max(most, instance.HalfExtent.X);
		CHECK(instance.HalfExtent.X == Approx(instance.HalfExtent.Y));
		CHECK(instance.HalfExtent.Z == 0.5f);
		// The spin is about the decal's own axis, so it still faces out.
		CHECK(instance.Frame.LookVector().Z == Approx(-1.0f));
		turned = turned || std::abs(instance.Frame.RightVector().X) < 0.5f;
	}
	CHECK(least >= 0.75f);
	CHECK(most <= 1.25f);
	CHECK(most - least > 0.2f);
	CHECK(turned);

	CHECK(StepDecals(world.Data, 1.5f) == 50);
	CHECK(world.Drawn()[0].Opacity == Approx(0.5f));
	CHECK(StepDecals(world.Data, 0.5f) == 0);
}

TEST_CASE("decals draw by sort order, then by image, then oldest first", "[effects][decals]") {
	World world;
	const auto make = [&](const char *image, int32_t order, float x) {
		const Entity decal = world.Decal(image);
		world.Row(decal).ColourMap = Name(image);
		world.Row(decal).SortOrder = order;
		world.Data.GetMutable<engine::scene::Attachment>(decal)->Frame = At(x);
		return decal;
	};
	make("b.atex", 0, 1.0f);
	const Entity a = make("a.atex", 0, 2.0f);
	make("a.atex", -1, 3.0f);
	REQUIRE(StampDecal(world.Data, a, At(4.0f)));
	REQUIRE(StampDecal(world.Data, a, At(5.0f)));
	std::vector<float> order;
	for (const DecalInstance &instance : world.Drawn())
		order.push_back(instance.Frame.Position.X);
	CHECK(order == std::vector<float>{3.0f, 2.0f, 4.0f, 5.0f, 1.0f});

	// Each has an identity of its own, the same next frame and after another has gone.
	const auto identities = [&] {
		std::vector<std::pair<float, uint64_t>> found;
		for (const DecalInstance &instance : world.Drawn())
			found.emplace_back(instance.Frame.Position.X, instance.Id);
		return found;
	};
	auto before = identities();
	for (size_t one = 0; one < before.size(); ++one)
		for (size_t other = 0; other < one; ++other)
			CHECK(before[one].second != before[other].second);
	world.Data.ResourceMutable<engine::effects::DecalPool>()->Stamps.erase(
		world.Data.ResourceMutable<engine::effects::DecalPool>()->Stamps.begin()
	);
	std::erase_if(before, [](const auto &one) { return one.first == 4.0f; });
	CHECK(identities() == before);
}

TEST_CASE("a decal in storage is not drawn and starts over when taken out", "[effects][decals]") {
	World world;
	const Entity workspace = engine::scene::InstallServices(world.Data);
	const Entity decal = world.Decal();
	world.Row(decal).FadeInTime = 1.0f;
	REQUIRE(world.Data.SetParent(decal, workspace));
	engine::scene::SyncWorldMembership(world.Data);
	StepDecals(world.Data, 2.0f);
	REQUIRE(world.Drawn().size() == 1);
	CHECK(world.Drawn()[0].Opacity == 1.0f);
	REQUIRE(StampDecal(world.Data, decal, At(1.0f)));

	REQUIRE(world.Data.SetParent(decal, NULL_ENTITY));
	engine::scene::SyncWorldMembership(world.Data);
	StepDecals(world.Data, 0.5f);
	// Its stamp stays: a stored decal is what a script stamps from.
	REQUIRE(world.Drawn().size() == 1);
	CHECK(world.Drawn()[0].Frame.Position.X == 1.0f);

	ClearDecalStamps(world.Data, decal);
	REQUIRE(world.Data.SetParent(decal, workspace));
	engine::scene::SyncWorldMembership(world.Data);
	StepDecals(world.Data, 0.25f);
	REQUIRE(world.Drawn().size() == 1);
	CHECK(world.Drawn()[0].Opacity == Approx(0.25f));
}

TEST_CASE("a decal keeps every authored field across a file, and its run stays here", "[effects][decals]") {
	engine::effects::RegisterEffectComponents();
	ProjectedDecal decal;
	decal.Size = Vector3{1.0f, 2.0f, 3.0f};
	decal.Colour = engine::core::Color3{0.1f, 0.2f, 0.3f};
	decal.EmissiveTint = engine::core::Color3{0.4f, 0.5f, 0.6f};
	decal.ColourMap = Name("c.atex");
	decal.NormalMap = Name("n.atex");
	decal.RoughnessMap = Name("r.atex");
	decal.MetalnessMap = Name("m.atex");
	decal.EmissiveMap = Name("e.atex");
	float next = 0.01f;
	for (float ProjectedDecal::*field :
		 {&ProjectedDecal::Transparency,
		  &ProjectedDecal::ColourWeight,
		  &ProjectedDecal::NormalWeight,
		  &ProjectedDecal::SurfaceWeight,
		  &ProjectedDecal::Flatness,
		  &ProjectedDecal::Roughness,
		  &ProjectedDecal::Metalness,
		  &ProjectedDecal::EmissiveStrength,
		  &ProjectedDecal::DepthFade,
		  &ProjectedDecal::EdgeFade,
		  &ProjectedDecal::TileSize,
		  &ProjectedDecal::HeightMix,
		  &ProjectedDecal::AngleFadeStart,
		  &ProjectedDecal::AngleFadeEnd,
		  &ProjectedDecal::FadeDistance,
		  &ProjectedDecal::Lifetime,
		  &ProjectedDecal::FadeInTime,
		  &ProjectedDecal::FadeOutTime,
		  &ProjectedDecal::SizeVariation})
		decal.*field = next += 0.01f;
	decal.ReceiverTag = Name("Wall");
	decal.IgnoreTag = Name("Glass");
	decal.SortOrder = -7;
	decal.MaxStamps = 12;
	decal.Receivers = DecalReceivers::Characters;
	decal.Shape = engine::effects::DecalShape::Ellipse;
	decal.Enabled = false;
	decal.RandomSpin = true;

	const auto &type = Components::Describe(Components::Find(Name("effects.ProjectedDecal")));
	ByteWriter bytes;
	type.Write(bytes, &decal, 1);
	ProjectedDecal restored;
	ByteReader reader(bytes.Bytes());
	type.Read(reader, &restored, 1);
	CHECK_FALSE(reader.Failed());
	CHECK(reader.Remaining() == 0);
	// Written again it is the same bytes, so no field was missed.
	ByteWriter again;
	type.Write(again, &restored, 1);
	CHECK(std::ranges::equal(bytes.Bytes(), again.Bytes()));
	CHECK(restored.SizeVariation == decal.SizeVariation);
	CHECK(restored.MaxStamps == 12);
	CHECK(restored.Receivers == DecalReceivers::Characters);
	CHECK(restored.RandomSpin);

	// One written before `TileSize` and `HeightMix` ends without them.
	std::vector<std::byte> older(bytes.Bytes().begin(), bytes.Bytes().end() - 2 * sizeof(float));
	older[0] = std::byte{1};
	ByteReader first(older);
	type.Read(first, &restored, 1);
	CHECK_FALSE(first.Failed());
	CHECK(first.Remaining() == 0);
	CHECK(restored.RandomSpin);
	CHECK(restored.TileSize == 0.0f);
	CHECK(restored.HeightMix == 0.0f);

	// A row of a format this build does not know is refused, not misread.
	std::vector<std::byte> newer(bytes.Bytes().begin(), bytes.Bytes().end());
	newer[0] = std::byte{200};
	ByteReader unknown(newer);
	type.Read(unknown, &restored, 1);
	CHECK(unknown.Failed());

	for (const char *local : {"effects.DecalFade", "effects.DecalPool"}) {
		INFO(local);
		const auto &descriptor = Components::Describe(Components::Find(Name(local)));
		REQUIRE(descriptor.Serialisable);
		ByteWriter none;
		DecalPool pool;
		pool.Stamps.resize(3);
		descriptor.Write(none, &pool, 1);
		CHECK(none.Size() == 0);
	}
}

TEST_CASE("a decal's row is held to what a script may set", "[effects][decals][hostile]") {
	using Row = ProjectedDecal;
	engine::effects::testing::CheckHeldToSetters<Row>(
		"ProjectedDecal",
		"effects.ProjectedDecal",
		{{&Row::EmissiveStrength, "EmissiveStrength"},
		 {&Row::Transparency, "Transparency"},
		 {&Row::ColourWeight, "ColorWeight"},
		 {&Row::NormalWeight, "NormalWeight"},
		 {&Row::SurfaceWeight, "SurfaceWeight"},
		 {&Row::Flatness, "Flatness"},
		 {&Row::Roughness, "Roughness"},
		 {&Row::Metalness, "Metalness"},
		 {&Row::DepthFade, "DepthFade"},
		 {&Row::EdgeFade, "EdgeFade"},
		 {&Row::TileSize, "TileSize"},
		 {&Row::HeightMix, "HeightMix"},
		 {&Row::AngleFadeStart, "AngleFadeStart"},
		 {&Row::AngleFadeEnd, "AngleFadeEnd"},
		 {&Row::FadeDistance, "FadeDistance"},
		 {&Row::Lifetime, "Lifetime"},
		 {&Row::FadeInTime, "FadeInTime"},
		 {&Row::FadeOutTime, "FadeOutTime"},
		 {&Row::SizeVariation, "SizeVariation"}},
		{{&Row::SortOrder, "SortOrder"}, {&Row::MaxStamps, "MaxStamps"}}
	);

	Row hostile;
	hostile.Size.Y = std::numeric_limits<float>::infinity();
	hostile.Colour.G = hostile.EmissiveTint.B = std::numeric_limits<float>::quiet_NaN();
	const Row back = engine::effects::testing::ThroughBytes("effects.ProjectedDecal", hostile);
	CHECK(back.Size == Row{}.Size);
	CHECK(back.Colour.G == Row{}.Colour.G);
	CHECK(back.EmissiveTint.B == Row{}.EmissiveTint.B);
}
