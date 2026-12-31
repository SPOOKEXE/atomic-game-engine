#version 450

// The depth of a scene in a picture of another size: each pixel takes the one texel of the scene
// that it shows, for a blend of a near and a far depth is a surface nowhere.

layout(set = 2, binding = 0) uniform sampler2D sceneZ;

layout(set = 3, binding = 0) uniform Fit {
	vec4 TexelsPerPixel; // of the scene, whose depth may be made larger than it
}
fit;

void main() {
	gl_FragDepth = texelFetch(sceneZ, ivec2(gl_FragCoord.xy * fit.TexelsPerPixel.xy), 0).r;
}
