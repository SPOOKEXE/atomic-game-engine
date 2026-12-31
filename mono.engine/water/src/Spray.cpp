#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/water/ShoreSurface.hpp>
#include <engine/water/Spray.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>

namespace engine::water {
	namespace {
		using core::Vector3;

		// Metres before the line of the water where a wave shows which way it runs. Nearer in,
		// the surface is the sheet that climbs the rock, and that always climbs.
		constexpr float WAVE_AHEAD = 2.5f;
		// Metres before it where the water of the face itself is looked at.
		constexpr float FACE_AHEAD = 0.2f;
		// Metres of water there must be `WAVE_AHEAD` before the line. With less it is a
		// beach: the wave breaks and runs out on it.
		constexpr float LEAST_WATER = 1.0f;

		// Metres a second the water at a face rises, from the least that throws spray to all
		// of it. The foam of `water-shore-memory.comp` starts at the same one.
		//@{
		constexpr float STRIKE_STARTS = 0.12f;
		constexpr float STRIKE_FULL = 0.75f;
		//@}
		// A wave strikes when the rise has come down to this share of its most, and the face
		// is ready for the next at that one.
		//@{
		constexpr float STRUCK_SHARE = 0.8f;
		constexpr float READY_SHARE = 0.4f;
		//@}

		// Share of the long waves at a place that come square to the wall, see `ShoreWall`, from which
		// on every wave there is one that strikes.
		constexpr float FACES_FROM = 0.25f;

		// Watts for each metre of a fall's width, from the least that throws spray to all of
		// it. A step in a creek brings less than one kilowatt, and the falls of a generated
		// land mostly 30 to 600.
		//@{
		constexpr float FALL_STARTS = 5.0e3f;
		constexpr float FALL_FULL = 1.0e6f;
		//@}

		// Faces whose waves are followed at a time, the nearest first. Every other one is
		// asked in a step, as a wave takes seconds to come in.
		constexpr size_t MOST_FACES = 64;
		// Metres from an eye at which a face needs waves twice as strong for a place.
		constexpr float NEARS = 25.0f;
		// Rows of blocks looked through in a step for the strike points of a new map.
		constexpr int32_t ROWS_A_STEP = 8;
		// Metres from the eye from which on spray gets less, to nothing at `SPRAY_REACH`.
		constexpr float FADES_FROM = 100.0f;
		constexpr float FADE_SECONDS = 0.5f;
		// A source that is shown counts for so much more than one that is not, so that two
		// alike do not take turns.
		constexpr float KEPT = 1.3f;
		// Metres round an eye where it does not matter which way it looks.
		constexpr float ALL_ROUND = 6.0f;

		float Ease(float low, float high, float value) {
			const float share = std::clamp((value - low) / (high - low), 0.0f, 1.0f);
			return share * share * (3.0f - 2.0f * share);
		}

		int32_t BlockCells(const ShoreMap &map) {
			return std::max(static_cast<int32_t>(std::lround(STRIKE_SPACING / map.CellMetres)), 1);
		}

		float GroundOf(const ShoreMap &map, int32_t x, int32_t z) {
			const auto column = static_cast<size_t>(std::clamp(x, 0, map.CellsX - 1));
			const auto row = static_cast<size_t>(std::clamp(z, 0, map.CellsZ - 1));
			return map.Cells[row * static_cast<size_t>(map.CellsX) + column].Ground;
		}

		// How near the nearest eye that sees a place is, in metres. Infinite when none does.
		float SeenFrom(std::span<const SprayEye> eyes, const Vector3 &place) {
			float nearest = std::numeric_limits<float>::infinity();
			for (const SprayEye &eye : eyes) {
				const Vector3 way = place - eye.Place;
				const float away = way.Magnitude();
				if (away < SPRAY_REACH && (away < ALL_ROUND || way.Dot(eye.Ahead) >= away * eye.CosHalf))
					nearest = std::min(nearest, away);
			}
			return nearest;
		}

