--!strict
-- Builds the demo out of the libraries that are there: scenery first, a part a frame behind a plain loading picture,
-- then the car and what hangs from it. A library that is missing or fails is named, and a grey stand-in takes the
-- place of a road, a car or a cockpit.

local Players = game:GetService("Players")
local RunService = game:GetService("RunService")

local Cameras = require(script.Parent.Cameras)
local Driving = require(script.Parent.Driving)
local Greybox = require(script.Parent.Greybox)
local Pace = require(script.Parent.Parent.RallyShared.Pace)

local Show = {}

-- Frames of the real view behind the loading picture: plants, shadows and the upscaler settle in them.
local SETTLE = 16
-- The card sleeps while the camera is blind and takes some tenths of a second to wake. So the view opens in steps, in
-- metres, before those frames, and each lasts so many frames and so many seconds.
local OPENING = { 60, 200, 700, Cameras.Far }
local OPENING_FRAMES, OPENING_SECONDS = 6, 0.2

-- What stands in the world, in the order it is built, and what moves with the car, in the order it steps. The trees wear no
-- shader of ours, so while they are built the engine makes the others' behind the picture. The road waits for the largest.
local SCENERY = { { "RallyTrees", "Trees" }, { "RallyVerge", "Verge" }, { "RallyTrack", "Track" } }
local MOVING = {
	{ "RallyBody", "Body" },
	{ "RallyCockpit", "Cockpit" },
	{ "RallyWeather", "Weather" },
	{ "RallyHud", "Hud" },
	{ "RallyHud", "Audio" },
}

type Loading = { Screen: ScreenGui, Note: TextLabel, Bar: Frame }

local function Label(parent: Instance, text: string, size: number, at: UDim2, colour: Color3): TextLabel
	local label = Instance.new("TextLabel")
	label.BackgroundTransparency = 1
	label.Size = UDim2.new(0, 400, 0, size + 6)
	label.Position = at
	label.Text = text
	label.TextSize = size
	label.TextColor3 = colour
	label.TextXAlignment = Enum.TextXAlignment.Left
	label.Parent = parent
	return label
end

local function Screen(gui: Instance, name: string, order: number): (ScreenGui, Frame)
	local screen = Instance.new("ScreenGui")
	screen.Name = name
	screen.DisplayOrder = order
	screen.IgnoreGuiInset = true
	screen.ResetOnSpawn = false
	local black = Instance.new("Frame")
	black.Size = UDim2.fromScale(1, 1)
	black.BackgroundColor3 = Color3.new(0, 0, 0)
	black.BorderSizePixel = 0
	black.Parent = screen
	screen.Parent = gui
	return screen, black
end

local function NewLoading(gui: Instance): Loading
	local screen, black = Screen(gui, "RallyLoading", 100)
	Label(black, "KESTREL R4", 14, UDim2.new(0, 32, 1, -78), Color3.new(1, 1, 1))
	local note = Label(black, "", 12, UDim2.new(0, 32, 1, -58), Color3.fromRGB(161, 161, 170))
	local rail = Instance.new("Frame")
	rail.Size = UDim2.new(0, 240, 0, 1)
	rail.Position = UDim2.new(0, 32, 1, -32)
	rail.BackgroundColor3 = Color3.fromRGB(31, 31, 35)
	rail.BorderSizePixel = 0
	rail.Parent = black
	local bar = Instance.new("Frame")
	bar.Size = UDim2.fromScale(0, 1)
	bar.BackgroundColor3 = Color3.new(1, 1, 1)
	bar.BorderSizePixel = 0
	bar.Parent = rail
	return { Screen = screen, Note = note, Bar = bar }
end

-- A library is known only when the demo runs, so nothing can check its type here.
type Library = { [string]: (...any) -> any }
local Load = require :: any

local function Find(libraries: Instance, folder: string, entry: string): ModuleScript?
	local library = libraries:FindFirstChild(folder)
	return if library ~= nil then library:FindFirstChild(entry) :: ModuleScript? else nil
end

-- Waits a tick and gives its real length in seconds, all that held it included. The step that `RenderStepped` hands over is
-- no measure of that: while a client records pictures it is the same for every frame, however long that took. `os.clock`
-- is real, but is read once a tick, so it tells only one tick from another.
local function Tick(): number
	local from = os.clock()
	task.wait()
	return os.clock() - from
end

