// What an `AssetKind::Mesh`'s bytes are.
//
// The refusal cases are most of this file, for `Texture.cpp`'s reason: every
// byte reaching `Mesh::Read` came off a disk or a wire, so a count an attacker
// chose must cost a comparison rather than an allocation. The two that are
// specific to geometry are an index naming a vertex that is not there and a
// submesh run reaching past the indices - both are reads past the end of a
// buffer in whatever consumes the mesh, and neither is visible in the file.

#include <engine/assets/Mesh.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.assets.mesh")
TEST_TIER("fast")

using engine::assets::Mesh;
using engine::assets::MeshData;
using engine::assets::MeshVertex;
using engine::assets::Submesh;
using engine::core::ByteReader;
using engine::core::ByteWriter;

namespace {
	MeshVertex At(float x, float y, float z) {
		MeshVertex vertex{};
		vertex.Position[0] = x;
		vertex.Position[1] = y;
		vertex.Position[2] = z;
		vertex.Normal[1] = 1.0f;
		vertex.TexCoord[0] = x;
		vertex.TexCoord[1] = z;
		return vertex;
	}

	// One triangle, which is the smallest thing the format calls a mesh.
	MeshData Triangle() {
		MeshData data;
		data.Vertices = {At(0.0f, 0.0f, 0.0f), At(1.0f, 0.0f, 0.0f), At(0.0f, 0.0f, 1.0f)};
		data.Indices = {0, 1, 2};
		data.ComputeBounds();
		return data;
	}

	std::vector<std::byte> Written(const MeshData &data) {
		ByteWriter writer;
		REQUIRE(Mesh::Write(writer, data));
		const std::span<const std::byte> bytes = writer.Bytes();
		return std::vector<std::byte>(bytes.begin(), bytes.end());
	}
}

