--!strict
-- A dark ice palace to walk through: up a long hall between armoured horsemen of ice, through opened runic doors and
-- over a crystal floor to the throne of the ice queen.
--
--   W A S D or the left stick   walk
--   right mouse button or stick look round: hold the button and drag
--   mouse wheel                 come closer or go back
--   E                           ask the queen for her magic
--
-- Everything in it was made in Blender for this demo and lies in `assets` beside this file, by name `demoassets/IceThrone/<file>`.
-- `IceThroneKit` knows the assets and their looks, `IceThroneRooms` puts the two rooms together: `Layout` has every
-- number, `Hall` and `ThroneRoom` build, `Dressing` grows the ice, `Lights` lights, `Collisions` is what one walks on,
-- and `Air` is the mist, the moon's shafts and the colours.
--
-- Run it:
--
--     client --script IceThrone.luau
--     SCENE=IceThrone.luau scripts/demos/run-local-server.sh

-- A name from `VIEWS` puts a camera there and leaves the visitor out: for pictures.
local VIEW = ""
-- How the frame is made. The plain profile smooths no edges, and thin trims far off break into dots. This one draws
-- smaller and builds the picture up over frames, which closes them. `RayTracedQuality` adds light from what glows
-- and mirrors what is off the screen.
local PROFILE = Enum.RenderingProfile.RasterUpscaled

local Lighting = game:GetService("Lighting")
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local StarterPlayer = game:GetService("StarterPlayer")

-- Each screen makes its own air and queen from these, so they go where a client reaches them.
local libraries = Instance.new("Folder")
libraries.Name = "IceThroneLibraries"
for _, library in script:GetChildren() do
	if string.sub(library.Name, 1, 9) == "IceThrone" then
		library.Parent = libraries
	end
end
libraries.Parent = ReplicatedStorage

local rooms = (libraries :: any).IceThroneRooms
local Layout = require(rooms.Layout)

-- Eye and target in drawn metres. The two plans look through the roof, which stands nearer than they begin to see. Where
-- a view has a `Visitor`, somebody stands at that place.
type View = { Eye: Vector3, At: Vector3, Fov: number, Near: number?, Visitor: Vector3? }
local v = Vector3.new
local VIEWS: { [string]: View } = {
	Hall = { Eye = v(0, -1.1, 88.6), At = v(0, 1.4, 40), Fov = 60 },
	Nave = { Eye = v(-4.2, -1.3, 70), At = v(3, 0.6, 46), Fov = 62 },
	Medallion = { Eye = v(0, 1.3, 57.5), At = v(0, 0.9, 36), Fov = 66 },
	Drums = { Eye = v(-9.4, -1.4, 60), At = v(-2, -1.6, 46), Fov = 62 },
	Doors = { Eye = v(0, 1.8, 30.5), At = v(0, 4.4, 15), Fov = 60 },
	ThroneRoom = { Eye = v(0, 2.3, 17.4), At = v(0, 4.8, -16), Fov = 68 },
	Side = { Eye = v(-9, 1.8, 12.5), At = v(9, 3.4, -8), Fov = 68 },
	Throne = { Eye = v(1.5, 3.9, -10.4), At = v(0, 4.1, -16.5), Fov = 55 },
	Face = { Eye = v(0.4, 3.8, -14.7), At = v(0, 3.55, -16.4), Fov = 32 },
	Beside = { Eye = v(0.5, 4.3, -11.6), At = v(0.8, 3.5, -16), Fov = 58, Visitor = v(2.1, 2.4, -15.2) },
	Back = { Eye = v(0, 3.4, 10), At = v(0, 0.4, 40), Fov = 60 },
	South = { Eye = v(0, -0.6, 62), At = v(0, 5, 90), Fov = 62 },
	Roof = { Eye = v(0, 1.3, 13), At = v(0, 14.5, -5), Fov = 70 },
	PlanThrone = { Eye = v(0, 70, 4), At = v(0, 0, -1), Fov = 33, Near = 58 },
	PlanHall = { Eye = v(0, 130, 58), At = v(0, 0, 55), Fov = 33, Near = 120 },
}

Lighting.RenderingProfile = PROFILE
-- The floors mirror the room, for a frame without rays.
Lighting.ScreenSpaceReflections = Enum.ScreenSpaceReflectionsQuality.Full

local palace = Instance.new("Folder")
palace.Name = "IcePalace"
palace.Parent = workspace
require((libraries :: any).IceThroneKit.Materials).SetScale(Layout.SCALE)
require(rooms.Lights).Build(palace)
require(rooms.Collisions).Build(palace)
require(rooms.Hall).Build(palace)
require(rooms.ThroneRoom).Build(palace)
require(rooms.Dressing).Build(palace)

-- The visitor ----------------------------------------------------------------

local view = VIEWS[VIEW]
assert(view or VIEW == "", `no view named '{VIEW}'`)
local entry = if view and view.Visitor then view.Visitor else Layout.Hall.Start
local start = Instance.new("SpawnLocation")
start.Name = "HallSouth"
start.Size = v(2.4, 0.1, 2.4) * Layout.SCALE
start.CFrame = Layout.At(entry.X, entry.Y - 0.05, entry.Z, if view and view.Visitor then 150 else 0)
start.Anchored, start.CanCollide, start.Visible, start.CastShadow = true, false, false, false
start.Parent = palace

StarterPlayer.CameraMaxZoomDistance = 18
-- They walk at the engine's own speed, but hop too low to get over a rail.
local function ground(player: Instance)
	(player :: Player).CharacterAdded:Connect(function(character: Instance)
		local humanoid = character:WaitForChild("Humanoid", 10) :: Humanoid
		humanoid.JumpPower = 5
	end)
end
Players.PlayerAdded:Connect(ground)
for _, player in Players:GetPlayers() do
	ground(player)
end

local scripts = assert(StarterPlayer:FindFirstChild("StarterPlayerScripts"), "no StarterPlayerScripts")
local eye = assert(scripts:FindFirstChild("DemoCamera"), "the demo's client script is missing")
-- From here the player's own camera goes on, three metres and a half behind the visitor.
local behind = Layout.Hall.Start + v(0, 2.5, 3.3)
if view then
	Players.CharacterAutoLoads = view.Visitor ~= nil
	eye:SetAttribute("Fixed", true)
end
-- A client on its own has no server to give its player somebody to walk.
local alone = Players.LocalPlayer :: Player?
if (not view or view.Visitor) and RunService:IsServer() and alone and alone.Character == nil then
	alone:LoadCharacter()
end
local from, to = if view then view.Eye else behind, if view then view.At else Layout.Hall.Start + v(0, 1.6, -6)
eye:SetAttribute("CFrame", CFrame.lookAt(from * Layout.SCALE, to * Layout.SCALE))
eye:SetAttribute("FieldOfView", if view then view.Fov else 62)
eye:SetAttribute("NearPlaneZ", (if view and view.Near then view.Near else 0.05) * Layout.SCALE)
eye:SetAttribute("FarPlaneZ", 180 * Layout.SCALE)
