#version 450
#extension GL_GOOGLE_include_directive : require

#include "lens-pass.glsl"

// Warps the scene sample behind each lens; it adds no light. A glow round the
// same point is a `LightEmitter`, drawn afterwards by light-field.frag.

vec2 UvFor(vec3 world) {
	vec4 clip = pass.ViewProjection * vec4(world, 1.0);
	if (!(clip.w > 1e-6)) {
		return vec2(-1.0);
	}
	vec2 ndc = clip.xy / clip.w;
	return vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
}

void main() {
	vec3 eye, ray;
	if (!RayAt(inUv, eye, ray)) {
		outColour = texture(sceneColour, inUv);
		return;
	}
	float surfaceDistance = texture(linearDepth, inUv).r;
	float eyeDepth = dot(pass.CameraDepth, vec4(eye, 1.0));
	float rayForward = dot(pass.CameraDepth.xyz, ray);
	if (!(rayForward > 1e-6)) {
		outColour = texture(sceneColour, inUv);
		return;
	}
	vec2 warpedUv = inUv;

	for (int index = 0; index < int(pass.TimeCount.y); index++) {
		Lens lens = pass.Lenses[index];
		float enter;
		if (!IntersectSphere(eye, ray, lens.CentreRadius.xyz, lens.CentreRadius.w, enter) ||
			surfaceDistance <= eyeDepth + rayForward * enter) {
			continue;
		}

		vec3 toCentre = lens.CentreRadius.xyz - eye;
		float along = dot(toCentre, ray);
		vec3 closest = eye + ray * max(along, 0.0);
		float impact = length(lens.CentreRadius.xyz - closest);
		float outer = lens.CentreRadius.w;
		float inner = lens.AxisXInner.w;
		float transitionOuter = max(mix(inner, outer, lens.AxisYFalloff.w), inner + 0.0001);
		float edge = 1.0 - smoothstep(inner, transitionOuter, impact);
		vec3 radial = lens.CentreRadius.xyz - closest;
		float radialLength = length(radial);
		if (!(radialLength > 1e-6)) {
			continue;
		}
		vec3 sideways = radial / radialLength;
		float swirl = lens.SpinPriority.x * pass.TimeCount.x;
		float spin = clamp(lens.SpinPriority.x, -1.0, 1.0);
		float bend = lens.AxisZStrength.w * edge * edge * 0.14;
		vec3 bentRay = normalize(ray + sideways * bend + cross(ray, sideways) * bend * spin * sin(swirl));
		float forward = dot(pass.CameraDepth.xyz, bentRay);
		if (!(forward > 1e-6)) {
			continue;
		}
		float travel = (surfaceDistance - eyeDepth) / forward;
		if (!(travel > 0.0)) {
			continue;
		}
		vec2 projected = UvFor(eye + bentRay * travel);
		if (any(lessThan(projected, vec2(0.0))) || any(greaterThan(projected, vec2(1.0)))) {
			continue;
		}
		warpedUv = clamp(projected, vec2(0.001), vec2(0.999));
	}

	outColour = vec4(texture(sceneColour, warpedUv).rgb, 1.0);
}
