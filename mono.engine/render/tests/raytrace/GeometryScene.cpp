#include "raytrace/GeometryScene.hpp"

#include "raytrace/RayMesh.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

TEST_SUITE_ID("engine.render.raytrace.scene")

using namespace engine;
using namespace engine::render;

namespace {
	constexpr GeometryBudget UNBOUNDED{~0ull, ~0ull, ~0u, ~0ull};

	// Random small triangles in a 20 unit cube.
	GeometryMesh Triangles(uint32_t count, uint32_t seed) {
		std::mt19937 random(seed);
		std::uniform_real_distribution<float> where(-10.0f, 10.0f), offset(-1.0f, 1.0f);
		GeometryMesh mesh;
		for (uint32_t triangle = 0; triangle < count; ++triangle) {
			const glm::vec3 centre(where(random), where(random), where(random));
			for (uint32_t corner = 0; corner < 3; ++corner) {
				mesh.Positions.push_back(centre + glm::vec3(offset(random), offset(random), offset(random)));
				mesh.Indices.push_back(triangle * 3 + corner);
			}
			mesh.Runs.push_back(triangle % 3);
		}
		return mesh;
	}

	// A unit square facing +z, two triangles.
	GeometryMesh Square(float z = 0.0f) {
		GeometryMesh mesh;
		mesh.Positions = {{-0.5f, -0.5f, z}, {0.5f, -0.5f, z}, {0.5f, 0.5f, z}, {-0.5f, 0.5f, z}};
		mesh.TexCoords = {{0, 1}, {1, 1}, {1, 0}, {0, 0}};
		mesh.Indices = {0, 1, 2, 0, 2, 3};
		return mesh;
	}

	// Every triangle of every placement, tested in turn in mesh space.
	struct Placement {
		GeometryInstance Instance;
		const GeometryMesh *Mesh;
	};
	GeometryHit Brute(std::span<const Placement> placed, const Ray &ray) {
		GeometryHit best;
		for (uint32_t slot = 0; slot < placed.size(); ++slot) {
			const auto &[instance, mesh] = placed[slot];
			const glm::quat turn = glm::conjugate(instance.Frame.Rotation());
			const core::Vector3 &at = instance.Frame.Position;
			Ray local = ray;
			local.Origin =
				turn * (ray.Origin - glm::vec3(at.X, at.Y, at.Z)) / instance.Scale + instance.Centre;
			local.Direction = turn * ray.Direction / instance.Scale;
			const RayShear shear = ShearOf(local.Direction);
			for (uint32_t triangle = 0; triangle < mesh->Indices.size() / 3; ++triangle) {
				const uint32_t *index = &mesh->Indices[triangle * 3];
				float t = 0, u = 0, v = 0;
				if (RayTriangle(
						local,
						shear,
						mesh->Positions[index[0]],
						mesh->Positions[index[1]],
						mesh->Positions[index[2]],
						t,
						u,
						v
					) &&
					t < best.Distance)
					best = {true, t, slot, triangle, instance.FirstMaterial + mesh->Runs[triangle], u, v};
			}
		}
		return best;
	}

	Ray RandomRay(std::mt19937 &random, float reach) {
		std::uniform_real_distribution<float> where(-reach, reach);
		Ray ray;
		ray.Origin = {where(random), where(random), where(random)};
		ray.Direction = glm::normalize(glm::vec3(where(random), where(random), where(random)) - ray.Origin);
		return ray;
	}

	// How many of `rays` the scene answers unlike brute force.
	struct Comparison {
		uint32_t Hits = 0, Wrong = 0;
	};
	Comparison
	Compare(const GeometryScene &scene, std::span<const Placement> placed, uint32_t rays, float reach) {
		Comparison result;
		std::mt19937 random(11);
		for (uint32_t index = 0; index < rays; ++index) {
			const Ray ray = RandomRay(random, reach);
			const GeometryHit expected = Brute(placed, ray), found = scene.Closest(ray);
			result.Hits += expected.Found ? 1 : 0;
			const bool same =
				found.Found == expected.Found && scene.Any(ray) == expected.Found &&
				(!found.Found ||
				 (found.Instance == expected.Instance && found.Triangle == expected.Triangle &&
				  found.Material == expected.Material &&
				  std::abs(found.Distance - expected.Distance) < 1e-4f * std::max(1.0f, expected.Distance) &&
				  std::abs(found.U - expected.U) < 1e-2f && std::abs(found.V - expected.V) < 1e-2f));
			result.Wrong += same ? 0 : 1;
		}
		return result;
	}

