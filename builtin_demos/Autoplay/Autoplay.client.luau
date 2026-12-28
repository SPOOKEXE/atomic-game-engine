--!strict
-- The client half of Autoplay.luau: the camera, the HUD, and the script that plays.

local AutomationService = game:GetService("AutomationService")
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local frame = script:GetAttribute("CFrame")
if typeof(frame) ~= "CFrame" then
	return
end

-- --- the camera ------------------------------------------------------------------

local camera = Instance.new("Camera")
local name = script:GetAttribute("Name")
camera.Name = if type(name) == "string" then name else "Camera"
camera.CFrame = frame
camera.Parent = workspace
workspace.CurrentCamera = camera
camera.CameraType = Enum.CameraType.Scriptable

local published = Instance.new("ObjectValue")
published.Name = "PublishedCamera"
published.Value = camera
published.Parent = script

local player = Players.LocalPlayer :: Player

task.spawn(function()
	while player.Character == nil do
		task.wait()
	end
	local character = player.Character :: Model
	camera.CameraSubject = assert(character:WaitForChild("Humanoid", 10), "no Humanoid") :: Humanoid
	camera.CameraType = Enum.CameraType.Custom
end)

-- --- the HUD ---------------------------------------------------------------------

local function child(parent: Instance, childName: string): Instance
	return assert(parent:WaitForChild(childName, 10), `no {childName} in {parent.Name}`)
end

local course = child(workspace, "Course")
local coins = child(workspace, "Coins")
local request = child(ReplicatedStorage, "CourseRequest") :: RemoteEvent
local panel = child(child(child(player, "PlayerGui"), "CourseHud"), "Panel")
local status = child(panel, "Status") :: TextLabel
local start = child(panel, "StartButton") :: TextButton
local claim = child(panel, "ClaimButton") :: TextButton

local function refresh()
	local stage = course:GetAttribute("Stage")
	start.Visible = stage == "Waiting"
	claim.Visible = stage == "Finished"
	if stage == "Waiting" then
		status.Text = "Press Start"
	elseif stage == "Won" then
		status.Text = "Won"
	else
		status.Text = `Coins {course:GetAttribute("Coins")} of {course:GetAttribute("Total")}`
	end
end
for _, attribute in { "Stage", "Coins" } do
	course:GetAttributeChangedSignal(attribute):Connect(refresh)
end
refresh()

start.Activated:Connect(function()
	request:FireServer("Start")
end)
claim.Activated:Connect(function()
	request:FireServer("Claim")
end)

-- --- the player ------------------------------------------------------------------
--
-- From here on nothing calls the game. It looks through `AutomationService`, and it
-- acts with the mouse and the keyboard.

local FLAT = Vector3.new(1, 0, 1)
-- A key is held when the way lies within 67 degrees of where the key walks, so two
-- keys together walk the eight directions a keyboard has.
local LEANS = 0.38

local held: { [Enum_KeyCode]: boolean } = {}
AutomationService.OnStopped:Connect(function()
	-- The host has let go of everything already.
	held = {}
end)

local function hold(key: Enum_KeyCode, down: boolean)
	if (held[key] or false) == down then
		return
	end
	local taken = if down then AutomationService:KeyDown(key) else AutomationService:KeyUp(key)
	if taken then
		held[key] = down
	end
end

-- The coin in the picture that is nearest to the character.
local function nextCoin(from: Vector3): BasePart?
	local best: BasePart? = nil
	local least = math.huge
	for _, coin in (AutomationService:GetVisibleParts(nil, coins)) do
		local distance = (coin.Position - from).Magnitude
		if distance < least then
			best, least = coin, distance
		end
	end
	return best
end

-- Turns the camera a little, as a person does with the right button held.
local function lookAround()
	AutomationService:MouseDown(Enum.UserInputType.MouseButton2)
	AutomationService:MoveMouseBy(Vector2.new(80, 0))
	AutomationService:MouseUp(Enum.UserInputType.MouseButton2)
	AutomationService:WaitUntilIdle(1)
end

-- Leans on the keys that lead to a place, and jumps when something is in the way.
local stuck = 0
local function walk(to: Vector3, state: CharacterReport)
	local way = ((to - state.Position) * FLAT).Unit
	local view = camera.CFrame
	local ahead = (view.LookVector * FLAT).Unit
	local right = (view.RightVector * FLAT).Unit
	hold(Enum.KeyCode.W, way:Dot(ahead) > LEANS)
	hold(Enum.KeyCode.S, way:Dot(ahead) < -LEANS)
	hold(Enum.KeyCode.D, way:Dot(right) > LEANS)
	hold(Enum.KeyCode.A, way:Dot(right) < -LEANS)

	local slow = (state.Velocity * FLAT).Magnitude < state.WalkSpeed * 0.3
	stuck = if slow and state.Grounded then stuck + 1 else 0
	if stuck > 2 then
		stuck = 0
		AutomationService:TapKey(Enum.KeyCode.Space)
	end
end

local begin = AutomationService:WaitForGui({ Text = "Start", Interactive = true }, 30)
while begin ~= nil and start.Visible do
	AutomationService:Click(begin)
	AutomationService:WaitUntilIdle(1)
	task.wait(0.2)
end

while course:GetAttribute("Stage") ~= "Won" do
	local prize = AutomationService:FindGui({ TextContains = "prize", Interactive = true })
	local state = AutomationService:GetCharacterState()
	if prize ~= nil then
		AutomationService:ReleaseAll()
		AutomationService:Click(prize)
		AutomationService:WaitUntilIdle(1)
	elseif state ~= nil then
		local coin = nextCoin(state.Position)
		if coin ~= nil then
			walk(coin.Position, state)
		else
			lookAround()
		end
	end
	task.wait(0.1)
end
