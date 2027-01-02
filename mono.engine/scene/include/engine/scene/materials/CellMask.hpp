#pragma once

// A shape as a block of cells that are solid or empty: the pieces of `ScatterStyle` that are drawn
// or coded and not worked out from sliders.
//
//   |mask=Cog;cells=24;layers=8;solid=...|piece=Cogs;shape=Custom;mask=Cog
//
// The members of `ShellShape` after `Custom` are such blocks too, made once by `StockMask`. So a
// shape somebody codes and one of the engine's go the same way through the packer and the shader.
//
// @tier L7 · shared

#include <engine/scene/materials/ShellShapes.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::scene {
	// A named shape made of layers of square cells.
	struct CellMask {
		static constexpr uint32_t LEAST_CELLS = 2, MOST_CELLS = 64, MOST_LAYERS = 32;

		// Unlike any other of the stack.
		std::string Name;
		// How many cells are on a side, and how many layers are over one another.
		uint32_t Cells = 0, Layers = 0;
		// 1 where it is solid. Rows run from the top of the drawing down, layers from the foot up.
		std::vector<uint8_t> Solid;

		size_t At(uint32_t column, uint32_t row, uint32_t layer) const {
			return column + size_t(Cells) * (row + size_t(Cells) * layer);
		}
		bool operator==(const CellMask &) const = default;
	};

	// An empty block. Sizes out of range are moved into it.
	CellMask EmptyMask(std::string_view name, uint32_t cells, uint32_t layers);
	// Asks for every cell whether it is solid: `x` and `y` are -1 to 1 with `y` up the drawing, `z` is
	// 0 at the foot and 1 at the top.
	CellMask MakeMask(
		std::string_view name,
		uint32_t cells,
		uint32_t layers,
		const std::function<bool(float x, float y, float z)> &solid
	);
	// The same shape in another number of cells and layers.
	CellMask ResizeMask(const CellMask &mask, uint32_t cells, uint32_t layers);

	// The cells as text without `;`, `|` or `=`. A layer like the one under it takes next to nothing.
	std::string WriteMaskCells(const CellMask &mask);
	// Fills `mask.Solid`, whose `Cells` and `Layers` are set. False when the text is of another size.
	bool ReadMaskCells(std::string_view text, CellMask &mask);

	// The block a member after `ShellShape::Custom` stands for, or null for any other.
	const CellMask *StockMask(ShellShape shape);

	// Whether pieces of that shape are cut out of a block of cells.
	constexpr bool IsMasked(ShellShape shape) {
		return shape >= ShellShape::Custom;
	}
}
