--!strict
-- The passage of the station: shots 6 and 7.
local Lighting = game:GetService("Lighting")

local Beams = require(script.Beams)
local Plan = require(script.Plan)
local Types = require(script.Parent.DerelictShow.Types)

local v = Vector3.new

local COLOURS = {
	Pale = Color3.fromRGB(188, 186, 178),
	Steel = Color3.fromRGB(96, 98, 102),
	Dark = Color3.fromRGB(38, 40, 44),
	Green = Color3.fromRGB(94, 118, 98),
	Red = Color3.fromRGB(150, 20, 26),
}

local function build(parent: Instance, origin: CFrame)
	local function box(name: string, colour: string, x0: number, x1: number, y0: number, y1: number, z0: number, z1: number): Part
		local part = Instance.new("Part")
		part.Name = name
		part.Size = v(x1 - x0, y1 - y0, z1 - z0)
		part.CFrame = origin * CFrame.new((x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2)
		part.Color = COLOURS[colour]
		part.Anchored = true
		part.CanCollide = false
		part.Parent = parent
		return part
	end
	local half, high, far = Plan.Half, Plan.High, -Plan.Bay * (Plan.Doors - 1)
	box("Floor", "Dark", -1.6, 1.6, -0.2, 0, far - 4, Plan.Back)
	box("Ceiling", "Steel", -1.6, 1.6, high, high + 0.2, far - 4, Plan.Back)
	box("Left", "Pale", -half - 0.2, -half, 0, high, far, Plan.Back)
	box("BackWall", "Pale", -1.6, 1.6, 0, high, Plan.Back, Plan.Back + 0.2)
	box("FarWall", "Pale", -1.6, 1.6, 0, high, far - 4.2, far - 4)
	local deep = Plan.WindowDeep
	for bay = 0, Plan.Doors - 1 do
		local middle = Plan.Middle(bay)
		local near = if bay == 0 then Plan.Back else middle + Plan.Bay / 2
		local low, top = Plan.WindowY - Plan.WindowHigh / 2, Plan.WindowY + Plan.WindowHigh / 2
		box("Sill", "Pale", half, half + deep, 0, low, middle - 1.5, near)
		box("Lintel", "Pale", half, half + deep, top, high, middle - 1.5, near)
		box("Jamb", "Pale", half, half + deep, low, top, middle - 1.5, middle - Plan.WindowWide / 2)
		box("Jamb", "Pale", half, half + deep, low, top, middle + Plan.WindowWide / 2, near)
		for bar = 1, Plan.Panes - 1 do
			local z = middle - Plan.WindowWide / 2 + Plan.WindowWide * bar / Plan.Panes
			box("Bar", "Dark", half + deep - 0.03, half + deep, low, top, z - Plan.Bar / 2, z + Plan.Bar / 2)
		end
	end
	for door = 0, Plan.Doors - 1 do
		local z = -Plan.Bay * door
		local wide, front, back = Plan.DoorWide / 2, z + Plan.DoorDeep / 2, z - Plan.DoorDeep / 2
		box("DoorLeft", "Steel", -half, -wide, 0, high, back, front)
		box("DoorRight", "Steel", wide, half, 0, high, back, front)
		box("DoorTop", "Steel", -wide, wide, Plan.DoorLow + Plan.DoorHigh, high, back, front)
	end
	for index = 0, 4 do
		box("Locker", "Green", -half, -half + 0.12, 0.1, 2.0, -2.8 + index * 0.52, -2.3 + index * 0.52)
	end
	box("Bag", "Red", -0.95, -0.4, 1.0, 1.3, 0.9, 1.2)
	box("Photo", "Pale", -0.21, 0.01, 1.4, 1.555, 2.1, 2.101)
	Beams.Build(parent, origin)
	Beams.Dust(0.05)
end

local SET: Types.SetModule = {
	Name = "Passage",
	Build = build,
	Step = function(_shot: number, _seconds: number)
		local sun = Plan.Sun
		Lighting.ClockTime = 12 + math.deg(math.asin(sun.X)) / 15
		Lighting.GeographicLatitude = math.deg(math.atan2(sun.Z, sun.Y))
		Lighting.Brightness = 6 / sun.Y
		local traced = workspace:GetAttribute("Raster") ~= true
		Lighting.RenderingProfile = if traced then "Ray Traced Quality" else "Raster Upscaled"
	end,
	Shots = {
		{
			Id = 6, Seconds = 5, Look = "PassageSun",
			Keys = {
				{ At = 0, Eye = v(-0.38, 1.58, 3.3), Aim = v(0.12, 1.36, 1.2), Fov = 52, Roll = 5, Focus = 1.1 },
				{ At = 1, Eye = v(-0.36, 1.55, 3.0), Aim = v(0.14, 1.4, 1.0), Fov = 52, Roll = 2, Focus = 0.9 },
			},
			Cues = { { At = 0, Clip = "CatchPhoto", From = CFrame.lookAlong(v(0.95, 0.9, 2.0), v(-0.94, 0, 0.3)), To = CFrame.lookAlong(v(0.62, 0.98, 1.9), v(-0.94, 0, 0.3)) } },
		},
		{
			Id = 7, Seconds = 3.3, Look = "PassageSun",
			Keys = {
				{ At = 0, Eye = v(0.42, 1.42, -0.3), Aim = v(-0.5, 1.25, -2.6), Fov = 54, Roll = -4 },
				{ At = 1, Eye = v(0.36, 1.46, -2.2), Aim = v(-0.1, 1.3, -6.5), Fov = 54, Roll = 3 },
			},
			Cues = { { At = 0, Clip = "PushOff", From = CFrame.lookAlong(v(-0.45, 1.05, -2.2), v(0.15, 0, -1)), To = CFrame.lookAlong(v(0, 1.15, -7), v(0.05, 0, -1)) } },
		},
	},
}

return SET
