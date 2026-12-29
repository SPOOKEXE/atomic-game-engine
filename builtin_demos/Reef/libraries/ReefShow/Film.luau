--!strict
-- The film's machine: builds the reef behind a black screen, then runs one clock that everything in it follows.
-- What stands where at a second of the film never depends on the seconds before, so a shot can be held, repeated
-- and recorded.

local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local Shots = require(script.Parent.Shots)
local Mesh = require(script.Parent.Parent.ReefKit.Mesh)

local Film = {}

-- What a part of the reef gives: `Build` makes it, and `Step` puts it where it belongs at a second of the film.
export type Set = {
	Build: (stage: Stage) -> (),
	Step: ((clock: number, eye: CFrame) -> ())?,
}
export type Stage = {
	-- `ReefBed` with its sites, or nil where it was left out.
	Bed: any?,
	Root: Instance,
	-- Hands a frame to the engine if this one has had enough work. Call it between things made.
	Pause: () -> (),
}

-- In the order they are made. The water comes first, for the sky and the light.
local PARTS = { "Water", "Bed", "Coral", "Fish", "Beasts" }

-- Two cameras, and a cut goes to the other one: a picture made from those before it begins anew when another
-- camera is on the screen.
local cameras: { Camera } = {}
local function setCameras(parent: Instance)
	for index = 1, 2 do
		local camera = Instance.new("Camera")
		camera.Name = `ReefCamera{index}`
		camera.CameraType = Enum.CameraType.Scriptable
		camera.NearPlaneZ = 0.08
		camera.FarPlaneZ = 400
		camera.CFrame = CFrame.new(0, 3000, 0) * CFrame.Angles(math.pi / 2, 0, 0)
		camera.Parent = workspace
		cameras[index] = camera
		-- What a demo that is loaded again takes away first.
		local published = Instance.new("ObjectValue")
		published.Name = "PublishedCamera"
		published.Value = camera
		published.Parent = parent
	end
	workspace.CurrentCamera = cameras[1]
end

local function screenOf(): Instance?
	local player = Players.LocalPlayer
	return player and player:FindFirstChild("PlayerGui")
end

local function cover(): (ScreenGui, Frame)
	local screen = Instance.new("ScreenGui")
	screen.Name = "ReefCover"
	screen.IgnoreGuiInset = true
	screen.DisplayOrder = 1000
	local black = Instance.new("Frame")
	black.Size = UDim2.fromScale(1, 1)
	black.BackgroundColor3 = Color3.new()
	black.BorderSizePixel = 0
	black.Parent = screen
	return screen, black
end

