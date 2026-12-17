#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <memory>

TEST_SUITE_ID("engine.scripthost.bindables")
TEST_DEPENDS("engine.script.instanceshim")

using namespace engine;

namespace {
	struct Host {
		ecs::Store Store{"bindables"};
		std::unique_ptr<script::Runtime> Runtime;

		explicit Host(script::Language language) {
			(void)script::ScriptClass();
			scene::InstallServices(Store);
			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfServer();
			Runtime = script::MakeRuntime(Store, language, limits);
		}

		void Run(const char *luau, const char *js) {
			const bool ran = Runtime->Run(Runtime->Which() == script::Language::Luau ? luau : js);
			INFO(Runtime->LastError());
			REQUIRE(ran);
			for (int beat = 0; beat < 8; beat++) {
				Store.AdvanceTick(1.0f / 60.0f);
				const bool beaten = Runtime->Heartbeat(1.0f / 60.0f);
				INFO(Runtime->LastError());
				REQUIRE(beaten);
			}
			CHECK(Store.FindFirstRoot("done") != ecs::NULL_ENTITY);
		}
	};
}

TEST_CASE("a BindableEvent carries values, and tables as copies", "[script][bindable]") {
	Host host(GENERATE(script::Language::Luau, script::Language::JavaScript));
	host.Run(
		R"(
		local event = Instance.new("BindableEvent")
		local sent = { Name = "a", Deep = { At = Vector3.new(1, 2, 3) }, Act = function() return 7 end }
		local calls = 0
		event.Event:Connect(function(record, item, hole, last)
			calls += 1
			assert(record ~= sent and record.Deep ~= sent.Deep and record.Deep.At == sent.Deep.At)
			assert(record.Act() == 7 and item == Enum.Material.Neon and hole == nil and last == event)
			record.Name = "changed"
		end)
		event:Fire(sent, Enum.Material.Neon, nil, event)
		event:Fire(sent, Enum.Material.Neon, nil, event)
		local loop = {}
		loop.Self = loop
		local ok, why = pcall(event.Fire, event, loop)
		assert(not ok and string.find(why, "Fire: argument 1 is refused", 1, true), tostring(why))
		-- A handler that fires its own event ends in an error, not a crash.
		local again = Instance.new("BindableEvent")
		local depth = 0
		again.Event:Connect(function() depth += 1 pcall(again.Fire, again) end)
		again:Fire()
		task.defer(function()
			assert(sent.Name == "a" and calls == 2 and depth > 1 and depth <= 64)
			Instance.new("Part").Name = "done"
		end)
	)",
		R"(
		const event = Instance.new("BindableEvent");
		const sent = { Name: "a", Deep: { At: Vector3.new(1, 2, 3) }, Act: () => 7 };
		const check = (held, what) => { if (!held) throw new Error(what); };
		let calls = 0;
		event.Event.Connect((record, item, hole, last) => {
			calls++;
			check(record !== sent && record.Deep !== sent.Deep && record.Deep.At.Equals(sent.Deep.At), "copy");
			check(record.Act() === 7 && item === Enum.Material.Neon && hole === null && last.Equals(event), "tail");
			record.Name = "changed";
		});
		event.Fire(sent, Enum.Material.Neon, null, event);
		event.Fire(sent, Enum.Material.Neon, null, event);
		const loop = {};
		loop.Self = loop;
		let why = "";
		try { event.Fire(loop); } catch (error) { why = String(error); }
		check(why.includes("Fire: argument 1 is refused"), why);
		const again = Instance.new("BindableEvent");
		let depth = 0;
		again.Event.Connect(() => { depth++; try { again.Fire(); } catch {} });
		again.Fire();
		task.defer(() => {
			check(sent.Name === "a" && calls === 2 && depth > 1 && depth <= 64, "depth " + depth);
			Instance.new("Part").Name = "done";
		});
	)"
	);
}

