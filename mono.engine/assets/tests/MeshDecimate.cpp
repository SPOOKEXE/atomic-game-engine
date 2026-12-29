// Deterministic automatic LOD generation from valid mesh assets.

#include <engine/assets/Builtin.hpp>
#include <engine/assets/MeshDecimate.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <vector>

TEST_SUITE_ID("engine.assets.mesh-decimate")
TEST_DEPENDS("engine.assets.mesh")

namespace {
	engine::assets::MeshVertex At(float x, float y, float z) {
		engine::assets::MeshVertex vertex{};
		vertex.Position[0] = x;
		vertex.Position[1] = y;
		vertex.Position[2] = z;
		vertex.Normal[1] = 1.0f;
		vertex.TexCoord[0] = x;
		vertex.TexCoord[1] = z;
		return vertex;
	}

	engine::assets::MeshData QuadPair() {
		using engine::assets::Submesh;
		engine::assets::MeshData data;
		data.Vertices = {
			At(0.0f, 0.0f, 0.0f),
			At(1.0f, 0.0f, 0.0f),
			At(1.0f, 0.0f, 1.0f),
			At(0.0f, 0.0f, 1.0f),
		};
		data.Indices = {0, 1, 2, 0, 2, 3};
		data.Submeshes.push_back(Submesh{0, 6, "floor", "textures/floor"});
		data.ComputeBounds();
		return data;
	}

	engine::assets::MeshData Grid(size_t cells) {
		engine::assets::MeshData data;
		for (size_t row = 0; row <= cells; row++) {
			for (size_t column = 0; column <= cells; column++) {
				data.Vertices.push_back(At(static_cast<float>(column), 0.0f, static_cast<float>(row)));
			}
		}
		for (size_t row = 0; row < cells; row++) {
			for (size_t column = 0; column < cells; column++) {
				const uint32_t topLeft = static_cast<uint32_t>(row * (cells + 1) + column);
				const uint32_t topRight = topLeft + 1;
				const uint32_t bottomLeft = topLeft + static_cast<uint32_t>(cells + 1);
				const uint32_t bottomRight = bottomLeft + 1;
				data.Indices.insert(
					data.Indices.end(), {topLeft, topRight, bottomRight, topLeft, bottomRight, bottomLeft}
				);
			}
		}
		data.ComputeBounds();
		return data;
	}
}

TEST_CASE("mesh decimation is deterministic and keeps a valid material run", "[assets][mesh-decimate]") {
	using namespace engine::assets;
	const MeshData source = QuadPair();
	MeshData first;
	MeshData second;
	REQUIRE(DecimateMesh(source, 0.5f, first));
	REQUIRE(DecimateMesh(source, 0.5f, second));

	REQUIRE(first.IsValid());
	CHECK(first.Indices.size() == source.Indices.size());
	REQUIRE(first.Submeshes.size() == 1);
	CHECK(first.Submeshes[0].FirstIndex == 0);
	CHECK(first.Submeshes[0].IndexCount == first.Indices.size());
	CHECK(first.Submeshes[0].Material == source.Submeshes[0].Material);
	CHECK(first.Submeshes[0].Texture == source.Submeshes[0].Texture);
	CHECK(first.Minimum.Y == 0.0f);
	CHECK(first.Maximum.Y == 0.0f);
	CHECK(first.Indices == second.Indices);
	CHECK(first.Vertices.size() == second.Vertices.size());

	SECTION("skinning is never blended across different influences") {
		MeshData skinned = source;
		skinned.JointCount = 2;
		for (size_t index = 0; index < skinned.Vertices.size(); index++) {
			skinned.Vertices[index].Joints[0] = static_cast<uint16_t>(index % 2);
			skinned.Vertices[index].Weights[0] = 65535;
		}
		MeshData reduced;
		REQUIRE(DecimateMesh(skinned, 0.5f, reduced));
		for (const MeshVertex &vertex : reduced.Vertices) {
			CHECK(vertex.Weights[0] == 65535);
			CHECK(vertex.Joints[0] < reduced.JointCount);
		}
	}
}

