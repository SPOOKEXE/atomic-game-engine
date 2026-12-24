--!strict
-- Builds the film out of its libraries and runs it. `Derelict.luau` says how to use it.
local Players = game:GetService("Players")
local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

local Director = require(script.Parent.Director)
local Figure = require(script.Parent.Figure)
local Looks = require(script.Parent.Looks)
local Score = require(script.Parent.Score)
local StandIns = require(script.Parent.StandIns)
local Titles = require(script.Parent.Titles)
local Types = require(script.Parent.Types)

Players.CharacterAutoLoads = false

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
-- Ticks each shot is drawn behind black before the film starts. The images of a rendering
-- profile, the shadow maps and the textures of a set are made on first sight, and no cut
-- should pay for them.
local WARM_TICKS = 4
-- As many more for a shot with traced light. The engine builds what rays meet a little each
-- frame, and the sun shines through a wall that has none yet. 0 once it does so in time.
local WARM_TICKS_FOR_RAYS = 30

-- What the picture's own script needs to know goes over as attributes of this folder.
local film = Instance.new("Folder")
film.Name = "DerelictFilm"
film:SetAttribute("Black", 1)
film:SetAttribute("Title", 0)
film:SetAttribute("Line", 0)
film:SetAttribute("Grain", 0)
film:SetAttribute("TitleText", Titles.Title)
film:SetAttribute("LineText", Titles.Line)
film.Parent = ReplicatedStorage
local control = Instance.new("RemoteEvent")
control.Name = "Control"
control.Parent = film

-- A library of the film by its folder, or nil when it is not there or fails.
local function library(scene: Instance, name: string): any
	local module = scene:FindFirstChild(name)
	if module == nil or scene:GetAttribute("StandIns") == true then
		return nil
	end
	local fine, result = pcall(require, module :: any)
	if not fine then
		warn(`Derelict: {name} did not load: {result}`)
		return nil
	end
	return result
end

-- Runs every piece of building at once and waits for them all. Most of the time of a piece
-- goes by waiting for its meshes, so together they take little more than the longest does.
-- Each starts on a tick of its own, or their first stretches would count as one long one.
-- A piece that fails is told by name, as is one that takes long.
local function together(pieces: { { Name: string, Make: () -> () } })
	local left: { [string]: boolean } = {}
	for _, piece in pieces do
		left[piece.Name] = true
		task.spawn(function()
			task.wait()
			local since = os.clock()
			local fine, problem = pcall(piece.Make)
			-- The clock is read once a tick, so what the next one costs is counted in.
			task.wait()
			left[piece.Name] = nil
			if fine then
				print(string.format("Derelict: %s %.2f s", piece.Name, os.clock() - since))
			else
				warn(`Derelict: {piece.Name} did not build: {problem}`)
			end
		end)
		task.wait()
	end
	local told = os.clock()
	while next(left) ~= nil do
		task.wait()
		if os.clock() - told > 10 then
			told = os.clock()
			local names = {}
			for name in left do
				table.insert(names, name)
			end
			print(`Derelict: still building {table.concat(names, ", ")}`)
		end
	end
end

-- Runs `make` with the first of two libraries, and where that fails with the grey one.
local function either<T>(name: string, wanted: T, grey: T, make: (T) -> ()): T
	local fine, problem = pcall(make, wanted)
	if fine then
		return wanted
	end
	warn(`Derelict: {name} did not build and is grey: {problem}`)
	make(grey)
	return grey
end

-- Builds everything and gives a director that has it.
local function build(scene: Instance)
	task.wait()
	local started = os.clock()
	local traced = scene:GetAttribute("Traced")
	if type(traced) == "string" then
		Looks.Traced = traced
	end
	Looks.Build()
	Score.Build()
	-- All are loaded before any is built, as they share the kit and a module loads once.
	local space: Types.SpaceModule = library(scene, "DerelictSpace") or StandIns.Space
	local figures: Types.FigureModule = library(scene, "DerelictAstronaut") or Figure
	local only = if scene:GetAttribute("Alone") == true then scene:GetAttribute("Shot") or 1 else nil
	local places: typeof(PLACES), modules: { Types.SetModule } = {}, {}
	for _, place in PLACES do
		local module: Types.SetModule = library(scene, "DerelictSet" .. place.Name) or StandIns.Sets[place.Name]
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
	local pair: { Types.Figure } = {}
	local pieces = {
		{
			Name = "planet",
			Make = function()
				space = either("the planet", space, StandIns.Space, function(module: Types.SpaceModule)
					module.Build(workspace)
				end)
			end,
		},
		{
			-- One after the other, because the second wears the mesh of the first.
			Name = "astronauts",
			Make = function()
				either("the astronaut", figures, Figure, function(module: Types.FigureModule)
					pair[1] = module.new(workspace)
					pair[2] = module.new(workspace)
				end)
			end,
		},
	}
	for index, place in places do
		table.insert(pieces, {
			Name = "set " .. place.Name,
			Make = function()
				local root: Model
				local module = either(place.Name, modules[index], StandIns.Sets[place.Name], function(one: Types.SetModule)
					if root ~= nil then
						root:Destroy()
					end
					root = Instance.new("Model")
					root.Name = "Set" .. place.Name
					one.Build(root, place.Origin)
				end)
				root.Parent = workspace
				sets[index] = { Module = module, Origin = place.Origin, Root = root }
			end,
		})
	end
	together(pieces)
	print(string.format("Derelict: built in %.2f s, all together", os.clock() - started))
	return Director.new(sets, space, pair, film)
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

