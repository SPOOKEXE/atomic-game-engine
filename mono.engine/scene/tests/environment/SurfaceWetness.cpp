#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

TEST_SUITE_ID("engine.scene.surfacewetness")

using namespace engine;
using Catch::Approx;

namespace {
	// The film and soak equations the header states, with the absorb rate
	// falling as the soak fills when `saturating`, integrated with
	// fourth-order Runge-Kutta: a reference that shares no code with the model.
	scene::WetnessState
	Integrate(scene::WetnessState state, const scene::WetnessInputs &in, float seconds, bool saturating) {
		const double fill = scene::WETNESS_FILL_PER_SECOND * in.Exposure * in.Rate * (1.0 - 0.5 * in.Bead);
		const double dry = scene::WETNESS_TIME_CONSTANTS / in.DryTime;
		const double soak = scene::WETNESS_TIME_CONSTANTS / in.SoakTime;
		const auto derivative = [&](double film, double soaked, double &dFilm, double &dSoak) {
			const double absorb = in.Absorb * (saturating ? 1.0 - soaked : 1.0);
			dFilm = fill * (1.0 - film) - film * dry - absorb * film;
			dSoak = absorb * film - soaked * soak;
		};
		const int steps = 200000;
		const double h = double(seconds) / steps;
		double film = state.Film, soaked = state.Soak;
		for (int step = 0; step < steps; ++step) {
			double f1, s1, f2, s2, f3, s3, f4, s4;
			derivative(film, soaked, f1, s1);
			derivative(film + 0.5 * h * f1, soaked + 0.5 * h * s1, f2, s2);
			derivative(film + 0.5 * h * f2, soaked + 0.5 * h * s2, f3, s3);
			derivative(film + h * f3, soaked + h * s3, f4, s4);
			film += h / 6.0 * (f1 + 2 * f2 + 2 * f3 + f4);
			soaked += h / 6.0 * (s1 + 2 * s2 + 2 * s3 + s4);
		}
		state.Film = static_cast<float>(film);
		state.Soak = static_cast<float>(soaked);
		return state;
	}

	scene::WetnessState Stepped(scene::WetnessState state, const scene::WetnessInputs &in, float seconds) {
		const int frames = static_cast<int>(seconds * 60.0f + 0.5f);
		for (int frame = 0; frame < frames; ++frame)
			state = scene::StepWetness(state, in, 1.0f / 60.0f);
		return state;
	}
}

TEST_CASE(
	"the wetness equations match their closed form within 1% over 60 s of frame steps", "[scene][rain]"
) {
	scene::WetnessInputs rain;
	rain.Exposure = 0.8f;
	rain.Rate = 1.0f;
	rain.Bead = 0.3f;
	rain.DryTime = 90.0f;
	rain.SoakTime = 400.0f;
	// Film alone: frame steps against the closed form, and the closed form
	// against the stated equation.
	const auto stepped = Stepped({}, rain, 60.0f);
	const auto closed = scene::WetnessAfter({}, rain, 60.0f);
	CHECK(stepped.Film == Approx(closed.Film).epsilon(0.01));
	const auto reference = Integrate({}, rain, 60.0f, false);
	CHECK(closed.Film == Approx(reference.Film).epsilon(0.001));
	CHECK(closed.Film > 0.5f);

	// With a soak: the closed form solves the linear pair, and the frame steps
	// follow the saturating pair they hold the absorb rate of.
	rain.Absorb = 0.05f;
	const auto linear = scene::WetnessAfter({}, rain, 60.0f);
	const auto linearReference = Integrate({}, rain, 60.0f, false);
	CHECK(linear.Film == Approx(linearReference.Film).epsilon(0.001));
	CHECK(linear.Soak == Approx(linearReference.Soak).epsilon(0.001));
	const auto soaking = Stepped({}, rain, 60.0f);
	const auto saturating = Integrate({}, rain, 60.0f, true);
	CHECK(soaking.Film == Approx(saturating.Film).epsilon(0.01));
	CHECK(soaking.Soak == Approx(saturating.Soak).epsilon(0.01));
	CHECK(soaking.Soak > 0.1f);
	CHECK(soaking.Soak < linear.Soak);

	// Drying from there, with the film and soak relaxing at nearly one rate.
	scene::WetnessInputs dry = rain;
	dry.Rate = 0.0f;
	dry.Absorb = 0.0f;
	const auto drying = Stepped(soaking, dry, 60.0f);
	const auto dried = scene::WetnessAfter(soaking, dry, 60.0f);
	CHECK(drying.Film == Approx(dried.Film).epsilon(0.01));
	CHECK(drying.Soak == Approx(dried.Soak).epsilon(0.01));
	CHECK(dried.Soak == Approx(Integrate(soaking, dry, 60.0f, false).Soak).epsilon(0.001));

	// A thirsty fabric soaks toward full, never past it.
	scene::WetnessInputs thirsty{
		.Exposure = 1.0f, .Rate = 1.0f, .Absorb = 2.0f, .Bead = 0.0f, .SoakTime = 600.0f
	};
	const auto full = Stepped({}, thirsty, 120.0f);
	CHECK(full.Soak <= 1.0f);
	CHECK(full.Soak > 0.95f);
	CHECK(full.Film > 0.6f);
}

