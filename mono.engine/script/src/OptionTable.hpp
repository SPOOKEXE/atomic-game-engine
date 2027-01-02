#pragma once

// An options table a service method takes, read by name.
//
// A name no reader asked for is an error, because a misspelt option is silent
// otherwise. Read every option, then call `Finish`.
//
// @tier L9 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/script/Codec.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {
	class ScriptCall;

	class OptionTable {
	  public:
		// Reads argument `index`. Left out, every option takes its default.
		// Raises for a value that is not a table of names.
		OptionTable(ScriptCall &call, size_t index);

		// Each raises when the option is there and is something else.
		//@{
		float Number(std::string_view name, float otherwise);
		// A whole number that fits what a double holds exactly.
		uint64_t Whole(std::string_view name, uint64_t otherwise);
		bool Flag(std::string_view name, bool otherwise = false);
		std::string Text(std::string_view name);
		std::optional<core::Vector3> Vector(std::string_view name);
		std::optional<core::CFrame> Frame(std::string_view name);
		//@}

		// Raises for a name none of the above asked for.
		void Finish();

	  private:
		const ScriptValue *Find(std::string_view name);
		[[noreturn]] void Wrong(std::string_view name, std::string_view kind);

		ScriptCall &Call;
		ScriptValue Table{ValueTag::Map};
		std::vector<std::string> Asked;
	};
}
