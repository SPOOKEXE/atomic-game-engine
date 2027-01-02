// The planet demo's star system as a player goes through it: from 60,000 km down to a stand on a shore of
// Aurelia, to Khepri and back at once and often, and a hole dug on the way that is still there after it all.
//
// The demo's own scripts fly and travel. The test is their host: it makes the ground for the eye and for the
// scout, says how much of that is there, and brings the world's origin after the eye.

#include "terrain/TerrainChunks.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Flags.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/examples/Scene.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/CameraGround.hpp>
#include <engine/scene/cameras/RenderCameras.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.render.e2e.planetsystem")
TEST_TIER("e2e")
TEST_DEPENDS("engine.examples.e2e.planet")
TEST_DEPENDS("engine.render.terrainchunks")

using namespace engine;
using namespace engine::render;

namespace {
	struct StagedAssets {
		std::filesystem::path Previous = core::Paths::Assets();

		StagedAssets() {
			core::Paths::SetAssetsOverride(core::Paths::Base().parent_path() / "assets");
		}
		~StagedAssets() {
			core::Paths::SetAssetsOverride(Previous);
		}
	};

	struct Workers {
		Workers() {
			parallel::Jobs::Start(4);
		}
		~Workers() {
			parallel::Jobs::Stop();
		}
	};

	// Finds a shore of Aurelia near the world's zero, and flies there from beside Khepri as fast as the free
	// eye goes. Each frame's place is written down.
	constexpr const char *DESCENT = R"(
local folder = game:GetService("ServerScriptService"):FindFirstChild("PlanetFree", true).Parent
local PlanetFree = require(folder.PlanetFree)
local PlanetSystem = require(folder.PlanetSystem)
local ground = workspace.Terrain
local aurelia, khepri = ground.Aurelia, ground.Khepri
local bodies = {}
for _, child in ground:GetChildren() do
	if child:IsA("TerrainPlanet") then
		table.insert(bodies, child)
	end
end
local function heightAt(latitude, longitude)
	local above = aurelia:PointAt(latitude, longitude, 14000)
	local found = ground:FindGround(above, workspace:GetUpAt(above) * -26000)
	return if found then aurelia:GetAltitudeAt(found) else 0
end
local shore, stand
for longitude = 0, 330, 30 do
	local last
	for latitude = 89.9, 60, -0.05 do
		local height = heightAt(latitude, longitude)
		if last and (last < 0) ~= (height < 0) then
			-- On the dry side of it.
			local dry = if height < 0 then latitude + 0.05 else latitude
			if heightAt(dry, longitude) > 0.5 then
				shore, stand = { dry, longitude }, heightAt(dry, longitude)
				break
			end
		end
		last = height
	end
	if shore then
		break
	end
end
assert(shore, "no shore near the pole")
local goal = aurelia:PointAt(shore[1], shore[2], stand + 1.8)
local from = khepri.Position
from += (goal - from).Unit * (khepri.Radius + 60000)
local eye = { CFrame = CFrame.lookAt(from, goal, Vector3.xAxis) }
local free = PlanetFree.new(eye, ground, bodies)
free.Wish = PlanetFree.Fastest
local places, steps, least = {}, 0, math.huge
while (eye.CFrame.Position - goal).Magnitude > 3 and steps < 9000 do
	local at = eye.CFrame.Position
	eye.CFrame = CFrame.lookAt(at, goal, eye.CFrame.UpVector)
	free:Step(1 / 60, Vector3.zAxis, Vector2.zero)
	at = eye.CFrame.Position
	least = math.min(least, free:Clearance(at))
	steps += 1
	table.insert(places, string.format("%.9g %.9g %.9g", at.X, at.Y, at.Z))
end
workspace:SetAttribute("Path", table.concat(places, " "))
workspace:SetAttribute("Steps", steps)
workspace:SetAttribute("Begun", (from - goal).Magnitude)
workspace:SetAttribute("Least", least)
workspace:SetAttribute("Off", (eye.CFrame.Position - goal).Magnitude)
workspace:SetAttribute("Shore", stand)
)";

	// Goes from one body to the other and back until it has made its trips, and writes down where each ended.
	constexpr const char *TRIPS = R"(
