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
-- Points of a mesh that what is still missing may make in a tick while the film plays: some four
-- thousandths of a second.
local BUILD_SHARE = 6000
-- Frames the first shot there is of each set is drawn behind black before it is shown, and every shot
-- in a run that looks at all of them. The shadow maps and the textures of a set are made on first
-- sight. What comes into a set later stands unseen as long before a shot shows it.
local WARM_FRAMES = 4
-- Ticks that such a thing is waited for at the most.
local SETTLE_LIMIT = 300
-- `WARM_FRAMES` in a run with traced shots, `Traced`. The engine builds what rays meet a little each
-- frame, and the sun shines through a wall that has none yet.
local WARM_FRAMES_TRACED = 34
-- What a tick is, in seconds. A fast screen draws those frames before the engine has taken up what
-- it is sent, so they last as many ticks as well.
local TICK = 1 / 60

-- A library of the film by its folder, or nil when it is not there or fails. It ends its tick, as
-- a library takes a good part of one to read and to run. While the film plays, `behind`, each of its
-- modules has a tick of its own.
local function library(scene: Instance, libraries: Instance, name: string, behind: boolean?): any
	local module = libraries:FindFirstChild(name)
	if module == nil or scene:GetAttribute("StandIns") == true then
		return nil
	end
	if behind then
		for _, part in module:GetDescendants() do
			if part:IsA("ModuleScript") then
				-- One that fails does so again below, and is told there.
				pcall(require, part :: any)
				task.wait()
			end
		end
	end
	local fine, result = pcall(require, module :: any)
	task.wait()
	if not fine then
		warn(`Derelict: {name} did not load: {result}`)
		return nil
	end
	return result
end

-- How many points building may make in a tick from now on, 0 for no limit.
local function pace(libraries: Instance, points: number)
	local kit = libraries:FindFirstChild("DerelictKit")
	if kit ~= nil then
		(require :: any)(kit).Pace(points)
	end
end

-- Goes on once what has just come into the world has stood there for some frames, seen or not. The
-- engine has its meshes, textures and shaders by then. A window that draws nothing holds it up no
-- longer than `SETTLE_LIMIT`.
local function settle()
	local drawn, lasted = 0, 0
	local frames = RunService.RenderStepped:Connect(function()
		drawn += 1
	end)
	repeat
		task.wait()
		lasted += 1
	until lasted >= WARM_FRAMES and (drawn >= WARM_FRAMES or lasted >= SETTLE_LIMIT)
	frames:Disconnect()
end

-- One thing to build. `Make` is given false when the finished one failed, and then clears
-- away what is left of it and builds the grey one, or lets the film do without.
type Piece = { Name: string, Make: (finished: boolean) -> () }

-- Builds one piece. One that fails, or waits for a mesh that never comes, is told by name and made
-- grey.
-- Nearly all the time of a piece is its own work and little of it is waiting for meshes, so two side by
-- side end no sooner, and what each does between two waits adds up to a tick of a second, in which
-- nothing is drawn.
local function make(piece: Piece)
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
		return
	end
	if not ended then
		task.cancel(work)
		problem = `not built after {BUILD_LIMIT} s`
	end
	warn(`Derelict: {piece.Name} did not build, so the film shows it grey or not at all: {problem}`)
	piece.Make(false)
end

