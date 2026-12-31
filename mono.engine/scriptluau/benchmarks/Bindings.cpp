// Costs at the C++ to Luau boundary.
//
// The body of each row is the script-visible call, not a direct C++ helper.
// That keeps VM dispatch, argument conversion and the binding itself together,
// which is the cost a game pays. Setup is deliberately outside the script loop
// only where the loop would otherwise measure world construction instead.

#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scriptluau/Runtime.hpp>
#include <engine/testing/Bench.hpp>

#include <stdexcept>
#include <string_view>

TEST_SUITE_ID("engine.scriptluau.bench.bindings")

using engine::ecs::Store;
using engine::script::MakeLuauRuntime;
using engine::testing::Consume;

namespace {

	// The vocabulary a binding resolves through belongs to the class tree, not
	// the benchmark fixture. Calling this repeatedly is idempotent and keeps
	// each benchmark independently runnable.
	void Prepare() {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
	}

	bool Run(Store &store, std::string_view source) {
		const auto runtime = MakeLuauRuntime(store);
		return runtime != nullptr && runtime->Run(source);
	}

	// A complete async lifecycle: submit from Luau, poll at a heartbeat, then
	// resume into Luau. Serial is intentional here. It measures the binding's
	// lifecycle without scheduling noise from a worker machine.
	bool RunNoiseGrid(Store &store) {
		const auto runtime = MakeLuauRuntime(store);
		if (runtime == nullptr || !runtime->Run(R"(
			local marker = Instance.new('Part')
			marker.Name = 'Pending'
			marker.Parent = workspace
			local values = ComputeService:NoiseGridAsync(32, 16, 0.125, 0.75, 0.03125, 'Serial', -0.375)
			assert(#values == 512)
			marker.Name = 'Complete'
		)")) {
			return false;
		}

		for (int tick = 0; tick < 3; tick++) {
			store.ClearChanges();
			store.AdvanceTick(store.Time().Delta);
			if (!runtime->Heartbeat(store.Time().Delta)) {
				return false;
			}
			store.FlushSignals();
		}

		const engine::ecs::Entity workspace = engine::scene::WorkspaceOf(store);
		return workspace != engine::ecs::NULL_ENTITY &&
			   store.FindFirstChild(workspace, "Complete") != engine::ecs::NULL_ENTITY;
	}

	// Runs the public Luau method before one ordinary particle tick. The script
	// uses an enabled emitter as well as explicit bursts, so the measured refresh
	// covers the queued boundary requests and continuous emission together.
	bool RunParticleEmitterBurst(Store &store) {
		engine::effects::RegisterEffectClasses();
		engine::effects::InstallParticles(store, 4'096);

		store.ClearChanges();
		if (!Run(store, R"(
			local emitter = Instance.new('ParticleEmitter')
			emitter.Enabled = true
			for index = 1, 10000 do
				emitter:Emit(1)
			end
		)")) {
			return false;
		}

		engine::effects::RefreshEmitters(store);
		return engine::effects::StepParticles(store, 1.0f / 60.0f).Live > 0;
	}
}

BENCH("C++ to Luau · 10000 Instance.new calls", 20) {
	Prepare();
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.new");
		Consume(Run(store, "for index = 1, 10000 do Instance.new('Part') end") ? 1 : 0);
	}
}

BENCH("C++ to Luau · 10000 property reads", 20) {
	Prepare();
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.read");
		Consume(
			Run(store, R"(
			local part = Instance.new('Part')
			local total = 0
			for index = 1, 10000 do total += part.Position.X end
			assert(total == 0)
		)")
				? 1
				: 0
		);
	}
}

BENCH("C++ to Luau · 10000 property writes", 20) {
	Prepare();
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.write");
		Consume(
			Run(store, R"(
			local part = Instance.new('Part')
			for index = 1, 10000 do part.Position = Vector3.new(index, 0, 0) end
		)")
				? 1
				: 0
		);
	}
}

BENCH("C++ to Luau · 10000 shared service calls", 20) {
	Prepare();
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.service");
		Consume(
			Run(store, R"(
			local run = game:GetService('RunService')
			local calls = 0
			for index = 1, 10000 do
				if run:IsServer() then calls += 1 end
			end
			assert(calls == 10000)
		)")
				? 1
				: 0
		);
	}
}

