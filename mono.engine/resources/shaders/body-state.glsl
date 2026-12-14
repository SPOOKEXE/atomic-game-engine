// Reading and writing `BODY_STATE_WORDS`, the array a shader binds the state
// buffer as. Packed rows are 8 words and full ones 16.
//
// Packed: position as 21 bits an axis of the field's box with the live bit
// above, a smallest-three rotation, traits, six half floats, the expiry.

bool BodyAlive(uint slot) {
	uint at = slot * StateStride();
	return StateStride() == 16u ? BODY_STATE_WORDS[at + 14u] != 0u : (BODY_STATE_WORDS[at + 1u] >> 31u) != 0u;
}

BodyState LoadBody(uint slot) {
	BodyState s;
	uint at = slot * StateStride();
	if (StateStride() == 16u) {
		s.Position = uintBitsToFloat(uvec3(BODY_STATE_WORDS[at], BODY_STATE_WORDS[at + 1u], BODY_STATE_WORDS[at + 2u]));
		s.Rotation = uintBitsToFloat(uvec4(
			BODY_STATE_WORDS[at + 3u], BODY_STATE_WORDS[at + 4u], BODY_STATE_WORDS[at + 5u], BODY_STATE_WORDS[at + 6u]
		));
		s.Linear = uintBitsToFloat(uvec3(BODY_STATE_WORDS[at + 7u], BODY_STATE_WORDS[at + 8u], BODY_STATE_WORDS[at + 9u]));
		s.Angular =
			uintBitsToFloat(uvec3(BODY_STATE_WORDS[at + 10u], BODY_STATE_WORDS[at + 11u], BODY_STATE_WORDS[at + 12u]));
		UnpackTraits(BODY_STATE_WORDS[at + 13u], s);
		s.Alive = BODY_STATE_WORDS[at + 14u] != 0u;
		s.Expiry = BODY_STATE_WORDS[at + 15u];
		return s;
	}
	uint a = BODY_STATE_WORDS[at], b = BODY_STATE_WORDS[at + 1u];
	uvec3 cell = uvec3(a & 0x1FFFFFu, a >> 21u | (b & 0x3FFu) << 11u, b >> 10u & 0x1FFFFFu);
	s.Position = (vec3(cell) / POSITION_STEPS * 2.0 - 1.0) * body.Half.xyz;
	s.Alive = (b >> 31u) != 0u;
	s.Rotation = UnpackRotation(BODY_STATE_WORDS[at + 2u], BODY_STATE_WORDS[at + 3u]);
	UnpackTraits(BODY_STATE_WORDS[at + 3u], s);
	vec2 u = unpackHalf2x16(BODY_STATE_WORDS[at + 4u]), v = unpackHalf2x16(BODY_STATE_WORDS[at + 5u]),
		 w = unpackHalf2x16(BODY_STATE_WORDS[at + 6u]);
	s.Linear = vec3(u, v.x);
	s.Angular = vec3(v.y, w);
	s.Expiry = BODY_STATE_WORDS[at + 7u];
	return s;
}

#ifdef BODY_STATE_WRITES
void StoreBody(uint slot, BodyState s) {
	uint at = slot * StateStride();
	if (StateStride() == 16u) {
		for (uint axis = 0u; axis < 3u; axis++) {
			BODY_STATE_WORDS[at + axis] = floatBitsToUint(s.Position[axis]);
			BODY_STATE_WORDS[at + 7u + axis] = floatBitsToUint(s.Linear[axis]);
			BODY_STATE_WORDS[at + 10u + axis] = floatBitsToUint(s.Angular[axis]);
		}
		for (uint axis = 0u; axis < 4u; axis++)
			BODY_STATE_WORDS[at + 3u + axis] = floatBitsToUint(s.Rotation[axis]);
		BODY_STATE_WORDS[at + 13u] = PackTraits(s);
		BODY_STATE_WORDS[at + 14u] = s.Alive ? 1u : 0u;
		BODY_STATE_WORDS[at + 15u] = s.Expiry;
		return;
	}
	uvec3 cell = uvec3(round(clamp(s.Position / body.Half.xyz * 0.5 + 0.5, 0.0, 1.0) * POSITION_STEPS));
	BODY_STATE_WORDS[at] = cell.x | cell.y << 21u;
	BODY_STATE_WORDS[at + 1u] = cell.y >> 11u | cell.z << 10u | (s.Alive ? 1u << 31u : 0u);
	uint first, second;
	PackRotation(s.Rotation, first, second);
	BODY_STATE_WORDS[at + 2u] = first;
	BODY_STATE_WORDS[at + 3u] = second | PackTraits(s);
	// The largest a half float holds.
	vec3 linear = clamp(s.Linear, -65000.0, 65000.0), angular = clamp(s.Angular, -65000.0, 65000.0);
	BODY_STATE_WORDS[at + 4u] = packHalf2x16(linear.xy);
	BODY_STATE_WORDS[at + 5u] = packHalf2x16(vec2(linear.z, angular.x));
	BODY_STATE_WORDS[at + 6u] = packHalf2x16(angular.yz);
	BODY_STATE_WORDS[at + 7u] = s.Expiry;
}
#endif
