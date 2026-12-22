// `VirtualDeviceService` through both script languages.
//
// `engine.scene.virtual-devices` holds the registry's own rules. What is here is
// what a script sees: the order of the signals, what a callback may do, what one
// runtime may do to another's device, and what is left when a runtime ends.
//
// A script keeps a log in the name of a folder, so one expected text serves both
// languages.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/devices/VirtualDeviceTrace.hpp>
#include <engine/scene/devices/VirtualDevices.hpp>
#include <engine/script/DeviceFeed.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/VirtualDeviceService.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

TEST_SUITE_ID("engine.scripthost.virtualdevices")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::Runtime;
using engine::script::RuntimeLimits;

namespace {
	RuntimeLimits ClientLimits() {
		RuntimeLimits limits;
		limits.Role.Server = false;
		limits.Role.Client = true;
		return limits;
	}

	Store Fresh(const char *name) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		engine::script::RegisterScriptComponents();
		return Store(name);
	}

	// The names every script here starts with.
	constexpr std::string_view LUAU_START = R"(
		local Devices = game:GetService("VirtualDeviceService")
		local Kind = Enum.VirtualDeviceValueType
		local log = ""
		-- A client may name only what it made.
		local sheet = Instance.new("Folder")
		sheet.Parent = workspace
		local function say(text) log = log .. text .. ";" sheet.Name = log end
		local schema = {
			Tracked = { Type = Kind.Boolean, Default = false },
			Pinch = { Type = Kind.Scalar, Default = 0, Min = 0, Max = 1 },
			Tip = { Type = Kind.Vector3, Default = Vector3.zero, Optional = true, Space = "camera" },
		}
	)";
	constexpr std::string_view JS_START = R"(
		const Devices = game.GetService("VirtualDeviceService")
		const Kind = Enum.VirtualDeviceValueType
		let log = ""
		const sheet = Instance.new("Folder")
		sheet.Parent = workspace
		const say = (text) => { log += text + ";"; sheet.Name = log }
		const schema = {
			Tracked: { Type: Kind.Boolean, Default: false },
			Pinch: { Type: Kind.Scalar, Default: 0, Min: 0, Max: 1 },
			Tip: { Type: Kind.Vector3, Default: Vector3.new(0, 0, 0), Optional: true, Space: "camera" },
		}
	)";

	// One world with a client runtime in the language asked for.
	struct Bench {
		Store World;
		std::unique_ptr<Runtime> Scripts;
		Language Which;

		Bench(const char *name, Language language, const RuntimeLimits &limits = ClientLimits())
			: World(Fresh(name)), Scripts(engine::script::MakeRuntime(World, language, limits)),
			  Which(language) {
			REQUIRE(Scripts != nullptr);
		}

		void Run(std::string_view luau, std::string_view javascript) {
			const bool first = Which == Language::Luau;
			// JavaScript shares one global scope, so each chunk is a function.
			const std::string source =
				first ? std::string(LUAU_START) + std::string(luau)
					  : "(() => {" + std::string(JS_START) + std::string(javascript) + "})()";
			const bool ran = Scripts->Run(source);
			INFO(Scripts->LastError());
			REQUIRE(ran);
		}

		// One tick. A handler that failed is reported and does not stop the test.
		std::string Beat(int ticks = 1) {
			std::string failed;
			for (int tick = 0; tick < ticks; tick++) {
				World.ClearChanges();
				World.AdvanceTick(World.Time().Delta);
				if (!Scripts->Heartbeat(World.Time().Delta) && failed.empty()) failed = Scripts->LastError();
				World.FlushSignals();
			}
			return failed;
		}

		std::string Log() const {
			std::string log;
			World.EachChild(engine::scene::WorkspaceOf(World), [&](engine::ecs::Entity child) {
				const std::string name(World.InstanceNameOf(child).Text());
				if (name.ends_with(';')) log += name;
			});
			return log;
		}

		const engine::scene::VirtualDeviceRegistry &Registry() {
			return engine::scene::EnsureVirtualDevices(World);
		}
	};

	constexpr Language LANGUAGES[] = {Language::Luau, Language::JavaScript};
}

