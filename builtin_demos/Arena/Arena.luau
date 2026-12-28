--!strict
-- The other end of a teleport, and a ring to stand in.
--
-- **A second world exists so that `TeleportService` has somewhere to go.** The
-- Teleport bus has been able to move a payload between two worlds since v0.2 and
-- the studio has run several worlds in parallel since then - and there were no
-- two worlds a player could be in, because there were no players. A teleport
-- with one world is a delete.
--
-- Paired with `Playground.luau`. `ArenaPad.luau` is the pad back; it is a
-- separate file for the reason `PlaygroundPad.luau` gives - a scene that names a
-- destination is a scene that only works where that destination exists, and the
-- playground is also what `scripts/demos/run-local-server.sh` hosts on its own.
--
-- The place is a walled sand arena at dusk under a dusty red sky: stands rise
-- behind the walls, torches burn along their tops, and stepped bastions in the
-- four corners climb to the wall walk. The targets wait at the north end.
--
-- Features in one frame from the demo camera:
-- - three `Humanoid` targets the server-side raycast weapon damages and resets
-- - SkyboxCompute (Sunset), AtmosphereProcedural (Mars), CloudCompute
--   (Stratus) and StarsEffect coming out over the stands
-- - emissive torches with a `PointLight` each, flickering on Heartbeat, and
--   BloomEffect on their flames
-- - the `ArenaHud` crosshair from StarterGui
--
-- Run it: `client --script Arena.luau` for the preview, or host it with the
-- server and connect to fire (see `Arena.client.luau`).

local ARENA_RADIUS = 60
local WALL_HEIGHT = 12

local workspace = game:GetService("Workspace")
local Lighting = game:GetService("Lighting")

-- Sky and sun ---------------------------------------------------------------

-- Just before sunset, so the walls cast long shadows across the sand and the
-- torches carry the light as it goes.
Lighting.ClockTime = 17.9
Lighting.GeographicLatitude = 30
Lighting.Brightness = 1.6
Lighting.Ambient = Color3.fromRGB(44, 30, 30)
Lighting.OutdoorAmbient = Color3.fromRGB(110, 78, 70)

local sky = Instance.new("SkyboxCompute")
sky.Name = "DuskSky"
sky.Shader = Enum.SkyboxComputeShader.Sunset
sky.SunSize = 0.05
sky.Seed = 66
sky.Parent = Lighting

local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "DustyAir"
atmosphere.Shader = Enum.AtmosphereProceduralShader.Mars
atmosphere.Density = 0.3
atmosphere.Haze = 0.7
atmosphere.Glare = 0.5
atmosphere.Samples = 12
atmosphere.Parent = Lighting

local clouds = Instance.new("CloudCompute")
clouds.Name = "DuskClouds"
clouds.Shader = Enum.CloudComputeShader.Stratus
clouds.Color = Color3.fromRGB(255, 150, 120)
clouds.Cover = 0.35
clouds.Density = 0.5
clouds.WindSpeed = 3
clouds.Seed = 31
clouds.Parent = Lighting

local stars = Instance.new("StarsEffect")
stars.Name = "FirstStars"
stars.Density = 0.08
stars.Brightness = 0.5
stars.Seed = 12
stars.Parent = Lighting

local fog = Instance.new("FogEffect")
fog.Name = "DustHaze"
fog.Color = Color3.fromRGB(150, 92, 74)
fog.Start = 120
fog.End = 700
fog.Parent = Lighting

local bloom = Instance.new("BloomEffect")
bloom.Name = "TorchGlow"
bloom.Threshold = 1.1
bloom.Intensity = 0.6
bloom.Radius = 8
bloom.Parent = Lighting

local FLOOR = Color3.new(0.62, 0.50, 0.36)
local PAD = Color3.new(0.85, 0.45, 0.15)
local WALL = Color3.new(0.42, 0.34, 0.30)

