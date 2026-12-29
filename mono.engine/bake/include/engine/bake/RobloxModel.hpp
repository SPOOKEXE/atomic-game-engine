#pragma once

// Roblox's model containers, `.rbxm` and `.rbxmx`, read into a tree of classes,
// names and values.
//
// **The one importer here whose output is not a mesh or a picture.** Every other
// reader in this module turns somebody else's file into an `assets::MeshData` or
// an `assets::TextureData`; an `.rbxm` is an *instance tree*, so what comes back
// is a tree of what the file called each thing and what it said about it. Who
// turns that into rows in a store is the caller's business - `bake` is L9 and
// knows nothing about `ecs`.
//
// **Two containers, one tree, and that is the point.** `ReadRobloxModel` reads
// the binary `.rbxm` and `ReadRobloxModelXml` reads the XML `.rbxmx`; both hand
// back a `RobloxModel` and a caller cannot tell which it was given. The same
// model exported both ways comes back the same, which
// `bake/tests/RobloxModel.cpp` asserts outright - a second model type for the
// second container would have been the copy that drifts.
//
// **A referent is a within-file encoding and never leaves as identity.** The
// binary format numbers its instances so that its `PRNT` chunk can say which is
// inside which, and those numbers are chosen by whatever wrote the file. So a
// referent becomes exactly one thing here - **the shape of the tree** - and is
// discarded with the parse. Nothing in what comes back is numbered, and a
// `Ref`-typed property is refused rather than turned into an index, because a
// number that named a row of one file is not a name anything outside it can
// resolve. That is `AGENTS.md` rule 4 read from the parser's side. The XML
// container puts the shape in the nesting of its elements and keeps referents
// only so that a `Ref` has something to point at, so there the attribute is not
// read at all.
//
// ## The subset, said once
//
// This reads a deliberately small part of a large format, and everything outside
// it is **reported by name rather than approximated**, for the reason
// `bake/AGENTS.md` gives about interlaced PNG: a half-read file that produces a
// recognisable, wrong result reads as a setting rather than as a bug.
//
// **Read:**
//
// - the `INST`, `PROP`, `PRNT` and `SSTR` chunks, with any other skipped by its
//   own length;
// - a payload stored raw, LZ4-framed or Zstandard-framed, which is every
//   framing Roblox writes;
// - `String`, `ProtectedString`, `Bool`, `Int32`, `Int64`, `Float32` and
//   `Float64`;
// - `UDim`, `UDim2`, `Vector2`, `Vector3`, `Color3`, `Color3uint8`, `Rect` and
//   `NumberRange`;
// - `NumberSequence` and `ColorSequence`, bounded to the engine keypoint capacity;
// - `CFrame`, whole - position *and* rotation;
// - `SharedString`, resolved out of the file's own table.
//
// **Refused by name:** `Enum` and `Ref`, which are numbers naming somebody
// else's table; `PhysicalProperties`, `Font` and everything else the format carries.
// (`ReadRobloxFile`, the place reader, does read a `Ref`: as a
// `RobloxReference`, the target's position in the returned tree.)
//
// The XML container spells the same subset differently and reads exactly it:
// `CoordinateFrame` is the `CFrame`, `Rect2D` is the `Rect`, `token` is the
// `Enum` and is refused, and `Content` and `BinaryString` are separate elements
// for what the binary container stores as one `String` - so both are read, since
// refusing them would make a `Decal` imported from XML lose a texture the same
// model keeps when it is imported from `.rbxm`. A script's source is a
// `ProtectedString` in both, written there as a type number and here inside a
// `CDATA` section.
//
// **A refused property costs its property and not its file.** Every `PROP` chunk
// carries one property of one class and nothing after it depends on its bytes, so
// a type this does not decode is a chunk skipped whole. That is the structural
// fact that makes a partial reader of this format safe rather than lucky, and it
// is why the list above can grow one row at a time. An XML element carries its
// own end tag, which gives the same property for a different reason - and gives
// it one step further, since a value that is malformed rather than merely
// unknown costs its property there too, where in the binary container it ends
// the file.
//
// **An `Enum` is refused rather than guessed** and it is the row most likely to
// be argued with. The file stores an enum as a number, and that number indexes
// Roblox's table - `Material` 256 is `Plastic` because Roblox says so. This
// engine names enum members through `ecs::EnumTable` and has no such table, so
// the only ways to honour one are to ship Roblox's numbering or to use this
// engine's declaration order. The second is precisely the id-derived-from-order
// that rule 4 exists to forbid.
//
// @tier L9 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/NumberRange.hpp>
#include <engine/core/types/Rect.hpp>
#include <engine/core/types/Sequence.hpp>
#include <engine/core/types/UDim.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/core/types/Vector3.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace engine::bake {

	// A colour in linear light from the numbers of a Roblox `Color3`.
	//
	// Those are sRGB from 0 to 1, whether a file, a script or a Rojo project gives
	// them, and `core::Color3` is linear. One past 1 stays past it.
	//
	// @since v0.28
	core::Color3 RobloxColour(float r, float g, float b);

	// Which alternative a `RobloxValue` carries.
	//
	// @since v0.15
	enum class RobloxValueKind : uint8_t {
		// `Bool`.
		Bool,

		// `Integer` - the format's `Int32` and `Int64` both arrive here.
		Integer,

		// `Number` - the format's `Float32` and `Float64` both arrive here.
		Number,

		// `Text` - the format's `String`, `ProtectedString` and `SharedString`
		// all arrive here, the last already resolved out of the file's table.
		//
		// `ProtectedString` is how a script's source is written and is a
		// separate type number carrying the same bytes; see `RobloxModel.cpp`
		// for why leaving it out is the mistake that costs every script.
		Text,

		// `Vector3`.
		Vector3,

		// `Vector2`.
		Vector2,

		// `Color3` - the format's `Color3` and `Color3uint8` both arrive here,
		// in linear light. See `RobloxColour`.
		Color3,

		// `CFrame`.
		CFrame,

		// `UDim`.
		UDim,

		// `UDim2`.
		UDim2,

		// `Rect`.
		Rect,

		// `NumberRange`.
		NumberRange,

		NumberSequence,
		ColorSequence,
		Reference,
	};

	// Variable storage keeps ordinary imported properties compact. Conversion bounds the keypoint count.
	using RobloxNumberSequence = std::vector<core::NumberKeypoint>;
	// Type used for Roblox Color Sequence.
	using RobloxColorSequence = std::vector<core::ColorKeypoint>;

	// A `Ref` property, naming another instance of the same model by its
	// position in the tree: the target's index in a preorder walk of `Roots`,
	// visiting children in `Children` order.
	//
	// **A position in the tree this parse returns, not the file's referent.**
	// It is derived from the shape of the model and means nothing outside it,
	// so a caller resolves it against the instances it made from this same
	// model and drops it after. Only `ReadRobloxFile` produces one.
	//
	// @since v0.26
	struct RobloxReference {
		// Preorder index of the target among every instance under `Roots`.
		uint32_t Preorder = 0;
	};

	// One property's value as the file spelled it.
	//
	// **It is not `game::PropertyValue` and cannot be.** That type lives in
	// `game`, which is above this module and links `ecs`, `scene` and `world`; an
	// importer that named it would put half the engine underneath a foreign-format
	// parser. So this carries the kinds a `.rbxm` can actually produce - the left
	// column of the table in this file's header, and nothing else - and the
	// caller converts, keyed on the type its own class table declares rather than
	// on what the file happened to store.
	//
	// A place can hold tens of millions of properties at once. Keeping only the
	// active payload makes this row 40 bytes on the supported toolchains instead
	// of carrying mostly empty fields in every property.
	//
	// @since v0.15
	class RobloxValue {
	  public:
		// The active alternative. Its order is pinned to `RobloxValueKind` below.
		[[nodiscard]] RobloxValueKind Kind() const {
			return static_cast<RobloxValueKind>(Payload.index());
		}

		// Replaces the active value with one of the supported types.
		template <typename T> void Set(T value) {
			Payload = std::move(value);
		}

		// Reads the active value after the caller checked `Kind()`.
		template <typename T> [[nodiscard]] const T &As() const {
			return std::get<T>(Payload);
		}

	  private:
		using Storage = std::variant<
			bool,
			int64_t,
			double,
			std::string,
			core::Vector3,
			core::Vector2,
			core::Color3,
			core::CFrame,
			core::UDim,
			core::UDim2,
			core::Rect,
			core::NumberRange,
			RobloxNumberSequence,
			RobloxColorSequence,
			RobloxReference>;

		static_assert(std::is_same_v<std::variant_alternative_t<0, Storage>, bool>);
		static_assert(std::is_same_v<std::variant_alternative_t<1, Storage>, int64_t>);
		static_assert(std::is_same_v<std::variant_alternative_t<2, Storage>, double>);
		static_assert(std::is_same_v<std::variant_alternative_t<3, Storage>, std::string>);
		static_assert(std::is_same_v<std::variant_alternative_t<4, Storage>, core::Vector3>);
		static_assert(std::is_same_v<std::variant_alternative_t<5, Storage>, core::Vector2>);
		static_assert(std::is_same_v<std::variant_alternative_t<6, Storage>, core::Color3>);
		static_assert(std::is_same_v<std::variant_alternative_t<7, Storage>, core::CFrame>);
		static_assert(std::is_same_v<std::variant_alternative_t<8, Storage>, core::UDim>);
		static_assert(std::is_same_v<std::variant_alternative_t<9, Storage>, core::UDim2>);
		static_assert(std::is_same_v<std::variant_alternative_t<10, Storage>, core::Rect>);
		static_assert(std::is_same_v<std::variant_alternative_t<11, Storage>, core::NumberRange>);
		static_assert(std::variant_size_v<Storage> == static_cast<size_t>(RobloxValueKind::Reference) + 1);

		Storage Payload = false;
	};

	// One property, as the file named it.
	//
	// @since v0.15
	struct RobloxProperty {
		// What the file called it - `Anchored`, `Size`. Matched against the
		// caller's own property list by spelling, because a name is the only
		// thing about a property that crosses a file.
		std::string Name;

		// What it said.
		RobloxValue Value;
	};

	// One instance out of the file.
	//
	// @since v0.15
	struct RobloxInstance {
		// The class the file named, which the caller resolves in its own class
		// table. Not checked here: `bake` has no idea what classes exist.
		std::string ClassName;

		// Its `Name` property, or the class name when it carried none - which is
		// Roblox's own default for an instance nobody renamed.
		//
		// **Lifted out of `Properties` rather than left in it**, so that there is
		// one place a name is read from rather than two that can disagree.
		std::string Name;

		// Everything else the file said about it, in the order the properties
		// were read. `Name` is not among them.
		std::vector<RobloxProperty> Properties;

		// CollectionService tags, decoded from the `Tags` blob by
		// `ReadRobloxFile`. The blob itself is not in `Properties` then.
		std::vector<std::string> Tags;

		// Attributes, decoded from the `AttributesSerialize` blob by
		// `ReadRobloxFile`, in file order. One whose value cannot be
		// represented is a lost property named `Attributes.<name>`.
		std::vector<RobloxProperty> Attributes;

		// What was inside it, in the order the file's parent table listed them.
		//
		// **A nested tree rather than indices into a flat list**, so that no
		// number derived from this file's own ordering appears in what comes
		// back. See this file's header on referents.
		std::vector<RobloxInstance> Children;
	};

	// The kind of external asset a Roblox property names.
	//
	// This is deliberately a suggestion rather than a promise. Roblox permits
	// arbitrary content strings, and Studio lets the author correct `Unknown`
	// references before an import mutates a world.
	//
	// @since v0.22
	enum class RobloxAssetKind : uint8_t {
		Unknown,
		Animation,
		Audio,
		Font,
		Mesh,
		Texture,
		Video,
	};

	// One external content reference and the property or script that used it.
	//
	// @since v0.22
	struct RobloxAssetReference {
		// Stable numeric id when the URI contains one, otherwise the URI itself.
		std::string Identifier;

		// The exact spelling found in the file.
		std::string Uri;

		// Asset category inferred from the Roblox property value.
		RobloxAssetKind Kind = RobloxAssetKind::Unknown;
		// Slash-separated authored path of the Roblox instance owning this asset reference.
		std::string InstancePath;
		// Roblox class name of the instance owning this asset reference.
		std::string ClassName;
		// Serialized Roblox property whose value referenced the asset.
		std::string PropertyName;
	};

	// Source recovered from a Roblox script instance.
	//
	// @since v0.22
	struct RobloxScript {
		// Slash-separated authored path of the Roblox script instance.
		std::string InstancePath;
		// Roblox class name used to interpret the script instance.
		std::string ClassName;
		// Original Luau source text extracted from the Roblox script property.
		std::string Source;
	};

	// A property the container decoder preserved but the engine-facing value
	// vocabulary cannot represent yet.
	//
	// @since v0.22
	struct RobloxLostProperty {
		// Slash-separated path of the first instance that lost this property.
		std::string InstancePath;
		// Roblox class name that declared the unsupported property.
		std::string ClassName;
		// Roblox property skipped during conversion.
		std::string PropertyName;
		// Source Roblox type name that could not be represented by the importer.
		// Points at static text, so a place with millions of lost values does
		// not hold millions of copies of the same few words.
		std::string_view RobloxType;
		// Why it was lost. Static text, for the same reason.
		std::string_view Reason;
		// How many instances lost this same property this same way.
		// `InstancePath` is the first of them.
		size_t Count = 1;
	};

	// What a `.rbxm` held.
	//
	// @since v0.15
	struct RobloxModel {
		// The instances with nothing above them, in file order.
		//
		// **A list rather than one**, because the format allows any number and
		// Rojo's file table allows one - so which count is acceptable is a
		// question for whoever asked, not for the reader.
		std::vector<RobloxInstance> Roots;

		// What the parse decided rather than read: a property type it does not
		// decode, a chunk it skipped, a parent link it refused. One line each, in
		// words somebody can act on.
		//
		// **Non-empty is not failure.** A file where every class is understood and
		// three properties are not is still an import; the notes are how it says
		// which three.
		std::vector<std::string> Notes;

		// Analysis collected while decoding. These rows are kept separate from
		// `Notes` so Studio can filter and map them without parsing prose.
		std::vector<RobloxAssetReference> Assets;
		// Scripts kept in their declared order.
		std::vector<RobloxScript> Scripts;
		// Lost properties, one row per class, property, type and reason, in
		// the order each group was first met.
		std::vector<RobloxLostProperty> LostProperties;
	};

	// The ceiling on how many instances one file may declare.
	//
	// **A count off the wire, so it is checked before it is believed.** A real
	// place exported whole is around a hundred and forty thousand instances, so
	// this is an order of magnitude above anything a model file has cause to
	// hold and still refuses the four bytes an attacker chose. Matches
	// `Importers.hpp`'s argument for `MAXIMUM_IMPORTED_VERTICES`.
	constexpr uint32_t MAXIMUM_ROBLOX_INSTANCES = 1024u * 1024u;

	// How deep the tree may nest.
	//
	// The bound `studio::RojoSync` puts on a JSON document, for the same reason:
	// the tree is walked recursively and a file is free to claim a million levels.
	// It doubles as the cycle check - a parent chain longer than this is either
	// too deep or a loop, and both answers are the same one.
	constexpr uint32_t MAXIMUM_ROBLOX_DEPTH = 64;

	// The failure `ReadRobloxFile` gives when its progress callback asked it to
	// stop. Nothing else produces this text, so a caller may compare against it.
	//
	// @since v0.28
	inline constexpr std::string_view ROBLOX_READ_STOPPED = "Reading the Roblox file was stopped";

	// Told how far a read has come, from 0 to 1 and never backwards. Returning
	// `false` stops the read.
	//
	// @since v0.28
	using RobloxReadProgress = std::function<bool(float fraction)>;

	// Reads any supported Roblox place or model container after sniffing it.
	//
	// This is the complete analyzer path used by Studio. It accepts `.rbxl`,
	// `.rbxm`, `.rbxlx` and `.rbxmx` bytes, records scripts and external asset
	// references, and reports every decoded property that cannot cross the
	// engine-facing value boundary. Vendor types remain private to `bake`.
	//
	// Unlike the two readers below, this path names a short list of enum
	// properties (`Material`, a part's `Shape`, `SpecialMesh.MeshType`, surfaces, GUI
	// layout, particle enums and a script's `RunContext`)
	// through Roblox's own numbering in `src/RobloxEnums.hpp` and hands them up
	// as `Text` member names. An enum outside that table stays a lost property.
	//
	// It shares its work with `parallel::Jobs`, so it may run inside a background
	// task as well as on the calling program's own thread.
	//
	// @param bytes    The complete file contents.
	// @param out      Filled on success, left alone on failure.
	// @param failure  Set to an actionable decoder failure. Untouched on success.
	// @param progress Called on the calling thread every few hundredths of a
	//                 second of work, and once with 1 before a successful return.
	//                 May be empty. When it returns `false` the read stops, the
	//                 call returns `false` and `failure` is `ROBLOX_READ_STOPPED`.
	// @return `false` when the container is malformed, exceeds import bounds or
	//         the read was stopped.
	// @since v0.22
	bool ReadRobloxFile(
		std::span<const std::byte> bytes,
		RobloxModel &out,
		std::string &failure,
		const RobloxReadProgress &progress = {}
	);

	// Reads a `.rbxm`, the binary container.
	//
	// Every count and length in the file is treated as hostile, for `Image.hpp`'s
	// reason: this runs over a file somebody supplied.
	//
	// @param bytes   The file.
	// @param out     Filled on success, left alone on failure.
	// @param failure Set to why on failure, so a caller can name the file *and*
	//                the reason. Untouched on success.
	// @return `false` on a file this cannot read or will not trust. A file it can
	//         read but only partly understands succeeds with `RobloxModel::Notes`
	//         saying what was left out.
	// @since v0.15
	bool ReadRobloxModel(std::span<const std::byte> bytes, RobloxModel &out, std::string &failure);

	// Reads a `.rbxmx`, the XML container, into the same tree.
	//
	// **A separate entry point rather than one that sniffs**, because the caller
	// already knows: Rojo's file table maps each extension to a container, and a
	// reader that guessed would be a second answer to a question the file's name
	// has already answered. Each refuses the other by name, so an author who
	// renamed a file is told which one they have.
	//
	// The XML this reads is markup and not a document - no document type
	// declaration, no entities beyond the five XML predefines and numeric
	// character references, no external anything. A `<!DOCTYPE` or `<!ENTITY` is
	// refused outright rather than bounded, which is the same answer `ReadSvg`
	// gives and for the same two reasons: entity expansion is how a kilobyte of
	// markup becomes a gigabyte, and an external entity is a file read by a
	// module that opens nothing.
	//
	// @param bytes   The file.
	// @param out     Filled on success, left alone on failure.
	// @param failure Set to why on failure. Untouched on success.
	// @return `false` on a file this cannot read or will not trust.
	// @since v0.15
	bool ReadRobloxModelXml(std::span<const std::byte> bytes, RobloxModel &out, std::string &failure);
}