TEST_CASE("a device's signals arrive in one order in both languages", "[scripting][virtualdevices]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Bench bench("virtualdevices_order", language);
		bench.Run(
			R"(
			local hand = Devices:DefineDevice("Hand", Enum.VirtualDeviceDefinitions.Multiple, schema)
			local left = hand:CreateDevice("Left", { StaleAfterTicks = 3 })
			assert(left.PreprocessData == nil)
			left.PreprocessData = function(raw, source)
				if raw.skip then return nil end
				if raw.fail then error("bad packet") end
				return { Tracked = raw.on, Pinch = raw.pinch }
			end
			assert(left.PreprocessData ~= nil)
			Devices.OnDeviceConnected:Connect(function(device, about)
				say("connected " .. device.Name .. " " .. about.Definition)
				assert(device == left and not device.IsProducer)
			end)
			Devices.OnDeviceDisconnected:Connect(function(device, reason, about)
				say("disconnected " .. device.Name .. " " .. reason .. " " .. tostring(about.Cancelled))
			end)
			left.OnStatusChanged:Connect(function(status, reason) say("status " .. status.Name .. " " .. reason) end)
			local again = true
			left.OnDataReceived:Connect(function(sample, about)
				say("data " .. sample.Pinch .. " " .. (about.SourceSequence or "-"))
				-- What a handler pushes waits for the next tick.
				if again then again = false left:PushData({ on = true, pinch = 1 }) end
			end)
			left.OnValueChanged:Connect(function(field, now, before)
				say(field .. " " .. tostring(before) .. ">" .. tostring(now))
			end)
			left.OnError:Connect(function(info) say("error " .. info.Reason) end)
			-- Queued and nothing more: no callback runs inside the call.
			local queued, why = left:PushData({ on = true, pinch = 0.5 }, { SourceSequence = 7 })
			assert(queued == true and why == nil)
			left:PushData({ on = true, pinch = 0.5 }, { SourceSequence = 7 })
			left:PushData({ on = true, pinch = 0.5 }, { SourceSequence = 8 })
			left:PushData({ skip = true })
			left:PushData({ fail = true })
			left:PushData({ on = true, pinch = 9 })
			assert(left:GetLatestSample() == nil and left:GetValue("Pinch") == 0)
			say("pushed")
		)",
			R"(
			const hand = Devices.DefineDevice("Hand", Enum.VirtualDeviceDefinitions.Multiple, schema)
			const left = hand.CreateDevice("Left", { StaleAfterTicks: 3 })
			const must = (ok) => { if (!ok) throw new Error("expected") }
			must(left.PreprocessData === null)
			left.PreprocessData = (raw, source) => {
				if (raw.skip) return null
				if (raw.fail) throw new Error("bad packet")
				return { Tracked: raw.on, Pinch: raw.pinch }
			}
			must(left.PreprocessData !== null)
			Devices.OnDeviceConnected.Connect((device, about) => {
				say("connected " + device.Name + " " + about.Definition)
				must(device.Equals(left) && !device.IsProducer)
			})
			Devices.OnDeviceDisconnected.Connect((device, reason, about) => {
				say("disconnected " + device.Name + " " + reason + " " + about.Cancelled)
			})
			left.OnStatusChanged.Connect((status, reason) => say("status " + status.Name + " " + reason))
			let again = true
			left.OnDataReceived.Connect((sample, about) => {
				say("data " + sample.Pinch + " " + (about.SourceSequence ?? "-"))
				if (again) { again = false; left.PushData({ on: true, pinch: 1 }) }
			})
			left.OnValueChanged.Connect((field, now, before) => say(field + " " + before + ">" + now))
			left.OnError.Connect((info) => say("error " + info.Reason))
			const [queued, why] = left.PushData({ on: true, pinch: 0.5 }, { SourceSequence: 7 })
			must(queued === true && why === null)
			left.PushData({ on: true, pinch: 0.5 }, { SourceSequence: 7 })
			left.PushData({ on: true, pinch: 0.5 }, { SourceSequence: 8 })
			left.PushData({ skip: true })
			left.PushData({ fail: true })
			left.PushData({ on: true, pinch: 9 })
			must(left.GetLatestSample() === null && left.GetValue("Pinch") === 0)
			say("pushed")
		)"
		);
		CHECK(bench.Log() == "pushed;");

		CHECK(bench.Beat() == "");
		const std::string first = "pushed;connected Left Hand;status Connected FirstData;data 0.5 7;"
								  "Pinch 0>0.5;Tracked false>true;data 0.5 8;"
								  "error PreprocessFailed;error OutOfRange;";
		CHECK(bench.Log() == first);

		const std::string second = first + "data 1 -;Pinch 0.5>1;";
		CHECK(bench.Beat() == "");
		CHECK(bench.Log() == second);

		// Three ticks of silence, then nothing more to say.
		CHECK(bench.Beat(5) == "");
		CHECK(
			bench.Log() == second + "disconnected Left TimedOut true;status Stale TimedOut;Pinch 1>0;"
									"Tracked true>false;"
		);

		const auto &counted = bench.Registry().Devices()[0].Diagnostics;
		CHECK(counted.Accepted == 3);
		CHECK(counted.Rejected == 2);
		CHECK(counted.Dropped == 1);
		CHECK(counted.Reordered == 1);
	}
}

