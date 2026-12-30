--!strict
-- How every kind of fish is painted, for the fragment shader. One shader paints them all, so that they cost one
-- pipeline; a point says which kind it is.

local Look = require(script.Parent.Parent.ReefKit.Look)

local Paint = {}

Paint.Surface = [[
#pragma texture lines
#include "engine/look"

// A bar with soft edges round `middle`, `wide` to each side.
float Bar(float at, float middle, float wide, float soft) { return 1.0 - smoothstep(wide - soft, wide + soft, abs(at - middle)); }

struct Coat { vec3 Colour; float Metal; float Rough; float Clear; float Scale; };

Coat Painted(int kind, float t, float y, float h, int part, float s, float out_, float seed, vec3 p, float wet) {
	Coat c;
	c.Colour = vec3(0.5); c.Metal = 0.0; c.Rough = 0.38; c.Clear = part == 0 ? 0.0 : 0.6; c.Scale = 44.0;
	bool fin = part != 0;
	// How far up it is, on the body and on the fins that go on from it.
	float up = part == 1 ? 1.0 : part == 2 || part == 5 ? -1.0 : part == 3 ? clamp(y * 9.0, -1.0, 1.0) : h;
	if (kind == ANTHIAS) {
		bool male = seed > 0.8;
		vec3 back = male ? vec3(0.62, 0.05, 0.30) : vec3(1.0, 0.20, 0.012);
		vec3 low = male ? vec3(0.95, 0.24, 0.36) : vec3(1.0, 0.42, 0.13);
		c.Colour = mix(low, back, smoothstep(-0.7, 0.5, up));
		// The yellow speck on every scale, and the violet line from the eye to the fin.
		c.Colour = mix(c.Colour, vec3(1.0, 0.55, 0.05), fin ? 0.0 : 0.3 * smoothstep(0.2, 0.9, wet));
		c.Colour = mix(c.Colour, vec3(0.75, 0.22, 0.62), fin ? 0.0 : Bar(y, 0.02 - (t - 0.12) * 0.32, 0.008, 0.005) * step(0.12, t) * step(t, 0.27));
		if (part == 1) c.Colour = mix(c.Colour, male ? vec3(0.85, 0.12, 0.5) : vec3(1.0, 0.45, 0.05), out_);
		if (part == 3) c.Colour = mix(c.Colour, male ? vec3(0.9, 0.3, 0.6) : vec3(1.0, 0.42, 0.10), smoothstep(0.2, 0.7, out_));
		if (part == 3) c.Colour = mix(c.Colour, vec3(0.42, 0.2, 0.9), smoothstep(0.86, 1.0, abs(s * 2.0 - 1.0)));
		if (part == 4 && male) c.Colour = mix(vec3(0.95, 0.35, 0.3), vec3(0.7, 0.0, 0.08), Bar(out_, 0.75, 0.2, 0.08));
	} else if (kind == CHROMIS) {
		c.Colour = mix(vec3(0.50, 0.86, 0.78), vec3(0.05, 0.56, 0.55), smoothstep(-0.6, 0.8, up));
		c.Colour = mix(c.Colour, vec3(0.08, 0.40, 0.95), (fin ? 0.25 : 0.55) * smoothstep(0.35, 0.8, wet));
		c.Metal = 0.15; c.Rough = 0.26; c.Scale = 30.0;
	} else if (kind == FUSILIER) {
		c.Colour = mix(vec3(0.62, 0.80, 0.98), vec3(0.012, 0.17, 0.80), smoothstep(-0.75, 0.15, up));
		// Yellow from the nape to the whole tail, along a slant.
		float slant = y - (0.115 - (t - 0.2) * 0.31);
		float gold = smoothstep(-0.008, 0.012, slant) * smoothstep(0.18, 0.26, t);
		gold = max(gold, part == 3 ? 1.0 : 0.0);
		if (part == 1) gold = 1.0;
		if (part == 2 || part == 4 || part == 5) { gold = 0.0; c.Colour = vec3(0.75, 0.85, 0.95); }
		c.Colour = mix(c.Colour, vec3(1.0, 0.58, 0.008), gold);
		c.Metal = 0.25; c.Rough = 0.27;
	} else if (kind == SERGEANT) {
		c.Colour = mix(vec3(0.80, 0.86, 0.84), vec3(0.42, 0.56, 0.56), smoothstep(-0.2, 0.8, up));
		c.Colour = mix(c.Colour, vec3(1.0, 0.74, 0.02), smoothstep(0.35, 0.72, up) * smoothstep(0.16, 0.3, t) * smoothstep(0.76, 0.62, t));
		float bars = max(max(Bar(t, 0.275, 0.024, 0.006), Bar(t, 0.395, 0.026, 0.006)), max(Bar(t, 0.515, 0.026, 0.006), Bar(t, 0.63, 0.022, 0.006)));
		bars = max(bars, Bar(t, 0.735, 0.014, 0.006));
		if (part == 1) bars *= smoothstep(0.9, 0.2, out_);
		if (part >= 3) { bars = 0.0; c.Colour = vec3(0.45, 0.55, 0.55); }
		c.Colour = mix(c.Colour, vec3(0.008, 0.012, 0.02), bars);
		c.Metal = 0.25; c.Rough = 0.3; c.Scale = 32.0;
	} else if (kind == BUTTERFLY) {
		c.Colour = vec3(1.0, 0.60, 0.008);
		float thin = Bar(fract(t * 21.0 + y * 0.8), 0.5, 0.11, 0.07) * smoothstep(0.24, 0.32, t);
		c.Colour = mix(c.Colour, vec3(0.62, 0.17, 0.0), fin ? 0.0 : thin * 0.8);
		// A grey blue cheek behind the eye.
		float cheek = 1.0 - smoothstep(0.75, 1.0, length((vec2(t, y) - vec2(0.2, 0.03)) / vec2(0.07, 0.085)));
		c.Colour = mix(c.Colour, vec3(0.06, 0.10, 0.17), cheek);
		if (part == 1 || part == 2) c.Colour = mix(c.Colour, vec3(0.05, 0.03, 0.0), Bar(out_, 0.93, 0.035, 0.02));
		c.Scale = 36.0;
	} else if (kind == THREADFIN) {
		c.Colour = vec3(0.86, 0.87, 0.84);
		// Lines that rise to the back in front, and others that fall from them behind.
		float seam = t - (0.42 + y * 0.45);
		float one = Bar(fract((t * 0.8 + y) * 19.0), 0.5, 0.13, 0.07), two = Bar(fract((t * 0.8 - y) * 19.0), 0.5, 0.13, 0.07);
		float line = (seam < 0.0 ? one : two) * smoothstep(0.24, 0.3, t);
		c.Colour = mix(c.Colour, vec3(0.13, 0.12, 0.13), fin ? 0.0 : line * 0.75);
		float gold = smoothstep(0.6, 0.72, t + 0.12 * abs(y) + (part == 1 ? 0.06 : 0.0));
		c.Colour = mix(c.Colour, vec3(1.0, 0.60, 0.01), max(gold, part == 2 ? 0.8 : 0.0));
		c.Colour = mix(c.Colour, vec3(0.01), Bar(t, 0.142 + max(y - 0.1, 0.0) * 0.25, 0.028, 0.006) * step(0.0, y + 0.13) * (fin ? 0.0 : 1.0));
		if (part == 1) c.Colour = mix(c.Colour, vec3(0.01), 1.0 - smoothstep(0.6, 0.9, length((vec2(s, out_) - vec2(0.8, 0.72)) / vec2(0.09, 0.22))));
		c.Scale = 36.0;
	} else if (kind == BANNER) {
		c.Colour = vec3(0.90, 0.91, 0.90);
		float black = Bar(t - y * 0.16, 0.30, 0.062, 0.006);
		float behind = Bar(t + y * 0.42, 0.665, 0.085, 0.006);
		if (part == 1) { black = Bar(s, 0.0, 0.10, 0.02) * smoothstep(0.5, 0.2, out_); behind = 0.0; c.Colour = mix(c.Colour, vec3(1.0, 0.66, 0.02), smoothstep(0.42, 0.55, s)); }
		if (part == 2) { black = 0.0; behind = smoothstep(0.75, 0.3, s + out_ * 0.2); }
		if (part == 3) { black = 0.0; behind = 0.0; c.Colour = vec3(1.0, 0.66, 0.02); }
		if (part == 4) { black = 0.0; behind = 0.0; c.Colour = vec3(1.0, 0.8, 0.3); }
		if (part == 5) { black = 1.0; }
		c.Colour = mix(c.Colour, vec3(0.008, 0.009, 0.013), max(black, behind));
		c.Colour = mix(c.Colour, vec3(0.02), part == 0 ? smoothstep(0.05, 0.02, t) + Bar(t, 0.145, 0.026, 0.006) * step(0.045, y) : 0.0);
		c.Scale = 38.0; c.Clear *= 0.5;
	} else if (kind == TANG) {
		c.Colour = mix(vec3(0.02, 0.17, 0.92), vec3(0.008, 0.055, 0.62), smoothstep(-0.5, 0.9, up));
		// The black palette: a sweep from the eye along the back to the tail, with a window of blue in it.
		float sweep = smoothstep(0.008, -0.008, abs(y - (0.115 - 0.13 * (t - 0.2))) - 0.062 * smoothstep(0.08, 0.3, t) - 0.01);
		float window = 1.0 - smoothstep(0.85, 1.0, length((vec2(t, y) - vec2(0.42, 0.075)) / vec2(0.13, 0.036)));
		float black = sweep * (1.0 - window) * step(0.1, t);
		float gold = smoothstep(0.012, -0.004, abs(y) - (t - 0.70) * 0.6) * step(0.7, t);
		if (part == 1 || part == 2) black = smoothstep(0.72, 0.9, out_);
		if (part == 3) { black = smoothstep(0.84, 0.92, abs(s * 2.0 - 1.0)); gold = 1.0; }
		if (part == 4) { black = 0.0; gold = smoothstep(0.55, 0.8, out_); }
		c.Colour = mix(mix(c.Colour, vec3(1.0, 0.68, 0.01), gold), vec3(0.006, 0.008, 0.02), black);
		c.Scale = 70.0; c.Rough = 0.42; c.Clear *= 0.6;
	} else if (kind == POWDER) {
		c.Colour = mix(vec3(0.30, 0.58, 0.95), vec3(0.09, 0.34, 0.86), smoothstep(-0.6, 0.7, up));
		float face = smoothstep(0.008, -0.008, t - 0.19 - 0.02 * h - 0.08 * max(0.0, 0.3 - abs(h)));
		c.Colour = mix(c.Colour, vec3(0.010, 0.012, 0.025), fin ? 0.0 : face);
		c.Colour = mix(c.Colour, vec3(0.92), fin ? 0.0 : smoothstep(0.02, 0.0, abs(t - 0.16 - (y + 0.10) * 0.5) - 0.022) * step(y, -0.045));
		if (part == 1) c.Colour = mix(vec3(1.0, 0.72, 0.01), vec3(0.95), smoothstep(0.88, 0.96, out_));
		if (part == 0 && t > 0.75) c.Colour = mix(c.Colour, vec3(1.0, 0.72, 0.01), smoothstep(0.75, 0.78, t));
		if (part == 2 || part == 5) c.Colour = vec3(0.88, 0.92, 0.95);
		if (part == 3) c.Colour = mix(vec3(0.92), vec3(0.01), max(Bar(out_, 0.82, 0.05, 0.02), smoothstep(0.85, 0.95, abs(s * 2.0 - 1.0))));
		if (part == 4) c.Colour = vec3(1.0, 0.78, 0.2);
		c.Scale = 70.0; c.Rough = 0.42;
	} else if (kind == PARROT) {
		// Big green scales edged with pink, a face with pink ribbons and a bright beak.
		vec3 green = mix(vec3(0.02, 0.44, 0.34), vec3(0.01, 0.33, 0.45), smoothstep(-0.5, 0.8, up));
		c.Colour = mix(green, vec3(0.80, 0.23, 0.32), smoothstep(0.62, 0.95, 1.0 - wet) * smoothstep(0.24, 0.34, t) * 0.85);
		c.Colour = mix(c.Colour, vec3(0.75, 0.55, 0.10), fin ? 0.0 : 0.55 * smoothstep(0.17, 0.0, length(vec2(t - 0.42, y + 0.02) * vec2(0.8, 1.6))));
		float face = smoothstep(0.27, 0.23, t);
		float ribbon = max(Bar(y - 0.055 - (t - 0.13) * 0.25, 0.022, 0.007, 0.004), Bar(y - 0.055 + (t - 0.13) * 0.35, -0.026, 0.007, 0.004));
		ribbon = max(ribbon, Bar(y + 0.045 + t * 0.12, 0.0, 0.010, 0.004));
		c.Colour = mix(c.Colour, mix(vec3(0.02, 0.42, 0.42), vec3(0.95, 0.30, 0.36), ribbon), fin ? 0.0 : face);
		c.Colour = mix(c.Colour, vec3(0.62, 0.85, 0.72), fin ? 0.0 : smoothstep(0.042, 0.034, t));
		if (part == 1 || part == 2) c.Colour = mix(vec3(0.95, 0.30, 0.42), vec3(0.01, 0.38, 0.62), max(smoothstep(0.75, 0.88, out_), smoothstep(0.2, 0.05, out_)));
		if (part == 3) c.Colour = mix(vec3(0.02, 0.45, 0.50), vec3(0.95, 0.32, 0.40), Bar(abs(s * 2.0 - 1.0), 0.74, 0.09, 0.03));
		if (part == 4) c.Colour = mix(vec3(0.75, 0.2, 0.3), vec3(0.02, 0.4, 0.6), smoothstep(0.3, 0.1, s));
		c.Scale = 19.0; c.Rough = 0.33; c.Clear *= 0.7;
	} else if (kind == NAPOLEON) {
		vec4 maze = texture(lines, vec2(t * 3.2, y * 4.2) + 0.13);
		vec3 deep = mix(vec3(0.06, 0.26, 0.17), vec3(0.015, 0.115, 0.17), smoothstep(-0.6, 0.6, up));
		// A dark stroke stands on every scale of the body, and yellow lines wind over the face.
		c.Colour = mix(vec3(0.16, 0.40, 0.22), deep, 0.35 + 0.65 * smoothstep(0.2, 0.75, wet));
		float face = smoothstep(0.31, 0.22, t);
		c.Colour = mix(c.Colour, mix(vec3(0.012, 0.21, 0.26), vec3(0.42, 0.46, 0.10), smoothstep(0.55, 0.72, maze.b)), fin ? 0.0 : face);
		c.Colour = mix(c.Colour, vec3(0.01), fin ? 0.0 : max(Bar(y - 0.075 + (t - 0.13) * 0.30, 0.004, 0.0032, 0.002), Bar(y - 0.075 + (t - 0.13) * 0.30, -0.010, 0.0032, 0.002)) * step(0.155, t) * step(t, 0.25));
		c.Colour = mix(c.Colour, vec3(0.30, 0.42, 0.34), fin ? 0.0 : smoothstep(0.05, 0.03, t) * 0.7);
		if (fin) c.Colour = mix(vec3(0.05, 0.26, 0.20), vec3(0.32, 0.42, 0.06), smoothstep(0.55, 0.75, fract(s * 13.0 + out_ * 1.5)) * 0.6);
		if (part == 3) c.Colour = mix(c.Colour, vec3(0.60, 0.62, 0.08), smoothstep(0.88, 0.97, out_));
		c.Scale = 21.0; c.Rough = 0.42; c.Clear *= 0.25;
	} else if (kind == GROUPER) {
		vec4 dots = texture(lines, vec2(t, y) * 2.6 + vec2(0.0, 0.37));
		c.Colour = mix(vec3(0.95, 0.12, 0.03), vec3(0.55, 0.022, 0.012), smoothstep(-0.8, 0.8, up));
		c.Colour *= 0.8 + 0.4 * LookNoise(vec3(t * 9.0, y * 9.0, seed * 7.0));
		float ring = smoothstep(0.25, 0.45, dots.a), dot_ = smoothstep(0.55, 0.75, dots.a);
		c.Colour = mix(mix(c.Colour, vec3(0.05, 0.008, 0.05), ring * 0.8), vec3(0.12, 0.50, 0.98), dot_);
		if (part == 3 || part == 1 || part == 2) c.Colour = mix(c.Colour, vec3(0.08, 0.10, 0.45), smoothstep(0.88, 0.97, out_));
		c.Scale = 60.0; c.Rough = 0.5; c.Clear *= 0.3;
	} else if (kind == JACK) {
		c.Colour = mix(vec3(0.94, 0.96, 0.95), vec3(0.14, 0.22, 0.25), smoothstep(0.0, 0.9, up));
		c.Metal = 0.9; c.Rough = 0.27; c.Scale = 90.0;
		// Dark scutes along the root of the tail, and the white tip on the back.
		c.Colour = mix(c.Colour, vec3(0.06, 0.07, 0.08), fin ? 0.0 : Bar(y, 0.0, 0.007, 0.003) * smoothstep(0.52, 0.6, t));
		c.Colour = mix(c.Colour, vec3(0.03), fin ? 0.0 : Bar(t, 0.235, 0.008, 0.004) * Bar(y, 0.045, 0.012, 0.005));
		if (fin) { c.Colour = part == 3 ? vec3(0.20, 0.23, 0.20) : vec3(0.32, 0.37, 0.38); c.Metal = 0.1; }
		if (part == 1) c.Colour = mix(c.Colour, vec3(0.9), smoothstep(0.8, 0.95, out_) * step(s, 0.2));
	} else if (kind == SWEEPER) {
		// One sees into it: a silver belly in front, and a copper glass behind with the backbone in it.
		c.Colour = mix(vec3(1.0, 0.64, 0.42), vec3(0.72, 0.36, 0.20), smoothstep(-0.2, 0.9, up));
		c.Colour = mix(c.Colour, vec3(0.92, 0.80, 0.66), fin ? 0.0 : smoothstep(0.42, 0.30, t) * smoothstep(0.5, -0.1, h));
		c.Colour = mix(c.Colour, vec3(0.30, 0.08, 0.04), fin ? 0.0 : 0.6 * Bar(y, 0.012, 0.006, 0.004) * smoothstep(0.3, 0.4, t));
		c.Metal = fin ? 0.25 : mix(0.45, 0.85, smoothstep(0.5, 0.3, t)); c.Rough = 0.16; c.Clear = fin ? 1.0 : 0.35 + 0.5 * smoothstep(0.3, 0.6, t);
	} else if (kind == SNAPPER) {
		c.Colour = mix(vec3(0.90, 0.88, 0.78), vec3(1.0, 0.56, 0.012), smoothstep(-0.75, -0.15, up));
		// Four lines from the head to the tail, that follow the back.
		float lane = h * 4.1 + 0.55 + 0.35 * t;
		float blue = Bar(fract(lane), 0.5, 0.17, 0.05) * step(0.0, lane) * step(lane, 4.0) * smoothstep(0.80, 0.72, t) * smoothstep(0.04, 0.10, t);
		c.Colour = mix(c.Colour, vec3(0.16, 0.45, 0.95), fin ? 0.0 : blue);
		if (fin) c.Colour = vec3(1.0, 0.58, 0.02);
		c.Rough = 0.33; c.Metal = 0.1;
	} else if (kind == SILVERSIDE) {
		c.Colour = mix(vec3(0.92, 0.95, 0.97), vec3(0.22, 0.36, 0.34), smoothstep(0.25, 0.8, up));
		c.Colour = mix(c.Colour, vec3(0.75, 0.95, 1.0), fin ? 0.0 : Bar(h, 0.25, 0.12, 0.05));
		c.Metal = 0.95; c.Rough = 0.2;
	} else if (kind == CLOWN) {
		vec3 orange = mix(vec3(1.0, 0.24, 0.012), vec3(0.86, 0.085, 0.002), smoothstep(-0.7, 0.9, up));
		c.Colour = mix(orange, vec3(1.0, 0.36, 0.02), smoothstep(0.12, 0.0, t) * 0.7);
		// Three white bars, the middle one with a bow towards the head, each with a black edge.
		float d1 = abs(t - (0.215 + 0.35 * y * y + 0.02 * y)) - 0.031;
		float d2 = abs(t - (0.475 - 0.055 * exp(-y * y * 900.0) + 0.1 * abs(y))) - (0.036 + 0.018 * exp(-y * y * 900.0));
		float d3 = abs(t - 0.745) - 0.018;
		float d = part == 0 ? min(d1, min(d2, d3)) : part == 1 || part == 2 ? abs(t - 0.49 - 0.1 * abs(y)) - 0.03 : 1.0;
		c.Colour = mix(c.Colour, vec3(0.008, 0.007, 0.01), smoothstep(0.013, 0.008, d));
		c.Colour = mix(c.Colour, vec3(0.88, 0.90, 0.92), smoothstep(0.003, -0.003, d));
		if (fin) {
			float edge = smoothstep(0.80, 0.86, out_ + 0.03 * sin(s * 60.0));
			if (part == 3) edge = max(edge, smoothstep(0.88, 0.93, abs(s * 2.0 - 1.0)));
			c.Colour = mix(c.Colour, vec3(0.010, 0.008, 0.01), edge);
		}
		c.Scale = 40.0; c.Rough = 0.4; c.Clear *= 0.75;
	}
	return c;
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float t = i.Attributes[0].x, y = i.Attributes[0].y, h = i.Attributes[0].w;
	int part = int(i.Attributes[0].z + 0.001), kind = int(i.Attributes[1].x + 0.5);
	float s = (i.Attributes[0].z - float(part)) / 0.9, out_ = clamp(h, 0.0, 1.0), seed = i.Attributes[1].y;
	vec3 ahead = normalize(i.Attributes[2].xyz), up = normalize(i.Attributes[3].xyz), n = normalize(i.Normal);
	vec4 mark = MARKS[kind];
	bool fin = part != 0;
	float many = kind == PARROT ? 19.0 : kind == NAPOLEON ? 21.0 : kind == ANTHIAS || kind == CHROMIS ? 34.0 : kind == TANG || kind == POWDER || kind == GROUPER ? 60.0 : 42.0;
	// Scales lie in rows, each row half a scale further on, and each hides the foot of the next.
	vec2 grid = vec2(t, y * 1.25) * many;
	float fine = max(fwidth(grid.x), fwidth(grid.y));
	grid.x += 0.5 * mod(floor(grid.y), 2.0);
	vec2 cell = fract(grid) - vec2(0.05, 0.5);
	float round_ = length(cell * vec2(0.95, 1.25));
	float seen = fin ? 0.0 : smoothstep(0.55, 0.2, fine) * smoothstep(mark.w - 0.04, mark.w + 0.02, t);
	float wet = mix(0.5, 1.0 - smoothstep(0.45, 0.78, round_), seen);
	Coat c = Painted(kind, t, y, h, part, s, out_, seed, i.WorldPosition, wet);
	vec3 colour = c.Colour * mix(1.0, 0.72 + 0.4 * wet, seen);
	vec3 bump = vec3(0.0);
	if (!fin) {
		bump = (ahead * -cell.x * 0.35 + up * cell.y * 0.5) * seen * smoothstep(0.8, 0.4, round_) * (kind == PARROT || kind == NAPOLEON ? 0.7 : 0.35);
		// The edge of the gill cover, and the mouth.
		float gill = t - (mark.w - 0.055 * h * h);
		float lid = smoothstep(0.012, 0.0, abs(gill)) * smoothstep(0.75, 0.4, abs(h));
		colour *= 1.0 - 0.45 * lid;
		bump += ahead * -0.35 * smoothstep(0.018, 0.0, abs(gill + 0.008)) * smoothstep(0.8, 0.4, abs(h));
		float mouth = Bar(y + 0.006 + t * 0.22, 0.0, 0.0035, 0.002) * smoothstep(0.052, 0.036, t);
		colour *= 1.0 - 0.8 * mouth;
		// Back dark and belly pale, so that light from above leaves it flat. Real fish are painted so.
		colour *= mix(1.12, 0.78, smoothstep(-0.6, 0.9, h));
	} else {
		// Rays, that fork further out.
		float rays = part == 3 ? 16.0 : part == 4 ? 12.0 : part == 5 ? 5.0 : 18.0;
		float at = s * rays, blur = fwidth(at);
		float ray = abs(fract(at) - 0.5) * 2.0;
		ray = mix(ray, abs(fract(at * 2.0) - 0.5) * 2.0, smoothstep(0.45, 0.8, out_));
		ray = mix(ray, 0.5, smoothstep(0.3, 0.8, blur));
		colour *= 0.72 + 0.5 * ray;
		c.Clear *= mix(0.55, 1.2, ray);
	}
	// The eye: a ring of iris round a black pupil, with a bulge that catches the light.
	vec2 eye = (vec2(t, y) - mark.xy) / mark.z;
	float far = fin ? 9.0 : length(eye);
	float ball = 1.0 - smoothstep(0.92, 1.05, far);
	if (far < 1.3) {
		vec3 iris = kind == JACK ? vec3(0.62, 0.60, 0.46) : kind == SWEEPER ? vec3(0.50, 0.40, 0.32) : kind == GROUPER ? vec3(0.8, 0.16, 0.03)
			: kind == NAPOLEON || kind == PARROT ? vec3(0.75, 0.33, 0.06) : kind == ANTHIAS ? vec3(0.35, 0.16, 0.55) : kind == CLOWN ? vec3(0.80, 0.24, 0.03)
			: kind == CHROMIS ? vec3(0.12, 0.40, 0.42) : mix(c.Colour, vec3(0.5, 0.47, 0.36), 0.4);
		float pupil = kind == SWEEPER || kind == JACK ? 0.70 : 0.64;
		// The iris is dark but for a thin bright ring right round the pupil.
		vec3 whole = iris * mix(0.30, 1.0, smoothstep(pupil + 0.18, pupil + 0.02, far));
		whole = mix(whole, vec3(0.003), 1.0 - smoothstep(pupil - 0.05, pupil + 0.05, far));
		whole *= 1.0 - 0.6 * smoothstep(0.85, 1.0, far);
		colour = mix(colour, whole, ball);
		bump = mix(bump, (-ahead * eye.x + up * eye.y) * 0.75, ball);
	}
	o.Normal = normalize(n + bump);
	float edge = pow(1.0 - clamp(dot(o.Normal, i.View), 0.0, 1.0), 3.0);
	// Light goes into thin skin on one side and comes out on the other.
	float clear = c.Clear * (1.0 - ball);
	vec3 through = colour * (lighting.OutdoorAmbient.rgb * 0.30 + lighting.Direct.rgb * 0.16 * (0.4 + 0.6 * abs(dot(n, normalize(lighting.Direction.xyz)))));
	// And the water behind is seen through it, bright above and deep blue below.
	vec3 behind = mix(vec3(0.012, 0.16, 0.40), vec3(0.12, 0.58, 0.78), smoothstep(-0.15, 0.75, -i.View.y));
	through += behind * mix(vec3(1.0), colour, 0.4) * (kind == SWEEPER ? 0.5 : 0.3);
	// The water's pass takes glow away in the shade of rock and keeps what the albedo can give back, so part of the
	// blue is painted on.
	o.Albedo = mix(colour, vec3(0.42, 0.80, 0.98) * mix(vec3(1.0), colour, 0.35), clear * (kind == SWEEPER ? 0.75 : 0.3));
	// Bright sand and the water itself throw light back up from below.
	vec3 fill = colour * lighting.OutdoorAmbient.rgb * vec3(0.75, 1.0, 1.0) * (0.22 + 0.30 * clamp(0.6 - n.y, 0.0, 1.0));
	o.Emissive = through * clear + fill * (1.0 - ball) + colour * edge * 0.05;
	// Silver is a mirror of the sea: bright from above, blue from the side, green from the sand. So a fish that leans
	// flashes, and one that does not is hard to see.
	float mirror = c.Metal * (1.0 - ball) * (fin ? 0.3 : smoothstep(0.95, 0.2, h));
	float high = reflect(-i.View, o.Normal).y;
	vec3 sea = mix(vec3(0.02, 0.17, 0.36), vec3(1.3, 1.9, 1.9), smoothstep(0.02, 0.8, high + 0.12 * (seed - 0.5)));
	sea = mix(sea, vec3(0.26, 0.50, 0.50), smoothstep(0.0, -0.7, high));
	o.Albedo *= 1.0 - 0.65 * mirror;
	o.Emissive = o.Emissive * (1.0 - 0.5 * mirror) + sea * colour * lighting.OutdoorAmbient.rgb * mirror * 1.1;
	o.Metalness = 0.0;
	float light = i.Attributes[2].w * (0.82 + 0.3 * fract(seed * 17.0));
	// Seen from below, a fish stands before the bright window in the surface and is a dark shape.
	light *= mix(1.0, 0.38, smoothstep(0.32, 0.62, -i.View.y));
	o.Albedo *= light;
	o.Emissive *= light;
	o.Roughness = mix(c.Rough, 0.06, ball);
	o.Specular = mix(fin ? 0.4 : 0.7, 1.0, ball);
	o.Occlusion = fin ? 1.0 : mix(0.75, 1.0, smoothstep(-1.0, -0.2, h));
}
]]

