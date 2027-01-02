#version 450
#extension GL_GOOGLE_include_directive : require

// Metres along the view to a far side of painted water. The blend unit keeps the nearest of
// them, which is where sight that goes into the water comes out of it.

#include "water-common.glsl"

layout(location = 0) in vec3 inWorld;

layout(location = 0) out vec4 outBack;

layout(set = 3, binding = 0) uniform View {
	WaterView Row;
} view;

void main() {
	outBack = vec4(clamp(dot(view.Row.CameraDepth, vec4(inWorld, 1.0)), 0.0, 60000.0));
}
