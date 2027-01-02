#include "MeshPacking.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <vector>

namespace engine::assets::detail {

	namespace {
		// What the vertex streams hold, in the byte before them.
		constexpr uint8_t HAS_JOINTS = 1;
		constexpr uint8_t WIDE_TEXCOORDS = 2;

		constexpr float STEPS = 65535.0f;

		// Past this many repeats a 16-bit coordinate is coarser than a texel of a
		// 4096 texture tiled once a unit, so floats are kept.
		constexpr float MAXIMUM_PACKED_TEXCOORDS = 8.0f;

		// The lowest value and the size of one 16-bit axis.
		struct PackedAxis {
			float Least = 0.0f;
			float Extent = 0.0f;

			uint16_t Pack(float value) const {
				if (!(Extent > 0.0f)) return 0;
				return static_cast<uint16_t>(
					std::lround(std::clamp((value - Least) / Extent, 0.0f, 1.0f) * STEPS)
				);
			}
			float Unpack(uint16_t value) const {
				return Least + Extent * (static_cast<float>(value) / STEPS);
			}
		};

		PackedAxis AxisOf(const std::vector<MeshVertex> &vertices, auto &&value) {
			float least = value(vertices.front());
			float most = least;
			for (const MeshVertex &vertex : vertices) {
				least = std::min(least, value(vertex));
				most = std::max(most, value(vertex));
			}
			return {least, most - least};
		}

		// Folds the unit sphere onto a square: Cigolle and others, "A Survey of
		// Efficient Representations for Independent Unit Vectors" (2014). A normal
		// with no length keeps none, which the two lowest numbers stand for.
		constexpr int16_t NO_NORMAL = -32768;

		std::array<int16_t, 2> PackNormal(const float *normal) {
			const float sum = std::abs(normal[0]) + std::abs(normal[1]) + std::abs(normal[2]);
			if (!(sum > 0.0f) || !std::isfinite(sum)) return {NO_NORMAL, NO_NORMAL};
			float x = normal[0] / sum;
			float y = normal[1] / sum;
			if (normal[2] < 0.0f) {
				const float folded = (1.0f - std::abs(y)) * (x >= 0.0f ? 1.0f : -1.0f);
				y = (1.0f - std::abs(x)) * (y >= 0.0f ? 1.0f : -1.0f);
				x = folded;
			}
			return {
				static_cast<int16_t>(std::lround(std::clamp(x, -1.0f, 1.0f) * 32767.0f)),
				static_cast<int16_t>(std::lround(std::clamp(y, -1.0f, 1.0f) * 32767.0f))
			};
		}

		void UnpackNormal(int16_t packedX, int16_t packedY, float *normal) {
			if (packedX == NO_NORMAL && packedY == NO_NORMAL) {
				normal[0] = normal[1] = normal[2] = 0.0f;
				return;
			}
			float x = std::max(static_cast<float>(packedX) / 32767.0f, -1.0f);
			float y = std::max(static_cast<float>(packedY) / 32767.0f, -1.0f);
			const float z = 1.0f - std::abs(x) - std::abs(y);
			if (z < 0.0f) {
				const float unfolded = (1.0f - std::abs(y)) * (x >= 0.0f ? 1.0f : -1.0f);
				y = (1.0f - std::abs(x)) * (y >= 0.0f ? 1.0f : -1.0f);
				x = unfolded;
			}
			const float length = std::sqrt(x * x + y * y + z * z);
			normal[0] = x / length;
			normal[1] = y / length;
			normal[2] = z / length;
		}

		// One 16-bit number a vertex, as differences with the sign folded into the
		// low bit. All low bytes, then all high ones.
		class StreamWriter {
		  public:
			StreamWriter(core::ByteWriter &writer, size_t count) : Writer(writer), Low(count), High(count) {}

			void Write(auto &&valueAt) {
				uint16_t last = 0;
				for (size_t at = 0; at < Low.size(); at++) {
					const uint16_t value = valueAt(at);
					const int16_t step = static_cast<int16_t>(static_cast<uint16_t>(value - last));
					const uint16_t folded = static_cast<uint16_t>(
						(static_cast<uint32_t>(step) << 1) ^ static_cast<uint32_t>(step >> 15)
					);
					Low[at] = static_cast<std::byte>(folded);
					High[at] = static_cast<std::byte>(folded >> 8);
					last = value;
				}
				Writer.WriteRaw(Low.data(), Low.size());
				Writer.WriteRaw(High.data(), High.size());
			}

