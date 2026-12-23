#version 450
#extension GL_GOOGLE_include_directive : require

// Adornment lines as camera-facing quads, and adornment faces as they are.
//
// One record per instance and six vertices each, pulled from the buffer
// `AdornmentBatch` packs. Lines expand here rather than on the CPU so a moving
// camera uploads nothing.

#include "adornment.glsl"

struct Record {
	vec3 A;
	// The line's width in studs, or negative for a face.
	float Thickness;
	vec3 B;
	// RGBA8, red in the low byte.
	uint Colour;
	vec3 C;
	uint AlwaysOnTop;
	vec3 D;
	uint Unused;
};

layout(set = 0, binding = 0, std430) readonly buffer Records {
	Record rows[];
} records;

layout(set = 1, binding = 0) uniform Frame {
	mat4 ViewProjection;
	// xyz: the eye. w: the studs one pixel covers at a depth of one.
	vec4 Eye;
	// x: what a share of the distance to the eye is worth: less where the eye of a
	// picture with parallel rays stands far behind it.
	vec4 Pull;
} frame;

layout(location = 0) out vec4 outColour;
layout(location = 1) out vec2 outEdge;
layout(location = 2) flat out uint outAlwaysOnTop;

void main() {
	Record record = records.rows[gl_InstanceIndex];
	// The two triangles 0 1 2 and 0 2 3 of a quad wound around its rim.
	const int corners[6] = int[](0, 1, 2, 0, 2, 3);
	int index = corners[gl_VertexIndex];

	vec3 world;
	if (record.Thickness < 0.0) {
		world = index == 0 ? record.A : index == 1 ? record.B : index == 2 ? record.C : record.D;
		// Far inside its own edge, so the whole face is covered.
		outEdge = vec2(0.0, 1.0);
	} else {
		float along = index == 1 || index == 2 ? 1.0 : 0.0;
		float side = index < 2 ? -1.0 : 1.0;
		vec3 end = along < 0.5 ? record.A : record.B;
		float depth = (frame.ViewProjection * vec4(end, 1.0)).w;
		AdornmentCorner corner = AdornmentLineCorner(
			record.A, record.B, record.Thickness, frame.Eye.xyz, depth, frame.Eye.w, along, side
		);
		world = corner.World;
		outEdge = vec2(corner.Across, corner.HalfWidth);
	}

	outColour = unpackUnorm4x8(record.Colour);
	outAlwaysOnTop = record.AlwaysOnTop;
	gl_Position = frame.ViewProjection * vec4(mix(world, frame.Eye.xyz, ADORNMENT_DEPTH_PULL * frame.Pull.x), 1.0);
}