TEST_CASE("a reduced mesh keeps its source's box, loose vertices included", "[assets][mesh-decimate]") {
	using namespace engine::assets;
	// Two vertices no triangle uses hold the box open, as an author pins a mesh
	// that moves inside its part.
	MeshData source = Grid(8);
	source.Vertices.push_back(At(-5.0f, -2.0f, -5.0f));
	source.Vertices.push_back(At(20.0f, 9.0f, 20.0f));
	source.ComputeBounds();
	for (const bool surface : {false, true}) {
		MeshData reduced;
		REQUIRE((surface ? ReduceMesh(source, 0.3f, reduced) : DecimateMesh(source, 0.3f, reduced)));
		CHECK(reduced.Indices.size() < source.Indices.size());
		CHECK(reduced.Minimum == source.Minimum);
		CHECK(reduced.Maximum == source.Maximum);
	}
}

TEST_CASE("an automatic mesh ladder publishes independent valid mesh data", "[assets][mesh-decimate]") {
	using namespace engine::assets;
	const MeshData source = QuadPair();
	std::array<MeshData, 3> ladder;
	const std::array ratios{0.5f, 0.25f, 0.125f};

	REQUIRE(BuildMeshLodLadder(source, ratios, ladder));
	for (const MeshData &level : ladder) {
		CHECK(level.IsValid());
		CHECK(level.Indices.size() == source.Indices.size());
		CHECK(level.Submeshes.size() == source.Submeshes.size());
		CHECK(level.Submeshes[0].Material == source.Submeshes[0].Material);
		CHECK(level.Submeshes[0].Texture == source.Submeshes[0].Texture);
	}

	std::array<MeshData, 2> wrongSize;
	CHECK_FALSE(BuildMeshLodLadder(source, ratios, wrongSize));
}

TEST_CASE(
	"mesh decimation refuses zero and retains one face for a tiny positive ratio", "[assets][mesh-decimate]"
) {
	using namespace engine::assets;
	const MeshData source = QuadPair();
	MeshData output;
	CHECK_FALSE(DecimateMesh(source, 0.0f, output));
	REQUIRE(DecimateMesh(source, 0.000001f, output));
	CHECK(output.IsValid());
	CHECK(output.Indices.size() == source.Indices.size());
}

TEST_CASE("a reduced mesh keeps its morph targets on the blended vertices", "[assets][mesh-decimate]") {
	engine::assets::MeshData source = Grid(8);
	// Each vertex rises by its own x, so a blend of positions and a blend of
	// deltas have to agree on every surviving vertex.
	engine::assets::MorphTarget &tilt = source.Morphs.emplace_back();
	tilt.Name = "tilt";
	tilt.DefaultWeight = 0.5f;
	for (uint32_t vertex = 0; vertex < source.Vertices.size(); vertex++)
		tilt.Deltas.push_back({vertex, {0.0f, source.Vertices[vertex].Position[0], 0.0f}, {}});

	engine::assets::MeshData reduced;
	REQUIRE(engine::assets::ReduceMesh(source, 0.25f, reduced));
	REQUIRE(reduced.Vertices.size() < source.Vertices.size());
	REQUIRE(reduced.Morphs.size() == 1);
	CHECK(reduced.Morphs[0].Name == "tilt");
	CHECK(reduced.Morphs[0].DefaultWeight == 0.5f);
	REQUIRE(reduced.Morphs[0].Deltas.size() == reduced.Vertices.size());
	for (const engine::assets::MorphDelta &delta : reduced.Morphs[0].Deltas)
		CHECK(std::abs(delta.Position[1] - reduced.Vertices[delta.Vertex].Position[0]) < 1e-4f);
}

TEST_CASE("mesh decimation cancellation does not publish partial output", "[assets][mesh-decimate]") {
	using namespace engine::assets;
	const MeshData source = Grid(24);
	MeshData output = QuadPair();
	const MeshData original = output;
	std::atomic_bool cancelled = true;

	CHECK_FALSE(DecimateMesh(source, 0.25f, output, MeshDecimationCancelToken(cancelled)));
	CHECK(output.Indices == original.Indices);
	CHECK(output.Vertices.size() == original.Vertices.size());
}

