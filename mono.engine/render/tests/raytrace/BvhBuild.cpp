#include "SerialBuild.hpp"
#include "raytrace/Bvh.hpp"
#include "raytrace/RayMesh.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <random>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.raytrace.build")

using namespace engine;
using namespace engine::render;

namespace {
	template <typename Value> bool SameBytes(const std::vector<Value> &a, const std::vector<Value> &b) {
		return a.size() == b.size() &&
			   (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(Value)) == 0);
	}

	BvhBox Around(const glm::vec3 &centre, const glm::vec3 &half) {
		return {centre - half, centre + half};
	}

	// What builders stumble over, each as the boxes of its triangles.
	std::vector<std::pair<std::string, std::vector<BvhBox>>> Shapes() {
		std::mt19937 random(5);
		std::uniform_real_distribution<float> where(-10.0f, 10.0f), half(0.0f, 1.0f);
		const auto point = [&] {
			const float x = where(random), y = where(random), z = where(random);
			return glm::vec3(x, y, z);
		};
		std::vector<std::pair<std::string, std::vector<BvhBox>>> shapes;
		for (const uint32_t count : {0u, 1u, 2u, 5u, 3000u}) {
			std::vector<BvhBox> soup;
			for (uint32_t index = 0; index < count; ++index) {
				const float x = half(random), y = half(random), z = half(random);
				soup.push_back(Around(point(), {x, y, z}));
			}
			shapes.emplace_back("a soup of " + std::to_string(count), std::move(soup));
		}
		// Every cost is met many times over, and a zero comes with both signs.
		std::vector<BvhBox> floor;
		for (int x = -24; x < 24; ++x)
			for (int z = -24; z < 24; ++z) {
				const float level = (x + z) % 2 == 0 ? 0.0f : -0.0f;
				floor.push_back({{float(x), level, float(z)}, {float(x + 1), -level, float(z + 1)}});
			}
		shapes.emplace_back("a level floor", std::move(floor));
		std::vector<BvhBox> ball;
		for (int index = 0; index < 1500; ++index)
			ball.push_back(Around(glm::normalize(point()) * 3.0f, glm::vec3(0.05f)));
		shapes.emplace_back("a ball", std::move(ball));
		// Peels one item a level until the builder halves instead.
		std::vector<BvhBox> skewed;
		for (int index = 0; index < 120; ++index)
			skewed.push_back(Around(glm::vec3(std::ldexp(1.0f, index - 60), 0.0f, 0.0f), glm::vec3(0.0f)));
		shapes.emplace_back("centres that double", std::move(skewed));
		shapes.emplace_back(
			"one box 300 times", std::vector<BvhBox>(300, Around(glm::vec3(1.0f), glm::vec3(2.0f)))
		);
		// Boxes left out: never grown, turned inside out, and not a number.
		std::vector<BvhBox> gaps;
		const float nan = std::numeric_limits<float>::quiet_NaN();
		for (int index = 0; index < 400; ++index) {
			gaps.push_back(Around(point(), glm::vec3(0.5f)));
			if (index % 3 == 0) gaps.push_back({});
			if (index % 5 == 0) gaps.push_back({{1.0f, 0.0f, 0.0f}, {-1.0f, 1.0f, 1.0f}});
			if (index % 7 == 0) gaps.push_back({{0.0f, nan, 0.0f}, {1.0f, 1.0f, 1.0f}});
		}
		shapes.emplace_back("boxes with empty ones between", std::move(gaps));
		// Too close together along x to split there, and there alone they differ.
		std::vector<BvhBox> crumbs;
		for (int index = 0; index < 90; ++index)
			crumbs.push_back(Around({where(random) * 1e-14f, 0.0f, 0.0f}, glm::vec3(0.0f)));
		shapes.emplace_back("crumbs", std::move(crumbs));
		// Areas are infinite, and along x the width of the whole is too.
		std::vector<BvhBox> vast;
		for (int index = 0; index < 200; ++index) {
			const glm::vec3 at = point();
			vast.push_back(Around({at.x * 3e37f, at.y * 1e30f, at.z}, glm::vec3(1.0f)));
		}
		shapes.emplace_back("a world too wide for a float", std::move(vast));
		return shapes;
	}
}

