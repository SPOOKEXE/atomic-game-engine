#include "Decoders.hpp"

#include <algorithm>
#include <array>
#include <cryptopp/crc.h>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <miniz.h>
#include <vector>

namespace engine::imagecodec {

	namespace {
		constexpr std::array<uint8_t, 8> SIGNATURE{0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};

		// PNG colour types, as the specification numbers them.
		enum : uint8_t {
			GREY = 0,
			RGB = 2,
			PALETTE = 3,
			GREY_ALPHA = 4,
			RGBA = 6,
		};

		uint32_t ReadBigEndian32(std::span<const std::byte> bytes, size_t offset) {
			return (static_cast<uint32_t>(bytes[offset]) << 24) |
				   (static_cast<uint32_t>(bytes[offset + 1]) << 16) |
				   (static_cast<uint32_t>(bytes[offset + 2]) << 8) | static_cast<uint32_t>(bytes[offset + 3]);
		}

		// How many samples one pixel of a colour type carries.
		uint32_t ChannelsOf(uint8_t colourType) {
			switch (colourType) {
			case GREY:
				return 1;
			case RGB:
				return 3;
			case PALETTE:
				return 1;
			case GREY_ALPHA:
				return 2;
			case RGBA:
				return 4;
			default:
				return 0;
			}
		}

		// The Paeth predictor, out of the specification verbatim.
		//
		// Written with `int` rather than the byte type on purpose: the three
		// differences are signed and the intermediate `p` can exceed a byte in
		// both directions, so doing this in `uint8_t` silently wraps and
		// produces an image that decodes without error and looks like static.
		uint8_t Paeth(int left, int above, int upperLeft) {
			const int estimate = left + above - upperLeft;
			const int fromLeft = std::abs(estimate - left);
			const int fromAbove = std::abs(estimate - above);
			const int fromUpperLeft = std::abs(estimate - upperLeft);

			if (fromLeft <= fromAbove && fromLeft <= fromUpperLeft) {
				return static_cast<uint8_t>(left);
			}
			return fromAbove <= fromUpperLeft ? static_cast<uint8_t>(above) : static_cast<uint8_t>(upperLeft);
		}

		// Reverses the per-scanline filter, in place, over the inflated stream.
		//
		// The stream is `height` rows of `1 + rowBytes`: one filter byte then
		// the row. Each filter refers to the byte `bytesPerPixel` to the left
		// and to the same position on the row above, both of which read as zero
		// where they fall outside the image.
		bool Unfilter(
			std::vector<uint8_t> &raw,
			uint32_t height,
			size_t rowBytes,
			size_t bytesPerPixel,
			std::string &failure
		) {
			const size_t stride = rowBytes + 1;
			const std::vector<uint8_t> zeroes(rowBytes);

			for (uint32_t row = 0; row < height; row++) {
				const size_t start = row * stride;
				const uint8_t filter = raw[start];
				uint8_t *current = raw.data() + start + 1;

				// The row above, already unfiltered - which is why this runs
				// top to bottom and cannot be parallelised without changing the
				// algorithm.
				const uint8_t *above = row == 0 ? nullptr : raw.data() + (row - 1) * stride + 1;

				// The filter is chosen once per row and not once per byte, and the
				// first pixel, which has nothing to its left, is done apart.
				const size_t first = std::min(bytesPerPixel, rowBytes);
				switch (filter) {
				case 0:
					break;
				case 1:
					for (size_t index = first; index < rowBytes; index++)
						current[index] =
							static_cast<uint8_t>(current[index] + current[index - bytesPerPixel]);
					break;
				case 2:
					for (size_t index = 0; above != nullptr && index < rowBytes; index++)
						current[index] = static_cast<uint8_t>(current[index] + above[index]);
					break;
				case 3:
					if (above == nullptr) above = zeroes.data();
					for (size_t index = 0; index < first; index++)
						current[index] = static_cast<uint8_t>(current[index] + above[index] / 2);
					for (size_t index = first; index < rowBytes; index++)
						current[index] = static_cast<uint8_t>(
							current[index] + (current[index - bytesPerPixel] + above[index]) / 2
						);
					break;
				case 4:
					if (above == nullptr) above = zeroes.data();
					for (size_t index = 0; index < first; index++)
						current[index] = static_cast<uint8_t>(current[index] + above[index]);
					for (size_t index = first; index < rowBytes; index++)
						current[index] = static_cast<uint8_t>(
							current[index] +
							Paeth(current[index - bytesPerPixel], above[index], above[index - bytesPerPixel])
						);
					break;
				default:
					failure = "png: unknown scanline filter";
					return false;
				}
			}
			return true;
		}

