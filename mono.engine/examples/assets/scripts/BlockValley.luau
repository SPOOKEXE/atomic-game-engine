--!strict
-- A valley of blocks that wears a block-game texture pack, lit four ways.
--
-- Press Play and walk about. The buttons at the bottom change the look:
--
--   * `Day`: a clear morning under drifting clouds
--   * `Golden`: a low warm sun, cool shadows, bloom, and shafts from the sun
--   * `Misty`: a pale morning that fades with distance
--   * `Night`: moonlight, lamps and a wide bloom
--
-- Paving, brick, tile, wood, glass and metal are materials read from three packs with
-- LabPBR maps, all public domain. `docs/engine/TEXTURE_PACKS.md` says how to put
-- them on your local content origin. Without them those blocks are white.
--
-- Rock, sand, grass, leaves, plants and lamps are shaders in this file, and the pond
-- is a `WaterBody`. One wind blows over all of it: what drives the clouds bends the
-- plants, rustles the leaves and ripples the pond. Select `ValleyClouds` and change
-- `WindSpeed` or `WindDirection` to see it.
--
-- Run it:
--
--     client --script BlockValley.luau

local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local BLOCK = 2
local ACROSS, DEEP = 46, 38
local POND_LEVEL = 3
-- Along world X and Z: where the clouds go, the plants lean and the waves run.
local WIND = Vector2.new(1, 0.35)

-- Camera --------------------------------------------------------------------

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "BlockValleyCamera")
eye:SetAttribute("FieldOfView", 55)
eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(-27, 23, 36), Vector3.new(5, 10, -10)))

-- Shaders -------------------------------------------------------------------

-- Every pattern is drawn on sixteen texels a block, like the art it stands beside.
local HASH = [[
uint Mix(uint value) {
	value = value * 747796405u + 2891336453u;
	value = ((value >> ((value >> 28u) + 4u)) ^ value) * 277803737u;
	return (value >> 22u) ^ value;
}
// From 0 to 1 for each place of a whole-number grid, however far out.
float Hash(vec2 at) {
	ivec2 cell = ivec2(floor(at));
	return float(Mix(uint(cell.x) + Mix(uint(cell.y))) >> 8u) / 16777216.0;
}
// Soft patches one unit across, from 0 to 1.
float Patches(vec2 at) {
	vec2 cell = floor(at), part = at - cell;
	part = part * part * (3.0 - 2.0 * part);
	return mix(mix(Hash(cell), Hash(cell + vec2(1.0, 0.0)), part.x),
		mix(Hash(cell + vec2(0.0, 1.0)), Hash(cell + vec2(1.0, 1.0)), part.x), part.y);
}
]]

local function Shader(name: string, parent: Instance, source: string): ShaderScript
	local made = Instance.new("ShaderScript")
	made.Name = name
	made.Source = source
	made.Parent = parent
	return made
end

Shader("BlockGrass", workspace, HASH .. [[
#pragma parameter vec3 blade = 0.115, 0.215, 0.045
#pragma parameter vec3 soil = 0.16, 0.085, 0.04
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 texel = floor(i.UV * 16.0);
	vec3 block = floor((i.WorldPosition - i.Normal * 0.02) * 0.5);
	float grain = Hash(texel + block.xz * 16.0 + block.y * 7.0);
	float patches = Hash(floor(texel / 4.0) + block.xz * 4.0);
	float lip = 3.0 + floor(Hash(vec2(texel.x, block.x + block.z * 5.0)) * 3.0);
	bool green = i.Normal.y > 0.5 || (i.Normal.y > -0.5 && texel.y < lip);
	o.Albedo = green ? blade * (0.7 + 0.45 * grain + 0.25 * patches) : soil * (0.65 + 0.7 * grain);
	o.Roughness = 0.95;
	o.Specular = 0.3;
}
]])

-- Rock and sand as they lie. The packs' stone and sandstone are cut slabs with a joint round
-- each, so those are for what is built. The patches run on from block to block.
Shader("BlockRock", workspace, HASH .. [[
#pragma parameter vec3 rock = 0.21, 0.2, 0.185
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 texel = floor(i.MeshUV * 16.0) + 0.5;
	float layers = Patches(texel * vec2(0.035, 0.16) + 40.0);
	float lumps = Patches(texel * 0.14) * 0.6 + Patches(texel * 0.37 + 9.0) * 0.4;
	float crack = abs(Patches(texel * vec2(0.07, 0.11) + 70.0) - 0.5);
	float shade = 0.55 + 0.45 * layers + 0.5 * floor(lumps * 6.0) / 6.0 + 0.12 * (Hash(texel) - 0.5);
	if (crack < 0.022) shade *= 0.62;
	o.Albedo = rock * shade * mix(vec3(1.08, 1.0, 0.88), vec3(0.92, 0.98, 1.08), lumps);
	o.Roughness = 0.92;
	o.Specular = 0.35;
}
]])
Shader("BlockSand", workspace, HASH .. [[
#pragma parameter vec3 sand = 0.52, 0.4, 0.245
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 texel = floor(i.MeshUV * 16.0) + 0.5;
	float drift = Patches(texel * 0.045) * 0.6 + Patches(texel * vec2(0.09, 0.3)) * 0.4;
	float grain = Hash(texel);
	o.Albedo = sand * (0.86 + 0.2 * drift + 0.13 * (grain - 0.5)) * (grain > 0.975 ? 0.78 : 1.0);
	o.Roughness = 0.95;
	o.Specular = 0.3;
}
]])

