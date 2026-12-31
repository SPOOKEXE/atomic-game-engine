#version 450
#extension GL_GOOGLE_include_directive : require

// One square before each ball of a box of probes, turned to the eye. The farther ones come first, since
// no depth is written.

#define ORB_SET 1
#include "probe-orb.glsl"

layout(location = 0) out vec3 outWorld;
layout(location = 1) flat out vec3 outMiddle;
layout(location = 2) flat out uint outProbe;

// The `rank`th farthest of `count` balls in a row. Those before the eye and those after it never hide
// each other, so one side goes after the other.
float Farthest(float rank, float count, float eye) {
	float before = clamp(floor(eye) + 1.0, 0.0, count);
	return rank < before ? rank : count - 1.0 - (rank - before);
}

void main() {
	const vec2 corners[6] = vec2[](
		vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1)
	);
	vec3 count = vec3(orbs.Across.w, orbs.Up.w, orbs.Along.w);
	float rank = float(gl_InstanceIndex);
	vec3 place = vec3(mod(rank, count.x), mod(floor(rank / count.x), count.y), floor(rank / (count.x * count.y)));
	place = vec3(
		Farthest(place.x, count.x, orbs.EyeAt.x),
		Farthest(place.y, count.y, orbs.EyeAt.y),
		Farthest(place.z, count.z, orbs.EyeAt.z)
	);
	outProbe = uint(place.x + count.x * (place.y + count.y * place.z));
	outMiddle = orbs.First.xyz + orbs.Across.xyz * place.x + orbs.Up.xyz * place.y + orbs.Along.xyz * place.z;
	vec3 toEye = orbs.Eye.xyz - outMiddle;
	float away = length(toEye);
	toEye /= max(away, 1e-6);
	vec3 right = normalize(cross(abs(toEye.y) < 0.99 ? vec3(0, 1, 0) : vec3(1, 0, 0), toEye));
	vec3 up = cross(toEye, right);
	// One the eye is in, or nearly, would only be in the way.
	float reach = away > orbs.Eye.w * 1.5 ? orbs.Eye.w * 1.5 : 0.0;
	vec2 corner = corners[gl_VertexIndex] * reach;
	outWorld = outMiddle + right * corner.x + up * corner.y;
	gl_Position = orbs.ViewProjection * vec4(outWorld, 1.0);
}
