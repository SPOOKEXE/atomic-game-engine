--!strict
-- Each visitor's own half of the palace: a camera to begin with, the air and the colours, the queen, her magic and all sounds.

local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local frame = script:GetAttribute("CFrame")
if typeof(frame) ~= "CFrame" then
	return
end

local camera = Instance.new("Camera")
camera.Name = "IceThroneCamera"
camera.CFrame = frame
camera.FieldOfView = script:GetAttribute("FieldOfView") :: number
camera.NearPlaneZ = script:GetAttribute("NearPlaneZ") :: number
camera.FarPlaneZ = script:GetAttribute("FarPlaneZ") :: number
camera.CameraType = Enum.CameraType.Scriptable
camera.CameraSubject = nil
camera.Parent = workspace
workspace.CurrentCamera = camera

local published = Instance.new("ObjectValue")
published.Name = "PublishedCamera"
published.Value = camera
published.Parent = script

-- The camera follows the visitor as soon as there is one.
local function follow(character: Instance)
	local humanoid = character:WaitForChild("Humanoid", 10)
	if humanoid ~= nil and script:GetAttribute("Fixed") == nil then
		camera.CameraSubject = humanoid
		camera.CameraSubjectAutomatic = true
		camera.CameraType = Enum.CameraType.Custom
	end
end
local player = Players.LocalPlayer :: Player?
if player ~= nil then
	player.CharacterAdded:Connect(follow)
	if player.Character ~= nil then
		task.spawn(follow, player.Character)
	end
	task.spawn(function()
		local playerGui = player:WaitForChild("PlayerGui", 10)
		local chat = playerGui and playerGui:WaitForChild("Chat", 10)
		if chat ~= nil then
			(chat :: ScreenGui).Enabled = false
		end
	end)
end

local function child(parent: Instance, name: string): any
	return assert(parent:WaitForChild(name, 30), `{name} did not arrive`)
end
local libraries = child(ReplicatedStorage, "IceThroneLibraries")
local rooms = child(libraries, "IceThroneRooms")
local Layout = require(child(rooms, "Layout"))
local see = require(child(rooms, "Air")).Start()

-- Everybody who walks here wears the cloak, on this screen.
local Visitor = require(child(libraries, "IceThroneVisitor"))
local function cloaked(arrived: Instance)
	local other = arrived :: Player
	other.CharacterAdded:Connect(Visitor.Dress)
	if other.Character ~= nil then
		Visitor.Dress(other.Character)
	end
end
Players.PlayerAdded:Connect(cloaked)
for _, other in Players:GetPlayers() do
	cloaked(other)
end

-- On her own thread, so the palace stands while she is still on her way.
local queen: any = nil
task.spawn(function()
	require(libraries.IceThroneKit.Materials).SetScale(Layout.SCALE)
	local seat = Layout.Throne.Throne
	local made: any = require(libraries.IceThroneQueen).new(workspace, Layout.At(seat.X, seat.Y, seat.Z), Layout.SCALE)
	made:Play("Sit", 0)
	queen = made
end)
local sound = require(libraries.IceThroneSound.Sound).new(workspace, Layout.SCALE)

-- Her magic, the ice round her, the runes that wake and the snow. She casts by herself, and E asks her to.
local show: any = nil
task.spawn(function()
	show = (require(libraries.IceThroneShow) :: any).new(workspace, nil, sound, Layout.SCALE)
end)
UserInputService.InputBegan:Connect(function(input, processed)
	if not processed and input.KeyCode == Enum.KeyCode.E and show ~= nil then
		show:Cast()
	end
end)

-- Carpets lie along the axis, but not on the two medallions.
local function onCarpet(at: Vector3): boolean
	local hall, throne = Layout.Hall, Layout.Throne
	local ring = math.abs(at.Z - hall.MedallionZ) < hall.MedallionRadius
	return math.abs(at.X) < 1.7 and not ring and math.abs(at.Z) > throne.Medallion / 2 and at.Z > throne.DaisSouth
end

-- How far the legs open, front to back in leg lengths, when a step is asked for. They open to 1.2 as the foot lands; this
-- is a tenth of a second sooner, which is how late the engine begins a sound.
local OPENS = 1.0
local CLOSES = 0.5
-- Whether the foot in front has been heard. The legs must close before the next one is.
local landed = false
-- Sounds a step with each foot of the visitor that comes down, and answers where their head is.
local function visitor(): Vector3?
	local character = player and player.Character
	local root = character and character:FindFirstChild("HumanoidRootPart")
	local humanoid = character and character:FindFirstChildOfClass("Humanoid")
	if character == nil or root == nil or humanoid == nil then
		landed = false
		return nil
	end
	local body = root :: BasePart
	local at = body.Position
	local left, right = character:FindFirstChild("Left Leg"), character:FindFirstChild("Right Leg")
	if left ~= nil and right ~= nil then
		local apart = math.abs(body.CFrame:VectorToObjectSpace((right :: BasePart).CFrame.UpVector - (left :: BasePart).CFrame.UpVector).Z)
		if apart < CLOSES then
			landed = false
		elseif apart >= OPENS and not landed then
			landed = true
			if (humanoid :: Humanoid).Grounded then
				sound:Footstep(at - Vector3.new(0, 2.5, 0), if onCarpet(at / Layout.SCALE) then "Carpet" else "Ice")
			end
		end
	end
	return at + Vector3.new(0, 2, 0)
end

local seconds = 0
-- After the camera of this frame stands.
RunService:BindToRenderStep("IceThrone", Enum.RenderPriority.Character, function(step: number)
	seconds += step
	local eye = (workspace.CurrentCamera :: Camera).CFrame
	local head = visitor()
	if queen ~= nil then
		-- She looks at whoever has come through the doors.
		queen:Look(if head and head.Z < Layout.Doorway.Z * Layout.SCALE then head else nil)
		debug.profilebegin("IceThroneQueen")
		queen:Step(step)
		debug.profileend()
	end
	if show ~= nil then
		show.Queen = queen
		show:Step(eye, head, step)
	end
	debug.profilebegin("IceThroneSound")
	sound:Step(eye.Position, step)
	debug.profileend()
	see(eye, seconds)
end)
