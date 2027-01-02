// The CPU reference of the post-skin deformation stage: tension reads stretch
// and squash with the right axis, normals come back from positions, a baked
// brick reads the distance a sphere has, a pressed sphere leaves its own cap
// and nothing past the patch, two crossing surfaces meet on their midplane,
// a released dent springs back, and a squashed strip folds above its base and
// lies flat when it is not squashed.

#include <engine/scene/deform/MeshDeformKernels.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.scene.meshdeformkernels")

using namespace engine;
using namespace engine::scene;
using namespace engine::scene::meshdeform;
using Catch::Approx;

namespace {
	constexpr float PI = std::numbers::pi_v<float>;

	struct Mesh {
		std::vector<glm::vec3> Positions;
		std::vector<glm::vec2> UVs;
		std::vector<uint32_t> Triangles;
	};

	// A flat grid in XZ facing +Y, `cells` squares of `spacing` a side, centred.
	Mesh Grid(int cellsX, int cellsZ, float spacing) {
		Mesh mesh;
		for (int z = 0; z <= cellsZ; ++z)
			for (int x = 0; x <= cellsX; ++x) {
				mesh.Positions.emplace_back(
					(x - cellsX * 0.5f) * spacing, 0.0f, (z - cellsZ * 0.5f) * spacing
				);
				mesh.UVs.emplace_back(float(x) / cellsX, float(z) / cellsZ);
			}
		const auto at = [&](int x, int z) { return uint32_t(z * (cellsX + 1) + x); };
		for (int z = 0; z < cellsZ; ++z)
			for (int x = 0; x < cellsX; ++x) {
				// Counter-clockwise from +Y.
				mesh.Triangles.insert(mesh.Triangles.end(), {at(x, z), at(x, z + 1), at(x + 1, z)});
				mesh.Triangles.insert(mesh.Triangles.end(), {at(x + 1, z), at(x, z + 1), at(x + 1, z + 1)});
			}
		return mesh;
	}

	// A surface of revolution about +Y through `profile` (radius, height), with
	// a seam column of duplicated vertices at u = 0 and 1.
	Mesh Lathe(const std::vector<glm::vec2> &profile, int segments) {
		Mesh mesh;
		for (size_t ring = 0; ring < profile.size(); ++ring)
			for (int s = 0; s <= segments; ++s) {
				const float angle = 2.0f * PI * float(s) / float(segments);
				mesh.Positions.emplace_back(
					profile[ring].x * std::cos(angle), profile[ring].y, -profile[ring].x * std::sin(angle)
				);
				mesh.UVs.emplace_back(float(s) / segments, float(ring) / float(profile.size() - 1));
			}
		const auto at = [&](size_t ring, int s) { return uint32_t(ring * (segments + 1) + s); };
		for (size_t ring = 0; ring + 1 < profile.size(); ++ring)
			for (int s = 0; s < segments; ++s) {
				mesh.Triangles.insert(mesh.Triangles.end(), {at(ring, s), at(ring, s + 1), at(ring + 1, s)});
				mesh.Triangles.insert(
					mesh.Triangles.end(), {at(ring + 1, s), at(ring, s + 1), at(ring + 1, s + 1)}
				);
			}
		return mesh;
	}

	Mesh Sphere(float radius, int rings, int segments) {
		std::vector<glm::vec2> profile;
		for (int ring = 0; ring <= rings; ++ring) {
			const float polar = PI * float(ring) / float(rings);
			profile.emplace_back(radius * std::sin(polar), -radius * std::cos(polar));
		}
		return Lathe(profile, segments);
	}

	// A capsule along +Y: hemispheres of `radius` on a cylinder of `halfLength`.
	Mesh Capsule(float radius, float halfLength, float spacing) {
		std::vector<glm::vec2> profile;
		const int cap = std::max(2, int(std::ceil(0.5f * PI * radius / spacing)));
		for (int ring = 0; ring <= cap; ++ring) {
			const float polar = 0.5f * PI * float(ring) / float(cap);
			profile.emplace_back(radius * std::sin(polar), -halfLength - radius * std::cos(polar));
		}
		const int body = std::max(1, int(std::ceil(2.0f * halfLength / spacing)));
		for (int ring = 1; ring < body; ++ring)
			profile.emplace_back(radius, -halfLength + 2.0f * halfLength * float(ring) / float(body));
		for (int ring = 0; ring <= cap; ++ring) {
			const float polar = 0.5f * PI * float(ring) / float(cap);
			profile.emplace_back(radius * std::cos(polar), halfLength + radius * std::sin(polar));
		}
		return Lathe(profile, std::max(8, int(std::ceil(2.0f * PI * radius / spacing))));
	}

