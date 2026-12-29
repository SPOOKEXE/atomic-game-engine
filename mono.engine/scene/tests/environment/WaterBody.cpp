// The water classes: what an inserted one carries and what a script may write.

#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

TEST_SUITE_ID("engine.scene.waterbody")

using namespace engine;

namespace {
	constexpr float NOT_A_NUMBER = std::numeric_limits<float>::quiet_NaN();
	constexpr float HUGE_NUMBER = std::numeric_limits<float>::max();

	// What a machine that is sent `row` keeps, or nothing when it refuses.
	template <class T> std::optional<T> Sent(const T &row) {
		const ecs::TypeDescriptor &type = ecs::Components::Describe(ecs::Components::Of<T>());
		core::ByteWriter writer;
		type.Write(writer, &row, 1);
		core::ByteReader reader(writer.Bytes());
		T kept;
		type.Read(reader, &kept, 1);
		return reader.Failed() || !reader.AtEnd() ? std::nullopt : std::optional(kept);
	}

	// Whether each field, sent as `sent`, arrives as what its setter makes of it,
	// and is refused when it is no number.
	template <class T>
	void CheckFields(
		ecs::ClassId owner, std::initializer_list<std::pair<const char *, float T::*>> fields, float sent
	) {
		ecs::Store store{"water-setters"};
		const ecs::Entity set = store.CreateInstance(owner, "Set");
		for (const auto &[name, field] : fields) {
			INFO(name << " = " << sent);
			REQUIRE(store.SetProperty(set, core::Name(name), &sent, sizeof(sent)));
			T row;
			row.*field = sent;
			const std::optional<T> kept = Sent(row);
			REQUIRE(kept.has_value());
			CHECK((*kept).*field == store.Get<T>(set)->*field);
			row.*field = NOT_A_NUMBER;
			CHECK_FALSE(Sent(row).has_value());
		}
	}
}

TEST_CASE("inserted water carries its rows and stands in the world", "[scene][water]") {
	scene::RegisterSceneClasses();
	ecs::Store store{"water-classes"};
	const ecs::Entity workspace = scene::InstallServices(store);
	const ecs::Entity lake = store.CreateInstance(scene::WaterBodyClass(), "Lake");
	store.SetParent(lake, workspace);
	CHECK(store.Has<scene::Transform>(lake));
	CHECK(store.Has<scene::WaterBody>(lake));
	CHECK(store.Has<scene::WaterWaves>(lake));
	CHECK(store.Has<scene::WaterBalance>(lake));
	CHECK(store.Has<scene::WaterLedger>(lake));
	CHECK(store.Has<scene::WaterAppearance>(lake));
	CHECK(store.Has<scene::WaterCells>(lake));
	CHECK_FALSE(store.Has<scene::Collider>(lake));
	const ecs::Entity spring = store.CreateInstance(scene::WaterSourceClass(), "Spring");
	CHECK(store.Has<scene::Transform>(spring));
	CHECK(store.Has<scene::WaterSource>(spring));
	const ecs::Entity tile = store.CreateInstance(scene::WaterTileClass(), "Tile");
	CHECK(store.Has<scene::WaterTile>(tile));
	const ecs::Entity point = store.CreateInstance(scene::WaterPointClass(), "Point");
	store.SetParent(point, lake);
	CHECK(store.Has<scene::Transform>(point));
	CHECK(store.Has<scene::WaterPoint>(point));
	const ecs::Entity floats = store.CreateInstance(scene::BuoyancyClass(), "Buoyancy");
	CHECK(store.Get<scene::Buoyancy>(floats)->Enabled);
	CHECK_FALSE(store.Has<scene::Transform>(floats));

	for (const char *name : {"WaterBody", "WaterPoint", "WaterSource", "WaterTile", "Buoyancy"})
		CHECK(ecs::Classes::Find(core::Name(name)).IsValid());
	for (const char *name :
		 {"scene.WaterBody",
		  "scene.WaterWaves",
		  "scene.WaterBalance",
		  "scene.WaterLedger",
		  "scene.WaterAppearance",
		  "scene.WaterPoint",
		  "scene.WaterCells",
		  "scene.WaterSource",
		  "scene.WaterTile",
		  "scene.WaterShore",
		  "scene.WaterCaustics",
		  "scene.Buoyancy"}) {
		INFO(name);
		CHECK(ecs::Components::Find(core::Name(name)).IsValid());
	}
	// A second registration changes nothing.
	const auto before = scene::WaterBodyClass();
	scene::RegisterSceneClasses();
	CHECK(scene::WaterBodyClass() == before);
}

