#include <engine/ecs/EnumTable.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/DateTime.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <type_traits>

namespace engine::script {

	namespace {
		// Little-endian, explicitly, on every platform.
		//
		// `WriteRaw` of a float would carry the host's byte order, and the one
		// machine that disagrees is the one nobody has to test on until a
		// message from it decodes as a number a thousand times too large.
		void PutU32(std::vector<std::byte> &out, uint32_t value) {
			for (int shift = 0; shift < 32; shift += 8) {
				out.push_back(static_cast<std::byte>((value >> shift) & 0xFFu));
			}
		}

		void PutU64(std::vector<std::byte> &out, uint64_t value) {
			for (int shift = 0; shift < 64; shift += 8) {
				out.push_back(static_cast<std::byte>((value >> shift) & 0xFFu));
			}
		}

		void PutFloat(std::vector<std::byte> &out, float value) {
			uint32_t bits = 0;
			std::memcpy(&bits, &value, sizeof(bits));
			PutU32(out, bits);
		}

		void PutDouble(std::vector<std::byte> &out, double value) {
			uint64_t bits = 0;
			std::memcpy(&bits, &value, sizeof(bits));
			PutU64(out, bits);
		}

		void PutTag(std::vector<std::byte> &out, ValueTag tag) {
			out.push_back(static_cast<std::byte>(tag));
		}

		// A cursor that refuses to be led past the end.
		struct Cursor {
			std::span<const std::byte> Bytes;
			size_t At = 0;

			bool Take(size_t count, const std::byte *&data) {
				if (count > Bytes.size() - At) {
					return false;
				}
				data = Bytes.data() + At;
				At += count;
				return true;
			}

			bool U32(uint32_t &value) {
				const std::byte *data = nullptr;
				if (!Take(4, data)) {
					return false;
				}
				value = 0;
				for (int index = 3; index >= 0; index--) {
					value = (value << 8) | static_cast<uint32_t>(data[index]);
				}
				return true;
			}

			bool U64(uint64_t &value) {
				const std::byte *data = nullptr;
				if (!Take(8, data)) {
					return false;
				}
				value = 0;
				for (int index = 7; index >= 0; index--) {
					value = (value << 8) | static_cast<uint64_t>(data[index]);
				}
				return true;
			}

			bool Float(float &value) {
				uint32_t bits = 0;
				if (!U32(bits)) {
					return false;
				}
				std::memcpy(&value, &bits, sizeof(value));
				return true;
			}

			bool Double(double &value) {
				uint64_t bits = 0;
				if (!U64(bits)) {
					return false;
				}
				std::memcpy(&value, &bits, sizeof(value));
				return true;
			}

			bool Remaining() const {
				return At < Bytes.size();
			}
		};

		// --- datatypes ---------------------------------------------------------
		//
		// Field by field rather than a memcpy, so padding or a reordered member
		// cannot change what old bytes mean.

		// The floats of one datatype, in the order the format holds them.
		template <class T, class Visit> bool EachFloat(T &value, Visit visit) {
			using Plain = std::remove_const_t<T>;
			const auto vector3 = [&](auto &vector) {
				return visit(vector.X) && visit(vector.Y) && visit(vector.Z);
			};
			const auto vector2 = [&](auto &vector) { return visit(vector.X) && visit(vector.Y); };
			const auto udim = [&](auto &dimension) {
				return visit(dimension.Scale) && visit(dimension.Offset);
			};
			if constexpr (std::is_same_v<Plain, core::Vector2>)
				return vector2(value);
			else if constexpr (std::is_same_v<Plain, core::UDim>)
				return udim(value);
			else if constexpr (std::is_same_v<Plain, core::UDim2>)
				return udim(value.X) && udim(value.Y);
			else if constexpr (std::is_same_v<Plain, core::Rect>)
				return vector2(value.Min) && vector2(value.Max);
			else if constexpr (std::is_same_v<Plain, core::AABB>)
				return vector3(value.Minimum) && vector3(value.Maximum);
			else if constexpr (std::is_same_v<Plain, core::Ray>)
				return vector3(value.Origin) && vector3(value.Direction);
			else if constexpr (std::is_same_v<Plain, core::NumberRange>)
				return visit(value.Minimum) && visit(value.Maximum);
			else if constexpr (std::is_same_v<Plain, core::NumberKeypoint>)
				return visit(value.Time) && visit(value.Value) && visit(value.Envelope);
			else {
				static_assert(std::is_same_v<Plain, core::ColorKeypoint>);
				return visit(value.Time) && visit(value.Value.R) && visit(value.Value.G) &&
					   visit(value.Value.B);
			}
		}