		// Expands a row of 8-bit samples that needs no lookup and no colour key,
		// which is nearly every file. False leaves the row to the general path.
		bool ExpandPlainRow(
			const uint8_t *source, uint32_t width, uint8_t depth, uint8_t colourType, std::byte *destination
		) {
			if (depth != 8) return false;
			auto *out = reinterpret_cast<uint8_t *>(destination);
			switch (colourType) {
			case RGBA:
				std::memcpy(out, source, static_cast<size_t>(width) * 4);
				return true;
			case RGB:
				for (uint32_t column = 0; column < width; column++, source += 3, out += 4) {
					out[0] = source[0];
					out[1] = source[1];
					out[2] = source[2];
					out[3] = 255;
				}
				return true;
			case GREY:
				for (uint32_t column = 0; column < width; column++, source++, out += 4) {
					out[0] = out[1] = out[2] = source[0];
					out[3] = 255;
				}
				return true;
			default:
				return false;
			}
		}

		// Inflates into header-sized storage and refuses either size disagreement.
		bool Inflate(
			const std::vector<uint8_t> &compressed,
			size_t expected,
			std::vector<uint8_t> &out,
			std::string &failure
		) {
			// Deflate expands by 1032 at most, so a file too small for its header is
			// refused before the header sizes an allocation.
			constexpr size_t MAXIMUM_DEFLATE_RATIO = 1032;
			if (expected / MAXIMUM_DEFLATE_RATIO > compressed.size()) {
				failure = "png: inflated size disagrees with the header";
				return false;
			}
			out.resize(expected);
			size_t consumed = compressed.size();
			size_t inflatedBytes = expected;

			// The output is one buffer of exactly the header's size, so a stream
			// that would grow past it stops there with "more output".
			const auto state = std::make_unique<tinfl_decompressor>();
			tinfl_init(state.get());
			const tinfl_status status = tinfl_decompress(
				state.get(),
				compressed.data(),
				&consumed,
				out.data(),
				out.data(),
				&inflatedBytes,
				TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF |
					TINFL_FLAG_COMPUTE_ADLER32
			);
			if (status == TINFL_STATUS_HAS_MORE_OUTPUT) {
				failure = "png: inflated data exceeds the header size";
				return false;
			}
			if (status != TINFL_STATUS_DONE || consumed != compressed.size()) {
				failure = "png: the compressed stream is damaged";
				return false;
			}

			if (inflatedBytes != expected) {
				failure = "png: inflated size disagrees with the header";
				return false;
			}
			return true;
		}
	}

