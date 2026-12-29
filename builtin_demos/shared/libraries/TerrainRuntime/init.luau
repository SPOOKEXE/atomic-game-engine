--!strict
--!native

-- Turning `TerrainCore` boxes into Parts.
--
-- `TerrainCore` computes and never touches an instance, which is what let its
-- whole test suite run with no world at all. This is the other side of that
-- line, and it is the only file in the pair that names `Part` or
-- `Color3`.
--
-- ## What differs from the Roblox original
--
-- Two things, and neither is in the core:
--
--   * **Materials.** `TerrainCore` names a material as a string because it has
--     to run outside any engine. Nothing here reads that name any more: v0.10
--     removed `Enum.Material`, and the replacement names a published asset,
--     which a demo cannot assume is on the machine running it. The colour is
--     the core's either way, and colour is what actually reads at terrain
--     scale.
--   * **No `Folder`.** A bare `Instance` is the container, which is all a
--     `Folder` ever was.

-- **A sibling, not a service.** This module and `TerrainCore` are mounted
-- together as children of whichever script uses them, so the way to reach one
-- from the other is the relative path every module inside `TerrainCore` already
-- uses. Naming `ReplicatedStorage` made this the one file in the pair that only
-- worked while somebody was mirroring the libraries into every world.
local Siblings = (script :: any).Parent

local Terrain = require(Siblings.TerrainCore)

local Chunker = Terrain.Chunker
local HeightField = Terrain.HeightField

local TerrainRuntime = {}
TerrainRuntime.__index = TerrainRuntime

-- How many idle parts the pool may hold before the rest are destroyed.
--
-- A high-water-mark pool is not free: how many boxes a chunk needs depends
-- entirely on the terrain in it -- measured 29 over open water and 260 in broken
-- mountains -- so a camera that crosses a range and then flies out over an ocean
-- would otherwise leave the pool holding the difference forever.
local POOL_LIMIT = 2048

-- **No material is set, and `Enum.Material` no longer exists.** v0.10 removed
-- it: seventeen names nothing sampled, replaced by a `Material` instance that
-- names a published asset. A demo that shipped one would only draw right on a
-- machine whose content store happened to hold that material, so the colour
-- carries the look here exactly as it always actually did.

local WATER = HeightField.SurfaceWater
local WATER_TRANSPARENCY = 0.35

-- One terrain part and the surface it was last dressed as, so that a part which
-- moves within its surface is not dressed again.
type Piece = { part: BasePart, surface: number }

-- A chunk's new geometry with the pieces that will show it, made ahead of the
-- moment it is published. `pieces` holds the boxes that stay and the new parts;
-- the boxes in `changed` that take over a part of `free` are filled at commit.
type Plan = {
	cx: number,
	cz: number,
	chunk: any,
	pieces: { Piece },
	changed: { number },
	free: { Piece },
	fresh: { Piece },
}

export type Builder = typeof(setmetatable(
	{} :: {
		field: any,
		size: number,
		container: Instance,
		-- `pieces[index]` shows `boxes[index]`.
		_chunks: { [string]: { pieces: { Piece }, boxes: { any }, count: number } },
		_pool: { Piece },
		-- One dressed part per surface, in no tree, that new parts are copied from.
		_templates: { [number]: BasePart },
		_poolCount: number,
		-- New parts of plans that a later crater dropped, by surface. In no tree.
		_spares: { [number]: { Piece } },
		_created: number,
		_destroyed: number,
		_loaded: number,
		-- Chunks an edit has invalidated and `pump` has not rebuilt yet, oldest
		-- first, with a set beside it so one chunk is queued once however many
		-- craters land on it.
		_queue: { { number } },
		_queued: { [string]: boolean },
		-- Geometry is prepared under the per-frame budget, then all chunks
		-- touched by the pending edits publish together. A crater never grows in
		-- visible chunk-sized steps.
		_staged: { [string]: Plan },
		_publication: number,
	},
	TerrainRuntime
))

