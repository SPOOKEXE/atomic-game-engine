// Reads a Roblox `.mesh` file. `RobloxMesh.hpp` describes the versions.

#include "RobloxMeshCursor.hpp"

#include <engine/bake/RobloxMesh.hpp>
#include <engine/core/Chars.hpp>

#include <charconv>
#include <string_view>

namespace engine::bake {

	namespace {
		// `version X.YY\n`, the line every version starts with.
		constexpr size_t VERSION_LINE = 13;
		// The shortest text a version 1 vertex can take: `[0,0,0][0,0,0][0,0,0]`.
		constexpr size_t SHORTEST_TEXT_VERTEX = 21;

		bool Fail(std::string &failure, std::string_view why) {
			failure = "mesh: " + std::string(why);
			return false;
		}

		// Version 1's text: `[a,b,c]` read from `text` at `at`, advancing it.
		bool ReadTriple(std::string_view text, size_t &at, float (&out)[3]) {
			while (at < text.size() && text[at] != '[')
				++at;
			if (at >= text.size()) return false;
			++at;
			for (int i = 0; i < 3; ++i) {
				while (at < text.size() && text[at] == ' ')
					++at;
				const auto [end, error] =
					core::FromChars(text.data() + at, text.data() + text.size(), out[i]);
				if (error != std::errc()) return false;
				at = static_cast<size_t>(end - text.data());
				while (at < text.size() && text[at] == ' ')
					++at;
				const char expected = i < 2 ? ',' : ']';
				if (at >= text.size() || text[at] != expected) return false;
				++at;
			}
			return true;
		}

		bool ReadVersion1(std::string_view text, uint32_t version, RobloxMesh &mesh, std::string &failure) {
			size_t at = text.find('\n');
			if (at == std::string_view::npos) return Fail(failure, "no face count");
			++at;
			const size_t lineEnd = text.find('\n', at);
			if (lineEnd == std::string_view::npos) return Fail(failure, "no vertex line");
			uint64_t faces = 0;
			const auto [end, error] = std::from_chars(text.data() + at, text.data() + lineEnd, faces);
			if (error != std::errc() || end == text.data() + at)
				return Fail(failure, "face count is not a number");
			at = lineEnd + 1;
			if (faces > (text.size() - at) / (3 * SHORTEST_TEXT_VERTEX))
				return Fail(failure, "face count exceeds the text");
			const size_t vertices = static_cast<size_t>(faces) * 3;
			// 1.00 is drawn at half the size its numbers say.
			const float scale = version == 100 ? 0.5f : 1.0f;
			for (size_t i = 0; i < vertices; ++i) {
				float position[3], normal[3], uv[3];
				if (!ReadTriple(text, at, position) || !ReadTriple(text, at, normal) ||
					!ReadTriple(text, at, uv))
					return Fail(failure, "malformed vertex " + std::to_string(i));
				mesh.Positions.push_back({position[0] * scale, position[1] * scale, position[2] * scale});
				mesh.Normals.push_back({normal[0], normal[1], normal[2]});
				mesh.UVs.push_back({uv[0], 1.0f - uv[1]});
				detail::Colour(mesh, 255, 255, 255, 255);
				mesh.Indices.push_back(static_cast<uint32_t>(i));
			}
			return true;
		}

		constexpr size_t BONE_BYTES = 60;
		constexpr size_t SUBSET_BYTES = 72;
		constexpr uint32_t SUBSET_BONES = 26;