		// How near the nearest eye is along the widest of the three axes, by which the ground
		// picks its cells.
		float WidestAxis(std::span<const SprayEye> eyes, const Vector3 &place) {
			float nearest = std::numeric_limits<float>::infinity();
			for (const SprayEye &eye : eyes) {
				const Vector3 way = place - eye.Place;
				nearest = std::min(nearest, std::max({std::fabs(way.X), std::fabs(way.Y), std::fabs(way.Z)}));
			}
			return nearest;
		}

		uint64_t IdOf(ecs::Entity body, SprayKind kind, size_t index) {
			return (static_cast<uint64_t>(body.Id) * 0x9e3779b97f4a7c15ull) ^
				   (static_cast<uint64_t>(index) << 1) ^ static_cast<uint64_t>(kind);
		}
	}

	int32_t StrikeRows(const ShoreMap &map) {
		const int32_t side = BlockCells(map);
		return (map.CellsZ + side - 1) / side;
	}

	void FindStrikePoints(const ShoreMap &map, int32_t first, int32_t rows, std::vector<StrikePoint> &found) {
		constexpr std::array<std::pair<int32_t, int32_t>, 4> BESIDE{{{-1, 0}, {1, 0}, {0, -1}, {0, 1}}};
		const int32_t side = BlockCells(map), last = std::min(first + rows, StrikeRows(map));
		const float cell = map.CellMetres;
		for (int32_t blockZ = first; blockZ < last; blockZ++)
			for (int32_t blockX = 0; blockX * side < map.CellsX; blockX++) {
				// The place nearest to the middle of the block where the ground comes out of
				// the water, so that the points lie evenly.
				const float middleX = (static_cast<float>(blockX) + 0.5f) * static_cast<float>(side) * cell;
				const float middleZ = (static_cast<float>(blockZ) + 0.5f) * static_cast<float>(side) * cell;
				float nearest = std::numeric_limits<float>::infinity();
				StrikePoint point;
				for (int32_t z = blockZ * side; z < std::min((blockZ + 1) * side, map.CellsZ); z++)
					for (int32_t x = blockX * side; x < std::min((blockX + 1) * side, map.CellsX); x++) {
						const float wet = GroundOf(map, x, z);
						if (wet >= 0.0f) continue;
						for (const auto &[stepX, stepZ] : BESIDE) {
							const float dry = GroundOf(map, x + stepX, z + stepZ);
							if (dry < 0.0f) continue;
							const float share = wet / (wet - dry);
							const float atX =
								(static_cast<float>(x) + 0.5f + static_cast<float>(stepX) * share) * cell;
							const float atZ =
								(static_cast<float>(z) + 0.5f + static_cast<float>(stepZ) * share) * cell;
							const float away = std::hypot(atX - middleX, atZ - middleZ);
							if (away >= nearest) continue;
							nearest = away;
							point.X = atX, point.Z = atZ;
						}
					}
				if (std::isinf(nearest)) continue;
				// Which way it faces, from all ground within a couple of metres, as a wave is
				// too long to see what is smaller.
				float outX = 0.0f, outZ = 0.0f;
				const auto around = static_cast<int32_t>(std::ceil(STRIKE_SPACING / cell));
				const auto cellX = static_cast<int32_t>(point.X / cell),
						   cellZ = static_cast<int32_t>(point.Z / cell);
				for (int32_t z = -around; z <= around; z++)
					for (int32_t x = -around; x <= around; x++) {
						const float ground = std::clamp(GroundOf(map, cellX + x, cellZ + z), -2.0f, 2.0f);
						outX -= ground * static_cast<float>(x);
						outZ -= ground * static_cast<float>(z);
					}
				const float length = std::hypot(outX, outZ);
				if (length < 1.0e-3f) continue;
				point.OutX = outX / length, point.OutZ = outZ / length;
				const ShoreCell ahead =
					map.CellAt(point.X + point.OutX * WAVE_AHEAD, point.Z + point.OutZ * WAVE_AHEAD);
				if (-ahead.Ground >= LEAST_WATER) found.push_back(point);
			}
	}

