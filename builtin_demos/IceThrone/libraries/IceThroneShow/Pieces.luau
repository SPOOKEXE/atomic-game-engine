--!strict
-- A fixed pool of assets that fly. Each is made once, hidden or shown, and never destroyed: a frame only writes where
-- the shown ones stand, all in one call to the engine.

local Kit = require((script.Parent :: any).Parent.IceThroneKit.Kit)

local Stone = require(script.Parent.Stone)

local Pieces = {}
Pieces.__index = Pieces

type Piece = { Part: MeshPart, Middle: Vector3, Size: Vector3, Glow: number }
export type Thing = {
	Pieces: { Piece },
	Shown: boolean,
	Scale: number, -- what the parts have now
	Glow: number, -- beyond the look's own
	At: CFrame?,
}
export type Pool = typeof(setmetatable({} :: { Folder: Folder, Metre: number, Count: number, _parts: { Instance }, _frames: { CFrame }, _used: number, _before: number }, Pieces))

-- A glow that is less than this off is left as it is.
local GLOW_STEP = 0.04

function Pieces.new(parent: Instance, scale: number): Pool
	local folder = Instance.new("Folder")
	folder.Name = "Pieces"
	folder.Parent = parent
	return setmetatable({ Folder = folder, Metre = scale, Count = 0, _parts = {}, _frames = {}, _used = 0, _before = 0 }, Pieces)
end

-- What a look of a flying thing shines with at rest, beside its own. The deep facets stay dark, or a stone goes flat.
local REST: { [string]: number } = { Frost = 0.5, Ice = 0.06 }

-- Makes one asset at `scale`, hidden. `tint` colours the light of a stone of hers.
function Pieces.Add(self: Pool, asset: string, scale: number, tint: Color3?): Thing
	local _, parts = Kit.Place(asset, CFrame.identity, self.Folder, { Scale = scale, Looks = Stone.Looks })
	local thing: Thing = { Pieces = {}, Shown = false, Scale = 1, Glow = 0, At = nil }
	for name, part in parts do
		-- Something that flies past a lamp must not swing its shadow through the room.
		part.CastShadow = false
		part.Visible = false
		local rest = REST[name]
		if rest then
			part.EmissiveStrength += rest
			if part.EmissiveStrength == rest then
				part.EmissiveTint = Color3.fromRGB(110, 200, 255)
			end
		end
		if name == "Magic" then
			Stone.Apply(part, self.Metre, tint or Color3.new(1, 1, 1))
		end
		table.insert(thing.Pieces, { Part = part, Middle = part.Position, Size = part.Size, Glow = part.EmissiveStrength })
		self.Count += 1
	end
	return thing
end

function Pieces.Hide(_self: Pool, thing: Thing)
	if thing.Shown then
		thing.Shown = false
		for _, piece in thing.Pieces do
			piece.Part.Visible = false
		end
		thing.At = nil
	end
end

-- Stands a thing somewhere this frame; one that stays costs nothing. At no size it is hidden.
function Pieces.Put(self: Pool, thing: Thing, frame: CFrame, scale: number, glow: number)
	if scale < 0.02 then
		self:Hide(thing)
		return
	end
	if not thing.Shown then
		thing.Shown = true
		for _, piece in thing.Pieces do
			piece.Part.Visible = true
		end
	end
	local resized = math.abs(scale - thing.Scale) > 0.004 or (scale == 1 and thing.Scale ~= 1)
	if resized then
		thing.Scale = scale
		for _, piece in thing.Pieces do
			piece.Part.Size = piece.Size * scale
		end
	end
	if math.abs(glow - thing.Glow) > GLOW_STEP or (glow == 0 and thing.Glow ~= 0) then
		thing.Glow = glow
		for _, piece in thing.Pieces do
			piece.Part.EmissiveStrength = piece.Glow * (1 + glow)
		end
	end
	if thing.At == frame and not resized then
		return
	end
	thing.At = frame
	local used = self._used
	for _, piece in thing.Pieces do
		used += 1
		self._parts[used] = piece.Part
		self._frames[used] = frame * CFrame.new(piece.Middle * scale)
	end
	self._used = used
end

-- Sends what `Put` gathered to the engine.
function Pieces.Move(self: Pool)
	for index = self._before, self._used + 1, -1 do
		self._parts[index] = nil :: any
		self._frames[index] = nil :: any
	end
	if self._used > 0 then
		workspace:BulkMoveTo(self._parts, self._frames)
	end
	self._before, self._used = self._used, 0
end

return Pieces
