// Colour helpers the temporal passes share.

float Luminance(vec3 colour) {
	return dot(colour, vec3(0.2126, 0.7152, 0.0722));
}

// Bright samples are weighed down before they are averaged, so one of them does
// not flicker through every pixel it touches. Its inverse gives light back.
vec3 Compress(vec3 colour) {
	colour = min(max(colour, vec3(0.0)), vec3(65000.0));
	return colour / (1.0 + max(colour.r, max(colour.g, colour.b)));
}

vec3 Expand(vec3 colour) {
	colour = clamp(colour, vec3(0.0), vec3(1.0));
	return colour / max(1.0 - max(colour.r, max(colour.g, colour.b)), 1.0 / 65000.0);
}

vec3 ToYCoCg(vec3 colour) {
	return vec3(
		dot(colour, vec3(0.25, 0.5, 0.25)),
		dot(colour, vec3(0.5, 0.0, -0.5)),
		dot(colour, vec3(-0.25, 0.5, -0.25))
	);
}

vec3 FromYCoCg(vec3 colour) {
	float base = colour.x - colour.z;
	return vec3(base + colour.y, colour.x + colour.z, base - colour.y);
}

// Pulls a colour to the box around `centre` along the line between them.
vec3 ClipToBox(vec3 colour, vec3 centre, vec3 extent) {
	vec3 offset = colour - centre;
	vec3 ratio = abs(offset) / max(extent, vec3(1e-4));
	float past = max(ratio.x, max(ratio.y, ratio.z));
	return past > 1.0 ? centre + offset / past : colour;
}