	float FallSpray(float watts) {
		if (!(watts > FALL_STARTS)) return 0.0f;
		return std::min(std::log(watts / FALL_STARTS) / std::log(FALL_FULL / FALL_STARTS), 1.0f);
	}

	struct SprayCollector::State {
		// One strike point and the wave that comes to it.
		struct Face {
			StrikePoint Point;
			// The slowest and then the fastest the water has risen since the face was ready.
			//@{
			float Least = 0.0f;
			float Most = 0.0f;
			//@}
			bool Ready = false;
			// Of the last waves, so that a face the sea does not reach gives up its place.
			float Vigour = 0.5f;
			// `SpraySource::Rise` of the last wave.
			float Rise = 0.0f;
		};
		struct Shore {
			ecs::Entity Body;
			std::shared_ptr<const ShoreMap> Map;
			// Rows of blocks looked through so far.
			int32_t Rows = 0;
			std::vector<StrikePoint> Found;
			std::vector<Face> Faces;
			bool Used = false;
		};
		struct NearFace {
			float Away = 0.0f;
			uint32_t Index = 0;
		};
		struct Candidate {
			SpraySource Source;
			float Rank = 0.0f;
		};

		std::vector<Shore> Shores;
		std::vector<NearFace> Near;
		std::vector<Candidate> Seen;
		std::vector<uint32_t> Pieces;
		std::vector<SpraySource> Shown;
		size_t Asked = 0;
		uint32_t Turn = 0;

		void Offer(SpraySource source, float away, float vigour) {
			const auto held = std::ranges::find(Shown, source.Id, &SpraySource::Id);
			const float kept = held != Shown.end() ? KEPT : 1.0f;
			Seen.push_back({source, vigour * kept / std::max(away, 1.0f)});
		}

		// @param perWidth Metres from the eye for each metre of a fall's width where its water
		// ends. Infinite for water that never does.
		void
		TakeFalls(const CompiledWater &water, float amount, float perWidth, std::span<const SprayEye> eyes) {
			const std::span<const RiverFall> falls = water.Rivers->RiverFalls();
			if (falls.empty()) return;
			for (size_t index = 0; index < eyes.size(); index++) {
				const Vector3 at = eyes[index].Place - water.RiversZero;
				const Vector3 reach{SPRAY_REACH, 0.0f, SPRAY_REACH};
				water.Rivers->Over({at - reach, at + reach}, Pieces);
				for (const uint32_t piece : Pieces)
					for (const RiverFall &fall :
						 std::ranges::equal_range(falls, piece, {}, &RiverFall::Piece)) {
						const Vector3 place = water.RiversZero + fall.Foot;
						const float away = SeenFrom(eyes, place);
						Asked++;
						if (std::isinf(away)) continue;
						const float ends = std::min(SPRAY_REACH, perWidth * fall.HalfWidth * 2.0f);
						const float share = FADES_FROM / SPRAY_REACH;
						const float strength = FallSpray(fall.Watts) *
											   (1.0f - Ease(FADES_FROM, SPRAY_REACH, away)) *
											   (1.0f - Ease(ends * share, ends, WidestAxis(eyes, place)));
						const uint64_t id =
							IdOf(water.Body, SprayKind::Fall, static_cast<size_t>(&fall - falls.data()));
						// Two eyes may see one fall.
						if (strength <= 0.0f || std::ranges::any_of(Seen, [&](const Candidate &seen) {
								return seen.Source.Id == id;
							}))
							continue;
						Offer(
							{.Id = id,
							 .Kind = SprayKind::Fall,
							 .Body = water.Body,
							 .Place = place,
							 .Out = fall.Along,
							 .HalfWidth = fall.HalfWidth,
							 .Height = fall.Height,
							 .Strength = strength * amount},
							away,
							strength
						);
					}
			}
		}

