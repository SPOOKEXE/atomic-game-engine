#pragma once

// How the strands of a coat are shaped, spaced and coloured, as one line of text.
//
//   strand:layers=40;layerCurve=0.6;square=0.8;tipWidth=0;tip=1.4,1.2,1.1
//
// The text is the value of a shader's `strand` texture, so a Material keeps it, saves it and
// sends it like the name of a picture and a script sets it with `SetMaterialTexture`. The
// renderer reads the text and hands the shader the numbers; there is no file behind it.
// A name left out keeps its default, and the defaults are `engine.Fur` with no style.
//
// @tier L7 · shared

#include <engine/core/types/Color3.hpp>
#include <engine/scene/materials/StyleFields.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace engine::scene {
	// What a coat of combed hair is made of.
	enum class StrandDrawing : uint8_t {
		// Single strands and locks.
		Strands,
		// Soft lines along the way the hair lies, with no gaps: the smoothest coat and the cheapest. They
		// need
		// `Comb` above 0.
		Streaks,
		// Strands that stand on streaks.
		Both,
		// Fine hairs in locks of eight around a guide. All guides are the one path of `Path1` to `Path4`,
		// each turned,
		// stretched and leaning its own way. They need `Comb` above 0 too.
		Curves,
	};
	constexpr std::string_view Describe(StrandDrawing drawing) {
		switch (drawing) {
		case StrandDrawing::Strands:
			return "Strands";
		case StrandDrawing::Streaks:
			return "Streaks";
		case StrandDrawing::Both:
			return "Both";
		case StrandDrawing::Curves:
			return "Curves";
		}
		return {};
	}

	// Lengths are shares of the coat's `size`, `height` or of one strand's cell, so one
	// style fits an animal of any size.
	struct StrandStyle {
		// A `StrandDrawing`.
		float Drawn = 0.0f;
		// How far up the streaks of `Both` fill the coat, as a share of the height.
		float Ground = 0.5f;

		// How far a guide of `Curves` lies to the side at a quarter, a half and three quarters of its way and
		// at its tip, as shares of its length. At its root it is 0.
		//@{
		float Path1 = 0.006f;
		float Path2 = -0.008f;
		float Path3 = 0.006f;
		float Path4 = 0.03f;
		//@}
		// How much its hairs differ in thickness.
		float Mixed = 0.4f;

		// The cut through one strand.
		//@{
		// Its narrow side over its wide one: 1 is round.
		float Aspect = 1.0f;
		// -1 a star with four points, 0 an ellipse, 1 a rectangle.
		float Square = 0.0f;
		// 0 every strand faces the way it is combed, 1 each its own way.
		float Turn = 0.0f;
		// Whole turns round itself from root to tip.
		float Twist = 0.0f;
		//@}

		// How wide it is on its way up, as shares of its cell, and where its middle is.
		//@{
		float RootWidth = 0.85f;
		float MiddleWidth = 0.56f;
		float TipWidth = 0.0f;
		float MiddleAt = 0.5f;
		//@}

		// Where strands stand.
		//@{
		// Cells across one `size`.
		float Strands = 70.0f;
		// The share of cells that hold a strand.
		float Density = 1.0f;
		// 0 in rows, 1 anywhere in their cells.
		float Scatter = 0.7f;
		// How bare the thin places get, and how wide they are.
		float Patches = 0.0f;
		float PatchSize = 0.3f;
		// The share of the height with no gaps.
		float Fill = 0.12f;
		//@}

		// How they lie.
		//@{
		// From a half on they run along the skin and not out of it, from the top of the
		// Material's picture to its bottom: long hair on a sheet that hangs as the hair does.
		// `Strands` and `Tufts` then lie across the picture, and the ends are ragged.
		float Lying = 0.0f;
		// How far tips lie over, as shares of the height, and which way in degrees.
		float Comb = 0.0f;
		float CombTurn = 0.0f;
		// How far a strand leans its own way.
		float Stray = 0.0f;
		// How wide it waves, and how often on its way up.
		float Curl = 0.0f;
		float CurlTurns = 1.5f;
		// How much strands differ in length.
		float Uneven = 0.5f;
		//@}

		// Tufts: strands closing to a point.
		//@{
		float Tufts = 9.0f;
		float Clump = 0.6f;
		// How far the ends come away from the tuft again.
		float Loose = 0.0f;
		//@}

		// Large places that differ in how they clump, how long they grow and how they lie.
		//@{
		float BiomeSize = 0.8f;
		float BiomeClump = 0.0f;
		float BiomeLength = 0.0f;
		float BiomeLean = 0.0f;
		//@}

		// The Material's colour is multiplied by these along a strand.
		//@{
		core::Color3 Root{1.0f, 1.0f, 1.0f};
		core::Color3 Middle{1.0f, 1.0f, 1.0f};
		core::Color3 Tip{1.35f, 1.3f, 1.22f};
		float ColourAt = 0.45f;
		// How dark it is down between the strands.
		float Shade = 0.72f;
		// How much strands and tufts differ in brightness.
		float StrandTint = 0.35f;
		float TuftTint = 0.25f;
		// 0 dull wool to 1 wet hair.
		float Shine = 0.3f;
		//@}

		// How far strands run into their neighbours in colour, length and light: 0 each stands out, 1 a
		// brushed coat with no lines. And the share of the locks that does so, the others stay coarse.
		//@{
		float Smooth = 0.0f;
		float SmoothShare = 1.0f;
		//@}

		// The layers the coat is cut into.
		//@{
		float Layers = 32.0f;
		// 0 the same distance between all, 1 far apart at the roots and close at the
		// tips, -1 the other way round.
		float LayerCurve = 0.0f;
		//@}

		// The fins that stand on the silhouette, 0 none, and the strands among them that
		// reach over the others: how far as a share of the height, and how many.
		//@{
		float Fins = 1.0f;
		float Accent = 0.0f;
		float AccentShare = 0.15f;
		//@}

		bool operator==(const StrandStyle &) const = default;
	};

	// One number of a style, for text and for sliders.
	using StrandField = StyleField;

	// How many four-number texels a style's texture is wide.
	inline constexpr uint32_t STRAND_TEXELS = 13;

	// Every number of a style, in the order an editor shows them.
	std::span<const StrandField> StrandFields();
	// The numbers of one field, `Count` of them.
	// All of them, as `StrandFields` indexes them.
	inline float *StyleValues(StrandStyle &style) {
		return reinterpret_cast<float *>(&style);
	}
	std::span<float> StrandValue(StrandStyle &style, const StrandField &field);
	std::span<const float> StrandValue(const StrandStyle &style, const StrandField &field);

	bool IsStrandStyle(std::string_view text);
	// Reads a style. Values out of range are moved into it.
	// @param problem Why, when it answers false: the text is no style or names no number.
	bool ParseStrandStyle(std::string_view text, StrandStyle &out, std::string *problem = nullptr);
	// The text of a style. Numbers at their default are left out.
	std::string FormatStrandStyle(const StrandStyle &style);

	// What the shader takes `Drawn` as: the share of the height that streaks fill, or 2 for curves.
	float StreakShare(const StrandStyle &style);

	// What the shader reads: `ReadCoat` in `engine-shell.glsl` unpacks it.
	std::array<float, STRAND_TEXELS * 4> StrandTexels(const StrandStyle &style);

	// How wide a strand is `along` its way from root to tip, as the shader has it.
	float StrandWidth(const StrandStyle &style, float along);
	// How far from the middle the edge of a strand's cut is, `angle` radians from its wide
	// side, where that side reaches 1.
	float StrandEdge(const StrandStyle &style, float angle);
	// Where a layer stands between the skin at 0 and the outermost at 1.
	// @param step Which layer, as a share of their number.
	float StrandLayer(float curve, float step);
}
