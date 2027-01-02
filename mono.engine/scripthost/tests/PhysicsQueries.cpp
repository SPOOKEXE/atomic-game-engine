// The world queries and the `PhysicsService` contact surface, in both VMs.
//
// Each case runs one script per language over the same parts, because both
// install the same rows and a difference between them is the bug worth
// catching.

#include "e2e/ScriptWorld.hpp"

#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/materials/SurfaceTable.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>

TEST_SUITE_ID("engine.scripthost.physicsqueries")

using engine::core::Name;
using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;
using engine::script::Runtime;
using namespace engine::scripthost::e2e;

namespace {
	// A world with physics and one script runtime.
	struct World {
		Store Rows{"physicsqueries"};
		engine::ecs::Scheduler Scheduler;
		Language Speaks;
		std::unique_ptr<Runtime> Scripts;

		explicit World(Language language) : Speaks(language) {
			engine::scene::RegisterSceneClasses();
			engine::physics::RegisterPhysicsComponents();
			engine::physics::PreparePhysicsWorld(Rows);
			engine::scene::PrepareGravity(Rows);
			engine::scene::RegisterGravitySystem(Scheduler);
			engine::physics::RegisterPhysicsSystems(Scheduler);
			Scripts = MakeRuntime(Rows, language);
			REQUIRE(Scripts != nullptr);
		}

		void Run(const char *luau, const char *js) {
			MustRunNoted(*Scripts, Speaks, Speaks == Language::Luau ? luau : js);
		}

		// The physics step and then the barrier that tells scripts about it.
		void Step(int ticks = 1) {
			for (int tick = 0; tick < ticks; tick++) {
				Scheduler.Tick(Rows, 1.0f / 60.0f);
				REQUIRE(Scripts->Heartbeat(1.0f / 60.0f));
				Rows.FlushSignals();
			}
		}
	};
} // namespace

