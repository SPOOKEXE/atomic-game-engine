#version 450

// Puts one layer's material into its slice of the ground's two arrays, whatever
// size and format its maps have. With a pipeline of one target it copies the first map alone,
// which is how the array of what layers scatter is filled.
layout(location = 0) in vec2 inTexCoord;

layout(location = 0) out vec4 outColour;
layout(location = 1) out vec4 outRelief;

layout(set = 2, binding = 0) uniform sampler2D colourMap;
layout(set = 2, binding = 1) uniform sampler2D normalMap;
layout(set = 2, binding = 2) uniform sampler2D roughnessMap;
layout(set = 2, binding = 3) uniform sampler2D occlusionMap;
layout(set = 2, binding = 4) uniform sampler2D heightMap;

layout(set = 3, binding = 0) uniform Maps {
	// Which there are: colour, normal, roughness, occlusion.
	vec4 Has;
	// The channel of roughness, occlusion and height in its map, and whether there
	// is a height.
	vec4 Channel;
	// x: the roughness without a map.
	vec4 Plain;
} maps;

void main() {
	vec3 colour = maps.Has.x > 0.5 ? texture(colourMap, inTexCoord).rgb : vec3(1.0);
	float height = maps.Channel.w > 0.5 ? texture(heightMap, inTexCoord)[int(maps.Channel.z)] : 0.5;
	outColour = vec4(colour, height);
	vec2 normal = maps.Has.y > 0.5 ? texture(normalMap, inTexCoord).rg : vec2(0.5);
	float roughness = maps.Has.z > 0.5 ? texture(roughnessMap, inTexCoord)[int(maps.Channel.x)] : maps.Plain.x;
	float occlusion = maps.Has.w > 0.5 ? texture(occlusionMap, inTexCoord)[int(maps.Channel.y)] : 1.0;
	outRelief = vec4(normal, roughness, occlusion);
}
