--!strict
-- What moves in the workshop, made by each client and never sent: a pyramid whose apex rises
-- and falls, a vase turned one vertex at a time, and a target painted every frame. All of it
-- follows from the server's time, so every client shows the same moment.
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Live = {}

-- Where the workshop's builder and the parts below meet.
Live.DECK = 0.3
Live.BENCH_TOP = Live.DECK + 2.4
Live.BENCH_Z = 5
Live.WHEEL = Vector3.new(1.9, Live.BENCH_TOP, Live.BENCH_Z)
Live.EASEL_X = -6.5

local DECK, BENCH_TOP, BENCH_Z, EASEL_X = Live.DECK, Live.BENCH_TOP, Live.BENCH_Z, Live.EASEL_X

-- Seconds the workshop has been open, or nil before the server has said when it opened.
function Live.Now(): number?
	local start = script:GetAttribute("Start")
	if typeof(start) ~= "number" then
		return nil
	end
	return math.max(0, workspace:GetServerTimeNow() - start)
end

-- A part only this client has: the server knows nothing to collide with here.
local function exhibit(name: string, size: Vector3, position: Vector3, mesh: string?): MeshPart
	local part = Instance.new("MeshPart")
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.Size = size
	part.Position = position
	if mesh ~= nil then
		part.MeshId = mesh
	end
	part.Parent = workspace
	return part
end