TEST_CASE("a BindableFunction answers now, later, or with its error", "[script][bindable]") {
	Host host(GENERATE(script::Language::Luau, script::Language::JavaScript));
	host.Run(
		R"(
		local ask = Instance.new("BindableFunction")
		local ok, why = pcall(ask.Invoke, ask)
		assert(not ok and string.find(why, "has no OnInvoke callback", 1, true), tostring(why))
		ask.OnInvoke = function(what, value)
			if what == "fail" then error("no such thing") end
			if what == "later" then task.wait() end
			if what == "later failure" then task.wait() error("too late") end
			return value, { What = what }
		end
		assert(not pcall(function() return ask.OnInvoke end))
		assert(not pcall(function() ask.OnInvoke = 5 end))
		-- An answer that does not wait comes back on the main thread at once.
		local value, record = ask:Invoke("now", UDim2.fromScale(1, 2))
		assert(value == UDim2.fromScale(1, 2) and record.What == "now")
		task.spawn(function()
			local late, about = ask:Invoke("later", 5)
			assert(late == 5 and about.What == "later")
			for what, text in { fail = "no such thing", ["later failure"] = "too late" } do
				local held, reason = pcall(function() return ask:Invoke(what) end)
				assert(not held and string.find(reason, text, 1, true), tostring(reason))
			end
			ask.OnInvoke = nil
			assert(not pcall(ask.Invoke, ask))
			Instance.new("Part").Name = "done"
		end)
	)",
		R"(
		const ask = Instance.new("BindableFunction");
		const check = (held, what) => { if (!held) throw new Error(what); };
		const refused = (act) => { try { act(); } catch (error) { return String(error); } return ""; };
		const tick = () => new Promise((done) => task.defer(done));
		check(refused(() => ask.Invoke()).includes("has no OnInvoke callback"), "no callback");
		ask.OnInvoke = (what, value) => {
			if (what === "fail") throw new Error("no such thing");
			if (what === "later") return tick().then(() => ({ What: what, Value: value }));
			if (what === "later failure") return tick().then(() => { throw new Error("too late"); });
			return { What: what, Value: value };
		};
		check(refused(() => ask.OnInvoke) !== "" && refused(() => { ask.OnInvoke = 5; }) !== "", "readable");
		(async () => {
			const now = await ask.Invoke("now", UDim2.fromScale(1, 2));
			check(now.What === "now" && now.Value.Y.Scale === 2, "now");
			check((await ask.Invoke("later", 5)).Value === 5, "later");
			for (const [what, text] of [["fail", "no such thing"], ["later failure", "too late"]]) {
				let reason = "";
				try { await ask.Invoke(what); } catch (error) { reason = String(error); }
				check(reason.includes(text), reason);
			}
			ask.OnInvoke = null;
			check(refused(() => ask.Invoke()) !== "", "cleared");
			Instance.new("Part").Name = "done";
		})();
	)"
	);
}

TEST_CASE("a RayValue holds a ray and nothing else", "[script][bindable]") {
	Host host(GENERATE(script::Language::Luau, script::Language::JavaScript));
	host.Run(
		R"(
		local value = Instance.new("RayValue")
		value.Value = Ray.new(Vector3.new(1, 2, 3), Vector3.new(0, 1, 0))
		assert(value.Value == Ray.new(Vector3.new(1, 2, 3), Vector3.new(0, 1, 0)))
		assert(not pcall(function() value.Value = Vector3.new(1, 2, 3) end))
		assert(not pcall(value.SetAttribute, value, "Aim", value.Value))
		Instance.new("Part").Name = "done"
	)",
		R"(
		const value = Instance.new("RayValue");
		const refused = (act) => { try { act(); } catch { return true; } return false; };
		value.Value = Ray.new(Vector3.new(1, 2, 3), Vector3.new(0, 1, 0));
		if (value.Value.Origin.Z !== 3 || value.Value.Direction.Y !== 1) throw new Error("another ray");
		if (!refused(() => { value.Value = Vector3.new(1, 2, 3); })) throw new Error("a vector was taken");
		if (!refused(() => value.SetAttribute("Aim", value.Value))) throw new Error("an attribute took it");
		Instance.new("Part").Name = "done";
	)"
	);
}

TEST_CASE("an attribute gives back the EnumItem it was set to", "[script][attribute]") {
	Host host(GENERATE(script::Language::Luau, script::Language::JavaScript));
	host.Run(
		R"(
		local part = Instance.new("Part")
		part:SetAttribute("Look", Enum.Material.Neon)
		assert(part:GetAttribute("Look") == Enum.Material.Neon)
		assert(part:GetAttributes().Look == Enum.Material.Neon)
		Instance.new("Part").Name = "done"
	)",
		R"(
		const part = Instance.new("Part");
		part.SetAttribute("Look", Enum.Material.Neon);
		if (part.GetAttribute("Look") !== Enum.Material.Neon) throw new Error("another value");
		if (part.GetAttributes().Look !== Enum.Material.Neon) throw new Error("another value in the list");
		Instance.new("Part").Name = "done";
	)"
	);
}