		// The faces of a shore. Null until all of its map is looked through: those of the map
		// before it stay until then.
		Shore &FacesOf(const CompiledWater &water) {
			auto held = std::ranges::find(Shores, water.Body, &Shore::Body);
			if (held == Shores.end()) {
				held = Shores.emplace(held);
				held->Body = water.Body;
			}
			Shore &shore = *held;
			shore.Used = true;
			if (shore.Map != water.Shore.Map) {
				// The faces found so far stay where they are when the box moves on.
				if (shore.Map == water.Shore.Last)
					for (Face &face : shore.Faces) {
						face.Point.X += water.Shore.LastShift.X;
						face.Point.Z += water.Shore.LastShift.Z;
					}
				shore.Map = water.Shore.Map;
				shore.Rows = 0;
				shore.Found.clear();
			}
			const int32_t rows = StrikeRows(*shore.Map);
			if (shore.Rows >= rows) return shore;
			FindStrikePoints(*shore.Map, shore.Rows, ROWS_A_STEP, shore.Found);
			shore.Rows += ROWS_A_STEP;
			if (shore.Rows >= rows) {
				shore.Faces.clear();
				for (const StrikePoint &point : shore.Found)
					shore.Faces.push_back({.Point = point});
			}
			return shore;
		}

		// Looks at the water of a face, and gives the strength of a wave that strikes it now.
		float Follow(Face &face, const CompiledWater &water) {
			const StrikePoint &point = face.Point;
			const auto at = [&](float ahead) {
				Asked++;
				return EvaluateShore(
					water.Shore,
					water.Waves,
					water.Shore.Corner.X + point.X + point.OutX * ahead,
					water.Shore.Corner.Z + point.Z + point.OutZ * ahead
				);
			};
			const ShorePoint now = at(FACE_AHEAD);
			const float rise = now.Velocity.Y;
			if (!face.Ready) {
				if (rise >= READY_SHARE * face.Most) return 0.0f;
				face.Ready = true;
				face.Least = rise;
			}
			// The end of one rise is not the start of the next.
			if (rise <= face.Least) face.Least = face.Most = rise;
			face.Most = std::max(face.Most, rise);
			if (face.Most - std::max(face.Least, 0.0f) < STRIKE_STARTS || rise > STRUCK_SHARE * face.Most ||
				now.Offset.Y <= 0.0f)
				return 0.0f;
			face.Ready = false;
			// Waves that came square to the wall ran into it. Of others the one a little further out
			// says whether it ran into the rock or past it.
			bool strikes = water.Shore.Map->WallAt(point.X, point.Z).Share > FACES_FROM;
			if (!strikes) {
				const Vector3 wave = at(WAVE_AHEAD).Velocity;
				strikes = wave.X * point.OutX + wave.Z * point.OutZ < 0.0f;
			}
			const float strength = strikes ? Ease(STRIKE_STARTS, STRIKE_FULL, face.Most) : 0.0f;
			face.Rise = face.Most;
			face.Vigour += (strength - face.Vigour) * 0.3f;
			return strength;
		}

		void
		TakeStrikes(const CompiledWater &water, float amount, std::span<const SprayEye> eyes, bool moves) {
			Shore &shore = FacesOf(water);
			Near.clear();
			const auto placeOf = [&](const Face &face) {
				return Vector3{
					water.Shore.Corner.X + face.Point.X, water.SurfaceY, water.Shore.Corner.Z + face.Point.Z
				};
			};
			for (size_t index = 0; index < shore.Faces.size(); index++)
				if (const float away = SeenFrom(eyes, placeOf(shore.Faces[index])); !std::isinf(away))
					Near.push_back({away, static_cast<uint32_t>(index)});
			if (Near.size() > MOST_FACES) {
				std::ranges::nth_element(Near, Near.begin() + MOST_FACES, {}, &NearFace::Away);
				Near.resize(MOST_FACES);
			}
			for (const NearFace &near : Near) {
				Face &face = shore.Faces[near.Index];
				const float struck = moves && near.Index % 2 == Turn % 2 ? Follow(face, water) : 0.0f;
				const float far = 1.0f - Ease(FADES_FROM, SPRAY_REACH, near.Away);
				Offer(
					{.Id = IdOf(water.Body, SprayKind::Strike, near.Index),
					 .Kind = SprayKind::Strike,
					 .Body = water.Body,
					 .Place = placeOf(face),
					 .Out = {face.Point.OutX, 0.0f, face.Point.OutZ},
					 .HalfWidth = STRIKE_SPACING * 0.5f,
					 .Strength = far * amount,
					 .Struck = struck * far * amount,
					 .Rise = face.Rise},
					near.Away,
					std::max(face.Vigour, 0.02f) * far * NEARS / (NEARS + near.Away)
				);
			}
		}

