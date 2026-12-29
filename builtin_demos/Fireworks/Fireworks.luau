--!strict
-- Fireworks over a night field, ported from the Godot project FireHazardLabV2. Shells climb
-- from three mortars, burst, and leave sparks that fall and fade and smoke that drifts off.
--
-- A shell is one `VisualEffect` out of `libraries/FireworkKit`: `Presets.luau` has the
-- numbers of the source, `Shell.luau` makes emitters of them and `Field.luau` is the place.
-- This script only says when which one goes up. Nothing of it casts light: a star is
-- brighter than white, and the glow round it is the bloom's.
--
-- Run it:
--
--     client --script Fireworks.luau
--     client --script Fireworks.luau --flag demo.attributes=Preset=4,Still=1
--
-- Left alone it plays a show that ends in a finale and starts over. Space sends up the shell
-- that is picked, 1 to 6 pick one, F starts the finale, the arrow keys move the mortars and
-- C clears the sky.
--
-- Attributes, for a picture or a measurement:
--   Preset   1 to 6: only this shell, again and again, straight up from the middle mortar
--   Every    seconds from one of those to the next, 12 if left out
--   Finale   1: the finale at once, again and again
--   Still    1: no text over the picture
--   Eye, Aim, Lens  where the camera stands, what it looks at, as 0_2_30, and its angle
--   Seed     what the show's turns and tilts are drawn from

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local StarterPlayer = game:GetService("StarterPlayer")

-- Before anything that takes time, as the camera reads them as soon as someone watches.
local scripts = StarterPlayer:FindFirstChild("StarterPlayerScripts")
local companion = if scripts ~= nil then scripts:FindFirstChild("DemoCamera") else nil
if companion ~= nil then
	for _, name in { "Still", "Eye", "Aim", "Lens" } do
		companion:SetAttribute(name, script:GetAttribute(name))
	end
end

local kit = (script :: any).FireworkKit
local Field = require(kit.Field)
local Presets = require(kit.Presets)
local Shell = require(kit.Shell)

local function Number(name: string): number?
	return tonumber(script:GetAttribute(name))
end
local ONLY = Number("Preset")
local EVERY = Number("Every") or 12
local FINALE = Number("Finale") == 1
local dice = Random.new(Number("Seed") or 719)

Field.Sky()
Field.Land()
Field.MoonRise()
local rack = Field.Rack(Vector3.zero)

-- One of each is made here, out of the world, and what flies is a clone of it.
local shells = Instance.new("Folder")
shells.Name = "FireworkShells"
shells.Parent = ReplicatedStorage
local templates: { VisualEffect } = {}
for index, preset in Presets do
	templates[index] = Shell.Build(preset)
	templates[index].Parent = shells
end

-- --- shots ---------------------------------------------------------------------

local MOST = 32
local clock = 0
local bursts = 0
type Shot = { Effect: VisualEffect, BurstAt: number?, OverAt: number }
local shots: { Shot } = {}