TEST_CASE(
	"an exposed surface wets past 0.9 in 20 s of 10 mm/h and dries within its DryTime", "[scene][rain]"
) {
	scene::WetnessInputs rain;
	rain.Exposure = 1.0f;
	rain.Rate = 1.0f;
	rain.Bead = 0.0f;
	scene::WetnessState state;
	for (int frame = 0; frame < 20 * 60; ++frame)
		state = scene::StepWetness(state, rain, 1.0f / 60.0f);
	CHECK(state.Film > 0.9f);
	CHECK(state.Drops > 0.99f);
	CHECK(state.Clock == 0.0f);
	rain.Rate = 0.0f;
	const int frames = static_cast<int>(rain.DryTime * 60.0f);
	for (int frame = 0; frame < frames; ++frame)
		state = scene::StepWetness(state, rain, 1.0f / 60.0f);
	CHECK(state.Film < 0.1f);
	CHECK(state.Drops < 0.1f);
	CHECK(state.Clock == Approx(rain.DryTime).epsilon(0.001));
	// Under a roof nothing arrives.
	rain.Exposure = 0.0f;
	rain.Rate = 1.0f;
	scene::WetnessState sheltered;
	for (int frame = 0; frame < 30 * 60; ++frame)
		sheltered = scene::StepWetness(sheltered, rain, 1.0f / 60.0f);
	CHECK(sheltered.Film < 0.01f);
	// A beading surface keeps drops rather than a film.
	scene::WetnessInputs beading{.Exposure = 1.0f, .Rate = 1.0f, .Bead = 1.0f};
	const auto beaded = scene::WetnessAfter({}, beading, 20.0f);
	const auto spread = scene::WetnessAfter({}, {.Exposure = 1.0f, .Rate = 1.0f, .Bead = 0.0f}, 20.0f);
	CHECK(beaded.Film < spread.Film);
}

TEST_CASE("drop density follows the rain rate", "[scene][rain]") {
	scene::WetnessState light, heavy;
	for (int frame = 0; frame < 30 * 60; ++frame) {
		light = scene::StepWetness(light, {.Exposure = 1.0f, .Rate = 0.25f}, 1.0f / 60.0f);
		heavy = scene::StepWetness(heavy, {.Exposure = 1.0f, .Rate = 0.5f}, 1.0f / 60.0f);
	}
	CHECK(heavy.Drops / light.Drops == Approx(2.0f).epsilon(0.01));
}

