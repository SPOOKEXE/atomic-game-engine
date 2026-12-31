// Device-free checks for the mesh table's host side.
//
// `Add` accumulates on the host and hands out ranges into the shared buffers;
// `Flush` sends what is new. Whether the ranges are right and whether a flush
// is a delta are both decidable with no device at all.
//
// What genuinely needs a device - that the bytes land where the ranges say - is
// checked by running the client, as `AGENTS.md` requires for `Renderer.hpp`.

#include <engine/assets/Builtin.hpp>
#include <engine/core/Name.hpp>
#include <engine/render/resources/MeshTable.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.meshtable")
TEST_DEPENDS("engine.assets.builtin")
TEST_DEPENDS("engine.core.name")

using Catch::Approx;
using engine::assets::BuiltinMesh;
using engine::assets::MakeBuiltin;
using engine::assets::MeshData;
using engine::core::Name;
using engine::render::MeshCopyStatus;
using engine::render::MeshEntry;
using engine::render::MeshTable;

namespace {
	engine::render::PackedMeshData PackedTriangle() {
		engine::render::PackedMeshData mesh;
		mesh.VertexCount = 3;
		mesh.Indices = {0, 1, 2};
		mesh.Minimum = {0, 0, 0};
		mesh.Maximum = {1, 1, 0};
		mesh.Vertices.resize(20);
		mesh.Streams = {
			engine::render::PackedMeshStream{0, 5, 9, 3, engine::render::PackedMeshFormat::Unsigned4, 0, 1},
			engine::render::PackedMeshStream{8, 5, 9, 3, engine::render::PackedMeshFormat::Unsigned4, 0, 1},
			engine::render::PackedMeshStream{16, 3, 6, 2, engine::render::PackedMeshFormat::Unsigned4, 0, 1},
		};
		return mesh;
	}
}

namespace {
	// A mesh with a box that is not the unit one, so `Extent` and `Centre` are
	// distinguishable from their defaults.
	MeshData Offset(const MeshData &source, float shift) {
		MeshData moved = source;
		for (engine::assets::MeshVertex &vertex : moved.Vertices) {
			vertex.Position[0] += shift;
		}
		moved.ComputeBounds();
		return moved;
	}
}

TEST_CASE("adding meshes registers them on the host, one after another", "[render][meshtable]") {
	// **The property the whole batching argument rests on.** `Add` is host-only,
	// so a table with no device still answers `Has` and `Resolve`, and a burst of
	// arrivals is one pending delta rather than one flush per mesh. That pins
	// `Renderer::AddMesh` flushing per arrival, which re-sent the whole table
	// per mesh because a copy pass cannot write part of a cycled buffer.
	MeshTable table;
	const MeshData cube = MakeBuiltin(BuiltinMesh::Cube);
	const MeshData plane = MakeBuiltin(BuiltinMesh::Plane);
	const MeshData sphere = MakeBuiltin(BuiltinMesh::Sphere);

	// An empty name or an index past the vertices is refused and leaves nothing pending.
	CHECK_FALSE(table.Add(Name(), cube));
	MeshData broken = cube;
	broken.Indices.push_back(static_cast<uint32_t>(broken.Vertices.size() + 100));
	CHECK_FALSE(table.Add(Name("test.Broken"), broken));
	CHECK(table.Count() == 0);
	CHECK(table.PendingVertexCount() == 0);

	REQUIRE(table.Add(Name("test.Cube"), cube));
	REQUIRE(table.Add(Name("test.Plane"), plane));
	REQUIRE(table.Add(Name("test.Sphere"), sphere));
	CHECK(table.Has(Name("test.Cube")));
	CHECK(table.Count() == 3);
	CHECK(table.UploadCount() == 0);
	CHECK(
		table.PendingVertexCount() == cube.Vertices.size() + plane.Vertices.size() + sphere.Vertices.size()
	);
	CHECK(table.PendingIndexCount() == cube.Indices.size() + plane.Indices.size() + sphere.Indices.size());

	// `VertexOffset` is added to every index before it names a vertex, so the
	// second mesh's indices are the file's own and the offset moves them into
	// the shared buffer.
	const MeshEntry &first = table.Resolve(Name("test.Cube"));
	const MeshEntry &second = table.Resolve(Name("test.Plane"));
	CHECK(first.Whole.VertexOffset == 0);
	CHECK(first.Whole.FirstIndex == 0);
	CHECK(first.Whole.IndexCount == cube.Indices.size());
	CHECK(second.Whole.VertexOffset == static_cast<int32_t>(cube.Vertices.size()));
	CHECK(second.Whole.FirstIndex == static_cast<uint32_t>(cube.Indices.size()));
	CHECK(second.Whole.IndexCount == plane.Indices.size());
	REQUIRE(first.Clusters.size() == 1);
	CHECK(first.Clusters[0].Range.IndexCount == cube.Indices.size());
	CHECK(first.Clusters[0].SurfaceArea > 0.0f);
	CHECK(first.Clusters[0].Material == std::numeric_limits<uint32_t>::max());

	// `Resolve` is on the draw loop's hot path and never returns null, so an
	// unregistered name comes back as the default entry.
	CHECK_FALSE(table.Has(Name("test.Missing")));
	CHECK(table.Resolve(Name("test.Missing")).Whole.IndexCount == 0);
	CHECK_FALSE(table.Has(Name()));
	CHECK(table.Resolve(Name()).Whole.IndexCount == 0);

	// **What turns `MeshPart.Size` into a size rather than a multiplier.** The
	// renderer scales by `HalfExtent / Extent`, so a model authored off-centre
	// brings its own centre with it.
	const MeshData shifted = Offset(cube, 10.0f);
	REQUIRE(table.Add(Name("test.Shifted"), shifted));
	const MeshEntry &entry = table.Resolve(Name("test.Shifted"));
	CHECK(entry.Centre.X == Approx((shifted.Minimum.X + shifted.Maximum.X) * 0.5f));
	CHECK(entry.Extent.X == Approx((shifted.Maximum.X - shifted.Minimum.X) * 0.5f));
	CHECK(entry.Extent.Y == Approx((shifted.Maximum.Y - shifted.Minimum.Y) * 0.5f));
}
TEST_CASE(
	"packed mesh bytes stay compact through host residency and upload planning", "[render][meshtable]"
) {
	MeshTable table;
	const auto packed = PackedTriangle();
	REQUIRE(packed.IsValid());
	REQUIRE(table.AddPacked(Name("test.Packed"), packed));
	CHECK(table.PendingVertexCount() == 0);
	CHECK(table.PendingPackedByteCount() == packed.Vertices.size());
	CHECK(table.HostPackedByteCount() == packed.Vertices.size());
	CHECK(table.HostPackedByteCount() < packed.VertexCount * sizeof(engine::assets::MeshVertex));
	CHECK(table.PackedResidentBytes() == 0);
	CHECK(table.UploadedPackedBytes() == 0);
	const MeshEntry &entry = table.Resolve(Name("test.Packed"));
	CHECK(entry.Packed);
	CHECK(entry.Whole.VertexOffset == 0);
	CHECK(entry.PackedStreams[1].ByteOffset == 8);
}