TEST_CASE("both languages cast, overlap and batch with one filter", "[scripting][physics][query]") {
	for (const auto language : {Language::Luau, Language::JavaScript}) {
		World world(language);
		world.Run(
			R"(
			local function block(name, x, size, touching)
				local part = Instance.new('Part')
				part.Name, part.Anchored, part.Size = name, true, size
				part.Position = Vector3.new(x, 0, 0)
				if touching == false then part.CanCollide = false end
				part.Parent = workspace
				return part
			end
			block('Near', 10, Vector3.new(2, 2, 2)).Material = 'Wood'
			block('Zone', 15, Vector3.new(2, 2, 2), false)
			block('Far', 20, Vector3.new(2, 2, 2)).SurfaceName = 'game.ice'
			)",
			R"(
			const block = (name, x, size, touching) => {
				const part = Instance.new('Part');
				part.Name = name; part.Anchored = true; part.Size = size;
				part.Position = Vector3.new(x, 0, 0);
				if (touching === false) part.CanCollide = false;
				part.Parent = workspace;
				return part;
			};
			block('Near', 10, Vector3.new(2, 2, 2)).Material = 'Wood';
			block('Zone', 15, Vector3.new(2, 2, 2), false);
			block('Far', 20, Vector3.new(2, 2, 2)).SurfaceName = 'game.ice';
			)"
		);
		engine::physics::SyncBroadphase(world.Rows);
		world.Run(
			R"(
			local here, along = Vector3.zero, Vector3.new(50, 0, 0)
			local function names(hits)
				local out = {}
				for _, hit in hits do
					local part = if typeof(hit) == 'table' then hit.Instance else hit
					table.insert(out, part.Name)
				end
				return table.concat(out, ',')
			end
			local params = RaycastParams.new()
			assert(params.FilterType == 'Exclude' and params.Triggers == 'Include' and params.Purpose == 'Any')
			assert(names(workspace:RaycastAll(here, along, params)) == 'Near,Zone,Far')
			assert(params.Truncated == false)
			params.MaxParts = 2
			assert(names(workspace:RaycastAll(here, along, params)) == 'Near,Zone')
			assert(params.Truncated == true)
			params.MaxParts = 100

			params.Triggers = 'Exclude'
			params.FilterDescendantsInstances = { workspace.Near }
			assert(#params.FilterDescendantsInstances == 1)
			local far = workspace:Raycast(here, along, params)
			assert(far.Instance == workspace.Far and far.Material == 'game.ice' and far.StartsInside == false)
			params.FilterType = 'Include'
			assert(workspace:Raycast(here, along, params).Material == 'Wood')
			params.FilterDescendantsInstances = {}
			assert(workspace:Raycast(here, along, params) == nil, 'including nothing finds nothing')

			-- Where each shape's leading face lands.
			local ball = workspace:Spherecast(here, 1, along)
			assert(ball.Instance == workspace.Near and math.abs(ball.Distance - 8) < 0.01, ball.Distance)
			local box = workspace:Blockcast(CFrame.new(0, 0, 0), Vector3.new(2, 2, 2), along)
			assert(math.abs(box.Distance - 8) < 0.01)
			local pill = workspace:Capsulecast(CFrame.new(0, 0, 0), 0.5, 3, along)
			assert(math.abs(pill.Distance - 8.5) < 0.01)
			local own = workspace:Shapecast(workspace.Near, along)
			assert(own.Instance == workspace.Zone and math.abs(own.Distance - 3) < 0.01)

			assert(names(workspace:OverlapCapsule(CFrame.new(10, 0, 0), 1, 4)) == 'Near')
			assert(names(workspace:GetPartBoundsInRadius(Vector3.new(20, 0, 0), 1)) == 'Far')
			assert(#workspace:GetPartsInPart(workspace.Near) == 0)
			local near = workspace:GetClosestPoint(Vector3.new(6, 0, 0), 20)
			assert(near.Instance == workspace.Near and math.abs(near.Distance - 3) < 0.01)
			assert(workspace:GetClosestPoint(Vector3.new(10.5, 0, 0), 20).Distance < 0)
			assert(workspace:GetMaterialAt(Vector3.new(20, 0, 0)) == 'game.ice')
			assert(workspace:GetMaterialAt(here) == nil)

			-- A batch answers what the single calls answer, in order.
			local origins, directions = {}, {}
			for index = 1, 300 do
				origins[index] = Vector3.new(0, index % 3 - 1 + index / 1000, 0)
				directions[index] = if index % 5 == 0 then Vector3.new(0, 9, 0) else along
			end
			local rays = workspace:RaycastBatch(origins, directions)
			local balls = workspace:SpherecastBatch(origins, 0.5, directions)
			assert(#rays == 300 and #balls == 300)
			for index = 1, 300 do
				for _, pair in {
					{ rays[index], workspace:Raycast(origins[index], directions[index]) },
					{ balls[index], workspace:Spherecast(origins[index], 0.5, directions[index]) },
				} do
					local many, one = pair[1], pair[2]
					assert((many == false) == (one == nil), index)
					if one then
						assert(many.Instance == one.Instance and many.Distance == one.Distance)
						assert(many.Position == one.Position and many.Normal == one.Normal)
					end
				end
			end
			local lists = workspace:OverlapSphereBatch({ Vector3.new(10, 0, 0), here, Vector3.new(17.5, 0, 0) }, 2)
			assert(#lists == 3 and names(lists[1]) == 'Near' and #lists[2] == 0 and #lists[3] == 2)

			local function refused(text, body)
				local ok, why = pcall(body)
				assert(not ok and string.find(tostring(why), text, 1, true), text .. ': ' .. tostring(why))
			end
			local many = table.create(4097, here)
			refused('at most 4096', function() workspace:RaycastBatch(many, many) end)
			refused('the same length', function() workspace:RaycastBatch({ here }, { here, here }) end)
			local greedy = RaycastParams.new()
			greedy.MaxParts = 65536
			refused('lower params.MaxParts', function()
				workspace:OverlapSphereBatch({ here, here }, 1, greedy)
			end)
			refused('FilterType must be one of', function() params.FilterType = 'Whitelist' end)
			refused('read-only', function() params.Truncated = false end)
			refused('no member', function() params.Typo = 1 end)
			refused('not a registered collision group', function() params.CollisionGroup = 'Typo' end)
			refused('the radius', function() workspace:OverlapSphere(here, -1) end)
			)",
			R"(
			const check = (truth, what) => { if (!truth) throw new Error(what); };
			const close = (a, b, what) => check(Math.abs(a - b) < 0.01, what + ' was ' + a);
			const here = Vector3.new(0, 0, 0), along = Vector3.new(50, 0, 0);
			const names = (hits) => hits.map((hit) => (hit.Instance ?? hit).Name).join(',');
			const params = RaycastParams.new();
			check(params.FilterType === 'Exclude' && params.Triggers === 'Include', 'defaults');
			check(names(workspace.RaycastAll(here, along, params)) === 'Near,Zone,Far', 'all');
			check(params.Truncated === false, 'not truncated');
			params.MaxParts = 2;
			check(names(workspace.RaycastAll(here, along, params)) === 'Near,Zone', 'two');
			check(params.Truncated === true, 'truncated');
			params.MaxParts = 100;

			params.Triggers = 'Exclude';
			params.FilterDescendantsInstances = [workspace.FindFirstChild('Near')];
			check(params.FilterDescendantsInstances.length === 1, 'the filter reads back');
			const far = workspace.Raycast(here, along, params);
			check(far.Instance.Name === 'Far' && far.Material === 'game.ice', 'far');
			check(far.StartsInside === false, 'outside');
			params.FilterType = 'Include';
			check(workspace.Raycast(here, along, params).Material === 'Wood', 'including');
			params.FilterDescendantsInstances = [];
			check(workspace.Raycast(here, along, params) === null, 'including nothing finds nothing');

			const level = CFrame.new(0, 0, 0);
			close(workspace.Spherecast(here, 1, along).Distance, 8, 'ball');
			close(workspace.Blockcast(level, Vector3.new(2, 2, 2), along).Distance, 8, 'box');
			close(workspace.Capsulecast(level, 0.5, 3, along).Distance, 8.5, 'pill');
			const own = workspace.Shapecast(workspace.FindFirstChild('Near'), along);
			check(own.Instance.Name === 'Zone', 'never itself');
			close(own.Distance, 3, 'own');

			check(names(workspace.OverlapCapsule(CFrame.new(10, 0, 0), 1, 4)) === 'Near', 'capsule');
			check(workspace.GetPartsInPart(workspace.FindFirstChild('Near')).length === 0, 'in part');
			close(workspace.GetClosestPoint(Vector3.new(6, 0, 0), 20).Distance, 3, 'closest');
			check(workspace.GetMaterialAt(Vector3.new(20, 0, 0)) === 'game.ice', 'material');
			check(workspace.GetMaterialAt(here) === null, 'open air');

			const origins = [], directions = [];
			for (let index = 1; index <= 300; index++) {
				origins.push(Vector3.new(0, (index % 3) - 1 + index / 1000, 0));
				directions.push(index % 5 === 0 ? Vector3.new(0, 9, 0) : along);
			}
			const rays = workspace.RaycastBatch(origins, directions);
			const balls = workspace.SpherecastBatch(origins, 0.5, directions);
			check(rays.length === 300 && balls.length === 300, 'one answer each');
			for (let index = 0; index < 300; index++) {
				for (const [many, one] of [
					[rays[index], workspace.Raycast(origins[index], directions[index])],
					[balls[index], workspace.Spherecast(origins[index], 0.5, directions[index])],
				]) {
					check((many === false) === (one === null), 'miss ' + index);
					if (one) check(many.Distance === one.Distance && many.Position.Y === one.Position.Y, 'same');
				}
			}
			const lists = workspace.OverlapSphereBatch([Vector3.new(10, 0, 0), here, Vector3.new(17.5, 0, 0)], 2);
			check(names(lists[0]) === 'Near' && lists[1].length === 0 && lists[2].length === 2, 'lists');

			const refused = (text, body) => {
				let message = '';
				try { body(); } catch (error) { message = String(error); }
				check(message.includes(text), text + ': ' + message);
			};
			const many = new Array(4097).fill(here);
			refused('at most 4096', () => workspace.RaycastBatch(many, many));
			refused('the same length', () => workspace.RaycastBatch([here], [here, here]));

			// Reading one argument runs script that resizes another. The results
			// are sized by the count taken first, so the call has to notice.
			const shrinks = [here, here], cut = [along, along];
			Object.defineProperty(shrinks, 0, { get() { cut.length = 0; return here; } });
			refused('changed while they were read', () => workspace.RaycastBatch(shrinks, cut));
			const shrinksToo = [here, here], cutToo = [along, along];
			Object.defineProperty(shrinksToo, 0, { get() { cutToo.length = 0; return here; } });
			refused('changed while they were read', () => workspace.SpherecastBatch(shrinksToo, 0.5, cutToo));
			const greedy = RaycastParams.new();
			greedy.MaxParts = 65536;
			refused('lower params.MaxParts', () => workspace.OverlapSphereBatch([here, here], 1, greedy));
			refused('FilterType must be one of', () => { params.FilterType = 'Whitelist'; });
			refused('read-only', () => { params.Truncated = false; });
			refused('not a registered collision group', () => { params.CollisionGroup = 'Typo'; });
			refused('the radius', () => workspace.OverlapSphere(here, -1));
			)"
		);
	}
}