TEST_CASE(
	"mesh decimation handles a shared 1152-triangle grid deterministically", "[assets][mesh-decimate]"
) {
	using namespace engine::assets;
	const MeshData source = Grid(24);
	const std::array ratios{0.5f, 0.25f};
	std::array<MeshData, 2> first;
	std::array<MeshData, 2> second;

	REQUIRE(BuildMeshLodLadder(source, ratios, first));
	REQUIRE(BuildMeshLodLadder(source, ratios, second));
	for (size_t level = 0; level < first.size(); level++) {
		REQUIRE(first[level].IsValid());
		CHECK(first[level].Indices.size() == source.Indices.size() * ratios[level]);
		CHECK(first[level].Indices == second[level].Indices);
		REQUIRE(first[level].Vertices.size() == second[level].Vertices.size());
		for (size_t vertex = 0; vertex < first[level].Vertices.size(); vertex++) {
			const MeshVertex &left = first[level].Vertices[vertex];
			const MeshVertex &right = second[level].Vertices[vertex];
			CHECK(std::equal(std::begin(left.Position), std::end(left.Position), std::begin(right.Position)));
			CHECK(std::equal(std::begin(left.Normal), std::end(left.Normal), std::begin(right.Normal)));
			CHECK(std::equal(std::begin(left.TexCoord), std::end(left.TexCoord), std::begin(right.TexCoord)));
		}
	}
}

TEST_CASE("mesh decimation does not pull a topological seam apart", "[assets][mesh-decimate]") {
	using namespace engine::assets;
	const MeshData source = Grid(4);
	MeshData reduced;
	REQUIRE(DecimateMesh(source, 0.25f, reduced));
	REQUIRE(reduced.IsValid());
	CHECK(reduced.Indices.size() < source.Indices.size());

	for (const MeshVertex &sourceVertex : source.Vertices) {
		const float x = sourceVertex.Position[0];
		const float z = sourceVertex.Position[2];
		if (x != 0.0f && x != 4.0f && z != 0.0f && z != 4.0f) continue;
		CHECK(std::any_of(reduced.Vertices.begin(), reduced.Vertices.end(), [&](const MeshVertex &candidate) {
			return std::equal(
				std::begin(sourceVertex.Position),
				std::end(sourceVertex.Position),
				std::begin(candidate.Position)
			);
		}));
	}
}

TEST_CASE("the built-in sphere still reaches a coarse connected lod", "[assets][mesh-decimate]") {
	using namespace engine::assets;
	const MeshData source = MakeBuiltin(BuiltinMesh::Sphere);
	MeshData reduced;
	REQUIRE(DecimateMesh(source, 0.25f, reduced));
	REQUIRE(reduced.IsValid());
	CHECK(reduced.Indices.size() < source.Indices.size());
}

TEST_CASE("mesh decimation preserves partial material runs and uncovered faces", "[assets][mesh-decimate]") {
	using namespace engine::assets;
	MeshData source = QuadPair();
	source.Submeshes[0].IndexCount = 3;

	MeshData reduced;
	REQUIRE(DecimateMesh(source, 0.5f, reduced));
	REQUIRE(reduced.IsValid());
	REQUIRE(reduced.Submeshes.size() == 1);
	CHECK(reduced.Submeshes[0].FirstIndex == 0);
	CHECK(reduced.Submeshes[0].IndexCount == 3);
	CHECK(reduced.Submeshes[0].Material == "floor");
	CHECK(reduced.Indices.size() == 6);
}

TEST_CASE(
	"mesh decimation keeps isolated faces when no connected collapse is possible", "[assets][mesh-decimate]"
) {
	using namespace engine::assets;
	MeshData source;
	source.Vertices = {
		At(0.0f, 0.0f, 0.0f),
		At(0.1f, 0.0f, 0.0f),
		At(0.0f, 0.0f, 0.1f),
		At(2.0f, 0.0f, 0.0f),
		At(6.0f, 0.0f, 0.0f),
		At(2.0f, 0.0f, 4.0f),
	};
	source.Indices = {0, 1, 2, 3, 4, 5};
	source.ComputeBounds();

	MeshData reduced;
	REQUIRE(DecimateMesh(source, 0.5f, reduced));
	REQUIRE(reduced.IsValid());
	CHECK(reduced.Indices == source.Indices);
	CHECK(reduced.Vertices.size() == source.Vertices.size());
}