TEST_CASE("a second runtime sees one registry and may only read", "[scripting][virtualdevices]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Bench bench("virtualdevices_two", language);
		const Language other = language == Language::Luau ? Language::JavaScript : Language::Luau;
		Bench second("virtualdevices_unused", other);
		second.Scripts = engine::script::MakeRuntime(bench.World, other, ClientLimits());

		bench.Run(
			R"(
			local wheel = Devices:DefineDevice("Wheel", Enum.VirtualDeviceDefinitions.Singleton, schema)
			local device = wheel:CreateDevice()
			device:PushData({ Tracked = true, Pinch = 0.25 })
		)",
			R"(
			const wheel = Devices.DefineDevice("Wheel", Enum.VirtualDeviceDefinitions.Singleton, schema)
			const device = wheel.CreateDevice()
			device.PushData({ Tracked: true, Pinch: 0.25 })
		)"
		);
		second.Run(
			R"(
			local wheel = Devices:DefineDevice("Wheel", Enum.VirtualDeviceDefinitions.Singleton, schema)
			local made, why = pcall(function() return wheel:CreateDevice("Another") end)
			say(tostring(made) .. " " .. string.match(why, "AlreadyExists") )
			local seen = Devices:GetDevice("Wheel")
			assert(#Devices:GetDevices() == 1 and Devices:GetDevices({ Definition = "Hand" })[1] == nil)
			assert(Devices:GetDefinitions()[1].Name == "Wheel" and Devices:GetDefinition("Hand") == nil)
			assert(#Devices:GetDefinition("Wheel").Fields == 3)
			assert(Devices:GetDefinition("Wheel").Fields[2].Space == "camera")
			for _, write in {
				function() seen:PushData({}) end,
				function() seen:Disconnect() end,
				function() seen:Destroy() end,
				function() seen.PreprocessData = function() end end,
				function() wheel:Destroy() end,
				function() Devices:GetDefinition("Wheel"):CreateDevice("X") end,
			} do
				local worked, refused = pcall(write)
				assert(not worked and (string.find(refused, "NotOwner")), refused)
			end
			seen.OnDataReceived:Connect(function(sample) say("saw " .. sample.Pinch .. " " .. seen:GetValue("Pinch")) end)
		)",
			R"(
			const must = (ok) => { if (!ok) throw new Error("expected") }
			const wheel = Devices.DefineDevice("Wheel", Enum.VirtualDeviceDefinitions.Singleton, schema)
			try { wheel.CreateDevice("Another") } catch (why) {
				say("false " + String(why).match("AlreadyExists")[0])
			}
			const seen = Devices.GetDevice("Wheel")
			must(Devices.GetDevices().length === 1 && Devices.GetDevices({ Definition: "Hand" }).length === 0)
			must(Devices.GetDefinitions()[0].Name === "Wheel" && Devices.GetDefinition("Hand") === null)
			must(Devices.GetDefinition("Wheel").Fields.length === 3)
			must(Devices.GetDefinition("Wheel").Fields[1].Space === "camera")
			for (const write of [
				() => seen.PushData({}),
				() => seen.Disconnect(),
				() => seen.Destroy(),
				() => { seen.PreprocessData = () => {} },
				() => wheel.Destroy(),
				() => Devices.GetDefinition("Wheel").CreateDevice("X"),
			]) {
				let refused = ""
				try { write() } catch (why) { refused = String(why) }
				must(refused.includes("NotOwner"))
			}
			seen.OnDataReceived.Connect((sample) => say("saw " + sample.Pinch + " " + seen.GetValue("Pinch")))
		)"
		);
		CHECK(bench.Log() == "false AlreadyExists;");
		CHECK(bench.Beat() == "");
		CHECK(second.Scripts->Heartbeat(bench.World.Time().Delta));
		CHECK(bench.Log() == "false AlreadyExists;saw 0.25 0.25;");

		// The owner's end is the device's end, and the other runtime hears nothing false.
		// Any thread may end a runtime, so the world finds out at its next pump.
		std::thread([&] { bench.Scripts.reset(); }).join();
		CHECK(second.Scripts->Heartbeat(bench.World.Time().Delta));
		CHECK(bench.Registry().Devices().empty());
		CHECK(bench.Registry().Definitions().size() == 1);
		second.Scripts.reset();
		engine::script::ReapEndedRuntimes(bench.World);
		CHECK(bench.Registry().Definitions().empty());
	}
}

