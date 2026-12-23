// Whether the fade between two levels gives this pixel to the other one.
//
// Interleaved gradient noise. Both levels of a plant read the same value here,
// so together they cover every pixel once.
bool FoliageFaded(uint fade) {
	if (fade == 0u) return false;
	float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
	bool below = noise * 63.0 < float(fade & 63u);
	return below != ((fade & 64u) != 0u);
}