TEST_CASE("ApplyWetness leaves metal unchanged and a porosity 0 surface undarkened", "[scene][rain]") {
	const core::Vector3 up{0, 1, 0};
	scene::WetSurface metal;
	metal.Albedo = {0.9f, 0.6f, 0.3f};
	metal.Metalness = 1.0f;
	metal.Roughness = 0.4f;
	const auto wetMetal = scene::ApplyWetness(metal, 1.0f, 1.0f, 1.0f, up);
	CHECK(wetMetal.Albedo.R == Approx(0.9f));
	CHECK(wetMetal.Albedo.G == Approx(0.6f));
	CHECK(wetMetal.Albedo.B == Approx(0.3f));

	scene::WetSurface tile;
	tile.Albedo = {0.5f, 0.5f, 0.5f};
	tile.Roughness = 0.3f;
	const auto damp = scene::ApplyWetness(tile, 0.5f, 1.0f, 0.0f, up);
	CHECK(damp.Albedo.R == Approx(0.5f));
	// Below the film threshold a non-porous surface keeps its gloss too.
	CHECK(damp.Roughness == Approx(0.3f));

	scene::WetSurface cloth;
	cloth.Albedo = {0.5f, 0.5f, 0.5f};
	cloth.Roughness = 0.8f;
	const auto soakedCloth = scene::ApplyWetness(cloth, 0.5f, 1.0f, 1.0f, up);
	CHECK(soakedCloth.Albedo.R == Approx(0.1f));
	CHECK(soakedCloth.Roughness < 0.8f);
	// Without a porosity the roughness decides it.
	CHECK(scene::PorosityFromRoughness(0.8f) == Approx(1.0f));
	CHECK(scene::PorosityFromRoughness(0.05f) == Approx(0.0f));

	// A full film is a smooth coat over the geometric normal.
	scene::WetSurface bumpy;
	bumpy.Normal = core::Vector3{1, 1, 0}.Unit();
	const auto filmed = scene::ApplyWetness(bumpy, 1.0f, 0.0f, 0.5f, up);
	CHECK(filmed.Normal.Y == Approx(1.0f));
	CHECK(filmed.Roughness == Approx(0.05f));
	// A soaked sheer surface lets more through; an opaque one does not change.
	scene::WetSurface sheer;
	sheer.Alpha = 0.5f;
	CHECK(scene::ApplyWetness(sheer, 0.0f, 1.0f, 1.0f, up).Alpha == Approx(0.375f));
	CHECK(scene::ApplyWetness(cloth, 0.0f, 1.0f, 1.0f, up).Alpha == Approx(1.0f));
}

TEST_CASE("oil is glossy while it is fresh, and dark and dull once it is old", "[scene][rain]") {
	const core::Vector3 up{0, 1, 0};
	scene::WetSurface steel;
	steel.Albedo = {0.6f, 0.5f, 0.4f};
	steel.Roughness = 0.5f;
	const auto same = [](const scene::WetSurface &a, const scene::WetSurface &b) {
		return a.Albedo == b.Albedo && a.Roughness == b.Roughness;
	};
	// A row nobody touched is water of any age, to the bit.
	const scene::SurfaceWetness water;
	for (const float film : {0.0f, 0.3f, 0.7f, 1.0f})
		CHECK(same(
			scene::ApplyWetness(steel, film, 0.2f, 0.5f, up),
			scene::ApplyWetness(steel, film, 0.2f, 0.5f, up, scene::WetnessFluidAt(water, 4096.0f))
		));

	scene::SurfaceWetness oil;
	oil.Color = {0.5f, 0.4f, 0.2f};
	oil.AgedColor = {0.1f, 0.08f, 0.05f};
	oil.AgedGloss = 0.2f;
	oil.AgeTime = 60.0f;
	const auto after = [&](float seconds, float film) {
		return scene::ApplyWetness(steel, film, 0.0f, 0.0f, up, scene::WetnessFluidAt(oil, seconds));
	};
	const auto fresh = after(0.0f, 1.0f), half = after(30.0f, 1.0f), old = after(60.0f, 1.0f);
	CHECK(fresh.Albedo.R == Approx(0.3f));
	CHECK(fresh.Roughness == Approx(0.05f));
	CHECK(half.Albedo.R == Approx(0.18f));
	CHECK(half.Roughness > fresh.Roughness);
	CHECK(old.Albedo.R == Approx(0.06f));
	CHECK(old.Roughness > half.Roughness);
	// Older than old is no older, and where there is none the steel is bare.
	CHECK(same(after(4096.0f, 1.0f), old));
	CHECK(same(after(60.0f, 0.0f), steel));
}

