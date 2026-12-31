#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetRivers.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/water/RoundMouths.hpp>
#include <engine/water/RoundRivers.hpp>
#include <engine/water/RoundWater.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <span>
#include <vector>

namespace engine::water {
	namespace {
		using core::Vector3;
		using scene::PlanetPlace;

		// Metres of water over no known ground.
		constexpr float ROUND_NO_BED = 4000.0f;
		// Metres of depth that waves are made for, which slow long ones over less. A sea has one set.
		constexpr float ROUND_SEA_DEPTH = 200.0f, ROUND_LAKE_DEPTH = 20.0f;
		// How much of what is round a place has to be a lake for it to have water: ground that is
		// none of the lake's hollow may lie lower than this far out.
		constexpr double ROUND_LEAST_LAKE = 0.02;
		// The share of a lake from which its waves begin, and that at which they are whole.
		constexpr float ROUND_LAKE_CALM = 0.45f, ROUND_LAKE_WHOLE = 0.75f;

		float RoundEased(float value) {
			const float clamped = std::clamp(value, 0.0f, 1.0f);
			return clamped * clamped * (3.0f - 2.0f * clamped);
		}

		// The sea nobody spoke for: as rough as so wide a water gets in a fresh breeze.
		RoundDress PlainRoundSea(ecs::Entity planet, double radius) {
			RoundDress dress;
			dress.Body = planet;
			dress.Settings.Density = 1025.0f;
			dress.Waving.Model = scene::WaterWaveModel::WindSea;
			dress.Waving.WindSpeed = 8.0f;
			dress.Waving.Fetch = float(std::clamp(radius * 1.0e-4, 0.1, 100.0));
			dress.Waving.Length = float(std::clamp(radius * 0.01, 5.0, 90.0));
			dress.Waving.Count = 14;
			return dress;
		}

		RoundDress PlainRoundLakes(ecs::Entity planet) {
			RoundDress dress;
			dress.Body = planet;
			dress.Waving.Model = scene::WaterWaveModel::WindSea;
			dress.Waving.WindSpeed = 5.0f;
			dress.Waving.Fetch = 1.5f;
			dress.Waving.Length = 9.0f;
			return dress;
		}

		struct RoundWay {
			PlanetPlace Up{0.0, 1.0, 0.0};
			// Metres from the middle.
			double Out = 0.0;
		};
		RoundWay RoundWayOut(const PlanetPlace &middle, const Vector3 &place) {
			RoundWay way;
			const PlanetPlace from{
				double(place.X) - middle[0], double(place.Y) - middle[1], double(place.Z) - middle[2]
			};
			way.Out = std::sqrt(from[0] * from[0] + from[1] * from[1] + from[2] * from[2]);
			// In the very middle every way is out.
			if (way.Out > 1.0e-6) way.Up = {from[0] / way.Out, from[1] / way.Out, from[2] / way.Out};
			return way;
		}
	}

	core::CFrame LevelFrame(const Vector3 &place, const PlanetPlace &up) {
		const Vector3 over{float(up[0]), float(up[1]), float(up[2])};
		return core::CFrame(place) * core::CFrame::FromRotationBetweenVectors(Vector3::YAxis, over);
	}

	float RoundWaveShare(float waveNumber, double radius, double cosine) {
		const double length = 2.0 * std::numbers::pi / double(waveNumber);
		const double none = std::min(4.0 * length, 0.05 * radius);
		const double whole = std::min(24.0 * length, 0.3 * radius);
		return RoundEased(float((radius * cosine - none) / (whole - none)));
	}

	double RoundWaveRise(int32_t index) {
		// Steps of the golden ratio lie evenly however many there are. The first wave stays level.
		const double turns = 0.5 + 0.6180339887498949 * double(index);
		return 1.5 * (turns - std::floor(turns) - 0.5);
	}

