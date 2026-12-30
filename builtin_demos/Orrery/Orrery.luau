--!strict
-- Ten spells, each a short film of its own. A mage stands in a ruined observatory on a mountain at night; the keys 1 to 9
-- and 0 cast, and a spell that has a target goes to where the mouse points.
--
-- Every player has a stage of their own: `Orrery.client.luau` makes and plays all of it on the player's screen, and the
-- server only hands out the libraries, so Studio's Run without a player shows an empty world.
--
-- | Library | What it is |
-- |---|---|
-- | `OrreryKit` | looks, shaders, light, particles and shapes that the spells are made of |
-- | `OrreryMage` | the mage: her body, poses, and what hangs from her |
-- | `OrrerySet` | the observatory and its sky |
-- | `OrreryShow` | the director, its cameras, and one module for each spell |
-- | `HoleLight` | shared with BlackHoleSimulator: light that bends round a black hole |
--
-- Run it: `client --script Orrery.luau`
--
-- Attributes of this script choose what a run shows, to look at one picture:
--
-- | Attribute | What it does |
-- |---|---|
-- | `Spell` | 1 to 10: casts this one as soon as all is there |
-- | `Hold` | stands still at this second of it |
-- | `AimX`, `AimZ` | the target, in metres from her |
-- | `Eye`, `Look`, `Lens` | a camera of your own: two places as "x y z", and degrees |

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local StarterPlayer = game:GetService("StarterPlayer")

-- Nobody walks here.
game:GetService("Players").CharacterAutoLoads = false
StarterPlayer.LoadDefaultPlayerScripts = false

-- The moon's light is blue and the sun's of the last spell is not, and a player's side may not say so itself.
local MOONLIGHT, SUNLIGHT = Color3.new(0.56, 0.70, 1), Color3.new(1, 0.62, 0.34)
local lighting = game:GetService("Lighting")
lighting.SunColor = MOONLIGHT
lighting.ShadowDistance = 140
local sun = Instance.new("RemoteEvent")
sun.Name = "OrrerySun"
sun.Parent = ReplicatedStorage
sun.OnServerEvent:Connect(function(_, warm: unknown)
	lighting.SunColor = if warm == true then SUNLIGHT else MOONLIGHT
end)

local libraries = Instance.new("Folder")
libraries.Name = "OrreryLibraries"
for _, library in script:GetChildren() do
	library.Parent = libraries
end
-- A player's side has to know when it has them all.
libraries:SetAttribute("Modules", #libraries:GetDescendants())
libraries.Parent = ReplicatedStorage

local scripts = assert(StarterPlayer:FindFirstChild("StarterPlayerScripts"), "no StarterPlayerScripts")
local companion = assert(scripts:FindFirstChild("DemoCamera"), "the demo's client script is missing")
for name, value in script:GetAttributes() do
	companion:SetAttribute(name, value)
end