	GeometryInstance RandomPlace(std::mt19937 &random, uint32_t mesh, uint32_t material) {
		std::uniform_real_distribution<float> where(-40.0f, 40.0f), angle(0.0f, 6.28f), scale(0.5f, 2.0f);
		GeometryInstance instance;
		instance.Mesh = mesh;
		const glm::vec3 axis = glm::normalize(glm::vec3(where(random), where(random), where(random)));
		const float turn = angle(random);
		const float x = where(random), y = where(random), z = where(random);
		instance.Frame = core::CFrame(core::Vector3{x, y, z}, glm::angleAxis(turn, axis));
		instance.Scale = {scale(random), scale(random), -scale(random)};
		instance.Centre = {1.0f, -2.0f, 0.5f};
		instance.FirstMaterial = material;
		return instance;
	}
}

TEST_CASE(
	"scene rays find what brute force finds, through placing, moving and posing", "[render][raytrace]"
) {
	const GeometryMesh first = Triangles(90, 3), second = Triangles(160, 4);
	GeometryScene scene;
	CHECK(scene.Closest({}).Found == false);
	const uint32_t meshes[2] = {scene.AddMesh(first), scene.AddMesh(second)};
	std::mt19937 random(5);
	std::vector<Placement> placed;
	for (uint32_t index = 0; index < 24; ++index) {
		const GeometryInstance instance = RandomPlace(random, meshes[index % 2], index * 3);
		CHECK(scene.AddInstance(instance) == index);
		placed.push_back({instance, index % 2 == 0 ? &first : &second});
	}
	GeometryUpdate report = scene.Update(UNBOUNDED);
	CHECK(report.Complete());
	CHECK(report.MeshesBuilt == 2);
	CHECK(report.InstanceTreeRebuilt);
	Comparison compared = Compare(scene, placed, 1500, 50.0f);
	CHECK(compared.Wrong == 0);
	CHECK(compared.Hits > 200);

	// Nothing changed, so nothing is done and nothing looks different.
	const uint64_t still = scene.Revision();
	scene.TakeChanges();
	scene.SetInstance(0, placed[0].Instance);
	report = scene.Update(UNBOUNDED);
	CHECK(scene.Revision() == still);
	CHECK(report.InstancesMoved + report.MeshesBuilt + report.MeshesRefitted == 0);
	CHECK(scene.TakeChanges().Empty());

	// A few parts move: the boxes above them are refitted, and the tree stays.
	for (uint32_t slot = 0; slot < 2; ++slot) {
		placed[slot].Instance.Frame.Position.X += 6.0f;
		scene.SetInstance(slot, placed[slot].Instance);
	}
	report = scene.Update(UNBOUNDED);
	CHECK(report.InstancesMoved == 2);
	CHECK_FALSE(report.InstanceTreeRebuilt);
	CHECK(scene.Revision() > still);
	CHECK(Compare(scene, placed, 1000, 50.0f).Wrong == 0);

	// Everything scatters: refitting alone would leave boxes over everything.
	for (int step = 0; step < 3; ++step)
		for (uint32_t slot = 0; slot < placed.size(); ++slot) {
			const uint32_t material = placed[slot].Instance.FirstMaterial;
			placed[slot].Instance = RandomPlace(random, placed[slot].Instance.Mesh, material);
			scene.SetInstance(slot, placed[slot].Instance);
		}
	scene.Update(UNBOUNDED);
	CHECK(Compare(scene, placed, 1000, 60.0f).Wrong == 0);

	// One deforms on its own while the other placements of its mesh hold still.
	GeometryMesh posed = first;
	for (glm::vec3 &point : posed.Positions)
		point += glm::vec3(0.0f, std::sin(point.x) * 2.0f, 0.4f * point.y);
	const uint32_t deforming = scene.AddDeforming(meshes[0]);
	placed[4].Instance.Mesh = deforming;
	placed[4].Mesh = &posed;
	scene.SetInstance(4, placed[4].Instance);
	CHECK(scene.Pose(deforming, posed.Positions, {}));
	report = scene.Update(UNBOUNDED);
	CHECK(report.Complete());
	CHECK(report.MeshesBuilt == 1);
	CHECK(Compare(scene, placed, 1500, 50.0f).Wrong == 0);
	for (glm::vec3 &point : posed.Positions)
		point.x += 0.5f;
	CHECK(scene.Pose(deforming, posed.Positions, {}));
	report = scene.Update(UNBOUNDED);
	CHECK(report.MeshesRefitted == 1);
	CHECK(report.MeshesBuilt == 0);
	CHECK(Compare(scene, placed, 1500, 50.0f).Wrong == 0);

	// An edited mesh: moved corners refit, new triangles rebuild.
	GeometryMesh edited = second;
	for (glm::vec3 &point : edited.Positions)
		point.z *= 0.5f;
	CHECK(scene.ReplaceMesh(meshes[1], edited));
	for (uint32_t slot = 1; slot < placed.size(); slot += 2)
		placed[slot].Mesh = &edited;
	report = scene.Update(UNBOUNDED);
	CHECK(report.MeshesRefitted == 1);
	CHECK(report.MeshesBuilt == 0);
	CHECK(Compare(scene, placed, 1000, 50.0f).Wrong == 0);
	edited = Triangles(220, 9);
	CHECK(scene.ReplaceMesh(meshes[1], edited));
	CHECK(scene.Update(UNBOUNDED).MeshesBuilt == 1);
	CHECK(Compare(scene, placed, 1000, 50.0f).Wrong == 0);

	// Removing a mesh takes its placements out of sight at once, before any
	// update, and their rows can serve what comes next.
	scene.RemoveMesh(meshes[1]);
	std::vector<Placement> kept = placed;
	const GeometryMesh nothing;
	for (uint32_t slot = 1; slot < kept.size(); slot += 2)
		kept[slot].Mesh = &nothing;
	CHECK(Compare(scene, kept, 600, 50.0f).Wrong == 0);
	const uint32_t again = scene.AddMesh(second);
	for (uint32_t slot = 1; slot < placed.size(); slot += 2) {
		scene.RemoveInstance(slot);
		placed[slot].Instance.Mesh = again;
		placed[slot].Mesh = &second;
	}
	for (uint32_t slot = uint32_t(placed.size()) - 1; slot < placed.size(); slot -= 2)
		CHECK(scene.AddInstance(placed[slot].Instance) == slot);
	CHECK(scene.Update(UNBOUNDED).Complete());
	CHECK(Compare(scene, placed, 1500, 50.0f).Wrong == 0);
}

