--!strict
-- The viewer's half of Fireworks.luau. The editor itself is `libraries/FireworkDesk`; this only
-- finds it and tells it what the attributes ask for: Eye and Aim, three numbers with something
-- between them, and Lens in degrees put the camera somewhere, Still leaves the panels out and
-- Mode=Walk begins on the ground.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local function Place(name: string): Vector3?
	local numbers: { number } = {}
	for number in string.gmatch(tostring(script:GetAttribute(name) or ""), "%-?[%d.]+") do
		table.insert(numbers, tonumber(number) or 0)
	end
	return if #numbers == 3 then Vector3.new(numbers[1], numbers[2], numbers[3]) else nil
end

local libraries = ReplicatedStorage:WaitForChild("FireworksLibraries", 30)
assert(libraries ~= nil, "the server did not send the editor")
while #libraries:GetDescendants() < (tonumber(libraries:GetAttribute("Modules")) or 1) do
	task.wait()
end
local FireworkDesk = (require :: any)(libraries:WaitForChild("FireworkDesk", 30))
local eye, aim = Place("Eye"), Place("Aim")
FireworkDesk.Start({
	View = if eye ~= nil and aim ~= nil then CFrame.lookAt(eye, aim) else nil,
	Lens = tonumber(script:GetAttribute("Lens")),
	Still = script:GetAttribute("Still") ~= nil,
	Walk = script:GetAttribute("Mode") == "Walk",
})
