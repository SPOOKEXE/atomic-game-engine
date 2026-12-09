// The post-skin stage's output as the vertex stages read it. A draw whose skin
// word has its top bit set is a deformed part: the rest of the word names its
// record in the frame's deformed draw buffer, and its vertices come from there
// already skinned and deformed, in the instance's mesh space, with their four
// attribute channels. Paired with `MeshDeformStage.cpp`.
//
// Rows are uvec4: row 0 holds the record count, row 1 + r record r as
// `{first data row, first mesh-table vertex, vertex count, 0}`, and each vertex
// six rows: position, normal, then the four channels.

layout(set = 0, binding = 5, std430) readonly buffer DeformedRows {
	uvec4 rows[];
}
deformedRows;

// Overrides position, normal and channels from the deformed draw buffer, or
// returns false for a draw the stage did not deform.
bool LoadDeformedVertex(uint vertex, inout vec3 position, inout vec3 normal, inout vec4 channels[4]) {
	uint word = InstanceSkinWord();
	if (!InstanceDeformed(word)) return false;
	uvec4 record = deformedRows.rows[1u + (word & 0x7FFFFFFFu)];
	uint local = vertex - record.y;
	if (local >= record.z) return false;
	uint at = record.x + local * 6u;
	position = uintBitsToFloat(deformedRows.rows[at].xyz);
	normal = uintBitsToFloat(deformedRows.rows[at + 1u].xyz);
	for (uint channel = 0u; channel < 4u; channel++)
		channels[channel] = uintBitsToFloat(deformedRows.rows[at + 2u + channel]);
	return true;
}
