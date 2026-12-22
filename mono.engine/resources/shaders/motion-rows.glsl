// Where the rows that moved were last frame, for the `velocity` node's vertex
// stages. Packed by `RowMotion::End` in TemporalViews.cpp.
//
// Words: the first resident slot the table covers, how many it covers, the word
// the rows start at and the word last frame's joints start at; then one row
// index a slot, ~0 for a row that stood still; then twelve words a row.

layout(set = 0, binding = 6, std430) readonly buffer MotionRows {
	uint words[];
}
motionRows;

// Last frame's deformed draw buffer, laid out as `deformed-mesh.glsl` says.
layout(set = 0, binding = 7, std430) readonly buffer PreviousDeformedRows {
	uvec4 rows[];
}
previousDeformedRows;

struct PreviousRow {
	vec3 Position;
	// The first word of its joints in `motionRows`, or ~0.
	uint Joints;
	vec3 Scale;
	// Its record in `previousDeformedRows`, or ~0.
	uint Deformed;
	vec4 Rotation;
};

vec3 MotionVector(uint word) {
	return uintBitsToFloat(
		uvec3(motionRows.words[word], motionRows.words[word + 1u], motionRows.words[word + 2u])
	);
}

vec4 MotionQuaternion(uint word) {
	return DecodePackedRotation(uvec4(
		motionRows.words[word],
		motionRows.words[word + 1u],
		motionRows.words[word + 2u],
		motionRows.words[word + 3u]
	));
}

// @return False for a row that has not moved.
bool LoadPreviousRow(uint slot, out PreviousRow previous) {
	uint entry = slot - motionRows.words[0];
	if (slot < motionRows.words[0] || entry >= motionRows.words[1]) return false;
	uint row = motionRows.words[4u + entry];
	if (row == 0xFFFFFFFFu) return false;
	uint at = motionRows.words[2] + row * 12u;
	previous.Position = MotionVector(at);
	previous.Joints = motionRows.words[at + 3u];
	previous.Scale = MotionVector(at + 4u);
	previous.Deformed = motionRows.words[at + 7u];
	previous.Rotation = MotionQuaternion(at + 8u);
	if (previous.Joints != 0xFFFFFFFFu) previous.Joints += motionRows.words[3];
	return true;
}

// A mesh vertex under last frame's joints.
vec3 PreviousSkin(PreviousRow previous, uvec4 joints, vec4 weights, vec3 position) {
	float total = dot(weights, vec4(1.0));
	if (previous.Joints == 0xFFFFFFFFu || total <= 0.0) return position;
	vec3 skinned = vec3(0.0);
	for (uint influence = 0u; influence < 4u; influence++) {
		if (weights[influence] <= 0.0) continue;
		uint word = previous.Joints + joints[influence] * GPU_JOINT_WORDS;
		skinned += (RotateByQuaternion(MotionQuaternion(word + 3u), position) + MotionVector(word)) *
			weights[influence];
	}
	return skinned / total;
}

// Overrides `position` with last frame's deformed vertex when there is one.
bool PreviousDeformedVertex(PreviousRow previous, uint vertex, inout vec3 position) {
	if (previous.Deformed == 0xFFFFFFFFu) return false;
	uvec4 record = previousDeformedRows.rows[1u + previous.Deformed];
	uint local = vertex - record.y;
	if (local >= record.z) return false;
	position = uintBitsToFloat(previousDeformedRows.rows[record.x + local * 6u].xyz);
	return true;
}

layout(set = 1, binding = 0) uniform Motion {
	// What the depth was drawn with, jitter and all.
	mat4 Drawn;
	// This frame's camera and the last one's, neither jittered.
	mat4 Current;
	mat4 Previous;
} motion;
