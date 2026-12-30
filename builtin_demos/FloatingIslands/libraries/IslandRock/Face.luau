--!strict
-- What the rock of the islands wears: a picture of broken stone laid from three sides, streaked where water runs down it,
-- black in its cracks, and green on all that looks up. The meshes carry how open each point is to the sky in U.
return [==[
#include "engine/look"
#pragma parameter float metres = 7     // of rock one picture shows
#pragma parameter float moss = 0.5
#pragma parameter vec4 stone = 1.15, 0.84, 0.64, 1 // linear light over the picture
#pragma parameter vec4 pale = 1.5, 1.24, 1.02, 1    // what rain has bleached

vec3 Lie(vec3 mapped) {
	return vec3(mapped.xy * 2.0 - 1.0, max(mapped.z * 2.0 - 1.0, 0.2));
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 at = i.WorldPosition, out_ = normalize(i.Normal);
	float open = clamp((i.UV.x - 0.02) / 0.96, 0.0, 1.0);
	float far = distance(at, lighting.Eye.xyz);

	vec3 share = pow(abs(out_), vec3(5.0));
	share /= share.x + share.y + share.z;
	vec3 p = at / metres, q = at / (metres * 3.7) + 0.37;
	vec3 picture = texture(colourMap, p.zy).rgb * share.x + texture(colourMap, p.xz).rgb * share.y + texture(colourMap, p.xy).rgb * share.z;
	vec3 large = texture(colourMap, q.zy).rgb * share.x + texture(colourMap, q.xz).rgb * share.y + texture(colourMap, q.xy).rgb * share.z;
	vec3 packed_ = texture(packedPbrMap, p.zy).rgb * share.x + texture(packedPbrMap, p.xz).rgb * share.y + texture(packedPbrMap, p.xy).rgb * share.z;
	vec3 nx = Lie(texture(normalMap, p.zy).xyz), ny = Lie(texture(normalMap, p.xz).xyz), nz = Lie(texture(normalMap, p.xy).xyz);
	vec3 bent = vec3(0.0, nx.y, nx.x) * share.x + vec3(ny.x, 0.0, ny.y) * share.y + vec3(nz.x, nz.y, 0.0) * share.z;
	vec3 normal = normalize(out_ + bent * 1.1);

	float broad = LookNoise(at * vec3(0.09, 0.05, 0.09) + 7.0), mid = LookNoise(at * vec3(0.5, 0.32, 0.5) + 31.0);
	vec3 face = mix(picture, large, 0.4);
	float grey = dot(face, vec3(0.3, 0.5, 0.2));
	face = mix(vec3(grey), face, 0.6) * mix(stone.rgb, pale.rgb, smoothstep(0.45, 0.85, broad + 0.25 * (mid - 0.5) - 0.25 * max(out_.y, 0.0)));
	// Streaks of what the rain washes down, longer than wide, darker under each ledge.
	vec3 s = at * vec3(1.15, 0.055, 1.15);
	float streak = LookNoise(s + 3.0) * 0.6 + LookNoise(s * vec3(3.1, 1.7, 3.1) + 13.0) * 0.4;
	float upright = 1.0 - smoothstep(0.35, 0.8, abs(out_.y));
	face *= mix(1.0, 0.38, smoothstep(0.48, 0.72, streak) * upright * 0.9);
	face = mix(face, face * vec3(1.35, 1.0, 0.72), smoothstep(0.55, 0.8, LookNoise(s * vec3(0.7, 1.4, 0.7) + 40.0)) * upright * 0.7);
	// Dark in what is closed off.
	face *= mix(0.5, 1.12, smoothstep(0.05, 0.8, open));
	face *= mix(0.8, 1.0, smoothstep(-0.4, 0.3, out_.y)) * mix(1.0, 0.62, smoothstep(0.4, 0.9, out_.y));

	// Green on ledges and tops, thin where it hangs over.
	float green = smoothstep(0.42, 0.72, out_.y * 0.8 + (moss - 0.5) + 0.42 * (mid - 0.5) + 0.5 * (broad - 0.5) + 0.16 * (packed_.b - 0.5) + 0.1 * (open - 0.5));
	float tuft = LookNoise(at * 9.0) * 0.5 + LookNoise(at * 31.0) * 0.5;
	vec3 leaf = mix(vec3(0.020, 0.036, 0.008), vec3(0.075, 0.115, 0.024), tuft);
	leaf = mix(leaf, leaf * vec3(1.6, 1.15, 0.7), smoothstep(0.5, 0.8, LookNoise(at * 0.35 + 3.0)));
	face = mix(face, leaf, green * 0.94);
	normal = normalize(mix(normal, normalize(out_ + (LookHash3(floor(at * 24.0)) - 0.5) * 0.5 * (1.0 - smoothstep(20.0, 60.0, far))), green * 0.7));

	o.Albedo = face;
	o.Normal = normal;
	o.Roughness = mix(clamp(packed_.r, 0.62, 1.0), 0.95, green);
	o.Metalness = 0.0;
	o.Occlusion = packed_.g * mix(0.45, 1.0, open);
	o.Height = packed_.b;
	o.Alpha = 1.0;
}
]==]