TEST_CASE("mesh owners isolate replacement and defer retired range reuse", "[render][meshtable]") {
	MeshTable table;
	const Name asset("owner-test.mesh"), firstOwner("owner-test.first"), secondOwner("owner-test.second");
	const MeshData cube = MakeBuiltin(BuiltinMesh::Cube);
	REQUIRE(table.Add(asset, cube));
	REQUIRE(table.Add(asset, Offset(cube, 2), firstOwner));
	REQUIRE(table.Add(asset, Offset(cube, 4), secondOwner));
	CHECK(table.Count() == 3);
	CHECK(table.Resolve(asset).Centre.X == Approx(0));
	CHECK(table.Resolve(asset, firstOwner).Centre.X == Approx(2));
	CHECK(table.Resolve(asset, secondOwner).Centre.X == Approx(4));
	CHECK_FALSE(table.Has(asset, Name("owner-test.absent")));
	CHECK(&table.Resolve(asset, Name("owner-test.absent")) == &table.Resolve(Name()));
	CHECK_FALSE(table.Add(asset, MeshData{}, firstOwner));
	CHECK(table.Resolve(asset, firstOwner).Centre.X == Approx(2));
	REQUIRE(table.Add(asset, Offset(cube, 6), firstOwner));
	CHECK(table.Count() == 3);
	CHECK(table.Resolve(asset, firstOwner).Centre.X == Approx(6));
	CHECK(table.Resolve(asset, secondOwner).Centre.X == Approx(4));
	CHECK(table.Resolve(asset).Centre.X == Approx(0));
	CHECK(table.DropOwner(Name()) == 0);
	CHECK(table.DropOwner(firstOwner) == 1);
	CHECK(table.DropOwner(firstOwner) == 0);
	CHECK_FALSE(table.Has(asset, firstOwner));
	CHECK(table.Has(asset, secondOwner));
	CHECK(table.Has(asset));
	CHECK(table.FreeVertexCount() == 2 * cube.Vertices.size());
	CHECK(table.FreeIndexCount() == 2 * cube.Indices.size());

	const size_t before = table.HostVertexCount();
	REQUIRE(table.Add(asset, Offset(cube, 8), firstOwner));
	CHECK(table.HostVertexCount() == before + cube.Vertices.size());
	for (size_t frame = 0; frame < MeshTable::DEFERRED_FRAMES; ++frame)
		table.Flush();
	const size_t aged = table.HostVertexCount();
	REQUIRE(table.Add(Name("owner-test.next"), Offset(cube, 10), firstOwner));
	CHECK(table.HostVertexCount() == aged);
	CHECK(table.Resolve(asset, secondOwner).Centre.X == Approx(4));
	CHECK(table.DropOwner(firstOwner) == 2);
	table.Shutdown();
	CHECK(table.Count() == 0);
}

