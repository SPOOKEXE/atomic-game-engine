--!strict
-- The client half of Space Demo.luau, which is all of the film: each player's own is made and
-- played on that player's screen, and nobody else's keys or loading touch it.
--
-- The attribute `Bars` of this script is the shape of the picture the bars leave, width
-- over height, 2.2 unless given. 0 is none. `Space Demo.luau` has the others.
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local libraries = assert(ReplicatedStorage:WaitForChild("DerelictLibraries", 60), "the film's libraries did not arrive")
-- A library that is not there is made grey, so all of them have to be here first.
local modules = libraries:GetAttribute("Modules") :: number
while #libraries:GetDescendants() < modules do
	task.wait()
end
local show = libraries:FindFirstChild("DerelictShow") :: Instance
local Film = (require :: any)(show:FindFirstChild("Film"))
Film.Run(script, libraries)
