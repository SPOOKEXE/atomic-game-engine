// Pads and roads: level where they say so, no steeper than they may be, nothing anywhere
// else, and the same on every machine.

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainWorks.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <functional>
#include <limits>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::scene;

TEST_SUITE_ID("engine.scene.terrainworks");
TEST_DEPENDS("engine.scene.rivernetwork");
TEST_TIER("fast");

namespace {
	constexpr float NONE = std::numeric_limits<float>::quiet_NaN();
	constexpr float ENDLESS = std::numeric_limits<float>::infinity();

	// Hills of one kind, steeper than any road: 40 m up and down over 250 m.
	float Hills(const void *, double x, double z) {
		const auto wave = [](double at) {
			const double part = at - std::floor(at), up = part * (1.0 - part) * 4.0;
			return int64_t(std::floor(at)) % 2 == 0 ? up : -up;
		};
		return float(80.0 + 40.0 * wave(x / 125.0) + 25.0 * wave(z / 170.0));
	}

	std::shared_ptr<const TerrainWorks>
	Made(const std::vector<TerrainPad> &pads, const std::vector<TerrainRoad> &roads) {
		return TerrainWorks::Make(pads, roads, Hills, nullptr, nullptr);
	}
	float Shaped(const TerrainWorks &works, double x, double z) {
		return works.Shape(x, z, Hills(nullptr, x, z));
	}

	TerrainRoad Winding() {
		TerrainRoad road;
		road.Points = {
			{-600.0f, -80.0f},
			{-420.0f, 60.0f},
			{-200.0f, -40.0f},
			{0.0f, 0.0f},
			{260.0f, 180.0f},
			{300.0f, 420.0f}
		};
		road.Width = 5.0f;
		road.Grade = 0.12f;
		road.Layer = 5;
		return road;
	}
}

