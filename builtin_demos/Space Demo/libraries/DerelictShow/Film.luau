--!strict
-- Builds the film out of its libraries and plays it to the player it runs for. `Space Demo.luau`
-- says how to use it.
local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local Contact = require(script.Parent.Contact)
local Director = require(script.Parent.Director)
local Figure = require(script.Parent.Figure)
local Looks = require(script.Parent.Looks)
local Picture = require(script.Parent.Picture)
local Score = require(script.Parent.Score)
local StandIns = require(script.Parent.StandIns)
local Titles = require(script.Parent.Titles)
local Types = require(script.Parent.Types)

-- Sets stand this far apart, so no lamp of one reaches another and a shadow map holds one.
-- No axis goes past 512 metres, from where on a number that says where a vertex is has
-- steps coarse enough to break up lettering that lies a hair above its plate. The passage
-- has its sun from +X and the workbench of the breach from -X, so each stands at the end
-- where nothing is in that beam, and all are on the side the shots outside look away from.
local PLACES: { { Name: string, Origin: CFrame } } = {
	{ Name = "Exterior", Origin = CFrame.identity },
	{ Name = "Passage", Origin = CFrame.new(400, 0, 450) },
	{ Name = "Bays", Origin = CFrame.new(0, 0, 450) },
	{ Name = "Breach", Origin = CFrame.new(-400, 0, 450) },
}
-- Seconds a piece may take to build before the grey one stands in for it. A busy machine has
-- been seen to need half a minute.
local BUILD_LIMIT = 120
-- Frames each shot is drawn behind black before the film starts. The shadow maps and the
-- textures of a set are made on first sight, and no cut should pay for them.
local WARM_FRAMES = 4
-- As many in a run with traced shots, `Traced`. The engine builds what rays meet a little each
-- frame, and the sun shines through a wall that has none yet.
local WARM_FRAMES_TRACED = 34
-- What a tick is, in seconds. A fast screen draws those frames before the engine has taken up what
-- it is sent, so they last as many ticks as well.
local TICK = 1 / 60

-- A library of the film by its folder, or nil when it is not there or fails. It ends its tick, as
-- a library takes a good part of one to read and to run.
local function library(scene: Instance, libraries: Instance, name: string): any
	local module = libraries:FindFirstChild(name)
	if module == nil or scene:GetAttribute("StandIns") == true then
		return nil
	end
	local fine, result = pcall(require, module :: any)
	task.wait()
	if not fine then
		warn(`Derelict: {name} did not load: {result}`)
		return nil
	end
	return result
end

-- One thing to build. `Make` is given false when the finished one failed, and then clears
-- away what is left of it and builds the grey one.
type Piece = { Name: string, Make: (finished: boolean) -> () }

-- Builds the pieces one after the other. Nearly all the time of a piece is its own work and little
-- of it is waiting for meshes, so side by side they end no sooner, and what each does between two
-- waits adds up to a tick of a second, in which nothing is drawn.
-- A piece that fails, or waits for a mesh that never comes, is told by name and made grey.
local function inTurn(pieces: { Piece })
	for _, piece in pieces do
		local since = os.clock()
		local ended, fine, problem = false, false, nil :: any
		local work = task.spawn(function()
			fine, problem = pcall(piece.Make, true)
			ended = true
		end)
		-- The clock is read once a tick, so at least one goes by, and what it costs is counted in.
		repeat
			task.wait()
		until ended or os.clock() - since > BUILD_LIMIT
		if fine then
			print(string.format("Derelict: %s %.2f s", piece.Name, os.clock() - since))
			continue
		end
		if not ended then
			task.cancel(work)
			problem = `not built after {BUILD_LIMIT} s`
		end
		warn(`Derelict: {piece.Name} did not build and is grey: {problem}`)
		piece.Make(false)
	end
end

