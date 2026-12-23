#include "Decoders.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <miniz.h>
#include <string>
#include <vector>

namespace engine::bake {

	namespace {
		// Adobe's colour mode numbers.
		constexpr uint16_t MODE_GREY = 1;
		constexpr uint16_t MODE_INDEXED = 2;
		constexpr uint16_t MODE_RGB = 3;
		constexpr uint16_t MODE_CMYK = 4;

		// Image resource 1057 says whether the flattened picture is real.
		constexpr uint16_t RESOURCE_VERSION = 1057;

		// Big-endian reads that cannot pass the end.
		class PsdCursor {
		  public:
			explicit PsdCursor(std::span<const std::byte> bytes) : Bytes(bytes) {}

			bool Failed() const {
				return Broken;
			}
			size_t Remaining() const {
				return Broken ? 0 : Bytes.size() - Offset;
			}
			uint64_t Big(size_t width) {
				if (Remaining() < width) {
					Broken = true;
					return 0;
				}
				uint64_t value = 0;
				for (size_t at = 0; at < width; at++)
					value = (value << 8) | std::to_integer<uint64_t>(Bytes[Offset + at]);
				Offset += width;
				return value;
			}
			std::span<const std::byte> Take(uint64_t count) {
				if (count > Remaining()) {
					Broken = true;
					return {};
				}
				const auto taken = Bytes.subspan(Offset, static_cast<size_t>(count));
				Offset += static_cast<size_t>(count);
				return taken;
			}

		  private:
			std::span<const std::byte> Bytes;
			size_t Offset = 0;
			bool Broken = false;
		};

		// One PackBits row. The row must fill exactly.
		bool UnpackRow(std::span<const std::byte> packed, std::span<std::byte> row) {
			size_t at = 0;
			size_t out = 0;
			while (at < packed.size() && out < row.size()) {
				const int8_t head = static_cast<int8_t>(packed[at++]);
				if (head == -128) continue;
				if (head >= 0) {
					const size_t count = static_cast<size_t>(head) + 1;
					if (packed.size() - at < count || row.size() - out < count) return false;
					std::copy_n(
						packed.begin() + static_cast<std::ptrdiff_t>(at),
						count,
						row.begin() + static_cast<std::ptrdiff_t>(out)
					);
					at += count;
					out += count;
				} else {
					const size_t count = static_cast<size_t>(1 - head);
					if (at >= packed.size() || row.size() - out < count) return false;
					std::fill_n(row.begin() + static_cast<std::ptrdiff_t>(out), count, packed[at++]);
					out += count;
				}
			}
			return out == row.size();
		}

		// One stored sample as eight bits. Sixteen bit samples round, and 32 bit
		// ones are linear light that is encoded for the eight-bit result.
		uint8_t Sample(const std::byte *from, uint16_t depth, bool colour) {
			const uint32_t high = std::to_integer<uint32_t>(from[0]);
			if (depth == 8) return static_cast<uint8_t>(high);
			const uint32_t half = (high << 8) | std::to_integer<uint32_t>(from[1]);
			if (depth == 16) return static_cast<uint8_t>((half * 255u + 32767u) / 65535u);
			const uint32_t bits =
				(half << 16) | (std::to_integer<uint32_t>(from[2]) << 8) | std::to_integer<uint32_t>(from[3]);
			float value = 0.0f;
			std::memcpy(&value, &bits, 4);
			if (!(value > 0.0f)) return 0;
			if (value >= 1.0f) return 255;
			if (colour)
				value = value <= 0.0031308f ? value * 12.92f : 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
			return static_cast<uint8_t>(std::lround(value * 255.0f));
		}
	}

