--!strict
-- How dark the picture is and how much of the title shows, from the clock of a shot.
--
-- The film opens out of black. In its last shot the picture goes down by a good third while the
-- title comes up, which leaves the broken ring to be seen, and then both go out, so that shot 1 follows
-- from black. `Sound` is how loud the film is, which goes out later than the picture.
export type Card = { Black: number, Title: number, Line: number, Sound: number }

local LAST = 14
-- How far down the picture goes behind the title.
local DIM = 0.38

-- Up from `from` to `to`, with no corner at either end.
local function rise(seconds: number, from: number, to: number): number
	local t = math.clamp((seconds - from) / (to - from), 0, 1)
	return t * t * (3 - 2 * t)
end

local Titles = { Title = "DERELICT", Line = "KR-209 HALCYON" }

-- @param shot The number of the shot.
-- @param seconds Seconds into it, and `length` how many it has.
function Titles.At(shot: number, seconds: number, length: number): Card
	if shot == 1 then
		local black = 1 - rise(seconds, 0, 1.2)
		return { Black = black, Title = 0, Line = 0, Sound = 1 - black }
	elseif shot ~= LAST then
		return { Black = 0, Title = 0, Line = 0, Sound = 1 }
	end
	local out = 1 - rise(seconds, length - 1.4, length - 0.3)
	return {
		Black = math.max(rise(seconds, 3.4, 6.6) * DIM, 1 - out),
		Title = rise(seconds, 4.2, 6.2) * out,
		Line = rise(seconds, 5, 6.6) * out,
		Sound = math.min(1 - rise(seconds, length - 4.6, length - 1.6) * 0.94, out),
	}
end

return Titles
