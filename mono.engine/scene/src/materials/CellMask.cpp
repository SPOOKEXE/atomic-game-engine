#include <engine/scene/materials/CellMask.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace engine::scene {
	namespace {
		// A run of cells is written in digits of five bits, the lowest first, and the sixth bit says
		// that another digit follows.
		constexpr std::string_view MASK_DIGITS =
			"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
		constexpr uint32_t MASK_MORE = 32;
		// Cells too busy for runs come after this mark, six to a digit, the first in the lowest bit.
		constexpr char MASK_PLAIN = '.';
		constexpr uint32_t MASK_BITS = 6;

		// Five arms, blunt at the top.
		bool InStar(float x, float y, float z) {
			constexpr float ARM = 2.0f * std::numbers::pi_v<float> / 5.0f;
			const float turn = std::atan2(x, y);
			const float off = std::abs(turn - std::round(turn / ARM) * ARM);
			// The straight line from the end of an arm to the notch beside it.
			constexpr float END = 0.96f, NOTCH = 0.42f;
			const float half = ARM * 0.5f;
			const float edge =
				END * NOTCH * std::sin(half) / (END * std::sin(off) + NOTCH * std::sin(half - off));
			return std::hypot(x, y) < edge * (1.0f - 0.45f * z * z);
		}
		bool InHeart(float x, float y, float z) {
			const float wide = 1.22f / std::sqrt(std::max(1.0f - 0.8f * z * z, 0.05f));
			x *= wide;
			y = y * wide + 0.12f;
			const float round = x * x + y * y - 1.0f;
			return round * round * round - x * x * y * y * y < 0.0f;
		}
		// Six sides that lean together over the last third, to a point off the middle.
		bool InCrystal(float x, float y, float z) {
			const float over = std::max((z - 0.62f) / 0.38f, 0.0f), wide = 0.8f * (1.0f - over);
			x -= 0.16f * over;
			const float side = std::abs(x) * 0.8660254f + std::abs(y) * 0.5f;
			return std::max(side, std::abs(y)) < wide;
		}
		bool InHoop(float x, float y, float z) {
			const float across = (std::hypot(x, y) - 0.66f) / 0.3f, up = (z - 0.5f) / 0.5f;
			return across * across + up * up < 1.0f;
		}
		bool InBox(float x, float y, float) {
			return std::max(std::abs(x), std::abs(y)) < 0.9f;
		}
	}

	CellMask EmptyMask(std::string_view name, uint32_t cells, uint32_t layers) {
		CellMask mask;
		mask.Name = name;
		mask.Cells = std::clamp(cells, CellMask::LEAST_CELLS, CellMask::MOST_CELLS);
		mask.Layers = std::clamp(layers, 1u, CellMask::MOST_LAYERS);
		mask.Solid.assign(mask.At(0, 0, mask.Layers), 0);
		return mask;
	}

	CellMask MakeMask(
		std::string_view name,
		uint32_t cells,
		uint32_t layers,
		const std::function<bool(float x, float y, float z)> &solid
	) {
		CellMask mask = EmptyMask(name, cells, layers);
		const auto middle = [](uint32_t at, uint32_t count) { return (float(at) + 0.5f) / float(count); };
		size_t at = 0;
		for (uint32_t layer = 0; layer < mask.Layers; ++layer)
			for (uint32_t row = 0; row < mask.Cells; ++row)
				for (uint32_t column = 0; column < mask.Cells; ++column)
					mask.Solid[at++] = solid(
										   middle(column, mask.Cells) * 2.0f - 1.0f,
										   1.0f - middle(row, mask.Cells) * 2.0f,
										   middle(layer, mask.Layers)
									   )
										   ? 1
										   : 0;
		return mask;
	}

	CellMask ResizeMask(const CellMask &mask, uint32_t cells, uint32_t layers) {
		if (mask.Solid.empty()) return EmptyMask(mask.Name, cells, layers);
		const auto from = [](float share, uint32_t count) {
			return std::min(static_cast<uint32_t>(share * float(count)), count - 1);
		};
		return MakeMask(mask.Name, cells, layers, [&](float x, float y, float z) {
			return mask.Solid[mask
								  .At(from(x * 0.5f + 0.5f, mask.Cells),
									  from(0.5f - y * 0.5f, mask.Cells),
									  from(z, mask.Layers))] != 0;
		});
	}

	std::string WriteMaskCells(const CellMask &mask) {
		std::string text;
		const size_t sheet = size_t(mask.Cells) * mask.Cells;
		// How each cell differs from the one under it, as runs of the same and of others by turns.
		uint8_t last = 0;
		uint32_t run = 0;
		const auto end = [&] {
			for (; run >= MASK_MORE; run /= MASK_MORE)
				text += MASK_DIGITS[MASK_MORE + run % MASK_MORE];
			text += MASK_DIGITS[run];
			run = 0;
		};
		for (size_t at = 0; at < mask.Solid.size(); ++at) {
			const uint8_t differs = mask.Solid[at] ^ (at >= sheet ? mask.Solid[at - sheet] : uint8_t(0));
			if (differs != last) end();
			last = differs;
			++run;
		}
		// What is left out goes on like the layer under it.
		if (last != 0) end();
		if (text.size() <= mask.Solid.size() / MASK_BITS) return text;
		std::string plain(1, MASK_PLAIN);
		for (size_t at = 0; at < mask.Solid.size(); at += MASK_BITS) {
			uint32_t digit = 0;
			for (uint32_t bit = 0; bit < MASK_BITS && at + bit < mask.Solid.size(); ++bit)
				digit |= uint32_t(mask.Solid[at + bit] != 0) << bit;
			plain += MASK_DIGITS[digit];
		}
		return plain.size() < text.size() ? plain : text;
	}

	bool ReadMaskCells(std::string_view text, CellMask &mask) {
		const size_t sheet = size_t(mask.Cells) * mask.Cells, all = sheet * mask.Layers;
		std::vector<uint8_t> cells(all, 0);
		if (text.starts_with(MASK_PLAIN)) {
			text.remove_prefix(1);
			if (text.size() != (all + MASK_BITS - 1) / MASK_BITS) return false;
			for (size_t at = 0; at < all; ++at) {
				const size_t digit = MASK_DIGITS.find(text[at / MASK_BITS]);
				if (digit == MASK_DIGITS.npos) return false;
				cells[at] = digit >> (at % MASK_BITS) & 1;
			}
			mask.Solid = std::move(cells);
			return true;
		}
		size_t at = 0;
		uint8_t differs = 0;
		while (!text.empty()) {
			size_t run = 0, scale = 1;
			for (bool more = true; more; scale *= MASK_MORE) {
				if (text.empty() || scale > all) return false;
				const size_t digit = MASK_DIGITS.find(text.front());
				if (digit == MASK_DIGITS.npos) return false;
				text.remove_prefix(1);
				more = digit >= MASK_MORE;
				run += digit % MASK_MORE * scale;
			}
			if (run > all - at) return false;
			std::fill_n(cells.begin() + static_cast<ptrdiff_t>(at), run, differs);
			at += run;
			differs ^= 1;
		}
		for (size_t cell = sheet; cell < all; ++cell)
			cells[cell] ^= cells[cell - sheet];
		mask.Solid = std::move(cells);
		return true;
	}

	const CellMask *StockMask(ShellShape shape) {
		constexpr uint32_t CELLS = 48, LAYERS = 32;
		const auto made = [](ShellShape of, bool (*solid)(float, float, float)) {
			return MakeMask(Describe(of), CELLS, LAYERS, solid);
		};
		static const std::array<CellMask, 5> STOCK{
			made(ShellShape::Box, InBox),
			made(ShellShape::Star, InStar),
			made(ShellShape::Heart, InHeart),
			made(ShellShape::Crystal, InCrystal),
			made(ShellShape::Hoop, InHoop),
		};
		const auto found = std::ranges::find(STOCK, Describe(shape), &CellMask::Name);
		return found == STOCK.end() ? nullptr : &*found;
	}
}