		void PutText(std::vector<std::byte> &out, std::string_view text) {
			PutU32(out, static_cast<uint32_t>(text.size()));
			const auto *bytes = reinterpret_cast<const std::byte *>(text.data());
			out.insert(out.end(), bytes, bytes + text.size());
		}

		bool TakeText(Cursor &cursor, std::string_view &text) {
			uint32_t length = 0;
			const std::byte *data = nullptr;
			if (!cursor.U32(length) || !cursor.Take(length, data)) return false;
			text = {reinterpret_cast<const char *>(data), length};
			return true;
		}

		template <class T> void PutFields(std::vector<std::byte> &out, const T &value) {
			if constexpr (std::is_same_v<T, core::NumberSequence> || std::is_same_v<T, core::ColorSequence>) {
				PutU32(out, value.Count);
				for (uint32_t index = 0; index < value.Count; index++)
					PutFields(out, value.Keypoints[index]);
			} else if constexpr (std::is_same_v<T, core::TweenInfo>) {
				PutFloat(out, value.Time);
				PutFloat(out, value.DelayTime);
				PutU32(out, static_cast<uint32_t>(value.RepeatCount));
				PutTag(out, value.Reverses ? ValueTag::True : ValueTag::False);
				PutText(out, core::Describe(value.Style));
				PutText(out, core::Describe(value.Direction));
			} else if constexpr (std::is_same_v<T, EnumMember>) {
				PutText(out, value.Enum.Text());
				PutText(out, value.Member.Text());
			} else {
				EachFloat(value, [&](float field) {
					PutFloat(out, field);
					return true;
				});
			}
		}

		// The easing of a name, over the `count` values `core::Describe` spells.
		template <class Easing> bool TakeEasing(Cursor &cursor, size_t count, Easing &out) {
			std::string_view text;
			if (!TakeText(cursor, text)) return false;
			for (size_t index = 0; index < count; index++) {
				if (text != core::Describe(static_cast<Easing>(index))) continue;
				out = static_cast<Easing>(index);
				return true;
			}
			return false;
		}

		template <class T> bool TakeFields(Cursor &cursor, T &value) {
			if constexpr (std::is_same_v<T, core::NumberSequence> || std::is_same_v<T, core::ColorSequence>) {
				uint32_t count = 0;
				if (!cursor.U32(count) || count > core::SEQUENCE_CAPACITY) return false;
				for (; value.Count < count; value.Count++)
					if (!TakeFields(cursor, value.Keypoints[value.Count])) return false;
				return true;
			} else if constexpr (std::is_same_v<T, core::TweenInfo>) {
				uint32_t repeat = 0;
				const std::byte *reverses = nullptr;
				if (!cursor.Float(value.Time) || !cursor.Float(value.DelayTime) || !cursor.U32(repeat) ||
					!cursor.Take(1, reverses))
					return false;
				const auto flag = static_cast<ValueTag>(*reverses);
				if (flag != ValueTag::True && flag != ValueTag::False) return false;
				value.RepeatCount = static_cast<int32_t>(repeat);
				value.Reverses = flag == ValueTag::True;
				return TakeEasing(cursor, core::EASING_STYLE_COUNT, value.Style) &&
					   TakeEasing(cursor, core::EASING_DIRECTION_COUNT, value.Direction);
			} else if constexpr (std::is_same_v<T, EnumMember>) {
				std::string_view enumName;
				std::string_view member;
				if (!TakeText(cursor, enumName) || !TakeText(cursor, member)) return false;
				// The registry never releases a name, so a sender's text is looked
				// up before it is made one.
				if (!core::Name::Exists(enumName) || !core::Name::Exists(member)) return false;
				value = {core::Name(enumName), core::Name(member)};
				return ecs::EnumTable::Has(value.Enum, value.Member);
			} else {
				return EachFloat(value, [&](float &field) { return cursor.Float(field); });
			}
		}