local ADDED = [[
vec3 glows = vec3(0.0);
void Added(inout Coat c, int row, float t, float y, float h, float up, int part, float out_, float seed) {
	vec4 pattern = PATTERNS[row];
	bool fin = part != 0;
	vec3 stroke = STROKES[row];
	c.Colour = mix(mix(BELLIES[row], SIDES[row], smoothstep(-0.75, -0.2, up)), BACKS[row], smoothstep(0.25, 0.8, up));
	c.Colour *= 0.85 + 0.3 * seed;
	c.Metal = fin ? 0.0 : pattern.w * smoothstep(0.75, 0.2, up);
	c.Rough = mix(0.42, 0.22, pattern.w);
	float mark = 0.0, wobble = LookNoise(vec3(t * 9.0, y * 14.0, seed * 30.0));
	if (pattern.x < 0.5) mark = 0.0;
	else if (pattern.x < 1.5) mark = smoothstep(0.35, 0.6, abs(fract(t * pattern.y + 0.12 * wobble) - 0.5) * 2.0) * smoothstep(-0.9, -0.2, up) * step(0.2, t);
	else if (pattern.x < 2.5) {
		vec2 at = vec2(t, y * 1.1) * pattern.y;
		at.x += 0.5 * mod(floor(at.y), 2.0);
		vec2 off = vec2(LookNoise(vec3(floor(at), seed * 9.0)), LookNoise(vec3(floor(at.yx), seed * 9.0 + 4.0))) - 0.5;
		mark = smoothstep(0.36, 0.2, length(fract(at) - 0.5 + off * 0.5)) * smoothstep(-0.55, 0.1, up);
	} else if (pattern.x < 3.5) mark = fin ? 0.0 : smoothstep(0.03, 0.014, abs(y - 0.02 + 0.03 * t)) * smoothstep(0.08, 0.2, t);
	else if (pattern.x < 4.5) mark = smoothstep(0.1, 0.5, sin((t + 0.05 * sin(y * 60.0)) * pattern.y * 6.2831853)) * smoothstep(0.2, 0.5, up);
	else {
		vec2 at = vec2(t * pattern.y, (y + 0.045) * 16.0);
		mark = fin ? 0.0 : smoothstep(0.28, 0.1, length(vec2(fract(at.x) - 0.5, at.y))) + smoothstep(0.03, 0.01, length(vec2(t - 0.09, y + 0.02)));
		glows = stroke * mark * 1.6 * pattern.z;
	}
	c.Colour = mix(c.Colour, stroke, clamp(mark, 0.0, 1.0) * pattern.z);
	if (fin) c.Colour = mix(c.Colour, FINS[row], 0.35 + 0.6 * out_);
}

]]

