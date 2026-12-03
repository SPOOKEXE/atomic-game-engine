--!strict
-- A square wormhole doorway between two worlds, each on its own server.
--
-- Two servers, one script, worlds that share one coordinate frame:
--
--     server --world wormhole.near --script WormholeWorlds.luau
--     server --world wormhole.far --script WormholeWorlds.luau
--
-- or both in one client: `client --worlds 2 --view-spacing 0 --script WormholeWorlds.luau`,
-- where the worlds are `client.world` and `client.world.1`.
--
-- Each world owns one real mouth (it names the other world in DestinationWorld)
-- and a stand-in placed where the other world's mouth is. Near's mouth is at
-- x = -10 on a warm floor; far's at x = +10 on a cool one. Walk through near's
-- doorway along +Z and you come out of far's doorway still walking +Z, on the
-- far server: the throat hands you over at its centre, so a player who stops
-- inside and turns back never left. A ball rolls through every few seconds so
-- a player standing by either mouth can watch a remote body cross.

local RunService = game:GetService("RunService")

local THIS_WORLD = game.JobId
local IS_FAR = THIS_WORLD == "wormhole.far" or THIS_WORLD == "client.world.1"
local OTHER = if THIS_WORLD == "wormhole.near"
	then "wormhole.far"
	elseif THIS_WORLD == "wormhole.far" then "wormhole.near"
	elseif IS_FAR then "client.world"
	else "client.world.1"

local NEAR_MOUTH = Vector3.new(-10, 3.51, 0)
local FAR_MOUTH = Vector3.new(10, 3.51, 0)
local HERE = if IS_FAR then FAR_MOUTH else NEAR_MOUTH
local THERE = if IS_FAR then NEAR_MOUTH else FAR_MOUTH

local TONE = if IS_FAR then Color3.fromRGB(60, 140, 255) else Color3.fromRGB(255, 140, 40)
local FLOOR_TONE = if IS_FAR then Color3.fromRGB(24, 34, 58) else Color3.fromRGB(58, 40, 24)

-- A square doorway 5 wide and 7 tall, with a short throat and a soft rim: a
-- character is four wide at its arms and five tall.
local DOOR = Vector3.new(2.5, 3.5, 0.05)
local BALL_SECONDS = 4

local function block(name: string, size: Vector3, at: CFrame, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.CFrame = at
	part.Color = colour
	part.Anchored = true
	part.Parent = workspace
	return part
end

block("Floor", Vector3.new(60, 1, 60), CFrame.new(0, -0.5 + 0.01, 0), FLOOR_TONE)
-- Markers either side of the doorway, so a still says which way it looks.
block("FrontMarker", Vector3.new(2, 2, 2), CFrame.new(HERE + Vector3.new(0, 3, 8)), TONE)
block("BackMarker", Vector3.new(1, 1, 1), CFrame.new(HERE + Vector3.new(0, 0, -8)), TONE)
-- The wall the doorway is cut through; the mouth's own frame closes the gap.
block("WallLeft", Vector3.new(4, 8, 0.4), CFrame.new(HERE + Vector3.new(-4.7, 0.49, 0)), TONE)
block("WallRight", Vector3.new(4, 8, 0.4), CFrame.new(HERE + Vector3.new(4.7, 0.49, 0)), TONE)

-- This world's real mouth names the stand-in and the far world.
local standIn = Instance.new("Wormhole")
standIn.Name = "FarMouth"
standIn.CFrame = CFrame.new(THERE)
standIn.Parent = workspace

local mouth = Instance.new("Wormhole")
mouth.Name = "Mouth"
mouth.CFrame = CFrame.new(HERE)
mouth.Shape = Enum.WormholeShape.Box
mouth.Size = DOOR
mouth.Depth = 0.25
mouth.Softness = 0.08
mouth.DestinationWorld = OTHER
mouth.Destination = standIn
mouth.Parent = workspace

-- Near rolls a ball through its doorway every few seconds; it arrives on far.
if not IS_FAR then
	local since = 0
	RunService.Heartbeat:Connect(function(deltaTime: number)
		since += deltaTime
		if since < BALL_SECONDS then
			return
		end
		since = 0
		local ball = Instance.new("MeshPart")
		ball.Name = "Ball"
		ball.MeshId = "engine.Sphere"
		ball.CollisionShape = Enum.ShapeKind.Sphere
		ball.Anchored = false
		ball.Size = Vector3.new(0.4, 0.4, 0.4)
		ball.Position = Vector3.new(NEAR_MOUTH.X + 0.3, 0.2, -6)
		ball.Color = Color3.fromRGB(240, 240, 240)
		ball.Parent = workspace
		ball:SetLinearVelocity(Vector3.new(0, 0, 3))
	end)
end

print(`wormhole worlds: this is '{THIS_WORLD}', the doorway leads to '{OTHER}'`)

-- A sky, so open ground meets something instead of black, and each mouth's
-- cube shows it where it saw no geometry.
local sky = Instance.new("SkyboxCompute")
sky.Parent = game:GetService("Lighting")