TEST_CASE("a pad is level and a road climbs no more than it may", "[scene][terrain]") {
	TerrainPad pad;
	pad.Position = {40.0f, 0.0f, 90.0f};
	pad.Size = {30.0f, 18.0f};
	pad.Turn = 30.0f;
	pad.Layer = 4;
	TerrainPad set = pad;
	set.Position = {-900.0f, 65.5f, 300.0f};
	set.FollowsGround = false;
	const auto works = Made({pad, set}, {Winding()});
	REQUIRE(works != nullptr);
	REQUIRE(works->Pads().size() == 2);
	for (const TerrainWorks::Pad &place : works->Pads()) {
		INFO("pad at " << place.X << ", " << place.Z << " lies at " << place.Y);
		// Up to its edge, along its own two sides.
		float most = 0.0f;
		for (int along = -9; along <= 9; ++along)
			for (int across = -9; across <= 9; ++across) {
				const double atX = along * 0.1 * place.HalfX, atZ = across * 0.1 * place.HalfZ;
				if (std::abs(along) > 7 && std::abs(across) > 7) continue;
				const double x = place.X + atX * place.TurnX - atZ * place.TurnZ;
				const double z = place.Z + atX * place.TurnZ + atZ * place.TurnX;
				most = std::max(most, std::abs(Shaped(*works, x, z) - place.Y));
				CHECK(works->CoverAt(x, z).Away < 0.0f);
			}
		CHECK(most < 0.01f);
	}
	const auto given = std::ranges::find(works->Pads(), -900.0f, &TerrainWorks::Pad::X);
	REQUIRE(given != works->Pads().end());
	CHECK(given->Y == 65.5f);
	// It is turned as a part is: its own x points towards -Z for a turn to the left.
	const auto turned = std::ranges::find(works->Pads(), 40.0f, &TerrainWorks::Pad::X);
	CHECK(std::abs(turned->TurnX - 0.8660254f) < 1.0e-5f);
	CHECK(std::abs(turned->TurnZ + 0.5f) < 1.0e-5f);

	REQUIRE(works->Roads().size() == 1);
	const TerrainWorks::Road &road = works->Roads()[0];
	const auto line = works->Points().subspan(road.First, road.Count);
	CHECK(line.size() > 250);
	double steepest = 0.0, hill = 0.0, off = 0.0, along = 0.0, across = 0.0;
	for (size_t at = 1; at < line.size(); ++at) {
		const double way =
			std::hypot(double(line[at].X) - line[at - 1].X, double(line[at].Z) - line[at - 1].Z);
		REQUIRE(way < 1.5 * TerrainWorks::STEP);
		steepest = std::max(steepest, std::abs(double(line[at].Y) - line[at - 1].Y) / way);
		hill = std::max(
			hill,
			std::abs(
				double(Hills(nullptr, line[at].X, line[at].Z)) -
				Hills(nullptr, line[at - 1].X, line[at - 1].Z)
			) / way
		);
		// The ground is where the road says, with the crown, and level from side to side.
		off = std::max(off, std::abs(double(Shaped(*works, line[at].X, line[at].Z)) - line[at].Y));
		const double sideX = (double(line[at].Z) - line[at - 1].Z) / way,
					 sideZ = -(double(line[at].X) - line[at - 1].X) / way;
		const double left = Shaped(*works, line[at].X + 2.0 * sideX, line[at].Z + 2.0 * sideZ),
					 right = Shaped(*works, line[at].X - 2.0 * sideX, line[at].Z - 2.0 * sideZ);
		across = std::max(across, std::abs(left - right));
		along = std::max(
			along,
			std::abs(
				double(Shaped(*works, line[at].X, line[at].Z)) -
				Shaped(*works, line[at - 1].X, line[at - 1].Z)
			) / way
		);
	}
	INFO("hills " << hill << ", road " << steepest << ", ground along it " << along << ", across " << across);
	CHECK(hill > 0.5);
	CHECK(steepest <= 0.1201);
	CHECK(along < 0.14);
	CHECK(off < 0.2);
	CHECK(across < 0.25);
	// No step anywhere in the ground round both.
	double jump = 0.0;
	for (double x = -650.0; x < 350.0; x += 7.0)
		for (double z = -150.0; z < 450.0; z += 7.0)
			jump =
				std::max(jump, std::abs(double(Shaped(*works, x + 0.05, z)) - Shaped(*works, x, z)) / 0.05);
	CHECK(jump < 4.0);
	// Elsewhere the land is as it was, to the bit.
	for (const double far : {1500.0, -1.0e7, 1.0e300, double(NONE)})
		CHECK(works->Shape(far, 0.0, 12.0f) == 12.0f);
	CHECK(works->CoverAt(1500.0, 0.0).Share == 0.0f);

	// A road is thinner where the wheels do not go, and paved it is not.
	TerrainRoad paved = Winding();
	paved.Wear = 0.0f;
	const auto hard = Made({}, {paved}), worn = Made({}, {Winding()});
	const TerrainWorks::Point &middle = hard->Points()[hard->Roads()[0].Count / 3];
	CHECK(hard->CoverAt(middle.X, middle.Z).Share == 1.0f);
	CHECK(worn->CoverAt(middle.X, middle.Z).Share < 0.8f);
	// Between the ruts nearly all is grass, which is what makes them two. A little gravel stays,
	// or the way would be two roads.
	CHECK(worn->CoverAt(middle.X, middle.Z).Share > 0.05f);
}

TEST_CASE(
	"a worn road runs out narrow in the open and meets a pad or a road at its width", "[scene][terrain]"
) {
	TerrainRoad road = Winding();
	road.Wear = 0.8f;
	const auto covered = [](const TerrainWorks &works, size_t of) {
		const auto &way = works.Roads()[of];
		const auto line = works.Points().subspan(way.First, way.Count);
		CHECK(line[line.size() / 2].Covered == 1.0f);
		return std::array{line.front().Covered, line.back().Covered};
	};
	const auto alone = Made({}, {road});
	const auto ends = covered(*alone, 0);
	CHECK(ends[0] < 0.4f);
	CHECK(ends[1] == ends[0]);
	// Its layer and what it keeps from growing get narrow together, and its ground does not.
	const TerrainWorks::Point &end = alone->Points().back();
	CHECK(alone->CoverAt(end.X + 1.6, end.Z).Away > 0.5f);
	const auto &middle = alone->Points()[alone->Points().size() / 2];
	CHECK(alone->CoverAt(middle.X + 1.6, middle.Z).Away < 0.0f);

	TerrainPad pad;
	pad.Position = {300.0f, 0.0f, 432.0f};
	pad.Size = {16.0f, 16.0f};
	TerrainRoad wide = road;
	wide.Points = {{-600.0f, -200.0f}, {-604.0f, 200.0f}};
	wide.Width = 8.0f;
	const auto met = covered(*Made({pad}, {road, wide}), 1);
	CHECK(met[0] == 1.0f);
	CHECK(met[1] == 1.0f);

	road.Wear = 0.0f;
	CHECK(covered(*Made({}, {road}), 0) == std::array{1.0f, 1.0f});
	// One that comes back to where it began has no end.
	road.Wear = 1.0f;
	road.Points = {{0.0f, 0.0f}, {90.0f, 0.0f}, {90.0f, 90.0f}, {0.0f, 90.0f}, {0.0f, 0.0f}};
	CHECK(covered(*Made({}, {road}), 0) == std::array{1.0f, 1.0f});
}

