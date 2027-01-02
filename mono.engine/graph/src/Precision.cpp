#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/Precision.hpp>

#include <algorithm>
#include <array>

namespace engine::graph {

	namespace {
		constexpr ResourceFormat NO_FORMAT = ResourceFormat::BC3;

		struct PrecisionFacts {
			Precision Value;
			const char *Word;
			NumericClass Class;
			// The format for one, two and four channels, or `NO_FORMAT`.
			ResourceFormat Formats[3];
			// The closest float-sampled words, tried first when this one is refused.
			Precision Instead[2];
		};

		// One row per precision, in enum order, so the enum value is the index.
		constexpr auto PRECISIONS = [] {
			using P = Precision;
			using F = ResourceFormat;
			using N = NumericClass;
			return std::to_array<PrecisionFacts>({
				{P::UNorm8, "unorm8", N::Float, {F::R8, F::RG8, F::RGBA8}, {P::SNorm8, P::Float16}},
				{P::UNorm16, "unorm16", N::Float, {F::R16, F::RG16, F::RGBA16}, {P::SNorm16, P::Float16}},
				{P::UNorm10,
				 "unorm10",
				 N::Float,
				 {NO_FORMAT, NO_FORMAT, F::RGB10A2},
				 {P::UNorm16, P::Float16}},
				{P::SNorm8,
				 "snorm8",
				 N::Float,
				 {F::R8_SNORM, F::RG8_SNORM, F::RGBA8_SNORM},
				 {P::UNorm8, P::Float16}},
				{P::SNorm16,
				 "snorm16",
				 N::Float,
				 {F::R16_SNORM, F::RG16_SNORM, F::RGBA16_SNORM},
				 {P::UNorm16, P::Float16}},
				{P::UInt8, "uint8", N::Unsigned, {F::R8U, F::RG8U, F::RGBA8U}, {P::UNorm8, P::Float16}},
				{P::UInt16, "uint16", N::Unsigned, {F::R16U, F::RG16U, F::RGBA16U}, {P::UNorm16, P::Float16}},
				{P::UInt32, "uint32", N::Unsigned, {F::R32U, F::RG32U, F::RGBA32U}, {P::Float32, P::Float16}},
				{P::Int8, "int8", N::Signed, {F::R8I, F::RG8I, F::RGBA8I}, {P::SNorm8, P::Float16}},
				{P::Int16, "int16", N::Signed, {F::R16I, F::RG16I, F::RGBA16I}, {P::SNorm16, P::Float16}},
				{P::Int32, "int32", N::Signed, {F::R32I, F::RG32I, F::RGBA32I}, {P::Float32, P::Float16}},
				{P::Float11,
				 "float11",
				 N::Float,
				 {NO_FORMAT, NO_FORMAT, F::RG11B10F},
				 {P::Float16, P::Float32}},
				{P::Float16, "float16", N::Float, {F::R16F, F::RG16F, F::RGBA16F}, {P::Float32, P::UNorm16}},
				{P::Float32, "float32", N::Float, {F::R32F, F::RG32F, F::RGBA32F}, {P::Float16, P::UNorm16}},
				{P::Depth16, "depth16", N::Depth, {F::D16, NO_FORMAT, NO_FORMAT}, {P::UNorm16, P::Float16}},
				{P::Depth24, "depth24", N::Depth, {F::D24S8, NO_FORMAT, NO_FORMAT}, {P::Float32, P::Float16}},
				{P::Depth32, "depth32", N::Depth, {F::D32F, NO_FORMAT, NO_FORMAT}, {P::Float32, P::Float16}},
			});
		}();

		consteval bool PrecisionsInOrder() {
			if constexpr (std::size(PRECISIONS) != static_cast<size_t>(LAST_PRECISION) + 1) return false;
			for (size_t index = 0; index < std::size(PRECISIONS); ++index)
				if (static_cast<size_t>(PRECISIONS[index].Value) != index) return false;
			return true;
		}
		static_assert(PrecisionsInOrder(), "every Precision has a row, in enum order");

		const PrecisionFacts &FactsOf(Precision precision) {
			return PRECISIONS[static_cast<size_t>(precision)];
		}

		// Only images have a width to choose. The rest describe no pixels.
		bool HoldsPixels(ResourceKind kind) {
			return kind == ResourceKind::Colour || kind == ResourceKind::Depth ||
				   kind == ResourceKind::Texture || kind == ResourceKind::Storage;
		}

