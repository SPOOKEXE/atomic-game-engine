#include "WaterPatch.hpp"
#include "WaterRegions.hpp"
#include "WaterWeather.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/math/Noise.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/water/RoundWater.hpp>
#include <engine/water/ShoreSurface.hpp>
#include <engine/water/WaterField.hpp>
#include <engine/water/WaterRegion.hpp>
#include <engine/world/WallClock.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <span>
#include <utility>

namespace engine::water {
	namespace {
		using core::Vector3;

		// Metres above the surface the wind that raises waves is read at.
		constexpr float WIND_HEIGHT = 10.0f;
		// Guesses at the rest point under a place. Each doubles the digits that
		// are right, and `SLOPE_LIMIT` in `Waves.cpp` keeps the first one close.
		constexpr int INVERSE_STEPS = 4;
		// The least metres from a side of a box in the air at which its waves are whole.
		constexpr float BOX_FADE = 0.25f;
		// Metres of water the waves of painted water are made for, which has no one depth.
		constexpr float PAINTED_DEPTH = 10.0f;

		float Smooth(float value) {
			const float clamped = std::clamp(value, 0.0f, 1.0f);
			return clamped * clamped * (3.0f - 2.0f * clamped);
		}

		bool Finite(const Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		// What is under a place before waves.
		struct RestWater {
			float SurfaceY = 0.0f;
			float Depth = 0.0f;
			float Fade = 1.0f;
			Vector3 Current;
			float Rapids = 0.0f;
		};

		// Metres from a level place to the edge of a rectangle or an ellipse,
		// negative outside. An ellipse's is a first-order estimate, exact at the
		// shore, and the shader's is the same one.
		float EdgeOf(const CompiledWater &water, float x, float z) {
			const Vector3 offset{x - water.Position.X, 0.0f, z - water.Position.Z};
			const float across = std::fabs(offset.Dot(water.AxisX));
			const float along = std::fabs(offset.Dot(water.AxisZ));
			const float halfX = std::max(water.Settings.Size.X * 0.5f, 0.001f);
			const float halfZ = std::max(water.Settings.Size.Z * 0.5f, 0.001f);
			if (water.Settings.Shape == scene::WaterShape::Rectangle)
				return std::min(halfX - across, halfZ - along);
			const float u = across / halfX, v = along / halfZ;
			const float radius = std::sqrt(u * u + v * v);
			if (radius < 0.0001f) return std::min(halfX, halfZ);
			const float slope = std::sqrt(u * u / (halfX * halfX) + v * v / (halfZ * halfZ)) / radius;
			return (1.0f - radius) / slope;
		}

		// The share of its width that water of the ground has at a place.
		float NarrowingAt(const CompiledWater &water, float x, float z) {
			if (!water.OfGround) return 1.0f;
			return static_cast<float>(scene::RiverNetwork::NarrowingAt(
				static_cast<double>(x) - water.RiversZero.X, static_cast<double>(z) - water.RiversZero.Z
			));
		}

		// @param river What `RiverChannels::At` says of the place, or of one near it with
		//              `Side` and `SurfaceY` moved on.
		std::optional<RestWater>
		RestInChannel(const CompiledWater &water, const RiverSpot &river, float x, float z) {
			const float half = river.HalfWidth, side = river.Side / (half * NarrowingAt(water, x, z));
			// The bank stands in the rest of its width.
			if (std::fabs(side) > 1.0f) return std::nullopt;
			RestWater rest;
			rest.SurfaceY = water.RiversZero.Y + river.SurfaceY;
			// A rounded bed, deepest in the middle.
			rest.Depth = river.Depth * (1.0f - side * side);
			rest.Fade = ShoreFadeAt(half - std::fabs(river.Side), std::min(water.Settings.ShoreFade, half));
			// Slower along the banks than in the middle.
			rest.Current = river.Along * (river.Speed * (1.0f - 0.7f * side * side));
			rest.Rapids = river.Rapids;
			return rest;
		}

		std::optional<RiverSpot> SpotIn(const CompiledWater &water, float x, float z) {
			return water.Rivers->At(x - water.RiversZero.X, z - water.RiversZero.Z);
		}

		std::optional<RestWater> RestAt(const CompiledWater &water, float x, float z) {
			if (water.Rivers != nullptr) {
				const auto river = SpotIn(water, x, z);
				return river ? RestInChannel(water, *river, x, z) : std::nullopt;
			}
			RestWater rest;
			rest.SurfaceY = water.SurfaceY;
			rest.Depth = std::max(water.SurfaceY - water.Position.Y + water.Settings.Size.Y, 0.0f);
			if (water.Settings.Shape == scene::WaterShape::Ocean) return rest;
			const float edge = EdgeOf(water, x, z);
			if (edge < 0.0f) return std::nullopt;
			rest.Fade = ShoreFadeAt(edge, water.Settings.ShoreFade);
			if (water.OfGround) {
				// Its hollow is round, as `scene::RiverPond` says.
				const Vector3 offset{x - water.Position.X, 0.0f, z - water.Position.Z};
				const float narrow = NarrowingAt(water, x, z) * 0.5f;
				const float across = offset.Dot(water.AxisX) / (water.Settings.Size.X * narrow);
				const float along = offset.Dot(water.AxisZ) / (water.Settings.Size.Z * narrow);
				const float share = 1.0f - across * across - along * along;
				if (share < 0.0f) return std::nullopt;
				rest.Depth *= share;
			}
			return rest;
		}

		// Water thinner than this, in metres, is damp ground.
		constexpr float SHOWN_WATER = 1.0e-3f;

		// The water in a simulated body's cells over a place. The surface runs
		// straight between the middles of wet cells, as it is drawn.
		std::optional<WaterSample> InCells(const CompiledWater &water, const Vector3 &place) {
			const WaterRegion &region = *water.Cells;
			const ShallowGrid &grid = region.Grid;
			const float x = (place.X - region.Corner.X) / grid.CellMetres;
			const float z = (place.Z - region.Corner.Z) / grid.CellMetres;
			if (!(x >= 0.0f && x < static_cast<float>(grid.CellsX)) ||
				!(z >= 0.0f && z < static_cast<float>(grid.CellsZ)))
				return std::nullopt;
			const auto isWet = [&](int32_t cellX, int32_t cellZ) {
				if (cellX < 0 || cellZ < 0 || cellX >= grid.CellsX || cellZ >= grid.CellsZ) return false;
				const size_t cell = grid.Index(cellX, cellZ);
				return grid.Held[cell] <= SHALLOW_FREE && grid.Water[cell] >= SHOWN_WATER;
			};
			const auto surfaceOf = [&](int32_t cellX, int32_t cellZ) {
				const size_t cell = grid.Index(cellX, cellZ);
				return grid.Bed[cell] + grid.Water[cell] + grid.Raised[cell];
			};
			const auto atX = static_cast<int32_t>(x), atZ = static_cast<int32_t>(z);
			if (!isWet(atX, atZ)) return std::nullopt;

			const float lowX = std::floor(x - 0.5f), lowZ = std::floor(z - 0.5f);
			float height = 0.0f, total = 0.0f;
			Vector3 speed;
			for (int32_t corner = 0; corner < 4; corner++) {
				const int32_t cellX = static_cast<int32_t>(lowX) + (corner & 1);
				const int32_t cellZ = static_cast<int32_t>(lowZ) + (corner >> 1);
				if (!isWet(cellX, cellZ)) continue;
				const float weight = (1.0f - std::fabs(x - 0.5f - static_cast<float>(cellX))) *
									 (1.0f - std::fabs(z - 0.5f - static_cast<float>(cellZ)));
				height += surfaceOf(cellX, cellZ) * weight;
				speed = speed + region.SpeedIn(cellX, cellZ) * weight;
				total += weight;
			}
			WaterSample sample;
			sample.Body = water.Body;
			sample.Height = region.Corner.Y + height / total;
			sample.RestHeight = sample.Height;
			sample.WaveShare = 0.0f;
			sample.Depth = sample.Height - region.Corner.Y - grid.Bed[grid.Index(atX, atZ)];
			sample.Velocity = speed / total + water.Settings.Flow;
			sample.Density = water.Settings.Density;
			// Water that outruns its own waves is white, as in a river.
			const float froude = speed.Magnitude() / total / std::sqrt(9.81f * std::max(sample.Depth, 0.05f));
			sample.Rapids = Smooth((froude - 0.8f) / 1.2f);
			if (isWet(atX - 1, atZ) && isWet(atX + 1, atZ) && isWet(atX, atZ - 1) && isWet(atX, atZ + 1)) {
				const float slopeX = surfaceOf(atX + 1, atZ) - surfaceOf(atX - 1, atZ);
				const float slopeZ = surfaceOf(atX, atZ + 1) - surfaceOf(atX, atZ - 1);
				sample.Normal = Vector3{-slopeX, 2.0f * grid.CellMetres, -slopeZ}.Unit();
			}
			return sample;
		}

		// Runs `with(body)` in order for every body of `field` that may touch `box`, until it
		// says false. A ground has hundreds of ponds, which are found through its squares.
		template <typename With>
		void EachNear(const WaterField &field, const core::AABB &box, const With &with) {
			size_t next = 0;
			const auto upTo = [&](size_t end) {
				for (; next < end; next++)
					if (!with(field.Bodies[next])) return false;
				return true;
			};
			for (const WaterField::GroundPonds &ponds : field.Ponds) {
				if (!upTo(ponds.First)) return;
				const auto square = [](double metres) {
					constexpr double LAST = scene::RiverNetwork::SQUARES_ACROSS - 1;
					const double at = (metres + scene::RIVER_LAND) / scene::RiverNetwork::SQUARE_METRES;
					// Asked this way round so that no number is a place that is none.
					return at >= 0.0 ? static_cast<size_t>(std::min(at, LAST)) : size_t(0);
				};
				const size_t lowX = square(static_cast<double>(box.Minimum.X) - ponds.Zero.X);
				const size_t lowZ = square(static_cast<double>(box.Minimum.Z) - ponds.Zero.Z);
				const size_t highX = square(static_cast<double>(box.Maximum.X) - ponds.Zero.X);
				const size_t highZ = square(static_cast<double>(box.Maximum.Z) - ponds.Zero.Z);
				// A box over more squares than there are ponds asks each pond.
				if ((highX - lowX + 1) * (highZ - lowZ + 1) > ponds.Count) continue;
				const std::span<const uint32_t> starts = ponds.Network->SquareStarts();
				const std::span<const uint32_t> entries = ponds.Network->SquareEntries();
				const size_t points = ponds.Network->Points().size();
				for (size_t z = lowZ; z <= highZ; z++)
					for (size_t x = lowX; x <= highX; x++) {
						const size_t at = z * scene::RiverNetwork::SQUARES_ACROSS + x;
						// The ponds of a square come after its streams.
						for (size_t entry = starts[at + 1]; entry-- > starts[at] && entries[entry] >= points;)
							if (!with(field.Bodies[ponds.First + entries[entry] - points])) return;
					}
				next = ponds.First + ponds.Count;
			}
			upTo(field.Bodies.size());
		}

		// The water of an ocean at a place in the box of its shore, or nothing where the
		// ground is dry at this moment.
		std::optional<WaterSample> OnShore(const CompiledWater &water, const Vector3 &place) {
			const ShorePoint point =
				ShoreOver(water.Shore, water.Waves, {place.X, place.Y - water.SurfaceY, place.Z});
			if (!(point.Film > 0.0f)) return std::nullopt;
			WaterSample sample;
			sample.Body = water.Body;
			sample.Height = water.SurfaceY + point.Offset.Y;
			sample.RestHeight = water.SurfaceY;
			sample.Depth = std::max(-point.Ground, point.Film);
			sample.Normal = point.Normal;
			sample.Velocity = point.Velocity + water.Settings.Flow;
			sample.Density = water.Settings.Density;
			sample.Rapids = point.Broken;
			sample.Crowding = point.Crowding;
			return sample;
		}

		// The waves of a body that are `shortest` metres long or more. A set runs from its
		// longest wave to its shortest.
		std::span<const Wave> WavesOver(const CompiledWater &water, float shortest) {
			size_t count = static_cast<size_t>(water.Waves.Count);
			while (count > 0 &&
				   water.Waves.Waves[count - 1].WaveNumber * shortest > 2.0f * std::numbers::pi_v<float>)
				count--;
			return std::span(water.Waves.Waves).first(count);
		}

		WaterSample SampleOf(const CompiledWater &water, const RestWater &rest, const WavePoint &point) {
			WaterSample sample;
			sample.Body = water.Body;
			sample.Height = rest.SurfaceY + point.Offset.Y;
			sample.RestHeight = rest.SurfaceY;
			sample.WaveShare = rest.Fade;
			sample.Depth = rest.Depth;
			sample.Normal = point.Normal;
			sample.Velocity = point.Velocity + rest.Current + water.Settings.Flow;
			sample.Density = water.Settings.Density;
			sample.Rapids = rest.Rapids;
			sample.Crowding = point.Crowding;
			return sample;
		}

		// Moves (`restX`, `restZ`) to the place at rest whose water is over (`x`, `z`) now, and
		// says whether it got within `error` metres. A wave moves points sideways, so this is
		// Newton's method on two unknowns, with the slope of the sideways move.
		//
		// @param point Gets the waves at the last place tried.
		bool FindRest(
			std::span<const Wave> waves,
			float x,
			float z,
			float fade,
			float error,
			float &restX,
			float &restZ,
			WavePoint &point
		) {
			for (int step = 0; step < INVERSE_STEPS; step++) {
				point = EvaluateWaves(waves, restX, restZ, fade);
				const float missX = restX + point.Offset.X - x;
				const float missZ = restZ + point.Offset.Z - z;
				if (std::fabs(missX) + std::fabs(missZ) < error) return true;
				const float determinant =
					std::max(point.XAlongX * point.ZAlongZ - point.XAlongZ * point.XAlongZ, 0.05f);
				restX -= (point.ZAlongZ * missX - point.XAlongZ * missZ) / determinant;
				restZ -= (point.XAlongX * missZ - point.XAlongZ * missX) / determinant;
			}
			return false;
		}

		// The painted water a place is in, or the first one under it.
		std::optional<WaterSample>
		InPainted(const CompiledWater &water, const Vector3 &place, std::span<const Wave> waves) {
			const std::array<double, 3> &zero = water.PaintedZero;
			scene::PaintedWaterSpan span;
			if (!scene::PaintedWaterAt(
					*water.Painted, {place.X - zero[0], place.Y - zero[1], place.Z - zero[2]}, span
				))
				return std::nullopt;
			RestWater rest;
			rest.SurfaceY = static_cast<float>(span.Top + zero[1]);
			rest.Depth = static_cast<float>(span.Top - span.Bottom);
			rest.Fade = PaintedWaveShare(span.Normal.Y);
			WavePoint point;
			if (!waves.empty() && rest.Fade > 0.0f) {
				float restX = place.X, restZ = place.Z;
				(void)FindRest(waves, place.X, place.Z, rest.Fade, 1.0e-4f, restX, restZ, point);
				const float below = std::max(rest.SurfaceY + point.Offset.Y - place.Y, 0.0f);
				point = EvaluateWaves(waves, restX, restZ, rest.Fade, below);
			}
			WaterSample sample = SampleOf(water, rest, point);
			// The waves lie on whatever slope was painted.
			const Vector3 both = span.Normal + point.Normal - Vector3{0.0f, 1.0f, 0.0f};
			sample.Normal = both.Magnitude() > 0.01f ? both.Unit() : span.Normal;
			return sample;
		}

		std::optional<WaterSample>
		SampleAt(const CompiledWater &water, const Vector3 &place, std::span<const Wave> waves) {
			const core::AABB &bounds = water.Bounds;
			if (place.X < bounds.Minimum.X || place.X > bounds.Maximum.X || place.Z < bounds.Minimum.Z ||
				place.Z > bounds.Maximum.Z)
				return std::nullopt;
			if (water.Cells != nullptr) return InCells(water, place);
			if (water.Painted != nullptr) return InPainted(water, place, waves);
			if (OverShore(water.Shore, place.X, place.Z)) return OnShore(water, place);
			const auto rest = RestAt(water, place.X, place.Z);
			if (!rest || !(rest->Depth > 0.0f)) return std::nullopt;
			WavePoint point;
			if (!waves.empty()) {
				float restX = place.X, restZ = place.Z;
				const bool found =
					FindRest(waves, place.X, place.Z, rest->Fade, 1.0e-4f, restX, restZ, point);
				// Only the velocity under the surface is still to ask for.
				const float below = std::max(rest->SurfaceY + point.Offset.Y - place.Y, 0.0f);
				if (!found || below > 0.0f) point = EvaluateWaves(waves, restX, restZ, rest->Fade, below);
			}
			return SampleOf(water, *rest, point);
		}

		// Whether a place is over the bed of the water in `sample`. One under it is not in that
		// water, though it may be in another pool below. The bed moves with the surface at rest.
		//
		// @param top The highest point of what reaches down to `y`. Water in a box also holds a
		//            thing that has come out under it, where ground would have stopped it.
		bool OverBed(const CompiledWater &water, const WaterSample &sample, float y, float top) {
			if (water.Enclosed) return std::max(y, top) >= water.BedY();
			// Only water a place is in or over was found.
			if (water.Painted != nullptr) return true;
			return y >= sample.Height - sample.Depth - water.Waves.Reach;
		}

		// `WaterField::At` with only the waves `shortest` metres long or more.
		//
		// @param top  As `OverBed` has it.
		// @param from When given, gets the body the water is of.
		std::optional<WaterSample> SampleIn(
			const WaterField &field,
			const Vector3 &place,
			float top,
			float shortest,
			const CompiledWater **from = nullptr
		) {
			std::optional<WaterSample> best;
			if (!Finite(place)) return best;
			EachNear(field, {place, place}, [&](const CompiledWater &water) {
				Vector3 asked = place;
				if (water.Painted != nullptr) asked.Y = std::max(place.Y, top);
				const auto sample = SampleAt(water, asked, WavesOver(water, shortest));
				if (sample && OverBed(water, *sample, place.Y, top) &&
					(!best || sample->Height > best->Height)) {
					best = sample;
					if (from != nullptr) *from = &water;
				}
				return true;
			});
			return best;
		}

		// Gives `patch` `side` by `side` places over a part.
		void LayOut(WaterPatch &patch, const Vector3 &centre, float reach, int side) {
			patch.Side = side;
			if (side > 1) {
				patch.LowX = centre.X - reach;
				patch.LowZ = centre.Z - reach;
				patch.Step = 2.0f * reach / static_cast<float>(side - 1);
			}
			for (int column = 0; column < side; column++)
				for (int row = 0; row < side; row++) {
					WaterPatch::Point &point = patch.Points[column * side + row];
					point.X = side > 1 ? patch.LowX + patch.Step * static_cast<float>(column) : centre.X;
					point.Z = side > 1 ? patch.LowZ + patch.Step * static_cast<float>(row) : centre.Z;
				}
		}

		// The mean bend of the waves over a part, in radians, past which one plane is not
		// enough. At this bend it is off by a twentieth of the part's width at the edges.
		constexpr float FLAT_BEND = 0.2f;

		// Fills `patch` where the ground shapes the waves. One place does for a small part, unless
		// it is dry there: the part may still reach into the water.
		void
		FillOverShore(const CompiledWater &water, const Vector3 &centre, float reach, WaterPatch &patch) {
			const std::span<const Wave> waves = WavesOver(water, 2.0f * reach);
			for (int side = reach <= 1.0f ? 1 : 3; side <= 3 && !patch.Any; side += 2) {
				LayOut(patch, centre, reach, side);
				for (WaterPatch::Point &point : std::span(patch.Points).first(size_t(side) * side)) {
					const auto here = SampleAt(water, {point.X, centre.Y, point.Z}, waves);
					if (!here || !OverBed(water, *here, centre.Y, centre.Y)) continue;
					point.Water = *here;
					point.Wet = patch.Any = true;
				}
			}
		}

		// Fills `patch` from the only water under a part, with one search for the river. False
		// where that would not do: over cells, on a bank, and in a stream hardly wider than the
		// part.
		bool FillFromOne(
			const CompiledWater &water, const Vector3 &centre, float top, float reach, WaterPatch &patch
		) {
			if (water.Cells != nullptr || water.Painted != nullptr) return false;
			if (OverShore(water.Shore, centre.X, centre.Z)) {
				FillOverShore(water, centre, reach, patch);
				return true;
			}
			std::optional<RiverSpot> spot;
			if (water.Rivers != nullptr) {
				spot = SpotIn(water, centre.X, centre.Z);
				if (!spot || reach > spot->HalfWidth * 0.5f) return false;
			}
			// A stream runs straight on for as far as the part is wide.
			const float slopeX = spot ? spot->Along.X : 0.0f, slopeZ = spot ? spot->Along.Z : 0.0f;
			const float flat = std::sqrt(slopeX * slopeX + slopeZ * slopeZ);
			const auto restAt = [&](float x, float z) -> std::optional<RestWater> {
				if (!spot) return RestAt(water, x, z);
				RiverSpot moved = *spot;
				if (flat > 0.1f) {
					const float offX = x - centre.X, offZ = z - centre.Z;
					moved.Side += (offZ * slopeX - offX * slopeZ) / flat;
					moved.SurfaceY += (offX * slopeX + offZ * slopeZ) / (flat * flat) * spot->Along.Y;
				}
				return RestInChannel(water, moved, x, z);
			};
			const auto rest = restAt(centre.X, centre.Z);
			if (!rest || !(rest->Depth > 0.0f)) return false;

			const std::span<const Wave> waves = WavesOver(water, 2.0f * reach);
			float bend = 0.0f;
			for (const Wave &wave : waves) {
				const float each = wave.Amplitude * wave.WaveNumber * wave.WaveNumber * rest->Fade;
				bend += 0.5f * each * each;
			}
			const float edge = spot ? spot->HalfWidth - std::fabs(spot->Side)
							   : water.Settings.Shape == scene::WaterShape::Ocean
								   ? std::numeric_limits<float>::infinity()
								   : EdgeOf(water, centre.X, centre.Z);
			const bool one = reach <= 1.0f && edge > 2.0f * reach && std::sqrt(bend) * reach < FLAT_BEND;
			LayOut(patch, centre, reach, one ? 1 : 3);

			float restX = centre.X, restZ = centre.Z;
			WavePoint middle;
			if (!waves.empty())
				FindRest(waves, centre.X, centre.Z, rest->Fade, 0.05f * reach, restX, restZ, middle);
			const float below = std::max(rest->SurfaceY + middle.Offset.Y - centre.Y, 0.0f);
			for (WaterPatch::Point &point : std::span(patch.Points).first(size_t(patch.Side) * patch.Side)) {
				const auto here = one ? rest : restAt(point.X, point.Z);
				if (!here || !(here->Depth > 0.0f)) continue;
				WavePoint moved;
				if (!waves.empty()) {
					// Each plane stands where the waves have moved its place, so no other place
					// at rest is searched for.
					const float atX = restX + point.X - centre.X, atZ = restZ + point.Z - centre.Z;
					moved = EvaluateWaves(waves, atX, atZ, here->Fade, below);
					point.X = atX + moved.Offset.X;
					point.Z = atZ + moved.Offset.Z;
				}
				point.Water = SampleOf(water, *here, moved);
				point.Wet = OverBed(water, point.Water, centre.Y, top);
				if (water.Enclosed) {
					point.Box = &water;
					point.Bed = water.BedY();
				}
				patch.Any |= point.Wet;
			}
			if (one && spot && flat > 0.1f) {
				// The one plane leans with the fall of the stream.
				Vector3 &normal = patch.Points.front().Water.Normal;
				const float fall = spot->Along.Y / (flat * flat) * normal.Y;
				normal.X -= slopeX * fall;
				normal.Z -= slopeZ * fall;
			}
			return true;
		}

		using KeptRivers = decltype(WaterState::Rivers);

		std::vector<ChannelPoint> PointsOf(const ecs::Store &store, ecs::Entity body) {
			std::vector<ChannelPoint> points;
			store.EachChild(body, [&](ecs::Entity child) {
				const auto *shape = store.Get<scene::WaterPoint>(child);
				const auto *place = store.Get<scene::Transform>(child);
				if (shape == nullptr || place == nullptr || points.size() >= scene::MAX_WATER_POINTS) return;
				if (Finite(place->Frame.Position)) points.push_back({place->Frame.Position, *shape});
			});
			return points;
		}

		// The channels of a river, kept from the last compile while its points and its
		// level stand. Null for one with nothing to draw a line through.
		//
		// @param own  Of `RiverChannels`. A river that is moved as a whole keeps the one it was made with.
		// @param kept Gets what is found, for the next compile.
		std::shared_ptr<const RiverChannels> RiversOf(
			const ecs::Store &store,
			ecs::Entity body,
			std::vector<ChannelPoint> points,
			float level,
			uint64_t own,
			KeptRivers &kept
		) {
			std::shared_ptr<const RiverChannels> rivers;
			if (const WaterState *state = WaterStateOf(store)) {
				const auto last = std::ranges::find(state->Rivers, body, &KeptRivers::value_type::first);
				if (last != state->Rivers.end() && last->second->MadeFrom(points, level))
					rivers = last->second;
			}
			if (rivers == nullptr) {
				const RiverStretch whole{0, static_cast<uint32_t>(points.size())};
				rivers = std::make_shared<const RiverChannels>(
					points, std::span(&whole, 1), level, std::span<const float>{}, own
				);
				core::Metrics::Count("water.rivers_made", 1.0);
			}
			kept.emplace_back(body, rivers);
			return rivers->Pieces().empty() ? nullptr : rivers;
		}

		// The rivers and ponds of the ground, which a `Terrain` body fills.
		struct GroundWater {
			std::shared_ptr<const scene::RiverNetwork> Network;
			std::shared_ptr<const RiverChannels> Channels;
			// Whether the ground has rivers, though their channels may still be on the way.
			bool Asked = false;
		};

		std::shared_ptr<const RiverChannels> ChannelsOf(const scene::RiverNetwork &network) {
			std::vector<ChannelPoint> points;
			points.reserve(network.Points().size());
			for (const scene::RiverPoint &point : network.Points())
				points.push_back({{point.X, point.Y, point.Z}, {point.Width, point.Depth, point.Speed}});
			return std::make_shared<const RiverChannels>(points, network.Stretches(), 0.0f);
		}
	}

