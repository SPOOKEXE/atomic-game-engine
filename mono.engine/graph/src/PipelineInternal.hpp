#pragma once

// What the document's replay, expansion and text share. Not for other modules.

#include <engine/graph/PipelineDocument.hpp>

#include <optional>
#include <string>
#include <utility>

namespace engine::graph {

	// A name as an error message shows it.
	inline std::string Quoted(core::Name name) {
		return '"' + std::string(name.Text()) + '"';
	}

	// Fills an error and hands the status back, so a refusal is one return.
	inline PipelineDocumentStatus Refuse(
		PipelineDocumentError &error, PipelineDocumentStatus status, core::Name offender, std::string reason
	) {
		error.Offender = offender;
		error.Reason = std::move(reason);
		return status;
	}

	// The `resource` line a `writes` line stands for when nobody wrote one: the
	// output port's kind and format under the name being written.
	//
	// @param kind     The node kind that writes.
	// @param write    The `writes` edit.
	// @param position How many `writes` lines of its node came before it, which
	//                 picks the port when the line names none.
	// @return Nothing when the kind is unknown or has no such output.
	std::optional<Edit> DeclaredByPort(core::Name kind, const Edit &write, size_t position);

	// What a port or parameter of version `from` is called now, or an invalid name when
	// it is gone. Each version renames a name once at most, so two ports may swap.
	//
	// @param steps The subgraph's `migrate` lines, oldest version first.
	// @param side  `input`, `output` or `parameter`.
	core::Name
	MigratedName(std::span<const Edit> steps, std::string_view side, core::Name name, uint32_t from);

	// Adds the nodes a document of version 3 or older leaves out because their
	// passes ran inside the nodes it does name: the shadows of local lights, the
	// half-resolution step of `ssao`, the reflections, the highlights and the
	// passes scripts add. Each is named, wired and switched on or off after the
	// node that ran it, and the edits already there keep their order.
	void StateHiddenPasses(PipelineDocument &document);
}
