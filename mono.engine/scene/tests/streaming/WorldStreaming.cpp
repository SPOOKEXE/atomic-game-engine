// Which cell an authored subtree belongs to, what is declared for it, and who
// asks for cells.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <limits>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.scene.worldstreaming")
TEST_DEPENDS("engine.scene.services")

using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::world::CellCoordinate;
using engine::world::CellSpan;
using namespace engine::scene;

namespace {
	struct StreamedWorld {
		Store World{"Town"};
		Entity Workspace;
		Entity Service;

		StreamedWorld() {
			RegisterSceneComponents();
			RegisterSceneClasses();
			Workspace = InstallServices(World);
			Service = WorldStreamingServiceOf(World);
			REQUIRE(Service != NULL_ENTITY);
			REQUIRE(Set(Service, "CellSize", Vector3{10.0f, 10.0f, 10.0f}));
		}

		template <class T> bool Set(Entity instance, std::string_view property, const T &value) {
			return World.SetProperty(instance, Name(property), &value, sizeof(T));
		}
		template <class T> T Get(Entity instance, std::string_view property) {
			T value{};
			REQUIRE(World.GetProperty(instance, Name(property), &value, sizeof(T)));
			return value;
		}
		Entity Make(std::string_view klass, std::string_view name, Entity parent) {
			const Entity made = World.CreateInstance(Classes::Find(Name(klass)), name);
			REQUIRE(made != NULL_ENTITY);
			REQUIRE(World.SetParent(made, parent));
			return made;
		}
		Entity Part(std::string_view name, Entity parent, Vector3 at, Vector3 half = {0.5f, 0.5f, 0.5f}) {
			const Entity part = Make("Part", name, parent);
			World.GetMutable<Transform>(part)->Frame.Position = at;
			World.GetMutable<Bounds>(part)->HalfExtent = half;
			return part;
		}
		const CellCoordinate *Home(Entity instance) {
			const CellMember *member = World.Get<CellMember>(instance);
			return member == nullptr ? nullptr : &member->Home;
		}
	};
}

TEST_CASE("a subtree belongs whole to the cell its pivot is in", "[scene][streaming]") {
	StreamedWorld town;
	Store &store = town.World;
	const Entity folder = town.Make("Folder", "Props", town.Workspace);
	const Entity crate = town.Part("Crate", folder, {5.0f, 5.0f, 5.0f});
	const Entity negative = town.Part("Far", folder, {-0.5f, 5.0f, -0.5f}, {0.1f, 0.1f, 0.1f});

	// A model that was never placed is where its parts are, and they go with it.
	const Entity house = town.Make("Model", "House", town.Workspace);
	const Entity wall = town.Part("Wall", house, {22.0f, 2.0f, 2.0f});
	const Entity roof = town.Part("Roof", house, {38.0f, 2.0f, 2.0f});

	const Entity sky = town.Make("Folder", "Global", town.Workspace);
	REQUIRE(town.Set(sky, "StreamingMode", Name("AlwaysLoaded")));
	const Entity global = town.Part("Sun", sky, {5.0f, 5.0f, 5.0f});
	const Entity map = town.Make("Model", "Map", town.Workspace);
	REQUIRE(town.Set(map, "StreamingMode", Name("Children")));
	const Entity tree = town.Part("Tree", map, {55.0f, 5.0f, 5.0f});
	CHECK_FALSE(town.Set(map, "StreamingMode", Name("Sometimes")));
	const Entity npc = town.Make("Model", "Npc", town.Workspace);
	(void)town.Make("Humanoid", "Humanoid", npc);
	(void)town.Part("Body", npc, {5.0f, 5.0f, 5.0f});

	const CellAssignment first = AssignCells(store);
	CHECK(first.Members == 4);
	CHECK(first.Covering == 1);
	CHECK(first.Unplaced == 0);
	REQUIRE(town.Home(crate) != nullptr);
	CHECK(*town.Home(crate) == CellCoordinate{0, 0, 0});
	CHECK(*town.Home(negative) == CellCoordinate{-1, 0, -1});
	CHECK(*town.Home(house) == CellCoordinate{3, 0, 0});
	CHECK(*town.Home(tree) == CellCoordinate{5, 0, 0});
	for (const Entity outside : {folder, wall, roof, sky, global, map, npc})
		CHECK(town.Home(outside) == nullptr);
	CHECK(CellRootOf(store, roof) == house);
	CHECK(CellRootOf(store, global) == NULL_ENTITY);
	REQUIRE(store.Get<CellCoverage>(house) != nullptr);
	CHECK(store.Get<CellCoverage>(house)->Span == CellSpan{{2, 0, 0}, {3, 0, 0}});

	// Nothing that is right already is written again.
	const uint64_t version = store.ComponentMutationVersion(engine::ecs::Components::Of<CellMember>());
	(void)AssignCells(store);
	CHECK(store.ComponentMutationVersion(engine::ecs::Components::Of<CellMember>()) == version);

	// A model that leaves the cells loses both rows.
	REQUIRE(town.Set(house, "StreamingMode", Name("AlwaysLoaded")));
	store.GetMutable<Transform>(crate)->Frame.Position = {1.0e12f, 0.0f, 0.0f};
	const CellAssignment second = AssignCells(store);
	CHECK(second.Unplaced == 1);
	CHECK(town.Home(house) == nullptr);
	CHECK_FALSE(store.Has<CellCoverage>(house));
	CHECK(town.Home(crate) == nullptr);
}