TEST_CASE("both languages set surfaces, rules and pairs, and hear contacts", "[scripting][physics]") {
	for (const auto language : {Language::Luau, Language::JavaScript}) {
		World world(language);
		world.Run(
			R"(
			local service = game:GetService('PhysicsService')
			service:SetSurface('game.ice', { Friction = 0.02, StaticFriction = 0.05, FrictionCombine = 'Minimum',
				FrictionPriority = 3, SurfaceVelocity = Vector3.new(2, 0, 0) })
			local ice = service:GetSurface('game.ice')
			assert(ice.Name == 'game.ice' and math.abs(ice.StaticFriction - 0.05) < 1e-6)
			assert(ice.FrictionCombine == 'Minimum' and ice.FrictionPriority == 3 and ice.RestitutionCombine == 'Maximum')
			assert(ice.SurfaceVelocity == Vector3.new(2, 0, 0) and service:GetSurface('game.none') == nil)
			service:SetSurface('game.copy', ice)
			service:SetContactRule({ First = 'game.ice', Second = 'game.crate', OneWay = true })
			service:SetContactRule({ Match = 'CollisionGroup', Second = 'Default', Restitution = 0.5 })
			local rules = service:GetContactRules()
			assert(#rules == 2 and rules[1].OneWay and rules[2].First == nil and rules[2].Restitution == 0.5)
			assert(service:RemoveContactRule(rules[2]) and not service:RemoveContactRule(rules[2]))
			assert(service:RemoveContactRule(rules[1]) and service:RemoveSurface('game.copy'))

			local function refused(text, body)
				local ok, why = pcall(body)
				assert(not ok and string.find(tostring(why), text, 1, true), text .. ': ' .. tostring(why))
			end
			refused("no field 'Fricton'", function() service:SetSurface('a', { Fricton = 1 }) end)
			refused('Friction must be a number', function() service:SetSurface('a', { Friction = 'high' }) end)
			refused('Restitution from 0 to 1', function() service:SetSurface('a', { Restitution = 2 }) end)
			refused('one of', function() service:SetSurface('a', { FrictionCombine = 'Most' }) end)
			refused('needs a Second', function() service:SetContactRule({ First = 'a' }) end)
			refused('1 to 100', function() service:SetSurface(string.rep('x', 101), {}) end)

			local function part(name, position, size)
				local made = Instance.new('Part')
				made.Name, made.Size, made.Position = name, size, position
				made.Anchored = false
				made.Parent = workspace
				return made
			end
			local floor = part('Floor', Vector3.new(0, -0.5, 0), Vector3.new(40, 1, 40))
			floor.Anchored, floor.SurfaceName = true, 'game.ice'
			local zone = part('Zone', Vector3.new(0, 3, 0), Vector3.new(4, 1, 4))
			zone.Anchored, zone.CanCollide = true, false
			local crate = part('Crate', Vector3.new(0, 5, 0), Vector3.new(1, 1, 1))
			crate.Material = 'Wood'
			local ghost = part('Ghost', Vector3.new(0, 3, 0), Vector3.new(1, 1, 1))
			service:SetPartsCollidable(ghost, floor, false)
			service:SetPartsCollidable(ghost, crate, false)
			assert(not service:PartsAreCollidable(floor, ghost) and service:PartsAreCollidable(floor, crate))
			assert(service:GetPairFilter(ghost, floor) ~= service:GetPairFilter(crate, floor))
			refused('', function() service:SetPartsCollidable(ghost, ghost, false) end)

			service:SetContactEvents(crate, { Persisted = true, ImpulseThreshold = 0.5 })
			local asked = service:GetContactEvents(crate)
			assert(asked.Began and asked.Persisted and asked.ImpulseThreshold == 0.5)
			service:SetQueryPassThrough(zone, { Camera = true })
			assert(service:GetQueryPassThrough(zone).Camera and not service:GetQueryPassThrough(zone).Aim)

			crate.Touched:Connect(function(other) note('touched ' .. other.Name) end)
			crate.TouchEnded:Connect(function(other) note('left ' .. other.Name) end)
			zone.Touched:Connect(function(other) note('zone ' .. other.Name) end)
			ghost.Touched:Connect(function(other) note('ghost ' .. other.Name) end)
			service.ContactBegan:Connect(function(contact)
				if contact.Part0 == floor or contact.Part1 == floor then
					local other = if contact.Part0 == floor then contact.Material1 else contact.Material0
					assert(not contact.Overlap and other == 'Wood')
					assert(math.abs(contact.Normal.Y) > 0.99 and math.abs(contact.Position.Y) < 0.1)
					assert(math.abs(contact.RelativeVelocity.Y) > 5 and contact.NormalImpulse > 0)
					note('landed')
				elseif contact.Overlap then
					note('entered')
				end
			end)
			service.ContactImpact:Connect(function() note('impact') end)
			service.ContactPersisted:Once(function() note('persisted') end)
			service.ContactEnded:Connect(function(contact)
				assert(contact.Normal == nil)
				note('ended')
			end)
			)",
			R"(
			const check = (truth, what) => { if (!truth) throw new Error(what); };
			const service = game.GetService('PhysicsService');
			service.SetSurface('game.ice', { Friction: 0.02, StaticFriction: 0.05, FrictionCombine: 'Minimum',
				FrictionPriority: 3, SurfaceVelocity: Vector3.new(2, 0, 0) });
			const ice = service.GetSurface('game.ice');
			check(ice.Name === 'game.ice' && Math.abs(ice.StaticFriction - 0.05) < 1e-6, 'static');
			check(ice.FrictionCombine === 'Minimum' && ice.FrictionPriority === 3, 'combine');
			check(ice.SurfaceVelocity.X === 2 && service.GetSurface('game.none') === null, 'velocity');
			service.SetSurface('game.copy', ice);
			service.SetContactRule({ First: 'game.ice', Second: 'game.crate', OneWay: true });
			service.SetContactRule({ Match: 'CollisionGroup', Second: 'Default', Restitution: 0.5 });
			const rules = service.GetContactRules();
			check(rules.length === 2 && rules[0].OneWay && rules[1].Restitution === 0.5, 'rules');
			check(service.RemoveContactRule(rules[1]) && !service.RemoveContactRule(rules[1]), 'removed once');
			check(service.RemoveContactRule(rules[0]) && service.RemoveSurface('game.copy'), 'removed');

			const refused = (text, body) => {
				let message = '';
				try { body(); } catch (error) { message = String(error); }
				check(message !== '' && message.includes(text), text + ': ' + message);
			};
			refused("no field 'Fricton'", () => service.SetSurface('a', { Fricton: 1 }));
			refused('Restitution from 0 to 1', () => service.SetSurface('a', { Restitution: 2 }));
			refused('needs a Second', () => service.SetContactRule({ First: 'a' }));

			const part = (name, position, size) => {
				const made = Instance.new('Part');
				made.Name = name; made.Size = size; made.Position = position;
				made.Anchored = false;
				made.Parent = workspace;
				return made;
			};
			const floor = part('Floor', Vector3.new(0, -0.5, 0), Vector3.new(40, 1, 40));
			floor.Anchored = true; floor.SurfaceName = 'game.ice';
			const zone = part('Zone', Vector3.new(0, 3, 0), Vector3.new(4, 1, 4));
			zone.Anchored = true; zone.CanCollide = false;
			const crate = part('Crate', Vector3.new(0, 5, 0), Vector3.new(1, 1, 1));
			crate.Material = 'Wood';
			const ghost = part('Ghost', Vector3.new(0, 3, 0), Vector3.new(1, 1, 1));
			service.SetPartsCollidable(ghost, floor, false);
			service.SetPartsCollidable(ghost, crate, false);
			check(!service.PartsAreCollidable(floor, ghost) && service.PartsAreCollidable(floor, crate), 'pairs');
			check(service.GetPairFilter(ghost, floor) !== service.GetPairFilter(crate, floor), 'reasons');
			refused('', () => service.SetPartsCollidable(ghost, ghost, false));

			service.SetContactEvents(crate, { Persisted: true, ImpulseThreshold: 0.5 });
			const asked = service.GetContactEvents(crate);
			check(asked.Began && asked.Persisted && asked.ImpulseThreshold === 0.5, 'asked');
			service.SetQueryPassThrough(zone, { Camera: true });
			check(service.GetQueryPassThrough(zone).Camera && !service.GetQueryPassThrough(zone).Aim, 'through');

			crate.Touched.Connect((other) => note('touched ' + other.Name));
			crate.TouchEnded.Connect((other) => note('left ' + other.Name));
			zone.Touched.Connect((other) => note('zone ' + other.Name));
			ghost.Touched.Connect((other) => note('ghost ' + other.Name));
			service.ContactBegan.Connect((contact) => {
				const floors = contact.Part0.Name === 'Floor' || contact.Part1.Name === 'Floor';
				if (floors) {
					const other = contact.Part0.Name === 'Floor' ? contact.Material1 : contact.Material0;
					check(!contact.Overlap && other === 'Wood', 'the crate landed');
					check(Math.abs(contact.Normal.Y) > 0.99 && Math.abs(contact.Position.Y) < 0.1, 'where');
					check(Math.abs(contact.RelativeVelocity.Y) > 5 && contact.NormalImpulse > 0, 'how hard');
					note('landed');
				} else if (contact.Overlap) {
					note('entered');
				}
			});
			service.ContactImpact.Connect(() => note('impact'));
			service.ContactPersisted.Once(() => note('persisted'));
			service.ContactEnded.Connect((contact) => {
				check(contact.Normal === undefined, 'nothing left to measure');
				note('ended');
			});
			)"
		);
		world.Rows.FlushSignals();
		world.Step(90);
		INFO(Log(world.Rows));
		INFO(world.Scripts->LastError());
		// Through the zone and onto the floor; the ghost fell through both.
		CHECK(Heard(world.Rows, "touched Zone") == 1);
		CHECK(Heard(world.Rows, "left Zone") == 1);
		CHECK(Heard(world.Rows, "touched Floor") == 1);
		CHECK(Heard(world.Rows, "landed") == 1);
		CHECK(Heard(world.Rows, "impact") == 1);
		CHECK(Heard(world.Rows, "persisted") == 1);
		CHECK(Heard(world.Rows, "zone Crate") == 1);
		CHECK(Heard(world.Rows, "zone Ghost") == 1);
		CHECK(Heard(world.Rows, "ghost Floor") == 0);
		CHECK(Heard(world.Rows, "ghost Crate") == 0);
		CHECK(Heard(world.Rows, "entered") == 2);
		CHECK(Heard(world.Rows, "left Floor") == 0);

		// A handler destroying the floor it heard of ends the touch once, with
		// the floor's name still there to read.
		world.Run(
			"game:GetService('PhysicsService').ContactPersisted:Once(function() workspace.Floor:Destroy() "
			"end)",
			"game.GetService('PhysicsService').ContactPersisted.Once(() => {"
			" workspace.FindFirstChild('Floor').Destroy(); });"
		);
		world.Rows.FlushSignals();
		world.Step(5);
		INFO(Log(world.Rows));
		INFO(world.Scripts->LastError());
		CHECK(Heard(world.Rows, "left Floor") == 1);
		CHECK(Heard(world.Rows, "ended") == 3);

		// A replica's surfaces and rules are the server's.
		world.Rows.SetAdoptOnly(true);
		CHECK_FALSE(world.Scripts->Run(
			language == Language::Luau ? "game:GetService('PhysicsService'):"
										 "SetSurface('a', { Friction = 1 })"
									   : "game.GetService('PhysicsService')."
										 "SetSurface('a', { Friction: 1 });"
		));
		CHECK(world.Scripts->LastError().find("set by the server") != std::string::npos);
	}
}

