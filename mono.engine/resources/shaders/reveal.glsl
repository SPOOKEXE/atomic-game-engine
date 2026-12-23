// Which pixels of a part shown for something that is not loaded are left out.

// Whether this pixel is one of them, from the top five bits of the appearance
// word (`PackAppearance`). 0 leaves nothing out.
//
// Interleaved gradient noise. A share and its complement compare the same value
// the other way round, so two parts trading places cover every pixel once.
bool RevealHides(uint appearance) {
	uint shown = appearance >> 27u;
	if (shown == 0u) return false;
	float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) * 15.0;
	return shown < 16u ? noise >= float(shown) - 1.0 : noise < float(shown) - 16.0;
}
