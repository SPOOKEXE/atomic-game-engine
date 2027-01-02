#include "scene-depth.glsl"
vec3 FromEye(vec2 uv, float depth) {
	vec4 point = pass.ClipToEye * vec4(uv, depth, 1.0);
	return point.xyz / point.w;
}
void main() {
	outColour = vec4(FromEye(inUv, DEPTH_NEAR), 1.0);
}
