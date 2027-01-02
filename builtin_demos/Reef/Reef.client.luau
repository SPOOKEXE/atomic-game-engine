--!strict
-- The client half of Reef.luau: waits for the libraries and plays the film on this player's screen.
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local libraries = assert(ReplicatedStorage:WaitForChild("ReefLibraries", 60), "the libraries did not arrive")
local modules = libraries:GetAttribute("Modules") :: number
while #libraries:GetDescendants() < modules do
	task.wait()
end
local show = libraries:FindFirstChild("ReefShow") :: Instance
local Film = (require :: any)(show:FindFirstChild("Film"))
Film.Run(libraries, script)
