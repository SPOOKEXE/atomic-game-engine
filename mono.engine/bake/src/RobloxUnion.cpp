// Reads a union's `CSGMDL` mesh. `RobloxUnion.hpp` describes the format.

#include <engine/bake/RobloxUnion.hpp>

#include <array>
#include <cstring>
#include <string_view>

namespace engine::bake {

	namespace {
		// The obfuscation cycle versions 2 and 4 XOR over the whole blob, and
		// version 5 over its first ten bytes.
		constexpr std::array<uint8_t, 31> OBFUSCATION = {
			86, 46, 110, 88, 49, 32, 48, 4, 52, 105, 12, 119, 12, 1, 94, 0,
			26, 96, 55, 105, 29, 82, 43, 7, 79, 36, 89, 101, 83, 4, 122,
		};
		constexpr size_t HEADER = 10;            // `CSGMDL` and a uint32 version
		constexpr size_t HASH = 32;              // versions 2 and 4
		constexpr uint32_t VERTEX_STRIDE = 84;   // versions 2 and 4

		// Little-endian reads over a byte span that cannot pass its end: a
		// read past it sets `Broken` and returns zero, and every count is
		// checked with `Has` before it sizes anything.
		class Cursor {
		  public:
			explicit Cursor(std::span<const uint8_t> bytes, size_t offset) : Bytes(bytes), Offset(offset) {}

			bool Broken = false;

			size_t Remaining() const {
				return Broken || Offset > Bytes.size() ? 0 : Bytes.size() - Offset;
			}
			bool Has(uint64_t count, uint64_t size) const {
				return size == 0 || count <= Remaining() / size;
			}
			bool AtEnd() const {
				return !Broken && Offset == Bytes.size();
			}
			void Skip(size_t count) {
				if (Remaining() < count) Broken = true;
				else Offset += count;
			}
			uint8_t Byte() {
				if (Remaining() < 1) {
					Broken = true;
					return 0;
				}
				return Bytes[Offset++];
			}
			uint16_t Half() {
				const uint32_t low = Byte();
				return static_cast<uint16_t>(low | (static_cast<uint32_t>(Byte()) << 8));
			}
			uint32_t Word() {
				const uint32_t low = Half();
				return low | (static_cast<uint32_t>(Half()) << 16);
			}
			float Real() {
				const uint32_t bits = Word();
				float value = 0.0f;
				std::memcpy(&value, &bits, sizeof value);
				return value;
			}
			core::Vector3 Vector() {
				const float x = Real();
				const float y = Real();
				return {x, y, Real()};
			}
			// Three `uint16`s, each mapping 0..65534 onto -1..1.
			core::Vector3 Quantised() {
				const auto unit = [](uint16_t value) { return (static_cast<float>(value) - 32767.0f) / 32767.0f; };
				const float x = unit(Half());
				const float y = unit(Half());
				return {x, y, unit(Half())};
			}

		  private:
			std::span<const uint8_t> Bytes;
			size_t Offset = 0;
		};

		void Colour(RobloxUnionMesh &mesh, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
			mesh.Colours.push_back({r / 255.0f, g / 255.0f, b / 255.0f});
			mesh.Alphas.push_back(a / 255.0f);
		}

		bool Fail(std::string &failure, std::string_view why) {
			failure = "union mesh: " + std::string(why);
			return false;
		}

		bool ReadVersion2(Cursor &cursor, uint32_t version, RobloxUnionMesh &mesh, std::string &failure) {
			cursor.Skip(HASH);
			const uint32_t vertices = cursor.Word();
			const uint32_t stride = cursor.Word();
			if (cursor.Broken) return Fail(failure, "truncated header");
			if (stride != VERTEX_STRIDE) return Fail(failure, "vertex stride is not 84");
			if (!cursor.Has(vertices, VERTEX_STRIDE)) return Fail(failure, "vertex count exceeds the data");
			mesh.Positions.reserve(vertices);
			mesh.Normals.reserve(vertices);
			mesh.UVs.reserve(vertices);
			for (uint32_t i = 0; i < vertices; ++i) {
				mesh.Positions.push_back(cursor.Vector());
				mesh.Normals.push_back(cursor.Vector());
				const uint8_t r = cursor.Byte(), g = cursor.Byte(), b = cursor.Byte(), a = cursor.Byte();
				Colour(mesh, r, g, b, a);
				cursor.Skip(4);  // face id
				const float u = cursor.Real();
				mesh.UVs.push_back({u, cursor.Real()});
				cursor.Skip(VERTEX_STRIDE - 40);  // tangent and the two zeroed spans
			}
			const uint32_t indices = cursor.Word();
			if (cursor.Broken || !cursor.Has(indices, 4)) return Fail(failure, "index count exceeds the data");
			mesh.Indices.reserve(indices);
			for (uint32_t i = 0; i < indices; ++i)
				mesh.Indices.push_back(cursor.Word());
			if (version == 4) {
				const uint32_t extra = cursor.Word();
				if (cursor.Broken || !cursor.Has(extra, 4)) return Fail(failure, "trailing list exceeds the data");
				cursor.Skip(static_cast<size_t>(extra) * 4);
			}
			return true;
		}