	Contactor SphereAt(const glm::vec3 &centre, float radius, uint64_t source = 1) {
		Contactor contactor;
		contactor.Source = source;
		contactor.Frame = core::CFrame(core::Vector3(centre.x, centre.y, centre.z));
		contactor.Shape = ContactorShape::Sphere;
		contactor.Radius = radius;
		return contactor;
	}
}

// Everything about one vertex found by looking at every triangle and every vertex.
// Slow, and plainly what `Topology` promises.
TEST_CASE("The connectivity is what looking at every triangle finds", "[meshdeform][topology]") {
	Mesh mesh = Sphere(1.0f, 9, 14);
	// A flap on an edge that already has two triangles, a triangle folded onto one
	// edge, one with a corner that is not there, and a vertex nothing uses.
	const auto count = uint32_t(mesh.Positions.size());
	mesh.Positions.push_back({0.0f, 3.0f, 0.0f});
	mesh.Positions.push_back(mesh.Positions[40]);
	mesh.Positions.push_back({9.0f, 9.0f, 9.0f});
	mesh.Triangles.insert(
		mesh.Triangles.end(),
		{40, 41, count, 40, count + 1, 41, 3, 4, count + 50, count, count + 1, 40, 41, 40, count}
	);
	std::vector<glm::vec3> normals;
	for (const glm::vec3 &p : mesh.Positions)
		normals.push_back(p);
	const Topology topology = BuildTopology(mesh.Positions, normals, mesh.Triangles);
	const auto vertices = uint32_t(mesh.Positions.size());
	REQUIRE(topology.Triangles.size() == mesh.Triangles.size() - 3);
	REQUIRE(topology.TriangleStart.size() == vertices + 1);
	const auto triangles = uint32_t(topology.Triangles.size() / 3);
	const auto groupOf = [&](uint32_t triangle, int corner) {
		return topology.Group[topology.Triangles[size_t(triangle) * 3 + size_t(corner)]];
	};
	for (uint32_t vertex = 0; vertex < vertices; ++vertex) {
		CAPTURE(vertex);
		uint32_t lowest = 0;
		while (glm::length(mesh.Positions[lowest] - mesh.Positions[vertex]) > 1e-5f)
			++lowest;
		REQUIRE(topology.Group[vertex] == lowest);

		std::vector<uint32_t> ring;
		std::vector<std::pair<uint32_t, float>> neighbours;
		std::vector<uint32_t> shared;
		float area = 0.0f;
		for (uint32_t triangle = 0; triangle < triangles; ++triangle) {
			glm::vec3 p[3];
			bool touches = false;
			for (int k = 0; k < 3; ++k) {
				p[k] = mesh.Positions[topology.Triangles[size_t(triangle) * 3 + size_t(k)]];
				touches = touches || groupOf(triangle, k) == lowest;
			}
			if (!touches) continue;
			ring.push_back(triangle);
			area += 0.5f * glm::length(glm::cross(p[1] - p[0], p[2] - p[0])) / 3.0f;
			for (int k = 0; k < 3; ++k) {
				// The edge across from corner `k`.
				const uint32_t a = groupOf(triangle, (k + 1) % 3), b = groupOf(triangle, (k + 2) % 3);
				if (a == b || (a != lowest && b != lowest)) continue;
				const glm::vec3 u = p[(k + 1) % 3] - p[k], v = p[(k + 2) % 3] - p[k];
				const float across = glm::length(glm::cross(u, v));
				const float weight = across > 1e-12f ? 0.5f * glm::dot(u, v) / across : 0.0f;
				const uint32_t other = a == lowest ? b : a;
				size_t at = 0;
				while (at < neighbours.size() && neighbours[at].first < other)
					++at;
				if (at == neighbours.size() || neighbours[at].first != other) {
					neighbours.insert(neighbours.begin() + ptrdiff_t(at), {other, 0.0f});
					shared.insert(shared.begin() + ptrdiff_t(at), 0u);
				}
				neighbours[at].second += weight;
				shared[at]++;
			}
		}
		const auto from = topology.TriangleStart[vertex], to = topology.TriangleStart[vertex + 1];
		CHECK(
			std::vector<uint32_t>(topology.TriangleRing.begin() + from, topology.TriangleRing.begin() + to) ==
			ring
		);
		CHECK(topology.VertexArea[vertex] == Approx(area).margin(1e-6));
		CHECK(
			(topology.Boundary[vertex] != 0) ==
			std::any_of(shared.begin(), shared.end(), [](uint32_t times) { return times == 1; })
		);
		float total = 0.0f;
		for (auto &[other, weight] : neighbours)
			total += weight = std::max(weight, 0.0f);
		const auto first = topology.NeighbourStart[vertex];
		REQUIRE(topology.NeighbourStart[vertex + 1] - first == neighbours.size());
		for (size_t at = 0; at < neighbours.size(); ++at) {
			CHECK(topology.NeighbourRing[first + at] == neighbours[at].first);
			CHECK(
				topology.NeighbourWeight[first + at] ==
				Approx(total > 0.0f ? neighbours[at].second : 1.0f).margin(1e-4)
			);
		}
	}
}