TEST_CASE("works are the same whoever made them first, and nonsense makes none", "[scene][terrain]") {
	TerrainPad pad;
	pad.Position = {30.0f, 0.0f, 10.0f};
	TerrainPad beside = pad;
	beside.Position = {44.0f, 0.0f, 22.0f};
	TerrainRoad side = Winding();
	side.Width = 3.0f;
	side.Points = {{-200.0f, 300.0f}, {-120.0f, -30.0f}, {-60.0f, -300.0f}};
	const auto one = Made({pad, beside}, {Winding(), side}), other = Made({beside, pad}, {side, Winding()});
	CHECK(one->Signature() == other->Signature());
	uint64_t hash = 1;
	for (double x = -700.0; x < 400.0; x += 13.0)
		for (double z = -320.0; z < 440.0; z += 11.0) {
			const float height = Shaped(*one, x, z);
			REQUIRE(height == Shaped(*other, x, z));
			hash = TerrainMix(hash, std::bit_cast<uint32_t>(height));
		}
	// Worked out on one machine, as the hashes of the rivers are.
	CHECK(hash == 0xce8e2479a33e91d2ull);
	// Where two roads cross the narrow one comes to the wide one's height.
	const TerrainWorks::Road &narrow = one->Roads()[1];
	CHECK(narrow.Half == 1.5f);
	CHECK(one->RoadOf(TerrainRoadSignature(side)) == 1);
	CHECK(one->RoadOf(12345) == -1);

	// A signature of a place changes with what reaches it and with nothing else.
	TerrainPad moved = beside;
	moved.Position.X += 1.0f;
	const auto later = Made({pad, moved}, {Winding(), side});
	CHECK(one->Signature() != later->Signature());
	CHECK(one->SignatureOver({20.0, 0.0}, {60.0, 40.0}) != later->SignatureOver({20.0, 0.0}, {60.0, 40.0}));
	CHECK(
		one->SignatureOver({-650.0, -150.0}, {-500.0, 0.0}) ==
		later->SignatureOver({-650.0, -150.0}, {-500.0, 0.0})
	);
	CHECK(one->SignatureOver({900.0, 900.0}, {999.0, 999.0}) == 0);

	CHECK(Made({}, {}) == nullptr);
	TerrainRoad none;
	none.Points = {{5.0f, 5.0f}, {NONE, 3.0f}, {5.0f, 5.01f}, {ENDLESS, -ENDLESS}};
	CHECK(SanitizedRoad(none).Points.size() == 1);
	CHECK(Made({}, {none}) == nullptr);
	TerrainPad bad;
	bad.Position = {NONE, ENDLESS, 1.0e30f};
	bad.Size = {0.0f, -NONE};
	bad.Turn = 1.0e20f;
	bad.Rounding = -3.0f;
	bad.Blend = 0.0f;
	bad.Layer = 9000;
	const TerrainPad clean = SanitizedPad(bad);
	CHECK(clean.Position.Z == WORK_PLACE[1]);
	CHECK(clean.Size.X == PAD_SIZE[0]);
	CHECK(clean.Layer == int32_t(MAXIMUM_TERRAIN_LAYERS) - 1);
	CHECK(clean.Turn >= 0.0f);
	CHECK(clean.Turn < 360.0f);
	CHECK(SanitizedPad(clean) == clean);
	const auto odd = Made({bad}, {});
	REQUIRE(odd != nullptr);
	CHECK(std::isfinite(Shaped(*odd, clean.Position.X, clean.Position.Z)));
	// Thousands of points: the first of them count, and they stay cheap to look up.
	TerrainRoad long_;
	for (int at = 0; at < 9000; ++at)
		long_.Points.push_back({float(at % 90) * 40.0f, float(at / 90) * 30.0f});
	const auto wide = Made({}, {long_});
	REQUIRE(wide != nullptr);
	CHECK(wide->Points().size() <= 8192 + MAXIMUM_ROAD_POINTS);
	CHECK(std::isfinite(Shaped(*wide, 500.0, 200.0)));
}

