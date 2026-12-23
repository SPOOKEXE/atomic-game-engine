// Tags: a name outside the process, a bit inside it.
//
// The two properties worth pinning are the ones that fail silently. A bit that
// gets reused means one tag's objects turning up in another's pass, which
// nobody notices until they see the wrong thing reflected in a mirror; and a
// mask restored without its table means a filter that matches nothing, with no
// error anywhere.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Tagging.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scene.tagging")

using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::AddTag;
using engine::scene::HasTag;
using engine::scene::MakePart;
using engine::scene::MatchesTags;
using engine::scene::PartDesc;
using engine::scene::RemoveTag;
using engine::scene::SurfaceCamera;
using engine::scene::Tags;
using engine::scene::TagsOf;
using engine::scene::TagTable;

namespace {
	Entity MadePart(Store &store) {
		engine::scene::RegisterSceneClasses();
		return MakePart(store, PartDesc{});
	}
}

TEST_CASE("a tag table hands each name one bit, never aliases, and names a mask back", "[scene][tagging]") {
	TagTable table;
	const uint32_t first = table.Register(Name("tagging_test.Mirror"));
	const uint32_t second = table.Register(Name("tagging_test.Glass"));
	CHECK(first == 1u);
	CHECK(second == 2u);

	// Registering again is a lookup, not a second bit.
	CHECK(table.Register(Name("tagging_test.Mirror")) == first);
	CHECK(table.Find(Name("tagging_test.Glass")) == second);
	CHECK(table.Names.size() == 2);

	// An unknown or empty name is zero, which `MatchesTags` reads as "no
	// filter" rather than as "the first tag".
	CHECK(table.Find(Name("tagging_test.Never")) == 0);
	CHECK(table.Find(Name()) == 0);
	CHECK(table.Register(Name()) == 0);

	// A mask becomes names again; a bit past what the table names is ignored.
	table.Register(Name("tagging_test.Water"));
	const auto named = table.Describe(0b101);
	REQUIRE(named.size() == 2);
	CHECK(named[0] == Name("tagging_test.Mirror"));
	CHECK(named[1] == Name("tagging_test.Water"));
	CHECK(table.Describe(0).empty());
	CHECK(table.Describe(~engine::scene::TagBits{0}).size() == 3);

	// One tag too many is refused rather than sharing another's bit, which
	// would put one group's objects in another group's pass. The last real one
	// still works.
	TagTable full;
	for (size_t index = 0; index < TagTable::MAXIMUM; index++) {
		REQUIRE(full.Register(Name("tagging_test.Full" + std::to_string(index))) != 0);
	}
	CHECK(full.Register(Name("tagging_test.OneTooMany")) == 0);
	CHECK(full.Names.size() == TagTable::MAXIMUM);
	CHECK(full.Find(Name("tagging_test.Full63")) == (engine::scene::TagBits{1} << 63));
}

