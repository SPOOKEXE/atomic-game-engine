--!strict
-- A valley of blocks that wears a block-game texture pack, lit four ways.
--
-- Press Play and walk about. The buttons at the bottom change the look:
--
--   * `Plain`: the engine's own light and nothing over it
--   * `Golden`: a low warm sun, cool shadows, bloom, and shafts from the sun
--   * `Misty`: a pale morning that fades with distance
--   * `Night`: moonlight, lamps and a wide bloom
--
-- Stone, brick, tile, glass and copper are materials read from three packs with
-- LabPBR maps, all public domain. `docs/engine/TEXTURE_PACKS.md` says how to put
-- them on your local content origin. Without them those blocks keep a flat colour.
--
-- Grass, leaves, plants and water are shaders in this file. Wind and waves move
-- the vertices, so their shadows move as well.
--
-- Run it:
--
--     client --script BlockValley.luau

local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local BLOCK = 2
local ACROSS, DEEP = 46, 38
local POND_LEVEL = 3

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
float Hash(vec2 at) {
	return fract(sin(dot(at, vec2(127.1, 311.7))) * 43758.5453);
}
]]

-- `Vertex` is compiled apart from the rest of a shader and sees no other function of
-- it, so what two shaders share there is text in both.
local WIND = [[
	vec3 at = v.Position;
	float gust = 0.6 + 0.4 * sin(v.Time * 0.7 + at.x * 0.08);
	vec3 wind = gust * vec3(sin(v.Time * 2.1 + at.x * 0.9 + at.z * 0.6), 0.35 * sin(v.Time * 2.9 + at.x * 1.3),
		cos(v.Time * 1.7 + at.z * 0.8 + at.y * 0.5));
]]
local function Waves(at: string, time: string): string
	return `(sin(({at}).x * 1.1 + {time} * 1.6) * 0.5 + sin(({at}).y * 1.5 - {time} * 1.2) * 0.3 + `
		.. `sin((({at}).x + ({at}).y) * 2.3 + {time} * 2.4) * 0.2)`
end

local function Shader(name: string, parent: Instance, source: string): ShaderScript
	local made = Instance.new("ShaderScript")
	made.Name = name
	made.Source = source
	made.Parent = parent
	return made
end