local function block(name: string, size: Vector3, at: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.Position = at
	part.Color = colour
	part.Anchored = true
	part.Parent = workspace
	return part
end

-- Clear of a baseplate's top face at y = 0: coplanar surfaces do not flicker in
-- this engine, they resolve stably to whichever one the draw order happens to
-- favour. `scripts/demos/zfight-scan.sh` holds the control for that.
local GROUND_LIFT = 0.01

block("Ground", Vector3.new(ARENA_RADIUS * 2, 4, ARENA_RADIUS * 2), Vector3.new(0, -2 + GROUND_LIFT, 0), FLOOR)

-- Where an arriving character stands. The name is the contract:
-- `scene::FindSpawn` looks for exactly this under `Workspace`.
block("SpawnLocation", Vector3.new(14, 1, 14), Vector3.new(0, 0.5, 0), PAD)

-- Four walls, so the arena reads as a room rather than as a slab. Set back from
-- the edge, because a wall exactly on the boundary of the floor is a wall you
-- can fall past.
local INSET = ARENA_RADIUS - 4
block("WallNorth", Vector3.new(INSET * 2, WALL_HEIGHT, 2), Vector3.new(0, WALL_HEIGHT / 2, -INSET), WALL)
block("WallSouth", Vector3.new(INSET * 2, WALL_HEIGHT, 2), Vector3.new(0, WALL_HEIGHT / 2, INSET), WALL)
block("WallWest", Vector3.new(2, WALL_HEIGHT, INSET * 2), Vector3.new(-INSET, WALL_HEIGHT / 2, 0), WALL)
block("WallEast", Vector3.new(2, WALL_HEIGHT, INSET * 2), Vector3.new(INSET, WALL_HEIGHT / 2, 0), WALL)

-- Something to jump onto, so the arena is worth walking around in.
for index = 1, 6 do
	local angle = (index / 6) * math.pi * 2
	block(
		"Pillar" .. index,
		Vector3.new(6, 4 + index, 6),
		Vector3.new(math.cos(angle) * 24, (4 + index) / 2, math.sin(angle) * 24),
		WALL
	)
end

-- Scenery ---------------------------------------------------------------------
--
-- All of it outside the walls or in the corners, clear of the middle where the
-- players spawn and the line from there to the targets.

local STAND = Color3.new(0.46, 0.38, 0.32)

-- The plain around the arena, under its floor so the two tops never meet.
block("Plain", Vector3.new(1600, 1, 1600), Vector3.new(0, -0.8, 0), Color3.new(0.52, 0.38, 0.28))

-- Three tiers of stands behind each wall, each taller and further out.
for tier = 1, 3 do
	local offset = INSET + 1 + tier * 4
	local height = WALL_HEIGHT + tier * 3
	local span = (offset + 2) * 2
	local shade = Color3.new(STAND.R + tier * 0.03, STAND.G + tier * 0.02, STAND.B + tier * 0.02)
	block(`StandNorth{tier}`, Vector3.new(span, height, 4), Vector3.new(0, height / 2, -offset), shade)
	block(`StandSouth{tier}`, Vector3.new(span, height, 4), Vector3.new(0, height / 2, offset), shade)
	block(`StandWest{tier}`, Vector3.new(4, height, span), Vector3.new(-offset, height / 2, 0), shade)
	block(`StandEast{tier}`, Vector3.new(4, height, span), Vector3.new(offset, height / 2, 0), shade)
end

-- Banners on the top tier, alternating colours, one run per side.
local BANNERS = { Color3.new(0.70, 0.16, 0.14), Color3.new(0.86, 0.66, 0.22) }
for index = -3, 3 do
	local colour = BANNERS[(index + 4) % 2 + 1]
	local along = index * 14
	local out = INSET + 13
	local top = WALL_HEIGHT + 9
	block(`BannerNorth{index}`, Vector3.new(3, 8, 0.4), Vector3.new(along, top + 4, -out), colour)
	block(`BannerSouth{index}`, Vector3.new(3, 8, 0.4), Vector3.new(along, top + 4, out), colour)
	block(`BannerWest{index}`, Vector3.new(0.4, 8, 3), Vector3.new(-out, top + 4, along), colour)
	block(`BannerEast{index}`, Vector3.new(0.4, 8, 3), Vector3.new(out, top + 4, along), colour)
end

-- A stepped bastion in each corner: five blocks two studs apart in height,
-- climbing diagonally from the sand to just under the wall walk.
for _, corner in { Vector2.new(1, 1), Vector2.new(-1, 1), Vector2.new(1, -1), Vector2.new(-1, -1) } do
	for step = 0, 4 do
		local height = 2 + step * 2
		local along = 34 + step * 4
		block(
			`Bastion{corner.X}_{corner.Y}_{step}`,
			Vector3.new(5, height, 5),
			Vector3.new(corner.X * along, height / 2, corner.Y * along),
			WALL
		)
	end
end

-- Torches along the wall tops: a post and an emissive flame with a light.
type Torch = { Flame: Part, Light: PointLight, Phase: number }
local torches: { Torch } = {}
local function torch(at: Vector3, index: number)
	block(`TorchPost{index}`, Vector3.new(0.6, 3, 0.6), at + Vector3.new(0, 1.5, 0), Color3.new(0.25, 0.2, 0.18))
	local flame = block(`TorchFlame{index}`, Vector3.new(1.2, 1.6, 1.2), at + Vector3.new(0, 3.6, 0), Color3.new(1, 0.6, 0.25))
	flame.Shape = Enum.PartType.Ball
	flame.CanCollide = false
	flame.EmissiveTint = Color3.fromRGB(255, 140, 50)
	flame.EmissiveStrength = 3
	local light = Instance.new("PointLight")
	light.Color = Color3.fromRGB(255, 160, 90)
	light.Brightness = 40
	light.Range = 28
	light.Parent = flame
	table.insert(torches, { Flame = flame, Light = light, Phase = index * 1.7 })
end
for index = 0, 3 do
	local along = -42 + index * 28
	torch(Vector3.new(along, WALL_HEIGHT, -INSET), index * 4 + 1)
	torch(Vector3.new(along, WALL_HEIGHT, INSET), index * 4 + 2)
	torch(Vector3.new(-INSET, WALL_HEIGHT, along), index * 4 + 3)
	torch(Vector3.new(INSET, WALL_HEIGHT, along), index * 4 + 4)
end

-- The view ------------------------------------------------------------------

-- From above the south stands, down the arena to the targets at the north
-- end. `Arena.client.luau` uses it only for a preview with no character.
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "ArenaPreviewCamera")
eye:SetAttribute("FieldOfView", 64)
eye:SetAttribute("FarPlaneZ", 1500)
eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 26, 60), Vector3.new(0, 3, -28)))

