#include <engine/scene/materials/StrandStyle.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <type_traits>

namespace engine::scene {
	namespace {
		constexpr std::string_view STRAND_PREFIX = "strand:";

		// A style is floats and nothing else, so a field is a place among them.
		static_assert(std::is_trivially_copyable_v<StrandStyle> && sizeof(StrandStyle) % sizeof(float) == 0);
#define STRAND_AT(member) static_cast<uint32_t>(offsetof(StrandStyle, member) / sizeof(float))
		// clang-format off
		constexpr StrandField STRAND_FIELDS[] = {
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
			 "And at its middle",
			 STRAND_AT(MiddleWidth), 1, 0.0f, 1.5f},
			{"tipWidth", "Tip thickness", "Thickness",
			 "And at its end: 0 is a point",
			 STRAND_AT(TipWidth), 1, 0.0f, 1.5f},
			{"middleAt", "Middle at", "Thickness",
			 "Where its middle is, from root to tip",
			 STRAND_AT(MiddleAt), 1, 0.05f, 0.95f},

			{"strands", "Strands", "Density",
			 "Across one size. More stand closer and are thinner",
			 STRAND_AT(Strands), 1, 2.0f, 400.0f},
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
			 "How wide they are, in sizes",
			 STRAND_AT(PatchSize), 1, 0.02f, 4.0f},
			{"fill", "Solid base", "Density",
			 "The share of the height with no gaps",
			 STRAND_AT(Fill), 1, 0.0f, 1.0f},

			{"lying", "Along the skin", "Lie",
			 "0 strands stand up, 1 they run down the picture like long hair",
			 STRAND_AT(Lying), 1, 0.0f, 1.0f},
			{"comb", "Combed over", "Lie",
			 "How far tips lie over, in heights",
			 STRAND_AT(Comb), 1, 0.0f, 3.0f},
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
			 "Across one size",
			 STRAND_AT(Tufts), 1, 0.5f, 80.0f},
			{"clump", "Clumping", "Clumps",
			 "0 strands stand alone, 1 each tuft closes to a point",
			 STRAND_AT(Clump), 1, 0.0f, 1.0f},
			{"loose", "Free ends", "Clumps",
			 "How far ends come away from their tuft again",
			 STRAND_AT(Loose), 1, 0.0f, 1.0f},
			{"biomeSize", "Biome size", "Clumps",
			 "How wide the places are that differ, in sizes",
			 STRAND_AT(BiomeSize), 1, 0.05f, 8.0f},
			{"biomeClump", "Biome clumping", "Clumps",
			 "How much they differ in clumping",
			 STRAND_AT(BiomeClump), 1, 0.0f, 1.0f},
			{"biomeLength", "Biome length", "Clumps",
			 "And in length",
			 STRAND_AT(BiomeLength), 1, 0.0f, 1.0f},
			{"biomeLean", "Biome swirl", "Clumps",
			 "And in the way they are combed",
			 STRAND_AT(BiomeLean), 1, 0.0f, 1.0f},

			{"root", "Root colour", "Gradient",
			 "Multiplies the Material's colour at the skin",
			 STRAND_AT(Root), 3, 0.0f, 4.0f},
			{"middle", "Middle colour", "Gradient",
			 "And at the middle of the gradient",
			 STRAND_AT(Middle), 3, 0.0f, 4.0f},
			{"tip", "Tip colour", "Gradient",
			 "And at the ends",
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
			 "How much tufts do",
			 STRAND_AT(TuftTint), 1, 0.0f, 1.0f},
			{"shine", "Shine", "Gradient",
			 "0 dull wool, 1 wet hair",
			 STRAND_AT(Shine), 1, 0.0f, 1.0f},

			{"layers", "Layers", "Layers",
			 "Seen from close by; far off it takes fewer",
			 STRAND_AT(Layers), 1, 2.0f, 64.0f},
			{"layerCurve", "Spacing curve", "Layers",
			 "1 far apart at the roots and close at the tips, -1 the other way",
			 STRAND_AT(LayerCurve), 1, -1.0f, 1.0f},

			{"fins", "Fins", "Silhouette",
			 "How far round from the silhouette fins stand, 0 none. Lying hair has none",
			 STRAND_AT(Fins), 1, 0.0f, 1.0f},
			{"accent", "Accent length", "Silhouette",
			 "How far some strands reach over the coat, in heights",
			 STRAND_AT(Accent), 1, 0.0f, 1.5f},
			{"accentShare", "Accent share", "Silhouette",
			 "How many strands do",
			 STRAND_AT(AccentShare), 1, 0.0f, 1.0f},
		};
		// clang-format on
