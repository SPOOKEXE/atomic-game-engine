
-- Capture harness: once things stand, the eye strafes, stops, turns, walks and turns fast.
do
	local seconds, base, set = 0, nil, nil
	local right, forward, yaw, pitch = 0, 0, 0, 0
	game:GetService("RunService").RenderStepped:Connect(function(step: number)
		seconds += step
		local camera = workspace.CurrentCamera
		if camera == nil then
			return
		end
		local at = seconds - 1.2 - LOADING
		if at < 0 then
			return
		end
		local part, inside = math.floor(at / 0.6) % 6, (at / 0.6) % 1
		local ease = math.sin(inside * math.pi)
		if part == 0 then
			right += 2.4 * ease * step
		elseif part == 2 then
			yaw += 0.35 * ease * step
			pitch += 0.08 * ease * step
		elseif part == 3 then
			forward += 4 * ease * step
			right -= 1.2 * ease * step
		elseif part == 4 then
			yaw -= 1.4 * ease * step
		elseif part == 5 then
			right += 0.25 * step
			yaw += 0.02 * step
		end
		local now = camera.CFrame
		if set == nil or (now.Position - set.Position).Magnitude > 1e-4 or now.LookVector:Dot(set.LookVector) < 0.999999 then
			base = now
		end
		camera.CFrame = base * CFrame.new(right, 0, -forward) * CFrame.Angles(pitch, yaw, 0)
		set = camera.CFrame
	end)
end
