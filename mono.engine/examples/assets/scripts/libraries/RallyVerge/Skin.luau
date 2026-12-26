--!strict
-- One shader for all solid things of the verge: stone, timber, paint, white stone, sign faces, cut wood.
--
-- Everything is worked out in the shader from the place on the thing, so there is no picture that could shimmer. Fine
-- grain fades out once it is smaller than a pixel.

local Skin = {}

-- What a vertex is made of, as the fourth number of its colour.
Skin.STONE, Skin.TIMBER, Skin.PAINT, Skin.WHITE, Skin.FACE, Skin.CUT, Skin.WIRE = 0, 1, 2, 3, 4, 5, 6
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

float Edge(float inside, float wide) { return clamp(inside / max(wide, 1e-4) + 0.5, 0.0, 1.0); }

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 colour = i.Attributes[0].rgb;
	float made = floor(i.Attributes[0].w + 0.5);
	float mossy = i.Attributes[1].x;
	vec3 here = i.Attributes[2].xyz, p = here + i.Attributes[3].xyz;
	float own = i.Attributes[3].w;
	float pixel = length(fwidth(p));
	vec3 normal = i.Normal;
	float rough = i.Attributes[1].z;
	float broad = Noise(p * 1.9 + 3.0);
	float far = 0.0;

	if (made == 0.0 || made == 3.0) {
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
		// Grain runs along the post, with cracks that hold water.
		float grain = Noise(vec3(p.x * 55.0, p.y * 2.4, p.z * 55.0)) * smoothstep(0.02, 0.006, pixel);
		float crack = smoothstep(0.62, 0.72, Noise(vec3(p.x * 34.0, p.y * 1.1, p.z * 34.0) + 5.0)) * smoothstep(0.02, 0.006, pixel);
		colour *= (0.75 + 0.35 * broad + 0.3 * grain) * (1.0 - 0.6 * crack);
		colour = mix(colour, vec3(0.13, 0.15, 0.07), smoothstep(0.5, 0.8, Noise(p * 6.0)) * 0.45);
		rough = 0.62;
	} else if (made == 5.0) {
		// The sawn end of a log: rings, and dark where the bark is.
		float out_ = length(i.MeshUV);
		float ring = 0.5 + 0.5 * sin(out_ * 90.0 + 4.0 * broad);
		colour *= mix(1.0, 0.72 + 0.4 * ring, smoothstep(0.012, 0.004, pixel)) * (0.8 + 0.3 * broad);
		colour = mix(colour, vec3(0.05, 0.035, 0.025), smoothstep(0.9, 0.95, out_));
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

	if (mossy > 0.0) {
		// Cushions a hand to half a stride wide, with bare bark or stone between them. With small noise alone a trunk is one
		// smooth bright stripe from twenty metres on.
		float cushion = Noise(p * 2.7 + 5.0);
		float grown = normal.y * 0.55 + mossy - 1.12 + (cushion - 0.5) * 1.9 + (Noise(p * 7.0) - 0.5) * 0.9 + (Noise(p * 19.0) - 0.5) * 0.5;
		float moss = smoothstep(0.0, 0.2, grown);
		float tuft = mix(0.5, Noise(p * 90.0), smoothstep(0.011, 0.003, pixel));
		vec3 green = mix(vec3(0.018, 0.022, 0.007), vec3(0.066, 0.068, 0.021), clamp(tuft * 0.6 + (Noise(p * 6.1 + 2.0) - 0.25) * 0.8, 0.0, 1.0));
		// Needles and dead moss lie in its hollows and at its rim.
		float litter = smoothstep(0.52, 0.72, Noise(p * 9.0 + 13.0) + 0.25 * smoothstep(0.35, 0.0, grown));
		green = mix(green, vec3(0.040, 0.027, 0.014) * (0.6 + 0.8 * tuft), litter * 0.8);
		colour = mix(colour, green, moss);
		rough = mix(rough, 0.92, moss);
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
