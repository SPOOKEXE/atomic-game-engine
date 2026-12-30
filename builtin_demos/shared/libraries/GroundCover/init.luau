--!strict
-- Soil and fallen leaves that lie over ground, rock and roots alike, so that no hard line is left where one meets the
-- other. Each is a `ProjectedDecal` whose picture repeats at its true size and thins out by its height: earth goes clod
-- by clod and leaves one by one.
--
--   local GroundCover = require((script :: any).GroundCover)
--   GroundCover.Lay("Soil", place, { Size = 3, Depth = 1.2 })
--   GroundCover.Lay("Litter", place, { Size = 4, Share = 0.6 })
--   GroundCover.Follow(workspace.Wildwood)       -- on the client: at the foot of every tree near the eye
local RunService = game:GetService("RunService")
local VegetationService = game:GetService("VegetationService")

local GroundCover = {}

export type Kind = "Soil" | "Litter"
export type Options = {
	-- Metres across, and as far as it reaches up and down from its place.
	Size: number?,
	Depth: number?,
	-- How much of it lies in the middle, 0 to 1.
	Share: number?,
	-- Which way it looks out. Up unless given.
	Up: Vector3?,
	-- Degrees it is turned.
	Turn: number?,
	Color: Color3?,
	Parent: Instance?,
}

-- Metres of one tile, its tint, where it lies among covers and the slopes it gives way between, in degrees. Earth sticks
-- to the side of a stone. Leaves slide off.
type Look = { Tile: number, Color: Color3, Order: number, From: number, To: number, Depth: number }
local KINDS: { [Kind]: Look } = {
	Soil = { Tile = 2.3, Color = Color3.new(0.52, 0.54, 0.58), Order = 1, From = 78, To = 125, Depth = 1.2 },
	Litter = { Tile = 1.5, Color = Color3.new(0.4, 0.37, 0.42), Order = 2, From = 48, To = 82, Depth = 0.9 },
}
local PATH = "demoassets/shared/image/ground/"

local function made(kind: Kind): ProjectedDecal
	local look = KINDS[kind]
	local cover = Instance.new("ProjectedDecal")
	cover.Name = kind
	local picture = PATH .. string.lower(kind)
	cover.ColorMap, cover.NormalMap, cover.RoughnessMap = `{picture}.colour.atex`, `{picture}.normal.atex`, `{picture}.surface.atex`
	cover.Color = look.Color
	cover.TileSize, cover.HeightMix = look.Tile, 1
	cover.Roughness, cover.SurfaceWeight = 1, 1
	cover.Shape = Enum.DecalShape.Ellipse
	cover.EdgeFade, cover.DepthFade = 1, 1
	cover.AngleFadeStart, cover.AngleFadeEnd = look.From, look.To
	cover.SortOrder = look.Order
	return cover
end

-- The frame of a cover: its middle at `at`, looking out along `up`.
local function frameOf(at: Vector3, up: Vector3, turn: number): CFrame
	local side = if math.abs(up.X) > 0.9 then Vector3.zAxis else Vector3.xAxis
	return CFrame.lookAlong(at, up, side) * CFrame.Angles(0, 0, math.rad(turn))
end

-- Lays one cover at a place in the world, or at one in the space of the part it is given as `Parent`.
function GroundCover.Lay(kind: Kind, at: Vector3, options: Options?): ProjectedDecal
	local given: Options = options or {}
	local cover = made(kind)
	local size = given.Size or 3
	cover.Size = Vector3.new(size, size, 2 * (given.Depth or KINDS[kind].Depth))
	cover.Transparency = 1 - math.clamp(given.Share or 1, 0, 1)
	if given.Color ~= nil then
		cover.Color = given.Color
	end
	cover.CFrame = frameOf(at, given.Up or Vector3.yAxis, given.Turn or 0)
	cover.Parent = given.Parent or workspace
	return cover
end

-- Something invisible that covers can hang on.
function GroundCover.Holder(name: string, frame: CFrame, parent: Instance): Part
	local holder = Instance.new("Part")
	holder.Name = name
	holder.Size = Vector3.one * 0.1
	holder.CFrame = frame
	holder.Anchored, holder.Transparency = true, 1
	holder.CanCollide, holder.CanTouch, holder.CanQuery, holder.CastShadow = false, false, false, false
	holder.Parent = parent
	return holder