	// The channels of a ground's rivers while a worker makes them.
	struct ChannelCutting {
		explicit ChannelCutting(std::shared_ptr<const scene::RiverNetwork> network)
			: Network(std::move(network)),
			  Made(Scope.Start("water.rivers", [network = Network] { return ChannelsOf(*network); })) {}

		std::shared_ptr<const scene::RiverNetwork> Network;
		parallel::TaskScope Scope{
			"water.rivers", parallel::TaskLane::Background, core::ProfileCategory::Physics
		};
		parallel::Arrival<std::shared_ptr<const RiverChannels>> Made;
	};

	namespace {
		// Both null on ground without rivers, and before they are known. The channels of
		// thousands of streams take longer than a frame has, so they are made aside, and the
		// last ones stay until then. The authority may wait for its first, since what floats
		// at the start would sink otherwise.
		GroundWater GroundWaterOf(ecs::Store &store, scene::TerrainWait wait) {
			GroundWater water;
			if (!scene::HasSmoothTerrain(store)) return water;
			auto network = scene::TerrainSnapshotOf(store, scene::TerrainWait::Never).Rivers;
			if (network == nullptr) return water;
			water.Asked = true;
			WaterState *state = EnsureWaterState(store);
			if (state == nullptr) {
				water.Channels = ChannelsOf(*network);
				water.Network = std::move(network);
				return water;
			}
			if (state->Ground == network) {
				state->Cutting = nullptr;
			} else if (state->Ground == nullptr && wait == scene::TerrainWait::Start && !store.AdoptOnly()) {
				state->GroundRivers = ChannelsOf(*network);
				state->Ground = std::move(network);
				core::Metrics::Count("water.rivers_made", 1.0);
			} else {
				if (state->Cutting == nullptr || state->Cutting->Network != network)
					state->Cutting = std::make_shared<ChannelCutting>(std::move(network));
				state->Cutting->Scope.Poll();
				if (state->Cutting->Made.Ready()) {
					state->GroundRivers = state->Cutting->Made.Value();
					state->Ground = state->Cutting->Network;
					state->Cutting = nullptr;
					core::Metrics::Count("water.rivers_made", 1.0);
				}
			}
			water.Network = state->Ground;
			water.Channels = state->GroundRivers;
			return water;
		}

