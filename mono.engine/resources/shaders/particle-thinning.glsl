// Which particles a picture leaves out when they would cover it too often. See
// `presentation/ParticleCover.hpp`. Included by the vertex shaders that draw particles.

// How large the particle of this row still is, from 0 to 1, when a share of all is to go.
// The row is its own for as long as it lives, so a particle never flickers. While the eye
// moves, those next in turn shrink, and none goes at once. Together they cover what is to
// stay, or up to a tenth more.
float ParticleKept(uint row, float gone) {
	if (gone <= 0.0) return 1.0;
	// Neighbours are far apart in this order, as they were born one after another.
	float turn = float((row * 2654435769u) >> 8u) * (1.0 / 16777216.0);
	// The last half of those that are left shrinks, which takes a third off what they cover.
	// So there are half as many again, until none is left to add.
	float kept = 1.0 - gone, last = max(1.5 * kept, 3.0 * kept - 1.0);
	return clamp((last - turn) / max(0.5 * last, 1.0e-6), 0.0, 1.0);
}
