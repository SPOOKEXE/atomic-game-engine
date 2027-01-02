// What the passes over an `InstanceGroup` share: chance, as `InstanceGroup.hpp` has
// it, and turns. `src/groups/InstanceGroups.cpp` packs what they read.

// `scene::HIDDEN_INSTANCE_POINT`, and a point that is none of the group's meshes.
const uint GROUP_NOBODY = 0xFFFFFFFFu;
// `scene::MAX_INSTANCE_MESHES` and `scene::LOD_LEVELS`.
const uint GROUP_MESHES = 32u;
const uint GROUP_LEVELS = 4u;

// `scene::InstanceChance`.
const uint CHANCE_MESH = 0u, CHANCE_SCALE = 1u, CHANCE_SHADE = 2u, CHANCE_OWN = 3u;

uint GroupRandom(uint point, uint seed, uint what) {
	uint word = point * 0x9E3779B1u ^ (seed + what * 0x632BE5ABu) * 0x85EBCA77u;
	word = (word ^ (word >> 15u)) * 0x2C1B3C6Du;
	word = (word ^ (word >> 12u)) * 0x297A2D39u;
	return word ^ (word >> 15u);
}

float GroupShare(uint word) {
	return float(word >> 8u) * (1.0 / 16777216.0);
}

vec3 GroupRotate(vec4 turn, vec3 way) {
	vec3 twice = 2.0 * cross(turn.xyz, way);
	return way + turn.w * twice + cross(turn.xyz, twice);
}

// The turn `b` and then `a`.
vec4 GroupMultiply(vec4 a, vec4 b) {
	return vec4(a.w * b.xyz + b.w * a.xyz + cross(a.xyz, b.xyz), a.w * b.w - dot(a.xyz, b.xyz));
}
