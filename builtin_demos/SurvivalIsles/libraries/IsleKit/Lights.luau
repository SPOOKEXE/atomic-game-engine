--!strict
-- What shines at night, as surfaces: panes of a room somebody is in, and the ball of light round a flame. `power` is how bright each is. What is laid over the picture is much brighter than white and covers very
-- little, which looks as light does that is added.

return {
	-- Warm where the lamp stands, darker to the corners. Behind some panes hangs a curtain. Whoever is in the room looks
	-- out through plain glass.
	Pane = [[
#include "engine/look"
#pragma parameter float power = 1

void Vertex(inout VertexInput v) {
	v.Attribute[2] = vec4(v.Local, LookHash(floor(v.Origin * 4.0) + 5.0));
	v.Attribute[3] = vec4(TurnToWorld(v.Rotation, vec3(0.0, 0.0, 1.0)), LookHash(floor(v.Origin.zxy * 4.0) + 11.0));
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 at = i.Attributes[2].xyz;
	float one = i.Attributes[2].w, two = i.Attributes[3].w;
	float outside = smoothstep(-0.02, 0.10, dot(normalize(i.View), i.Attributes[3].xyz));
	float dust = 0.6 * LookNoise(i.WorldPosition * 1.7) + 0.4 * LookNoise(i.WorldPosition * 9.0);
	// The room behind the pane moves against it as one goes by.
	vec3 view = normalize(i.View);
	vec3 side = normalize(cross(vec3(0.0, 1.0, 0.0), i.Attributes[3].xyz));
	vec2 deep = vec2(dot(view, side), view.y) / max(dot(view, i.Attributes[3].xyz), 0.25);
	vec2 room = at.xy - deep * 1.4;
	vec2 lamp = room - vec2(one * 1.4 - 0.7, 0.35);
	float light = 0.20 + 0.85 * exp(-dot(lamp, lamp) * 1.5) + 0.9 * exp(-dot(lamp, lamp) * 26.0);
	// A wall with a shelf on it, seen in brown.
	light *= 0.72 + 0.28 * step(0.10, abs(fract(room.y * 1.1 + two) - 0.5)) ;
	vec3 warm = mix(vec3(0.85, 0.30, 0.07), i.Tint.rgb, smoothstep(0.15, 0.9, light));
	// Cloth takes the picture of the room away and spreads the light.
	float drawn = two > 0.45 ? smoothstep(0.02, 0.05, abs(at.x) - (two > 0.8 ? -1.0 : 0.17)) : 0.0;
	float folds = 0.75 + 0.25 * sin(at.x * 58.0 + 3.0 * one + 1.5 * sin(at.y * 3.0));
	light = mix(light, 0.42 * folds, drawn);
	o.Albedo = vec3(0.04);
	o.Roughness = 0.2;
	o.Emissive = warm * light * power * outside * (1.0 - 0.45 * smoothstep(0.45, 0.9, dust));
	o.Alpha = mix(0.35, 0.94, outside);
}
]],

	-- Brightest in the middle and nothing at the rim, so the ball has no edge. It keeps its size on the screen from afar.
	Halo = [[
#pragma parameter float power = 1

void Vertex(inout VertexInput v) {
	v.Attribute[2] = vec4(v.Value, v.Random, 0.0, 0.0);
}

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float facing = max(dot(normalize(i.Normal), normalize(i.View)), 0.0);
	float soft = pow(facing, 3.0) * 0.022 + pow(facing, 14.0) * 0.06 + pow(facing, 160.0) * 0.8;
	o.Albedo = vec3(0.0);
	o.Roughness = 1.0;
	o.Specular = 0.0;
	o.Emissive = i.Tint.rgb * 5.0 * power;
	o.Alpha = clamp(soft, 0.0, 1.0);
}
]],
}
