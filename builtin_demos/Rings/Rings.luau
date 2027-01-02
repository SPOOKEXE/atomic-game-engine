--!strict
-- A cyclone of 512 blocks over a well that is as deep as its own sky.
--
-- The well in the floor and the frame in the air above are two mouths of one wormhole. Look down
-- the well and you see the cyclone from above, with the well in its floor, and so on down. Glowing
-- cubes fall through the eye of the storm, in at the well and out at the frame, and never land.
-- The blocks, the floor and the pillars are lit by the burning blocks and by the cubes, with traced
-- light.
--
-- The attribute `Stage` set to false leaves out all but the blocks, for tests and for measuring
-- what moving 512 parts costs.
--
-- Written the way a Roblox script is written: `game:GetService`, `Instance.new`,
-- properties by name, `part.Parent = workspace`, and behaviour on
-- `RunService.Heartbeat`. The spin is **CFrame composition** and the orbit is
-- its closed-form point. The spin is multiplied into itself each beat; sine and
-- cosine place that spinning frame without building a throwaway orbit frame.
--
-- **The script is the simulation.** There is no `Orbit` component and no engine
-- system reading one; the engine does not know what an orbit is. What it knows
-- is `Part`, `CFrame` and `Size`, and this file does the rest.
--
-- What each property is underneath, since it is worth knowing once:
--
--     part.CFrame     -> scene::Transform.Frame      (a whole component)
--     part.Position   -> the translation of that frame, rotation kept
--     part.Size       -> scene::Bounds.HalfExtent    (doubled on the way out)
--     part.Color      -> scene::Visual.Tint
--     part.Anchored   -> scene::Simulated membership
--
-- An instance is an entity, a class is a set of components, and a property is a
-- projection of one or more of them. Nothing else exists.
--
-- **Determinism.** `deltaTime` is the world's fixed tick delta, never wall
-- time. Given identical initial script state, this motion is deterministic;
-- the scene tests cover its fixed-tick runs.

local RunService = game:GetService("RunService")

local STAGED = script:GetAttribute("Stage") ~= false

local COUNT = 512
local PER_RING = 64
local INNER_RADIUS = 3
local OUTER_RADIUS = 12

local rings = math.max(1, math.ceil(COUNT / PER_RING))
local ringStep = if rings > 1 then (OUTER_RADIUS - INNER_RADIUS) / (rings - 1) else 0

-- A deterministic value in [0, 1) from an index and a salt.
--
-- Not `math.random`: a shared generator makes the scene depend on the order
-- things were created in, and this has to be the same world every run.
local function hashed(index: number, salt: number): number
	local value = bit32.bxor(index * 0x9E3779B1, salt * 0x85EBCA77)
	value = bit32.bxor(value, bit32.rshift(value, 15))
	value = (value * 0x2545F491) % 0x100000000
	value = bit32.bxor(value, bit32.rshift(value, 13))
	return (value % 100000) / 100000
end

local function range(index: number, salt: number, low: number, high: number): number
	return low + hashed(index, salt) * (high - low)
end

-- Orbit state lives in the script, because how a part moves is the game's
-- business. The engine holds the part.
--
-- **No part on the record.** The orbiters and `parts` below are the same list
-- in the same order, and `BulkMoveTo` wants that list as a list - a handle here
-- as well would be a second copy to keep in step with it.
type Orbiter = {
	Radius: number,
	Height: number,
	Speed: number,
	Angle: number,
	Spin: CFrame,
	SpinRate: { read X: number, read Y: number, read Z: number },
}

local orbiters: { Orbiter } = {}

-- The two lists `BulkMoveTo` takes. The parts never change, so that half is
-- filled below once; the placements are overwritten in place every beat.
local parts: { Instance } = {}
local placements: { CFrame } = {}

for index = 0, COUNT - 1 do
	local ring = math.floor(index / PER_RING)
	local withinRing = index % PER_RING

	local part = Instance.new("Part")
	part.Name = "Orbiter"

	-- The whole edge, because `Size` is a full extent. The engine stores half
	-- of one and the conversion halves it, which is why a script never sees a
	-- half-extent anywhere.
	local edge = range(index, 31, 0.6, 1.4)
	part.Size = Vector3.new(edge, edge, edge)
	part.Color = Color3.fromRGB(
		range(index, 19, 40, 230),
		range(index, 23, 50, 205),
		range(index, 29, 90, 240)
	)

	-- Nothing here is simulated by physics; the script places every part every
	-- beat. Anchoring removes `scene::Simulated` while retaining `RigidBody`, so
	-- the dynamic queries never visit these parts.
	part.Anchored = true
	-- One block in eight burns, the outer ones hotter.
	if STAGED and index % 8 == 0 then
		local ember = Color3.fromRGB(255, 96, 24):Lerp(Color3.fromRGB(70, 190, 255), ring / rings)
		part.Color = Color3.new(0, 0, 0)
		part.EmissiveTint = ember
		part.EmissiveStrength = 2.2
		part.CastShadow = false
	end
	part.Parent = workspace

	parts[index + 1] = part
	placements[index + 1] = part.CFrame

	-- Keep Vector3 rounding while storing constant fields as script data.
	local spinRate = Vector3.new(
		range(index, 11, -1.2, 1.2),
		range(index, 13, -1.2, 1.2),
		range(index, 17, -1.2, 1.2)
	)

	table.insert(orbiters, {
		Radius = INNER_RADIUS + ring * ringStep,
		-- A funnel: narrow at the foot, wide at the top.
		Height = -5.5 + 11 * (ring / math.max(rings - 1, 1)) ^ 0.7 + range(index, 7, -1.4, 1.4),
		-- Outer rings turn more slowly, which reads as depth without any depth
		-- cue in the shading.
		Speed = 0.45 / (1 + ring * 0.35),
		Angle = withinRing / PER_RING * math.pi * 2,
		Spin = CFrame.new(),
		SpinRate = table.freeze({
			X = spinRate.X,
			Y = spinRate.Y,
			Z = spinRate.Z,
		}),
	})
end

-- **One `BulkMoveTo` at the end rather than a write inside the loop.** The
-- motion above stays in the script; what moved is where the result goes. A
-- per-part `CFrame =` crosses the language boundary once per orbiter, and the
-- boundary is most of what a move costs - `scene::BulkMoveTo` carries the
-- measurement.
RunService.Heartbeat:Connect(function(deltaTime: number)
	for at, orbiter in orbiters do
		orbiter.Angle += orbiter.Speed * deltaTime

		-- The part's own turn, accumulated by composition. `*=` on a CFrame is
		-- the idiom every rotation script is built out of, and it stays a unit
		-- rotation without anybody normalising anything.
		orbiter.Spin *= CFrame.Angles(
			orbiter.SpinRate.X * deltaTime,
			orbiter.SpinRate.Y * deltaTime,
			orbiter.SpinRate.Z * deltaTime
		)

		-- A yawed X-axis point is `(cos(a) * r, y, -sin(a) * r)`.
		-- Building that point directly keeps the exact orbit while avoiding one
		-- temporary CFrame and one matrix multiply per orbiter per beat. The
		-- part's local spin still composes onto the translated frame.
		local x = math.cos(orbiter.Angle) * orbiter.Radius
		local z = -math.sin(orbiter.Angle) * orbiter.Radius
		placements[at] = CFrame.new(x, orbiter.Height, z) * orbiter.Spin
	end

	workspace:BulkMoveTo(parts, placements)
end)

if STAGED then
	(require((script :: any).CycloneStage) :: any)(script)
end

print(`rings: {COUNT} parts across {rings} ring(s), animated from script`)