		void BoundCells(CompiledWater &water) {
			const WaterRegion &region = *water.Cells;
			const float width = static_cast<float>(region.Grid.CellsX) * region.Grid.CellMetres;
			const float length = static_cast<float>(region.Grid.CellsZ) * region.Grid.CellMetres;
			// A flood may stand over the tallest ground.
			float highest = -region.Floor;
			for (size_t cell = 0; cell < region.Grid.Water.size(); cell++)
				if (region.Grid.Water[cell] >= SHOWN_WATER)
					highest = std::max(
						highest, region.Grid.Bed[cell] + region.Grid.Water[cell] + region.Grid.Raised[cell]
					);
			water.AxisX = {1.0f, 0.0f, 0.0f};
			water.AxisZ = {0.0f, 0.0f, 1.0f};
			water.Bounds = {
				region.Corner - Vector3{0.0f, region.Floor, 0.0f},
				region.Corner + Vector3{width, highest, length}
			};
		}

		void BoundSurface(CompiledWater &water) {
			const scene::WaterBody &settings = water.Settings;
			float reachX = std::numeric_limits<float>::infinity(), reachZ = reachX;
			if (settings.Shape != scene::WaterShape::Ocean) {
				const Vector3 across = water.AxisX * (settings.Size.X * 0.5f);
				const Vector3 along = water.AxisZ * (settings.Size.Z * 0.5f);
				reachX = std::fabs(across.X) + std::fabs(along.X);
				reachZ = std::fabs(across.Z) + std::fabs(along.Z);
			}
			// Waves climb a shore higher than they stand at sea.
			const float reach = water.Waves.Reach * (water.Shore.Map != nullptr ? SHORE_REACH : 1.0f);
			water.Bounds = {
				{water.Position.X - reachX, water.Position.Y - settings.Size.Y, water.Position.Z - reachZ},
				{water.Position.X + reachX, water.SurfaceY + reach, water.Position.Z + reachZ}
			};
		}

