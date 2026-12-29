--!strict
-- Builds the film out of its libraries and plays it to the player it runs for. `Tuft.luau` says how to use it.

local Actor = require(script.Parent.Actor)
local Director = require(script.Parent.Director)
local Greybox = require(script.Parent.Greybox)
local Looks = require(script.Parent.Looks)
local Pace = require(script.Parent.Pace)
local Stage = require(script.Parent.Stage)
local StandIn = require(script.Parent.StandIn)
local Types = require(script.Parent.Types)

-- Sets stand far enough apart that none shows in another's picture, and near enough to the middle of the
-- world that a place in them is still half a millimetre fine. The shots are named here as well, for the film
-- must know what comes next before the set of it is made.
local APART = 7680
local ORIGINS: { { Name: string, At: Vector3, Shots: { number } } } = {
	{ Name = "Village", At = Vector3.new(0, 0, 0), Shots = { 1, 2, 3, 4, 6 } },
	{ Name = "Woods", At = Vector3.new(APART, 0, 0), Shots = { 5, 8, 10 } },
	{ Name = "Valley", At = Vector3.new(-APART, 0, 0), Shots = { 7, 12, 13, 18 } },
	{ Name = "Coast", At = Vector3.new(0, 0, APART), Shots = { 11, 15 } },
	{ Name = "Cave", At = Vector3.new(0, 0, -APART), Shots = { 9, 16, 16.5 } },
	{ Name = "Undersea", At = Vector3.new(APART, 0, APART) * math.sqrt(0.5), Shots = { 14, 17 } },
}

-- A folder's module, or nil when the folder is not there or does not work yet. One broken set is named
-- and left out, and the rest of the film still plays.
local function library(libraries: Instance, name: string): any
	local folder = libraries:FindFirstChild(name)
	if folder == nil or not folder:IsA("ModuleScript") then
		return nil
	end
	-- Its modules first and one by one, for each builds its tables when it loads and all of them in one tick hold up
	-- the picture. One that breaks is named below, where the library asks for it.
	for _, part in folder:GetDescendants() do
		if part:IsA("ModuleScript") then
			if not pcall(require :: any, part) then
				break
			end
			Pace.Module()
		end
	end
	local worked, answer = xpcall(require :: any, debug.traceback, folder)
	if not worked then
		warn(`Tuft: {name} is broken and left out: {answer}`)
		return nil
	end
	return answer
end

local Film = {}

export type Settings = {
	-- The shot the film starts with, how many seconds into it, and whether it stands still there.
	Shot: number,
	At: number,
	Hold: boolean,
	-- Makes every set before the film starts: for a recording, where nothing may be held up. Otherwise the film
	-- starts when the set of its first shot is ready, and the others are made while it plays.
	MakeFirst: boolean,
}

