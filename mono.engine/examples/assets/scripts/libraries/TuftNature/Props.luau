--!strict
-- Mushrooms, lanterns and water that falls.

local Shapes = require(script.Parent.Shapes)
local Skins = require(script.Parent.Skins)

local Props = {}

local Chance = Shapes.Chance
local TAU = 2 * math.pi
local made: { [string]: Shapes.Shape } = {}

-- A shape turned round the Y axis from its outline: X is metres out, Y metres up.
local function Lathe(name: string, sides: number, outline: { Vector2 }, ruffle: number, seed: number): Shapes.Shape
	local found = made[name]
	if found then
		return found
	end
	local b = Shapes.New(#outline * (sides + 1))
	for index, place in outline do
		for step = 0, sides do
			local angle = (step % sides) / sides * TAU
			local out = place.X * (1 + ruffle * math.noise(math.cos(angle) * 1.6 + seed, index * 0.12, math.sin(angle) * 1.6))
			local way = Vector3.new(math.cos(angle), 0, math.sin(angle))
			local point = Shapes.Point(b, way * out + Vector3.yAxis * place.Y, way, step / sides * 2, index * 0.1)
			if step == sides then
				Shapes.Weld(b, point, point - sides)
			end
		end
	end
	for index = 0, #outline - 2 do
		for step = 0, sides - 1 do
			local a = index * (sides + 1) + step
			local c = a + sides + 1
			Shapes.Triangle(b, a, c, a + 1)
			Shapes.Triangle(b, a + 1, c, c + 1)
		end
	end
	local shape = Shapes.Finish(b, name, true)
	made[name] = shape
	return shape
end

export type MushroomOptions = {
	-- Metres high.
	Size: number?,
	Color: Color3?,
	-- How brightly it glows. 0 is a plain wood mushroom.
	Glow: number?,
	-- Whether it lights the rock round it. Lamps cost, so give one to a few.
	Lamp: boolean?,
}

function Props.Mushroom(seed: number, at: CFrame, parent: Instance?, options: MushroomOptions?): Model
	local wish: MushroomOptions = options or {}
	local kind = seed % 3
	local size = (wish.Size or 0.35) * (0.8 + 0.4 * Chance(seed, 1, 101))
	local colour = wish.Color or Color3.new(0.1, 0.75, 0.9)
	local glow = wish.Glow or 1
	local broad = 0.3 + 0.12 * kind
	local cap = Lathe(`Cap{kind}`, 26, {
		Vector2.new(0.03, 0.72), Vector2.new(broad * 0.55, 0.74), Vector2.new(broad * 0.95, 0.68), Vector2.new(broad * 1.03, 0.69),
		Vector2.new(broad, 0.74), Vector2.new(broad * 0.86, 0.83), Vector2.new(broad * 0.6, 0.92), Vector2.new(broad * 0.3, 0.98),
		Vector2.new(broad * 0.1, 1), Vector2.new(0.001, 1.002),
	}, 0.16, kind * 3.1)
	local stem = Lathe(`Stem{kind}`, 12, {
		Vector2.new(0.09, -0.05), Vector2.new(0.075, 0.06), Vector2.new(0.05, 0.25), Vector2.new(0.045, 0.5), Vector2.new(0.055, 0.74),
	}, 0.2, kind * 1.7)
	local model = Instance.new("Model")
	model.Name = "Mushroom"
	local frame = at * CFrame.Angles((Chance(seed, 2, 101) - 0.5) * 0.3, Chance(seed, 3, 101) * TAU, (Chance(seed, 4, 101) - 0.5) * 0.3)
	local shine = Color3.new(colour.R * glow, colour.G * glow, colour.B * glow)
	local capLook: Skins.Look = if glow > 0
		then { Skin = "Canvas", Metres = 0.6, Tint = colour:Lerp(Color3.new(0.3, 0.3, 0.3), 0.4), Glow = shine, Rough = 0.5, Relief = 0.3 }
		else { Skin = "Canvas", Metres = 1.2, Tint = wish.Color or Color3.new(0.75, 0.2, 0.1), Rough = 0.45, Relief = 0.2 }
	local stemLook: Skins.Look = {
		Skin = "Canvas",
		Metres = 0.5,
		Tint = Color3.new(0.8, 0.85, 0.85),
		Glow = Color3.new(shine.R * 0.22, shine.G * 0.22, shine.B * 0.22),
		Relief = 0.4,
	}
	local top = Shapes.Part("Cap", cap, Skins.Make(capLook), frame, model, Vector3.one * size)
	Shapes.Part("Stem", stem, Skins.Make(stemLook), frame, model, Vector3.one * size)
	if wish.Lamp and glow > 0 then
		local lamp = Instance.new("PointLight")
		lamp.Color = colour
		lamp.Brightness = 1.4 * glow
		lamp.Range = 2 + size * 6
		lamp.Shadows = false
		lamp.Parent = top
	end
	model.Parent = parent :: Instance
	return model
end

export type LanternOptions = { Size: number?, Color: Color3?, Glow: number?, Lamp: boolean?, Rope: number? }

-- A lantern of twigs and oiled cloth that hangs from `at` by its rope.
function Props.Lantern(seed: number, at: CFrame, parent: Instance?, options: LanternOptions?): Model
	local wish: LanternOptions = options or {}
	local size = wish.Size or 0.3
	local rope = wish.Rope or 0.35
	local colour = wish.Color or Color3.new(1, 0.55, 0.18)
	local glow = wish.Glow or 2.2
	local model = Instance.new("Model")
	model.Name = "Lantern"
	local body = Lathe("LanternBody", 20, {
		Vector2.new(0.001, 0.06), Vector2.new(0.2, 0.07), Vector2.new(0.36, 0.2), Vector2.new(0.42, 0.42), Vector2.new(0.36, 0.66), Vector2.new(0.22, 0.8), Vector2.new(0.001, 0.81),
	}, 0.05, 2)
	local cap = Lathe("LanternCap", 20, {
		Vector2.new(0.001, 0.72), Vector2.new(0.3, 0.7), Vector2.new(0.4, 0.68), Vector2.new(0.38, 0.75), Vector2.new(0.2, 0.92), Vector2.new(0.05, 1.02), Vector2.new(0.001, 1.03),
	}, 0.08, 4)
	local ribs = made.LanternRibs
	if ribs == nil then
		local b = Shapes.New(1000)
		for index = 0, 7 do
			local angle = index / 8 * TAU
			local way = Vector3.new(math.cos(angle), 0, math.sin(angle))
			local knots: { Shapes.Knot } = {}
			for _, place in { Vector2.new(0.2, 0.04), Vector2.new(0.38, 0.2), Vector2.new(0.445, 0.42), Vector2.new(0.38, 0.66), Vector2.new(0.24, 0.82) } do
				table.insert(knots, { At = way * place.X + Vector3.yAxis * place.Y, Radius = 0.018 })
			end
			Shapes.Tube(b, knots, { Sides = 5 })
		end
		for _, ring in { Vector2.new(0.22, 0.05), Vector2.new(0.45, 0.42) } do
			local knots: { Shapes.Knot } = {}
			for step = 0, 20 do
				local angle = step / 20 * TAU
				knots[step + 1] = { At = Vector3.new(math.cos(angle) * ring.X, ring.Y, math.sin(angle) * ring.X), Radius = 0.02 }
			end
			Shapes.Tube(b, knots, { Sides = 5 })
		end
		ribs = Shapes.Finish(b, "LanternRibs", true)
		made.LanternRibs = ribs
	end
	local cord = made.Cord
	if cord == nil then
		local b = Shapes.New(32)
		Shapes.Tube(b, { { At = Vector3.zero, Radius = 1 }, { At = Vector3.yAxis, Radius = 1 } }, { Sides = 8 })
		cord = Shapes.Finish(b, "Cord")
		made.Cord = cord
	end
	local frame = at * CFrame.new(0, -rope - size * 1.02, 0) * CFrame.Angles(0, Chance(seed, 1, 111) * TAU, 0)
	local wood = Skins.Make({ Skin = "Twigs", Metres = 0.4 })
	local lit = Shapes.Part("Cloth", body, Skins.Make({
		Skin = "Canvas",
		Metres = 0.5,
		Tint = colour,
		Glow = Color3.new(colour.R * glow, colour.G * glow, colour.B * glow),
	}), frame, model, Vector3.one * size)
	lit.CastShadow = false
	Shapes.Part("Roof", cap, wood, frame, model, Vector3.one * size)
	Shapes.Part("Ribs", ribs, wood, frame, model, Vector3.one * size)
	Shapes.Part("Rope", cord, Skins.Make({ Skin = "Rope", Metres = 0.12 }), at * CFrame.new(0, -rope, 0), model, Vector3.new(0.012, rope, 0.012))
	if wish.Lamp ~= false then
		local lamp = Instance.new("PointLight")
		lamp.Color = colour
		lamp.Brightness = 1.6
		lamp.Range = 5 + size * 6
		lamp.Shadows = false
		lamp.Parent = lit
	end
	model.Parent = parent :: Instance
	return model
end

return Props