-- `Eye`: six numbers, where it stands and where it looks, and a seventh for the field of view.
local function eyeOf(text: string): Shots.View
	local numbers: { number } = {}
	for word in string.gmatch(text, "%S+") do
		table.insert(numbers, tonumber(word) or error(`Eye: {word} is not a number`))
	end
	assert(#numbers >= 6, "Eye needs six numbers")
	return {
		Frame = CFrame.lookAt(
			Vector3.new(numbers[1], numbers[2], numbers[3]),
			Vector3.new(numbers[4], numbers[5], numbers[6])
		),
		Fov = numbers[7] or 60,
		Focus = 0,
	}
end

function Film.Run(libraries: Instance, options: Instance)
	setCameras(options)
	local screen, black = cover()
	local root = Instance.new("Folder")
	root.Name = "Reef"
	root:SetAttribute("Shots", Shots.Count)
	root.Parent = workspace

	local words = options:GetAttribute("Eye")
	local own: Shots.View? = if type(words) == "string" then eyeOf(words) else nil
	local only = options:GetAttribute("Only")
	local held = options:GetAttribute("Time")
	local frozen = options:GetAttribute("Clock")
	local wanted: { [string]: boolean } = { Water = true }
	for _, name in if type(only) == "string" then string.split(only, " ") else PARTS do
		wanted[name] = true
	end

	-- The chat window is made after this script has run.
	RunService.Heartbeat:Connect(function()
		local gui = screenOf()
		local chat: any = gui and gui:FindFirstChild("Chat")
		if chat and chat:IsA("ScreenGui") and chat.Enabled then
			chat.Enabled = false
		end
		if screen.Parent == nil and gui then
			screen.Parent = gui
		end
	end)

	-- The clock of a script stands still within a tick, so the work is counted and not timed.
	local work = 0
	local stage: Stage = {
		Root = root,
		Pause = function()
			work += 1
			if work % 4 == 0 then
				task.wait()
			end
		end,
	}
	local steps: { (number, CFrame) -> () } = {}
	local began = DateTime.now().UnixTimestampMillis
	for _, name in PARTS do
		local library = libraries:FindFirstChild(`Reef{name}`)
		if library == nil or not wanted[name] then
			continue
		end
		local start = DateTime.now().UnixTimestampMillis
		local set: Set = (require :: any)(library)
		set.Build(stage)
		if name == "Bed" then
			stage.Bed = set
		end
		if set.Step then
			table.insert(steps, set.Step)
		end
		print(`Reef: {name} in {DateTime.now().UnixTimestampMillis - start} ms`)
	end
	for _, name in Mesh.Settle(20) do
		warn(`Reef: {name} is missing`)
	end
	print(`Reef: ready after {DateTime.now().UnixTimestampMillis - began} ms`)

	local first = options:GetAttribute("Shot")
	local clock = Shots.Start(if type(first) == "number" then first else 1)
	if type(held) == "number" then
		clock += held
	elseif type(frozen) == "number" then
		clock = frozen
	end
	local paused = type(held) == "number" or type(frozen) == "number"
	local looped = false
	local shown, side = 0, 1
	-- Pictures under the cover until light and history have settled.
	local covered = 12

	UserInputService.InputBegan:Connect(function(input: InputObject)
		local at = Shots.At(clock)
		if input.KeyCode == Enum.KeyCode.Space then
			paused = not paused
		elseif input.KeyCode == Enum.KeyCode.Right then
			clock = Shots.Start(at % Shots.Count + 1)
		elseif input.KeyCode == Enum.KeyCode.Left then
			-- Back to the beginning of this shot, or to the one before when it has only just begun.
			local start = Shots.Start(at)
			clock = if clock - start > 1.5 then start else Shots.Start((at - 2) % Shots.Count + 1)
		elseif input.KeyCode == Enum.KeyCode.L then
			looped = not looped
		end
	end)

	-- The world goes by ticks. The engine draws every part between the last tick and this one, but a camera
	-- where it is, so the eye has a clock of its own that runs with the pictures.
	local seen = clock
	RunService.Heartbeat:Connect(function(dt: number)
		if not paused then
			local before = Shots.At(clock)
			clock += math.min(dt, 0.1)
			if looped and Shots.At(clock) ~= before then
				clock = Shots.Start(before)
			end
			clock %= Shots.Length
		end
		local eye = (own or Shots.View(clock) :: Shots.View).Frame
		for _, step in steps do
			step(clock, eye)
		end
	end)
	RunService.RenderStepped:Connect(function(dt: number)
		seen += if paused then 0 else dt
		seen += (clock - seen) * (if math.abs(clock - seen) > 0.1 then 1 else 0.1)
		local shot = Shots.At(seen)
		local view: Shots.View = own or Shots.View(seen)
		local cut = shot ~= shown
		if cut then
			side = 3 - side
			shown = shot
		end
		local camera = cameras[side]
		camera.FieldOfView = view.Fov
		if cut then
			camera:CutTo(view.Frame)
			workspace.CurrentCamera = camera
		else
			camera.CFrame = view.Frame
		end
		-- What the film says of itself, for whoever watches over it.
		root:SetAttribute("Shot", shot)
		root:SetAttribute("Seconds", seen - Shots.Start(shot))
		if covered > 0 then
			covered -= 1
			return
		end
		root:SetAttribute("Open", true)
		-- Out of black at the start of the film, and through black where it ends and begins again.
		local dark = if own or paused then 0 else Shots.Dark(seen)
		black.BackgroundTransparency = 1 - dark
		screen.Enabled = dark > 0
	end)
end

return Film