-- A sprig: small leaves scattered over a round patch, with sky between them.
Shader("BlockLeaves", workspace, HASH .. [[
#pragma parameter vec3 leaf = 0.075, 0.165, 0.03
#pragma parameter float shade = 1
void Vertex(inout VertexInput v) {
	// Each corner is its own root, so gusts pass through a crown and its sprigs flutter.
	Blow(v, v.Position, 12.0, 0.45, 0.22);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	const float SIDE = 24.0, CELL = 4.0;
	vec2 texel = floor(i.UV * SIDE);
	vec2 cell = floor(texel / CELL);
	float sprig = floor(i.MeshUV.x) * 37.0;
	// Seen along its edge a sprig is a bare line.
	vec3 plane = normalize(cross(dFdx(i.WorldPosition), dFdy(i.WorldPosition)));
	if (shade > 0.9 && abs(dot(plane, i.View)) < 0.24) discard;
	float best = -1.0, lit = 0.0;
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x) {
			vec2 at = cell + vec2(x, y);
			vec2 seed = vec2(at.x + sprig, at.y * 5.0);
			vec2 middle = (at + 0.2 + 0.6 * vec2(Hash(seed), Hash(seed + vec2(0.0, 1.0)))) * CELL;
			if (distance(middle, vec2(SIDE * 0.5)) > SIDE * 0.44) continue;
			float turn = Hash(seed + vec2(0.0, 2.0)) * 6.2831853, over = Hash(seed + vec2(0.0, 3.0));
			vec2 along = vec2(cos(turn), sin(turn)), off = texel + 0.5 - middle;
			float across = dot(off, vec2(-along.y, along.x));
			vec2 reach = vec2(dot(off, along) / 3.1, across / 1.5);
			if (over < 0.14 || over < best || dot(reach, reach) > 1.0) continue;
			best = over;
			lit = (0.55 + 0.75 * over) * (abs(across) < 0.5 ? 0.78 : 1.0);
		}
	if (best < 0.0) discard;
	o.Albedo = leaf * mix(vec3(0.8, 0.95, 0.9), vec3(1.35, 1.1, 0.9), Hash(vec2(sprig, 9.0))) * lit * shade;
	o.Roughness = 0.8;
	o.Specular = 0.35;
}
]])

Shader("BlockPlant", workspace, HASH .. [[
#pragma parameter vec3 blade = 0.13, 0.25, 0.05
void Vertex(inout VertexInput v) {
	// The foot of a plant stays where it grows, in the middle of its block.
	float held = 1.0 - v.UV.y;
	Blow(v, vec3(floor(v.Position.x * 0.5) * 2.0 + 1.0, v.Position.y, floor(v.Position.z * 0.5) * 2.0 + 1.0), 1.7,
		1.1 * held * held, 0.16 * held);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 texel = floor(i.UV * 16.0);
	float plant = floor(i.MeshUV.x);
	float height = 15.0 - texel.y;
	float blades = Hash(vec2(texel.x, plant));
	float kind = Hash(vec2(plant, 3.0));
	bool blooms = kind > 0.74;
	float middle = abs(texel.x - 7.5);
	bool petal = blooms && height > 8.0 && height < 13.0 && middle + abs(height - 10.5) < 3.6;
	float tall = 3.0 + blades * (5.0 + 7.0 * Hash(vec2(plant, 5.0)));
	if (!petal && (blades < 0.4 || height > tall) && !(blooms && middle < 1.0 && height < 10.0)) discard;
	vec3 flower = kind > 0.92 ? vec3(0.13, 0.2, 0.62) : (kind > 0.83 ? vec3(0.75, 0.5, 0.06) : vec3(0.62, 0.07, 0.05));
	o.Albedo = petal ? mix(flower, vec3(0.7, 0.55, 0.1), step(middle, 1.0) * step(abs(height - 10.5), 1.0))
					 : blade * (0.4 + 0.065 * height) * (0.8 + 0.4 * blades);
	// Lit as the ground is, or the two sides of a blade differ.
	o.Normal = vec3(0.0, 1.0, 0.0);
	o.Roughness = 0.9;
	o.Specular = 0.3;
}
]])

-- Four panes of warm glass in a dark frame.
Shader("BlockLamp", workspace, HASH .. [[
#pragma parameter vec3 flame = 1.0, 0.5, 0.16
#pragma parameter float glow = 1.0
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 texel = floor(i.UV * 16.0);
	vec2 off = abs(texel - 7.5);
	bool frame = max(off.x, off.y) > 6.0 || min(off.x, off.y) < 1.0;
	float grain = Hash(texel + floor(i.MeshUV) * 16.0);
	o.Albedo = frame ? vec3(0.035, 0.028, 0.022) * (0.7 + 0.6 * grain) : flame * 0.5;
	o.Emissive = frame ? vec3(0.0) : flame * glow * (0.75 + 0.25 * grain) * (1.15 - 0.08 * length(off));
	o.Roughness = frame ? 0.55 : 0.25;
}
]])

