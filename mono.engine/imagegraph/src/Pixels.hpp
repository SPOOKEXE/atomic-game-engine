#pragma once

#include <engine/imagegraph/Document.hpp>

#include <algorithm>
#include <cmath>

namespace engine::imagegraph::detail {
	// Channels in the 0..255 scale. Eight-bit storage rounds to whole bytes; wide
	// storage keeps 1/257 steps, so byte results are bit-identical in both.
	using Pixel = std::array<double, 4>;

	// Evaluation storage: four unorm16 channels per pixel.
	struct Buffer {
		uint32_t Width = 0;
		uint32_t Height = 0;
		// Quantize to 16 bits instead of 8.
		bool Wide = false;
		std::vector<uint16_t> Data;
	};
	inline double Channel(const Image &image, size_t offset) {
		return std::to_integer<uint8_t>(image.Pixels[offset]);
	}
	inline double Channel(const Buffer &buffer, size_t offset) {
		return buffer.Data[offset] / 257.0;
	}
	inline void Store(Image &image, size_t offset, double value) {
		image.Pixels[offset] = std::byte{static_cast<uint8_t>(std::lround(std::clamp(value, 0.0, 255.0)))};
	}
	inline void Store(Buffer &buffer, size_t offset, double value) {
		value = std::clamp(value, 0.0, 255.0);
		buffer.Data[offset] = buffer.Wide ? static_cast<uint16_t>(std::lround(value * 257.0))
										  : static_cast<uint16_t>(std::lround(value) * 257);
	}