		// A pond of the ground as a body of the shape `Ellipse`.
		//
		// @param body The authored body, with its waves made.
		// @param zero Where the world's zero is from the origin.
		CompiledWater PondOf(const CompiledWater &body, const scene::RiverPond &pond, const Vector3 &zero) {
			CompiledWater water = body;
			water.Rivers = nullptr;
			water.Settings.Shape = scene::WaterShape::Ellipse;
			water.Settings.Size = {pond.HalfX * 2.0f, pond.Depth, pond.HalfZ * 2.0f};
			water.Position = zero + Vector3{pond.X, pond.Y, pond.Z};
			water.SurfaceY = water.Position.Y;
			water.AxisX = {pond.TurnX, 0.0f, pond.TurnZ};
			water.AxisZ = {-pond.TurnZ, 0.0f, pond.TurnX};
			BoundSurface(water);
			return water;
		}

		// The painted water of the world as a body, or nothing without any.
		//
		// @param body    The authored body, before anything was made of its shape.
		// @param wavesOf Makes the waves of a body for a depth.
		template <typename WavesOf>
		std::optional<CompiledWater>
		PaintedOf(ecs::Store &store, const CompiledWater &body, const WavesOf &wavesOf) {
			scene::TerrainSnapshot painted = scene::PaintedWaterOf(store);
			std::array<double, 3> low, high;
			if (!scene::PaintedWaterBounds(painted, low, high)) return std::nullopt;
			CompiledWater water = body;
			water.OfGround = true;
			water.Settings.Level = water.Settings.Displaced = 0.0f;
			water.Painted = std::make_shared<const scene::TerrainSnapshot>(std::move(painted));
			const world::WorldPoint origin = world::WorldPointOf(store, Vector3::Zero);
			water.PaintedZero = {-origin.X, -origin.Y, -origin.Z};
			wavesOf(water, PAINTED_DEPTH);
			const auto cornerOf = [&](const std::array<double, 3> &at, float over) {
				return Vector3{
					static_cast<float>(at[0] - origin.X) + over,
					static_cast<float>(at[1] - origin.Y) + over,
					static_cast<float>(at[2] - origin.Z) + over
				};
			};
			water.Bounds = {cornerOf(low, -water.Waves.Reach), cornerOf(high, water.Waves.Reach)};
			return water;
		}
	}

