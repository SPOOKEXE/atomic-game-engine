// The shell of clouds round a planet, as `PlanetCloudRows` in `render/src/sky/PlanetClouds.hpp` fills it.
#ifndef PLANET_CLOUD_ROWS_GLSL
#define PLANET_CLOUD_ROWS_GLSL

struct PlanetCloudShell {
	// The rows that turn a way out of the planet into the frame the wind carries the weather in.
	vec4 Turn[3];
	// For each size of noise xyz the eye within its tile, 0 to 1, and w one over the metres of a tile.
	// The eye is worked out in doubles, so a cloud stays where it is wherever the world's origin lies.
	vec4 Cells[4];
	// Metres over the zero height: the base, how thick fair clouds are, the highest top and the veils.
	vec4 Heights;
	// How much a metre takes away, how ragged the edges are, metres of a texel of the cover, and
	// the `CloudComputeShader`.
	vec4 Look;
	// rgb the colour, w how far light spreads.
	vec4 Colour;
	// The heights over which `planet-cloud-shadow.comp` keeps the depth toward the sun.
	vec4 Levels;
	// What the wettest cloud drops, in millimetres an hour, the mean degrees at the zero height, and how much
	// of that comes down where it snows.
	vec4 Rain;
};

#endif
