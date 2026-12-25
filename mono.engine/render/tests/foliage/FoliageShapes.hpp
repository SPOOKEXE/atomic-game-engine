#pragma once

// Meshes built from boxes, tubes and leaves, so a test needs no file: plants to
// fill a field with, and shapes that are hard for an impostor in different ways.

#include <engine/assets/Mesh.hpp>
#include <engine/core/types/Vector3.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <numbers>
#include <vector>

namespace engine::render::test {
	class FoliageShape {
	  public:
		using Colour = std::array<float, 3>;

		assets::MeshData Mesh;
		// The smallest sphere round the middle of its box.
		core::Vector3 Centre;
		float Radius = 1.0f;

		// A flat piece, its corners counter-clockwise from outside.
		void Quad(const std::array<core::Vector3, 4> &corners, const Colour &colour, bool leaf = false) {
			const core::Vector3 normal = (corners[1] - corners[0]).Cross(corners[2] - corners[0]).Unit();
			const auto base = uint32_t(Mesh.Vertices.size());
			for (const core::Vector3 &corner : corners) {
				assets::MeshVertex vertex{};
				vertex.Position[0] = corner.X, vertex.Position[1] = corner.Y, vertex.Position[2] = corner.Z;
				vertex.Normal[0] = normal.X, vertex.Normal[1] = normal.Y, vertex.Normal[2] = normal.Z;
				Mesh.Vertices.push_back(vertex);
				Mesh.Attributes[0].push_back({colour[0], colour[1], colour[2], 1.0f});
				Mesh.Attributes[1].push_back({0.0f, 0.0f, 0.0f, leaf ? 1.0f : 0.5f});
			}
			for (const uint32_t index : {0u, 1u, 2u, 0u, 2u, 3u})
				Mesh.Indices.push_back(base + index);
		}

		void Box(const core::Vector3 &low, const core::Vector3 &high, const Colour &colour) {
			const auto at = [&](int x, int y, int z) {
				return core::Vector3{x ? high.X : low.X, y ? high.Y : low.Y, z ? high.Z : low.Z};
			};
			Quad({at(1, 0, 0), at(1, 1, 0), at(1, 1, 1), at(1, 0, 1)}, colour);
			Quad({at(0, 0, 0), at(0, 0, 1), at(0, 1, 1), at(0, 1, 0)}, colour);
			Quad({at(0, 1, 0), at(0, 1, 1), at(1, 1, 1), at(1, 1, 0)}, colour);
			Quad({at(0, 0, 0), at(1, 0, 0), at(1, 0, 1), at(0, 0, 1)}, colour);
			Quad({at(0, 0, 1), at(1, 0, 1), at(1, 1, 1), at(0, 1, 1)}, colour);
			Quad({at(0, 0, 0), at(0, 1, 0), at(1, 1, 0), at(1, 0, 0)}, colour);
		}

		// A round bar from one point to another, open at its ends.
		void Tube(
			const core::Vector3 &from,
			const core::Vector3 &to,
			float fromRadius,
			float toRadius,
			const Colour &colour,
			int sides = 6
		) {
			const core::Vector3 along = (to - from).Unit();
			const core::Vector3 pole =
				std::abs(along.Y) > 0.9f ? core::Vector3{1.0f, 0.0f, 0.0f} : core::Vector3{0.0f, 1.0f, 0.0f};
			const core::Vector3 right = pole.Cross(along).Unit(), up = along.Cross(right);
			const auto rim = [&](int side) {
				const float turn = float(side) * 2.0f * std::numbers::pi_v<float> / float(sides);
				return right * std::cos(turn) + up * std::sin(turn);
			};
			for (int side = 0; side < sides; ++side) {
				const core::Vector3 a = rim(side), b = rim(side + 1);
				Quad(
					{from + a * fromRadius, from + b * fromRadius, to + b * toRadius, to + a * toRadius},
					colour
				);
			}
		}