-- The same on a ball, where up is that of the fish itself, which never leans far. Kinds that somebody added have no words of
-- their own in `Painted`: `Coats` has them as rows.
Paint.Round = Look.Changed(Paint.Surface, {
	{ "smoothstep(-0.15, 0.75, -i.View.y)", "smoothstep(-0.15, 0.75, -dot(i.View, i.Attributes[3].xyz))" },
	{ "clamp(0.6 - n.y, 0.0, 1.0)", "clamp(0.6 - dot(n, i.Attributes[3].xyz), 0.0, 1.0)" },
	{ "reflect(-i.View, o.Normal).y", "dot(reflect(-i.View, o.Normal), i.Attributes[3].xyz)" },
	{ "smoothstep(0.32, 0.62, -i.View.y)", "smoothstep(0.32, 0.62, -dot(i.View, i.Attributes[3].xyz))" },
	{ "	return c;", "	if (kind >= COATED) Added(c, kind - COATED, t, y, h, up, part, out_, seed);\n	return c;" },
	{ "Coat Painted(", ADDED .. "Coat Painted(" },
	{ "	o.Metalness = 0.0;", "	o.Metalness = 0.0;\n	o.Emissive += glows * (1.0 - ball);" },
	{ "vec3 behind = mix(vec3(0.012, 0.16, 0.40), vec3(0.12, 0.58, 0.78)", "vec3 behind = lighting.OutdoorAmbient.rgb * 4.0 * mix(vec3(0.012, 0.16, 0.40), vec3(0.12, 0.58, 0.78)" },
})

