--!strict
-- What grows on the sea bed and `TuftNature` has no form for: tall stems with leaves in pairs, in the
-- foreground and fading behind.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Shapes = require(script.Parent.Parent.TuftNature.Shapes)

local Weeds = {}

local Chance = Shapes.Chance

-- One plant: a few stems that lean apart, long pointed leaves that hang from them.
local function Stems(seed: number, level: number): string
	local b = Shapes.New(6000)
	for stem = 1, 3 do
		local round = stem * 2.1 + seed
		local out = Vector3.new(math.cos(round), 0, math.sin(round))
		local tall = 1.5 + 1.1 * Chance(seed, stem, 1)
		local lean, curl = 0.16 + 0.16 * Chance(seed, stem, 2), 0.07 + 0.07 * Chance(seed, stem, 3)
		local phase = Chance(seed, stem, 4) * 0.5
		local function at(t: number): Vector3
			return out * (0.05 + lean * tall * t * t) + Vector3.new(math.sin(t * 6 + round) * curl * t, tall * t, math.cos(t * 5 + round) * curl * t)
		end
		local function sway(t: number): (number, number, number, number)
			return tall * t * t * 0.32, 0.01 * t, phase, 1
		end
		local knots: { Shapes.Knot } = {}
		local joints = if level == 0 then 9 else 5
		for index = 0, joints do
			knots[index + 1] = { At = at(index / joints), Radius = 0.011 * (1.15 - index / joints) }
		end
		Shapes.Tube(b, knots, {
			Sides = if level == 0 then 5 else 3,
			Colour = Vector3.new(0.07, 0.085, 0.022),
			Sway = function(along) return sway(math.min(along / tall, 1)) end,
		})
		local pairs_ = if level == 0 then 11 else 8
		for index = 1, pairs_ do
			for half = 0, 1 do
				local key = stem * 100 + index * 2 + half
				-- One leaf a little above the other, or the stem looks like a ladder.
				local t = math.min(0.08 + 0.92 * (index + half * 0.5 + 0.3 * Chance(seed, key, 8)) / (pairs_ + 0.8), 1)
				local foot = at(t)
				local turn = index * 1.45 + half * math.pi + round
				local size = (0.44 - 0.2 * t) * (0.7 + 0.55 * Chance(seed, key, 5)) * (if level == 0 then 1 else 1.2)
				local way = Vector3.new(math.cos(turn), 0.75 + 0.5 * Chance(seed, key, 9), math.sin(turn)).Unit
				local side = Vector3.new(-math.sin(turn), 0, math.cos(turn))
				local spine = {}
				local bends = if level == 0 then 4 else 2
				for bend = 0, bends do
					local s = bend / bends
					spine[bend + 1] = foot + way * size * s - Vector3.yAxis * size * 0.8 * s * s
				end
				local light = Chance(seed, key, 6)
				local dark = Vector3.new(0.06, 0.075, 0.018):Lerp(Vector3.new(0.27, 0.25, 0.055), light * (0.35 + 0.65 * t))
				Shapes.Leaf(b, spine, side, size * 0.27, dark, dark * 1.6, 0.55 + 0.3 * t, function(s)
					local bend, shake, own, tissue = sway(t)
					return bend, shake + 0.012 * s, own + key * 0.013 % 0.1, tissue
				end)
			end
		end
	end
	return Shapes.Finish(b, `SeaStems{seed}L{level}`).Id
end

local VARIANTS = 3
local folder: Folder? = nil

local function SpeciesOf(): Folder
	local found = folder
	if found ~= nil then
		return found
	end
	local home = Instance.new("Folder")
	home.Name = "TuftSeaWeeds"
	home.Parent = ReplicatedStorage
	for variant = 1, VARIANTS do
		local species = Instance.new("FoliageSpecies")
		species.Name = `TuftSeaStems{variant}`
		species.MeshId = Stems(variant, 0)
		species.Lod1MeshId, species.Lod1Distance = Stems(variant, 1), 9
		species.CullDistance = 60
		species.CastShadow = true
		species.Roughness = 0.6
		species.Translucency = 0.6
		species.WindStrength = 1
		species.WindFlutter = 0.6
		species.Parent = home
	end
	folder = home
	return home
end

export type Place = { At: Vector3, Scale: number, Turn: number? }

-- Plants stems at places in the world.
function Weeds.Plant(parent: Instance, origin: CFrame, places: { Place })
	SpeciesOf()
	local field = Instance.new("FoliageField")
	field.Name = "Stems"
	field.CFrame = origin
	field.Parent = parent
	for variant = 1, VARIANTS do
		local bytes = buffer.create(#places * 32)
		local count = 0
		for index, place in places do
			if index % VARIANTS + 1 ~= variant then
				continue
			end
			local offset = count * 32
			count += 1
			local half = (place.Turn or Chance(index, 7, 9) * 6.28) / 2
			local tint = 0.7 + 0.25 * Chance(index, 8, 9)
			buffer.writef32(bytes, offset, place.At.X)
			buffer.writef32(bytes, offset + 4, place.At.Y)
			buffer.writef32(bytes, offset + 8, place.At.Z)
			buffer.writef32(bytes, offset + 12, place.Scale)
			buffer.writei16(bytes, offset + 18, math.round(math.sin(half) * 32767))
			buffer.writei16(bytes, offset + 22, math.round(math.cos(half) * 32767))
			buffer.writeu8(bytes, offset + 24, math.round(tint * 255))
			buffer.writeu8(bytes, offset + 25, math.round(tint * 255))
			buffer.writeu8(bytes, offset + 26, math.round(tint * 235))
			buffer.writeu8(bytes, offset + 27, 255)
			buffer.writeu16(bytes, offset + 28, 65535)
			buffer.writeu16(bytes, offset + 30, math.floor(Chance(index, 9, 9) * 65535))
		end
		if count > 0 then
			local own = buffer.create(count * 32)
			buffer.copy(own, 0, bytes, 0, count * 32)
			assert(field:AddPlants(`TuftSeaStems{variant}`, own), "the sea's stems were refused")
		end
	end
end

return Weeds