TEST_CASE("a small geometry budget spreads the work and ends in the same scene", "[render][raytrace]") {
	const GeometryMesh large = Triangles(1500, 21), small = Triangles(50, 22);
	const auto fill = [&](GeometryScene &scene, std::vector<Placement> &placed) {
		const uint32_t meshes[2] = {scene.AddMesh(small), scene.AddMesh(large)};
		std::mt19937 random(8);
		for (uint32_t index = 0; index < 100; ++index) {
			const GeometryInstance instance = RandomPlace(random, meshes[index % 20 == 0], index);
			scene.AddInstance(instance);
			placed.push_back({instance, index % 20 == 0 ? &large : &small});
		}
	};
	GeometryScene whole, sliced;
	std::vector<Placement> placed, same;
	fill(whole, placed);
	fill(sliced, same);
	whole.Update(UNBOUNDED);

	const GeometryBudget tight{1500, 100, 20, 150};
	uint32_t updates = 0;
	bool early = false;
	GeometryUpdate report;
	do {
		report = sliced.Update(tight);
		CHECK(report.InstancesMoved <= tight.InstanceMoves);
		// The small mesh is up long before the large one is done.
		early = early || (!sliced.MeshReady(1) && Compare(sliced, placed, 20, 50.0f).Wrong < 20 &&
						  sliced.InstanceNodes().size() > 1);
		++updates;
	} while (!report.Complete() && updates < 1000);
	CHECK(report.Complete());
	CHECK(updates > 10);
	CHECK(early);
	CHECK(Compare(sliced, placed, 300, 50.0f).Wrong == 0);
	// The mesh trees do not depend on how the work was cut up.
	REQUIRE(sliced.MeshNodes().size() == whole.MeshNodes().size());
	CHECK(
		std::equal(
			whole.Triangles().begin(),
			whole.Triangles().end(),
			sliced.Triangles().begin(),
			[](auto &a, auto &b) { return a.Source == b.Source && a.A == b.A && a.Run == b.Run; }
		)
	);

	// Poses past the budget take turns, so none waits for ever.
	std::vector<uint32_t> walkers;
	for (int index = 0; index < 5; ++index)
		walkers.push_back(sliced.AddDeforming(0));
	while (!sliced.Update(tight).Complete()) {}
	std::vector<uint64_t> before;
	for (const uint32_t mesh : walkers)
		before.push_back(sliced.MeshRevision(mesh));
	for (int frame = 1; frame <= 3; ++frame) {
		for (const uint32_t mesh : walkers) {
			std::vector<glm::vec3> pose = small.Positions;
			for (glm::vec3 &point : pose)
				point.x += 0.1f * float(frame);
			CHECK(sliced.Pose(mesh, std::move(pose), {}));
		}
		report = sliced.Update(tight);
		CHECK(report.MeshesRefitted == 2);
		CHECK(report.PendingPoses == 3);
	}
	for (size_t index = 0; index < walkers.size(); ++index)
		CHECK(sliced.MeshRevision(walkers[index]) > before[index]);
}