TEST_CASE("a mesh round-trips with derived bounds, legacy vertices reading as unskinned", "[assets][mesh]") {
	// A mesh round-trips.
	{
		MeshData source = Triangle();
		source.JointCount = 2;
		source.Vertices[0].Joints[0] = 1;
		source.Vertices[0].Weights[0] = 65535;
		source.Submeshes.push_back(Submesh{0, 3, "skin", "characters/fox_body"});
		REQUIRE(source.IsValid());

		const std::vector<std::byte> bytes = Written(source);

		MeshData read;
		ByteReader reader(bytes);
		REQUIRE(Mesh::Read(reader, read));

		CHECK(read.Vertices.size() == 3);
		CHECK(read.Indices.size() == 3);
		REQUIRE(read.Submeshes.size() == 1);
		CHECK(read.Submeshes[0].FirstIndex == 0);
		CHECK(read.Submeshes[0].IndexCount == 3);
		CHECK(read.Submeshes[0].Material == "skin");
		CHECK(read.Submeshes[0].Texture == "characters/fox_body");
		CHECK(read.Vertices[1].Position[0] == 1.0f);
		CHECK(read.Vertices[2].TexCoord[1] == 1.0f);
		CHECK(read.JointCount == 2);
		CHECK(read.Vertices[0].Joints[0] == 1);
		CHECK(read.Vertices[0].Weights[0] == 65535);
	}

	// Legacy vertices read as unskinned.
	{
		const MeshData source = Triangle();
		ByteWriter writer;
		writer.WriteUInt32(Mesh::MAGIC);
		writer.WriteUInt16(Mesh::LEGACY_VERSION);
		writer.WriteUInt32(3);
		writer.WriteUInt32(3);
		writer.WriteUInt32(0);
		for (const MeshVertex &vertex : source.Vertices) {
			for (const float coordinate : vertex.Position) {
				writer.WriteFloat(coordinate);
			}
			for (const float coordinate : vertex.Normal) {
				writer.WriteFloat(coordinate);
			}
			for (const float coordinate : vertex.TexCoord) {
				writer.WriteFloat(coordinate);
			}
		}
		for (const uint32_t index : source.Indices) {
			writer.WriteUInt32(index);
		}

		MeshData read;
		ByteReader reader(writer.Bytes());
		REQUIRE(Mesh::Read(reader, read));
		CHECK(read.JointCount == 0);
		CHECK(read.Vertices[0].Weights[0] == 0);
	}

	// Bounds are derived from the vertices and never read.
	{
		MeshData source = Triangle();

		// A publisher lying about the box is the case this exists for: the bounds
		// are what a frustum test uses, so a zero box makes a mesh disappear from
		// every view and a huge one makes it draw from everywhere. Neither is
		// visible in the file, and neither survives a round-trip because nothing
		// about the bounds is written.
		source.Minimum = engine::core::Vector3(-1000.0f, -1000.0f, -1000.0f);
		source.Maximum = engine::core::Vector3(1000.0f, 1000.0f, 1000.0f);

		// Held in a local rather than passed inline: `ByteReader` borrows and does
		// not own, so a temporary vector would be freed before the first read.
		const std::vector<std::byte> bytes = Written(source);

		MeshData read;
		ByteReader reader(bytes);
		REQUIRE(Mesh::Read(reader, read));

		CHECK(read.Minimum.X == 0.0f);
		CHECK(read.Maximum.X == 1.0f);
		CHECK(read.Maximum.Z == 1.0f);
		CHECK(read.Maximum.Y == 0.0f);
	}

	// An empty mesh gets a zero box rather than an inverted one.
	{
		MeshData data;
		data.ComputeBounds();

		// The fold starts from infinity, so the honest answer for no vertices is
		// an inverted box - which propagates into a world AABB and makes every
		// containment test answer nonsense rather than "empty".
		CHECK(data.Minimum.X == 0.0f);
		CHECK(data.Maximum.X == 0.0f);
		CHECK(std::isfinite(data.Minimum.Y));
	}

	// A mesh with no submeshes is valid.
	{
		const MeshData source = Triangle();
		CHECK(source.IsValid());

		const std::vector<std::byte> bytes = Written(source);

		MeshData read;
		ByteReader reader(bytes);
		REQUIRE(Mesh::Read(reader, read));
		CHECK(read.Submeshes.empty());
	}
}