-- Builds everything and gives a director that has it.
local function build(scene: Instance, libraries: Instance): Director.Director
	task.wait()
	local started = os.clock()
	Looks.Build()
	if scene:GetAttribute("Contact") ~= false then
		Contact.Build()
	end
	Score.Build()
	-- All are loaded before any is built, as they share the kit and a module loads once.
	local space: Types.SpaceModule = library(scene, libraries, "DerelictSpace") or StandIns.Space
	local figures: Types.FigureModule = library(scene, libraries, "DerelictAstronaut") or Figure
	local only = if scene:GetAttribute("Alone") == true then scene:GetAttribute("Shot") or 1 else nil
	local places: typeof(PLACES), modules: { Types.SetModule } = {}, {}
	for _, place in PLACES do
		local module: Types.SetModule = library(scene, libraries, "DerelictSet" .. place.Name) or StandIns.Sets[place.Name]
		local wanted = only == nil
		for _, shot in module.Shots do
			wanted = wanted or shot.Id == only
		end
		if wanted then
			table.insert(places, place)
			table.insert(modules, module)
		end
	end

	local sets: { Director.Set } = {}
	local astronaut: Types.Figure? = nil
	local pieces: { Piece } = {
		{
			Name = "planet",
			Make = function(finished: boolean)
				if not finished then
					space = StandIns.Space
				end
				space.Build(workspace)
			end,
		},
		{
			Name = "astronaut",
			Make = function(finished: boolean)
				if astronaut ~= nil then
					astronaut.Model:Destroy()
				end
				astronaut = (if finished then figures else Figure).new(workspace)
			end,
		},
	}
	for index, place in places do
		local root: Model? = nil
		table.insert(pieces, {
			Name = "set " .. place.Name,
			Make = function(finished: boolean)
				if root ~= nil then
					root:Destroy()
				end
				local module = if finished then modules[index] else StandIns.Sets[place.Name]
				local made = Instance.new("Model")
				made.Name = "Set" .. place.Name
				root = made
				module.Build(made, place.Origin)
				made.Parent = workspace
				sets[index] = { Module = module, Origin = place.Origin, Root = made }
			end,
		})
	end
	inTurn(pieces)
	print(string.format("Derelict: built in %.2f s", os.clock() - started))
	return Director.new(sets, space, astronaut :: Types.Figure)
end

local function numberOf(scene: Instance, name: string): number?
	local value = scene:GetAttribute(name)
	return if type(value) == "number" then value else nil
end

-- Tells how many lamps are on in the whole world, how many of them throw shadows, and how
-- many parts do, in the set on screen and in the others.
local function tellLamps(director: Director.Director)
	local on, throwing, here, elsewhere = 0, 0, 0, 0
	for _, instance in workspace:GetDescendants() do
		if instance:IsA("Light") and (instance :: Light).Enabled then
			on += 1
			throwing += if (instance :: Light).Shadows then 1 else 0
		end
	end
	local shown = director.Scenes[director.Index]
	local counted: { [Instance]: boolean } = {}
	for _, scene in director.Scenes do
		local root = scene.Set.Root
		if counted[root] then
			continue
		end
		counted[root] = true
		for _, instance in root:GetDescendants() do
			if instance:IsA("BasePart") and (instance :: BasePart).CastShadow then
				if scene.Set == shown.Set then
					here += 1
				else
					elsewhere += 1
				end
			end
		end
	end
	print(`Derelict: shot {shown.Shot.Id} has {on} lamps on, {throwing} with shadows; {here} parts of its set cast, {elsewhere} of the others`)
end

-- Ends a picture. The film goes on with the next one, so many seconds later.
local function nextPicture(): number
	return coroutine.yield() :: any
end

local Film = {}

