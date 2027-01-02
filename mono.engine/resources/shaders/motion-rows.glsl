// Where the rows that moved were last frame, for the `velocity` node's vertex
// stages. Packed by `RowMotion::End` in TemporalViews.cpp.
//
// Words: for each of two tables the first slot it covers, how many it covers and
// the word it starts at; the word the rows start at and the word last frame's
// joints start at. Then the tables, one row index a slot, ~0 for a row that stood
// still; then thirteen words a row, last frame's joints and what the authored `Vertex`
// of those rows read. The first table is by resident slot and the
// second by row of the level plan, and `motion.Table` says which a draw's slots are.
//
// For device bodies and the points of groups the buffer is instead the instance rows they
// were last drawn from, slot by slot, and `motion.Table` is `MOTION_BODIES`.

#include "body-row.glsl"
#include "eye-place.glsl"

const uint MOTION_BODIES = 0xFFFFFFFFu;
const uint MOTION_VALUES = 0xFFFFFFFEu;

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
	// The word in `motionRows` its authored `Vertex` read from, `MOTION_VALUES` for what
	// the pass brought, or ~0.
	uint Values;
	// The last word of the row, which `Vertex` reads too.
	uint Point;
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

layout(set = 1, binding = 0) uniform Motion {
	// What the depth was drawn with, jitter and all.
	mat4 Drawn;
	// This frame's camera and the last one's, neither jittered.
	mat4 Current;
	mat4 Previous;
	// x: the word the header of this draw's table starts at, or `MOTION_BODIES`; a
	// `MotionTable`. y: whether `Before` says what the draw's `Vertex` read last frame.
	// z: with `MOTION_BODIES`, how far past a slot its row of then is, round the end.
	uvec4 Table;
	PassAnchor DrawnAnchor;
	PassAnchor CurrentAnchor;
	PassAnchor PreviousAnchor;
	// `VertexValues` in RenderTypes.hpp.
	vec4 Before[6];
} motion;

// @param slot A slot of the table `motion.Table` names.
// @param last The last word of the row drawn now, read for a device body.
// @return False for a row that has not moved, or was not there.
bool LoadPreviousRow(uint slot, uint last, out PreviousRow previous) {
	uint table = motion.Table.x;
	previous.Point = last;
	if (table == MOTION_BODIES) {
		uint body = (slot + motion.Table.z) * GPU_INSTANCE_WORDS;
		if ((last & BODY_ARRIVED) != 0u || motionRows.words[body + 19u] == 0u) return false;
		previous.Position = MotionVector(body);
		previous.Rotation = MotionQuaternion(body + 4u);
		previous.Scale = MotionVector(body + 8u);
		previous.Joints = previous.Deformed = 0xFFFFFFFFu;
		previous.Values = motion.Table.y != 0u ? MOTION_VALUES : 0xFFFFFFFFu;
		previous.Point = motionRows.words[body + 19u];
		return true;
	}
	uint first = motionRows.words[table];
	uint entry = slot - first;
	if (slot < first || entry >= motionRows.words[table + 1u]) return false;
	uint row = motionRows.words[motionRows.words[table + 2u] + entry];
	if (row == 0xFFFFFFFFu) return false;
	uint at = motionRows.words[6] + row * 13u;
	previous.Position = MotionVector(at);
	previous.Joints = motionRows.words[at + 3u];
	previous.Scale = MotionVector(at + 4u);
	previous.Deformed = motionRows.words[at + 7u];
	previous.Rotation = MotionQuaternion(at + 8u);
	previous.Values = motionRows.words[at + 12u];
	if (previous.Joints != 0xFFFFFFFFu) previous.Joints += motionRows.words[7];
	return true;
}

#ifdef AUTHORED_VERTEX
vec4 MotionValue(uint word) {
	return vec4(MotionVector(word), uintBitsToFloat(motionRows.words[word + 3u]));
}

// Gives the author's Vertex what it read last frame, where that is known.
void LoadPreviousValues(PreviousRow previous) {
	uint word = previous.Values;
	enginePoint = previous.Point;
	if (word == 0xFFFFFFFFu) return;
	if (word == MOTION_VALUES) {
		lighting.Parameter0 = motion.Before[0];
		lighting.Parameter1 = motion.Before[1];
		lighting.Parameter2 = motion.Before[2];
		lighting.Parameter3 = motion.Before[3];
		lighting.ParameterState = motion.Before[4];
		lighting.View = motion.Before[5];
		ReadVertexParameters();
		return;
	}
	lighting.Parameter0 = MotionValue(word);
	lighting.Parameter1 = MotionValue(word + 4u);
	lighting.Parameter2 = MotionValue(word + 8u);
	lighting.Parameter3 = MotionValue(word + 12u);
	lighting.ParameterState = MotionValue(word + 16u);
	lighting.View = MotionValue(word + 20u);
	ReadVertexParameters();
}
#endif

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
