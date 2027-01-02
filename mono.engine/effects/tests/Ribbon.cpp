// What a beam, a trail, a decal and a texture keep across a serialiser, which is
// the same writer for a world snapshot and for the wire. The points a trail has
// recorded are `TrailHistory` and belong to one run on one machine.

#include "HostileRows.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/ecs/TypeDescriptor.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/UpdateCadence.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

TEST_SUITE_ID("engine.effects.ribbon")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Components;
using engine::ecs::Entity;
using engine::ecs::TypeDescriptor;
using engine::effects::Beam;
using engine::effects::Decal;
using engine::effects::RibbonBuffer;
using engine::effects::Texture;
using engine::effects::Trail;
using engine::effects::TRAIL_POINTS;
using engine::effects::TrailHistory;

namespace {
	// How many bytes one value of a registered component writes.
	size_t Written(const char *component, const void *value) {
		const TypeDescriptor &type = Components::Describe(Components::Find(Name(component)));
		REQUIRE(type.Serialisable);
		ByteWriter writer;
		type.Write(writer, value, 1);
		return writer.Size();
	}
}

TEST_CASE("built-in effect properties have inspector groups", "[effects][registration]") {
	engine::effects::RegisterEffectClasses();
	for (const std::string_view name :
		 {"ParticleEmitter", "Beam", "Trail", "Decal", "Texture", "ProjectedDecal"}) {
		const auto owner = Classes::Find(Name(name));
		INFO("class: " << name);
		REQUIRE(owner.IsValid());
		for (const auto &property : Classes::Describe(owner).Properties) {
			INFO("property: " << property.Spelling);
			CHECK(property.PropertiesTag.IsValid());
		}
	}
}

TEST_CASE("a trail's history never reaches a file", "[effects][ribbon]") {
	engine::effects::RegisterEffectComponents();

	TrailHistory full;
	full.Recorded = TRAIL_POINTS;
	full.Head = 3;
	CHECK(Written("effects.TrailHistory", &full) == 0);

	// Two default curves of two keypoints each are 64 bytes, an empty texture
	// name 4, the floats and flags 14, and the two attachments with their
	// marker 20. A change here is a save-format change.
	Trail authored;
	CHECK(Written("effects.Trail", &authored) == 102);
}

TEST_CASE(
	"a trail or beam keeps its attachments, and a row from before it did still reads", "[effects][ribbon]"
) {
	engine::effects::RegisterEffectComponents();
	const auto roundTrip = [](std::string_view name, const auto &from, size_t skip) {
		const TypeDescriptor &type = Components::Describe(Components::Find(Name(name)));
		ByteWriter bytes;
		type.Write(bytes, &from, 1);
		std::remove_cvref_t<decltype(from)> to;
		to.Attachment0 = Entity{99};
		ByteReader reader(bytes.Bytes().subspan(skip));
		type.Read(reader, &to, 1);
		CHECK_FALSE(reader.Failed());
		CHECK(reader.Remaining() == 0);
		return to;
	};

	Trail trail;
	trail.Lifetime = 2.5f;
	trail.Attachment0 = Entity{4};
	trail.Attachment1 = Entity{5};
	Beam beam;
	beam.Width0 = 3.0f;
	beam.Attachment0 = Entity{11};
	beam.Attachment1 = Entity{12};

	CHECK(roundTrip("effects.Trail", trail, 0).Lifetime == 2.5f);
	CHECK(roundTrip("effects.Trail", trail, 0).Attachment0 == Entity{4});
	CHECK(roundTrip("effects.Trail", trail, 0).Attachment1 == Entity{5});
	CHECK(roundTrip("effects.Beam", beam, 0).Width0 == 3.0f);
	CHECK(roundTrip("effects.Beam", beam, 0).Attachment1 == Entity{12});

	// An older row starts at the gradient.
	constexpr size_t ends = 20;
	CHECK(roundTrip("effects.Trail", trail, ends).Lifetime == 2.5f);
	CHECK(roundTrip("effects.Trail", trail, ends).Attachment0 == engine::ecs::NULL_ENTITY);
	CHECK(roundTrip("effects.Beam", beam, ends).Width0 == 3.0f);
	CHECK(roundTrip("effects.Beam", beam, ends).Attachment0 == engine::ecs::NULL_ENTITY);
}

