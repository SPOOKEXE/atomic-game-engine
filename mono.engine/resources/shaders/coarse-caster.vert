#version 450
#extension GL_GOOGLE_include_directive : require

// A coarse copy of a mesh in a map of the sun, from the same resident row the mesh is
// drawn from. See `CasterShapes.hpp`.

layout(location = 0) in vec3 inPosition;

#include "instance.glsl"
#include "shadow-caster.glsl"

void main() {
	InstanceRow instance = LoadInstance();
	vec3 centre = InstancePosition(instance);
	gl_Position = CasterPosition(
		InstanceWorldPosition(InstanceRotation(instance), InstanceScale(instance), centre, inPosition), centre
	);
}