TEST_CASE("any instance can carry several tags, and each edge is logged once", "[scene][tagging]") {
	Store store("tagging_test");
	engine::scene::RegisterSceneComponents();
	const Entity part = MadePart(store);
	REQUIRE(part != engine::ecs::NULL_ENTITY);

	// Removing a tag the world never heard of registers nothing.
	REQUIRE(RemoveTag(store, part, Name("tagging_test.Unknown")));
	CHECK(TagsOf(store).Names.empty());

	auto cursor = engine::scene::FirstTagChange(store);
	CHECK_FALSE(HasTag(store, part, Name("tagging_test.Reflective")));
	REQUIRE(AddTag(store, part, Name("tagging_test.Reflective")));
	REQUIRE(AddTag(store, part, Name("tagging_test.Reflective")));
	REQUIRE(AddTag(store, part, Name("tagging_test.Interactive")));
	CHECK(HasTag(store, part, Name("tagging_test.Reflective")));
	CHECK(HasTag(store, part, Name("tagging_test.Interactive")));
	// Every `BasePart` has a `Tags` from the start.
	REQUIRE(store.Get<Tags>(part) != nullptr);
	CHECK(store.Get<Tags>(part)->Mask == 0b11);

	REQUIRE(RemoveTag(store, part, Name("tagging_test.Reflective")));
	REQUIRE(RemoveTag(store, part, Name("tagging_test.Reflective")));
	CHECK_FALSE(HasTag(store, part, Name("tagging_test.Reflective")));
	CHECK(HasTag(store, part, Name("tagging_test.Interactive")));
	// The name stays in the table; only a full table reclaims a slot.
	CHECK(TagsOf(store).Find(Name("tagging_test.Reflective")) == 1u);

	// A repeated add or remove is not a second edge.
	using engine::scene::TagChangeKind;
	const auto changes = engine::scene::TakeTagChanges(store, cursor);
	REQUIRE(changes.size() == 5);
	CHECK(changes[0].Kind == TagChangeKind::TagRegistered);
	CHECK(changes[1].Kind == TagChangeKind::InstanceAdded);
	CHECK(changes[1].Instance == part);
	CHECK(changes[2].Kind == TagChangeKind::TagRegistered);
	CHECK(changes[3].Kind == TagChangeKind::InstanceAdded);
	CHECK(changes[4].Kind == TagChangeKind::InstanceRemoved);
	CHECK(changes[4].Tag == Name("tagging_test.Reflective"));
	// The cursor moved past them, so a second read hears nothing.
	CHECK(engine::scene::TakeTagChanges(store, cursor).empty());

	// A container has no `Tags` until it is first tagged.
	engine::scene::RegisterSceneClasses();
	const Entity folder = store.CreateInstance(Classes::Find(Name("Folder")), "Doors");
	REQUIRE(folder != engine::ecs::NULL_ENTITY);
	CHECK(store.Get<Tags>(folder) == nullptr);
	REQUIRE(AddTag(store, folder, Name("tagging_test.Group")));
	CHECK(HasTag(store, folder, Name("tagging_test.Group")));
	REQUIRE(RemoveTag(store, folder, Name("tagging_test.Group")));
	CHECK_FALSE(HasTag(store, folder, Name("tagging_test.Group")));

	// Something that is not an instance fails rather than aborting.
	const Entity bare = store.Create();
	CHECK_FALSE(AddTag(store, bare, Name("tagging_test.Anything")));
	CHECK_FALSE(RemoveTag(store, bare, Name("tagging_test.Anything")));
	CHECK_FALSE(HasTag(store, bare, Name("tagging_test.Anything")));
}

TEST_CASE("a full table reclaims only names nothing holds", "[scene][tagging]") {
	Store store("tagging_test");
	engine::scene::RegisterSceneComponents();
	engine::scene::RegisterSceneClasses();
	const Entity part = MadePart(store);
	const Entity camera = store.CreateInstance(Classes::Find(Name("SurfaceCamera")), "Filter");

	for (size_t index = 0; index < TagTable::MAXIMUM; index++) {
		REQUIRE(AddTag(store, part, Name("tagging_test.Slot" + std::to_string(index))));
	}

	// Slot 3 is dropped by the part but held by a camera filter; slot 7 is
	// dropped and held by nothing.
	const Name filtered("tagging_test.Slot3");
	REQUIRE(store.SetProperty(camera, Name("TagFilter"), &filtered, sizeof(Name)));
	REQUIRE(RemoveTag(store, part, filtered));
	REQUIRE(RemoveTag(store, part, Name("tagging_test.Slot7")));

	auto cursor = engine::scene::FirstTagChange(store);
	const engine::scene::TagBits bit = engine::scene::RegisterTag(store, Name("tagging_test.Late"));

	// The freed slot is reused, and nothing that still carried a bit lost it.
	CHECK(bit == (1u << 7));
	CHECK(TagsOf(store).Find(filtered) == (1u << 3));
	CHECK(TagsOf(store).Find(Name("tagging_test.Slot7")) == 0);
	CHECK(HasTag(store, part, Name("tagging_test.Slot0")));
	CHECK(store.Get<SurfaceCamera>(camera)->TagFilter == (1u << 3));

	const auto changes = engine::scene::TakeTagChanges(store, cursor);
	REQUIRE(changes.size() == 2);
	CHECK(changes[0].Kind == engine::scene::TagChangeKind::TagReleased);
	CHECK(changes[0].Tag == Name("tagging_test.Slot7"));
	CHECK(changes[1].Kind == engine::scene::TagChangeKind::TagRegistered);
	CHECK(changes[1].Tag == Name("tagging_test.Late"));

	// Full again with every bit held: refused rather than aliased.
	REQUIRE(AddTag(store, part, Name("tagging_test.Late")));
	REQUIRE(AddTag(store, part, filtered));
	CHECK(engine::scene::RegisterTag(store, Name("tagging_test.OneTooMany")) == 0);
}

