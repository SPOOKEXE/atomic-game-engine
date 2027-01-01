--!strict
-- Bellbreaker: a duel in the manner of a hand-drawn action film, 48 seconds long, all of it made by script.
--
-- Ione keeps the bells of a salt flat with a hammer as long as she is. The Kiln Warden, fourteen metres of fired clay
-- with four arms and a furnace for a head, carries the town's stolen bell behind its ribs. She wants it back.
--
-- `Bellbreaker.client.luau` builds and plays the film on each player's own screen. This half sets the light, which a
-- player's side may not do, and hands over the attributes.
--
-- Run it: `client --script Bellbreaker.luau`. Space starts the film again, and it loops.
--
-- | Attribute | What it does |
-- |---|---|
-- | `From` | starts the film at this second |
-- | `Stills` | seconds with `;` between: shows each for 20 frames, for pictures |
-- | `Eye`, `Look` | a camera of your own: two places as "x y z" |

local Lighting = game:GetService("Lighting")
local StarterPlayer = game:GetService("StarterPlayer")

-- Nobody walks here.
game:GetService("Players").CharacterAutoLoads = false
StarterPlayer.LoadDefaultPlayerScripts = false

Lighting.ClockTime = 16.6
Lighting.GeographicLatitude = 30
Lighting.Brightness = 1.15
Lighting.SunColor = Color3.new(1, 0.80, 0.62)
Lighting.Ambient = Color3.fromRGB(44, 40, 66)
Lighting.OutdoorAmbient = Color3.fromRGB(70, 64, 98)
Lighting.ShadowDistance = 160

local scripts = assert(StarterPlayer:FindFirstChild("StarterPlayerScripts"), "no StarterPlayerScripts")
local film = assert(scripts:FindFirstChild("DemoCamera"), "the film's client script is missing")
for name, value in script:GetAttributes() do
	film:SetAttribute(name, value)
end
