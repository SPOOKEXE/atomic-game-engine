#pragma once

// `FoliageField`'s methods: adding, erasing and reading its authored plants.
//
// Plants cross as a buffer of 32 bytes each, little endian, in the field's
// frame: position x, y, z and scale as float32; rotation x, y, z, w as
// normalised int16; tint as red, green, blue and an unused byte; wind weight
// and wind phase as uint16.

#include <span>

namespace engine::script {
	struct InstanceMethod;

	// The class's methods:
	//
	// - `AddPlants(species, plants)` -> boolean: false when a number is not
	//   finite, a scale is not positive or the field is full.
	// - `ErasePlants(position, radius, species?)` -> number: removes plants near
	//   a world point and answers how many went.
	// - `GetPlants(species?)` -> buffer: what the field shows, its generator's
	//   plants included.
	// - `GetPlantCount()` -> number.
	std::span<const InstanceMethod> FoliageInstanceMethods();
}