TEST_CASE("resident mesh copies keep geometry, material runs and content owners", "[render][meshtable]") {
	MeshTable table;
	const Name asset("export.mesh"), firstOwner("export.first"), secondOwner("export.second");
	MeshData first = MakeBuiltin(BuiltinMesh::Cube);
	engine::assets::Submesh run;
	run.FirstIndex = 0;
	run.IndexCount = 6;
	run.Texture = "export/sheet.atex";
	run.BaseColour[0] = 0.25f;
	run.BaseColour[3] = 0.75f;
	first.Submeshes.push_back(run);
	REQUIRE(table.Add(asset, first, firstOwner));
	const MeshData second = Offset(first, 3.0f);
	REQUIRE(table.Add(asset, second, secondOwner));

	MeshData copied;
	REQUIRE(
		table.Copy(asset, copied, first.Vertices.size(), first.Indices.size(), firstOwner) ==
		MeshCopyStatus::Copied
	);
	CHECK(copied.Vertices[0].Position[0] == first.Vertices[0].Position[0]);
	CHECK(copied.Indices == first.Indices);
	REQUIRE(copied.Submeshes.size() == 1);
	CHECK(copied.Submeshes[0].FirstIndex == 0);
	CHECK(copied.Submeshes[0].IndexCount == 6);
	CHECK(copied.Submeshes[0].Texture == "export/sheet.atex");
	CHECK(copied.Submeshes[0].BaseColour[0] == 0.25f);
	CHECK(copied.Submeshes[0].BaseColour[3] == 0.75f);
	CHECK(
		table.Copy(asset, copied, first.Vertices.size() - 1, first.Indices.size(), firstOwner) ==
		MeshCopyStatus::OverLimit
	);
	CHECK(
		table.Copy(asset, copied, first.Vertices.size(), first.Indices.size(), Name("absent")) ==
		MeshCopyStatus::Missing
	);
	CHECK(copied.Indices == first.Indices);
	REQUIRE(
		table.Copy(asset, copied, second.Vertices.size(), second.Indices.size(), secondOwner) ==
		MeshCopyStatus::Copied
	);
	CHECK(copied.Vertices[0].Position[0] == second.Vertices[0].Position[0]);
	const auto packed = PackedTriangle();
	REQUIRE(table.AddPacked(Name("export.packed"), packed, firstOwner));
	CHECK(table.Copy(Name("export.packed"), copied, 3, 3, firstOwner) == MeshCopyStatus::Packed);
}

TEST_CASE("a replaced run is handed back once no frame can still read it", "[render][meshtable]") {
	// A table that appended every replacement and reclaimed nothing would walk
	// an `EditableMesh` a script rewrites each frame towards `MAXIMUM_VERTICES`
	// until it was refused and silently stopped following its own instance.
	MeshTable table;
	const MeshData cube = MakeBuiltin(BuiltinMesh::Cube);

	REQUIRE(table.Add(Name("test.Cube"), Offset(cube, 1.0f)));
	const int32_t first = table.Resolve(Name("test.Cube")).Whole.VertexOffset;

	// The second write appends: the run it just replaced was freed this instant
	// and a frame in flight may still be drawing from it. It never touches a
	// byte the device already has, so everything below the upload mark stays
	// byte-identical and the entry repoints.
	REQUIRE(table.Add(Name("test.Cube"), Offset(cube, 2.0f)));
	const int32_t second = table.Resolve(Name("test.Cube")).Whole.VertexOffset;
	CHECK(second != first);
	CHECK(table.Count() == 1);
	CHECK(table.PendingVertexCount() == cube.Vertices.size() * 2);
	CHECK(table.FreeVertexCount() == cube.Vertices.size());

	// Three flushes is `MeshTable::DEFERRED_FRAMES`, which is the most frames
	// this engine allows in flight - so the first run is now provably nobody's.
	for (size_t frame = 0; frame < MeshTable::DEFERRED_FRAMES; frame++) {
		table.Flush();
	}

	REQUIRE(table.Add(Name("test.Cube"), Offset(cube, 3.0f)));
	CHECK(table.Resolve(Name("test.Cube")).Whole.VertexOffset == first);

	// The table is exactly two runs wide and stays there however long this goes
	// on, which is the property that matters: bounded, not merely slower.
	CHECK(table.PendingVertexCount() <= cube.Vertices.size() * 2);
	CHECK(table.FreeVertexCount() == cube.Vertices.size());
}

TEST_CASE("a run freed this frame is not handed out again", "[render][meshtable]") {
	// The half of the rule that keeps the picture correct. Reusing storage a
	// frame in flight is reading is a mesh tearing into another mesh, and it
	// would only show on the machines whose driver runs furthest ahead.
	MeshTable table;
	const MeshData cube = MakeBuiltin(BuiltinMesh::Cube);

	REQUIRE(table.Add(Name("test.Cube"), Offset(cube, 4.0f)));
	const int32_t first = table.Resolve(Name("test.Cube")).Whole.VertexOffset;

	// Two more writes with no flush between them. Both free a run and neither
	// may take one back.
	REQUIRE(table.Add(Name("test.Cube"), Offset(cube, 5.0f)));
	const int32_t second = table.Resolve(Name("test.Cube")).Whole.VertexOffset;
	REQUIRE(table.Add(Name("test.Cube"), Offset(cube, 6.0f)));
	const int32_t third = table.Resolve(Name("test.Cube")).Whole.VertexOffset;

	CHECK(second != first);
	CHECK(third != first);
	CHECK(third != second);

	// One flush short of the rule still refuses.
	for (size_t frame = 0; frame + 1 < MeshTable::DEFERRED_FRAMES; frame++) {
		table.Flush();
	}
	REQUIRE(table.Add(Name("test.Cube"), Offset(cube, 7.0f)));
	CHECK(table.Resolve(Name("test.Cube")).Whole.VertexOffset != first);
}