TEST_CASE(
	"an instance no ray sees is out of the way and comes back without a new tree", "[render][raytrace]"
) {
	const GeometryMesh mesh = Triangles(40, 31);
	GeometryScene scene;
	const uint32_t held = scene.AddMesh(mesh);
	std::mt19937 random(12);
	std::vector<Placement> placed;
	for (uint32_t index = 0; index < 200; ++index) {
		placed.push_back({RandomPlace(random, held, index), &mesh});
		REQUIRE(scene.AddInstance(placed.back().Instance) == index);
	}
	while (!scene.Update({}).Complete()) {}
	const auto boxOf = [&scene](uint32_t slot) {
		return std::find_if(
				   scene.InstanceNodes().begin(), scene.InstanceNodes().end(), [&](const BvhNode &node) {
					   return node.Count > 0 && node.First == slot;
				   }
		)->Minimum;
	};
	for (uint32_t index = 0; index < 200; index += 3) {
		GeometryInstance off = placed[index].Instance;
		off.Mask = 0;
		scene.SetInstance(index, off);
	}
	GeometryUpdate report = scene.Update({});
	CHECK(report.Complete());
	CHECK_FALSE(report.InstanceTreeRebuilt);
	CHECK(boxOf(3).x > 1e29f);
	CHECK(boxOf(4).x < 1e3f);
	uint32_t wrong = 0;
	for (uint32_t index = 0; index < 400; ++index) {
		const GeometryHit hit = scene.Closest(RandomRay(random, 50.0f));
		wrong += hit.Found && hit.Instance % 3 == 0 ? 1 : 0;
	}
	CHECK(wrong == 0);
	const uint64_t asked = scene.AskedMoves();
	for (uint32_t index = 0; index < 200; index += 3) {
		placed[index].Instance.Frame.Position.X += 5.0f;
		scene.SetInstance(index, placed[index].Instance);
	}
	CHECK(scene.AskedMoves() == asked + 67);
	CHECK(scene.MadeMoves() == asked);
	report = scene.Update({});
	CHECK(report.Complete());
	CHECK_FALSE(report.InstanceTreeRebuilt);
	CHECK(scene.MadeMoves() == scene.AskedMoves());
	CHECK(Compare(scene, placed, 500, 50.0f).Wrong == 0);
}

