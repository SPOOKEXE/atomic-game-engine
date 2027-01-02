--!strict
-- Client half of WormholeFlythrough.luau: a scripted camera that flies from
-- room A into mouth A, stops at the middle of the throat and turns to look
-- sideways at the worlds repeating round it. E starts the flight again.
--
-- The camera is scripted, so the throat carries it: it writes poses along a
-- straight line in its own chart and the wormhole traversal moves the eye on
-- the surface by each step. It stops once it has gone as far as the mouth's
-- capture region plus the surface's length from there to the throat's middle.

local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local mouth = workspace:WaitForChild("MouthA", 10) :: Wormhole
local centre = mouth.CFrame.Position
local START = centre + Vector3.new(0, 0, 18)
local SPEED = 4
local TURN_SECONDS = 2.5
-- Capture begins at the sphere's radius plus its rim blend. From there the
-- surface runs in to the pinched waist (radius times squash), and the throat's
-- middle is a further 0.3 of its depth along it: measured, this stops the
-- eye within 0.05 of w = 0 for this scene's mouth.
local CAPTURE = mouth.Size.X + mouth.Softness
local INSIDE = (CAPTURE - mouth.Size.X * mouth.Squash) + 0.3 * mouth.Depth
local STOP = (START - centre).Magnitude - CAPTURE + INSIDE

local view = Instance.new("Camera")
view.Name = "Flythrough"
view.FieldOfView = 70
view.Parent = workspace
workspace.CurrentCamera = view
view.CameraType = Enum.CameraType.Scriptable

-- Poses are written from this script's own state, never read back: the
-- traversal rewrites the camera's CFrame in the world, and takes each write
-- minus the previous one as the step to carry through the throat.
local FORWARD = (centre - START).Unit
local travelled = 0
local turned = 0
local function pose(): CFrame
	local eased = turned * turned * (3 - 2 * turned)
	return CFrame.lookAt(START + FORWARD * travelled, START + FORWARD * (travelled + 1))
		* CFrame.Angles(0, eased * math.pi / 2, 0)
end
local function restart()
	travelled = 0
	turned = 0
	view.CFrame = pose()
end
restart()

UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if not processed and input.KeyCode == Enum.KeyCode.E then
		restart()
	end
end)

RunService.Heartbeat:Connect(function(deltaTime: number)
	if travelled < STOP then
		travelled = math.min(travelled + SPEED * deltaTime, STOP)
	elseif turned < 1 then
		-- Turns in place: a quarter turn about up, eased.
		turned = math.min(turned + deltaTime / TURN_SECONDS, 1)
	else
		return
	end
	view.CFrame = pose()
end)
