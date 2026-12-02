--!strict
-- The cloth test bench, moved here from the character creator plugin's
-- `ClothLab`: five square sheets side by side, each with its four corners
-- pinned to small parts that drive it through one kind of stress and back.
--
--   compression  pushed together along X by a third: it should fold, not shrink
--   tension      pulled apart by a tenth past its size: it should barely stretch
--   bending      the top edge swung forward and down a quarter turn
--   shear        the top edge slid sideways by a third
--   torsion      the top edge turned half round, drawn in a little
--
-- A good lattice holds its size when pulled, folds when pushed, bends and
-- shears smoothly, and never folds through itself or blows up. Each sheet's
-- most-stretched link is printed every few seconds as a running check.
--
-- Run with `client --script examples/scripts/ClothLab.luau`.

local RunService = game:GetService("RunService")

local SIZE = 4
local HALF = SIZE / 2
local PERIOD = 6

-- Where corner `c` (1 is -X -Y, 2 is +X -Y, 3 is -X +Y, 4 is +X +Y) goes `f`
-- (0 to 1) of the way through each stress, in the sheet's own frame.
local STRESSES: { [string]: (number, number) -> Vector3 } = {
	compression = function(c, f)
		local x = if c % 2 == 1 then -HALF else HALF
		local y = if c <= 2 then -HALF else HALF
		return Vector3.new(x * (1 - f / 3), y, 0)
	end,
	tension = function(c, f)
		local x = if c % 2 == 1 then -HALF else HALF
		local y = if c <= 2 then -HALF else HALF
		return Vector3.new(x * (1 + f / 10), y, 0)
	end,
	bending = function(c, f)
		local x = if c % 2 == 1 then -HALF else HALF
		if c <= 2 then
			return Vector3.new(x, -HALF, 0)
		end
		local a = f * math.pi / 2
		return Vector3.new(x, -HALF + SIZE * math.cos(a), SIZE * math.sin(a))
	end,
	shear = function(c, f)
		local x = if c % 2 == 1 then -HALF else HALF
		local y = if c <= 2 then -HALF else HALF
		return Vector3.new(x + (if c > 2 then SIZE * f / 3 else 0), y, 0)
	end,
	torsion = function(c, f)
		local x = if c % 2 == 1 then -HALF else HALF
		if c <= 2 then
			return Vector3.new(x, -HALF, 0)
		end
		local a = f * math.pi
		return Vector3.new(x * math.cos(a), HALF * (1 - 0.15 * f), x * math.sin(a))
	end,
}

local ORDER = { "compression", "tension", "bending", "shear", "torsion" }
local COLOURS = {
	Color3.fromRGB(230, 120, 110),
	Color3.fromRGB(230, 200, 110),
	Color3.fromRGB(130, 210, 120),
	Color3.fromRGB(110, 170, 230),
	Color3.fromRGB(190, 130, 220),
}

type Bench = { name: string, origin: CFrame, corners: { Part }, lattice: ClothLattice }

local benches: { Bench } = {}
local group = Instance.new("ClothGroup")
group.Name = "ClothLab"
group.Gravity = Vector3.zero
group.CollideWithParts = false
group.SelfCollision = true
-- Four corner pins hold a 576-particle sheet, so it needs more solver work
-- per tick than a sheet hung along a whole edge.
group.Substeps = 12
group.Iterations = 6
group.Parent = workspace

for index, name in ORDER do
	local origin = CFrame.new((index - 3) * (SIZE + 3), SIZE, 0)
	local lattice = Instance.new("ClothLattice")
	lattice.Name = name
	lattice.CFrame = origin
	lattice.Width = SIZE
	lattice.Height = SIZE
	lattice.Columns = 24
	lattice.Rows = 24
	lattice.Elasticity = 0.02
	lattice.Rigidity = 0.15
	lattice.Color = COLOURS[index]
	lattice.Parent = group

	local corners = {}
	for c = 1, 4 do
		local handle = Instance.new("Part")
		handle.Name = `{name}Corner{c}`
		handle.Anchored = true
		handle.CanCollide = false
		handle.Size = Vector3.new(0.3, 0.3, 0.3)
		handle.CFrame = origin * CFrame.new(STRESSES[name](c, 0))
		handle.Color = Color3.fromRGB(30, 30, 30)
		handle.Parent = workspace
		table.insert(corners, handle)

		local anchor = Instance.new("ClothAnchor")
		anchor.Region = Enum.ClothAnchorRegion.Point
		anchor.Column = if c % 2 == 1 then 0 else 23
		anchor.Row = if c <= 2 then 0 else 23
		anchor.Target = handle
		anchor.Parent = lattice
	end
	table.insert(benches, { name = name, origin = origin, corners = corners, lattice = lattice })
end

-- The most a link between neighbouring particles has stretched, as a ratio
-- of the lattice's rest spacing.
local function Stretch(lattice: ClothLattice): number
	local particles = lattice:GetParticles()
	local columns, rest = 24, SIZE / 23
	local worst = 0
	for i = 1, #particles do
		local column = (i - 1) % columns
		if column < columns - 1 then
			worst = math.max(worst, (particles[i + 1] - particles[i]).Magnitude / rest)
		end
		if i + columns <= #particles then
			worst = math.max(worst, (particles[i + columns] - particles[i]).Magnitude / rest)
		end
	end
	return worst
end

local elapsed, reported = 0, 0
RunService.Heartbeat:Connect(function(dt: number)
	elapsed += dt
	-- Out through the stress and back, over and over.
	local f = 0.5 - 0.5 * math.cos(elapsed * 2 * math.pi / PERIOD)
	for _, bench in benches do
		for c, handle in bench.corners do
			handle.CFrame = bench.origin * CFrame.new(STRESSES[bench.name](c, f))
		end
	end
	if elapsed - reported > 3 then
		reported = elapsed
		for _, bench in benches do
			print(`{bench.name}: worst stretch {string.format("%.3f", Stretch(bench.lattice))}`)
		end
	end
end)