BENCH("C++ to Luau · 10000 service property reads and writes", 20) {
	Prepare();
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.service_property");
		Consume(
			Run(store, R"(
			local input = game:GetService('UserInputService')
			for index = 1, 10000 do
				input.MouseIconEnabled = index % 2 == 0
				local enabled = input.MouseIconEnabled
			end
		)")
				? 1
				: 0
		);
	}
}

// One small answer each, so the row is the cost of the call and not of the math.
BENCH("C++ to Luau · 10000 math.raycast.triangle calls", 20) {
	Prepare();
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.math.values");
		Consume(
			Run(store, R"(
			local a, b, c = Vector3.new(0, 0, 0), Vector3.new(2, 0, 0), Vector3.new(0, 2, 0)
			local origin, direction = Vector3.new(0.5, 0.5, 3), Vector3.new(0, 0, -1)
			local total = 0
			for index = 1, 10000 do total += math.raycast.triangle(origin, direction, a, b, c) :: number end
			assert(total == 30000)
		)")
				? 1
				: 0
		);
	}
}

BENCH("C++ to Luau · 10000 Vector3 Cross and Dot calls", 20) {
	Prepare();
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.vector.methods");
		Consume(
			Run(store, R"(
			local a, b, total = Vector3.new(1, 2, 3), Vector3.new(3, 1, 2), 0
			for _ = 1, 10000 do total += a:Cross(b):Dot(b) end
			assert(total == 0)
		)")
				? 1
				: 0
		);
	}
}

// The shape of a script's vector loop: field reads, arithmetic and a method
// call on values, with no instance in sight.
BENCH("C++ to Luau · 10000 Vector3 field reads, sums and Dot calls", 20) {
	Prepare();
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.vector.fields");
		Consume(
			Run(store, R"(
			local a, b, total = Vector3.new(1, 2, 3), Vector3.new(3, 1, 2), 0
			for _ = 1, 10000 do
				local d = a - b
				total += d.X + d.Y + d.Z + d:Dot(b)
			end
			assert(total == -30000)
		)")
				? 1
				: 0
		);
	}
}

// The other value types: fields, a draw from a stream and a curve, which every
// loop over places or colours asks for.
BENCH("C++ to Luau · 10000 Vector2, Random and NumberSequence reads", 20) {
	Prepare();
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.values");
		Consume(
			Run(store, R"(
			local a, dice, curve, total = Vector2.new(3, 4), Random.new(7), NumberSequence.new(1, 1), 0
			for _ = 1, 10000 do
				total += a.X + a.Y + curve:Evaluate(0.5)
				if dice:NextNumber() >= 1 then error('draw') end
			end
			assert(total == 80000)
		)")
				? 1
				: 0
		);
	}
}

// What a small per-actor script does each beat: read an attribute, write it
// back, read a property.
BENCH("C++ to Luau · 10000 attribute reads and writes", 20) {
	Prepare();
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.attributes");
		Consume(
			Run(store, R"(
			local part = Instance.new('Part')
			part:SetAttribute('Phase', 0)
			for _ = 1, 10000 do
				part:SetAttribute('Phase', (part:GetAttribute('Phase') :: number) + 1)
				if part.Transparency ~= 0 then part.Transparency = 0 end
			end
			assert(part:GetAttribute('Phase') == 10000)
		)")
				? 1
				: 0
		);
	}
}

// The same calls while the frame graph records, which is what a profiled
// demo run pays for each binding call on top of the call itself.
BENCH("C++ to Luau · 10000 attribute reads and writes, frame graph recording", 20) {
	Prepare();
	engine::core::FrameGraph::SetEnabled(true);
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.attributes.profiled");
		engine::core::FrameGraph::BeginFrame();
		Consume(
			Run(store, R"(
			local part = Instance.new('Part')
			part:SetAttribute('Phase', 0)
			for _ = 1, 10000 do
				part:SetAttribute('Phase', (part:GetAttribute('Phase') :: number) + 1)
				if part.Transparency ~= 0 then part.Transparency = 0 end
			end
			assert(part:GetAttribute('Phase') == 10000)
		)")
				? 1
				: 0
		);
		engine::core::FrameGraph::EndFrame();
	}
	engine::core::FrameGraph::SetEnabled(false);
}

