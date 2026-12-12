#pragma once

// JSON text to and from a `ScriptValue`, with the rules `HttpService`'s
// `JSONEncode` and `JSONDecode` document (sorted keys, shortest round-trip
// numbers, one-based arrays, no NaN or infinity). For native code that reads
// or writes a JSON document on a script's behalf, such as `GltfService`.
//
// @tier L9 · shared

#include <engine/script/Codec.hpp>

#include <string>
#include <string_view>

namespace engine::script {

	// Appends `value` as JSON text. Sorts map entries in place.
	//
	// @return Null, or why the value has no JSON form.
	const char *WriteJsonText(ScriptValue &value, std::string &out);

	// Reads exactly one JSON value from `text`, with only white space after it.
	//
	// @return `false` with `failure` set when the text is not one.
	bool ReadJsonText(std::string_view text, ScriptValue &out, std::string &failure);
}
