--!strict
-- A pond with a light crate and a heavy one, and a flood that pours into a simulated box.
-- Server program only: it runs the physics that pushes parts and steps the flood.
local RunService = game:GetService("RunService")

local floor = Instance.new("Part")
floor.Anchored = true
floor.Size = Vector3.new(200, 2, 200)
floor.Position = Vector3.new(0, 11, 0)
floor.Parent = workspace

local pond = Instance.new("WaterBody")
pond.Shape = Enum.WaterShape.Rectangle
pond.Position = Vector3.new(0, 20, 0) -- the middle of the surface
pond.Size = Vector3.new(30, 8, 30)
pond.WaveModel = Enum.WaterWaveModel.Calm
pond.Parent = workspace

local function Crate(name: string, x: number, density: number): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = false
	part.Size = Vector3.new(2, 2, 2)
	part.Position = Vector3.new(x, 19.5, 0)
	part.Parent = workspace
	part.CustomPhysicalProperties = true -- without it Density is ignored and Mass stays 1
	part.Density = density -- kg per cubic metre, fresh water is 1000
	return part
end
local floater = Crate("Floater", -4, 400)
local sinker = Crate("Sinker", 4, 2600)
local hull = Instance.new("Buoyancy") -- only to change how this part floats
hull.DragScale = 1.5
hull.Parent = floater

local flood = Instance.new("WaterBody")
flood.Shape = Enum.WaterShape.Simulated
flood.Position = Vector3.new(60, 16, 0)
flood.Size = Vector3.new(16, 4, 16)
flood.CellSize = 0.5
flood.Parent = workspace
local spring = Instance.new("WaterSource")
spring.Position = Vector3.new(60, 17, 0)
spring.Rate = 20 -- cubic metres a second; below zero drains
spring.Radius = 1
spring.Parent = flood

local ticks = 0
RunService.Heartbeat:Connect(function()
	ticks += 1
	if ticks ~= 58 then
		return
	end
	for _, part in { floater, sinker } do
		local contact = part:GetWaterContact()
		print(`{part.Name}: {part.Mass} kg, y {part.Position.Y} submerged {if contact then contact.Submerged else 0}`)
	end
	print(`flood holds {flood:GetVolume()} m3, AddWater said {flood:AddWater(5, Vector3.new(58, 16, 2), 2)}`)
end)
