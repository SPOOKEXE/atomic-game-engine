--!strict

-- The runtime owns visible Parts, so this is deliberately separate from the
-- TerrainCore parity tests. It checks the publication boundary that prevents a
-- crater from appearing as a sequence of chunk-sized patches.

return function(harness: any, _core: any, _fixtures: any, terrain: any, runtime: any)
	if terrain == nil or runtime == nil then
		return
	end

	harness:suite("terrain runtime", function(h: any)
		h:test("publishes an edited multi-chunk crater only after every chunk is prepared", function()
			local root = Instance.new("Folder")
			root.Name = "TerrainRuntimeTest"
			root.Parent = workspace

			local edits = terrain.Edits.new()
			local field = terrain.HeightField.new({ seed = 1234 }, edits)
			local builder = runtime.New(field, 16, root)
			builder:build(0, 0)
			builder:build(1, 0)

			local before = builder:stats().publication
			local queued = builder:applyEdit(edits:crater(16, 8, 9, 4, 1))
			h:assertTrue(queued >= 2, "crater did not reach both loaded chunks")

			builder:pump(1)
			h:assertEqual(builder:stats().publication, before)

			while builder:queued() > 0 do
				builder:pump(1)
			end
			h:assertEqual(builder:stats().publication, before + 1)

			root:Destroy()
		end)

		h:test("keeps cached depths true under overlapping craters, whichever chunks were rebuilt", function()
			local root = Instance.new("Folder")
			root.Parent = workspace
			local edits = terrain.Edits.new()
			local builder = runtime.New(terrain.HeightField.new({ seed = 1234 }, edits), 16, root)
			builder:fill(0, 0, 1)

			-- Some craters land before a rebuild, some after it, and all overlap.
			for index = 1, 6 do
				builder:applyEdit(edits:crater(index * 3, 8 - index, 4 + index, 2 + index % 3, index))
				if index % 2 == 0 then
					builder:pump(3)
				end
			end
			while builder:queued() > 0 do
				builder:pump(4)
			end

			local wrong = builder:audit(1)
			h:assertEqual(wrong, 0)

			-- The audit in slices looks at every chunk once.
			local slices, from = 0, nil
			repeat
				wrong, from = builder:audit(4, from, 2)
				h:assertEqual(wrong, 0)
				slices += 1
			until from == nil
			h:assertEqual(slices, math.ceil(builder:stats().chunks / 2))
			root:Destroy()
		end)

		h:test("a crater on a chunk that waits to be shown leaves the ground a fresh build has", function()
			local function shown(prepared: boolean): { [string]: number }
				local root = Instance.new("Folder")
				root.Parent = workspace
				local edits = terrain.Edits.new()
				local builder = runtime.New(terrain.HeightField.new({ seed = 1234 }, edits), 16, root)
				if prepared then
					builder:fill(0, 0, 1)
				end
				builder:applyEdit(edits:crater(4, 4, 9, 4, 1))
				-- Prepares a part of the first crater, which the second one drops.
				builder:pump(2)
				builder:applyEdit(edits:crater(6, 5, 7, 5, 2))
				while builder:queued() > 0 do
					builder:pump(2)
				end
				if not prepared then
					builder:fill(0, 0, 1)
				end

				local parts: { [string]: number } = {}
				local count = 0
				for _, part in root:GetChildren() do
					if part.Visible then
						local colour = part.Color
						local key = `{part.Position} {part.Size} {colour.R} {colour.G} {colour.B} `
							.. `{part.Transparency} {part.CanCollide}`
						parts[key] = (parts[key] or 0) + 1
						count += 1
					end
				end
				h:assertEqual(count, builder:stats().parts)
				root:Destroy()
				return parts
			end

			local rebuilt, fresh = shown(true), shown(false)
			for key, count in fresh do
				h:assertEqual(rebuilt[key], count)
			end
			for key in rebuilt do
				h:assertTrue(fresh[key] ~= nil, "a part shows ground that is gone: " .. key)
			end
		end)
	end)
end
