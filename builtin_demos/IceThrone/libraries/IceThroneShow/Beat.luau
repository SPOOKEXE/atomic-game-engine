--!strict
-- The timeline of one cast, in seconds after her clip "Cast" begins, and every curve that hangs on it. Only plain
-- functions of time: the same moment is the same picture at any frame rate, and a beat can be entered anywhere.

local Beat = {}

Beat.RISE = 3.4 -- her clip "Rise", before the first cast
Beat.HOLD = 0.95 -- all that streamed to her hands is there, and nothing moves
Beat.BURST = 1.42 -- the strongest moment
Beat.SETTLE = 4.4 -- the shards turn back
Beat.END = 7.6 -- all is as it was before

-- How far the ring of light runs, in metres, and how fast it slows.
Beat.REACH = 19
local PACE = 1.5

-- 0 before `from`, 1 after `to`, soft at both ends.
function Beat.Smooth(from: number, to: number, at: number): number
	local share = math.clamp((at - from) / (to - from), 0, 1)
	return share * share * (3 - 2 * share)
end
local smooth = Beat.Smooth

-- Fast away and slow to arrive.
function Beat.Out(from: number, to: number, at: number): number
	return 1 - (1 - math.clamp((at - from) / (to - from), 0, 1)) ^ 4
end
local out = Beat.Out

-- Goes a little past 1 and comes back, as a thing that snaps open.
function Beat.Snap(from: number, to: number, at: number): number
	local share = math.clamp((at - from) / (to - from), 0, 1) - 1
	return 1 + share * share * (2.7 * share + 1.7)
end

-- How far the shards of the court stand from her, against where they stand when she is at rest.
function Beat.Spread(at: number): number
	local drawn = 1 - 0.52 * smooth(0.1, Beat.HOLD, at)
	-- After the throw they still drift outwards, so the hang is never a still picture.
	local thrown = drawn + (1.4 - drawn) * out(Beat.BURST, Beat.BURST + 1, at) + 0.12 * smooth(Beat.BURST + 0.4, Beat.SETTLE, at)
	return thrown + (1 - thrown) * smooth(Beat.SETTLE - 0.4, Beat.END, at)
end

-- Turns of the court beyond its slow drift: most of one while it gathers, the rest while it settles. It is whole at
-- the end, so nothing jumps when the beat is over.
function Beat.Turn(at: number): number
	return 0.7 * smooth(0, Beat.HOLD + 0.1, at) + 0.05 * out(Beat.BURST, Beat.SETTLE, at) + 0.07 * smooth(Beat.BURST, Beat.SETTLE + 0.4, at) + 0.18 * smooth(Beat.SETTLE - 0.6, Beat.END, at)
end

-- How far the ring of light is from her, in metres; below nothing before it starts.
function Beat.Front(at: number): number
	local since = at - Beat.BURST
	return if since < 0 then -1 else Beat.REACH * (1 - math.exp(-PACE * since))
end

-- When the ring of light passes a place that far from her.
function Beat.Passes(far: number): number
	return Beat.BURST - math.log(1 - math.min(far / Beat.REACH, 0.98)) / PACE
end

function Beat.Ring(at: number): number
	return if at < Beat.BURST then 0 else math.exp(-1.15 * (at - Beat.BURST)) * (1 - smooth(2.6, 4, at - Beat.BURST))
end

-- The flash itself: a tenth of a second, and a tail.
function Beat.Flash(at: number): number
	local since = at - Beat.BURST
	return if since < 0 then 0 else 0.7 * math.exp(-9 * since) + 0.3 * math.exp(-1.3 * since)
end

-- The light in her hands: grows, is held, and goes out into the burst.
function Beat.Charge(at: number): number
	return smooth(0.1, Beat.HOLD, at) * (1 - smooth(Beat.BURST, Beat.BURST + 0.25, at))
end

-- How much everything that is ice glows beyond its rest.
function Beat.Glow(at: number): number
	return 0.6 * Beat.Charge(at) + 1.9 * Beat.Flash(at) + smooth(Beat.BURST, Beat.BURST + 0.1, at) * (1 - smooth(Beat.SETTLE, Beat.END, at))
end

-- The rapiers: 0 stands them up behind her, 1 is the wide fan.
Beat.FAN = 0.55
function Beat.Fan(at: number): number
	local shut = Beat.FAN * (1 - smooth(0, Beat.HOLD, at))
	local open = shut + (1 - shut) * Beat.Snap(Beat.BURST, Beat.BURST + 0.55, at)
	return if at < Beat.BURST then shut else open + (Beat.FAN - open) * smooth(Beat.SETTLE, Beat.END, at)
end

-- The circle of signs on the great medallion: it lights while she rises or gathers, flares as the ring goes over it.
function Beat.Circle(at: number, risen: number): number
	local telegraph = 0.35 * smooth(0.2, 1, risen) + 0.35 * smooth(0, Beat.HOLD, at)
	local passed = at - Beat.Passes(15.5)
	local flare = if passed < 0 then 0 else 1.6 * math.exp(-1.6 * passed)
	return telegraph * (1 - smooth(Beat.SETTLE - 0.8, Beat.SETTLE + 1.4, at)) + flare
end

return Beat