local COLOURS: { Color3 } = {}
for index, surface in HeightField.Surfaces do
	COLOURS[index] = Color3.new(surface.color.r, surface.color.g, surface.color.b)
end

-- Packs an integer column coordinate pair into one number.
--
-- A number key rather than `"{x}:{z}"`, because this is looked up about three
-- thousand times per chunk rebuild and a string key would allocate every one of
-- them. Exact for any coordinate a place can reach: a double holds integers to
-- 2^53 and this uses 2^24 of that for `z`.
local function columnKey(x: number, z: number): number
	return x * 16777216 + z
end

-- A height field that remembers the half of itself an edit cannot change.
--
-- **Every sampler wrapped here is a pure function of position and seed.**
-- `baseSample`, `climateAt`, `caveMaskAt` and `detailAt` read noise and nothing
-- else - `HeightField.heightAt` is `naturalAt` *plus* `edits:deltaAt`, and the
-- edit half is applied by `Chunker` on top of what these return. So a crater
-- cannot make any of these answers stale, and this cache never needs
-- invalidating. That is the whole reason it is worth having: a chunk rebuilt for
-- the tenth time re-samples nothing.
--
-- It is worth having because a rebuild is almost all noise. One 32-stud chunk
-- samples 49 lattice points at about twenty-five octaves each, then 1156 columns
-- at two more - some three thousand noise evaluations to redraw a hole a few
-- studs across.
--
-- **Bounded by the loaded region and not by time.** An entry exists per lattice
-- point and per column of every chunk that has ever been built, which for an
-- arena is a fixed number - about sixty thousand entries for the demo's 49
-- chunks. A game that streamed terrain without bound would want an eviction
-- policy; an arena does not, and inventing one here would be a cache of a cache.
--
-- Wrapped rather than folded into `HeightField`, because `TerrainCore` stays
-- the project it was ported from. Every
-- method this does not name resolves straight through to the real field.
local function remembering(field: any): any
	local base: { [number]: number } = {}
	local warmth: { [number]: number } = {}
	local damp: { [number]: number } = {}
	local caves: { [number]: number } = {}
	local detail: { [number]: number } = {}

	local proxy = setmetatable({}, { __index = field })

	function proxy.baseSample(_self: any, x: number, z: number): number
		local key = columnKey(x, z)
		local held = base[key]
		if held == nil then
			held = field:baseSample(x, z)
			base[key] = held
		end
		return held
	end

	-- Two values, so two tables and one presence test. `warmth` is the one
	-- tested because both are written together and neither is ever nil.
	function proxy.climateAt(_self: any, x: number, z: number): (number, number)
		local key = columnKey(x, z)
		local held = warmth[key]
		if held == nil then
			local warm, wet = field:climateAt(x, z)
			warmth[key] = warm
			damp[key] = wet
			return warm, wet
		end
		return held, damp[key]
	end

	function proxy.caveMaskAt(_self: any, x: number, z: number): number
		local key = columnKey(x, z)
		local held = caves[key]
		if held == nil then
			held = field:caveMaskAt(x, z)
			caves[key] = held
		end
		return held
	end

	-- The one called per column rather than per lattice point, so most of the
	-- entries and most of the saving are here.
	function proxy.detailAt(_self: any, x: number, z: number): number
		local key = columnKey(x, z)
		local held = detail[key]
		if held == nil then
			held = field:detailAt(x, z)
			detail[key] = held
		end
		return held
	end

	-- **The dug half, cached the same way and kept current by hand.**
	--
	-- Unlike everything above, this one *does* go stale: a crater is exactly the
	-- thing `deltaAt` reports. It is cached anyway because it is the single most
	-- expensive thing in a rebuild once an arena has been shot at for a while.
	-- `Edits` files a crater into every spatial cell it can reach and `deltaAt`
	-- sums that cell's list, so the cost of one column is the number of craters
	-- that have landed near it - which climbs for as long as anybody keeps
	-- firing.
	--
	-- **A new crater is added to a column when the column is next read.**
	-- `Edits.deltaAt` is a plain sum in the order the craters landed, so the
	-- depth now is the depth held plus what each later crater adds, to the last
	-- bit. Adding it to every column in reach on the tick it lands was the
	-- longest tick of the arena: a nova reaches fifteen thousand columns, and
	-- only those of the chunks it touches are ever asked for again, a few
	-- chunks a frame.
	local realEdits = field:edits()
	local deltas: { [number]: number } = {}
	-- How many of `added` a column's held depth counts.
	local counted: { [number]: number } = {}
	-- The craters `addEdit` was told of, in order. Each has a field of its own,
	-- so that `deltaAt` sums a list of one whatever the real field is carrying.
	local added: { { x: number, z: number, reach: number, alone: any } } = {}
	local editsProxy: any = nil

	if realEdits ~= nil then
		editsProxy = setmetatable({}, { __index = realEdits })

		function editsProxy.deltaAt(_self: any, x: number, z: number): number
			local key = columnKey(x, z)
			local held = deltas[key]
			local total = #added
			if held == nil then
				held = realEdits:deltaAt(x, z)
				deltas[key] = held
				counted[key] = total
				return held
			end

			-- A spot between two columns keeps the depth it was first asked at.
			-- Only a shot asks there, and the children it bursts into are born
			-- where it landed: they are on the ground, not above the hole that
			-- their own parent has just dug.
			local from = counted[key]
			if from == total or x % 1 ~= 0 or z % 1 ~= 0 then
				return held
			end
			for index = from + 1, total do
				local crater = added[index]
				local dx = x - crater.x
				local dz = z - crater.z
				if dx * dx + dz * dz < crater.reach then
					held += crater.alone:deltaAt(x, z)
				end
			end
			deltas[key] = held
			counted[key] = total
			return held
		end
	end

	-- **Substituted on the field rather than wrapped in a method**, because
	-- `HeightField` reaches for it both ways. `Chunker` asks `field:edits()`,
	-- which returns this; `HeightField.heightAt` reads `self._edits` directly,
	-- and a method override alone would have left that one path sampling the
	-- real list. That path is the one `Magic.luau`'s `groundAt` runs on every
	-- projectile every frame, so it is the one that mattered most.
	proxy._edits = editsProxy

	-- The uncached answer, for `TerrainRuntime.audit` and nothing else.
	function proxy.trueDeltaAt(x: number, z: number): number
		if realEdits == nil then
			return 0
		end
		return realEdits:deltaAt(x, z)
	end

	-- Tells the cached depths of a new crater. See `deltaAt` above.
	--
	-- Past twice its radius a crater adds exactly nothing: `Edits` ends the lip
	-- at one and a half times a radius that its raggedness stretches by a
	-- seventh. Erring wide asks for a few zeros; erring narrow would leave a
	-- column claiming ground that has been blown away. The bound is a copy
	-- because `Edits` does not expose the constants, and a copy that is
	-- knowingly too big cannot drift into being too small.
	function proxy.addEdit(edit: any)
		if editsProxy == nil then
			return
		end

		local reach = edit.radius * 2
		table.insert(added, {
			x = edit.x,
			z = edit.z,
			reach = reach * reach,
			alone = Terrain.Edits.fromRecords({ edit }),
		})
	end

	return proxy