		FoliageShape &Finish() {
			core::Vector3 low = PointOf(0), high = low;
			for (size_t at = 0; at < Mesh.Vertices.size(); ++at) {
				const core::Vector3 point = PointOf(at);
				low = {std::min(low.X, point.X), std::min(low.Y, point.Y), std::min(low.Z, point.Z)};
				high = {std::max(high.X, point.X), std::max(high.Y, point.Y), std::max(high.Z, point.Z)};
			}
			Centre = (low + high) * 0.5f;
			Radius = 0.0f;
			for (size_t at = 0; at < Mesh.Vertices.size(); ++at)
				Radius = std::max(Radius, (PointOf(at) - Centre).Magnitude());
			// Light comes to a leaf from outside its crown, so that is where it faces,
			// and the deeper it sits the less of the sky it sees.
			for (size_t at = 0; at < Mesh.Vertices.size(); ++at) {
				if (Mesh.Attributes[1][at][3] < 0.95f) continue;
				const core::Vector3 out = PointOf(at) - Centre;
				auto &normal = Mesh.Vertices[at].Normal;
				const core::Vector3 round = (out.Unit() + core::Vector3{0.0f, 0.4f, 0.0f}).Unit();
				const core::Vector3 flat{normal[0], normal[1], normal[2]};
				const core::Vector3 mixed = round + flat * (flat.Dot(round) < 0.0f ? -0.35f : 0.35f);
				normal[0] = mixed.X, normal[1] = mixed.Y, normal[2] = mixed.Z;
				const float edge = std::min(out.Magnitude() / Radius * 1.15f, 1.0f);
				Mesh.Attributes[0][at][3] = 0.3f + 0.7f * edge * edge;
			}
			Mesh.ComputeBounds();
			return *this;
		}

	  private:
		core::Vector3 PointOf(size_t at) const {
			const auto &point = Mesh.Vertices[at].Position;
			return {point[0], point[1], point[2]};
		}
	};

	// The same numbers on every machine.
	struct FoliageChance {
		uint32_t State = 1;

		// From `low` to `high`.
		float operator()(float low, float high) {
			State ^= State << 13, State ^= State >> 17, State ^= State << 5;
			return low + (high - low) * float(State >> 8) / float(1u << 24);
		}

		core::Vector3 Direction() {
			const float up = (*this)(-1.0f, 1.0f), turn = (*this)(0.0f, 2.0f * std::numbers::pi_v<float>);
			const float flat = std::sqrt(1.0f - up * up);
			return {flat * std::cos(turn), up, flat * std::sin(turn)};
		}
	};

	// A tree whose impostor misses the limits and shades well all the same, by its making and
	// not by how a species grows: its leaves are smaller than a texel of the atlas, so no
	// impostor can hold them, and there are about as many of them from every side. With more
	// of them the crown closes and passes, and with fewer its shade fails too.
	//
	// @param level 0 the finest. A coarser one has fewer leaves, as much larger.
	inline FoliageShape FoliageOpenShape(size_t level = 0) {
		constexpr std::array LEAVES{10'000, 1'500, 375, 60};
		const float half = 0.04f * std::sqrt(float(LEAVES[0]) / float(LEAVES[level]));
		FoliageShape shape;
		FoliageChance chance{11};
		shape.Tube({0.0f, 0.0f, 0.0f}, {0.0f, 6.0f, 0.0f}, 0.16f, 0.08f, {0.3f, 0.22f, 0.15f}, 5);
		for (int leaf = 0; leaf < LEAVES[level]; ++leaf) {
			const core::Vector3 at =
				core::Vector3{0.0f, 6.0f, 0.0f} + chance.Direction() * (3.0f * std::cbrt(chance(0.0f, 1.0f)));
			const core::Vector3 out = chance.Direction();
			const core::Vector3 pole =
				std::abs(out.Y) > 0.9f ? core::Vector3{1.0f, 0.0f, 0.0f} : core::Vector3{0.0f, 1.0f, 0.0f};
			const core::Vector3 right = pole.Cross(out).Unit(), up = out.Cross(right);
			shape.Quad(
				{at - (right + up) * half,
				 at + (right - up) * half,
				 at + (right + up) * half,
				 at - (right - up) * half},
				{0.18f, 0.36f, 0.09f},
				true
			);
		}
		return shape.Finish();
	}