TEST_CASE("decals and textures keep every authored field across a file", "[effects][ribbon]") {
	engine::effects::RegisterEffectComponents();

	Decal decal;
	decal.Colour = engine::core::Color3{0.2f, 0.4f, 0.6f};
	decal.Image = Name("sign.atex");
	decal.Transparency = 0.25f;
	decal.ZIndex = 7;
	decal.Face = engine::scene::NormalId::Top;

	const TypeDescriptor &decalType = Components::Describe(Components::Find(Name("effects.Decal")));
	ByteWriter decalBytes;
	decalType.Write(decalBytes, &decal, 1);
	Decal restoredDecal;
	ByteReader decalReader(decalBytes.Bytes());
	decalType.Read(decalReader, &restoredDecal, 1);
	CHECK(restoredDecal.Colour == decal.Colour);
	CHECK(restoredDecal.Image == decal.Image);
	CHECK(restoredDecal.Transparency == decal.Transparency);
	CHECK(restoredDecal.ZIndex == decal.ZIndex);
	CHECK(restoredDecal.Face == decal.Face);

	Texture texture;
	texture.Image = Name("tiles.atex");
	texture.StudsPerTileU = 3.0f;
	texture.StudsPerTileV = 4.0f;
	texture.OffsetStudsU = 0.5f;
	texture.OffsetStudsV = -1.0f;
	texture.Face = engine::scene::NormalId::Right;

	const TypeDescriptor &textureType = Components::Describe(Components::Find(Name("effects.Texture")));
	ByteWriter textureBytes;
	textureType.Write(textureBytes, &texture, 1);
	Texture restoredTexture;
	ByteReader textureReader(textureBytes.Bytes());
	textureType.Read(textureReader, &restoredTexture, 1);
	CHECK(restoredTexture.Image == texture.Image);
	CHECK(restoredTexture.StudsPerTileU == texture.StudsPerTileU);
	CHECK(restoredTexture.StudsPerTileV == texture.StudsPerTileV);
	CHECK(restoredTexture.OffsetStudsU == texture.OffsetStudsU);
	CHECK(restoredTexture.OffsetStudsV == texture.OffsetStudsV);
	CHECK(restoredTexture.Face == texture.Face);
}

