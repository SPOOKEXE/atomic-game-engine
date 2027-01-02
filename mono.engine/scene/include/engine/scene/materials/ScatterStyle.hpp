#pragma once

// Biomes in a stack and the small pieces that grow in them, as one line of text.
//
//   scatter:layers=48|biome=Meadow;size=2;cover=0.7|biome=Clover;in=Meadow;size=0.4
//   |piece=Blades;in=Meadow;shape=Tuft|piece=Rosettes;in=Clover;shape=Ring;count=6
//
// The text is the value of a shader's `scatter` texture, as a strand style is of `strand`:
// a Material keeps it, saves it and sends it, the renderer hands the shader its numbers and
// there is no file behind it. `docs/engine/SCATTER.md` is the guide.
//
// A biome is a noise that says where it lies, and `In` puts one inside another. What it
// scales reaches everything in it, so a stack put into a stack stays one thing with one size.
//
// @tier L7 · shared

#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/materials/CellMask.hpp>
#include <engine/scene/materials/ShellShapes.hpp>
#include <engine/scene/materials/StyleFields.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::scene {
	// What every biome of a stack shares.
	struct ScatterCommon {
		// The slices the pieces are cut into, and where they are close together; see
		// `StrandStyle::LayerCurve`.
		float Layers = 48.0f;
		float LayerCurve = 0.0f;
		float Fins = 0.6f;
		// Another number is another place of the same kind.
		float Seed = 0.0f;
		// How dark it is under pieces and between them.
		float Shade = 0.7f;

		bool operator==(const ScatterCommon &) const = default;
	};

	// Where a biome lies and what it does to all that is in it. Sizes are shares of the
	// Material's `size`, times the `Scale` of the biomes it is in.
	struct BiomeNumbers {
		// The noise, a `ShellNoise`.
		//@{
		float Noise = 0.0f;
		float Size = 1.0f;
		float Detail = 2.0f;
		float Rough = 0.5f;
		float Warp = 0.0f;
		float Seed = 0.0f;
		//@}
		// The share of the ground it takes, and how soft its edge is.
		//@{
		float Cover = 0.5f;
		float Edge = 0.25f;
		//@}
		// How it is laid over the ones before it, a `ShellMix`.
		//@{
		float Mix = 0.0f;
		// How much of its ground those before it lose.
		float Claim = 0.0f;
		// 1 grows only where the skin faces up, -1 only below, 0 anywhere.
		float Facing = 0.0f;
		//@}
		// What it does to all in it.
		//@{
		float Scale = 1.0f;
		float Amount = 1.0f;
		float Tall = 1.0f;
		core::Color3 Tint{1.0f, 1.0f, 1.0f};
		//@}
		// The colour of its ground, and how much it covers the Material's own.
		//@{
		core::Color3 Ground{0.05f, 0.06f, 0.02f};
		float GroundAmount = 0.0f;
		//@}
		float Show = 1.0f;

		bool operator==(const BiomeNumbers &) const = default;
	};

	// Every number of one kind of piece: its shape, where it stands, its form and its colours.
	struct PieceNumbers {
		// A `ShellShape`.
		float Shape = 0.0f;
		// Where it stands.
		//@{
		// How far one is from the next, a share of `size`.
		float Spacing = 0.12f;
		float Density = 1.0f;
		// 0 evenly spread, 1 in groups with bare places between.
		float Gather = 0.0f;
		float Scatter = 0.8f;
		//@}
		// Its form. Widths are shares of `Spacing` and heights of the Material's `height`.
		//@{
		float Width = 0.9f;
		float Height = 0.5f;
		float Uneven = 0.4f;
		float Lean = 0.3f;
		// Blades across a tuft, leaves in a ring or petals.
		float Count = 6.0f;
		float Rows = 2.0f;
		float Leaf = 0.6f;
		float Point = 0.4f;
		// -1 leaves droop, 0 they arch, 1 they rise to their ends.
		float Cup = 0.0f;
		float Stem = 0.18f;
		// The share of the height the bloom or the cap takes.
		float Head = 0.45f;
		float Spots = 0.4f;
		// How far each block of cells is turned its own way. At 0 all stand like the drawing.
		float Turn = 1.0f;
		//@}
		// Its colours.
		//@{
		core::Color3 Root{0.03f, 0.1f, 0.02f};
		core::Color3 Tip{0.3f, 0.5f, 0.08f};
		core::Color3 Heart{0.85f, 0.5f, 0.05f};
		core::Color3 Stalk{0.12f, 0.25f, 0.05f};
		float Vary = 0.3f;
		float Shine = 0.2f;
		// Which cell of the Material's texture `pictures` it wears, 1 to 16 by rows. 0 is none.
		float Picture = 0.0f;
		//@}
		float Show = 1.0f;

		bool operator==(const PieceNumbers &) const = default;
	};

	// One biome of a stack: its name, the biome it lies in and its numbers.
	struct ScatterBiome {
		// Unlike any other of the stack.
		std::string Name;
		// The earlier biome it lies in, or empty for all the ground.
		std::string In;
		BiomeNumbers Numbers;

		bool operator==(const ScatterBiome &) const = default;
	};

	// One kind of piece of a stack: the biome it grows in, its mask and its numbers.
	struct ScatterPiece {
		std::string Name;
		// The biome it grows in, or empty for everywhere.
		std::string In;
		// The mask of the stack that `ShellShape::Custom` is cut out of.
		std::string Mask;
		PieceNumbers Numbers;

		bool operator==(const ScatterPiece &) const = default;
	};

	// A whole stack: what all of it shares, its biomes and its pieces.
	struct ScatterStyle {
		ScatterCommon Common;
		std::vector<ScatterBiome> Biomes;
		std::vector<ScatterPiece> Pieces;
		std::vector<CellMask> Masks;

		bool operator==(const ScatterStyle &) const = default;
	};

	inline constexpr size_t MAXIMUM_SCATTER_BIOMES = 12;
	inline constexpr size_t MAXIMUM_SCATTER_PIECES = 16;
	inline constexpr size_t MAXIMUM_SCATTER_MASKS = 8;
	inline constexpr size_t MAXIMUM_SCATTER_NAME = 32;

	std::span<const StyleField> ScatterCommonFields();
	// `StyleField::For` is of its `ShellNoise`: `Size` does nothing to a noise that is everywhere.
	std::span<const StyleField> BiomeFields();
	// And here of its `ShellShape`: `Head` does nothing to a tuft.
	std::span<const StyleField> PieceFields();
	// The enums those fields choose from, for whoever tells scripts of them.
	std::span<const StyleEnum *const> ShellEnums();
	// The floats a table of fields indexes.
	//@{
	inline float *StyleValues(ScatterCommon &numbers) {
		return reinterpret_cast<float *>(&numbers);
	}
	inline float *StyleValues(BiomeNumbers &numbers) {
		return reinterpret_cast<float *>(&numbers);
	}
	inline float *StyleValues(PieceNumbers &numbers) {
		return reinterpret_cast<float *>(&numbers);
	}
	//@}

	bool IsScatterStyle(std::string_view text);
	// Reads a stack. Numbers out of range are moved into it.
	// @param problem Why, when it answers false: `out` is then as it was.
	bool ParseScatterStyle(std::string_view text, ScatterStyle &out, std::string *problem = nullptr);
	// Whether a stack holds together: names, order and counts. `ParseScatterStyle` asks it too.
	bool CheckScatterStyle(const ScatterStyle &style, std::string *problem = nullptr);
	std::string FormatScatterStyle(const ScatterStyle &style);

	// Letters, digits, spaces, `-` and `_`, beginning with a letter.
	bool IsScatterName(std::string_view name);
	ScatterBiome *FindBiome(ScatterStyle &style, std::string_view name);
	const ScatterBiome *FindBiome(const ScatterStyle &style, std::string_view name);
	// `name`, or with the first number after it that no biome has.
	std::string FreeBiomeName(const ScatterStyle &style, std::string_view name);

	CellMask *FindMask(ScatterStyle &style, std::string_view name);
	const CellMask *FindMask(const ScatterStyle &style, std::string_view name);
	// The block a piece is cut out of, its own or one of the engine's, or null for the other shapes.
	const CellMask *MaskOf(const ScatterStyle &style, const ScatterPiece &piece);
	// `name`, or with the first number after it that no mask has.
	std::string FreeMaskName(const ScatterStyle &style, std::string_view name);

	// Edits that keep a stack whole.
	//@{
	bool RenameMask(ScatterStyle &style, std::string_view from, std::string_view to);
	// Takes out a mask. Pieces that wore it are boxes.
	bool RemoveMask(ScatterStyle &style, std::string_view name);
	// Everything that names the biome follows.
	bool RenameBiome(ScatterStyle &style, std::string_view from, std::string_view to);
	// Takes out a biome with all that is in it.
	bool RemoveBiome(ScatterStyle &style, std::string_view name);
	// Moves a biome past its neighbour that lies in the same one, with all that is in both.
	bool MoveBiome(ScatterStyle &style, std::string_view name, bool later);
	// Lays a biome with all that is in it into another one, or on all the ground when `in` is
	// empty. It moves behind that one when it has to. A biome cannot lie in what is in itself.
	bool PutBiome(ScatterStyle &style, std::string_view name, std::string_view in);
	// One biome with all that is in it, as a stack of its own.
	ScatterStyle TakeBiome(const ScatterStyle &style, std::string_view name);
	// Puts `from` into the biome `in` of `style`, or on all its ground: a new biome called
	// after `name` holds it, whose noise says where it lies, how large all in it is and how
	// dense. A stack that is one biome already has that one, and gets no other.
	//
	// @return The name the new biome has, or empty with `problem` when there is no room.
	std::string AddStack(
		ScatterStyle &style,
		const ScatterStyle &from,
		std::string_view name,
		std::string_view in,
		float scale = 1.0f,
		float amount = 1.0f,
		std::string *problem = nullptr
	);
	//@}

	// How much of a place each biome has, 0 to 1, in the order of `Biomes`. The shader works
	// out the same, to a few last bits.
	//
	// @param place In shares of the Material's `size`.
	// @param up    How far the skin faces up there, -1 to 1.
	std::vector<float> SampleBiomes(const ScatterStyle &style, const core::Vector3 &place, float up = 1.0f);

	// What the shader reads, four numbers a texel: `engine-scatter.glsl` unpacks it. Hidden
	// biomes and pieces are not in it, pieces are sorted by height, and everything a biome
	// does to what is in it is done.
	//
	// The first row is `SCATTER_TEXELS` wide. Under it, in as many rows as they need, lie the masks
	// that are worn: a texel is one column of cells, with its lower sixteen layers as the bits of
	// `x` and the upper ones as those of `y`.
	inline constexpr uint32_t SCATTER_HEAD_TEXELS = 2;
	inline constexpr uint32_t SCATTER_BIOME_TEXELS = 5;
	inline constexpr uint32_t SCATTER_PIECE_TEXELS = 10;
	inline constexpr uint32_t SCATTER_TEXELS = SCATTER_HEAD_TEXELS +
											   SCATTER_BIOME_TEXELS * MAXIMUM_SCATTER_BIOMES +
											   SCATTER_PIECE_TEXELS * MAXIMUM_SCATTER_PIECES;
	std::vector<float> ScatterTexels(const ScatterStyle &style);

	// Stacks to start from, and to put into others.
	struct ScatterPreset {
		std::string_view Name;
		std::string_view Text;
		// What the Material's `size` and `height` are made for.
		float Size = 1.0f;
		float Height = 0.25f;
	};
	std::span<const ScatterPreset> ScatterPresets();
	const ScatterPreset *FindScatterPreset(std::string_view name);
}
