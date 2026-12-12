#pragma once

// Text-level detectors for the dispatch smells in `docs/CODE_BAD_PRACTICES.md`.
// They read C++ as text with comments removed, so they can be wrong on odd
// code; every finding is a place to look, not a verdict.

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace smellscan {

	enum class Rule {
		// `name == "A"`, `name == "B"`, ... on one variable: a lookup written
		// as branches. Wants a sorted table, a hash map or a `switch` on an enum.
		CompareChain,
		// A `switch` whose labels are bare integers: values with no names.
		MagicSwitch,
		// QuickJS `JS_*_MAGIC_DEF` rows whose `magic` is a bare integer.
		MagicDef,
	};

	// The rule's name as the report prints it, such as `compare-chain`.
	std::string_view RuleName(Rule rule);

	// One reported smell: its rule, line and how many sites it covers.
	struct Finding {
		Rule Kind = Rule::CompareChain;
		size_t Line = 0;
		// How many comparisons, integer labels or magic rows the finding covers.
		size_t Count = 0;
		// The compared variable for `CompareChain`, empty otherwise.
		std::string Subject;
	};

	// The counts a pattern must reach before it is reported.
	struct Thresholds {
		// Comparisons on one variable before a chain is reported.
		size_t Chain = 6;
		// Lines allowed between two comparisons of one chain.
		size_t ChainGap = 60;
		// Integer `case` labels in one switch before it is reported.
		size_t Cases = 3;
		// Integer `magic` rows in one file before they are reported.
		size_t MagicRows = 3;
	};

	// Removes comments, keeping string literals and every newline so line
	// numbers still match the input.
	std::string StripComments(std::string_view text);

	// Every finding in one file's text, ordered by line.
	std::vector<Finding> Scan(std::string_view text, const Thresholds &thresholds = {});
}