		// The tag of the first alternative in `DataValue`; the rest count up.
		constexpr auto FIRST_DATA_TAG = static_cast<size_t>(ValueTag::Vector2);

		static_assert(
			std::variant_size_v<DataValue> == static_cast<size_t>(ValueTag::EnumItem) - FIRST_DATA_TAG + 1
		);

		// Reads the datatype `tag` names.
		template <size_t Index = 0> bool TakeData(Cursor &cursor, ValueTag tag, ScriptValue &out) {
			if constexpr (Index < std::variant_size_v<DataValue>) {
				if (static_cast<size_t>(tag) - FIRST_DATA_TAG != Index)
					return TakeData<Index + 1>(cursor, tag, out);
				std::variant_alternative_t<Index, DataValue> value;
				if (!TakeFields(cursor, value)) return false;
				out = ScriptValue::Of(value);
				return true;
			}
			return false;
		}

		CodecStatus Write(ScriptValue &value, std::vector<std::byte> &out, uint32_t depth, bool instances) {
			if (depth > CODEC_MAX_DEPTH) {
				return CodecStatus::TooDeep;
			}

			// Checked as it grows rather than at the end, so a runaway table
			// stops at the limit instead of after the allocation that would have
			// mattered.
			if (out.size() > CODEC_MAX_BYTES) {
				return CodecStatus::TooLarge;
			}

			switch (value.Tag) {
			case ValueTag::Nil:
				PutTag(out, ValueTag::Nil);
				return CodecStatus::Ok;

			case ValueTag::False:
			case ValueTag::True:
				PutTag(out, value.Boolean ? ValueTag::True : ValueTag::False);
				return CodecStatus::Ok;

			case ValueTag::Number:
				PutTag(out, ValueTag::Number);
				PutDouble(out, value.Number);
				return CodecStatus::Ok;

			case ValueTag::String:
			case ValueTag::Buffer:
				if (value.Text.size() > CODEC_MAX_BYTES) {
					return CodecStatus::TooLarge;
				}
				PutTag(out, value.Tag);
				PutText(out, value.Text);
				return CodecStatus::Ok;

			case ValueTag::DateTime:
				PutTag(out, ValueTag::DateTime);
				PutDouble(out, value.Number);
				return CodecStatus::Ok;

			case ValueTag::Vector2:
			case ValueTag::UDim:
			case ValueTag::UDim2:
			case ValueTag::Rect:
			case ValueTag::Region3:
			case ValueTag::Ray:
			case ValueTag::NumberRange:
			case ValueTag::NumberKeypoint:
			case ValueTag::ColorKeypoint:
			case ValueTag::NumberSequence:
			case ValueTag::ColorSequence:
			case ValueTag::TweenInfo:
			case ValueTag::EnumItem:
				if (value.Data == nullptr) return CodecStatus::Unsupported;
				PutTag(out, value.Tag);
				std::visit([&](const auto &held) { PutFields(out, held); }, *value.Data);
				return CodecStatus::Ok;

			case ValueTag::Array: {
				PutTag(out, ValueTag::Array);
				PutU32(out, static_cast<uint32_t>(value.Items.size()));
				for (ScriptValue &item : value.Items) {
					const CodecStatus status = Write(item, out, depth + 1, instances);
					if (status != CodecStatus::Ok) {
						return status;
					}
				}
				return CodecStatus::Ok;
			}

			case ValueTag::Map: {
				// **The sort, and it is the whole determinism guarantee.**
				// `SortEntries` owns it because `HttpService` sorts the same
				// tree the same way to write JSON, and two spellings of one
				// order is one spelling too many.
				const CodecStatus sorted = SortEntries(value.Entries);
				if (sorted != CodecStatus::Ok) {
					return sorted;
				}

				PutTag(out, ValueTag::Map);
				PutU32(out, static_cast<uint32_t>(value.Entries.size()));

				for (auto &entry : value.Entries) {
					if (entry.first.size() > CODEC_MAX_BYTES) {
						return CodecStatus::TooLarge;
					}

					PutText(out, entry.first);

					const CodecStatus status = Write(entry.second, out, depth + 1, instances);
					if (status != CodecStatus::Ok) {
						return status;
					}
				}

				return CodecStatus::Ok;
			}

			case ValueTag::Vector3:
				PutTag(out, ValueTag::Vector3);
				PutFloat(out, value.Vector.X);
				PutFloat(out, value.Vector.Y);
				PutFloat(out, value.Vector.Z);
				return CodecStatus::Ok;

			case ValueTag::Color3:
				PutTag(out, ValueTag::Color3);
				PutFloat(out, value.Colour.R);
				PutFloat(out, value.Colour.G);
				PutFloat(out, value.Colour.B);
				return CodecStatus::Ok;

			case ValueTag::CFrame:
				// Position then quaternion, which is the field order of the
				// struct - but written component by component rather than as a
				// memcpy of it, so a padding byte or a reordered field cannot
				// change what an old recording means.
				PutTag(out, ValueTag::CFrame);
				PutFloat(out, value.Frame.Position.X);
				PutFloat(out, value.Frame.Position.Y);
				PutFloat(out, value.Frame.Position.Z);
				PutFloat(out, value.Frame.QuaternionX);
				PutFloat(out, value.Frame.QuaternionY);
				PutFloat(out, value.Frame.QuaternionZ);
				PutFloat(out, value.Frame.QuaternionW);
				return CodecStatus::Ok;

			case ValueTag::Instance:
				if (!instances) return CodecStatus::Unsupported;
				PutTag(out, ValueTag::Instance);
				PutU64(out, value.Instance.Id);
				return CodecStatus::Ok;
			}
			return CodecStatus::Unsupported;
		}