TEST_CASE("scene rays see cutouts, masks, skewed meshes and refuse bad input", "[render][raytrace]") {
	GeometryScene scene;
	const uint32_t square = scene.AddMesh(Square());
	// A cutout in front of a solid: its left half is empty.
	const uint32_t front = scene.AddInstance({square, core::CFrame({0, 0, 2}), {2, 2, 1}, {}, 7});
	const uint32_t back = scene.AddInstance({square, core::CFrame({0, 0, 0}), {4, 4, 1}, {}, 9});
	auto mask = std::make_shared<AlphaMask>();
	mask->Width = 4, mask->Height = 1;
	mask->Alpha = {0, 0, 255, 255};
	scene.SetCutout(7, {mask, 0.5f, 1.0f});
	scene.Update(UNBOUNDED);
	const auto through = [&](float x, uint32_t seen = ray_mask::EVERYTHING) {
		return scene.Closest({{x, 0.1f, 5.0f}, {0, 0, -1}}, seen);
	};
	CHECK(through(-0.5f).Instance == back);
	CHECK(through(0.5f).Instance == front);
	CHECK(through(0.5f).Material == 7);
	CHECK(std::abs(through(0.5f).Distance - 3.0f) < 1e-5f);
	// A ray that starts past the front finds the back, and one that ends before it
	// finds nothing.
	CHECK(scene.Closest({{0.5f, 0, 5}, {0, 0, -1}, 3.5f}).Instance == back);
	CHECK_FALSE(scene.Any({{0.5f, 0, 5}, {0, 0, -1}, 0.0f, 2.5f}));
	CHECK(scene.Any({{-0.5f, 0, 5}, {0, 0, -1}}));
	CHECK_FALSE(scene.Any({{-0.5f, 0, 5}, {0, 0, -1}, 0.0f, 4.0f}));

	// An instance a ray's mask does not share bits with is not there.
	GeometryInstance hidden{square, core::CFrame({0, 0, 2}), {2, 2, 1}, {}, 7, ray_mask::SHADOW};
	scene.SetInstance(front, hidden);
	scene.Update(UNBOUNDED);
	CHECK(through(0.5f, ray_mask::CAMERA).Instance == back);
	CHECK(through(0.5f, ray_mask::SHADOW | ray_mask::BOUNCE).Instance == front);

	// At one distance the lower slot answers, whatever the tree's shape.
	const uint32_t twin = scene.AddInstance({square, core::CFrame({0, 0, 0}), {4, 4, 1}, {}, 11});
	scene.Update(UNBOUNDED);
	CHECK(twin > back);
	CHECK(through(0.5f, ray_mask::CAMERA).Instance == back);

	// What cannot be traced is refused, or placed nowhere.
	const float nan = std::numeric_limits<float>::quiet_NaN();
	GeometryMesh broken = Square();
	broken.Indices[4] = 40;
	CHECK(scene.AddMesh(broken) == NO_GEOMETRY);
	broken = Square();
	broken.Positions[3].x = nan;
	const uint32_t partial = scene.AddMesh(broken);
	scene.Update(UNBOUNDED);
	CHECK(scene.TrianglesOf(partial).size() == 1);
	CHECK_FALSE(scene.Pose(partial, {{0, 0, 0}}, {}));
	CHECK_FALSE(scene.ReplaceMesh(partial + 50, Square()));
	CHECK(scene.AddDeforming(partial + 50) == NO_GEOMETRY);
	scene.AddInstance({square, core::CFrame({nan, 0, 0})});
	scene.AddInstance({square, core::CFrame({0, 0, 4}), {0, 1, 1}});
	CHECK(scene.Update(UNBOUNDED).Complete());
	CHECK(through(0.5f, ray_mask::CAMERA).Instance == back);
	CHECK_FALSE(scene.Closest({{0, 0, 5}, {0, 0, 0}}).Found);
	CHECK_FALSE(scene.Closest({{nan, 0, 5}, {0, 0, -1}}).Found);

	// Centres spaced geometrically peel one triangle a level from an area split,
	// the deepest tree a mesh can ask for. Every triangle is still found, and no
	// leaf or depth passes what the traversal holds.
	GeometryMesh skewed;
	float x = 0.0f;
	for (uint32_t triangle = 0; triangle < 400; ++triangle) {
		x = triangle < 30 ? x * 13.0f + 1.0f : x;
		skewed.Positions.insert(
			skewed.Positions.end(), {{x, -0.5f, -0.5f}, {x, 0.5f, -0.5f}, {x, 0.0f, 0.5f}}
		);
		for (uint32_t corner = 0; corner < 3; ++corner)
			skewed.Indices.push_back(triangle * 3 + corner);
	}
	GeometryScene line;
	line.AddInstance({line.AddMesh(skewed)});
	line.Update(UNBOUNDED);
	const std::vector<BvhNode> &nodes = line.MeshNodes();
	std::vector<uint32_t> depth(nodes.size(), 0);
	uint32_t deepest = 0, fullest = 0;
	for (uint32_t index = 0; index < nodes.size(); ++index) {
		deepest = std::max(deepest, depth[index]);
		fullest = std::max(fullest, nodes[index].Count);
		if (nodes[index].Count == 0)
			depth[nodes[index].First] = depth[nodes[index].First + 1] = depth[index] + 1;
	}
	CHECK(deepest <= BVH_MAX_DEPTH);
	CHECK(fullest <= BVH_LEAF_SIZE);
	for (uint32_t triangle = 0; triangle < 12; ++triangle) {
		const float at = skewed.Positions[triangle * 3].x;
		const GeometryHit hit = line.Closest({{at * 1.01f, 0, 0}, {-1, 0, 0}});
		REQUIRE(hit.Found);
		CHECK(hit.Triangle == triangle);
	}
}

