#include "OptionTable.hpp"

#include <engine/script/ScriptCall.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace engine::script {

	namespace {
		// Structure and text an options table may hold.
		constexpr size_t MAXIMUM_OPTION_BYTES = 16384;

		[[noreturn]] void RefuseOption(ScriptCall &call, const std::string &message) {
			call.Raise(message.c_str());
			std::abort();
		}
	}

	OptionTable::OptionTable(ScriptCall &call, size_t index) : Call(call) {
		if (call.IsNil(index)) return;
		CodecStatus why = CodecStatus::Ok;
		if (!call.ReadBoundedValue(index, Table, why, MAXIMUM_OPTION_BYTES))
			RefuseOption(call, "the options " + call.Refused(why, "cannot be an option"));
		if (Table.Tag != ValueTag::Map && !(Table.Tag == ValueTag::Array && Table.Items.empty()))
			call.Raise("the options must be a table of named values");
	}

	const ScriptValue *OptionTable::Find(std::string_view name) {
		Asked.emplace_back(name);
		const auto entry =
			std::ranges::find_if(Table.Entries, [&](const auto &held) { return held.first == name; });
		return entry == Table.Entries.end() || entry->second.Tag == ValueTag::Nil ? nullptr : &entry->second;
	}

	void OptionTable::Wrong(std::string_view name, std::string_view kind) {
		RefuseOption(Call, "the option '" + std::string(name) + "' must be " + std::string(kind));
	}

	float OptionTable::Number(std::string_view name, float otherwise) {
		const ScriptValue *value = Find(name);
		if (value == nullptr) return otherwise;
		if (value->Tag != ValueTag::Number || !std::isfinite(value->Number)) Wrong(name, "a number");
		return static_cast<float>(value->Number);
	}

	uint64_t OptionTable::Whole(std::string_view name, uint64_t otherwise) {
		const ScriptValue *value = Find(name);
		if (value == nullptr) return otherwise;
		const double number = value->Number;
		const bool whole = value->Tag == ValueTag::Number && number >= 0.0 && number <= 0x1p53 &&
						   number == std::floor(number);
		if (!whole) Wrong(name, "a whole number from 0");
		return static_cast<uint64_t>(number);
	}

	bool OptionTable::Flag(std::string_view name, bool otherwise) {
		const ScriptValue *value = Find(name);
		if (value == nullptr) return otherwise;
		if (value->Tag != ValueTag::True && value->Tag != ValueTag::False) Wrong(name, "a boolean");
		return value->Tag == ValueTag::True;
	}

	std::string OptionTable::Text(std::string_view name) {
		const ScriptValue *value = Find(name);
		if (value == nullptr) return {};
		if (value->Tag != ValueTag::String) Wrong(name, "a string");
		return value->Text;
	}

	std::optional<core::Vector3> OptionTable::Vector(std::string_view name) {
		const ScriptValue *value = Find(name);
		if (value == nullptr) return std::nullopt;
		if (value->Tag != ValueTag::Vector3) Wrong(name, "a Vector3");
		return value->Vector;
	}

	std::optional<core::CFrame> OptionTable::Frame(std::string_view name) {
		const ScriptValue *value = Find(name);
		if (value == nullptr) return std::nullopt;
		if (value->Tag != ValueTag::CFrame) Wrong(name, "a CFrame");
		return value->Frame;
	}

	void OptionTable::Finish() {
		for (const auto &[name, value] : Table.Entries)
			if (std::ranges::find(Asked, name) == Asked.end())
				RefuseOption(Call, "there is no option named '" + name + "'");
	}
}
