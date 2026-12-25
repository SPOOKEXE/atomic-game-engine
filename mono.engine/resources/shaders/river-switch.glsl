// Where a river stops being a body of water and becomes paint on the ground.
//
// The ground's cells grow with the distance, and once they are as wide as a stream its bed
// lies between two of them and the water under the ground. So the narrowest streams change
// first. The water goes only when the paint is there, so no distance has neither, and it is
// gone before the reach of real water ends.
//
// `terrain-cover.glsl` paints by it and `water-surface.frag` fades by it. A test reads it as
// C++, so it keeps to what both languages have.

// Metres from the eye at which the widest rivers change. 1.1 of it is inside
// `render::OCEAN_REACH_METRES`. `render::RIVER_SWITCH_LAST` is the same.
const float RIVER_SWITCH_LAST = 3720.0f;

// x the share of the paint, y that of the real water.
//
// @param width     Metres from bank to bank, before the bays in them.
// @param fromEye   From where the ground is drawn from.
// @param perMetre  Metres from the eye for each metre of width, `scene::RiverSwitchMetres`.
//                  0 where the ground has no painted rivers.
vec2 RiverSwitch(float width, vec3 fromEye, float perMetre) {
	if (perMetre <= 0.0f) return vec2(0.0f, 1.0f);
	// Along the widest axis, as the ground picks its cells.
	float away = max(max(abs(fromEye.x), abs(fromEye.y)), abs(fromEye.z));
	float share = away / max(min(width * perMetre, RIVER_SWITCH_LAST), 1.0f);
	return vec2(smoothstep(0.8f, 1.0f, share), 1.0f - smoothstep(0.95f, 1.1f, share));
}