TEST_CASE(
	"surface reduction retains the face with the largest expected projected area", "[assets][mesh-decimate]"
) {
	using namespace engine::assets;
	MeshData source;
	source.Vertices = {
		At(0.0f, 0.0f, 0.0f),
		At(0.1f, 0.0f, 0.0f),
		At(0.0f, 0.0f, 0.1f),
		At(2.0f, 0.0f, 0.0f),
		At(6.0f, 0.0f, 0.0f),
		At(2.0f, 0.0f, 4.0f),
	};
	source.Indices = {0, 1, 2, 3, 4, 5};
	source.ComputeBounds();

	MeshData reduced;
	REQUIRE(ReduceMesh(source, 0.5f, reduced));
	REQUIRE(reduced.IsValid());
	CHECK(reduced.Indices == source.Indices);
	CHECK(reduced.Vertices.size() == source.Vertices.size());

	std::array<MeshData, 1> ladder;
	REQUIRE(BuildReducedMeshLodLadder(source, std::array{0.5f}, ladder));
	CHECK(ladder[0].Indices == reduced.Indices);
}

namespace {
	// `Grid(cells)` cut down its middle column into two UV islands: every
	// vertex on that column is duplicated, and the right half's faces use the
	// duplicates. Returns the welds naming each duplicate's original.
	std::vector<uint32_t> SplitDownTheMiddle(engine::assets::MeshData &grid, size_t cells) {
		const size_t row = cells + 1;
		const size_t middle = cells / 2;
		std::vector<uint32_t> welds(grid.Vertices.size());
		for (uint32_t vertex = 0; vertex < welds.size(); vertex++)
			welds[vertex] = vertex;
		std::vector<uint32_t> twin(grid.Vertices.size(), std::numeric_limits<uint32_t>::max());
		for (size_t line = 0; line <= cells; line++) {
			const uint32_t original = static_cast<uint32_t>(line * row + middle);
			twin[original] = static_cast<uint32_t>(grid.Vertices.size());
			engine::assets::MeshVertex copy = grid.Vertices[original];
			copy.TexCoord[0] += 100.0f;
			grid.Vertices.push_back(copy);
			welds.push_back(original);
		}
		for (size_t index = 0; index < grid.Indices.size(); index += 3) {
			float centre = 0.0f;
			for (size_t corner = 0; corner < 3; corner++)
				centre += grid.Vertices[grid.Indices[index + corner]].Position[0];
			if (centre / 3.0f <= static_cast<float>(middle)) continue;
			for (size_t corner = 0; corner < 3; corner++) {
				uint32_t &vertex = grid.Indices[index + corner];
				if (twin[vertex] != std::numeric_limits<uint32_t>::max()) vertex = twin[vertex];
			}
		}
		return welds;
	}

	// Edges used by one face only, counted by position so a split seam whose
	// two sides line up does not count.
	size_t OpenEdges(const engine::assets::MeshData &mesh) {
		const auto key = [&](uint32_t vertex) {
			const float *at = mesh.Vertices[vertex].Position;
			return std::array<int, 3>{
				int(std::lround(at[0] * 1000)), int(std::lround(at[1] * 1000)), int(std::lround(at[2] * 1000))
			};
		};
		std::map<std::pair<std::array<int, 3>, std::array<int, 3>>, size_t> uses;
		for (size_t index = 0; index < mesh.Indices.size(); index += 3)
			for (size_t corner = 0; corner < 3; corner++) {
				auto a = key(mesh.Indices[index + corner]);
				auto b = key(mesh.Indices[index + (corner + 1) % 3]);
				if (b < a) std::swap(a, b);
				uses[{a, b}]++;
			}
		return static_cast<size_t>(std::count_if(uses.begin(), uses.end(), [](const auto &entry) {
			return entry.second == 1;
		}));
	}
}