BENCH("C++ to Luau · 10000 math.streams.axpy calls over 4 values", 20) {
	Prepare();
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.math.buffers");
		Consume(
			Run(store, R"(
			local out, x = buffer.create(16), buffer.create(16)
			buffer.writef32(x, 0, 1)
			for index = 1, 10000 do math.streams.axpy(out, 1, x, 4) end
			assert(buffer.readf32(out, 0) == 10000)
		)")
				? 1
				: 0
		);
	}
}

BENCH("C++ to Luau · 10000 signal connection lifecycles", 20) {
	Prepare();
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.signal");
		Consume(
			Run(store, R"(
			for index = 1, 10000 do
				local connection = RunService.Heartbeat:Connect(function() end)
				connection:Disconnect()
			end
		)")
				? 1
				: 0
		);
	}
}

BENCH("C++ to Luau · 10000 ParticleEmitter Emit calls and enabled tick", 20) {
	Prepare();
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.particle_emit");
		Consume(RunParticleEmitterBurst(store) ? 1 : 0);
	}
}

BENCH("C++ to Luau · NoiseGridAsync start poll end", 20) {
	Prepare();
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.compute");
		Consume(RunNoiseGrid(store) ? 1 : 0);
	}
}

// The calls that take a name and only ask: a child, an attribute and a tag that
// are there, a child that is not, and a class.
BENCH("C++ to Luau · 50000 lookups by name", 20) {
	Prepare();
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.lookups");
		Consume(
			Run(store, R"(
			local part = Instance.new('Part')
			local child = Instance.new('Part')
			child.Name = 'Handle'
			child.Parent = part
			part:SetAttribute('Phase', 1)
			part:AddTag('Tool')
			part:AddTag('Missing')
			for _ = 1, 10000 do
				if part:FindFirstChild('Handle') ~= child or part:FindFirstChild('Missing') then error('child') end
				if part:GetAttribute('Phase') ~= 1 or not part:HasTag('Tool') then error('part') end
				if not part:IsA('BasePart') then error('class') end
			end
		)")
				? 1
				: 0
		);
	}
}

// A drive that tells its paint something every tick: parts with a shader of a
// usual length, in a world that holds the shaders of a whole demo.
BENCH("C++ to Luau · 10000 SetMaterialParameter calls, 48 shaders", 20) {
	Prepare();
	(void)engine::scene::ShaderScriptClass();
	for (int pass = 0; pass < 20; pass++) {
		Store store("bench.luau.material");
		const auto runtime = MakeLuauRuntime(store);
		const bool finished = runtime->Run(R"(
			local lines = {'#pragma parameter float wetness = 0', '#pragma parameter vec3 tint = 1, 1, 1'}
			for line = 1, 200 do
				table.insert(lines, '\tcolour += texture(noise, uv * ' .. line .. '.0).rgb * 0.01;')
			end
			local text = table.concat(lines, '\n')
			for index = 1, 48 do
				local shader = Instance.new('ShaderScript')
				shader.Name = 'Paint' .. index
				shader.Source = text
				shader.Parent = game:GetService('Lighting')
			end
			local part = Instance.new('MeshPart')
			local material = Instance.new('Material')
			material.Shader = 'Paint31'
			material.Parent = part
			part.Parent = workspace
			for index = 1, 10000 do
				part:SetMaterialParameter('wetness', index / 10000)
			end
		)");
		// A script that stops early would read as a fast call.
		if (!finished) {
			throw std::runtime_error(runtime->LastError());
		}
	}
}

namespace {
	// A town that a script counts four times a second: 2,900 models under the
	// workspace, and one part that is the last of them.
	struct Counted {
		Store World{"bench.luau.children"};
		std::unique_ptr<engine::script::Runtime> Script;