TEST_CASE("what comes and goes is every subtree with a place", "[scene][streaming]") {
	StreamedWorld town;
	Store &store = town.World;
	const Entity crate = town.Part("Crate", town.Workspace, {5.0f, 5.0f, 5.0f});
	const Entity wide = town.Part("Wide", town.Workspace, {15.0f, 5.0f, 5.0f}, {12.0f, 1.0f, 1.0f});
	const Entity bush = town.Part("Bush", town.Workspace, {25.0f, 5.0f, 5.0f});
	const Entity tower = town.Part("Tower", town.Workspace, {35.0f, 5.0f, 5.0f});
	const Entity sky = town.Make("Folder", "Global", town.Workspace);
	REQUIRE(town.Set(sky, "StreamingMode", Name("AlwaysLoaded")));
	(void)town.Part("Sun", sky, {5.0f, 5.0f, 5.0f});
	DeclareCells(store);
	StreamingIndex index;
	BuildStreamingIndex(store, index);
	REQUIRE(index.Rows.size() == 4);
	REQUIRE(town.Set(index.Rows[2], "Policy", Name("PresentationOnly")));
	REQUIRE(town.Set(index.Rows[2], "Bundle", Name("cells/Town/2.acell")));
	REQUIRE(town.Set(index.Rows[2], "BundleRoot", std::string(64, 'a')));
	REQUIRE(town.Set(index.Rows[3], "Policy", Name("AlwaysLoaded")));

	// Made by a script after the cells were settled, and a character.
	const Entity thrown = town.Make("Model", "Thrown", town.Workspace);
	const Entity stone = town.Part("Stone", thrown, {-5.0f, 5.0f, 5.0f});
	const Entity npc = town.Make("Model", "Npc", town.Workspace);
	(void)town.Make("Humanoid", "Humanoid", npc);
	const Entity body = town.Part("Body", npc, {45.0f, 5.0f, 5.0f});

	std::vector<StreamedSubtree> all;
	const auto find = [&](Entity root) -> const StreamedSubtree * {
		for (const StreamedSubtree &subtree : all)
			if (subtree.Root == root) return &subtree;
		return nullptr;
	};
	CollectStreamedSubtrees(store, all);
	CHECK(all.size() == 5);
	CHECK(find(tower) == nullptr);
	CHECK(find(sky) == nullptr);
	for (const Entity root : {crate, wide, bush, thrown, npc})
		REQUIRE(find(root) != nullptr);
	CHECK(find(crate)->Lead == crate);
	CHECK_FALSE(find(crate)->Coverage.has_value());
	CHECK(find(wide)->Coverage == CellSpan{{0, 0, 0}, {2, 0, 0}});
	CHECK(find(thrown)->Lead == stone);
	CHECK(find(thrown)->Pivot.X == -5.0f);
	CHECK(find(npc)->Lead == body);
	CHECK(find(npc)->Pivot.X == 45.0f);
	CHECK_FALSE(find(bush)->Withheld);

	// Scenery is held back only once the host has settled that viewers have it.
	StreamingSettings settings = StreamingSettingsOf(store);
	settings.SceneryFromBundles = true;
	store.Set(town.Service, settings);
	CollectStreamedSubtrees(store, all);
	for (const StreamedSubtree &subtree : all)
		CHECK(subtree.Withheld == (subtree.Root == bush));
}