end

-- Keeps soil and leaves at the feet of the trees that stand round the camera, `most` of the nearest within `reach`
-- metres. They thin out before they end. Call it once on the client. It returns what stops it.
function GroundCover.Follow(layer: VegetationLayer, reach: number?, most: number?): () -> ()
	local far, many = reach or 38, most or 60
	local folder = Instance.new("Folder")
	folder.Name = "Ground covers"
	folder.Parent = workspace
	local spare = {} :: { { Soil: ProjectedDecal, Litter: ProjectedDecal } }
	local held = {} :: { [string]: { Soil: ProjectedDecal, Litter: ProjectedDecal } }
	local function pair()
		local one = table.remove(spare)
		if one ~= nil then
			return one
		end
		local new = { Soil = made("Soil"), Litter = made("Litter") }
		new.Litter.AngleFadeStart, new.Litter.AngleFadeEnd = 62, 130
		new.Soil.AngleFadeStart, new.Soil.AngleFadeEnd = 72, 135
		-- Lighter than earth elsewhere, for a dark band round a pale trunk looks painted on.
		new.Soil.Color = Color3.new(0.95, 0.92, 0.88)
		-- Rain throws it up the bark as a stain, so it fades more than it breaks into clods.
		new.Soil.HeightMix = 0.3
		new.Soil.NormalWeight = 0.25
		for _, cover in { new.Soil, new.Litter } do
			cover.FadeDistance = far
			cover.DepthFade = 1
			cover.Enabled = false
			cover.Parent = folder
		end
		return new
	end
	local since = math.huge
	local step = RunService.Heartbeat:Connect(function(delta: number)
		since += delta
		local camera = workspace.CurrentCamera :: Camera?
		if since < 0.4 or camera == nil then
			return
		end
		since = 0
		local eye = camera.CFrame.Position
		local trees = {} :: { { At: Vector3, Height: number, Away: number, Key: string } }
		for _, plant in VegetationService:GetPlantsNear(eye, far, layer, { Standing = true, Ground = false } :: any) do
			if plant.Height > 4 then
				-- A place in the world stays the same until its zero moves, and then every cover is laid anew.
				local key = string.format("%.1f %.1f", plant.Position.X, plant.Position.Z)
				table.insert(trees, { At = plant.Position, Height = plant.Height, Away = (plant.Position - eye).Magnitude, Key = key })
			end
		end
		table.sort(trees, function(a: { Away: number }, b: { Away: number })
			return a.Away < b.Away
		end)
		local wanted = {} :: { [string]: boolean }
		for index = 1, math.min(#trees, many) do
			wanted[trees[index].Key] = true
		end
		for key, covers in held do
			if not wanted[key] then
				covers.Soil.Enabled, covers.Litter.Enabled = false, false
				held[key] = nil
				table.insert(spare, covers)
			end
		end
		for index = 1, math.min(#trees, many) do
			local tree = trees[index]
			if held[tree.Key] ~= nil then
				continue
			end
			local covers = pair()
			held[tree.Key] = covers
			-- No two alike, and the same whenever one comes back.
			local turn = (tree.At.X * 73.1 + tree.At.Z * 41.7) % 360
			local wide = 1 + 0.12 * tree.Height
			-- Earth that fades up the bark, and lower down some leaves that lean on it.
			covers.Soil.Size = Vector3.new(wide * 1.5, wide * 1.5, 0.8 + 0.02 * tree.Height)
			covers.Litter.Size = Vector3.new(wide * 2, wide * 2, 0.5)
			covers.Soil.CFrame = frameOf(tree.At, Vector3.yAxis, turn)
			covers.Litter.CFrame = frameOf(tree.At, Vector3.yAxis, turn + 90)
			covers.Soil.Enabled, covers.Litter.Enabled = true, true
		end
	end)
	return function()
		step:Disconnect()
		folder:Destroy()
	end
end

return GroundCover
