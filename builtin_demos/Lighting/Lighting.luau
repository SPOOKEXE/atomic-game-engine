--!strict
-- The lighting suite: six places to look at light, and a panel to change how it is made.
--
-- - Colour room: a closed room whose red and green walls colour the white boxes
-- - Mirror room: what a mirror shows from behind the camera, for the reference path tracer too
-- - Courtyard: an arcade lit by the sun that comes off the paving
-- - Neon hall: mirrors, coloured glass and strips of light in the dark
-- - Causeway: a low sun, haze, clouds and 512 paper lanterns
-- - Lamp field: 512 lamps and 256 clouds of fog
--
-- The panel at the right chooses a scene, a light mode and everything else. "Print settings"
-- writes them out as Luau to paste. Walk, and the camera follows you: drag
-- with the right button to look round. "Walk round" off goes back to the scene's view.
--
-- A run without a mouse takes attributes. `Scene` is a scene's name, `Panel=false` leaves the
-- panel out, and any setting of the panel goes by its key:
--
--     client --script Lighting.luau --flag demo.attributes=Scene=NeonHall,Mode=PathTraced
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

local LightingStage = require((script :: any).LightingStage)
local LightingScenes = require((script :: any).LightingScenes)

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "StarterPlayerScripts is missing")
local demoCamera = starterPlayerScripts:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "DemoCamera is missing")
-- The player's script draws the panel with these modules, and this one shares their list.
local panel = (script :: any).LightingPanel
panel.Parent = demoCamera;
(script :: any).DemoPanel.Parent = demoCamera
local Settings = require(panel.Settings)

local suite = Instance.new("Folder")
suite.Name = Settings.SUITE
suite.Parent = ReplicatedStorage

local stage: any = nil
-- The settings as the scene on show was built with them.
local built: { [string]: any } = {}

-- Has the lamps and what moves as the suite's attributes say.
local function follow()
	local now = stage
	if now == nil then
		return
	end
	now.Moving = suite:GetAttribute("Moving") ~= false
	local power = suite:GetAttribute("LampPower")
	if type(power) == "number" and power ~= now.Power then
		now:SetPower(power)
	end
	local count = suite:GetAttribute("Lamps")
	if now.SetLamps and type(count) == "number" then
		now.SetLamps(count)
	end
end

local function build(scene: any)
	if stage then
		stage:Clear()
	end
	local now = LightingStage.new(scene.Name)
	stage = now
	scene.Build(now)
	now:AddMissingEffects()
	now:Stand(scene.View.Stand)

	suite:SetAttribute("LampPower", 1)
	suite:SetAttribute("LampMax", now.LampMax)
	suite:SetAttribute("Lamps", now.LampMax)
	suite:SetAttribute("Moving", true)
	local Lighting = game:GetService("Lighting")
	suite:SetAttribute("ClockTime", Lighting.ClockTime)
	suite:SetAttribute("Brightness", Lighting.Brightness)
	for _, holder in { suite, demoCamera } :: { Instance } do
		holder:SetAttribute("Name", scene.View.Camera)
		holder:SetAttribute("CFrame", scene.View.Eye)
		holder:SetAttribute("FieldOfView", scene.View.FieldOfView)
		holder:SetAttribute("FarPlaneZ", scene.View.Far)
	end
	table.clear(built)
	for _, setting in Settings.List do
		if setting.Owner == "server" then
			built[setting.Key] = setting.Read()
		end
	end
	suite:SetAttribute("Scene", scene.Name)
	-- Last, since the player's script takes it as the word that a scene stands.
	suite:SetAttribute("Built", ((suite:GetAttribute("Built") or 0) :: number) + 1)
end

local function show(name: unknown): boolean
	for _, scene in LightingScenes do
		if scene.Name == name then
			build(scene)
			return true
		end
	end
	return false
end

local function set(key: unknown, value: unknown): boolean
	local setting: any = if type(key) == "string" then Settings.Find(key) else nil
	if setting == nil or setting.Owner ~= "server" then
		return false
	end
	local checked = Settings.Check(setting, value)
	if checked == nil then
		return false
	end
	setting.Write(checked)
	follow()
	return true
end

local function reset()
	-- In the order of the list, where the mode comes first and fills in the rest.
	for _, setting in Settings.List do
		local value = built[setting.Key]
		if value ~= nil then
			setting.Write(value)
		end
	end
	follow()
	suite:SetAttribute("Resets", ((suite:GetAttribute("Resets") or 0) :: number) + 1)
end

-- What a player asks for in a second: a slider that is dragged sends twenty, a scene is work.
local SETS, SCENES = 60, 4
type Asked = { Second: number, Sets: number, Scenes: number }
local asked: { [Player | string]: Asked } = {}
-- Seconds of the world, which a run faster than time goes through faster as well.
local clock = 0
RunService.Heartbeat:Connect(function(step: number)
	clock += step
end)
local function allowed(sender: Player?, scene: boolean): boolean
	local who: Player | string = sender or "host"
	local second = math.floor(clock)
	local held = asked[who]
	if held == nil or held.Second ~= second then
		held = { Second = second, Sets = 0, Scenes = 0 }
		asked[who] = held
	end
	held.Sets += 1
	held.Scenes += if scene then 1 else 0
	return held.Sets <= SETS and held.Scenes <= SCENES
end
Players.PlayerRemoving:Connect(function(player: Instance)
	asked[player :: Player] = nil
end)

local control = Instance.new("RemoteEvent")
control.Name = Settings.REMOTE
control.Parent = ReplicatedStorage
control.OnServerEvent:Connect(function(sender: Player?, action: any, key: any, value: any)
	if not allowed(sender, action == "Scene") then
		return
	end
	if action == "Set" then
		set(key, value)
	elseif action == "Scene" then
		show(key)
	elseif action == "Reset" then
		reset()
	end
end)

local first = script:GetAttribute("Scene")
if not show(first) then
	if first ~= nil then
		warn(`there is no scene '{first}'`)
	end
	build(LightingScenes[1])
end
demoCamera:SetAttribute("Panel", script:GetAttribute("Panel"))
for _, setting in Settings.List do
	local value = script:GetAttribute(setting.Key)
	if value ~= nil and not set(setting.Key, value) then
		if setting.Owner == "player" then
			demoCamera:SetAttribute(setting.Key, value)
		else
			warn(`'{value}' is no {setting.Key}`)
		end
	end
end
