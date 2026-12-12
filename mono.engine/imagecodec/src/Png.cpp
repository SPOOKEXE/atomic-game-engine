#include "Decoders.hpp"

#include <algorithm>
#include <array>
#include <cryptopp/crc.h>
#include <cryptopp/filters.h>
#include <cryptopp/zlib.h>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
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

			for (uint32_t row = 0; row < height; row++) {
				const size_t start = row * stride;
				const uint8_t filter = raw[start];
				uint8_t *current = raw.data() + start + 1;

				// The row above, already unfiltered - which is why this runs
				// top to bottom and cannot be parallelised without changing the
				// algorithm.
				const uint8_t *above = row == 0 ? nullptr : raw.data() + (row - 1) * stride + 1;

				for (size_t index = 0; index < rowBytes; index++) {
					const int left = index >= bytesPerPixel ? current[index - bytesPerPixel] : 0;
					const int upper = above != nullptr ? above[index] : 0;
					const int upperLeft =
						(above != nullptr && index >= bytesPerPixel) ? above[index - bytesPerPixel] : 0;

					switch (filter) {
					case 0:
						break;
					case 1:
						current[index] = static_cast<uint8_t>(current[index] + left);
						break;
					case 2:
						current[index] = static_cast<uint8_t>(current[index] + upper);
						break;
					case 3:
						current[index] = static_cast<uint8_t>(current[index] + (left + upper) / 2);
						break;
					case 4:
						current[index] = static_cast<uint8_t>(current[index] + Paeth(left, upper, upperLeft));
						break;
					default:
						failure = "png: unknown scanline filter";
						return false;
					}
				}
			}
			return true;
		}

		// ArraySink alone discards excess. Stop inflation as soon as output exceeds
		// the header, before a malformed stream can grow storage or finish its work.
		class BoundedInflateSink final : public CryptoPP::ArraySink {
		  public:
			using CryptoPP::ArraySink::ArraySink;

			size_t Put2(const CryptoPP::byte *bytes, size_t length, int messageEnd, bool blocking) override {
				if (length > AvailableSize()) {
					throw CryptoPP::InvalidDataFormat("inflated data exceeds the header size");
				}
				return CryptoPP::ArraySink::Put2(bytes, length, messageEnd, blocking);
			}
		};

		// Inflates into header-sized storage and refuses either size disagreement.
		bool Inflate(
			const std::vector<uint8_t> &compressed,
			size_t expected,
			std::vector<uint8_t> &out,
			std::string &failure
		) {
			size_t inflatedBytes = 0;
			try {
				out.resize(expected);

				auto *sink = new BoundedInflateSink(out.data(), out.size());
				CryptoPP::ZlibDecompressor decompressor(sink);
				decompressor.Put(compressed.data(), compressed.size());
				decompressor.MessageEnd();
				inflatedBytes = static_cast<size_t>(sink->TotalPutLength());
			} catch (const CryptoPP::Exception &error) {
				// Caught rather than allowed to escape because a malformed
				// deflate stream is an ordinary property of an input file, and
				// the caller is a bake tool that has to name the file and move
				// on to the next one.
				failure = std::string("png: ") + error.what();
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
		const auto *bytes = reinterpret_cast<const uint8_t *>(pixels.data());
		for (uint32_t y = 0; y < height; ++y) {
			const uint8_t *row = bytes + y * stride;
			const uint8_t *above = y > 0 ? row - stride : nullptr;
			uint64_t bestScore = std::numeric_limits<uint64_t>::max();
			std::byte *target = filtered.data() + y * (stride + 1);
			for (uint8_t filter = 0; filter < 5; ++filter) {
				uint64_t score = 0;
				for (size_t i = 0; i < stride; ++i) {
					const int a = i >= 4 ? row[i - 4] : 0, b = above ? above[i] : 0;
					const int c = (i >= 4 && above) ? above[i - 4] : 0;
					const int predicted = filter == 0	? 0
										  : filter == 1 ? a
										  : filter == 2 ? b
										  : filter == 3 ? (a + b) / 2
														: Paeth(a, b, c);
					candidate[i] = uint8_t(row[i] - predicted);
					score += uint64_t(std::abs(int(int8_t(candidate[i]))));
				}
				if (score < bestScore) {
					bestScore = score;
					target[0] = std::byte(filter);
					std::memcpy(target + 1, candidate.data(), stride);
				}
			}
		}

		std::string compressed;
		try {
			CryptoPP::ZlibCompressor compressor(new CryptoPP::StringSink(compressed), unsigned(level));
			compressor.Put(reinterpret_cast<const CryptoPP::byte *>(filtered.data()), filtered.size());
			compressor.MessageEnd();
		} catch (const CryptoPP::Exception &error) {
			failure = std::string("png: deflate failed: ") + error.what();
			return false;
		}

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
		PutChunk(encoded, "IDAT", std::as_bytes(std::span(compressed.data(), compressed.size())));
		PutChunk(encoded, "IEND", {});
		out = std::move(encoded);
		failure.clear();
		return true;
	}
}