TEST_CASE("limits refuse with a stable word and queue nothing", "[scripting][virtualdevices]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Bench bench("virtualdevices_limits", language);
		bench.Run(
			R"(
			local function fields(count)
				local out = {}
				for index = 1, count do out["Field" .. index] = { Type = "Scalar" } end
				return out
			end
			local Multiple = Enum.VirtualDeviceDefinitions.Multiple
			local wide = Devices:DefineDevice("Wide", Multiple, fields(32))
			local made, why = pcall(function() Devices:DefineDevice("Wider", Multiple, fields(33)) end)
			assert(not made and string.find(why, "InvalidSchema"))
			made, why = pcall(function() Devices:DefineDevice("Odd", Multiple, { A = { Type = "Scalar", Mim = 1 } }) end)
			assert(not made and string.find(why, "has no 'Mim'"))
			local device = wide:CreateDevice("One")
			local function try(raw) local _, reason = device:PushData(raw) say(reason or "queued") end
			local deep = {}
			for _ = 1, 8 do deep = { deep } end
			try(deep)
			local many = {}
			for index = 1, 1025 do many[index] = 1 end
			try(many)
			try(string.rep("x", 65536))
			try({ workspace })
			try({ print })
			local kept = {}
			for index = 1, 32 do kept["Field" .. index] = index end
			for _ = 1, 32 do assert(device:PushData(kept)) end
			-- The table a producer keeps is not the sample that waits.
			kept.Field1 = 99
			try(kept)
			-- Six devices of 32 and two of 32 more fill the runtime's 256.
			local big = string.rep("x", 60000)
			local other = wide:CreateDevice("Two")
			local count = 0
			while other:PushData(big) do count = count + 1 end
			say(count .. " " .. other:GetDiagnostics().LastRefusal)
			device.OnDataReceived:Once(function(sample)
				say("first " .. sample.Field1 .. " " .. sample.Field32)
				local changed = pcall(function() sample.Field1 = 5 end)
				say(tostring(changed) .. " " .. device:GetLatestSample().Field1)
			end)
		)",
			R"(
			const must = (ok) => { if (!ok) throw new Error("expected") }
			const refusal = (body) => { try { body() } catch (why) { return String(why) } return "" }
			const fields = (count) => {
				const out = {}
				for (let index = 1; index <= count; index++) out["Field" + index] = { Type: "Scalar" }
				return out
			}
			const Multiple = Enum.VirtualDeviceDefinitions.Multiple
			const wide = Devices.DefineDevice("Wide", Multiple, fields(32))
			must(refusal(() => Devices.DefineDevice("Wider", Multiple, fields(33))).includes("InvalidSchema"))
			must(refusal(() => Devices.DefineDevice("Odd", Multiple, { A: { Type: "Scalar", Mim: 1 } }))
				.includes("has no 'Mim'"))
			const device = wide.CreateDevice("One")
			const attempt = (raw) => say(device.PushData(raw)[1] ?? "queued")
			let deep = {}
			for (let level = 0; level < 8; level++) deep = [deep]
			attempt(deep)
			attempt(new Array(1025).fill(1))
			attempt("x".repeat(65536))
			attempt([workspace])
			attempt([() => {}])
			const kept = {}
			for (let index = 1; index <= 32; index++) kept["Field" + index] = index
			for (let count = 0; count < 32; count++) must(device.PushData(kept)[0])
			kept.Field1 = 99
			attempt(kept)
			const big = "x".repeat(60000)
			const other = wide.CreateDevice("Two")
			let count = 0
			while (other.PushData(big)[0]) count++
			say(count + " " + other.GetDiagnostics().LastRefusal)
			device.OnDataReceived.Once((sample) => {
				say("first " + sample.Field1 + " " + sample.Field32)
				const changed = (() => { "use strict"; try { sample.Field1 = 5; return true } catch { return false } })()
				say(changed + " " + device.GetLatestSample().Field1)
			})
		)"
		);
		CHECK(
			bench.Log() ==
			"TooDeep;TooManyEntries;SampleTooLarge;UnsupportedValue;UnsupportedValue;QueueFull;"
			"17 RuntimeBytesFull;"
		);
		(void)bench.Beat();
		CHECK(bench.Log().ends_with("RuntimeBytesFull;first 1 32;false 1;"));
		CHECK(bench.Registry().Devices()[0].Diagnostics.Accepted == 32);
	}
}

