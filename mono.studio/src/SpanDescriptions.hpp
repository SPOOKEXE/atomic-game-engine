#pragma once

// What single bars of the two frame graphs stand for, in words. `DescribeDiagnosticSpan`
// and `DescribeDeviceSpan` fall back to a line about the category for a name not known here.

#include <string_view>

namespace studio {
	// @param name A scope of the CPU's graph.
	// @return Empty for one that nobody has described.
	std::string_view DescribeKnownSpan(std::string_view name);

	// What a pass of the renderer draws or computes, on whichever side it is recorded or run.
	//
	// @param name A pass without the `gpu ` in front: a node of a render graph, one of its
	//             parts (`shadow.far`), or device work beside the graph.
	// @return Empty for a name that is none of these, as a node an author has named. Valid
	//         until the next node kind is registered.
	std::string_view DescribePass(std::string_view name);
}
