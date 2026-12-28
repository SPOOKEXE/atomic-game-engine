--!strict
-- One shader for all solid things of the verge: stone, timber, paint, white stone, sign faces, cut wood.
--
-- Everything is worked out in the shader from the place on the thing, so there is no picture that could shimmer. Fine
-- grain fades out once it is smaller than a pixel.

local Skin = {}

-- What a vertex is made of, as the fourth number of its colour.
Skin.STONE, Skin.TIMBER, Skin.PAINT, Skin.WHITE, Skin.FACE, Skin.CUT, Skin.WIRE, Skin.BARK, Skin.CUSHION = 0, 1, 2, 3, 4, 5, 6, 7, 8
-- Wood is measured along and round itself, not by where it stands, so it looks the same upright, felled and in the air. Its
-- mesh coordinates are the metres from its middle line, and its picture the metres along it, plus so many for each piece.
Skin.PIECE = 32
-- What a sign face shows, as the fourth number of the second row.
Skin.CHEVRON, Skin.BEND, Skin.CAUTION = 0, 1, 2

local SOURCE = [==[
// Row 0: colour and what it is made of. Row 1: moss, open sky, roughness, picture. Row 2: place on the thing. Row 3: which one it is.
void Vertex(inout VertexInput v) {
	v.Attribute[2] = vec4(v.Local, 0.0);
	v.Attribute[3] = vec4(fract(v.Origin.xyz * vec3(0.137, 0.219, 0.173)) * 9.0, fract(v.Origin.x * 0.71 + v.Origin.z * 0.37));
}

// Smooth noise, 0 to 1.
float Noise(vec3 p) {
	vec3 cell = floor(p), f = p - cell;
	f = f * f * (3.0 - 2.0 * f);
	float corner[8];
	for (int k = 0; k < 8; ++k) {
		vec3 q = fract((cell + vec3(k & 1, (k >> 1) & 1, k >> 2)) * 0.1031);
		q += dot(q, q.zyx + 31.32);
		corner[k] = fract((q.x + q.y) * q.z);
	}
	vec4 low = mix(vec4(corner[0], corner[2], corner[4], corner[6]), vec4(corner[1], corner[3], corner[5], corner[7]), f.x);
	vec2 back = mix(low.xz, low.yw, f.y);
	return mix(back.x, back.y, f.z);
}

// Noise in octaves. Each fades out as its bumps become smaller than a pixel.
float Rough(vec3 p, float cell, float pixel, int octaves) {
	float sum = 0.0, size = 0.5;
	for (int k = 0; k < octaves; ++k) {
		float seen = smoothstep(0.7, 0.25, pixel / cell);
		if (seen <= 0.0) break;
		sum += (Noise(p / cell) - 0.5) * size * seen;
		cell *= 0.47;
		size *= 0.55;
		p = p.yzx + 1.7;
	}
	return sum;
}

float StoneHeight(vec3 p, float pixel) {
	float crack = abs(Noise(p * vec3(1.6, 3.4, 1.6)) - 0.5);
	return Rough(p, 0.32, pixel, 6) - 0.10 * smoothstep(0.045, 0.0, crack);
}

// Cushions a hand to half a stride wide, with bare bark or stone between them. With small noise alone a trunk is one smooth
// bright stripe from twenty metres on. `lies` is how far a place looks up, 1 for level.
void Moss(vec3 p, float lies, float mossy, float pixel, inout vec3 colour, inout float rough, out float moss) {
	float cushion = Noise(p * 2.7 + 5.0);
	float grown = lies * 0.55 + mossy - 1.12 + (cushion - 0.5) * 1.9 + (Noise(p * 7.0) - 0.5) * 0.9 + (Noise(p * 19.0) - 0.5) * 0.5;
	moss = smoothstep(0.0, 0.2, grown);
	float tuft = mix(0.5, Noise(p * 90.0), smoothstep(0.011, 0.003, pixel));
	vec3 green = mix(vec3(0.018, 0.022, 0.007), vec3(0.066, 0.068, 0.021), clamp(tuft * 0.6 + (Noise(p * 6.1 + 2.0) - 0.25) * 0.8, 0.0, 1.0));
	// Needles and dead moss lie in its hollows and at its rim.
	float litter = smoothstep(0.52, 0.72, Noise(p * 9.0 + 13.0) + 0.25 * smoothstep(0.35, 0.0, grown));
	green = mix(green, vec3(0.040, 0.027, 0.014) * (0.6 + 0.8 * tuft), litter * 0.8);
	colour = mix(colour, green, moss);
	rough = mix(rough, 0.92, moss);
}

// Noise drawn out along a piece of wood: `round_` and `length_` are how many bumps a metre has each way.
float Fibre(vec3 q, float round_, float length_) { return Noise(vec3(q.xy * round_, q.z * length_)); }

// Dead wood that has lain in the rain for years. `q` is the place in the wood, `lies` how far this side of it looked up while
// it lay, `torn` where it was hit, 0 to 1.
void Bark(vec3 q, float thick, float lies, float mossy, float torn, float pixel, inout vec3 colour, inout float rough) {
	float fine = smoothstep(0.012, 0.004, pixel), middling = smoothstep(0.03, 0.010, pixel);
	// Thin poles have smooth bark.
	float coarse = smoothstep(0.03, 0.15, thick);
	vec3 w = q + vec3((Noise(q * vec3(22.0, 22.0, 9.0)) - 0.5) * 0.016);
	// Long cracks that part and meet again, and short ones across that make plates of what stands between them.
	float crack = 1.0 - smoothstep(0.0, 0.11, abs(Fibre(w, mix(75.0, 48.0, coarse), 1.7) - 0.5));
	crack = max(crack, 0.8 - smoothstep(0.0, 0.10, abs(Fibre(w + 11.0, 58.0, 3.1) - 0.52)));
	float small = 1.0 - smoothstep(0.0, 0.13, abs(Fibre(w + 7.0, 26.0, 24.0) - 0.5));
	float grain = mix(0.5, Fibre(q, 150.0, 22.0), fine);
	float worn = Fibre(q + 3.0, 5.0, 0.9);
	// Wide furrows, for a log across the road where the cracks are finer than a pixel.
	float furrow = smoothstep(0.42, 0.68, Fibre(w + 17.0, 21.0, 0.8) * 0.65 + Fibre(w + 27.0, 33.0, 2.2) * 0.35) * smoothstep(0.07, 0.03, pixel);
	colour = mix(colour, vec3(dot(colour, vec3(0.3, 0.5, 0.2))) * vec3(1.06, 1.0, 0.92), 0.5) * (0.30 + 0.5 * worn) * (0.62 + 0.76 * grain) * (1.0 - 0.6 * furrow * coarse);
	// Where they fade out, the shade they give stays, or the log would turn pale with distance.
	colour *= (1.0 - 0.78 * mix(0.35, crack, middling) * (0.4 + 0.6 * coarse)) * (1.0 - 0.45 * mix(0.3, small, fine) * coarse);
	rough = 0.6 + 0.15 * grain;
	// Here and there it has come off, in strips along the grain, and the wood below has gone grey.
	float loose = Fibre(q + 21.0, 10.0, 1.3) + (Fibre(w, 52.0, 3.5) - 0.5) * 0.40 + (grain - 0.5) * 0.10;
	float off = smoothstep(0.80, 0.86, loose);
	float strand = mix(0.5, Fibre(q + 2.0, 170.0, 4.0), fine);
	colour *= 1.0 - 0.45 * smoothstep(0.72, 0.80, loose) * (1.0 - off);
	colour = mix(colour, vec3(0.046, 0.040, 0.032) * (0.45 + 1.0 * strand), off * 0.9);
	// What lay on the ground is dark with water and earth.
	float low = smoothstep(0.0, 0.8, -lies + (Noise(q * 6.0) - 0.5) * 0.8);
	colour = mix(colour, vec3(0.014, 0.011, 0.008) * (0.7 + 0.6 * grain), low * 0.62);
	rough = mix(rough, 0.36, low * 0.8);
	// A thin green film on the other side, thickest in the cracks.
	float film = smoothstep(-0.15, 1.1, lies + (Fibre(q + 9.0, 5.0, 1.6) - 0.5) * 1.5) * min(mossy, 0.9);
	film *= mix(0.62, 0.3 + 0.75 * Noise(q * 60.0) + 0.3 * crack, fine) * (1.0 - 0.6 * off);
	colour = mix(colour, vec3(0.033, 0.034, 0.015) * (0.65 + 0.7 * grain) * (1.0 - 0.35 * furrow), clamp(film, 0.0, 0.8));
	rough = mix(rough, 0.88, film);
	// The hit has torn strips of it off the pale wood.
	float bared = step(0.001, torn) * smoothstep(0.0, 0.22, torn * 0.62 + (Fibre(q + 33.0, 24.0, 0.9) - 0.5) * 1.1 + (Fibre(w, 60.0, 2.6) - 0.5) * 0.6 - 0.60);
	// Shreds of bark still hang over it, and it is wet.
	bared *= 0.45 + 0.55 * smoothstep(0.35, 0.6, Fibre(q + 41.0, 44.0, 1.4));
	colour = mix(colour, vec3(0.150, 0.098, 0.056) * (0.6 + 0.7 * strand), bared);
	rough = mix(rough, 0.55, bared);
}

// The sawn end of a log. `at` is 1 at its rim, `old` 1 for one that was sawn years ago.
void Sawn(vec2 at, float own, float old, float pixel, inout vec3 colour, inout float rough) {
	float out_ = length(at), near = smoothstep(0.02, 0.006, pixel);
	vec3 q = vec3(at * 1.6, own);
	// Rings of uneven width that are not quite round.
	float ringed = out_ + (Noise(q * 1.4) - 0.5) * 0.16;
	float ring = mix(0.5, Noise(vec3(ringed * 24.0, own, 2.0)) * 0.6 + Noise(vec3(ringed * 52.0, own, 5.0)) * 0.4, near);
	colour *= 0.55 + 0.85 * ring;
	colour = mix(colour, vec3(0.056, 0.048, 0.037) * (0.4 + 1.1 * ring), old * 0.92);
	// It has dried and split from the middle outward.
	float split = 0.0;
	for (int k = 0; k < 7; ++k) {
		float turn = own * 2.4 + float(k) * 2.4 + (Noise(q * 2.0 + float(k)) - 0.5) * 0.35;
		vec2 way = vec2(cos(turn), sin(turn));
		// One runs from the heart to the bark, the others are short and most of them do not reach the heart.
		float far = dot(at, way), luck = fract(own * 0.71 + float(k) * 0.414);
		float from = k == 0 ? -0.08 : 0.12 + 0.5 * luck, to = k == 0 ? 1.0 : from + 0.18 + 0.3 * fract(luck * 7.3);
		float wide = (k == 0 ? 0.040 : 0.017) * smoothstep(from - 0.05, to, far) + 0.004;
		split = max(split, smoothstep(wide, wide * 0.4, abs(at.x * way.y - at.y * way.x)) * smoothstep(from, from + 0.06, far) * smoothstep(to, to - 0.10, far));
	}
	colour *= 1.0 - 0.8 * split * mix(0.35, 1.0, old) * near;
	// Damp has crept in from the bark, most of it from below.
	float damp = smoothstep(0.35, 1.0, out_ * 0.7 + 0.35 * at.y + (Noise(q * 3.0) - 0.5) * 0.7) * old;
	colour = mix(colour, vec3(0.026, 0.024, 0.016), damp * 0.7);
	colour = mix(colour, vec3(0.022, 0.017, 0.012), smoothstep(0.88, 0.94, out_ + (Noise(q * 5.0) - 0.5) * 0.05));
	rough = mix(0.6, 0.5, damp);
}

float Edge(float inside, float wide) { return clamp(inside / max(wide, 1e-4) + 0.5, 0.0, 1.0); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 colour = i.Attributes[0].rgb;
	float made = floor(i.Attributes[0].w + 0.5);
	float mossy = i.Attributes[1].x;
	// A part that has broken loose brings its grain along as its colour (`Breaks.Grain`), or it would swim as the part flies.
	bool stands = i.Tint.r + i.Tint.g + i.Tint.b > 2.99;
	bool stone = made == 0.0 || made == 3.0;
	vec3 ownGrain = i.Attributes[3].xyz;
	float hit = 0.0;
	if (stone) {
		if (!stands) ownGrain = i.Tint.rgb * 17.0 - 4.0;
	} else {
		// In whole steps, so that the colour holds them without loss.
		vec2 step_ = stands ? floor(ownGrain.xy * 32.0 / 9.0) : floor((i.Tint.rg * 255.0 - 8.0) / 7.0 + 0.5);
		ownGrain = vec3(step_.x * 0.83, step_.x * 0.31 + step_.y * 0.67, step_.y * 0.91);
		hit = stands ? 0.0 : floor(i.Tint.b * 255.0 + 0.5);
	}
	vec3 here = i.Attributes[2].xyz, p = here + ownGrain;
	float own = i.Attributes[3].w;
	float pixel = length(fwidth(p));
	vec3 normal = i.Normal;
	float rough = i.Attributes[1].z;
	float broad = Noise(p * 1.9 + 3.0);
	float far = 0.0;
	float piece = floor((i.Attributes[1].w + 4.0) / 32.0), along = i.Attributes[1].w - piece * 32.0;
	vec3 q = vec3(i.MeshUV, along) + ownGrain + piece * vec3(3.1, 1.7, 5.3);

	if (stone) {
		bool white = made == 3.0;
		float high = StoneHeight(p, pixel);
		float reach = max(0.012, pixel);
		vec3 slope = vec3(StoneHeight(p + vec3(reach, 0, 0), pixel), StoneHeight(p + vec3(0, reach, 0), pixel), StoneHeight(p + vec3(0, 0, reach), pixel)) - high;
		slope *= 0.055 / reach;
		// The slope is of the thing's own space, near enough to the world's for the small turns stones have.
		normal = normalize(normal - (slope - normal * dot(slope, normal)) * (white ? 0.6 : 1.0));
		colour *= (0.78 + 0.5 * broad) * (1.0 + high * 1.5);
		float grain = Noise(p * 160.0) * smoothstep(0.006, 0.002, pixel);
		colour *= 0.9 + 0.22 * grain;
		// Lichen: pale plates with a crisp rim, a few of them yellow.
		float plates = Noise(p * 7.5 + 11.0) * 0.6 + Noise(p * 23.0) * 0.28 + Noise(p * 71.0) * 0.12;
		float lichen = smoothstep(0.56, 0.61, plates + broad * 0.10 - (white ? 0.12 : 0.0));
		vec3 pale = mix(vec3(0.33, 0.35, 0.29), vec3(0.36, 0.28, 0.07), smoothstep(0.66, 0.72, Noise(p * 3.1 + 7.0)));
		colour = mix(colour, pale * (0.8 + 0.4 * plates), lichen * (white ? 0.35 : 0.75));
		// Rain has run down the sides and left them dark.
		float run = Noise(vec3(p.x * 9.0, p.y * 0.8, p.z * 9.0));
		colour *= mix(1.0, 0.62, smoothstep(0.45, 0.75, run) * (1.0 - max(normal.y, 0.0)) * (white ? 0.55 : 0.8));
		rough = mix(0.42, 0.72, lichen) + 0.1 * high;
	} else if (made == 1.0) {
		// Bare wood. Grain runs along it, with cracks that hold water.
		float lies = -i.MeshUV.y / max(length(i.MeshUV), 1e-4), near = smoothstep(0.02, 0.006, pixel);
		float grain = Fibre(q, 55.0, 2.4) * near;
		float crack = smoothstep(0.62, 0.72, Fibre(q + 5.0, 34.0, 1.1)) * near;
		colour *= (0.75 + 0.35 * Fibre(q + 3.0, 4.0, 1.2) + 0.3 * grain) * (1.0 - 0.6 * crack);
		// Green has crept up the side that dries last.
		float film = smoothstep(-0.2, 1.2, lies + (Fibre(q + 9.0, 9.0, 1.5) - 0.5) * 1.6) * min(mossy * 1.3, 0.7);
		colour = mix(colour, vec3(0.062, 0.066, 0.030) * (0.7 + 0.6 * grain), film * (1.0 - 0.5 * crack));
		rough = mix(0.62, 0.85, film);
	} else if (made == 7.0) {
		float thick = length(i.MeshUV);
		float torn = hit > 0.0 ? smoothstep(0.65, 0.05, abs(along - (hit - 1.0) * 0.03)) * smoothstep(0.03, 0.09, thick) : 0.0;
		Bark(q, thick, -i.MeshUV.y / max(thick, 1e-4), mossy, torn, pixel, colour, rough);
	} else if (made == 8.0) {
		// How open it is tells how far it looks up (`Shapes`' cushions).
		float moss;
		// Where no green is, dead moss and needles.
		colour = vec3(0.032, 0.025, 0.014) * (0.6 + 0.8 * Noise(p * 40.0));
		Moss(vec3(i.MeshUV, i.Attributes[1].w) + ownGrain, (i.Attributes[1].y - 0.55) / 0.4, mossy, pixel, colour, rough, moss);
	} else if (made == 5.0) {
		Sawn(i.MeshUV, fract(i.Attributes[1].w * 0.173 + ownGrain.x * 0.29) * 19.0, clamp(mossy * 5.0, 0.0, 1.0), pixel, colour, rough);
	} else if (made == 4.0) {
		vec2 uv = i.MeshUV;
		float wide = fwidth(uv.x) + fwidth(uv.y) * 0.5;
		float picture = floor(i.Attributes[1].w + 0.5);
		const vec3 WHITE = vec3(0.62, 0.63, 0.61), BLACK = vec3(0.02), RED = vec3(0.36, 0.028, 0.024);
		if (picture == 0.0) {
			// Arrowheads that point where the road goes. u is in heights of the board.
			float at = fract(uv.x * 1.05 + abs(uv.y - 0.5) * 0.9) - 0.5;
			colour = mix(BLACK, WHITE, Edge(0.24 - abs(at), wide * 1.2));
		} else {
			// A triangle, point up, with a red rim. The symbol is black.
			vec2 q = uv * 2.0 - 1.0;
			float rim = min((0.92 - q.y) * 0.447 - abs(q.x) * 0.894, q.y + 0.78);
			colour = mix(RED, WHITE, Edge(rim - 0.17, wide));
			float mark;
			if (picture == 1.0) {
				// A bend: up, then round to the right.
				float stem = min(0.07 - abs(q.x + 0.12), min(q.y + 0.5, -0.02 - q.y));
				vec2 c = q - vec2(0.09, -0.02);
				float turn = min(0.07 - abs(length(c) - 0.21), min(c.y, -c.x + 0.02));
				float head = min(0.13 - abs(c.y - 0.21) - (c.x - 0.02) * 0.75, c.x + 0.01);
				mark = max(max(stem, turn), head);
			} else {
				mark = max(min(0.075 - abs(q.x) - (0.2 - q.y) * 0.05, min(q.y + 0.22, 0.38 - q.y)), 0.085 - length(q - vec2(0.0, -0.4)));
			}
			colour = mix(colour, BLACK, Edge(mark, wide));
		}
		// Road dirt, more of it low down.
		colour *= 0.66 + 0.3 * Noise(p * 5.0) + 0.1 * uv.y;
		rough = 0.38;
	} else if (made == 6.0) {
		// Finer than half a pixel a bright wire is a row of dots that crawls. From there on it takes the colour of wet dead grass
		// and loses its shine, so it goes away before it can break.
		far = smoothstep(9.0, 26.0, distance(lighting.Eye.xyz, i.WorldPosition));
		colour = mix(colour, vec3(0.036, 0.036, 0.028), far);
		rough = mix(rough, 1.0, far);
	} else {
		colour *= 0.7 + 0.4 * Noise(vec3(p.x * 14.0, p.y * 3.0, p.z * 14.0)) + 0.1 * smoothstep(0.0, 0.7, here.y);
	}

	if (stone && mossy > 0.0) {
		float moss;
		Moss(p, normal.y, mossy, pixel, colour, rough, moss);
		normal = normalize(mix(normal, i.Normal, moss * 0.6));
	}
	o.Albedo = colour;
	o.Normal = normal;
	o.Roughness = clamp(rough, 0.08, 1.0);
	o.Occlusion = i.Attributes[1].y;
	o.Specular = 0.5 * (1.0 - far);
	o.Alpha = 1.0;
}
]==]

-- Made ahead by `Warm`, for `Make` to hand out.
local warmed: Material? = nil

function Skin.Make(parent: Instance): Material
	local ready = warmed
	if ready ~= nil then
		warmed = nil
		return ready
	end
	local shader = Instance.new("ShaderScript")
	shader.Name = "RallyVergeSolid"
	shader.Source = SOURCE
	shader.Parent = parent
	local material = Instance.new("Material")
	material.Name = "RallyVergeSolid"
	material.Shader = shader.Name
	material.Parent = parent
	return material
end

function Skin.Warm(parent: Instance)
	warmed = Skin.Make(parent)
end

return Skin
