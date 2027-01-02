#include <engine/scene/materials/StrandStyle.hpp>

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace engine::scene {
	namespace {
		constexpr std::string_view STRAND_PREFIX = "strand:";

		// A style is floats and nothing else, so a field is a place among them.
		static_assert(std::is_trivially_copyable_v<StrandStyle> && sizeof(StrandStyle) % sizeof(float) == 0);
#define STRAND_AT(member) static_cast<uint32_t>(offsetof(StrandStyle, member) / sizeof(float))
		// clang-format off
		constexpr StyleEnum STRAND_DRAWINGS{"StrandDrawing", STYLE_MEMBERS<StrandDrawing>};
		constexpr StrandField STRAND_FIELDS[] = {
			{"drawn", "Drawn as", "Drawing",
			 "Single strands, soft lines along combed hair, strands that stand on such lines, or fine curved hairs",
			 STRAND_AT(Drawn), 1, 0.0f, 3.0f, StyleKind::Choice, &STRAND_DRAWINGS},
			{"ground", "Lines up to", "Drawing",
			 "How far up the lines fill the coat that strands stand on",
			 STRAND_AT(Ground), 1, 0.05f, 0.95f, StyleKind::Number, nullptr, StyleBit(StrandDrawing::Both)},

			{"path1", "At a quarter", "Path",
			 "How far to the side the path of every lock lies at a quarter of its way, in lengths",
			 STRAND_AT(Path1), 1, -0.3f, 0.3f, StyleKind::Number, nullptr, StyleBit(StrandDrawing::Curves)},
			{"path2", "At a half", "Path",
			 "How far to the side it lies at its middle, in lengths",
			 STRAND_AT(Path2), 1, -0.3f, 0.3f, StyleKind::Number, nullptr, StyleBit(StrandDrawing::Curves)},
			{"path3", "At three quarters", "Path",
			 "How far to the side it lies at three quarters, in lengths",
			 STRAND_AT(Path3), 1, -0.3f, 0.3f, StyleKind::Number, nullptr, StyleBit(StrandDrawing::Curves)},
			{"path4", "At the tip", "Path",
			 "How far to the side it lies at its tip, in lengths",
			 STRAND_AT(Path4), 1, -0.3f, 0.3f, StyleKind::Number, nullptr, StyleBit(StrandDrawing::Curves)},
			{"mixed", "Thick and thin", "Path",
			 "How much hairs differ in thickness",
			 STRAND_AT(Mixed), 1, 0.0f, 1.0f, StyleKind::Number, nullptr, StyleBit(StrandDrawing::Curves)},

			{"aspect", "Roundness", "Strand",
			 "1 is round, less is an ellipse and then a blade",
			 STRAND_AT(Aspect), 1, 0.08f, 1.0f},
			{"square", "Squareness", "Strand",
			 "-1 a star, 0 an ellipse, 1 a rectangle",
			 STRAND_AT(Square), 1, -1.0f, 1.0f},
			{"turn", "Turned apart", "Strand",
			 "0 all strands face one way, 1 each its own",
			 STRAND_AT(Turn), 1, 0.0f, 1.0f},
			{"twist", "Twist", "Strand",
			 "Whole turns round itself from root to tip",
			 STRAND_AT(Twist), 1, -4.0f, 4.0f},

			{"rootWidth", "Root thickness", "Thickness",
			 "How much of its cell a strand fills at the skin",
			 STRAND_AT(RootWidth), 1, 0.0f, 1.5f},
			{"middleWidth", "Middle thickness", "Thickness",
			 "How much of its cell a strand fills at its middle",
			 STRAND_AT(MiddleWidth), 1, 0.0f, 1.5f},
			{"tipWidth", "Tip thickness", "Thickness",
			 "How much of its cell a strand fills at its end: 0 is a point",
			 STRAND_AT(TipWidth), 1, 0.0f, 1.5f},
			{"middleAt", "Middle at", "Thickness",
			 "Where its middle is, from root to tip",
			 STRAND_AT(MiddleAt), 1, 0.05f, 0.95f},

			{"strands", "Strands", "Density",
			 "How many lie across one size. More stand closer and are thinner",
			 STRAND_AT(Strands), 1, 2.0f, 1200.0f},
			{"density", "Density", "Density",
			 "The share of places that hold a strand",
			 STRAND_AT(Density), 1, 0.0f, 1.0f},
			{"scatter", "Scatter", "Density",
			 "0 strands stand in rows, 1 anywhere",
			 STRAND_AT(Scatter), 1, 0.0f, 1.0f},
			{"patches", "Thin patches", "Density",
			 "How bare the thin places get",
			 STRAND_AT(Patches), 1, 0.0f, 1.0f},
			{"patchSize", "Patch size", "Density",
			 "How wide the thin places are, in sizes",
			 STRAND_AT(PatchSize), 1, 0.02f, 4.0f},
			{"fill", "Solid base", "Density",
			 "The share of the height with no gaps",
			 STRAND_AT(Fill), 1, 0.0f, 1.0f},

			{"lying", "Along the skin", "Lie",
			 "0 strands stand up, 1 they lie: the way the coat picture says, or down the UVs like long hair",
			 STRAND_AT(Lying), 1, 0.0f, 1.0f, StyleKind::Switch},
			{"comb", "Combed over", "Lie",
			 "How far tips lie over, in heights",
			 STRAND_AT(Comb), 1, 0.0f, 8.0f},
			{"combTurn", "Combed towards", "Lie",
			 "Degrees from the way it lies by itself",
			 STRAND_AT(CombTurn), 1, -180.0f, 180.0f},
			{"stray", "Deviation", "Lie",
			 "How far each strand leans its own way",
			 STRAND_AT(Stray), 1, 0.0f, 1.0f},
			{"curl", "Curl", "Lie",
			 "How wide a strand waves",
			 STRAND_AT(Curl), 1, 0.0f, 1.0f},
			{"curlTurns", "Curl turns", "Lie",
			 "How often it waves on its way up",
			 STRAND_AT(CurlTurns), 1, 0.0f, 8.0f},
			{"uneven", "Uneven length", "Lie",
			 "How much strands differ in length",
			 STRAND_AT(Uneven), 1, 0.0f, 1.0f},

			{"tufts", "Tufts", "Clumps",
			 "How many lie across one size",
			 STRAND_AT(Tufts), 1, 0.5f, 400.0f},
			{"clump", "Clumping", "Clumps",
			 "0 strands stand alone, 1 each tuft closes to a point, below 0 curves part to their ends",
			 STRAND_AT(Clump), 1, -1.0f, 1.0f},
			{"loose", "Free ends", "Clumps",
			 "How far ends come away from their tuft again",
			 STRAND_AT(Loose), 1, 0.0f, 1.0f},
			{"biomeSize", "Biome size", "Clumps",
			 "How wide the places are that differ, in sizes",
			 STRAND_AT(BiomeSize), 1, 0.05f, 8.0f},
			{"biomeClump", "Biome clumping", "Clumps",
			 "How much large places differ in clumping",
			 STRAND_AT(BiomeClump), 1, 0.0f, 1.0f},
			{"biomeLength", "Biome length", "Clumps",
			 "How much large places differ in length",
			 STRAND_AT(BiomeLength), 1, 0.0f, 1.0f},
			{"biomeLean", "Biome swirl", "Clumps",
			 "How much large places differ in the way they are combed",
			 STRAND_AT(BiomeLean), 1, 0.0f, 1.0f},

			{"root", "Root colour", "Gradient",
			 "Multiplies the Material's colour at the skin",
			 STRAND_AT(Root), 3, 0.0f, 4.0f},
			{"middle", "Middle colour", "Gradient",
			 "Multiplies the Material's colour at the middle of the gradient",
			 STRAND_AT(Middle), 3, 0.0f, 4.0f},
			{"tip", "Tip colour", "Gradient",
			 "Multiplies the Material's colour at the ends",
			 STRAND_AT(Tip), 3, 0.0f, 4.0f},
			{"colourAt", "Gradient middle", "Gradient",
			 "Where the middle colour is, from root to tip",
			 STRAND_AT(ColourAt), 1, 0.05f, 0.95f},
			{"shade", "Depth shade", "Gradient",
			 "How dark it is down between the strands",
			 STRAND_AT(Shade), 1, 0.0f, 1.0f},
			{"strandTint", "Strand contrast", "Gradient",
			 "How much strands differ in brightness",
			 STRAND_AT(StrandTint), 1, 0.0f, 1.0f},
			{"tuftTint", "Tuft contrast", "Gradient",
			 "How much tufts differ in brightness",
			 STRAND_AT(TuftTint), 1, 0.0f, 1.0f},
			{"shine", "Shine", "Gradient",
			 "0 dull wool, 1 wet hair",
			 STRAND_AT(Shine), 1, 0.0f, 1.0f},

			{"smooth", "Smoothness", "Smoothness",
			 "How far strands run into their neighbours: 0 coarse lines, 1 a brushed coat",
			 STRAND_AT(Smooth), 1, 0.0f, 1.0f},
			{"smoothShare", "Smooth share", "Smoothness",
			 "The share of the locks that are smooth, the others stay coarse",
			 STRAND_AT(SmoothShare), 1, 0.0f, 1.0f},

			{"layers", "Layers", "Layers",
			 "How many slices the coat is cut into, seen from close by. Far off it takes fewer",
			 STRAND_AT(Layers), 1, 2.0f, 64.0f, StyleKind::Whole},
			{"layerCurve", "Spacing curve", "Layers",
			 "1 far apart at the roots and close at the tips, -1 the other way",
			 STRAND_AT(LayerCurve), 1, -1.0f, 1.0f},

			{"fins", "Fins", "Silhouette",
			 "How far round from the silhouette fins stand, 0 none. Hair that lies down the UVs has none",
			 STRAND_AT(Fins), 1, 0.0f, 1.0f},
			{"accent", "Accent length", "Silhouette",
			 "How far some strands reach over the coat, in heights",
			 STRAND_AT(Accent), 1, 0.0f, 1.5f},
			{"accentShare", "Accent share", "Silhouette",
			 "The share of the strands that reach over the coat",
			 STRAND_AT(AccentShare), 1, 0.0f, 1.0f},
		};
		// clang-format on
#undef STRAND_AT

		const float *StrandFloats(const StrandStyle &style) {
			return reinterpret_cast<const float *>(&style);
		}
	}

	std::span<const StrandField> StrandFields() {
		return STRAND_FIELDS;
	}

	std::span<float> StrandValue(StrandStyle &style, const StrandField &field) {
		return {reinterpret_cast<float *>(&style) + field.Index, field.Count};
	}

	std::span<const float> StrandValue(const StrandStyle &style, const StrandField &field) {
		return {StrandFloats(style) + field.Index, field.Count};
	}

	bool IsStrandStyle(std::string_view text) {
		return text.starts_with(STRAND_PREFIX);
	}

	bool ParseStrandStyle(std::string_view text, StrandStyle &out, std::string *problem) {
		if (!IsStrandStyle(text)) {
			if (problem != nullptr) *problem = "a strand style starts with 'strand:'";
			return false;
		}
		StrandStyle style;
		text.remove_prefix(STRAND_PREFIX.size());
		if (!ReadStyleFields(text, STRAND_FIELDS, reinterpret_cast<float *>(&style), "a strand", problem))
			return false;
		out = style;
		return true;
	}

	std::string FormatStrandStyle(const StrandStyle &style) {
		static const StrandStyle DEFAULTS;
		std::string text(STRAND_PREFIX);
		WriteStyleFields(text, STRAND_FIELDS, StrandFloats(style), StrandFloats(DEFAULTS), false);
		return text;
	}

	float StreakShare(const StrandStyle &style) {
		switch (static_cast<StrandDrawing>(style.Drawn)) {
		case StrandDrawing::Streaks:
			return 1.0f;
		case StrandDrawing::Both:
			return style.Ground;
		case StrandDrawing::Curves:
			return 2.0f;
		default:
			return 0.0f;
		}
	}

	std::array<float, STRAND_TEXELS * 4> StrandTexels(const StrandStyle &style) {
		return {
			style.Aspect,	   style.Square,	   style.Turn,
			style.Twist,	   style.RootWidth,	   style.MiddleWidth,
			style.TipWidth,	   style.MiddleAt,	   style.Strands,
			style.Density,	   style.Scatter,	   style.Fill,
			style.Patches,	   style.PatchSize,	   style.Uneven,
			style.Loose,	   style.Comb,		   style.CombTurn * 0.017453292f,
			style.Stray,	   style.Curl,		   style.CurlTurns,
			style.Tufts,	   style.Clump,		   style.BiomeSize,
			style.BiomeClump,  style.BiomeLength,  style.BiomeLean,
			style.ColourAt,	   style.Root.R,	   style.Root.G,
			style.Root.B,	   style.Shade,		   style.Middle.R,
			style.Middle.G,	   style.Middle.B,	   style.StrandTint,
			style.Tip.R,	   style.Tip.G,		   style.Tip.B,
			style.TuftTint,	   style.Accent,	   style.AccentShare,
			style.Lying,	   style.Shine,		   style.Smooth,
			style.SmoothShare, StreakShare(style), style.Mixed,
			style.Path1,	   style.Path2,		   style.Path3,
			style.Path4,
		};
	}

	float StrandWidth(const StrandStyle &style, float along) {
		const float at = std::clamp(along, 0.0f, 1.0f), middle = std::clamp(style.MiddleAt, 0.05f, 0.95f);
		const float below = (style.MiddleWidth - style.RootWidth) / middle;
		const float above = (style.TipWidth - style.MiddleWidth) / (1.0f - middle);
		// The slope through the middle that keeps the curve from swinging past its ends.
		const float through = below * above > 0.0f ? 2.0f * below * above / (below + above) : 0.0f;
		const bool low = at < middle;
		const float span = low ? middle : 1.0f - middle;
		const float t = low ? at / middle : (at - middle) / span;
		const float from = low ? style.RootWidth : style.MiddleWidth;
		const float to = low ? style.MiddleWidth : style.TipWidth;
		const float leave = (low ? below : through) * span, arrive = (low ? through : above) * span;
		const float t2 = t * t, t3 = t2 * t;
		return std::max(
			from * (2.0f * t3 - 3.0f * t2 + 1.0f) + leave * (t3 - 2.0f * t2 + t) +
				to * (3.0f * t2 - 2.0f * t3) + arrive * (t3 - t2),
			0.0f
		);
	}

	float StrandEdge(const StrandStyle &style, float angle) {
		const float square = std::clamp(style.Square, -1.0f, 1.0f);
		const float power = square >= 0.0f ? 2.0f + 14.0f * square * square : 2.0f + 1.3f * square;
		const float x = std::abs(std::cos(angle));
		const float y = std::abs(std::sin(angle)) / std::max(style.Aspect, 0.05f);
		return 1.0f / std::pow(std::pow(x, power) + std::pow(y, power), 1.0f / power);
	}

	float StrandLayer(float curve, float step) {
		const float left = 1.0f - std::clamp(step, 0.0f, 1.0f);
		return 1.0f - std::pow(left, std::exp2(2.0f * std::clamp(curve, -1.0f, 1.0f)));
	}
}