TEST_CASE("A triangle scaled up reports tension and no compression", "[meshdeform][tension]") {
	const std::vector<glm::vec3> rest{{0, 0, 0}, {1, 0, 0}, {0, 0, -1}};
	const std::vector<glm::vec2> uvs{{0, 0}, {1, 0}, {0, 1}};
	const std::vector<uint32_t> triangles{0, 1, 2};
	const Topology topology = BuildTopology(rest, {}, triangles);
	const TensionRest frames = BuildTensionRest(topology, rest, uvs, {}, 1.0f);
	for (const float k : {1.0f, 1.25f, 2.0f}) {
		std::vector<glm::vec3> posed;
		for (const glm::vec3 &p : rest)
			posed.push_back(p * k);
		std::vector<glm::vec4> out;
		MeasureTension(topology, frames, posed, {}, out);
		for (const glm::vec4 &t : out) {
			CHECK(t.x == Approx(0.0f).margin(1e-5));
			CHECK(t.y == Approx(k - 1.0f).margin(1e-5));
		}
	}
}

TEST_CASE(
	"A triangle squashed along u reports compression along u at any rest rotation", "[meshdeform][tension]"
) {
	const std::vector<glm::vec2> uvs{{0, 0}, {1, 0}, {0, 1}};
	const std::vector<uint32_t> triangles{0, 1, 2};
	for (const float turn : {0.0f, 0.7f, 2.1f, -1.3f}) {
		// The triangle's u axis lies along X before the turn; the turn spins the
		// whole rest frame about an oblique axis.
		const glm::quat spin = glm::angleAxis(turn, glm::normalize(glm::vec3(0.3f, 1.0f, -0.4f)));
		std::vector<glm::vec3> rest, posed;
		for (const glm::vec3 &p : {glm::vec3(0, 0, 0), glm::vec3(1, 0, 0), glm::vec3(0, 0, -1)}) {
			rest.push_back(spin * p);
			posed.push_back(spin * glm::vec3(p.x * 0.7f, p.y, p.z));
		}
		const Topology topology = BuildTopology(rest, {}, triangles);
		const TensionRest frames = BuildTensionRest(topology, rest, uvs, {}, 1.0f);
		std::vector<glm::vec4> out;
		MeasureTension(topology, frames, posed, {}, out);
		CHECK(out[0].x == Approx(0.3f).margin(1e-4));
		CHECK(out[0].y == Approx(0.0f).margin(1e-4));
		CHECK(out[0].z == Approx(1.0f).margin(1e-4));
		CHECK(out[0].w == Approx(0.0f).margin(1e-4));
	}
}