TEST_CASE(
	"destroying a device in a handler ends its delivery and nothing else", "[scripting][virtualdevices]"
) {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Bench bench("virtualdevices_destroy", language);
		bench.Run(
			R"(
			local hand = Devices:DefineDevice("Hand", Enum.VirtualDeviceDefinitions.Multiple, schema)
			local left, right = hand:CreateDevice("Left"), hand:CreateDevice("Right")
			left.OnDataReceived:Connect(function() say("one") left:Destroy() left:Destroy() end)
			left.OnDataReceived:Connect(function() say("never") end)
			left.OnValueChanged:Connect(function() say("never") end)
			left.OnStatusChanged:Connect(function(status) say(status.Name) end)
			right.OnDataReceived:Connect(function() say("right") end)
			for _ = 1, 2 do
				left:PushData({ Tracked = true, Pinch = 0 })
				right:PushData({ Tracked = false, Pinch = 0 })
			end
			task.delay(0.1, function()
				local pushed, why = left:PushData({})
				say(tostring(pushed) .. " " .. why .. " " .. left:GetStatus().Status.Name .. " " .. left.Name)
				local fresh = hand:CreateDevice("Left")
				say(tostring(fresh == left) .. " " .. #Devices:GetDevices())
				assert(not pcall(function() hand:Destroy() end))
				fresh:Destroy() right:Destroy() hand:Destroy()
				say(tostring(#Devices:GetDefinitions()))
			end)
		)",
			R"(
			const must = (ok) => { if (!ok) throw new Error("expected") }
			const hand = Devices.DefineDevice("Hand", Enum.VirtualDeviceDefinitions.Multiple, schema)
			const left = hand.CreateDevice("Left"), right = hand.CreateDevice("Right")
			left.OnDataReceived.Connect(() => { say("one"); left.Destroy(); left.Destroy() })
			left.OnDataReceived.Connect(() => say("never"))
			left.OnValueChanged.Connect(() => say("never"))
			left.OnStatusChanged.Connect((status) => say(status.Name))
			right.OnDataReceived.Connect(() => say("right"))
			for (let count = 0; count < 2; count++) {
				left.PushData({ Tracked: true, Pinch: 0 })
				right.PushData({ Tracked: false, Pinch: 0 })
			}
			task.delay(0.1, () => {
				const [pushed, why] = left.PushData({})
				say(pushed + " " + why + " " + left.GetStatus().Status.Name + " " + left.Name)
				const fresh = hand.CreateDevice("Left")
				say(fresh.Equals(left) + " " + Devices.GetDevices().length)
				let refused = false
				try { hand.Destroy() } catch { refused = true }
				must(refused)
				fresh.Destroy(); right.Destroy(); hand.Destroy()
				say(String(Devices.GetDefinitions().length))
			})
		)"
		);
		CHECK(bench.Beat() == "");
		CHECK(bench.Log() == "Connected;one;Destroyed;right;right;");
		CHECK(bench.Beat(10) == "");
		CHECK(bench.Log() == "Connected;one;Destroyed;right;right;false Destroyed Destroyed Left;false 2;0;");
	}
}