		bool ReadVersion5(Cursor &cursor, RobloxUnionMesh &mesh, std::string &failure) {
			// Each per-vertex array must hold exactly one entry per position.
			const uint16_t vertices = cursor.Half();
			if (!cursor.Has(vertices, 12)) return Fail(failure, "position count exceeds the data");
			mesh.Positions.reserve(vertices);
			for (uint16_t i = 0; i < vertices; ++i)
				mesh.Positions.push_back(cursor.Vector());

			const auto expect = [&](uint16_t count, std::string_view what) {
				if (cursor.Broken || count != vertices) return Fail(failure, std::string(what) + " count differs from the position count");
				return true;
			};
			const uint16_t normals = cursor.Half();
			const uint32_t normalBytes = cursor.Word();
			if (!expect(normals, "normal") || normalBytes != uint32_t{normals} * 6 || !cursor.Has(normals, 6))
				return Fail(failure, "normals do not fit");
			mesh.Normals.reserve(vertices);
			for (uint16_t i = 0; i < vertices; ++i)
				mesh.Normals.push_back(cursor.Quantised());

			const uint16_t colours = cursor.Half();
			if (!expect(colours, "colour") || !cursor.Has(colours, 4)) return Fail(failure, "colours do not fit");
			for (uint16_t i = 0; i < vertices; ++i) {
				const uint8_t r = cursor.Byte(), g = cursor.Byte(), b = cursor.Byte(), a = cursor.Byte();
				Colour(mesh, r, g, b, a);
			}

			const uint16_t faceIds = cursor.Half();
			if (!expect(faceIds, "face id")) return false;
			cursor.Skip(faceIds);

			const uint16_t uvs = cursor.Half();
			if (!expect(uvs, "UV") || !cursor.Has(uvs, 8)) return Fail(failure, "UVs do not fit");
			mesh.UVs.reserve(vertices);
			for (uint16_t i = 0; i < vertices; ++i) {
				const float u = cursor.Real();
				mesh.UVs.push_back({u, cursor.Real()});
			}

			const uint16_t tangents = cursor.Half();
			const uint32_t tangentBytes = cursor.Word();
			if (!expect(tangents, "tangent") || tangentBytes != uint32_t{tangents} * 6) return Fail(failure, "tangents do not fit");
			cursor.Skip(tangentBytes);

			// Every index takes at least one byte, which bounds the count.
			const uint32_t indexCount = cursor.Word();
			const uint32_t indexBytes = cursor.Word();
			if (cursor.Broken || indexBytes > cursor.Remaining() || indexCount > indexBytes)
				return Fail(failure, "index data exceeds the mesh");
			std::vector<uint32_t> all;
			all.reserve(indexCount);
			{
				Cursor deltas = cursor;
				uint32_t running = 0;
				size_t used = 0;
				for (uint32_t i = 0; i < indexCount; ++i) {
					const uint8_t first = deltas.Byte();
					uint32_t offset = first;
					if (first >= 128) {
						const uint8_t middle = deltas.Byte();
						const uint8_t last = deltas.Byte();
						offset = (static_cast<uint32_t>(first - 128) << 16) | (static_cast<uint32_t>(middle) << 8) | last;
						used += 3;
					} else {
						if (first >= 64) offset = static_cast<uint32_t>(static_cast<int32_t>(first) - 128);
						used += 1;
					}
					running += offset;  // wraps, as the format intends
					all.push_back(running & 0x7FFFFFu);
				}
				if (deltas.Broken || used != indexBytes) return Fail(failure, "index deltas do not fill their data");
			}
			cursor.Skip(indexBytes);

			// Markers split the indices into levels of detail; the first range
			// is the full mesh.
			const uint8_t markers = cursor.Byte();
			if (markers < 2 || !cursor.Has(markers, 4)) return Fail(failure, "missing level-of-detail markers");
			std::vector<uint32_t> bounds(markers);
			for (auto &bound : bounds)
				bound = cursor.Word();
			if (bounds[0] > bounds[1] || bounds[1] > all.size()) return Fail(failure, "level-of-detail markers out of range");
			mesh.Indices.assign(all.begin() + bounds[0], all.begin() + bounds[1]);
			return true;
		}
	}

	bool ReadRobloxUnionMesh(std::span<const std::byte> meshData, RobloxUnionMesh &out, std::string &failure) {
		if (meshData.size() < HEADER) return Fail(failure, "shorter than its header");
		std::array<uint8_t, HEADER> header{};
		for (size_t i = 0; i < HEADER; ++i)
			header[i] = static_cast<uint8_t>(meshData[i]) ^ OBFUSCATION[i % OBFUSCATION.size()];
		if (std::memcmp(header.data(), "CSGMDL", 6) != 0) return Fail(failure, "not a CSGMDL mesh");
		const uint32_t version = header[6] | (header[7] << 8) | (header[8] << 16) | (static_cast<uint32_t>(header[9]) << 24);

		// Versions 2 and 4 are obfuscated all through; 5 only in its header.
		std::vector<uint8_t> bytes(meshData.size());
		for (size_t i = 0; i < bytes.size(); ++i) {
			const auto value = static_cast<uint8_t>(meshData[i]);
			const bool obfuscated = i < HEADER || version == 2 || version == 4;
			bytes[i] = obfuscated ? value ^ OBFUSCATION[i % OBFUSCATION.size()] : value;
		}

		RobloxUnionMesh mesh;
		mesh.Version = version;
		Cursor cursor(bytes, HEADER);
		bool read = false;
		if (version == 2 || version == 4) read = ReadVersion2(cursor, version, mesh, failure);
		else if (version == 5) read = ReadVersion5(cursor, mesh, failure);
		else return Fail(failure, "unsupported CSGMDL version " + std::to_string(version));
		if (!read) return false;
		if (cursor.Broken) return Fail(failure, "truncated");
		if (!cursor.AtEnd()) return Fail(failure, "unread bytes after the mesh");
		if (mesh.Indices.size() % 3 != 0) return Fail(failure, "index count is not whole triangles");
		for (const uint32_t index : mesh.Indices)
			if (index >= mesh.Positions.size()) return Fail(failure, "an index names a vertex past the last");
		out = std::move(mesh);
		return true;
	}
}