	namespace {
		// Runs `reach(a, b, metres)` between every two cross-sections that follow each other.
		template <typename Reach> void EachReach(const RiverChannels &rivers, const Reach &reach) {
			for (size_t piece = 0; piece < rivers.Pieces().size(); piece++) {
				const std::span<const ChannelSection> sections = rivers.SectionsOf(piece);
				for (size_t index = 0; index + 1 < sections.size(); index++)
					reach(
						sections[index],
						sections[index + 1],
						(sections[index + 1].Centre - sections[index].Centre).Magnitude()
					);
			}
		}
	}

	float ShoreFadeAt(float edge, float fadeMetres) {
		return fadeMetres > 0.0f ? Smooth(edge / fadeMetres) : 1.0f;
	}

	float PaintedWaveShare(float up) {
		return Smooth((up - 0.85f) / 0.13f);
	}

	float CompiledWater::EdgeAt(float x, float z) const {
		return EdgeOf(*this, x, z);
	}

	float CompiledWater::SurfaceArea() const {
		if (Painted != nullptr) return 0.0f;
		switch (Settings.Shape) {
		case scene::WaterShape::Ocean:
		case scene::WaterShape::Simulated:
			return 0.0f;
		case scene::WaterShape::Rectangle:
		case scene::WaterShape::Box:
			return Settings.Size.X * Settings.Size.Z;
		case scene::WaterShape::Ellipse:
			return Settings.Size.X * Settings.Size.Z * std::numbers::pi_v<float> * 0.25f;
		case scene::WaterShape::River:
		case scene::WaterShape::Terrain:
			break;
		}
		float area = 0.0f;
		EachReach(*Rivers, [&](const ChannelSection &a, const ChannelSection &b, float metres) {
			area += (a.HalfWidth + b.HalfWidth) * metres;
		});
		return area;
	}