TEST_CASE("one failing handler or callback leaves the rest working", "[scripting][virtualdevices]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Bench bench("virtualdevices_isolation", language);
		bench.Run(
			R"(
			local hand = Devices:DefineDevice("Hand", Enum.VirtualDeviceDefinitions.Multiple, schema)
			local left, right = hand:CreateDevice("Left"), hand:CreateDevice("Right")
			left.OnDataReceived:Connect(function() error("broken handler") end)
			left.OnDataReceived:Connect(function() say("left") end)
			left.OnError:Connect(function() error("broken error handler") end)
			right.OnDataReceived:Connect(function(sample) say("right " .. sample.Pinch) end)
			left:PushData({ Tracked = true, Pinch = 5 })
			left:PushData({ Tracked = true, Pinch = 0 })
			right:PushData({ Tracked = true, Pinch = 0 })
			-- A callback replaced by a handler counts from the next tick.
			right.OnDataReceived:Once(function()
				right.PreprocessData = function(raw) raw.Pinch = 1 return raw end
			end)
			right:PushData({ Tracked = true, Pinch = 0.5 })
			task.delay(0.02, function() right:PushData({ Tracked = true, Pinch = 0 }) end)
		)",
			R"(
			const hand = Devices.DefineDevice("Hand", Enum.VirtualDeviceDefinitions.Multiple, schema)
			const left = hand.CreateDevice("Left"), right = hand.CreateDevice("Right")
			left.OnDataReceived.Connect(() => { throw new Error("broken handler") })
			left.OnDataReceived.Connect(() => say("left"))
			left.OnError.Connect(() => { throw new Error("broken error handler") })
			right.OnDataReceived.Connect((sample) => say("right " + sample.Pinch))
			left.PushData({ Tracked: true, Pinch: 5 })
			left.PushData({ Tracked: true, Pinch: 0 })
			right.PushData({ Tracked: true, Pinch: 0 })
			right.OnDataReceived.Once(() => {
				right.PreprocessData = (raw) => { raw.Pinch = 1; return raw }
			})
			right.PushData({ Tracked: true, Pinch: 0.5 })
			task.delay(0.02, () => right.PushData({ Tracked: true, Pinch: 0 }))
		)"
		);
		CHECK(bench.Beat().find("broken error handler") != std::string::npos);
		CHECK(bench.Log() == "left;right 0;right 0.5;");
		CHECK(bench.Registry().Devices()[0].Diagnostics.Rejected == 1);
		(void)bench.Beat(5);
		CHECK(bench.Log() == "left;right 0;right 0.5;right 1;");
	}
}

TEST_CASE("losing focus releases a device and needs fresh data", "[scripting][virtualdevices]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Bench bench("virtualdevices_focus", language);
		engine::scene::InputState input;
		input.Focused = true;
		bench.World.SetResource(input);
		bench.Run(
			R"(
			local pad = Devices:DefineDevice("Pad", Enum.VirtualDeviceDefinitions.Singleton, schema):CreateDevice()
			pad.OnValueChanged:Connect(function(field, now, before, about)
				say(field .. " " .. tostring(now) .. " " .. tostring(about.Cancelled) .. " " .. (about.Reason or "-"))
			end)
			game:GetService("RunService").Heartbeat:Connect(function()
				local _, why = pad:PushData({ Tracked = true, Pinch = 0 })
				if why then say(why) end
			end)
		)",
			R"(
			const pad = Devices.DefineDevice("Pad", Enum.VirtualDeviceDefinitions.Singleton, schema).CreateDevice()
			pad.OnValueChanged.Connect((field, now, before, about) => {
				say(field + " " + now + " " + about.Cancelled + " " + (about.Reason ?? "-"))
			})
			game.GetService("RunService").Heartbeat.Connect(() => {
				const [, why] = pad.PushData({ Tracked: true, Pinch: 0 })
				if (why) say(why)
			})
		)"
		);
		CHECK(bench.Beat(3) == "");
		CHECK(bench.Log() == "Tracked true false FirstData;");
		bench.World.ResourceMutable<engine::scene::InputState>()->Focused = false;
		CHECK(bench.Beat(2) == "");
		const std::string lost =
			"Tracked true false FirstData;Tracked false true FocusLost;NotFocused;NotFocused;";
		CHECK(bench.Log() == lost);
		bench.World.ResourceMutable<engine::scene::InputState>()->Focused = true;
		CHECK(bench.Beat() == "");
		CHECK(bench.Log() == lost);
		CHECK(bench.Beat() == "");
		CHECK(bench.Log() == lost + "Tracked true false Recovered;");
	}
}