	template <class I> Pixel At(const I &image, int64_t x, int64_t y, bool clamp = false) {
		if (clamp) {
			x = std::clamp<int64_t>(x, 0, image.Width - 1);
			y = std::clamp<int64_t>(y, 0, image.Height - 1);
		}
		if (x < 0 || y < 0 || x >= image.Width || y >= image.Height) return {};
		const size_t offset = (static_cast<size_t>(y) * image.Width + static_cast<size_t>(x)) * 4;
		Pixel pixel{};
		for (size_t channel = 0; channel < 4; channel++)
			pixel[channel] = Channel(image, offset + channel);
		return pixel;
	}
	// The pixel at (x, y) with the image repeating past its edges.
	template <class I> Pixel AtWrapped(const I &image, int64_t x, int64_t y) {
		const int64_t width = image.Width, height = image.Height;
		return At(image, ((x % width) + width) % width, ((y % height) + height) % height);
	}
	template <class I> void Put(I &image, uint32_t x, uint32_t y, const Pixel &pixel) {
		const size_t offset = (static_cast<size_t>(y) * image.Width + x) * 4;
		for (size_t channel = 0; channel < 4; channel++)
			Store(image, offset + channel, pixel[channel]);
	}
	// Coordinates address pixel centers. Bilinear interpolation weights premultiplied
	// channels so hidden colour in a transparent pixel cannot create an edge fringe.
	template <class I> Pixel Sample(const I &image, double x, double y, Sampling filter, bool clamp = false) {
		if (!std::isfinite(x) || !std::isfinite(y)) return {};
		if (filter == Sampling::Nearest) {
			if (x < 0 || y < 0 || x >= image.Width || y >= image.Height) return {};
			return At(image, static_cast<int64_t>(std::floor(x)), static_cast<int64_t>(std::floor(y)));
		}
		if (x < -0.5 || y < -0.5 || x > image.Width + 0.5 || y > image.Height + 0.5) return {};
		x -= 0.5;
		y -= 0.5;
		const int64_t left = static_cast<int64_t>(std::floor(x));
		const int64_t top = static_cast<int64_t>(std::floor(y));
		const double across = x - left, down = y - top;
		Pixel total{};
		for (int64_t row = 0; row < 2; row++)
			for (int64_t column = 0; column < 2; column++) {
				const Pixel pixel = At(image, left + column, top + row, clamp);
				const double weight = (column == 0 ? 1 - across : across) * (row == 0 ? 1 - down : down);
				const double alpha = pixel[3] / 255.0;
				for (size_t channel = 0; channel < 3; channel++)
					total[channel] += pixel[channel] * alpha * weight;
				total[3] += pixel[3] * weight;
			}
		if (total[3] > 0)
			for (size_t channel = 0; channel < 3; channel++)
				total[channel] *= 255.0 / total[3];
		return total;
	}
	// Sample with the image repeating past its edges, as for a tiling image.
	template <class I> Pixel SampleWrapped(const I &image, double x, double y, Sampling filter) {
		if (!std::isfinite(x) || !std::isfinite(y)) return {};
		if (filter == Sampling::Nearest)
			return AtWrapped(image, static_cast<int64_t>(std::floor(x)), static_cast<int64_t>(std::floor(y)));
		x -= 0.5;
		y -= 0.5;
		const int64_t left = static_cast<int64_t>(std::floor(x));
		const int64_t top = static_cast<int64_t>(std::floor(y));
		const double across = x - left, down = y - top;
		Pixel total{};
		for (int64_t row = 0; row < 2; row++)
			for (int64_t column = 0; column < 2; column++) {
				const Pixel pixel = AtWrapped(image, left + column, top + row);
				const double weight = (column == 0 ? 1 - across : across) * (row == 0 ? 1 - down : down);
				const double alpha = pixel[3] / 255.0;
				for (size_t channel = 0; channel < 3; channel++)
					total[channel] += pixel[channel] * alpha * weight;
				total[3] += pixel[3] * weight;
			}
		if (total[3] > 0)
			for (size_t channel = 0; channel < 3; channel++)
				total[channel] *= 255.0 / total[3];
		return total;
	}
	// Samples at normalized coordinates (0..1 across the image) for image.lookup.
	// Bilinear weights premultiplied channels like Sample; Wrap chooses the edge rule.
	template <class I> Pixel Lookup(const I &image, double u, double v, const imagegraph::Lookup &node) {
		if (!std::isfinite(u) || !std::isfinite(v)) return {};
		if (node.Wrap == LookupWrap::Transparent && (u < 0 || v < 0 || u > 1 || v > 1)) return {};
		const auto texel = [&](int64_t x, int64_t y) {
			if (node.Wrap == LookupWrap::Repeat) {
				x = ((x % image.Width) + image.Width) % image.Width;
				y = ((y % image.Height) + image.Height) % image.Height;
			}
			return At(image, x, y, true);
		};
		const double x = u * image.Width, y = v * image.Height;
		if (node.Filter == Sampling::Nearest)
			return texel(static_cast<int64_t>(std::floor(x)), static_cast<int64_t>(std::floor(y)));
		const int64_t left = static_cast<int64_t>(std::floor(x - 0.5));
		const int64_t top = static_cast<int64_t>(std::floor(y - 0.5));
		const double across = x - 0.5 - left, down = y - 0.5 - top;
		Pixel total{};
		for (int64_t row = 0; row < 2; row++)
			for (int64_t column = 0; column < 2; column++) {
				const Pixel pixel = texel(left + column, top + row);
				const double weight = (column == 0 ? 1 - across : across) * (row == 0 ? 1 - down : down);
				const double alpha = pixel[3] / 255.0;
				for (size_t channel = 0; channel < 3; channel++)
					total[channel] += pixel[channel] * alpha * weight;
				total[3] += pixel[3] * weight;
			}
		if (total[3] > 0)
			for (size_t channel = 0; channel < 3; channel++)
				total[channel] *= 255.0 / total[3];
		return total;
	}
	inline Pixel Over(const Pixel &background, const Pixel &foreground, double opacity) {
		const double front = foreground[3] / 255.0 * opacity;
		const double back = background[3] / 255.0 * (1 - front);
		const double alpha = front + back;
		if (alpha == 0) return {};
		Pixel pixel{};
		for (size_t channel = 0; channel < 3; channel++)
			pixel[channel] = (foreground[channel] * front + background[channel] * back) / alpha;
		pixel[3] = alpha * 255.0;
		return pixel;
	}
}
