// What a mesh's own channels say about one of its vertices, for the passes that
// draw a plant and the one that bakes its impostor. `editable-attributes.glsl`
// comes first.
//
//   0  linear colour, which may pass one, and how open the vertex is to the sky
//   1  metres of sway and of flutter at scale one in a wind of 10 m/s, where its
//      flutter starts in turns, and its tissue: 1 leaf, 1.06 one with a toothed rim, 1.13
//      the needles of a twig, 1.2 a leaf that is drawn as a spray, 1.35 a spray of lobed leaves, 1.45 a spray of small
//      sprays, 1.49 a bough of leaves that lie any way, 2 petal, and bark by how banded it is, 0 to 0.9, with -0.5 for the ringed stem of a palm and -1 for a skin
//      that is no bark
//   4  what an editable mesh is painted with, over the first
struct FoliagePaint {
	vec4 Colour;
	// One where the vertex takes the plant's tint and lets light through. A petal has next to
	// nothing of both, but enough to be told from bark: it shines as a leaf does.
	float Leaf;
	// The tissue, and -1 for a mesh that does not say.
	float Tissue;
	// Whether `Sway` came with the mesh: metres of lean, metres of shake, turns.
	bool Swayed;
	vec3 Sway;
};

FoliagePaint LoadFoliagePaint(uint vertex) {
	uint base;
	uint channels = FindEditableAttributes(vertex, base);
	FoliagePaint paint = FoliagePaint(vec4(1.0), 1.0, -1.0, false, vec3(0.0));
	if ((channels & 1u) != 0u) paint.Colour = ReadEditableAttribute(base, channels, 0u);
	if ((channels & 16u) != 0u) paint.Colour.rgb *= ReadEditableAttribute(base, channels, 4u).rgb;
	if ((channels & 2u) != 0u) {
		vec4 tissue = ReadEditableAttribute(base, channels, 1u);
		paint.Leaf = tissue.w <= 0.95 ? 0.0 : tissue.w < 1.5 ? 1.0 : 1.0 / 255.0;
		paint.Tissue = tissue.w;
		paint.Swayed = true;
		paint.Sway = tissue.xyz;
	}
	return paint;
}
