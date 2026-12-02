// Light spilling out of one portal mouth: how strongly a seam light-field
// projector lights a receiver, and where in its capture the light is read.
//
// The seam is treated as a textured window: a receiver is projected back onto
// the mouth's plane, the capture is sampled there, and the sample is attenuated
// by distance from the plane, by incidence, and by how far outside the
// rectangle the receiver sits. The cone widens with distance so the pool reads
// as light through an opening rather than a hard-edged projector.
//
// Deferred lighting and the forward portal-capture passes both call this, so a
// room lit through a hole looks the same in the eye's view and in a portal
// picture of that room.
//
// centre: xyz the mouth's centre, w whether the projector is live.
// outward: xyz the unit normal toward the lit room, w the spill range.
// first, second: the mouth's half axes.
// Returns the weight the capture sample is multiplied by (0 outside the spill)
// and writes the capture coordinate to `uv`.
float SeamSpillWeight(
	vec3 world, vec3 normal, vec4 centre, vec4 outward, vec4 first, vec4 second, out vec2 uv
) {
	uv = vec2(0.5);
	if (centre.w < 0.5) {
		return 0.0;
	}
	float range = outward.w;
	vec3 offset = world - centre.xyz;
	float depth = dot(offset, outward.xyz);
	if (depth <= 0.0 || depth >= range) {
		return 0.0;
	}

	vec3 planar = offset - outward.xyz * depth;
	float alongFirst = dot(planar, first.xyz) / max(dot(first.xyz, first.xyz), 1e-4);
	float alongSecond = dot(planar, second.xyz) / max(dot(second.xyz, second.xyz), 1e-4);

	// The 45-degree spread: a receiver one half-axis past the rim is still lit
	// at one half-axis of depth. Sampling clamps to the rectangle, so the rim
	// of the pool repeats the capture's edge rather than the void.
	float spreadFirst = 1.0 + depth / max(length(first.xyz), 1e-3);
	float spreadSecond = 1.0 + depth / max(length(second.xyz), 1e-3);
	float outsideFirst = max(abs(alongFirst) - 1.0, 0.0) / max(spreadFirst - 1.0, 1e-3);
	float outsideSecond = max(abs(alongSecond) - 1.0, 0.0) / max(spreadSecond - 1.0, 1e-3);
	float fade = (1.0 - smoothstep(0.0, 1.0, outsideFirst)) * (1.0 - smoothstep(0.0, 1.0, outsideSecond));
	if (fade <= 0.0) {
		return 0.0;
	}

	uv = vec2(clamp(alongFirst, -1.0, 1.0) * 0.5 + 0.5, 0.5 - clamp(alongSecond, -1.0, 1.0) * 0.5);

	// Incidence is taken from the mouth's centre rather than the nearest rim
	// point: light through a doorway arrives from the whole opening, and the
	// rim direction is parallel to any floor the doorway meets - which would
	// zero exactly the pool a lit door visibly throws.
	float lambert = max(dot(normal, normalize(centre.xyz - world)), 0.0);
	float ratio = depth / range;
	float window = (1.0 - ratio * ratio) * (1.0 - ratio * ratio);
	return lambert * window * fade;
}