	// A branch and all that grow from it. With `leaves`, its last twigs carry them:
	// one in `keep`, grown to cover for the others.
	inline void GrowFoliageBranch(
		FoliageShape &shape,
		FoliageChance &chance,
		const core::Vector3 &from,
		const core::Vector3 &direction,
		float length,
		float radius,
		int depth,
		int leaves,
		int keep
	) {
		const core::Vector3 to = from + direction * length;
		const float shade = chance(0.8f, 1.2f);
		if (keep == 1 || depth * 3 >= keep)
			shape.Tube(
				from,
				to,
				radius,
				radius * 0.65f,
				{0.32f * shade, 0.22f * shade, 0.14f * shade},
				keep == 1 ? 5 : 3
			);
		if (depth == 0) {
			for (int leaf = 0; leaf < leaves; ++leaf) {
				const core::Vector3 at = from + direction * chance(0.0f, length) + chance.Direction() * 0.35f;
				const float grown = std::sqrt(float(keep));
				const core::Vector3 side = chance.Direction() * (0.085f * grown);
				const core::Vector3 tip = chance.Direction().Cross(side).Unit() * (0.13f * grown);
				const float green = chance(0.7f, 1.3f), warm = chance(0.7f, 1.3f);
				if (leaf % keep != 0) continue;
				shape.Quad(
					{at - side - tip, at + side - tip, at + side + tip, at - side + tip},
					{0.16f * green * warm, 0.38f * green, 0.09f * green},
					true
				);
			}
			return;
		}
		for (int limb = 0; limb < 3; ++limb) {
			const core::Vector3 way =
				(direction + chance.Direction() * 0.75f + core::Vector3{0.0f, 0.15f, 0.0f}).Unit();
			GrowFoliageBranch(
				shape,
				chance,
				from + direction * (length * chance(0.65f, 1.0f)),
				way,
				length * chance(0.6f, 0.8f),
				radius * 0.6f,
				depth - 1,
				leaves,
				keep
			);
		}
	}

	// A tree about five metres tall. Every `keep` gives the same tree, coarser.
	inline FoliageShape FoliageTreeShape(int leaves, int keep = 1) {
		FoliageShape shape;
		FoliageChance chance{leaves > 0 ? 71u : 29u};
		GrowFoliageBranch(shape, chance, {}, {0.0f, 1.0f, 0.0f}, 2.0f, 0.16f, 4, leaves, keep);
		return shape.Finish();
	}

	// A tuft of bent blades half a metre tall.
	inline FoliageShape FoliageGrassShape(int blades) {
		FoliageShape shape;
		FoliageChance chance{7};
		for (int blade = 0; blade < blades; ++blade) {
			const float turn = chance(0.0f, 2.0f * std::numbers::pi_v<float>);
			const core::Vector3 out{std::cos(turn), 0.0f, std::sin(turn)};
			const core::Vector3 side = core::Vector3{-out.Z, 0.0f, out.X} * 0.02f;
			const core::Vector3 root = out * chance(0.0f, 0.18f);
			const float tall = chance(0.3f, 0.6f), lean = chance(0.05f, 0.25f), green = chance(0.7f, 1.2f);
			const core::Vector3 middle = root + out * (lean * 0.35f) + core::Vector3{0.0f, tall * 0.6f, 0.0f};
			const core::Vector3 tip = root + out * lean + core::Vector3{0.0f, tall, 0.0f};
			const FoliageShape::Colour low{0.1f * green, 0.2f * green, 0.05f * green};
			const FoliageShape::Colour high{0.3f * green, 0.48f * green, 0.12f * green};
			shape.Quad({root - side, root + side, middle + side * 0.8f, middle - side * 0.8f}, low, true);
			shape.Quad({middle - side * 0.8f, middle + side * 0.8f, tip, tip}, high, true);
		}
		shape.Finish();
		for (assets::MeshVertex &vertex : shape.Mesh.Vertices) {
			// Lit as the ground is, so a meadow is one surface.
			vertex.Normal[0] *= 0.3f, vertex.Normal[1] = 1.0f, vertex.Normal[2] *= 0.3f;
		}
		return shape;
	}

