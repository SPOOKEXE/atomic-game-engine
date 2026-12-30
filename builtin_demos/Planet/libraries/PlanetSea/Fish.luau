--!strict
-- Kinds of fish that the reef's library has not: those of cool seas, of lakes and rivers and of the deep, and some that the
-- planet's `Seed` makes up. Each is an outline of `Species` drawn out or pressed together, and a coat.

local ReefForms = script.Parent.Parent.ReefForms
local Paint = require(ReefForms.Paint)
local Schools = require(ReefForms.Schools)
local Species = require(ReefForms.Species)
local Hash = require(script.Parent.Grid).Hash

local Fish = {}

local c = Color3.new

type Row = {
	Name: string,
	From: string,
	-- How high and how wide it is against the one it comes from.
	High: number,
	Wide: number,
	-- What of its fins is another one's.
	Fins: { [string]: any }?,
	Coat: Paint.Coat,
}

local ROWS: { Row } = {
	-- Cool seas.
	{ Name = "Herring", From = "Silverside", High = 1.35, Wide = 1, Coat = { Back = c(0.03, 0.10, 0.13), Side = c(0.55, 0.62, 0.62), Belly = c(0.75, 0.76, 0.74), Fin = c(0.18, 0.22, 0.22), Mark = c(0, 0, 0), Pattern = "None", Many = 1, Strong = 0, Metal = 0.95 } },
	{ Name = "Mackerel", From = "Fusilier", High = 0.85, Wide = 1.05, Coat = { Back = c(0.02, 0.16, 0.15), Side = c(0.50, 0.60, 0.56), Belly = c(0.76, 0.76, 0.70), Fin = c(0.10, 0.14, 0.14), Mark = c(0.004, 0.02, 0.03), Pattern = "Waves", Many = 15, Strong = 0.9, Metal = 0.8 } },
	{ Name = "Cod", From = "Snapper", High = 0.92, Wide = 1.25, Fins = { Tail = { Half = 0.10, Fork = 0.01, Tip = 1 } }, Coat = { Back = c(0.16, 0.14, 0.06), Side = c(0.30, 0.27, 0.14), Belly = c(0.62, 0.58, 0.46), Fin = c(0.20, 0.17, 0.09), Mark = c(0.07, 0.055, 0.02), Pattern = "Spots", Many = 24, Strong = 0.7, Metal = 0.05 } },
	{ Name = "Rockfish", From = "Grouper", High = 1.05, Wide = 1.1, Coat = { Back = c(0.40, 0.09, 0.03), Side = c(0.62, 0.20, 0.06), Belly = c(0.70, 0.45, 0.30), Fin = c(0.55, 0.14, 0.04), Mark = c(0.16, 0.05, 0.02), Pattern = "Bars", Many = 6, Strong = 0.55, Metal = 0 } },
	{ Name = "Damsel", From = "Sergeant", High = 1.05, Wide = 1.1, Coat = { Back = c(0.95, 0.22, 0.01), Side = c(1.0, 0.27, 0.015), Belly = c(1.0, 0.33, 0.03), Fin = c(1.0, 0.25, 0.01), Mark = c(0, 0, 0), Pattern = "None", Many = 1, Strong = 0, Metal = 0 } },
	-- Lakes and rivers.
	{ Name = "Trout", From = "Snapper", High = 0.82, Wide = 1.05, Fins = { Tail = { Half = 0.12, Fork = 0.03, Tip = 1.1 } }, Coat = { Back = c(0.10, 0.12, 0.04), Side = c(0.42, 0.34, 0.16), Belly = c(0.72, 0.62, 0.38), Fin = c(0.34, 0.20, 0.09), Mark = c(0.03, 0.02, 0.015), Pattern = "Spots", Many = 34, Strong = 0.85, Metal = 0.25 } },
	{ Name = "Perch", From = "Snapper", High = 1.1, Wide = 1, Coat = { Back = c(0.06, 0.10, 0.025), Side = c(0.34, 0.36, 0.10), Belly = c(0.70, 0.66, 0.48), Fin = c(0.72, 0.11, 0.02), Mark = c(0.02, 0.035, 0.012), Pattern = "Bars", Many = 8, Strong = 0.85, Metal = 0.2 } },
	{ Name = "Minnow", From = "Silverside", High = 0.95, Wide = 1, Coat = { Back = c(0.12, 0.13, 0.06), Side = c(0.55, 0.55, 0.40), Belly = c(0.75, 0.73, 0.62), Fin = c(0.30, 0.28, 0.18), Mark = c(0.04, 0.04, 0.03), Pattern = "Line", Many = 1, Strong = 0.7, Metal = 0.7 } },
	{ Name = "Carp", From = "Snapper", High = 1.18, Wide = 1.3, Fins = { Back = { From = 0.36, To = 0.72, High = { { 0, 0.03 }, { 0.12, 0.10 }, { 0.5, 0.06 }, { 1, 0.04 } }, Sweep = { 0.05, 0.04 } } }, Coat = { Back = c(0.14, 0.09, 0.025), Side = c(0.42, 0.27, 0.08), Belly = c(0.64, 0.50, 0.24), Fin = c(0.34, 0.15, 0.05), Mark = c(0.1, 0.06, 0.02), Pattern = "None", Many = 1, Strong = 0, Metal = 0.3 } },
	{ Name = "Cichlid", From = "Sergeant", High = 0.9, Wide = 1.05, Coat = { Back = c(0.03, 0.13, 0.36), Side = c(0.08, 0.30, 0.62), Belly = c(0.25, 0.50, 0.66), Fin = c(0.85, 0.55, 0.05), Mark = c(0.01, 0.04, 0.16), Pattern = "Bars", Many = 8, Strong = 0.65, Metal = 0.1 } },
	{ Name = "Tetra", From = "Chromis", High = 0.75, Wide = 0.9, Coat = { Back = c(0.10, 0.12, 0.05), Side = c(0.60, 0.10, 0.04), Belly = c(0.75, 0.50, 0.40), Fin = c(0.62, 0.20, 0.10), Mark = c(0.02, 0.75, 0.95), Pattern = "Line", Many = 1, Strong = 1, Metal = 0.35 } },
	-- The deep: black, with lamps along the belly.
	{ Name = "Lanternfish", From = "Silverside", High = 1.3, Wide = 1.1, Coat = { Back = c(0.012, 0.014, 0.02), Side = c(0.05, 0.06, 0.08), Belly = c(0.03, 0.035, 0.05), Fin = c(0.04, 0.045, 0.06), Mark = c(0.25, 0.85, 1.0), Pattern = "Lights", Many = 11, Strong = 1, Metal = 0.4 } },
	{ Name = "Viperfish", From = "Fusilier", High = 0.55, Wide = 0.7, Coat = { Back = c(0.01, 0.01, 0.014), Side = c(0.03, 0.03, 0.045), Belly = c(0.02, 0.02, 0.03), Fin = c(0.05, 0.05, 0.07), Mark = c(0.55, 0.35, 1.0), Pattern = "Lights", Many = 17, Strong = 1, Metal = 0.2 } },
}