TEST_CASE("The doubled angle averages two opposite axes to the same axis", "[meshdeform][tension]") {
	// An axis at phi and at phi + pi is one axis; their doubled angles agree,
	// so a vertex between two triangles squashed along it keeps it.
	for (const float phi : {0.2f, 1.1f, 2.6f}) {
		const glm::vec2 a(std::cos(2.0f * phi), std::sin(2.0f * phi));
		const glm::vec2 b(std::cos(2.0f * (phi + PI)), std::sin(2.0f * (phi + PI)));
		const glm::vec2 mean = glm::normalize(a + b);
		CHECK(std::atan2(mean.y, mean.x) * 0.5f == Approx(std::atan2(a.y, a.x) * 0.5f).margin(1e-5));
	}
	// And through the kernel: two triangles squashed along one axis but in
	// opposite rest orientations report the same doubled angle.
	const std::vector<glm::vec2> uvs{{0, 0}, {1, 0}, {0, 1}, {-1, 0}};
	const std::vector<glm::vec3> rest{{0, 0, 0}, {1, 0, 0}, {0, 0, -1}, {-1, 0, 0}};
	std::vector<glm::vec3> posed = rest;
	for (glm::vec3 &p : posed)
		p.x *= 0.8f;
	const std::vector<uint32_t> triangles{0, 1, 2, 0, 2, 3};
	const Topology topology = BuildTopology(rest, {}, triangles);
	std::vector<glm::vec4> out;
	MeasureTension(topology, BuildTensionRest(topology, rest, uvs, {}, 1.0f), posed, {}, out);
	CHECK(out[0].x == Approx(0.2f).margin(1e-4));
	CHECK(out[0].z == Approx(1.0f).margin(1e-4));
}

TEST_CASE("Slack, smoothing and memory shape the tension output", "[meshdeform][tension]") {
	std::vector<glm::vec4> current{{0.5f, 0.0f, 1.0f, 0.0f}};
	std::vector<glm::vec4> state(1);
	FilterTension(current, state, 0.1f, 0.0f, 1.0f, false);
	current = {{0.0f, 0.0f, 0.0f, 1.0f}};
	FilterTension(current, state, 0.5f, 0.0f, 1.0f, true);
	// Held: it fades by e^-0.5 and keeps its axis.
	CHECK(current[0].x == Approx(0.5f * std::exp(-0.5f)));
	CHECK(current[0].z == Approx(1.0f));
	current = {{0.0f, 0.0f, 0.0f, 0.0f}};
	state = {{1.0f, 0.0f, 0.0f, 0.0f}};
	FilterTension(current, state, 0.5f, 0.5f, 0.0f, true);
	CHECK(current[0].x == Approx(std::exp(-1.0f)));
}

TEST_CASE("Normals and tangents come back from positions", "[meshdeform][normals]") {
	const Mesh sphere = Sphere(1.0f, 24, 48);
	const Topology topology = BuildTopology(sphere.Positions, {}, sphere.Triangles);
	std::vector<glm::vec3> normals;
	std::vector<glm::vec4> tangents;
	RebuildNormals(topology, sphere.Positions, sphere.UVs, normals, tangents);
	for (size_t v = 0; v < sphere.Positions.size(); ++v) {
		const glm::vec3 radial = glm::normalize(sphere.Positions[v]);
		CHECK(glm::dot(normals[v], radial) > std::cos(2.0f * PI / 180.0f));
		CHECK(std::abs(glm::dot(glm::vec3(tangents[v]), normals[v])) < 1e-4f);
	}
	// The seam column shares its group's normal, so it does not crease.
	CHECK(topology.Group[24 + 48] == topology.Group[24 + 48]);
	for (uint32_t v = 0; v < topology.VertexCount; ++v)
		CHECK(glm::length(normals[v] - normals[topology.Group[v]]) < 1e-5f);
}