-- Light in the air: how much open sky lies between a pixel and the sun, in a half-size
-- image the next pass adds. `sun` is the way to the sun as the camera sees it, so the camera
-- script owns this pass and sets it each frame. The steps start at a different place in each pixel, so
-- few of them leave grain, which the next pass smooths, and not bands.
Shader("BlockShafts", workspace, [[
#pragma parameter vec3 sun = 0, 0, 1
const int STEPS = 32;
vec4 Pass(PassInput i) {
	if (sun.z > -0.05) return vec4(0.0);
	vec2 size = 1.0 / i.Texel;
	vec2 at = 0.5 + vec2(sun.x, -sun.y) / -sun.z * i.PixelsPerUnit * i.Depth * i.Texel;
	vec2 wide = vec2(size.x / size.y, 1.0);
	float start = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
	float open = 0.0;
	for (int index = 0; index < STEPS; ++index) {
		vec2 uv = mix(i.UV, at, (float(index) + start) / float(STEPS));
		float glow = exp(-5.0 * distance(uv * wide, at * wide));
		if (IsSky(clamp(uv, i.Texel, 1.0 - i.Texel))) open += glow;
	}
	float fade = exp(-1.1 * distance(i.UV * wide, at * wide));
	return vec4(vec3(open / float(STEPS) * fade), 1.0);
}
]])

-- A pass over the lit scene, before bloom and the engine's tone map: the shafts, warm where
-- it is bright, cool where it is dark, paler with distance, more colour, darker corners.
Shader("BlockLight", workspace, [[
#pragma parameter vec3 warm = 1, 1, 1
#pragma parameter vec3 cool = 1, 1, 1
#pragma parameter vec3 haze = 0.6, 0.7, 0.8
#pragma parameter float amount = 0
#pragma parameter float reach = 120
#pragma parameter float film = 0
#pragma parameter float shafts = 0
float Shafts(PassInput i) {
	float sum = 0.0;
	for (int y = -1; y <= 1; ++y)
		for (int x = -1; x <= 1; ++x) sum += Previous(i.UV + vec2(x, y) * 2.0 * i.Texel).r;
	return sum / 9.0;
}
vec4 Pass(PassInput i) {
	vec3 colour = Colour(i.UV).rgb;
	float light = dot(colour, vec3(0.2126, 0.7152, 0.0722));
	colour *= mix(cool, warm, smoothstep(0.03, 0.7, light));
	if (!IsSky(i.UV)) colour = mix(colour, haze, amount * (1.0 - exp(-i.Depth / reach)));
	if (shafts > 0.0) colour += warm * shafts * Shafts(i);
	colour = max(mix(vec3(light), colour, 1.0 + 0.2 * film), vec3(0.0));
	colour *= 1.0 - 0.45 * film * smoothstep(0.35, 0.85, distance(i.UV, vec2(0.5)));
	return vec4(colour, 1.0);
}
]])

-- Blocks --------------------------------------------------------------------

type Kind = {
	-- A material from a pack, or a shader of this file.
	Pack: string?,
	-- Blocks along each side of the pack's picture. Continued over the blocks beside it, so no
	-- edge of a block shows.
	Across: number?,
	Shader: string?,
	-- White unless given, which shows a pack's own colours.
	Colour: Color3?,
	-- Seen through, so the block behind keeps its face.
	Open: boolean?,
	Transparency: number?,
	-- Casts no shadow.
	Shadeless: boolean?,
}

local KINDS: { [string]: Kind } = {
	Rock = { Shader = "BlockRock", Colour = Color3.fromRGB(125, 122, 116) },
	Sand = { Shader = "BlockSand", Colour = Color3.fromRGB(190, 168, 132) },
	Stone = { Pack = "mosque/stone_repeat", Across = 2 },
	Sandstone = { Pack = "mosque/sandstone_repeat", Across = 2, Colour = Color3.fromRGB(226, 198, 154) },
	Brick = { Pack = "mosque/bricks_repeat", Across = 2 },
	Marble = { Pack = "mosque/quartz_block_repeat", Across = 2, Colour = Color3.fromRGB(226, 222, 214) },
	Teal = { Pack = "mosque/prismarine_bricks_repeat", Across = 4 },
	Mosaic = { Pack = "mosque/diorite_repeat", Across = 2 },
	Frieze = { Pack = "mosque/andesite_repeat", Across = 2 },
	Floor = { Pack = "mosque/granite_repeat", Across = 2 },
	Wood = { Pack = "mosque/acacia_wood" },
	Door = { Pack = "mosque/acacia_trapdoor" },
	Glass = { Pack = "mosque/black_stained_glass_repeat", Across = 2, Open = true, Transparency = 0.1 },
	Copper = { Pack = "chronos/copper_block_repeat", Across = 4 },
	Grass = { Shader = "BlockGrass", Colour = Color3.fromRGB(96, 140, 60) },
	-- Drawn as sprigs, not as a block. The darker ones inside a crown cast its shadow: one that
	-- is lit along its own plane would be ribbed with its own.
	Leaves = { Shader = "BlockLeaves", Colour = Color3.fromRGB(70, 110, 45), Open = true, Shadeless = true },
	Boughs = { Shader = "BlockLeaves", Colour = Color3.fromRGB(38, 60, 25), Open = true },
	-- Its light sits inside it, which it must not shade.
	Lamp = { Shader = "BlockLamp", Colour = Color3.fromRGB(255, 196, 120), Shadeless = true },
}
-- One row of smoothness from 0 to 100, in two metals.
for step = 0, 10 do
	KINDS[`Gold{step}`] = { Pack = `mattest/gold_block_{step}` }
	KINDS[`Iron{step}`] = { Pack = `mattest/iron_block_{step}` }
end

local cells: { [number]: string } = {}
local TALL = 32

local function Key(x: number, y: number, z: number): number
	return (y * DEEP + z) * ACROSS + x
end

local function Put(x: number, y: number, z: number, kind: string?)
	if x >= 0 and x < ACROSS and z >= 0 and z < DEEP and y >= 0 and y < TALL then
		cells[Key(x, y, z)] = kind :: string
	end