local folder = game:GetService("ServerScriptService"):FindFirstChild("PlanetTravel", true).Parent
local PlanetTravel = require(folder.PlanetTravel)
local PlanetSystem = require(folder.PlanetSystem)
local ground = workspace.Terrain
local camera = workspace.CurrentCamera
task.spawn(function()
	for trip = 1, 20 do
		local body = if trip % 2 == 1 then ground.Khepri else ground.Aurelia
		local places = PlanetSystem.Places[body.Name]
		local place = table.clone(places[1 + trip // 2 % #places])
		if trip % 4 == 1 then
			place.Over = 1.8
		end
		local lift = PlanetTravel.Go(camera, ground, body, place)
		local eye = camera.CFrame.Position
		local least, name = math.huge, ""
		for _, other in ground:GetChildren() do
			if other:IsA("TerrainPlanet") and other:GetAltitudeAt(eye) < least then
				least, name = other:GetAltitudeAt(eye), other.Name
			end
		end
		local over = ground:GetDistance(eye) or 1e9
		if body.HasSea then
			over = math.min(over, least - body.SeaLevel)
		end
		workspace:SetAttribute("Lift" .. trip, lift or -1)
		workspace:SetAttribute("Right" .. trip, if name == body.Name then 1 else 0)
		workspace:SetAttribute("Over" .. trip, over)
		workspace:SetAttribute("Asked" .. trip, place.Over)
		workspace:SetAttribute("Trips", trip)
	end
end)
)";

	ecs::AttributeValue Attribute(ecs::Store &store, const std::string &name) {
		ecs::AttributeValue value;
		INFO(name);
		REQUIRE(ecs::GetAttribute(store, scene::WorkspaceOf(store), core::Name(name), value));
		return value;
	}
	double Number(ecs::Store &store, const std::string &name) {
		const ecs::AttributeValue value = Attribute(store, name);
		if (value.Type == ecs::PropertyType::Int32) return value.Int32;
		REQUIRE(value.Type == ecs::PropertyType::Double);
		return value.Double;
	}

	std::array<double, 3> PlaceOf(const ecs::Store &store, ecs::Entity thing) {
		const world::WorldPoint at =
			world::WorldPointOf(store, store.Get<scene::Transform>(thing)->Frame.Position);
		return {at.X, at.Y, at.Z};
	}

	// Whether ground was taken away there.
	bool Dug(const scene::TerrainSnapshot &ground, const std::array<double, 3> &place) {
		return scene::TerrainDistanceAt(ground.Field(), place) > 0.0f &&
			   ground.Round->DistanceAt(place) < -1.0;
	}
}