TEST_CASE("face images become one quad on their parent part", "[effects][ribbon]") {
	using Catch::Approx;
	using engine::core::Vector3;
	using engine::ecs::Classes;
	using engine::ecs::Store;

	engine::effects::RegisterEffectClasses();
	Store store("ribbon.face-images");
	engine::scene::PartDesc partDesc;
	partDesc.Frame = engine::core::CFrame{Vector3{10.0f, 20.0f, 30.0f}};
	partDesc.Size = Vector3{4.0f, 2.0f, 6.0f};
	const Entity part = engine::scene::MakePart(store, partDesc);

	const Entity decal = store.CreateInstance(Classes::Find(Name("Decal")), "Sign");
	REQUIRE(store.SetParent(decal, part));
	Decal *decalRow = store.GetMutable<Decal>(decal);
	REQUIRE(decalRow != nullptr);
	decalRow->Image = Name("sign.atex");
	decalRow->Face = engine::scene::NormalId::Front;

	const Entity texture = store.CreateInstance(Classes::Find(Name("Texture")), "Tiles");
	REQUIRE(store.SetParent(texture, part));
	Texture *textureRow = store.GetMutable<Texture>(texture);
	REQUIRE(textureRow != nullptr);
	textureRow->Image = Name("tiles.atex");
	textureRow->Face = engine::scene::NormalId::Top;
	textureRow->StudsPerTileU = 2.0f;
	textureRow->StudsPerTileV = 2.0f;

	store.SetResource(RibbonBuffer{});
	CHECK(engine::effects::BuildRibbons(store, Vector3::Zero, 0.0f) == 2);

	const auto vertices = engine::effects::RibbonStream(store);
	const auto runs = engine::effects::RibbonRuns(store);
	REQUIRE(vertices.size() == 8);
	REQUIRE(runs.size() == 2);
	CHECK(runs[0].Texture == Name("sign.atex"));
	CHECK_FALSE(runs[0].RepeatV);
	CHECK(runs[1].Texture == Name("tiles.atex"));
	CHECK(runs[1].RepeatV);
	for (const auto &run : runs) {
		CHECK(run.Box.Maximum.X < 100.0f);
		for (const auto &vertex : vertices.subspan(run.First, run.Count))
			CHECK(run.Box.Contains(vertex.Position));
	}

	// Front is local -Z, three metres from the centre. The quad spans the
	// part's full X and Y face.
	for (size_t index = 0; index < 4; index++) {
		CHECK(vertices[index].Position.Z == Approx(27.0f));
	}
	CHECK(std::abs(vertices[0].Position.X - vertices[2].Position.X) == Approx(4.0f));
	CHECK(std::abs(vertices[0].Position.Y - vertices[1].Position.Y) == Approx(2.0f));

	// The top face is four by six studs, so two-stud tiles repeat twice and
	// three times respectively.
	CHECK(vertices[6].Coordinate.X - vertices[4].Coordinate.X == Approx(2.0f));
	CHECK(vertices[5].Coordinate.Y - vertices[4].Coordinate.Y == Approx(3.0f));
}

