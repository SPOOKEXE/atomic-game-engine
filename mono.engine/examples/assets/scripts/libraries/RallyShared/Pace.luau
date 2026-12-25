--!strict
-- Spreads the building of a part over frames, so that the loading picture goes on moving.
--
-- A script cannot see how long it has held a frame: `os.clock` is read once a tick and stands still within it. So each
-- piece of work says what it costs, as measured. Only for work done while the demo loads: a step of the drive must never
-- wait.

local Pace = {}

-- Microseconds of our work in one frame. The engine takes its own part of the frame on top. The costs that callers give are
-- as measured on the machine it was made on, so one that is half as fast still shows some fifteen pictures a second.
local FRAME = 27000
local spent = 0

-- For a piece of work that takes about so many microseconds: waits for the next frame if this one has no room for it.
function Pace.Spend(cost: number)
	if spent > 0 and spent + cost > FRAME then
		spent = 0
		task.wait()
	end
	spent += cost
end

return Pace
