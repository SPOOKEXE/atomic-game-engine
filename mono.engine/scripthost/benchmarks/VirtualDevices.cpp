// Measures one tick of the virtual device pump under the largest burst a runtime
// may have waiting: eight devices with 32 samples each.
//
// Each case adds one kind of script callback to the one before it, so the cost of
// the pump alone is the case with no callback and the cost of a callback is the
// difference. Queueing the samples is in every case, the way a host bridge does it.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/devices/VirtualDevices.hpp>
#include <engine/script/DeviceFeed.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/VirtualDeviceService.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Bench.hpp>

#include <array>
#include <memory>
#include <stdexcept>
#include <string>

TEST_SUITE_ID("engine.scripthost.bench.virtual-devices")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::Runtime;
using engine::script::ScriptValue;
using engine::script::ValueTag;
using engine::testing::Consume;

namespace {
	constexpr size_t DEVICES = 8;
	constexpr size_t BURST = DEVICES * engine::script::MAX_PENDING_DEVICE_SAMPLES;
	static_assert(BURST == engine::script::MAX_PENDING_RUNTIME_SAMPLES);

	enum class Callbacks : size_t { None, Preprocess, PreprocessAndSignal, Count };

	ScriptValue Record(double pinch) {
		ScriptValue record(ValueTag::Map);
		ScriptValue tracked(ValueTag::True);
		tracked.Boolean = true;
		record.Entries.emplace_back("Tracked", std::move(tracked));
		for (const char *field : {"Pinch", "Grip", "X", "Y", "Z"}) {
			ScriptValue number(ValueTag::Number);
			number.Number = pinch;
			record.Entries.emplace_back(field, std::move(number));
		}
		return record;
	}

	std::string Source(Language language, Callbacks callbacks) {
		const bool luau = language == Language::Luau;
		std::string made = luau ? R"(
			local Devices = game:GetService("VirtualDeviceService")
			local Kind = Enum.VirtualDeviceValueType
			local schema = { Tracked = { Type = Kind.Boolean, Default = false } }
			for _, name in { "Pinch", "Grip", "X", "Y", "Z" } do
				schema[name] = { Type = Kind.Scalar, Default = 0 }
			end
			local hand = Devices:DefineDevice("Hand", Enum.VirtualDeviceDefinitions.Multiple, schema)
			local seen = 0
			for index = 1, 8 do
				local device = hand:CreateDevice("Hand" .. index, { ExternalSource = "source" .. index })
		)"
								: R"(
			const Devices = game.GetService("VirtualDeviceService")
			const Kind = Enum.VirtualDeviceValueType
			const schema = { Tracked: { Type: Kind.Boolean, Default: false } }
			for (const name of ["Pinch", "Grip", "X", "Y", "Z"]) {
				schema[name] = { Type: Kind.Scalar, Default: 0 }
			}
			const hand = Devices.DefineDevice("Hand", Enum.VirtualDeviceDefinitions.Multiple, schema)
			let seen = 0
			for (let index = 1; index <= 8; index++) {
				const device = hand.CreateDevice("Hand" + index, { ExternalSource: "source" + index })
		)";
		if (callbacks != Callbacks::None) {
			made += luau ? "device.PreprocessData = function(raw) return raw end\n"
						 : "device.PreprocessData = (raw) => raw\n";
		}
		if (callbacks == Callbacks::PreprocessAndSignal) {
			made += luau ? "device.OnDataReceived:Connect(function(sample) seen += sample.Pinch end)\n"
						 : "device.OnDataReceived.Connect((sample) => { seen += sample.Pinch })\n";
		}
		return made + (luau ? "end\n" : "}\n");
	}

	struct Fixture {
		Store World{"bench.virtual-devices"};
		std::unique_ptr<Runtime> Scripts;
		double Step = 0.0;

		Fixture(Language language, Callbacks callbacks) {
			engine::script::RuntimeLimits limits;
			limits.Role.Server = false;
			limits.Role.Client = true;
			Scripts = engine::script::MakeRuntime(World, language, limits);
			if (Scripts == nullptr || !Scripts->Run(Source(language, callbacks))) {
				throw std::runtime_error(Scripts ? Scripts->LastError() : "no script runtime");
			}
		}

		// Queues `perDevice` samples for every device and runs one tick.
		//
		// @return How many samples were taken.
		size_t Tick(size_t perDevice) {
			size_t taken = 0;
			for (size_t sample = 0; sample < perDevice; sample++) {
				// A different value each time, so every sample is a change.
				Step = Step >= 1.0 ? 0.0 : Step + 1.0 / 1024.0;
				for (size_t device = 1; device <= DEVICES; device++) {
					engine::script::DeviceFeedSample line;
					line.Source = "source" + std::to_string(device);
					line.Data = Record(Step);
					const auto refused = engine::script::FeedDevice(World, std::move(line), "bench");
					taken += refused == engine::scene::VirtualDeviceRefusal::None ? 1 : 0;
				}
			}
			World.ClearChanges();
			World.AdvanceTick(1.0f / 60.0f);
			if (!Scripts->Heartbeat(1.0f / 60.0f)) throw std::runtime_error(Scripts->LastError());
			World.FlushSignals();
			if (taken != perDevice * DEVICES) throw std::runtime_error("a sample was refused");
			return taken;
		}
	};

	Fixture &World(Language language, Callbacks callbacks) {
		static std::array<std::unique_ptr<Fixture>, 2 * static_cast<size_t>(Callbacks::Count)> made;
		const size_t index = static_cast<size_t>(callbacks) * 2 + (language == Language::Luau ? 0 : 1);
		if (made[index] == nullptr) {
			engine::scene::EnsureClassTree();
			engine::scene::RegisterSceneComponents();
			engine::script::RegisterScriptComponents();
			made[index] = std::make_unique<Fixture>(language, callbacks);
		}
		return *made[index];
	}
}

BENCH("Luau tick with eight idle devices", 1) {
	Consume(World(Language::Luau, Callbacks::None).Tick(0));
}

BENCH("JavaScript tick with eight idle devices", 1) {
	Consume(World(Language::JavaScript, Callbacks::None).Tick(0));
}

BENCH_PER_ITEM("Luau burst, no callback", BURST) {
	Consume(World(Language::Luau, Callbacks::None).Tick(engine::script::MAX_PENDING_DEVICE_SAMPLES));
}

BENCH_PER_ITEM("JavaScript burst, no callback", BURST) {
	Consume(World(Language::JavaScript, Callbacks::None).Tick(engine::script::MAX_PENDING_DEVICE_SAMPLES));
}

BENCH_PER_ITEM("Luau burst, PreprocessData", BURST) {
	Consume(World(Language::Luau, Callbacks::Preprocess).Tick(engine::script::MAX_PENDING_DEVICE_SAMPLES));
}

BENCH_PER_ITEM("JavaScript burst, PreprocessData", BURST) {
	Consume(
		World(Language::JavaScript, Callbacks::Preprocess).Tick(engine::script::MAX_PENDING_DEVICE_SAMPLES)
	);
}

BENCH_PER_ITEM("Luau burst, PreprocessData and OnDataReceived", BURST) {
	Consume(
		World(Language::Luau, Callbacks::PreprocessAndSignal).Tick(engine::script::MAX_PENDING_DEVICE_SAMPLES)
	);
}

BENCH_PER_ITEM("JavaScript burst, PreprocessData and OnDataReceived", BURST) {
	Consume(World(Language::JavaScript, Callbacks::PreprocessAndSignal)
				.Tick(engine::script::MAX_PENDING_DEVICE_SAMPLES));
}
