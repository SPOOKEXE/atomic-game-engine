--!strict
-- An endless natural landscape, one vertex a stud, built as `EditableMesh`
-- geometry with a painted `EditableImage` per chunk, with somebody standing on it.
--
-- The ground is a pure function of a world coordinate (`Sample`), so chunks are
-- built ahead of whoever is walking and dropped behind them, and the only bound
-- is `VIEW`, which is a rendering budget rather than a world.
--
-- ## What to look at
--
--   * **The coasts and ranges curve.** Every layer reads a domain-warped
--     coordinate, so shorelines and ridgelines do not follow the noise lattice.
--   * **Mountain ranges rise out of high ground.** A ridged multifractal is
--     masked by the continental field, so peaks stand inland and the lowlands
--     stay rolling instead of uniformly rough.
--   * **Rivers.** A warped zero-crossing band is carved below the water line in
--     the lowlands and fades out as it climbs into the mountains.
--   * **Materials.** Sand, wet shallows, dry and lush grass, forest floor,
--     alpine meadow, scree, layered rock and snow are blended per stud from
--     height, slope, curvature and a moisture field, and painted into one
--     texture per chunk: one draw run a chunk, no banding at triangle edges.
--   * **The seams.** Two chunks that meet compute the same height, normal and
--     texel for the column they share, because they call the same pure function
--     with the same coordinate, and it answers in steps that lose nothing to rounding. A
--     visible crack means `Sample` stopped being pure or exact.
--
-- ## Run it
--
--     client --script Terrain.luau --stats
--
-- Walking it needs a host that solves - the studio's Play, or `just host
-- --game` - because a client registers the character systems and not the
-- physics pipeline. Through the client the camera flies the same landscape.

local Lighting = game:GetService("Lighting")
-- Content a script makes reaches a client only from a place that is sent to it.
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local fog = Instance.new("FogEffect")
fog.Name = "Terrain Fog"
fog.Enabled = true
fog.Parent = Lighting
local RunService = game:GetService("RunService")

-- --- the noise ---------------------------------------------------------------
--
-- Every layer is built on the native `math.noise`, which is several times
-- cheaper per sample than gradient noise hashed in Luau. Its lattice repeats
-- every 256 units, so each layer sits at its own seeded offset and each octave
-- is rotated and scaled off the lattice axes; the shortest repeat left is far
-- outside the view.

local noise = math.noise
local abs = math.abs
local exp = math.exp
local clamp = math.clamp

local SEED = 20260820

-- One layer's place inside the noise lattice. Fractional, because the lattice
-- returns exactly zero on integer points.
type Layer = { X: number, Y: number, Z: number }

local function LayerOf(salt: number): Layer
	local function Coordinate(axis: number): number
		local mixed = (SEED * (salt * 37 + axis * 101) + salt * 7919 + axis * 104729) % 65521
		return mixed % 200 + (mixed % 997) / 997 + 20
	end
	return { X = Coordinate(1), Y = Coordinate(2), Z = Coordinate(3) }
end

local WARP_X = LayerOf(1)
local WARP_Z = LayerOf(2)
local CONTINENT = LayerOf(3)
local RIDGES = LayerOf(4)
local HILLS = LayerOf(5)
local DETAIL = LayerOf(6)
local RIVERS = LayerOf(7)
local MOISTURE = LayerOf(8)
local SPECKLE = LayerOf(9)

-- `math.noise` rarely leaves +-0.55; this brings a sum of octaves to about +-1.
local NOISE_GAIN = 1.9

-- Fractal Brownian motion, roughly in [-1, 1]. Each octave is rotated by about
-- 37 degrees and doubled in frequency, so no two octaves share lattice axes.
local function Fbm(x: number, z: number, layer: Layer, octaves: number): number
	local total = 0
	local amplitude = 0.5
	local y = layer.Y
	x += layer.X
	z += layer.Z
	for _ = 1, octaves do
		total += noise(x, y, z) * amplitude
		x, z = (0.8 * x - 0.6 * z) * 2.02, (0.6 * x + 0.8 * z) * 2.02
		y += 17.31
		amplitude *= 0.5
	end
	return total * NOISE_GAIN
end

-- Ridged multifractal in [0, 1]. Folding the noise at zero makes a crease,
-- which is a ridge; the fold is a smooth absolute value, so a crest is sharp
-- without being a seam in the shading. Each octave is weighted by the one above
-- it, so detail gathers on ridges that already exist and valleys stay smooth.
-- How rounded a ridge crest is; zero would be a knife edge.
local RIDGE_SOFTNESS = 0.003

local function Ridged(x: number, z: number, layer: Layer, octaves: number): number
	local total = 0
	local amplitude = 0.5
	local weight = 1
	local y = layer.Y
	x += layer.X
	z += layer.Z
	for _ = 1, octaves do
		local value = noise(x, y, z) * NOISE_GAIN
		local signal = 1 - math.sqrt(value * value + RIDGE_SOFTNESS)
		signal = signal * signal * weight
		weight = clamp(signal * 1.6, 0, 1)
		total += signal * amplitude
		x, z = (0.8 * x - 0.6 * z) * 2.07, (0.6 * x + 0.8 * z) * 2.07
		y += 23.7
		amplitude *= 0.5
	end
	return total
end

local function SmoothStep(edge0: number, edge1: number, value: number): number
	local t = clamp((value - edge0) / (edge1 - edge0), 0, 1)
	return t * t * (3 - 2 * t)
end

-- --- the field ---------------------------------------------------------------

-- The water line. Heights are in studs above it.
local SEA_LEVEL = 0

-- Horizontal feature sizes, as one over the wavelength in studs.
local WARP_SCALE = 1 / 380
local CONTINENT_SCALE = 1 / 760
local RIDGE_SCALE = 1 / 400
local HILL_SCALE = 1 / 150
local DETAIL_SCALE = 1 / 19
local RIVER_SCALE = 1 / 560
local MOISTURE_SCALE = 1 / 260
local SPECKLE_SCALE = 1 / 6

-- Vertical sizes, in studs.
local WARP_REACH = 70
local LOWLAND_RELIEF = 26
local HILL_RELIEF = 9
local MOUNTAIN_RELIEF = 140
local DETAIL_RELIEF = 1.1

-- Spacing of the coarse lattice, in studs. The slow fields (warp, continent,
-- river, moisture) have wavelengths of hundreds of studs, so they are
-- evaluated only on world multiples of this and interpolated between: about
-- half the noise calls of a sample, for a difference nobody can see.
local LATTICE = 4

-- The slow fields over a rectangle of lattice corners, `Width` wide, whose
-- first corner is lattice cell `(MinX, MinZ)`. Corners sit on global multiples
-- of `LATTICE`, so two lattices that share a corner hold the same values there.
type Lattice = {
	MinX: number,
	MinZ: number,
	Width: number,
	WarpX: { number },
	WarpZ: { number },
	Continent: { number },
	River: { number },
	Moisture: { number },
}

-- Evaluates the slow fields for every lattice corner needed to sample world
-- columns in `[x0, x1] x [z0, z1]`.
local function LatticeOver(x0: number, z0: number, x1: number, z1: number): Lattice
	local minX = math.floor(x0 / LATTICE)
	local minZ = math.floor(z0 / LATTICE)
	local maxX = math.floor(x1 / LATTICE) + 1
	local maxZ = math.floor(z1 / LATTICE) + 1
	local width = maxX - minX + 1
	local size = width * (maxZ - minZ + 1)
	local lattice: Lattice = {
		MinX = minX,
		MinZ = minZ,
		Width = width,
		WarpX = table.create(size, 0),
		WarpZ = table.create(size, 0),
		Continent = table.create(size, 0),
		River = table.create(size, 0),
		Moisture = table.create(size, 0),
	}
	local index = 1
	for iz = minZ, maxZ do
		for ix = minX, maxX do
			local x = ix * LATTICE
			local z = iz * LATTICE
			local warpX = Fbm(x * WARP_SCALE, z * WARP_SCALE, WARP_X, 2) * WARP_REACH
			local warpZ = Fbm(x * WARP_SCALE, z * WARP_SCALE, WARP_Z, 2) * WARP_REACH
			local wx = x + warpX
			local wz = z + warpZ
			lattice.WarpX[index] = warpX
			lattice.WarpZ[index] = warpZ
			lattice.Continent[index] = Fbm(wx * CONTINENT_SCALE, wz * CONTINENT_SCALE, CONTINENT, 3)
			lattice.River[index] = noise(wx * RIVER_SCALE + RIVERS.X, RIVERS.Y, wz * RIVER_SCALE + RIVERS.Z) * NOISE_GAIN
			lattice.Moisture[index] = Fbm(x * MOISTURE_SCALE, z * MOISTURE_SCALE, MOISTURE, 2)
			index += 1
		end
	end
	return lattice
end

-- Bilinear blend of one lattice field around corner `index`.
local function Blend(field: { number }, index: number, width: number, tx: number, tz: number): number
	local top = field[index] + (field[index + 1] - field[index]) * tx
	local bottom = field[index + width] + (field[index + width + 1] - field[index + width]) * tx
	return top + (bottom - top) * tz
end

-- Heights are whole steps of 1/256 of a stud. A chunk's vertices count from the middle of its own
-- box, and the renderer adds that middle again. In whole steps both sums are exact, so two chunks
-- put a vertex they share in one place, and the water does not shine through between them.
local HEIGHT_STEPS = 256

-- The ground at one world column: its height, how mountainous the place is in
-- [0, 1], and its moisture. Pure: the same coordinate always gives the same
-- answer from any lattice that covers it, which is what makes chunk seams and
-- replays agree.
--
-- The stack, in order:
--   1. warp the coordinate;
--   2. a continental field decides sea, lowland and highland;
--   3. rolling hills everywhere, stronger on land;
--   4. ridged mountains, masked by the highland weight;
--   5. rivers carved to below the water line, fading into the mountains;
--   6. a shore shelf that flattens the few studs around the water line;
--   7. fine detail, rougher in the mountains than on the plains.
local function Sample(lattice: Lattice, x: number, z: number): (number, number, number)
	local fx = x / LATTICE
	local fz = z / LATTICE
	local ix = math.floor(fx)
	local iz = math.floor(fz)
	local tx = fx - ix
	local tz = fz - iz
	local width = lattice.Width
	local corner = (iz - lattice.MinZ) * width + (ix - lattice.MinX) + 1

	local wx = x + Blend(lattice.WarpX, corner, width, tx, tz)
	local wz = z + Blend(lattice.WarpZ, corner, width, tx, tz)
	local continent = Blend(lattice.Continent, corner, width, tx, tz)
	local river = abs(Blend(lattice.River, corner, width, tx, tz))
	local moisture = Blend(lattice.Moisture, corner, width, tx, tz)

	local land = SmoothStep(-0.35, 0.15, continent)
	local mountain = SmoothStep(-0.2, 0.3, continent)

	local height = continent * LOWLAND_RELIEF + 4
	height += Fbm(wx * HILL_SCALE, wz * HILL_SCALE, HILLS, 2) * HILL_RELIEF * (0.35 + 0.65 * land)

	if mountain > 0 then
		local ridge = Ridged(wx * RIDGE_SCALE, wz * RIDGE_SCALE, RIDGES, 5)
		height += mountain * mountain * ridge * ridge * MOUNTAIN_RELIEF
	end

	local carve = land * (1 - mountain) * (1 - mountain)
	if carve > 0 and river < 0.3 then
		-- A broad valley pulls the ground toward the water, then a narrow
		-- channel cuts below it so the sea fills the riverbed.
		local valley = 1 - SmoothStep(0.04, 0.3, river)
		height -= valley * math.max(height - SEA_LEVEL, 0) * 0.55 * carve
		local channel = 1 - SmoothStep(0.025, 0.07, river)
		height += (SEA_LEVEL - 2.4 - height) * channel * carve
	end

	local shore = height - SEA_LEVEL
	height = SEA_LEVEL + shore * (1 - 0.55 * exp(-shore * shore / 6))

	height += Fbm(x * DETAIL_SCALE, z * DETAIL_SCALE, DETAIL, 2) * DETAIL_RELIEF * (0.25 + 2.75 * mountain)
	return math.round(height * HEIGHT_STEPS) / HEIGHT_STEPS, mountain, moisture
end

-- The height alone, for the spawn search and the flight path. Builds the one
-- lattice cell around the column, so it agrees exactly with the chunks.
local function HeightAt(x: number, z: number): number
	return (Sample(LatticeOver(x, z, x, z), x, z))
end

-- --- one chunk's samples -------------------------------------------------------
--
-- How the field is cut into meshes. A chunk is a rendering decision and not a
-- terrain one: the field is continuous whatever this is set to.
local CHUNK = 64

-- How many sample rows the streaming producer fills per tick. Fixed work rather
-- than a wall-clock budget, so a recorded run resumes at the same points on
-- every machine. `EditableMesh:SetGeometry` is the one yield, used to commit
-- the finished mesh.
local SAMPLE_ROWS_PER_TICK = 24

-- How far the built world reaches, in chunks each way from the subject. A chunk
-- is dropped once it is further than `KEEP`, one ring further out, so walking
-- back and forth across a boundary does not rebuild the same chunk.
local VIEW = 3
local KEEP = VIEW + 1

-- A chunk samples its own `CHUNK + 1` columns plus a three-stud skirt: the
-- painted slope and curvature are needed one stud outside the chunk (the detail
-- texture reaches that far), the slope is smoothed over its neighbours, and
-- each raw slope reads one stud further. The skirt agrees with the next chunk
-- because `Sample` is pure.
local SKIRT = 3
local SPAN = CHUNK + 1 + SKIRT * 2

-- Everything one chunk keeps per sample: the height, mountain weight and
-- moisture from `Sample` and the speckle the painter reads, plus the lattice
-- the samples are interpolated from.
type Block = {
	Lattice: Lattice,
	Height: { number },
	Mountain: { number },
	Moisture: { number },
	Speckle: { number },
}

-- An empty block for the chunk whose first corner is `(baseX, baseZ)`, with
-- its lattice already evaluated.
local function NewBlock(baseX: number, baseZ: number): Block
	local size = SPAN * SPAN
	local first = -SKIRT
	local last = SPAN - 1 - SKIRT
	return {
		Lattice = LatticeOver(baseX + first, baseZ + first, baseX + last, baseZ + last),
		Height = table.create(size, 0),
		Mountain = table.create(size, 0),
		Moisture = table.create(size, 0),
		Speckle = table.create(size, 0),
	}
end

-- Fills sample rows `[first, past)` of a block whose first corner is at
-- `(baseX, baseZ)`.
local function SampleRows(block: Block, baseX: number, baseZ: number, first: number, past: number)
	local lattice = block.Lattice
	local heights = block.Height
	local mountains = block.Mountain
	local moistures = block.Moisture
	local speckles = block.Speckle
	for row = first, past - 1 do
		local z = baseZ + row - SKIRT
		local offset = row * SPAN
		for column = 0, SPAN - 1 do
			local x = baseX + column - SKIRT
			local index = offset + column + 1
			heights[index], mountains[index], moistures[index] = Sample(lattice, x, z)
			speckles[index] = noise(x * SPECKLE_SCALE + SPECKLE.X, SPECKLE.Y, z * SPECKLE_SCALE + SPECKLE.Z)
				* NOISE_GAIN
		end
	end
end

local function SampleBlock(baseX: number, baseZ: number): Block
	local block = NewBlock(baseX, baseZ)
	SampleRows(block, baseX, baseZ, 0, SPAN)
	return block
end

-- A block index in chunk-local coordinates, where `(0, 0)` is the chunk's own
-- first corner and `-1` and `CHUNK + 1` are the skirt.
local function IndexOf(gx: number, gz: number): number
	return (gz + SKIRT) * SPAN + (gx + SKIRT) + 1
end

-- --- the materials -------------------------------------------------------------
--
-- Colours as 0-255 sRGB triples. `Paint` blends them per sample; the result is
-- written into the chunk's texture rather than its vertices, so a blend stays a
-- blend instead of being quantised into one draw run per distinct colour.
type Rgb = { number }

local DEEP_BED: Rgb = { 34, 54, 62 }
local WET_SAND: Rgb = { 146, 134, 98 }
local SAND: Rgb = { 206, 190, 142 }
local GRASS_DRY: Rgb = { 136, 134, 74 }
local GRASS_LUSH: Rgb = { 80, 106, 50 }
local FOREST: Rgb = { 50, 80, 38 }
local ALPINE: Rgb = { 104, 110, 78 }
local SCREE: Rgb = { 118, 108, 90 }
local ROCK_LIGHT: Rgb = { 128, 122, 114 }
local ROCK_DARK: Rgb = { 108, 103, 97 }
local SNOW: Rgb = { 238, 242, 248 }

-- Bands, in studs above the water line, before the speckle jitters them.
local BEACH_TOP = 1.8
local FOREST_TOP = 34
local ALPINE_LINE = 40
local SNOW_LINE = 64

-- Slope thresholds, as rise per stud: about 27, 35 and 45 degrees.
local TURF_SLOPE = 0.5
local SCREE_SLOPE = 0.7
local ROCK_SLOPE = 1.0

-- `(r, g, b)` moved toward `colour` by `weight` in [0, 1].
local function Mix(r: number, g: number, b: number, colour: Rgb, weight: number): (number, number, number)
	if weight <= 0 then
		return r, g, b
	end
	return r + (colour[1] - r) * weight, g + (colour[2] - g) * weight, b + (colour[3] - b) * weight
end

-- The colour of one sample, from its height, mountain weight, slope,
-- curvature and the two material fields. Height picks the band, slope
-- overrides it (nothing grows or settles on a cliff), and curvature darkens
-- hollows and lifts crests as a cheap stand-in for occlusion. `fine` is the
-- detail texture's sub-stud noise (zero in a base texture): it breaks every
-- material edge into an irregular line and grains the surface.
local function Paint(
	height: number,
	mountain: number,
	slope: number,
	curvature: number,
	moisture: number,
	speckle: number,
	fine: number
): (number, number, number)
	local r, g, b

	if height < SEA_LEVEL + 0.4 then
		local depth = clamp((SEA_LEVEL + 0.4 - height) / 10, 0, 1)
		r = WET_SAND[1] + (DEEP_BED[1] - WET_SAND[1]) * depth
		g = WET_SAND[2] + (DEEP_BED[2] - WET_SAND[2]) * depth
		b = WET_SAND[3] + (DEEP_BED[3] - WET_SAND[3]) * depth
	else
		local above = height - SEA_LEVEL

		local lush = SmoothStep(-0.5, 0.5, moisture + fine * 0.15)
		r = GRASS_DRY[1] + (GRASS_LUSH[1] - GRASS_DRY[1]) * lush
		g = GRASS_DRY[2] + (GRASS_LUSH[2] - GRASS_DRY[2]) * lush
		b = GRASS_DRY[3] + (GRASS_LUSH[3] - GRASS_DRY[3]) * lush

		local forest = SmoothStep(0.15, 0.55, moisture + speckle * 0.08 + fine * 0.06)
			* (1 - SmoothStep(FOREST_TOP - 6, FOREST_TOP, above))
		r, g, b = Mix(r, g, b, FOREST, forest)
		r, g, b = Mix(r, g, b, ALPINE, SmoothStep(ALPINE_LINE - 8, ALPINE_LINE + 6, above + speckle * 5 + fine * 1.5))
		-- Beaches gather on dry, gentle shores; wet ground grows to the water.
		local beach = (1 - SmoothStep(BEACH_TOP - 1, BEACH_TOP, above + speckle * 0.6 + fine * 0.4))
			* (1 - SmoothStep(0.3, 0.6, slope))
			* (1 - SmoothStep(-0.1, 0.4, moisture - speckle * 0.3))
		r, g, b = Mix(r, g, b, SAND, beach)
		-- Turf holds on lowland hillsides; scree shows on slopes in the
		-- mountains, and only on the steepest banks below them.
		local bare = slope + speckle * 0.06 + fine * 0.08 - 0.25 * (1 - mountain)
		r, g, b = Mix(r, g, b, SCREE, SmoothStep(TURF_SLOPE, SCREE_SLOPE, bare))

		-- Strata: rock alternates light and dark with height, bent by the
		-- moisture field so the layers are not perfect contour lines. They fade
		-- on the steepest faces, where a band would be narrower than a texel.
		local strata = 1 - SmoothStep(1.8, 3.2, slope)
		local layer = 0.5 + 0.5 * strata * math.sin(above * 0.45 + moisture * 4 + speckle * 0.6)
		local rock = SmoothStep(SCREE_SLOPE, ROCK_SLOPE, slope + speckle * 0.08 + fine * 0.1)
		if rock > 0 then
			r += (ROCK_DARK[1] + (ROCK_LIGHT[1] - ROCK_DARK[1]) * layer - r) * rock
			g += (ROCK_DARK[2] + (ROCK_LIGHT[2] - ROCK_DARK[2]) * layer - g) * rock
			b += (ROCK_DARK[3] + (ROCK_LIGHT[3] - ROCK_DARK[3]) * layer - b) * rock
		end

		-- Snow lies below a line jittered at every scale and slides off steep
		-- ground over a wide slope range, so its edge is ragged rather than a
		-- contour or a slope threshold traced along the sample grid.
		local snowLine = SNOW_LINE + speckle * 4 + fine * 1.5 - moisture * 6
		local settles = 1 - SmoothStep(0.6, 1.35, slope + speckle * 0.1 + fine * 0.12)
		r, g, b = Mix(r, g, b, SNOW, SmoothStep(snowLine - 5, snowLine + 5, above) * settles)
	end

	local shade = clamp(1 - curvature * 0.06, 0.75, 1.1) * (1 + speckle * 0.05 + fine * 0.05)
	return r * shade, g * shade, b * shade
end

-- --- the meshes ----------------------------------------------------------------

local built = 0
local dropped = 0
local triangles = 0

-- What is on screen, by chunk coordinate, so eviction is a lookup and a
-- `Destroy` rather than a walk of `Workspace`. The mesh and the image have no
-- parent (a `MeshPart` names them by content id), so they are held here and
-- destroyed with the part; otherwise every chunk ever built would leak both.
-- `Base` keeps the base texture's pixels, so dropping a detail texture is a
-- copy rather than a repaint; `Detailed` says which one the image holds.
type Chunk = { Part: Instance, Mesh: Instance, Image: EditableImage, Base: buffer, Detailed: boolean }

local chunks: { [string]: Chunk } = {}

-- Chunks whose mesh was built this frame and whose collision shape is baked at
-- the start of the next tick. See `BuildSampledChunk`.
type Settling = { Part: Instance, Geometry: string }

local settling: { Settling } = {}

-- Turns on the collision of every chunk built before this frame. The bake runs
-- in `PreSimulation` and chunks are built from `Heartbeat`, so the shape exists
-- by the time this runs again. A destroyed chunk is skipped.
local function Settle()
	if #settling == 0 then
		return
	end

	for _, waiting in settling do
		local part = waiting.Part :: any
		if part.Parent ~= nil then
			part.CollisionShape = Enum.ShapeKind.Mesh
			part.CollisionGeometry = waiting.Geometry
			part.CanCollide = true
		end
	end
	table.clear(settling)
end

local function KeyOf(cx: number, cz: number): string
	return `{cx},{cz}`
end

-- One texel per vertex, so a chunk's texel centres land exactly on its vertices
-- and the edge texels match the chunk next door.
local TEXELS = CHUNK + 1

-- Detail textures: the chunks within `NEAR` of the subject are repainted at
-- `DETAIL_DENSITY` texels a stud, with a fine noise breaking every material
-- edge. A detail texture is `DETAIL_DENSITY` times as wide as the base one and
-- is read through the same UVs, so its texel `k` sits at stud
-- `k / DETAIL_DENSITY - (DETAIL_DENSITY - 1) / (2 * DETAIL_DENSITY)`: one
-- world lattice of quarter studs shared by every chunk, which is what lets two
-- detailed neighbours agree texel for texel along their seam. A chunk keeps its
-- detail until it is further than `NEAR_KEEP`, so a subject crossing a chunk
-- boundary back and forth does not repaint the same chunk.
local DETAIL_DENSITY = 4
local DETAIL_TEXELS = TEXELS * DETAIL_DENSITY
local DETAIL_OFFSET = (DETAIL_DENSITY - 1) / (2 * DETAIL_DENSITY)
local NEAR = 1
local NEAR_KEEP = NEAR + 1

-- Detail texel rows painted per tick: fixed work, like `SAMPLE_ROWS_PER_TICK`.
local DETAIL_ROWS_PER_TICK = 10

-- The fine noise behind the detail texture, and how far into a chunk it fades
-- in from the chunk grid lines, in studs. The fade is a function of the world
-- position, so both sides of a seam fade alike, and a detailed chunk's edge
-- matches a neighbour that has only its base texture.
local FINE = LayerOf(10)
local FINE_SCALE = 1 / 1.3
local FINE_FADE = 1.5

-- Slope and curvature at every stud from `-1` to `CHUNK + 1`, in rows of
-- `SURFACE_SPAN`. `SurfaceIndex(gx, gz)` is where stud `(gx, gz)` sits.
local SURFACE_SPAN = CHUNK + 3

local function SurfaceIndex(gx: number, gz: number): number
	return (gz + 1) * SURFACE_SPAN + gx + 2
end

type Surface = { Slope: { number }, Curvature: { number } }

-- Slope (rise per stud) and curvature (the 4-neighbour Laplacian) from a
-- block's heights. The slope is the mean over the stud and its eight
-- neighbours: a material edge that follows slope then spreads over a few
-- texels instead of stepping between two, which on a steep face (where one
-- texel covers several studs of height) reads as a row of teeth.
local function SurfaceOf(block: Block): Surface
	local heights = block.Height
	local size = SURFACE_SPAN * SURFACE_SPAN
	local slopes = table.create(size, 0)
	local curvatures = table.create(size, 0)

	-- Raw slope from `-2` to `CHUNK + 2`, in rows of `rawSpan`.
	local rawSpan = CHUNK + 5
	local raw = table.create(rawSpan * rawSpan, 0)
	for gz = -2, CHUNK + 2 do
		for gx = -2, CHUNK + 2 do
			local index = IndexOf(gx, gz)
			local dx = heights[index + 1] - heights[index - 1]
			local dz = heights[index + SPAN] - heights[index - SPAN]
			raw[(gz + 2) * rawSpan + gx + 3] = math.sqrt(dx * dx + dz * dz) * 0.5
		end
	end

	for gz = -1, CHUNK + 1 do
		for gx = -1, CHUNK + 1 do
			local centre = (gz + 2) * rawSpan + gx + 3
			local sum = 0
			for offset = -rawSpan, rawSpan, rawSpan do
				sum += raw[centre + offset - 1] + raw[centre + offset] + raw[centre + offset + 1]
			end
			local index = IndexOf(gx, gz)
			local at = SurfaceIndex(gx, gz)
			slopes[at] = sum / 9
			curvatures[at] = heights[index + 1] + heights[index - 1] + heights[index + SPAN] + heights[index - SPAN]
				- 4 * heights[index]
		end
	end
	return { Slope = slopes, Curvature = curvatures }
end

local function WriteTexel(pixels: buffer, texel: number, r: number, g: number, b: number)
	buffer.writeu8(pixels, texel, clamp(r, 0, 255) // 1)
	buffer.writeu8(pixels, texel + 1, clamp(g, 0, 255) // 1)
	buffer.writeu8(pixels, texel + 2, clamp(b, 0, 255) // 1)
	buffer.writeu8(pixels, texel + 3, 255)
end

-- The base texture: one texel per vertex, painted from the vertex's own data.
local function PaintBase(block: Block, surface: Surface): buffer
	local pixels = buffer.create(TEXELS * TEXELS * 4)
	for gz = 0, CHUNK do
		for gx = 0, CHUNK do
			local index = IndexOf(gx, gz)
			local at = SurfaceIndex(gx, gz)
			local r, g, b = Paint(
				block.Height[index],
				block.Mountain[index],
				surface.Slope[at],
				surface.Curvature[at],
				block.Moisture[index],
				block.Speckle[index],
				0
			)
			WriteTexel(pixels, (gz * TEXELS + gx) * 4, r, g, b)
		end
	end
	return pixels
end

-- How strongly the fine noise applies at a world coordinate: zero on the chunk
-- grid lines, full `FINE_FADE` studs away from them.
local function FineWeight(x: number, z: number): number
	local fx = x % CHUNK
	local fz = z % CHUNK
	local edge = math.min(fx, CHUNK - fx, fz, CHUNK - fz)
	return clamp(edge / FINE_FADE, 0, 1)
end

-- A field blended between the four studs whose first is `index`, `width` apart
-- in rows.
local function Bilinear(
	field: { number },
	index: number,
	width: number,
	w00: number,
	w10: number,
	w01: number,
	w11: number
): number
	return field[index] * w00 + field[index + 1] * w10 + field[index + width] * w01 + field[index + width + 1] * w11
end

-- Paints detail texel rows `[first, past)` of a chunk whose first corner is at
-- `(baseX, baseZ)`. Every input is interpolated bilinearly between the studs
-- around the texel, then the fine noise jitters the material edges, so the
-- colour is a pure function of the texel's world position.
local function PaintDetailRows(
	block: Block,
	surface: Surface,
	pixels: buffer,
	baseX: number,
	baseZ: number,
	first: number,
	past: number
)
	local heights = block.Height
	local mountains = block.Mountain
	local moistures = block.Moisture
	local speckles = block.Speckle
	local slopes = surface.Slope
	local curvatures = surface.Curvature
	local step = 1 / DETAIL_DENSITY
	for row = first, past - 1 do
		local sz = row * step - DETAIL_OFFSET
		local iz = math.floor(sz)
		local tz = sz - iz
		local z = baseZ + sz
		for column = 0, DETAIL_TEXELS - 1 do
			local sx = column * step - DETAIL_OFFSET
			local ix = math.floor(sx)
			local tx = sx - ix
			local x = baseX + sx

			local index = IndexOf(ix, iz)
			local at = SurfaceIndex(ix, iz)
			local w00 = (1 - tx) * (1 - tz)
			local w10 = tx * (1 - tz)
			local w01 = (1 - tx) * tz
			local w11 = tx * tz

			local fine = (
				noise(x * FINE_SCALE + FINE.X, FINE.Y, z * FINE_SCALE + FINE.Z)
				+ 0.5 * noise(x * FINE_SCALE * 2.3 + FINE.Z, FINE.Y + 3.7, z * FINE_SCALE * 2.3 + FINE.X)
			)
				* NOISE_GAIN
				* FineWeight(x, z)

			local r, g, b = Paint(
				Bilinear(heights, index, SPAN, w00, w10, w01, w11),
				Bilinear(mountains, index, SPAN, w00, w10, w01, w11),
				Bilinear(slopes, at, SURFACE_SPAN, w00, w10, w01, w11),
				Bilinear(curvatures, at, SURFACE_SPAN, w00, w10, w01, w11),
				Bilinear(moistures, index, SPAN, w00, w10, w01, w11),
				Bilinear(speckles, index, SPAN, w00, w10, w01, w11),
				fine
			)
			WriteTexel(pixels, (row * DETAIL_TEXELS + column) * 4, r, g, b)
		end
	end
end

-- One chunk: `CHUNK + 1` samples a side, sharing its first and last columns
-- with its neighbours so the surface is continuous.
--
-- Vertices are written around the centre of the chunk's bounding box and the
-- part is given that box as its `Size` and `Position`: the renderer scales a
-- mesh to fill its part, and a baked collider is used in the part's object
-- space unscaled, so this is the one arrangement where both are exact.
local function BuildSampledChunk(cx: number, cz: number, block: Block)
	local baseX = cx * CHUNK
	local baseZ = cz * CHUNK
	local span = CHUNK + 1
	local heights = block.Height

	local lowest = math.huge
	local highest = -math.huge
	for gz = 0, CHUNK do
		for gx = 0, CHUNK do
			local height = heights[IndexOf(gx, gz)]
			lowest = math.min(lowest, height)
			highest = math.max(highest, height)
		end
	end

	local centreX = baseX + CHUNK / 2
	local centreY = (lowest + highest) / 2
	local centreZ = baseZ + CHUNK / 2

	-- Positions, normals and UVs in one `SetGeometry` transaction. The vertex
	-- id of `(gx, gz)` is `gz * span + gx`, and its base texel is row `gz`,
	-- column `gx`.
	local vertices = {}
	for gz = 0, CHUNK do
		for gx = 0, CHUNK do
			local index = IndexOf(gx, gz)
			local dx = heights[index + 1] - heights[index - 1]
			local dz = heights[index + SPAN] - heights[index - SPAN]
			table.insert(vertices, {
				Position = Vector3.new(baseX + gx - centreX, heights[index] - centreY, baseZ + gz - centreZ),
				Normal = Vector3.new(-dx, 2, -dz).Unit,
				UV = Vector2.new((gx + 0.5) / TEXELS, (gz + 0.5) / TEXELS),
			})
		end
	end

	-- Two triangles a cell, wound counter-clockwise seen from above so the
	-- surface faces the sky. Each cell is split along the diagonal whose ends
	-- are closer in height, so a ridge or a cliff running across the grid
	-- follows the surface instead of zig-zagging one stud at a time.
	local indices: { number } = {}
	for gz = 0, CHUNK - 1 do
		for gx = 0, CHUNK - 1 do
			local a = gz * span + gx
			local b = a + 1
			local c = a + span
			local d = c + 1
			local index = IndexOf(gx, gz)
			local across = math.abs(heights[index + 1] - heights[index + SPAN])
			local along = math.abs(heights[index] - heights[index + SPAN + 1])

			if across <= along then
				table.insert(indices, a)
				table.insert(indices, c)
				table.insert(indices, b)
				table.insert(indices, b)
				table.insert(indices, c)
				table.insert(indices, d)
			else
				table.insert(indices, a)
				table.insert(indices, c)
				table.insert(indices, d)
				table.insert(indices, a)
				table.insert(indices, d)
				table.insert(indices, b)
			end
		end
	end
	triangles += CHUNK * CHUNK * 2

	local base = PaintBase(block, SurfaceOf(block))
	local image = Instance.new("EditableImage")
	image.Name = `TerrainTexture_{cx}_{cz}`
	assert(image:Resize(TEXELS, TEXELS), "terrain texture size was refused")
	-- The palette is authored as sRGB bytes; read as linear it washes out.
	image.ColorSpace = "srgb"
	assert(image:FromBuffer(base), "terrain texture buffer was refused")
	image.Parent = ReplicatedStorage

	local mesh = Instance.new("EditableMesh")
	assert(mesh:SetGeometry(vertices, indices), "terrain mesh transaction was cancelled")
	mesh.Parent = ReplicatedStorage

	-- A floor under the vertical size: a flat chunk has a box with no height,
	-- and a zero `Size` axis is the one case the renderer cannot scale to.
	local height = math.max(highest - lowest, 0.01)

	local part = Instance.new("MeshPart")
	part.Name = `Terrain_{cx}_{cz}`
	part.Anchored = true
	part.Size = Vector3.new(CHUNK, height, CHUNK)
	part.Position = Vector3.new(centreX, centreY, centreZ)
	part.MeshId = mesh.ContentId
	part.Color = Color3.new(1, 1, 1)
	part.Parent = workspace

	local material = Instance.new("Material")
	material.ColorMap = image.ContentId
	material.Parent = part

	-- The chunk collides as its mesh (`Mesh`, not `Hull`: a hill's hull would
	-- fill every valley). The shape is baked on the tick after the mesh is
	-- built, and a collider naming an unresolved shape collides as the part's
	-- whole box, so collision waits for `Settle`. Set after the parent, because
	-- there is no collider until the part is in the world.
	part.CanCollide = false
	table.insert(settling, { Part = part, Geometry = mesh.ContentId })

	chunks[KeyOf(cx, cz)] = { Part = part, Mesh = mesh, Image = image, Base = base, Detailed = false }
	built += 1
end

local function BuildChunk(cx: number, cz: number)
	BuildSampledChunk(cx, cz, SampleBlock(cx * CHUNK, cz * CHUNK))
end

-- --- the water -------------------------------------------------------------
--
-- One translucent slab at the water line, over the painted sea floor, rivers
-- and lakes alike: every carved bed below `SEA_LEVEL` fills on its own. It
-- covers exactly the built ring and follows the subject in whole chunks.
local WATER_REACH = (VIEW * 2 + 1) * CHUNK

local water = Instance.new("Part")
water.Name = "Sea"
water.Anchored = true
water.CanCollide = false
water.Size = Vector3.new(WATER_REACH, 0.4, WATER_REACH)
water.Position = Vector3.new(0, SEA_LEVEL, 0)
water.Color = Color3.fromRGB(38, 92, 118)
water.Transparency = 0.35
water.Parent = workspace

-- --- the light -------------------------------------------------------------

-- A mid-afternoon sun low enough to rake across the slopes, a cool fill, and a
-- scattering sky whose haze the fog matches at the edge of the built ring.
Lighting.Brightness = 1.2
Lighting.ClockTime = 13.5
Lighting.OutdoorAmbient = Color3.fromRGB(52, 62, 80)
Lighting.Ambient = Color3.fromRGB(18, 20, 26)

local sky = Instance.new("SkyboxCompute")
sky.Name = "Terrain Sky Gradient"
sky.Shader = Enum.SkyboxComputeShader.Gradient
sky.SunSize = 0.04
sky.Seed = SEED % 1000
sky.Parent = Lighting

local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "Terrain Atmosphere"
atmosphere.Shader = Enum.AtmosphereProceduralShader.Earth
atmosphere.Density = 0.22
atmosphere.Haze = 0.8
atmosphere.Glare = 0.15
atmosphere.Rayleigh = 1.0
atmosphere.Mie = 0.12
atmosphere.Samples = 12
atmosphere.Parent = Lighting

-- Fog closes just inside the built ring, so the edge of the data is never seen.
fog.Color = Color3.fromRGB(170, 192, 214)
fog.Start = VIEW * CHUNK * 0.8
fog.End = VIEW * CHUNK * 1.35

-- --- a spawn for joining players -------------------------------------------
--
-- The server puts an admitted player at whatever `scene::FindSpawn` finds, so
-- the pad sits on the field's own surface rather than at `y = 0`, where a
-- character would be buried in a hill or dropped off one. The origin is not
-- guaranteed to be level or dry, so a coarse spiral outward from it takes the
-- first place above the water and level enough to stand on (a normal of 0.9,
-- well inside the 0.6 `physics::Characters` lets a character climb).
local function LevelAt(x: number, z: number): number
	local dx = HeightAt(x + 1, z) - HeightAt(x - 1, z)
	local dz = HeightAt(x, z + 1) - HeightAt(x, z - 1)
	return (Vector3.new(-dx, 2, -dz).Unit).Y
end

local spawnX, spawnZ = 0, 0
for radius = 0, 30 do
	local found = false
	for step = 0, math.max(radius * 8, 1) - 1 do
		local angle = step * math.pi * 2 / math.max(radius * 8, 1)
		local x = math.cos(angle) * radius * 6
		local z = math.sin(angle) * radius * 6
		if HeightAt(x, z) > SEA_LEVEL + 3 and LevelAt(x, z) > 0.9 then
			spawnX, spawnZ = x, z
			found = true
			break
		end
	end
	if found then
		break
	end
end

local SPAWN_HEIGHT = math.max(HeightAt(spawnX, spawnZ), SEA_LEVEL + 2)

-- **Sitting on the surface rather than sunk into it.** `FindSpawn` puts a
-- character's feet on the pad, so the pad's own top is where the character
-- starts - and a pad buried in the ground starts a character inside the hill,
-- which the solver answers by throwing it into the air.
local pad = Instance.new("SpawnLocation")
pad.Name = "SpawnLocation"
pad.Anchored = true
pad.Size = Vector3.new(8, 1, 8)
pad.Position = Vector3.new(spawnX, SPAWN_HEIGHT + 0.5, spawnZ)
pad.Color = Color3.fromRGB(120, 120, 130)
pad.Parent = workspace

local Players = game:GetService("Players")

-- **The demo never invents an occupant.** A dedicated server has no player
-- until a client completes admission, and creating `Surveyor` here made an
-- empty server look occupied. Each real character is placed on the pad after
-- its authority creates it; this script never calls `LoadCharacter` itself.
local function PlaceCharacter(character: Instance)
	local root = character:FindFirstChild("HumanoidRootPart") :: BasePart?
	if root == nil then
		return
	end

	-- **The pad carries the feet and the root carries the centre.** Deriving the
	-- offset from both parts makes a changed rig still stand on the pad, rather
	-- than teaching this scene a second copy of either height. `PoseCharacters`
	-- owns the limbs and follows this root on the next simulation pass.
	local targetRoot = CFrame.new(pad.Position + Vector3.new(0, (pad.Size.Y + root.Size.Y) * 0.5, 0))
	root.CFrame = targetRoot
end

local function WatchPlayer(player: Instance)
	-- `CharacterAdded` covers each respawn. The direct lookup covers a player
	-- whose character existed before this scene's script started.
	player.CharacterAdded:Connect(function(character: Instance)
		PlaceCharacter(character)
	end)

	local existing = workspace:FindFirstChild(player.Name)
	if existing ~= nil then
		PlaceCharacter(existing)
	end
end

Players.PlayerAdded:Connect(WatchPlayer)
for _, player in Players:GetPlayers() do
	WatchPlayer(player)
end

-- Once somebody joins, their authoritative character gives the streamer the
-- same subject it had before.
local function CharacterRoot(): Instance?
	for _, player in Players:GetPlayers() do
		local model = workspace:FindFirstChild(player.Name)
		local root = if model ~= nil then model:FindFirstChild("HumanoidRootPart") else nil
		if root ~= nil then
			return root
		end
	end
	return nil
end

-- Terrain sampling stays authoritative; the local companion owns its camera.
local MAX_VIEW_DISTANCE = 1000000
-- Each admitted player supplies only a bounded view pose, never geometry or identity.
local HttpService = game:GetService("HttpService")
local poseRemote = Instance.new("RemoteEvent")
poseRemote.Name = "DemoViewPose"
poseRemote.Parent = ReplicatedStorage
type ViewPose = { Position: Vector3, Look: Vector3, Fov: number, Tick: number }
local viewPoses: { [Instance]: ViewPose } = {}
local poseTick = 0
RunService.Heartbeat:Connect(function() poseTick += 1 end)

local function Finite(value: unknown): boolean
	return typeof(value) == "number" and value == value and math.abs(value) < math.huge
end

poseRemote.OnServerEvent:Connect(function(sender: Player?, payload: any)
	if sender == nil or sender.Parent == nil or not sender.Parent:IsA("Players") or type(payload) ~= "string" or #payload > 512 then return end
	local previous = viewPoses[sender]
	if previous ~= nil and poseTick - previous.Tick < 3 then return end
	local ok, decoded = pcall(function() return HttpService:JSONDecode(payload) end)
	if not ok or typeof(decoded) ~= "table" then return end
	for _, key in { "x", "y", "z", "lx", "ly", "lz", "fov" } do
		if not Finite(decoded[key]) then return end
	end
	local position = Vector3.new(decoded.x, decoded.y, decoded.z)
	local look = Vector3.new(decoded.lx, decoded.ly, decoded.lz)
	if position.Magnitude > MAX_VIEW_DISTANCE or look.Magnitude < 0.5 or look.Magnitude > 1.5
		or decoded.fov < 1 or decoded.fov > 120 then return end
	viewPoses[sender] = { Position = position, Look = look.Unit, Fov = decoded.fov, Tick = poseTick }
end)

local function NearestView(origin: Vector3): ViewPose?
	local nearest: ViewPose? = nil
	local distance = math.huge
	local nearestName = ""
	for player, pose in viewPoses do
		if player.Parent == nil or poseTick - pose.Tick > 120 then
			viewPoses[player] = nil
		else
			local squared = (pose.Position - origin):Dot(pose.Position - origin)
			if squared < distance or (squared == distance and player.Name < nearestName) then
				distance, nearest, nearestName = squared, pose, player.Name
			end
		end
	end
	return nearest
end

local templates = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(templates ~= nil, "the demo camera template folder is missing")
local demoCamera = templates:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "the demo camera companion is missing")
local FLIGHT_SPEED = 26
local FLIGHT_HEIGHT = 46
local FLIGHT_LOOK = 90
local flightGuide = Instance.new("CFrameValue")
flightGuide.Name = "DemoFlightGuide"
flightGuide.Value = CFrame.lookAt(Vector3.new(0, SPAWN_HEIGHT + FLIGHT_HEIGHT, 0), Vector3.new(FLIGHT_LOOK, SPAWN_HEIGHT, 0))
flightGuide.Parent = ReplicatedStorage
demoCamera:SetAttribute("FarPlaneZ", VIEW * CHUNK * 4)
local flown = 0
local function AdvanceFlightGuide()
	flown += 1
	local travelled = flown * FLIGHT_SPEED / 60
	local ahead = travelled + FLIGHT_LOOK
	local ground = math.max(HeightAt(travelled, 0), SEA_LEVEL)
	local aim = math.max(HeightAt(ahead, 0), SEA_LEVEL)
	flightGuide.Value = CFrame.lookAt(
		Vector3.new(travelled, ground + FLIGHT_HEIGHT, 0),
		Vector3.new(ahead, aim + FLIGHT_HEIGHT * 0.25, 0)
	)
end

local function SubjectPosition(): Vector3
	local root = CharacterRoot() :: BasePart?
	local origin = if root ~= nil then root.Position else flightGuide.Value.Position
	local pose = NearestView(origin)
	return if pose ~= nil then pose.Position else origin
end

-- --- streaming --------------------------------------------------------------
--
-- **One chunk a frame, nearest first.** The mesh calls for a 64-chunk are about
-- twenty thousand, so building a ring of them in one frame is a stall you can
-- see; building the nearest missing one each frame fills the world in front of
-- whoever is walking into it and leaves the far corners for later.
--
-- The whole of "infinite" is here: `HeightAt` has no edge, so the only question
-- each frame is which chunks are worth holding.
local function ChunkOf(value: number): number
	return math.floor(value / CHUNK)
end

-- One chunk whose expensive height samples are being filled across ticks.
-- The finished mesh transaction is still one atomic `SetGeometry` commit.
type SamplingChunk = {
	Cx: number,
	Cz: number,
	BaseX: number,
	BaseZ: number,
	Block: Block,
	NextRow: number,
	Committing: boolean,
}

local sampling: SamplingChunk? = nil

local function AdvanceSampling(cx: number, cz: number): boolean
	local job = sampling
	if job == nil then
		return false
	end

	-- A viewport can replace CurrentCamera while a sliced sample is in flight.
	-- Drop an uncommitted tile that no longer belongs to the visible ring rather
	-- than finishing it around the old camera and deleting it a few frames later.
	if not job.Committing and (math.abs(job.Cx - cx) > VIEW or math.abs(job.Cz - cz) > VIEW) then
		sampling = nil
		return false
	end
	if job.Committing then
		return true
	end

	local past = math.min(job.NextRow + SAMPLE_ROWS_PER_TICK, SPAN)
	SampleRows(job.Block, job.BaseX, job.BaseZ, job.NextRow, past)
	job.NextRow = past
	if past < SPAN then
		return true
	end

	-- Keep the job visible while `SetGeometry` yields. A later Heartbeat callback
	-- then observes `Committing` and cannot start the same tile a second time.
	job.Committing = true
	BuildSampledChunk(job.Cx, job.Cz, job.Block)
	sampling = nil
	return true
end

-- One chunk being repainted at detail resolution: its block is sampled again,
-- then its texels painted, both across ticks, and the image swaps in one
-- commit. Re-sampling costs a few ticks and saves holding every chunk's
-- samples for the moment it comes near.
type DetailJob = {
	Cx: number,
	Cz: number,
	BaseX: number,
	BaseZ: number,
	Block: Block,
	NextRow: number,
	Surface: Surface?,
	Pixels: buffer,
	NextTexelRow: number,
}

local detailing: DetailJob? = nil
local detailed = 0

local function AdvanceDetail(cx: number, cz: number): boolean
	local job = detailing
	if job == nil then
		return false
	end

	local chunk = chunks[KeyOf(job.Cx, job.Cz)]
	if chunk == nil or math.abs(job.Cx - cx) > NEAR_KEEP or math.abs(job.Cz - cz) > NEAR_KEEP then
		detailing = nil
		return false
	end

	if job.NextRow < SPAN then
		local past = math.min(job.NextRow + SAMPLE_ROWS_PER_TICK, SPAN)
		SampleRows(job.Block, job.BaseX, job.BaseZ, job.NextRow, past)
		job.NextRow = past
		return true
	end

	local surface = job.Surface
	if surface == nil then
		job.Surface = SurfaceOf(job.Block)
		return true
	end

	local past = math.min(job.NextTexelRow + DETAIL_ROWS_PER_TICK, DETAIL_TEXELS)
	PaintDetailRows(job.Block, surface, job.Pixels, job.BaseX, job.BaseZ, job.NextTexelRow, past)
	job.NextTexelRow = past
	if past < DETAIL_TEXELS then
		return true
	end

	-- `Resize` starts a fresh image, so the colour space is set again after it.
	assert(chunk.Image:Resize(DETAIL_TEXELS, DETAIL_TEXELS), "terrain detail size was refused")
	chunk.Image.ColorSpace = "srgb"
	assert(chunk.Image:FromBuffer(job.Pixels), "terrain detail buffer was refused")
	chunk.Detailed = true
	detailing = nil
	detailed += 1
	return true
end

-- Starts the nearest chunk within `NEAR` that has only its base texture.
local function StartDetail(cx: number, cz: number): boolean
	local best = math.huge
	local jobX = 0
	local jobZ = 0
	for dz = -NEAR, NEAR do
		for dx = -NEAR, NEAR do
			local chunk = chunks[KeyOf(cx + dx, cz + dz)]
			local distance = dx * dx + dz * dz
			if chunk ~= nil and not chunk.Detailed and distance < best then
				best = distance
				jobX = cx + dx
				jobZ = cz + dz
			end
		end
	end
	if best == math.huge then
		return false
	end

	detailing = {
		Cx = jobX,
		Cz = jobZ,
		BaseX = jobX * CHUNK,
		BaseZ = jobZ * CHUNK,
		Block = NewBlock(jobX * CHUNK, jobZ * CHUNK),
		NextRow = 0,
		Surface = nil,
		Pixels = buffer.create(DETAIL_TEXELS * DETAIL_TEXELS * 4),
		NextTexelRow = 0,
	}
	return AdvanceDetail(cx, cz)
end

-- Puts one chunk that has left `NEAR_KEEP` back on its base texture.
local function DropDetail(cx: number, cz: number): boolean
	for key, chunk in chunks do
		if chunk.Detailed then
			local comma = string.find(key, ",", 1, true)
			local kx = tonumber(string.sub(key, 1, (comma :: number) - 1)) :: number
			local kz = tonumber(string.sub(key, (comma :: number) + 1)) :: number
			if math.abs(kx - cx) > NEAR_KEEP or math.abs(kz - cz) > NEAR_KEEP then
				assert(chunk.Image:Resize(TEXELS, TEXELS), "terrain texture size was refused")
				chunk.Image.ColorSpace = "srgb"
				assert(chunk.Image:FromBuffer(chunk.Base), "terrain texture buffer was refused")
				chunk.Detailed = false
				return true
			end
		end
	end
	return false
end

local function Stream()
	local at = SubjectPosition()
	local cx = ChunkOf(at.X)
	local cz = ChunkOf(at.Z)

	-- The sea moves with the subject's chunk at once, so it never reaches past
	-- the built ring on one side and short of it on the other.
	local sea = Vector3.new(cx * CHUNK + CHUNK / 2, SEA_LEVEL, cz * CHUNK + CHUNK / 2)
	if water.Position ~= sea then
		water.Position = sea
	end

	if AdvanceSampling(cx, cz) then
		return
	end

	-- The nearest chunk that is wanted and not built. Squared distance in chunk
	-- units, so the ring fills roughly outward rather than row by row.
	local wantX: number? = nil
	local wantZ: number? = nil
	local nearest = math.huge

	for dz = -VIEW, VIEW do
		for dx = -VIEW, VIEW do
			local key = KeyOf(cx + dx, cz + dz)
			if chunks[key] == nil then
				local distance = dx * dx + dz * dz
				if distance < nearest then
					nearest = distance
					wantX = cx + dx
					wantZ = cz + dz
				end
			end
		end
	end

	if wantX ~= nil and wantZ ~= nil then
		sampling = {
			Cx = wantX,
			Cz = wantZ,
			BaseX = wantX * CHUNK,
			BaseZ = wantZ * CHUNK,
			Block = NewBlock(wantX * CHUNK, wantZ * CHUNK),
			NextRow = 0,
			Committing = false,
		}
		AdvanceSampling(cx, cz)
		-- Sampling and eviction stay on separate ticks. A tick that both builds
		-- and destroys is the worst of both.
		return
	end

	-- Nothing left to build, so the near ring gets its detail, one chunk and
	-- one step at a time, and detail that has fallen behind is dropped.
	if AdvanceDetail(cx, cz) or StartDetail(cx, cz) or DropDetail(cx, cz) then
		return
	end

	-- Nothing left to paint, so drop whatever has fallen out of `KEEP`.
	for key, chunk in chunks do
		local comma = string.find(key, ",", 1, true)
		local kx = tonumber(string.sub(key, 1, (comma :: number) - 1)) :: number
		local kz = tonumber(string.sub(key, (comma :: number) + 1)) :: number
		if math.abs(kx - cx) > KEEP or math.abs(kz - cz) > KEEP then
			chunk.Part:Destroy()
			chunk.Mesh:Destroy()
			chunk.Image:Destroy()
			chunks[key] = nil
			dropped += 1
		end
	end
end

-- Build only the ground under the spawn before streaming starts, so a character
-- cannot fall through an empty world. Its neighbours use the sliced producer
-- above instead of delaying the Heartbeat connection for nine complete chunks.
BuildChunk(0, 0)

local announced = false
local beat = 0
local streaming = false

local function CountChunks(): number
	local resident = 0
	for _ in chunks do
		resident += 1
	end
	return resident
end

RunService.Heartbeat:Connect(function()
	AdvanceFlightGuide()

	Settle()
	if not streaming then
		-- Signal callbacks are independent coroutines. `BuildChunk` waits for its
		-- mesh commit, so another Heartbeat may arrive before this one returns.
		-- One producer keeps two callbacks from generating the same missing tile.
		streaming = true
		Stream()
		streaming = false
	end

	if not announced and built >= (VIEW * 2 + 1) * (VIEW * 2 + 1) then
		announced = true
		print(`terrain: {built} chunk mesh(es), {triangles} triangle(s), first ring complete`)
	end

	-- **Every sixty ticks while it is moving, because "endless" is a claim
	-- about what happens after the first ring.** A scene that built its ring
	-- and then did nothing would look identical to the fixed map this replaced,
	-- and this line is the difference: chunks keep being built and dropped for
	-- as long as the subject travels.
	beat += 1
	if beat % 60 == 0 then
		local at = SubjectPosition()
		print(
			`terrain: at {string.format("%.0f", at.X)},{string.format("%.0f", at.Z)} · `
				.. `{built} built, {dropped} dropped, {CountChunks()} resident`
		)
	end
end)

print(
	`terrain: endless field, chunks of {CHUNK} studs, {VIEW} chunks each way `
		.. `({(VIEW * 2 + 1) * CHUNK} studs across), `
		.. `join spawn at {string.format("%.0f", spawnX)},{string.format("%.0f", spawnZ)} `
		.. `y={string.format("%.1f", SPAWN_HEIGHT)}`
)