	RoundWave RoundWaveAt(
		const Wave &wave, double radius, const PlanetPlace &up, const core::CFrame &frame, double rise
	) {
		const double flat =
			std::sqrt(1.0 - rise * rise) / std::hypot(double(wave.DirectionX), double(wave.DirectionZ));
		const PlanetPlace axis{double(wave.DirectionX) * flat, rise, double(wave.DirectionZ) * flat};
		const double sine = axis[0] * up[0] + axis[1] * up[1] + axis[2] * up[2];
		// What of the axis lies along the ground, worked out that way so that it stays right close to
		// where the wave begins, and in doubles: the last bit of a float is half a metre of the Earth.
		const PlanetPlace level{axis[0] - sine * up[0], axis[1] - sine * up[1], axis[2] - sine * up[2]};
		const double cosine = std::sqrt(level[0] * level[0] + level[1] * level[1] + level[2] * level[2]);
		const Vector3 local = frame.VectorToObjectSpace({float(level[0]), float(level[1]), float(level[2])});
		// From the top of the ball on.
		const double turned = std::atan2(sine, cosine) - std::asin(rise);
		const double phase = double(wave.WaveNumber) * radius * turned + double(wave.Phase);
		return {local.X, local.Z, float(sine), float(std::remainder(phase, 2.0 * std::numbers::pi))};
	}

	WaveSet
	RoundWavesAt(const WaveSet &waves, double radius, const PlanetPlace &up, const core::CFrame &frame) {
		WaveSet set = waves;
		for (int32_t index = 0; index < set.Count; index++) {
			Wave &wave = set.Waves[size_t(index)];
			const RoundWave here =
				RoundWaveAt(waves.Waves[size_t(index)], radius, up, frame, RoundWaveRise(index));
			const float cosine = std::sqrt(here.AxisX * here.AxisX + here.AxisZ * here.AxisZ);
			wave.Phase = here.Phase;
			wave.Amplitude *= RoundWaveShare(wave.WaveNumber, radius, cosine);
			if (cosine > 1.0e-6f) {
				wave.DirectionX = here.AxisX / cosine;
				wave.DirectionZ = here.AxisZ / cosine;
			}
		}
		return set;
	}

	const RoundWater::Ball &RoundWater::Nearest(const Vector3 &place) const {
		const Ball *best = &Balls.front();
		double least = std::numeric_limits<double>::infinity();
		for (const Ball &ball : Balls)
			if (const double off = std::abs(RoundWayOut(ball.Middle, place).Out - ball.Radius); off < least) {
				least = off;
				best = &ball;
			}
		return *best;
	}

	scene::PlanetLake RoundWater::Ball::LakeOver(const PlanetPlace &up, double bed) const {
		if (Land == nullptr) return {};
		const scene::PlanetLake lake = Land->LakeAt(up);
		const bool stands =
			lake.Share > ROUND_LEAST_LAKE && lake.Level > bed && !(HasSea && lake.Level <= Sea);
		return stands ? lake : scene::PlanetLake{};
	}