end

local function At(x: number, y: number, z: number): string?
	if x < 0 or x >= ACROSS or z < 0 or z >= DEEP or y < 0 or y >= TALL then
		return nil
	end
	return cells[Key(x, y, z)]
end

local function Fill(x0: number, y0: number, z0: number, x1: number, y1: number, z1: number, kind: string?)
	for y = y0, y1 do
		for z = z0, z1 do
			for x = x0, x1 do
				Put(x, y, z, kind)
			end
		end
	end
end

local function Random(x: number, z: number, seed: number): number
	local value = math.sin(x * 127.1 + z * 311.7 + seed * 74.7) * 43758.5453
	return value - math.floor(value)
end

-- Smooth noise from 0 to 1 over a lattice of `size` blocks.
local function Hills(x: number, z: number, size: number, seed: number): number
	local px, pz = x / size, z / size
	local cx, cz = math.floor(px), math.floor(pz)
	local fx, fz = px - cx, pz - cz
	fx, fz = fx * fx * (3 - 2 * fx), fz * fz * (3 - 2 * fz)
	local near = Random(cx, cz, seed) * (1 - fx) + Random(cx + 1, cz, seed) * fx
	local far = Random(cx, cz + 1, seed) * (1 - fx) + Random(cx + 1, cz + 1, seed) * fx
	return near * (1 - fz) + far * fz
end

local GROUND = 4
local HALL_X, HALL_Z = 30, 14
local POND_X, POND_Z = 15, 23

-- Below 1 inside the pond.
local function PondAt(x: number, z: number): number
	local wobble = (Hills(x, z, 5, 4) - 0.5) * 0.5
	return math.sqrt(((x - POND_X) / 8) ^ 2 + ((z - POND_Z) / 6) ^ 2) + wobble
end

local heights: { number } = {}
for z = 0, DEEP - 1 do
	for x = 0, ACROSS - 1 do
		local back = math.clamp((11 - z) / 11, 0, 1)
		local left = math.clamp((9 - x) / 9, 0, 1)
		local right = math.clamp((x - 39) / 7, 0, 1)
		local cliff = math.max(back, left * 0.9, right * 0.8)
		local rolling = math.floor(Hills(x, z, 9, 1) * 2)
		local height = GROUND + rolling + math.floor(cliff * (9 + Hills(x, z, 6, 2) * 8) + 0.5)
		local pond = PondAt(x, z)
		if pond < 1 then
			height = if pond < 0.55 then 1 else 2
		elseif pond < 1.45 then
			height = GROUND - (if pond < 1.2 then 1 else 0)
		end
		-- Level ground under the hall and its court.
		if math.abs(x - HALL_X) <= 7 and z >= HALL_Z - 6 and z <= HALL_Z + 12 then
			height = GROUND
		end
		heights[z * ACROSS + x + 1] = height
		local shore = pond < 1.45
		for y = 0, height - 1 do
			local top = y == height - 1
			local kind = "Rock"
			if shore then
				kind = "Sand"
			elseif top and (cliff < 0.75 or Hills(x, z, 3, 5) > 0.6) then
				kind = "Grass"
			elseif not top and y >= height - 2 and cliff < 0.2 then
				kind = "Grass"
			end
			Put(x, y, z, kind)
		end
	end
end

-- The hall: brick between marble corners, a tiled frieze, a teal dome.
local x0, x1, z0, z1 = HALL_X - 5, HALL_X + 5, HALL_Z - 5, HALL_Z + 5
Fill(x0 - 2, GROUND - 1, z0 - 1, x1 + 2, GROUND - 1, z1 + 5, "Floor")
for _, x in { x0 - 2, x1 + 2 } do
	Fill(x, GROUND - 1, z0 - 1, x, GROUND - 1, z1 + 5, "Stone")
end
Fill(x0 - 2, GROUND - 1, z1 + 5, x1 + 2, GROUND - 1, z1 + 5, "Stone")
for y = GROUND, GROUND + 6 do
	for x = x0, x1 do
		for z = z0, z1 do
			if x == x0 or x == x1 or z == z0 or z == z1 then
				local corner = (x == x0 or x == x1) and (z == z0 or z == z1)
				Put(x, y, z, if y == GROUND + 6 then "Frieze" elseif corner then "Marble" else "Brick")
			end
		end
	end
end
for _, offset in { -3, 3 } do
	Fill(HALL_X + offset, GROUND + 2, z1, HALL_X + offset, GROUND + 4, z1, "Glass")
	Fill(x0, GROUND + 2, HALL_Z + offset, x0, GROUND + 4, HALL_Z + offset, "Glass")
	Fill(x1, GROUND + 2, HALL_Z + offset, x1, GROUND + 4, HALL_Z + offset, "Glass")
end
-- The way in, through a tiled arch.
Fill(HALL_X - 2, GROUND, z1 + 1, HALL_X + 2, GROUND + 5, z1 + 1, "Mosaic")
Fill(HALL_X - 2, GROUND + 6, z1 + 1, HALL_X + 2, GROUND + 6, z1 + 1, "Marble")
Fill(HALL_X - 1, GROUND, z1, HALL_X + 1, GROUND + 3, z1 + 1, nil)
Put(HALL_X - 1, GROUND + 3, z1 + 1, "Mosaic")
Put(HALL_X + 1, GROUND + 3, z1 + 1, "Mosaic")
Fill(HALL_X - 1, GROUND, z1, HALL_X - 1, GROUND + 3, z1, "Door")
Fill(HALL_X + 1, GROUND, z1, HALL_X + 1, GROUND + 3, z1, "Door")
-- The dome, one block thick, and its finial.
local DOME = 5.4
for y = 0, 6 do
	for x = -6, 6 do
		for z = -6, 6 do
			local far = math.sqrt(x * x + (y * 1.02) ^ 2 + z * z)
			if far <= DOME and (far > DOME - 1.25 or y == 0) then
				Put(HALL_X + x, GROUND + 7 + y, HALL_Z + z, "Teal")
			end
		end
	end