-- Makes all three and answers what shows them at a moment, in any order of moments.
function Live.Build(): (time: number) -> ()
	-- Pyramid: an EditableMesh edited live --------------------------------------

	-- The base square runs counter-clockwise from above and each side winds
	-- `(next, current, apex)`, so every face points outward under the render
	-- module's winding rule.
	local PYRAMID_HALF = 1
	local APEX_HEIGHT = 1.8
	local APEX_SWING = 0.5

	local pyramidMesh = Instance.new("EditableMesh")
	pyramidMesh.Name = "PyramidMesh"
	pyramidMesh.Parent = ReplicatedStorage

	local v0 = pyramidMesh:AddVertex(Vector3.new(-PYRAMID_HALF, 0, -PYRAMID_HALF)) :: number
	local v1 = pyramidMesh:AddVertex(Vector3.new(PYRAMID_HALF, 0, -PYRAMID_HALF)) :: number
	local v2 = pyramidMesh:AddVertex(Vector3.new(PYRAMID_HALF, 0, PYRAMID_HALF)) :: number
	local v3 = pyramidMesh:AddVertex(Vector3.new(-PYRAMID_HALF, 0, PYRAMID_HALF)) :: number
	local apex = pyramidMesh:AddVertex(Vector3.new(0, APEX_HEIGHT, 0)) :: number
	-- An unused vertex at the apex's highest point fixes the mesh bounds, so
	-- `Size` does not rescale the apex's motion away.
	pyramidMesh:AddVertex(Vector3.new(0, APEX_HEIGHT + APEX_SWING, 0))

	pyramidMesh:AddTriangle(v0, v1, v2)
	pyramidMesh:AddTriangle(v0, v2, v3)
	pyramidMesh:AddTriangle(v1, v0, apex)
	pyramidMesh:AddTriangle(v2, v1, apex)
	pyramidMesh:AddTriangle(v3, v2, apex)
	pyramidMesh:AddTriangle(v0, v3, apex)

	-- The renderer averages each triangle's corner colours into its own run, so
	-- the four sides come out as four shades.
	pyramidMesh:SetVertexColor(v0, Color3.fromRGB(214, 158, 74))
	pyramidMesh:SetVertexColor(v1, Color3.fromRGB(196, 84, 72))
	pyramidMesh:SetVertexColor(v2, Color3.fromRGB(214, 158, 74))
	pyramidMesh:SetVertexColor(v3, Color3.fromRGB(196, 84, 72))
	pyramidMesh:SetVertexColor(apex, Color3.fromRGB(255, 214, 130))

	exhibit(
		"Pyramid",
		Vector3.new(PYRAMID_HALF * 2, APEX_HEIGHT + APEX_SWING, PYRAMID_HALF * 2),
		Vector3.new(-1.9, BENCH_TOP + (APEX_HEIGHT + APEX_SWING) * 0.5, BENCH_Z),
		pyramidMesh.ContentId
	)

	-- Vase: an EditableMesh built one vertex at a time --------------------------

	-- A lathe profile of `VASE_RINGS` rings of `VASE_SEGMENTS` vertices. Each step
	-- adds one vertex and the triangles it closes; the last step adds the lid's
	-- centre. Two unused corner vertices are added first so the bounds are the
	-- finished vase's from the start and `Size` never stretches a half-built one.
	local VASE_SEGMENTS = 16
	local VASE_RINGS = 9
	local VASE_HEIGHT = 2.4
	local VASE_RADIUS = 0.9
	local VASE_STEP_SECONDS = 0.025
	local VASE_HOLD_SECONDS = 2.5
	-- Steps that turn the vase, and steps from one vase to the next.
	local VASE_TURNS = VASE_RINGS * VASE_SEGMENTS + 1
	local VASE_CYCLE = VASE_TURNS + math.round(VASE_HOLD_SECONDS / VASE_STEP_SECONDS)
	-- Three rings are already turned at the start, so the first frame shows a vase in progress.
	local VASE_HEAD_START = VASE_SEGMENTS * 3

	local function vaseRadius(ring: number): number
		local t = ring / (VASE_RINGS - 1)
		return VASE_RADIUS * (0.55 + 0.45 * math.sin(t * math.pi * 1.15 + 0.2))
	end

	local function vasePoint(ring: number, segment: number): Vector3
		local angle = segment / VASE_SEGMENTS * math.pi * 2
		local radius = vaseRadius(ring)
		return Vector3.new(math.cos(angle) * radius, ring / (VASE_RINGS - 1) * (VASE_HEIGHT - 0.1), math.sin(angle) * radius)
	end

	local CLAY = Color3.fromRGB(188, 106, 70)
	local GLAZE = Color3.fromRGB(70, 150, 190)

	local vaseMesh = Instance.new("EditableMesh")
	vaseMesh.Name = "VaseMesh"
	vaseMesh.Parent = ReplicatedStorage
	local vaseIds: { number } = {}
	local vaseBase = 0
	local vaseStep = 0
	local vaseNumber = -1
	-- Rings that wear the glaze now.
	local glazed: { [number]: boolean } = {}

	-- Restarts the vase from its two bounds corners and its base centre.
	local function startVase()
		vaseMesh:Clear()
		table.clear(vaseIds)
		table.clear(glazed)
		vaseMesh:AddVertex(Vector3.new(-VASE_RADIUS, 0, -VASE_RADIUS))
		vaseMesh:AddVertex(Vector3.new(VASE_RADIUS, VASE_HEIGHT, VASE_RADIUS))
		vaseBase = vaseMesh:AddVertex(Vector3.new(0, 0, 0)) :: number
		vaseMesh:SetVertexColor(vaseBase, CLAY)
		vaseStep = 0
	end

	-- Adds the next vertex of the vase and every triangle it completes.
	local function turnVase()
		local index = vaseStep
		vaseStep += 1
		if index == VASE_RINGS * VASE_SEGMENTS then
			local lid = vaseMesh:AddVertex(Vector3.new(0, VASE_HEIGHT - 0.1, 0)) :: number
			vaseMesh:SetVertexColor(lid, CLAY)
			local top = (VASE_RINGS - 1) * VASE_SEGMENTS
			for segment = 0, VASE_SEGMENTS - 1 do
				local current = vaseIds[top + segment + 1]
				local following = vaseIds[top + (segment + 1) % VASE_SEGMENTS + 1]
				vaseMesh:AddTriangle(following, current, lid)
			end
			return
		end

		local ring = index // VASE_SEGMENTS
		local segment = index % VASE_SEGMENTS
		local id = vaseMesh:AddVertex(vasePoint(ring, segment)) :: number
		vaseMesh:SetVertexColor(id, CLAY)
		vaseIds[index + 1] = id

		-- Faces behind this vertex, then the seam back to segment zero.
		local function close(at: number, before: number)
			if ring == 0 then
				vaseMesh:AddTriangle(vaseBase, vaseIds[before + 1], vaseIds[at + 1])
				return
			end
			local below = vaseIds[at - VASE_SEGMENTS + 1]
			local belowBefore = vaseIds[before - VASE_SEGMENTS + 1]
			vaseMesh:AddTriangle(belowBefore, vaseIds[before + 1], below)
			vaseMesh:AddTriangle(below, vaseIds[before + 1], vaseIds[at + 1])
		end
		if segment > 0 then
			close(index, index - 1)
		end
		if segment == VASE_SEGMENTS - 1 then
			close(ring * VASE_SEGMENTS, index)
		end
	end

	-- Paints a glaze band at `height` (0 to 1) over the finished vase, only where it moved.
	local function glazeVase(height: number)
		for ring = 0, VASE_RINGS - 1 do
			local inBand = math.abs(ring / (VASE_RINGS - 1) - height) < 0.12
			if inBand ~= (glazed[ring] == true) then
				glazed[ring] = inBand
				for segment = 0, VASE_SEGMENTS - 1 do
					vaseMesh:SetVertexColor(vaseIds[ring * VASE_SEGMENTS + segment + 1], if inBand then GLAZE else CLAY)
				end
			end
		end
	end

	-- Turns the vase as far as it is at `time`: from the base when that is another vase, or earlier.
	local function shapeVase(time: number)
		local steps = VASE_HEAD_START + math.floor(time / VASE_STEP_SECONDS + 1e-6)
		local number, step = steps // VASE_CYCLE, steps % VASE_CYCLE
		if number ~= vaseNumber or step < vaseStep then
			vaseNumber = number
			startVase()
		end
		while vaseStep < math.min(step, VASE_TURNS) do
			turnVase()
		end
		if step >= VASE_TURNS then
			glazeVase((step - VASE_TURNS) / (VASE_CYCLE - VASE_TURNS))
		end
	end

	local vase = exhibit(
		"Vase",
		Vector3.new(VASE_RADIUS * 2, VASE_HEIGHT, VASE_RADIUS * 2),
		Live.WHEEL + Vector3.new(0, 0.2 + VASE_HEIGHT * 0.5, 0),
		vaseMesh.ContentId
	)

	-- Easel: an EditableImage painted every frame --------------------------------

	local target = Instance.new("EditableImage")
	target.Name = "TargetImage"
	target.Parent = ReplicatedStorage
	target:Resize(128, 128)

	local RING_COLOURS = {
		Color3.fromRGB(200, 40, 40),
		Color3.new(1, 1, 1),
		Color3.fromRGB(200, 40, 40),
		Color3.new(1, 1, 1),
	}
	local TARGET_CENTRE = Vector2.new(64, 64)

	-- `DrawCircle` fills a disc, so each smaller ring covers the middle of the last.
	local function paintRings()
		for index, colour in RING_COLOURS do
			target:DrawCircle(TARGET_CENTRE, 60 - (index - 1) * 14, colour)
		end
	end

	local canvas = exhibit("Target", Vector3.new(3, 3, 0.2), Vector3.new(EASEL_X, DECK + 2.9, BENCH_Z))
	local canvasMaterial = Instance.new("Material")
	canvasMaterial.ColorMap = target.ContentId
	canvasMaterial.Parent = canvas

	return function(time: number)
		-- The pyramid's apex, through the same call an author makes once.
		pyramidMesh:SetVertexPosition(apex, Vector3.new(0, APEX_HEIGHT + math.sin(time * 2) * APEX_SWING, 0))

		-- The target: rings repainted, then a crosshair sweeping across them.
		paintRings()
		local offset = Vector2.new(math.cos(time * 1.5), math.sin(time * 1.5)) * 60
		target:DrawLine(TARGET_CENTRE - offset, TARGET_CENTRE + offset, Color3.new(0, 0, 0))

		shapeVase(time)
		vase.CFrame = CFrame.new(vase.Position) * CFrame.Angles(0, time * 1.2, 0)
	end
end

return Live
