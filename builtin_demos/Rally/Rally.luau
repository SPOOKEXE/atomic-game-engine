--!strict
-- A rally car on a wet road of seven kilometres through a northern wood in September, yours to drive.
--
--   W S or Up Down   throttle, brake and then reverse
--   A D or Left Right   steer
--   Space   handbrake: the rear wheels lock and the tail comes round, then hold the throttle and steer against it
--   R   back to the start    C   cockpit, chase and bonnet view
--   Pad: R2 and L2 or the right stick for throttle and brake, left stick or d-pad steer, A or R1 handbrake,
--   Y back to the start, X view
--
-- Everything is made by scripts: road, plants, car, cockpit, rain. Each `Rally*` library builds one of them;
-- `RallyDrive.Show` puts them together and `RallyDrive.Driving` holds the car, its automatic box and the views.
--
-- Each player drives alone: on a server the cars of the others are not shown.
--
-- Run it:
--
--     client --script Rally.luau

-- Who drives: "player", or for pictures and tests "parked", "auto" (keeps to the right lane) or "drift".
local DRIVE = "player"
-- Metres along the road to start at. The start line below zero.
local START_AT = -1
-- "Cockpit", "Chase" or "Bonnet", or for pictures "Tour": all three in turn, some fifty frames each.
local START_VIEW = "Cockpit"

local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local StarterPlayer = game:GetService("StarterPlayer")

-- The car is the player: no character, and none of the scripts that would walk one.
Players.CharacterAutoLoads = false
StarterPlayer.LoadDefaultPlayerScripts = false

-- The road, the plants and the car are made on each screen from the same numbers, so the libraries go where a
-- client reaches them and the server has no scenery to send.
local libraries = Instance.new("Folder")
libraries.Name = "RallyLibraries"
for _, library in script:GetChildren() do
	if string.sub(library.Name, 1, 5) == "Rally" then
		library.Parent = libraries
	end
end
libraries.Parent = ReplicatedStorage

-- The light belongs to the server, so the day is made here and not on the screens.
local weather = libraries:FindFirstChild("RallyWeather")
local day = if weather ~= nil then weather:FindFirstChild("Weather") else nil
if day ~= nil then
	local Load = require :: any
	local fine, why = pcall(function()
		Load(day).Look()
	end)
	if not fine then
		warn(`Rally: the day failed: {why}`)
		-- Counted with the parts that fail on the screen.
		libraries:SetAttribute("Faults", 1)
	end
end

local scripts = assert(StarterPlayer:FindFirstChild("StarterPlayerScripts"), "no StarterPlayerScripts")
local companion = assert(scripts:FindFirstChild("DemoCamera"), "the demo's client script is missing")
companion:SetAttribute("Drive", DRIVE)
companion:SetAttribute("StartAt", START_AT)
companion:SetAttribute("StartView", START_VIEW)
