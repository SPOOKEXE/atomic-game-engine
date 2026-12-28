--!strict
-- A short film: Tuft, a small white creature, runs, climbs, glides and swims through a wood, a valley, a
-- coast and a cave, in eighteen shots with cuts between them, and then it begins again. Nobody plays it.
--
-- Every player has a film of their own. `client/DemoCameras/Tuft.client.luau` makes and plays all of it on the
-- player's screen, from when that player joins. The server only hands out the libraries. It has no film to show,
-- so Studio's Run, where nobody plays, shows an empty world.
--
-- `TuftShow` is the film's machine: `Film` puts it together, the director has its one clock, and the light of
-- every shot and the title are here too. `TuftCritter` is Tuft, `TuftNature` the plants and rocks, and each
-- `TuftSet<Name>` a place with its shots and cameras. All are folders under this script. A set that is not
-- there is left out.
--
-- Everything is geometry, pictures and shaders made by these scripts while they load.
--
-- Run it: `client --script Tuft.luau`
--
-- Attributes of this script choose what a run shows, for all players, to look at one picture:
--
-- | Attribute | What it does |
-- |---|---|
-- | `Shot` | the number of the shot to start with |
-- | `Time` | stands still at this second of it |
-- | `MakeFirst` | true makes every set before the film starts, for a recording, where nothing may be held up |

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local StarterPlayer = game:GetService("StarterPlayer")

-- The film is the whole picture: nobody walks in it and nothing is written on it.
game:GetService("Players").CharacterAutoLoads = false
StarterPlayer.LoadDefaultPlayerScripts = false

-- Fur is finer than a pixel. This profile makes each picture from the last ones too, and its outline stays calm.
game:GetService("Lighting").RenderingProfile = "Raster Upscaled"

local libraries = Instance.new("Folder")
libraries.Name = "TuftLibraries"
for _, library in script:GetChildren() do
	if string.sub(library.Name, 1, 4) == "Tuft" then
		library.Parent = libraries
	end
end
-- A set that is not there is left out of the film, so a player's side has to know when it has them all.
libraries:SetAttribute("Modules", #libraries:GetDescendants())
libraries.Parent = ReplicatedStorage

local scripts = assert(StarterPlayer:FindFirstChild("StarterPlayerScripts"), "no StarterPlayerScripts")
local companion = assert(scripts:FindFirstChild("DemoCamera"), "the demo's client script is missing")
for name, value in script:GetAttributes() do
	companion:SetAttribute(name, value)
end
print("Tuft: every player has the film on a screen of their own, and without a player there is none")
