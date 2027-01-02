#include <engine/assets/TextureBlocks.hpp>

#include <algorithm>
#include <array>
#include <utility>

namespace engine::assets {

	namespace {
		// Sixteen decoded pixels, row by row.
		using BlockPixels = std::array<std::array<uint8_t, 4>, 16>;

		uint64_t Word(const std::byte *from, size_t bytes) {
			uint64_t value = 0;
			for (size_t at = 0; at < bytes; at++)
				value |= std::to_integer<uint64_t>(from[at]) << (at * 8);
			return value;
		}

		// A 128-bit block read from its lowest bit.
		struct BlockBits {
			uint64_t Low;
			uint64_t High;

			uint32_t Take(uint32_t at, uint32_t count) const {
				uint64_t value = at < 64 ? Low >> at : High >> (at - 64);
				if (at < 64 && at + count > 64) value |= High << (64 - at);
				return static_cast<uint32_t>(value & ((uint64_t{1} << count) - 1));
			}
		};

		uint8_t Widen(uint32_t value, uint32_t bits) {
			return static_cast<uint8_t>((value << (8 - bits)) | (value >> (2 * bits - 8)));
		}

		void DecodeBc1(const std::byte *block, BlockPixels &out) {
			const uint32_t first = static_cast<uint32_t>(Word(block, 2));
			const uint32_t second = static_cast<uint32_t>(Word(block + 2, 2));
			std::array<std::array<uint8_t, 4>, 4> colours{};
			for (size_t end = 0; end < 2; end++) {
				const uint32_t packed = end == 0 ? first : second;
				colours[end] = {
					Widen(packed >> 11, 5), Widen((packed >> 5) & 63u, 6), Widen(packed & 31u, 5), 255
				};
			}
			for (size_t channel = 0; channel < 3; channel++) {
				const uint32_t a = colours[0][channel];
				const uint32_t b = colours[1][channel];
				if (first > second) {
					colours[2][channel] = static_cast<uint8_t>((2 * a + b + 1) / 3);
					colours[3][channel] = static_cast<uint8_t>((a + 2 * b + 1) / 3);
				} else {
					colours[2][channel] = static_cast<uint8_t>((a + b + 1) / 2);
				}
			}
			colours[2][3] = 255;
			colours[3][3] = first > second ? 255 : 0;
			const uint32_t indices = static_cast<uint32_t>(Word(block + 4, 4));
			for (size_t pixel = 0; pixel < 16; pixel++)
				out[pixel] = colours[(indices >> (pixel * 2)) & 3u];
		}

		void DecodeBc4(const std::byte *block, BlockPixels &out) {
			const uint32_t first = std::to_integer<uint32_t>(block[0]);
			const uint32_t second = std::to_integer<uint32_t>(block[1]);
			std::array<uint8_t, 8> values{static_cast<uint8_t>(first), static_cast<uint8_t>(second)};
			if (first > second) {
				for (uint32_t step = 1; step < 7; step++)
					values[step + 1] = static_cast<uint8_t>(((7 - step) * first + step * second + 3) / 7);
			} else {
				for (uint32_t step = 1; step < 5; step++)
					values[step + 1] = static_cast<uint8_t>(((5 - step) * first + step * second + 2) / 5);
				values[6] = 0;
				values[7] = 255;
			}
			const uint64_t indices = Word(block + 2, 6);
			for (size_t pixel = 0; pixel < 16; pixel++)
				out[pixel][0] = values[(indices >> (pixel * 3)) & 7u];
		}

		bool DecodeBc7(const std::byte *block, BlockPixels &out) {
			const BlockBits bits{Word(block, 8), Word(block + 8, 8)};
			// Six zeros and a one name mode 6: one pair of endpoints, seven bits a
			// channel and one shared low bit each, four bits a pixel.
			if (bits.Take(0, 7) != 0x40) return false;
			static constexpr std::array<uint32_t, 16> WEIGHTS = {
				0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64
			};
			std::array<std::array<uint32_t, 4>, 2> ends{};
			for (uint32_t channel = 0; channel < 4; channel++)
				for (uint32_t end = 0; end < 2; end++)
					ends[end][channel] =
						bits.Take(7 + channel * 14 + end * 7, 7) << 1 | bits.Take(63 + end, 1);
			uint32_t at = 65;
			for (size_t pixel = 0; pixel < 16; pixel++) {
				// The first index is below eight, so its top bit is not stored.
				const uint32_t width = pixel == 0 ? 3 : 4;
				const uint32_t weight = WEIGHTS[bits.Take(at, width)];
				at += width;
				for (size_t channel = 0; channel < 4; channel++)
					out[pixel][channel] = static_cast<uint8_t>(
						((64 - weight) * ends[0][channel] + weight * ends[1][channel] + 32) >> 6
					);
			}
			return true;
		}

