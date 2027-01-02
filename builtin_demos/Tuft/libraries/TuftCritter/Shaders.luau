--!strict
-- The looks of Tuft: `TuftFur` for the hairs, `TuftHide` for everything under and in them, and
-- `TuftGear` for the backpack and the glider.

local Shaders = {}

-- What hair does with light that a plain surface does not. The engine lights the hairs as a surface,
-- and these come on top. `Inside` is light that went in on the sunny side and comes out past the
-- edge of the shade. `Rim` is sun through the thin tips, towards an eye that looks against it.
--
-- The body shades its own far side, so the sun is asked for in front of the body and not at the
-- hair: `SunAhead` moves the point towards the sun by the thickness of Tuft.
local LIGHT = [[
float SunAhead(vec3 toSun, vec3 normal, float metres) {
	if (lighting.Flags.x < 0.5) return 1.0;
	vec3 at = inLightPosition.xyz / inLightPosition.w;
	vec2 slope = vec2(dot(dFdx(inWorldPosition), -toSun), dot(dFdy(inWorldPosition), -toSun));
	float depth = dot(vec2(dFdx(at.z), dFdy(at.z)), slope) / max(dot(slope, slope), 1e-14);
	if (OutsideShadowMap(at) || !(depth > 0.0 && depth < 1.0)) return ShadowFactor(normal, toSun);
	at.z -= depth * metres;
	return SunTexelsLit(shadowMap, vec4(1.0, 1.0, 0.0, 0.0), at, SunFacing(toSun, normal), lighting.Flags.y, vec2(0.0));
}
// How much of the sun a white coat gives back. The film's suns are 1.5 to 2.6 strong, where a coat as
// white as in the shade would burn out to a flat patch, so a strong sun finds it less white.
float Tamed() {
	return 1.0 / (1.0 + 0.6 * max(lighting.Direct.r - 0.7, 0.0));
}
// `shelter` is how much of the sky the body hides from here.
vec3 InHair(SurfaceInput i, vec3 colour, float t, float shelter) {
	vec3 toSun = -normalize(lighting.Direction.xyz);
	float facing = dot(i.Normal, toSun);
	float inside = max((facing + 0.65) / 1.65, 0.0);
	inside = inside * inside * 0.62 - max(facing, 0.0) * 0.58;
	float against = pow(clamp(dot(-i.View, toSun) * 0.5 + 0.5, 0.0, 1.0), 4.0);
	float edge = 1.0 - clamp(dot(i.Normal, i.View), 0.0, 1.0);
	float rim = against * smoothstep(0.25, 1.0, edge) * smoothstep(0.1, 0.9, t) * 0.5;
	vec3 sun = lighting.Direct.rgb * Tamed() * SunAhead(toSun, i.Normal, 0.75);
	vec3 sky = lighting.Ambient.rgb + lighting.OutdoorAmbient.rgb * 0.5 * CrownSky(i.WorldPosition);
	// Sun that went through hair comes out warm, and the shade is lit by the blue of the sky.
	vec3 warm = sun * (vec3(1.04, 0.9, 0.72) * max(inside, 0.0) * (1.0 - 0.7 * shelter) + vec3(1.0, 0.8, 0.55) * rim);
	// Light goes round inside a white coat until most of its colour is lost.
	sky = mix(vec3(dot(sky, vec3(0.3, 0.55, 0.15))) * vec3(1.03, 1.0, 0.95), sky, 0.45);
	vec3 cool = sky * (0.26 + 0.1 * i.Normal.y) * (1.0 - 0.85 * shelter);
	return colour * (warm + cool);
}
]]

local FUR = [[
#pragma parameter vec3 root = 0.83, 0.785, 0.735
#pragma parameter float worn = 0
#pragma parameter vec3 tip = 0.96, 0.92, 0.86
#pragma parameter vec3 dark = 0.012, 0.012, 0.014
// Only what lies still on the body may be moved here: the motion pass does not run this. The sway is
// in the bones (Rig.WearCoat).
void Vertex(inout VertexInput v) {
	v.Position -= v.Normal * v.Attribute[1].x * v.Attribute[0].w * worn * 0.82;
}
]] .. LIGHT .. [[
// Depth is settled before the light, or every hair under the coat would be lit too: the engine's own
// `discard` would put it off. So nothing here may throw a pixel away.
layout(early_fragment_tests) in;
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float t = i.Attributes[0].y, tone = i.Attributes[0].z;
	float shelter = i.Attributes[1].z, calm = i.Attributes[1].w;
	vec3 white = mix(root, tip, max(smoothstep(0.0, 0.6, t), 0.8 * calm)) * (0.95 + 0.06 * tone);
	white *= mix(vec3(1.0), vec3(0.74, 0.75, 0.79), shelter);
	float inked = i.Attributes[0].x;
	vec3 ink = inked < 0.0 ? mix(vec3(0.05, 0.029, 0.018), vec3(0.26, 0.175, 0.115), smoothstep(0.5, 1.0, t)) : dark * (0.6 + 1.2 * t);
	o.Albedo = mix(white, ink, abs(inked));
	// A hair shines along itself and not as a sheet does, which would sparkle at every edge.
	o.Roughness = 0.95;
	o.Specular = 0.04;
	o.Occlusion = mix(0.86, 1.0, max(smoothstep(0.0, 0.5, t), calm)) * (1.0 - 0.6 * shelter);
	o.Emissive = InHair(i, o.Albedo, t, shelter);
	o.Albedo *= Tamed();
}
]]