TEST_CASE("a tree is the same to the byte as one built a float at a time", "[render][raytrace]") {
	const std::vector<BvhBox> other(9, Around(glm::vec3(4.0f), glm::vec3(1.0f)));
	for (const auto &[name, boxes] : Shapes()) {
		for (const uint32_t leafSize : {1u, 2u, BVH_LEAF_SIZE}) {
			INFO(name << ", " << leafSize << " a leaf");
			const test::SerialTree plain = test::SerialBuild(boxes, leafSize);
			for (const uint64_t budget : {uint64_t(1), uint64_t(700), ~uint64_t(0)}) {
				INFO("work a step " << budget);
				BvhBuilder builder;
				// Another build is under way, and is dropped.
				uint64_t begun = 1;
				builder.Begin(other, leafSize);
				builder.Step(begun);
				builder.Begin(boxes, leafSize);
				uint32_t steps = 0;
				for (uint64_t work = budget; !builder.Step(work); work = budget)
					++steps;
				CHECK(SameBytes(builder.Nodes, plain.Nodes));
				CHECK(SameBytes(builder.Order, plain.Order));
				CHECK_FALSE(builder.Active());
				CHECK((steps == 0 || budget != ~uint64_t(0)));
				if (budget == 1) CHECK((steps > 0) == (plain.Nodes.size() > 1));

				// Asked again, a finished builder keeps its tree. Begun again, it forgets it.
				uint64_t more = 1;
				CHECK(builder.Step(more));
				CHECK(SameBytes(builder.Order, plain.Order));
				builder.Begin({}, leafSize);
				CHECK(builder.Step(more));
				CHECK(builder.Order.empty());
				CHECK(builder.Nodes.size() == 1);
			}
		}
	}

	// A box without an end has no centre. It still ends up in a leaf, once.
	std::vector<BvhBox> endless = Shapes()[4].second;
	const float infinity = std::numeric_limits<float>::infinity();
	endless[17] = {{-infinity, 0.0f, 0.0f}, {infinity, 1.0f, 1.0f}};
	BvhBuilder builder;
	builder.Begin(endless, BVH_LEAF_SIZE);
	uint64_t work = ~uint64_t(0);
	REQUIRE(builder.Step(work));
	std::vector<uint32_t> each(endless.size());
	std::iota(each.begin(), each.end(), 0u);
	std::vector<uint32_t> held = builder.Order;
	std::ranges::sort(held);
	CHECK(held == each);
}

TEST_CASE("a pose is the same to the byte as one made a vertex at a time", "[render][raytrace]") {
	std::mt19937 random(9);
	std::uniform_real_distribution<float> where(-3.0f, 3.0f);
	std::vector<core::CFrame> joints;
	for (int joint = 0; joint < 30; ++joint) {
		const float x = where(random), y = where(random), z = where(random), angle = where(random);
		const glm::vec3 axis = glm::normalize(glm::vec3(z, x, y));
		joints.emplace_back(core::Vector3{x, y, z}, glm::angleAxis(angle, axis));
	}
	std::vector<assets::MeshVertex> vertices(4003);
	for (size_t index = 0; index < vertices.size(); ++index) {
		assets::MeshVertex &vertex = vertices[index];
		for (int axis = 0; axis < 3; ++axis) {
			vertex.Position[axis] = index % 11 == 0 ? -0.0f : where(random);
			vertex.Normal[axis] = where(random);
		}
		// From no weight to four, some of them for joints that are not there.
		const size_t influences = random() % 5;
		for (size_t influence = 0; influence < influences; ++influence) {
			vertex.Joints[influence] = uint16_t(random() % 34);
			vertex.Weights[influence] = uint16_t(random() % 3 == 0 ? 0 : random() % 65536);
		}
	}
	std::vector<glm::vec3> positions, normals, plainPositions, plainNormals;
	// The last few vertices fill less than four lanes in every way.
	for (const size_t count : {size_t(0), size_t(1), size_t(2), size_t(3), size_t(4), size_t(4003)}) {
		for (const size_t known : {size_t(0), joints.size()}) {
			INFO(count << " vertices, " << known << " joints");
			const auto some = std::span(vertices).first(count);
			const auto pose = std::span(joints).first(known);
			SkinMesh(some, pose, positions, normals);
			test::SerialSkin(some, pose, plainPositions, plainNormals);
			CHECK(SameBytes(positions, plainPositions));
			CHECK(SameBytes(normals, plainNormals));
		}
	}
}