TEST_CASE("the points of a road read back as they were written", "[scene][terrain]") {
	std::vector<core::Vector2> points{{0.1f, -3.0e-7f}, {1234.5678f, -75000.0f}, {3.0f, 4.0f}}, read;
	const std::string text = WriteRoadPoints(points);
	REQUIRE(ReadRoadPoints(text, read));
	CHECK(read == points);
	REQUIRE(ReadRoadPoints(" 1, 2 ;\n3,4; ", read));
	CHECK(read == std::vector<core::Vector2>{{1.0f, 2.0f}, {3.0f, 4.0f}});
	REQUIRE(ReadRoadPoints("", read));
	CHECK(read.empty());
	for (const std::string_view wrong : {"1", "1,2,3", "1;2", "a,b", "nan,1", "1,inf", "1,2 3,4", "1e99,2"}) {
		INFO(wrong);
		CHECK_FALSE(ReadRoadPoints(wrong, read));
	}
	std::string more;
	for (size_t at = 0; at <= MAXIMUM_ROAD_POINTS; ++at)
		more += "1,2;";
	CHECK_FALSE(ReadRoadPoints(more, read));
}

TEST_CASE("the ground of a world has the pads and roads under its Terrain", "[scene][terrain]") {
	ecs::Store store("works");
	(void)InstallServices(store);
	const ecs::Entity terrain = TerrainInstanceOf(store);
	{
		Terrain &recipe = *store.GetMutable<Terrain>(terrain);
		recipe.Generator = core::Name("Hills");
		recipe.VerticalExtent = 60.0f;
		recipe.Enabled = true;
		store.GetMutable<SmoothTerrain>(terrain)->Smooth = true;
	}
	const TerrainSnapshot plain = TerrainSnapshotOf(store);
	CHECK(plain.Works == nullptr);
	CHECK(plain.Recipe == plain.Land);

	const ecs::Entity road = store.CreateInstance(ecs::Classes::Find(core::Name("TerrainRoad")), "Road");
	const std::string points = "-300,-20;0,40;300,-60";
	REQUIRE(store.SetProperty(road, core::Name("Points"), &points, sizeof(points)));
	const std::string wrong = "somewhere";
	CHECK_FALSE(store.SetProperty(road, core::Name("Points"), &wrong, sizeof(wrong)));
	std::string told;
	REQUIRE(store.GetProperty(road, core::Name("Points"), &told, sizeof(told)));
	CHECK(told == points);
	// Without a parent it is no part of the ground, and in a folder of it it is.
	CHECK(TerrainSnapshotOf(store).Works == nullptr);
	const ecs::Entity folder = store.CreateInstance(ecs::Classes::Find(core::Name("Folder")), "Roads");
	REQUIRE(store.SetParent(folder, terrain));
	REQUIRE(store.SetParent(road, folder));
	const TerrainSnapshot with = TerrainSnapshotOf(store);
	REQUIRE(with.Works != nullptr);
	CHECK(with.Land == plain.Land);
	CHECK(with.Recipe != plain.Recipe);
	// Made once, and again only when a number changes.
	CHECK(TerrainSnapshotOf(store).Works == with.Works);
	CHECK(with.RecipeOver({-50.0, -50.0}, {50.0, 50.0}) != plain.Recipe);
	CHECK(with.RecipeOver({5000.0, 5000.0}, {5100.0, 5100.0}) == plain.Recipe);
	// Every reader of the ground sees it: two metres beside its middle is the road's height.
	const TerrainWorks::Point &middle = with.Works->Points()[with.Works->Points().size() / 2];
	const TerrainField field = with.Field();
	CHECK(std::abs(field.Ground(field.Context, middle.X, middle.Z) - middle.Y) < 0.2f);
	TerrainFooting under;
	REQUIRE(TerrainFootingAt(with, middle.X, middle.Z, under));
	CHECK(std::abs(under.Height - middle.Y) < 0.6);

	store.GetMutable<TerrainRoad>(road)->Width = 9.0f;
	const TerrainSnapshot wider = TerrainSnapshotOf(store);
	CHECK(wider.Recipe != with.Recipe);
	REQUIRE(wider.Works->Roads().size() == 1);
	CHECK(wider.Works->Roads()[0].Half == 4.5f);
	// A copy of the world has the same road.
	core::ByteWriter writer;
	REQUIRE(store.Save(writer));
	ecs::Store copy("copy");
	core::ByteReader reader(writer.Bytes());
	REQUIRE(copy.Load(reader));
	CHECK(TerrainSnapshotOf(copy).Recipe == wider.Recipe);
	store.Destroy(road);
	CHECK(TerrainSnapshotOf(store).Recipe == plain.Recipe);
}