#undef STRAND_AT

		const float *StrandFloats(const StrandStyle &style) {
			return reinterpret_cast<const float *>(&style);
		}

		bool StrandFail(std::string *problem, std::string why) {
			if (problem != nullptr) *problem = std::move(why);
			return false;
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
		if (!IsStrandStyle(text)) return StrandFail(problem, "a strand style starts with 'strand:'");
		text.remove_prefix(STRAND_PREFIX.size());
		StrandStyle style;
		while (!text.empty()) {
			const size_t end = std::min(text.find(';'), text.size());
			const std::string_view pair = text.substr(0, end);
			text.remove_prefix(std::min(end + 1, text.size()));
			if (pair.empty()) continue;
			const size_t equals = pair.find('=');
			const std::string_view key = pair.substr(0, equals);
			const auto field = std::ranges::find(STRAND_FIELDS, key, &StrandField::Key);
			if (equals == pair.npos || field == std::end(STRAND_FIELDS))
				return StrandFail(problem, "a strand has no '" + std::string(key) + "'");
			std::string_view values = pair.substr(equals + 1);
			for (float &value : StrandValue(style, *field)) {
				const size_t comma = std::min(values.find(','), values.size());
				const std::string_view one = values.substr(0, comma);
				float read = 0.0f;
				const auto parsed = std::from_chars(one.data(), one.data() + one.size(), read);
				if (parsed.ec != std::errc{} || parsed.ptr != one.data() + one.size() || !std::isfinite(read))
					return StrandFail(
						problem,
						"'" + std::string(key) + "' takes " + std::to_string(field->Count) + " number(s)"
					);
				value = std::clamp(read, field->Least, field->Most);
				values.remove_prefix(std::min(comma + 1, values.size()));
			}
			if (!values.empty())
				return StrandFail(
					problem, "'" + std::string(key) + "' takes " + std::to_string(field->Count) + " number(s)"
				);
		}
		out = style;
		return true;
	}

	std::string FormatStrandStyle(const StrandStyle &style) {
		static const StrandStyle DEFAULTS;
		std::string text(STRAND_PREFIX);
		for (const StrandField &field : STRAND_FIELDS) {
			const auto values = StrandValue(style, field);
			if (std::ranges::equal(values, StrandValue(DEFAULTS, field))) continue;
			if (text.size() > STRAND_PREFIX.size()) text += ';';
			text += field.Key;
			char separator = '=';
			for (const float value : values) {
				char number[32];
				const auto written = std::to_chars(
					number, number + sizeof(number), std::clamp(value, field.Least, field.Most)
				);
				text += separator;
				text.append(number, written.ptr);
				separator = ',';
			}
		}
		return text;
	}

	std::array<float, STRAND_TEXELS * 4> StrandTexels(const StrandStyle &style) {
		return {
			style.Aspect,	  style.Square,		 style.Turn,
			style.Twist,	  style.RootWidth,	 style.MiddleWidth,
			style.TipWidth,	  style.MiddleAt,	 style.Strands,
			style.Density,	  style.Scatter,	 style.Fill,
			style.Patches,	  style.PatchSize,	 style.Uneven,
			style.Loose,	  style.Comb,		 style.CombTurn * 0.017453292f,
			style.Stray,	  style.Curl,		 style.CurlTurns,
			style.Tufts,	  style.Clump,		 style.BiomeSize,
			style.BiomeClump, style.BiomeLength, style.BiomeLean,
			style.ColourAt,	  style.Root.R,		 style.Root.G,
			style.Root.B,	  style.Shade,		 style.Middle.R,
			style.Middle.G,	  style.Middle.B,	 style.StrandTint,
			style.Tip.R,	  style.Tip.G,		 style.Tip.B,
			style.TuftTint,	  style.Accent,		 style.AccentShare,
			style.Lying,	  style.Shine,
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
