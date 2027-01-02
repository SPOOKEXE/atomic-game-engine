#include <engine/gui/ShapeGeometry.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace engine::gui {
	using core::Rect;
	using core::Vector2;

	namespace {
		constexpr float PI = 3.14159265358979323846f;

		// Below this a corner is square. It absorbs the rounding in
		// `radius + thickness - thickness`.
		constexpr float SQUARE = 0.01f;

		// How far a chord may stand off its arc, in the shape's units.
		constexpr float CHORD_ERROR = 0.08f;

		// Segments in a quarter turn.
		//@{
		constexpr size_t MINIMUM_CORNER_STEPS = 4;
		constexpr size_t MAXIMUM_CORNER_STEPS = 24;
		//@}

		constexpr float ROOT_TWO = 1.41421356237309504880f;

		// Which whole unit an edge rasterises to: pixels are covered by their
		// centres, the low one included. The nudge keeps an edge exactly on a
		// centre on one side whatever arithmetic reached it.
		float SnapEdge(float value) {
			return std::floor(value + 0.5f - 1.0f / 256.0f);
		}

		Rect SnapRect(const Rect &rect) {
			return {
				Vector2{SnapEdge(rect.Min.X), SnapEdge(rect.Min.Y)},
				Vector2{SnapEdge(rect.Max.X), SnapEdge(rect.Max.Y)}
			};
		}

		Rect Grow(const Rect &rect, float by) {
			return {Vector2{rect.Min.X - by, rect.Min.Y - by}, Vector2{rect.Max.X + by, rect.Max.Y + by}};
		}

		float HalfShorter(const Rect &rect) {
			return std::max(std::min(rect.Width(), rect.Height()) * 0.5f, 0.0f);
		}

		// The corner size of an edge moved outwards by `by`, both its straight
		// sides and its corners. A chamfer moves square to itself, so it grows by
		// less than an arc does.
		float MovedRadius(float radius, float by, LineJoin join) {
			const float growth = join == LineJoin::Bevel ? 2.0f - ROOT_TWO : 1.0f;
			return std::max(radius + by * growth, 0.0f);
		}

		// How far inside an edge a point is.
		float InsideDistance(const Rect &rect, float radius, LineJoin join, const Vector2 &point) {
			const float left = std::min(point.X - rect.Min.X, rect.Max.X - point.X);
			const float top = std::min(point.Y - rect.Min.Y, rect.Max.Y - point.Y);
			const float straight = std::min(left, top);
			if (radius <= SQUARE) return straight;
			if (join == LineJoin::Bevel) return std::min(straight, (left + top - radius) / ROOT_TWO);
			if (left >= radius || top >= radius) return straight;
			return radius - std::hypot(radius - left, radius - top);
		}

		size_t StepsFor(float radius, LineJoin join) {
			if (join == LineJoin::Bevel) return 1;
			if (radius <= CHORD_ERROR) return MINIMUM_CORNER_STEPS;
			const float half = std::acos(1.0f - CHORD_ERROR / radius);
			return std::clamp(
				static_cast<size_t>(std::ceil(PI * 0.25f / half)), MINIMUM_CORNER_STEPS, MAXIMUM_CORNER_STEPS
			);
		}

		// The points of one edge, moved outwards by `by`, clockwise from the left
		// end of the top-left corner. Every edge of one shape has as many points,
		// so two of them join as a strip.
		void PushEdge(
			const Rect &edge,
			float radius,
			LineJoin join,
			float by,
			float inside,
			size_t steps,
			std::vector<ShapeVertex> &out
		) {
			const Rect rect = Grow(edge, by);
			const float arc = std::min(MovedRadius(radius, by, join), HalfShorter(rect));
			const std::array<Vector2, 4> centres{
				Vector2{rect.Min.X + arc, rect.Min.Y + arc},
				Vector2{rect.Max.X - arc, rect.Min.Y + arc},
				Vector2{rect.Max.X - arc, rect.Max.Y - arc},
				Vector2{rect.Min.X + arc, rect.Max.Y - arc},
			};
			for (size_t corner = 0; corner < centres.size(); corner++) {
				for (size_t step = 0; step <= steps; step++) {
					const float turn = static_cast<float>(step) / static_cast<float>(steps);
					const float angle = PI + (static_cast<float>(corner) + turn) * PI * 0.5f;
					out.push_back(
						{Vector2{
							 centres[corner].X + std::cos(angle) * arc,
							 centres[corner].Y + std::sin(angle) * arc,
						 },
						 inside}
					);
				}
			}
		}

		void PushStrip(uint32_t first, uint32_t second, uint32_t count, std::vector<uint32_t> &out) {
			for (uint32_t index = 0; index < count; index++) {
				const uint32_t next = (index + 1) % count;
				out.insert(
					out.end(),
					{first + index, first + next, second + next, first + index, second + next, second + index}
				);
			}
		}
	}

	void ShapeTriangles::Clear() {
		Vertices.clear();
		Indices.clear();
	}

	MarkCount MarksOf(const DrawCommand &command) {
		const auto along = [&](float extent, float step) -> float {
			const float room = extent - command.Thickness;
			// The slack forgives the rounding of a box that was summed up from its marks.
			if (!(command.Thickness > 0.0f) || !(step > 0.0f) || !(room > step * -0.01f)) return 0.0f;
			return std::floor(room / step + 0.01f) + 1.0f;
		};
		const float columns = along(command.Bounds.Width(), command.Tile.X);
		const float rows = along(command.Bounds.Height(), command.Tile.Y);
		if (!(columns * rows >= 1.0f) || !(columns * rows <= static_cast<float>(MAXIMUM_MARKS))) return {};
		return {static_cast<uint32_t>(columns), static_cast<uint32_t>(rows)};
	}

	ShapeEdges ResolveShapeEdges(const ShapeRequest &request) {
		const bool snaps = request.Snap && !request.Turned;
		const bool band = request.Thickness > 0.0f;

		ShapeEdges edges;
		edges.Join = request.Join;
		edges.OuterRadius = request.Join == LineJoin::Miter
								? 0.0f
								: std::clamp(request.Radius, 0.0f, HalfShorter(request.Bounds));
		if (edges.OuterRadius <= SQUARE) edges.OuterRadius = 0.0f;

		const Rect hole = Grow(request.Bounds, -request.Thickness);
		edges.Hollow = band && hole.Width() > 0.0f && hole.Height() > 0.0f;
		if (edges.Hollow) {
			// The hole is the edge that has to meet something, so it goes onto
			// whole units and the outside follows at the thickness. A band of one
			// and a half is then one and a half on every side.
			edges.Inner = snaps ? SnapRect(hole) : hole;
			edges.Outer = Grow(edges.Inner, request.Thickness);
			edges.InnerRadius = edges.OuterRadius - request.Thickness;
			if (edges.InnerRadius <= SQUARE) edges.InnerRadius = 0.0f;
		} else {
			edges.Outer = snaps ? SnapRect(request.Bounds) : request.Bounds;
		}
		// A pill stays one after its box moved onto whole units.
		edges.OuterRadius = std::min(edges.OuterRadius, HalfShorter(edges.Outer));
		edges.InnerRadius = std::min(edges.InnerRadius, HalfShorter(edges.Inner));
		// A turned square fill stays hard unless an outline covers its edge, or two
		// of them laid side by side would show a seam.
		const bool covers = band || request.Underlap > 0.0f;
		edges.SoftOuter = edges.OuterRadius > 0.0f || (request.Turned && covers);
		edges.SoftInner = edges.Hollow && (edges.InnerRadius > 0.0f || request.Turned);
		if (!band && edges.SoftOuter && request.Underlap > 0.0f) {
			edges.Outer = Grow(edges.Outer, request.Underlap);
			edges.OuterRadius = MovedRadius(edges.OuterRadius, request.Underlap, edges.Join);
		}
		return edges;
	}

	float ShapeCoverage(const ShapeEdges &edges, const Vector2 &point) {
		const auto covered = [&](const Rect &rect, float radius, bool soft) {
			if (!soft) {
				return point.X >= rect.Min.X && point.Y >= rect.Min.Y && point.X < rect.Max.X &&
							   point.Y < rect.Max.Y
						   ? 1.0f
						   : 0.0f;
			}
			return std::clamp(InsideDistance(rect, radius, edges.Join, point) + 0.5f, 0.0f, 1.0f);
		};
		const float outer = covered(edges.Outer, edges.OuterRadius, edges.SoftOuter);
		if (!edges.Hollow || outer <= 0.0f) return outer;
		return std::max(outer - covered(edges.Inner, edges.InnerRadius, edges.SoftInner), 0.0f);
	}

	void TessellateShape(const ShapeEdges &edges, float fringe, ShapeTriangles &out) {
		const size_t steps =
			edges.SoftOuter || edges.SoftInner ? StepsFor(edges.OuterRadius + fringe, edges.Join) : 1;
		const auto count = static_cast<uint32_t>((steps + 1) * 4);
		const auto edge = [&](const Rect &rect, float radius, float by, float inside) {
			const auto first = static_cast<uint32_t>(out.Vertices.size());
			PushEdge(rect, radius, edges.Join, by, inside, steps, out.Vertices);
			return first;
		};

		// What the outer fade may use. A band fading at both edges shares itself
		// between them.
		const float room = !edges.Hollow	 ? HalfShorter(edges.Outer)
						   : edges.SoftInner ? (edges.Inner.Min.X - edges.Outer.Min.X) * 0.5f
											 : edges.Inner.Min.X - edges.Outer.Min.X;
		const float depth = edges.SoftOuter || edges.SoftInner ? std::min(fringe, room) : fringe;

		uint32_t solid = 0;
		if (edges.SoftOuter) {
			const uint32_t outside = edge(edges.Outer, edges.OuterRadius, fringe, -fringe);
			solid = edge(edges.Outer, edges.OuterRadius, -depth, depth);
			PushStrip(outside, solid, count, out.Indices);
		} else {
			solid = edge(edges.Outer, edges.OuterRadius, 0.0f, depth);
		}

		if (!edges.Hollow) {
			for (uint32_t index = 1; index + 1 < count; index++) {
				out.Indices.insert(out.Indices.end(), {solid, solid + index, solid + index + 1});
			}
			return;
		}

		if (!edges.SoftInner) {
			PushStrip(solid, edge(edges.Inner, edges.InnerRadius, 0.0f, depth), count, out.Indices);
			return;
		}
		const float shrink = std::min(fringe, HalfShorter(edges.Inner));
		const uint32_t within = edge(edges.Inner, edges.InnerRadius, depth, depth);
		PushStrip(solid, within, count, out.Indices);
		PushStrip(within, edge(edges.Inner, edges.InnerRadius, -shrink, -shrink), count, out.Indices);
	}

	void
	SplitAtGradient(std::span<const ShapeVertex> polygon, const DrawGradient &gradient, ShapeTriangles &out) {
		if (polygon.size() < 3) return;

		// Both sequences contribute: a colour stop and a transparency stop are
		// equally a corner in what is interpolated.
		std::array<float, core::SEQUENCE_CAPACITY * 2 + 2> stops{};
		size_t stopCount = 0;
		stops[stopCount++] = 0.0f;
		stops[stopCount++] = 1.0f;
		for (uint32_t index = 0; index < gradient.Color.Count; index++) {
			stops[stopCount++] = std::clamp(gradient.Color.Keypoints[index].Time, 0.0f, 1.0f);
		}
		for (uint32_t index = 0; index < gradient.Transparency.Count; index++) {
			stops[stopCount++] = std::clamp(gradient.Transparency.Keypoints[index].Time, 0.0f, 1.0f);
		}
		std::sort(stops.begin(), stops.begin() + static_cast<std::ptrdiff_t>(stopCount));
		stopCount = static_cast<size_t>(
			std::unique(stops.begin(), stops.begin() + static_cast<std::ptrdiff_t>(stopCount)) - stops.begin()
		);

		// Unclamped: clamping here would fold every point past an end into one
		// band and cut the shape in the wrong place.
		const float span = gradient.Axis.MagnitudeSquared();
		const auto along = [&](const Vector2 &point) {
			return span > 0.0f ? (point - gradient.Origin).Dot(gradient.Axis) / span : 0.0f;
		};

		// Sutherland-Hodgman against one end of a band. Convex in, convex out,
		// which is what lets each piece be a fan.
		thread_local std::vector<ShapeVertex> piece;
		thread_local std::vector<ShapeVertex> spare;
		const auto clip = [&](float limit, bool below) {
			spare.clear();
			for (size_t index = 0; index < piece.size(); index++) {
				const ShapeVertex &current = piece[index];
				const ShapeVertex &next = piece[(index + 1) % piece.size()];
				const float here = along(current.Point) - limit;
				const float there = along(next.Point) - limit;
				const bool keepsHere = below ? here <= 0.0f : here >= 0.0f;
				const bool keepsThere = below ? there <= 0.0f : there >= 0.0f;
				if (keepsHere) spare.push_back(current);
				if (keepsHere != keepsThere) {
					const float at = here / (here - there);
					spare.push_back(
						{current.Point + (next.Point - current.Point) * at,
						 current.Inside + (next.Inside - current.Inside) * at}
					);
				}
			}
			piece.swap(spare);
		};

		for (size_t stop = 0; stop + 1 < stopCount; stop++) {
			piece.assign(polygon.begin(), polygon.end());
			// The first and last bands keep what lies past the ramp's ends, where
			// it holds its end value.
			if (stop > 0) clip(stops[stop], false);
			if (stop + 2 < stopCount) clip(stops[stop + 1], true);
			if (piece.size() < 3) continue;

			const auto base = static_cast<uint32_t>(out.Vertices.size());
			out.Vertices.insert(out.Vertices.end(), piece.begin(), piece.end());
			for (uint32_t index = 1; index + 1 < piece.size(); index++) {
				out.Indices.insert(out.Indices.end(), {base, base + index, base + index + 1});
			}
		}
	}
}
