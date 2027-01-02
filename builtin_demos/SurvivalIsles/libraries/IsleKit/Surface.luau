--!strict
-- The one shader of the kit: a picture, a coat of paint, zinc or lime worn off it, moss, and a tone for each board.
--
-- A mesh of the kit has no colours. Its UVs carry two whole numbers besides the place on the picture (see
-- `source/kit/kitlib.py`): U + 16 * tone and V + 16 * kind. The colour of the part is the colour of its coat, and where a
-- look has no coat it tints the picture.

return [==[
#include "engine/look"
#pragma parameter float unit = 1      // world units one metre of the kit takes
#pragma parameter float coat = 0      // how thick the coat was, 0 for things that never had one
#pragma parameter float wear = 0.45   // how much of it is gone
#pragma parameter float chalk = 0.7   // roughness of the coat
#pragma parameter float metal = 0     // how much of a metal the coat is
#pragma parameter float moss = 0.4
#pragma parameter float tones = 1     // how far boards and stones side by side differ
#pragma parameter float relief = 1    // of the normal map
#pragma parameter float cut = 0       // 1 where the alpha of the picture is a shape
#pragma parameter float glow = 0
#pragma parameter float foot = 0      // 1 for a wall that stands on the ground
#pragma parameter float gloss = 1     // times the roughness, below 1 for what is wet
#pragma parameter float bleach = 0    // how much of its colour sun and salt have taken
#pragma parameter float held = 0      // 1 for a thing that is carried: its weather goes with it and not with the place

void Vertex(inout VertexInput v) {
	// Which piece this is, for tones of its own, and the height over the foot of its mesh.
	vec3 which = held > 0.5 ? vec3(0.0) : v.Origin;
	v.Attribute[2] = vec4(LookHash(floor(which * 4.0) + 3.0), LookHash(floor(which.zxy * 4.0) + 17.0), v.Local.y, 0.0);
	v.Attribute[3] = vec4(v.Local, 0.0);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 picture = texture(colourMap, i.UV);
	if (cut > 0.5 && picture.a < 0.5) discard;
	vec4 packed_ = texture(packedPbrMap, i.UV);
	vec2 id = floor(vec2(i.UV.x, -i.UV.y) / 16.0);
	float bare = step(0.5, id.y) * step(id.y, 1.5), dark = step(1.5, id.y);
	vec3 mapped = texture(normalMap, i.UV).xyz;
	mapped.xy = mix(vec2(0.5), mapped.xy, relief);

	// Close to the eye the picture runs out of pixels: its own relief, five times finer, goes on where it ends.
	float fine = texture(packedPbrMap, i.UV * 5.0 + 0.37).b - 0.5;
	fine *= 1.0 - smoothstep(0.7, 2.2, length(fwidth(i.UV)) * 1024.0);

	// Each board its own shade of the same wood, each wall its own weather.
	float own = fract(id.x * 0.618 + i.Attributes[2].x * 7.0);
	float warm = fract(id.x * 0.381 + i.Attributes[2].y * 5.0) - 0.5;
	// Things in the hand are small, so their stains are too.
	vec3 at = held > 0.5 ? i.Attributes[3].xyz / unit * 4.0 : i.WorldPosition / unit;
	float broad = LookNoise(at * vec3(0.55, 0.35, 0.55) + 7.0);
	float mid = LookNoise(at * vec3(2.7, 1.1, 2.7) + 31.0);
	vec3 albedo = picture.rgb * mix(1.0, 0.72 + 0.5 * own, tones) * (0.82 + 0.36 * broad);
	albedo *= mix(vec3(1.0), vec3(1.0 + 0.16 * warm, 1.0, 1.0 - 0.20 * warm), tones);
	albedo *= 1.0 + 0.55 * fine;
	float rough = packed_.r;
	// Rain that splashes up from the ground keeps the foot of a wall wet: paint goes there first and slime comes.
	float wet = foot > 0.0 ? 1.0 - smoothstep(0.0, 0.75 + 0.7 * mid, i.Attributes[2].z / unit) : 0.0;

	albedo = mix(albedo, vec3(dot(albedo, vec3(0.3, 0.5, 0.2))), bleach);
	rough *= gloss;

	vec3 tint = i.Tint.rgb;
	float gone = wear + (broad - 0.5) * 0.45 + (mid - 0.5) * 0.30 + (own - 0.5) * 0.22 * tones + 0.34 * wet;
	float hold = picture.a - gone;
	float cover = coat * smoothstep(-0.015, 0.02, hold) * (1.0 - bare) * (1.0 - 0.5 * dark);
	// Thin paint shows the wood through it, thick paint fills the grain and curls up at the edge of a flake.
	float body = smoothstep(0.0, 0.28, hold);
	vec3 paint = tint * (0.80 + 0.28 * body) * (0.86 + 0.28 * packed_.b) * (0.88 + 0.24 * mid);
	paint = mix(paint, vec3(dot(paint, vec3(0.3, 0.5, 0.2))) * 1.12, 0.22 * (1.0 - body));
	float rim = coat * (1.0 - bare) * smoothstep(-0.05, -0.012, hold) * (1.0 - smoothstep(-0.012, 0.004, hold));
	albedo = mix(albedo * mix(tint, vec3(1.0), coat), paint, cover);
	albedo *= 1.0 - 0.45 * rim;
	// Water that ran down for years has left its streaks.
	float streak = LookNoise(at * vec3(7.0, 0.55, 7.0) + 13.0);
	albedo *= 1.0 - 0.26 * smoothstep(0.45, 0.85, streak) * (1.0 - abs(i.Normal.y)) * step(0.01, moss);
	albedo = mix(albedo, albedo * vec3(0.52, 0.56, 0.38), wet * (0.55 + 0.45 * mid));
	rough = mix(rough, chalk + 0.12 * (1.0 - body), cover);
	mapped.xy = mix(mapped.xy, vec2(0.5), cover * 0.45);
	vec3 normal = ApplyNormalMap(i.Normal, i.UV, mapped);
	o.Metalness = metal * cover * body;

	// Moss lies on what looks up and stays wet, thickest in the hollows.
	float up = i.Normal.y * 0.62 + normal.y * 0.38;
	float grown = moss * 1.35 + up * 0.75 - 1.18 + (mid - 0.5) * 0.9 + (broad - 0.5) * 0.7 + (0.5 - packed_.b) * 0.55 + 0.55 * wet;
	float green = moss > 0.0 ? smoothstep(0.0, 0.22, grown) : 0.0;
	if (green > 0.0) {
		float tuft = LookNoise(at * 46.0) * 0.6 + LookNoise(at * 17.0) * 0.4;
		vec3 leaf = mix(vec3(0.030, 0.037, 0.010), vec3(0.120, 0.128, 0.034), tuft * (0.55 + 0.45 * packed_.b));
		albedo = mix(albedo, mix(leaf, leaf.grr * vec3(0.95, 0.8, 0.5), smoothstep(0.62, 0.9, LookNoise(at * 5.0 + 3.0))), green * 0.94);
		normal = normalize(mix(normal, normalize(i.Normal + (LookHash3(floor(at * 90.0)) - 0.5) * 0.5), green * 0.6));
		rough = mix(rough, 0.95, green);
		o.Metalness *= 1.0 - green;
	}
	albedo *= mix(1.0, 0.34, dark) * (1.0 + 0.25 * fine);

	o.Albedo = albedo;
	o.Normal = normal;
	o.Roughness = clamp(rough, 0.05, 1.0);
	o.Occlusion = packed_.g * mix(1.0, 0.45, dark);
	o.Height = packed_.b;
	o.Alpha = 1.0;
	o.Emissive = tint * glow;
}
]==]