		CodecStatus Read(Cursor &cursor, ScriptValue &out, uint32_t depth, bool instances) {
			if (depth > CODEC_MAX_DEPTH) {
				return CodecStatus::TooDeep;
			}

			const std::byte *tagByte = nullptr;
			if (!cursor.Take(1, tagByte)) {
				return CodecStatus::Malformed;
			}

			const auto tag = static_cast<ValueTag>(*tagByte);
			out = ScriptValue{tag};

			switch (tag) {
			case ValueTag::Nil:
				return CodecStatus::Ok;

			case ValueTag::False:
				out.Boolean = false;
				return CodecStatus::Ok;

			case ValueTag::True:
				out.Boolean = true;
				return CodecStatus::Ok;

			case ValueTag::Number:
				return cursor.Double(out.Number) ? CodecStatus::Ok : CodecStatus::Malformed;

			case ValueTag::String:
			case ValueTag::Buffer: {
				// `TakeText` checks the length against what is left **before**
				// anything is copied, so a corrupt payload claiming four billion
				// bytes fails here rather than in the allocator.
				std::string_view text;
				if (!TakeText(cursor, text)) return CodecStatus::Malformed;
				out.Text.assign(text);
				return CodecStatus::Ok;
			}

			case ValueTag::DateTime:
				// Whole and inside the calendar, or a later conversion to an
				// integer would be undefined.
				return cursor.Double(out.Number) && std::abs(out.Number) < 1e15 &&
							   out.Number == std::trunc(out.Number) &&
							   datetime::InRange(static_cast<int64_t>(out.Number))
						   ? CodecStatus::Ok
						   : CodecStatus::Malformed;

			case ValueTag::Vector2:
			case ValueTag::UDim:
			case ValueTag::UDim2:
			case ValueTag::Rect:
			case ValueTag::Region3:
			case ValueTag::Ray:
			case ValueTag::NumberRange:
			case ValueTag::NumberKeypoint:
			case ValueTag::ColorKeypoint:
			case ValueTag::NumberSequence:
			case ValueTag::ColorSequence:
			case ValueTag::TweenInfo:
			case ValueTag::EnumItem:
				return TakeData(cursor, tag, out) ? CodecStatus::Ok : CodecStatus::Malformed;

			case ValueTag::Array: {
				uint32_t count = 0;
				if (!cursor.U32(count)) {
					return CodecStatus::Malformed;
				}

				// One byte is the least an encoded value can be, so a count
				// larger than the bytes remaining is a lie. The list still grows
				// only as items are read: a node in memory is far wider than the
				// byte that claims it.
				if (count > cursor.Bytes.size() - cursor.At) {
					return CodecStatus::Malformed;
				}

				for (uint32_t index = 0; index < count; index++) {
					const CodecStatus status = Read(cursor, out.Items.emplace_back(), depth + 1, instances);
					if (status != CodecStatus::Ok) {
						return status;
					}
				}
				return CodecStatus::Ok;
			}

			case ValueTag::Map: {
				uint32_t count = 0;
				if (!cursor.U32(count)) {
					return CodecStatus::Malformed;
				}
				if (count > cursor.Bytes.size() - cursor.At) {
					return CodecStatus::Malformed;
				}

				for (uint32_t index = 0; index < count; index++) {
					std::string_view key;
					if (!TakeText(cursor, key)) return CodecStatus::Malformed;
					auto &entry = out.Entries.emplace_back(key, ScriptValue{});
					const CodecStatus status = Read(cursor, entry.second, depth + 1, instances);
					if (status != CodecStatus::Ok) {
						return status;
					}
				}

				// The wire does not get a second map ordering. Normalising here gives
				// every receiver the same tree and refuses duplicate keys before one
				// can become a later encode failure.
				return SortEntries(out.Entries);
			}

			case ValueTag::Vector3:
				return cursor.Float(out.Vector.X) && cursor.Float(out.Vector.Y) && cursor.Float(out.Vector.Z)
						   ? CodecStatus::Ok
						   : CodecStatus::Malformed;

			case ValueTag::Color3:
				return cursor.Float(out.Colour.R) && cursor.Float(out.Colour.G) && cursor.Float(out.Colour.B)
						   ? CodecStatus::Ok
						   : CodecStatus::Malformed;

			case ValueTag::CFrame:
				return cursor.Float(out.Frame.Position.X) && cursor.Float(out.Frame.Position.Y) &&
							   cursor.Float(out.Frame.Position.Z) && cursor.Float(out.Frame.QuaternionX) &&
							   cursor.Float(out.Frame.QuaternionY) && cursor.Float(out.Frame.QuaternionZ) &&
							   cursor.Float(out.Frame.QuaternionW)
						   ? CodecStatus::Ok
						   : CodecStatus::Malformed;

			case ValueTag::Instance:
				return instances && cursor.U64(out.Instance.Id) ? CodecStatus::Ok : CodecStatus::Malformed;
			}

			// A tag from a newer build. Named rather than skipped: this format
			// carries no length in front of a value, so there is no way to step
			// over something unknown, and guessing would decode the rest of the
			// payload as garbage that looks like data.
			return CodecStatus::Malformed;
		}
	}

