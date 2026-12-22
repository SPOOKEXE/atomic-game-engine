--!strict
-- Two worlds and four doors in one endless walk: A in the first world comes
-- out of B in the second, C straight ahead of it comes out of D in the first,
-- and A is straight ahead of D again. Seen from in front of any door, each
-- doorway holds the next one.
--
--     server --game WormholeLoop.luau --remote-world loop.one --remote-world loop.two
--
-- or in one client: client --worlds 2 --view-spacing 0 --script WormholeLoop.luau
--
-- Layout: every world is one straight path along Z. A body arrives at the +Z
-- end and leaves at the -Z end, always walking -Z. All four mouths look -Z, so
-- a pass turns nobody. The second world is 100 studs under the first and both
-- share one coordinate frame, so each stand-in is where its partner's real
-- mouth is and never on the other world's path.

type World = { Client: string, Server: string, Ground: Color3, Tone: Color3, Clock: number }

local WORLDS: { World } = {
	{ Client = "client.world", Server = "loop.one", Ground = Color3.fromRGB(92, 138, 70), Tone = Color3.fromRGB(255, 120, 60), Clock = 13 },
	{ Client = "client.world.1", Server = "loop.two", Ground = Color3.fromRGB(70, 80, 130), Tone = Color3.fromRGB(60, 200, 255), Clock = 6.6 },
}

-- A server driver's own spare world has neither name and builds the first.
local USE_CLIENT_NAMES = string.sub(game.JobId, 1, #"client.world") == "client.world"
local HERE = if game.JobId == WORLDS[2].Client or string.find(game.JobId, WORLDS[2].Server, 1, true) ~= nil then 2 else 1
local THERE = 3 - HERE

local WORLD_STEP = 100
local END = 20
-- Half extents of a doorway 5 wide and 7 tall.
local DOOR = Vector3.new(2.5, 3.5, 0.05)

local function centreOf(world: number): Vector3
	return Vector3.new(0, -(world - 1) * WORLD_STEP, 0)
end

-- The mouth a body arrives by, or the one it leaves by, in `world`.
local function mouthFrame(world: number, arrival: boolean): CFrame
	local at = centreOf(world) + Vector3.new(0, DOOR.Y + 0.01, if arrival then END else -END)
	return CFrame.lookAt(at, at - Vector3.zAxis)
end

local ME = WORLDS[HERE]
local CENTRE = centreOf(HERE)

local function block(name: string, size: Vector3, at: Vector3, colour: Color3, parent: Instance): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.CFrame = CFrame.new(CENTRE + at)
	part.Color = colour
	part.Anchored = true
	part.Parent = parent
	return part
end

block("Ground", Vector3.new(120, 6, 120), Vector3.new(0, -3, 0), ME.Ground, workspace)
block("SpawnLocation", Vector3.new(6, 0.4, 6), Vector3.new(9, 0.2, 0), ME.Tone, workspace)
-- Posts beside the path, so the eye has something to measure the depth by.
for index = 0, 5 do
	for _, side in { -1, 1 } do
		block(`Post{index}{side}`, Vector3.new(0.6, 3 + index * 0.5, 0.6), Vector3.new(side * 5, 1.5, 15 - index * 6), ME.Tone, workspace)
	end
end

local function door(name: string, arrival: boolean)
	local folder = Instance.new("Folder")
	folder.Name = `Door{name}`
	folder.Parent = workspace
	local z = if arrival then END else -END
	local tone = WORLDS[THERE].Tone
	for _, side in { -1, 1 } do
		block(`Pillar{side}`, Vector3.new(1, 8.2, 1.2), Vector3.new(side * (DOOR.X + 0.52), 4.1, z), tone, folder)
	end
	block("Lintel", Vector3.new(DOOR.X * 2 + 2.4, 1, 1.2), Vector3.new(0, 7.54, z), tone, folder)

	local standIn = Instance.new("Wormhole")
	standIn.Name = `StandIn{name}`
	standIn.CFrame = mouthFrame(THERE, not arrival)
	standIn.Parent = folder

	local mouth = Instance.new("Wormhole")
	mouth.Name = name
	mouth.CFrame = mouthFrame(HERE, arrival)
	mouth.Shape = Enum.WormholeShape.Box
	mouth.Size = DOOR
	mouth.Depth = 0.001
	mouth.Softness = 0.001
	mouth.DestinationWorld = if USE_CLIENT_NAMES then WORLDS[THERE].Client else WORLDS[THERE].Server
	mouth.Destination = standIn
	mouth.Parent = folder
end

-- A leaves the first world for B. C leaves the second for D.
door(if HERE == 1 then "D" else "B", true)
door(if HERE == 1 then "A" else "C", false)

local Lighting = game:GetService("Lighting")
Lighting.ClockTime = ME.Clock
local sky = Instance.new("SkyboxCompute")
sky.Name = "LoopSky"
sky.Shader = if HERE == 1 then Enum.SkyboxComputeShader.Gradient else Enum.SkyboxComputeShader.Sunset
sky.Parent = Lighting

-- Beside the path near the arrival door, looking down it at the way out.
local scripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
local camera = if scripts then scripts:FindFirstChild("DemoCamera") else nil
if camera then
	local eye = CENTRE + Vector3.new(1.5, 5, END - 6)
	camera:SetAttribute("Name", "LoopCamera")
	camera:SetAttribute("FieldOfView", 70)
	camera:SetAttribute("FarPlaneZ", 2000)
	camera:SetAttribute("CFrame", CFrame.lookAt(eye, CENTRE + Vector3.new(0, 4, -END)))
end
