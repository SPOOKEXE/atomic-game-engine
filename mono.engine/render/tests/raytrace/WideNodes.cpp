#include "raytrace/GeometryScene.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vector_relational.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <random>
#include <string>

TEST_SUITE_ID("engine.render.raytrace.wide")

using namespace engine;
using namespace engine::render;

namespace {
	constexpr GeometryBudget UNBOUNDED{~0ull, ~0ull, ~0u, ~0ull, 1.7f, ~0u};

	// Random triangles about `centre`, spread over `reach`.
	GeometryMesh Crowd(uint32_t count, const glm::vec3 &centre, const glm::vec3 &reach, float size) {
		std::mt19937 random(count);
		std::uniform_real_distribution<float> any(-1.0f, 1.0f);
		GeometryMesh mesh;
		for (uint32_t triangle = 0; triangle < count; ++triangle) {
			const glm::vec3 at = centre + reach * glm::vec3(any(random), any(random), any(random));
			for (uint32_t corner = 0; corner < 3; ++corner) {
				const glm::vec3 off = glm::vec3(any(random), any(random), any(random)) * size;
				mesh.Positions.push_back(at + off * glm::sign(reach));
				mesh.Indices.push_back(triangle * 3 + corner);
			}
		}
		return mesh;
	}

	// What a walk over all of a mesh's `WideNode`s found.
	struct Walked {
		uint32_t Outside = 0, Twice = 0, Never = 0, Nodes = 0, Children = 0, PutOff = 0;
	};
	Walked WalkAll(const GeometryScene &scene, uint32_t slot, uint32_t triangles) {
		const TracedInstance &row = scene.Instances()[slot];
		struct Step {
			uint32_t Node, PutOff;
			BvhBox Above;
		};
		Walked walked;
		std::vector<uint32_t> met(triangles, 0);
		std::vector<Step> steps{{0, 0, {glm::vec3(-3e38f), glm::vec3(3e38f)}}};
		while (!steps.empty()) {
			const Step step = steps.back();
			steps.pop_back();
			const WideNode &node = scene.WideNodes()[row.FirstNode / 2 + step.Node];
			const uint32_t children = uint32_t(std::ranges::count_if(node.Words, [](uint32_t word) {
				return word != NO_WIDE_CHILD;
			}));
			++walked.Nodes;
			walked.Children += children;
			for (uint32_t child = 0; child < children; ++child) {
				const uint32_t word = node.Words[child], count = word >> WIDE_COUNT_SHIFT;
				const uint32_t first = word & ((1u << WIDE_COUNT_SHIFT) - 1);
				const BvhBox box = node.Box(child);
				const uint32_t putOff = step.PutOff + children - 1;
				walked.PutOff = std::max(walked.PutOff, putOff);
				if (count == 0) steps.push_back({first, putOff, box});
				for (uint32_t item = first; item < first + count; ++item) {
					if (item >= triangles) {
						++walked.Twice;
						continue;
					}
					walked.Twice += met[item]++ > 0 ? 1 : 0;
					const TracedTriangle &triangle = scene.Triangles()[row.FirstTriangle + item];
					for (const glm::vec3 &point : {triangle.A, triangle.B, triangle.C})
						for (const BvhBox &around : {box, step.Above})
							walked.Outside += glm::all(glm::lessThanEqual(around.Minimum, point)) &&
													  glm::all(glm::lessThanEqual(point, around.Maximum))
												  ? 0
												  : 1;
				}
			}
		}
		walked.Never = uint32_t(std::ranges::count(met, 0u));
		return walked;
	}

