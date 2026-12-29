// Whether the fade between two levels gives this pixel to the other one.
//
// Interleaved gradient noise. Both levels of a plant read the same value here,
// so together they cover every pixel once.
bool FoliageFaded(uint fade) {
	if (fade == 0u) return false;
	float noise = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
	bool below = noise * 63.0 < float(fade & 63u);
	return below != ((fade & 64u) != 0u);
}

// The same for something that goes and comes in pieces: `lot` is the piece's own number from 0 to 1.
//
// The level that comes in is whole before the first piece of the other one goes. Pieces do not
// fill each other's gaps as the pixels of a pattern do, and a crown would thin out half way.
bool FoliagePieceFaded(uint fade, float lot) {
	if ((fade & 63u) == 0u) return false;
	float gone = float(fade & 63u) / 63.0;
	return (fade & 64u) != 0u ? lot > gone * 2.0 : lot < gone * 2.0 - 1.0;
}

// A lot for a place in a crown: clumps with uneven rims, about `cells` of them to a unit.
float FoliageClumpLot(vec3 place, float cells) {
	vec3 at = place * cells, cell = floor(at), part = at - cell;
	part = part * part * (3.0 - 2.0 * part);
	float sum = 0.0;
	for (int corner = 0; corner < 8; ++corner) {
		vec3 step_ = vec3(corner & 1, corner >> 1 & 1, corner >> 2);
		vec3 share = mix(1.0 - part, part, step_);
		uvec3 own = uvec3(ivec3(cell + step_) + 4096);
		uint hash = own.x * 1597334677u ^ own.y * 3812015801u ^ own.z * 2654435769u;
		hash = (hash ^ (hash >> 15)) * 2246822519u;
		sum += share.x * share.y * share.z * float(hash >> 16) / 65535.0;
	}
	// Means of eight crowd round a half.
	return clamp((sum - 0.5) * 1.9 + 0.5, 0.0, 1.0);
}