		  private:
			core::ByteWriter &Writer;
			std::vector<std::byte> Low;
			std::vector<std::byte> High;
		};

		bool ReadStream(core::ByteReader &reader, size_t count, auto &&store) {
			const std::span<const std::byte> bytes = reader.ReadRawView(count * 2);
			if (reader.Failed()) return false;
			uint16_t last = 0;
			for (size_t at = 0; at < count; at++) {
				const uint32_t folded =
					std::to_integer<uint32_t>(bytes[at]) | std::to_integer<uint32_t>(bytes[count + at]) << 8;
				last = static_cast<uint16_t>(last + ((folded >> 1) ^ (0u - (folded & 1u))));
				store(at, last);
			}
			return true;
		}
	}

	void PackGeometry(core::ByteWriter &writer, const MeshData &data) {
		const std::vector<MeshVertex> &vertices = data.Vertices;
		std::array<PackedAxis, 3> places;
		for (size_t axis = 0; axis < 3; axis++)
			places[axis] =
				AxisOf(vertices, [axis](const MeshVertex &vertex) { return vertex.Position[axis]; });
		std::array<PackedAxis, 2> coordinates;
		for (size_t axis = 0; axis < 2; axis++)
			coordinates[axis] =
				AxisOf(vertices, [axis](const MeshVertex &vertex) { return vertex.TexCoord[axis]; });
		const bool jointed = std::any_of(vertices.begin(), vertices.end(), [](const MeshVertex &vertex) {
			return std::any_of(vertex.Weights, vertex.Weights + 4, [](uint16_t weight) {
				return weight != 0;
			});
		});
		// Written so that an extent past any float is wide too.
		const bool wide =
			!(coordinates[0].Extent <= MAXIMUM_PACKED_TEXCOORDS &&
			  coordinates[1].Extent <= MAXIMUM_PACKED_TEXCOORDS);

		writer.WriteUInt8(static_cast<uint8_t>((jointed ? HAS_JOINTS : 0) | (wide ? WIDE_TEXCOORDS : 0)));
		for (const PackedAxis &axis : places) {
			writer.WriteFloat(axis.Least);
			writer.WriteFloat(axis.Extent);
		}
		if (!wide)
			for (const PackedAxis &axis : coordinates) {
				writer.WriteFloat(axis.Least);
				writer.WriteFloat(axis.Extent);
			}

		StreamWriter stream(writer, vertices.size());
		for (size_t axis = 0; axis < 3; axis++)
			stream.Write([&](size_t at) { return places[axis].Pack(vertices[at].Position[axis]); });
		for (size_t axis = 0; axis < 2; axis++)
			stream.Write([&](size_t at) {
				return static_cast<uint16_t>(PackNormal(vertices[at].Normal)[axis]);
			});
		if (wide) {
			for (const MeshVertex &vertex : vertices) {
				writer.WriteFloat(vertex.TexCoord[0]);
				writer.WriteFloat(vertex.TexCoord[1]);
			}
		} else {
			for (size_t axis = 0; axis < 2; axis++)
				stream.Write([&](size_t at) { return coordinates[axis].Pack(vertices[at].TexCoord[axis]); });
		}
		if (jointed)
			for (size_t influence = 0; influence < 4; influence++) {
				// An entry with no weight names no joint, so whatever it held is
				// not worth a byte.
				stream.Write([&](size_t at) {
					return vertices[at].Weights[influence] == 0 ? uint16_t{0}
																: vertices[at].Joints[influence];
				});
				stream.Write([&](size_t at) { return vertices[at].Weights[influence]; });
			}

		uint32_t highest = 0;
		for (const uint32_t index : data.Indices) {
			// Zero when the index is the next one never seen, which a mesh in
			// fetch order asks for again and again.
			const int64_t back = static_cast<int64_t>(highest) - static_cast<int64_t>(index);
			uint64_t folded = static_cast<uint64_t>(back < 0 ? -back * 2 - 1 : back * 2);
			while (folded >= 0x80) {
				writer.WriteUInt8(static_cast<uint8_t>(folded | 0x80));
				folded >>= 7;
			}
			writer.WriteUInt8(static_cast<uint8_t>(folded));
			highest = std::max(highest, index + 1);
		}
	}

