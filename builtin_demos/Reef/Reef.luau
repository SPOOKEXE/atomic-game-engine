--!strict
-- A dive over a coral reef, in shots with cuts between them, that begins again when it ends. Nobody plays it.
--
-- Every player has a dive of their own. `Reef.client.luau` starts it on the player's screen and all of it is made
-- there. The server only hands out the libraries, so Studio's Run, where nobody plays, shows an empty world.
--
-- `ReefShow` is the film: its one clock, the shots and their cameras. `ReefBed` is the floor, `ReefCoral` what
-- grows on it, `ReefFish` the small fish and `ReefBeasts` the sharks, the turtle and the ray, `ReefWater` the sea,
-- its light and its sound. `ReefKit` makes meshes and looks for all of them. A part that is not there is left out.
--
-- The pictures on corals, rock and sand are graphs of the Image Composer in `assets/image`. All else is geometry
-- and shaders that these scripts make while they load.
--
-- Run it: `client --script Reef.luau`
--
-- Keys: Left and Right go from shot to shot, Space holds the film, L repeats one shot.
--
-- Attributes of this script choose what a run shows, to look at one picture:
--
-- | Attribute | What it does |
-- |---|---|
-- | `Shot` | the number of the shot to start with |
-- | `Time` | stands still at this second of it |
-- | `Clock` | the second of the whole film that everything stands at, with `Eye` |
-- | `Eye` | where a camera of your own stands and looks, `x y z x y z`, with a field of view after it if you like |
-- | `Only` | the parts of the reef to make, such as `Bed Coral`; the water is always there |

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local StarterPlayer = game:GetService("StarterPlayer")

game:GetService("Players").CharacterAutoLoads = false
StarterPlayer.LoadDefaultPlayerScripts = false
-- Fans, polyps and small fish are finer than a pixel. This profile makes each picture from the last ones too.
game:GetService("Lighting").RenderingProfile = Enum.RenderingProfile.RasterUpscaled

local libraries = Instance.new("Folder")
libraries.Name = "ReefLibraries"
for _, library in script:GetChildren() do
	if string.sub(library.Name, 1, 4) == "Reef" then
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
print("Reef: every player dives on a screen of their own, and without a player there is nothing to see")
