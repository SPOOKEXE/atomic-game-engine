#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// Reads the hash-input dumps ccache writes under `CCACHE_DEBUG=1` and says which
// input changed between two compiles of the same object.
//
// A compile that misses although nothing it reads changed is a cache-miss bug,
// and every such miss stores the object again. The dump (`*.ccache-input-text`)
// lists everything ccache hashed, in order, so two dumps of one object differ
// exactly where the key differs.
namespace cachemiss {

	// One hashed input: `### arg` and its value, `### include` and the
	// header's hash. `Subject` names what the value is a hash of when the dump
	// says so (the `.gch` path before `pch_hash`) or a depfile does (headers).
	struct Entry {
		std::string Label;
		std::string Value;
		std::string Subject;
	};

	// A dump's entries, in hash order. Section markers (`=== DIRECT MODE ===`)
	// prefix the labels that follow, so `direct/arg` and `common/arg` differ.
	std::vector<Entry> ParseInputText(std::string_view text);

	// One input that differs. `Index` is its ordinal among entries with the same
	// label; a label present a different number of times is one change whose
	// values are the two counts.
	struct Change {
		std::string Label;
		size_t Index = 0;
		std::string Subject;
		std::string Before;
		std::string After;
	};

	std::vector<Change> Compare(const std::vector<Entry> &older, const std::vector<Entry> &newer);

	// Names each `include` entry from the object's depfile. Depend mode hashes
	// the headers in depfile order, after the source itself; when the counts
	// disagree the entries keep no name rather than a wrong one.
	void NameIncludes(std::vector<Entry> &entries, const std::vector<std::string> &prerequisites);

	// A Makefile depfile's prerequisites, in order, without the target.
	std::vector<std::string> ReadDepfile(std::string_view text);

	// Splits a dump name (object, timestamp, then .ccache-input-text) into the
	// object path and its stamp. False for any other name.
	bool SplitDumpName(std::string_view name, std::string &object, std::string &stamp);

	// The grouping key for a report: what to fix, not the object it hit.
	// `arg` changes keep their values, since a changing flag is the cause.
	std::string Cause(const Change &change);

	// Causes ranked by how many objects they hit, with a few examples each.
	struct Tally {
		size_t Objects = 0;
		std::vector<std::string> Examples;
	};

	// Collects the changes between consecutive dumps of each object and prints
	// them grouped by cause.
	class Report {
	  public:
		explicit Report(size_t examples = 3) : m_Examples(examples) {}

		// One object's consecutive pair of dumps. Identical dumps count as stable.
		void Add(const std::string &object, const std::vector<Change> &changes);

		size_t Pairs() const {
			return m_Pairs;
		}
		size_t Stable() const {
			return m_Stable;
		}
		std::string Text() const;

	  private:
		size_t m_Examples;
		size_t m_Pairs = 0;
		size_t m_Stable = 0;
		std::map<std::string, Tally> m_Causes;
	};

}