	// The nearest triangle of one mesh that stands where it was made, as `TraceScene` in
	// ray-scene.glsl looks for it.
	GeometryHit Nearest(const GeometryScene &scene, uint32_t slot, Ray ray) {
		const TracedInstance &row = scene.Instances()[slot];
		const glm::vec3 inverse = InverseDirection(ray.Direction);
		const RayShear shear = ShearOf(ray.Direction);
		GeometryHit best;
		std::vector<std::pair<float, uint32_t>> waiting{{0.0f, 0u}};
		while (!waiting.empty()) {
			const auto [entry, word] = waiting.back();
			waiting.pop_back();
			if (entry > ray.Maximum) continue;
			const uint32_t count = word >> WIDE_COUNT_SHIFT, first = word & ((1u << WIDE_COUNT_SHIFT) - 1);
			for (uint32_t item = first; item < first + count; ++item) {
				const TracedTriangle &triangle = scene.Triangles()[row.FirstTriangle + item];
				float t = 0.0f, u = 0.0f, v = 0.0f;
				if (!RayTriangle(ray, shear, triangle.A, triangle.B, triangle.C, t, u, v)) continue;
				if (best.Found && t == best.Distance && triangle.Source > best.Triangle) continue;
				best.Found = true;
				best.Distance = ray.Maximum = t;
				best.Triangle = triangle.Source;
			}
			if (count > 0) continue;
			const WideNode &node = scene.WideNodes()[row.FirstNode / 2 + first];
			std::vector<std::pair<float, uint32_t>> met;
			for (uint32_t child = 0; child < WIDE_CHILDREN && node.Words[child] != NO_WIDE_CHILD; ++child) {
				const BvhBox box = node.Box(child);
				float at = 0.0f;
				if (RayBox(ray, inverse, box.Minimum, box.Maximum, at))
					met.push_back({at, node.Words[child]});
			}
			std::ranges::sort(met, std::greater{});
			waiting.insert(waiting.end(), met.begin(), met.end());
		}
		return best;
	}
}

