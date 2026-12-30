--!strict
-- The player's half of Orrery.luau, which is all of the demo: it waits for the libraries, puts the stage up, and hands on
-- the mouse and the keys.
--
-- 1 to 9 and 0 cast. An aimed spell goes to the ring on the floor, which follows the mouse. Space ends a film.

local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

local KEYS: { [Enum_KeyCode]: number } = {
	[Enum.KeyCode.One] = 1,
	[Enum.KeyCode.Two] = 2,
	[Enum.KeyCode.Three] = 3,
	[Enum.KeyCode.Four] = 4,
	[Enum.KeyCode.Five] = 5,
	[Enum.KeyCode.Six] = 6,
	[Enum.KeyCode.Seven] = 7,
	[Enum.KeyCode.Eight] = 8,
	[Enum.KeyCode.Nine] = 9,
	[Enum.KeyCode.Zero] = 10,
}

local libraries = assert(ReplicatedStorage:WaitForChild("OrreryLibraries", 60), "the libraries did not arrive") :: any
while #libraries:GetDescendants() < libraries:GetAttribute("Modules") do
	task.wait()
end
local Show = (require :: any)(libraries.OrreryShow)

-- An attribute of three numbers with spaces between.
local function Place(name: string): Vector3?
	local numbers: { number } = {}
	for word in string.gmatch(tostring(script:GetAttribute(name) or ""), "%-?[%d.]+") do
		table.insert(numbers, tonumber(word) or 0)
	end
	return if #numbers == 3 then Vector3.new(numbers[1], numbers[2], numbers[3]) else nil
end

local function Number(name: string): number?
	return tonumber(script:GetAttribute(name) :: any)
end

local show = Show.new({ Eye = Place("Eye"), Look = Place("Look"), Lens = Number("Lens") })
local aimX, aimZ = Number("AimX"), Number("AimZ")
if aimX and aimZ then
	show:Aim(Vector3.new(aimX, 0, aimZ))
end

UserInputService.InputBegan:Connect(function(input, taken)
	if taken then
		return
	end
	local spell = KEYS[input.KeyCode]
	if spell then
		show:Cast(spell)
	elseif input.KeyCode == Enum.KeyCode.Space then
		show:Stop()
	end
end)

-- Where the mouse points on the floor.
local function Point()
	if aimX or show:Busy() then
		return
	end
	local mouse = UserInputService:GetMouseLocation()
	local ray = workspace.CurrentCamera:ViewportPointToRay(mouse.X, mouse.Y)
	if ray.Direction.Y < -0.005 then
		show:Aim(ray.Origin + ray.Direction * (-ray.Origin.Y / ray.Direction.Y))
	end
end

-- No chat window in a film. It is made after this script has run.
local function CloseChat()
	local player = Players.LocalPlayer
	local gui = player and player:FindFirstChild("PlayerGui")
	local chat = gui and gui:FindFirstChild("Chat") :: any
	if chat and chat.Enabled then
		chat.Enabled = false
	end
end

-- A run for a picture counts ticks and not seconds, so a slow machine shows the same.
local hold, first = Number("Hold"), Number("Spell")
local ticks = 0
RunService.Heartbeat:Connect(function(passed: number)
	ticks += 1
	CloseChat()
	Point()
	if first and ticks == 30 then
		show:Cast(first)
	end
	if hold == nil then
		show:Step(math.min(passed, 0.1))
	else
		show:Step(if ticks < 30 or (ticks - 30) / 60 < hold then 1 / 60 else 0)
	end
end)
