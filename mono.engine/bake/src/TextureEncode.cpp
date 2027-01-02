#include <engine/assets/TextureBlocks.hpp>
#include <engine/bake/TextureEncode.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

namespace engine::bake {

	namespace {
		using assets::TextureFormat;

		// Sixteen pixels as four floats each, 0 to 255.
		using EncodeTile = std::array<std::array<float, 4>, 16>;

		struct EncodeEnds {
			std::array<float, 4> First{};
			std::array<float, 4> Second{};
		};

		// Bits written from the lowest up.
		struct BitWriter {
			std::array<uint64_t, 2> Words{};
			uint32_t At = 0;

			void Put(uint32_t value, uint32_t count) {
				for (uint32_t bit = 0; bit < count; bit++, At++)
					Words[At / 64] |= static_cast<uint64_t>((value >> bit) & 1u) << (At % 64);
			}
			void Store(std::byte *out, size_t bytes) const {
				for (size_t at = 0; at < bytes; at++)
					out[at] = static_cast<std::byte>(Words[at / 8] >> (at % 8 * 8));
			}
		};

		// The line that fits the pixels best, cut to where they lie on it.
		EncodeEnds FitLine(const EncodeTile &tile, size_t channels) {
			std::array<float, 4> mean{};
			for (const auto &pixel : tile)
				for (size_t channel = 0; channel < channels; channel++)
					mean[channel] += pixel[channel] / 16.0f;
			std::array<std::array<float, 4>, 4> spread{};
			for (const auto &pixel : tile)
				for (size_t row = 0; row < channels; row++)
					for (size_t column = 0; column < channels; column++)
						spread[row][column] += (pixel[row] - mean[row]) * (pixel[column] - mean[column]);
			// Power iteration from the longest row, which cannot start square to
			// the answer. Eight rounds settle a four by four matrix well past what
			// the endpoint precision can show.
			size_t longest = 0;
			for (size_t row = 1; row < channels; row++)
				if (spread[row][row] > spread[longest][longest]) longest = row;
			std::array<float, 4> axis = spread[longest];
			for (int round = 0; round < 8; round++) {
				std::array<float, 4> next{};
				float largest = 0.0f;
				for (size_t row = 0; row < channels; row++) {
					for (size_t column = 0; column < channels; column++)
						next[row] += spread[row][column] * axis[column];
					largest = std::max(largest, std::abs(next[row]));
				}
				if (!(largest > 0.0f)) break;
				for (size_t row = 0; row < channels; row++)
					axis[row] = next[row] / largest;
			}
			float length = 0.0f;
			for (size_t channel = 0; channel < channels; channel++)
				length += axis[channel] * axis[channel];
			if (!(length > 1e-12f)) return {mean, mean};
			float least = 0.0f;
			float most = 0.0f;
			for (const auto &pixel : tile) {
				float along = 0.0f;
				for (size_t channel = 0; channel < channels; channel++)
					along += (pixel[channel] - mean[channel]) * axis[channel];
				least = std::min(least, along / length);
				most = std::max(most, along / length);
			}
			EncodeEnds ends;
			for (size_t channel = 0; channel < channels; channel++) {
				ends.First[channel] = std::clamp(mean[channel] + axis[channel] * least, 0.0f, 255.0f);
				ends.Second[channel] = std::clamp(mean[channel] + axis[channel] * most, 0.0f, 255.0f);
			}
			return ends;
		}