	float CompiledWater::Volume() const {
		if (Cells != nullptr) return static_cast<float>(Cells->Grid.Volume());
		if (Painted != nullptr) return 0.0f;
		if (Settings.Shape != scene::WaterShape::River)
			// The round hollow of a pond of the ground holds half of what a box would.
			return SurfaceArea() * std::max(SurfaceY - Position.Y + Settings.Size.Y, 0.0f) *
				   (OfGround ? 0.5f : 1.0f);
		// A parabolic bed holds two thirds of width by depth.
		float volume = 0.0f;
		EachReach(*Rivers, [&](const ChannelSection &a, const ChannelSection &b, float metres) {
			volume += (a.HalfWidth * a.Depth + b.HalfWidth * b.Depth) * (2.0f / 3.0f) * metres;
		});
		return volume;
	}

	bool CompiledWater::Reaches(const core::AABB &box) const {
		if (!box.Overlaps(Bounds)) return false;
		return Rivers == nullptr ||
			   Rivers->Touches({box.Minimum - RiversZero, box.Maximum - RiversZero}, Waves.Reach);
	}

	std::optional<float> CompiledWater::RestHeightAt(float x, float z) const {
		if (Cells != nullptr || Painted != nullptr || x < Bounds.Minimum.X || x > Bounds.Maximum.X ||
			z < Bounds.Minimum.Z || z > Bounds.Maximum.Z)
			return std::nullopt;
		const auto rest = RestAt(*this, x, z);
		return rest ? std::optional(rest->SurfaceY) : std::nullopt;
	}

	std::optional<WaterSample> CompiledWater::At(const Vector3 &place) const {
		return SampleAt(*this, place, WavesOver(*this, 0.0f));
	}

	std::optional<WaterSample> WaterField::At(const Vector3 &place) const {
		if (auto sample = SampleIn(*this, place, place.Y, 0.0f); sample || Round == nullptr) return sample;
		return Round->At(place);
	}