TEST_CASE("morph targets round-trip, and a malformed one is refused", "[assets][mesh]") {
	MeshData source = Triangle();
	source.Morphs.push_back({"jawOpen", 0.25f, {{0, {0, -1, 0}, {0, 0, 0.5f}}, {2, {0, -2, 0}, {}}}});
	source.Morphs.push_back({"blink", 0.0f, {}});
	const std::vector<std::byte> bytes = Written(source);

	MeshData read;
	ByteReader reader(bytes);
	REQUIRE(Mesh::Read(reader, read));
	CHECK(reader.AtEnd());
	REQUIRE(read.Morphs.size() == 2);
	CHECK(read.Morphs[0].Name == "jawOpen");
	CHECK(read.Morphs[0].DefaultWeight == 0.25f);
	REQUIRE(read.Morphs[0].Deltas.size() == 2);
	CHECK(read.Morphs[0].Deltas[1].Vertex == 2);
	CHECK(read.Morphs[0].Deltas[1].Position[1] == -2.0f);
	CHECK(read.Morphs[0].Deltas[0].Normal[2] == 0.5f);
	CHECK(read.Morphs[1].Deltas.empty());
	CHECK(Written(read) == bytes);

	// Every truncation is refused.
	for (size_t length = 1; length < bytes.size(); length++) {
		MeshData partial;
		ByteReader truncated(std::span<const std::byte>(bytes.data(), length));
		CHECK_FALSE(Mesh::Read(truncated, partial));
	}

	// A version 3 file is a version 4 one that stops before the targets.
	{
		std::vector<std::byte> older = Written(Triangle());
		older.resize(older.size() - sizeof(uint16_t));
		older[4] = std::byte{Mesh::SKELETON_VERSION};
		MeshData unmorphed;
		ByteReader olderReader(older);
		REQUIRE(Mesh::Read(olderReader, unmorphed));
		CHECK(unmorphed.Morphs.empty());
	}

	// A delta count past the bytes present allocates nothing.
	{
		std::vector<std::byte> bomb = Written(Triangle());
		bomb.resize(bomb.size() - sizeof(uint16_t));
		ByteWriter tail;
		tail.WriteUInt16(1);
		tail.WriteString("jawOpen");
		tail.WriteFloat(0.0f);
		tail.WriteUInt32(0xFFFFFFFFu);
		bomb.insert(bomb.end(), tail.Bytes().begin(), tail.Bytes().end());
		MeshData refused;
		ByteReader bombReader(bomb);
		CHECK_FALSE(Mesh::Read(bombReader, refused));
		CHECK(refused.Morphs.empty());
	}

	const auto refused = [&](auto change) {
		MeshData data = source;
		change(data.Morphs);
		return !data.IsValid();
	};
	CHECK(refused([](auto &morphs) { morphs[0].Deltas[1].Vertex = 3; }));
	CHECK(refused([](auto &morphs) { morphs[0].Deltas[1].Vertex = 0; }));
	CHECK(refused([](auto &morphs) { morphs[1].Name = "jawOpen"; }));
	CHECK(refused([](auto &morphs) { morphs[1].Name.clear(); }));
	CHECK(refused([](auto &morphs) { morphs[1].Name.assign(Mesh::MAXIMUM_MORPH_NAME_BYTES + 1, 'x'); }));
	CHECK(refused([](auto &morphs) { morphs[1].DefaultWeight = std::nanf(""); }));
	CHECK(refused([](auto &morphs) { morphs[0].Deltas[0].Position[0] = std::nanf(""); }));
	CHECK(refused([](auto &morphs) {
		for (size_t index = morphs.size(); index <= Mesh::MAXIMUM_MORPH_TARGETS; index++)
			morphs.push_back({"m" + std::to_string(index), 0.0f, {}});
	}));
}

TEST_CASE("a packed mesh keeps everything but the last digits", "[assets][mesh]") {
	MeshData source = Triangle();
	source.Morphs.push_back({"jawOpen", 0.25f, {{0, {0, -1, 0}, {0, 0, 0.5f}}, {2, {0, -2, 0}, {}}}});
	source.Submeshes = {{.FirstIndex = 0, .IndexCount = 3, .Material = "skin", .Texture = {}}};
	source.ComputeBounds();
	ByteWriter writer;
	REQUIRE(Mesh::WritePacked(writer, source));
	const std::vector<std::byte> bytes = writer.TakeBytes();
	CHECK(bytes[4] == std::byte{Mesh::PACKED_VERSION});
	CHECK(bytes.size() < Written(source).size());

	MeshData read;
	ByteReader reader(bytes);
	REQUIRE(Mesh::Read(reader, read));
	CHECK(reader.AtEnd());
	CHECK(read.Indices == source.Indices);
	REQUIRE(read.Vertices.size() == source.Vertices.size());
	const float extent = source.Maximum.X - source.Minimum.X;
	for (size_t at = 0; at < read.Vertices.size(); at++)
		CHECK(std::abs(read.Vertices[at].Position[0] - source.Vertices[at].Position[0]) <= extent / 65535.0f);
	// The rest is byte for byte: the same mesh with the source's vertices.
	read.Vertices = source.Vertices;
	CHECK(Written(read) == Written(source));

	for (size_t length = 1; length < bytes.size(); length++) {
		MeshData partial;
		ByteReader truncated(std::span<const std::byte>(bytes.data(), length));
		CHECK_FALSE(Mesh::Read(truncated, partial));
	}

	// Where a step would pass a millimetre the floats stay.
	source.Vertices[1].Position[0] = Mesh::MAXIMUM_PACKED_STEP * 65535.0f * 2.0f;
	ByteWriter large;
	REQUIRE(Mesh::WritePacked(large, source));
	CHECK(large.TakeBytes() == Written(source));

	source.Indices.pop_back();
	ByteWriter refused;
	CHECK_FALSE(Mesh::WritePacked(refused, source));
	CHECK(refused.Bytes().empty());
}