end
Fill(HALL_X, GROUND + 12, HALL_Z, HALL_X, GROUND + 14, HALL_Z, "Copper")
Put(HALL_X, GROUND + 9, HALL_Z, "Lamp")

-- Two towers with copper caps.
for _, side in { -7, 7 } do
	local x, z = HALL_X + side, z1 + 4
	Fill(x, GROUND, z, x, GROUND + 9, z, "Marble")
	Fill(x, GROUND, z, x, GROUND + 1, z, "Sandstone")
	Put(x, GROUND + 3, z, "Frieze")
	Fill(x - 1, GROUND + 10, z - 1, x + 1, GROUND + 10, z + 1, "Brick")
	Put(x, GROUND + 11, z, "Lamp")
	Fill(x - 1, GROUND + 12, z - 1, x + 1, GROUND + 12, z + 1, "Copper")
	Put(x, GROUND + 13, z, "Copper")
end

-- The smoothness rows, in the court before the pond.
for step = 0, 10 do
	Put(x0 + step, GROUND, z1 + 9, `Gold{step}`)
	Put(x0 + step, GROUND, z1 + 11, `Iron{step}`)
end

type Crown = { Middle: Vector3, Cells: { Vector3 } }
local crowns: { Crown } = {}

local function Tree(x: number, z: number, tall: number)
	local ground = heights[z * ACROSS + x + 1]
	Fill(x, ground, z, x, ground + tall, z, "Wood")
	-- Below the crown's own middle, or its underside is lit as from below.
	local crown: Crown = { Middle = Vector3.new(x + 0.5, ground + tall - 1.5, z + 0.5), Cells = {} }
	table.insert(crowns, crown)
	for y = -2, 2 do
		local reach = if y >= 1 then 1.5 else 2.6
		for dx = -2, 2 do
			for dz = -2, 2 do
				local far = math.sqrt(dx * dx + dz * dz)
				if far <= reach and Random(x + dx, z + dz, y) > 0.08 and At(x + dx, ground + tall + y, z + dz) == nil then
					Put(x + dx, ground + tall + y, z + dz, "Leaves")
					table.insert(crown.Cells, Vector3.new(x + dx, ground + tall + y, z + dz))
				end
			end
		end
	end
end
Tree(6, 29, 6)
Tree(20, 14, 5)
Tree(12, 14, 6)
Tree(3, 20, 5)
Tree(24, 30, 5)
Tree(42, 27, 6)

for _, at in { { 8, 32 }, { 22, 26 }, { 22, 18 }, { 7, 17 } } do
	local ground = heights[at[2] * ACROSS + at[1] + 1]
	Put(at[1], ground, at[2], "Wood")
	Put(at[1], ground + 1, at[2], "Wood")
	Put(at[1], ground + 2, at[2], "Lamp")
end

-- Meshes --------------------------------------------------------------------

-- One mesh a material, of the faces that can be seen. Corners run from the bottom
-- left as the face is looked at.
type Face = { Normal: Vector3, Right: Vector3, Down: Vector3, Corners: { Vector3 } }
local FACES: { Face } = {}
for _, normal in { Vector3.zAxis, -Vector3.zAxis, Vector3.xAxis, -Vector3.xAxis, Vector3.yAxis, -Vector3.yAxis } do
	local down = if normal.Y > 0 then Vector3.zAxis elseif normal.Y < 0 then -Vector3.zAxis else -Vector3.yAxis
	local right = normal:Cross(down)
	local middle = (Vector3.one + normal) / 2
	table.insert(FACES, {
		Normal = normal,
		Right = right,
		Down = down,
		Corners = {
			middle + (down - right) / 2,
			middle + (down + right) / 2,
			middle + (right - down) / 2,
			middle - (right + down) / 2,
		},
	})
end
local FACE_UV = { Vector2.new(0, 1), Vector2.new(1, 1), Vector2.new(1, 0), Vector2.new(0, 0) }

type Shape = {
	Vertices: {
		{
			Position: Vector3,
			Normal: Vector3?,
			UV: Vector2?,
			Color: Color3?,
			Alpha: number?,
			Joints: { number }?,
			Weights: { number }?,
		}
	},
	Indices: { number },
	Low: Vector3,
	High: Vector3,
	Kind: Kind,
	Pack: string?,
}
local glow: Material? = nil
local shapes: { [string]: Shape } = {}

local function ShapeOf(name: string, kind: Kind, pack: string?): Shape
	local shape: Shape? = shapes[name]
	if shape == nil then
		local made: Shape = { Vertices = {}, Indices = {}, Low = Vector3.one * math.huge, High = Vector3.one * -math.huge, Kind = kind, Pack = pack }
		shapes[name] = made
		return made
	end
	return shape
end

-- `normal` is for all four corners, or for each its own way from `from`.
local function Quad(shape: Shape, corners: { Vector3 }, uvs: { Vector2 }, normal: Vector3?, from: Vector3?)
	local first = #shape.Vertices
	for index, corner in corners do
		local out = normal or (corner - (from or Vector3.zero)).Unit
		table.insert(shape.Vertices, { Position = corner, Normal = out, UV = uvs[index] })
		shape.Low = shape.Low:Min(corner)
		shape.High = shape.High:Max(corner)
	end
	for _, index in { 0, 1, 2, 0, 2, 3 } do
		table.insert(shape.Indices, first + index)
	end