end

function TerrainRuntime.new(field: any, size: number, container: Instance?): Builder
	local parent = container
	if parent == nil then
		parent = workspace.Terrain
	end

	return setmetatable({
		field = remembering(field),
		size = size,
		container = parent :: Instance,
		_chunks = {},
		_pool = {},
		_templates = {},
		_poolCount = 0,
		_spares = {},
		_created = 0,
		_destroyed = 0,
		_loaded = 0,
		_queue = {},
		_queued = {},
		_staged = {},
		_publication = 0,
	}, TerrainRuntime) :: any
end

local function chunkKey(cx: number, cz: number): string
	return `{cx}:{cz}`
end

-- Gives a part the look and the collision of a surface.
local function dress(part: BasePart, surface: number)
	local isWater = surface == WATER
	part.Color = COLOURS[surface]
	part.Transparency = if isWater then WATER_TRANSPARENCY else 0
	-- A translucent shadow caster is the expensive kind and an ocean is the
	-- largest surface in the scene.
	part.CastShadow = not isWater
	part.CanCollide = not isWater
end

-- Takes an idle part from the pool, or nothing when it is empty.
function TerrainRuntime.acquire(self: Builder): Piece?
	if self._poolCount == 0 then
		return nil
	end
	local piece = self._pool[self._poolCount]
	self._pool[self._poolCount] = nil
	self._poolCount -= 1
	piece.part.Visible = true
	return piece