TEST_CASE("A baked brick reads a sphere's distance", "[meshdeform][brick]") {
	const Mesh sphere = Sphere(1.0f, 24, 48);
	const Brick brick = BakeBrick(sphere.Positions, sphere.Triangles, 32);
	REQUIRE(brick.Resolution == 32);
	// Near the surface the distances are exact; deep inside, fast sweeping
	// reads a converging front a little short, within a tenth of the radius.
	for (const glm::vec3 &p :
		 {glm::vec3(0.75f, 0.1f, 0),
		  glm::vec3(0, 1.1f, 0),
		  glm::vec3(0, -1.05f, 0.1f),
		  glm::vec3(0.9f, 0.3f, 0.2f),
		  glm::vec3(3.0f, 0, 0)}) {
		glm::vec3 gradient;
		const float distance = SampleBrick(brick, p, gradient);
		CHECK(distance == Approx(glm::length(p) - 1.0f).margin(1.5f * brick.Cell));
		CHECK(glm::dot(gradient, glm::normalize(p)) > 0.9f);
	}
	glm::vec3 gradient;
	CHECK(SampleBrick(brick, glm::vec3(0.0f), gradient) == Approx(-1.0f).margin(0.1f));
	CHECK(SampleBrick(brick, glm::vec3(0.4f, 0.0f, 0.0f), gradient) == Approx(-0.6f).margin(0.1f));
	CHECK(gradient.x > 0.9f);
}

TEST_CASE("A pressed sphere leaves its own cap and nothing past the patch", "[meshdeform][contact]") {
	const Mesh grid = Grid(80, 80, 0.05f);
	const Topology topology = BuildTopology(grid.Positions, {}, grid.Triangles);
	std::vector<glm::vec3> normals(grid.Positions.size(), glm::vec3(0, 1, 0));
	SkinContact settings;
	settings.Bulge = 0.0f;
	settings.Recovery = 0.0f;
	settings.Falloff = 2.5f;
	const glm::vec3 centre(0.0f, 0.5f, 0.0f);
	const std::vector<Contactor> contactors{SphereAt(centre, 1.0f)};
	ContactState state;
	ContactResult result;
	SolveSkinContact(
		topology,
		settings,
		contactors,
		{},
		{grid.Positions, normals, grid.Positions, {}, {}},
		0.0f,
		state,
		result
	);
	const float patch = settings.Falloff * 0.5f;
	float deepest = 0.0f;
	for (size_t v = 0; v < grid.Positions.size(); ++v) {
		const float before = glm::length(grid.Positions[v] - centre) - 1.0f;
		const float after = glm::length(result.Positions[v] - centre) - 1.0f;
		// Never inside, and the dent lies on the sphere within 2% of its radius.
		CHECK(after > -0.01f);
		if (before < 0.0f) CHECK(std::abs(after) < 0.02f);
		if (before >= patch) CHECK(glm::length(result.Positions[v] - grid.Positions[v]) == 0.0f);
		deepest = std::max(deepest, -result.Positions[v].y);
	}
	CHECK(deepest == Approx(0.5f).margin(0.01f));
	REQUIRE(result.Reports.size() == 1);
	CHECK(result.Reports[0].Depth == Approx(0.5f).margin(1e-3f));
	CHECK(result.Reports[0].Normal.Y > 0.99f);
}

TEST_CASE("The rim returns the displaced volume and a release springs back", "[meshdeform][contact]") {
	const Mesh grid = Grid(60, 60, 0.05f);
	const Topology topology = BuildTopology(grid.Positions, {}, grid.Triangles);
	std::vector<glm::vec3> normals(grid.Positions.size(), glm::vec3(0, 1, 0));
	SkinContact settings;
	settings.Bulge = 1.0f;
	settings.Recovery = 0.2f;
	const std::vector<Contactor> pressing{SphereAt({0.0f, 0.3f, 0.0f}, 0.5f)};
	const ContactInputs inputs{grid.Positions, normals, grid.Positions, {}, {}};
	ContactState state;
	ContactResult result;
	float peak = 0.0f;
	for (int frame = 0; frame < 60; ++frame) {
		SolveSkinContact(topology, settings, pressing, {}, inputs, 1.0f / 60.0f, state, result);
		for (const glm::vec3 &offset : state.Offset)
			peak = std::max(peak, glm::length(offset));
	}
	// Volume: dent below, rim above, summed over vertex areas.
	float dent = 0.0f, rim = 0.0f;
	for (size_t v = 0; v < grid.Positions.size(); ++v) {
		const float rise = result.Positions[v].y;
		(rise < 0.0f ? dent : rim) += topology.VertexArea[v] * std::abs(rise);
	}
	CHECK(rim > 0.0f);
	CHECK(std::abs(dent - rim) < 0.2f * dent);
	// Released: every offset under 1% of the peak within three times Recovery.
	const std::vector<Contactor> none;
	for (int frame = 0; frame < int(3.0f * settings.Recovery * 60.0f); ++frame)
		SolveSkinContact(topology, settings, none, {}, inputs, 1.0f / 60.0f, state, result);
	for (const glm::vec3 &offset : state.Offset)
		CHECK(glm::length(offset) < 0.01f * peak);
}