TEST_CASE("an empty filter draws the world and a filtered one only its group", "[scene][tagging]") {
	// The predicate the renderer applies per instance, checked here because a
	// renderer is the one module a headless suite cannot exercise. An empty
	// filter matching everything is what makes tag filtering free for every
	// scene that does not use it.
	constexpr uint32_t REFLECTIVE = 0b01;
	constexpr uint32_t HIDDEN = 0b10;
	CHECK(MatchesTags(0, 0));
	CHECK(MatchesTags(REFLECTIVE, 0));
	CHECK(MatchesTags(HIDDEN, 0));

	CHECK(MatchesTags(REFLECTIVE, REFLECTIVE));
	CHECK(MatchesTags(REFLECTIVE | HIDDEN, REFLECTIVE));
	CHECK(MatchesTags(REFLECTIVE, REFLECTIVE | HIDDEN));
	CHECK_FALSE(MatchesTags(HIDDEN, REFLECTIVE));
	CHECK_FALSE(MatchesTags(0, REFLECTIVE));
}

TEST_CASE("a surface camera's filter is authored as names and stored as bits", "[scene][tagging]") {
	Store store("tag_filter_test");
	engine::scene::RegisterSceneComponents();
	engine::scene::RegisterSceneClasses();

	const Entity camera = store.CreateInstance(Classes::Find(Name("SurfaceCamera")), "Redirect");
	REQUIRE(camera != engine::ecs::NULL_ENTITY);

	// A camera with no filter draws the world, which is what every mirror is.
	CHECK(store.Get<SurfaceCamera>(camera)->TagFilter == 0);

	// The declared type is the contract with the binding: raw bytes through
	// `SetProperty` round-trip whatever the descriptor claims, so a property
	// declared `String` over a `core::Name` would pass and fail at the first
	// script that assigns to it.
	bool declared = false;
	for (const engine::ecs::PropertyDescriptor &property : store.PropertiesOf(camera)) {
		if (property.Name == Name("TagFilter")) {
			declared = true;
			CHECK(property.Type == engine::ecs::PropertyType::Name);
		}
	}
	CHECK(declared);

	// Registration happens where the name is written, so the draw loop never
	// sees a string.
	const Name reflective("tag_filter_test.Reflective");
	REQUIRE(store.SetProperty(camera, Name("TagFilter"), &reflective, sizeof(Name)));
	const uint32_t bit = TagsOf(store).Find(reflective);
	CHECK(bit != 0);
	CHECK(store.Get<SurfaceCamera>(camera)->TagFilter == bit);
	Name read;
	REQUIRE(store.GetProperty(camera, Name("TagFilter"), &read, sizeof(Name)));
	CHECK(read == reflective);

	// A list in a string is the whole syntax: a mask holds many and a
	// property holds one value. It round-trips in bit order.
	const Name several("tag_filter_test.Reflective, tag_filter_test.Imported");
	REQUIRE(store.SetProperty(camera, Name("TagFilter"), &several, sizeof(Name)));
	const uint32_t imported = TagsOf(store).Find(Name("tag_filter_test.Imported"));
	REQUIRE(imported != 0);
	CHECK(store.Get<SurfaceCamera>(camera)->TagFilter == (imported | bit));
	REQUIRE(store.GetProperty(camera, Name("TagFilter"), &read, sizeof(Name)));
	CHECK(read == several);

	// Spacing and empty entries are forgiving, and a stray comma does not
	// register a blank tag.
	const Name messy("  tag_filter_test.A ,, tag_filter_test.B ,  ");
	REQUIRE(store.SetProperty(camera, Name("TagFilter"), &messy, sizeof(Name)));
	CHECK(TagsOf(store).Names.size() == 4);
	CHECK(TagsOf(store).Find(Name("tag_filter_test.A")) != 0);
	CHECK(TagsOf(store).Find(Name("tag_filter_test.B")) != 0);

	// Cleared back to "everything", because that is what an empty filter means.
	const Name none;
	REQUIRE(store.SetProperty(camera, Name("TagFilter"), &none, sizeof(Name)));
	CHECK(store.Get<SurfaceCamera>(camera)->TagFilter == 0);

	// A filter that would overflow the table is refused whole: a camera left
	// with half its filter draws some of its group, which is harder to notice
	// than none of it. Every name is held by a part, so a full table has
	// nothing to reclaim, and the first new name's bit is held by the setter
	// while it assembles the mask.
	const Entity holder = MadePart(store);
	for (const Name &name : TagsOf(store).Registered()) {
		REQUIRE(AddTag(store, holder, name));
	}
	for (size_t index = TagsOf(store).Names.size(); index + 1 < TagTable::MAXIMUM; index++) {
		REQUIRE(AddTag(store, holder, Name("tag_filter_test.Fill" + std::to_string(index))));
	}
	const Name two("tag_filter_test.First, tag_filter_test.Second");
	CHECK_FALSE(store.SetProperty(camera, Name("TagFilter"), &two, sizeof(Name)));
	CHECK(store.Get<SurfaceCamera>(camera)->TagFilter == 0);
}