		// The endpoints that fit the pixels best once each one's place between
		// them is decided. Least squares over sixteen equations.
		bool Refit(
			const EncodeTile &tile, const std::array<float, 16> &places, size_t channels, EncodeEnds &ends
		) {
			float aa = 0.0f, ab = 0.0f, bb = 0.0f;
			std::array<float, 4> a{}, b{};
			for (size_t pixel = 0; pixel < 16; pixel++) {
				const float second = places[pixel];
				const float first = 1.0f - second;
				aa += first * first;
				ab += first * second;
				bb += second * second;
				for (size_t channel = 0; channel < channels; channel++) {
					a[channel] += first * tile[pixel][channel];
					b[channel] += second * tile[pixel][channel];
				}
			}
			const float determinant = aa * bb - ab * ab;
			if (!(determinant > 1e-4f)) return false;
			for (size_t channel = 0; channel < channels; channel++) {
				ends.First[channel] =
					std::clamp((a[channel] * bb - b[channel] * ab) / determinant, 0.0f, 255.0f);
				ends.Second[channel] =
					std::clamp((b[channel] * aa - a[channel] * ab) / determinant, 0.0f, 255.0f);
			}
			return true;
		}

		// What one attempt at a block came to.
		struct EncodeTry {
			float Error = 0.0f;
			std::array<float, 16> Places{};
			std::array<uint8_t, 16> Indices{};
		};

		// Gives each pixel the nearest of `palette`.
		template <size_t Count>
		EncodeTry Nearest(
			const EncodeTile &tile,
			const std::array<std::array<float, 4>, Count> &palette,
			const std::array<float, Count> &places,
			size_t channels
		) {
			EncodeTry made;
			for (size_t pixel = 0; pixel < 16; pixel++) {
				float best = 1e30f;
				for (size_t entry = 0; entry < Count; entry++) {
					float error = 0.0f;
					for (size_t channel = 0; channel < channels; channel++) {
						const float off = tile[pixel][channel] - palette[entry][channel];
						error += off * off;
					}
					if (error < best) {
						best = error;
						made.Indices[pixel] = static_cast<uint8_t>(entry);
					}
				}
				made.Error += best;
				made.Places[pixel] = places[made.Indices[pixel]];
			}
			return made;
		}

		// Tries a pair, refits it to its own choice and keeps whichever is better.
		// `attempt` rounds the ends to what the format holds, scores them and
		// writes the block.
		template <typename Attempt>
		void Refine(const EncodeTile &tile, size_t channels, EncodeEnds ends, Attempt &&attempt) {
			EncodeTry best = attempt(ends, 1e30f);
			for (int round = 0; round < 2 && best.Error > 0.0f; round++) {
				if (!Refit(tile, best.Places, channels, ends)) break;
				const EncodeTry next = attempt(ends, best.Error);
				if (!(next.Error < best.Error)) break;
				best = next;
			}
		}

		uint32_t Quantise(float value, uint32_t most) {
			return static_cast<uint32_t>(std::lround(value * static_cast<float>(most) / 255.0f));
		}

		void EncodeBc1(const EncodeTile &tile, std::byte *out) {
			Refine(tile, 3, FitLine(tile, 3), [&](const EncodeEnds &ends, float beat) {
				const auto pack = [](const std::array<float, 4> &colour) {
					return Quantise(colour[0], 31) << 11 | Quantise(colour[1], 63) << 5 |
						   Quantise(colour[2], 31);
				};
				uint32_t first = pack(ends.First);
				uint32_t second = pack(ends.Second);
				// The larger one first is what selects four opaque colours. Two the
				// same select three and a hole, and index zero alone avoids it.
				if (first < second) std::swap(first, second);
				std::array<std::array<float, 4>, 4> palette{};
				for (size_t end = 0; end < 2; end++) {
					const uint32_t packed = end == 0 ? first : second;
					const uint32_t red = packed >> 11, green = (packed >> 5) & 63u, blue = packed & 31u;
					palette[end] = {
						static_cast<float>(red << 3 | red >> 2),
						static_cast<float>(green << 2 | green >> 4),
						static_cast<float>(blue << 3 | blue >> 2),
						0.0f
					};
				}
				static constexpr std::array<float, 4> PLACES = {0.0f, 1.0f, 1.0f / 3.0f, 2.0f / 3.0f};
				for (size_t entry = 2; entry < 4; entry++)
					for (size_t channel = 0; channel < 3; channel++)
						palette[entry][channel] = palette[0][channel] * (1.0f - PLACES[entry]) +
												  palette[1][channel] * PLACES[entry];
				EncodeTry made = Nearest(tile, palette, PLACES, 3);
				if (first == second) made.Indices.fill(0);
				if (made.Error < beat) {
					BitWriter bits;
					bits.Put(first, 16);
					bits.Put(second, 16);
					for (const uint8_t index : made.Indices)
						bits.Put(index, 2);
					bits.Store(out, 8);
				}
				return made;
			});
		}