		// Keeps the sources that are shown and still seen, lets the others fade, and fills the
		// places that are free with the best of the rest.
		void Choose(float seconds) {
			const float step = seconds / FADE_SECONDS;
			if (Seen.size() > MAX_SPRAY_SOURCES)
				std::ranges::nth_element(
					Seen, Seen.begin() + MAX_SPRAY_SOURCES, std::greater{}, &Candidate::Rank
				);
			for (SpraySource &shown : Shown) {
				const auto seen = std::ranges::find(Seen, shown.Id, [](const Candidate &candidate) {
					return candidate.Source.Id;
				});
				const bool stays =
					static_cast<size_t>(seen - Seen.begin()) < MAX_SPRAY_SOURCES && seen != Seen.end();
				const float share = std::clamp(shown.Shown + (stays ? step : -step), 0.0f, 1.0f);
				if (seen == Seen.end()) {
					shown.Struck = 0.0f;
				} else {
					shown = seen->Source;
					// It has its place.
					seen->Rank = 0.0f;
				}
				shown.Shown = share;
			}
			std::erase_if(Shown, [](const SpraySource &shown) { return shown.Shown <= 0.0f; });
			const size_t best = std::min(Seen.size(), MAX_SPRAY_SOURCES);
			std::ranges::sort(Seen.begin(), Seen.begin() + best, std::greater{}, &Candidate::Rank);
			for (size_t index = 0; index < best && Shown.size() < MAX_SPRAY_SOURCES; index++) {
				if (Seen[index].Rank <= 0.0f) break;
				Shown.push_back(Seen[index].Source);
				Shown.back().Shown = std::min(step, 1.0f);
			}
		}
	};

	SprayCollector::SprayCollector() : Held(std::make_unique<State>()) {}
	SprayCollector::~SprayCollector() = default;

	void SprayCollector::Step(
		const ecs::Store &store, const WaterField &field, std::span<const SprayEye> eyes, float seconds
	) {
		State &held = *Held;
		held.Asked = 0;
		held.Seen.clear();
		for (State::Shore &shore : held.Shores)
			shore.Used = false;
		for (const CompiledWater &water : field.Bodies) {
			if (water.Rivers == nullptr && water.Shore.Map == nullptr) continue;
			const auto *look = store.Get<scene::WaterAppearance>(water.Body);
			const float amount = look != nullptr ? look->Spray : scene::WaterAppearance{}.Spray;
			if (!(amount > 0.0f)) continue;
			ENGINE_PROFILE_CAT("water.spray-sources", core::ProfileCategory::Particles);
			ENGINE_DELTA("water.spray.sources.find");
			if (water.Rivers != nullptr)
				held.TakeFalls(
					water,
					std::min(amount, 2.0f),
					water.OfGround ? scene::RiverSwitchMetres(scene::SmoothTerrainSettings(store).Detail)
								   : std::numeric_limits<float>::infinity(),
					eyes
				);
			else
				held.TakeStrikes(water, std::min(amount, 2.0f), eyes, seconds > 0.0f);
		}
		std::erase_if(held.Shores, [](const State::Shore &shore) { return !shore.Used; });
		held.Turn++;
		if (!held.Seen.empty() || !held.Shown.empty()) held.Choose(std::max(seconds, 0.0f));
	}

	std::span<const SpraySource> SprayCollector::Sources() const {
		return Held->Shown;
	}

	size_t SprayCollector::Asked() const {
		return Held->Asked;
	}
}