TEST_CASE("no ray slips between two triangles that share an edge", "[render][raytrace]") {
	// A finely divided bumpy sheet: rays aimed exactly at its shared corners and
	// edge middles, from many sides, all hit something.
	constexpr uint32_t SIDE = 24;
	GeometryMesh sheet;
	for (uint32_t row = 0; row <= SIDE; ++row)
		for (uint32_t column = 0; column <= SIDE; ++column)
			sheet.Positions.push_back(
				{float(column) / 3.0f - 4.0f, float(row) / 3.0f - 4.0f, 0.1f * std::sin(float(row * column))}
			);
	for (uint32_t row = 0; row < SIDE; ++row)
		for (uint32_t column = 0; column < SIDE; ++column) {
			const uint32_t corner = row * (SIDE + 1) + column, above = corner + SIDE + 1;
			sheet.Indices.insert(
				sheet.Indices.end(), {corner, corner + 1, above + 1, corner, above + 1, above}
			);
		}
	GeometryScene scene;
	scene.AddInstance({scene.AddMesh(sheet)});
	scene.Update(UNBOUNDED);
	std::mt19937 random(2);
	std::uniform_real_distribution<float> offset(-3.0f, 3.0f);
	uint32_t rays = 0, slipped = 0;
	for (uint32_t row = 1; row < SIDE; ++row)
		for (uint32_t column = 1; column < SIDE; ++column)
			for (uint32_t step : {0u, 1u, SIDE + 1, SIDE + 2}) {
				const uint32_t corner = row * (SIDE + 1) + column;
				const glm::vec3 target = (sheet.Positions[corner] + sheet.Positions[corner + step]) * 0.5f;
				const glm::vec3 origin(offset(random), offset(random), 5.0f);
				slipped += scene.Any({origin, target - origin}) ? 0 : 1;
				++rays;
			}
	CHECK(rays > 2000);
	CHECK(slipped == 0);
	// Normals survive packing.
	for (const glm::vec3 normal : {glm::vec3(0, 0, 1), glm::vec3(0, 0, -1), glm::vec3(0.6f, -0.8f, 0)})
		CHECK(glm::dot(UnpackNormal(PackNormal(normal)), normal) > 0.9999f);
}

