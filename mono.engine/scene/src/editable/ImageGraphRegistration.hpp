#pragma once

#include <engine/core/Bytes.hpp>

namespace engine::scene::detail {
	void WriteImageGraphs(core::ByteWriter &writer, const void *source, size_t count);
	void ReadImageGraphs(core::ByteReader &reader, void *destination, size_t count);

	// Replication's content key for one graph: a hash of its inputs and references,
	// with `ImageGraph::DocumentHash` in the place of the document, so that a graph
	// whose inputs move every tick is not written out to find that they did.
	uint64_t ImageGraphContentRevision(const void *value);
}
