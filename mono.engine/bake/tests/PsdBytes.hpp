#pragma once

// Writes small Photoshop files from Adobe's published layout, for the suite that
// reads them back and for the seeds of the import fuzzer. Layers are not
// written, because the reader takes only the sign of their count.

#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::bake::testing {

	struct PsdShape {
		uint16_t Mode = 3;
		uint16_t Depth = 8;
		bool Packed = false;
		bool Large = false;
		bool Transparent = false;
		bool Flattened = true;
	};

	inline constexpr uint32_t PSD_WIDTH = 5;
	inline constexpr uint32_t PSD_HEIGHT = 3;

	inline void Big(std::vector<std::byte> &out, uint64_t value, size_t width) {
		for (size_t byte = width; byte-- > 0;)
			out.push_back(static_cast<std::byte>(value >> (byte * 8)));
	}

	// `planes` holds one byte a pixel for every channel.
	inline std::vector<std::byte>
	WritePsd(const PsdShape &shape, const std::vector<std::vector<uint8_t>> &planes) {
		std::vector<std::byte> out;
		Big(out, 0x38425053, 4);
		Big(out, shape.Large ? 2 : 1, 2);
		Big(out, 0, 6);
		Big(out, planes.size(), 2);
		Big(out, PSD_HEIGHT, 4);
		Big(out, PSD_WIDTH, 4);
		Big(out, shape.Depth, 2);
		Big(out, shape.Mode, 2);
		if (shape.Mode == 2) {
			// Index i is (i, 255 - i, 7).
			Big(out, 768, 4);
			for (uint32_t index = 0; index < 256; index++)
				Big(out, index, 1);
			for (uint32_t index = 0; index < 256; index++)
				Big(out, 255 - index, 1);
			for (uint32_t index = 0; index < 256; index++)
				Big(out, 7, 1);
		} else {
			Big(out, 0, 4);
		}
		// One resource with an odd name and an odd size before the one read.
		Big(out, 4 + 2 + 4 + 4 + 4 + 4 + 2 + 2 + 4 + 6, 4);
		Big(out, 0x3842494D, 4);
		Big(out, 1005, 2);
		Big(out, 0x03414243, 4);
		Big(out, 3, 4);
		Big(out, 0x01020300, 4);
		Big(out, 0x3842494D, 4);
		Big(out, 1057, 2);
		Big(out, 0, 2);
		Big(out, 5, 4);
		Big(out, 1, 4);
		Big(out, shape.Flattened ? 1 : 0, 1);
		Big(out, 0, 1);
		if (shape.Transparent) {
			Big(out, (shape.Large ? 8 : 4) + 2, shape.Large ? 8 : 4);
			Big(out, 2, shape.Large ? 8 : 4);
			Big(out, 0xFFFF, 2);
		} else {
			Big(out, 0, shape.Large ? 8 : 4);
		}
		Big(out, shape.Packed ? 1 : 0, 2);
		std::vector<std::vector<std::byte>> rows;
		for (const auto &plane : planes)
			for (uint32_t y = 0; y < PSD_HEIGHT; y++) {
				std::vector<std::byte> row;
				for (uint32_t x = 0; x < PSD_WIDTH; x++) {
					const uint8_t value = plane[y * PSD_WIDTH + x];
					if (shape.Depth == 8)
						Big(row, value, 1);
					else if (shape.Depth == 16)
						Big(row, value * 257u, 2);
					else
						Big(row, std::bit_cast<uint32_t>(value / 255.0f), 4);
				}
				rows.push_back(std::move(row));
			}
		if (shape.Packed) {
			for (std::vector<std::byte> &row : rows) {
				// Literals, a no-op byte, then a run of the last byte twice.
				std::vector<std::byte> packed;
				Big(packed, row.size() - 3, 1);
				packed.insert(packed.end(), row.begin(), row.end() - 2);
				Big(packed, 0x80, 1);
				if (row[row.size() - 1] == row[row.size() - 2]) {
					Big(packed, 0xFF, 1);
					packed.push_back(row.back());
				} else {
					Big(packed, 1, 1);
					packed.insert(packed.end(), row.end() - 2, row.end());
				}
				row = std::move(packed);
			}
			for (const auto &row : rows)
				Big(out, row.size(), shape.Large ? 4 : 2);
		}
		for (const auto &row : rows)
			out.insert(out.end(), row.begin(), row.end());
		return out;
	}

	inline std::vector<std::vector<uint8_t>> Planes(size_t count) {
		std::vector<std::vector<uint8_t>> out(count);
		for (size_t plane = 0; plane < count; plane++)
			for (uint32_t at = 0; at < PSD_WIDTH * PSD_HEIGHT; at++)
				out[plane].push_back(static_cast<uint8_t>(at * 17 + plane * 40));
		return out;
	}
}