TEST_CASE("ribbons and face images hang on the part where it is drawn", "[effects][ribbon]") {
	using namespace engine;
	effects::RegisterEffectClasses();
	ecs::Store store("ribbon.between-ticks");
	const Entity part = scene::MakePart(store, scene::PartDesc{});
	store.Set(part, scene::Rendered{});
	const auto point = [&](float y) {
		const Entity made = store.CreateInstance(Classes::Find(Name("Attachment")), "Point");
		REQUIRE(store.SetParent(made, part));
		scene::Attachment row;
		row.Frame.Position = {0, y, 0};
		store.Set(made, row);
		return made;
	};
	const Entity low = point(0), high = point(1);
	const Entity beam = store.CreateInstance(Classes::Find(Name("Beam")), "Beam");
	Beam strand;
	strand.Attachment0 = low;
	strand.Attachment1 = high;
	store.Set(beam, strand);
	const Entity trail = store.CreateInstance(Classes::Find(Name("Trail")), "Trail");
	Trail streak;
	streak.Attachment0 = high;
	streak.Attachment1 = low;
	store.Set(trail, streak);
	const Entity decal = store.CreateInstance(Classes::Find(Name("Decal")), "Sign");
	REQUIRE(store.SetParent(decal, part));

	// Two metres a tick along X.
	for (int tick = 1; tick <= 3; ++tick) {
		store.AdvanceTick(1.0f / 60.0f);
		store.Set(part, scene::PreviousTransform{store.Get<scene::Transform>(part)->Frame});
		store.Set(part, scene::Transform{core::CFrame(core::Vector3(2.0f * static_cast<float>(tick), 0, 0))});
		REQUIRE(effects::RecordTrails(store, 1.0f / 60.0f) == 1);
	}
	RibbonBuffer ribbons;
	const auto built = [&](float alpha) {
		store.SetFrame(1.0f / 240.0f, alpha);
		// Far along X, so the beam's width lies across it.
		REQUIRE(effects::BuildRibbons(store, {1000, 0, 0}, 0, ribbons) == 3);
	};
	const auto place = [&](size_t run, size_t pair) {
		const size_t at = ribbons.Runs[run].First + pair * 2;
		return (ribbons.Vertices[at].Position.X + ribbons.Vertices[at + 1].Position.X) * 0.5f;
	};
	// A beam that is worked out only now and then still follows its ends.
	scene::UpdateCadence rare;
	rare.Identity = Name("ribbon.rare-beam");
	rare.Domains[static_cast<size_t>(scene::UpdateDomain::CosmeticEffects)] = {8, 12};
	store.Set(beam, rare);
	for (const float alpha : {0.0f, 0.25f, 0.75f, 1.0f}) {
		INFO("alpha " << alpha);
		built(alpha);
		const float drawn = 4.0f + 2.0f * alpha;
		CHECK(place(0, 0) == Catch::Approx(drawn));
		CHECK(place(1, 0) == Catch::Approx(drawn));
		// The points behind the newest stay where they were recorded.
		CHECK(place(1, 1) == Catch::Approx(4.0f));
		CHECK((place(2, 0) + place(2, 1)) * 0.5f == Catch::Approx(drawn));
	}
	// A hidden part has no sure last tick: a new one's is the world's origin.
	store.Remove<scene::Rendered>(part);
	built(0.25f);
	for (const size_t run : {0, 1})
		CHECK(place(run, 0) == Catch::Approx(6.0f));
	CHECK((place(2, 0) + place(2, 1)) * 0.5f == Catch::Approx(6.0f));
	store.Set(part, scene::Rendered{});

	// A cut leaves nothing between the two places, before its tick and after it.
	store.SetFrame(1.0f / 240.0f, 0.25f);
	REQUIRE(scene::CutTo(store, part, core::CFrame(core::Vector3(50, 0, 0))));
	REQUIRE(effects::BuildRibbons(store, {1000, 0, 0}, 0, ribbons) == 2);
	CHECK(place(0, 0) == Catch::Approx(50.0f));
	CHECK((place(1, 0) + place(1, 1)) * 0.5f == Catch::Approx(50.0f));
	for (int tick = 1; tick <= 2; ++tick) {
		store.AdvanceTick(1.0f / 60.0f);
		store.Set(part, scene::PreviousTransform{store.Get<scene::Transform>(part)->Frame});
		store.Set(
			part, scene::Transform{core::CFrame(core::Vector3(50.0f + 2.0f * static_cast<float>(tick), 0, 0))}
		);
		REQUIRE(effects::RecordTrails(store, 1.0f / 60.0f) == 1);
		CHECK(store.Get<TrailHistory>(trail)->Recorded == static_cast<uint32_t>(tick));
	}
	built(0.25f);
	CHECK(ribbons.Runs[1].Count == 4);
	CHECK(place(1, 0) == Catch::Approx(52.5f));
	CHECK(place(1, 1) == Catch::Approx(52.0f));

	// A trail that has stopped stays where it stopped.
	store.GetMutable<Trail>(trail)->Enabled = false;
	built(0.25f);
	CHECK(place(1, 0) == Catch::Approx(54.0f));
	// Unless it is cut away from there.
	REQUIRE(scene::CutTo(store, part, core::CFrame()));
	CHECK(effects::BuildRibbons(store, {1000, 0, 0}, 0, ribbons) == 2);
	CHECK(effects::RecordTrails(store, 1.0f / 60.0f) == 0);
	CHECK(store.Get<TrailHistory>(trail)->Recorded == 0);
}

