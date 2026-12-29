#include "raytrace/GeometryScene.hpp"

#include "raytrace/RayMesh.hpp"

#include <engine/parallel/Jobs.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <numbers>
#include <numeric>
#include <random>
#include <span>
#include <vector>

TEST_SUITE_ID("engine.render.raytrace.scene")

using namespace engine;
using namespace engine::render;

namespace {
	constexpr GeometryBudget UNBOUNDED{~0ull, ~0ull, ~0u, ~0ull, 1.7f, ~0u};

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

	// Removing a mesh takes its placements out of sight at once, before any update. Their
	// rows serve what comes next once the tree has let go of them.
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
	CHECK(scene.Update(UNBOUNDED).PendingLinks == 0);
	for (uint32_t slot = 1; slot < placed.size(); slot += 2)
		CHECK(scene.AddInstance(placed[slot].Instance) == slot);
	CHECK(scene.Update(UNBOUNDED).Complete());
	CHECK(Compare(scene, placed, 1500, 50.0f).Wrong == 0);
}

TEST_CASE("a small geometry budget spreads the work and ends in the same scene", "[render][raytrace]") {
	const GeometryMesh large = Triangles(6000, 21), small = Triangles(50, 22);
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

	const GeometryBudget tight{600, 100, 20, 150};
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

TEST_CASE("trees made by any number of workers show in the order asked for", "[render][raytrace]") {
	struct Workers {
		explicit Workers(unsigned count) {
			parallel::Jobs::Stop();
			if (count > 0) parallel::Jobs::Start(count);
		}
		~Workers() {
			parallel::Jobs::Stop();
		}
	};
	constexpr std::array<uint32_t, 10> SIZES{40, 6'000, 0, 300, 3'000, 20, 700, 8'000, 60, 1'500};
	constexpr uint32_t WALKER = uint32_t(SIZES.size());
	std::vector<GeometryMesh> shapes;
	for (uint32_t index = 0; index < SIZES.size(); ++index)
		shapes.push_back(Triangles(SIZES[index], 100 + index));
	const auto moved = [&](uint32_t shape, float by) {
		std::vector<glm::vec3> pose = shapes[shape].Positions;
		for (glm::vec3 &point : pose)
			point = {point.x, point.y + by * std::sin(point.x), point.z * 1.1f};
		return pose;
	};
	const auto fill = [&](GeometryScene &scene) {
		for (const GeometryMesh &shape : shapes)
			scene.AddMesh(shape);
		CHECK(scene.AddDeforming(4) == WALKER);
		CHECK(scene.Pose(WALKER, moved(4, 0.5f), {}));
	};
	// Whether a mesh's rows and boxes are those of `shape`, with its corners at `points`.
	const auto holds = [](const GeometryScene &scene,
						  uint32_t mesh,
						  const GeometryMesh &shape,
						  const std::vector<glm::vec3> &points) {
		const std::span<const TracedTriangle> rows = scene.TrianglesOf(mesh);
		std::vector<bool> seen(shape.Indices.size() / 3);
		for (const TracedTriangle &row : rows) {
			const uint32_t *const corner = &shape.Indices[size_t(row.Source) * 3];
			if (seen[row.Source] || row.A != points[corner[0]] || row.B != points[corner[1]] ||
				row.C != points[corner[2]] || row.Run != shape.Runs[row.Source])
				return false;
			seen[row.Source] = true;
		}
		return rows.size() == seen.size();
	};
	const auto same = [](const auto &a, const auto &b) {
		return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(a[0])) == 0;
	};

	GeometryScene whole;
	fill(whole);
	const GeometryUpdate at = whole.Update(UNBOUNDED);
	CHECK(at.MeshesBuilt == SIZES.size() + 1);
	CHECK(at.Complete());
	GeometryScene swayed;
	const auto sway = [&](GeometryScene &scene) {
		for (uint32_t mesh = 0; mesh < SIZES.size(); ++mesh)
			CHECK(scene.Pose(mesh, moved(mesh, 0.1f), {}));
		return scene.Update(UNBOUNDED).MeshesRefitted;
	};
	fill(swayed);
	swayed.Update(UNBOUNDED);
	// The one without triangles has no pose to take.
	CHECK(sway(swayed) == SIZES.size() - 1);

	const GeometryBudget tight{2'000, 1u << 15, 1u << 13, 1u << 17};
	for (const unsigned count : {0u, 1u, 4u}) {
		const Workers workers(count);
		INFO(count << " workers");
		GeometryScene scene;
		fill(scene);
		uint32_t shown = 0, updates = 0, most = 0;
		bool ordered = true;
		while (!scene.Update(tight).Complete()) {
			uint32_t ready = 0;
			while (ready <= WALKER && scene.MeshReady(ready))
				++ready;
			for (uint32_t mesh = ready; mesh <= WALKER; ++mesh)
				ordered = ordered && !scene.MeshReady(mesh);
			// What the first update has time for is there after it.
			if (updates++ == 0) CHECK(ready == 1);
			uint32_t rows = 0;
			for (const GeometryRange &range : scene.TakeChanges().Triangles)
				rows += range.Count;
			// Rows of the mesh that ends an update may have been copied by those before it.
			most = std::max(most, rows);
			shown = ready;
		}
		CHECK(ordered);
		CHECK(shown <= WALKER);
		// Two thousand rows an update of about twenty thousand.
		CHECK(updates >= 9);
		CHECK(most <= 8'000 + 2'000);
		CHECK(same(scene.MeshNodes(), whole.MeshNodes()));
		CHECK(same(scene.Triangles(), whole.Triangles()));
		CHECK(same(scene.Corners(), whole.Corners()));

		const uint32_t placed = scene.AddInstance({1});
		scene.Update(UNBOUNDED);
		scene.TakeChanges();
		CHECK(sway(scene) == SIZES.size() - 1);
		// What was refitted is sent to the device, and what stands there has its new size.
		const GeometryChanges sent = scene.TakeChanges();
		uint32_t rows = 0;
		for (const GeometryRange &range : sent.Triangles)
			rows += range.Count;
		CHECK(rows >= std::accumulate(SIZES.begin(), SIZES.end(), 0u));
		CHECK_FALSE(sent.MeshNodes.empty());
		float top = 0.0f;
		for (const glm::vec3 &point : moved(1, 0.1f))
			top = std::max(top, point.z);
		CHECK(std::abs(scene.InstanceNodes()[0].Maximum.z - top) < 1e-3f);
		scene.RemoveInstance(placed);
		CHECK(same(scene.MeshNodes(), swayed.MeshNodes()));
		CHECK(same(scene.Triangles(), swayed.Triangles()));
		CHECK(same(scene.Corners(), swayed.Corners()));

		// Meshes that go, change and move while their trees are on the way: the last word
		// counts, and a slot that is used again never shows what was in it.
		std::mt19937 random(count);
		std::vector<uint32_t> slots(SIZES.size());
		std::vector<uint32_t> shape(SIZES.size());
		std::vector<std::vector<glm::vec3>> points(SIZES.size());
		for (uint32_t slot = 0; slot < slots.size(); ++slot) {
			slots[slot] = shape[slot] = slot;
			points[slot] = moved(slot, 0.1f);
		}
		for (int step = 0; step < 90; ++step) {
			const uint32_t slot = random() % uint32_t(slots.size()),
						   next = random() % uint32_t(shapes.size());
			switch (random() % 4) {
			case 0:
				scene.RemoveMesh(slots[slot]);
				slots[slot] = scene.AddMesh(shapes[next]);
				shape[slot] = next;
				points[slot] = shapes[next].Positions;
				break;
			case 1:
				CHECK(scene.ReplaceMesh(slots[slot], shapes[next]));
				shape[slot] = next;
				points[slot] = shapes[next].Positions;
				break;
			case 2: {
				// The same triangles elsewhere.
				GeometryMesh turned = shapes[shape[slot]];
				turned.Positions = moved(shape[slot], 0.25f);
				points[slot] = turned.Positions;
				CHECK(scene.ReplaceMesh(slots[slot], std::move(turned)));
				break;
			}
			default:
				points[slot] = moved(shape[slot], float(step % 7) * 0.2f);
				CHECK(scene.Pose(slots[slot], points[slot], {}));
			}
			const bool waits = step % 30 == 29;
			const GeometryUpdate report = scene.Update(waits ? UNBOUNDED : tight);
			CHECK((!waits || report.PendingMeshes == 0));
		}
		while (!scene.Update(tight).Complete()) {}
		for (uint32_t slot = 0; slot < slots.size(); ++slot) {
			INFO("mesh " << slot << " of shape " << shape[slot]);
			CHECK(holds(scene, slots[slot], shapes[shape[slot]], points[slot]));
		}
		CHECK(holds(scene, WALKER, shapes[4], moved(4, 0.5f)));

		// One that is changed twice and then goes leaves nothing behind it, and one that copies
		// a mesh has the shape that had when it was asked for.
		const size_t before = scene.Triangles().size();
		for (int round = 0; round < 12; ++round) {
			const uint32_t mesh = scene.AddMesh(shapes[7]);
			for (const uint32_t next : {1u, 4u, 9u}) {
				while (!scene.MeshReady(mesh) && round % 2 == 0)
					scene.Update(tight);
				scene.Update(tight);
				CHECK(scene.ReplaceMesh(mesh, shapes[next]));
				scene.Update(tight);
			}
			const uint32_t copy = scene.AddDeforming(mesh);
			CHECK(scene.ReplaceMesh(mesh, shapes[3]));
			for (int step = 0; step < round; ++step)
				scene.Update(tight);
			scene.RemoveMesh(mesh);
			if (round % 3 == 0) scene.Update(UNBOUNDED);
			const uint32_t again = scene.AddMesh(shapes[6]);
			CHECK(again == mesh);
			const uint32_t late = scene.AddDeforming(again);
			CHECK(scene.ReplaceMesh(again, shapes[7]));
			// The copy has to build a tree of its own, and is another thing when it gets to it.
			uint32_t is = 6;
			std::vector<glm::vec3> stands = shapes[is].Positions;
			if (round % 4 != 0) {
				scene.Update(tight);
				is = round % 4 == 1 ? 6 : round % 4 == 2 ? 0 : 9;
				if (is != 6) CHECK(scene.ReplaceMesh(late, shapes[is]));
				stands = moved(is, 0.75f);
				CHECK(scene.Pose(late, stands, {}));
			}
			uint32_t taken = 1;
			while (!scene.Update(round % 2 == 0 ? UNBOUNDED : tight).Complete())
				++taken;
			CHECK((round % 2 == 1 || taken == 1));
			CHECK(holds(scene, late, shapes[is], stands));
			scene.RemoveMesh(late);
			CHECK(holds(scene, again, shapes[7], shapes[7].Positions));
			CHECK(holds(scene, copy, shapes[9], shapes[9].Positions));
			scene.RemoveMesh(again);
			scene.RemoveMesh(copy);
		}
		CHECK(scene.Triangles().size() <= before + 40'000);

		// One that goes with trees on the way takes them with it.
		GeometryScene brief;
		fill(brief);
		brief.Update(tight);
	}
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

// Rays towards lights and rays that look for glass see few of a world's things, and leave
// whole branches of the tree aside by what its nodes say is in them.
TEST_CASE("a ray finds what its mask sees, however the masks came to be", "[render][raytrace]") {
	const GeometryMesh mesh = Triangles(30, 17);
	GeometryScene scene;
	const uint32_t held = scene.AddMesh(mesh);
	std::mt19937 random(23);
	constexpr std::array MASKS{
		ray_mask::EVERYTHING,
		ray_mask::BOUNCE | ray_mask::CAMERA,
		ray_mask::SHADOW,
		ray_mask::CAMERA_BLENDED | ray_mask::SHADOW_BLENDED,
		ray_mask::GROUND,
		0u,
	};
	const auto anyMask = [&] { return MASKS[random() % MASKS.size()]; };
	std::vector<uint32_t> slots;
	std::vector<Placement> placed;
	const auto add = [&] {
		placed.push_back({RandomPlace(random, held, uint32_t(placed.size())), &mesh});
		placed.back().Instance.Mask = anyMask();
		slots.push_back(scene.AddInstance(placed.back().Instance));
	};
	for (uint32_t index = 0; index < 160; ++index)
		add();

	// Every node says what the instances under it say, no more and no less.
	const auto wrongNodes = [&] {
		const std::span<const BvhNode> nodes = scene.InstanceNodes();
		uint32_t wrong = 0;
		const auto under = [&](const auto &self, uint32_t at) -> uint32_t {
			const BvhNode &node = nodes[at];
			// A row out of the way says nothing for the ones above it.
			if (node.Minimum.x > 1e29f) return 0;
			const uint32_t sees = node.Count > 0 ? scene.Instances()[node.First].Mask
												 : self(self, node.First) | self(self, node.First + 1);
			wrong += node.Mask != sees ? 1 : 0;
			return sees;
		};
		under(under, 0);
		return wrong;
	};
	const auto wrongRays = [&] {
		uint32_t wrong = 0;
		for (uint32_t index = 0; index < 300; ++index) {
			const Ray ray = RandomRay(random, 50.0f);
			const uint32_t mask = index % 7 == 0 ? 0u : anyMask();
			std::vector<Placement> seen;
			for (const Placement &one : placed)
				if ((one.Instance.Mask & mask) != 0) seen.push_back(one);
			const GeometryHit expected = Brute(seen, ray), found = scene.Closest(ray, mask);
			const bool same = found.Found == expected.Found && scene.Any(ray, mask) == expected.Found &&
							  (!found.Found ||
							   (found.Triangle == expected.Triangle && found.Material == expected.Material));
			wrong += same ? 0 : 1;
		}
		return wrong;
	};
	// Also until what left is out of the tree.
	const auto settle = [&] {
		GeometryUpdate report;
		do
			report = scene.Update({});
		while (!report.Complete() || report.PendingLinks > 0);
	};
	settle();
	CHECK(wrongNodes() == 0);
	CHECK(wrongRays() == 0);

	// Masks alone, where nothing moves and no box changes for most of them.
	for (uint32_t round = 0; round < 4; ++round) {
		for (uint32_t index = round; index < placed.size(); index += 5) {
			placed[index].Instance.Mask = anyMask();
			scene.SetInstance(slots[index], placed[index].Instance);
		}
		settle();
		CHECK(wrongNodes() == 0);
		CHECK(wrongRays() == 0);
	}
	// Then things that jump, leave and come, which changes the tree where it stands.
	for (uint32_t round = 0; round < 12; ++round) {
		for (uint32_t change = 0; change < 6; ++change) {
			const size_t index = random() % placed.size();
			scene.RemoveInstance(slots[index]);
			slots.erase(slots.begin() + ptrdiff_t(index));
			placed.erase(placed.begin() + ptrdiff_t(index));
			const size_t jumps = random() % placed.size();
			const uint32_t material = placed[jumps].Instance.FirstMaterial;
			placed[jumps].Instance = RandomPlace(random, held, material);
			placed[jumps].Instance.Mask = anyMask();
			scene.SetInstance(slots[jumps], placed[jumps].Instance);
		}
		for (uint32_t change = 0; change < 6; ++change) {
			add();
			placed.back().Instance.FirstMaterial = 1000 + round * 6 + change;
			scene.SetInstance(slots.back(), placed.back().Instance);
		}
		settle();
		CHECK(wrongNodes() == 0);
		CHECK(wrongRays() == 0);
	}
}

// A world that streams takes things away and puts others elsewhere in their slots. Until
// the tree over them is built again it must stay about as good as a new one, since every
// ray pays for it.
TEST_CASE("a streaming world keeps a tree that rays get through fast", "[render][raytrace]") {
	constexpr uint32_t THINGS = 6'000, CHANGED = 90;
	constexpr float REACH = 250.0f;
	GeometryScene scene;
	const uint32_t square = scene.AddMesh(Square());
	std::mt19937 random(3);
	std::uniform_real_distribution<float> where(-REACH, REACH);
	const auto somewhere = [&] {
		GeometryInstance instance;
		instance.Mesh = square;
		const float x = where(random), z = where(random);
		instance.Frame = core::CFrame(core::Vector3{x, 0.0f, z});
		return instance;
	};
	std::vector<uint32_t> slots;
	std::vector<GeometryInstance> placed;
	for (uint32_t thing = 0; thing < THINGS; ++thing) {
		placed.push_back(somewhere());
		slots.push_back(scene.AddInstance(placed.back()));
	}
	scene.Update(UNBOUNDED);

	// The cost beside that of a tree built now over the same things, in a tree no deeper than
	// a ray can follow.
	float worst = 0.0f, last = 0.0f;
	uint32_t deepest = 0;
	const auto measure = [&] {
		const std::span<const BvhNode> nodes = scene.InstanceNodes();
		std::vector<BvhBox> boxes;
		std::vector<std::pair<uint32_t, uint32_t>> stack{{0, 0}};
		while (!stack.empty()) {
			const auto [index, depth] = stack.back();
			stack.pop_back();
			const BvhNode &node = nodes[index];
			deepest = std::max(deepest, depth);
			if (node.Count == 0) {
				stack.push_back({node.First, depth + 1});
				stack.push_back({node.First + 1, depth + 1});
			} else if (node.Minimum.x < 1e29f) {
				boxes.push_back({node.Minimum, node.Maximum});
			}
		}
		BvhBuilder builder;
		const size_t count = boxes.size();
		builder.Begin(std::move(boxes), 1);
		uint64_t work = ~0ull;
		REQUIRE(builder.Step(work));
		last = BvhCost(nodes) / BvhCost(builder.Nodes);
		worst = std::max(worst, last);
		return count;
	};
	const auto wrong = [&] {
		uint32_t missed = 0;
		for (uint32_t thing = 0; thing < placed.size(); thing += 37) {
			const core::Vector3 at = placed[thing].Frame.Position;
			Ray ray;
			ray.Origin = {at.X + 0.1f, 0.2f, at.Z + 1.0f};
			ray.Direction = {0.0f, 0.0f, -1.0f};
			const GeometryHit hit = scene.Closest(ray);
			missed += hit.Found && hit.Distance <= 1.0001f ? 0 : 1;
		}
		return missed;
	};
	CHECK(measure() == THINGS);
	CHECK(worst < 1.01f);
	CHECK(wrong() == 0);

	// Things leave and others come in their slots for a second, then all stand still for one.
	for (uint32_t frame = 0; frame < 120; ++frame) {
		if (frame < 60) {
			for (uint32_t change = 0; change < CHANGED; ++change)
				scene.RemoveInstance(slots[(frame * 7919 + change * 67) % THINGS]);
			for (uint32_t change = 0; change < CHANGED; ++change) {
				const uint32_t thing = (frame * 7919 + change * 67) % THINGS;
				placed[thing] = somewhere();
				slots[thing] = scene.AddInstance(placed[thing]);
			}
		}
		CHECK(scene.Update({}).PendingInstances == 0);
		if (frame % 7 == 0 || frame == 119) measure();
	}
	INFO("replaced: at worst " << worst << ", at rest " << last << ", " << deepest << " deep");
	CHECK(worst < 1.3f);
	CHECK(last < 1.3f);
	CHECK(wrong() == 0);

	// A road grows out of the world thing by thing, which is the order that makes the deepest
	// tree, and a troop crosses the world faster than its own length in a frame. The scene
	// lets its tree become 1.7 times as dear as when it was built (`RebuildCost`), and a new
	// one takes some frames.
	worst = 0.0f;
	uint32_t rebuilt = 0;
	for (uint32_t frame = 0; frame < 300; ++frame) {
		for (uint32_t next = 0; next < 4; ++next) {
			GeometryInstance instance = placed[0];
			instance.Frame = core::CFrame(core::Vector3{REACH + float(frame * 4 + next) * 2.0f, 0.0f, 0.0f});
			placed.push_back(instance);
			slots.push_back(scene.AddInstance(instance));
		}
		for (uint32_t one = 0; one < CHANGED; ++one) {
			placed[one].Frame =
				core::CFrame(core::Vector3{-REACH + float(frame) * 1.7f, 0.0f, float(one) * 1.5f});
			scene.SetInstance(slots[one], placed[one]);
		}
		const GeometryUpdate report = scene.Update({});
		CHECK(report.PendingInstances == 0);
		rebuilt += report.InstanceTreeRebuilt ? 1 : 0;
		if (frame % 23 == 0 || frame == 299) measure();
	}
	INFO("grown and crossed: at worst " << worst << ", last " << last << ", " << deepest << " deep");
	CHECK(worst < 2.5f);
	CHECK(rebuilt < 10);
	CHECK(deepest <= BVH_MAX_DEPTH);
	CHECK(wrong() == 0);

	// All but a few are gone at once, and come back.
	for (uint32_t thing = 10; thing < slots.size(); ++thing)
		scene.RemoveInstance(slots[thing]);
	const auto tidy = [&] {
		uint32_t updates = 0;
		for (GeometryUpdate report = scene.Update({}); report.PendingLinks > 0 && updates < 200; ++updates)
			report = scene.Update({});
		return updates;
	};
	CHECK(tidy() < 60);
	CHECK(measure() == 10);
	for (uint32_t thing = 10; thing < slots.size(); ++thing)
		slots[thing] = scene.AddInstance(placed[thing]);
	uint32_t frames = 0;
	while (scene.Update({}).PendingInstances > 0 && frames < 100)
		++frames;
	CHECK(frames < 10);
	CHECK(measure() == placed.size());
	CHECK(last < 1.3f);
	CHECK(wrong() == 0);

	// With next to no time for the tree what is gone is never met, and what is new is met in
	// turn, a bounded number an update.
	GeometryBudget tight;
	tight.InstanceLinks = 8;
	std::vector<uint32_t> gone;
	for (uint32_t change = 0; change < 400; ++change) {
		const uint32_t thing = change * 11;
		gone.push_back(thing);
		scene.RemoveInstance(slots[thing]);
	}
	const std::vector<GeometryInstance> before = placed;
	for (const uint32_t thing : gone) {
		placed[thing] = somewhere();
		slots[thing] = scene.AddInstance(placed[thing]);
	}
	uint32_t ghosts = 0, most = 0, updates = 0, waiting = 0;
	do {
		const GeometryUpdate report = scene.Update(tight);
		most = std::max(most, report.InstancesLinked);
		waiting = report.PendingInstances;
		if (updates++ % 10 != 0) continue;
		for (const uint32_t thing : gone) {
			const core::Vector3 at = before[thing].Frame.Position;
			Ray ray;
			ray.Origin = {at.X, 0.0f, at.Z + 0.25f};
			ray.Direction = {0.0f, 0.0f, -1.0f};
			const GeometryHit hit = scene.Closest(ray);
			// The one that is met stands where it says, and is one of those there now.
			const auto now = std::ranges::find(slots, hit.Instance);
			if (hit.Found && (now == slots.end() || std::abs(
														placed[size_t(now - slots.begin())].Frame.Position.Z -
														(ray.Origin.z - hit.Distance)
													) > 0.001f))
				++ghosts;
		}
	} while (waiting > 0 && updates < 1000);
	CHECK(ghosts == 0);
	CHECK(most == 8);
	CHECK(updates >= 400 / 8);
	CHECK(updates < 100);
	CHECK(wrong() == 0);
	tidy();
	CHECK(measure() == placed.size());
	CHECK(last < 1.3f);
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