-- Waits for some drawn frames, and `least` seconds if given, and gives the longest in seconds. A client that draws none is
-- not waited for.
local function Frames(count: number, least: number?): number
	local drawn, longest, waited = 0, 0, 0
	local from = os.clock()
	local connection = RunService.RenderStepped:Connect(function()
		drawn += 1
	end)
	while (drawn < count or os.clock() - from < (least or 0)) and waited < 120 do
		longest = math.max(longest, Tick())
		waited += 1
	end
	connection:Disconnect()
	return longest
end

-- Building leaves some fifty megabytes of tables nobody needs. The collector would clear them in the first second of the
-- drive, inside the car's own steps. So rubbish pushes it through that round here, behind the loading picture.
local function Sweep()
	local waited = 0
	local rubbish: buffer? = nil
	-- The first round marks what is dead, and the second begins only once that has been cleared.
	for _ = 1, 2 do
		local mark: { any } = setmetatable({ {} }, { __mode = "v" }) :: any
		while mark[1] ~= nil and waited < 30 do
			for _ = 1, 96 do
				rubbish = buffer.create(262144)
			end
			task.wait()
			waited += 1
		end
	end
	rubbish = nil
end

-- `libraries` holds the Rally folders. Gives the running drive once everything stands.
function Show.Start(libraries: Instance, options: Driving.Options): Driving.Driving
	local player = assert(Players.LocalPlayer, "Rally needs a player at a screen")
	local gui = assert(player:WaitForChild("PlayerGui", 20), "no PlayerGui")
	local loading = NewLoading(gui)
	-- The clock is read once a tick, and not yet in the scene's first.
	task.wait()
	local began = os.clock()
	local world = Instance.new("Folder")
	world.Name = "Rally"
	world:SetAttribute("Faults", libraries:GetAttribute("Faults") or 0)
	world.Parent = workspace
	local drive = Driving.new(world, options)

	-- Runs one piece of work after a frame that names it, and keeps its failure to itself. `shown` is for work that puts
	-- something in the world: the frames after it, in which that goes to the card, are timed too.
	local done, total = 0, #SCENERY + #MOVING + 5
	local function Work(what: string, work: () -> any, shown: boolean?): any
		loading.Note.Text = what
		loading.Bar.Size = UDim2.fromScale(done / total, 1)
		task.wait()
		local from = os.clock()
		-- In a thread of its own: an error out of an engine call that waits ends the thread it is in, whatever `pcall`
		-- stands round it.
		local fine: boolean, answer: any = false, "it stopped"
		local thread = task.spawn(function()
			fine, answer = pcall(work)
		end)
		local longest = 0
		while coroutine.status(thread) ~= "dead" do
			longest = math.max(longest, Tick())
		end
		-- One more tick, or work done within one would read as no time at all.
		longest = math.max(longest, Tick())
		done += 1
		if not fine then
			drive:Fault(`{what} failed: {answer}`)
			return nil
		end
		local took = (os.clock() - from) * 1000
		if shown and options.Log then
			-- A frame's time is known when the next one starts.
			print(string.format("RALLY %s %.0f ms, longest frame in it %.0f ms, after it %.0f ms", what, took, longest * 1000, Frames(2) * 1000))
		else
			print(string.format("RALLY %s %.0f ms, longest frame in it %.0f ms", what, took, longest * 1000))
		end
		return answer
	end

	local folders: { [string]: Folder } = {}
	local function Own(name: string): Folder
		local folder = folders[name]
		if folder == nil then
			folder = Instance.new("Folder")
			folder.Name = name
			folder.Parent = world
			folders[name] = folder
		end
		return folder
	end

	-- A window goes on drawing while the engine compiles the shader of a material that nothing wears yet, or of a screen pass
	-- that is switched off. For a pass that is on, and for what is worn, the frame waits, and a client that records waits for
	-- every one. So each library with shaders of its own puts them in the world here, in its `Warm`, all in one frame and every
	-- pass switched off: they have time until they are needed. One that fails at it is not named yet: it does the same again
	-- when it is built, and is named there.
	Work("Shaders", function()
		local warms: { () -> () } = {}
		for _, rows in { SCENERY, MOVING } do
			for _, row in rows do
				local module = Find(libraries, row[1], row[2])
				local fine, library: any = false, nil
				if module ~= nil then
					fine, library = pcall(Load, module)
				end
				if fine and library.Warm ~= nil then
					table.insert(warms, function()
						library.Warm(Own(row[2]))
					end)
				end
				task.wait()
			end
		end
		for _, warm in warms do
			pcall(warm)
		end
		return true
	end, true)

	-- Builds a library's part in a folder of its own. One that is missing is named, and of one that fails nothing stays.
	local function Stand(row: { string }, build: (library: Library, folder: Folder) -> any): any
		local module = Find(libraries, row[1], row[2])
		if module == nil then
			done += 1
			drive:Fault(`{row[1]}.{row[2]} is missing`)
			return nil
		end
		local folder = Own(row[2])
		local built = Work(row[2], function()
			return build(Load(module), folder)
		end, true)
		if built == nil then
			folder:Destroy()
		end
		return built
	end

	-- What a player sees from the start stands when the car sets off, and the wood further on grows as it drives. A run that is
	-- recorded or measured has all of it from the first frame.
	local staged = (options.Mode or "player") == "player" and not options.Log
	local rests: { { Name: string, Rest: (...any) -> any } } = {}
	local learners: { (...any) -> any } = {}
	local standing: { [string]: boolean } = {}
	for _, row in SCENERY do
		local library: Library? = Stand(row, function(loaded, folder)
			loaded.Build(folder, if staged then drive.At else nil)
			drive.Posts:Learn(folder)
			return loaded
		end)
		if library ~= nil then
			standing[row[2]] = true
			local rest, learn = library.Rest :: ((...any) -> any)?, library.Learn :: ((...any) -> any)?
			if staged and rest ~= nil then
				table.insert(rests, { Name = row[2], Rest = rest })
			end
			if learn ~= nil then
				table.insert(learners, learn)
			end
			local colliders = library.Colliders :: ((...any) -> any)?
			local step = library.Step :: ((...any) -> any)?
			if colliders ~= nil then
				Work(`{row[2]} colliders`, function()
					drive.Car:AddColliders(colliders())
					return true
				end)
			end
			local bushes = library.Bushes :: ((...any) -> any)?
			if bushes ~= nil then
				Work(`{row[2]} bushes`, function()
					drive.Cameras:Learn(bushes())
					return true
				end)
			end
			-- What came to lie in the way since the last tick.
			local fresh = library.Fresh :: ((...any) -> any)?
			if step ~= nil then
				drive:Add(row[2], {
					Step = function(_, state, seconds)
						step(state, seconds)
						local more = if fresh ~= nil then fresh() else nil
						if more ~= nil then
							drive.Car:AddColliders(more)
						end
					end,
				})
			end
		end
	end
	if not standing.Track then
		Work("Grey road", function()
			Greybox.Road(world)
			return true
		end)
	end

	for _, row in MOVING do
		local part: any = Stand(row, function(loaded, folder)
			return assert(loaded.new(folder), "it gave nothing")
		end)
		local stand = (Greybox :: any)[row[2]] :: ((Instance) -> any)?
		if part == nil and stand ~= nil then
			part = stand(world)
		end
		if part ~= nil then
			drive:Add(row[2], part)
		end
	end

	Work("Sweep", function()
		Sweep()
		return true
	end)
	local cover = Screen(gui, "RallyCover", 90)
	cover.Enabled = false
	drive.Cover = cover
	-- The camera opens its eyes here. The car waits until the player sees it too.
	Work("View", function()
		drive:Look(OPENING[1])
		return true
	end)
	local opened = ""
	for step, metres in OPENING do
		if step > 1 then
			drive.Cameras:Reach(metres)
		end
		-- The frames after the last step are the ones that settle.
		if step < #OPENING then
			opened ..= string.format(" %d m %.0f ms,", metres, Frames(OPENING_FRAMES, OPENING_SECONDS) * 1000)
		end
	end
	print(`RALLY opened, longest frame at{opened} then {OPENING[#OPENING]} m`)
	print(string.format("RALLY settled, longest frame %.0f ms", Frames(SETTLE) * 1000))
	Pace.Drive()
	drive:Run()
	loading.Screen:Destroy()
	print(string.format("RALLY ready in %.1f s", os.clock() - began))
	for _, one in rests do
		task.spawn(function()
			local from = os.clock()
			local fine, why = pcall(one.Rest, function(colliders)
				drive.Car:AddColliders(colliders)
				for _, learn in learners do
					learn(colliders)
				end
			end)
			if fine then
				print(string.format("RALLY rest of %s after %.1f s", one.Name, os.clock() - from))
			else
				drive:Fault(`the rest of {one.Name} failed: {why}`)
			end
		end)
	end
	return drive
end

return Show
