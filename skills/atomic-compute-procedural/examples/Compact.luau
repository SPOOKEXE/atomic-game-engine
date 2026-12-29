--!strict
-- A stock GPU graph: keep the non-zero numbers of a buffer, in order, without waiting.
local ComputeService = game:GetService("ComputeService")
local RunService = game:GetService("RunService")

-- CPU noise needs no graph: width by depth values, in x-then-z order.
local noise = ComputeService:NoiseGridAsync(16, 16, 0, 0, 0.2, "Threaded")
print("noise values", #noise)

local capacity = 64
local plan = ComputeService:StockGraph("StableCompactU32", capacity)
-- DefineGraph answers a ticket too. Submit only after it completes, then release it.
local defined = ComputeService:DefineGraph("skill.compact", plan)
while ComputeService:PollGraph(defined).Status == "pending" do
	task.wait()
end
assert(ComputeService:PollGraph(defined).Status == "complete")
ComputeService:ReleaseGraph(defined)

local values = { 4, 0, 7, 0, 0, 9 }
local input = buffer.create(#values * 4)
for index, value in values do
	buffer.writeu32(input, (index - 1) * 4, value)
end
local ticket = ComputeService:SubmitGraph("skill.compact", {
	Inputs = { { Name = "input", Type = "u32", Count = #values } },
	Outputs = { { Name = "packed", MaximumElements = capacity } },
}, input)

local connection: RBXScriptConnection
connection = RunService.Heartbeat:Connect(function()
	local reply = ComputeService:PollGraph(ticket)
	if reply.Status == "pending" then
		return
	end
	connection:Disconnect()
	print("graph", reply.Status, reply.Detail)
	if reply.Status == "complete" then
		local bytes = ComputeService:ReadGraphResult(ticket, "packed", 0, 65536)
		local kept = {}
		for index = 0, reply.Outputs[1].Count - 1 do
			table.insert(kept, buffer.readu32(bytes, index * 4))
		end
		print("kept", table.concat(kept, " "))
	end
	ComputeService:ReleaseGraph(ticket)
end)