	CodecStatus SortEntries(std::vector<std::pair<std::string, ScriptValue>> &entries) {
		std::sort(entries.begin(), entries.end(), [](const auto &left, const auto &right) {
			return left.first < right.first;
		});

		// **Adjacent, because they are sorted**, so the check costs one pass and
		// no second container. Reported rather than deduplicated: the two
		// entries came from two different table keys and neither of them is the
		// one the author meant to lose.
		for (size_t entry = 1; entry < entries.size(); entry++) {
			if (entries[entry - 1].first == entries[entry].first) {
				return CodecStatus::DuplicateKey;
			}
		}
		return CodecStatus::Ok;
	}

	const char *Describe(CodecStatus status) {
		switch (status) {
		case CodecStatus::Ok:
			return "ok";
		case CodecStatus::TooDeep:
			return "nested too deeply";
		case CodecStatus::TooLarge:
			return "too large";
		case CodecStatus::Cyclic:
			return "contains itself";
		case CodecStatus::Unsupported:
			return "holds something that cannot cross a world boundary";
		case CodecStatus::Malformed:
			return "malformed";
		case CodecStatus::DuplicateKey:
			return "has two keys with the same name";
		}
		return "unknown";
	}

	const char *Describe(ValueTag tag) {
		switch (tag) {
		case ValueTag::Nil:
			return "nil";
		case ValueTag::False:
		case ValueTag::True:
			return "boolean";
		case ValueTag::Number:
			return "number";
		case ValueTag::String:
			return "string";
		case ValueTag::Array:
		case ValueTag::Map:
			return "table";
		case ValueTag::Vector3:
			return "Vector3";
		case ValueTag::Color3:
			return "Color3";
		case ValueTag::CFrame:
			return "CFrame";
		case ValueTag::Instance:
			return "Instance";
		case ValueTag::Vector2:
			return "Vector2";
		case ValueTag::UDim:
			return "UDim";
		case ValueTag::UDim2:
			return "UDim2";
		case ValueTag::Rect:
			return "Rect";
		case ValueTag::Region3:
			return "Region3";
		case ValueTag::Ray:
			return "Ray";
		case ValueTag::NumberRange:
			return "NumberRange";
		case ValueTag::NumberKeypoint:
			return "NumberSequenceKeypoint";
		case ValueTag::ColorKeypoint:
			return "ColorSequenceKeypoint";
		case ValueTag::NumberSequence:
			return "NumberSequence";
		case ValueTag::ColorSequence:
			return "ColorSequence";
		case ValueTag::TweenInfo:
			return "TweenInfo";
		case ValueTag::EnumItem:
			return "EnumItem";
		case ValueTag::DateTime:
			return "DateTime";
		case ValueTag::Buffer:
			return "buffer";
		}
		return "unknown";
	}