		bool DecodeAstc(const std::byte *block, bool encoded, BlockPixels &out) {
			const BlockBits bits{Word(block, 8), Word(block + 8, 8)};
			// A four by four weight grid with three bits a weight and three
			// channels, or two bits and four. One partition either way.
			const uint32_t mode = bits.Take(0, 11);
			const uint32_t kind = bits.Take(13, 4);
			const bool alpha = mode == 0x42 && kind == 12;
			if (bits.Take(11, 2) != 0 || (!alpha && !(mode == 0x53 && kind == 8))) return false;
			const uint32_t channels = alpha ? 4 : 3;
			const uint32_t width = alpha ? 2 : 3;
			std::array<std::array<uint32_t, 4>, 2> ends{{{0, 0, 0, 255}, {0, 0, 0, 255}}};
			for (uint32_t channel = 0; channel < channels; channel++)
				for (uint32_t end = 0; end < 2; end++)
					ends[end][channel] = bits.Take(17 + (channel * 2 + end) * 8, 8);
			// The second end must be the brighter one. The other order means a
			// transform the encoder never asks for.
			if (ends[1][0] + ends[1][1] + ends[1][2] < ends[0][0] + ends[0][1] + ends[0][2]) return false;
			for (auto &end : ends)
				for (uint32_t &value : end)
					value = encoded ? value << 8 | 0x80 : value << 8 | value;
			for (uint32_t pixel = 0; pixel < 16; pixel++) {
				// Weights fill the block from its top bit down, each one reversed.
				uint32_t stored = 0;
				for (uint32_t bit = 0; bit < width; bit++)
					stored |= bits.Take(127 - pixel * width - bit, 1) << bit;
				uint32_t weight = width == 3 ? stored << 3 | stored : stored * 21;
				weight += weight > 32 ? 1 : 0;
				for (size_t channel = 0; channel < 4; channel++)
					out[pixel][channel] = static_cast<uint8_t>(
						(((64 - weight) * ends[0][channel] + weight * ends[1][channel] + 32) >> 6) >> 8
					);
			}
			return true;
		}
	}

	bool DecodeLevel(
		TextureFormat format,
		uint32_t width,
		uint32_t height,
		std::span<const std::byte> blocks,
		std::span<std::byte> pixels
	) {
		const size_t block = BytesPerBlock(format);
		if (block == 0 || width == 0 || height == 0 || width > Texture::MAXIMUM_DIMENSION ||
			height > Texture::MAXIMUM_DIMENSION || blocks.size() != LevelBytes(format, width, height) ||
			pixels.size() != LevelBytes(DecodedFormat(format), width, height))
			return false;
		const size_t stride = BytesPerPixel(DecodedFormat(format));
		const std::byte *from = blocks.data();
		BlockPixels decoded{};
		for (uint32_t top = 0; top < height; top += 4)
			for (uint32_t left = 0; left < width; left += 4, from += block) {
				switch (format) {
				case TextureFormat::BC1_SRGB:
				case TextureFormat::BC1_UNORM:
					DecodeBc1(from, decoded);
					break;
				case TextureFormat::BC4_UNORM:
					DecodeBc4(from, decoded);
					break;
				case TextureFormat::BC7_SRGB:
				case TextureFormat::BC7_UNORM:
					if (!DecodeBc7(from, decoded)) return false;
					break;
				default:
					if (!DecodeAstc(from, IsSRGB(format), decoded)) return false;
					break;
				}
				const uint32_t rows = std::min(4u, height - top);
				const uint32_t columns = std::min(4u, width - left);
				for (uint32_t row = 0; row < rows; row++)
					for (uint32_t column = 0; column < columns; column++)
						for (size_t channel = 0; channel < stride; channel++)
							pixels[((size_t{top} + row) * width + left + column) * stride + channel] =
								std::byte{decoded[row * 4 + column][channel]};
			}
		return true;
	}

	bool DecodeBlocks(const TextureData &source, TextureData &out) {
		if (!source.IsValid()) return false;
		if (BytesPerBlock(source.Format) == 0) {
			out = source;
			return true;
		}
		TextureData decoded;
		decoded.Width = source.Width;
		decoded.Height = source.Height;
		decoded.Format = DecodedFormat(source.Format);
		decoded.FlipbookSide = source.FlipbookSide;
		decoded.FlipbookFrames = source.FlipbookFrames;
		decoded.FlipbookFrameRate = source.FlipbookFrameRate;
		decoded.FlipbookFrameDurations = source.FlipbookFrameDurations;
		decoded.Mips.resize(source.Mips.size());
		for (uint32_t level = 0; level < source.LevelCount(); level++) {
			const uint32_t width = MipExtent(source.Width, level);
			const uint32_t height = MipExtent(source.Height, level);
			std::vector<std::byte> &pixels = level == 0 ? decoded.Pixels : decoded.Mips[level - 1];
			pixels.resize(static_cast<size_t>(LevelBytes(decoded.Format, width, height)));
			if (!DecodeLevel(
					source.Format, width, height, level == 0 ? source.Pixels : source.Mips[level - 1], pixels
				))
				return false;
		}
		out = std::move(decoded);
		return true;
	}
}
