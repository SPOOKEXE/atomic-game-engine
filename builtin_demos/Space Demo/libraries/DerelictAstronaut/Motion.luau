--!strict
-- Heavy, soft movement worked out from the time alone, so any moment can be made again.
--
-- A track is a list of steps: from second `At` on, go to `To`, near enough there after `Over`
-- seconds. Each step answers like a weight on a soft damper: it starts slowly, arrives slower still
-- and creeps to rest. Steps overlap: a new one starts while the last still settles, and the sum has
-- no corner. `Past` goes a little beyond the goal and comes back, for a mass that swings.

local Motion = {}

export type Step<Value> = { At: number, To: Value, Over: number?, Past: number? }

-- How far a step has come `u` spans after its start: 0 at the start, about 0.96 at 1.
function Motion.Come(u: number, past: number?): number
	if u <= 0 then
		return 0
	end
	local x = u * 6.6
	local come = 1 - math.exp(-x) * (1 + x + x * x / 2)
	if past then
		-- A single swing that peaks as the step arrives and dies away.
		come += past * (x / 6.5) ^ 6 * math.exp(6 - x * 6 / 6.5)
	end
	return come
end

-- A number that goes from step to step. The first step is where it stands at the start.
function Motion.Number(time: number, steps: { Step<number> }): number
	local value = steps[1].To
	for index = 2, #steps do
		local step = steps[index]
		value += (step.To - steps[index - 1].To) * Motion.Come((time - step.At) / (step.Over or 1), step.Past)
	end
	return value
end

-- The same for a vector.
function Motion.Vector(time: number, steps: { Step<Vector3> }): Vector3
	local value = steps[1].To
	for index = 2, #steps do
		local step = steps[index]
		value += (step.To - steps[index - 1].To) * Motion.Come((time - step.At) / (step.Over or 1), step.Past)
	end
	return value
end

-- The same for a place and a turn. `Bow` pushes the path sideways in the middle of a step: hands
-- travel in arcs.
export type FrameStep = { At: number, To: CFrame, Over: number?, Past: number?, Bow: Vector3? }
function Motion.Frame(time: number, steps: { FrameStep }): CFrame
	local place = steps[1].To.Position
	local turn = steps[1].To.Rotation
	for index = 2, #steps do
		local step = steps[index]
		local come = Motion.Come((time - step.At) / (step.Over or 1), step.Past)
		if come > 0 then
			place += (step.To.Position - steps[index - 1].To.Position) * come
			-- A hand turns a little before it arrives.
			local early = Motion.Come((time - step.At) / ((step.Over or 1) * 0.85))
			turn = turn:Lerp(step.To.Rotation, early)
			if step.Bow then
				place += step.Bow * (4 * math.clamp(come, 0, 1) * (1 - math.clamp(come, 0, 1)))
			end
		end
	end
	return turn + place
end

-- A slow wander between -1 and 1 that never repeats soon. `rate` is about its swings a second.
function Motion.Wander(time: number, seed: number, rate: number): number
	local t = time * rate * 2 * math.pi
	return 0.5 * math.sin(t + seed * 1.7) + 0.31 * math.sin(t * 0.618 + seed * 4.1) + 0.19 * math.sin(t * 1.732 + seed * 2.3)
end

function Motion.Wander3(time: number, seed: number, rate: number): Vector3
	return Vector3.new(
		Motion.Wander(time, seed, rate),
		Motion.Wander(time, seed + 11, rate * 0.9),
		Motion.Wander(time, seed + 23, rate * 1.1)
	)
end

-- Breath, 0 empty to 1 full: in faster than out, with a rest when empty.
function Motion.Breath(time: number, offset: number?): number
	local t = (time / 4.1 + (offset or 0)) % 1
	if t < 0.38 then
		return 0.5 - 0.5 * math.cos(t / 0.38 * math.pi)
	elseif t < 0.88 then
		return 0.5 + 0.5 * math.cos((t - 0.38) / 0.5 * math.pi)
	end
	return 0
end

return Motion
