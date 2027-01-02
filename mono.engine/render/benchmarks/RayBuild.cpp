// The processor's side of a mesh for rays: its tree, and its pose. Each beside the same
// work a float at a time, which gives the same bytes. Run with `just bench
// suite.engine.render.bench.raybuild`.

#include "../tests/raytrace/SerialBuild.hpp"
#include "raytrace/Bvh.hpp"
#include "raytrace/RayMesh.hpp"

#include <engine/testing/Bench.hpp>

#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

TEST_SUITE_ID("engine.render.bench.raybuild")
TEST_DEPENDS("engine.render.raytrace.build")

namespace {
	using namespace engine;
	using namespace engine::render;
	using engine::testing::Consume;

	// The boxes of a bumpy ball's triangles, two for each of `side` times `side` squares.
	std::vector<BvhBox> BallOf(uint32_t side) {
		const auto at = [side](uint32_t x, uint32_t y) {
			const float turn = float(x) / float(side) * 2.0f * std::numbers::pi_v<float>;
			const float fall = float(y) / float(side) * std::numbers::pi_v<float>;
			const float out = 1.0f + 0.04f * std::sin(turn * 9.0f) * std::sin(fall * 13.0f);
			return glm::vec3(
					   std::sin(fall) * std::cos(turn), std::cos(fall), std::sin(fall) * std::sin(turn)
				   ) *
				   out;
		};
		std::vector<BvhBox> boxes;
		for (uint32_t y = 0; y < side; ++y)
			for (uint32_t x = 0; x < side; ++x)
				for (const uint32_t half : {0u, 1u}) {
					BvhBox box;
					box.Grow(at(x + 1, y));
					box.Grow(at(x, y + 1));
					box.Grow(at(x + half, y + half));
					boxes.push_back(box);
				}
		return boxes;
	}
	const std::vector<BvhBox> &Small() {
		static const std::vector<BvhBox> boxes = BallOf(22);
		return boxes;
	}
	const std::vector<BvhBox> &Large() {
		static const std::vector<BvhBox> boxes = BallOf(362);
		return boxes;
	}

	void Build(const std::vector<BvhBox> &boxes) {
		BvhBuilder builder;
		builder.Begin(boxes, BVH_LEAF_SIZE);
		uint64_t work = ~uint64_t(0);
		Consume(builder.Step(work));
		Consume(builder.Nodes.size());
	}

	// 20,000 vertices of a body with 60 joints, four to a vertex.
	struct Body {
		std::vector<assets::MeshVertex> Vertices;
		std::vector<core::CFrame> Joints;
		std::vector<glm::vec3> Positions, Normals;
		Body() {
			for (int joint = 0; joint < 60; ++joint)
				Joints.emplace_back(
					core::Vector3{float(joint) * 0.1f, 1.0f, 0.0f},
					glm::angleAxis(float(joint) * 0.05f, glm::vec3(0.6f, 0.0f, 0.8f))
				);
			for (uint32_t index = 0; index < 20'000; ++index) {
				const float along = float(index) * 0.0003f;
				assets::MeshVertex vertex{{along, std::sin(along), 0.5f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}};
				for (uint32_t influence = 0; influence < 4; ++influence) {
					vertex.Joints[influence] = uint16_t((index / 300 + influence) % 60);
					vertex.Weights[influence] = uint16_t(influence == 0 ? 35'535 : 10'000);
				}
				Vertices.push_back(vertex);
			}
		}
	};
	Body &Walker() {
		static Body body;
		return body;
	}
}

BENCH("Tree of 968 triangles, a float at a time", 1) {
	Consume(test::SerialBuild(Small(), BVH_LEAF_SIZE).Nodes.size());
}
BENCH("Tree of 968 triangles", 1) {
	Build(Small());
}
BENCH("Tree of 262,088 triangles, a float at a time", 1) {
	Consume(test::SerialBuild(Large(), BVH_LEAF_SIZE).Nodes.size());
}
BENCH("Tree of 262,088 triangles", 1) {
	Build(Large());
}
BENCH("Pose of 20,000 vertices, a float at a time", 1) {
	Body &body = Walker();
	test::SerialSkin(body.Vertices, body.Joints, body.Positions, body.Normals);
	Consume(body.Positions.back());
}
BENCH("Pose of 20,000 vertices", 1) {
	Body &body = Walker();
	SkinMesh(body.Vertices, body.Joints, body.Positions, body.Normals);
	Consume(body.Positions.back());
}
