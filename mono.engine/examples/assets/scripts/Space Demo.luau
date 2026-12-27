--!strict
-- SPACE DEMO: a film of 78 seconds in 14 shots, made while it runs. An astronaut comes to the
-- ring station KR-209 HALCYON in the tug MOTH 6, and nobody has been there for a long time.
-- No player has a body here. It loops.
--
-- Every player has a film of their own. `client/DemoCameras/Space Demo.client.luau` makes and plays
-- all of it on the player's screen, picture by picture, from when that player joins, so the keys
-- of one change nothing for another. The server only hands out the libraries. It has no film to
-- show, so Studio's Run, where nobody plays, shows an empty world.
--
-- Features:
-- - a director that plays shots by one clock, with hard cuts between far apart sets
-- - a look for each shot: exposure, grade, bloom, depth of field, fog, shade where things touch
-- - geometry, textures and lettering made in Luau at load, and no asset from a file
--
-- Run it with `client --script "Space Demo.luau"`. On a keyboard, right and left step through
-- the shots, space stops the clock and L keeps the shot in a loop.
--
-- Attributes of this script choose what a run shows, for all players, so any frame can be made
-- again:
--
-- | Attribute | What it does |
-- |---|---|
-- | `Bars` | the shape of the picture the bars leave, width over height, 2.2 unless given; 0 is none |
-- | `Shot` | the number of the shot to start with |
-- | `Time` | stands still at this second of it |
-- | `Loop` | true plays that shot over and over |
-- | `Sheet` | seconds to stand in the middle of each shot, one after the other, for a contact sheet |
-- | `Cuts` | seconds to play to either side of each cut, leaving out the rest of the shots |
-- | `Traced` | a rendering profile for shots 4 to 13, such as `"Ray Traced Performance"`, to compare it with the raster one of the film |
-- | `Contact` | false leaves out the shade where things touch, to see and to time what it does |
-- | `Alone` | true builds only the set `Shot` is in, for a quick look or a measurement of one shot |
-- | `Lamps` | true prints at each cut how many lamps are on and how many parts throw a shadow |
-- | `StandIns` | true shows the grey sets even where a finished one is there |
--
-- Libraries, each a folder under `libraries/`: `DerelictShow` plays the film and says in
-- `Types.luau` what the others return. `DerelictSetExterior`, `DerelictSetPassage`,
-- `DerelictSetBays` and `DerelictSetBreach` are the sets, `DerelictSpace` the planet and the
-- sun, `DerelictAstronaut` the astronaut and `DerelictKit` what sets are made of. Where one
-- is missing, something grey of the same size stands in, so the film always runs.

local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local StarterPlayer = game:GetService("StarterPlayer")

-- The film has the player's view, so there is no body to walk with.
Players.CharacterAutoLoads = false

local libraries = Instance.new("Folder")
libraries.Name = "DerelictLibraries"
for _, library in script:GetChildren() do
	if string.sub(library.Name, 1, 8) == "Derelict" then
		library.Parent = libraries
	end
end
libraries:SetAttribute("Modules", #libraries:GetDescendants())
libraries.Parent = ReplicatedStorage

local scripts = assert(StarterPlayer:FindFirstChild("StarterPlayerScripts"), "no StarterPlayerScripts")
local companion = assert(scripts:FindFirstChild("DemoCamera"), "the demo's client script is missing")
for name, value in script:GetAttributes() do
	companion:SetAttribute(name, value)
end
print("Derelict: every player has the film on a screen of their own, and without a player there is none")
