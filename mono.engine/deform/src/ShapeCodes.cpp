// See `ShapeCodes.hpp`.

#include "ShapeCodes.hpp"

#include "Four.hpp"

#include <algorithm>
#include <cmath>

namespace engine::deform::detail {

	namespace {
		// How far a pushable shape may go before its codes are read again, as a
		// share of the skin.
		constexpr float ROOM = 0.5f;

		// A particle that went further than this many times the mean of its
		// list is past nothing, so a torn scrap in flight leaves the box the
		// others are read against tight.
		constexpr float FLUNG = 4.0f;

		// A frame's turn into itself, as rows ready to multiply four points.
		struct Rows {
			Rows(const FrameMath &frame, const Vector3 &shove) {
				const glm::mat3 turn = glm::mat3_cast(frame.Turn);
				for (int axis = 0; axis < 3; ++axis)
					for (int k = 0; k < 3; ++k)
						Axes[axis][k] = Four::Of(turn[axis][k]);
				const Vector3 at = frame.Position + shove;
				Centre[0] = Four::Of(at.X), Centre[1] = Four::Of(at.Y), Centre[2] = Four::Of(at.Z);
			}

			void Into(const Vector3 *(&p)[4], Four (&out)[3]) const {
				const Four x = Four::From(p[0]->X, p[1]->X, p[2]->X, p[3]->X) - Centre[0];
				const Four y = Four::From(p[0]->Y, p[1]->Y, p[2]->Y, p[3]->Y) - Centre[1];
				const Four z = Four::From(p[0]->Z, p[1]->Z, p[2]->Z, p[3]->Z) - Centre[2];
				for (int axis = 0; axis < 3; ++axis)
					out[axis] = x * Axes[axis][0] + y * Axes[axis][1] + z * Axes[axis][2];
			}

			Four Axes[3][3], Centre[3];
		};

		float Most(Four v) {
			float lanes[4];
			v.Store(lanes);
			return std::max({lanes[0], lanes[1], lanes[2], lanes[3]});
		}
	}

	Vector3 HalfBox(const Collider &collider) {
		const Vector3 size(std::abs(collider.Size.X), std::abs(collider.Size.Y), std::abs(collider.Size.Z));
		switch (collider.Shape) {
		case ColliderShape::Sphere:
			return {size.X, size.X, size.X};
		case ColliderShape::Capsule:
			return {size.X, size.X + size.Y, size.X};
		case ColliderShape::Box:
			return size;
		case ColliderShape::Plane:
			break;
		}
		return {INFINITY, 0.0f, INFINITY};
	}