TEST_CASE("welded seam duplicates collapse together and keep the seam closed", "[assets][mesh-decimate]") {
	using namespace engine::assets;
	constexpr size_t cells = 8;
	MeshData source = Grid(cells);
	const size_t outline = OpenEdges(source);
	const std::vector<uint32_t> welds = SplitDownTheMiddle(source, cells);
	REQUIRE(source.IsValid());
	REQUIRE(OpenEdges(source) == outline);

	MeshData pinned;
	REQUIRE(DecimateMesh(source, 0.25f, pinned));
	MeshData welded;
	MeshVertexSources sources;
	REQUIRE(ReduceMesh(source, 0.25f, welded, MeshReduction::Decimation, {}, {welds, &sources}));

	// The seam no longer pins its column, so the welded result goes further,
	// and no edge along it opened.
	CHECK(welded.Indices.size() < pinned.Indices.size());
	CHECK(OpenEdges(welded) <= outline);

	// Every output vertex is exactly its blend of source vertices.
	REQUIRE(sources.Count() == welded.Vertices.size());
	for (size_t vertex = 0; vertex < welded.Vertices.size(); vertex++) {
		float position[3]{};
		float weight = 0.0f;
		for (uint32_t at = sources.Offsets[vertex]; at < sources.Offsets[vertex + 1]; at++) {
			weight += sources.Weights[at];
			for (size_t axis = 0; axis < 3; axis++)
				position[axis] += source.Vertices[sources.Vertices[at]].Position[axis] * sources.Weights[at];
		}
		CHECK(weight == Catch::Approx(1.0f));
		for (size_t axis = 0; axis < 3; axis++)
			CHECK(position[axis] == Catch::Approx(welded.Vertices[vertex].Position[axis]).margin(1e-5));
	}

	// A weld list that does not match the vertices is refused.
	const std::vector<uint32_t> shorter(welds.begin(), welds.end() - 1);
	MeshData refused;
	CHECK_FALSE(ReduceMesh(source, 0.25f, refused, MeshReduction::Decimation, {}, {shorter, nullptr}));
}

TEST_CASE("a painted mesh is reduced as one surface and keeps its paint", "[assets][mesh-decimate]") {
	using engine::assets::MeshData;
	constexpr size_t CELLS = 16;
	// Each triangle has a submesh of its own, as a smooth gradient gives an editable mesh.
	const auto painted = [](auto &&colourOf) {
		MeshData mesh = Grid(CELLS);
		for (const auto &vertex : mesh.Vertices)
			mesh.Attributes[MeshData::PAINT].push_back(colourOf(vertex.Position[0] / float(CELLS)));
		for (uint32_t first = 0; first < mesh.Indices.size(); first += 3) {
			mesh.Submeshes.push_back({first, 3, "", ""});
			mesh.Submeshes.back().BaseColour[0] = float(first) / float(mesh.Indices.size());
		}
		return mesh;
	};
	using Colour = std::array<float, 4>;

	const MeshData gradient = painted([](float along) { return Colour{along, 0.0f, 0.0f, 1.0f}; });
	MeshData unpainted = gradient;
	unpainted.Attributes[MeshData::PAINT].clear();
	MeshData kept, reduced;
	REQUIRE(engine::assets::ReduceMesh(unpainted, 0.5f, kept));
	CHECK(kept.Indices.size() == gradient.Indices.size());
	REQUIRE(engine::assets::ReduceMesh(gradient, 0.5f, reduced));
	CHECK(reduced.Indices.size() <= gradient.Indices.size() * 6 / 10);
	const auto &paint = reduced.Attributes[MeshData::PAINT];
	REQUIRE(paint.size() == reduced.Vertices.size());
	size_t wrong = 0;
	// A blend of vertices has the blend of their colours, and this colour is a line.
	for (size_t vertex = 0; vertex < paint.size(); vertex++)
		wrong += std::abs(paint[vertex][0] - reduced.Vertices[vertex].Position[0] / float(CELLS)) > 1e-3f ||
				 std::abs(paint[vertex][3] - 1.0f) > 1e-3f;
	CHECK(wrong == 0);
	// The triangles that are left are still found by their submeshes.
	size_t covered = 0;
	for (const auto &submesh : reduced.Submeshes)
		covered += submesh.IndexCount;
	CHECK(covered == reduced.Indices.size());

	// Where one colour stops at once the edge stays, and only what is on its sides goes.
	const MeshData striped =
		painted([](float along) { return along < 0.5f ? Colour{1, 0, 0, 1} : Colour{0, 0, 1, 1}; });
	REQUIRE(engine::assets::ReduceMesh(striped, 0.5f, reduced));
	CHECK(reduced.Indices.size() < striped.Indices.size() * 8 / 10);
	size_t mixed = 0;
	for (const auto &colour : reduced.Attributes[MeshData::PAINT])
		mixed += std::abs(colour[0] - 1.0f) > 1e-3f && std::abs(colour[2] - 1.0f) > 1e-3f;
	CHECK(mixed == 0);
}
