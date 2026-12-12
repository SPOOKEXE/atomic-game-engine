#version 450
#extension GL_GOOGLE_include_directive : require

#include "lens-pass.glsl"

// Adds each `LightEmitter` glow over the finished scene. It never moves a scene
// sample; lenses have already warped the image when this pass runs.
//
// Per field: CentreRadius.w is the reach, AxisXInner.w the surface radius (zero
// for a volume glow), AxisZStrength.w the brightness and the packed tint is the
// colour. The glow follows the ray's closest approach to the centre, so a
// surface field reads as a ring round its parent from every direction.

void main() {
	vec3 scene = texture(sceneColour, inUv).rgb;
	vec3 eye, ray;
	if (!RayAt(inUv, eye, ray)) {
		outColour = vec4(scene, 1.0);
		return;
	}
	float surfaceDistance = texture(linearDepth, inUv).r;
	float eyeDepth = dot(pass.CameraDepth, vec4(eye, 1.0));
	float rayForward = dot(pass.CameraDepth.xyz, ray);
	vec3 emission = vec3(0.0);

	for (int index = 0; index < int(pass.TimeCount.y); index++) {
		Lens field = pass.Lenses[index];
		float enter;
		// Geometry in front of the field hides it.
		if (!IntersectSphere(eye, ray, field.CentreRadius.xyz, field.CentreRadius.w, enter) ||
			surfaceDistance <= eyeDepth + rayForward * enter) {
			continue;
		}

		vec3 closest = eye + ray * max(dot(field.CentreRadius.xyz - eye, ray), 0.0);
		float impact = length(field.CentreRadius.xyz - closest);
		float outer = field.CentreRadius.w;
		float inner = field.AxisXInner.w;
		float edge = 1.0 - smoothstep(inner, max(outer, inner + 0.0001), impact);
		float glow = exp(-abs(impact - inner) / max(outer - inner, 0.05) * 7.0) * edge;
		if (inner > 0.0) {
			// Dark inside the surface, so the parent's silhouette stays clean.
			glow *= smoothstep(inner * 0.78, inner, impact);
		}
		emission += LensColour(field) * glow * field.AxisZStrength.w;
	}

	outColour = vec4(scene + emission, 1.0);
}