-- Builds what the first shot shows, and nothing else. Gives a director that has it, and what builds
-- the rest in the order of the film.
local function build(scene: Instance, libraries: Instance, first: number): (Director.Director, () -> ())
	task.wait()
	local started = os.clock()
	Looks.Build()
	if scene:GetAttribute("Contact") ~= false then
		Contact.Build()
	end
	Score.Build()
	local figures: Types.FigureModule = library(scene, libraries, "DerelictAstronaut") or Figure
	if figures.Ready ~= nil then
		figures.Ready()
	end
	local space: Types.SpaceModule = library(scene, libraries, "DerelictSpace") or StandIns.Space
	local alone = scene:GetAttribute("Alone") == true
	-- A set is known by its grey stand-in, which has the same shots, until it is its turn. To read the
	-- library of one takes ticks as well.
	local sets: { Director.Set }, before: { Director.Set } = {}, {}
	for _, place in PLACES do
		local module: Types.SetModule = StandIns.Sets[place.Name]
		local wanted = false
		for _, shot in module.Shots do
			wanted = wanted or shot.Id == first
		end
		local set: Director.Set = { Module = module, Origin = place.Origin, Root = nil }
		if wanted then
			-- What comes before it in the film goes to the end.
			sets, before = { set }, sets
		elseif not alone then
			table.insert(sets, set)
		end
	end
	table.move(before, 1, #before, #sets + 1, sets)

	make({
		Name = "planet",
		Make = function(finished: boolean)
			if not finished then
				space = StandIns.Space
			end
			space.Build(workspace)
		end,
	})
	local director = Director.new(sets, space)
	local function stand(set: Director.Set, behind: boolean)
		local name = set.Module.Name
		local root: Model? = nil
		make({
			Name = "set " .. name,
			Make = function(finished: boolean)
				if root ~= nil then
					root:Destroy()
				end
				local grey = StandIns.Sets[name]
				local module: Types.SetModule = if finished then library(scene, libraries, "DerelictSet" .. name, behind) or grey else grey
				local made = Instance.new("Model")
				made.Name = "Set" .. name
				root = made
				module.Build(made, set.Origin)
				director:Stand(set, made, module)
				made.Parent = workspace
			end,
		})
	end
	-- Builds what the set has for some of its shots alone: what the first shot shows, or the rest.
	local function complete(set: Director.Set, now: boolean)
		for _, later in set.Module.Later or {} do
			if (table.find(later.Shots, first) ~= nil) ~= now then
				continue
			end
			local holder = Instance.new("Model")
			holder.Name = later.Name
			make({
				Name = later.Name,
				Make = function(finished: boolean)
					if finished then
						later.Build(holder, set.Origin)
						director:Add(set, holder)
						settle()
					else
						-- Its shots are a film without it, and no film that waits for ever.
						holder:Destroy()
					end
					director:Release(later.Shots)
				end,
			})
		end
	end
	stand(sets[1], false)
	complete(sets[1], true)
	local astronaut: Types.Figure? = nil
	-- Last, as everything stands still until the shader of a part that is seen is ready, and
	-- that of the suit takes longest.
	make({
		Name = "astronaut",
		Make = function(finished: boolean)
			if astronaut ~= nil then
				astronaut.Model:Destroy()
			end
			astronaut = (if finished then figures else Figure).new(workspace)
		end,
	})
	local figure = astronaut :: Types.Figure
	director.Figure = figure
	director.Unfinished = figure.Unfinished or {}
	-- Whether a shot of the set, or the one with this number, needs more of the astronaut than there is.
	local function close(set: Director.Set, id: number?): boolean
		for _, shot in set.Module.Shots do
			for _, cue in shot.Cues or {} do
				if (id == nil or shot.Id == id) and director.Unfinished[cue.Clip] then
					return true
				end
			end
		end
		return false
	end
	-- Makes what the astronaut has for some clips alone.
	local function dress()
		if next(director.Unfinished) == nil then
			return
		end
		make({
			Name = "astronaut seen close",
			Make = function(finished: boolean)
				if finished and figure.Finish ~= nil then
					local kit = libraries:FindFirstChild("DerelictKit")
					figure:Finish(if kit ~= nil then (require :: any)(kit).Breathe else function() end)
					settle()
				end
				director.Unfinished = {}
			end,
		})
	end
	if close(sets[1], first) then
		dress()
	end
	print(string.format("Derelict: the first shot is built in %.2f s", os.clock() - started))

	return director, function()
		local kit = library(scene, libraries, "DerelictKit")
		if kit ~= nil then
			kit.Ready()
		end
		for index, set in sets do
			if close(set) then
				dress()
			end
			if index > 1 then
				stand(set, true)
			end
			complete(set, false)
		end
		print(string.format("Derelict: all is built after %.2f s", os.clock() - started))
	end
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
		if root == nil or counted[root] then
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
		Looks.Traced = (Enum.RenderingProfile :: any)[traced]
	end
	-- From the start, as the images of a profile are made on first use and what rays meet only
	-- while a traced one is on.
	Lighting.RenderingProfile = Looks.ProfileOf(Looks.All.CockpitDay)
	local first, held = numberOf(scene, "Shot") or 1, numberOf(scene, "Time")
	local sheet, around = numberOf(scene, "Sheet"), numberOf(scene, "Cuts")
	-- A run that looks at every shot has them all ready first, and so has one with traced shots,
	-- whose sets take the engine half a second each to be ready for rays.
	local whole = sheet ~= nil or around ~= nil or Looks.Traced ~= nil
	local director, finish = build(scene, libraries, first)
	if whole then
		finish()
	end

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
			director:Cut(director:Place() % count + 1, 0)
		end,
		-- To the start of this one first, as a player of records does.
		[Enum.KeyCode.Left] = function()
			local place = director:Place()
			director:Cut(if director.Seconds > 1 and not director:Waits() then place else (place - 2) % count + 1, 0)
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

	-- Whether the rest is built while the film plays, and at full speed.
	local building, hurried = false, false
	-- The sets that were on screen.
	local seen: { [Director.Set]: boolean } = {}
	-- Draws the shot that is on behind black until it has what it needs.
	local function warm(card: Titles.Card)
		show(card)
		seen[director.Scenes[director.Index].Set] = true
		local wanted = if Looks.Traced ~= nil then WARM_FRAMES_TRACED else WARM_FRAMES
		local drawn, lasted = 0, 0
		repeat
			lasted += nextPicture()
			drawn += 1
		until drawn >= wanted and lasted >= (wanted - 0.5) * TICK
	end

	-- Runs from one picture to the next.
	local film = coroutine.create(function()
		-- One held shot needs no other to be ready.
		local only = held ~= nil or scene:GetAttribute("Loop") == true
		for index, shown in director.Scenes do
			if (shown.Shot.Id == first or (whole and not only)) and director:Ready(index) then
				director:Cut(index, shown.Shot.Seconds / 2)
				warm(dark)
			end
		end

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
			if not whole then
				building = true
				pace(libraries, BUILD_SHARE)
				task.spawn(function()
					finish()
					building = false
					pace(libraries, 0)
				end)
			end
		end

		UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
			local act = keys[input.KeyCode]
			if act ~= nil and not processed then
				table.insert(asked, act)
			end
		end)
		-- Black, with the sound going on.
		local blink: Titles.Card = { Black = 1, Title = 0, Line = 0, Sound = 1 }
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
			-- Nothing plays while a cut waits for what it shows, so building need not hold back.
			if building and hurried ~= director:Waits() then
				hurried = not hurried
				pace(libraries, if hurried then 0 else BUILD_SHARE)
			end
			if director:Waits() then
				show(blink)
			else
				if not seen[director.Scenes[director.Index].Set] then
					warm(blink)
				end
				present()
			end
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