	LevelWater RoundWater::LevelAt(const Vector3 &place) const {
		LevelWater out;
		if (Balls.empty()) return out;
		const Ball &ball = Nearest(place);
		const RoundWay way = RoundWayOut(ball.Middle, place);
		out.Altitude = way.Out - ball.Radius;
		out.Frame = LevelFrame(place, way.Up);
		const double bed = ball.Land != nullptr ? ball.Land->HeightAt(way.Up) : -double(ROUND_NO_BED);
		const scene::PlanetLake lake = ball.LakeOver(way.Up, bed);
		const bool inLake = lake.Share > 0.0;
		const bool still = inLake || (ball.HasSea && ball.Sea > bed);
		const double level = inLake ? lake.Level : ball.Sea;
		scene::PlanetRiver river;
		// Where a river ends in still water, the higher of the two is on top.
		const bool inRiver =
			ball.Land != nullptr && ball.Land->RiverAt(way.Up, 0.0, river) && river.Surface > bed;
		const RoundMouths::Still mouth =
			ball.Mouths != nullptr && still ? ball.Mouths->At(way.Up, level) : RoundMouths::Still{};
		// The last of it is told as the still water, for its waves are not up again there.
		const bool runs = inRiver && (!still || river.Surface > level + (mouth.Near ? RIVER_STILL : 0.0));
		if (!runs && !still) return out;

		out.Dress = runs || inLake ? ball.LakeDress : ball.SeaDress;
		const RoundDress &dress = Dresses[out.Dress];
		CompiledWater water;
		water.Body = dress.Body;
		water.Settings = dress.Settings;
		water.Settings.Shape = scene::WaterShape::Ocean;
		water.Settings.Level = water.Settings.Displaced = 0.0f;
		const double surface = runs					   ? river.Surface
							   : inRiver && mouth.Near ? std::max(river.Surface, level)
													   : level;
		water.SurfaceY = float(surface - out.Altitude);
		water.Position = {0.0f, water.SurfaceY, 0.0f};
		water.Settings.Size.Y = float(surface - bed);
		water.Waves = RoundWavesAt(dress.Waves, ball.Radius, way.Up, out.Frame);
		if (inRiver) {
			// Slower along the banks than in the middle, as in `CompiledWater` of a flat river, and
			// slower the more still water it has run into. Out at sea nothing is left of its bed.
			const double side = std::clamp(1.0 + river.Away / std::max(river.Half, 0.01), 0.0, 1.0);
			const double speed = river.Speed * (1.0 - 0.7 * side * side) *
								 std::min(river.Depth / std::max(surface - bed, 0.01), 1.0) *
								 (runs || mouth.Own <= 0.0f ? 1.0 : 1.0 - double(mouth.Out));
			const Vector3 along{float(river.Along[0]), float(river.Along[1]), float(river.Along[2])};
			water.Settings.Flow = water.Settings.Flow + out.Frame.VectorToObjectSpace(along * float(speed));
		}
		if (!runs && mouth.Own > 0.0f)
			water.Settings.Flow = water.Settings.Flow + out.Frame.VectorToObjectSpace(mouth.Flow * mouth.Out);
		if (runs) {
			// Wind has no way to go on a river, so it has the ripples of its current and no waves.
			for (int32_t index = 0; index < water.Waves.Count; index++)
				water.Waves.Waves[size_t(index)].Amplitude = 0.0f;
			water.Waves.Reach = 0.0f;
		} else if (inLake || mouth.Waves < 1.0f) {
			const float share =
				mouth.Waves *
				(inLake ? RoundEased(
							  (float(lake.Share) - ROUND_LAKE_CALM) / (ROUND_LAKE_WHOLE - ROUND_LAKE_CALM)
						  )
						: 1.0f);
			for (int32_t index = 0; index < water.Waves.Count; index++)
				water.Waves.Waves[size_t(index)].Amplitude *= share;
		}
		constexpr float ENDLESS = std::numeric_limits<float>::infinity();
		water.Bounds = {
			{-ENDLESS, water.BedY(), -ENDLESS}, {ENDLESS, water.SurfaceY + water.Waves.Reach, ENDLESS}
		};
		out.Field.Bodies.push_back(std::move(water));
		return out;
	}

	namespace {
		// What lies over the zero of a level frame, turned into the world's axes.
		std::optional<WaterSample> SampleOf(const LevelWater &level) {
			std::optional<WaterSample> sample = level.Field.At(Vector3::Zero);
			if (!sample) return sample;
			sample->Normal = level.Frame.VectorToWorldSpace(sample->Normal);
			sample->Velocity = level.Frame.VectorToWorldSpace(sample->Velocity);
			sample->Up = level.Frame.UpVector();
			return sample;
		}
	}

	std::optional<WaterSample> RoundWater::At(const Vector3 &place) const {
		if (Balls.empty() || !std::isfinite(place.X + place.Y + place.Z)) return std::nullopt;
		const LevelWater level = LevelAt(place);
		std::optional<WaterSample> sample = SampleOf(level);
		if (!sample) return sample;
		sample->Height += float(level.Altitude);
		sample->RestHeight += float(level.Altitude);
		return sample;
	}

	std::optional<WaterSample> RoundWater::Over(const Vector3 &place) const {
		if (Balls.empty() || !std::isfinite(place.X + place.Y + place.Z)) return std::nullopt;
		return SampleOf(LevelAt(place));
	}

