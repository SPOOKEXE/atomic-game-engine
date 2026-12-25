// A number for the leaf a vertex belongs to, for `foliage-spray.glsl`. It is read flat, and
// both triangles of a leaf begin with the same vertex.
float FoliageSprayId(int vertex) {
	return float(vertex & 1023) * 0.0117;
}