	bool ReadPsd(std::span<const std::byte> bytes, assets::TextureData &out, std::string &failure) {
		const auto refuse = [&failure](std::string reason) {
			failure = "psd: " + std::move(reason);
			return false;
		};
		PsdCursor cursor(bytes);
		const uint64_t magic = cursor.Big(4);
		const uint64_t version = cursor.Big(2);
		(void)cursor.Take(6);
		const uint16_t channels = static_cast<uint16_t>(cursor.Big(2));
		const uint32_t height = static_cast<uint32_t>(cursor.Big(4));
		const uint32_t width = static_cast<uint32_t>(cursor.Big(4));
		const uint16_t depth = static_cast<uint16_t>(cursor.Big(2));
		const uint16_t mode = static_cast<uint16_t>(cursor.Big(2));
		if (cursor.Failed() || magic != 0x38425053 || (version != 1 && version != 2))
			return refuse("not a Photoshop file");
		const bool large = version == 2;
		if (width == 0 || height == 0 || width > assets::Texture::MAXIMUM_DIMENSION ||
			height > assets::Texture::MAXIMUM_DIMENSION)
			return refuse(
				"the canvas is " + std::to_string(width) + " by " + std::to_string(height) +
				" and the most is 16384 a side"
			);
		if (channels == 0 || channels > 56) return refuse("states no channels");
		if (depth != 8 && depth != 16 && depth != 32)
			return refuse(std::to_string(depth) + " bits a channel is not supported; save it at 8, 16 or 32");
		uint16_t needed = 0;
		switch (mode) {
		case MODE_GREY:
		case MODE_INDEXED:
			needed = 1;
			break;
		case MODE_RGB:
			needed = 3;
			break;
		case MODE_CMYK:
			needed = 4;
			break;
		default:
			return refuse("this colour mode is not supported; convert it to RGB");
		}
		if (channels < needed) return refuse("holds fewer channels than its colour mode has");
		if (mode == MODE_INDEXED && depth != 8) return refuse("an indexed image must be 8 bits");

		const std::span<const std::byte> palette = cursor.Take(cursor.Big(4));
		if (mode == MODE_INDEXED && palette.size() != 768) return refuse("the palette is not 256 colours");

		PsdCursor resources(cursor.Take(cursor.Big(4)));
		while (resources.Remaining() >= 12) {
			if (resources.Big(4) != 0x3842494D) break; // "8BIM"
			const uint16_t id = static_cast<uint16_t>(resources.Big(2));
			// A Pascal string padded so that its length byte and text are even.
			const uint64_t name = resources.Big(1);
			(void)resources.Take(name + (name % 2 == 0 ? 1 : 0));
			const uint64_t size = resources.Big(4);
			PsdCursor body(resources.Take(size));
			if (size % 2 == 1) (void)resources.Take(1);
			if (id == RESOURCE_VERSION && size >= 5) {
				(void)body.Big(4);
				if (body.Big(1) == 0)
					return refuse(
						"was saved without its flattened image; save it again with Maximize Compatibility on"
					);
			}
		}

		// The layer count is negative when the first extra channel of the
		// flattened image is its transparency, and positive when that channel is
		// a mask somebody saved.
		PsdCursor layers(cursor.Take(cursor.Big(large ? 8 : 4)));
		bool transparent = false;
		if (layers.Remaining() > 0) {
			const uint64_t info = layers.Big(large ? 8 : 4);
			if (info >= 2) transparent = static_cast<int16_t>(layers.Big(2)) < 0;
		}
		if (cursor.Failed()) return refuse("ends before its image");

		const uint16_t compression = static_cast<uint16_t>(cursor.Big(2));
		const uint64_t sampleBytes = depth / 8;
		const uint64_t rowBytes = uint64_t{width} * sampleBytes;
		const uint64_t planeBytes = rowBytes * height;
		const uint16_t planes = static_cast<uint16_t>(
			std::min<uint32_t>(channels, needed + (transparent && mode != MODE_INDEXED ? 1u : 0u))
		);

		std::vector<std::byte> samples;
		std::span<const std::byte> plain;
		const uint64_t wanted = planeBytes * planes;
		if (compression == 0) {
			plain = cursor.Take(wanted);
			if (cursor.Failed()) return refuse("the flattened image ends early");
		} else if (compression == 1) {
			const uint64_t rows = uint64_t{height} * channels;
			const size_t countBytes = large ? 4 : 2;
			if (cursor.Remaining() / countBytes < rows) return refuse("the row table ends early");
			std::vector<uint32_t> counts(static_cast<size_t>(rows));
			for (uint32_t &count : counts)
				count = static_cast<uint32_t>(cursor.Big(countBytes));
			// Two bytes make at most 128, so a canvas its bytes cannot fill is
			// refused before it is allocated.
			if (wanted / 64 > cursor.Remaining()) return refuse("the flattened image ends early");
			samples.resize(static_cast<size_t>(wanted));
			for (uint64_t row = 0; row < uint64_t{height} * planes; row++) {
				const auto packed = cursor.Take(counts[static_cast<size_t>(row)]);
				if (cursor.Failed() ||
					!UnpackRow(
						packed,
						std::span(samples).subspan(
							static_cast<size_t>(row * rowBytes), static_cast<size_t>(rowBytes)
						)
					))
					return refuse(
						"row " + std::to_string(row % height) + " of the flattened image is damaged"
					);
			}
			plain = samples;
		} else {
			return refuse("the flattened image uses a compression only layers may");
		}

		assets::TextureData image;
		image.Width = width;
		image.Height = height;
		image.Pixels.resize(size_t{width} * height * 4);
		const auto sample = [&](size_t plane, size_t pixel, bool colour) {
			return Sample(plain.data() + plane * planeBytes + pixel * sampleBytes, depth, colour);
		};
		for (size_t pixel = 0; pixel < size_t{width} * height; pixel++) {
			std::array<uint8_t, 4> rgba{0, 0, 0, 255};
			switch (mode) {
			case MODE_GREY:
				rgba[0] = rgba[1] = rgba[2] = sample(0, pixel, true);
				break;
			case MODE_INDEXED: {
				const size_t index = std::to_integer<size_t>(plain[pixel]);
				for (size_t channel = 0; channel < 3; channel++)
					rgba[channel] = std::to_integer<uint8_t>(palette[channel * 256 + index]);
				break;
			}
			case MODE_CMYK: {
				// Stored inverted: 255 is no ink. With no profile applied this is
				// the plain product.
				const uint32_t key = sample(3, pixel, false);
				for (size_t channel = 0; channel < 3; channel++)
					rgba[channel] = static_cast<uint8_t>((sample(channel, pixel, false) * key + 127u) / 255u);
				break;
			}
			default:
				for (size_t channel = 0; channel < 3; channel++)
					rgba[channel] = sample(channel, pixel, true);
				break;
			}
			if (planes > needed) {
				// The flattened colours of a transparent document are blended
				// onto white. Undoing it gives the straight colour a texture holds.
				const uint32_t alpha = sample(needed, pixel, false);
				rgba[3] = static_cast<uint8_t>(alpha);
				if (alpha == 0) {
					rgba[0] = rgba[1] = rgba[2] = 0;
				} else if (alpha < 255) {
					for (size_t channel = 0; channel < 3; channel++) {
						const int32_t over = (int32_t{rgba[channel]} - 255) * 255;
						const int32_t half = static_cast<int32_t>(alpha) / 2;
						rgba[channel] = static_cast<uint8_t>(
							std::clamp(255 + (over - half) / static_cast<int32_t>(alpha), 0, 255)
						);
					}
				}
			}
			for (size_t channel = 0; channel < 4; channel++)
				image.Pixels[pixel * 4 + channel] = std::byte{rgba[channel]};
		}
		out = std::move(image);
		return true;
	}
}