	bool ValueRefusal::Unsupported(std::string_view type) {
		Type = type;
		return Because(CodecStatus::Unsupported);
	}

	bool ValueRefusal::Because(CodecStatus status) {
		Status = status;
		return false;
	}

	void ValueRefusal::Under(std::string_view key) {
		const bool plain = !key.empty() && std::ranges::all_of(key, [](unsigned char letter) {
			return std::isalnum(letter) != 0 || letter == '_';
		});
		constexpr size_t LONGEST_KEY = 64;
		const std::string shown(key.substr(0, LONGEST_KEY));
		const bool number = plain && std::isdigit(static_cast<unsigned char>(key.front())) != 0;
		Path = (number ? "[" + shown + "]" : plain ? "." + shown : "[\"" + shown + "\"]") + Path;
	}

	void ValueRefusal::Under(size_t index) {
		Path = "[" + std::to_string(index) + "]" + Path;
	}

	std::string Describe(const ValueRefusal &refusal, std::string_view cannot) {
		const std::string place = refusal.Path.empty() ? "" : " at " + refusal.Path;
		if (refusal.Status == CodecStatus::Unsupported && !refusal.Type.empty())
			return "a value of type '" + refusal.Type + "'" + place + " " + std::string(cannot);
		const bool adjective =
			refusal.Status == CodecStatus::TooLarge || refusal.Status == CodecStatus::TooDeep;
		return "the value" + place + (adjective ? " is " : " ") + Describe(refusal.Status);
	}

