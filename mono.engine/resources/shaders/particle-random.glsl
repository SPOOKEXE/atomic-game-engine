// The numbers a particle draws, the same on the host and on the device.
//
// Every draw is a function of the emitter, the particle and what it is for, so nothing is
// remembered between two of them. `ParticleSystem.cpp` lists the purposes by using them.

// SplitMix64's finaliser, expressed as two words because the portable shader
// profile does not require 64-bit integers. This is the same seed construction
// and constant sequence as ParticleSystem.cpp, including the high half of each
// multiply.
uvec2 ShiftRight64(uvec2 value, uint amount) {
	if (amount == 0u) {
		return value;
	}
	if (amount < 32u) {
		return uvec2((value.x >> amount) | (value.y << (32u - amount)), value.y >> amount);
	}
	return uvec2(value.y >> (amount - 32u), 0u);
}

uvec2 Add64(uvec2 left, uvec2 right) {
	uint low = left.x + right.x;
	return uvec2(low, left.y + right.y + uint(low < left.x));
}

uvec2 Multiply64(uvec2 left, uvec2 right) {
	uint high;
	uint low;
	umulExtended(left.x, right.x, high, low);
	high += left.x * right.y + left.y * right.x;
	return uvec2(low, high);
}

uint Mix(uvec2 seed) {
	seed = Add64(seed, uvec2(0x7F4A7C15u, 0x9E3779B9u));
	uvec2 mixed = seed ^ ShiftRight64(seed, 30u);
	mixed = Multiply64(mixed, uvec2(0x1CE4E5B9u, 0xBF58476Du));
	mixed ^= ShiftRight64(mixed, 27u);
	mixed = Multiply64(mixed, uvec2(0x133111EBu, 0x94D049BBu));
	mixed ^= ShiftRight64(mixed, 31u);
	return mixed.y;
}

float Unit(uint emitter, uint particle, uint purpose) {
	// (emitter << 40) xor (particle << 8) xor purpose.
	uvec2 seed = uvec2((particle << 8u) ^ purpose, (emitter << 8u) ^ (particle >> 24u));
	return float(Mix(seed) >> 8u) * (1.0 / 16777216.0);
}
