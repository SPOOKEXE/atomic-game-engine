#pragma once

// One problem an editor found in a script's source, without running it.
//
// Language-neutral so an adapter can produce it and an editor can draw it
// without either naming the other's VM.

#include <string>

namespace engine::script {

	// A syntax or type problem at a span of source. Lines and columns count
	// from 1, and the end is exclusive.
	struct SourceDiagnostic {
		int Line = 1;
		int Column = 1;
		int EndLine = 1;
		int EndColumn = 1;
		// Whether the source does not parse, as opposed to parsing and then
		// failing a check.
		bool Syntax = false;
		// What is wrong, with a suggested name for an unknown one.
		std::string Message;
	};
}