	std::optional<WaterSample> WaterField::Over(const Vector3 &place) const {
		std::optional<WaterSample> sample = SampleIn(*this, place, place.Y, 0.0f);
		if (sample) {
			sample->Height -= place.Y;
			sample->RestHeight -= place.Y;
		} else if (Round != nullptr) {
			sample = Round->Over(place);
		}
		return sample;
	}

	const CompiledWater *WaterField::Of(ecs::Entity body) const {
		size_t next = 0;
		const auto upTo = [&](size_t end) -> const CompiledWater * {
			for (; next < end; next++)
				if (Bodies[next].Body == body) return &Bodies[next];
			return nullptr;
		};
		for (const GroundPonds &ponds : Ponds) {
			if (const CompiledWater *found = upTo(ponds.First)) return found;
			next = ponds.First + ponds.Count;
		}
		return upTo(Bodies.size());
	}

	WaterPatch PatchOver(const WaterField &field, const Vector3 &centre, float top, float reach) {
		WaterPatch patch;
		if (!Finite(centre) || !std::isfinite(reach)) return patch;
		// At any height, since a part over the water is told of it too.
		constexpr float ANY = std::numeric_limits<float>::max();
		const core::AABB under{
			{centre.X - reach, -ANY, centre.Z - reach}, {centre.X + reach, ANY, centre.Z + reach}
		};
		const CompiledWater *only = nullptr;
		bool several = false;
		EachNear(field, under, [&](const CompiledWater &water) {
			if (!water.Reaches(under)) return true;
			several = only != nullptr;
			only = &water;
			return !several;
		});
		if (only == nullptr) return patch;
		if (!several && FillFromOne(*only, centre, top, reach, patch)) return patch;

		// Shores and mouths of rivers lie under it, so each place is looked up.
		LayOut(patch, centre, reach, reach > 1.0f ? WaterPatch::MAXIMUM_SAMPLES : 3);
		for (WaterPatch::Point &point : std::span(patch.Points).first(size_t(patch.Side) * patch.Side))
			if (const CompiledWater *from = nullptr;
				const auto water = SampleIn(field, {point.X, centre.Y, point.Z}, top, 2.0f * reach, &from)) {
				point.Water = *water;
				if (from->Enclosed) {
					point.Box = from;
					point.Bed = from->BedY();
				} else if (from->Painted != nullptr) {
					point.Bed = water->RestHeight - water->Depth;
				}
				point.Wet = patch.Any = true;
			}
		return patch;
	}

	bool WaterField::Reaches(const core::AABB &box) const {
		bool reached =
			Round != nullptr && Round->Reaches(box.Centre(), (box.Maximum - box.Centre()).Magnitude());
		if (reached) return true;
		EachNear(*this, box, [&](const CompiledWater &water) {
			reached = water.Reaches(box);
			return !reached;
		});
		return reached;
	}

	namespace {
		// Seconds the authority's clock is ahead of this one's, by its last word.
		double AuthorityLead(const world::AuthorityTick &authority, const world::ServerClock &clock) {
			return static_cast<double>(authority.Tick) * clock.TickDelta - authority.LocalElapsed;
		}
	}

	void KeepWaterClock(const ecs::Store &store, WaterState &state) {
		const auto *authority = store.Resource<world::AuthorityTick>();
		const auto *clock = store.Resource<world::ServerClock>();
		if (!store.AdoptOnly() || authority == nullptr || clock == nullptr || !(clock->TickDelta > 0.0)) {
			state.HasClock = false;
			return;
		}
		const double lead = AuthorityLead(*authority, *clock);
		state.ClockLead =
			state.HasClock ? world::DrawnClock(state.ClockLead, lead, store.Time().Delta) : lead;
		state.HasClock = true;
	}

	double WaterSeconds(const ecs::Store &store) {
		const ecs::WorldTime time = store.Time();
		const auto *authority = store.Resource<world::AuthorityTick>();
		const auto *clock = store.Resource<world::ServerClock>();
		if (store.AdoptOnly() && authority != nullptr && clock != nullptr && clock->TickDelta > 0.0) {
			// Between messages this machine's own clock carries the server's on.
			const WaterState *state = WaterStateOf(store);
			return time.Elapsed + (state != nullptr && state->HasClock ? state->ClockLead
																	   : AuthorityLead(*authority, *clock));
		}
		return static_cast<double>(time.Tick) * static_cast<double>(time.Delta);
	}

	std::optional<Vector3> WindOver(ecs::Store &store, ecs::Entity provider, const Vector3 &place) {
		const auto weather = WeatherOver(store, provider, place + Vector3{0.0f, WIND_HEIGHT, 0.0f});
		return weather ? std::optional(weather->Wind) : std::nullopt;
	}

