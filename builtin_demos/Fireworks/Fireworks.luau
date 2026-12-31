--!strict
-- Fireworks over a night field, and an editor to make a show of them. Shells climb from wooden
-- racks, burst, and leave sparks that fall and fade and smoke that drifts off.
--
-- What burns is in `libraries/FireworkKit`: `Presets.luau` and `Assortment.luau` have the numbers
-- of each firework and which burst follows on which star, `Shell.luau` makes a `VisualEffect` with
-- others inside it of them, `Catalogue.luau` is the datasheet with number, name and price, and
-- `Racks.luau` and `Field.luau` are what stands on the ground.
--
-- The show is in `libraries/FireworkShow`: `Document.luau` says what a show is and what an edit
-- does to it, `Session.luau` has undo and the store, `Playback.luau` fires it to its music and
-- `Shows.luau` lists those the demo brings along. This script owns them. `libraries/FireworkDesk`
-- is the editor, which runs with each player and asks here for every change, so several people
-- work on one show.
--
-- Run it:
--
--     client --script Fireworks.luau
--     client --script Fireworks.luau --flag demo.attributes=Preset=4,Still=1
--
-- Left alone it plays its show with the editor open over it. The README lists the keys.
--
-- Attributes, for a picture or a measurement:
--   Preset   1 to 14, or a number of the datasheet such as FW-216: only this one, again and
--            again, straight up from the middle rack
--   Every    seconds from one of those to the next, 12 if left out
--   Show     Parade, three minutes and what it opens with, or NightField, half as long
--   Finale   1: the finale of NightField alone
--   At       the show stands still at this second
--   Mode     Walk: begin on the ground
--   Lights   0: the shells shine and light nothing
--   Still    1: no editor over the picture
--   Eye, Aim, Lens  where the camera stands, what it looks at, as 0_2_30, and its angle

local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local StarterPlayer = game:GetService("StarterPlayer")

-- Who watches is a camera, in the air or on foot, so nobody gets a body.
Players.CharacterAutoLoads = false
StarterPlayer.LoadDefaultPlayerScripts = false

-- Before anything that takes time, as the camera reads them as soon as someone watches.
local scripts = StarterPlayer:FindFirstChild("StarterPlayerScripts")
local companion = if scripts ~= nil then scripts:FindFirstChild("DemoCamera") else nil
if companion ~= nil then
	for _, name in { "Still", "Eye", "Aim", "Lens", "Mode" } do
		companion:SetAttribute(name, script:GetAttribute(name))
	end
end

-- The editor needs the same numbers, so the libraries go where a client reaches them.
local libraries = Instance.new("Folder")
libraries.Name = "FireworksLibraries"
for _, library in script:GetChildren() do
	library:Clone().Parent = libraries