		// Why a port cannot take a width, or an empty view when it can.
		std::string_view Refusal(const PortSpec &port, Precision precision, ResourceFormat &out) {
			if (!HoldsPixels(port.Kind)) return "it holds no pixels";

			const NumericClass numeric = NumericClassOf(port.Format);
			const NumericClass wanted = NumericClassOf(precision);
			if (numeric != wanted) {
				if (numeric == NumericClass::Depth) return "it is a depth attachment";
				if (wanted == NumericClass::Depth) return "it is not a depth attachment";
				if (numeric == NumericClass::Float) return "its readers sample floats";
				return numeric == NumericClass::Unsigned ? "its readers sample unsigned integers"
														 : "its readers sample signed integers";
			}

			Precision own{};
			if (port.FixedFormat && PrecisionOf(port.Format, own) && own != precision)
				return "its format is fixed by the node";

			if (!FormatFor(ChannelCount(port.Format), numeric, precision, out))
				return "no format has that width for its channel count";
			if (numeric != NumericClass::Float) return {};

			const bool unsignedNormal = precision == Precision::UNorm8 || precision == Precision::UNorm10 ||
										precision == Precision::UNorm16;
			const bool normalised =
				unsignedNormal || precision == Precision::SNorm8 || precision == Precision::SNorm16;
			if (normalised && (port.Range == ValueRange::Positive || port.Range == ValueRange::Signed))
				return "its values go past one";
			if ((unsignedNormal || precision == Precision::Float11) &&
				(port.Range == ValueRange::SignedUnit || port.Range == ValueRange::Signed))
				return "its values go below zero";
			if (precision == Precision::Float11 && port.Alpha != AlphaUse::Unused)
				return "its alpha is used and that format has none";
			if (precision == Precision::UNorm10 && port.Alpha == AlphaUse::Full)
				return "its alpha needs more than two bits";
			return {};
		}
	}

	const char *Describe(Precision precision) {
		const auto index = static_cast<size_t>(precision);
		return index < std::size(PRECISIONS) ? PRECISIONS[index].Word : "?";
	}

	bool ParsePrecision(std::string_view text, Precision &out) {
		if (text == "float8") {
			out = Precision::Float11;
			return true;
		}
		for (const PrecisionFacts &facts : PRECISIONS) {
			if (text == facts.Word) {
				out = facts.Value;
				return true;
			}
		}
		return false;
	}

	NumericClass NumericClassOf(Precision precision) {
		return FactsOf(precision).Class;
	}

	bool PrecisionOf(ResourceFormat format, Precision &out) {
		if (IsBlockCompressed(format)) return false;
		if (format == ResourceFormat::RGBA8_SRGB) {
			out = Precision::UNorm8;
			return true;
		}
		for (const PrecisionFacts &facts : PRECISIONS)
			for (const ResourceFormat candidate : facts.Formats)
				if (candidate == format) {
					out = facts.Value;
					return true;
				}
		return false;
	}

	bool FormatFor(uint32_t channels, NumericClass numeric, Precision precision, ResourceFormat &out) {
		const PrecisionFacts &facts = FactsOf(precision);
		if (facts.Class != numeric || channels == 0 || channels > 4) return false;
		const ResourceFormat format = facts.Formats[channels == 1 ? 0 : channels == 2 ? 1 : 2];
		if (format == NO_FORMAT) return false;
		out = format;
		return true;
	}

	bool CheckPrecision(const PortSpec &port, Precision precision, ResourceFormat &out, std::string &reason) {
		ResourceFormat format{};
		const std::string_view refusal = Refusal(port, precision, format);
		if (refusal.empty()) {
			out = format;
			return true;
		}

		reason = "output \"" + std::string(port.Name.Text()) + "\" cannot be " + Describe(precision) + ": " +
				 std::string(refusal);

		// A float output asked for integers gets both normalised words, because
		// the sign is the half of the request that can still be kept.
		const std::vector<Precision> legal = LegalPrecisions(port);
		const auto allowed = [&](Precision word) {
			return std::find(legal.begin(), legal.end(), word) != legal.end();
		};
		std::vector<Precision> instead;
		if (NumericClassOf(port.Format) == NumericClass::Float) {
			if (precision == Precision::UInt8 || precision == Precision::Int8)
				instead = {Precision::UNorm8, Precision::SNorm8};
			if (precision == Precision::UInt16 || precision == Precision::Int16)
				instead = {Precision::UNorm16, Precision::SNorm16};
			std::erase_if(instead, [&](Precision word) { return !allowed(word); });
			for (const Precision word : FactsOf(precision).Instead)
				if (instead.empty() && allowed(word)) instead.push_back(word);
		}
		if (instead.empty()) instead = legal;
		if (instead.empty()) return false;
		reason += "; use ";
		for (size_t index = 0; index < instead.size(); ++index) {
			if (index > 0) reason += index + 1 == instead.size() ? " or " : ", ";
			reason += Describe(instead[index]);
		}
		return false;
	}

	std::vector<Precision> LegalPrecisions(const PortSpec &port) {
		std::vector<Precision> legal;
		for (const PrecisionFacts &facts : PRECISIONS) {
			ResourceFormat format{};
			if (Refusal(port, facts.Value, format).empty()) legal.push_back(facts.Value);
		}
		return legal;
	}
}