	bool RoundWater::Reaches(const Vector3 &place, float reach) const {
		if (Balls.empty()) return false;
		const Ball &ball = Nearest(place);
		const RoundWay way = RoundWayOut(ball.Middle, place);
		const double low = way.Out - ball.Radius - double(reach);
		if (low > ball.Highest) return false;
		if (ball.HasSea && low < ball.Sea + double(Dresses[ball.SeaDress].Waves.Reach)) return true;
		if (ball.Land == nullptr) return false;
		if (const scene::PlanetRivers *const rivers = ball.Land->AllRivers(); rivers != nullptr) {
			// Further than they are looked for, one may be anywhere.
			if (double(reach) > rivers->Reach()) return true;
			scene::PlanetRiver river;
			// No river rises by more than a metre in each.
			if (ball.Land->RiverAt(way.Up, double(reach), river) && low < river.Surface + double(reach))
				return true;
		}
		// A lake may begin beside the place, but its hollow does not reach further than its share.
		const scene::PlanetLake lake = ball.Land->LakeAt(way.Up);
		return lake.Share > 0.0 && low < lake.Level + double(Dresses[ball.LakeDress].Waves.Reach);
	}

	const RoundDress *RoundWater::Of(ecs::Entity body) const {
		const auto found = std::ranges::find(Dresses, body, &RoundDress::Body);
		return found != Dresses.end() ? &*found : nullptr;
	}

	bool HasRoundWater(ecs::Store &store) {
		return store.CountMatching<scene::TerrainPlanet>() != 0;
	}