TEST_CASE("declared cells follow what is in them and keep what an author set", "[scene][streaming]") {
	StreamedWorld town;
	Store &store = town.World;
	const Entity first = town.Part("First", town.Workspace, {5.0f, 5.0f, 5.0f});
	const Entity wide = town.Part("Wide", town.Workspace, {15.0f, 5.0f, 5.0f}, {12.0f, 1.0f, 1.0f});
	const CellAssignment declared = DeclareCells(store);
	CHECK(declared.Declared == 2);
	CHECK(DeclareCells(store).Declared == 0);

	StreamingIndex index;
	BuildStreamingIndex(store, index);
	REQUIRE(index.Names == std::vector<std::string>{"Town/cell/0/0/0", "Town/cell/1/0/0"});
	CHECK(index.Refused == 0);
	REQUIRE(index.Reaches.size() == 1);
	CHECK(index.Reaches[0].Cell == 1);
	CHECK(index.Reaches[0].Span == CellSpan{{0, 0, 0}, {2, 0, 0}});
	CHECK(index.ByCoordinate.Find({1, 0, 0}) == 1u);

	// One cell an author edited, one they did not, both emptied.
	const uint64_t version = StreamingDeclarationVersion(store);
	REQUIRE(town.Set(index.Rows[0], "Policy", Name("AlwaysLoaded")));
	CHECK(StreamingDeclarationVersion(store) != version);
	CHECK_FALSE(town.Set(index.Rows[0], "Policy", Name("Never")));
	store.DestroyInstance(first);
	store.DestroyInstance(wide);
	const CellAssignment emptied = DeclareCells(store);
	CHECK(emptied.Removed == 1);
	BuildStreamingIndex(store, index);
	REQUIRE(index.Rows.size() == 1);
	CHECK(index.Cells[0].Policy == engine::world::CellPolicy::AlwaysLoaded);

	// A second cell at one coordinate is refused and the first one stands.
	const Entity twin = town.Make("StreamingCell", "Twin", town.Service);
	BuildStreamingIndex(store, index);
	CHECK(index.Refused == 1);
	REQUIRE(index.Rows.size() == 1);
	CHECK(index.Rows[0] != twin);
}