end

-- Copies the surface's template, or takes back a copy that a dropped plan made.
--
-- A copy arrives named, anchored and dressed in one call. It is in no tree yet:
-- the caller parents it once it has its size and its place, so the world sees
-- one finished part and not one that changes a few times.
function TerrainRuntime.make(self: Builder, surface: number): Piece
	local spares = self._spares[surface]
	if spares ~= nil and #spares > 0 then
		return table.remove(spares) :: Piece
	end

	local template = self._templates[surface]
	if template == nil then
		template = Instance.new("Part")
		template.Name = "Voxels"
		template.Anchored = true
		dress(template, surface)
		self._templates[surface] = template
	end

	self._created += 1
	return { part = template:Clone() :: BasePart, surface = surface }
end

function TerrainRuntime.release(self: Builder, piece: Piece)
	if self._poolCount >= POOL_LIMIT then
		self._destroyed += 1
		piece.part:Destroy()
		return
	end

	-- `Visible = false` is what makes a pooled part free here: this engine's
	-- `scene::Visual::Visible` decides whether an entity is submitted at all, so
	-- an idle part costs a row and no draw. The Roblox version parks the part
	-- underground instead, because there it would still be drawn.
	piece.part.Visible = false
	self._poolCount += 1
	self._pool[self._poolCount] = piece
end

-- Works out which part shows which box of a chunk's new geometry, and makes the
-- parts it is short of. Nothing that is on screen changes: `commit` does that.
--
-- **A rebuild touches only the boxes that changed.** A crater reaches many
-- chunks and changes a few boxes of each, so a box that is still there keeps its
-- part and nothing is written to it. A part that nobody wrote is not sent to a
-- client, not filed again by the physics and not read again by the renderer.
function TerrainRuntime.plan(self: Builder, cx: number, cz: number, chunk: any): Plan
	local size = self.size
	local previous = self._chunks[chunkKey(cx, cz)]

	-- Boxes of one chunk never overlap, so the lowest corner names one. Counted
	-- from the chunk's own corner, which keeps the number small and exact.
	local function corner(box: any): number
		return box.bottom * size * size + (box.x0 - cx * size) * size + (box.z0 - cz * size)
	end

	-- Which old box each corner showed.
	local standing: { [number]: number } = {}
	if previous ~= nil then
		for index = 1, previous.count do
			standing[corner(previous.boxes[index])] = index
		end
	end

	local pieces: { Piece } = {}
	local kept: { [number]: boolean } = {}
	local changed: { number } = {}
	for index = 1, chunk.count do
		local box = chunk.boxes[index]
		local held = standing[corner(box)]
		local old = if held ~= nil then (previous :: any).boxes[held] else nil
		if
			old ~= nil
			and old.x1 == box.x1
			and old.z1 == box.z1
			and old.top == box.top
			and old.surface == box.surface
		then
			pieces[index] = (previous :: any).pieces[held]
			kept[held] = true
		else
			table.insert(changed, index)
		end
	end

	-- The parts whose box went.
	local free: { Piece } = {}
	if previous ~= nil then
		for index = 1, previous.count do
			if not kept[index] then
				table.insert(free, previous.pieces[index])
			end
		end
	end

	-- Boxes past the parts that went and the idle ones get new parts, sized and
	-- placed here. They are the slow half of a publication, and in no tree.
	local fresh: { Piece } = {}
	local moved: { BasePart } = {}
	local places: { CFrame } = {}
	for order = #free + self._poolCount + 1, #changed do
		local index = changed[order]
		local box = chunk.boxes[index]
		local x, y, z, width, height, depth = Chunker.boxGeometry(box)
		local piece = self:make(box.surface)
		piece.part.Size = Vector3.new(width, height, depth)
		table.insert(fresh, piece)
		table.insert(moved, piece.part)
		table.insert(places, CFrame.new(x, y, z))
		pieces[index] = piece
	end
	if #moved > 0 then
		workspace:BulkMoveTo(moved, places)
	end

	return { cx = cx, cz = cz, chunk = chunk, pieces = pieces, changed = changed, free = free, fresh = fresh }