	bool DecodePng(std::span<const std::byte> bytes, Image &out, std::string &failure, const Limits &limits) {
		if (bytes.size() < SIGNATURE.size()) {
			failure = "png: shorter than the signature";
			return false;
		}
		for (size_t index = 0; index < SIGNATURE.size(); index++) {
			if (static_cast<uint8_t>(bytes[index]) != SIGNATURE[index]) {
				failure = "png: wrong signature";
				return false;
			}
		}

		uint32_t width = 0;
		uint32_t height = 0;
		uint8_t depth = 0;
		uint8_t colourType = 0;
		bool haveHeader = false;
		bool haveEnd = false;
		bool haveTransparency = false;
		std::array<uint16_t, 3> transparentColour{};

		std::vector<uint8_t> palette;
		std::vector<uint8_t> paletteAlpha;
		std::vector<uint8_t> compressed;

		size_t offset = SIGNATURE.size();
		while (offset + 12 <= bytes.size()) {
			const uint32_t length = ReadBigEndian32(bytes, offset);

			// Checked against what is left before the chunk is looked at, so a
			// length of four billion costs a comparison.
			if (static_cast<uint64_t>(length) + 12 > static_cast<uint64_t>(bytes.size() - offset)) {
				failure = "png: chunk runs past the end of the file";
				return false;
			}

			const std::span<const std::byte> type = bytes.subspan(offset + 4, 4);
			const std::span<const std::byte> data = bytes.subspan(offset + 8, length);

			// The CRC covers the type and the data. Checked because this runs
			// over files that came off somebody's disk before any content hash
			// existed to cover them - a truncated download is otherwise a
			// picture of static rather than a refusal.
			//
			// **Compared as numbers rather than as bytes, and that is not
			// style.** Crypto++ writes a CRC-32 digest in host order and PNG
			// stores it big-endian, so `CRC32::Verify` against the four bytes in
			// the file disagrees with itself on every little-endian machine -
			// which is every machine this builds on. Assembling both sides into
			// a `uint32_t` is what makes the check about the checksum rather
			// than about the byte order.
			CryptoPP::CRC32 crc;
			crc.Update(reinterpret_cast<const CryptoPP::byte *>(type.data()), type.size());
			crc.Update(reinterpret_cast<const CryptoPP::byte *>(data.data()), data.size());

			CryptoPP::byte digest[4] = {};
			crc.Final(digest);
			const uint32_t computed =
				static_cast<uint32_t>(digest[0]) | (static_cast<uint32_t>(digest[1]) << 8) |
				(static_cast<uint32_t>(digest[2]) << 16) | (static_cast<uint32_t>(digest[3]) << 24);

			if (computed != ReadBigEndian32(bytes, offset + 8 + length)) {
				failure = "png: chunk checksum does not match";
				return false;
			}

			const auto is = [&type](const char *name) {
				for (size_t index = 0; index < 4; index++) {
					if (static_cast<char>(type[index]) != name[index]) {
						return false;
					}
				}
				return true;
			};

			if (is("IHDR")) {
				if (length != 13 || haveHeader || offset != SIGNATURE.size()) {
					failure = "png: malformed header chunk";
					return false;
				}
				width = ReadBigEndian32(data, 0);
				height = ReadBigEndian32(data, 4);
				if (!ValidateExtent(width, height, limits, failure)) return false;
				depth = static_cast<uint8_t>(data[8]);
				colourType = static_cast<uint8_t>(data[9]);

				if (static_cast<uint8_t>(data[10]) != 0 || static_cast<uint8_t>(data[11]) != 0) {
					failure = "png: unknown compression or filter method";
					return false;
				}
				if (static_cast<uint8_t>(data[12]) != 0) {
					// Adam7 is a different unfilter over seven sub-images.
					// Refused by name rather than half-read, because a
					// progressive PNG decoded as a flat one produces a picture
					// that is recognisably the right image and wrong
					// everywhere, which is the worst kind of silent failure.
					failure = "png: interlaced images are not supported";
					return false;
				}
				haveHeader = true;
			} else if (is("PLTE")) {
				if (!haveHeader || length == 0 || length > 768 || length % 3 != 0) {
					failure = "png: malformed palette";
					return false;
				}
				palette.assign(
					reinterpret_cast<const uint8_t *>(data.data()),
					reinterpret_cast<const uint8_t *>(data.data()) + data.size()
				);
			} else if (is("tRNS")) {
				if (!haveHeader || haveTransparency || !compressed.empty()) {
					failure = "png: misplaced or duplicate transparency";
					return false;
				}
				if (colourType == PALETTE) {
					if (length == 0 || length > palette.size() / 3) {
						failure = "png: palette transparency exceeds entries";
						return false;
					}
					paletteAlpha.assign(
						reinterpret_cast<const uint8_t *>(data.data()),
						reinterpret_cast<const uint8_t *>(data.data()) + data.size()
					);
				} else if (colourType == GREY || colourType == RGB) {
					const size_t samples = colourType == GREY ? 1 : 3;
					const bool greySubByte = colourType == GREY && (depth == 1 || depth == 2 || depth == 4);
					if (length != samples * 2 || (depth != 8 && depth != 16 && !greySubByte)) {
						failure = "png: malformed colour-key transparency";
						return false;
					}
					for (size_t channel = 0; channel < samples; channel++) {
						transparentColour[channel] = static_cast<uint16_t>(
							(static_cast<uint16_t>(data[channel * 2]) << 8) |
							static_cast<uint16_t>(data[channel * 2 + 1])
						);
						if (depth < 16 && transparentColour[channel] >= (1u << depth)) {
							failure = "png: transparency sample exceeds bit depth";
							return false;
						}
					}
				} else {
					failure = "png: transparency chunk forbidden for alpha colour type";
					return false;
				}
				haveTransparency = true;
			} else if (is("IDAT")) {
				if (!haveHeader || length > limits.MaximumEncodedBytes - compressed.size()) {
					failure = "png: compressed stream is implausibly large";
					return false;
				}
				compressed.insert(
					compressed.end(),
					reinterpret_cast<const uint8_t *>(data.data()),
					reinterpret_cast<const uint8_t *>(data.data()) + data.size()
				);
			} else if (is("IEND")) {
				if (length != 0) {
					failure = "png: malformed end chunk";
					return false;
				}
				haveEnd = true;
				break;
			}

			offset += 12 + static_cast<size_t>(length);
		}

		if (!haveEnd) {
			failure = "png: missing end chunk";
			return false;
		}
		if (!haveHeader) {
			failure = "png: no header chunk";
			return false;
		}
		// The depths the PNG specification allows: 1, 2 and 4 bits pack
		// several pixels into a byte and are legal only for greyscale and
		// palette images; 16 bits is not legal for a palette.
		const bool subByte = depth == 1 || depth == 2 || depth == 4;
		if (!subByte && depth != 8 && depth != 16) {
			failure = "png: bit depth must be 1, 2, 4, 8 or 16";
			return false;
		}

		const uint32_t channels = ChannelsOf(colourType);
		if (channels == 0) {
			failure = "png: unknown colour type";
			return false;
		}
		if (subByte && colourType != GREY && colourType != PALETTE) {
			failure = "png: bit depths below 8 are only valid for greyscale and palette images";
			return false;
		}
		if (colourType == PALETTE) {
			if (depth == 16) {
				failure = "png: a palette image cannot be 16 bits";
				return false;
			}
			if (palette.empty() || palette.size() % 3 != 0) {
				failure = "png: palette is missing or malformed";
				return false;
			}
		}
		if (compressed.empty()) {
			failure = "png: no image data";
			return false;
		}

		// A sub-byte row is rounded up to whole bytes, and filters then work a
		// byte at a time, as the specification's "bytes per pixel, at least
		// one" says.
		const size_t bytesPerSample = subByte ? 1 : depth / 8;
		const size_t bytesPerPixel = channels * bytesPerSample;
		const uint64_t rowCount = subByte ? (static_cast<uint64_t>(width) * depth + 7) / 8
										  : static_cast<uint64_t>(width) * bytesPerPixel;
		const uint64_t inflatedCount = (rowCount + 1) * height;
		if (inflatedCount > std::numeric_limits<size_t>::max()) {
			failure = "png: inflated rows exceed addressable bytes";
			return false;
		}
		const size_t rowBytes = static_cast<size_t>(rowCount);
		const size_t expected = static_cast<size_t>(inflatedCount);

		std::vector<uint8_t> raw;
		if (!Inflate(compressed, expected, raw, failure)) {
			return false;
		}
		if (!Unfilter(raw, height, rowBytes, bytesPerPixel, failure)) {
			return false;
		}

		Image decoded;
		decoded.Width = width;
		decoded.Height = height;
		decoded.Pixels.resize(static_cast<size_t>(width) * height * 4);

		for (uint32_t row = 0; row < height; row++) {
			const uint8_t *source = raw.data() + row * (rowBytes + 1) + 1;
			std::byte *destination = decoded.Pixels.data() + static_cast<size_t>(row) * width * 4;
			if (ExpandPlainRow(
					source,
					width,
					depth,
					haveTransparency ? static_cast<uint8_t>(PALETTE) : colourType,
					destination
				)) {
				continue;
			}

			for (uint32_t column = 0; column < width; column++) {
				const uint8_t *pixel = source + (subByte ? 0 : static_cast<size_t>(column) * bytesPerPixel);
				// A sub-byte pixel, most significant bits first within its byte.
				const auto packed = [&]() -> uint8_t {
					const size_t bit = static_cast<size_t>(column) * depth;
					const unsigned shift = 8u - depth - static_cast<unsigned>(bit % 8);
					return static_cast<uint8_t>((source[bit / 8] >> shift) & ((1u << depth) - 1u));
				};

				// Sixteen-bit samples are truncated to their high byte rather
				// than rounded. The engine's texture format has no 16-bit
				// layout, and dithering a colour ramp at bake time would be a
				// decision about *appearance* taken by a decoder.
				const auto sample = [&](size_t channel) { return pixel[channel * bytesPerSample]; };
				// grug compare full sample before 16-bit channel loses low byte.
				const auto completeSample = [&](size_t channel) -> uint16_t {
					const size_t offset = channel * bytesPerSample;
					return depth == 8 ? pixel[offset]
									  : static_cast<uint16_t>(
											(static_cast<uint16_t>(pixel[offset]) << 8) | pixel[offset + 1]
										);
				};

				uint8_t red = 0, green = 0, blue = 0, alpha = 255;
				switch (colourType) {
				case GREY:
					if (subByte) {
						const uint8_t value = packed();
						// Scaled so the brightest value is 255.
						red = green = blue = static_cast<uint8_t>(value * 255u / ((1u << depth) - 1u));
						if (haveTransparency && value == transparentColour[0]) alpha = 0;
					} else {
						red = green = blue = sample(0);
						if (haveTransparency && completeSample(0) == transparentColour[0]) alpha = 0;
					}
					break;
				case RGB:
					red = sample(0);
					green = sample(1);
					blue = sample(2);
					if (haveTransparency && completeSample(0) == transparentColour[0] &&
						completeSample(1) == transparentColour[1] &&
						completeSample(2) == transparentColour[2])
						alpha = 0;
					break;
				case PALETTE: {
					const size_t entry = subByte ? packed() : sample(0);
					if (entry * 3 + 2 >= palette.size()) {
						failure = "png: palette index past the end of the palette";
						return false;
					}
					red = palette[entry * 3];
					green = palette[entry * 3 + 1];
					blue = palette[entry * 3 + 2];
					alpha = entry < paletteAlpha.size() ? paletteAlpha[entry] : 255;
					break;
				}
				case GREY_ALPHA:
					red = green = blue = sample(0);
					alpha = sample(1);
					break;
				case RGBA:
					red = sample(0);
					green = sample(1);
					blue = sample(2);
					alpha = sample(3);
					break;
				default:
					failure = "png: unknown colour type";
					return false;
				}

				destination[column * 4] = static_cast<std::byte>(red);
				destination[column * 4 + 1] = static_cast<std::byte>(green);
				destination[column * 4 + 2] = static_cast<std::byte>(blue);
				destination[column * 4 + 3] = static_cast<std::byte>(alpha);
			}
		}

		out = std::move(decoded);
		failure.clear();
		return true;
	}

