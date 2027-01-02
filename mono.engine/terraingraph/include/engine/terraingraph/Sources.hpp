#pragma once

// Ground that a graph names and something else owns: a generator of the engine, the islands of a
// world, a baked map, a drawn ridge.
//
// A node asks for one by kind and name. The host of the graph answers with an object that gives
// numbers for blocks of places, and the program keeps it for as long as it lives. So this module
// knows no world, no store of assets and no file.
//
// @tier L6 · shared

#include <engine/terraingraph/Span.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace engine::terraingraph {
	// What a node wants to read.
	struct SourceRequest {
		// Which kind of owner answers, such as "generator" or "islands".
		std::string Kind;
		// Which one of that kind, or empty where there is but one.
		std::string Name;
		// Of the world, with the node's own number mixed in where that is not zero.
		uint64_t Seed = 0;
		// The numbers set on the node, by the name of the setting. Finite, and in the ranges its
		// declaration gives.
		std::map<std::string, double, std::less<>> Numbers;

		double Number(std::string_view name, double fallback = 0.0) const {
			const auto at = Numbers.find(name);
			return at == Numbers.end() ? fallback : at->second;
		}
	};

	// Ground that somebody else owns. It never changes once a program has it, and any thread may
	// read it.
	//
	// What it says has to be the same bits on every machine, for a place and for any block the
	// place is asked in: `+ - * /`, `floor` and the root, compiled with `-ffp-contract=off`.
	class Source {
	  public:
		virtual ~Source() = default;

		// False while its numbers are still on their way. A program with such a source is not
		// `Ready`, gives no heights, and is built again once they are there.
		virtual bool Ready() const {
			return true;
		}
		// Of everything its numbers hang on. Not zero, and never an address or a time.
		virtual uint64_t Signature() const = 0;
		// Between which values channel `channel` lies for the places in `area`. May be wider than
		// needed, and never narrower.
		virtual Span RangeOver(uint32_t channel, const Area &area) const = 0;
		// Writes channel `channel` at each place. The spans have one length, at most
		// `BLOCK_PLACES`, and the places are finite, at most `FARTHEST` from zero.
		virtual void Sample(
			uint32_t channel, std::span<const double> x, std::span<const double> z, std::span<double> out
		) const = 0;
	};

	// The host's side: turns what nodes name into sources.
	class SourceResolver {
	  public:
		virtual ~SourceResolver() = default;

		// @param reason Why there is none, in words for who edits the graph.
		// @return Null refuses the graph. For something that will come later, give a source that
		//         is not `Ready`.
		virtual std::shared_ptr<const Source>
		Find(const SourceRequest &request, std::string &reason) const = 0;
	};
}
