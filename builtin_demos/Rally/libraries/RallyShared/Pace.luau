--!strict
-- Spreads the building of a part over frames, so that the loading picture goes on moving, and what is built after the start
-- over so many more that the drive does not feel it.
--
-- A script cannot see how long it has held a frame: `os.clock` is read once a tick and stands still within it. So each
-- piece of work says what it costs, as measured. Only for work that builds: a step of the drive must never wait.

local Pace = {}

-- Microseconds of our work in one frame, behind the loading picture and while the car drives. The engine takes its own part
-- of the frame on top, which is why the first is large: every frame less in the loading is that part saved. The costs that
-- callers give are as measured on the machine it was made on, and rather too high.
local LOADING, DRIVING = 70000, 3000
local room = LOADING
local spent = 0

-- For a piece of work that takes about so many microseconds: waits for the next frame if this one has no room for it.
function Pace.Spend(cost: number)
	if spent > 0 and spent + cost > room then
		spent = 0
		task.wait()
	end
	spent += cost
end

-- From here on the car drives.
function Pace.Drive()
	room = DRIVING
end

return Pace