end

-- Shows a planned chunk.
--
-- **The parts of boxes that went are moved into the new ones**, rather than
-- taken away and put back. Releasing them first would hide them for the rest of
-- the frame, and the ground under a blast would blink. Only the difference in
-- box count goes through the pool.
function TerrainRuntime.commit(self: Builder, plan: Plan)
	local key = chunkKey(plan.cx, plan.cz)
	local chunk, pieces, changed, free = plan.chunk, plan.pieces, plan.changed, plan.free

	local moved: { BasePart } = {}
	local places: { CFrame } = {}
	for order, index in changed do
		if pieces[index] ~= nil then
			continue
		end

		local box = chunk.boxes[index]
		local x, y, z, width, height, depth = Chunker.boxGeometry(box)

		local piece = free[order] or self:acquire()
		if piece == nil then
			-- Another chunk of this publication took the idle part.
			piece = self:make(box.surface)
			table.insert(plan.fresh, piece)
		end

		local part = piece.part
		if piece.surface ~= box.surface then
			dress(part, box.surface)
			piece.surface = box.surface
		end
		part.Size = Vector3.new(width, height, depth)
		table.insert(moved, part)
		table.insert(places, CFrame.new(x, y, z))
		pieces[index] = piece
	end

	if #moved > 0 then
		workspace:BulkMoveTo(moved, places)
	end
	for _, piece in plan.fresh do
		piece.part.Parent = self.container
	end

	-- Only the surplus goes back to the pool. A crater usually adds boxes rather
	-- than removing them, so this is often nothing at all.
	for order = #changed + 1, #free do
		self:release(free[order])
	end

	if self._chunks[key] == nil then
		self._loaded += 1
	end
	self._chunks[key] = { pieces = pieces, boxes = chunk.boxes, count = chunk.count }
end

-- Drops what was prepared for a chunk and keeps its new parts for the next plan.
function TerrainRuntime.unstage(self: Builder, key: string)
	local plan = self._staged[key]
	if plan == nil then
		return
	end
	self._staged[key] = nil
	for _, piece in plan.fresh do
		local spares = self._spares[piece.surface]
		if spares == nil then
			spares = {}
			self._spares[piece.surface] = spares
		end
		table.insert(spares, piece)
	end
end

-- Builds a chunk for initial loading. Rebuilds prepare through `pump` so their
-- visible parts are not changed one chunk at a time.
function TerrainRuntime.build(self: Builder, cx: number, cz: number)
	self:commit(self:plan(cx, cz, Chunker.build(self.field, cx, cz, self.size)))
end