	namespace {
		void PutBigEndian32(std::vector<std::byte> &out, uint32_t value) {
			for (int shift = 24; shift >= 0; shift -= 8)
				out.push_back(static_cast<std::byte>((value >> shift) & 0xFFu));
		}

		// Writes one row less its prediction, and returns the sum of the signed
		// residuals. `predict` gets the bytes to the left, above, and above left;
		// `above` is a row of zeroes for the first row.
		template <class Predict>
		uint32_t FilterRow(
			const uint8_t *row, const uint8_t *above, size_t bytes, uint8_t *out, const Predict &predict
		) {
			constexpr size_t PIXEL = 4;
			uint32_t score = 0;
			const auto put = [&](size_t index, int predicted) {
				const auto residual = static_cast<uint8_t>(row[index] - predicted);
				out[index] = residual;
				score += static_cast<uint32_t>(std::abs(static_cast<int>(static_cast<int8_t>(residual))));
			};
			for (size_t index = 0; index < PIXEL; index++)
				put(index, predict(0, above[index], 0));
			for (size_t index = PIXEL; index < bytes; index++)
				put(index, predict(row[index - PIXEL], above[index], above[index - PIXEL]));
			return score;
		}

		// grug length, type, payload, then CRC over type and payload.
		void
		PutChunk(std::vector<std::byte> &out, const char (&type)[5], std::span<const std::byte> payload) {
			PutBigEndian32(out, static_cast<uint32_t>(payload.size()));
			const size_t typeAt = out.size();
			for (int i = 0; i < 4; ++i)
				out.push_back(static_cast<std::byte>(type[i]));
			out.insert(out.end(), payload.begin(), payload.end());
			CryptoPP::CRC32 crc;
			crc.Update(reinterpret_cast<const CryptoPP::byte *>(out.data() + typeAt), 4 + payload.size());
			CryptoPP::byte digest[4];
			crc.Final(digest);
			// grug CryptoPP CRC32 digest is little-endian; PNG wants big-endian.
			PutBigEndian32(
				out,
				uint32_t(digest[0]) | (uint32_t(digest[1]) << 8) | (uint32_t(digest[2]) << 16) |
					(uint32_t(digest[3]) << 24)
			);
		}
	}

