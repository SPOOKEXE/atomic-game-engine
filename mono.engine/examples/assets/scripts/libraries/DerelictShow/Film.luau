--!strict
-- Builds the film out of its libraries and runs it. `Derelict.luau` says how to use it.
local Players = game:GetService("Players")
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
-- They are in a row away from where the shots outside look.
local PLACES: { { Name: string, Origin: CFrame } } = {
	{ Name = "Exterior", Origin = CFrame.identity },
	{ Name = "Passage", Origin = CFrame.new(0, 0, 2000) },
	{ Name = "Bays", Origin = CFrame.new(0, 0, 2300) },
	{ Name = "Breach", Origin = CFrame.new(0, 0, 2600) },
}
-- Ticks each shot is drawn behind black before the film starts. The images of a rendering
-- profile, the shadow maps and the textures of a set are made on first sight, and no cut
-- should pay for them.
local WARM_TICKS = 4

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

-- Says how long a piece took. The clock is read once a tick, so it waits for the next one,
-- and what a piece makes the first frame with it do is counted in.
local function took(what: string, since: number)
	task.wait()
	print(string.format("Derelict: %s %.2f s", what, os.clock() - since))
end

-- Builds everything and gives a director that has it.
local function build(scene: Instance)
	task.wait()
	local started = os.clock()
	Looks.Build()
	Score.Build()
	local space: Types.SpaceModule = library(scene, "DerelictSpace") or StandIns.Space
	space.Build(workspace)
	took("planet", started)
	local sets: { Director.Set } = {}
	for _, place in PLACES do
		local since = os.clock()
		local module: Types.SetModule = library(scene, "DerelictSet" .. place.Name) or StandIns.Sets[place.Name]
		local root = Instance.new("Model")
		root.Name = "Set" .. place.Name
		local fine, problem = pcall(module.Build, root, place.Origin)
		if not fine then
			warn(`Derelict: the set {place.Name} did not build: {problem}`)
			root:Destroy()
			root = Instance.new("Model")
			root.Name = "Set" .. place.Name
			module = StandIns.Sets[place.Name]
			module.Build(root, place.Origin)
		end
		root.Parent = workspace
		table.insert(sets, { Module = module, Origin = place.Origin, Root = root })
		took("set " .. place.Name, since)
	end
	local since = os.clock()
	local figures: Types.FigureModule = library(scene, "DerelictAstronaut") or Figure
	local pair = { figures.new(workspace), figures.new(workspace) }
	took("astronauts", since)
	print(string.format("Derelict: built in %.2f s", os.clock() - started))
	return Director.new(sets, space, pair, film)
end

local function numberOf(scene: Instance, name: string): number?
	local value = scene:GetAttribute(name)
	return if type(value) == "number" then value else nil
end

local Film = {}

-- @param scene The script the libraries hang under, whose attributes choose what is shown.
function Film.Run(scene: Instance)
	local director = build(scene)

	for index in director.Scenes do
		director:Cut(index, director.Scenes[index].Shot.Seconds / 2)
		for _ = 1, WARM_TICKS do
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

	local sheet = numberOf(scene, "Sheet")
	if sheet ~= nil then
		director.Hold = true
		for index, shown in director.Scenes do
			-- The last shot at its title and the rest in the middle.
			director:Cut(index, shown.Shot.Seconds * 0.55)
			tell()
			print(`Derelict: sheet shot {shown.Shot.Id}`)
			-- In ticks, so a slow card draws as many frames of each shot as a fast one.
			for _ = 1, math.max(math.round(sheet * 60), 1) do
				task.wait()
			end
		end
		print("Derelict: sheet done")
	else
		director:CutTo(numberOf(scene, "Shot") or 1, numberOf(scene, "Time") or 0)
		director.Hold = numberOf(scene, "Time") ~= nil
		director.Loop = scene:GetAttribute("Loop") == true
		tell()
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
	end)
end

return Film