local Film = {}

-- @param scene The script the libraries hang under, whose attributes choose what is shown.
function Film.Run(scene: Instance)
	-- What rays meet is built while traced light is drawn and at no other time.
	Lighting.RenderingProfile = Looks.Traced
	local director = build(scene)

	-- One held shot needs no other to be ready.
	local first, only = numberOf(scene, "Shot"), numberOf(scene, "Time") ~= nil or scene:GetAttribute("Loop") == true
	for index, shown in director.Scenes do
		if only and shown.Shot.Id ~= (first or 1) then
			continue
		end
		director:Cut(index, shown.Shot.Seconds / 2)
		local _, traced = Looks.ProfileOf(Looks.All[shown.Shot.Look])
		for _ = 1, WARM_TICKS + (if traced then WARM_TICKS_FOR_RAYS else 0) do
			task.wait()
		end
	end

	local function tell()
		local shot = director:Shot()
		local card = Titles.At(shot, director.Seconds, director:Length())
		film:SetAttribute("Black", card.Black)
		film:SetAttribute("Title", card.Title)
		film:SetAttribute("Line", card.Line)
		Score.Step(shot, director.Seconds, 1 - card.Black)
		film:SetAttribute("Grain", Looks.All[director.Scenes[director.Index].Shot.Look].Grain)
		-- What the grain is dealt by, so a frame has the same grain each time.
		film:SetAttribute("Tick", math.floor(director.Seconds * 24))
	end

	local counts, counted = scene:GetAttribute("Lamps") == true, 0
	local function count()
		if counts and director.Cuts ~= counted then
			counted = director.Cuts
			tellLamps(director)
		end
	end

	local sheet = numberOf(scene, "Sheet")
	if sheet ~= nil then
		director.Hold = true
		for index, shown in director.Scenes do
			-- The last shot at its title and the rest in the middle.
			director:Cut(index, shown.Shot.Seconds * 0.55)
			tell()
			count()
			print(`Derelict: sheet shot {shown.Shot.Id}`)
			-- In ticks, so a slow card draws as many frames of each shot as a fast one.
			for _ = 1, math.round(sheet * 60) + Director.SETTLE_TICKS do
				task.wait()
				director:Step(0)
			end
		end
		print("Derelict: sheet done")
	else
		director:CutTo(numberOf(scene, "Shot") or 1, numberOf(scene, "Time") or 0)
		director.Hold = numberOf(scene, "Time") ~= nil
		director.Loop = scene:GetAttribute("Loop") == true
		tell()
		count()
		print("Derelict: the film starts")
	end

	control.OnServerEvent:Connect(function(_sender: Player?, what: any)
		local count = #director.Scenes
		if what == "Next" then
			director:Cut(director.Index % count + 1, 0)
		elseif what == "Back" then
			-- To the start of this one first, as a player of records does.
			director:Cut(if director.Seconds > 1 then director.Index else (director.Index - 2) % count + 1, 0)
		elseif what == "Hold" then
			director.Hold = not director.Hold
		elseif what == "Loop" then
			director.Loop = not director.Loop
		end
		tell()
	end)

	local around = numberOf(scene, "Cuts")
	RunService.Heartbeat:Connect(function(delta: number)
		-- Far enough past the last cut to go straight to the next one.
		if around ~= nil and director.Seconds > around and director.Seconds < director:Length() - around then
			director:Cut(director.Index, director:Length() - around)
		end
		director:Step(delta)
		tell()
		count()
	end)
end

return Film