TEST_CASE("runs freed beside each other become one run", "[render][meshtable]") {
	// **Without this a mesh that shrinks and grows fragments its own hole into
	// rubble.** Two eight-vertex runs side by side are unusable for a sixteen
	// vertex mesh unless they are noticed to be adjacent.
	MeshTable table;
	const MeshData cube = MakeBuiltin(BuiltinMesh::Cube);
	const MeshData plane = MakeBuiltin(BuiltinMesh::Plane);

	// Two meshes, adjacent by construction: nothing has been freed yet, so the
	// second lands immediately after the first.
	REQUIRE(table.Add(Name("test.A"), cube));
	REQUIRE(table.Add(Name("test.B"), Offset(cube, 1.0f)));
	const int32_t base = table.Resolve(Name("test.A")).Whole.VertexOffset;
	REQUIRE(
		table.Resolve(Name("test.B")).Whole.VertexOffset == base + static_cast<int32_t>(cube.Vertices.size())
	);

	// Replace both, which frees the two runs beside each other.
	REQUIRE(table.Add(Name("test.A"), plane));
	REQUIRE(table.Add(Name("test.B"), Offset(plane, 1.0f)));
	CHECK(table.FreeVertexCount() == cube.Vertices.size() * 2);

	for (size_t frame = 0; frame < MeshTable::DEFERRED_FRAMES; frame++) {
		table.Flush();
	}

	// A mesh needing more than either run alone, which only fits if the two were
	// merged. It lands at the first of them.
	MeshData wide = cube;
	wide.Vertices.insert(wide.Vertices.end(), cube.Vertices.begin(), cube.Vertices.end());
	for (const uint32_t index : cube.Indices) {
		wide.Indices.push_back(index + static_cast<uint32_t>(cube.Vertices.size()));
	}
	wide.ComputeBounds();
	REQUIRE(wide.Vertices.size() == cube.Vertices.size() * 2);

	REQUIRE(table.Add(Name("test.Wide"), wide));
	CHECK(table.Resolve(Name("test.Wide")).Whole.VertexOffset == base);
	CHECK(table.FreeVertexCount() == 0);
}

TEST_CASE("a mesh rewritten forever stops growing the table", "[render][meshtable]") {
	// Eight million vertices is about four thousand rewrites of a modest chunk,
	// so without reclamation a sculpting tool or a voxel terrain would reach
	// "mesh table: full, refusing" inside a minute.
	//
	// The bound is `DEFERRED_FRAMES + 1` copies: one live, and the runs freed on
	// each of the frames that may still be reading them.
	MeshTable table;
	const MeshData cube = MakeBuiltin(BuiltinMesh::Cube);

	for (int frame = 0; frame < 200; frame++) {
		REQUIRE(table.Add(Name("test.Cube"), Offset(cube, static_cast<float>(frame))));
		table.Flush();
	}

	CHECK(table.Count() == 1);
	CHECK(table.HostVertexCount() <= cube.Vertices.size() * (MeshTable::DEFERRED_FRAMES + 1));
	CHECK(table.HostIndexCount() <= cube.Indices.size() * (MeshTable::DEFERRED_FRAMES + 1));

	// And the mesh still resolves to a run inside what the table holds, rather
	// than to a stale range reclamation moved out from under it.
	const MeshEntry &entry = table.Resolve(Name("test.Cube"));
	CHECK(entry.VertexCount == cube.Vertices.size());
	CHECK(static_cast<size_t>(entry.Whole.VertexOffset) + entry.VertexCount <= table.HostVertexCount());
}

TEST_CASE("meshes of many sizes that come and go stop growing the table", "[render][meshtable]") {
	// Ground that is dug into: no chunk is as large as the one it follows, so what one
	// leaves is of use only joined with what its neighbours left.
	MeshTable table;
	const MeshData cube = MakeBuiltin(BuiltinMesh::Cube);
	const size_t step = cube.Vertices.size();
	constexpr size_t KEPT = 60;
	uint32_t luck = 7;
	size_t most = 0, half = 0;
	std::vector<std::pair<Name, size_t>> held;
	size_t live = 0;
	for (size_t made = 0; made < 6000; ++made) {
		luck = luck * 1664525u + 1013904223u;
		const size_t copies = 4 + (luck >> 16) % 29;
		MeshData mesh;
		for (size_t copy = 0; copy < copies; ++copy) {
			for (const uint32_t index : cube.Indices)
				mesh.Indices.push_back(index + uint32_t(mesh.Vertices.size()));
			mesh.Vertices.insert(mesh.Vertices.end(), cube.Vertices.begin(), cube.Vertices.end());
		}
		mesh.ComputeBounds();
		held.emplace_back(Name("test.Dug" + std::to_string(made)), copies * step);
		REQUIRE(table.Add(held.back().first, mesh));
		live += copies * step;
		if (held.size() > KEPT) {
			// Any of them, as somebody turns about.
			const size_t gone = (luck >> 8) % held.size();
			REQUIRE(table.Drop(held[gone].first, {}));
			live -= held[gone].second;
			held.erase(held.begin() + ptrdiff_t(gone));
		}
		most = std::max(most, live);
		table.Flush();
		if (made == 3000) half = table.HostVertexCount();
	}
	INFO(
		"at most " << most << " in use, " << half << " held half way, " << table.HostVertexCount() << " last"
	);
	CHECK(table.HostVertexCount() < most * 3 / 2);
	CHECK(table.HostVertexCount() <= half * 11 / 10);
}