		void EncodeBc4(const EncodeTile &tile, std::byte *out) {
			EncodeEnds ends{tile[0], tile[0]};
			for (const auto &pixel : tile) {
				ends.First[0] = std::max(ends.First[0], pixel[0]);
				ends.Second[0] = std::min(ends.Second[0], pixel[0]);
			}
			Refine(tile, 1, ends, [&](const EncodeEnds &given, float beat) {
				uint32_t first = Quantise(given.First[0], 255);
				uint32_t second = Quantise(given.Second[0], 255);
				if (first < second) std::swap(first, second);
				std::array<std::array<float, 4>, 8> palette{};
				std::array<float, 8> places{0.0f, 1.0f};
				for (size_t step = 1; step < 7; step++)
					places[step + 1] = static_cast<float>(step) / 7.0f;
				for (size_t entry = 0; entry < 8; entry++)
					palette[entry][0] = static_cast<float>(first) * (1.0f - places[entry]) +
										static_cast<float>(second) * places[entry];
				EncodeTry made = Nearest(tile, palette, places, 1);
				if (first == second) made.Indices.fill(0);
				if (made.Error < beat) {
					BitWriter bits;
					bits.Put(first, 8);
					bits.Put(second, 8);
					for (const uint8_t index : made.Indices)
						bits.Put(index, 3);
					bits.Store(out, 8);
				}
				return made;
			});
		}

		void EncodeBc7(const EncodeTile &tile, std::byte *out) {
			Refine(tile, 4, FitLine(tile, 4), [&](const EncodeEnds &ends, float beat) {
				// Seven bits a channel and one low bit all four share, so the low
				// bit that loses least over the four is taken.
				std::array<std::array<uint32_t, 4>, 2> stored{};
				std::array<uint32_t, 2> low{};
				for (size_t end = 0; end < 2; end++) {
					const auto &wanted = end == 0 ? ends.First : ends.Second;
					float least = 1e30f;
					// Solid stays solid: 255 is reached only with the bit set.
					for (uint32_t bit = wanted[3] > 254.5f ? 1 : 0; bit < 2; bit++) {
						std::array<uint32_t, 4> candidate{};
						float error = 0.0f;
						for (size_t channel = 0; channel < 4; channel++) {
							const float value = (wanted[channel] - static_cast<float>(bit)) * 0.5f;
							candidate[channel] =
								static_cast<uint32_t>(std::clamp(std::lround(value), 0l, 127l));
							const float off =
								static_cast<float>(candidate[channel] << 1 | bit) - wanted[channel];
							error += off * off;
						}
						if (error < least) {
							least = error;
							stored[end] = candidate;
							low[end] = bit;
						}
					}
				}
				static constexpr std::array<uint32_t, 16> WEIGHTS = {
					0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64
				};
				std::array<std::array<float, 4>, 16> palette{};
				std::array<float, 16> places{};
				for (size_t entry = 0; entry < 16; entry++) {
					places[entry] = static_cast<float>(WEIGHTS[entry]) / 64.0f;
					for (size_t channel = 0; channel < 4; channel++) {
						const uint32_t a = stored[0][channel] << 1 | low[0];
						const uint32_t b = stored[1][channel] << 1 | low[1];
						palette[entry][channel] =
							static_cast<float>(((64 - WEIGHTS[entry]) * a + WEIGHTS[entry] * b + 32) >> 6);
					}
				}
				EncodeTry made = Nearest(tile, palette, places, 4);
				if (made.Error < beat) {
					std::array<uint8_t, 16> indices = made.Indices;
					// The first pixel's top bit is not stored, so it has to be zero.
					if (indices[0] >= 8) {
						std::swap(stored[0], stored[1]);
						std::swap(low[0], low[1]);
						for (uint8_t &index : indices)
							index = static_cast<uint8_t>(15 - index);
					}
					BitWriter bits;
					bits.Put(0x40, 7);
					for (size_t channel = 0; channel < 4; channel++)
						for (size_t end = 0; end < 2; end++)
							bits.Put(stored[end][channel], 7);
					bits.Put(low[0], 1);
					bits.Put(low[1], 1);
					for (size_t pixel = 0; pixel < 16; pixel++)
						bits.Put(indices[pixel], pixel == 0 ? 3 : 4);
					bits.Store(out, 16);
				}
				return made;
			});
		}

