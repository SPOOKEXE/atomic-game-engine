--!strict
-- Fireworks over a night field. Shells climb from three mortars, burst, and leave sparks that
-- fall and fade and smoke that drifts off. Six of them come from the Godot project
-- FireHazardLabV2, and eight are made of bursts that start bursts: one star into five, into
-- twenty-five, into a hundred and twenty-five.
--
-- A shell is a `VisualEffect` with others inside it, out of `libraries/FireworkKit`:
-- `Presets.luau` has the numbers and which burst follows on which star, `Shell.luau` makes
-- emitters and events of them and `Field.luau` is the place. This script only says when which
-- one goes up.
--
-- Run it:
--
--     client --script Fireworks.luau
--     client --script Fireworks.luau --flag demo.attributes=Preset=4,Still=1
--
-- Left alone it plays a show that ends in a finale and starts over. Space sends up the shell
-- that is picked, 1 to 9 and 0 pick one and [ and ] the one before or after, F starts the
-- finale, L turns the lamps off or on, the arrow keys move the mortars and C clears the sky.
--
-- Attributes, for a picture or a measurement:
--   Preset   1 to 14: only this shell, again and again, straight up from the middle mortar
--   Every    seconds from one of those to the next, 12 if left out
--   Finale   1: the finale at once, again and again
--   Lights   0: the shells shine and light nothing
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
local lit = Number("Lights") ~= 0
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
local sizes: { { Name: string, High: number, Wide: number } } = {}
for index, preset in Presets do
	local high, wide = Shell.Size(preset)
	sizes[index] = { Name = preset.Name, High = high, Wide = wide }
	templates[index] = Shell.Build(preset)
	Shell.Lights(templates[index], lit)
	templates[index].Parent = shells
end
Field.Board(rack, sizes)

-- --- shots ---------------------------------------------------------------------

local MOST = 72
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
		BurstAt = if #preset.Pops > 0 or preset.Mine ~= nil then clock + preset.Launch.Time else nil,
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
-- When, which shell, from which mortar, its lean, how far beside the mortar and how far
-- towards who watches it leans.

local GOLD, SILVER, RED_HEART, CROSSETTE, LIFETIME, COMET, CASCADE, EGGS, WILLOW, SATURN, PALM, STROBE, TRIPLE, MINE = 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14
type Cue = { number }
local OPENING: { Cue } = {
	{ 0.5, RED_HEART, 2, 0 },
	{ 6.5, CASCADE, 2, 0 },
	{ 13, SATURN, 1, -10 },
	{ 13.6, SATURN, 3, 10 },
	{ 18.5, PALM, 2, 0 },
	{ 23.5, STROBE, 1, -8 },
	{ 24.1, STROBE, 3, 8 },
	{ 29.5, TRIPLE, 1, -11 },
	{ 30.1, TRIPLE, 3, 11 },
	{ 35.5, CROSSETTE, 2, 0 },
	{ 41.5, MINE, 1, 0 },
	{ 41.5, MINE, 3, 0 },
	{ 42.4, EGGS, 2, 0 },
	{ 48.5, LIFETIME, 1, -10 },
	{ 49, LIFETIME, 3, 10 },
	{ 49.6, SILVER, 2, 0 },
	{ 54.5, WILLOW, 2, 0 },
}
local SOLO = 61
-- Comets fan out of the grass, one after another from one side to the other.
local function Sweep(cues: { Cue }, from: number, way: number)
	for at = -4, 4 do
		table.insert(cues, { from + (at * way + 4) * 0.09, COMET, 2, at * 6.5, at * 4.5 })
	end
end
local function Mines(cues: { Cue }, from: number)
	for at = -2, 2 do
		table.insert(cues, { from + math.abs(at) * 0.14, MINE, 2, at * 3, at * 13 })
	end
end
-- It grows for four waves, holds its breath and ends in a curtain of gold that crackles.
local function FinaleCues(from: number): { Cue }
	local cues: { Cue } = {}
	Sweep(cues, from, 1)
	Mines(cues, from + 1.2)
	local waves = { { GOLD, RED_HEART }, { SATURN, CROSSETTE }, { STROBE, CASCADE }, { EGGS, SILVER } }
	for wave, kinds in waves do
		local time = from + 1.6 + (wave - 1) * 2.3
		table.insert(cues, { time, kinds[1], 1, -11, -17 })
		table.insert(cues, { time + 0.2, kinds[1], 3, 11, 17 })
		table.insert(cues, { time + 0.6, kinds[2], 2, 0, 0 })
		if wave == 1 then
			table.insert(cues, { time + 1.1, LIFETIME, 2, -9, -30 })
			table.insert(cues, { time + 1.1, LIFETIME, 2, 9, 30 })
		elseif wave == 2 then
			Sweep(cues, time + 1, -1)
		elseif wave == 3 then
			Mines(cues, time + 1.1)
		elseif wave == 4 then
			table.insert(cues, { time + 0.2, TRIPLE, 2, -13, -34 })
			table.insert(cues, { time + 0.2, TRIPLE, 2, 13, 34 })
		end
	end
	local last = from + 11.6
	Mines(cues, last)
	Sweep(cues, last + 0.1, 1)
	for side = -2, 2 do
		table.insert(cues, { last + 0.9 + math.abs(side) * 0.16, WILLOW, 2, side * 11, side * 15 })
	end
	for side = -1, 1 do
		table.insert(cues, { last + 2.6 + math.abs(side) * 0.2, EGGS, 2, side * 13, side * 18 })
	end
	table.insert(cues, { last + 3, PALM, 2, 0, 0 })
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
		start = from + SOLO
	end
	for _, cue in FinaleCues(start + 0.3) do
		table.insert(cues, cue)
	end
	restart = start + 27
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
		restart = clock + 27
	elseif payload == "Clear" then
		Clear()
		Schedule(clock + PATIENCE)
	elseif payload == "Lights" then
		lit = not lit
		for _, template in templates do
			Shell.Lights(template, lit)
		end
		for _, shot in shots do
			Shell.Lights(shot.Effect, lit)
		end
		workspace:SetAttribute("FireworksLights", lit)
	elseif payload == "Next" or payload == "Previous" then
		picked = (picked - 1 + (if payload == "Next" then 1 else -1)) % #Presets + 1
		workspace:SetAttribute("FireworksPreset", Presets[picked].Name)
	elseif string.match(payload, "^Preset%d%d?$") then
		picked = math.clamp(tonumber(string.sub(payload, 7)) :: number, 1, #Presets)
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
workspace:SetAttribute("FireworksLights", lit)
print("fireworks: the field is ready")