// A script asks for the ground tens of thousands of times a frame, over dozens of roads.
TEST_CASE("the ground of a world is worked out again only for what shapes it", "[scene][terrain]") {
	ecs::Store store("asked often");
	(void)InstallServices(store);
	const ecs::Entity terrain = TerrainInstanceOf(store);
	const auto named = [&](const char *klass, ecs::Entity parent) {
		const ecs::Entity made = store.CreateInstance(ecs::Classes::Find(core::Name(klass)), klass);
		REQUIRE(store.SetParent(made, parent));
		return made;
	};
	const auto recipe = [&]() -> Terrain & { return *store.GetMutableImmediate<Terrain>(terrain); };
	recipe().Generator = core::Name("Hills");
	recipe().VerticalExtent = 60.0f;
	recipe().Enabled = true;
	store.GetMutableImmediate<SmoothTerrain>(terrain)->Smooth = true;
	const ecs::Entity outer = named("Folder", terrain), folder = named("Folder", outer);
	const ecs::Entity road = named("TerrainRoad", folder), pad = named("TerrainPad", terrain);
	const auto lead = [&](const std::string &points) {
		REQUIRE(store.SetProperty(road, core::Name("Points"), &points, sizeof(points)));
	};
	lead("-300,-20;0,40;300,-60");

	uint64_t last = 0;
	// Asks many times over, and says how often the ground was worked out for that. It is always the
	// ground that a world finds which was never asked before.
	const auto found = [&](const std::function<void()> &between = {}) {
		core::DeltaProfile::Reset();
		core::DeltaProfile::SetEnabled(true);
		for (int time = 0; time < 5; ++time) {
			if (between) between();
			last = TerrainSnapshotOf(store).Recipe;
		}
		core::DeltaProfile::EndFrame();
		core::DeltaProfile::SetEnabled(false);
		core::DeltaSample sample;
		core::DeltaProfile::Read(sample);
		uint64_t times = 0;
		for (const core::DeltaSource &source : sample.Sources)
			if (source.Name == "scene.terrain.ground.find") times = source.Shown.Hits;
		core::ByteWriter writer;
		REQUIRE(store.Save(writer));
		ecs::Store copy("never asked");
		core::ByteReader reader(writer.Bytes());
		REQUIRE(copy.Load(reader));
		CHECK(TerrainSnapshotOf(copy).Recipe == last);
		return times;
	};
	CHECK(found() == 1);
	CHECK(found() == 0);
	// What comes and goes elsewhere is nothing to it.
	const ecs::Entity workspace = store.ParentOf(terrain);
	CHECK(found([&] { store.Destroy(named("Folder", workspace)); }) == 0);

	const auto changes = [&](const char *what, const std::function<void()> &change) {
		INFO(what);
		const uint64_t before = last;
		change();
		CHECK(found() == 1);
		CHECK(last != before);
	};
	changes("a road leads elsewhere", [&] { lead("-300,-20;0,90;300,-60"); });
	changes("a road is wider", [&] {
		const float width = 9.0f;
		REQUIRE(store.SetProperty(road, core::Name("Width"), &width, sizeof(width)));
	});
	changes("another layer", [&] {
		const int32_t layer = 3;
		REQUIRE(store.SetProperty(road, core::Name("Layer"), &layer, sizeof(layer)));
	});
	changes("the pad goes", [&] { store.Destroy(pad); });
	changes("the folder of its folder leaves", [&] { REQUIRE(store.SetParent(outer, workspace)); });
	changes("and comes back", [&] { REQUIRE(store.SetParent(outer, terrain)); });
	changes("another seed", [&] { recipe().Seed += 1; });
	changes("finer ground", [&] { store.GetMutableImmediate<SmoothTerrain>(terrain)->VoxelSize = 0.5f; });
	changes("another generator", [&] { recipe().Generator = core::Name("Ridges"); });

	// An edit is there at once, though the recipe stays.
	CHECK(TerrainSnapshotOf(store).Volume->Empty());
	REQUIRE(EditTerrain(store, {.Centre = {0.0, 80.0, 0.0}, .Extent = {6.0f, 6.0f, 6.0f}}));
	const uint64_t before = last;
	CHECK(found() == 0);
	CHECK(last == before);
	CHECK_FALSE(TerrainSnapshotOf(store).Volume->Empty());

	// Whoever keeps a pointer to a road may write it unseen, so nothing is kept then.
	TerrainRoad &held = *store.GetMutable<TerrainRoad>(road);
	(void)found();
	const uint64_t narrow = last;
	held.Width = 3.0f;
	CHECK(TerrainSnapshotOf(store).Recipe != narrow);
}
