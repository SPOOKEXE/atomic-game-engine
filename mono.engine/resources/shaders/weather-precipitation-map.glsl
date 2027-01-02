#ifndef WEATHER_PRECIPITATION_MAP_GLSL
#define WEATHER_PRECIPITATION_MAP_GLSL

// The camera-local map `weather-precipitation.comp` fills: columns on the canonical cell centres
// round a particle field, a few heights each, two rows a node:
//
//   liquid, snow and hail in mm/h, then hail rate times its diameter in metres
//   wind in metres per second, w unused

// Terminal speed of a hailstone; mirrors `weather::HailFallSpeed`.
float WeatherHailSpeed(float diameterMetres) { return 114.5 * sqrt(max(diameterMetres, 0.0)); }

struct PrecipitationMap {
	// World position of the first node, then metres between columns.
	vec4 Origin;
	// Columns along X and along Z, heights, metres between heights. W over zero is weather that is
	// alike everywhere, without nodes: xyz here is its wind and `Origin` its rates.
	vec4 Shape;
};

uint PrecipitationNode(PrecipitationMap map, uvec3 node) {
	return node.x + uint(map.Shape.x) * (node.z + uint(map.Shape.x) * node.y);
}

vec3 PrecipitationNodeMetres(PrecipitationMap map, uvec3 node) {
	return map.Origin.xyz + vec3(node) * vec3(map.Origin.w, map.Shape.z, map.Origin.w);
}

#ifdef WEATHER_PRECIPITATION_ROWS
struct LocalPrecipitation {
	// Liquid, snow and hail in mm/h.
	vec3 Rates;
	float HailDiameterMetres;
	vec3 WindMetresPerSecond;
};

// The map between its nodes, held beyond its edges. Blending columns turns the hard side of a
// canonical cell into a curtain one cell wide.
LocalPrecipitation PrecipitationAt(PrecipitationMap map, vec3 worldMetres) {
	if (map.Shape.w > 0.0) return LocalPrecipitation(map.Origin.xyz, 0.0, map.Shape.xyz);
	vec3 last = vec3(map.Shape.x, map.Shape.y, map.Shape.x) - 1.0;
	vec3 at = clamp((worldMetres - map.Origin.xyz) / vec3(map.Origin.w, map.Shape.z, map.Origin.w), vec3(0.0), last);
	vec3 low = min(floor(at), last - 1.0), fraction = at - low;
	vec4 falling = vec4(0.0), wind = vec4(0.0);
	for (uint corner = 0u; corner < 8u; ++corner) {
		uvec3 offset = uvec3(corner & 1u, (corner >> 1u) & 1u, corner >> 2u);
		vec3 weights = mix(1.0 - fraction, fraction, vec3(offset));
		float weight = weights.x * weights.y * weights.z;
		uint node = PrecipitationNode(map, uvec3(low) + offset) * 2u;
		falling += WEATHER_PRECIPITATION_ROWS[node] * weight;
		wind += WEATHER_PRECIPITATION_ROWS[node + 1u] * weight;
	}
	return LocalPrecipitation(falling.xyz, falling.z > 0.0 ? falling.w / falling.z : 0.0, wind.xyz);
}
#endif

#endif