-- One row of `Paint.Coats`, by the number that `Species.Add` gave.
export type Coat = {
	Back: Color3,
	Side: Color3,
	Belly: Color3,
	Fin: Color3,
	Mark: Color3,
	-- "None", "Bars", "Spots", "Line" from head to tail, "Waves" on the back, or "Lights" that shine.
	Pattern: string,
	-- How many of them there are along the fish, how strong they are, and how much of a mirror its side is.
	Many: number,
	Strong: number,
	Metal: number,
}
local PATTERNS = { None = 0, Bars = 1, Spots = 2, Line = 3, Waves = 4, Lights = 5 }

-- The shader's words for the kinds that were added, of which `first` has the lowest number.
function Paint.Coats(first: number, coats: { Coat }): string
	local lists: { { string } } = { {}, {}, {}, {}, {}, {} }
	local function colour(c: Color3): string
		return string.format("vec3(%.4f, %.4f, %.4f)", c.R, c.G, c.B)
	end
	for _, coat in coats do
		for index, one in { coat.Back, coat.Side, coat.Belly, coat.Fin, coat.Mark } do
			table.insert(lists[index], colour(one))
		end
		table.insert(lists[6], string.format("vec4(%.1f, %.2f, %.2f, %.2f)", PATTERNS[coat.Pattern], coat.Many, coat.Strong, coat.Metal))
	end
	local text = `#define COATED {first}\n`
	for index, name in { "BACKS", "SIDES", "BELLIES", "FINS", "STROKES", "PATTERNS" } do
		local kind = if index == 6 then "vec4" else "vec3"
		text ..= `const {kind} {name}[{#coats}] = {kind}[{#coats}]({table.concat(lists[index], ", ")});\n`
	end
	return text
end
-- For a sea to which nobody added anything.
Paint.Plain = "#define COATED 1000\n"
	.. "const vec3 BACKS[1] = vec3[1](vec3(0.5)), SIDES[1] = vec3[1](vec3(0.5)), BELLIES[1] = vec3[1](vec3(0.5)), FINS[1] = vec3[1](vec3(0.5)), STROKES[1] = vec3[1](vec3(0.5));\n"
	.. "const vec4 PATTERNS[1] = vec4[1](vec4(0.0));\n"

return Paint