		// The bones, their names and the subsets that follow the levels of
		// detail. Turns each vertex's subset-local bone numbers into mesh ones.
		bool ReadSkin(
			detail::Cursor &cursor,
			uint16_t bones,
			uint32_t nameBytes,
			uint16_t subsets,
			RobloxMesh &mesh,
			std::string &failure
		) {
			if (!cursor.Has(bones, BONE_BYTES)) return Fail(failure, "bones exceed the data");
			std::vector<uint32_t> names;
			for (uint16_t i = 0; i < bones; ++i) {
				names.push_back(cursor.Word());
				RobloxMeshBone bone;
				bone.Parent = cursor.Half();
				if (bone.Parent >= bones) bone.Parent = RobloxMeshBone::NO_PARENT;
				// The level of detail parent, culling distance and rest frame.
				cursor.Skip(BONE_BYTES - 6);
				mesh.Bones.push_back(std::move(bone));
			}
			if (!cursor.Has(nameBytes, 1)) return Fail(failure, "bone names exceed the data");
			std::string text(nameBytes, '\0');
			for (char &letter : text)
				letter = static_cast<char>(cursor.Byte());
			for (uint16_t i = 0; i < bones; ++i)
				if (names[i] < text.size()) mesh.Bones[i].Name = text.c_str() + names[i];

			if (!cursor.Has(subsets, SUBSET_BYTES)) return Fail(failure, "subsets exceed the data");
			const auto local = mesh.Joints;
			for (uint16_t i = 0; i < subsets; ++i) {
				cursor.Skip(8); // the faces it draws
				const uint64_t first = cursor.Word();
				const uint64_t last = first + cursor.Word();
				const uint32_t used = cursor.Word();
				std::array<uint16_t, SUBSET_BONES> palette{};
				for (auto &bone : palette)
					bone = cursor.Half();
				if (last > mesh.Joints.size() || used > SUBSET_BONES)
					return Fail(failure, "a subset is out of range");
				for (uint64_t vertex = first; vertex < last; ++vertex)
					for (size_t slot = 0; slot < 4; ++slot)
						mesh.Joints[vertex][slot] =
							local[vertex][slot] < used ? palette[local[vertex][slot]] : uint16_t{0};
			}
			for (size_t vertex = 0; vertex < mesh.Joints.size(); ++vertex)
				for (size_t slot = 0; slot < 4; ++slot)
					if (mesh.Joints[vertex][slot] >= bones) {
						if (mesh.Weights[vertex][slot] != 0)
							return Fail(failure, "a vertex names a bone past the last");
						mesh.Joints[vertex][slot] = 0;
					}
			return true;
		}