TEST_CASE("Pressure and memory follow a hard press and fade by e in MemoryTime", "[meshdeform][contact]") {
	const Mesh grid = Grid(20, 20, 0.1f);
	const Topology topology = BuildTopology(grid.Positions, {}, grid.Triangles);
	std::vector<glm::vec3> normals(grid.Positions.size(), glm::vec3(0, 1, 0));
	SkinContact settings;
	settings.Softness = 0.1f;
	settings.Recovery = 0.0f;
	settings.MemoryTime = 20.0f;
	Contactor box;
	box.Source = 7;
	box.Shape = ContactorShape::Box;
	box.HalfExtent = core::Vector3(0.4f, 0.5f, 0.4f);
	box.Frame = core::CFrame(core::Vector3(0.0f, 0.3f, 0.0f));
	const ContactInputs inputs{grid.Positions, normals, grid.Positions, {}, {}};
	ContactState state;
	ContactResult result;
	for (int frame = 0; frame < 200; ++frame)
		SolveSkinContact(topology, settings, std::vector<Contactor>{box}, {}, inputs, 1.0f, state, result);
	// The centre is pressed 0.2 deep with 0.1 of give: half of it is hard.
	const size_t centre = 10 * 21 + 10;
	CHECK(result.Pressure[centre] == Approx(0.5f).margin(1e-3));
	CHECK(result.Memory[centre] == Approx(0.5f).margin(0.01));
	const float held = result.Memory[centre];
	for (int frame = 0; frame < 40; ++frame)
		SolveSkinContact(topology, settings, {}, {}, inputs, 0.5f, state, result);
	CHECK(result.Memory[centre] == Approx(held * std::exp(-1.0f)).epsilon(0.05));
}

TEST_CASE("Two crossing capsules with SelfContact meet on their midplane", "[meshdeform][contact]") {
	const float spacing = 0.1f;
	Mesh lower = Capsule(0.5f, 1.0f, spacing);
	Mesh both;
	std::vector<uint32_t> region;
	for (int side = 0; side < 2; ++side) {
		const auto base = uint32_t(both.Positions.size());
		for (const glm::vec3 &p : lower.Positions) {
			// Along X; the upper one 0.8 above, so they overlap by 0.2.
			both.Positions.emplace_back(p.y, p.x + (side ? 0.8f : 0.0f), p.z);
			region.push_back(uint32_t(side));
		}
		for (const uint32_t index : lower.Triangles)
			both.Triangles.push_back(base + index);
		// The swizzle mirrors the winding; flip it back to face outward.
		for (size_t t = both.Triangles.size() - lower.Triangles.size(); t < both.Triangles.size(); t += 3)
			std::swap(both.Triangles[t + 1], both.Triangles[t + 2]);
	}
	const Topology topology = BuildTopology(both.Positions, {}, both.Triangles);
	std::vector<glm::vec3> normals;
	std::vector<glm::vec4> tangents;
	RebuildNormals(topology, both.Positions, {}, normals, tangents);
	SkinContact settings;
	settings.SelfContact = true;
	settings.Recovery = 0.0f;
	settings.Bulge = 0.0f;
	ContactState state;
	ContactResult result;
	SolveSkinContact(
		topology, settings, {}, {}, {both.Positions, normals, both.Positions, {}, region}, 0.0f, state, result
	);
	size_t moved = 0;
	for (size_t v = 0; v < both.Positions.size(); ++v) {
		const glm::vec3 &p = both.Positions[v];
		const bool insideOther = region[v] == 0 ? p.y > 0.8f - 0.5f + 1e-4f && std::abs(p.x) < 1.0f
												: p.y < 0.5f - 1e-4f && std::abs(p.x) < 1.0f;
		if (!insideOther) continue;
		++moved;
		CHECK(std::abs(result.Positions[v].y - 0.4f) < spacing);
	}
	CHECK(moved > 10);
}

