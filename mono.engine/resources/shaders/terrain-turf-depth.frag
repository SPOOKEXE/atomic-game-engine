#version 450
#extension GL_GOOGLE_include_directive : require

// Where the tufts of one slice of far grass stand, into depth alone. A tuft is a few pixels, so
// most of what a slice shades is thrown away: its colour waits for `terrain-turf.frag`.
#include "terrain-turf-slice.glsl"

void main() {
	TerrainOnBodyOf(inPlace);
	vec3 placeX = dFdx(inPlace), placeY = dFdy(inPlace);
	float width = TurfWidth(placeX, placeY);
	CoverOn(CoverTiles(inPlace).First, inPlace);
	vec2 metres = CoverMetres(inPlace);
	if (TurfUnder(inAbove, inPlace, metres, width)) discard;
	TurfStand stand = TurfStandOf(TurfCovers(normalize(inNormal), placeX, placeY));
	if (inAbove >= stand.Tall) discard;
	if (inAbove > stand.Tall * TurfTuft(metres, stand.Size, width)) discard;
}