TEST_CASE("a mesh that does not describe valid triangles is refused", "[assets][mesh]") {
	// Invalid skinning influences are refused.
	{
		MeshData data = Triangle();
		data.JointCount = 2;
		data.Vertices[0].Weights[0] = 65535;

		SECTION("a weighted joint is outside the palette") {
			data.Vertices[0].Joints[0] = 2;
			CHECK_FALSE(data.IsValid());
		}

		SECTION("normalized weights do not sum exactly") {
			data.Vertices[0].Joints[0] = 1;
			data.Vertices[0].Weights[0] = 32767;
			CHECK_FALSE(data.IsValid());
		}

		SECTION("the palette exceeds the runtime ceiling") {
			data.JointCount = Mesh::MAXIMUM_JOINTS + 1;
			CHECK_FALSE(data.IsValid());
		}
	}

	// An index past the vertices is refused.
	{
		MeshData data = Triangle();
		data.Indices = {0, 1, 3};

		CHECK_FALSE(data.IsValid());

		ByteWriter writer;
		CHECK_FALSE(Mesh::Write(writer, data));
		CHECK(writer.Empty());
	}

	// An index count that is not a multiple of three is refused.
	{
		MeshData data = Triangle();
		data.Indices = {0, 1};
		CHECK_FALSE(data.IsValid());
	}

	// A submesh reaching past the indices is refused.
	{
		MeshData data = Triangle();

		SECTION("past the end") {
			data.Submeshes.push_back(Submesh{0, 6, "", ""});
			CHECK_FALSE(data.IsValid());
		}

		SECTION("wrapping to land back inside") {
			// Both fields fit in 32 bits and their sum does not. Added in 32 the
			// end lands at 2, which is inside the buffer and passes - which is why
			// the check is done in 64.
			data.Submeshes.push_back(Submesh{0xFFFFFFFEu, 4, "", ""});
			CHECK_FALSE(data.IsValid());
		}

		SECTION("a run that is not whole triangles") {
			data.Submeshes.push_back(Submesh{0, 2, "", ""});
			CHECK_FALSE(data.IsValid());
		}
	}

	// An over-long material name is refused.
	{
		MeshData data = Triangle();
		data.Submeshes.push_back(Submesh{0, 3, std::string(Mesh::MAXIMUM_MATERIAL_BYTES + 1, 'x'), ""});

		CHECK_FALSE(data.IsValid());

		ByteWriter writer;
		CHECK_FALSE(Mesh::Write(writer, data));
	}

	// An empty mesh is not a mesh.
	{
		MeshData data;
		CHECK_FALSE(data.IsValid());

		ByteWriter writer;
		CHECK_FALSE(Mesh::Write(writer, data));

		data.Vertices = {At(0.0f, 0.0f, 0.0f)};
		CHECK_FALSE(data.IsValid());
	}
}

TEST_CASE("a non-finite coordinate is refused", "[assets][mesh]") {
	SECTION("a NaN position") {
		MeshData data = Triangle();
		data.Vertices[0].Position[1] = std::numeric_limits<float>::quiet_NaN();
		CHECK_FALSE(data.IsValid());
	}

	SECTION("a position whose extent overflows a float") {
		MeshData data = Triangle();
		data.Vertices[0].Position[0] = std::numeric_limits<float>::max();
		data.Vertices[1].Position[0] = -std::numeric_limits<float>::max();
		CHECK_FALSE(data.IsValid());
		data.Vertices[0].Position[0] = Mesh::MAXIMUM_COORDINATE;
		data.Vertices[1].Position[0] = -Mesh::MAXIMUM_COORDINATE;
		CHECK(data.IsValid());
	}

	SECTION("an infinite normal") {
		MeshData data = Triangle();
		data.Vertices[2].Normal[0] = std::numeric_limits<float>::infinity();
		CHECK_FALSE(data.IsValid());
	}

	SECTION("a NaN texture coordinate") {
		MeshData data = Triangle();
		data.Vertices[1].TexCoord[0] = std::numeric_limits<float>::quiet_NaN();
		CHECK_FALSE(data.IsValid());
	}
}