TEST_CASE("a replica reports the tags it adopts", "[scene][tagging]") {
	// What arrives is the row and the table, never the edge.
	Store store("tag-replica");
	const Entity part = MadePart(store);
	REQUIRE(AddTag(store, MadePart(store), Name("Early")));
	store.SetAdoptOnly(true);
	auto cursor = engine::scene::FirstTagChange(store);
	CHECK(engine::scene::TakeTagChanges(store, cursor).empty());

	const auto adopt = [&](uint32_t mask) {
		store.SetAdoptOnly(false);
		TagsOf(store).Names = {Name("Early"), Name("Door")};
		store.Set(part, Tags{mask});
		store.SetAdoptOnly(true);
		return engine::scene::TakeTagChanges(store, cursor);
	};
	auto changes = adopt(2);
	REQUIRE(changes.size() == 2);
	CHECK(changes[0].Kind == engine::scene::TagChangeKind::TagRegistered);
	CHECK(changes[1].Kind == engine::scene::TagChangeKind::InstanceAdded);
	CHECK(changes[1].Instance == part);
	CHECK(changes[1].Tag == Name("Door"));

	changes = adopt(0);
	REQUIRE(changes.size() == 1);
	CHECK(changes[0].Kind == engine::scene::TagChangeKind::InstanceRemoved);
	CHECK(engine::scene::TakeTagChanges(store, cursor).empty());
}

TEST_CASE("a replica's own tags keep clear of the authority's names", "[scene][tagging]") {
	Store store("tag-local");
	(void)MadePart(store);
	TagsOf(store).Names = {Name("Server")};
	store.SetAdoptOnly(true);
	const auto folder = Classes::Find(Name("Folder"));
	const Entity tree = store.CreatePredictedInstance(folder, "Tree");
	const Entity lamp = store.CreatePredictedInstance(folder, "Lamp");
	REQUIRE(AddTag(store, tree, Name("Tree")));
	REQUIRE(AddTag(store, lamp, Name("Lamp")));
	CHECK(store.Get<Tags>(tree)->Mask == engine::scene::TagBits{1} << 63);

	// A client's cameras filter by the same names.
	const Entity eye = store.CreatePredictedInstance(engine::scene::CameraClass(), "Eye");
	const Name shown("Tree"), hidden("Tree, Lamp");
	REQUIRE(store.SetProperty(eye, Name("ShowTags"), &shown, sizeof(Name)));
	REQUIRE(store.SetProperty(eye, Name("HideTags"), &hidden, sizeof(Name)));

	// The authority's table arrives whole, and has come to know `Tree` too.
	TagTable arrived;
	arrived.Names = {Name("Server"), Name("Tree")};
	store.SetResource(arrived);
	engine::scene::KeepLocalTags(store);
	CHECK(HasTag(store, tree, Name("Tree")));
	CHECK(store.Get<Tags>(tree)->Mask == 2);
	CHECK(HasTag(store, lamp, Name("Lamp")));
	CHECK_FALSE(HasTag(store, lamp, Name("Tree")));
	CHECK(store.Get<engine::scene::Camera>(eye)->ShowTags == 2);
	CHECK(store.Get<engine::scene::Camera>(eye)->HideTags == (2 | store.Get<Tags>(lamp)->Mask));
}

