#version 450
layout(location = 0) in vec4 inPositionLayer;
layout(location = 1) in vec4 inVelocityAge;
layout(set = 1, binding = 0) uniform Frame {
	mat4 ViewProjection;
	vec4 CameraRight, CameraUp, CameraForward, Centre, Options;
	vec4 Colours[3];
	vec4 Sizes;
} frame;
layout(location = 0) out vec2 outTexCoord;
layout(location = 1) out vec4 outColour;
layout(location = 2) out vec3 outWorldPosition;
void main() {
	uint layer = uint(max(inPositionLayer.w, 0.0));
	float depth = dot(inPositionLayer.xyz - frame.Centre.xyz, frame.CameraForward.xyz);
	int slice = int(floor(clamp(depth / max(frame.Centre.w, 1.0) * 0.5 + 0.5, 0.0, 0.999999) * 12.0));
	// A slice below zero is all of them.
	if (layer >= 3u || (uint(frame.Options.y) & (1u << layer)) == 0u || (frame.Options.x >= 0.0 && slice != int(frame.Options.x))) {
		gl_Position = vec4(-4.0, -4.0, 0.0, 1.0); outColour = vec4(0.0); outTexCoord = vec2(0.0); outWorldPosition = inPositionLayer.xyz; return;
	}
	vec2 corner = vec2((gl_VertexIndex & 1) == 0 ? -0.5 : 0.5, (gl_VertexIndex & 2) == 0 ? -0.5 : 0.5);
	vec3 right = frame.CameraRight.xyz, up = frame.CameraUp.xyz;
	float width = frame.Sizes[layer];
	// Sized hail carries a quarter of its scale in the layer's fraction.
	float scale = fract(inPositionLayer.w) * 4.0;
	if (scale > 0.0) width *= scale;
	float height = width;
	// Weather uses the same generic population. Its first group is a short
	// velocity-aligned liquid streak; authored groups keep their square billboards.
	if (frame.Options.z > 0.0 && layer == 0u) {
		vec3 projected = inVelocityAge.xyz - frame.CameraForward.xyz * dot(inVelocityAge.xyz, frame.CameraForward.xyz);
		float squared = dot(projected, projected);
		if (squared > 0.000001) {
			up = projected * inversesqrt(squared);
			right = normalize(cross(frame.CameraForward.xyz, up));
			height = max(width, min(length(inVelocityAge.xyz) * 0.04, 0.6));
		}
	}
	vec3 world = inPositionLayer.xyz + right * corner.x * width + up * corner.y * height;
	// The top of a picture is where v is 0, so a hook sees it upright.
	outTexCoord = vec2(corner.x, -corner.y) + 0.5; outColour = frame.Colours[layer]; outWorldPosition = world;
	if (frame.Options.z > 0.0 && frame.Options.w > 0.0) {
		outColour.a *= clamp(1.0 - distance(inPositionLayer.xyz, frame.Centre.xyz) / frame.Options.w, 0.0, 1.0);
	}
	gl_Position = frame.ViewProjection * vec4(world, 1.0);
}