	ScriptValue ScriptValue::Of(DataValue value) {
		ScriptValue result(static_cast<ValueTag>(FIRST_DATA_TAG + value.index()));
		result.Data = std::make_shared<const DataValue>(std::move(value));
		return result;
	}

	bool ScriptValue::operator==(const ScriptValue &other) const {
		if (Tag != other.Tag) {
			return false;
		}

		switch (Tag) {
		case ValueTag::Nil:
			return true;
		case ValueTag::False:
		case ValueTag::True:
			return Boolean == other.Boolean;
		case ValueTag::Number:
		case ValueTag::DateTime:
			return Number == other.Number;
		case ValueTag::String:
		case ValueTag::Buffer:
			return Text == other.Text;
		case ValueTag::Array:
			return Items == other.Items;
		case ValueTag::Map:
			return Entries == other.Entries;
		case ValueTag::Vector3:
			return Vector == other.Vector;
		case ValueTag::Color3:
			return Colour.R == other.Colour.R && Colour.G == other.Colour.G && Colour.B == other.Colour.B;
		case ValueTag::CFrame:
			return Frame.Position == other.Frame.Position && Frame.QuaternionX == other.Frame.QuaternionX &&
				   Frame.QuaternionY == other.Frame.QuaternionY &&
				   Frame.QuaternionZ == other.Frame.QuaternionZ &&
				   Frame.QuaternionW == other.Frame.QuaternionW;
		case ValueTag::Instance:
			return Instance == other.Instance;
		case ValueTag::Vector2:
		case ValueTag::UDim:
		case ValueTag::UDim2:
		case ValueTag::Rect:
		case ValueTag::Region3:
		case ValueTag::Ray:
		case ValueTag::NumberRange:
		case ValueTag::NumberKeypoint:
		case ValueTag::ColorKeypoint:
		case ValueTag::NumberSequence:
		case ValueTag::ColorSequence:
		case ValueTag::TweenInfo:
		case ValueTag::EnumItem:
			return Data != nullptr && other.Data != nullptr && *Data == *other.Data;
		}
		return false;
	}

	CodecStatus Encode(ScriptValue &value, std::vector<std::byte> &out, bool instances) {
		out.clear();

		const CodecStatus status = Write(value, out, 0, instances);
		if (status != CodecStatus::Ok) {
			out.clear();
			return status;
		}

		// The final check. The incremental one above stops a runaway early; this
		// one is what the limit actually means, and a payload that only crossed
		// on its last field would otherwise get through.
		if (out.size() > CODEC_MAX_BYTES) {
			out.clear();
			return CodecStatus::TooLarge;
		}
		return CodecStatus::Ok;
	}

	CodecStatus Decode(std::span<const std::byte> bytes, ScriptValue &out, bool instances) {
		if (bytes.size() > CODEC_MAX_BYTES) {
			out = ScriptValue{};
			return CodecStatus::TooLarge;
		}

		Cursor cursor{bytes, 0};

		const CodecStatus status = Read(cursor, out, 0, instances);
		if (status != CodecStatus::Ok) {
			out = ScriptValue{};
			return status;
		}

		// Trailing bytes mean the payload was not what it claimed. Accepting
		// them would let a sender append anything it liked to a well-formed
		// message and have it ignored - which is a channel, and a channel
		// nobody audits.
		if (cursor.Remaining()) {
			out = ScriptValue{};
			return CodecStatus::Malformed;
		}
		return CodecStatus::Ok;
	}
}
