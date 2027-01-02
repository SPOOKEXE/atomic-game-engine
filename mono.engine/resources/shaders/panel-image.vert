#version 450

// A corner of an editor panel's image, for `panel-image.frag`. The vertices and the
// constants are those of Dear ImGui's SDL GPU backend.

layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec4 inColour;

layout(location = 0) out vec2 outUv;
layout(location = 1) out vec4 outColour;

layout(set = 1, binding = 0) uniform Panel {
	vec2 Scale;
	vec2 Translate;
} panel;

void main() {
	outUv = inUv;
	outColour = inColour;
	const vec2 place = inPosition * panel.Scale + panel.Translate;
	gl_Position = vec4(place.x, -place.y, 0.0, 1.0);
}