end

-- The corners of a tile that no other quad of a shape has, so a shader can tell them apart.
local function Tile(number: number): { Vector2 }
	local uvs = {}
	for index, uv in FACE_UV do
		uvs[index] = uv + Vector2.new(number, 0)
	end
	return uvs
end

local ORIGIN = Vector3.new(-ACROSS / 2, 0, -DEEP / 2)
for y = 0, TALL - 1 do
	for z = 0, DEEP - 1 do
		for x = 0, ACROSS - 1 do
			local name = At(x, y, z)
			if name ~= nil and name ~= "Leaves" then
				local kind = KINDS[name]
				local across = kind.Across or 1
				for _, face in FACES do
					local n = face.Normal
					local beside = At(x + n.X, y + n.Y, z + n.Z)
					-- The world's own underside is never seen.
					local hidden = (y == 0 and n.Y < 0)
						or (beside ~= nil and (beside == name or not KINDS[beside].Open))
					if not hidden then
						local corners, uvs = {}, {}
						for index, corner in face.Corners do
							local at = Vector3.new(x, y, z) + corner
							corners[index] = (ORIGIN + at) * BLOCK
							-- One picture runs on over all the blocks of a wall.
							uvs[index] = Vector2.new(at:Dot(face.Right), at:Dot(face.Down)) / across
						end
						Quad(ShapeOf(name, kind, kind.Pack), corners, uvs, n)
					end
				end
			end
		end
	end
end

-- Leaves: four sprigs across each block of a crown, larger than the block and each turned
-- its own way, so the crown is round and has sky in it. Lit as one ball, out from the middle.
local sprigs = 0
for _, crown in crowns do
	local middle = (ORIGIN + crown.Middle) * BLOCK
	for _, cell in crown.Cells do
		local spin = Random(cell.X + cell.Y * 3, cell.Z, 21) * math.pi
		for turn = 0, 3 do
			sprigs += 1
			local bough = turn >= 2
			local function Jitter(seed: number): number
				return Random(sprigs, turn, seed) - 0.5
			end
			local at = (ORIGIN + cell + Vector3.one * 0.5) * BLOCK
			-- The lit ones stand out from the boughs.
			at += (at - middle).Unit * (if bough then -0.55 else 0.35)
			at += Vector3.new(Jitter(22), Jitter(23), Jitter(24)) * 1.1
			local facing = CFrame.new(at)
				* CFrame.Angles(0, spin + turn * math.pi / 4, 0)
				* CFrame.Angles(Jitter(25) * 1.6, 0, Jitter(26) * 2)
			local half = 1.45 + 0.3 * Jitter(27)
			local a = facing:PointToWorldSpace(Vector3.new(-half, -half, 0))
			local b = facing:PointToWorldSpace(Vector3.new(half, -half, 0))
			local c = facing:PointToWorldSpace(Vector3.new(half, half, 0))
			local d = facing:PointToWorldSpace(Vector3.new(-half, half, 0))
			local uvs = Tile(sprigs)
			local name = if bough then "Boughs" else "Leaves"
			local shape = ShapeOf(name, KINDS[name])
			Quad(shape, { a, b, c, d }, uvs, nil, middle)
			Quad(shape, { b, a, d, c }, { uvs[2], uvs[1], uvs[4], uvs[3] }, nil, middle)
		end
	end
end

-- Grass and flowers: two crossed quads, seen from both sides.
local plant: Kind = { Shader = "BlockPlant", Colour = Color3.fromRGB(96, 140, 60) }
local planted = 0
for z = 1, DEEP - 2 do
	for x = 1, ACROSS - 2 do
		local ground = heights[z * ACROSS + x + 1]
		if At(x, ground - 1, z) == "Grass" and At(x, ground, z) == nil and Random(x, z, 11) > 0.42 then
			planted += 1
			local base = (ORIGIN + Vector3.new(x, ground, z)) * BLOCK
			for _, turn in { 1, -1 } do
				local a = base + Vector3.new(0.3, 0, if turn > 0 then 0.3 else 1.7)
				local b = base + Vector3.new(1.7, 0, if turn > 0 then 1.7 else 0.3)
				local up = Vector3.yAxis * 1.7
				Quad(ShapeOf("Plants", plant), { a, b, b + up, a + up }, Tile(planted), Vector3.yAxis)
				Quad(ShapeOf("Plants", plant), { b, a, a + up, b + up }, Tile(planted), Vector3.yAxis)
			end
		end
	end
end

-- What a character stands on: runs of equal blocks along x, one box each. It comes before
-- the meshes, because the script waits for each of those and a player may join meanwhile.
local function Solid(x: number, y: number, z: number): boolean
	local name = At(x, y, z)
	return name ~= nil and name ~= "Leaves"
end
for y = 0, TALL - 1 do
	for z = 0, DEEP - 1 do
		local x = 0
		while x < ACROSS do
			local start = x
			while x < ACROSS and Solid(x, y, z) and not (Solid(x, y + 1, z) and Solid(x, y, z + 1) and Solid(x, y, z - 1)) do
				x += 1
			end
			if x > start then
				local box = Instance.new("Part")
				box.Name = "Ground"
				box.Anchored = true
				box.Transparency = 1
				box.CastShadow = false
				box.Size = Vector3.new(x - start, 1, 1) * BLOCK
				box.Position = (ORIGIN + Vector3.new((x + start) / 2, y + 0.5, z + 0.5)) * BLOCK
				box.Parent = workspace
			else
				x += 1
			end
		end
	end