TEST_CASE("only meshes with shader channels enter the attribute table", "[render][meshtable]") {
	MeshTable table;
	REQUIRE(table.Add(Name("plain"), MakeBuiltin(BuiltinMesh::Cube)));
	MeshData carrying = MakeBuiltin(BuiltinMesh::Cube);
	carrying.Attributes[1].assign(carrying.Vertices.size(), {1, 2, 3, 4});
	REQUIRE(table.Add(Name("carrying"), carrying));

	const auto words = table.BuildAttributeWords();
	const MeshEntry &entry = table.Resolve(Name("carrying"));
	REQUIRE(words[0] == 1);
	REQUIRE(words[1] == 6);
	CHECK(words[2] == static_cast<uint32_t>(entry.Whole.VertexOffset));
	CHECK(words[3] == carrying.Vertices.size());
	CHECK(words[4] == 0);
	CHECK(words[5] == 0b10);
	// Vertex 0, channel 1. A channel the mesh lacks takes no room.
	CHECK(std::bit_cast<float>(words[6]) == 1.0f);
	CHECK(std::bit_cast<float>(words[6 + 3]) == 4.0f);
	CHECK(words.size() == 6 + carrying.Vertices.size() * 4);
	CHECK(table.PendingAttributeRecordCount() == carrying.Vertices.size());
	CHECK_FALSE(table.ChannelOf(entry, 0));
	CHECK_FALSE(table.ChannelOf(table.Resolve(Name("plain")), 1));

	// Two that are not beside each other lie together, vertex by vertex.
	MeshData pair = MakeBuiltin(BuiltinMesh::Cube);
	for (size_t vertex = 0; vertex < pair.Vertices.size(); vertex++) {
		pair.Attributes[0].push_back({float(vertex), 0, 0, 1});
		pair.Attributes[3].push_back({float(vertex), 0, 0, 2});
	}
	REQUIRE(table.Add(Name("pair"), pair));
	const MeshEntry both = table.Resolve(Name("pair"));
	CHECK(both.AttributeMask == 0b1001);
	CHECK(table.ResidentAttributeFloats() == carrying.Vertices.size() * 4 + pair.Vertices.size() * 8);
	const std::array<float, 4> last{9, 9, 9, 9};
	engine::render::MeshVertexPatch patch;
	patch.First = 5;
	patch.Count = 1;
	patch.Attributes[3] = last;
	REQUIRE(table.Patch(Name("pair"), patch));
	const auto nought = table.ChannelOf(both, 0), three = table.ChannelOf(both, 3);
	REQUIRE(nought.Count == pair.Vertices.size());
	for (size_t vertex = 0; vertex < pair.Vertices.size(); vertex++) {
		CHECK(nought[vertex][0] == float(vertex));
		CHECK(nought[vertex][3] == 1.0f);
		CHECK(three[vertex][0] == (vertex == 5 ? 9.0f : float(vertex)));
		CHECK(three[vertex][3] == (vertex == 5 ? 9.0f : 2.0f));
	}
	REQUIRE(table.Drop(Name("pair"), {}));

	MeshData bad = carrying;
	bad.Attributes[1].pop_back();
	CHECK_FALSE(table.Add(Name("bad"), bad));
	REQUIRE(table.Drop(Name("carrying"), {}));
	CHECK(table.BuildAttributeWords()[0] == 0);
}

TEST_CASE("channel records are reused once no frame can still read them", "[render][meshtable]") {
	MeshTable table;
	MeshData carrying = MakeBuiltin(BuiltinMesh::Cube);
	carrying.Attributes[0].assign(carrying.Vertices.size(), {1, 2, 3, 4});
	REQUIRE(table.Add(Name("carrying"), carrying));
	const uint32_t first = table.Resolve(Name("carrying")).AttributeFirst;
	carrying.Attributes[0].assign(carrying.Vertices.size(), {4, 3, 2, 1});
	REQUIRE(table.Add(Name("carrying"), carrying));
	CHECK(table.Resolve(Name("carrying")).AttributeFirst != first);
	for (size_t frame = 0; frame < MeshTable::DEFERRED_FRAMES; frame++)
		table.Flush();

	// The reused run holds the new channel where the old one was.
	MeshData other = MakeBuiltin(BuiltinMesh::Cube);
	other.Attributes[1].assign(other.Vertices.size(), {5, 6, 7, 8});
	REQUIRE(table.Add(Name("carrying"), other));
	const MeshEntry &entry = table.Resolve(Name("carrying"));
	CHECK(entry.AttributeFirst == first);
	const auto values = table.ChannelOf(entry, 1);
	REQUIRE(values.Count == other.Vertices.size());
	CHECK_FALSE(table.ChannelOf(entry, 0));
	CHECK(values[0][0] == 5.0f);
}