-- Makes and plays the film, and comes back when all of it is made.
function Film.Run(libraries: Instance, settings: Settings)
	-- The sets listen to it, so it is there before them.
	local eye = Instance.new("Configuration")
	eye.Name = "TuftEye"
	eye.Parent = workspace
	Pace.Set("Quick")

	local critterModule = library(libraries, "TuftCritter")
	if critterModule == nil then
		warn("Tuft: TuftCritter is not there, a plain figure plays Tuft")
	end
	-- Tuft's coat is the longest thing to make, so it grows beside the first set. When it cannot be made, the director
	-- says so, who asks for Tuft himself.
	local function grow()
		if critterModule ~= nil then
			pcall(critterModule.Prepare)
		end
	end
	task.spawn(grow)

	-- The plants and rocks have their surfaces painted by the graphics card while the game already runs.
	local nature = library(libraries, "TuftNature")

	local stage = Stage.new()
	local film: { Director.Place } = {}
	for _, place in ORIGINS do
		for _, id in place.Shots do
			table.insert(film, { Id = id, Set = place.Name })
		end
	end
	local function sort()
		table.sort(film, function(a: Director.Place, b: Director.Place)
			return a.Id < b.Id
		end)
	end
	sort()

	-- Makes a set and gives its shots their places in the film. `seen` when it may stand in the world at once.
	local function make(set: Types.SetModule, origin: CFrame, seen: boolean)
		local folder = Instance.new("Folder")
		folder.Name = `Set {set.Name}`
		folder.Parent = if seen then workspace else stage.Wings
		set.Build(folder, origin)
		-- The meshes are handed over beside the building; the set is there when the last one is in.
		local settle: (() -> (number, { string }))? = nature and nature.Settle
		if settle ~= nil then
			local lost, names = settle()
			if lost > 0 then
				warn(`Tuft: {lost} meshes of {set.Name} never came: {table.concat(names, ", ")}`)
			end
		end
		local scenes: { [number]: Director.Scene } = {}
		for _, shot in set.Shots do
			assert(Looks.All[shot.Look] ~= nil, `Tuft: shot {shot.Id} of {set.Name} asks for a look "{shot.Look}" that nobody made`)
			scenes[shot.Id] = {
				Set = set,
				Shot = shot,
				Origin = origin,
				Score = Actor.Read(shot, origin, if critterModule ~= nil then critterModule.Paces else nil),
			}
		end
		stage.Add(set.Name, folder)
		-- From here on without a pause, for the film may be playing.
		for _, place in film do
			if place.Set == set.Name then
				place.Scene = scenes[place.Id]
				scenes[place.Id] = nil
			end
		end
		for id, scene in scenes do
			table.insert(film, { Id = id, Set = set.Name, Scene = scene })
		end
		sort()
	end

	-- Takes the shots of a set that have no scene out of the film.
	local function strike(name: string)
		for index = #film, 1, -1 do
			if film[index].Set == name and film[index].Scene == nil then
				table.remove(film, index)
			end
		end
	end

	-- Makes the set of this name, or strikes its shots when that cannot be done. True when it is there.
	local function build(name: string, seen: boolean): boolean
		local folder = `TuftSet{name}`
		local set = library(libraries, folder)
		if set == nil then
			strike(name)
			return false
		end
		local worked, problem = xpcall(function()
			local looks = (libraries:FindFirstChild(folder) :: Instance):FindFirstChild("Looks")
			if looks ~= nil then
				Looks.Add((require :: any)(looks))
			end
			for _, place in ORIGINS do
				if place.Name == name then
					make(set, CFrame.new(place.At), seen)
				end
			end
			return true
		end, debug.traceback)
		strike(name)
		if worked then
			print(`Tuft: set {name} built`)
		else
			warn(`Tuft: set {name} broke while it was built: {problem}`)
		end
		return worked
	end

	-- The sets in the order in which a film that starts at this shot comes to them.
	local missing, order = {}, {}
	for _, place in ORIGINS do
		if libraries:FindFirstChild(`TuftSet{place.Name}`) == nil then
			table.insert(missing, place.Name)
			strike(place.Name)
		end
	end
	if #missing > 0 then
		warn(`Tuft: sets left out: {table.concat(missing, ", ")}`)
	end
	local first = 1
	for index, place in film do
		if place.Id <= settings.Shot then
			first = index
		end
	end
	for step = 0, #film - 1 do
		local name = film[(first - 1 + step) % #film + 1].Set
		if table.find(order, name) == nil then
			table.insert(order, name)
		end
	end

	local made = 0
	while made == 0 and #order > 0 do
		if build(table.remove(order, 1) :: string, true) then
			made += 1
		end
	end
	if made == 0 then
		make(Greybox, CFrame.identity, true)
	end
	if settings.MakeFirst then
		for _, name in order do
			build(name, false)
		end
		table.clear(order)
	end

	-- All of it before the pace goes down.
	grow()
	if #order > 0 then
		-- The film opens a number of ticks from here, so they must be short ones.
		Pace.Set("Gentle")
	end

	-- Tools wait for this line: from here on the film is on the screen.
	local function announce()
		print(`Tuft: {#film} shots ready`)
	end
	Director.Play(film, if critterModule ~= nil then critterModule.new else StandIn.new, stage, {
		Eye = eye,
		Start = settings.Shot,
		At = settings.At,
		Hold = settings.Hold,
		Ready = function(): boolean
			local painted: (() -> boolean)? = nature and nature.Ready
			return painted == nil or painted()
		end,
		Opened = announce,
	})
	if settings.Hold then
		announce()
	end

	-- A film that stands still never comes to the other sets.
	while not settings.Hold and #order > 0 do
		build(order[1], false)
		table.remove(order, 1)
	end
	Pace.Set("Rest")
end

return Film