local HIDE = [[
#pragma parameter vec3 coat = 0.88, 0.835, 0.785
#pragma parameter vec3 look = 0, 0, 1
#pragma parameter float pupil = 0.6
#pragma parameter float shut = 0
#pragma parameter vec3 lids = 0.86, -1.05, 0
]] .. LIGHT .. [[
// Skin with short white hair, over `share` of what is there: the lids, and the rim of a shut eye.
void AsSkin(SurfaceInput i, inout SurfaceOutput o, vec3 colour, float share) {
	o.Emissive = mix(o.Emissive, InHair(i, colour, 0.0, 0.0), share);
	o.Albedo = mix(o.Albedo, colour * Tamed(), share);
	o.Roughness = mix(o.Roughness, 0.8, share);
	o.Specular = mix(o.Specular, 0.3, share);
}
// The edge of an eye as one drawing on the plane of its rim, for the ball and for the skin around it, so that it
// stays whole where one of them cuts through the other. `EyeEdge` in `Shape` is the same. `at` is from the middle of
// the eye, as on Tuft's right side: x is how much of the dark rim is here, y how much of the skin outside it.
vec2 Rimmed(vec3 at) {
	vec2 tip = vec2(cos(0.06), sin(0.06)), turn = vec2(cos(0.42), sin(0.42));
	at = vec3(at.x, at.y * tip.x + at.z * tip.y, at.z * tip.x - at.y * tip.y);
	vec2 spot = vec2(at.x * turn.x + at.z * turn.y, at.y);
	float far = length(spot), up = spot.y / max(far, 1e-6);
	vec3 size = vec3(0.044, 0.0381, 0.0043);
	float a = (1.0 - up * up) / (size.x * size.x) + up * up / (size.y * size.y), b = up * size.z / (size.y * size.y);
	float outer = (b + sqrt(b * b + a * (1.0 - size.z * size.z / (size.y * size.y)))) / a;
	// The rim itself is there only above.
	float inner = mix(outer, 0.0424 - 0.0056 * smoothstep(-0.55, 0.75, up), smoothstep(-0.4, 0.05, up));
	float soft = clamp(fwidth(far), 0.0002, 0.004) * 0.7;
	float skin = smoothstep(-soft, soft, far - outer);
	return vec2(smoothstep(-soft, soft, far - inner) * (1.0 - skin), skin);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	int region = int(i.Attributes[0].x + 0.5);
	float along = i.Attributes[0].y;
	vec3 free = i.Attributes[1].xyz;
	o.Specular = 0.3;
	o.Roughness = 0.8;
	// The thin black lines of the face and the mouth turn to the eye, or light from behind Tuft glints on their edges
	// in white bits.
	if (region == 5 || region == 7) o.Normal = normalize(i.Normal + 2.0 * i.View);
	if (region == 0) {
		// Short hair on the face hides little, so the hide there is as bright as the hairs on it.
		float eye = distance(vec2(abs(free.x), free.y), vec2(0.086, 0.645));
		float nose = length(vec2(free.x * 0.84, free.y - 0.585));
		float bare = free.z < -0.05 ? max(smoothstep(0.1, 0.06, eye), smoothstep(0.125, 0.07, nose)) : 0.0;
		// Nor does the thin coat of an ear, whose skin is a soft pink.
		float ear = i.Attributes[1].w * smoothstep(0.0, 0.06, along);
		o.Albedo = mix(coat, vec3(0.94, 0.905, 0.86), bare);
		o.Albedo = mix(o.Albedo, vec3(0.86, 0.7, 0.66), ear);
		bare = max(bare, ear);
		o.Albedo = mix(o.Albedo, vec3(0.02), i.Attributes[0].z);
		// As much in the shade of the body as the hairs on it, or it would shine between them.
		float shelter = i.Attributes[0].w;
		o.Albedo *= mix(vec3(1.0), vec3(0.74, 0.75, 0.79), shelter);
		o.Occlusion = 1.0 - 0.6 * shelter;
		o.Emissive = InHair(i, o.Albedo, 0.0, shelter) * max(bare, 0.6);
		o.Albedo *= Tamed();
		// Skin with down on it, darker towards the root: bare it would shine as a plain patch in the light
		// of a lamp or of an acorn.
		o.Albedo *= mix(1.0, (0.34 + 0.16 * along) * (0.8 + 0.4 * fract(sin(floor(free.x * 900.0) * 12.9898 + floor(free.z * 900.0) * 78.233) * 43758.5453)), ear);
		// All of it that lies within the edge of an eye is dark, until the eye shuts.
		if (eye < 0.075 && free.z < -0.05) {
			float within = (1.0 - Rimmed(vec3(abs(free.x) - 0.086, free.y - 0.645, free.z + 0.153)).y) * (1.0 - shut);
			o.Albedo = mix(o.Albedo, vec3(0.02, 0.018, 0.021), within);
			o.Emissive *= 1.0 - within;
			o.Roughness = mix(o.Roughness, 0.5, within);
		}
	} else if (region == 1) {
		o.Albedo = mix(vec3(0.016, 0.016, 0.019), vec3(0.13, 0.085, 0.085), i.Attributes[0].z);
		o.Roughness = 0.46;
		o.Specular = 0.6;
	} else if (region == 2) {
		o.Albedo = vec3(0.012, 0.011, 0.012);
		o.Roughness = 0.24;
		o.Specular = 0.9;
	} else if (region == 3) {
		float ridge = 0.5 + 0.5 * sin(along * 62.0 + sin(free.x * 90.0));
		o.Albedo = mix(vec3(0.035, 0.032, 0.036), vec3(0.012, 0.012, 0.016), smoothstep(0.0, 0.6, along)) * (0.8 + 0.4 * ridge * (1.0 - along));
		o.Roughness = 0.34 + 0.2 * ridge * (1.0 - along);
		o.Specular = 0.7;
	} else if (region == 4) {
		// The iris is a ring around the way the eye looks, with the pupil in it.
		vec3 at = normalize(free);
		float from = acos(clamp(dot(at, normalize(vec3(look.xy, -look.z))), -1.0, 1.0));
		float iris = smoothstep(0.94, 0.88, from);
		float ring = smoothstep(pupil - 0.03, pupil + 0.05, from) * iris;
		float spokes = 0.75 + 0.25 * sin(atan(at.y - look.y, at.x - look.x) * 46.0);
		vec3 blue = mix(vec3(0.02, 0.032, 0.045), vec3(0.075, 0.115, 0.15), smoothstep(pupil, 0.86, from)) * spokes;
		o.Albedo = mix(vec3(0.006, 0.007, 0.01), blue, ring) * (0.35 + 0.65 * smoothstep(0.6, -0.5, at.y));
		o.Roughness = 0.07;
		o.Specular = 1.0;
		// A light in the eye wherever Tuft stands: a soft big one above, and a faint sky below across.
		float big = smoothstep(0.24, 0.13, distance(at.xy, vec2(-0.22, 0.34)));
		float small = 0.16 * smoothstep(0.34, 0.0, distance(at.xy, vec2(0.2, -0.34)));
		o.Emissive = (vec3(0.95, 0.97, 1.0) * big + vec3(0.5, 0.62, 0.7) * small) * (lighting.OutdoorAmbient.rgb + 0.35 * lighting.Direct.rgb);
		// The lids are paint on the ball. As caps of their own, two millimetres over it, the ball cut through them
		// in every set but the one in the middle of the world, for far from there places are not that fine.
		float turned = i.Attributes[0].z * lids.z;
		float rise = atan(at.y * cos(turned) - at.x * sin(turned), -at.z);
		float soft = clamp(fwidth(rise), 0.005, 0.12) * 0.7;
		float upper = smoothstep(-soft, soft, rise - lids.x), lower = smoothstep(-soft, soft, lids.y - rise);
		// Open, a lid lies in the shade of the brow. Shut, it is a part of the white face.
		AsSkin(i, o, mix(vec3(0.5, 0.42, 0.4), vec3(0.94, 0.905, 0.86), shut), max(upper, lower));
		// The edge of the upper lid is a dark line, as lashes are.
		float lash = upper * smoothstep(soft, -soft, rise - lids.x - 0.15);
		o.Albedo = mix(o.Albedo, vec3(0.02), lash);
		o.Emissive *= 1.0 - lash;
		// Under the rim the ball is as dark as the rim, and outside it as white as the skin.
		vec3 there = 0.05 * vec3(at.x * i.Attributes[0].z, at.yz);
		vec2 rim = Rimmed(vec3(there.x * cos(0.24) - there.z * sin(0.24), there.y, there.x * sin(0.24) + there.z * cos(0.24)));
		float dark = rim.x * (1.0 - shut);
		o.Albedo = mix(o.Albedo, vec3(0.02, 0.018, 0.021), dark);
		o.Emissive *= 1.0 - dark;
		o.Roughness = mix(o.Roughness, 0.5, dark);
		o.Specular = mix(o.Specular, 0.3, dark);
		AsSkin(i, o, vec3(0.94, 0.905, 0.86), max(rim.y, rim.x * shut));
	} else if (region == 5) {
		// The rim of the eyes goes with the lids, or a blink would leave two rings. The line of the mouth stays.
		o.Albedo = vec3(0.02, 0.018, 0.021);
		o.Roughness = 0.5;
		AsSkin(i, o, vec3(0.84, 0.8, 0.76), shut * step(0.595, free.y));
	} else {
		// The mouth: a tongue at the bottom of the dark.
		o.Albedo = mix(vec3(0.09, 0.018, 0.022), vec3(0.42, 0.11, 0.12), smoothstep(0.45, 0.8, along - 14.0 * abs(free.x) * abs(free.x) * 20.0));
		o.Roughness = 0.45;
	}
}
]]