	bool EncodePng(
		uint32_t width,
		uint32_t height,
		std::span<const std::byte> pixels,
		std::vector<std::byte> &out,
		std::string &failure,
		int level,
		const Limits &limits
	) {
		if (!ValidateExtent(width, height, limits, failure)) return false;
		const size_t stride = size_t(width) * 4;
		if (pixels.size() != stride * height) {
			failure = "png: pixel bytes are not width * height * 4";
			return false;
		}
		level = std::clamp(level, 0, 9);

		// grug pick per row the filter with smallest sum of signed residuals,
		// the usual cheap guess for what deflate likes best.
		std::vector<std::byte> filtered((stride + 1) * height);
		std::vector<uint8_t> candidate(stride);
		const std::vector<uint8_t> zeroes(stride);
		const auto *bytes = reinterpret_cast<const uint8_t *>(pixels.data());
		for (uint32_t y = 0; y < height; ++y) {
			const uint8_t *row = bytes + y * stride;
			const uint8_t *above = y > 0 ? row - stride : zeroes.data();
			std::byte *target = filtered.data() + y * (stride + 1);
			uint32_t bestScore = std::numeric_limits<uint32_t>::max();
			const auto consider = [&](uint8_t filter, const auto &predict) {
				const uint32_t score = FilterRow(row, above, stride, candidate.data(), predict);
				if (score >= bestScore) return;
				bestScore = score;
				target[0] = std::byte(filter);
				std::memcpy(target + 1, candidate.data(), stride);
			};
			consider(0, [](int, int, int) { return 0; });
			consider(1, [](int left, int, int) { return left; });
			consider(2, [](int, int upper, int) { return upper; });
			consider(3, [](int left, int upper, int) { return (left + upper) / 2; });
			consider(4, [](int left, int upper, int corner) { return int(Paeth(left, upper, corner)); });
		}

		mz_ulong compressedBytes = mz_compressBound(static_cast<mz_ulong>(filtered.size()));
		std::vector<std::byte> compressed(compressedBytes);
		if (mz_compress2(
				reinterpret_cast<unsigned char *>(compressed.data()),
				&compressedBytes,
				reinterpret_cast<const unsigned char *>(filtered.data()),
				static_cast<mz_ulong>(filtered.size()),
				level
			) != MZ_OK) {
			failure = "png: deflate failed";
			return false;
		}
		compressed.resize(compressedBytes);

		std::vector<std::byte> encoded;
		encoded.reserve(compressed.size() + 64);
		for (uint8_t value : SIGNATURE)
			encoded.push_back(std::byte(value));
		std::vector<std::byte> header;
		PutBigEndian32(header, width);
		PutBigEndian32(header, height);
		// grug 8-bit depth, RGBA, deflate, adaptive filtering, no interlace.
		for (uint8_t value : {uint8_t(8), uint8_t(RGBA), uint8_t(0), uint8_t(0), uint8_t(0)})
			header.push_back(std::byte(value));
		PutChunk(encoded, "IHDR", header);
		PutChunk(encoded, "IDAT", compressed);
		PutChunk(encoded, "IEND", {});
		out = std::move(encoded);
		failure.clear();
		return true;
	}
}