	std::shared_ptr<const RoundWater> CompileRoundWater(ecs::Store &store, double seconds) {
		if (!HasRoundWater(store)) return nullptr;
		const scene::PlanetSet planets = scene::LocalPlanetsOf(store);
		if (!planets.Any()) return nullptr;
		auto made = std::make_shared<RoundWater>();
		// The ground and who it still waits for are taken together: a worker may lay the last river of a
		// planet at any moment, so a second look could find another number of them.
		std::shared_ptr<const scene::RoundGround> ground;
		std::vector<uint64_t> awaited;
		if (scene::HasSmoothTerrain(store)) {
			const scene::TerrainSnapshot snapshot =
				scene::TerrainSnapshotOf(store, scene::TerrainWait::Never);
			ground = snapshot.Round;
			if (snapshot.Awaited != nullptr)
				for (const scene::PlanetSet::Body &body : snapshot.Awaited->All())
					awaited.push_back(scene::PlanetSignature(body.Planet));
		}
		// No ground that could tell.
		if (ground == nullptr && awaited.empty())
			for (const scene::PlanetSet::Body &body : planets.All())
				if (scene::PlanetLandOf(store, body.Planet).State == scene::PlanetLandState::Awaited)
					awaited.push_back(scene::PlanetSignature(body.Planet));

		// Who speaks for which planet: the first of each shape, by its number.
		struct Speaker {
			ecs::Entity Body, Parent;
			scene::WaterShape Shape;
		};
		std::vector<Speaker> speakers;
		store.Query<const scene::WaterBody, const scene::Transform>().Without<scene::OutsideWorld>().Each(
			[&](ecs::Entity entity, const scene::WaterBody &settings, const scene::Transform &) {
				if (settings.Enabled && std::isfinite(settings.Level) &&
					(settings.Shape == scene::WaterShape::Ocean ||
					 settings.Shape == scene::WaterShape::Terrain))
					speakers.push_back({entity, store.ParentOf(entity), settings.Shape});
			}
		);
		std::ranges::sort(speakers, {}, [](const Speaker &speaker) { return speaker.Body.Id; });
		std::vector<std::pair<ecs::Entity, scene::TerrainPlanet>> rows;
		store.Each<const scene::TerrainPlanet>([&](ecs::Entity entity, const scene::TerrainPlanet &row) {
			rows.emplace_back(entity, scene::SanitizedPlanet(row));
		});
		std::ranges::sort(rows, {}, [](const auto &row) { return row.first.Id; });

		std::optional<ecs::Entity> provider;
		const auto dressOf = [&](ecs::Entity planet, scene::WaterShape shape, double radius) {
			const Speaker *speaker = nullptr;
			for (const Speaker &each : speakers) {
				if (each.Shape != shape) continue;
				if (each.Parent == planet) {
					speaker = &each;
					break;
				}
				// One under another planet speaks for that.
				if (speaker == nullptr && std::ranges::find(rows, each.Parent, [](const auto &row) {
											  return row.first;
										  }) == rows.end())
					speaker = &each;
			}
			const bool sea = shape == scene::WaterShape::Ocean;
			if (speaker != nullptr) {
				const auto known = std::ranges::find(made->Dresses, speaker->Body, &RoundDress::Body);
				if (known != made->Dresses.end()) return size_t(known - made->Dresses.begin());
			}
			RoundDress dress = sea ? PlainRoundSea(planet, radius) : PlainRoundLakes(planet);
			WaveConditions conditions;
			conditions.Depth = sea ? ROUND_SEA_DEPTH : ROUND_LAKE_DEPTH;
			conditions.Seconds = seconds;
			if (speaker != nullptr) {
				dress.Body = speaker->Body;
				dress.Settings = *store.Get<scene::WaterBody>(speaker->Body);
				const auto *waving = store.Get<scene::WaterWaves>(speaker->Body);
				dress.Waving = waving != nullptr ? *waving : scene::WaterWaves{};
				if (dress.Waving.Model == scene::WaterWaveModel::WindSea) {
					if (!provider) provider = WeatherProviderOf(store);
					const Vector3 over = store.Get<scene::Transform>(speaker->Body)->Frame.Position;
					if (const auto wind = WindOver(store, *provider, over)) {
						conditions.Wind = *wind;
						conditions.HasWind = true;
					}
				}
			}
			dress.Waves = MakeWaves(dress.Waving, conditions);
			made->Dresses.push_back(dress);
			return made->Dresses.size() - 1;
		};
		for (size_t index = 0, waiting = 0; index < planets.Count; ++index) {
			const scene::PlanetSet::Body &body = planets.Bodies[index];
			// Nobody knows its shores yet, so it has no water either.
			if (std::ranges::find(awaited, scene::PlanetSignature(body.Planet)) != awaited.end()) {
				waiting++;
				made->Awaited.push_back(body.Planet);
				continue;
			}
			RoundWater::Ball ball;
			ball.Middle = body.Middle;
			ball.Radius = double(body.Planet.Radius);
			ball.HasSea = body.Planet.HasSea;
			// While other numbers are on their way to the ground, its bodies may be fewer.
			if (ground != nullptr && ground->Bodies().size() + awaited.size() == planets.Count)
				ball.Land = ground->Bodies()[index - waiting].Land;
			const auto row =
				std::ranges::find(rows, body.Planet, [](const auto &each) { return each.second; });
			const ecs::Entity planet = row != rows.end() ? row->first : ecs::NULL_ENTITY;
			ball.SeaDress = dressOf(planet, scene::WaterShape::Ocean, ball.Radius);
			ball.LakeDress = dressOf(planet, scene::WaterShape::Terrain, ball.Radius);
			ball.Sea = double(body.Planet.SeaLevel) + double(made->Dresses[ball.SeaDress].Settings.Level);
			ball.Highest = ball.HasSea ? ball.Sea + double(made->Dresses[ball.SeaDress].Waves.Reach)
									   : -std::numeric_limits<double>::infinity();
			if (ball.Land != nullptr && ball.Land->Map() != nullptr)
				ball.Highest = std::max(
					ball.Highest,
					double(ball.Land->Map()->About().Highest) +
						double(made->Dresses[ball.LakeDress].Waves.Reach)
				);
			ball.Mouths = RoundMouths::Of(ball.Land, ball.Radius, ball.HasSea, ball.Sea);
			made->Balls.push_back(std::move(ball));
		}
		return made;
	}
}
