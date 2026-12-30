--!strict
-- A film of a demo that loops until somebody takes the camera, for the camera script of any
-- demo. The demo's own script hangs this module under its `DemoCamera`, and that one calls
-- `DemoTour.Show`.
--
-- Keys 1 to 9 stay with one shot, F goes back to the film, and 0 goes to your character.
-- Space stops the camera where it is and lets it go on.
--
-- Attributes of the camera script choose what a run without a keyboard shows: `View` is the
-- name of a shot, with `_` for a space, `Walk` for your character, or `Film` for all shots in turn
-- also where a character has the camera at first. `Labels` set to false hides the line of names.
local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local DemoTour = {}

-- One move of the camera, in metres. `Eye` and `Aim` hold a place, or places it goes through
-- in `Seconds`.
export type Shot = {
	Name: string,
	Seconds: number,
	Eye: { Vector3 },
	Aim: { Vector3 },
	FieldOfView: number?,
	-- Degrees the camera leans to its left, or two it goes between.
	Roll: { number }?,
	-- What holds from this shot on, such as another light. Called each time the shot begins.
	Begin: (() -> ())?,
}

-- `Name` is the camera's. With `Walks` a character takes the camera until somebody chooses. With
-- `Waits` the film leaves the camera alone until a key or the attribute `View` asks for it.
export type Options = { Name: string, FarPlaneZ: number?, NearPlaneZ: number?, Walks: boolean?, Waits: boolean? }

local KEYS = {
	Enum.KeyCode.One,
	Enum.KeyCode.Two,
	Enum.KeyCode.Three,
	Enum.KeyCode.Four,
	Enum.KeyCode.Five,
	Enum.KeyCode.Six,
	Enum.KeyCode.Seven,
	Enum.KeyCode.Eight,
	Enum.KeyCode.Nine,
}

-- The place a share of the way along `places`, on a smooth curve through all of them.
local function along(places: { Vector3 }, share: number): Vector3
	if #places == 1 then
		return places[1]
	end
	local at = math.clamp(share, 0, 1) * (#places - 1)
	local index = math.min(math.floor(at), #places - 2)
	local t = at - index
	local b, c = places[index + 1], places[index + 2]
	-- Past an end the way goes straight on.
	local a = if index > 0 then places[index] else b * 2 - c
	local d = if index + 3 <= #places then places[index + 3] else c * 2 - b
	return ((b * 2) + (c - a) * t + (a * 2 - b * 5 + c * 4 - d) * t ^ 2 + (b * 3 - a - c * 3 + d) * t ^ 3) * 0.5
end

-- Makes the camera, starts the film and listens to the keys.
--
-- @param holder The camera script, which has the attributes.
-- @param shots  In the order of the film and of their keys.
function DemoTour.Show(holder: Instance, shots: { Shot }, options: Options)
	local camera = Instance.new("Camera")
	camera.Name = options.Name
	camera.NearPlaneZ = options.NearPlaneZ or 0.1
	camera.FarPlaneZ = options.FarPlaneZ or 1000
	camera.CameraSubject = nil
	camera.Parent = workspace

	local published = Instance.new("ObjectValue")
	published.Name = "PublishedCamera"
	published.Value = camera
	published.Parent = holder

	local label = Instance.new("TextLabel")
	label.Position = UDim2.fromOffset(12, 12)
	label.Size = UDim2.fromOffset(0, 22)
	label.AutomaticSize = Enum.AutomaticSize.X
	label.BackgroundColor3 = Color3.fromRGB(0, 0, 0)
	label.BorderSizePixel = 0
	label.TextColor3 = Color3.fromRGB(255, 255, 255)
	label.TextSize = 13

	local shown, seconds = 1, 0
	-- Whether the film goes on to the next shot, or stays with this one.
	local filming, held, walking = true, false, false
	-- Whether somebody chose, so a character that arrives does not take the camera away.
	local chosen = false

	local function say()
		local names = {}
		for index, shot in shots do
			local active = not walking and index == shown
			table.insert(names, if active then `[{index} {shot.Name}]` else `{index} {shot.Name}`)
		end
		table.insert(names, if filming and not walking then "[F film]" else "F film")
		table.insert(names, if walking then "[0 walk]" else "0 walk")
		label.Text = table.concat(names, "   ")
	end

	local function place()
		local shot = shots[shown]
		local share = math.clamp(seconds / shot.Seconds, 0, 1)
		-- One shot held goes to and fro, so it never jumps.
		if not filming then
			share = 0.5 - 0.5 * math.cos(math.pi * seconds / shot.Seconds)
		end
		camera.FieldOfView = shot.FieldOfView or 60
		local roll = shot.Roll
		local lean = if roll == nil then 0 else roll[1] + ((roll[2] or roll[1]) - roll[1]) * share
		camera.CFrame = CFrame.lookAt(along(shot.Eye, share), along(shot.Aim, share)) * CFrame.Angles(0, 0, math.rad(lean))
	end

	local function show(index: number)
		shown, seconds, walking = index, 0, false
		camera.CameraSubject = nil
		workspace.CurrentCamera = camera
		camera.CameraType = Enum.CameraType.Scriptable
		local begin = shots[index].Begin
		if begin ~= nil then
			begin()
		end
		place()
		say()
	end

	local function human(): Humanoid?
		local player = Players.LocalPlayer :: Player?
		local character = if player ~= nil then player.Character else nil
		return if character ~= nil then character:FindFirstChildOfClass("Humanoid") :: Humanoid? else nil
	end

	local function walk()
		local body = human()
		if body == nil then
			return
		end
		walking, chosen = true, true
		camera.CameraSubject = body
		camera.CameraType = Enum.CameraType.Custom
		say()
	end

	local first = 1
	local wanted = holder:GetAttribute("View")
	local walks = options.Walks or wanted == "Walk"
	for index, shot in shots do
		if type(wanted) == "string" and shot.Name == string.gsub(wanted, "_", " ") then
			first, filming, chosen = index, false, true
		end
	end
	if wanted == "Film" then
		walks, chosen = false, true
	end
	if options.Waits and not chosen then
		walking = true
		say()
	else
		show(first)
	end

	if holder:GetAttribute("Labels") ~= false then
		task.spawn(function()
			local player = Players.LocalPlayer :: Player?
			local playerGui = if player ~= nil then player:WaitForChild("PlayerGui", 10) else nil
			if playerGui == nil then
				return
			end
			local screen = Instance.new("ScreenGui")
			screen.Name = "DemoTour"
			screen.Parent = playerGui
			label.Parent = screen
		end)
	end

	UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
		if processed then
			return
		end
		local index = table.find(KEYS, input.KeyCode)
		if index ~= nil and shots[index] ~= nil then
			filming, chosen, held = false, true, false
			show(index)
		elseif input.KeyCode == Enum.KeyCode.F then
			filming, chosen, held = true, true, false
			show(1)
		elseif input.KeyCode == Enum.KeyCode.Space and not walking then
			held = not held
		elseif input.KeyCode == Enum.KeyCode.Zero then
			walk()
		end
	end)

	RunService.Heartbeat:Connect(function(passed: number)
		if walks and not chosen and human() ~= nil then
			walk()
		end
		if walking or held then
			return
		end
		seconds += math.clamp(passed, 0, 0.1)
		if filming and seconds >= shots[shown].Seconds then
			show(shown % #shots + 1)
		else
			place()
		end
	end)
end

return DemoTour