-- Commits every prepared chunk as one publication. Preparing geometry and new
-- parts is the expensive work. The property writes here are deliberately kept together so
-- the renderer sees either the old terrain or the fully carved terrain.
function TerrainRuntime.publishStaged(self: Builder)
	if next(self._staged) == nil then
		return
	end

	for _, staged in self._staged do
		self:commit(staged)
	end
	self._staged = {}
	self._publication += 1
end

function TerrainRuntime.unload(self: Builder, cx: number, cz: number)
	local key = chunkKey(cx, cz)
	local chunk = self._chunks[key]
	if chunk == nil then
		return
	end

	self:unstage(key)
	for index = 1, chunk.count do
		self:release(chunk.pieces[index])
	end

	self._chunks[key] = nil
	self._loaded -= 1
end

function TerrainRuntime.isLoaded(self: Builder, cx: number, cz: number): boolean
	return self._chunks[chunkKey(cx, cz)] ~= nil
end

-- Queues every loaded chunk an edit reaches for rebuilding.
--
-- **The edit decides which chunks, not a radius guess.** `Edits` knows how far a
-- crater's rim carries and this asks it, so a blast that threw ejecta across a
-- chunk boundary rebuilds both sides. Getting it wrong shows up as a crater with
-- a straight edge along a chunk seam, which reads as a rendering bug and is a
-- bookkeeping one.
--
-- **Queued rather than rebuilt here, and that is what stops the frame from
-- dropping.** A chunk rebuild re-samples the whole chunk and rebuilds every part
-- in it - measured at about 6 ms in an unoptimised build - and a crater reaches
-- up to four chunks. Several spells landing on one tick, which is what five
-- lanes on a shared cadence do, rebuilt as many as nineteen chunks inside one
-- heartbeat: a 117 ms frame against a 16.6 ms budget, which is the lag anybody
-- watching reports. Nothing about the work was wrong; doing all of it before
-- returning was.
--
-- The edit itself is already recorded - `Edits` appended it before this was
-- called - so the height field, every impact query and every subsequent crater
-- are correct the instant this returns. What waits is the *picture* of a chunk,
-- by a frame or two. See `pump`.
--
-- @return How many chunks this edit added to the queue.
function TerrainRuntime.applyEdit(self: Builder, edit: any): number
	-- **Before anything is queued**, because the cached depths for this
	-- crater's columns describe ground that no longer exists.
	self.field.addEdit(edit)

	local queued = 0
	for _, pair in Terrain.Edits.chunksTouchedBy(edit, self.size) do
		if not self:isLoaded(pair[1], pair[2]) then
			continue
		end

		-- One entry per chunk however many craters land on it. Two spells in
		-- one crater's radius used to rebuild the same chunk twice in a row,
		-- with the first result thrown away unseen.
		local key = chunkKey(pair[1], pair[2])
		-- A newly landed crater changes the geometry a previous pass prepared.
		-- Drop that stale prepared data and prepare this chunk again against the
		-- complete edit list before any visible part changes.
		self:unstage(key)
		if self._queued[key] then
			continue
		end

		self._queued[key] = true
		table.insert(self._queue, pair)
		queued += 1
	end
	return queued
end

-- Prepares at most `budget` queued chunks, oldest first, then publishes the
-- complete pending edit batch when every chunk is ready.
--
-- **Called once a frame by whoever owns the beat**, which is the only place that
-- knows what a frame can afford. A budget of one keeps the worst frame to one
-- chunk whatever lands on it; raising it trades frame time for how quickly a
-- crater appears.
--
-- A chunk unloaded while it sat in the queue is dropped rather than built: it
-- will read the edit list whenever it is next loaded, which is the same
-- guarantee an unloaded chunk had before any of this.
--
-- @return How many chunks were rebuilt.
function TerrainRuntime.pump(self: Builder, budget: number): number
	local rebuilt = 0

	while rebuilt < budget do
		local pair = table.remove(self._queue, 1)
		if pair == nil then
			break
		end

		local key = chunkKey(pair[1], pair[2])
		self._queued[key] = nil
		if self:isLoaded(pair[1], pair[2]) then
			self._staged[key] =
				self:plan(pair[1], pair[2], Chunker.build(self.field, pair[1], pair[2], self.size))
			rebuilt += 1
		end
	end

	if #self._queue == 0 then
		self:publishStaged()
	end

	return rebuilt
