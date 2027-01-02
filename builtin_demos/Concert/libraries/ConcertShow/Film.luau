--!strict
-- The film's machine: builds the concert behind a black screen, then runs one clock that everything follows. While the
-- song sounds, the clock is the song's own.

local Players = game:GetService("Players")
local RunService = game:GetService("RunService")
local SoundService = game:GetService("SoundService")
local UserInputService = game:GetService("UserInputService")

local Cues = require(script.Parent.Cues)
local Sheet = require(script.Parent.Sheet)
local Shots = require(script.Parent.Shots)
local Types = require(script.Parent.Types)
local Look = require(script.Parent.Parent.ConcertKit.Look)
local Mesh = require(script.Parent.Parent.ConcertKit.Mesh)

local Film = {}

-- In the order they are made and stepped. Fire comes first, for the light it throws on all others.
local PARTS = { "Pyro", "Lights", "Stage", "Band", "Crowd", "Sound" }

-- Two cameras, and a cut goes to the other one: a picture made from those before it begins anew when another camera is
-- on the screen.
local cameras: { Camera } = {}
local function setCameras(parent: Instance)
	for index = 1, 2 do
		local camera = Instance.new("Camera")
		camera.Name = `ConcertCamera{index}`
		camera.CameraType = Enum.CameraType.Scriptable
		camera.NearPlaneZ = 0.08
		camera.FarPlaneZ = 1500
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
	screen.Name = "ConcertCover"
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
		Frame = CFrame.lookAt(Vector3.new(numbers[1], numbers[2], numbers[3]), Vector3.new(numbers[4], numbers[5], numbers[6])),
		Fov = numbers[7] or 60,
		Shake = 0,
	}
end

-- A camera that keys and the right mouse button move.
local free = { Frame = CFrame.lookAt(Vector3.new(0, 3.2, 14), Vector3.new(0, 4, 0)), Yaw = 0, Pitch = 0 }
local function fly(dt: number): Shots.View
	local held = function(key: Enum.KeyCode): number
		return if UserInputService:IsKeyDown(key) then 1 else 0
	end
	if UserInputService:IsMouseButtonPressed(Enum.UserInputType.MouseButton2) then
		local move = UserInputService:GetMouseDelta()
		free.Yaw -= move.X * 0.004
		free.Pitch = math.clamp(free.Pitch - move.Y * 0.004, -1.5, 1.5)
	end
	local turn = CFrame.Angles(0, free.Yaw, 0) * CFrame.Angles(free.Pitch, 0, 0)
	local way = Vector3.new(held(Enum.KeyCode.D) - held(Enum.KeyCode.A), held(Enum.KeyCode.E) - held(Enum.KeyCode.Q), held(Enum.KeyCode.S) - held(Enum.KeyCode.W))
	local pace = if held(Enum.KeyCode.LeftShift) > 0 then 20 else 6
	local at = free.Frame.Position + turn:VectorToWorldSpace(way) * pace * dt
	free.Frame = CFrame.new(at.X, math.max(at.Y, 0.3), at.Z) * turn
	return { Frame = free.Frame, Fov = 62, Shake = 0 }
end