TEST_CASE("a vertex patch rewrites resident vertices in place and follows bounds", "[render][meshtable]") {
	MeshTable table;
	MeshData mesh = MakeBuiltin(BuiltinMesh::Cube);
	mesh.Attributes[1].assign(mesh.Vertices.size(), {1, 2, 3, 4});
	const Name name("test.Patched");
	REQUIRE(table.Add(name, mesh));
	REQUIRE(table.Add(Name("test.Neighbour"), MakeBuiltin(BuiltinMesh::Cube)));
	const MeshEntry before = table.Resolve(name);
	const size_t host = table.HostVertexCount();
	const size_t pendingIndices = table.PendingIndexCount();

	// Two vertices pushed far out along +X widen the box and the clusters.
	const std::array<float, 6> positions{10, 0, 0, 10, 0, 0};
	const std::array<float, 8> channel{5, 6, 7, 8, 5, 6, 7, 8};
	engine::render::MeshVertexPatch patch;
	patch.First = 2;
	patch.Count = 2;
	patch.Positions = positions;
	patch.Attributes[1] = channel;
	REQUIRE(table.Patch(name, patch));
	const MeshEntry &after = table.Resolve(name);
	CHECK(after.Whole.VertexOffset == before.Whole.VertexOffset);
	CHECK(after.Whole.FirstIndex == before.Whole.FirstIndex);
	CHECK(table.HostVertexCount() == host);
	CHECK(table.PendingIndexCount() == pendingIndices);
	CHECK(after.Revision > before.Revision);
	CHECK(after.Extent.X > before.Extent.X);
	// The clusters follow once somebody is to read them.
	table.BoundClusters(after);
	CHECK(after.Clusters[0].Extent.X > before.Clusters[0].Extent.X);
	CHECK(table.ChannelOf(after, 1)[2][0] == 5.0f);
	CHECK(table.ChannelOf(after, 1)[1][0] == 1.0f);

	MeshData copied;
	REQUIRE(table.Copy(name, copied, 1024, 1024) == MeshCopyStatus::Copied);
	CHECK(copied.Vertices[2].Position[0] == 10.0f);
	CHECK(copied.Vertices[1].Position[0] == mesh.Vertices[1].Position[0]);
	CHECK(copied.Vertices[2].Normal[0] == mesh.Vertices[2].Normal[0]);

	// Wrong lengths, ranges, missing channels and packed entries are refused.
	patch.Attributes[1] = {};
	patch.Count = 1;
	CHECK_FALSE(table.Patch(name, patch));
	patch.Count = 2;
	patch.First = after.VertexCount - 1;
	CHECK_FALSE(table.Patch(name, patch));
	patch.First = 0;
	patch.Positions = {};
	patch.Attributes[0] = channel;
	CHECK_FALSE(table.Patch(name, patch));
	REQUIRE(table.AddPacked(Name("test.PackedPatch"), PackedTriangle()));
	patch.Attributes[0] = {};
	patch.Positions = positions;
	patch.Count = 2;
	CHECK_FALSE(table.Patch(Name("test.PackedPatch"), patch));
	CHECK_FALSE(table.Patch(Name("test.Missing"), patch));
}

TEST_CASE("a patched mesh is bounded exactly as the same mesh admitted fresh", "[render][meshtable]") {
	MeshTable table;
	const MeshData sphere = MakeBuiltin(BuiltinMesh::Sphere);
	const Name name("test.PatchedSphere");
	REQUIRE(table.Add(name, sphere));
	REQUIRE(table.Resolve(name).Clusters.size() > 1);

	// Every vertex moved unevenly, so each cluster's box and area change.
	MeshData moved = sphere;
	std::vector<float> positions;
	for (size_t vertex = 0; vertex < moved.Vertices.size(); vertex++) {
		float *position = moved.Vertices[vertex].Position;
		position[0] = position[0] * 1.5f + 0.25f;
		position[1] = position[1] * (1.0f + 0.01f * float(vertex % 7));
		position[2] -= 0.125f * float(vertex % 3);
		positions.insert(positions.end(), position, position + 3);
	}
	moved.ComputeBounds();
	engine::render::MeshVertexPatch patch;
	patch.First = 0;
	patch.Count = static_cast<uint32_t>(moved.Vertices.size());
	patch.Positions = positions;
	REQUIRE(table.Patch(name, patch));
	REQUIRE(table.Add(Name("test.FreshSphere"), moved));

	const MeshEntry &patched = table.Resolve(name);
	const MeshEntry &fresh = table.Resolve(Name("test.FreshSphere"));
	CHECK(patched.Centre == fresh.Centre);
	CHECK(patched.Extent == fresh.Extent);
	table.BoundClusters(patched);
	REQUIRE(patched.Clusters.size() == fresh.Clusters.size());
	for (size_t cluster = 0; cluster < patched.Clusters.size(); cluster++) {
		CHECK(patched.Clusters[cluster].Centre == fresh.Clusters[cluster].Centre);
		CHECK(patched.Clusters[cluster].Extent == fresh.Clusters[cluster].Extent);
		CHECK(patched.Clusters[cluster].SurfaceArea == fresh.Clusters[cluster].SurfaceArea);
	}
}

