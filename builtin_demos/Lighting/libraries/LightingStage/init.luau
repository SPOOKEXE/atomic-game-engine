--!strict
-- Holds everything one scene of the suite makes, so that the next one starts in an empty world.
--
-- A scene parents its parts to `stage.World`, its materials to `stage.Storage` and its light to
-- `Lighting` through `stage:Light`, and gives what it does each tick to `stage:Every`.
-- `stage:Clear` then takes all of that away and sets the light service back.
local Lighting = game:GetService("Lighting")
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

local LightingStage = {}
LightingStage.__index = LightingStage

-- Where a scene is seen from, and where a player who walks stands in it.
export type View = { Camera: string, Eye: CFrame, FieldOfView: number, Far: number, Stand: Vector3 }

-- How strong a lamp shines is one property of it, as the scene made it times the suite's power.
type Lamp = { Instance: Instance, Property: string, Strength: number }

export type Stage = typeof(setmetatable(
	{} :: {
		World: Folder,
		Storage: Folder,
		-- Times the lamps' own strength. A scene whose lamps change by themselves reads it.
		Power: number,
		Lamps: { Lamp },
		-- What the slider for the number of lamps switches, and how many there are.
		LampMax: number,
		SetLamps: ((count: number) -> ())?,
		Moving: boolean,
		Lights: { Instance },
		Maps: { [number]: string },
		Beats: { (step: number) -> () },
		Beat: RBXScriptConnection?,
	},
	LightingStage
))

-- The light service as the engine makes it.
local USUAL = {
	Ambient = Lighting.Ambient,
	OutdoorAmbient = Lighting.OutdoorAmbient,
	Brightness = Lighting.Brightness,
	ClockTime = Lighting.ClockTime,
	GeographicLatitude = Lighting.GeographicLatitude,
}

local function resetLight()
	Lighting.Ambient = USUAL.Ambient
	Lighting.OutdoorAmbient = USUAL.OutdoorAmbient
	Lighting.Brightness = USUAL.Brightness
	Lighting.ClockTime = USUAL.ClockTime
	Lighting.GeographicLatitude = USUAL.GeographicLatitude
	Lighting.RenderingProfile = Enum.RenderingProfile.WorldSetting
	-- A ready profile sets every ray setting there is, and off then only switches them.
	Lighting.RaytraceProfile = Enum.RaytraceProfile.Quality
	Lighting.RaytraceProfile = Enum.RaytraceProfile.Off
end

function LightingStage.new(name: string): Stage
	local world = Instance.new("Folder")
	world.Name = name
	world.Parent = workspace
	local storage = Instance.new("Folder")
	storage.Name = `{name}Materials`
	storage.Parent = ReplicatedStorage
	local stage: Stage = (setmetatable :: any)({
		World = world,
		Storage = storage,
		Power = 1,
		Lamps = {},
		LampMax = 0,
		SetLamps = nil,
		Moving = true,
		Lights = {},
		Maps = {},
		Beats = {},
		Beat = nil,
	}, LightingStage)
	stage.Beat = RunService.Heartbeat:Connect(function(step: number)
		if stage.Moving then
			for _, beat in stage.Beats do
				beat(step)
			end
		end
	end)
	return stage
end

-- A child of the light service that goes with the scene: a sky, an effect.
function LightingStage.Light(self: Stage, instance: Instance)
	instance.Parent = Lighting
	table.insert(self.Lights, instance)
end

-- A lamp that the power slider turns. `property` is what says how strong it shines.
function LightingStage.Lamp(self: Stage, instance: Instance, property: string, strength: number)
	table.insert(self.Lamps, { Instance = instance, Property = property, Strength = strength });
	(instance :: any)[property] = strength * self.Power
end

function LightingStage.SetPower(self: Stage, power: number)
	self.Power = power
	for _, lamp in self.Lamps do
		(lamp.Instance :: any)[lamp.Property] = lamp.Strength * power
	end
end

-- Calls `beat` each tick while the scene moves.
function LightingStage.Every(self: Stage, beat: (step: number) -> ())
	table.insert(self.Beats, beat)
end

function LightingStage.Part(
	self: Stage,
	name: string,
	size: Vector3,
	frame: CFrame,
	colour: Color3,
	parent: Instance?
): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.CFrame = frame
	part.Color = colour
	part.Anchored = true
	part.Parent = parent or self.World
	return part
end

-- The name of a picture with one value all over, which is how a roughness or a metalness is given.
function LightingStage.FlatMap(self: Stage, level: number): string
	local known = self.Maps[level]
	if known then
		return known
	end
	local image = Instance.new("EditableImage")
	image.Name = `Flat{level}`
	image.Parent = self.Storage
	assert(image:Resize(4, 4), "a flat map's size was refused")
	local pixels = buffer.create(4 * 4 * 4)
	for offset = 0, 60, 4 do
		buffer.writeu32(pixels, offset, 0xFF000000 + level * 0x010101)
	end
	assert(image:FromBuffer(pixels), "a flat map's buffer was refused")
	self.Maps[level] = image.ContentId
	return image.ContentId
end

-- A plain finish, from 0 to 255 each: a mirror is 0 rough and 255 metal.
function LightingStage.Finish(self: Stage, name: string, roughness: number, metalness: number): Material
	local material = Instance.new("Material")
	material.Name = name
	material.RoughnessMap = self:FlatMap(roughness)
	material.MetalnessMap = self:FlatMap(metalness)
	material.Parent = self.Storage
	return material
end

-- Fog and bloom for the panel to turn up in a scene that has none, both off.
function LightingStage.AddMissingEffects(self: Stage)
	if Lighting:FindFirstChildOfClass("FogEffect") == nil then
		local fog = Instance.new("FogEffect")
		fog.Name = "SuiteFog"
		fog.Enabled = false
		fog.Color = Color3.fromRGB(150, 160, 176)
		fog.Start = 4
		fog.End = 80
		self:Light(fog)
	end
	if Lighting:FindFirstChildOfClass("BloomEffect") == nil then
		local bloom = Instance.new("BloomEffect")
		bloom.Name = "SuiteBloom"
		bloom.Enabled = false
		bloom.Intensity = 0
		bloom.Threshold = 1
		bloom.Radius = 8
		self:Light(bloom)
	end
end

-- Where players start, and those who are here already go. Nobody sees or touches the pad.
function LightingStage.Stand(self: Stage, at: Vector3)
	local pad = Instance.new("SpawnLocation")
	pad.Name = "Stand"
	pad.Size = Vector3.new(2, 0.2, 2)
	pad.Position = at - Vector3.new(0, 0.1, 0)
	pad.Anchored = true
	pad.CanCollide = false
	pad.Visible = false
	pad.Parent = self.World
	for _, player in Players:GetPlayers() do
		local character = (player :: Player).Character
		if character ~= nil then
			character:PivotTo(CFrame.new(at + Vector3.new(0, 3, 0)))
		end
	end
end

function LightingStage.Clear(self: Stage)
	if self.Beat then
		self.Beat:Disconnect()
		self.Beat = nil
	end
	self.World:Destroy()
	self.Storage:Destroy()
	for _, light in self.Lights do
		light:Destroy()
	end
	table.clear(self.Lights)
	table.clear(self.Lamps)
	table.clear(self.Beats)
	self.SetLamps = nil
	resetLight()
end

return LightingStage