function Film.Run(libraries: Instance, options: Instance)
	setCameras(options)
	local screen, black = cover()
	local root = Instance.new("Folder")
	root.Name = "Concert"
	root.Parent = workspace

	local words = options:GetAttribute("Eye")
	local own: Shots.View? = if type(words) == "string" then eyeOf(words) else nil
	local only = options:GetAttribute("Only")
	local frozen = options:GetAttribute("Clock")
	local people = options:GetAttribute("People")
	local wanted: { [string]: boolean } = {}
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

	local songs = libraries:FindFirstChild("ConcertSongs") :: Instance
	local asked = options:GetAttribute("Song")
	local sheet = songs:FindFirstChild(if type(asked) == "string" then asked else "HoldTillMorning")
	assert(sheet, `Concert: there is no song sheet named {asked}`)
	local song = Sheet.Load(sheet)
	local cues = Cues.Make(song)
	Shots.Plan(song, cues)

	-- The clock of a script stands still within a tick, so the work is counted and not timed.
	local work = 0
	local stage: Types.Stage = {
		Root = root,
		Song = song,
		Cues = cues,
		People = if type(people) == "number" then people else 5200,
		Pause = function()
			work += 1
			if work % 4 == 0 then
				task.wait()
			end
		end,
	}
	local steps: { (number, CFrame, Sheet.Now) -> () } = {}
	local began = DateTime.now().UnixTimestampMillis
	for _, name in PARTS do
		local library = libraries:FindFirstChild(`Concert{name}`)
		if library == nil or not wanted[name] then
			continue
		end
		local start = DateTime.now().UnixTimestampMillis
		local set: Types.Set = (require :: any)(library)
		set.Build(stage)
		if set.Step then
			table.insert(steps, set.Step)
		end
		print(`Concert: {name} in {DateTime.now().UnixTimestampMillis - start} ms`)
	end
	for _, name in Mesh.Settle(20) do
		warn(`Concert: {name} is missing`)
	end

	local sound = Instance.new("Sound")
	sound.Name = "Song"
	sound.SoundId = song.Sound
	-- Room for the largest blasts over it.
	sound.Volume = 0.86
	sound.Parent = SoundService
	local waited = 0
	while not sound.IsLoaded and waited < 300 and type(frozen) ~= "number" do
		waited += 1
		task.wait()
	end
	print(`Concert: ready after {DateTime.now().UnixTimestampMillis - began} ms with "{song.Title}", {#cues} cues of fire`)

	local first = options:GetAttribute("Section")
	local clock = 0
	if type(frozen) == "number" then
		clock = frozen
	elseif type(first) == "number" then
		clock = song.Sections[math.clamp(first, 1, #song.Sections)].From
	end
	local paused = type(frozen) == "number"
	-- 1 the film, then the fixed cameras of `Shots`, and the last is one's own.
	local choice = 1
	-- Pictures under the cover until light and history have settled.
	local covered = 12

	local function seek(to: number)
		clock = math.clamp(to, 0, song.Seconds - 0.1)
		if sound.IsLoaded then
			sound.TimePosition = clock
		end
	end
	UserInputService.InputBegan:Connect(function(input: InputObject)
		local at = Sheet.SectionAt(song, clock)
		if input.KeyCode == Enum.KeyCode.Space then
			paused = not paused
		elseif input.KeyCode == Enum.KeyCode.Right then
			seek(song.Sections[at.Index % #song.Sections + 1].From)
		elseif input.KeyCode == Enum.KeyCode.Left then
			-- Back to the beginning of this part, or to the one before when it has only just begun.
			seek(if clock - at.From > 1.5 then at.From else song.Sections[(at.Index - 2) % #song.Sections + 1].From)
		elseif input.KeyCode == Enum.KeyCode.C then
			choice = choice % (#Shots.Fixed + 2) + 1
			if choice == #Shots.Fixed + 2 then
				local view = Shots.View(clock)
				local x, y = view.Frame:ToOrientation()
				free.Frame, free.Pitch, free.Yaw = view.Frame, x, y
			end
		end
	end)

	-- The world goes by ticks. The engine draws every part between the last tick and this one, but a camera where it is, so
	-- the eye has a clock of its own that runs with the pictures.
	local seen = clock
	local eye = CFrame.new(0, 3, 14)
	RunService.Heartbeat:Connect(function(dt: number)
		if not paused then
			clock += math.min(dt, 0.1)
			if clock >= song.Seconds then
				clock = 0
				sound:Stop()
			end
		end
		if sound.IsLoaded then
			if paused and sound.IsPlaying then
				sound:Pause()
			elseif not paused and not sound.IsPlaying and clock < sound.TimeLength - 0.2 and covered <= 0 then
				sound:Play()
				sound.TimePosition = clock
			elseif sound.IsPlaying and not paused then
				-- What is heard leads. A large gap is a jump, and a small one is drawn in softly.
				local gap = sound.TimePosition - clock
				if math.abs(gap) > 0.25 then
					clock = sound.TimePosition
				else
					clock += gap * 0.08
				end
			end
		end
		local now = Sheet.At(song, clock)
		for _, step in steps do
			step(clock, eye, now)
		end
	end)
	local shown, side = "", 1
	RunService.RenderStepped:Connect(function(dt: number)
		seen += if paused then 0 else dt
		seen += (clock - seen) * (if math.abs(clock - seen) > 0.1 then 1 else 0.1)
		local view: Shots.View
		local name: string
		if own then
			view, name = own, "Eye"
		elseif choice == 1 then
			view = Shots.View(seen)
			name = `Film{Shots.At(seen)}`
		elseif choice <= #Shots.Fixed + 1 then
			view = Shots.Fixed[choice - 1]
			name = `Fixed{choice}`
		else
			view, name = fly(dt), "Free"
		end
		local frame = view.Frame * Shots.Shake(seen, view.Shake)
		local cut = name ~= shown
		if cut then
			side = 3 - side
			shown = name
		end
		local camera = cameras[side]
		camera.FieldOfView = view.Fov
		if cut then
			camera:CutTo(frame)
			workspace.CurrentCamera = camera
		else
			camera.CFrame = frame
		end
		eye = frame
		Look.See(frame.Position)
		-- What the film says of itself, for whoever watches over it.
		root:SetAttribute("Shot", name)
		root:SetAttribute("Seconds", seen)
		if covered > 0 then
			covered -= 1
			return
		end
		root:SetAttribute("Open", true)
		-- Out of black at the start of the song and into it at the end.
		local dark = if own or paused then 0 else math.max(1 - seen / 1.5, 1 - (song.Seconds - seen) / 2.5)
		black.BackgroundTransparency = 1 - math.clamp(dark, 0, 1)
		screen.Enabled = dark > 0
	end)
end

return Film
