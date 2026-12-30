--!strict
-- What a spell is given to make its film with, and what a spell is.
--
-- A film is told in two spaces. "Mage" stands where she stands and its +Z runs to the target; "Aim" has the same turn and
-- lies at the target. Places in it are metres: +X is her left, +Y up.

local Kit = (script.Parent.Parent :: any).OrreryKit
local Fx = require(Kit.Fx)
local Shapes = require(Kit.Shapes)

export type Space = "Mage" | "Aim"

-- One camera shot, from `At` seconds until the next one begins. Pairs are where it starts and where it ends.
export type Shot = {
	At: number,
	Eye: { Vector3 },
	Look: { Vector3 },
	Lens: { number }?, -- degrees, 40 if none
	Space: Space?, -- of the eye
	LookSpace: Space?, -- of what it looks at, else that of the eye
	Roll: { number }?, -- degrees
	Shake: number?, -- of the hand that holds it, 1 as usual
	Ease: ("Linear" | "In" | "Out" | "Both")?,
	Sharp: number?, -- metres to what is in focus; none is sharp all over
	Long: number?, -- seconds the move takes, else the whole shot
	Key: { Vector3 | Color3 | number }?, -- the light on her: place in "Mage", colour, strength
}

-- At `At` seconds she is in this pose. She gets there from the last one; `Over` seconds of it are spent moving.
export type Move = { At: number, Pose: any, Over: number?, Ease: ("Linear" | "In" | "Out" | "Both" | "Snap")? }

export type Spell = {
	Name: string,
	Long: number, -- seconds
	Aimed: boolean?, -- goes to the mouse
	Shots: { Shot },
	Moves: { Move },
	-- Builds what the film needs and answers what happens on every tick, and once each at a time.
	Make: (stage: Stage) -> ((now: number, seconds: number) -> (), { { any } }?),
}

export type Stage = {
	Folder: Folder,
	Mage: any,
	Set: any,
	Frame: CFrame,
	AimFrame: CFrame,
	Aim: Vector3,
	Far: number,
	Clock: number,
	Wind: Vector3,
	Trauma: number, -- how hard the camera shakes, 0 to 1; it dies away by itself
	Flash: (colour: Color3, amount: number) -> (),
	Sound: (name: string, volume: number?, pitch: number?) -> (),
	Light: (share: number, tint: Color3?, dawn: number?) -> (),
	_shutter: number,
}

local Stage = {}

Stage.Fx = Fx
Stage.Shapes = Shapes

-- 0 before `from`, 1 after `to`, smooth between.
function Stage.Step(from: number, to: number, now: number): number
	local t = math.clamp((now - from) / (to - from), 0, 1)
	return t * t * (3 - 2 * t)
end

-- 0, up to 1 between a and b, and down again between c and d.
function Stage.Hump(a: number, b: number, c: number, d: number, now: number): number
	return Stage.Step(a, b, now) * (1 - Stage.Step(c, d, now))
end

-- What is left of a blow `since` seconds after it.
function Stage.Fall(since: number, long: number): number
	return if since < 0 then 0 else math.exp(-since / long)
end

function Stage.Ease(kind: string?, t: number): number
	if kind == "Linear" then
		return t
	elseif kind == "In" then
		return t * t * t
	elseif kind == "Out" then
		return 1 - (1 - t) ^ 3
	elseif kind == "Snap" then
		return 1 - (1 - t) ^ 5
	end
	return t * t * t * (t * (t * 6 - 15) + 10)
end

export type Sigil = { Part: BasePart, Look: Material, Radius: number }

-- A ring of writing that stands in the plane of `frame`, or lies on the floor if `flat`. `kind` is 0 to 3, see Shaders.Glyph.
function Stage.Sigil(parent: Instance, frame: CFrame, radius: number, kind: number, colour: Vector3, spin: number, flat: boolean?): Sigil
	local size = if flat then Vector3.new(radius * 2, 0.006, radius * 2) else Vector3.new(radius * 2, radius * 2, 0.006)
	local part = Shapes.Part("Block", size, frame, "Glyph", parent, true)
	local look = part.MaterialInstance :: Material
	look:SetMaterialParameter("radius", radius)
	look:SetMaterialParameter("kind", kind)
	look:SetMaterialParameter("colour", colour)
	look:SetMaterialParameter("spin", spin)
	look:SetMaterialParameter("draw", 0)
	part.Transparency = 1
	return { Part = part, Look = look, Radius = radius }
end

-- How much of it is written, how much of it is left, how bright it is, and its size as a share of its own.
function Stage.Write(sigil: Sigil, draw: number, left: number, power: number, size: number?)
	local part, look = sigil.Part, sigil.Look
	part.Transparency = if draw <= 0 or left <= 0.001 then 1 else 0.02
	look:SetMaterialParameter("draw", math.clamp(draw, 0, 1))
	look:SetMaterialParameter("fade", left)
	look:SetMaterialParameter("power", power)
	if size then
		local radius = sigil.Radius * size
		look:SetMaterialParameter("radius", radius)
		local flat = part.Size.Y < 0.01
		part.Size = if flat then Vector3.new(radius * 2, 0.006, radius * 2) else Vector3.new(radius * 2, radius * 2, 0.006)
	end
end

-- Numbers of a look, all at once.
function Stage.Tune(part: BasePart, values: { [string]: number | Vector3 })
	local look = part.MaterialInstance :: Material
	for key, value in values do
		look:SetMaterialParameter(key, value)
	end
end

-- A place on a bow from `a` to `c` that is pulled to `b`.
function Stage.Bow(a: Vector3, b: Vector3, c: Vector3, t: number): Vector3
	return a:Lerp(b, t):Lerp(b:Lerp(c, t), t)
end

return Stage
