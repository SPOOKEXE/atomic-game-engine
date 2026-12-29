--!strict
-- Smooth terrain built, layered, dug and asked about from a script.
local ground = workspace.Terrain
ground.Smooth = true

local function Layer(index: number, colour: Color3, minimum: number, maximum: number)
	local layer = Instance.new("TerrainLayer")
	layer.Index = index
	layer.Color = colour
	layer.MinimumSlope = minimum
	layer.MaximumSlope = maximum
	layer.Parent = ground
end
Layer(0, Color3.fromRGB(80, 120, 60), 0, 35)
Layer(1, Color3.fromRGB(120, 110, 100), 35, 180)

assert(ground:FillBlock(Vector3.new(0, -8, 0), Vector3.new(64, 16, 64)), "block refused")
assert(ground:FillBall(Vector3.new(20, 0, 0), 8, 1, 3), "ball refused")

local above = Vector3.new(0, 40, 0)
local before = assert(ground:FindGround(above, Vector3.new(0, -80, 0)), "no ground")
assert(ground:DigBall(Vector3.zero, 6, 1), "dig refused")
local after = assert(ground:FindGround(above, Vector3.new(0, -80, 0)), "no ground under the hole")
print(`ground at {before.Y} m, {after.Y} m after digging`)
print(`distance in the hole {ground:GetDistance(Vector3.zero)} m, in solid ground {ground:GetDistance(Vector3.new(0, -10, 0))} m`)

-- A heightfield of your own: float32 metres over `corner`, x first, then row by row.
local columns = 17
local heights = buffer.create(columns * columns * 4)
for z = 0, columns - 1 do
	for x = 0, columns - 1 do
		buffer.writef32(heights, (z * columns + x) * 4, 2 + 3 * math.sin(x / 3) * math.cos(z / 3) + 3)
	end
end
assert(ground:FillHeights(Vector3.new(40, 0, -8), 1, columns, heights), "heights refused")
local hill = assert(ground:FindGround(Vector3.new(44, 40, 0), Vector3.new(0, -80, 0)), "no hill")
print(`heightfield top at x 44: {hill.Y} m`)