-- Outlines and patterns that the seed draws from.
local SHAPES = { "Anthias", "Chromis", "Fusilier", "Sergeant", "Butterfly", "Tang", "Snapper", "Jack" }
local PATTERNS = { "None", "Bars", "Spots", "Line", "Waves" }

-- A kind of the planet's own. `strange` 0 keeps to colours that fish have, and 1 takes any.
local function Invent(number: number, strange: number): Row
	local function luck(salt: number): number
		return Hash(number, salt, 90)
	end
	local hue = if luck(1) < strange then luck(2) else (0.02 + 0.14 * luck(2) + (if luck(3) < 0.4 then 0.45 else 0)) % 1
	local bright, deep = 0.35 + 0.5 * luck(4), 0.45 + 0.5 * luck(5)
	local side = Color3.fromHSV(hue, deep, bright)
	local other = Color3.fromHSV((hue + 0.12 + strange * 0.5 * luck(6)) % 1, 0.5 + 0.45 * luck(7), 0.3 + 0.6 * luck(8))
	return {
		Name = `Invented{number}`,
		From = SHAPES[1 + math.floor(luck(9) * #SHAPES)],
		High = 1 + (luck(10) - 0.45) * (0.4 + 0.9 * strange),
		Wide = 1 + (luck(11) - 0.4) * 0.5,
		Coat = {
			Back = side:Lerp(c(0.02, 0.03, 0.05), 0.65), Side = side, Belly = side:Lerp(c(0.75, 0.72, 0.62), 0.6), Fin = other,
			Mark = if luck(12) < 0.5 then other else side:Lerp(c(0, 0, 0), 0.85),
			Pattern = PATTERNS[1 + math.floor(luck(13) * #PATTERNS)], Many = 4 + math.floor(luck(14) * 14), Strong = 0.55 + 0.4 * luck(15), Metal = 0.5 * luck(16) ^ 2,
		},
	}
end

-- How many kinds of a planet's own there are, by turns for warm seas, cool seas and fresh water.
Fish.Invented = 9

local material: Material? = nil

-- Adds all kinds and gives what every school wears. The grid's seed has to be sown.
function Fish.Dress(strange: number): Material
	if material ~= nil then
		return material
	end
	local rows = table.clone(ROWS)
	for number = 1, Fish.Invented do
		table.insert(rows, Invent(number, strange))
	end
	local first = math.huge
	local coats: { Paint.Coat } = {}
	for _, row in rows do
		local from = Species.Kinds[row.From]
		local function drawn(curve: { { number } }, by: number): { { number } }
			local list = {}
			for index, pair in curve do
				list[index] = { pair[1], pair[2] * by }
			end
			return list
		end
		local kind: any = {
			Name = row.Name, Top = drawn(from.Top, row.High), Bottom = drawn(from.Bottom, row.High), Wide = drawn(from.Wide, row.Wide),
			Eye = { from.Eye[1], from.Eye[2] * row.High, from.Eye[3] },
		}
		for key, value in row.Fins or {} :: { [string]: any } do
			kind[key] = value
		end
		first = math.min(first, Species.Add(kind, row.From))
		table.insert(coats, row.Coat)
	end
	local dressed = Schools.Dress(true, Paint.Coats(first, coats))
	material = dressed
	return dressed
end

return Fish
