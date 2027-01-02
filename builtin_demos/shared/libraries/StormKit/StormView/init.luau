--!strict
-- The player's half of the storm demos: the buttons at the side, the figures at the top, the sound and
-- the lightning. A demo says which buttons there are; each asks the server, and shows what the server
-- then says. H hides the panel.
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

local Bolts = require(script.Bolts)
local Names = require(script.Names)
local Sounds = require(script.Sounds)
local Board = require((script.Parent :: any).DemoBoard)

local StormView = {}

-- What the panel shows, see `DemoBoard`.
export type Layout = Board.Layout
type Figure = Board.Figure

local function number(state: Instance, key: string): number
	local value = state:GetAttribute(key)
	return if type(value) == "number" then value else 0
end
StormView.Number = number

-- The figures every storm demo shows.
StormView.Wind = {
	Label = "Wind",
	Read = function(state: Instance): string
		local wind = state:GetAttribute("Wind")
		local speed = if typeof(wind) == "Vector3" then wind.Magnitude else 0
		return string.format("%3.0f m/s  %3.0f km/h", speed, speed * 3.6)
	end,
} :: Figure
StormView.Clock = {
	Label = "Time",
	Read = function(state: Instance): string
		local hour = number(state, "Hour")
		return string.format("%02d:%02d", math.floor(hour), math.floor(hour % 1 * 60))
	end,
} :: Figure

-- How far over somebody who lies down the camera looks, in metres.
local EYE_LIFT = 4

-- Follows the local player's character with the default camera from the moment there is one.
local function follow()
	local shot = script.Parent :: Instance
	local camera = Instance.new("Camera")
	camera.Name = "Storm Camera"
	local first = shot:GetAttribute("CFrame")
	if typeof(first) == "CFrame" then
		camera.CFrame = first
	end
	camera.FieldOfView = 70
	camera.FarPlaneZ = 14000
	camera.CameraSubject = nil
	camera.Parent = workspace
	workspace.CurrentCamera = camera
	camera.CameraType = Enum.CameraType.Scriptable
	local published = Instance.new("ObjectValue")
	published.Name = "PublishedCamera"
	published.Value = camera
	published.Parent = shot
	-- A picture taken without a player keeps the first view.
	if shot:GetAttribute("Still") == true then
		return
	end
	local on: Instance? = nil
	RunService.Heartbeat:Connect(function()
		local player = Players.LocalPlayer :: Player?
		local character = player and player.Character
		local humanoid = character and character:FindFirstChild("Humanoid") :: Humanoid?
		local root = character and character:FindFirstChild("HumanoidRootPart") :: BasePart?
		if humanoid == nil or root == nil or character == on then
			return
		end
		on = character
		local ahead = root.CFrame.LookVector
		camera.CFrame = CFrame.lookAt(root.Position - ahead * 15 + Vector3.new(0, 5, 0), root.Position + ahead * 20 + Vector3.new(0, 11, 0))
		camera.CameraSubject = humanoid
		camera.CameraType = Enum.CameraType.Custom
	end)

	-- Somebody whom the wind threw down lies in the grass, and the camera behind them would too. So it
	-- follows a point over them until they stand again.
	local eye = Instance.new("Part")
	eye.Name = "Storm eye"
	eye.Size = Vector3.one * 0.2
	eye.Transparency = 1
	eye.Anchored, eye.CanCollide, eye.CanQuery, eye.CanTouch, eye.CastShadow = true, false, false, false, false
	eye.Parent = workspace
	local lift = 0
	RunService:BindToRenderStep("StormEye", Enum.RenderPriority.Input, function(delta: number)
		local character = on :: Model?
		local ragdoll = character and character:FindFirstChildOfClass("RagdollController") :: RagdollController?
		local humanoid = character and character:FindFirstChildOfClass("Humanoid") :: Humanoid?
		local root = character and character:FindFirstChild("HumanoidRootPart") :: BasePart?
		if ragdoll == nil or humanoid == nil or root == nil then
			return
		end
		lift = math.clamp(lift + (if ragdoll.Limp then delta else -delta) * 8, 0, EYE_LIFT)
		if lift > 0 then
			eye.CFrame = CFrame.new(root:GetRenderCFrame().Position + Vector3.new(0, lift, 0))
		end
		local subject: Instance = if lift > 0 then eye else humanoid
		if camera.CameraSubject ~= subject then
			camera.CameraSubject = subject
		end
	end)
end

-- Starts the camera, the panel, the sounds and the lightning.
function StormView.Start(layout: Layout)
	follow()
	local state = ReplicatedStorage:WaitForChild(Names.STATE, 60)
	local control = ReplicatedStorage:WaitForChild(Names.CONTROL, 60) :: RemoteEvent?
	local strike = ReplicatedStorage:WaitForChild(Names.STRIKE, 60) :: RemoteEvent?
	assert(state ~= nil and control ~= nil and strike ~= nil, "the storm did not arrive")
	Sounds.Start(state)
	strike.OnClientEvent:Connect(function(at: any, seed: any)
		if typeof(at) == "Vector3" and type(seed) == "number" then
			Bolts.Strike(at, seed)
			Sounds.Thunder(at)
		end
	end)
	local player = Players.LocalPlayer :: Player?
	local playerGui = if player ~= nil then player:WaitForChild("PlayerGui", 10) else nil
	if playerGui ~= nil and (script.Parent :: Instance):GetAttribute("Panel") ~= false then
		Board.Show(layout, state, control, playerGui)
	end
end

return StormView