TEST_CASE("equal meshes of two worlds are held once until one is patched", "[render][meshtable]") {
	MeshTable table;
	const Name server("share.server"), client("share.client"), oak("share.oak"), birch("share.birch");
	MeshData mesh = MakeBuiltin(BuiltinMesh::Sphere);
	mesh.Attributes[2].assign(mesh.Vertices.size(), {1, 2, 3, 4});
	engine::assets::Submesh run;
	run.IndexCount = 6;
	run.Texture = "share/bark.atex";
	mesh.Submeshes.push_back(run);
	const size_t vertices = mesh.Vertices.size(), indices = mesh.Indices.size();
	REQUIRE(table.Add(oak, mesh, server));

	// The second world's mesh costs no room and nothing to send, and keeps its own name's
	// textures.
	MeshData twin = mesh;
	twin.Submeshes[0].Texture = "share/moss.atex";
	REQUIRE(table.Add(birch, twin, client));
	CHECK(table.Count() == 2);
	CHECK(table.HostVertexCount() == vertices);
	CHECK(table.HostIndexCount() == indices);
	CHECK(table.PendingVertexCount() == vertices);
	CHECK(table.PendingAttributeRecordCount() == vertices);
	CHECK(table.BuildAttributeWords()[0] == 1);
	const MeshEntry first = table.Resolve(oak, server), second = table.Resolve(birch, client);
	CHECK(first.Whole.VertexOffset == second.Whole.VertexOffset);
	CHECK(first.Whole.FirstIndex == second.Whole.FirstIndex);
	CHECK(first.Revision != second.Revision);
	CHECK(first.Textures[0] == Name("share/bark.atex"));
	CHECK(second.Textures[0] == Name("share/moss.atex"));

	// The panel's bytes count the shared run once, half for each.
	uint64_t held = 0;
	size_t named = 0;
	table.EachResident([&](Name name, uint64_t bytes) {
		held += bytes;
		named += name == oak || name == birch;
	});
	CHECK(named == 2);
	CHECK(
		held ==
		vertices * (sizeof(engine::assets::MeshVertex) + 4 * sizeof(float)) + indices * sizeof(uint32_t)
	);

	// One vertex, texture coordinate or channel value apart is another mesh.
	MeshData other = mesh;
	other.Vertices[1].TexCoord[0] += 0.5f;
	REQUIRE(table.Add(Name("share.other"), other, client));
	CHECK(table.HostVertexCount() == 2 * vertices);
	other = mesh;
	other.Attributes[2].back()[3] = 9;
	REQUIRE(table.Add(Name("share.other"), other, client));
	CHECK(table.HostVertexCount() == 3 * vertices);
	REQUIRE(table.Drop(Name("share.other"), client));

	// One world going leaves the run to the other: nothing is freed under it.
	const size_t freed = table.FreeVertexCount();
	REQUIRE(table.Add(Name("share.third"), mesh, server));
	CHECK(table.DropOwner(server) == 2);
	CHECK(table.FreeVertexCount() == freed);
	CHECK(table.Resolve(birch, client).Whole.VertexOffset == second.Whole.VertexOffset);

	// A patch moves its mesh to a run of its own, and the other keeps its bytes.
	REQUIRE(table.Add(oak, mesh, server));
	std::vector<float> moved(vertices * 3, 7.0f);
	engine::render::MeshVertexPatch patch;
	patch.Count = static_cast<uint32_t>(vertices);
	patch.Positions = moved;
	REQUIRE(table.Patch(oak, patch, server));
	const MeshEntry &patched = table.Resolve(oak, server), &kept = table.Resolve(birch, client);
	REQUIRE(patched.Whole.VertexOffset != kept.Whole.VertexOffset);
	CHECK(patched.Runs[0].FirstIndex == patched.Whole.FirstIndex);
	CHECK(patched.Runs[0].VertexOffset == patched.Whole.VertexOffset);
	REQUIRE_FALSE(patched.Clusters.empty());
	CHECK(patched.Clusters[0].Range.FirstIndex == patched.Whole.FirstIndex);
	CHECK(table.HostVerticesOf(patched)[3].Position[1] == 7.0f);
	CHECK(table.HostVerticesOf(kept)[3].Position[1] == mesh.Vertices[3].Position[1]);
	CHECK(table.HostIndicesOf(patched.Whole)[5] == mesh.Indices[5]);
	CHECK(table.ChannelOf(patched, 2)[0][3] == 4.0f);
	CHECK(table.BuildAttributeWords()[0] == 2);
	const int32_t at = patched.Whole.VertexOffset;
	REQUIRE(table.Patch(oak, patch, server));
	CHECK(table.Resolve(oak, server).Whole.VertexOffset == at);

	// With both gone every byte is free again.
	CHECK(table.DropOwner(server) == 1);
	CHECK(table.DropOwner(client) == 1);
	CHECK(table.FreeVertexCount() == table.HostVertexCount());
	CHECK(table.FreeIndexCount() == table.HostIndexCount());
	CHECK(table.BuildAttributeWords()[0] == 0);
}