	bool UnpackGeometry(core::ByteReader &reader, uint32_t vertexCount, uint32_t indexCount, MeshData &out) {
		const uint8_t kind = reader.ReadUInt8();
		if (reader.Failed() || (kind & ~(HAS_JOINTS | WIDE_TEXCOORDS)) != 0) return false;
		const bool jointed = (kind & HAS_JOINTS) != 0;
		const bool wide = (kind & WIDE_TEXCOORDS) != 0;
		const auto axis = [&reader](PackedAxis &made) {
			made.Least = reader.ReadFloat();
			made.Extent = reader.ReadFloat();
			// The far end has to be a number too, or a vertex there is not one.
			return std::isfinite(made.Least) && made.Extent >= 0.0f &&
				   std::isfinite(made.Least + made.Extent);
		};
		std::array<PackedAxis, 3> places;
		std::array<PackedAxis, 2> coordinates;
		for (PackedAxis &place : places)
			if (!axis(place)) return false;
		if (!wide)
			for (PackedAxis &coordinate : coordinates)
				if (!axis(coordinate)) return false;

		const uint64_t vertexBytes = 10u + (wide ? 8u : 4u) + (jointed ? 16u : 0u);
		// An index takes a byte at least.
		if (reader.Failed() || vertexBytes * vertexCount + indexCount > reader.Remaining()) return false;

		out.Vertices.resize(vertexCount);
		std::vector<MeshVertex> &vertices = out.Vertices;
		for (size_t at = 0; at < 3; at++)
			if (!ReadStream(reader, vertexCount, [&](size_t vertex, uint16_t value) {
					vertices[vertex].Position[at] = places[at].Unpack(value);
				}))
				return false;
		std::vector<int16_t> folded(vertexCount);
		if (!ReadStream(
				reader,
				vertexCount,
				[&](size_t vertex, uint16_t value) { folded[vertex] = static_cast<int16_t>(value); }
			) ||
			!ReadStream(reader, vertexCount, [&](size_t vertex, uint16_t value) {
				UnpackNormal(folded[vertex], static_cast<int16_t>(value), vertices[vertex].Normal);
			}))
			return false;
		if (wide) {
			for (MeshVertex &vertex : vertices) {
				vertex.TexCoord[0] = reader.ReadFloat();
				vertex.TexCoord[1] = reader.ReadFloat();
			}
		} else {
			for (size_t at = 0; at < 2; at++)
				if (!ReadStream(reader, vertexCount, [&](size_t vertex, uint16_t value) {
						vertices[vertex].TexCoord[at] = coordinates[at].Unpack(value);
					}))
					return false;
		}
		if (jointed)
			for (size_t influence = 0; influence < 4; influence++)
				if (!ReadStream(
						reader,
						vertexCount,
						[&](size_t vertex, uint16_t value) { vertices[vertex].Joints[influence] = value; }
					) ||
					!ReadStream(reader, vertexCount, [&](size_t vertex, uint16_t value) {
						vertices[vertex].Weights[influence] = value;
					}))
					return false;

		out.Indices.resize(indexCount);
		uint32_t highest = 0;
		for (uint32_t &index : out.Indices) {
			uint64_t value = 0;
			for (uint32_t shift = 0;; shift += 7) {
				const uint8_t byte = reader.ReadUInt8();
				// Five bytes hold any index either way from any other.
				if (reader.Failed() || shift > 28) return false;
				value |= static_cast<uint64_t>(byte & 0x7F) << shift;
				if ((byte & 0x80) == 0) break;
			}
			const int64_t back =
				(value & 1) != 0 ? -static_cast<int64_t>(value / 2 + 1) : static_cast<int64_t>(value / 2);
			const int64_t place = static_cast<int64_t>(highest) - back;
			if (place < 0 || place >= static_cast<int64_t>(vertexCount)) return false;
			index = static_cast<uint32_t>(place);
			highest = std::max(highest, index + 1);
		}
		return !reader.Failed();
	}
}