TEST_CASE("the four wide trees of rays hold what the mesh trees hold", "[render][raytrace]") {
	// Crowds each twice as far out and as large as the one before. Splitting takes one off a
	// level, and it is larger than all that is left, so it is what gives way to its children
	// while the way down is through the rest: more is put off there than the tree has levels.
	GeometryMesh skewed;
	for (int crowd = -24; crowd < 16; ++crowd) {
		const float x = std::exp2(float(crowd));
		const GeometryMesh part = Crowd(24, {x, 0.0f, 0.0f}, glm::vec3(0.2f * x), 0.05f * x);
		for (const uint32_t index : part.Indices) {
			skewed.Indices.push_back(uint32_t(skewed.Positions.size()));
			skewed.Positions.push_back(part.Positions[index]);
		}
	}
	// Nothing in it but what is left out.
	GeometryMesh nowhere = Crowd(3, glm::vec3(0.0f), glm::vec3(1.0f), 1.0f);
	for (glm::vec3 &point : nowhere.Positions)
		point.x = std::numeric_limits<float>::quiet_NaN();
	struct Shape {
		std::string Name;
		GeometryMesh Mesh;
	};
	const std::array<Shape, 8> shapes{{
		{"a crowd", Crowd(6000, glm::vec3(0.0f), glm::vec3(10.0f), 0.6f)},
		{"one triangle", Crowd(1, glm::vec3(0.0f), glm::vec3(2.0f), 1.0f)},
		{"a leaf and one more", Crowd(5, glm::vec3(0.0f), glm::vec3(2.0f), 1.0f)},
		{"flat", Crowd(900, glm::vec3(3.0f, 7.0f, 1.0f), glm::vec3(5.0f, 0.0f, 5.0f), 0.4f)},
		// Where the numbers are half a metre apart, and a box is a few of them wide.
		{"far off", Crowd(900, glm::vec3(5e6f, -6e6f, 7e6f), glm::vec3(40.0f), 2.0f)},
		{"tiny", Crowd(900, glm::vec3(1e-3f), glm::vec3(1e-30f), 0.2f)},
		{"huge", Crowd(900, glm::vec3(0.0f), glm::vec3(3e37f), 0.2f)},
		{"skewed", skewed},
	}};

	GeometryScene scene;
	std::vector<uint32_t> meshes, slots;
	for (const Shape &shape : shapes) {
		meshes.push_back(scene.AddMesh(shape.Mesh));
		slots.push_back(scene.AddInstance({meshes.back()}));
	}
	const uint32_t empty = scene.AddMesh(nowhere);
	scene.AddInstance({empty});
	// A little at a time, so that a pose is applied while the widening of another mesh is
	// part way: the two must not share what they work with.
	const GeometryBudget tight{700, ~0ull, ~0u, ~0ull, 1.7f, ~0u};
	for (int update = 0; update < 4000; ++update) {
		std::vector<glm::vec3> pose = shapes[1].Mesh.Positions;
		pose[0].y += 0.001f * float(update);
		if (scene.MeshReady(meshes[1])) CHECK(scene.Pose(meshes[1], std::move(pose), {}));
		if (scene.Update(tight).PendingMeshes == 0) break;
	}
	REQUIRE(scene.Update(UNBOUNDED).Complete());

	const auto check = [&](const char *when) {
		for (size_t index = 0; index < shapes.size(); ++index) {
			INFO(when << ": " << shapes[index].Name);
			const uint32_t triangles = uint32_t(shapes[index].Mesh.Indices.size() / 3);
			const Walked walked = WalkAll(scene, slots[index], triangles);
			CHECK(walked.Outside == 0);
			CHECK(walked.Twice == 0);
			CHECK(walked.Never == 0);
			CHECK(walked.PutOff <= BVH_MAX_DEPTH);
			CHECK(walked.Nodes <= WideRoom(triangles * 2));
			// Half empty nodes would cost a ray more reads than they save.
			if (index == 0) CHECK(walked.Children * 2 > walked.Nodes * 5);
		}
	};
	check("built");

	// Rays through the crowd and the flat one, and along the skewed line's axis.
	std::mt19937 random(9);
	std::uniform_real_distribution<float> where(-14.0f, 14.0f);
	uint32_t hits = 0, wrong = 0;
	for (int index = 0; index < 1500; ++index) {
		const size_t shape = std::array<size_t, 3>{0, 3, 7}[index % 3];
		Ray ray{{where(random), where(random), where(random)}};
		ray.Direction =
			glm::normalize(glm::vec3(where(random), where(random), where(random)) * 0.5f - ray.Origin);
		if (shape == 7) ray = {{0.0f, 0.0f, 0.0f}, {1.0f, 0.01f * where(random), 0.01f * where(random)}};
		// Against every triangle in turn.
		const GeometryMesh &mesh = shapes[shape].Mesh;
		const RayShear shear = ShearOf(ray.Direction);
		GeometryHit truth;
		for (uint32_t triangle = 0; triangle < mesh.Indices.size() / 3; ++triangle) {
			float t = 0.0f, u = 0.0f, v = 0.0f;
			const glm::vec3 *corner = &mesh.Positions[size_t(triangle) * 3];
			if (RayTriangle(ray, shear, corner[0], corner[1], corner[2], t, u, v) && t < truth.Distance)
				truth.Found = true, truth.Distance = t, truth.Triangle = triangle;
		}
		const GeometryHit found = Nearest(scene, slots[shape], ray);
		hits += truth.Found ? 1 : 0;
		wrong +=
			found.Found == truth.Found &&
					(!truth.Found || (found.Distance == truth.Distance && found.Triangle == truth.Triangle))
				? 0
				: 1;
	}
	CHECK(hits > 400);
	CHECK(wrong == 0);

	// Built in one go on another thread's behalf, the nodes are the same to the byte.
	const BuiltGeometry built = BuildGeometry(shapes[0].Mesh);
	const WideNode *held = &scene.WideNodes()[scene.Instances()[slots[0]].FirstNode / 2];
	REQUIRE(built.Wide.size() > 100);
	CHECK(std::memcmp(built.Wide.data(), held, built.Wide.size() * sizeof(WideNode)) == 0);

	// A pose moves every box, and one taken over as it was built brings its own.
	for (const size_t index : {size_t(0), size_t(3)}) {
		std::vector<glm::vec3> pose = shapes[index].Mesh.Positions;
		for (glm::vec3 &point : pose)
			point = {point.y * 3.0f, point.z - 40.0f, point.x + std::sin(point.y)};
		CHECK(scene.Pose(meshes[index], std::move(pose), {}));
	}
	scene.RemoveMesh(meshes[2]);
	meshes[2] = scene.AddBuilt(BuildGeometry(shapes[2].Mesh));
	scene.SetInstance(slots[2], {meshes[2]});
	REQUIRE(scene.Update(UNBOUNDED).Complete());
	check("posed and taken over");
}
