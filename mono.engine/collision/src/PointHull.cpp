#include "PointHull.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace engine::collision {

	void PointHull::AddFace(uint32_t a, uint32_t b, uint32_t c) {
		Face face;
		face.Corner[0] = a;
		face.Corner[1] = b;
		face.Corner[2] = c;
		face.Normal = (Cloud[b] - Cloud[a]).Cross(Cloud[c] - Cloud[a]);
		face.Offset = face.Normal.Dot(Cloud[a]);
		face.Length = std::sqrt(face.Normal.Dot(face.Normal));
		Live.push_back(face);
	}

	bool PointHull::Build(std::span<const Point3> points, double tolerance, bool seedOnly) {
		if (!seedOnly) {
			points = points.first(std::min(points.size(), MAXIMUM_POINTS));
		}
		Cloud.assign(points.begin(), points.end());
		Live.clear();
		Tolerance = tolerance;
		if (EdgeStamp.empty()) {
			EdgeStamp.assign(MAXIMUM_POINTS * MAXIMUM_POINTS, 0);
		}
		if (Cloud.size() < 4) {
			return false;
		}

		// The seed: the two ends of the widest axis, then the furthest point from
		// their line, then the furthest from their plane. Ties go to the first.
		size_t first = 0;
		size_t second = 0;
		double widest = -1.0;
		for (size_t axis = 0; axis < 3; axis++) {
			size_t low = 0;
			size_t high = 0;
			for (size_t at = 1; at < Cloud.size(); at++) {
				if (Cloud[at][axis] < Cloud[low][axis]) low = at;
				if (Cloud[at][axis] > Cloud[high][axis]) high = at;
			}
			const double span = Cloud[high][axis] - Cloud[low][axis];
			if (span > widest) {
				widest = span;
				first = low;
				second = high;
			}
		}
		if (!(widest > Tolerance)) {
			return false;
		}
		const Point3 along = Cloud[second] - Cloud[first];
		size_t third = 0;
		double area = 0.0;
		for (size_t at = 0; at < Cloud.size(); at++) {
			const Point3 cross = along.Cross(Cloud[at] - Cloud[first]);
			const double size = cross.Dot(cross);
			if (size > area) {
				area = size;
				third = at;
			}
		}
		if (!(std::sqrt(area) > Tolerance * std::sqrt(along.Dot(along)))) {
			return false;
		}
		const Point3 normal = along.Cross(Cloud[third] - Cloud[first]);
		size_t fourth = 0;
		double height = 0.0;
		for (size_t at = 0; at < Cloud.size(); at++) {
			const double distance = normal.Dot(Cloud[at] - Cloud[first]);
			if (std::abs(distance) > std::abs(height)) {
				height = distance;
				fourth = at;
			}
		}
		if (!(std::abs(height) > Tolerance * std::sqrt(normal.Dot(normal)))) {
			return false;
		}
		if (height > 0.0) {
			std::swap(second, third);
		}
		const auto a = static_cast<uint32_t>(first);
		const auto b = static_cast<uint32_t>(second);
		const auto c = static_cast<uint32_t>(third);
		const auto d = static_cast<uint32_t>(fourth);
		AddFace(a, b, c);
		AddFace(a, d, b);
		AddFace(b, d, c);
		AddFace(c, d, a);

		if (seedOnly) {
			Cloud = {Cloud[first], Cloud[second], Cloud[third], Cloud[fourth]};
			Live.clear();
			AddFace(0, 1, 2);
			AddFace(0, 3, 1);
			AddFace(1, 3, 2);
			AddFace(2, 3, 0);
			return true;
		}

		// `Add` appends, so the points already in the cloud go through the same
		// step without being stored twice.
		const size_t count = Cloud.size();
		for (size_t at = 0; at < count; at++) {
			if (at != first && at != second && at != third && at != fourth) {
				Grow(static_cast<uint32_t>(at));
			}
		}
		return true;
	}

	bool PointHull::Add(const Point3 &point) {
		if (Live.empty() || Cloud.size() >= MAXIMUM_POINTS) {
			return false;
		}
		Cloud.push_back(point);
		if (!Grow(static_cast<uint32_t>(Cloud.size() - 1))) {
			Cloud.pop_back();
			return false;
		}
		return true;
	}

	bool PointHull::Grow(uint32_t index) {
		const Point3 &point = Cloud[index];
		const auto visible = [&point, this](const Face &face) {
			return face.Normal.Dot(point) - face.Offset > Tolerance * face.Length;
		};
		Kept.clear();
		Edges.clear();
		for (const Face &face : Live) {
			if (!visible(face)) {
				Kept.push_back(face);
				continue;
			}
			for (size_t at = 0; at < 3; at++) {
				Edges.push_back({face.Corner[at], face.Corner[(at + 1) % 3]});
			}
		}
		if (Edges.empty()) {
			return false;
		}
		Stamp++;
		for (const auto &edge : Edges) {
			EdgeStamp[edge[0] * MAXIMUM_POINTS + edge[1]] = Stamp;
		}
		std::swap(Live, Kept);
		for (const auto &edge : Edges) {
			// An edge whose other side is still there is on the horizon.
			if (EdgeStamp[edge[1] * MAXIMUM_POINTS + edge[0]] != Stamp) {
				AddFace(edge[0], edge[1], index);
			}
		}
		return true;
	}

	double PointHull::Outside(const Point3 &point) const {
		double furthest = -1.0;
		for (const Face &face : Live) {
			if (face.Length > 0.0) {
				furthest = std::max(furthest, (face.Normal.Dot(point) - face.Offset) / face.Length);
			}
		}
		return furthest;
	}

	double PointHull::SixVolume() const {
		if (Live.empty()) {
			return 0.0;
		}
		const Point3 origin = Cloud[Live[0].Corner[0]];
		double total = 0.0;
		for (const Face &face : Live) {
			total += face.Offset - face.Normal.Dot(origin);
		}
		return total;
	}

	void PointHull::Corners(std::vector<uint32_t> &out) const {
		out.clear();
		for (const Face &face : Live) {
			out.insert(out.end(), face.Corner, face.Corner + 3);
		}
		std::sort(out.begin(), out.end());
		out.erase(std::unique(out.begin(), out.end()), out.end());
	}
}
