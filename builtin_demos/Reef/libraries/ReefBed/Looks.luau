--!strict
-- What the rock and the sand of the sea floor look like.

local Look = require(script.Parent.Parent.ReefKit.Look)

local Looks = {}

-- The first free row of a point is how open it is and how far it stands over the sand.
local ROCK = [[
#include "engine/look"
#pragma texture relief
]] .. Look.Relief .. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = i.WorldPosition, n = normalize(i.Normal);
	float open = i.Attributes[0].x, above = i.Attributes[0].y;
	vec3 bump = vec3(0.0), fine = vec3(0.0);
	vec2 wide = RELIEF(relief, p * 0.27, n, bump);
	vec2 close = RELIEF(relief, p * 1.15 + 0.3, n, fine);
	float height = wide.x * 0.6 + close.x * 0.4;
	float patches = LookNoise(p * 0.45), spots = LookNoise(p * 1.7 + 9.0), broad = LookNoise(p * 0.13 + 4.0);
	// Bare limestone with a film of algae, brown where light falls and pale where fish have scraped it.
	vec3 stone = mix(vec3(0.20, 0.155, 0.10), vec3(0.42, 0.36, 0.26), smoothstep(0.35, 0.75, height));
	stone = mix(stone, vec3(0.13, 0.15, 0.055), smoothstep(0.42, 0.7, patches) * smoothstep(0.1, 0.8, n.y) * 0.8);
	stone = mix(stone, vec3(0.62, 0.55, 0.43), smoothstep(0.62, 0.8, spots * 0.6 + close.x * 0.4) * 0.6);
	// Pink and violet crusts of coralline algae, and sponges of louder colours in the shade.
	vec3 pink = mix(vec3(0.50, 0.17, 0.27), vec3(0.34, 0.13, 0.36), smoothstep(0.35, 0.65, broad));
	stone = mix(stone, pink * (0.7 + 0.6 * close.x), wide.y * smoothstep(0.35, 0.6, spots + 0.2 * (1.0 - n.y)) * 0.85);
	float shade = smoothstep(0.75, 0.25, open) * smoothstep(0.52, 0.6, LookNoise(p * 0.9 + 31.0));
	vec3 sponge = mix(vec3(0.75, 0.20, 0.03), vec3(0.65, 0.42, 0.04), step(0.5, broad));
	stone = mix(stone, sponge * (0.6 + 0.7 * close.x), shade * smoothstep(0.35, 0.5, close.x) * 0.8);
	// Sand lies on every ledge and dusts the foot.
	float dust = smoothstep(0.62, 0.92, normalize(n + bump * 0.5).y) * smoothstep(0.62, 0.35, height);
	dust = max(dust * 0.7, smoothstep(0.5, 0.0, above + (height - 0.5) * 0.8));
	stone = mix(stone, vec3(0.70, 0.61, 0.46), dust);
	o.Albedo = stone * mix(0.35, 1.0, smoothstep(0.1, 0.55, height));
	o.Normal = Bumped(n, bump + fine * 0.65, 1.0);
	o.Roughness = 0.92;
	o.Occlusion = open * mix(0.55, 1.0, smoothstep(0.15, 0.6, height));
	o.Specular = 0.25;
}
]]

local SAND = [[
#include "engine/look"
#pragma texture relief
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = i.WorldPosition;
	float open = i.Attributes[0].x, rock = i.Attributes[0].y;
	// The swell comes in along the lane, and the ripples lie across it. Two sizes hide that the picture repeats.
	vec4 near = texture(relief, p.xz / 3.4), wide = texture(relief, p.zx / 13.0 + 0.3);
	float broad = LookNoise(vec3(p.xz * 0.11, 2.0)), blots = LookNoise(vec3(p.xz * 0.6, 7.0));
	float strong = mix(0.45, 1.0, smoothstep(0.3, 0.6, broad)) * smoothstep(0.0, 0.8, rock);
	vec2 slope = (near.rg * 2.0 - 1.0) * strong + (wide.rg * 2.0 - 1.0).yx * 0.35;
	vec3 colour = mix(vec3(0.60, 0.51, 0.375), vec3(0.80, 0.72, 0.565), mix(0.5, near.b, strong));
	colour *= mix(0.88, 1.05, blots);
	// Dark flecks gather in the troughs, broken shell shines, and rubble lies round the rock.
	colour = mix(colour, vec3(0.30, 0.25, 0.17), smoothstep(0.42, 0.12, near.b) * smoothstep(0.4, 0.7, blots) * 0.35);
	colour = mix(colour, vec3(0.92, 0.86, 0.78), smoothstep(0.6, 0.9, near.a) * 0.8);
	vec4 grit = texture(relief, p.xz * 1.9);
	float rubble = smoothstep(0.9, 0.05, rock) * smoothstep(0.35, 0.65, grit.a + blots * 0.4);
	colour = mix(colour, mix(vec3(0.42, 0.33, 0.27), vec3(0.75, 0.62, 0.55), grit.a), rubble * 0.7);
	o.Albedo = colour;
	o.Normal = normalize(i.Normal + vec3(slope.x, 0.0, slope.y) * 0.9);
	o.Roughness = 0.95;
	o.Specular = 0.2;
	o.Occlusion = open;
}
]]

function Looks.Make(): { Rock: Material, Sand: Material }
	return {
		Rock = Look.Material("ReefRock", Look.Shader("ReefRockLook", ROCK), { Pictures = { relief = "rock" } }),
		Sand = Look.Material("ReefSand", Look.Shader("ReefSandLook", SAND), { Pictures = { relief = "sand" } }),
	}
end

return Looks
