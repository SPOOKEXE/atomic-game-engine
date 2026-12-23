// Reads a union's `CSGMDL` mesh. `RobloxUnion.hpp` describes the format.

#include "RobloxMeshCursor.hpp"

#include <engine/bake/RobloxUnion.hpp>

#include <array>
#include <cstring>
#include <string_view>

namespace engine::bake {

	namespace {
		// The obfuscation cycle versions 2 and 4 XOR over the whole blob, and
		// version 5 over its first ten bytes.
		constexpr std::array<uint8_t, 31> OBFUSCATION = {
			86, 46, 110, 88,  49, 32, 48, 4, 52, 105, 12, 119, 12, 1, 94,  0,
			26, 96, 55,	 105, 29, 82, 43, 7, 79, 36,  89, 101, 83, 4, 122,
		};
		constexpr size_t HEADER = 10;		   // `CSGMDL` and a uint32 version
		constexpr size_t HASH = 32;			   // versions 2 and 4
		constexpr uint32_t VERTEX_STRIDE = 84; // versions 2 and 4

		bool FailUnion(std::string &failure, std::string_view why) {
			failure = "union mesh: " + std::string(why);
			return false;
		}

		bool ReadVersion2(detail::Cursor &cursor, uint32_t version, RobloxMesh &mesh, std::string &failure) {
			cursor.Skip(HASH);
			const uint32_t vertices = cursor.Word();
			const uint32_t stride = cursor.Word();
			if (cursor.Broken) return FailUnion(failure, "truncated header");
			if (stride != VERTEX_STRIDE) return FailUnion(failure, "vertex stride is not 84");
			if (!cursor.Has(vertices, VERTEX_STRIDE))
				return FailUnion(failure, "vertex count exceeds the data");
			mesh.Positions.reserve(vertices);
			mesh.Normals.reserve(vertices);
			mesh.UVs.reserve(vertices);
			for (uint32_t i = 0; i < vertices; ++i) {
				mesh.Positions.push_back(cursor.Vector());
				mesh.Normals.push_back(cursor.Vector());
				const uint8_t r = cursor.Byte(), g = cursor.Byte(), b = cursor.Byte(), a = cursor.Byte();
				detail::Colour(mesh, r, g, b, a);
				cursor.Skip(4); // face id
				const float u = cursor.Real();
				mesh.UVs.push_back({u, cursor.Real()});
				cursor.Skip(VERTEX_STRIDE - 40); // tangent and the two zeroed spans
			}
			const uint32_t indices = cursor.Word();
			if (cursor.Broken || !cursor.Has(indices, 4))
				return FailUnion(failure, "index count exceeds the data");
			mesh.Indices.reserve(indices);
			for (uint32_t i = 0; i < indices; ++i)
				mesh.Indices.push_back(cursor.Word());
			if (version == 4) {
				const uint32_t extra = cursor.Word();
				if (cursor.Broken || !cursor.Has(extra, 4))
					return FailUnion(failure, "trailing list exceeds the data");
				cursor.Skip(static_cast<size_t>(extra) * 4);
			}
			return true;
		}

