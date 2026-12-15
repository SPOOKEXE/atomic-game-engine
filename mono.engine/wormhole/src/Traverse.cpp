#include "Common.hpp"

#include <engine/wormhole/Traverse.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace engine::wormhole {

	namespace {
		constexpr int TRACE_ITERATIONS = 512;
		using detail::Floor;
		using detail::OnFlatSheet;
		using detail::PlacedState;
		using detail::Tangent;

		// The opening's half size in the plane: the radius of the largest circle in it.
		double OpeningInradius(const WormholeShape &shape) {
			switch (shape.Kind) {
			case ShapeKind::Box:
				return std::min(Floor(shape.Size.X), Floor(shape.Size.Y));
			case ShapeKind::Prism:
				return Floor(shape.Size.X) / std::sqrt(3.0);
			default:
				return Floor(shape.Size.X);
			}
		}

		// Half the capture slab's thickness along Z.
		double SlabHalfDepth(const WormholeShape &shape) {
			return Floor(shape.Size.Z) + EffectiveSoftness(shape);
		}
		// Projects the axes onto the tangent space of `normal` and squares them up.
		void ProjectAxes(const Double4 &normal, RiderAxes &axes) {
			for (size_t index = 0; index < 3; ++index) {
				Double4 axis = Tangent(axes.Axes[index], normal);
				for (size_t before = 0; before < index; ++before)
					axis = axis - axes.Axes[before] * axis.Dot(axes.Axes[before]);
				const double length = axis.Length();
				// A collapsed axis keeps its old value; the next substep re-projects it.
				if (length > 1e-12) axes.Axes[index] = axis * (1.0 / length);
			}
		}

	}

	Double3 ChartReflection(ShapeKind) {
		return {1.0, 1.0, -1.0};
	}

	bool IsThinShape(const WormholeShape &shape) {
		switch (shape.Kind) {
		case ShapeKind::Disc:
			return true;
		case ShapeKind::Box:
		case ShapeKind::Prism:
			// Prism: a quarter of the half side, the same test as the plan's thin box.
			return Floor(shape.Size.Z) <=
				   0.25 * (shape.Kind == ShapeKind::Box ? OpeningInradius(shape) : Floor(shape.Size.X));
		default:
			return false;
		}
	}

	double CaptureDistance(const WormholeShape &shape, Double3 point) {
		if (!IsThinShape(shape)) return ShapeDistance(shape, point) - EffectiveSoftness(shape);
		return std::max(OpeningDistance(shape, point.X, point.Y), std::abs(point.Z) - SlabHalfDepth(shape));
	}

	std::optional<double> FirstCapture(const WormholeShape &shape, Double3 from, Double3 to) {
		const Double3 span = to - from;
		const double length = span.Length();
		if (!std::isfinite(length)) return std::nullopt;
		if (CaptureDistance(shape, from) <= 0.0) return 0.0;
		if (!(length > 0.0)) return std::nullopt;
		const Double3 direction = span * (1.0 / length);
		// Quick reject: the segment misses the bounding sphere.
		const double bound = BoundingRadius(shape);
		const double along = std::clamp(-from.Dot(direction), 0.0, length);
		if ((from + direction * along).Length() > bound) return std::nullopt;
		const double floor = 1e-4 * FeatureLength(shape);
		double travelled = 0.0;
		for (int iteration = 0; iteration < TRACE_ITERATIONS && travelled <= length; ++iteration) {
			const double distance = CaptureDistance(shape, from + direction * travelled);
			if (distance <= 0.0) return travelled / length;
			travelled += std::max(distance, floor);
		}
		return CaptureDistance(shape, to) <= 0.0 ? std::optional<double>(1.0) : std::nullopt;
	}

	double FrameWidth(const WormholeShape &shape) {
		// Wide enough to cover the rim (a disc's rounding) and the blend past it.
		const double rim = (shape.Kind == ShapeKind::Disc ? Floor(shape.Size.Z) : 0.0) +
						   2.0 * EffectiveSoftness(shape) + MINIMUM_LENGTH;
		return std::max(0.25 * OpeningInradius(shape), rim);
	}

	double FrameClearance(const WormholeShape &shape) {
		return std::min(0.01, 0.1 * OpeningInradius(shape));
	}

	size_t FramePieces(const WormholeShape &shape, std::span<FramePiece, MAX_FRAME_PIECES> out) {
		if (!IsThinShape(shape)) return 0;
		const double clearance = FrameClearance(shape);
		const double width = FrameWidth(shape);
		const double half = 0.5 * width;
		// As deep along Z as the band is wide, so a body pressed into a face by
		// a pile-up behind it is pushed back out of that face rather than past
		// the middle and out of the far one. At least the capture slab, at
		// most FRAME_MAXIMUM_HALF_DEPTH so the frame stays within a wall.
		const double depth = std::max(SlabHalfDepth(shape), std::min(width, FRAME_MAXIMUM_HALF_DEPTH));
		switch (shape.Kind) {
		case ShapeKind::Box: {
			const double x = Floor(shape.Size.X) + clearance;
			const double y = Floor(shape.Size.Y) + clearance;
			out[0] = {{0.0, y + half, 0.0}, {x + width, half, depth}, 0.0};
			out[1] = {{0.0, -(y + half), 0.0}, {x + width, half, depth}, 0.0};
			out[2] = {{x + half, 0.0, 0.0}, {half, y, depth}, 0.0};
			out[3] = {{-(x + half), 0.0, 0.0}, {half, y, depth}, 0.0};
			return 4;
		}
		case ShapeKind::Prism: {
			// Edge normals point down, up-right and up-left; each box's local X is
			// its normal, and it runs past both corners to close the wedge there.
			const double inradius = OpeningInradius(shape) + clearance;
			const double along = Floor(shape.Size.X) + (width + clearance) * std::sqrt(3.0);
			for (size_t edge = 0; edge < 3; ++edge) {
				const double angle = -0.5 * std::numbers::pi + double(edge) * 2.0 * std::numbers::pi / 3.0;
				const double reach = inradius + half;
				out[edge] = {
					{reach * std::cos(angle), reach * std::sin(angle), 0.0}, {half, along, depth}, angle
				};
			}
			return 3;
		}
		default: {
			// Flat boxes around a circle: their inner faces sit on the chords of
			// the outline grown by the clearance, so the opening is the inscribed
			// polygon and no gap opens between two boxes at the outline.
			const double radius = Floor(shape.Size.X) + clearance;
			const double inner = radius * std::cos(std::numbers::pi / double(FRAME_DISC_PIECES));
			const double band = width + radius - inner;
			const double along = (inner + band) * std::tan(std::numbers::pi / double(FRAME_DISC_PIECES));
			for (size_t piece = 0; piece < FRAME_DISC_PIECES; ++piece) {
				const double angle = double(piece) * 2.0 * std::numbers::pi / double(FRAME_DISC_PIECES);
				const double reach = inner + 0.5 * band;
				out[piece] = {
					{reach * std::cos(angle), reach * std::sin(angle), 0.0}, {0.5 * band, along, depth}, angle
				};
			}
			return FRAME_DISC_PIECES;
		}
		}
	}

	void TransportAxes(const WormholeShape &shape, const SurfaceState &state, RiderAxes &axes) {
		ProjectAxes(SurfaceNormal(shape, state.Position), axes);
	}

	Double4 AlongAxes(const RiderAxes &axes, Double3 local) {
		return axes.Axes[0] * local.X + axes.Axes[1] * local.Y + axes.Axes[2] * local.Z;
	}

	std::array<Double3, 3> AxesRotation(const RiderAxes &axes) {
		std::array<Double3, 3> columns;
		for (size_t index = 0; index < 3; ++index) {
			Double3 column = axes.Axes[index].Spatial();
			for (size_t before = 0; before < index; ++before)
				column = column - columns[before] * column.Dot(columns[before]);
			columns[index] = column.Unit();
		}
		return columns;
	}

	bool SteerRider(const WormholeShape &shape, WormholeRider &rider, Double4 wanted) {
		const Double4 tangent = Tangent(wanted, SurfaceNormal(shape, rider.State.Position));
		const double length = tangent.Length();
		if (!(length > 1e-12) || !std::isfinite(length)) return false;
		rider.State.Direction = tangent * (1.0 / length);
		return true;
	}

	RiderStep AdvanceOrientedRider(
		const WormholeShape &authored,
		WormholeRider &rider,
		RiderAxes &axes,
		double seconds,
		const MarchSettings &settings
	) {
		RiderStep result;
		result.W = rider.State.Position.W;
		if (!(rider.Speed > 0.0) || !(seconds > 0.0) || !std::isfinite(rider.Speed * seconds)) {
			return result;
		}
		const double total = rider.Speed * seconds;
		const detail::ResolvedShape shape = detail::Resolve(authored);
		PlacedState placed = detail::Place(shape, rider.State);
		double travelled = 0.0;
		const double finish = total - 1e-12 * shape.Feature;
		const auto leave = [&] {
			result.Left = true;
			result.LeftSide = SideOf(rider.State.Position);
			result.Position = rider.State.Position.Spatial();
			result.Velocity = rider.State.Direction.Spatial().Unit() * rider.Speed;
			result.RemainingSeconds = std::max(total - travelled, 0.0) / rider.Speed;
		};
		// Out of the capture region on a flat sheet: physics can take it back,
		// and the segment test captures it again if it turns round.
		const auto escaped = [&] {
			return OnFlatSheet(shape, rider.State) &&
				   CaptureDistance(authored, rider.State.Position.Spatial()) > 1e-9 * shape.Feature;
		};
		while (travelled < finish) {
			if (result.Substeps >= settings.MaximumSteps) {
				result.Lost = true;
				break;
			}
			double length = std::min(detail::StepLength(shape, rider.State, settings), total - travelled);
			const std::optional<PlacedState> next = detail::StepHalving(shape, placed, length);
			if (!next) {
				result.Lost = true;
				break;
			}
			const double before = rider.State.Position.W;
			const double after = next->State.Position.W;
			if (!result.CrossedCentre && (before < 0.0) != (after < 0.0)) {
				result.CrossedCentre = true;
				const double fraction = before / (before - after);
				result.CrossingSeconds = (travelled + fraction * length) / rider.Speed;
			}
			placed = *next;
			rider.State = placed.State;
			ProjectAxes(placed.Normal, axes);
			travelled += length;
			++result.Substeps;
			if (escaped()) {
				leave();
				break;
			}
		}
		result.W = rider.State.Position.W;
		return result;
	}

	double ApparentScale(const WormholeShape &shape, Double4 point) {
		const double depth = EffectiveDepth(shape);
		const double fraction = std::abs(point.W) / depth;
		if (!(fraction == fraction)) return MINIMUM_APPARENT_SCALE;
		return std::clamp(fraction, MINIMUM_APPARENT_SCALE, 1.0);
	}
}
