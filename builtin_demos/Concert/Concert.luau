--!strict
-- A concert: a band on a stage plays a song of its own to some thousands of people, with moving lights and a great deal
-- of fire. It is a film with cuts that begins again when the song ends.
--
-- Everything follows the song. Beside the sound lies a song sheet, `ConcertSongs`, with its tempo, its parts, the drums and
-- the words. Lights, fire, band, crowd and cameras read that sheet and nothing else, so another sound with a sheet of its
-- own has a show of its own. README.md tells how to bring one.
--
-- Every player has a concert of their own. `Concert.client.luau` starts it on the player's screen and all of it is made
-- there. The server only hands out the libraries.
--
-- `ConcertShow` is the film: the clock, the sheet, the list of fire and the cameras. `ConcertStage` is what is built,
-- `ConcertLights` the lamps, `ConcertPyro` the fire, `ConcertBand` the people on the stage and `ConcertCrowd` those before
-- it. `ConcertKit` makes meshes and looks for all of them. A part that is not there is left out.
--
-- Run it: `client --script Concert.luau`
--
-- Keys: Left and Right go from part to part of the song, Space holds it, C changes the camera: the film, the crowd, the
-- mixing desk, the stage, or your own that W A S D Q E and the right mouse button move.
--
-- Attributes of this script choose what a run shows:
--
-- | Attribute | What it does |
-- |---|---|
-- | `Song` | the name of a song sheet of `ConcertSongs` |
-- | `Section` | the number of the part of the song to start with |
-- | `Clock` | stands still at this second of the song |
-- | `Eye` | where a camera of your own stands and looks, `x y z x y z`, with a field of view after it if you like |
-- | `Only` | the parts of the concert to make, such as `Stage Band` |
-- | `People` | how many people come |

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local StarterPlayer = game:GetService("StarterPlayer")

game:GetService("Players").CharacterAutoLoads = false
StarterPlayer.LoadDefaultPlayerScripts = false

local libraries = Instance.new("Folder")
libraries.Name = "ConcertLibraries"
for _, library in script:GetChildren() do
	if string.sub(library.Name, 1, 7) == "Concert" then
		library.Parent = libraries
	end
end
-- A part that is not there is left out, so a player's side has to know when it has them all.
libraries:SetAttribute("Modules", #libraries:GetDescendants())
libraries.Parent = ReplicatedStorage

local scripts = assert(StarterPlayer:FindFirstChild("StarterPlayerScripts"), "no StarterPlayerScripts")
local companion = assert(scripts:FindFirstChild("DemoCamera"), "the demo's client script is missing")
for name, value in script:GetAttributes() do
	companion:SetAttribute(name, value)
end
print("Concert: every player has a concert on a screen of their own, and without a player there is nothing to see")