TEST_CASE("both languages bake a wall, break it and hear what struck it", "[scripting][physics]") {
	for (const auto language : {Language::Luau, Language::JavaScript}) {
		World world(language);
		world.Run(
			R"(
			local service = game:GetService('PhysicsService')
			local function part(name, position, size, anchored)
				local made = Instance.new('Part')
				made.Name, made.Size, made.Position, made.Anchored = name, size, position, anchored
				made.Parent = workspace
				return made
			end
			local floor = part('Floor', Vector3.new(0, -0.5, 0), Vector3.new(40, 1, 40), true)
			local whole = part('Whole', Vector3.new(0, 1, 0), Vector3.new(4, 2, 0.5), true)
			whole.BreakImpulse = 2
			local wall = Instance.new('BreakGroup')
			wall.DebrisLifetime = 30
			wall.Parent = workspace
			assert(not pcall(function() wall:BakePieces(whole, Vector3.new(0, 1, 1), floor) end))
			assert(not pcall(function() wall:BakePieces(whole, Vector3.new(60, 60, 1), floor) end))
			assert(wall:BakePieces(whole, Vector3.new(4, 2, 1), floor) == 8)
			assert(not pcall(function() wall:BreakPiece(floor) end))

			service:SetDestructionLimits({ PiecesPerTick = 100 })
			assert(service:GetDestructionLimits().PiecesPerTick == 100)
			assert(service:GetDestructionLimits().FallenPieces == 1024)
			assert(not pcall(function() service:SetDestructionLimits({ PiecesPerTick = 0 / 0 }) end))
			assert(not pcall(function() service:SetDestructionLimits({ FallenPieces = 1e9 }) end))

			local ball = part('Ball', Vector3.new(0.5, 1.5, 3), Vector3.new(0.5, 0.5, 0.5), false)
			ball:SetLinearVelocity(Vector3.new(0, 0, -12))
			service.PartStruck:Connect(function(news)
				if news.Other ~= ball then return end
				assert(news.Part.Parent == wall and not news.Part.Anchored)
				assert(news.Impulse >= 2 and news.Speed > 11 and news.Energy > 10 and news.Direction.Z < -0.9)
				note('struck')
			end)
			local shelf = part('Shelf', Vector3.new(10, 3, 0), Vector3.new(3, 0.5, 3), true)
			shelf.BreakStress, shelf.BreakStressTime = 1, 0.5
			part('Weight', Vector3.new(10, 3.76, 0), Vector3.new(1, 1, 1), false)
			service.PartStressed:Connect(function(news)
				assert(news.Part == shelf and news.Force >= 1 and news.Seconds >= 0.49 and shelf.Anchored)
				note('stressed')
			end)
			)",
			R"(
			const check = (truth, what) => { if (!truth) throw new Error(what); };
			const refused = (what, body) => {
				let threw = false;
				try { body(); } catch (error) { threw = true; }
				check(threw, what);
			};
			const service = game.GetService('PhysicsService');
			const part = (name, position, size, anchored) => {
				const made = Instance.new('Part');
				made.Name = name; made.Size = size; made.Position = position; made.Anchored = anchored;
				made.Parent = workspace;
				return made;
			};
			const floor = part('Floor', Vector3.new(0, -0.5, 0), Vector3.new(40, 1, 40), true);
			const whole = part('Whole', Vector3.new(0, 1, 0), Vector3.new(4, 2, 0.5), true);
			whole.BreakImpulse = 2;
			const wall = Instance.new('BreakGroup');
			wall.DebrisLifetime = 30;
			wall.Parent = workspace;
			refused('no pieces', () => wall.BakePieces(whole, Vector3.new(0, 1, 1), floor));
			refused('too many', () => wall.BakePieces(whole, Vector3.new(60, 60, 1), floor));
			check(wall.BakePieces(whole, Vector3.new(4, 2, 1), floor) === 8, 'baked');
			refused('not a piece', () => wall.BreakPiece(floor));

			service.SetDestructionLimits({ PiecesPerTick: 100 });
			check(service.GetDestructionLimits().PiecesPerTick === 100, 'set');
			check(service.GetDestructionLimits().FallenPieces === 1024, 'kept');
			refused('not a number', () => service.SetDestructionLimits({ PiecesPerTick: NaN }));
			refused('too large', () => service.SetDestructionLimits({ FallenPieces: 1e9 }));

			const ball = part('Ball', Vector3.new(0.5, 1.5, 3), Vector3.new(0.5, 0.5, 0.5), false);
			ball.SetLinearVelocity(Vector3.new(0, 0, -12));
			service.PartStruck.Connect((news) => {
				if (news.Other.Name !== 'Ball') return;
				check(news.Part.Parent.Name === wall.Name && !news.Part.Anchored, 'let go');
				check(news.Impulse >= 2 && news.Speed > 11 && news.Energy > 10 && news.Direction.Z < -0.9, 'how hard');
				note('struck');
			});
			const shelf = part('Shelf', Vector3.new(10, 3, 0), Vector3.new(3, 0.5, 3), true);
			shelf.BreakStress = 1; shelf.BreakStressTime = 0.5;
			part('Weight', Vector3.new(10, 3.76, 0), Vector3.new(1, 1, 1), false);
			service.PartStressed.Connect((news) => {
				check(news.Part.Name === 'Shelf' && news.Force >= 1 && news.Seconds >= 0.49 && shelf.Anchored, 'held');
				note('stressed');
			});
			)"
		);
		world.Rows.FlushSignals();
		world.Step(60);
		INFO(Log(world.Rows));
		INFO(world.Scripts->LastError());
		CHECK(Heard(world.Rows, "struck") >= 1);
		CHECK(Heard(world.Rows, "stressed") == 1);
	}
}