TEST_CASE("water from a file or another machine keeps to what a script may write", "[scene][water]") {
	using namespace scene;
	RegisterSceneClasses();
	for (const float sent :
		 {-HUGE_NUMBER, -3.0f, 0.5f, HUGE_NUMBER, std::numeric_limits<float>::infinity()}) {
		CheckFields<WaterBody>(
			WaterBodyClass(),
			{{"Level", &WaterBody::Level},
			 {"Density", &WaterBody::Density},
			 {"FormDrag", &WaterBody::FormDrag},
			 {"LinearDrag", &WaterBody::LinearDrag},
			 {"AngularDrag", &WaterBody::AngularDrag},
			 {"ShoreFade", &WaterBody::ShoreFade}},
			sent
		);
		CheckFields<WaterWaves>(
			WaterBodyClass(),
			{{"WaveHeight", &WaterWaves::Height},
			 {"WaveLength", &WaterWaves::Length},
			 {"WaveSteepness", &WaterWaves::Steepness},
			 {"Fetch", &WaterWaves::Fetch}},
			sent
		);
		CheckFields<WaterBalance>(
			WaterBodyClass(),
			{{"Catchment", &WaterBalance::Catchment},
			 {"Inflow", &WaterBalance::Inflow},
			 {"Evaporation", &WaterBalance::Evaporation},
			 {"OverflowLevel", &WaterBalance::OverflowLevel},
			 {"LowestLevel", &WaterBalance::LowestLevel}},
			sent
		);
		CheckFields<WaterCells>(
			WaterBodyClass(),
			{{"CellSize", &WaterCells::CellSize},
			 {"BedRoughness", &WaterCells::Roughness},
			 {"Soak", &WaterCells::Soak},
			 {"RainScale", &WaterCells::RainScale}},
			sent
		);
		CheckFields<WaterAppearance>(
			WaterBodyClass(),
			{{"Turbidity", &WaterAppearance::Turbidity},
			 {"WetShore", &WaterAppearance::WetShore},
			 {"Spray", &WaterAppearance::Spray},
			 {"ShoreShine", &WaterAppearance::ShoreShine},
			 {"ShoreDryTime", &WaterAppearance::ShoreDryTime},
			 {"Caustics", &WaterAppearance::Caustics}},
			sent
		);
		CheckFields<WaterCaustics>(
			WaterBodyClass(),
			{{"CausticsSize", &WaterCaustics::Size},
			 {"CausticsSpeed", &WaterCaustics::Speed},
			 {"CausticsLines", &WaterCaustics::Lines}},
			sent
		);
		CheckFields<WaterPoint>(
			WaterPointClass(),
			{{"Width", &WaterPoint::Width}, {"Depth", &WaterPoint::Depth}, {"Speed", &WaterPoint::Speed}},
			sent
		);
		CheckFields<WaterSource>(
			WaterSourceClass(), {{"Rate", &WaterSource::Rate}, {"Radius", &WaterSource::Radius}}, sent
		);
		CheckFields<Buoyancy>(
			BuoyancyClass(),
			{{"VolumeScale", &Buoyancy::VolumeScale}, {"DragScale", &Buoyancy::DragScale}},
			sent
		);
	}

	// What no property holds, or none bounds.
	CHECK_FALSE(Sent(WaterLedger{std::numeric_limits<double>::quiet_NaN()}).has_value());
	CHECK(Sent(WaterLedger{0.25})->PendingMetres == 0.25);
	WaterBody body;
	body.Displaced = NOT_A_NUMBER;
	CHECK_FALSE(Sent(body).has_value());
	body = {};
	body.Size.Y = NOT_A_NUMBER;
	CHECK_FALSE(Sent(body).has_value());
	body = {};
	body.Shape = static_cast<WaterShape>(200);
	CHECK_FALSE(Sent(body).has_value());
	WaterCaustics net;
	net.Map = core::Name("water.lines");
	net.Speed = -2.0f;
	REQUIRE(Sent(net).has_value());
	CHECK(Sent(net)->Map == net.Map);
	CHECK(Sent(net)->Speed == -2.0f);
	WaterAppearance looks;
	looks.Absorption.G = std::numeric_limits<float>::infinity();
	CHECK_FALSE(Sent(looks).has_value());
}

TEST_CASE("water saved before its shore could shine loads with the usual shine", "[scene][water]") {
	using namespace scene;
	RegisterSceneClasses();
	const ecs::TypeDescriptor &type = ecs::Components::Describe(ecs::Components::Of<WaterAppearance>());
	std::array<WaterAppearance, 2> rows;
	rows[0].WetShore = 0.75f;
	rows[1].Spray = 0.5f;
	rows[1].Caustics = 0.25f;
	core::ByteWriter writer;
	for (const WaterAppearance &row : rows)
		writer.WriteRaw(&row, offsetof(WaterAppearance, ShoreShine));
	std::array<WaterAppearance, 2> kept;
	for (WaterAppearance &row : kept)
		row.ShoreShine = row.ShoreDryTime = row.Caustics = 2.0f;
	core::ByteReader reader(writer.Bytes());
	type.Read(reader, kept.data(), kept.size());
	REQUIRE_FALSE(reader.Failed());
	CHECK(reader.AtEnd());
	CHECK(kept[0].WetShore == 0.75f);
	CHECK(kept[1].Spray == 0.5f);
	for (const WaterAppearance &row : kept) {
		CHECK(row.ShoreShine == 1.0f);
		CHECK(row.ShoreDryTime == 55.0f);
		CHECK(row.Caustics == 1.0f);
	}

	const std::optional<WaterAppearance> sent = Sent(rows[1]);
	REQUIRE(sent.has_value());
	CHECK(sent->Caustics == 0.25f);
}