TEST_CASE("a server script gets a device only for itself", "[scripting][virtualdevices]") {
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		RuntimeLimits limits;
		limits.Role.Server = true;
		limits.Role.Client = false;
		Bench bench("virtualdevices_server", language, limits);
		bench.Run(
			R"(
			local bot = Devices:DefineDevice("Bot", Enum.VirtualDeviceDefinitions.Singleton, schema)
			local made, why = pcall(function() bot:CreateDevice() end)
			assert(not made and string.find(why, "ServerLocal"))
			local device = bot:CreateDevice(nil, { ServerLocal = true })
			say(tostring(device:GetStatus().ServerLocal))
		)",
			R"(
			const bot = Devices.DefineDevice("Bot", Enum.VirtualDeviceDefinitions.Singleton, schema)
			let refused = ""
			try { bot.CreateDevice() } catch (why) { refused = String(why) }
			if (!refused.includes("ServerLocal")) throw new Error(refused)
			const device = bot.CreateDevice(null, { ServerLocal: true })
			say(String(device.GetStatus().ServerLocal))
		)"
		);
		CHECK(bench.Log() == "true;");
		const auto client = engine::script::MakeRuntime(bench.World, Language::Luau, ClientLimits());
		REQUIRE(client->Run(
			"local d = game:GetService('VirtualDeviceService')\n"
			"assert(#d:GetDevices() == 0 and d:GetDevice('Bot') == nil and #d:GetDefinitions() == 0)\n"
		));
	}
}

TEST_CASE("a handler of a device may not wait and a callback may not loop", "[scripting][virtualdevices]") {
	RuntimeLimits limits = ClientLimits();
	limits.StepBudget = 200'000;
	Bench bench("virtualdevices_budget", Language::Luau, limits);
	bench.Run(
		R"(
		local hand = Devices:DefineDevice("Hand", Enum.VirtualDeviceDefinitions.Multiple, schema)
		local left = hand:CreateDevice("Left")
		left.OnDataReceived:Connect(function() task.wait(1) say("waited") end)
		left.OnDataReceived:Connect(function() task.spawn(function() task.wait(0) say("later") end) end)
		left:PushData({ Tracked = true, Pinch = 0 })
		task.delay(0.1, function()
			left.PreprocessData = function() while true do end end
			left:PushData({ Tracked = false, Pinch = 1 })
		end)
	)",
		""
	);
	CHECK(bench.Beat().find("cannot wait") != std::string::npos);
	CHECK(bench.Beat(2) == "");
	CHECK(bench.Log() == "later;");
	(void)bench.Beat(10);
	const auto &device = bench.Registry().Devices()[0];
	CHECK(device.Diagnostics.LastRefusal == engine::scene::VirtualDeviceRefusal::PreprocessFailed);
	CHECK(device.Diagnostics.Accepted == 1);
	CHECK(bench.Beat() == "");
}