end

local spawn = Instance.new("SpawnLocation")
spawn.Anchored = true
spawn.Transparency = 1
spawn.Size = Vector3.new(4, 0.4, 4)
spawn.Position = (ORIGIN + Vector3.new(HALL_X + 0.5, GROUND + 0.2, z1 + 7.5)) * BLOCK
spawn.Parent = workspace

for name, shape in shapes do
	local mesh = Instance.new("EditableMesh")
	mesh.Name = `{name}Mesh`
	mesh.Parent = workspace
	assert(mesh:SetGeometry(shape.Vertices, shape.Indices), `{name} was refused as a mesh`)
	local part = Instance.new("MeshPart")
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.Size = shape.High - shape.Low
	part.Position = (shape.High + shape.Low) / 2
	part.MeshId = mesh.ContentId
	part.Color = shape.Kind.Colour or Color3.new(1, 1, 1)
	part.Transparency = shape.Kind.Transparency or 0
	part.CastShadow = not shape.Kind.Shadeless
	if shape.Pack ~= nil or shape.Kind.Shader ~= nil then
		local material = Instance.new("Material")
		if shape.Pack ~= nil then
			material.MaterialId = `packs/{shape.Pack}.amat`
		else
			material.Shader = shape.Kind.Shader
			if name == "Lamp" then
				glow = material
			elseif name == "Boughs" then
				material:SetMaterialParameter("shade", 0.55)
			end
		end
		material.Parent = part
	end
	part.Parent = workspace
end

-- The pond. Its box runs on under the banks, which stand higher than it.
local pond = Instance.new("WaterBody")
pond.Name = "Pond"
pond.Shape = Enum.WaterShape.Rectangle
pond.Position = (ORIGIN + Vector3.new(POND_X + 0.5, POND_LEVEL, POND_Z + 0.5)) * BLOCK - Vector3.yAxis * 0.35
pond.Size = Vector3.new(24, 2.5, 18) * BLOCK
-- Waves a hand high that run with the wind, and on them its ripples.
pond.WaveModel = Enum.WaterWaveModel.Swell
pond.WaveHeight = 0.16
pond.WaveLength = 3.4
pond.WaveCount = 10
pond.WaveDirection = math.deg(math.atan2(WIND.Y, WIND.X))
pond.Color = Color3.fromRGB(18, 56, 58)
pond.Turbidity = 0.22
pond.Ripples = 2
pond.Refraction = 1
pond.ShoreFoamDepth = 0
pond.Parent = workspace

local lamps: { PointLight } = {}
for y = 0, TALL - 1 do
	for z = 0, DEEP - 1 do
		for x = 0, ACROSS - 1 do
			if At(x, y, z) == "Lamp" then
				local holder = Instance.new("Part")
				holder.Name = "LampLight"
				holder.Anchored = true
				holder.CanCollide = false
				holder.CastShadow = false
				holder.Transparency = 1
				holder.Size = Vector3.one * 0.2
				holder.Position = (ORIGIN + Vector3.new(x + 0.5, y + 0.5, z + 0.5)) * BLOCK
				local light = Instance.new("PointLight")
				light.Color = Color3.fromRGB(255, 178, 96)
				light.Range = 18
				light.Parent = holder
				holder.Parent = workspace
				table.insert(lamps, light)
			end
		end
	end
end

-- Looks ---------------------------------------------------------------------

local sky = Instance.new("SkyboxCompute")
sky.Name = "ValleySky"
sky.Shader = Enum.SkyboxComputeShader.Gradient
-- The usual 0.025 lights thirteen degrees of sky round the sun.
sky.SunSize = 0.004
sky.Parent = Lighting
local air = Instance.new("Atmosphere")
air.Name = "ValleyAir"
air.Parent = Lighting
-- The one wind of the valley. Near the ground it is half as fast.
local clouds = Instance.new("CloudCompute")
clouds.Name = "ValleyClouds"
clouds.Shader = Enum.CloudComputeShader.Cumulus
clouds.WindSpeed = 15
clouds.WindDirection = WIND
clouds.CellSize = 1.6
clouds.Detail = 0.7
clouds.Thickness = 0.12
clouds.Steps = 8
clouds.Seed = 11
clouds.Parent = Lighting
local bloom = Instance.new("BloomEffect")
bloom.Parent = Lighting
local light = Instance.new("RenderPass")
light.Name = "BlockLightPass"
light.Shader = "BlockLight"
light.Stage = Enum.PassStage.Transparent
light.Order = 1
light.Parent = Lighting

type Look = {
	Name: string,
	Clock: number,
	Brightness: number,
	Ambient: Color3,
	Outdoor: Color3,
	Zenith: Color3,
	Horizon: Color3,
	Density: number,
	Cloud: Color3,
	Cover: number,
	Bloom: number,
	Threshold: number,
	Shafts: number,
	Lamps: number,
	-- How bright the glass of a lamp is.
	Glow: number,
	Film: number,
	-- With the hour, where the sun stands: north of the equator behind the first view,
	-- south of it over the hall and in the picture.
	Latitude: number,
	Warm: Vector3?,
	Cool: Vector3?,
	Haze: Vector3?,
	Amount: number,
	Reach: number,
}