		bool ReadVersion5(detail::Cursor &cursor, RobloxMesh &mesh, std::string &failure) {
			// Each per-vertex array must hold exactly one entry per position.
			const uint16_t vertices = cursor.Half();
			if (!cursor.Has(vertices, 12)) return FailUnion(failure, "position count exceeds the data");
			mesh.Positions.reserve(vertices);
			for (uint16_t i = 0; i < vertices; ++i)
				mesh.Positions.push_back(cursor.Vector());

			const auto expect = [&](uint16_t count, std::string_view what) {
				if (cursor.Broken || count != vertices)
					return FailUnion(failure, std::string(what) + " count differs from the position count");
				return true;
			};
			const uint16_t normals = cursor.Half();
			const uint32_t normalBytes = cursor.Word();
			if (!expect(normals, "normal") || normalBytes != uint32_t{normals} * 6 || !cursor.Has(normals, 6))
				return FailUnion(failure, "normals do not fit");
			mesh.Normals.reserve(vertices);
			for (uint16_t i = 0; i < vertices; ++i)
				mesh.Normals.push_back(cursor.Quantised());

			const uint16_t colours = cursor.Half();
			if (!expect(colours, "colour") || !cursor.Has(colours, 4))
				return FailUnion(failure, "colours do not fit");
			for (uint16_t i = 0; i < vertices; ++i) {
				const uint8_t r = cursor.Byte(), g = cursor.Byte(), b = cursor.Byte(), a = cursor.Byte();
				detail::Colour(mesh, r, g, b, a);
			}

			const uint16_t faceIds = cursor.Half();
			if (!expect(faceIds, "face id")) return false;
			cursor.Skip(faceIds);

			const uint16_t uvs = cursor.Half();
			if (!expect(uvs, "UV") || !cursor.Has(uvs, 8)) return FailUnion(failure, "UVs do not fit");
			mesh.UVs.reserve(vertices);
			for (uint16_t i = 0; i < vertices; ++i) {
				const float u = cursor.Real();
				mesh.UVs.push_back({u, cursor.Real()});
			}

			const uint16_t tangents = cursor.Half();
			const uint32_t tangentBytes = cursor.Word();
			if (!expect(tangents, "tangent") || tangentBytes != uint32_t{tangents} * 6)
				return FailUnion(failure, "tangents do not fit");
			cursor.Skip(tangentBytes);

			// Every index takes at least one byte, which bounds the count.
			const uint32_t indexCount = cursor.Word();
			const uint32_t indexBytes = cursor.Word();
			if (cursor.Broken || indexBytes > cursor.Remaining() || indexCount > indexBytes)
				return FailUnion(failure, "index data exceeds the mesh");
			std::vector<uint32_t> all;
			all.reserve(indexCount);
			{
				detail::Cursor deltas = cursor;
				uint32_t running = 0;
				size_t used = 0;
				for (uint32_t i = 0; i < indexCount; ++i) {
					const uint8_t first = deltas.Byte();
					uint32_t offset = first;
					if (first >= 128) {
						const uint8_t middle = deltas.Byte();
						const uint8_t last = deltas.Byte();
						offset = (static_cast<uint32_t>(first - 128) << 16) |
								 (static_cast<uint32_t>(middle) << 8) | last;
						used += 3;
					} else {
						if (first >= 64) offset = static_cast<uint32_t>(static_cast<int32_t>(first) - 128);
						used += 1;
					}
					running += offset; // wraps, as the format intends
					all.push_back(running & 0x7FFFFFu);
				}
				if (deltas.Broken || used != indexBytes)
					return FailUnion(failure, "index deltas do not fill their data");
			}
			cursor.Skip(indexBytes);

			// Markers split the indices into levels of detail; the first range
			// is the full mesh.
			const uint8_t markers = cursor.Byte();
			if (markers < 2 || !cursor.Has(markers, 4))
				return FailUnion(failure, "missing level-of-detail markers");
			std::vector<uint32_t> bounds(markers);
			for (auto &bound : bounds)
				bound = cursor.Word();
			if (bounds[0] > bounds[1] || bounds[1] > all.size())
				return FailUnion(failure, "level-of-detail markers out of range");
			mesh.Indices.assign(all.begin() + bounds[0], all.begin() + bounds[1]);
			return true;
		}
	}

	bool ReadRobloxUnionMesh(std::span<const std::byte> meshData, RobloxMesh &out, std::string &failure) {
		if (meshData.size() < HEADER) return FailUnion(failure, "shorter than its header");
		std::array<uint8_t, HEADER> header{};
		for (size_t i = 0; i < HEADER; ++i)
			header[i] = static_cast<uint8_t>(meshData[i]) ^ OBFUSCATION[i % OBFUSCATION.size()];
		if (std::memcmp(header.data(), "CSGMDL", 6) != 0) return FailUnion(failure, "not a CSGMDL mesh");
		const uint32_t version =
			header[6] | (header[7] << 8) | (header[8] << 16) | (static_cast<uint32_t>(header[9]) << 24);

		// Versions 2 and 4 are obfuscated all through; 5 only in its header.
		std::vector<uint8_t> bytes(meshData.size());
		for (size_t i = 0; i < bytes.size(); ++i) {
			const auto value = static_cast<uint8_t>(meshData[i]);
			const bool obfuscated = i < HEADER || version == 2 || version == 4;
			bytes[i] = obfuscated ? value ^ OBFUSCATION[i % OBFUSCATION.size()] : value;
		}

		RobloxMesh mesh;
		mesh.Version = version;
		detail::Cursor cursor(bytes, HEADER);
		bool read = false;
		if (version == 2 || version == 4)
			read = ReadVersion2(cursor, version, mesh, failure);
		else if (version == 5)
			read = ReadVersion5(cursor, mesh, failure);
		else
			return FailUnion(failure, "unsupported CSGMDL version " + std::to_string(version));
		if (!read) return false;
		if (cursor.Broken) return FailUnion(failure, "truncated");
		if (!cursor.AtEnd()) return FailUnion(failure, "unread bytes after the mesh");
		if (mesh.Indices.size() % 3 != 0) return FailUnion(failure, "index count is not whole triangles");
		for (const uint32_t index : mesh.Indices)
			if (index >= mesh.Positions.size())
				return FailUnion(failure, "an index names a vertex past the last");
		out = std::move(mesh);
		return true;
	}
}