TEST_CASE(
	"request ribbons face their own camera without overwriting retained world geometry",
	"[effects][ribbon][request-ribbons]"
) {
	using namespace engine;
	effects::RegisterEffectClasses();
	ecs::Store store("request-ribbons");
	std::array<Entity, 2> ends;
	for (size_t index = 0; index < ends.size(); ++index) {
		ends[index] = store.CreateInstance(ecs::Classes::Find(Name("Attachment")), "End");
		scene::Attachment attachment;
		attachment.Frame.Position = {index == 0 ? -2.0f : 2.0f, 0, -3};
		store.Set(ends[index], attachment);
	}
	const auto entity = store.CreateInstance(ecs::Classes::Find(Name("Beam")), "Beam");
	Beam beam;
	beam.Attachment0 = ends[0];
	beam.Attachment1 = ends[1];
	beam.Width0 = beam.Width1 = 2;
	beam.FaceCamera = true;
	store.Set(entity, beam);
	store.SetResource(RibbonBuffer{});
	REQUIRE(effects::BuildRibbons(store, {0, 100, -3}, 0) == 1);
	const auto retained = effects::RibbonStream(store);
	REQUIRE(!retained.empty());
	CHECK(retained.front().Position.Y == 0);
	const auto previousPosition = retained.front().Position;
	RibbonBuffer request;
	REQUIRE(effects::BuildRibbons(store, {0, 0, 0}, 0, request) == 1);
	REQUIRE(request.Vertices.size() == retained.size());
	CHECK(std::abs(request.Vertices.front().Position.Y) == Catch::Approx(1));
	CHECK(request.Vertices.front().Position.Z == Catch::Approx(-3));
	CHECK(effects::RibbonStream(store).front().Position == previousPosition);
	const auto *allocation = request.Vertices.data();
	REQUIRE(effects::BuildRibbons(store, {0, 0, 0}, 1, request) == 1);
	CHECK(request.Vertices.data() == allocation);
	CHECK(effects::RibbonStream(store).front().Position == previousPosition);
}

TEST_CASE(
	"child ribbon orientation matches a fresh curved tapered beam and preserves fixed strips",
	"[effects][ribbon][request-ribbons]"
) {
	using namespace engine;
	effects::RegisterEffectClasses();
	ecs::Store store("child-ribbons");
	std::array<Entity, 2> ends;
	for (size_t index = 0; index < ends.size(); ++index) {
		ends[index] = store.CreateInstance(ecs::Classes::Find(Name("Attachment")), "End");
		scene::Attachment attachment;
		attachment.Frame.Position = {index == 0 ? -2.0f : 2.0f, 0, -3};
		store.Set(ends[index], attachment);
	}
	const auto entity = store.CreateInstance(ecs::Classes::Find(Name("Beam")), "Beam");
	Beam beam;
	beam.Attachment0 = ends[0];
	beam.Attachment1 = ends[1];
	beam.Width0 = .3f;
	beam.Width1 = 3;
	beam.CurveSize0 = 1.25f;
	beam.CurveSize1 = -.75f;
	SECTION("camera-facing curved tapered strip") {
		beam.FaceCamera = true;
	}
	SECTION("authored strip orientation") {
		beam.FaceCamera = false;
	}
	store.Set(entity, beam);
	RibbonBuffer original, reference;
	REQUIRE(effects::BuildRibbons(store, {0, 100, -3}, .25f, original) == 1);
	REQUIRE(effects::BuildRibbons(store, {1, 0, 0}, .25f, reference) == 1);
	std::vector<effects::RibbonVertex> child;
	REQUIRE(effects::FaceRibbonVertices(original.Vertices, original.Runs, {1, 0, 0}, child));
	REQUIRE(child.size() == reference.Vertices.size());
	for (size_t index = 0; index < child.size(); ++index) {
		CHECK((child[index].Position - reference.Vertices[index].Position).Magnitude() < 1e-5f);
		CHECK(child[index].Coordinate == reference.Vertices[index].Coordinate);
		CHECK(child[index].Colour == reference.Vertices[index].Colour);
	}
	const auto *allocation = child.data();
	REQUIRE(effects::FaceRibbonVertices(child, original.Runs, {0, 100, -3}, child));
	CHECK(child.data() == allocation);
	for (size_t index = 0; index < child.size(); ++index) {
		CHECK((child[index].Position - original.Vertices[index].Position).Magnitude() < 1e-5f);
	}
	const auto beforeRefusal = child.front().Position;
	original.Runs.front().Count = UINT32_MAX;
	CHECK_FALSE(effects::FaceRibbonVertices(original.Vertices, original.Runs, {}, child));
	CHECK(child.front().Position == beforeRefusal);
}