-- @param scene The script whose attributes choose what is shown.
-- @param libraries The folder the libraries are in.
function Film.Run(scene: Instance, libraries: Instance)
	local shape = numberOf(scene, "Bars") or 2.2
	local picture = Picture.new(shape, scene)
	local traced = scene:GetAttribute("Traced")
	if type(traced) == "string" then
		Looks.Traced = traced
	end
	-- From the start, as the images of a profile are made on first use and what rays meet only
	-- while a traced one is on.
	Lighting.RenderingProfile = Looks.ProfileOf(Looks.All.CockpitDay)
	local director = build(scene, libraries)

	-- One picture of what the director has placed, with the sound of that moment.
	local dark: Titles.Card = { Black = 1, Title = 0, Line = 0, Sound = 0 }
	local function show(card: Titles.Card)
		local height = picture:Height()
		if height > 0 then
			Looks.Resize(height)
		end
		Score.Step(director:Shot(), director.Seconds, card.Sound)
		picture:Show(director.View, card, Looks.All[director.Scenes[director.Index].Shot.Look].Grain)
	end

	local counts, counted = scene:GetAttribute("Lamps") == true, 0
	local function present()
		show(Titles.At(director:Shot(), director.Seconds, director:Length()))
		if counts and director.View.Cut ~= counted then
			counted = director.View.Cut
			tellLamps(director)
		end
	end

	local count = #director.Scenes
	local keys: { [Enum.KeyCode]: () -> () } = {
		[Enum.KeyCode.Right] = function()
			director:Cut(director.Index % count + 1, 0)
		end,
		-- To the start of this one first, as a player of records does.
		[Enum.KeyCode.Left] = function()
			director:Cut(if director.Seconds > 1 then director.Index else (director.Index - 2) % count + 1, 0)
		end,
		[Enum.KeyCode.Space] = function()
			director.Hold = not director.Hold
		end,
		[Enum.KeyCode.L] = function()
			director.Loop = not director.Loop
		end,
	}
	-- What the player asked for since the last picture.
	local asked: { () -> () } = {}

	-- Runs from one picture to the next.
	local film = coroutine.create(function()
		-- One held shot needs no other to be ready.
		local first, held = numberOf(scene, "Shot") or 1, numberOf(scene, "Time")
		local only = held ~= nil or scene:GetAttribute("Loop") == true
		local wanted = if Looks.Traced ~= nil then WARM_FRAMES_TRACED else WARM_FRAMES
		for index, shown in director.Scenes do
			if only and shown.Shot.Id ~= first then
				continue
			end
			director:Cut(index, shown.Shot.Seconds / 2)
			show(dark)
			local drawn, lasted = 0, 0
			repeat
				lasted += nextPicture()
				drawn += 1
			until drawn >= wanted and lasted >= (wanted - 0.5) * TICK
		end

		local sheet = numberOf(scene, "Sheet")
		if sheet ~= nil then
			director.Hold = true
			for index, shown in director.Scenes do
				-- The last shot at its title and the rest in the middle.
				director:Cut(index, shown.Shot.Seconds * 0.55)
				print(`Derelict: sheet shot {shown.Shot.Id}`)
				local left = sheet
				repeat
					present()
					left -= nextPicture()
				until left <= 0
			end
			print("Derelict: sheet done")
		else
			director.Hold = held ~= nil
			director.Loop = scene:GetAttribute("Loop") == true
			director:CutTo(first, held or 0)
			present()
			print("Derelict: the film starts")
		end

		UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
			local act = keys[input.KeyCode]
			if act ~= nil and not processed then
				table.insert(asked, act)
			end
		end)
		local around = numberOf(scene, "Cuts")
		while true do
			local delta = nextPicture()
			for _, act in asked do
				act()
			end
			table.clear(asked)
			-- Far enough past the last cut to go straight to the next one.
			if around ~= nil and director.Seconds > around and director.Seconds < director:Length() - around then
				director:Cut(director.Index, director:Length() - around)
			end
			director:Step(delta)
			present()
		end
	end)

	-- Scene, light, sound, camera and what lies over it are all put in place here, just before
	-- the picture they are for.
	RunService:BindToRenderStep("DerelictFilm", Enum.RenderPriority.Camera, function(delta: number)
		local fine, problem = coroutine.resume(film, delta)
		if not fine then
			RunService:UnbindFromRenderStep("DerelictFilm")
			error(problem)
		end
	end)
end

return Film
