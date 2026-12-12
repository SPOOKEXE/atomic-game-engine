#pragma once

// How wide the numbers in a node's output are, as one word an author sets.
//
// A port says what a pass writes: how many channels, whether a shader reads them
// as floats, integers or depth, whether a reader needs the alpha and what range
// the values cover. A `precision` setting says only the width. `FormatFor` joins
// the two into a `ResourceFormat`, and `CheckPrecision` refuses the pairs that
// would change what a reader sees.
//
// No device is asked here. A format the machine cannot draw into is refused
// where the renderer admits the document.
//
// @tier L9 · shared

#include <engine/graph/RenderGraph.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace engine::graph {

	struct PortSpec;

	// What an output's fourth channel carries, which decides whether a format may
	// drop it or squeeze it to two bits.
	//
	// @since v0.27
	enum class AlphaUse : uint8_t {
		// No reader looks at it, so a format with no alpha is as good.
		Unused,
		// A flag of at most four levels, which two bits hold.
		Flag,
		// Opacity, coverage or a fourth value. It needs the colour's own width.
		Full,
	};

	// The values a pass writes into an output.
	//
	// @since v0.27
	enum class ValueRange : uint8_t {
		// Zero to one. Also what a node whose shader the author writes declares,
		// because only that author knows better and nothing should be ruled out.
		Unit,
		// Minus one to one.
		SignedUnit,
		// Zero upwards with no ceiling: radiance, or a distance.
		Positive,
		// Anything, including below zero: motion, or texture coordinates.
		Signed,
	};

	// How many bits each channel gets, and how they are spelled.
	//
	// @since v0.27
	enum class Precision : uint8_t {
		UNorm8,
		UNorm16,
		// Ten bits of colour and two of alpha.
		UNorm10,
		SNorm8,
		SNorm16,
		UInt8,
		UInt16,
		UInt32,
		Int8,
		Int16,
		Int32,
		// Eleven, eleven and ten bits of float with no sign and no alpha: the
		// smallest float a device can draw into. `float8` parses to this too.
		Float11,
		Float16,
		Float32,
		Depth16,
		// The renderer's scene depth, in the best depth format its device has.
		Depth24,
		Depth32,
	};

	// The highest `Precision`, for a loop over all of them.
	inline constexpr Precision LAST_PRECISION = Precision::Depth32;

	// The word a document writes: `unorm8`, `float11`, `depth32`.
	const char *Describe(Precision precision);

	// Reads a word back. `float8` is accepted and means `float11`.
	//
	// @param text The complete word.
	// @param out  Filled on success and left alone on failure.
	// @return Whether the text named a precision.
	bool ParsePrecision(std::string_view text, Precision &out);

	// What a shader reads a precision as.
	NumericClass NumericClassOf(Precision precision);

	// The width an existing format has.
	//
	// @return `false` for a block-compressed format, which has no such word.
	bool PrecisionOf(ResourceFormat format, Precision &out);

	// The format that gives `channels` channels of `numeric` the width
	// `precision` names. Three channels are stored in four.
	//
	// @return `false` when no such format exists: a colour word on a depth class,
	//         or `float11` on one or two channels.
	bool FormatFor(uint32_t channels, NumericClass numeric, Precision precision, ResourceFormat &out);

	// Whether an output can be stored at a precision, and in which format.
	//
	// @param port      The output port, which carries its channels, class, alpha
	//                  use and range.
	// @param precision The requested width.
	// @param out       The format, filled on success.
	// @param reason    Filled on refusal with why not and the word to use instead.
	// @return Whether every reader would still see what the pass wrote.
	bool CheckPrecision(const PortSpec &port, Precision precision, ResourceFormat &out, std::string &reason);

	// Every width an output accepts, in enum order. Empty for a port that holds
	// no pixels: a buffer, a camera or an entity list.
	std::vector<Precision> LegalPrecisions(const PortSpec &port);

	// The node setting that names a width for every output that can take it.
	inline constexpr std::string_view PRECISION_SETTING = "precision";
	// Followed by an output port's name: the width of that one output.
	inline constexpr std::string_view PRECISION_PORT_SETTING = "precision.";
	// The value that leaves a resource at the format it declares.
	inline constexpr std::string_view PRECISION_AUTO = "auto";
}