TEST_CASE("A squashed strip folds above its base and a straight one stays flat", "[meshdeform][wrinkle]") {
	const Mesh strip = Grid(40, 10, 0.05f);
	const Topology coarse = BuildTopology(strip.Positions, {}, strip.Triangles);
	std::vector<glm::vec3> up(strip.Positions.size(), glm::vec3(0, 1, 0));
	const WrinkleTopology fine = BuildWrinkleTopology(coarse, strip.Positions, up, strip.UVs, 1);
	CHECK(fine.Rest.size() == size_t(81 * 21));
	const TensionRest frames = BuildTensionRest(coarse, strip.Positions, strip.UVs, {}, 1.0f);
	WrinkleMesh settings;
	settings.Radius = 0.06f;
	settings.Wavelength = 0.25f;
	settings.Iterations = 16;

	const auto solve = [&](float squash, WrinkleState &state, std::vector<glm::vec3> &out) {
		std::vector<glm::vec3> posed = strip.Positions;
		for (glm::vec3 &p : posed)
			p.x *= squash;
		std::vector<glm::vec4> tension;
		MeasureTension(coarse, frames, posed, {}, tension);
		SolveWrinkles(fine, settings, posed, up, tension, {}, state, out);
		return posed;
	};
	WrinkleState straightState;
	std::vector<glm::vec3> straight;
	solve(1.0f, straightState, straight);
	for (size_t v = 0; v < straight.size(); ++v)
		CHECK(glm::length(straight[v] - fine.Rest[v]) < 0.02f);

	WrinkleState state;
	std::vector<glm::vec3> folded;
	for (int frame = 0; frame < 4; ++frame)
		solve(0.75f, state, folded);
	float highest = 0.0f;
	for (const glm::vec3 &p : folded) {
		CHECK(p.y > -1e-5f);
		highest = std::max(highest, p.y);
	}
	CHECK(highest > 0.01f);

	// The same pose from the same history gives the same folds.
	WrinkleState again;
	std::vector<glm::vec3> repeat;
	for (int frame = 0; frame < 4; ++frame)
		solve(0.75f, again, repeat);
	for (size_t v = 0; v < folded.size(); ++v)
		CHECK(glm::length(folded[v] - repeat[v]) == 0.0f);
}

TEST_CASE("The wrinkle profile buckles with compression and has its derivative", "[meshdeform][wrinkle]") {
	const glm::vec2 axis(1.0f, 0.0f);
	CHECK(WrinkleHeight({0.3f, 0.1f}, axis, 0.0f, 0.2f, 1.5f, 0.0f) == 0.0f);
	float highest = 0.0f;
	for (float side = 0.0f; side < 2.0f; side += 0.05f)
		for (float x = 0.0f; x < 2.0f; x += 0.01f)
			highest = std::max(highest, WrinkleHeight({x, side}, axis, 0.2f, 0.2f, 1.5f, 3.0f));
	CHECK(highest <= 0.6f * 0.2f + 1e-6f);
	CHECK(highest > 0.0f);
	const float h = 1e-4f;
	for (float x = 0.05f; x < 1.0f; x += 0.137f) {
		const float numeric = (WrinkleHeight({x + h, 0.4f}, axis, 0.2f, 0.2f, 1.5f, 3.0f) -
							   WrinkleHeight({x - h, 0.4f}, axis, 0.2f, 0.2f, 1.5f, 3.0f)) /
							  (2.0f * h);
		CHECK(WrinkleSlope({x, 0.4f}, axis, 0.2f, 0.2f, 1.5f, 3.0f) == Approx(numeric).margin(0.02f));
	}
	CHECK(WrinkleWavelength(1.0f, 1.0f) == Approx(2.0f * PI));
}