TEST_CASE(
	"malformed mesh bytes are refused before allocating and leave the destination alone", "[assets][mesh]"
) {
	// A wrong magic or version is refused.
	{
		std::vector<std::byte> bytes = Written(Triangle());

		SECTION("the magic") {
			bytes[0] = std::byte{0};
			MeshData read;
			ByteReader reader(bytes);
			CHECK_FALSE(Mesh::Read(reader, read));
		}

		SECTION("the version") {
			bytes[4] = std::byte{99};
			MeshData read;
			ByteReader reader(bytes);
			CHECK_FALSE(Mesh::Read(reader, read));
		}
	}

	// A count past what the bytes hold allocates nothing.
	{
		// The decompression bomb: four million vertices declared over a header and
		// a triangle. Nothing about the file says it is not there except the
		// comparison against what is left.
		ByteWriter writer;
		writer.WriteUInt32(Mesh::MAGIC);
		writer.WriteUInt16(Mesh::VERSION);
		writer.WriteUInt32(Mesh::MAXIMUM_VERTICES);
		writer.WriteUInt32(3);
		writer.WriteUInt32(0);

		MeshData read;
		ByteReader reader(writer.Bytes());
		CHECK_FALSE(Mesh::Read(reader, read));
		CHECK(read.Vertices.empty());
	}

	// A count past the ceiling is refused before anything else.
	{
		ByteWriter writer;
		writer.WriteUInt32(Mesh::MAGIC);
		writer.WriteUInt16(Mesh::VERSION);
		writer.WriteUInt32(Mesh::MAXIMUM_VERTICES + 1);
		writer.WriteUInt32(3);
		writer.WriteUInt32(0);

		MeshData read;
		ByteReader reader(writer.Bytes());
		CHECK_FALSE(Mesh::Read(reader, read));
	}

	// A truncated mesh is refused rather than half read.
	{
		const std::vector<std::byte> bytes = Written(Triangle());

		for (size_t length = 1; length < bytes.size(); length++) {
			MeshData read;
			ByteReader reader(std::span<const std::byte>(bytes.data(), length));
			CHECK_FALSE(Mesh::Read(reader, read));
			CHECK(read.Vertices.empty());
		}
	}

	// A refused mesh leaves the destination alone.
	{
		MeshData held = Triangle();
		held.Submeshes.push_back(Submesh{0, 3, "kept", ""});

		std::vector<std::byte> bytes = Written(Triangle());
		bytes[0] = std::byte{0};

		ByteReader reader(bytes);
		CHECK_FALSE(Mesh::Read(reader, held));

		// A caller reusing one across a load loop must not act on a mixture of the
		// last good mesh and a bad one.
		REQUIRE(held.Submeshes.size() == 1);
		CHECK(held.Submeshes[0].Material == "kept");
		CHECK(held.Vertices.size() == 3);
	}

	// A late mesh truncation leaves the destination alone.
	{
		MeshData held = Triangle();
		held.Submeshes.push_back(Submesh{0, 3, "kept", ""});

		const std::vector<std::byte> complete = Written(Triangle());
		const std::span<const std::byte> truncated(complete.data(), complete.size() - 1);
		ByteReader reader(truncated);
		CHECK_FALSE(Mesh::Read(reader, held));

		REQUIRE(held.Submeshes.size() == 1);
		CHECK(held.Submeshes[0].Material == "kept");
		CHECK(held.Vertices.size() == 3);
	}
}
