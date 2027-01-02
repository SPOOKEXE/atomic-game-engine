#pragma once

// Byte code every Luau runtime of the process shares.
//
// A game runs one program in several worlds: Studio's edit world, the Play
// server and every Play client each open a VM of their own. Compiling is a
// function of the text and the settings alone, so the second VM loads what the
// first one compiled.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace engine::script {

	// The byte code of `source` under `settings`, from an earlier call with the
	// same two or made now by `compile`.
	//
	// @param settings Everything besides the text that changes what `compile`
	//                 answers, packed by the caller.
	// @param compile  Returns the byte code, or nothing when there is none, which
	//                 is not kept. Called outside the lock, so two threads that
	//                 miss at once both compile and one result is kept.
	// @return The byte code, or null when `compile` answered with nothing.
	// @threadsafe
	std::shared_ptr<const std::string>
	SharedLuauCode(std::string_view source, uint8_t settings, const std::function<std::string()> &compile);
}
