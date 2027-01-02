#pragma once

// Reading a table a script declares something with: options, a schema, a query.
//
// A name the table does not have is an error, so that a spelling mistake is heard
// and not ignored.
//
// @tier L9 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/ScriptCall.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {

	// Room for reading a schema or a set of options. Far above any that is allowed.
	inline constexpr size_t DECLARATION_BYTES = 512u * 1024u;

	inline const ScriptValue *DeclaredEntry(const ScriptValue &record, std::string_view name) {
		for (const auto &[key, value] : record.Entries) {
			if (key == name) return value.Tag == ValueTag::Nil ? nullptr : &value;
		}
		return nullptr;
	}

	// An empty table reads as an empty array, and is an empty record as well.
	inline bool IsDeclaredRecord(const ScriptValue &value) {
		return value.Tag == ValueTag::Map || (value.Tag == ValueTag::Array && value.Items.empty());
	}

	inline bool IsTruthValue(const ScriptValue &value) {
		return value.Tag == ValueTag::True || value.Tag == ValueTag::False;
	}

	inline std::string QuotedName(std::string_view name) {
		std::string text = "'";
		text += name;
		text += '\'';
		return text;
	}

	inline void RaiseWith(ScriptCall &call, const std::string &text) {
		call.Raise(text.c_str());
	}

	// Reads a table a script declares something with, refusing names it does not have.
	class Declaration {
	  public:
		Declaration(ScriptCall &call, const ScriptValue *record, std::string what)
			: Call(call), Record(record), What(std::move(what)) {
			if (Record != nullptr && !IsDeclaredRecord(*Record)) RaiseWith(Call, What + " is a table");
		}

		const ScriptValue *Take(std::string_view name) {
			Known.push_back(name);
			return Record == nullptr ? nullptr : DeclaredEntry(*Record, name);
		}

		std::string Text(std::string_view name) {
			const ScriptValue *value = Take(name);
			if (value == nullptr) return {};
			if (value->Tag != ValueTag::String) Refuse(name, "is a string");
			return value->Text;
		}

		std::optional<double> Number(std::string_view name) {
			const ScriptValue *value = Take(name);
			if (value == nullptr) return std::nullopt;
			if (value->Tag != ValueTag::Number || !std::isfinite(value->Number)) {
				Refuse(name, "is a finite number");
			}
			return value->Number;
		}

		std::optional<uint32_t> Whole(std::string_view name) {
			const std::optional<double> number = Number(name);
			if (!number) return std::nullopt;
			if (*number < 0.0 || *number > 4294967295.0 || std::floor(*number) != *number) {
				Refuse(name, "is a whole number");
			}
			return static_cast<uint32_t>(*number);
		}

		bool Flag(std::string_view name) {
			const ScriptValue *value = Take(name);
			if (value == nullptr) return false;
			if (!IsTruthValue(*value)) Refuse(name, "is a boolean");
			return value->Tag == ValueTag::True;
		}

		// The ordinal of an enum item, or of its name as text.
		std::optional<size_t> Choice(std::string_view name, const char *enumName) {
			const ScriptValue *value = Take(name);
			if (value == nullptr) return std::nullopt;
			core::Name member;
			if (value->Tag == ValueTag::String) {
				member = core::Name(value->Text);
			} else if (const auto *item = value->As<EnumMember>();
					   item && item->Enum == core::Name(enumName)) {
				member = item->Member;
			}
			size_t ordinal = 0;
			if (!ecs::EnumTable::OrdinalOf(core::Name(enumName), member, ordinal)) {
				Refuse(name, (std::string("is an Enum.") + enumName).c_str());
			}
			return ordinal;
		}

		// Raises for a name nothing asked about, which is a spelling mistake.
		void Finish() {
			if (Record == nullptr) return;
			for (const auto &[key, value] : Record->Entries) {
				if (std::find(Known.begin(), Known.end(), key) == Known.end()) {
					RaiseWith(Call, What + " has no " + QuotedName(key));
				}
			}
		}

		void Refuse(std::string_view name, const char *why) {
			RaiseWith(Call, What + ": " + std::string(name) + " " + why);
		}

	  private:
		ScriptCall &Call;
		const ScriptValue *Record;
		std::string What;
		std::vector<std::string_view> Known;
	};

	inline ScriptValue ReadDeclaration(ScriptCall &call, size_t index, const char *what) {
		ScriptValue value;
		CodecStatus why = CodecStatus::Ok;
		if (!call.ReadBoundedValue(index, value, why, DECLARATION_BYTES)) {
			RaiseWith(call, std::string(what) + ": " + call.Refused(why, "cannot be used here"));
		}
		return value;
	}
}