TEST_CASE("many patches at once leave the table as the same ones in turn", "[render][meshtable]") {
	const Name owner("together.world"), gone("together.gone");
	MeshTable turns, together;
	MeshData mesh = MakeBuiltin(BuiltinMesh::Sphere);
	// As many as are written by several workers.
	std::vector<Name> names;
	for (size_t at = 0; at == 0 || at * mesh.Vertices.size() < 40'000; ++at)
		names.emplace_back("together." + std::to_string(at));
	REQUIRE(names.size() > 16);
	mesh.Attributes[1].assign(mesh.Vertices.size(), {1, 2, 3, 4});
	// All share one run to begin with, so each patch has to take its own.
	for (MeshTable *table : {&turns, &together})
		for (const Name &name : names)
			REQUIRE(table->Add(name, mesh, owner));

	const size_t vertices = mesh.Vertices.size();
	std::vector<std::vector<float>> values;
	std::vector<engine::render::MeshPatchOrder> orders;
	const auto order = [&](Name name, uint32_t first, float by) {
		engine::render::MeshPatchOrder one;
		one.Name = name;
		one.Patch.First = first;
		one.Patch.Count = static_cast<uint32_t>(vertices) - first;
		std::vector<float> &places = values.emplace_back(), &lights = values.emplace_back(),
						   &texels = values.emplace_back(), &channel = values.emplace_back();
		for (size_t at = first; at < vertices; ++at) {
			const auto &vertex = mesh.Vertices[at];
			for (int axis = 0; axis < 3; ++axis) {
				places.push_back(vertex.Position[axis] * by + 0.01f * float(at % 5));
				lights.push_back(-vertex.Normal[axis]);
			}
			texels.insert(texels.end(), {vertex.TexCoord[0] + by, vertex.TexCoord[1]});
			channel.insert(channel.end(), 4, by * float(at));
		}
		one.Patch.Positions = places;
		one.Patch.Normals = lights;
		one.Patch.TexCoords = texels;
		one.Patch.Attributes[1] = channel;
		orders.push_back(one);
	};
	values.reserve((names.size() + 3) * 4);
	for (size_t at = 0; at < names.size(); ++at)
		order(names[at], uint32_t(at), 1.5f + 0.1f * float(at));
	// One mesh twice, which the later one wins, and two that are refused.
	order(names[1], 7, 9.0f);
	order(gone, 0, 2.0f);
	order(names[2], 0, 2.0f);
	orders.back().Patch.Count += 1;

	size_t done = 0;
	std::vector<bool> answers;
	for (const auto &one : orders) {
		answers.push_back(turns.Patch(one.Name, one.Patch, owner));
		done += answers.back();
	}
	CHECK(done == names.size() + 1);
	CHECK(together.PatchAll(orders, owner) == done);
	for (size_t at = 0; at < orders.size(); ++at)
		CHECK(orders[at].Done == answers[at]);

	CHECK(together.PendingVertexCount() == turns.PendingVertexCount());
	CHECK(together.PendingAttributeRecordCount() == turns.PendingAttributeRecordCount());
	CHECK(together.BuildAttributeWords() == turns.BuildAttributeWords());
	for (const Name &name : names) {
		const MeshEntry &left = turns.Resolve(name, owner), &right = together.Resolve(name, owner);
		CHECK(left.Revision == right.Revision);
		CHECK(left.Whole.VertexOffset == right.Whole.VertexOffset);
		CHECK(left.Centre == right.Centre);
		CHECK(left.Extent == right.Extent);
		CHECK(left.UvDensity == right.UvDensity);
		turns.BoundClusters(left);
		together.BoundClusters(right);
		REQUIRE(left.Clusters.size() == right.Clusters.size());
		for (size_t cluster = 0; cluster < left.Clusters.size(); ++cluster) {
			CHECK(left.Clusters[cluster].Centre == right.Clusters[cluster].Centre);
			CHECK(left.Clusters[cluster].Extent == right.Clusters[cluster].Extent);
			CHECK(left.Clusters[cluster].SurfaceArea == right.Clusters[cluster].SurfaceArea);
		}
		const auto was = turns.HostVerticesOf(left), now = together.HostVerticesOf(right);
		REQUIRE(was.size() == now.size());
		CHECK(std::memcmp(was.data(), now.data(), was.size_bytes()) == 0);
	}
	CHECK(
		together.HostVerticesOf(together.Resolve(names[1], owner))[8].TexCoord[0] ==
		mesh.Vertices[8].TexCoord[0] + 9.0f
	);
}