	WaterField CompileWater(ecs::Store &store, double seconds, scene::TerrainWait wait) {
		ENGINE_PROFILE_CAT("water.compile", core::ProfileCategory::Physics);
		WaterField field;
		field.Seconds = seconds;
		field.Round = CompileRoundWater(store, seconds);
		const world::WorldPoint origin = world::WorldPointOf(store, Vector3::Zero);
		const Vector3 zero{
			static_cast<float>(-origin.X), static_cast<float>(-origin.Y), static_cast<float>(-origin.Z)
		};

		std::vector<ecs::Entity> bodies;
		store.Query<const scene::WaterBody, const scene::Transform>().Without<scene::OutsideWorld>().Each(
			[&](ecs::Entity entity, const scene::WaterBody &settings, const scene::Transform &placed) {
				// Those two speak for the waters of the planets there.
				if (field.Round != nullptr && (settings.Shape == scene::WaterShape::Ocean ||
											   settings.Shape == scene::WaterShape::Terrain))
					return;
				if (settings.Enabled && Finite(settings.Size) && Finite(settings.Flow) &&
					std::isfinite(settings.Level) && std::isfinite(settings.Displaced) &&
					Finite(placed.Frame.Position))
					bodies.push_back(entity);
			}
		);
		std::ranges::sort(bodies, {}, &ecs::Entity::Id);

		if (!bodies.empty() || field.Round != nullptr) ENGINE_DELTA("water.field.compile");
		KeptRivers kept;
		bool asksGround = false, painted = false;
		// Found when the first body asks for the wind.
		std::optional<ecs::Entity> provider;
		const auto wavesOf = [&](CompiledWater &water, float depth) {
			const auto *waves = store.Get<scene::WaterWaves>(water.Body);
			if (waves == nullptr) return;
			WaveConditions conditions;
			conditions.Depth = depth;
			conditions.Seconds = seconds;
			conditions.OriginX = origin.X;
			conditions.OriginZ = origin.Z;
			if (waves->Model == scene::WaterWaveModel::WindSea) {
				const Vector3 over{water.Position.X, water.SurfaceY, water.Position.Z};
				if (!provider) provider = WeatherProviderOf(store);
				if (const auto wind = WindOver(store, *provider, over)) {
					conditions.Wind = *wind;
					conditions.HasWind = true;
				}
			}
			water.Waves = MakeWaves(*waves, conditions);
		};
		for (const ecs::Entity entity : bodies) {
			CompiledWater water;
			water.Body = entity;
			water.Settings = *store.Get<scene::WaterBody>(entity);
			const core::CFrame frame = store.Get<scene::Transform>(entity)->Frame;
			water.Position = frame.Position;
			const Vector3 right = frame.RightVector();
			const float flat = std::sqrt(right.X * right.X + right.Z * right.Z);
			if (flat > 1.0e-4f) water.AxisX = {right.X / flat, 0.0f, right.Z / flat};
			water.AxisZ = {-water.AxisX.Z, 0.0f, water.AxisX.X};
			if (water.Settings.Shape == scene::WaterShape::Box) {
				water.Enclosed = true;
				water.Settings.Shape = scene::WaterShape::Rectangle;
				water.Position.Y += water.Settings.Size.Y * 0.5f;
				// Its waves have to be gone where the sides begin.
				water.Settings.ShoreFade = std::max(water.Settings.ShoreFade, BOX_FADE);
			}
			water.SurfaceY = water.Position.Y + water.Settings.Level + water.Settings.Displaced;

			if (water.Settings.Shape == scene::WaterShape::Simulated) {
				// Nothing is there until its ground is known.
				water.Cells = RegionOf(store, entity);
				if (water.Cells == nullptr) continue;
				BoundCells(water);
				field.Bodies.push_back(std::move(water));
				continue;
			}
			float depth = water.Settings.Size.Y + water.Settings.Level;
			std::shared_ptr<const scene::RiverNetwork> network;
			// Goes in after the rivers.
			std::optional<CompiledWater> brushed;
			if (water.Settings.Shape == scene::WaterShape::Terrain) {
				// One body has it, however many ask.
				if (!std::exchange(painted, true)) brushed = PaintedOf(store, water, wavesOf);
				GroundWater ground = GroundWaterOf(store, wait);
				asksGround |= ground.Asked;
				if (ground.Channels == nullptr || ground.Channels->Pieces().empty()) {
					if (brushed) field.Bodies.push_back(std::move(*brushed));
					continue;
				}
				network = std::move(ground.Network);
				water.Rivers = std::move(ground.Channels);
				water.RiversZero = zero;
				water.OfGround = true;
				water.Settings.Shape = scene::WaterShape::River;
				water.Settings.Level = water.Settings.Displaced = 0.0f;
				depth = water.Rivers->Deepest();
			} else if (water.Settings.Shape == scene::WaterShape::River) {
				std::vector<ChannelPoint> points = PointsOf(store, entity);
				if (points.empty()) continue;
				// In whole metres, so that the same river is found again after the
				// world's zero has moved.
				const Vector3 &first = points.front().Position;
				water.RiversZero = {std::floor(first.X), std::floor(first.Y), std::floor(first.Z)};
				for (ChannelPoint &point : points)
					point.Position = point.Position - water.RiversZero;
				const auto metres = [](double from, float place) {
					return static_cast<uint64_t>(std::llround(from + place));
				};
				const uint64_t own = core::math::noise::Mix(
					core::math::noise::Mix(metres(origin.X, water.RiversZero.X)) ^
					metres(origin.Z, water.RiversZero.Z)
				);
				water.Rivers = RiversOf(store, entity, std::move(points), water.Settings.Level, own, kept);
				if (water.Rivers == nullptr) continue;
				depth = water.Rivers->Deepest();
			}
			if (!(depth > 0.0f)) {
				if (brushed) field.Bodies.push_back(std::move(*brushed));
				continue;
			}

			wavesOf(water, depth);
			if (water.Settings.ShoreWaves && water.Settings.Shape == scene::WaterShape::Ocean)
				water.Shore = ShoreOf(store, entity);
			if (water.Rivers == nullptr) {
				BoundSurface(water);
			} else {
				// A wave leans over the bank by no more than it rises.
				const float over = water.Waves.Reach;
				const core::AABB &all = water.Rivers->Bounds();
				water.Bounds = {
					all.Minimum + water.RiversZero - Vector3{over, over, over},
					all.Maximum + water.RiversZero + Vector3{over, over, over}
				};
			}
			if (network != nullptr && !network->Ponds().empty()) {
				const size_t first = field.Bodies.size();
				field.Bodies.reserve(first + network->Ponds().size() + 1);
				for (const scene::RiverPond &pond : network->Ponds())
					field.Bodies.push_back(PondOf(water, pond, zero));
				field.Ponds.push_back({first, network->Ponds().size(), std::move(network), zero});
			}
			field.Bodies.push_back(std::move(water));
			if (brushed) field.Bodies.push_back(std::move(*brushed));
		}
		// Only a world that has rivers, or had some, is given a place to keep them.
		const WaterState *state = WaterStateOf(store);
		if (!kept.empty() || (state != nullptr && !state->Rivers.empty()))
			if (WaterState *held = EnsureWaterState(store)) held->Rivers = std::move(kept);
		if (state != nullptr && !asksGround && (state->Ground != nullptr || state->Cutting != nullptr))
			if (WaterState *held = EnsureWaterState(store)) {
				held->Ground = nullptr;
				held->GroundRivers = nullptr;
				held->Cutting = nullptr;
			}
		return field;
	}
}
