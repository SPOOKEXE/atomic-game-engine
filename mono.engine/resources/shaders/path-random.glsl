// Points of the first two Sobol dimensions with Owen scrambling, as bits: what every random
// choice of a path is drawn from. Whole numbers alone, so that a test can run it.

// Laine and Karras' permutation of the bits from the lowest up, which scrambles a number
// whose bits are reversed (Burley, "Practical Hash-based Owen Scrambling").
uint Permute(uint bits, uint seed) {
	bits += seed;
	bits ^= bits * 0x6c50b47cu;
	bits ^= bits * 0xb82f1e52u;
	bits ^= bits * 0xc7afe638u;
	bits ^= bits * 0x8d22f6e6u;
	return bits;
}

// The point with a number, in 32 bits a coordinate. `order` shuffles the numbers, and
// `across` and `along` scramble a coordinate each.
//
// The second dimension's matrix is Pascal's triangle of odd and even, which five shifts do
// for all bits at once (Ahmed, "An Implementation Algorithm of 2D Sobol Sequence Fast,
// Elegant, and Compact"). A path draws up to eight points a surface, and a turn for each of
// 32 bits was a large part of all it did.
uvec2 SobolPoint(uint number, uint order, uint across, uint along) {
	uint first = bitfieldReverse(Permute(bitfieldReverse(number), order)), second = first;
	second ^= second >> 16;
	second ^= second >> 8 & 0x00ff00ffu;
	second ^= second >> 4 & 0x0f0f0f0fu;
	second ^= second >> 2 & 0x33333333u;
	second ^= second >> 1 & 0x55555555u;
	return uvec2(bitfieldReverse(Permute(first, across)), bitfieldReverse(Permute(second, along)));
}
