#pragma once

#include "PlantGeometry.hpp"

#include <cstdint>
#include <functional>
#include <memory>

// Individuals that several worlds of one process stand, each grown and held once.
//
// Play in Studio runs the same wood in the server's world and in each client's. An
// individual is told apart by a hash of all it is grown from, and grown it never
// changes, so it is content like a mesh file and not a part of any world.

namespace engine::vegetation {

	// The individual called `key`, grown by `grow` unless some world holds it. A second
	// call while the first still grows waits for that one. For a worker: `grow` must
	// start no tasks of its own.
	//
	// @param key What it is grown from, as `Generation::Individuals` has it.
	// @return Held for as long as somebody keeps it.
	std::shared_ptr<const FoliageMeshes>
	GrowOnce(uint64_t key, const std::function<FoliageMeshes()> &grow);
}