TEST_CASE("ribbons and face images arrive as a script could set them", "[effects][hostile]") {
	using namespace engine::effects::testing;
	CheckHeldToSetters<Trail>(
		"Trail", "effects.Trail", {{&Trail::Lifetime, "Lifetime"}, {&Trail::MinimumAngle, "MinLength"}}
	);
	CheckHeldToSetters<Decal>(
		"Decal", "effects.Decal", {{&Decal::Transparency, "Transparency"}}, {{&Decal::ZIndex, "ZIndex"}}
	);
	CheckHeldToSetters<Texture>(
		"Texture",
		"effects.Texture",
		{{&Texture::Transparency, "Transparency"},
		 {&Texture::StudsPerTileU, "StudsPerTileU"},
		 {&Texture::StudsPerTileV, "StudsPerTileV"}},
		{{&Texture::ZIndex, "ZIndex"}}
	);

	// These have no range of their own, and must be numbers all the same.
	constexpr float INFINITE = std::numeric_limits<float>::infinity();
	for (const float value : {std::numeric_limits<float>::quiet_NaN(), INFINITE, -INFINITE}) {
		INFO(value);
		Beam beam;
		beam.CurveSize0 = beam.CurveSize1 = beam.Width0 = beam.Width1 = value;
		beam.TextureSpeed = beam.TextureLength = beam.ZOffset = value;
		beam.Colour = engine::core::ColorSequence({value, value, value});
		beam.Transparency = engine::core::NumberSequence(value);
		const Beam held = ThroughBytes("effects.Beam", beam);
		CHECK(held.CurveSize0 == Beam{}.CurveSize0);
		CHECK(held.CurveSize1 == Beam{}.CurveSize1);
		CHECK(held.Width0 == Beam{}.Width0);
		CHECK(held.Width1 == Beam{}.Width1);
		CHECK(held.TextureSpeed == Beam{}.TextureSpeed);
		CHECK(held.TextureLength == Beam{}.TextureLength);
		CHECK(held.ZOffset == Beam{}.ZOffset);
		CHECK(std::isfinite(held.Colour.Evaluate(0.5f).G));
		CHECK(std::isfinite(held.Transparency.Evaluate(0.5f)));
		Trail trail;
		trail.TextureLength = value;
		CHECK(ThroughBytes("effects.Trail", trail).TextureLength == Trail{}.TextureLength);
		Texture texture;
		texture.OffsetStudsU = texture.OffsetStudsV = value;
		texture.Colour = {value, value, value};
		const Texture tiled = ThroughBytes("effects.Texture", texture);
		CHECK(tiled.OffsetStudsU == Texture{}.OffsetStudsU);
		CHECK(tiled.OffsetStudsV == Texture{}.OffsetStudsV);
		CHECK(tiled.Colour.R == Texture{}.Colour.R);
	}

	Decal faceless;
	faceless.Face = static_cast<engine::scene::NormalId>(6);
	CHECK(ThroughBytes("effects.Decal", faceless).Face == Decal{}.Face);
}

TEST_CASE("a ribbon's curves hold no more keypoints than were sent", "[effects][hostile]") {
	engine::effects::RegisterEffectComponents();
	for (const char *component : {"effects.Beam", "effects.Trail"}) {
		const TypeDescriptor &type = Components::Describe(Components::Find(Name(component)));
		// The gradient comes first and the transparency after it.
		for (const int huge : {0, 1}) {
			INFO(component << " curve " << huge);
			ByteWriter bytes;
			if (huge == 1) bytes.WriteUInt32(0);
			bytes.WriteUInt32(0xFFFFFFFFu);
			alignas(Beam) alignas(Trail) std::byte row[std::max(sizeof(Beam), sizeof(Trail))];
			type.DefaultConstruct(row, 1);
			ByteReader reader(bytes.Bytes());
			type.Read(reader, row, 1);
			CHECK(reader.Failed());
			type.Destruct(row, 1);
		}
	}
}
