#ifndef ENGINE_FOG
#define ENGINE_FOG

// How much of the world's fog lies before something `away` metres from the eye. It is
// the only copy of that line. `range` is the first half of a pass's fog, as the C++
// `FogRangeOf` writes it: where the fog starts, then where it is complete. A second number
// below zero is haze that never is: minus the metres over which it takes 63 percent of
// what is left.
float FogShare(vec2 range, float away) {
	if (range.y < 0.0) return 1.0 - exp(max(away - range.x, 0.0) / range.y);
	return clamp((away - range.x) / max(range.y - range.x, 0.0001), 0.0, 1.0);
}

#endif