local TARGET_COLOR = Color3.new(0.75, 0.85, 0.95)
local targets: { { Core: Part, Humanoid: Humanoid, ResetAt: number } } = {}
local function target(name: string, at: Vector3)
	local model = Instance.new("Model")
	model.Name = name
	local core = Instance.new("Part")
	core.Name = "Core"
	core.Size = Vector3.new(4, 6, 4)
	core.Position = at
	core.Color = TARGET_COLOR
	core.Anchored = true
	core.Parent = model
	local humanoid = Instance.new("Humanoid")
	humanoid.MaxHealth = 100
	humanoid.Health = 100
	humanoid.Parent = model
	model.Parent = workspace
	table.insert(targets, { Core = core, Humanoid = humanoid, ResetAt = 0 })
end

target("TargetCenter", Vector3.new(0, 3, -36))
target("TargetLeft", Vector3.new(-18, 3, -38))
target("TargetRight", Vector3.new(18, 3, -38))

local hud = Instance.new("ScreenGui")
hud.Name = "ArenaHud"
local crosshair = Instance.new("TextLabel")
crosshair.Name = "Crosshair"
crosshair.Position = UDim2.new(0.5, -12, 0.5, -18)
crosshair.Size = UDim2.new(0, 24, 0, 36)
crosshair.BackgroundTransparency = 1
crosshair.Text = "+"
crosshair.TextSize = 28
crosshair.TextColor3 = Color3.new(1, 1, 1)
crosshair.Parent = hud
local hint = Instance.new("TextLabel")
hint.Name = "Hint"
hint.Position = UDim2.new(0, 20, 1, -38)
hint.Size = UDim2.new(1, -40, 0, 24)
hint.BackgroundTransparency = 1
hint.Text = "CLICK / R2 · REQUIRES ARENA SERVER"
hint.TextSize = 14
hint.TextColor3 = Color3.new(1, 1, 1)
hint.Parent = hud
hud.Parent = game:GetService("StarterGui")