		explicit Counted(engine::script::HostRole role, std::string_view body) {
			Prepare();
			(void)engine::scene::EditableMeshClass();
			(void)engine::scene::InstallServices(World);
			engine::script::RuntimeLimits limits;
			limits.Role = role;
			Script = MakeLuauRuntime(World, limits);
			Require(Script->Run(R"(
				for index = 1, 580 do
					for tree = 1, 4 do
						local model = Instance.new('Model')
						model.Name = 'Tree'
						model.Parent = workspace
					end
					local house = Instance.new('Model')
					house.Name = `House {index}`
					house.Parent = workspace
				end
				local last = Instance.new('Part')
				last.Name = 'Dungeon floor'
				last.Parent = workspace
			)"));
			Require(Script->Run(body));
		}

		void Require(bool finished) const {
			if (!finished) throw std::runtime_error(Script->LastError());
		}

		void Beat(int ticks) {
			for (int tick = 0; tick < ticks; tick++) {
				World.ClearChanges();
				World.AdvanceTick(1.0f / 60.0f);
				Require(Script->Heartbeat(1.0f / 60.0f));
			}
		}
	};

	constexpr std::string_view COUNT_HOUSES = R"(
		game:GetService('RunService').Heartbeat:Connect(function()
			local here = 0
			for _, child in workspace:GetChildren() do
				if string.sub(child.Name, 1, 6) == 'House ' then here += 1 end
			end
			if here ~= 580 then error(`{here} houses`) end
		end)
	)";
	constexpr std::string_view ASK_CLASS = R"(
		local children = workspace:GetChildren()
		game:GetService('RunService').Heartbeat:Connect(function()
			local parts = 0
			for _, child in children do
				if child:IsA('BasePart') then parts += 1 end
			end
			if parts ~= 1 then error(`{parts} parts`) end
		end)
	)";
	constexpr std::string_view MOVE_PARTS = R"(
		local parts, frames = {}, {}
		for index = 1, 2000 do
			local part = Instance.new('Part')
			part.Anchored = true
			part.Parent = workspace
			parts[index] = part
		end
		local beat = 0
		game:GetService('RunService').Heartbeat:Connect(function()
			beat += 1
			for index = 1, #parts do frames[index] = CFrame.new(index, beat, 0) end
			workspace:BulkMoveTo(parts, frames)
		end)
	)";
	constexpr std::string_view MOVE_VERTICES = R"(
		local mesh = Instance.new('EditableMesh')
		local corners = table.create(3000)
		for index = 1, 3000 do corners[index] = mesh:AddVertex(Vector3.new(index, 0, 0)) end
		local beat = 0
		game:GetService('RunService').Heartbeat:Connect(function()
			beat += 1
			for index, corner in corners do
				if not mesh:SetVertexPosition(corner, Vector3.new(index, beat, 0)) then error('no vertex') end
			end
		end)
	)";
	constexpr std::string_view FIND_LAST = R"(
		game:GetService('RunService').Heartbeat:Connect(function()
			if workspace:FindFirstChild('Dungeon floor') == nil then error('no floor') end
		end)
	)";
	constexpr std::string_view FIND_FIRST = R"(
		game:GetService('RunService').Heartbeat:Connect(function()
			if workspace:FindFirstChild('Tree') == nil then error('no tree') end
		end)
	)";
}

BENCH("C++ to Luau · names of 2900 children, as a client", 20) {
	static Counted town(engine::script::HostRole::OfClient(), COUNT_HOUSES);
	town.Beat(20);
}

BENCH("C++ to Luau · names of 2900 children, as a server", 20) {
	static Counted town(engine::script::HostRole{.Server = true}, COUNT_HOUSES);
	town.Beat(20);
}

BENCH("C++ to Luau · FindFirstChild, the last of 2900, as a client", 20) {
	static Counted town(engine::script::HostRole::OfClient(), FIND_LAST);
	town.Beat(20);
}

BENCH("C++ to Luau · FindFirstChild, the first of 2900, as a client", 20) {
	static Counted town(engine::script::HostRole::OfClient(), FIND_FIRST);
	town.Beat(20);
}

BENCH("C++ to Luau · IsA of 2900 children", 20) {
	static Counted town(engine::script::HostRole::OfClient(), ASK_CLASS);
	town.Beat(20);
}

BENCH("C++ to Luau · BulkMoveTo of 2000 parts", 20) {
	static Counted town(engine::script::HostRole{.Server = true}, MOVE_PARTS);
	town.Beat(20);
}

BENCH("C++ to Luau · 3000 SetVertexPosition calls", 20) {
	static Counted town(engine::script::HostRole{.Server = true}, MOVE_VERTICES);
	town.Beat(20);
}