end

-- How many chunks are waiting to be rebuilt.
function TerrainRuntime.queued(self: Builder): number
	return #self._queue
end

-- Counts columns where the cached dug depth disagrees with the real edit list.
--
-- **The guard on the one thing here that can go stale.** Every other cache in
-- this file wraps a pure function of position and can only be wrong if the noise
-- changes; the depth cache is brought up to date by hand after every crater, and a
-- reach that was one stud too narrow, or an `Edits` whose contribution stopped
-- being a plain sum, would leave columns claiming ground that has been blown
-- away. That reads as a crater with a bite out of it, which looks like a mesher
-- bug and is not one.
--
-- Sampled on a stride rather than swept: the failure this catches is a whole
-- region of stale columns, never a single one, and a full sweep of the loaded
-- arena is more work than the rebuilds it is guarding.
--
-- @param stride How many columns to step between samples.
-- @param from   The last chunk already looked at, or nil for the first call.
-- @param budget How many chunks to look at now, or nil for all that are left.
-- @return How many sampled columns disagreed, and where to go on, or nil once
--         every loaded chunk was looked at.
function TerrainRuntime.audit(self: Builder, stride: number, from: string?, budget: number?): (number, string?)
	local wrong = 0
	local left = budget or math.huge
	local step = math.max(1, math.floor(stride))
	local edits = self.field:edits()
	if edits == nil then
		return 0, nil
	end

	for key in next, self._chunks, from do
		local split = string.find(key, ":", 1, true)
		if split == nil then
			continue
		end

		local cx = tonumber(string.sub(key, 1, split - 1)) or 0
		local cz = tonumber(string.sub(key, split + 1)) or 0

		for ix = 0, self.size - 1, step do
			for iz = 0, self.size - 1, step do
				local x = cx * self.size + ix
				local z = cz * self.size + iz
				if math.abs(edits:deltaAt(x, z) - self.field.trueDeltaAt(x, z)) > 1e-4 then
					wrong += 1
				end
			end
		end

		left -= 1
		if left <= 0 then
			return wrong, if next(self._chunks, key) ~= nil then key else nil
		end
	end

	return wrong, nil
end

-- Builds every chunk within `radius` of a chunk coordinate, nearest first.
--
-- A circle rather than a square: a square reaches 1.41 times further at its
-- corners, so with a view distance set from the axis every corner chunk is
-- built, meshed and never seen.
function TerrainRuntime.fill(self: Builder, cx: number, cz: number, radius: number): number
	local limit = radius * radius
	local built = 0

	for ring = 0, radius do
		for dz = -ring, ring do
			for dx = -ring, ring do
				if ring > 0 and math.abs(dx) ~= ring and math.abs(dz) ~= ring then
					continue
				end
				if dx * dx + dz * dz > limit then
					continue
				end
				if not self:isLoaded(cx + dx, cz + dz) then
					self:build(cx + dx, cz + dz)
					built += 1
				end
			end
		end
	end

	return built
end

function TerrainRuntime.stats(self: Builder): { [string]: number }
	local drawn = 0
	for _, chunk in self._chunks do
		drawn += chunk.count
	end
	return {
		chunks = self._loaded,
		parts = drawn,
		idle = self._poolCount,
		created = self._created,
		destroyed = self._destroyed,
		publication = self._publication,
	}
end

TerrainRuntime.PoolLimit = POOL_LIMIT
TerrainRuntime.Colours = COLOURS
TerrainRuntime.New = TerrainRuntime.new

return TerrainRuntime
