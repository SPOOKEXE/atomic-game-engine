#include <engine/collision/CompoundHull.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Part.hpp>
#include <engine/water/Buoyancy.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace engine::water {
	namespace {
		using core::Vector3;

		// Cells along the longest side of a shape. Four places a box's roll
		// stiffness within a sixteenth of the exact value.
		constexpr int CELLS = 4;
		// Hulls of a compound that get cells of their own; the rest add their
		// volume to the last one.
		constexpr size_t MAXIMUM_HULLS = 32;
		// Surface samples a side over a part, for one that spans several waves.
		constexpr int MAXIMUM_SAMPLES = 5;

		// The share of a unit ball, and of a unit disc, in each cell of the box
		// round it, found once by counting.
		struct RoundShares {
			std::array<float, CELLS * CELLS * CELLS> Ball{};
			std::array<float, CELLS * CELLS> Disc{};

			RoundShares() {
				constexpr int FINE = 16;
				const auto place = [](int cell, int fine) {
					return ((static_cast<float>(cell) + (static_cast<float>(fine) + 0.5f) / FINE) / CELLS) *
							   2.0f -
						   1.0f;
				};
				float ball = 0.0f, disc = 0.0f;
				for (int x = 0; x < CELLS; x++)
					for (int z = 0; z < CELLS; z++) {
						for (int u = 0; u < FINE; u++)
							for (int w = 0; w < FINE; w++) {
								const float px = place(x, u), pz = place(z, w);
								const float flat = px * px + pz * pz;
								if (flat > 1.0f) continue;
								Disc[x * CELLS + z] += 1.0f;
								for (int y = 0; y < CELLS; y++)
									for (int v = 0; v < FINE; v++) {
										const float py = place(y, v);
										if (flat + py * py <= 1.0f) Ball[(x * CELLS + y) * CELLS + z] += 1.0f;
									}
							}
					}
				for (const float share : Ball)
					ball += share;
				for (const float share : Disc)
					disc += share;
				for (float &share : Ball)
					share /= ball;
				for (float &share : Disc)
					share /= disc;
			}
		};

		// Cells along one side of a box. A side a quarter as long as the longest
		// gets three at least, so a plank still has a left and a right.
		int CellsAlong(float half, float longest) {
			const float share = half / longest;
			if (share < 0.12f) return 1;
			return std::clamp(static_cast<int>(std::lround(share * CELLS)), 3, CELLS);
		}

		void CutBox(
			const Vector3 &centre, const Vector3 &half, float volume, int limit, std::vector<FloatCell> &cells
		) {
			const float longest = std::max({half.X, half.Y, half.Z});
			if (!(longest > 0.0f)) return;
			const int nx = std::min(CellsAlong(half.X, longest), limit);
			const int ny = std::min(CellsAlong(half.Y, longest), limit);
			const int nz = std::min(CellsAlong(half.Z, longest), limit);
			const Vector3 cell{
				half.X / static_cast<float>(nx),
				half.Y / static_cast<float>(ny),
				half.Z / static_cast<float>(nz)
			};
			const float each = volume / static_cast<float>(nx * ny * nz);
			for (int x = 0; x < nx; x++)
				for (int y = 0; y < ny; y++)
					for (int z = 0; z < nz; z++)
						cells.push_back(
							{centre +
								 Vector3{
									 cell.X * static_cast<float>(2 * x + 1) - half.X,
									 cell.Y * static_cast<float>(2 * y + 1) - half.Y,
									 cell.Z * static_cast<float>(2 * z + 1) - half.Z
								 },
							 cell,
							 each}
						);
		}

		// The surface over a part: a grid of samples, each a tangent plane, mixed
		// by nearness. One sample does for a part much smaller than the waves.
		struct SurfacePatch {
			struct Point {
				WaterSample Water;
				float X = 0.0f, Z = 0.0f;
				bool Wet = false;
			};
			std::array<Point, MAXIMUM_SAMPLES * MAXIMUM_SAMPLES> Points{};
			int Side = 1;
			float LowX = 0.0f, LowZ = 0.0f, StepX = 1.0f, StepZ = 1.0f;
			bool Any = false;

			// Mixes the wet samples round (`x`, `z`). False when all are dry.
			bool At(float x, float z, float &height, Vector3 &velocity, const WaterSample *&nearest) const {
				const float u = Side > 1 ? std::clamp((x - LowX) / StepX, 0.0f, float(Side - 1)) : 0.0f;
				const float v = Side > 1 ? std::clamp((z - LowZ) / StepZ, 0.0f, float(Side - 1)) : 0.0f;
				const int column = std::min(static_cast<int>(u), std::max(Side - 2, 0));
				const int row = std::min(static_cast<int>(v), std::max(Side - 2, 0));
				float total = 0.0f, best = -1.0f;
				height = 0.0f;
				velocity = {};
				const int across = Side > 1 ? 2 : 1;
				for (int i = 0; i < across; i++)
					for (int j = 0; j < across; j++) {
						const Point &point = Points[(column + i) * Side + row + j];
						if (!point.Wet) continue;
						const float shareU = i == 0 ? 1.0f - (u - float(column)) : u - float(column);
						const float shareV = j == 0 ? 1.0f - (v - float(row)) : v - float(row);
						const float share = Side > 1 ? shareU * shareV + 1.0e-6f : 1.0f;
						const Vector3 &normal = point.Water.Normal;
						const float tilt =
							(normal.X * (x - point.X) + normal.Z * (z - point.Z)) / std::max(normal.Y, 0.2f);
						height += (point.Water.Height - tilt) * share;
						velocity = velocity + point.Water.Velocity * share;
						total += share;
						if (share > best) {
							best = share;
							nearest = &point.Water;
						}
					}
				if (!(total > 0.0f)) return false;
				height /= total;
				velocity = velocity / total;
				return true;
			}
		};

		SurfacePatch PatchOver(const WaterField &field, const Vector3 &centre, float reach) {
			SurfacePatch patch;
			float shortest = 1.0e9f;
			for (const CompiledWater &water : field.Bodies)
				if (water.Waves.Count > 0) shortest = std::min(shortest, water.Waves.ShortestLength);
			// A plane fits a sixth of a wave; past that take more of them. Edges
			// of the water need samples too, so a large part always does.
			patch.Side = reach > shortest * 0.8f				   ? MAXIMUM_SAMPLES
						 : reach > shortest / 6.0f || reach > 1.0f ? 3
																   : 1;
			if (patch.Side > 1) {
				patch.LowX = centre.X - reach;
				patch.LowZ = centre.Z - reach;
				patch.StepX = patch.StepZ = 2.0f * reach / static_cast<float>(patch.Side - 1);
			}
			for (int column = 0; column < patch.Side; column++)
				for (int row = 0; row < patch.Side; row++) {
					SurfacePatch::Point &point = patch.Points[column * patch.Side + row];
					point.X =
						patch.Side > 1 ? patch.LowX + patch.StepX * static_cast<float>(column) : centre.X;
					point.Z = patch.Side > 1 ? patch.LowZ + patch.StepZ * static_cast<float>(row) : centre.Z;
					if (const auto water = field.At({point.X, centre.Y, point.Z})) {
						point.Water = *water;
						point.Wet = patch.Any = true;
					}
				}
			return patch;
		}
	}

	void CutIntoCells(
		const scene::Collider &collider, const scene::CollisionShapes *shapes, std::vector<FloatCell> &cells
	) {
		static const RoundShares SHARES;
		cells.clear();
		const float volume = scene::VolumeOf(collider, shapes);
		if (!(volume > 0.0f) || !std::isfinite(volume)) return;
		Vector3 half{
			std::max(collider.Extent.X, 0.0f),
			std::max(collider.Extent.Y, 0.0f),
			std::max(collider.Extent.Z, 0.0f)
		};
		switch (collider.Shape) {
		case scene::ShapeKind::Sphere:
			half = {half.X, half.X, half.X};
			for (int x = 0; x < CELLS; x++)
				for (int y = 0; y < CELLS; y++)
					for (int z = 0; z < CELLS; z++) {
						const Vector3 cell = half / static_cast<float>(CELLS);
						cells.push_back(
							{Vector3{
								 cell.X * float(2 * x + 1),
								 cell.Y * float(2 * y + 1),
								 cell.Z * float(2 * z + 1)
							 } - half,
							 cell,
							 volume * SHARES.Ball[(x * CELLS + y) * CELLS + z]}
						);
					}
			return;
		case scene::ShapeKind::Cylinder:
		case scene::ShapeKind::Capsule: {
			half = {half.X, half.Y + (collider.Shape == scene::ShapeKind::Capsule ? half.X : 0.0f), half.X};
			const Vector3 cell = half / static_cast<float>(CELLS);
			for (int x = 0; x < CELLS; x++)
				for (int y = 0; y < CELLS; y++)
					for (int z = 0; z < CELLS; z++)
						cells.push_back(
							{Vector3{
								 cell.X * float(2 * x + 1),
								 cell.Y * float(2 * y + 1),
								 cell.Z * float(2 * z + 1)
							 } - half,
							 cell,
							 volume * SHARES.Disc[x * CELLS + z] / static_cast<float>(CELLS)}
						);
			return;
		}
		case scene::ShapeKind::Compound: {
			const collision::CompoundHull *compound =
				shapes == nullptr ? nullptr : shapes->FindCompound(collider.Geometry);
			if (compound == nullptr || compound->Hulls.empty()) break;
			const size_t count = std::min(compound->Hulls.size(), MAXIMUM_HULLS);
			float held = 0.0f;
			for (size_t index = 0; index < count; index++) {
				const collision::ConvexHull &hull = compound->Hulls[index];
				const float share =
					index + 1 == count ? std::max(volume - held, 0.0f) : collision::MassOfHull(hull).Volume;
				held += share;
				CutBox(
					hull.Bounds.Centre(), (hull.Bounds.Maximum - hull.Bounds.Minimum) * 0.5f, share, 2, cells
				);
			}
			return;
		}
		case scene::ShapeKind::Box:
		case scene::ShapeKind::Hull:
		case scene::ShapeKind::Mesh:
			break;
		}
		CutBox({}, half, volume, CELLS, cells);
	}

	WetPart Submerge(const WaterField &field, const core::CFrame &frame, std::span<const FloatCell> cells) {
		WetPart part;
		if (cells.empty() || field.Bodies.empty()) return part;
		const Vector3 axisX = frame.RightVector(), axisY = frame.UpVector(),
					  axisZ = frame.VectorToWorldSpace(Vector3::ZAxis);
		Vector3 low{1.0e30f, 1.0e30f, 1.0e30f}, high{-1.0e30f, -1.0e30f, -1.0e30f};
		for (const FloatCell &cell : cells) {
			const Vector3 at = frame.PointToWorldSpace(cell.Centre);
			low = {std::min(low.X, at.X), std::min(low.Y, at.Y), std::min(low.Z, at.Z)};
			high = {std::max(high.X, at.X), std::max(high.Y, at.Y), std::max(high.Z, at.Z)};
			part.Volume += cell.Volume;
		}
		const Vector3 middle = (low + high) * 0.5f;
		const SurfacePatch patch =
			PatchOver(field, {middle.X, low.Y, middle.Z}, std::max(high.X - low.X, high.Z - low.Z) * 0.5f);
		if (!patch.Any) return part;

		struct Cut {
			Vector3 At;
			float Area;
		};
		static thread_local std::vector<Cut> cuts;
		cuts.clear();
		const WaterSample *nearest = nullptr;
		for (const FloatCell &cell : cells) {
			if (!(cell.Volume > 0.0f)) continue;
			const Vector3 at = frame.PointToWorldSpace(cell.Centre);
			// Half the height of the turned cell.
			const float tall = std::fabs(axisX.Y) * cell.HalfSize.X + std::fabs(axisY.Y) * cell.HalfSize.Y +
							   std::fabs(axisZ.Y) * cell.HalfSize.Z;
			float surface = 0.0f;
			Vector3 velocity;
			if (!(tall > 0.0f) || !patch.At(at.X, at.Z, surface, velocity, nearest)) continue;
			const float share = std::clamp((surface - at.Y + tall) / (2.0f * tall), 0.0f, 1.0f);
			if (share <= 0.0f) continue;
			const float wet = cell.Volume * share;
			const Vector3 centre{at.X, at.Y - tall + tall * share, at.Z};
			part.Submerged += wet;
			part.Centre = part.Centre + centre * wet;
			part.WaterVelocity = part.WaterVelocity + velocity * wet;
			part.DisplacedMass += wet * nearest->Density;
			if (share < 1.0f) {
				const float area = cell.Volume / (2.0f * tall);
				part.SurfaceArea += area;
				cuts.push_back({centre, area * nearest->Density});
			}
		}
		if (!(part.Submerged > 0.0f)) return part;
		part.Centre = part.Centre / part.Submerged;
		part.WaterVelocity = part.WaterVelocity / part.Submerged;
		for (const Cut &cut : cuts) {
			const Vector3 offset = cut.At - part.Centre;
			part.RollMoment += cut.Area * offset.Z * offset.Z;
			part.PitchMoment += cut.Area * offset.X * offset.X;
		}
		float surface = 0.0f;
		Vector3 velocity;
		if (patch.At(middle.X, middle.Z, surface, velocity, nearest)) part.SurfaceY = surface;
		part.Body = nearest->Body;
		return part;
	}

	float FrontalArea(const scene::Collider &collider, const core::CFrame &frame, const Vector3 &direction) {
		const Vector3 local = frame.VectorToObjectSpace(direction);
		const float x = std::max(collider.Extent.X, 0.0f), y = std::max(collider.Extent.Y, 0.0f),
					z = std::max(collider.Extent.Z, 0.0f);
		constexpr float PI = std::numbers::pi_v<float>;
		switch (collider.Shape) {
		case scene::ShapeKind::Sphere:
			return PI * x * x;
		case scene::ShapeKind::Cylinder:
		case scene::ShapeKind::Capsule: {
			const float tall = y + (collider.Shape == scene::ShapeKind::Capsule ? x : 0.0f);
			const float level = std::sqrt(std::max(1.0f - local.Y * local.Y, 0.0f));
			return PI * x * x * std::fabs(local.Y) + 4.0f * x * tall * level;
		}
		case scene::ShapeKind::Box:
		case scene::ShapeKind::Hull:
		case scene::ShapeKind::Mesh:
		case scene::ShapeKind::Compound:
			break;
		}
		return 4.0f * (y * z * std::fabs(local.X) + x * z * std::fabs(local.Y) + x * y * std::fabs(local.Z));
	}

	MotionChange IntegrateLoad(
		const WaterLoad &load,
		float mass,
		const float (&inverseInertia)[6],
		const Vector3 &linear,
		const Vector3 &angular,
		float seconds
	) {
		MotionChange change;
		if (!(mass > 0.0f) || !(seconds > 0.0f)) return change;
		// Motion past the water's own. The push and the drag at the end of the
		// step are what the body feels, so both stand under the fraction.
		const Vector3 slip = linear - load.WaterVelocity;
		const float drag = seconds * load.Drag / mass;
		const float level = 1.0f / (1.0f + drag);
		const float upright = 1.0f / (1.0f + drag + seconds * seconds * load.Stiffness / mass);
		const Vector3 left{slip.X * level, (slip.Y + seconds * load.Lift / mass) * upright, slip.Z * level};
		change.Linear = left - slip;

		const Vector3 dragging = left * (-seconds * load.Drag);
		const Vector3 moment = load.LiftMoment * seconds + load.DragArm.Cross(dragging);
		const Vector3 spun{
			inverseInertia[0] * moment.X + inverseInertia[3] * moment.Y + inverseInertia[4] * moment.Z,
			inverseInertia[3] * moment.X + inverseInertia[1] * moment.Y + inverseInertia[5] * moment.Z,
			inverseInertia[4] * moment.X + inverseInertia[5] * moment.Y + inverseInertia[2] * moment.Z
		};
		// The arm of the drag damps the spin as well, or a deep keel would be
		// pushed past still water in one step.
		const float arm = load.DragArm.MagnitudeSquared() * seconds * load.Drag;
		const float stiff =
			seconds * seconds *
				std::max(load.RollStiffness * inverseInertia[0], load.PitchStiffness * inverseInertia[2]) +
			arm * std::max({inverseInertia[0], inverseInertia[1], inverseInertia[2]});
		const float kept = 1.0f / (1.0f + seconds * load.SpinDrag + stiff);
		change.Angular = (angular + spun) * kept - angular;
		return change;
	}
}