		// Versions 2 to 5. The header states its own size, so the fields a
		// version adds at its end are skipped by that size rather than read.
		bool ReadBinary(detail::Cursor &cursor, uint32_t version, RobloxMesh &mesh, std::string &failure) {
			const size_t headerStart = cursor.Position();
			const uint16_t headerSize = cursor.Half();
			uint32_t vertexSize = 40;
			uint32_t vertices = 0, faces = 0;
			uint16_t lods = 0, bones = 0, subsets = 0;
			uint32_t nameBytes = 0;
			if (version < 400) {
				vertexSize = cursor.Byte();
				const uint8_t faceSize = cursor.Byte();
				if (faceSize != 12) return Fail(failure, "face size is not 12");
				if (version >= 300) {
					if (cursor.Half() != 4) return Fail(failure, "level of detail size is not 4");
					lods = cursor.Half();
				}
				vertices = cursor.Word();
				faces = cursor.Word();
			} else {
				cursor.Skip(2); // level of detail type
				vertices = cursor.Word();
				faces = cursor.Word();
				lods = cursor.Half();
				bones = cursor.Half();
				nameBytes = cursor.Word();
				subsets = cursor.Half();
			}
			if (cursor.Broken) return Fail(failure, "truncated header");
			if (vertexSize != 36 && vertexSize != 40) return Fail(failure, "vertex size is not 36 or 40");
			const size_t read = cursor.Position() - headerStart;
			if (headerSize < read) return Fail(failure, "header is shorter than its fields");
			cursor.Skip(headerSize - read);

			if (!cursor.Has(vertices, vertexSize)) return Fail(failure, "vertex count exceeds the data");
			mesh.Positions.reserve(vertices);
			mesh.Normals.reserve(vertices);
			mesh.UVs.reserve(vertices);
			for (uint32_t i = 0; i < vertices; ++i) {
				mesh.Positions.push_back(cursor.Vector());
				mesh.Normals.push_back(cursor.Vector());
				const float u = cursor.Real();
				mesh.UVs.push_back({u, cursor.Real()});
				cursor.Skip(4); // tangent
				if (vertexSize == 40) {
					const uint8_t r = cursor.Byte(), g = cursor.Byte(), b = cursor.Byte(), a = cursor.Byte();
					detail::Colour(mesh, r, g, b, a);
				} else {
					detail::Colour(mesh, 255, 255, 255, 255);
				}
			}
			if (bones > 0) {
				if (!cursor.Has(vertices, 8)) return Fail(failure, "skin weights exceed the data");
				mesh.Joints.resize(vertices);
				mesh.Weights.resize(vertices);
				for (uint32_t i = 0; i < vertices; ++i) {
					for (auto &joint : mesh.Joints[i])
						joint = cursor.Byte();
					for (auto &weight : mesh.Weights[i])
						weight = cursor.Byte();
				}
			}
			if (!cursor.Has(faces, 12)) return Fail(failure, "face count exceeds the data");
			std::vector<uint32_t> indices;
			indices.reserve(static_cast<size_t>(faces) * 3);
			for (uint64_t i = 0; i < uint64_t{faces} * 3; ++i)
				indices.push_back(cursor.Word());
			if (!cursor.Has(lods, 4)) return Fail(failure, "level of detail list exceeds the data");
			std::vector<uint32_t> boundaries(lods);
			for (auto &boundary : boundaries)
				boundary = cursor.Word();
			if (cursor.Broken) return Fail(failure, "truncated");
			if (bones > 0 && !ReadSkin(cursor, bones, nameBytes, subsets, mesh, failure)) return false;

			// Boundaries are face indices; the first range is the full mesh.
			size_t first = 0, last = faces;
			if (boundaries.size() >= 2) {
				if (boundaries[0] > boundaries[1] || boundaries[1] > faces)
					return Fail(failure, "level of detail boundaries out of range");
				first = boundaries[0];
				last = boundaries[1];
			}
			mesh.Indices.assign(indices.begin() + first * 3, indices.begin() + last * 3);
			return true;
		}
	}

	bool ReadRobloxMesh(std::span<const std::byte> bytes, RobloxMesh &out, std::string &failure) {
		const std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
		constexpr std::string_view prefix = "version ";
		if (text.size() < VERSION_LINE || !text.starts_with(prefix) || text[9] != '.')
			return Fail(failure, "not a Roblox mesh");
		const char major = text[8];
		const auto digit = [](char c) { return c >= '0' && c <= '9'; };
		if (!digit(major) || !digit(text[10]) || !digit(text[11])) return Fail(failure, "not a Roblox mesh");
		const uint32_t version = static_cast<uint32_t>(major - '0') * 100 +
								 static_cast<uint32_t>(text[10] - '0') * 10 + (text[11] - '0');

		RobloxMesh mesh;
		mesh.Version = version;
		bool read = false;
		if (version == 100 || version == 101) {
			read = ReadVersion1(text, version, mesh, failure);
		} else if (version == 200 || version == 300 || version == 301 || version == 400 || version == 401 ||
				   version == 500) {
			if (text[12] != '\n') return Fail(failure, "version line is not terminated");
			detail::Cursor cursor(
				std::span(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.size()), VERSION_LINE
			);
			read = ReadBinary(cursor, version, mesh, failure);
		} else {
			return Fail(failure, "unsupported version " + std::string(text.substr(8, 4)));
		}
		if (!read) return false;
		if (mesh.Indices.size() % 3 != 0) return Fail(failure, "index count is not whole triangles");
		for (const uint32_t index : mesh.Indices)
			if (index >= mesh.Positions.size()) return Fail(failure, "an index names a vertex past the last");
		out = std::move(mesh);
		return true;
	}
}
