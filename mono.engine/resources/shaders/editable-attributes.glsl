// Free float4 shader channels of an editable mesh, read by vertex id.
//
// `render::MeshTable::Attributes` lays the words out: a range count, the word
// the values start at, one `{first vertex, vertex count, first record, mask}`
// row per mesh with channels, sorted by first vertex, then sixteen floats per
// record. A vertex outside every range, or a channel its mask leaves out,
// reads as zero.
#ifndef EDITABLE_ATTRIBUTES_BINDING
#define EDITABLE_ATTRIBUTES_BINDING 4
#endif
layout(set = 0, binding = EDITABLE_ATTRIBUTES_BINDING, std430) readonly buffer EditableAttributeWords {
	uint words[];
}
editableAttributes;

// Finds a vertex's record: the word it starts at, and which channels it has.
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
		base = editableAttributes.words[1] + (editableAttributes.words[row + 2u] + local) * 16u;
		return editableAttributes.words[row + 3u];
	}
	return 0u;
}

vec4 ReadEditableAttribute(uint base, uint channel) {
	uint at = base + channel * 4u;
	return uintBitsToFloat(uvec4(
		editableAttributes.words[at],
		editableAttributes.words[at + 1u],
		editableAttributes.words[at + 2u],
		editableAttributes.words[at + 3u]
	));
}

void LoadEditableAttributes(uint vertex, out vec4 channels[4]) {
	uint base;
	uint mask = FindEditableAttributes(vertex, base);
	for (uint channel = 0u; channel < 4u; channel++)
		channels[channel] = (mask & (1u << channel)) != 0u ? ReadEditableAttribute(base, channel) : vec4(0.0);
}
