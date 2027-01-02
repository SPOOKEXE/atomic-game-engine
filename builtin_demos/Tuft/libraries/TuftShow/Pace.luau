--!strict
-- Lets long work share the time with the picture.
--
-- A set is made by loops that run for seconds, and while a script runs nothing is drawn. So the loops call
-- `Work` as they go, and when a tick has had its share the rest waits for the next one. Behind the black of
-- the beginning a share is large; while the film plays it is a few thousandths of a second.
--
-- A script cannot time itself within a tick, for its clock stands still there. So work is counted, in points
-- of a mesh, and the time from tick to tick behind the black says how many of them this machine makes in a
-- second.

local RunService = game:GetService("RunService")

local Pace = {
	-- How many meshes may go to the engine in one tick. It makes them side by side, but it takes them in and
	-- sends them to the graphics card within the frame.
	Meshes = 24,
}

-- Seconds of a tick that go to the work, behind the black and while the film plays.
local QUICK, GENTLE = 0.04, 0.004
-- A tick that was longer than this was filled by the work and says how fast it goes.
local FULL = 0.025
-- Points in a second, until it was measured: on the low side, so an unknown machine stutters less.
local rate = 250000
-- Never believed to be slower than this. Where a picture alone takes longer than a share, every tick is long however
-- little is made in it, and the rate would sink until nothing is made at all.
local SLOWEST = 100000

type Mode = "Rest" | "Quick" | "Gentle"

-- What the work may take of a tick.
local function shareOf(of: Mode): number
	return if of == "Rest" then math.huge else rate * (if of == "Quick" then QUICK else GENTLE)
end

local mode: Mode = "Rest"
local left, used, last = math.huge, 0, 0
RunService.Heartbeat:Connect(function()
	local now = os.clock()
	local gap = now - last
	last = now
	if mode == "Rest" or gap <= 0 then
		-- Nothing is loaded, or there is no clock, as in a test: no reason to wait.
		left = math.huge
	else
		if mode == "Quick" and gap > FULL and gap < 5 and used > 0 then
			rate = math.max(rate + (used / gap - rate) * 0.3, SLOWEST)
		end
		left = shareOf(mode)
	end
	used = 0
end)

-- "Quick" while nobody sees a picture, "Gentle" while the film plays, "Rest" when nothing is left to load.
function Pace.Set(to: Mode)
	mode = to
	Pace.Meshes = if to == "Gentle" then 2 else 24
	-- From this tick on, or what is left of it would have no end after a rest.
	left = if to == "Rest" then math.huge else math.min(left, shareOf(to))
end

-- Says that `points` are about to be made; a dear one, such as a height out of much noise, may count as
-- several. Waits for the next tick when this one has had its share.
function Pace.Work(points: number)
	used += points
	left -= points
	if left <= 0 and coroutine.isyieldable() then
		repeat
			task.wait()
		until left > 0
	end
end

-- Says that a module was loaded. While the film plays that is a tick's work, and behind the black many load in one.
function Pace.Module()
	Pace.Work(shareOf("Gentle"))
end

return Pace
