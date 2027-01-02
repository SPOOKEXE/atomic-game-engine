--!strict
-- What moment of the scene it is, and what its graphs are given then.
--
-- The server says when the scene started and how fast it runs, in four attributes that change
-- only when somebody turns `Speed`. Everything here follows from them and the server's time, so
-- every client works out the same picture by itself.
local Motion = {}

-- The view through the hole: its width in the lens's own units, and the galaxy's in the frame.
Motion.LENS_SPAN, Motion.GALAXY_WIDTH = 0.7, 0.30
-- The middle of the black hole in the frame.
Motion.HOLE_X, Motion.HOLE_Y = 0.605, 0.405
-- Seconds the planet takes to turn once.
Motion.DAY = 180
-- Seconds of the player between two places of the belt. Its two mesh images are painted on the
-- processor, one after the other, and a mesh that changed again before both were done would never
-- be shown.
Motion.BEAT = 8 / 60
-- The least time between two poses. A screen faster than 80 a second shows some twice, since each
-- pose draws the graphs again.
Motion.POSE = 0.012

export type Clock = {
	-- Server time at which the scene stood at `From`, and scene seconds a second since.
	Start: number,
	From: number,
	Rate: number,
}
-- Input values by graph and by input.
export type Values = { [string]: { [string]: number | string } }

-- The clock the server left on the scene's folder, or nil while some of it is still on its way.
function Motion.Read(scene: Instance): Clock?
	local start, from, rate = scene:GetAttribute("Start"), scene:GetAttribute("From"), scene:GetAttribute("Rate")
	if typeof(start) ~= "number" or typeof(from) ~= "number" or typeof(rate) ~= "number" then
		return nil
	end
	return { Start = start, From = from, Rate = rate }
end

-- A clock for what is shown: call it once a frame with the seconds since the last one and the
-- server's time. The server's time moves by whole ticks, of which a frame may hold none or two,
-- so this one moves by the frame and is drawn to it, at most a tenth faster or slower.
function Motion.Steady(): (passed: number, server: number) -> number
	local shown = -math.huge
	return function(passed: number, server: number): number
		shown += passed
		local off, step = server - shown, math.min(passed, 0.05)
		if math.abs(off) > 0.5 then
			shown = server
		else
			shown += math.clamp(off * 3, -0.1, 0.1) * step
		end
		return shown
	end
end

-- Seconds of the scene at the server time `now`.
function Motion.At(clock: Clock, now: number): number
	return clock.From + (now - clock.Start) * clock.Rate
end

-- The moment the belt is drawn for at `now`: that of the last beat, which is one for everybody.
function Motion.BeltAt(clock: Clock, now: number): number
	return clock.From + math.floor((now - clock.Start) / Motion.BEAT) * Motion.BEAT * clock.Rate
end

-- Every live input at the moment `time`, in a frame `aspect` times as high as it is wide.
function Motion.Parameters(time: number, aspect: number): Values
	-- The constant of z * z + c wanders along the edge of the Mandelbrot set.
	local wander = time * 0.05
	local real, imaginary = -0.75 + 0.03 * math.cos(wander), 0.19 + 0.05 * math.sin(wander * 1.3)
	-- The galaxy drifts behind the hole, where its light is drawn out into arcs and then a ring:
	-- six minutes there and back, behind the hole halfway.
	local drift = 0.5 - 0.5 * math.cos(time / 360 * math.pi * 2)
	local x, y = 0.30 + 0.62 * drift, 0.20 + 0.42 * drift
	local scale = 0.5 / (Motion.LENS_SPAN * Motion.GALAXY_WIDTH)
	return {
		-- Gas close to the hole laps the gas outside it.
		hole = { spin1 = time * 0.030 % 1, spin2 = time * 0.016 % 1, spin3 = time * 0.008 % 1 },
		world = { turn = -time / Motion.DAY % 1, storm = math.floor(time * 5) % 1000 },
		julia = {
			c = string.format("%.6f %.6f 0 0", 0.1 + real / 16, 0.1 + imaginary / 16),
			roll = time * 1.5 % 360,
		},
		lens = {
			sky_x = (0.1 + time * 0.0006) % 1,
			sky_y = 0.1,
			jet1 = -time * 0.21 % 1,
			jet2 = -time * 0.37 % 1,
			pulse = -time * 0.5 % 1,
			galaxy_x = 0.5 - (x - Motion.HOLE_X) / Motion.GALAXY_WIDTH - scale,
			galaxy_y = 0.5 - (y - Motion.HOLE_Y) * aspect / Motion.GALAXY_WIDTH - scale,
		},
		finish = { grain = math.floor(time * 24) % 997 },
	}
end

return Motion