		// One partition, a weight for every pixel and eight bit endpoints. Opaque
		// blocks spend what alpha would take on a third weight bit.
		void EncodeAstc(const EncodeTile &tile, bool alpha, std::byte *out) {
			const size_t channels = alpha ? 4 : 3;
			const uint32_t width = alpha ? 2 : 3;
			Refine(tile, channels, FitLine(tile, channels), [&](const EncodeEnds &ends, float beat) {
				std::array<std::array<uint32_t, 4>, 2> stored{};
				for (size_t channel = 0; channel < channels; channel++) {
					stored[0][channel] = Quantise(ends.First[channel], 255);
					stored[1][channel] = Quantise(ends.Second[channel], 255);
				}
				// The dimmer end first. The other order asks for a transform.
				if (stored[0][0] + stored[0][1] + stored[0][2] > stored[1][0] + stored[1][1] + stored[1][2])
					std::swap(stored[0], stored[1]);
				std::array<std::array<float, 4>, 8> palette{};
				std::array<float, 8> places{};
				const uint32_t steps = 1u << width;
				for (uint32_t entry = 0; entry < 8; entry++) {
					// Past the last weight every entry repeats it, and the lowest
					// index wins a tie.
					const uint32_t index = std::min(entry, steps - 1);
					uint32_t weight = width == 3 ? index << 3 | index : index * 21;
					weight += weight > 32 ? 1 : 0;
					places[entry] = static_cast<float>(weight) / 64.0f;
					for (size_t channel = 0; channel < channels; channel++)
						palette[entry][channel] =
							static_cast<float>(stored[0][channel]) * (1.0f - places[entry]) +
							static_cast<float>(stored[1][channel]) * places[entry];
				}
				EncodeTry made = Nearest(tile, palette, places, channels);
				if (made.Error < beat) {
					BitWriter bits;
					// The block mode for a four by four grid at this weight width, no
					// second partition, and direct endpoints of three or four
					// channels.
					bits.Put(alpha ? 0x42 : 0x53, 11);
					bits.Put(0, 2);
					bits.Put(alpha ? 12 : 8, 4);
					for (size_t channel = 0; channel < channels; channel++)
						for (size_t end = 0; end < 2; end++)
							bits.Put(stored[end][channel], 8);
					for (uint32_t pixel = 0; pixel < 16; pixel++)
						for (uint32_t bit = 0; bit < width; bit++)
							if ((made.Indices[pixel] >> bit & 1u) != 0) {
								const uint32_t at = 127 - pixel * width - bit;
								bits.Words[at / 64] |= uint64_t{1} << (at % 64);
							}
					bits.Store(out, 16);
				}
				return made;
			});
		}