TEST_CASE("a wetness from before it had a fluid loads as water", "[scene][rain]") {
	scene::RegisterSceneClasses();
	const ecs::TypeDescriptor &type = ecs::Components::Describe(ecs::Components::Of<scene::SurfaceWetness>());
	std::array<scene::SurfaceWetness, 2> rows;
	rows[0].Resolution = 128;
	rows[1].DryTime = 7.0f;
	rows[1].Enabled = false;
	rows[1].Color = {0.1f, 0.2f, 0.3f};
	rows[1].AgedGloss = 0.4f;
	rows[1].AgeTime = 12.0f;
	const auto read = [&](const core::ByteWriter &writer) {
		std::array<scene::SurfaceWetness, 2> kept;
		kept[0].Gloss = kept[1].Gloss = 0.0f;
		core::ByteReader reader(writer.Bytes());
		type.Read(reader, kept.data(), kept.size());
		REQUIRE_FALSE(reader.Failed());
		CHECK(reader.AtEnd());
		CHECK(kept[0].Resolution == 128);
		CHECK(kept[1].DryTime == 7.0f);
		CHECK_FALSE(kept[1].Enabled);
		CHECK(kept[1].Gloss == 1.0f);
		return kept[1];
	};
	core::ByteWriter older, newer;
	for (const scene::SurfaceWetness &row : rows)
		older.WriteRaw(&row, offsetof(scene::SurfaceWetness, Color));
	const scene::SurfaceWetness water = read(older);
	CHECK(water.Color == core::Color3{1.0f, 1.0f, 1.0f});
	CHECK(water.AgedGloss == 1.0f);
	CHECK(water.AgeTime == 0.0f);
	type.Write(newer, rows.data(), rows.size());
	const scene::SurfaceWetness oil = read(newer);
	CHECK(oil.Color == rows[1].Color);
	CHECK(oil.AgedGloss == 0.4f);
	CHECK(oil.AgeTime == 12.0f);
}

TEST_CASE("splashes add water and wipes take the film off but leave the soak", "[scene][rain]") {
	scene::WetnessStroke splash{.Point = {}, .Radius = 1.0f, .Amount = 0.8f};
	const auto splashed = scene::ApplyStroke({}, splash, 0.2f);
	CHECK(splashed.Film == Approx(0.8f));
	CHECK(splashed.Drops > 0.0f);
	CHECK(scene::ApplyStroke({}, splash, 1.5f).Film == 0.0f);
	CHECK(scene::StrokeWeight(0.75f, 1.0f) == Approx(0.5f));
	scene::WetnessStroke wipe{.Point = {}, .Radius = 1.0f, .Kind = scene::WetnessStrokeKind::Wipe};
	const auto wiped = scene::ApplyStroke({0.9f, 0.4f, 0.7f, 3.0f}, wipe, 0.0f);
	CHECK(wiped.Film == 0.0f);
	CHECK(wiped.Drops == 0.0f);
	CHECK(wiped.Soak == Approx(0.4f));
}

TEST_CASE("ripple layers switch on at each quarter of intensity", "[scene][rain]") {
	const auto none = scene::RippleWeights(0.0f);
	CHECK(none[0] == 0.0f);
	const auto quarter = scene::RippleWeights(0.25f);
	CHECK(quarter[0] == Approx(1.0f));
	CHECK(quarter[1] == 0.0f);
	const auto half = scene::RippleWeights(0.5f);
	CHECK(half[1] == Approx(1.0f));
	CHECK(half[2] == 0.0f);
	const auto full = scene::RippleWeights(1.0f);
	CHECK(full[3] == Approx(1.0f));
}

TEST_CASE("a puddle hollow fills before a shallow hole and stays wet longer", "[scene][rain]") {
	const float hollow = 0.1f, hole = 0.7f;
	CHECK(scene::PuddleWater(0.3f, hollow, hollow) > scene::PuddleWater(0.3f, hole, hole));
	CHECK(scene::PuddleWater(0.3f, hollow, hollow) > 0.5f);
	CHECK(scene::PuddleWater(0.3f, hole, hole) < 0.5f);
	CHECK(scene::PuddleWater(0.0f, hollow, hollow) == 0.0f);
}

TEST_CASE("drops run only on faces steeper than the bead's threshold", "[scene][rain]") {
	CHECK(scene::RunningDropShare(0.0f, 0.5f) == 0.0f);
	CHECK(scene::RunningDropShare(scene::RunningDropThreshold(0.5f), 0.5f) == 0.0f);
	CHECK(scene::RunningDropShare(1.0f, 0.5f) == Approx(0.6f));
	// Beading drops cling longer.
	CHECK(scene::RunningDropThreshold(0.9f) > scene::RunningDropThreshold(0.1f));
	CHECK(scene::RunningDropShare(0.75f, 0.9f) == 0.0f);
	CHECK(scene::RunningDropShare(0.75f, 0.1f) > 0.0f);
}