-- Sends one up from a mortar, or from as far beside it as `aside` says, leaning by degrees to
-- the right and towards who watches.
local function Launch(index: number, mortar: number, right: number?, near: number?, aside: number?)
	local preset = Presets[index]
	if #shots >= MOST then
		(table.remove(shots, 1) :: Shot).Effect:Destroy()
	end
	local effect = templates[index]:Clone() :: VisualEffect
	local lean = right or dice:NextNumber(-1, 1) * preset.Launch.Tilt
	local mouth: Vector3 = rack.Position + Field.Mouths[mortar] + Vector3.new(aside or 0, 0, 0)
	effect.CFrame = CFrame.new(mouth)
		* CFrame.Angles(math.rad(near or dice:NextNumber(-1, 1) * preset.Launch.Tilt), 0, -math.rad(lean))
		-- Turned about its own way up, so that no two bursts of a kind look the same.
		* CFrame.Angles(0, dice:NextNumber(0, 2 * math.pi), 0)
	effect.Parent = workspace
	effect:Play()
	table.insert(shots, {
		Effect = effect,
		BurstAt = if #preset.Stars > 0 then clock + preset.Launch.Time else nil,
		OverAt = clock + Shell.Length(preset),
	})
	workspace:SetAttribute("FireworksPreset", preset.Name)
	workspace:SetAttribute("FireworksShots", #shots)
end

local function Clear()
	for _, shot in shots do
		shot.Effect:Destroy()
	end
	table.clear(shots)
	workspace:SetAttribute("FireworksShots", 0)
end

-- --- the show ------------------------------------------------------------------
-- When, which shell, from which mortar, its lean, and how far beside the mortar.

type Cue = { number }
local OPENING: { Cue } = {
	{ 0.5, 3, 2, 0 },
	{ 7, 1, 1, -12 },
	{ 7.5, 1, 3, 12 },
	{ 8, 1, 2, 0 },
	{ 14, 4, 2, 0 },
	{ 22.5, 2, 1, -9 },
	{ 23, 2, 3, 9 },
	{ 28, 5, 1, -10 },
	{ 28.7, 5, 3, 10 },
	{ 29.4, 5, 2, 0 },
	{ 35, 6, 1, -8 },
	{ 35.3, 6, 2, 0 },
	{ 35.6, 6, 3, 8 },
}
local function FinaleCues(from: number): { Cue }
	local cues: { Cue } = {}
	local time = from
	for wave = 0, 3 do
		-- Comets fan out of the grass under what still hangs in the sky.
		for side = -2, 2 do
			table.insert(cues, { time + math.abs(side) * 0.12, 6, 2, side * 9, side * 7 })
		end
		local kinds = { { 1, 3 }, { 2, 1 }, { 3, 2 }, { 4, 1 } }
		table.insert(cues, { time + 0.6, kinds[wave + 1][1], 1, -10, -16 })
		table.insert(cues, { time + 0.8, kinds[wave + 1][1], 3, 10, 16 })
		table.insert(cues, { time + 1.1, kinds[wave + 1][2], 2, 0, 0 })
		time += 1.9
	end
	for side = -2, 2 do
		table.insert(cues, { time + 0.4 + math.abs(side) * 0.18, if side == 0 then 4 else 1, 2, side * 8, side * 14 })
	end
	return cues
end

local cues: { Cue } = {}
local restart = 0
local function Schedule(from: number)
	table.clear(cues)
	if ONLY ~= nil then
		cues[1] = { from + 0.3, math.clamp(math.floor(ONLY), 1, #Presets), 2, 0 }
		restart = from + EVERY
		return
	end
	local start = from
	if not FINALE then
		for _, cue in OPENING do
			local later = table.clone(cue)
			later[1] += from
			table.insert(cues, later)
		end
		start = from + 41
	end
	for _, cue in FinaleCues(start + 0.3) do
		table.insert(cues, cue)
	end
	restart = start + 22
end
Schedule(0)

-- --- who asks ------------------------------------------------------------------

local picked = math.clamp(math.floor(ONLY or 1), 1, #Presets)
-- After a key the show waits this long before it goes on by itself.
local PATIENCE = 14

local remote = Instance.new("RemoteEvent")
remote.Name = "FireworksControl"
remote.Parent = ReplicatedStorage
remote.OnServerEvent:Connect(function(_sender: Player?, payload: any)
	if typeof(payload) ~= "string" then
		return
	end
	if payload == "Launch" then
		Launch(picked, dice:NextInteger(1, #Field.Mouths))
		Schedule(clock + PATIENCE)
	elseif payload == "Finale" then
		table.clear(cues)
		for _, cue in FinaleCues(clock) do
			table.insert(cues, cue)
		end
		restart = clock + 22
	elseif payload == "Clear" then
		Clear()
		Schedule(clock + PATIENCE)
	elseif string.match(payload, "^Preset[1-6]$") then
		picked = tonumber(string.sub(payload, 7)) :: number
		workspace:SetAttribute("FireworksPreset", Presets[picked].Name)
	else
		local x, z = string.match(payload, "^Move=(%-?[%d.]+),(%-?[%d.]+)$")
		local right, back = tonumber(x), tonumber(z)
		if right ~= nil and back ~= nil then
			local to = rack.Position + Vector3.new(math.clamp(right, -5, 5), 0, math.clamp(back, -5, 5))
			local moved = Vector3.new(math.clamp(to.X, -70, 70), 0, math.clamp(to.Z, -70, 50)) - rack.Position
			rack.Position += moved
			for _, piece in rack:GetChildren() do
				(piece :: BasePart).Position += moved
			end
		end
	end
end)

RunService.Heartbeat:Connect(function(delta: number)
	clock += math.min(delta, 0.1)
	if clock >= restart then
		Schedule(clock)
	end
	for at = #cues, 1, -1 do
		local cue = cues[at]
		if clock >= cue[1] then
			table.remove(cues, at)
			Launch(cue[2], cue[3], cue[4], if ONLY ~= nil then 0 else nil, cue[5])
		end
	end
	for at = #shots, 1, -1 do
		local shot = shots[at]
		if shot.BurstAt ~= nil and clock >= shot.BurstAt then
			shot.BurstAt = nil
			bursts += 1
			workspace:SetAttribute("FireworksBursts", bursts)
		end
		if clock >= shot.OverAt then
			shot.Effect:Destroy()
			table.remove(shots, at)
			workspace:SetAttribute("FireworksShots", #shots)
		end
	end
end)

workspace:SetAttribute("FireworksPreset", Presets[picked].Name)
workspace:SetAttribute("FireworksShots", 0)
workspace:SetAttribute("FireworksBursts", 0)
print("fireworks: the field is ready")