Shader("BlockGrass", workspace, HASH .. [[
#pragma parameter vec3 blade = 0.13, 0.27, 0.045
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

Shader("BlockLeaves", workspace, HASH .. [[
#pragma parameter vec3 leaf = 0.09, 0.2, 0.035
void Vertex(inout VertexInput v) {
]] .. WIND .. [[
	v.Position += wind * 0.09;
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 texel = floor(i.UV * 16.0);
	vec2 side = floor(i.MeshUV);
	float grain = Hash(texel + side * 16.0 + floor(i.Normal.xz * 3.0));
	if (grain < 0.2) discard;
	o.Albedo = leaf * (0.45 + 1.1 * grain);
	o.Roughness = 0.85;
	o.Occlusion = 0.6 + 0.4 * grain;
}
]])

Shader("BlockPlant", workspace, HASH .. [[
#pragma parameter vec3 blade = 0.16, 0.33, 0.06
#pragma parameter vec3 flower = 0.8, 0.12, 0.08
void Vertex(inout VertexInput v) {
]] .. WIND .. [[
	float held = 1.0 - v.UV.y;
	v.Position += wind * vec3(0.3, 0.05, 0.3) * held * held;
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 texel = floor(i.UV * 16.0);
	float plant = floor(i.MeshUV.x);
	float height = 15.0 - texel.y;
	float blades = Hash(vec2(texel.x, plant));
	bool blooms = Hash(vec2(plant, 3.0)) > 0.72;
	float middle = abs(texel.x - 7.5);
	bool petal = blooms && height > 8.0 && height < 13.0 && middle + abs(height - 10.5) < 3.6;
	if (!petal && (blades < 0.45 || height > 3.0 + blades * 9.0) && !(blooms && middle < 1.0 && height < 10.0)) discard;
	o.Albedo = petal ? mix(flower, vec3(0.9, 0.7, 0.1), step(middle, 1.0) * step(abs(height - 10.5), 1.0))
					 : blade * (0.5 + 0.07 * height);
	// Lit as the ground is, or the two sides of a blade differ.
	o.Normal = vec3(0.0, 1.0, 0.0);
	o.Roughness = 0.9;
}
]])

Shader("BlockWater", workspace, [[
#pragma parameter vec3 deep = 0.01, 0.1, 0.12
#pragma parameter vec3 sky = 0.3, 0.45, 0.6
#pragma parameter float swell = 0.09
float Waves(vec2 at, float time) {
	return ]] .. Waves("at", "time") .. [[;
}
void Vertex(inout VertexInput v) {
	if (v.Normal.y > 0.5) v.Position.y += ]] .. Waves("v.Position.xz", "v.Time") .. [[ * swell - swell;
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	// Ripples in steps of a texel, and two sizes of them.
	vec2 at = floor(i.WorldPosition.xz * 8.0) / 8.0;
	const float STEP = 0.125;
	vec2 fine = at * 2.6 + 7.0, broad = at * 0.9;
	vec2 slope = vec2(Waves(fine + vec2(STEP, 0.0), i.Time * 1.4), Waves(fine + vec2(0.0, STEP), i.Time * 1.4)) - Waves(fine, i.Time * 1.4);
	slope += vec2(Waves(broad + vec2(STEP, 0.0), i.Time), Waves(broad + vec2(0.0, STEP), i.Time)) - Waves(broad, i.Time);
	if (i.Normal.y > 0.5) o.Normal = normalize(vec3(-slope.x * 1.6, 1.0, -slope.y * 1.6));
	float edge = pow(1.0 - clamp(dot(o.Normal, i.View), 0.0, 1.0), 3.0);
	o.Albedo = deep;
	o.Emissive = sky * edge;
	o.Roughness = 0.12;
	o.Specular = 1.0;
	o.Alpha = mix(0.55, 0.95, edge);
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
	-- Numbered tiles the pack holds. One is picked for each block.
	Tiles: number?,
	Shader: string?,
	Colour: Color3,
	-- Seen through, so the block behind keeps its face.
	Open: boolean?,
	Transparency: number?,
	Glow: number?,
}

local KINDS: { [string]: Kind } = {
	Stone = { Pack = "mosque/stone", Tiles = 3, Colour = Color3.fromRGB(148, 130, 98) },
	Sand = { Pack = "mosque/sandstone", Tiles = 3, Colour = Color3.fromRGB(220, 190, 160) },
	Brick = { Pack = "mosque/bricks", Tiles = 3, Colour = Color3.fromRGB(186, 152, 92) },
	Marble = { Pack = "mosque/quartz_block", Tiles = 3, Colour = Color3.fromRGB(236, 226, 214) },
	Teal = { Pack = "mosque/prismarine_bricks", Tiles = 15, Colour = Color3.fromRGB(58, 142, 156) },
	Mosaic = { Pack = "mosque/diorite", Tiles = 3, Colour = Color3.fromRGB(214, 190, 170) },
	Frieze = { Pack = "mosque/andesite", Tiles = 3, Colour = Color3.fromRGB(190, 170, 200) },
	Floor = { Pack = "mosque/granite", Tiles = 3, Colour = Color3.fromRGB(150, 138, 116) },
	Wood = { Pack = "mosque/acacia_wood", Colour = Color3.fromRGB(112, 58, 30) },
	Door = { Pack = "mosque/acacia_trapdoor", Colour = Color3.fromRGB(130, 50, 40) },
	Glass = { Pack = "mosque/black_stained_glass", Tiles = 3, Colour = Color3.fromRGB(70, 60, 90), Open = true, Transparency = 0.1 },
	Copper = { Pack = "chronos/copper_block", Tiles = 16, Colour = Color3.fromRGB(200, 164, 142) },
	Grass = { Shader = "BlockGrass", Colour = Color3.fromRGB(96, 140, 60) },
	Leaves = { Shader = "BlockLeaves", Colour = Color3.fromRGB(70, 110, 45), Open = true },
	Water = { Shader = "BlockWater", Colour = Color3.fromRGB(40, 90, 110), Open = true, Transparency = 0.3 },
	Lamp = { Colour = Color3.fromRGB(255, 196, 120), Glow = 6 },
}
-- One row of smoothness from 0 to 100, in two metals.
for step = 0, 10 do
	KINDS[`Gold{step}`] = { Pack = `mattest/gold_block_{step}`, Colour = Color3.fromRGB(240, 198, 94) }
	KINDS[`Iron{step}`] = { Pack = `mattest/iron_block_{step}`, Colour = Color3.fromRGB(134, 130, 126) }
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
			local kind = "Stone"
			if shore then
				kind = "Sand"
			elseif top and (cliff < 0.75 or Hills(x, z, 3, 5) > 0.6) then
				kind = "Grass"
			elseif not top and y >= height - 2 and cliff < 0.2 then
				kind = "Grass"
			end
			Put(x, y, z, kind)
		end
		if pond < 1 then
			Fill(x, height, z, x, POND_LEVEL - 1, z, "Water")
		end
	end
end

-- The hall: brick between marble corners, a tiled frieze, a teal dome.
local x0, x1, z0, z1 = HALL_X - 5, HALL_X + 5, HALL_Z - 5, HALL_Z + 5
Fill(x0 - 2, GROUND - 1, z0 - 1, x1 + 2, GROUND - 1, z1 + 5, "Floor")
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

local function Tree(x: number, z: number, tall: number)
	local ground = heights[z * ACROSS + x + 1]
	Fill(x, ground, z, x, ground + tall - 1, z, "Wood")
	for y = -2, 2 do
		local reach = if y >= 1 then 1.5 else 2.6
		for dx = -2, 2 do
			for dz = -2, 2 do
				local far = math.sqrt(dx * dx + dz * dz)
				if far <= reach and Random(x + dx, z + dz, y) > 0.08 and At(x + dx, ground + tall + y, z + dz) == nil then
					Put(x + dx, ground + tall + y, z + dz, "Leaves")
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
type Face = { Normal: Vector3, Corners: { Vector3 } }
local FACES: { Face } = {
	{ Normal = Vector3.zAxis, Corners = { Vector3.new(0, 0, 1), Vector3.new(1, 0, 1), Vector3.new(1, 1, 1), Vector3.new(0, 1, 1) } },
	{ Normal = -Vector3.zAxis, Corners = { Vector3.new(1, 0, 0), Vector3.new(0, 0, 0), Vector3.new(0, 1, 0), Vector3.new(1, 1, 0) } },
	{ Normal = Vector3.xAxis, Corners = { Vector3.new(1, 0, 1), Vector3.new(1, 0, 0), Vector3.new(1, 1, 0), Vector3.new(1, 1, 1) } },
	{ Normal = -Vector3.xAxis, Corners = { Vector3.new(0, 0, 0), Vector3.new(0, 0, 1), Vector3.new(0, 1, 1), Vector3.new(0, 1, 0) } },
	{ Normal = Vector3.yAxis, Corners = { Vector3.new(0, 1, 1), Vector3.new(1, 1, 1), Vector3.new(1, 1, 0), Vector3.new(0, 1, 0) } },
	{ Normal = -Vector3.yAxis, Corners = { Vector3.new(0, 0, 0), Vector3.new(1, 0, 0), Vector3.new(1, 0, 1), Vector3.new(0, 0, 1) } },
}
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
local water: Material? = nil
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

local function Quad(shape: Shape, corners: { Vector3 }, normal: Vector3, offset: Vector2)
	local first = #shape.Vertices
	for index, corner in corners do
		table.insert(shape.Vertices, { Position = corner, Normal = normal, UV = FACE_UV[index] + offset })
		shape.Low = shape.Low:Min(corner)
		shape.High = shape.High:Max(corner)
	end
	for _, index in { 0, 1, 2, 0, 2, 3 } do
		table.insert(shape.Indices, first + index)
	end
end

local ORIGIN = Vector3.new(-ACROSS / 2, 0, -DEEP / 2)
for y = 0, TALL - 1 do
	for z = 0, DEEP - 1 do
		for x = 0, ACROSS - 1 do
			local name = At(x, y, z)
			if name ~= nil then
				local kind = KINDS[name]
				local pack = kind.Pack
				local mesh = name
				if pack ~= nil and kind.Tiles ~= nil then
					local tile = 1 + math.floor(Random(x + y * 3, z - y * 5, 9) * kind.Tiles)
					pack = `{pack}_{tile}`
					mesh = `{name}{tile}`
				end
				for _, face in FACES do
					local n = face.Normal
					local beside = At(x + n.X, y + n.Y, z + n.Z)
					-- The world's own underside is never seen.
					local hidden = (y == 0 and n.Y < 0)
						or (beside ~= nil and (beside == name or not KINDS[beside].Open))
					if not hidden then
						local corners = {}
						for index, corner in face.Corners do
							corners[index] = (ORIGIN + Vector3.new(x, y, z) + corner) * BLOCK
						end
						-- Whole tiles apart, so a shader can tell the blocks from each other.
						Quad(ShapeOf(mesh, kind, pack), corners, n, Vector2.new(x + z * 7, y + z * 3))
					end
				end
			end
		end
	end
end

-- Grass and flowers: two crossed quads, seen from both sides.
local plant: Kind = { Shader = "BlockPlant", Colour = Color3.fromRGB(96, 140, 60) }
local planted = 0
for z = 1, DEEP - 2 do
	for x = 1, ACROSS - 2 do
		local ground = heights[z * ACROSS + x + 1]
		if At(x, ground - 1, z) == "Grass" and At(x, ground, z) == nil and Random(x, z, 11) > 0.6 then
			planted += 1
			local base = (ORIGIN + Vector3.new(x, ground, z)) * BLOCK
			for _, turn in { 1, -1 } do
				local a = base + Vector3.new(0.3, 0, if turn > 0 then 0.3 else 1.7)
				local b = base + Vector3.new(1.7, 0, if turn > 0 then 1.7 else 0.3)
				local up = Vector3.yAxis * 1.6
				Quad(ShapeOf("Plants", plant), { a, b, b + up, a + up }, Vector3.yAxis, Vector2.new(planted, 0))
				Quad(ShapeOf("Plants", plant), { b, a, a + up, b + up }, Vector3.yAxis, Vector2.new(planted, 0))
			end
		end
	end
end

for name, shape in shapes do
	local mesh = Instance.new("EditableMesh")
	mesh.Name = `{name}Mesh`
	mesh.Parent = workspace
	assert(mesh:SetGeometry(shape.Vertices, shape.Indices), `{name} was refused as a mesh`)
	local part = Instance.new("MeshPart")
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	-- The pond is all in one plane, and a part with no height has no normals.
	part.Size = (shape.High - shape.Low):Max(Vector3.one * 0.05)
	part.Position = (shape.High + shape.Low) / 2
	part.MeshId = mesh.ContentId
	part.Color = if shape.Pack ~= nil then Color3.new(1, 1, 1) else shape.Kind.Colour
	part.Transparency = shape.Kind.Transparency or 0
	-- A lamp's light sits inside its block, which must not shade it.
	part.CastShadow = name ~= "Water" and name ~= "Lamp"
	if shape.Kind.Glow ~= nil then
		part.EmissiveTint = shape.Kind.Colour
		part.EmissiveStrength = shape.Kind.Glow
	end
	if shape.Pack ~= nil or shape.Kind.Shader ~= nil then
		local material = Instance.new("Material")
		if shape.Pack ~= nil then
			material.MaterialId = `packs/{shape.Pack}.amat`
		else
			material.Shader = shape.Kind.Shader
			if name == "Water" then
				water = material
			end
		end
		material.Parent = part
	end
	part.Parent = workspace
end

-- What a character stands on: runs of equal blocks along x, one box each.
local function Solid(x: number, y: number, z: number): boolean
	local name = At(x, y, z)
	return name ~= nil and name ~= "Water" and name ~= "Leaves"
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
sky.Parent = Lighting
local air = Instance.new("Atmosphere")
air.Name = "ValleyAir"
air.Parent = Lighting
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
	Bloom: number,
	Threshold: number,
	Shafts: number,
	Lamps: number,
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
		Name = "Plain", Clock = 13.5, Brightness = 2.4,
		Ambient = Color3.fromRGB(40, 44, 52), Outdoor = Color3.fromRGB(112, 122, 138),
		Zenith = Color3.fromRGB(70, 124, 208), Horizon = Color3.fromRGB(176, 206, 236), Density = 0.1,
		Bloom = 0, Threshold = 1, Shafts = 0, Lamps = 3, Film = 0, Latitude = 35, Amount = 0, Reach = 120,
	},
	{
		Name = "Golden", Clock = 14.6, Brightness = 11,
		Ambient = Color3.fromRGB(26, 30, 44), Outdoor = Color3.fromRGB(58, 70, 104),
		Zenith = Color3.fromRGB(52, 86, 158), Horizon = Color3.fromRGB(255, 188, 120), Density = 0.08,
		Bloom = 0.5, Threshold = 0.9, Shafts = 0.8, Lamps = 14, Film = 1, Latitude = 60,
		Warm = Vector3.new(1.16, 1.0, 0.8), Cool = Vector3.new(0.82, 0.96, 1.28),
		Haze = Vector3.new(0.95, 0.62, 0.36), Amount = 0.3, Reach = 220,
	},
	{
		Name = "Misty", Clock = 14, Brightness = 8,
		Ambient = Color3.fromRGB(52, 58, 64), Outdoor = Color3.fromRGB(126, 138, 148),
		Zenith = Color3.fromRGB(142, 164, 182), Horizon = Color3.fromRGB(212, 218, 216), Density = 0.09,
		Bloom = 0.35, Threshold = 0.8, Shafts = 1.2, Lamps = 14, Film = 1, Latitude = -74,
		Warm = Vector3.new(1.05, 1.02, 0.94), Cool = Vector3.new(0.92, 1.0, 1.08),
		Haze = Vector3.new(0.4, 0.45, 0.48), Amount = 0.6, Reach = 110,
	},
	{
		Name = "Night", Clock = 22.5, Brightness = 0.5,
		Ambient = Color3.fromRGB(10, 13, 22), Outdoor = Color3.fromRGB(20, 27, 48),
		Zenith = Color3.fromRGB(2, 3, 9), Horizon = Color3.fromRGB(12, 18, 36), Density = 0.04,
		Bloom = 0.9, Threshold = 0.6, Shafts = 0, Lamps = 45, Film = 1, Latitude = 35,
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
	if water ~= nil then
		-- What a grazing view of the pond shows is the horizon.
		local shown = look.Horizon
		water:SetMaterialParameter("sky", Vector3.new(shown.R ^ 2.2, shown.G ^ 2.2, shown.B ^ 2.2) * 0.8)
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
