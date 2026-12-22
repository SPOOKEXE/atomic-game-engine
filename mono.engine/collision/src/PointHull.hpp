#pragma once

// A small incremental hull in double precision, for the decomposition's inner
// loop.
//
// `BuildConvexHull` logs, measures itself and merges facets on every call. The
// decomposition builds thousands of hulls it never returns, so it needs one that
// does arithmetic only. On integer coordinates below 2^16 every test is exact.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::collision {

	// A point or direction in voxel space.
	struct Point3 {
		double X = 0.0;
		double Y = 0.0;
		double Z = 0.0;

		friend Point3 operator-(const Point3 &a, const Point3 &b) {
			return {a.X - b.X, a.Y - b.Y, a.Z - b.Z};
		}
		friend bool operator==(const Point3 &a, const Point3 &b) = default;
		double Dot(const Point3 &other) const {
			return X * other.X + Y * other.Y + Z * other.Z;
		}
		Point3 Cross(const Point3 &other) const {
			return {
				Y * other.Z - Z * other.Y,
				Z * other.X - X * other.Z,
				X * other.Y - Y * other.X,
			};
		}
		double operator[](size_t axis) const {
			return axis == 0 ? X : (axis == 1 ? Y : Z);
		}
	};

	// A convex hull grown one point at a time.
	class PointHull {
	  public:
		// The most points one hull accepts.
		static constexpr size_t MAXIMUM_POINTS = 128;

		// One outward triangle. `Normal` is not unit length: `Length` is.
		struct Face {
			uint32_t Corner[3] = {};
			Point3 Normal;
			double Offset = 0.0;
			double Length = 0.0;
		};

		// Builds the hull of `points`. Replaces whatever was there.
		//
		// @param points    The cloud. Past `MAXIMUM_POINTS` the rest is ignored,
		//                  unless only the seed is wanted.
		// @param tolerance How far outside a face a point must lie to be added.
		//                  Zero is exact for integer coordinates.
		// @param seedOnly  Stop at the first tetrahedron, for a caller that picks
		//                  the points to `Add` itself.
		// @return Whether the cloud has volume. Without it the hull is empty.
		bool Build(std::span<const Point3> points, double tolerance, bool seedOnly = false);

		// Adds one point. Needs a hull that has volume.
		//
		// @return Whether the point was outside and the hull grew.
		bool Add(const Point3 &point);

		// The current outward triangles.
		std::span<const Face> Faces() const {
			return Live;
		}

		// Every point given so far. `Face::Corner` indexes it.
		std::span<const Point3> Points() const {
			return Cloud;
		}

		// How far `point` lies outside the hull's nearest violated plane, in the
		// cloud's units. Zero or less inside.
		double Outside(const Point3 &point) const;

		// Six times the volume. An integer when the cloud is.
		double SixVolume() const;

		// The indices of the points the faces still use, ascending.
		//
		// @param out Receives the indices.
		void Corners(std::vector<uint32_t> &out) const;

	  private:
		// Adds a point already in `Cloud`, by index.
		bool Grow(uint32_t index);
		void AddFace(uint32_t a, uint32_t b, uint32_t c);

		std::vector<Point3> Cloud;
		std::vector<Face> Live;
		std::vector<Face> Kept;
		std::vector<std::array<uint32_t, 2>> Edges;
		// Which directed edges the current point's visible faces hold, by stamp.
		std::vector<uint32_t> EdgeStamp;
		uint32_t Stamp = 0;
		double Tolerance = 0.0;
	};
}