TEST_CASE("drop buffers round-trip and refuse a broken length", "[scene][rain]") {
	const std::vector<scene::WetnessDrop> drops{
		{{0.25f, 0.5f}, 0.01f, {0.0f, 0.1f}},
		{{1.5f, 0.2f}, 0.02f, {}},
		{{0.1f, 0.1f}, -1.0f, {}},
	};
	const auto bytes = scene::PackWetnessDrops(drops);
	CHECK(bytes.size() == drops.size() * scene::WETNESS_DROP_FLOATS * 4);
	std::vector<scene::WetnessDrop> read;
	REQUIRE(scene::ReadWetnessDrops(bytes, read));
	// The drop with no radius is dropped.
	REQUIRE(read.size() == 2);
	CHECK(read[0].UV.X == 0.25f);
	CHECK(read[0].Velocity.Y == Approx(0.1f));
	CHECK(read[1].Radius == Approx(0.02f));
	CHECK_FALSE(scene::ReadWetnessDrops(std::span(bytes).first(7), read));
	std::vector<scene::WetnessDrop> many(scene::MAX_WETNESS_DROPS + 10, drops[0]);
	REQUIRE(scene::ReadWetnessDrops(scene::PackWetnessDrops(many), read));
	CHECK(read.size() == scene::MAX_WETNESS_DROPS);
}

TEST_CASE("SurfaceWetness queues strokes and drops and reads back its grid", "[scene][rain]") {
	scene::RegisterSceneClasses();
	ecs::Store store("surface-wetness");
	const auto wetness = store.CreateInstance(scene::SurfaceWetnessClass(), "Wetness");
	REQUIRE(store.Get<scene::SurfaceWetness>(wetness) != nullptr);
	CHECK(store.Get<scene::SurfaceWetness>(wetness)->Resolution == 256);
	REQUIRE(scene::AddWetnessStroke(store, wetness, {.Point = {1, 2, 3}, .Radius = 0.5f, .Amount = 1.0f}));
	REQUIRE(
		scene::AddWetnessStroke(
			store, wetness, {.Point = {}, .Radius = 0.5f, .Kind = scene::WetnessStrokeKind::Wipe}
		)
	);
	const auto *strokes = store.Get<scene::SurfaceWetnessStrokes>(wetness);
	CHECK(strokes->Next == 3);
	CHECK(strokes->Recent[1].Point == core::Vector3{1, 2, 3});
	CHECK(strokes->Recent[2].Kind == scene::WetnessStrokeKind::Wipe);
	REQUIRE(scene::SetWetnessDrops(store, wetness, {{{0.5f, 0.5f}, 0.01f, {}}}));
	CHECK(store.Get<scene::SurfaceWetnessDrops>(wetness)->Revision == 1);
	CHECK_FALSE(scene::AddWetnessStroke(store, ecs::NULL_ENTITY, {}));

	scene::SurfaceWetnessReading reading;
	CHECK(scene::SampleWetnessReading(reading, {0.5f, 0.5f})[0] == 0.0f);
	reading.Columns = scene::WETNESS_READING_SIDE;
	reading.Cells.assign(size_t(scene::WETNESS_READING_SIDE) * scene::WETNESS_READING_SIDE, {0, 0, 0, 1});
	reading.Cells[0] = {1.0f, 0.5f, 0.0f, 1.0f};
	CHECK(scene::SampleWetnessReading(reading, {0.0f, 0.0f})[0] == Approx(1.0f));
	const float halfCell = 1.0f / float(scene::WETNESS_READING_SIDE);
	CHECK(scene::SampleWetnessReading(reading, {halfCell, 0.5f * halfCell})[0] == Approx(0.5f));
}

TEST_CASE("Workspace.RainExposureExtent is a bounded resource", "[scene][rain]") {
	scene::RegisterSceneClasses();
	ecs::Store store("rain-settings");
	scene::InstallServices(store);
	const auto workspace = store.FindFirstRoot("Workspace");
	REQUIRE(workspace != ecs::NULL_ENTITY);
	const core::Name name("RainExposureExtent");
	float extent = 0.0f;
	REQUIRE(store.GetProperty(workspace, name, &extent, sizeof(extent)));
	CHECK(extent == 64.0f);
	const float wide = 128.0f;
	REQUIRE(store.SetProperty(workspace, name, &wide, sizeof(wide)));
	CHECK(store.Resource<scene::RainSettings>()->ExposureExtentMetres == 128.0f);
	const float tiny = 1.0f;
	CHECK_FALSE(store.SetProperty(workspace, name, &tiny, sizeof(tiny)));
	const float broken = std::numeric_limits<float>::quiet_NaN();
	CHECK_FALSE(store.SetProperty(workspace, name, &broken, sizeof(broken)));
}
