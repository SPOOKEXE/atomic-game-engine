--!strict
-- The light of the open sky that spills over what stands right before it, as in a lens set for the dark cab: how much of it falls on
-- each place, drawn very small. `AirWater` lays it over the picture. Only the sky spills, neither lamps nor the wet road.

return [[
// How far the narrow part reaches until a third of it is left, and the wide part at most, in pixels of a picture 1080 high, and how
// much of the sky's light each gives where all round is sky.
const float NARROW = 11.0, WIDE = 64.0;
const float NEAR = 0.50, FAR = 0.15;
const int TAPS = 48;

vec4 Pass(PassInput i) {
	vec2 pixel = vec2(lighting.Target.y / lighting.Target.x, 1.0) / 1080.0;
	float near = 0.0, far = 0.0;
	for (int k = 0; k < TAPS; ++k) {
		float part = (float(k) + 0.5) / float(TAPS), turn = 2.39996 * float(k);
		vec2 way = vec2(cos(turn), sin(turn)) * pixel;
		near += IsSky(clamp(i.UV - log(1.0 - part) * NARROW * way, 0.002, 0.998)) ? 1.0 : 0.0;
		far += IsSky(clamp(i.UV - sqrt(part) * WIDE * way, 0.002, 0.998)) ? 1.0 - part : 0.0;
	}
	return vec4((NEAR * near + 2.0 * FAR * far) / float(TAPS));
}
]]
