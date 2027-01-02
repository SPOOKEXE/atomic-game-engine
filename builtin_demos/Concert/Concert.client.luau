--!strict
-- The client half of Concert.luau: waits for the libraries and plays the concert on this player's screen.
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local libraries = assert(ReplicatedStorage:WaitForChild("ConcertLibraries", 60), "the libraries did not arrive")
local modules = libraries:GetAttribute("Modules") :: number
while #libraries:GetDescendants() < modules do
	task.wait()
end
local show = libraries:FindFirstChild("ConcertShow") :: Instance
local Film = (require :: any)(show:FindFirstChild("Film"))
Film.Run(libraries, script)