	void ShapeCodes::Around(
		const Collider &collider,
		const ShapePlace &place,
		std::span<const uint32_t> list,
		std::span<const Vector3> positions,
		std::span<const Vector3> previous,
		const Vector3 &half,
		float skin,
		Past past
	) {
		const size_t n = list.size(), padded = (n + 3) & ~size_t(3);
		for (std::vector<float> *axis : {&X, &Y, &Z, &OldX, &OldY, &OldZ})
			if (axis->size() < padded) axis->resize(padded);
		if (Codes.size() < positions.size()) Codes.resize(positions.size());
		Centre = place.End.Position + place.Shove;
		Turn = place.End.Turn;
		const Rows now(place.End, place.Shove), then(place.Start, place.StartShove);
		const bool began = past != Past::Now;
		if (Gone.size() < padded) Gone.resize(padded);
		Four largest = Four::Of(0.0f);
		for (size_t at = 0; at < n; at += 4) {
			const Vector3 *p[4], *q[4];
			for (size_t k = 0; k < 4; ++k) {
				const uint32_t i = list[std::min(at + k, n - 1)];
				p[k] = &positions[i], q[k] = &previous[i];
			}
			Four b[3];
			now.Into(p, b);
			b[0].Store(&X[at]), b[1].Store(&Y[at]), b[2].Store(&Z[at]);
			for (const Four &axis : b)
				largest = Four::Max(Four::Abs(axis), largest);
			if (!began) continue;
			Four a[3];
			then.Into(q, a);
			a[0].Store(&OldX[at]), a[1].Store(&OldY[at]), a[2].Store(&OldZ[at]);
			for (const Four &axis : a)
				largest = Four::Max(Four::Abs(axis), largest);
			const Four dx = b[0] - a[0], dy = b[1] - a[1], dz = b[2] - a[2];
			(dx * dx + dy * dy + dz * dz).Store(&Gone[at]);
		}
		Largest = Most(largest);

		// With room for what the passes round, in their own frames and in this.
		float size = Largest + std::abs(skin);
		for (const float axis : {half.X, half.Y, half.Z})
			if (std::isfinite(axis)) size = std::max(size, axis);
		Room = collider.Mass > 0.0f ? ROOM * std::abs(skin) : 0.0f;
		float furthest = 0.0f, allowed = 0.0f;
		if (past == Past::Crossing) {
			float sum = 0.0f;
			for (size_t at = 0; at < n; ++at)
				sum += Gone[at] = std::sqrt(Gone[at]);
			allowed = FLUNG * sum / float(n);
			for (size_t at = 0; at < n; ++at)
				if (Gone[at] <= allowed) furthest = std::max(furthest, Gone[at]);
		}
		const float grown = past == Past::Crossing
								? std::max(skin, FaceCrossing(furthest + Room)) * 1.03f + 2e-3f * size
								: std::max(skin, 0.0f) + 2.5e-4f * size;
		const float more = grown + Room + 2e-6f;
		const float far[3] = {half.X + more, half.Y + more, half.Z + more};
		const bool open = collider.Shape == ColliderShape::Plane;
		const std::vector<float> *axes[3] = {&X, &Y, &Z}, *old[3] = {&OldX, &OldY, &OldZ};
		for (size_t at = 0; at < n; at += 4) {
			uint32_t over[3], under[3];
			for (int axis = 0; axis < 3; ++axis) {
				const Four most = Four::Of(far[axis]), least = Four::Of(-far[axis]);
				const Four b = Four::Load(&(*axes[axis])[at]);
				over[axis] = Four::MaskOver(b, most);
				under[axis] = open ? 0u : Four::MaskOver(least, b);
				if (past != Past::Throughout) continue;
				const Four a = Four::Load(&(*old[axis])[at]);
				over[axis] &= Four::MaskOver(a, most);
				under[axis] &= Four::MaskOver(least, a);
			}
			for (size_t k = 0; k < 4 && at + k < n; ++k)
				Codes[list[at + k]] = uint8_t(
					(over[0] >> k & 1u) | (over[1] >> k & 1u) << 1 | (over[2] >> k & 1u) << 2 |
					(under[0] >> k & 1u) << 3 | (under[1] >> k & 1u) << 4 | (under[2] >> k & 1u) << 5
				);
		}
		if (past != Past::Crossing) return;
		Grown = more;
		if (At.size() < positions.size() * 4) At.resize(positions.size() * 4);
		for (size_t at = 0; at < n; ++at) {
			const uint32_t i = list[at];
			if (!(Gone[at] <= allowed)) {
				Codes[i] = 0;
				continue;
			}
			Codes[i] |= PLACED;
			Four::From(X[at], Y[at], Z[at], 0.0f).Store(&At[i * size_t(4)]);
		}
	}

	bool ShapeCodes::Hold(const FrameMath &end, const Vector3 &shove) const {
		const glm::quat by = end.Turn * glm::conjugate(Turn);
		// A turn carries the furthest corner of the box the particles lie in
		// its chord times as far as that is from the middle.
		const float chord = 2.0f * std::sqrt(by.x * by.x + by.y * by.y + by.z * by.z);
		return ParticleLength(end.Position + shove - Centre) + chord * Largest * 1.7321f <= Room;
	}
}
