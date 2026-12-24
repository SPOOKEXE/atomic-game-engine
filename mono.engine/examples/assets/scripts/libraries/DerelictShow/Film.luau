--!strict
-- Builds the film out of its libraries and runs it. `Derelict.luau` says how to use it.
local Players = game:GetService("Players")
local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

local Contact = require(script.Parent.Contact)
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
-- Seconds a piece may take to build before the grey one stands in for it. A busy machine has
-- been seen to need half a minute.
local BUILD_LIMIT = 120
-- Frames each shot is drawn behind black before the film starts. The images of a rendering
-- profile, the shadow maps and the textures of a set are made on first sight, and no cut
-- should pay for them.
local WARM_FRAMES = 4
-- As many more for a shot with traced light. The engine builds what rays meet a little each
-- frame, and the sun shines through a wall that has none yet. 0 once it does so in time.
local WARM_FRAMES_FOR_RAYS = 30
-- Ticks one shot waits at most for those frames, and all of them together for a first word
-- of any picture. A server nobody watches gets none and goes on by its ticks.
local WARM_LIMIT, WORD_LIMIT = 600, 120

-- What the picture's own script needs to know goes over as attributes of this folder.
local film = Instance.new("Folder")
film.Name = "DerelictFilm"
film:SetAttribute("Black", 1)
-- While this is on, whoever watches tells of every frame drawn.
film:SetAttribute("Warm", true)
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

-- One thing to build. `Make` is given false when the finished one failed, and then clears
-- away what is left of it and builds the grey one.
type Piece = { Name: string, Make: (finished: boolean) -> () }

-- Runs every piece of building at once and waits for them all. Most of the time of a piece
-- goes by waiting for its meshes, so together they take little more than the longest does.
-- Each starts on a tick of its own, or their first stretches would count as one long one.
-- A piece that fails, or waits for a mesh that never comes, is told by name and made grey.
local function together(pieces: { Piece })
	local left: { [string]: boolean } = {}
	local work: { [string]: thread } = {}
	local late = false
	for _, piece in pieces do
		left[piece.Name] = true
		work[piece.Name] = task.spawn(function()
			task.wait()
			local since = os.clock()
			local fine, problem = pcall(piece.Make, true)
			-- The clock is read once a tick, so what the next one costs is counted in.
			task.wait()
			if fine then
				print(string.format("Derelict: %s %.2f s", piece.Name, os.clock() - since))
			else
				warn(`Derelict: {piece.Name} did not build and is grey: {problem}`)
				piece.Make(false)
			end
			left[piece.Name] = nil
		end)
		task.wait()
	end
	local started = os.clock()
	local told = started
	while next(left) ~= nil do
		task.wait()
		if not late and os.clock() - started > BUILD_LIMIT then
			late = true
			for _, piece in pieces do
				if left[piece.Name] then
					task.cancel(work[piece.Name])
					warn(`Derelict: {piece.Name} was not built after {BUILD_LIMIT} s and is grey`)
					piece.Make(false)
					left[piece.Name] = nil
				end
			end
		elseif os.clock() - told > 10 then
			told = os.clock()
			local names = {}
			for name in left do
				table.insert(names, name)
			end
			print(`Derelict: still building {table.concat(names, ", ")}`)
		end
	end
end

-- Builds everything and gives a director that has it.
local function build(scene: Instance)
	task.wait()
	local started = os.clock()
	Looks.Build()
	if scene:GetAttribute("Contact") ~= false then
		Contact.Build()
	end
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
			-- One after the other, because the second wears the mesh of the first.
			Name = "astronauts",
			Make = function(finished: boolean)
				for _, figure in pair do
					figure.Model:Destroy()
				end
				table.clear(pair)
				local module = if finished then figures else Figure
				pair[1] = module.new(workspace)
				pair[2] = module.new(workspace)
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
	local traced = scene:GetAttribute("Traced")
	if type(traced) == "string" then
		Looks.Traced = traced
	end
	-- What rays meet is built while traced light is drawn and at no other time.
	Lighting.RenderingProfile = Looks.Traced
	local director = build(scene)
	local running = false
	-- The frames the watcher has drawn since the present cut.
	local drawn, drawnOf, heard = 0, 0, false

	local tell: () -> ()
	-- What whoever watches sends: a key, how high the picture is, and while the film warms up
	-- how many frames of a cut are drawn.
	control.OnServerEvent:Connect(function(_sender: Player?, what: any, value: any, of: any)
		if what == "Drawn" and type(value) == "number" and type(of) == "number" then
			heard, drawn, drawnOf = true, value, of
		elseif what == "Height" and type(value) == "number" and value >= 1 and value <= 16384 then
			Looks.Resize(value)
		end
		if not running then
			return
		end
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
		else
			return
		end
		tell()
	end)

	-- One held shot needs no other to be ready.
	local first, only = numberOf(scene, "Shot"), numberOf(scene, "Time") ~= nil or scene:GetAttribute("Loop") == true
	local silent = 0
	for index, shown in director.Scenes do
		if only and shown.Shot.Id ~= (first or 1) then
			continue
		end
		director:Cut(index, shown.Shot.Seconds / 2)
		local _, traced = Looks.ProfileOf(Looks.All[shown.Shot.Look])
		local wanted = WARM_FRAMES + (if traced then WARM_FRAMES_FOR_RAYS else 0)
		for tick = 1, WARM_LIMIT do
			task.wait()
			if not heard then
				silent += 1
			end
			local seen = if drawnOf == director.Cuts then drawn else 0
			if tick >= wanted and (seen >= wanted or (not heard and silent >= WORD_LIMIT)) then
				break
			end
		end
	end

	function tell()
		local shot = director:Shot()
		local card = Titles.At(shot, director.Seconds, director:Length())
		Director.Put(film, "Black", card.Black)
		Director.Put(film, "Title", card.Title)
		Director.Put(film, "Line", card.Line)
		Score.Step(shot, director.Seconds, 1 - card.Black)
		Director.Put(film, "Grain", Looks.All[director.Scenes[director.Index].Shot.Look].Grain)
		-- What the grain is dealt by, so a frame has the same grain each time.
		Director.Put(film, "Tick", math.floor(director.Seconds * 24))
	end
	film:SetAttribute("Warm", false)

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
			-- In ticks, as a frame sequence has so many frames to a tick whatever the card does.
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
	running = true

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
