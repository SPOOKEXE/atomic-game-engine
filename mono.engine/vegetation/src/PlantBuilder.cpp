#include "PlantBuilder.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace engine::vegetation {

	using core::Color3;
	using core::Vector2;
	using core::Vector3;

	Basis BasisAbout(const Vector3 &axis) {
		const Vector3 seed = std::abs(axis.Y) < 0.9f ? Vector3{0.0f, 1.0f, 0.0f} : Vector3{1.0f, 0.0f, 0.0f};
		const Vector3 side = seed.Cross(axis).Unit();
		return {side, axis.Cross(side)};
	}

	Vector3 Turn(const Vector3 &direction, const Vector3 &axis, float radians) {
		const float cosine = std::cos(radians);
		const float sine = std::sin(radians);
		return direction * cosine + axis.Cross(direction) * sine +
			   axis * (axis.Dot(direction) * (1.0f - cosine));
	}

	void PlantBuilder::Tube(std::span<const Ring> rings, uint32_t sides, bool tip, const RingShape &shape) {
		if (rings.size() < 2 || sides < 3) return;
		const auto first = static_cast<uint32_t>(Mesh.Vertices.size());
		// The section is carried along the tube rather than rebuilt at each ring,
		// so it does not twist where the stem bends.
		Vector3 axis = (rings[1].Centre - rings[0].Centre).Unit();
		Vector3 side = BasisAbout(axis).Side;
		float along = 0.0f;
		for (size_t index = 0; index < rings.size(); ++index) {
			const Ring &ring = rings[index];
			const Vector3 before = index > 0 ? ring.Centre - rings[index - 1].Centre : axis;
			const Vector3 after = index + 1 < rings.size() ? rings[index + 1].Centre - ring.Centre : before;
			if (index > 0) along += before.Magnitude();
			axis = (before.Unit() + after.Unit()).Unit();
			side = (side - axis * side.Dot(axis)).Unit();
			const Vector3 over = axis.Cross(side);
			const float lobes =
				shape.Depths.empty() ? 0.0f : shape.Depths[std::min(index, shape.Depths.size() - 1)];
			const float slope = index + 1 < rings.size() ? (ring.Radius - rings[index + 1].Radius) /
															   std::max(after.Magnitude(), 1e-4f)
														 : 0.0f;
			// One extra column closes the seam with its own texture coordinate.
			for (uint32_t column = 0; column <= sides; ++column) {
				const float turn = static_cast<float>(column % sides) / static_cast<float>(sides);
				const float angle = turn * 2.0f * PI;
				const Vector3 out = side * std::cos(angle) + over * std::sin(angle);
				const float wave = lobes > 0.0f ? std::cos(angle * shape.Lobes) : 0.0f;
				PlantVertex vertex;
				vertex.Tissue = shape.Tissue;
				vertex.Position = ring.Centre + out * (ring.Radius * (1.0f + lobes * wave));
				const float lean = lobes > 0.0f ? std::sin(angle * shape.Lobes) * lobes * shape.Lobes : 0.0f;
				const Vector3 around = axis.Cross(out);
				vertex.Normal = (out + around * lean + axis * slope).Unit();
				vertex.UV = {static_cast<float>(column) / static_cast<float>(sides), along};
				vertex.Colour = ring.Colour * (1.0f + shape.Groove * wave);
				vertex.Occlusion =
					ring.Occlusion * (1.0f - 0.45f * std::min(lobes * 2.0f, 1.0f) * (0.5f - 0.5f * wave));
				vertex.Sway = ring.Sway;
				vertex.Phase = ring.Phase;
				Vertex(vertex);
			}
		}
		const uint32_t row = sides + 1;
		for (uint32_t index = 0; index + 1 < rings.size(); ++index) {
			for (uint32_t column = 0; column < sides; ++column) {
				const uint32_t a = first + index * row + column;
				const uint32_t b = a + 1;
				const uint32_t c = a + row;
				const uint32_t d = c + 1;
				Triangle(a, b, d);
				Triangle(a, d, c);
			}
		}
		if (!tip) return;
		const Ring &last = rings.back();
		PlantVertex point;
		point.Position = last.Centre + axis * (last.Radius * 1.5f);
		point.Normal = axis;
		point.UV = {0.5f, along + last.Radius};
		point.Colour = last.Colour;
		point.Occlusion = last.Occlusion;
		point.Sway = last.Sway;
		point.Phase = last.Phase;
		const uint32_t top = Vertex(point);
		const uint32_t base = first + static_cast<uint32_t>(rings.size() - 1) * row;
		for (uint32_t column = 0; column < sides; ++column)
			Triangle(base + column, base + column + 1, top);
	}

	void PlantBuilder::Cap(const Ring &ring, const Vector3 &axis, uint32_t sides, const Color3 &centre) {
		const Basis basis = BasisAbout(axis);
		PlantVertex vertex;
		vertex.Normal = axis;
		vertex.Colour = centre;
		vertex.Occlusion = ring.Occlusion;
		vertex.Position = ring.Centre + axis * (ring.Radius * 0.08f);
		const uint32_t middle = Vertex(vertex);
		vertex.Colour = centre.Lerp(ring.Colour, 0.6f);
		for (uint32_t column = 0; column < sides; ++column) {
			const float angle = 2.0f * PI * static_cast<float>(column) / static_cast<float>(sides);
			vertex.Position =
				ring.Centre + (basis.Side * std::cos(angle) + basis.Over * std::sin(angle)) * ring.Radius;
			Vertex(vertex);
		}
		for (uint32_t column = 0; column < sides; ++column)
			Triangle(middle, middle + 1 + column, middle + 1 + (column + 1) % sides);
	}

	void PlantBuilder::Leaf(
		LeafShape shape,
		const Vector3 &base,
		const Vector3 &along,
		const Vector3 &facing,
		float length,
		float width,
		const LeafTraits &traits
	) {
		const Vector3 side = along.Cross(facing).Unit();
		const Vector3 up = side.Cross(along).Unit();
		const bool shaded = traits.Outward.MagnitudeSquared() > 0.0f;
		const Vector3 faced = traits.ShadedFacing.MagnitudeSquared() > 0.0f ? traits.ShadedFacing : up;
		const auto corner = [&](float across, float reach, float raise, float tip) {
			PlantVertex vertex;
			vertex.Position = base + along * (reach * length) + side * (across * width) +
							  up * (raise * length * traits.Fold);
			// Leaves shade as one crown, with a little of their own plane so they
			// still glitter apart.
			const Vector3 own = (faced + side * (across * 0.6f)).Unit();
			vertex.Normal = shaded ? (traits.Outward + own * traits.Glitter).Unit() : own;
			vertex.UV = {across + 0.5f, reach};
			vertex.Colour = traits.Colour.Lerp(traits.TipColour, tip);
			vertex.Occlusion = traits.Occlusion * (0.8f + 0.2f * reach);
			vertex.Sway = traits.Sway;
			vertex.Phase = traits.Phase;
			vertex.Flutter = traits.Flutter * reach;
			vertex.Tissue = traits.Tissue;
			vertex.Cut = traits.Cut;
			return Vertex(vertex);
		};
		switch (traits.Cut == LeafCut::None ? shape : LeafShape::Ovate) {
		case LeafShape::None:
			return;
		case LeafShape::Ovate: {
			// As wide as covers what the four corners do.
			if (traits.Round && !traits.OneSided && traits.Cut == LeafCut::None) {
				const uint32_t root = corner(0.0f, 0.0f, 0.0f, 0.0f);
				const uint32_t tip = corner(0.0f, 1.0f, -0.08f, 1.0f);
				for (const float hand : {1.0f, -1.0f}) {
					const uint32_t shoulder = corner(hand * 0.42f, 0.28f, 0.08f, 0.2f);
					const uint32_t cheek = corner(hand * 0.32f, 0.68f, 0.05f, 0.6f);
					if (hand > 0.0f) {
						Both(root, shoulder, cheek);
						Both(root, cheek, tip);
					} else {
						Both(root, cheek, shoulder);
						Both(root, tip, cheek);
					}
				}
				return;
			}
			const uint32_t root = corner(0.0f, 0.0f, 0.0f, 0.0f);
			const uint32_t right = corner(0.5f, 0.42f, 0.09f, 0.3f);
			const uint32_t tip = corner(0.0f, 1.0f, -0.08f, 1.0f);
			const uint32_t left = corner(-0.5f, 0.42f, 0.09f, 0.3f);
			if (traits.OneSided) {
				Triangle(root, right, tip);
				Triangle(root, tip, left);
				return;
			}
			Both(root, right, tip);
			Both(root, tip, left);
			return;
		}
		case LeafShape::Lobed: {
			const uint32_t root = corner(0.0f, 0.0f, 0.0f, 0.0f);
			const uint32_t shoulderRight = corner(0.5f, 0.34f, 0.08f, 0.2f);
			const uint32_t lobeRight = corner(0.3f, 0.78f, 0.05f, 0.7f);
			const uint32_t tip = corner(0.0f, 1.0f, -0.05f, 1.0f);
			const uint32_t lobeLeft = corner(-0.3f, 0.78f, 0.05f, 0.7f);
			const uint32_t shoulderLeft = corner(-0.5f, 0.34f, 0.08f, 0.2f);
			Both(root, shoulderRight, lobeRight);
			Both(root, lobeRight, tip);
			Both(root, tip, lobeLeft);
			Both(root, lobeLeft, shoulderLeft);
			return;
		}
		case LeafShape::Needle: {
			// Four spikes fanned from one point, alternately raised, so a spray has
			// the ragged outline of needles from any side.
			constexpr std::array<Vector2, 4> SPIKES{
				{{-0.5f, 0.72f}, {-0.17f, 1.0f}, {0.2f, 0.94f}, {0.5f, 0.66f}}
			};
			// One-sided sprays are the few large ones of a far crown. Two spikes of the same
			// width keep its outline and cover as much of the sky as the finer sprays do.
			if (traits.OneSided) {
				for (const float way : {-1.0f, 1.0f}) {
					const uint32_t left = corner(way * 0.12f - 0.13f, 0.0f, 0.0f, 0.0f);
					const uint32_t right = corner(way * 0.12f + 0.13f, 0.0f, 0.0f, 0.0f);
					const uint32_t tip = corner(way * 0.42f, way > 0.0f ? 1.0f : 0.8f, 0.05f, 1.0f);
					Triangle(left, right, tip);
				}
				return;
			}
			for (size_t spike = 0; spike < SPIKES.size(); ++spike) {
				const Vector2 &end = SPIKES[spike];
				const float raise = spike % 2 == 0 ? 0.1f : -0.05f;
				const float root = static_cast<float>(spike) * 0.04f;
				const uint32_t left = corner(end.X * 0.3f - 0.13f, root, 0.0f, 0.0f);
				const uint32_t right = corner(end.X * 0.3f + 0.13f, root, 0.0f, 0.0f);
				const uint32_t tip = corner(end.X, end.Y, raise, 1.0f);
				Both(left, right, tip);
			}
			return;
		}
		}
	}

	void PlantBuilder::Moss(const Mark &mark, float amount, float height) {
		const Color3 deep = Color3::FromRGB(74, 98, 32), pale = Color3::FromRGB(126, 140, 58);
		for (size_t index = mark.Vertices; index < Mesh.Vertices.size(); ++index) {
			PlantVertex &vertex = Mesh.Vertices[index];
			const Vector3 &at = vertex.Position;
			const float patch = std::sin(at.X * 2.3f + at.Y * 1.1f) * std::cos(at.Z * 2.9f - at.Y * 1.7f);
			const float low = 1.0f - std::clamp(at.Y / std::max(height * 0.75f, 0.1f), 0.0f, 1.0f);
			const float share = std::clamp(
				amount * (0.75f + 0.55f * vertex.Normal.Y + 0.55f * patch + 0.35f * low), 0.0f, 0.92f
			);
			vertex.Colour = vertex.Colour.Lerp(deep.Lerp(pale, 0.5f + 0.5f * patch), share);
		}
	}

	void PlantBuilder::Spindle(
		const Vector3 &base,
		const Vector3 &along,
		const Vector3 &facing,
		float length,
		float width,
		const LeafTraits &traits
	) {
		const Vector3 side = along.Cross(facing).Unit();
		const Vector3 up = side.Cross(along).Unit();
		for (const Vector3 &across : {side, up}) {
			PlantVertex vertex;
			// Shaded like the blades around it, or its far side would be black.
			vertex.Normal = (traits.Outward + (across == side ? up : side) * 0.5f).Unit();
			vertex.Occlusion = traits.Occlusion;
			vertex.Sway = traits.Sway;
			vertex.Phase = traits.Phase;
			vertex.Flutter = traits.Flutter;
			vertex.Tissue = traits.Tissue;
			const auto corner = [&](float reach, float out) {
				vertex.Position = base + along * (reach * length) + across * (out * width);
				vertex.UV = {out + 0.5f, reach};
				vertex.Colour = traits.Colour.Lerp(traits.TipColour, reach);
				return Vertex(vertex);
			};
			const uint32_t root = corner(0.0f, 0.0f);
			const uint32_t right = corner(0.4f, 0.5f);
			const uint32_t tip = corner(1.0f, 0.0f);
			const uint32_t left = corner(0.4f, -0.5f);
			Both(root, right, tip);
			Both(root, tip, left);
		}
	}

	void PlantBuilder::Blade(
		std::span<const Vector3> path,
		const Vector3 &side,
		float width,
		const LeafTraits &traits,
		float baseSway
	) {
		if (path.size() < 2) return;
		const size_t last = path.size() - 1;
		uint32_t previous = 0;
		for (size_t index = 0; index < path.size(); ++index) {
			const float t = static_cast<float>(index) / static_cast<float>(last);
			const Vector3 along = (path[std::min(index + 1, last)] - path[index > 0 ? index - 1 : 0]).Unit();
			const Vector3 face = side.Cross(along).Unit();
			PlantVertex vertex;
			vertex.Normal =
				traits.Outward.MagnitudeSquared() > 0.0f ? (traits.Outward + face * 0.5f).Unit() : face;
			vertex.Colour = traits.Colour.Lerp(traits.TipColour, t * t);
			// A blade reaches out into the open. A one-sided one is a leaflet, as deep in the
			// plant's shade as `Leaf` makes it.
			const float open = traits.Sward > 0.0f ? std::clamp(path[index].Y / traits.Sward, 0.0f, 1.0f) : t;
			vertex.Occlusion = traits.OneSided ? traits.Occlusion * (0.8f + 0.2f * t)
											   : traits.Occlusion + (1.0f - traits.Occlusion) * open;
			vertex.Sway = baseSway + (traits.Sway - baseSway) * t * t;
			vertex.Phase = traits.Phase;
			vertex.Flutter = traits.Flutter * t * t;
			vertex.Tissue = traits.Tissue;
			if (index == last) {
				vertex.Position = path[index];
				vertex.UV = {0.5f, 1.0f};
				const uint32_t tip = Vertex(vertex);
				if (traits.OneSided)
					Triangle(previous, previous + 1, tip);
				else
					Both(previous, previous + 1, tip);
				return;
			}
			// Widest a third of the way up, as a grass blade is.
			const float half = width * 0.5f * (1.0f - t * t) * (0.75f + 0.75f * t);
			vertex.Position = path[index] - side * half;
			vertex.UV = {0.0f, t};
			const uint32_t left = Vertex(vertex);
			vertex.Position = path[index] + side * half;
			vertex.UV = {1.0f, t};
			Vertex(vertex);
			if (index > 0) {
				Both(previous, previous + 1, left + 1);
				Both(previous, left + 1, left);
			}
			previous = left;
		}
	}

	void PlantBuilder::Dome(
		const Vector3 &base,
		const Vector3 &axis,
		std::span<const Vector2> profile,
		uint32_t sides,
		const Color3 &inner,
		const Color3 &rim,
		const LeafTraits &traits
	) {
		if (profile.size() < 2 || sides < 3) return;
		const Basis basis = BasisAbout(axis);
		const auto first = static_cast<uint32_t>(Mesh.Vertices.size());
		for (size_t index = 0; index < profile.size(); ++index) {
			const Vector2 from = profile[index > 0 ? index - 1 : 0];
			const Vector2 to = profile[std::min(index + 1, profile.size() - 1)];
			const float t = static_cast<float>(index) / static_cast<float>(profile.size() - 1);
			for (uint32_t column = 0; column < sides; ++column) {
				const float angle = 2.0f * PI * static_cast<float>(column) / static_cast<float>(sides);
				const Vector3 out = basis.Side * std::cos(angle) + basis.Over * std::sin(angle);
				PlantVertex vertex;
				vertex.Position = base + out * profile[index].X + axis * profile[index].Y;
				// The profile runs from the rim up, so its outer side is on the right.
				vertex.Normal = (out * (to.Y - from.Y) + axis * (from.X - to.X)).Unit();
				if (vertex.Normal.MagnitudeSquared() < 0.5f) vertex.Normal = axis;
				vertex.UV = {static_cast<float>(column) / static_cast<float>(sides), t};
				vertex.Colour = rim.Lerp(inner, t);
				vertex.Occlusion = traits.Occlusion;
				vertex.Sway = traits.Sway;
				vertex.Phase = traits.Phase;
				vertex.Flutter = traits.Flutter;
				vertex.Tissue = traits.Tissue;
				Vertex(vertex);
			}
		}
		for (uint32_t index = 0; index + 1 < profile.size(); ++index) {
			for (uint32_t column = 0; column < sides; ++column) {
				const uint32_t next = (column + 1) % sides;
				const uint32_t a = first + index * sides + column;
				const uint32_t b = first + index * sides + next;
				const uint32_t c = a + sides;
				const uint32_t d = b + sides;
				// A ring on the axis is a point, so half of its quads are empty.
				if (profile[index].X > 0.0f) Triangle(a, b, d);
				if (profile[index + 1].X > 0.0f) Triangle(a, d, c);
			}
		}
	}
}