TEST_CASE("a recorded run replays without its producer in both languages", "[scripting][virtualdevices]") {
	constexpr std::string_view LUAU = R"(
		local hand = Devices:DefineDevice("Hand", Enum.VirtualDeviceDefinitions.Multiple, schema)
		local left = hand:CreateDevice("Left", { StaleAfterTicks = 3, ExternalSource = "left" })
		left.PreprocessData = function(raw)
			if raw.skip then return nil end
			return { Tracked = raw.on, Pinch = raw.pinch }
		end
		Devices.OnDeviceDisconnected:Connect(function(_, reason) say("gone " .. reason) end)
		left.OnDataReceived:Connect(function(sample, about)
			-- The device is as this sample left it, also when more came on the tick.
			say(sample.Pinch .. " " .. left:GetValue("Pinch") .. " " .. tostring(about.SourceSequence))
		end)
		left.OnValueChanged:Connect(function(field, now) say(field .. ">" .. tostring(now)) end)
	)";
	constexpr std::string_view JAVASCRIPT = R"(
		const hand = Devices.DefineDevice("Hand", Enum.VirtualDeviceDefinitions.Multiple, schema)
		const left = hand.CreateDevice("Left", { StaleAfterTicks: 3, ExternalSource: "left" })
		left.PreprocessData = (raw) => raw.skip ? null : { Tracked: raw.on, Pinch: raw.pinch }
		Devices.OnDeviceDisconnected.Connect((_, reason) => say("gone " + reason))
		left.OnDataReceived.Connect((sample, about) =>
			say(sample.Pinch + " " + left.GetValue("Pinch") + " " + about.SourceSequence))
		left.OnValueChanged.Connect((field, now) => say(field + ">" + now))
	)";
	for (const Language language : LANGUAGES) {
		CAPTURE(static_cast<int>(language));
		Bench lived("virtualdevices_lived", language);
		engine::scene::VirtualDeviceRecorder recorder;
		lived.Run(LUAU, JAVASCRIPT);
		recorder.Start(lived.Registry(), lived.World.Time().Tick);
		// Fed the way a program outside the engine does.
		const auto feed = [](Store &world, int sequence, std::string_view data) {
			engine::script::DeviceFeedLine line;
			std::string reason;
			REQUIRE(
				engine::script::ReadDeviceFeedLine(
					R"({"type":"sample","source":"left","sequence":)" + std::to_string(sequence) +
						R"(,"data":)" + std::string(data) + "}",
					line,
					reason
				)
			);
			return engine::script::FeedDevice(
				world, std::move(std::get<engine::script::DeviceFeedSample>(line)), "one"
			);
		};
		const auto push = [&](int sequence, std::string_view data) {
			REQUIRE(feed(lived.World, sequence, data) == engine::scene::VirtualDeviceRefusal::None);
		};
		const auto beat = [&](int ticks = 1) {
			for (int tick = 0; tick < ticks; tick++) {
				CHECK(lived.Beat().empty());
				recorder.Follow(lived.Registry());
			}
		};
		push(1, R"({"on":true,"pinch":0.25})");
		push(2, R"({"on":true,"pinch":0.5})");
		push(3, R"({"skip":true})");
		beat();
		push(4, R"({"on":true,"pinch":0.75})");
		// Silent until it goes stale, and back.
		beat(6);
		push(5, R"({"on":true,"pinch":1})");
		beat(2);
		const std::string log = lived.Log();
		CHECK(log.find("0.25 0.25 1;") != std::string::npos);
		CHECK(log.find("gone TimedOut;") != std::string::npos);
		const auto trace = recorder.Finish(lived.World.Time().Tick);
		CHECK(trace.Entries.size() == 5);

		Bench again("virtualdevices_again", language);
		again.Run(LUAU, JAVASCRIPT);
		engine::scene::PlayVirtualDeviceTrace(again.World, trace);
		// The window is behind another one, which this run's trace knows nothing of.
		engine::scene::InputState away;
		away.Focused = false;
		again.World.SetResource(away);
		// Live data stays out until the trace is over.
		CHECK(feed(again.World, 1, "{}") == engine::scene::VirtualDeviceRefusal::Replaying);
		CHECK(again.Beat(static_cast<int>(trace.Ticks)).empty());
		CHECK(again.Log() == log);
		// Then the world's own rules hold again, and its window is still behind.
		CHECK(again.Beat().empty());
		CHECK(engine::scene::PlayingDeviceTrace(again.World) == nullptr);
		CHECK(again.Log().substr(log.size()).starts_with("gone FocusLost;"));
	}
}
