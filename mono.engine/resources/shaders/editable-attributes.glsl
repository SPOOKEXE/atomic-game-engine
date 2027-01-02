// The float4 channels of an editable mesh, read by vertex id: four free ones for shaders,
// and the colour each vertex is painted with (`assets::MeshData::PAINT`).
//
// `render::MeshTable::Attributes` lays the words out: a range count, the word
// the values start at, one `{first vertex, vertex count, first record, mask}`
// row per mesh with channels, sorted by first vertex, then the values. A record
// is one channel of one vertex, four floats, and a vertex has one for each bit of
// its mesh's mask, lowest first. A vertex outside every range, or a channel its
// mask leaves out, reads as zero.
#ifndef EDITABLE_ATTRIBUTES_BINDING
#define EDITABLE_ATTRIBUTES_BINDING 4
#endif
layout(set = 0, binding = EDITABLE_ATTRIBUTES_BINDING, std430) readonly buffer EditableAttributeWords {
	uint words[];
}
editableAttributes;

// Finds a vertex's records: the word they start at, and which channels it has.
// Zero when it has none.
uint FindEditableAttributes(uint vertex, out uint base) {
	base = 0u;
	uint low = 0u;
	uint high = editableAttributes.words[0];
	while (low < high) {
		uint middle = (low + high) / 2u;
		uint row = 2u + middle * 4u;
		uint first = editableAttributes.words[row];
		if (vertex < first) {
			high = middle;
			continue;
		}
		uint local = vertex - first;
		if (local >= editableAttributes.words[row + 1u]) {
			low = middle + 1u;
			continue;
		}
		uint mask = editableAttributes.words[row + 3u];
		base = editableAttributes.words[1] +
			(editableAttributes.words[row + 2u] + local * uint(bitCount(mask))) * 4u;
		return mask;
	}
	return 0u;
}

// One channel that `mask` holds, of the vertex `base` was found for.
vec4 ReadEditableAttribute(uint base, uint mask, uint channel) {
	uint at = base + uint(bitCount(mask & ((1u << channel) - 1u))) * 4u;
	return uintBitsToFloat(uvec4(
		editableAttributes.words[at],
		editableAttributes.words[at + 1u],
		editableAttributes.words[at + 2u],
		editableAttributes.words[at + 3u]
	));
}

// @return The paint, which the colour of the surface is multiplied by.
vec3 LoadEditableAttributes(uint vertex, out vec4 channels[4]) {
	uint base;
	uint mask = FindEditableAttributes(vertex, base);
	for (uint channel = 0u; channel < 4u; channel++)
		channels[channel] = (mask & (1u << channel)) != 0u
			? ReadEditableAttribute(base, mask, channel)
			: vec4(0.0);
	return (mask & 16u) != 0u ? ReadEditableAttribute(base, mask, 4u).rgb : vec3(1.0);
}