-- What Tuft wears. `along` runs down each piece and `across` round it.
local GEAR = [[
#pragma parameter float clock = 0
float Grain(vec3 p) {
	vec3 cell = floor(p), f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	float sum = 0.0;
	for (int corner = 0; corner < 8; corner++) {
		vec3 at = vec3(corner & 1, (corner >> 1) & 1, corner >> 2);
		vec3 weight = mix(1.0 - f, f, at);
		sum += weight.x * weight.y * weight.z * fract(sin(dot(cell + at, vec3(127.1, 311.7, 74.7))) * 43758.5453);
	}
	return sum;
}
void Vertex(inout VertexInput v) {
	// The canvas flutters at its back edge, and only between the battens that hold it.
	float slack = v.Attribute[0].x == 5.0 ? v.Attribute[1].w * abs(sin(v.Attribute[0].y * 31.415927)) : 0.0;
	v.Position.y += slack * (0.016 * sin(clock * 9.0 + v.Attribute[1].x * 5.0) + 0.011 * sin(clock * 16.0 - v.Attribute[1].x * 8.0));
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	int kind = int(i.Attributes[0].x + 0.5);
	float along = i.Attributes[0].y, across = i.Attributes[0].z;
	vec3 at = i.Attributes[1].xyz;
	float worn = Grain(at * 26.0) * 0.6 + Grain(at * 71.0) * 0.4;
	o.Specular = 0.35;
	o.Roughness = 0.75;
	if (kind == 0 || kind == 1) {
		vec3 hide = kind == 0 ? vec3(0.27, 0.115, 0.045) : vec3(0.13, 0.052, 0.022);
		o.Albedo = hide * (0.62 + 0.7 * worn);
		o.Roughness = 0.5 + 0.25 * worn;
		// A row of pale stitches inside both edges of a strap or a flap.
		float seam = smoothstep(0.03, 0.015, abs(abs(across - 0.25) - 0.11));
		float stitch = i.Attributes[0].w * seam * step(0.4, fract(along * i.Attributes[0].w));
		o.Albedo = mix(o.Albedo, vec3(0.6, 0.45, 0.27), clamp(stitch, 0.0, 1.0) * 0.8);
	} else if (kind == 2) {
		o.Albedo = vec3(0.72, 0.47, 0.17);
		o.Metalness = 0.9;
		o.Roughness = 0.34 + 0.15 * worn;
		o.Specular = 1.0;
	} else if (kind == 3) {
		// A rolled wool mat: two stripes near each end, and the roll seen as a spiral at the ends.
		float edge = min(along, 1.0 - along);
		float stripe = smoothstep(0.012, 0.0, abs(edge - 0.19) - 0.022) + smoothstep(0.012, 0.0, abs(edge - 0.28) - 0.01);
		o.Albedo = mix(vec3(0.66, 0.53, 0.33), vec3(0.36, 0.09, 0.05), clamp(stripe, 0.0, 1.0)) * (0.7 + 0.5 * worn);
		o.Albedo *= 0.85 + 0.15 * sin(along * 210.0);
		o.Roughness = 0.95;
	} else if (kind == 4) {
		// The twist of the rope, gone where it is finer than a pixel and would only flicker.
		float twist = along * i.Attributes[0].w;
		float seen = smoothstep(0.5, 0.15, fwidth(twist));
		o.Albedo = vec3(0.55, 0.42, 0.24) * (0.8 + 0.35 * seen * sin((twist + across) * 6.2831853));
		o.Roughness = 0.95;
	} else if (kind == 5) {
		// Canvas: weave, stains, a dark seam over every batten, and between two of them a bay that sags,
		// with creases that run from the front edge to the back.
		float bay = fract(along * 10.0) - 0.5;
		float seam = smoothstep(0.45, 0.475, abs(bay));
		float over = 1.0 - abs(2.0 * across - 1.0);
		float hem = smoothstep(0.035, 0.022, min(over, 1.0 - over));
		// Two widths of cloth are sewn together along the wing, under the cord.
		hem = max(hem, 0.3 * smoothstep(0.014, 0.006, abs(over - 0.45)));
		float crease = Grain(vec3(along * 70.0, over * 2.2, 3.0)) * 0.65 + Grain(vec3(along * 150.0, over * 4.0, 9.0)) * 0.35;
		crease = smoothstep(0.25, 0.75, crease);
		o.Albedo = mix(vec3(0.6, 0.42, 0.25), vec3(0.45, 0.3, 0.165), Grain(at * vec3(5.0, 5.0, 9.0))) * (0.88 + 0.16 * worn);
		o.Albedo *= (0.76 + 0.24 * crease) * mix(1.0, 0.76, smoothstep(0.25, 0.5, abs(bay)));
		o.Albedo *= 1.0 - 0.62 * max(seam, 0.7 * hem);
		// The way along the wing, as the picture sees it, for the sag to turn the light.
		vec3 span = dFdx(i.WorldPosition) * dFdx(along) + dFdy(i.WorldPosition) * dFdy(along);
		o.Normal = normalize(i.Normal - span / max(length(span), 1e-9) * (bay * 0.9 + (crease - 0.5) * 0.25));
		o.Albedo *= 0.96 + 0.04 * sin(at.x * 900.0) * sin(at.z * 900.0);
		o.Roughness = 0.9;
		vec3 toSun = -normalize(lighting.Direction.xyz);
		float behind = max(-dot(i.Normal, toSun), 0.0);
		// The cloth is thin: light goes about in it and comes out warm on the sunny side too, most in the
		// middle of a bay, where nothing lies behind it.
		float lit = max(dot(i.Normal, toSun), 0.0) * (0.18 + 0.26 * smoothstep(0.42, 0.1, abs(bay)));
		// It glows as much under a mild sun as under a strong one, which would burn it to one flat cream.
		vec3 sun = lighting.Direct.rgb / (1.0 + 0.9 * max(lighting.Direct.r - 1.0, 0.0));
		o.Emissive = sun * (behind * 1.5 + lit) * (0.7 + 0.3 * crease) * vec3(0.7, 0.42, 0.16) * (1.0 - 0.8 * max(seam, hem));
	} else if (kind == 6) {
		o.Albedo = vec3(0.21, 0.115, 0.055) * (0.6 + 0.7 * Grain(at * vec3(14.0, 60.0, 60.0)));
		o.Roughness = 0.7;
	} else if (kind == 7) {
		// Willow woven over and under upright stakes.
		vec2 weave = vec2(across * 44.0, along * 13.0);
		float row = floor(weave.y);
		float over = 0.5 + 0.5 * sin((weave.x + row) * 3.14159265);
		float round = sqrt(max(1.0 - pow(2.0 * fract(weave.y) - 1.0, 2.0), 0.0));
		o.Albedo = mix(vec3(0.2, 0.1, 0.04), vec3(0.52, 0.31, 0.13), over * round) * (0.7 + 0.5 * fract(sin(row * 37.0) * 91.0));
		o.Occlusion = 0.35 + 0.65 * round * (0.4 + 0.6 * over);
		o.Roughness = 0.75;
	} else {
		o.Albedo = vec3(0.4, 0.12, 0.06) * (0.7 + 0.5 * worn);
		o.Roughness = 0.95;
	}
}
]]

-- Puts the shaders in the world once, whoever asks.
function Shaders.Install()
	local sources: { [string]: string } = { TuftFur = FUR, TuftHide = HIDE, TuftGear = GEAR }
	for name, source in sources do
		if workspace:FindFirstChild(name) == nil then
			local shader = Instance.new("ShaderScript")
			shader.Name = name
			shader.Source = source
			shader.Parent = workspace
		end
	end
end

return Shaders