TEST_CASE("a camera shows and hides tags by name, each in its own world", "[scene][tagging]") {
	using engine::scene::Camera;
	using engine::scene::CameraDraws;
	Store store("camera_tags_test");
	engine::scene::RegisterSceneComponents();
	engine::scene::RegisterSceneClasses();
	const Entity camera = store.CreateInstance(engine::scene::CameraClass(), "Eye");
	REQUIRE(camera != engine::ecs::NULL_ENTITY);

	const auto set = [&](const char *property, const char *names) {
		const Name value(names);
		return store.SetProperty(camera, Name(property), &value, sizeof(Name));
	};
	REQUIRE(set("ShowTags", "camera_tags_test.Props, camera_tags_test.Actors"));
	REQUIRE(set("HideTags", "camera_tags_test.Ghosts"));
	const auto props = TagsOf(store).Find(Name("camera_tags_test.Props"));
	const auto ghosts = TagsOf(store).Find(Name("camera_tags_test.Ghosts"));
	REQUIRE(props != 0);
	REQUIRE(ghosts != 0);
	const Camera &lens = *store.Get<Camera>(camera);
	CHECK(CameraDraws(lens, props));
	CHECK_FALSE(CameraDraws(lens, 0));
	CHECK_FALSE(CameraDraws(lens, ghosts));
	CHECK_FALSE(CameraDraws(lens, props | ghosts));
	CHECK(CameraDraws(Camera{}, 0));
	Name read;
	REQUIRE(store.GetProperty(camera, Name("ShowTags"), &read, sizeof(Name)));
	CHECK(read == Name("camera_tags_test.Props, camera_tags_test.Actors"));

	// A tag only a camera names is still held.
	const Entity part = MadePart(store);
	for (size_t index = TagsOf(store).Names.size(); index < TagTable::MAXIMUM; ++index)
		REQUIRE(AddTag(store, part, Name("camera_tags_test.Slot" + std::to_string(index))));
	CHECK(engine::scene::RegisterTag(store, Name("camera_tags_test.OneTooMany")) == 0);
	CHECK(TagsOf(store).Find(Name("camera_tags_test.Ghosts")) == ghosts);
	REQUIRE(set("HideTags", ""));
	CHECK(store.Get<Camera>(camera)->HideTags == 0);
	CHECK(engine::scene::RegisterTag(store, Name("camera_tags_test.OneTooMany")) == ghosts);

	// The projection is an enum by name, and its sizes stay sizes.
	const Name oblique("Oblique");
	const Name fisheye("Fisheye");
	REQUIRE(store.SetProperty(camera, Name("Projection"), &oblique, sizeof(Name)));
	CHECK(store.Get<Camera>(camera)->Projection == engine::scene::CameraProjection::Oblique);
	CHECK_FALSE(store.SetProperty(camera, Name("Projection"), &fisheye, sizeof(Name)));
	REQUIRE(store.GetProperty(camera, Name("Projection"), &read, sizeof(Name)));
	CHECK(read == oblique);
	const float nothing = 0.0f;
	const float degrees = 30.0f;
	store.SetProperty(camera, Name("OrthographicSize"), &nothing, sizeof(float));
	CHECK(store.Get<Camera>(camera)->OrthographicSize > 0.0f);
	REQUIRE(store.SetProperty(camera, Name("ObliqueAngle"), &degrees, sizeof(float)));
	CHECK(std::abs(store.Get<Camera>(camera)->ObliqueAngleRadians - 0.5235988f) < 1e-5f);
}