TEST_CASE("a coarser mesh stays within a cell of the surface and keeps its runs", "[render][raytrace]") {
	// A ball of two runs, one for each half.
	GeometryMesh ball;
	constexpr uint32_t AROUND = 96, DOWN = 48;
	for (uint32_t y = 0; y <= DOWN; ++y)
		for (uint32_t x = 0; x <= AROUND; ++x) {
			const float turn = float(x % AROUND) / AROUND * 6.2831853f, fall = float(y) / DOWN * 3.1415927f;
			const glm::vec3 way(
				std::sin(fall) * std::cos(turn), std::cos(fall), std::sin(fall) * std::sin(turn)
			);
			ball.Positions.push_back(way * 2.0f);
			ball.Normals.push_back(way);
			ball.TexCoords.push_back({float(x) / AROUND, float(y) / DOWN});
		}
	for (uint32_t y = 0; y < DOWN; ++y)
		for (uint32_t x = 0; x < AROUND; ++x) {
			const uint32_t a = y * (AROUND + 1) + x, b = a + AROUND + 1;
			for (const uint32_t corner : {a, a + 1, b, a + 1, b + 1, b})
				ball.Indices.push_back(corner);
			ball.Runs.insert(ball.Runs.end(), 2, y < DOWN / 2 ? 0u : 1u);
		}
	size_t before = ball.Indices.size();
	for (const uint32_t cells : {64u, 16u, 4u}) {
		GeometryMesh coarse = ball;
		CoarsenMesh(coarse, cells);
		INFO(cells << " cells leave " << coarse.Indices.size() / 3 << " of " << ball.Indices.size() / 3);
		CHECK(coarse.Indices.size() < before);
		before = coarse.Indices.size();
		REQUIRE(coarse.Runs.size() == coarse.Indices.size() / 3);
		REQUIRE(coarse.Normals.size() == coarse.Positions.size());
		REQUIRE(coarse.TexCoords.size() == coarse.Positions.size());
		CHECK(std::count(coarse.Runs.begin(), coarse.Runs.end(), 0u) > 0);
		CHECK(std::count(coarse.Runs.begin(), coarse.Runs.end(), 1u) > 0);
		const float cell = 4.0f / float(cells);
		float most = 0.0f, turned = 1.0f;
		for (size_t index = 0; index < coarse.Positions.size(); ++index) {
			most = std::max(most, std::abs(glm::length(coarse.Positions[index]) - 2.0f));
			turned =
				std::min(turned, glm::dot(coarse.Normals[index], glm::normalize(coarse.Positions[index])));
		}
		CHECK(most < cell);
		CHECK(turned > 0.5f);

		// No ray from the middle finds a way out, so it lets no light through.
		GeometryScene scene;
		scene.AddInstance({.Mesh = scene.AddMesh(coarse)});
		scene.Update(UNBOUNDED);
		std::mt19937 random(5);
		uint32_t out = 0;
		for (int ray = 0; ray < 500; ++ray)
			out += scene.Any({glm::vec3(0.0f), glm::normalize(RandomRay(random, 1.0f).Direction)}) ? 0 : 1;
		CHECK(out == 0);
	}
	GeometryMesh nothing, dot;
	CoarsenMesh(nothing, 16);
	CHECK(nothing.Indices.empty());
	dot.Positions = {{1, 1, 1}, {1, 1, 1}, {1, 1, 1}};
	dot.Indices = {0, 1, 2};
	CoarsenMesh(dot, 16);
	CHECK(dot.Indices.size() == 3);
}