TEST_CASE("streaming properties refuse what is not a cell or a setting", "[scene][streaming]") {
	StreamedWorld town;
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const Entity cell = town.Make("StreamingCell", "Cell", town.Service);
	CHECK(town.Set(cell, "Coordinate", Vector3{-12.0f, 0.0f, 7.0f}));
	CHECK(town.Get<Vector3>(cell, "ReachMinimum") == Vector3{-12.0f, 0.0f, 7.0f});
	for (const Vector3 bad :
		 {Vector3{0.5f, 0.0f, 0.0f}, Vector3{nan, 0.0f, 0.0f}, Vector3{2.0e6f, 0.0f, 0.0f}})
		CHECK_FALSE(town.Set(cell, "Coordinate", bad));
	const std::string root(64, 'a');
	CHECK(town.Set(cell, "BundleRoot", root));
	CHECK(town.Get<std::string>(cell, "BundleRoot") == root);
	CHECK_FALSE(town.Set(cell, "BundleRoot", std::string(64, 'G')));
	CHECK_FALSE(town.Set(cell, "BundleRoot", std::string("ab")));
	CHECK_FALSE(town.Set(town.Service, "CellSize", Vector3{1.0f, 10.0f, 10.0f}));

	// Settings from the wire are raw bytes, so reading them is what holds them
	// inside the limits.
	StreamingSettings hostile;
	hostile.CellSize = {nan, 0.0f, 1.0e30f};
	hostile.LeaveRange = -1.0f;
	hostile.MaximumActiveCells = -5;
	hostile.GraceSeconds = nan;
	town.World.Set(town.Service, hostile);
	const StreamingSettings read = StreamingSettingsOf(town.World);
	CHECK(StreamingGridOf(town.World).IsValid());
	CHECK(read.LeaveRange >= read.StreamingRange);
	CHECK(read.MaximumActiveCells == 1);
	CHECK(read.GraceSeconds == StreamingSettings{}.GraceSeconds);
	// A client's copy of the world has another name. The cells have the same one.
	CHECK(StreamedPlaceOf(town.World) == "Town");
	SetStreamedPlace(town.World, Name("Harbour"));
	engine::core::ByteWriter sent;
	const auto &settings =
		engine::ecs::Components::Describe(engine::ecs::Components::Of<StreamingSettings>());
	settings.Write(sent, town.World.Get<StreamingSettings>(town.Service), 1);
	const auto receive = [&](std::span<const std::byte> bytes) {
		engine::core::ByteReader reader(bytes);
		StreamingSettings row;
		settings.Read(reader, &row, 1);
		if (reader.Failed() || !reader.AtEnd()) return false;
		town.World.Set(town.Service, row);
		return true;
	};
	town.World.Set(town.Service, StreamingSettings{});
	REQUIRE(receive(sent.Bytes()));
	CHECK(StreamedPlaceOf(town.World) == "Harbour");
	CHECK_FALSE(receive(std::span(sent.Bytes()).first(sent.Bytes().size() - 1)));
	// Nothing looks at a number on the way in, so reading the settings does.
	const StreamingSettings usual;
	const float infinity = std::numeric_limits<float>::infinity();
	const auto fades = [&](float value, float fade, float far) {
		StreamingSettings wild;
		wild.PlaceholderFade = wild.FarPlaceholderRange = value;
		engine::core::ByteWriter wire;
		settings.Write(wire, &wild, 1);
		REQUIRE(receive(wire.Bytes()));
		const StreamingSettings clamped = StreamingSettingsOf(town.World);
		CHECK(clamped.PlaceholderFade == fade);
		CHECK(clamped.FarPlaceholderRange == far);
	};
	for (const float bad : {nan, infinity, -infinity})
		fades(bad, usual.PlaceholderFade, usual.FarPlaceholderRange);
	fades(-3.0f, 0.0f, 0.0f);
	fades(1.0e30f, 10.0f, engine::world::cell_limits::RANGE);
	REQUIRE(receive(sent.Bytes()));
	std::vector<std::byte> flipped(sent.Bytes().begin(), sent.Bytes().end());
	flipped[offsetof(StreamingSettings, Enabled)] = std::byte{2};
	CHECK_FALSE(receive(flipped));
	SetStreamedPlace(town.World, {});

	// A declaration out of range fails the whole snapshot.
	StreamingCellDeclaration declaration = *town.World.Get<StreamingCellDeclaration>(cell);
	const auto &type =
		engine::ecs::Components::Describe(engine::ecs::Components::Of<StreamingCellDeclaration>());
	const auto reads = [&](const StreamingCellDeclaration &row) {
		engine::core::ByteWriter writer;
		type.Write(writer, &row, 1);
		engine::core::ByteReader reader(writer.Bytes());
		StreamingCellDeclaration out;
		type.Read(reader, &out, 1);
		return reader.AtEnd() && out.Coordinate == row.Coordinate && out.Root == row.Root;
	};
	CHECK(reads(declaration));
	declaration.Coordinate.X = 1 << 24;
	CHECK_FALSE(reads(declaration));
}