		bool Opaque(const assets::TextureData &image) {
			for (uint32_t level = 0; level < image.LevelCount(); level++) {
				const std::vector<std::byte> &pixels = level == 0 ? image.Pixels : image.Mips[level - 1];
				for (size_t at = 3; at < pixels.size(); at += 4)
					if (pixels[at] != std::byte{255}) return false;
			}
			return true;
		}
	}

	TextureFormat BlockFormatFor(const assets::TextureData &image, BlockFamily family) {
		if (!image.IsValid() || image.Width % 4 != 0 || image.Height % 4 != 0) return image.Format;
		const bool colour = image.Format == TextureFormat::RGBA8;
		if (image.Format == TextureFormat::R8)
			// A phone has no one-channel block worth the name: grey in ASTC is
			// the same sixteen bytes as the pixels.
			return family == BlockFamily::Bc ? TextureFormat::BC4_UNORM : image.Format;
		if (!colour && image.Format != TextureFormat::RGBA8_LINEAR) return image.Format;
		if (family == BlockFamily::Astc)
			return colour ? TextureFormat::ASTC4X4_SRGB : TextureFormat::ASTC4X4_UNORM;
		// BC1 keeps five or six bits a channel. A colour map hides that and a
		// normal or packed map does not.
		if (colour && Opaque(image)) return TextureFormat::BC1_SRGB;
		return colour ? TextureFormat::BC7_SRGB : TextureFormat::BC7_UNORM;
	}

	bool EncodeBlocks(const assets::TextureData &image, TextureFormat format, assets::TextureData &out) {
		const size_t block = assets::BytesPerBlock(format);
		if (block == 0 || !image.IsValid() || assets::DecodedFormat(format) != image.Format) return false;
		assets::TextureData made;
		made.Width = image.Width;
		made.Height = image.Height;
		made.Format = format;
		made.FlipbookSide = image.FlipbookSide;
		made.FlipbookFrames = image.FlipbookFrames;
		made.FlipbookFrameRate = image.FlipbookFrameRate;
		made.FlipbookFrameDurations = image.FlipbookFrameDurations;
		made.Mips.resize(image.Mips.size());
		const size_t channels = assets::BytesPerPixel(image.Format);
		for (uint32_t level = 0; level < image.LevelCount(); level++) {
			const uint32_t width = assets::MipExtent(image.Width, level);
			const uint32_t height = assets::MipExtent(image.Height, level);
			const std::vector<std::byte> &from = level == 0 ? image.Pixels : image.Mips[level - 1];
			std::vector<std::byte> &to = level == 0 ? made.Pixels : made.Mips[level - 1];
			to.resize(static_cast<size_t>(assets::LevelBytes(format, width, height)));
			std::byte *next = to.data();
			EncodeTile tile{};
			for (uint32_t top = 0; top < height; top += 4)
				for (uint32_t left = 0; left < width; left += 4, next += block) {
					bool opaque = true;
					for (uint32_t pixel = 0; pixel < 16; pixel++) {
						// Past the edge the last row and column repeat, so what
						// is outside costs the inside nothing.
						const size_t x = std::min(left + pixel % 4, width - 1);
						const size_t y = std::min(top + pixel / 4, height - 1);
						const std::byte *source = from.data() + (y * width + x) * channels;
						for (size_t channel = 0; channel < channels; channel++)
							tile[pixel][channel] = std::to_integer<uint8_t>(source[channel]);
						opaque = opaque && (channels < 4 || source[3] == std::byte{255});
					}
					switch (format) {
					case TextureFormat::BC1_SRGB:
					case TextureFormat::BC1_UNORM:
						EncodeBc1(tile, next);
						break;
					case TextureFormat::BC4_UNORM:
						EncodeBc4(tile, next);
						break;
					case TextureFormat::BC7_SRGB:
					case TextureFormat::BC7_UNORM:
						EncodeBc7(tile, next);
						break;
					default:
						EncodeAstc(tile, !opaque, next);
						break;
					}
				}
		}
		out = std::move(made);
		return true;
	}
}