-- Torches flicker wherever the arena runs. Ten times a second rather than
-- every tick, so a hosted arena replicates a handful of writes, not a stream.
local RunService = game:GetService("RunService")
local flicker = 0
local nextFlicker = 0
RunService.Heartbeat:Connect(function(delta: number)
	flicker += delta
	if flicker < nextFlicker then
		return
	end
	nextFlicker = flicker + 0.1
	for _, entry in torches do
		local wave = math.sin(flicker * 7 + entry.Phase) * 0.5 + math.sin(flicker * 13 + entry.Phase * 2) * 0.3
		entry.Flame.EmissiveStrength = 3 + wave
		entry.Light.Brightness = 40 + wave * 10
	end
end)

-- The arena owns its weapon rules. A client supplies aim, while this world
-- uses its current physics state to choose reach, obstruction, damage, and
-- the resulting replicated state. Shots do not rewind to a prior tick.
if not RunService:IsServer() then
	return
end

local Players = game:GetService("Players")
local HttpService = game:GetService("HttpService")
local fire = Instance.new("RemoteEvent")
fire.Name = "ArenaFire"
fire.Parent = game:GetService("ReplicatedStorage")

local SHOT_RANGE = 100
local SHOT_DAMAGE = 25
local CAMERA_REACH = 45
local SHOT_INTERVAL = 0.15
local HIT_COLOR = Color3.new(1, 0.2, 0.1)
local elapsed = 0
local lastShot: { [number]: number } = {}
Players.PlayerRemoving:Connect(function(player: Instance)
	lastShot[(player :: Player).UserId] = nil
end)
RunService.Heartbeat:Connect(function(delta: number)
	elapsed += delta
	for _, entry in targets do
		if entry.ResetAt > 0 and elapsed >= entry.ResetAt then
			entry.ResetAt = 0
			entry.Humanoid.Health = entry.Humanoid.MaxHealth
			entry.Core.Color = TARGET_COLOR
		end
	end
end)

local function finite(value: unknown): boolean
	return typeof(value) == "number" and value == value and math.abs(value) < 100000
end

fire.OnServerEvent:Connect(function(sender: Player?, payload: any)
	if sender == nil or sender.Parent == nil or not sender.Parent:IsA("Players") or type(payload) ~= "string" or #payload > 256 then return end
	local character = sender.Character
	if character == nil then return end
	local root = character:FindFirstChild("HumanoidRootPart") :: BasePart?
	local shooter = character:FindFirstChildOfClass("Humanoid") :: Humanoid?
	if root == nil or shooter == nil or shooter.Health <= 0 then return end

	local previous = lastShot[sender.UserId]
	if previous ~= nil and elapsed - previous < SHOT_INTERVAL then return end
	local decodedOk, aim = pcall(function() return HttpService:JSONDecode(payload) end)
	if not decodedOk or typeof(aim) ~= "table" then return end
	if not finite(aim.x) or not finite(aim.y) or not finite(aim.z)
		or not finite(aim.dx) or not finite(aim.dy) or not finite(aim.dz) then return end

	local origin = Vector3.new(aim.x, aim.y, aim.z)
	local direction = Vector3.new(aim.dx, aim.dy, aim.dz)
	local directionLength = direction.Magnitude
	if (origin - root.Position).Magnitude > CAMERA_REACH
		or directionLength < 0.999 or directionLength > 1.001 then return end
	lastShot[sender.UserId] = elapsed

	-- Cast from the character so a camera behind a wall cannot fire through it.
	local muzzle = root.Position + Vector3.new(0, 3, 0)
	local aimPoint = origin + direction * SHOT_RANGE
	local travel = aimPoint - muzzle
	if travel.Magnitude <= 0 then return end
	local hit = workspace:Raycast(muzzle, travel.Unit * SHOT_RANGE)
	if hit == nil or not hit.Instance:IsA("BasePart") then return end
	local part = hit.Instance :: BasePart
	local target = part.Parent
	if target == character then return end
	part.Color = HIT_COLOR
	if target == nil then return end
	local humanoid = target:FindFirstChildOfClass("Humanoid") :: Humanoid?
	if humanoid ~= nil and humanoid.Health > 0 then
		humanoid.Health = math.max(0, humanoid.Health - SHOT_DAMAGE)
		if humanoid.Health == 0 then
			for _, entry in targets do
				if entry.Humanoid == humanoid then
					entry.ResetAt = elapsed + 3
					break
				end
			end
		end
	end
end)