TEST_CASE(
	"the star system of the planet demo is flown through and travelled without a hole, and keeps what was "
	"dug",
	"[render][terrain][planet][e2e][slow]"
) {
	const StagedAssets assets;
	const Workers workers;
	core::Flags::Reset();
	REQUIRE(examples::DeclareFlags());
	REQUIRE(
		core::Flags::Set("demo.attributes", "Map=noise,Plants=false", core::FlagSource::CommandLine) ==
		core::FlagStatus::Applied
	);
	ecs::Store store("planet.system");
	ecs::Scheduler systems;
	std::shared_ptr<script::Runtime> runtime;
	std::string error;
	const bool loaded =
		examples::LoadScene(store, systems, examples::ExamplePath("Planet.luau"), error, &runtime);
	core::Flags::Reset();
	INFO(error);
	REQUIRE(loaded);
	for (int tick = 0; tick < 10; ++tick)
		systems.Tick(store, 1.0f / 60.0f);
	REQUIRE(scene::PlanetsOf(store).Count == 8);

	const auto run = [&](const char *source, const char *name) {
		const bool ran = runtime->Run(source, name);
		INFO(runtime->LastError());
		REQUIRE(ran);
		REQUIRE(runtime->LastError().empty());
	};
	run(DESCENT, "descent");
	std::vector<std::array<double, 3>> path;
	{
		const std::string text = Attribute(store, "Path").String;
		const char *at = text.c_str();
		char *end = nullptr;
		for (double x = std::strtod(at, &end); end != at; x = std::strtod(at, &end)) {
			const double y = std::strtod(end, &end), z = std::strtod(end, &end);
			path.push_back({x, y, z});
			at = end;
		}
	}
	REQUIRE(path.size() == size_t(Number(store, "Steps")));
	CHECK(Number(store, "Begun") > 55'000'000.0);
	CHECK(Number(store, "Off") < 3.0);
	CHECK(Number(store, "Least") > 1.0);

	// --- down to the shore -----------------------------------------------------

	// A third of what a player has, which is a ninth of the chunks.
	constexpr float DETAIL = 1.0f;
	const float voxel = scene::TerrainSnapshotOf(store).VoxelSize;
	TerrainChunkPool pool;
	std::array<double, 3> eye = path.front();
	// Frames of a sixtieth of a second, however long the machine takes for one.
	constexpr uint64_t FRAME = 16'666'667;
	uint64_t now = FRAME;
	const auto request = [&](const std::array<double, 3> &from) {
		return TerrainChunks::Request{
			.Ground = scene::TerrainSnapshotOf(store),
			.Eye = from,
			.Horizon = 1.0e12,
			.Detail = DETAIL,
			.Now = now
		};
	};
	size_t made = 0;
	// Stands in for the device, which has room for all.
	const auto place = [&](TerrainChunks &chunks) {
		made += chunks.Waiting().size();
		chunks.Place(chunks.Waiting().size());
		(void)pool.TakeDropped();
	};
	// Whether the ground below a place is in a chunk that is shown, or a cell beside it. Rocks too far off to
	// be seen are not asked for theirs.
	const auto covered = [&](const TerrainChunks &chunks, const std::array<double, 3> &from) {
		const scene::TerrainSnapshot ground = scene::TerrainSnapshotOf(store);
		std::array<double, 3> foot{};
		double least = 0.0;
		for (const scene::RoundGround::Body &body : ground.Round->Bodies()) {
			std::array<double, 3> up{};
			for (size_t axis = 0; axis < 3; ++axis)
				up[axis] = from[axis] - body.Middle[axis];
			const double away = std::hypot(up[0], up[1], up[2]), over = away - body.Radius;
			if (away > body.Radius * 4096.0 || (least > 0.0 && over >= least)) continue;
			least = std::max(over, 1.0e-3);
			for (double &part : up)
				part /= away;
			const double height = body.Radius + body.Land->HeightAt(up);
			for (size_t axis = 0; axis < 3; ++axis)
				foot[axis] = body.Middle[axis] + up[axis] * height;
		}
		return std::ranges::any_of(chunks.Shown(), [&](const TerrainChunks::Chunk *chunk) {
			const double cell = double(voxel) * double(1u << chunk->Key.Level);
			const double side = scene::TERRAIN_CHUNK_CELLS * cell;
			const std::array<double, 3> low{chunk->Key.X * side, chunk->Key.Y * side, chunk->Key.Z * side};
			for (size_t axis = 0; axis < 3; ++axis)
				if (foot[axis] < low[axis] - cell || foot[axis] > low[axis] + side + cell) return false;
			return true;
		});
	};
	TerrainChunks shown(pool);
	const auto settle = [&](TerrainChunks &chunks, const std::array<double, 3> &from) {
		const auto end = std::chrono::steady_clock::now() + std::chrono::minutes(4);
		do {
			now += FRAME;
			chunks.Update(request(from));
			place(chunks);
			REQUIRE(std::chrono::steady_clock::now() < end);
			std::this_thread::sleep_for(std::chrono::microseconds(200));
		} while (!chunks.Settled());
	};
	settle(shown, eye);
	// Twelve workers mesh nine times as much in a sixtieth of a second at two milliseconds a chunk, and there
	// is a ninth to do. A frame here lasts until that much is done, so a busy machine has a longer test and
	// no other picture.
	constexpr size_t SHARE = 4;
	const auto frame = [&](size_t share, const auto &update) {
		const size_t before = made;
		now += FRAME;
		do {
			if (update()) return;
			std::this_thread::sleep_for(std::chrono::microseconds(100));
		} while (made - before < share);
	};
	size_t holes = 0, late = 0, longest = 0;
	uint32_t most = 0;
	for (const std::array<double, 3> &at : path) {
		eye = at;
		frame(SHARE, [&] {
			shown.Update(request(eye));
			place(shown);
			return shown.Working() == 0;
		});
		holes += covered(shown, eye) ? 0 : 1;
		late = shown.Behind().Levels > 2 ? late + 1 : 0;
		longest = std::max(longest, late);
		most = std::max(most, shown.Behind().Levels);
	}
	{
		INFO(
			path.size() << " frames, " << made << " chunks made, " << holes << " holes, at most " << most
						<< " levels behind, more than two for " << longest << " frames"
		);
		CHECK(holes == 0);
		CHECK(longest <= 60);
		CHECK(made > 1000);
	}
	settle(shown, eye);
	CHECK(shown.Behind().Levels == 0);
	CHECK(covered(shown, eye));

	// --- a hole on the shore ---------------------------------------------------

	scene::RoundFooting footing;
	REQUIRE(scene::RoundFootingAt(scene::TerrainSnapshotOf(store), eye, footing));
	std::array<double, 3> hole{};
	for (size_t axis = 0; axis < 3; ++axis)
		hole[axis] =
			footing.Place[axis] - 3.0 * std::array<double, 3>{footing.Up.X, footing.Up.Y, footing.Up.Z}[axis];
	CHECK_FALSE(Dug(scene::TerrainSnapshotOf(store), hole));
	REQUIRE(
		scene::EditTerrain(
			store, {.Kind = scene::TerrainEditKind::Subtract, .Centre = hole, .Extent = {5, 5, 5}}
		)
	);
	REQUIRE(Dug(scene::TerrainSnapshotOf(store), hole));

	// --- there and back at once ------------------------------------------------

	run(TRIPS, "trips");
	const auto *const active = store.Resource<scene::ActiveCamera>();
	REQUIRE(active != nullptr);
	const ecs::Entity camera = active->Entity;
	std::unique_ptr<TerrainChunks> scouted;
	ecs::Entity scout;
	size_t trips = 0, ticks = 0, shifts = 0, blank = 0;
	for (; trips < 20 && ticks < 60'000; ++ticks) {
		systems.Tick(store, 1.0f / 60.0f);
		// The origin comes after the eye, as the client's does.
		const core::Vector3 local = store.Get<scene::Transform>(camera)->Frame.Position;
		const world::WorldOrigin origin = world::WorldOriginOf(store);
		if (local.Magnitude() > 4096.0f) {
			const auto steps = [&](float metres) {
				return int64_t(std::llround(double(metres) / origin.Step));
			};
			REQUIRE(world::ShiftWorldOrigin(store, {steps(local.X), steps(local.Y), steps(local.Z)}));
			++shifts;
		}
		// The ground for the scout, while there is one, and then for the eye.
		ecs::Entity now;
		store.Query<const scene::RenderCamera>().Each([&](ecs::Entity entity, const scene::RenderCamera &) {
			if (store.ParentOf(entity) != ecs::NULL_ENTITY) now = entity;
		});
		if (now != scout) {
			if (scouted != nullptr) scouted->Retire();
			scouted = now != ecs::NULL_ENTITY ? std::make_unique<TerrainChunks>(pool) : nullptr;
			scout = now;
		}
		// Each fourth scout never says that its ground is there.
		const bool dumb = trips % 4 == 3;
		eye = PlaceOf(store, camera);
		// The ground of eight journeys is made. For the others it is only said to be there, which is enough
		// to see where they end.
		const bool makes = trips < 8;
		// The eye's own set, still at work on the place it is about to leave, takes its part of a share too.
		// So a frame has more of them here, or a scout would run out of patience for want of turns.
		if (makes)
			frame(SHARE * 4, [&] {
				if (scouted != nullptr) shown.TakeOver(*scouted, request(eye));
				shown.Update(request(eye));
				place(shown);
				if (scouted == nullptr) return true;
				scouted->Update(request(PlaceOf(store, scout)));
				place(*scouted);
				return dumb || scouted->Settled();
			});
		if (scouted != nullptr)
			scene::NoteCameraGround(
				store,
				scout,
				{.Chunks = int32_t(scouted->Shown().size()),
				 .Waiting = int32_t(scouted->Coming()),
				 .Whole = (scouted->Settled() || !makes) && !dumb,
				 .FineWithin = dumb	   ? 0.0f
							   : makes ? float(scouted->FineWithin())
									   : 1.0e9f}
			);
		// The eye that comes sees what the scout saw, in its first frame there.
		if (makes && !dumb) blank += covered(shown, eye) ? 0 : 1;
		ecs::AttributeValue value;
		if (ecs::GetAttribute(store, scene::WorkspaceOf(store), core::Name("Trips"), value))
			trips = size_t(Number(store, "Trips"));
	}
	INFO(runtime->LastError());
	REQUIRE(trips == 20);
	CHECK(shifts >= 20);
	CHECK(blank == 0);
	for (size_t trip = 1; trip <= 20; ++trip) {
		const std::string number = std::to_string(trip);
		INFO("trip " << number);
		const double lift = Number(store, "Lift" + number), over = Number(store, "Over" + number);
		CHECK(Number(store, "Right" + number) == 1.0);
		CHECK(lift == ((trip - 1) % 4 == 3 ? 2000.0 : 0.0));
		CHECK(over > 1.0);
		// Beside a slope the nearest ground is not the one below.
		CHECK(over < Number(store, "Asked" + number) + lift + 1.0);
	}

	// --- the hole afterwards ---------------------------------------------------

	CHECK(Dug(scene::TerrainSnapshotOf(store), hole));
	core::ByteWriter saved;
	REQUIRE(store.Save(saved));
	ecs::Store restored("planet.system.again");
	core::ByteReader loader(saved.Bytes());
	REQUIRE(restored.Load(loader));
	CHECK(Dug(scene::TerrainSnapshotOf(restored), hole));
	settle(shown, path.back());
	CHECK(std::ranges::any_of(shown.Shown(), [](const TerrainChunks::Chunk *chunk) {
		return chunk->Key.Level == 0;
	}));
	// Nothing of twenty journeys is held on to. The last scout goes a second after the eye came.
	if (scouted != nullptr) scouted->Retire();
	shown.Retire();
	const auto end = std::chrono::steady_clock::now() + std::chrono::minutes(1);
	while (!pool.Empty() && std::chrono::steady_clock::now() < end) {
		pool.Tend();
		pool.Place(pool.Waiting().size());
		(void)pool.TakeDropped();
	}
	CHECK(pool.Empty());
}