end
-- They arrive one by one, so who waits for them is told how many there are.
libraries:SetAttribute("Modules", #libraries:GetDescendants())
libraries.Parent = ReplicatedStorage

local kit, desk = (script :: any).FireworkKit, (script :: any).FireworkShow
local Catalogue = require(kit.Catalogue)
local Field = require(kit.Field)
local Racks = require(kit.Racks)
local Shell = require(kit.Shell)
local Document = require(desk.Document)
local Playback = require(desk.Playback)
local Session = require(desk.Session)
local Shows = require(desk.Shows)
local Starter = require(desk.Starter)
local Tracks = require(desk.Tracks)

Field.Sky()
Field.Land()
Field.MoonRise()

local stock = {
	Work = function(id: string): boolean
		return Catalogue.Get(id) ~= nil
	end,
	Rack = function(id: string): boolean
		return Racks.Get(id) ~= nil
	end,
	Track = function(id: string): boolean
		return Tracks.Get(id) ~= nil
	end,
}

-- --- the show ------------------------------------------------------------------

local function First(): any
	local asked = script:GetAttribute("Preset")
	if asked ~= nil then
		local entry = Catalogue.Get(tostring(asked)) or Catalogue.Entries[math.clamp(math.floor(tonumber(asked) or 1), 1, #Catalogue.Entries)]
		return Starter.Only(stock, entry.Id, tonumber(script:GetAttribute("Every")) or 12)
	end
	if tonumber(script:GetAttribute("Finale")) == 1 then
		return Starter.Show(stock, Catalogue.Get, true)
	end
	return (Shows.Get(script:GetAttribute("Show")) or Shows.List[1]).Make(stock, Catalogue.Get)
end

local playback = Playback.New({ Shell = Shell, Racks = Racks, Work = Catalogue.Get })

-- The racks as they stand. Each is made anew only when it changed.
local line = Instance.new("Folder")
line.Name = "FiringLine"
line.Parent = workspace
local standing: { [number]: { Place: any, Part: BasePart } } = {}
local function Stand(places: { any })
	local wanted: { [number]: boolean } = {}
	for _, place in places do
		wanted[place.Id] = true
		local old = standing[place.Id]
		if old ~= nil and old.Place == place then
			continue
		end
		local kind = assert(Racks.Get(place.Rack))
		if old ~= nil and old.Place.Rack == place.Rack then
			old.Part.CFrame = Document.Foot(place) * CFrame.new(0, kind.Size.Y / 2, 0)
			old.Place = place
			continue
		elseif old ~= nil then
			old.Part:Destroy()
		end
		local part = Racks.Part(kind, Document.Foot(place))
		-- Which rack it is, for who points at it.
		part:SetAttribute("Place", place.Id)
		part.Parent = line
		standing[place.Id] = { Place = place, Part = part }
	end
	for id, old in standing do
		if not wanted[id] then
			old.Part:Destroy()
			standing[id] = nil
		end
	end
end

-- The rack each player carries. They see one of their own, and nobody the one on the grass.
local lifted: { [Player]: number } = {}
local function Lift(player: Player, id: number?)
	for number, up in { [lifted[player] or 0] = false, [id or 0] = true } do
		local rack = standing[number]
		if rack ~= nil then
			local size = rack.Part.Size.Y
			rack.Part.CFrame = Document.Foot(rack.Place) * CFrame.new(0, if up then -size - 20 else size / 2, 0)
		end
	end
	lifted[player] = id
end
Players.PlayerRemoving:Connect(function(player)
	Lift(player :: Player, nil)
end)

local remote = Instance.new("RemoteEvent")
remote.Name = "FireworksShow"
remote.Parent = ReplicatedStorage

local session: any
-- What the buttons of an editor need to know besides the show.
local function Around(): { [string]: any }
	return { CanUndo = session.CanUndo(), CanRedo = session.CanRedo(), Names = session.Names() }
end
local first = First()
session = Session.New(stock, Catalogue.Get, first, function(old, new, other)
	playback.Load(new)
	if old.Places ~= new.Places then
		Stand(new.Places)
	end
	-- Another show is sent whole, so that nobody keeps a cue of the last one selected.
	for _, change in Document.Changes(if other then nil else old, new) do
		remote:FireAllClients("Change", change)
	end
	remote:FireAllClients("Around", Around())
end)
playback.Load(first)
Stand(first.Places)
playback.Lights(tonumber(script:GetAttribute("Lights")) ~= 0)
local still = tonumber(script:GetAttribute("At"))
if still ~= nil then
	playback.Pause(still)
else
	playback.Play(0)
end

-- The shells of the show are made one in a tick, so that none is made in the middle of it.
task.spawn(function()
	for _, cue in Document.Sorted(first) do
		playback.Ready(cue.Work)
		task.wait()
	end
end)

-- --- who asks ------------------------------------------------------------------

-- Numbers of shots that are in no show, below those of cues.
local loose = 0

remote.OnServerEvent:Connect(function(sender: Player?, op: any)
	if type(op) ~= "table" or type(op.Op) ~= "string" then
		return
	end
	local kind, at = op.Op, if type(op.At) == "number" and op.At == op.At then op.At else nil
	if kind == "Hello" then
		if sender ~= nil then
			for _, change in Document.Changes(nil, session.Show) do
				remote:FireClient(sender, "Change", change)
			end
			remote:FireClient(sender, "Around", Around())
		end
	elseif kind == "Play" then
		playback.Play(at)
	elseif kind == "Pause" then
		playback.Pause(at)
	elseif kind == "Clear" then
		playback.Clear()
	elseif kind == "Lights" then
		playback.Lights(workspace:GetAttribute("FireworksLights") ~= true)
	elseif kind == "Lift" then
		if sender ~= nil then
			Lift(sender, if type(op.Place) == "number" then op.Place else nil)
		end
	elseif kind == "Fire" then
		-- One shot by hand, out of a rack of the show.
		local place: any = if type(op.Place) == "number" then Document.Place(session.Show, op.Place) else nil
		if place ~= nil and type(op.Work) == "string" and Catalogue.Get(op.Work) ~= nil then
			loose -= 1
			local lean, near = tonumber(op.Lean) or 0, tonumber(op.Near) or 0
			local steep = Document.STEEPEST
			playback.Fire(
				{ Id = loose, Time = 0, Work = op.Work, Place = place.Id, Lean = math.clamp(lean, -steep, steep), Near = math.clamp(near, -steep, steep) },
				Document.Foot(place),
				place.Rack
			)
		end
	else
		local ok, said, made = session.Do(op)
		if sender ~= nil then
			remote:FireClient(sender, "Answer", { Op = kind, Ok = ok, Said = said, Made = made, Tag = op.Tag })
		end
	end
end)

RunService.Heartbeat:Connect(playback.Step)
print("fireworks: the field is ready")