TEST_CASE("only scenery may be rebuilt by a client", "[scene][streaming]") {
	StreamedWorld town;
	const Entity model = town.Make("Model", "Bush", town.Workspace);
	const Entity leaf = town.Part("Leaf", model, {});
	REQUIRE(town.Set(leaf, "Anchored", true));
	CHECK_FALSE(IsSceneryOnly(town.World, model));
	Collider *collider = town.World.GetMutable<Collider>(leaf);
	REQUIRE(collider != nullptr);
	collider->Trigger = true;
	collider->CanQuery = false;
	collider->TouchDisabled = true;
	CHECK(IsSceneryOnly(town.World, model));
	REQUIRE(town.Set(leaf, "Anchored", false));
	CHECK_FALSE(IsSceneryOnly(town.World, model));
}

TEST_CASE("leases are bounded, owned and run out", "[scene][streaming]") {
	StreamedWorld town;
	Store &store = town.World;
	const Entity player = town.Make("Player", "Ada", NULL_ENTITY);
	StreamingLease lease;
	lease.Owner = player;
	lease.HalfExtent = {50.0f, 50.0f, 50.0f};
	const uint32_t first = TakeStreamingLease(store, lease, 0.1f);
	REQUIRE(first != 0);
	CHECK_FALSE(ReleaseStreamingLease(store, first, NULL_ENTITY));

	StreamingLease wide = lease;
	wide.HalfExtent.X = MAXIMUM_LEASE_HALF_EXTENT * 2.0f;
	CHECK(TakeStreamingLease(store, wide, 1.0f) == 0);
	CHECK(TakeStreamingLease(store, lease, std::numeric_limits<float>::infinity()) == 0);
	CHECK(TakeStreamingLease(store, lease, -1.0f) == 0);
	for (size_t taken = 1; taken < MAXIMUM_LEASES_PER_OWNER; taken++)
		REQUIRE(TakeStreamingLease(store, lease, 600.0f) != 0);
	CHECK(TakeStreamingLease(store, lease, 600.0f) == 0);

	std::vector<engine::world::InterestSource> sources;
	AppendLeaseInterest(store, NULL_ENTITY, false, sources);
	CHECK(sources.empty());
	AppendLeaseInterest(store, player, false, sources);
	CHECK(sources.size() == MAXIMUM_LEASES_PER_OWNER);

	for (int tick = 0; tick < 10; tick++)
		store.AdvanceTick(1.0f / 60.0f);
	ExpireStreamingLeases(store);
	CHECK(store.Resource<StreamingLeases>()->Leases.size() == MAXIMUM_LEASES_PER_OWNER - 1);
	store.DestroyInstance(player);
	ExpireStreamingLeases(store);
	CHECK(store.Resource<StreamingLeases>()->Leases.empty());
}

TEST_CASE("the live camera asks for what it sees and hears", "[scene][streaming]") {
	StreamedWorld town;
	Store &store = town.World;
	store.RemoveResource<ActiveCamera>();
	std::vector<engine::world::InterestSource> sources;
	AppendViewerInterest(store, StreamingSettingsOf(store), false, sources);
	CHECK(sources.empty());

	const Entity camera = town.Make("Camera", "Eye", town.Workspace);
	store.GetMutable<Transform>(camera)->Frame.Position = {100.0f, 0.0f, 0.0f};
	ActiveCamera live;
	live.Entity = camera;
	live.AspectRatio = 16.0f / 9.0f;
	store.SetResource(live);
	AppendViewerInterest(store, StreamingSettingsOf(store), false, sources);
	REQUIRE(sources.size() == 2);
	CHECK(sources[0].Kind == engine::world::InterestKind::Camera);
	CHECK(sources[0].Position.X == 100.0f);
	CHECK(sources[0].Forward.Z < -0.99f);
	CHECK(sources[0].ConeCosine > 0.4f);
	CHECK(sources[0].ConeCosine < 0.75f);
	CHECK(sources[1].Kind == engine::world::InterestKind::Audio);
	CHECK_FALSE(Includes(sources[0].Needs, engine::world::CellNeed::Simulation));

	sources.clear();
	AppendViewerInterest(store, StreamingSettingsOf(store), true, sources);
	REQUIRE(sources.size() == 1);
	CHECK(sources[0].Class == engine::world::CellPriority::Speculative);
}