local LOOKS: { Look } = {
	{
		Name = "Day", Clock = 10.2, Brightness = 2.1,
		Ambient = Color3.fromRGB(44, 50, 60), Outdoor = Color3.fromRGB(104, 118, 140),
		Zenith = Color3.fromRGB(44, 98, 188), Horizon = Color3.fromRGB(158, 196, 232), Density = 0.1,
		Cloud = Color3.fromRGB(250, 251, 255), Cover = 0.46,
		Bloom = 0.12, Threshold = 1.3, Shafts = 0, Lamps = 3, Glow = 0.9, Film = 0.7, Latitude = 38,
		Warm = Vector3.new(1.05, 1.0, 0.92), Cool = Vector3.new(0.9, 0.98, 1.12),
		Haze = Vector3.new(0.34, 0.5, 0.72), Amount = 0.35, Reach = 260,
	},
	{
		Name = "Golden", Clock = 14.6, Brightness = 4.2,
		Ambient = Color3.fromRGB(26, 30, 44), Outdoor = Color3.fromRGB(62, 74, 106),
		Zenith = Color3.fromRGB(52, 86, 158), Horizon = Color3.fromRGB(240, 170, 108), Density = 0.08,
		Cloud = Color3.fromRGB(255, 196, 150), Cover = 0.42,
		Bloom = 0.2, Threshold = 1.3, Shafts = 0.5, Lamps = 8, Glow = 1.2, Film = 1, Latitude = 60,
		Warm = Vector3.new(1.14, 1.0, 0.82), Cool = Vector3.new(0.82, 0.96, 1.26),
		Haze = Vector3.new(0.62, 0.42, 0.26), Amount = 0.3, Reach = 220,
	},
	{
		Name = "Misty", Clock = 14, Brightness = 2,
		Ambient = Color3.fromRGB(44, 50, 56), Outdoor = Color3.fromRGB(96, 108, 118),
		Zenith = Color3.fromRGB(100, 120, 138), Horizon = Color3.fromRGB(146, 157, 161), Density = 0.09,
		Cloud = Color3.fromRGB(172, 180, 186), Cover = 0.62,
		Bloom = 0.15, Threshold = 1.3, Shafts = 0.2, Lamps = 8, Glow = 1.2, Film = 1, Latitude = -74,
		Warm = Vector3.new(1.05, 1.02, 0.94), Cool = Vector3.new(0.92, 1.0, 1.08),
		Haze = Vector3.new(0.27, 0.32, 0.34), Amount = 0.62, Reach = 90,
	},
	{
		Name = "Night", Clock = 22.5, Brightness = 0.5,
		Ambient = Color3.fromRGB(10, 13, 22), Outdoor = Color3.fromRGB(20, 27, 48),
		Zenith = Color3.fromRGB(2, 3, 9), Horizon = Color3.fromRGB(12, 18, 36), Density = 0.04,
		Cloud = Color3.fromRGB(40, 48, 70), Cover = 0.35,
		Bloom = 0.45, Threshold = 0.9, Shafts = 0, Lamps = 30, Glow = 1.6, Film = 1, Latitude = 35,
		Warm = Vector3.new(1.12, 1.0, 0.86), Cool = Vector3.new(0.85, 0.95, 1.2),
		Haze = Vector3.new(0.02, 0.035, 0.08), Amount = 0.6, Reach = 90,
	},
}

local function Wear(look: Look)
	Lighting.ClockTime = look.Clock
	Lighting.GeographicLatitude = look.Latitude
	Lighting.Brightness = look.Brightness
	Lighting.Ambient = look.Ambient
	Lighting.OutdoorAmbient = look.Outdoor
	sky.ZenithColor = look.Zenith
	sky.HorizonColor = look.Horizon
	air.Density = look.Density
	air.Color = look.Horizon
	bloom.Enabled = look.Bloom > 0
	bloom.Intensity = look.Bloom
	bloom.Threshold = look.Threshold
	bloom.Radius = if look.Name == "Night" then 8 else 5
	light:SetAttribute("Shafts", look.Shafts > 0)
	light:SetMaterialParameter("shafts", look.Shafts)
	light:SetMaterialParameter("warm", look.Warm or Vector3.one)
	light:SetMaterialParameter("cool", look.Cool or Vector3.one)
	light:SetMaterialParameter("haze", look.Haze or Vector3.one)
	light:SetMaterialParameter("amount", look.Amount)
	light:SetMaterialParameter("reach", look.Reach)
	light:SetMaterialParameter("film", look.Film)
	clouds.Color = look.Cloud
	clouds.Cover = look.Cover
	if glow ~= nil then
		glow:SetMaterialParameter("glow", look.Glow)
	end
	for _, lamp in lamps do
		lamp.Brightness = look.Lamps
	end
end

-- The buttons are the camera script's, which runs where the player is. They send a name.
local names = {}
for _, look in LOOKS do
	table.insert(names, look.Name)
end
local choice = Instance.new("RemoteEvent")
choice.Name = "BlockLook"
choice:SetAttribute("Names", table.concat(names, " "))
choice.Parent = ReplicatedStorage
choice.OnServerEvent:Connect(function(_sender: Player?, name: any)
	for _, look in LOOKS do
		if look.Name == name then
			workspace:SetAttribute("Look", look.Name)
		end
	end
end)

local function Choose()
	local wanted = workspace:GetAttribute("Look")
	for _, look in LOOKS do
		if look.Name == wanted then
			Wear(look)
		end
	end
end
workspace:GetAttributeChangedSignal("Look"):Connect(Choose)
workspace:SetAttribute("Look", "Golden")
Choose()