	// Four legs that lean in, with crossed bars between them: mostly air.
	inline FoliageShape FoliageTowerShape() {
		FoliageShape shape;
		constexpr int FLOORS = 6;
		constexpr std::array<float, 4> X{-1.0f, 1.0f, 1.0f, -1.0f}, Z{-1.0f, -1.0f, 1.0f, 1.0f};
		const auto corner = [&](int leg, int floor) {
			const float reach = 1.0f - 0.13f * float(floor);
			return core::Vector3{X[size_t(leg % 4)] * reach, float(floor), Z[size_t(leg % 4)] * reach};
		};
		for (int floor = 0; floor < FLOORS; ++floor)
			for (int leg = 0; leg < 4; ++leg) {
				const FoliageShape::Colour paint = floor % 2 == 0 ? FoliageShape::Colour{0.75f, 0.16f, 0.1f}
																  : FoliageShape::Colour{0.8f, 0.8f, 0.78f};
				shape.Tube(corner(leg, floor), corner(leg, floor + 1), 0.09f, 0.09f, paint);
				shape.Tube(corner(leg, floor), corner(leg + 1, floor + 1), 0.05f, 0.05f, paint);
				shape.Tube(corner(leg + 1, floor), corner(leg, floor + 1), 0.05f, 0.05f, paint);
				shape.Tube(corner(leg, floor + 1), corner(leg + 1, floor + 1), 0.06f, 0.06f, paint);
			}
		return shape.Finish();
	}

	// A standing ring in eight colours, whose hole says which way it faces.
	inline FoliageShape FoliageRingShape() {
		FoliageShape shape;
		constexpr int ROUND = 48, ACROSS = 14;
		const auto point = [](int along, int across) {
			const float turn = float(along) * 2.0f * std::numbers::pi_v<float> / float(ROUND);
			const float small = float(across) * 2.0f * std::numbers::pi_v<float> / float(ACROSS);
			const float reach = 1.0f + 0.22f * std::cos(small);
			return core::Vector3{reach * std::cos(turn), reach * std::sin(turn), 0.22f * std::sin(small)};
		};
		for (int along = 0; along < ROUND; ++along)
			for (int across = 0; across < ACROSS; ++across) {
				const bool light = along / 6 % 2 == 0;
				shape.Quad(
					{point(along, across),
					 point(along + 1, across),
					 point(along + 1, across + 1),
					 point(along, across + 1)},
					light ? FoliageShape::Colour{0.85f, 0.65f, 0.15f}
						  : FoliageShape::Colour{0.15f, 0.3f, 0.6f}
				);
			}
		return shape.Finish();
	}

	// A crate with a raised frame round sunk planks, so its faces move against each
	// other as it turns.
	inline FoliageShape FoliageCrateShape() {
		FoliageShape shape;
		shape.Box({-0.85f, -0.85f, -0.85f}, {0.85f, 0.85f, 0.85f}, {0.45f, 0.3f, 0.16f});
		const FoliageShape::Colour frame{0.72f, 0.55f, 0.32f};
		for (const float a : {-1.0f, 0.75f})
			for (const float b : {-1.0f, 0.75f}) {
				shape.Box({-1.0f, a, b}, {1.0f, a + 0.25f, b + 0.25f}, frame);
				shape.Box({a, -1.0f, b}, {a + 0.25f, 1.0f, b + 0.25f}, frame);
				shape.Box({a, b, -1.0f}, {a + 0.25f, b + 0.25f, 1.0f}, frame);
			}
		return shape.Finish();
	}
}
