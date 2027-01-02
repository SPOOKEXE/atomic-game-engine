#pragma once

// What a script sends across a bus, as bytes.
//
// **The one piece of this surface with no prior art anywhere in the tree**, and
// `docs/retired/SCRIPT_CONCURRENCY.md` §3 states its three requirements in priority
// order. Each of them decided something about the format rather than about the
// implementation, which is the point - a property of the *format* is one both
// bindings get for free, and a property of an implementation is one each would
// have to be trusted to add.
//
// ## 1. Deterministic
//
// The bytes go into a recording that has to replay identically, so **table
// iteration order is the trap**. A codec walking a hash map in memory order
// serialises differently on two runs of one script, and `just determinism` then
// fails somewhere a long way from the codec.
//
// So keys are sorted, **by bytes**, and the sort is part of the format rather
// than something a caller should remember to do. Byte order and not the
// language's own string comparison: Lua compares with `strcoll` and JavaScript
// compares UTF-16 code units, so `"é" < "z"` is answerable two ways and neither
// VM's answer may be allowed to reach the wire. `Encode` sorts, always, whatever
// order the entries arrived in.
//
// ## 2. Identical across both VMs
//
// A world scripted in Luau and one scripted in JavaScript must produce the same
// bytes for equivalent values, or the two disagree on the wire while each looks
// internally consistent. **That is one shared test, not two per-VM ones**, and
// it is why this file holds a value tree rather than a pair of streaming
// writers: both bindings build the same `ScriptValue` and hand it here, so
// there is exactly one encoder and nothing for the two to differ about.
//
// Numbers are one case worth naming. Lua and JavaScript both hold a double, so
// a number crosses as **eight bytes always** - never narrowed to an integer
// when it happens to be whole. A format that shortened `1.0` to an int and left
// `1.5` a double would make the bytes depend on the value's history rather than
// on the value.
//
// ## 3. Bounded
//
// A payload has a maximum size and a maximum depth, both **refused rather than
// truncated**, and a cyclic table is an error rather than a hang. Truncation
// produces a message the far side can decode and that means something else,
// which is worse than no message.
//
// ## What crosses, and what does not
//
// Booleans, numbers, strings, buffers, every datatype in `DataValue`, and arrays
// and maps of those. Not functions, not instances - an `Entity` is *"meaningless
// outside this world"*, so a reference has to cross as whatever the game uses to
// name things - and nothing holding a pointer. Rule 3, expressed as a type list.
//
// An enum member and an easing cross by name and are checked against the
// receiver's own tables, so a number never has to mean the same thing in two
// builds.
//
// **RemoteEvent arguments are the one exception.** A replica holds the same
// handles as the authority it mirrors, so an instance means the same thing on
// both ends of that link. Only a caller that passes `instances` gets the tag,
// and every other payload still refuses it.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/NumberRange.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/core/types/Rect.hpp>
#include <engine/core/types/Sequence.hpp>
#include <engine/core/types/TweenInfo.hpp>
#include <engine/core/types/UDim.hpp>
#include <engine/core/types/Vector2.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace engine::script {

	// How far a value may nest before it is refused.
	//
	// Deep enough for anything an author writes by hand, shallow enough that
	// the recursive walk cannot exhaust a stack. A refusal names the limit.
	inline constexpr uint32_t CODEC_MAX_DEPTH = 16;

	// The largest payload one publish may produce or accept, in bytes.
	//
	// Sixty-four kilobytes, which is well inside a bus datagram and far past
	// what a message ought to be carrying. A script sending more than this is
	// using the wrong tool, and saying so early is kinder than fragmenting.
	inline constexpr size_t CODEC_MAX_BYTES = 64u * 1024u;

	// The tag byte in front of every encoded value.
	//
	// **Explicit values, and they are part of the wire format.** Reordering this
	// enum changes what old bytes mean, which is rule 4's concern arriving
	// through a C++ default nobody looked at.
	//
	// @since v0.6
	enum class ValueTag : uint8_t {
		Nil = 0x00,
		False = 0x01,
		True = 0x02,
		Number = 0x03,
		String = 0x04,
		Array = 0x05,
		Map = 0x06,
		Vector3 = 0x07,
		Color3 = 0x08,
		CFrame = 0x09,
		// Only between an authority and its replicas. See the file comment.
		Instance = 0x0A,
		// `Vector2` to `EnumItem` follow the order of `DataValue`.
		Vector2 = 0x0B,
		UDim = 0x0C,
		UDim2 = 0x0D,
		Rect = 0x0E,
		Region3 = 0x0F,
		Ray = 0x10,
		NumberRange = 0x11,
		NumberKeypoint = 0x12,
		ColorKeypoint = 0x13,
		NumberSequence = 0x14,
		ColorSequence = 0x15,
		TweenInfo = 0x16,
		EnumItem = 0x17,
		DateTime = 0x18,
		Buffer = 0x19,
	};

	// One member of one enum, by name.
	struct EnumMember {
		core::Name Enum;
		core::Name Member;

		bool operator==(const EnumMember &) const = default;
	};

	// The datatypes a `ScriptValue` holds outside its own node, because most
	// values in a tree are none of them and a sequence alone is 400 bytes.
	// `Region3` is a `core::AABB`.
	using DataValue = std::variant<
		core::Vector2,
		core::UDim,
		core::UDim2,
		core::Rect,
		core::AABB,
		core::Ray,
		core::NumberRange,
		core::NumberKeypoint,
		core::ColorKeypoint,
		core::NumberSequence,
		core::ColorSequence,
		core::TweenInfo,
		EnumMember>;

	// Why an encode or a decode did not produce a value.
	//
	// Named rather than a bare `false`, because §5's rule is that a script
	// author must be able to tell which refusal they hit.
	//
	// @since v0.6
	enum class CodecStatus : uint8_t {
		// It worked.
		Ok,

		// Nesting past `CODEC_MAX_DEPTH`.
		TooDeep,

		// The encoding would exceed `CODEC_MAX_BYTES`.
		TooLarge,

		// A table reachable from itself.
		Cyclic,

		// A function, a thread, or anything else with no representation.
		Unsupported,

		// Decoding hit a tag it does not know, or ran out of bytes.
		Malformed,

		// Two of a map's entries have the same key.
		//
		// **A table can produce one**, which is why this exists: Lua's `[1]` and
		// `["1"]` are two keys and both spell `"1"` once a key becomes a name.
		// Whichever entry the sort put second would win, so the value a caller
		// gets back would depend on the order the VM happened to walk the table
		// in. Saying so is the only answer that does not lose one of the two
		// silently.
		//
		// @since v0.19
		DuplicateKey,
	};

	// A stable, human-readable name for a status.
	//
	// @param status The status to name.
	// @return A view valid for the lifetime of the process.
	const char *Describe(CodecStatus status);

	// A tag's type name as `typeof` spells it.
	//
	// @return A view valid for the lifetime of the process.
	const char *Describe(ValueTag tag);

	// Why a VM's walker refused a value, and which value in the tree it was.
	struct ValueRefusal {
		CodecStatus Status = CodecStatus::Ok;

		// The type of the refused value, as `typeof` spells it. Set for
		// `Unsupported`.
		std::string Type;

		// Where it sits under the value that was read, such as `.Items[3]`. The
		// walker builds it on the way out. Empty for the value itself.
		std::string Path;

		// Refuses one value, naming its type.
		//
		// @return `false`, for the caller to return.
		bool Unsupported(std::string_view type);

		// Refuses for a reason that is not the value's type.
		//
		// @return `false`, for the caller to return.
		bool Because(CodecStatus status);

		// Puts the key the refused value was found under in front of the path.
		void Under(std::string_view key);
		void Under(size_t index);
	};

	// The refusal in words, such as "a value of type 'function' at .Items[3]
	// cannot be sent".
	//
	// @param cannot What the caller could not do with an unsupported type.
	std::string Describe(const ValueRefusal &refusal, std::string_view cannot = "cannot be sent");

	// One value on its way across a bus.
	//
	// A tree rather than a stream, so map keys can be sorted before anything is
	// written and so both bindings share one encoder. Built by a VM's own
	// walker, consumed by `Encode`, produced by `Decode`.
	//
	// @since v0.6
	struct ScriptValue {
		// Which of the fields below carries the value.
		ValueTag Tag = ValueTag::Nil;

		// Set for `True` and `False`.
		bool Boolean = false;

		// Set for `Number`. A double, always: both languages hold one. For
		// `DateTime` the Unix milliseconds, which a double holds exactly over
		// the whole calendar.
		double Number = 0.0;

		// Set for `String` and `Buffer`. Bytes rather than characters - nothing
		// here decodes an encoding.
		std::string Text;

		// Set for `Array`, in order.
		std::vector<ScriptValue> Items;

		// Set for `Map`. **Sorted by `Encode`, not by the caller**: a binding
		// that walked its table in whatever order the VM offered is exactly the
		// case the sort exists for, so requiring the caller to sort would put
		// the determinism guarantee back in two places.
		std::vector<std::pair<std::string, ScriptValue>> Entries;

		// Set for `Vector3`.
		core::Vector3 Vector;

		// Set for `Color3`.
		core::Color3 Colour;

		// Set for `CFrame`.
		core::CFrame Frame;

		// Set for `Instance`.
		ecs::Entity Instance;

		// Set for `Vector2` to `EnumItem`. Shared and never written, so copying a
		// tree copies a pointer.
		std::shared_ptr<const DataValue> Data;

		// Constructs nil.
		ScriptValue() = default;

		// Constructs a value of one tag with everything else defaulted.
		//
		// @param tag Which kind of value.
		explicit ScriptValue(ValueTag tag) : Tag(tag) {}

		// Constructs a datatype, tagged by which one it holds.
		static ScriptValue Of(DataValue value);

		// The held datatype when it is a `T`, or null.
		template <class T> const T *As() const {
			return Data != nullptr ? std::get_if<T>(Data.get()) : nullptr;
		}

		// Reports whether two values are equal, comparing only what the tag
		// says is meaningful.
		//
		// **Map entries compare in order**, because after `Encode` they are
		// sorted and two maps that encode identically must compare equal. A
		// caller comparing two hand-built maps in different orders is comparing
		// something the wire never sees.
		bool operator==(const ScriptValue &other) const;
	};

	// Optional VM-walker bound, independent of the encoded 64 KiB wire limit.
	// VM-owned enumeration and encoding temporaries stay within the VM memory limit.
	struct ValueReadBudget {
		// Remaining owned structure and string bytes, charged before each allocation.
		size_t Remaining = 0;
		// Whether an instance may be read, for RemoteEvent arguments only.
		bool Instances = false;
		// The longest string or key taken.
		size_t LongestString = CODEC_MAX_BYTES;
		// Refuses multiplication overflow and leaves the budget unchanged on refusal.
		bool Charge(size_t count, size_t stride = 1) {
			if (stride != 0 && count > Remaining / stride) return false;
			Remaining -= count * stride;
			return true;
		}
	};

	// Owned bytes one RemoteEvent argument may take while it is read: the wire
	// limit's worth of one-byte values as tree nodes.
	inline constexpr size_t REMOTE_VALUE_READ_BYTES = CODEC_MAX_BYTES * sizeof(ScriptValue);

	// The same for a value that stays in this process, read when a caller names
	// no budget. The tree is built outside the VM's memory cap, and a table that
	// names one child many times over grows into a far larger tree than itself.
	inline constexpr size_t LOCAL_VALUE_READ_BYTES = size_t(256) << 20;

	// Puts one map's entries in the order the format writes them.
	//
	// **The sort is the determinism guarantee, and it lives here so that there
	// is one of it.** `Encode` writes a bus payload and `HttpService` writes a
	// JSON document, and the two have to agree about the order or one value
	// crosses a bus in one shape and lands in a document in another. §1 above is
	// the argument for sorting at all; this is where it happens.
	//
	// By key bytes, which `std::string`'s own comparison already is: its traits
	// order `char` as `unsigned char`, so `"e"` before `"\xC3\xA9"` whichever
	// VM built the table.
	//
	// @param entries The entries, reordered in place.
	// @return `Ok`, or `DuplicateKey` naming the one thing a sorted run can
	//         reveal that an unsorted one cannot.
	//
	// @since v0.19
	CodecStatus SortEntries(std::vector<std::pair<std::string, ScriptValue>> &entries);

	// Writes a value as bytes.
	//
	// Sorts every map's entries with `SortEntries` on the way, in place, so the
	// tree handed in comes back in the order it was written.
	//
	// @param value The value to encode.
	// @param out   Filled in with the bytes. Cleared first.
	// @param instances Whether instance handles may cross. RemoteEvent only.
	// @return `Ok`, or why not.
	CodecStatus Encode(ScriptValue &value, std::vector<std::byte> &out, bool instances = false);

	// Reads back what `Encode` produced.
	//
	// **Never trusts what it reads.** A length field is checked against what is
	// left and storage grows with the bytes really read, so a corrupt payload
	// claiming four billion entries fails rather than allocating. An enum, a
	// member or an easing this build does not have is refused, without its name
	// entering the name registry.
	//
	// @param bytes The payload.
	// @param out   Filled in with the value.
	// @param instances Whether instance handles are accepted. RemoteEvent only.
	// @return `Ok`, or why not.
	CodecStatus Decode(std::span<const std::byte> bytes, ScriptValue &out, bool instances = false);
}
