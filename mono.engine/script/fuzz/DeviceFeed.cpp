// Hostile lines from a device producer, and hostile recordings of what devices did.
// Whatever is accepted keeps its promises, and the queue behind the reader never goes
// over its limits. An input that begins as a recording does is read as one.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/devices/VirtualDeviceTrace.hpp>
#include <engine/scene/devices/VirtualDevices.hpp>
#include <engine/script/DeviceFeed.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/script/VirtualDeviceService.hpp>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string_view>

using namespace engine;

namespace {
	void Require(bool condition) {
		if (!condition) std::abort();
	}

	constexpr scene::VirtualDeviceOwner OWNER{1, {}};

	// One world with one device, kept for the whole run.
	ecs::Store &World() {
		static const std::unique_ptr<ecs::Store> WORLD = [] {
			scene::EnsureClassTree();
			scene::RegisterSceneComponents();
			script::RegisterScriptComponents();
			auto store = std::make_unique<ecs::Store>("fuzz");
			auto &registry = scene::EnsureVirtualDevices(*store);
			scene::VirtualDeviceSchema schema;
			schema.Fields.push_back({"On"});
			uint64_t definition = 0;
			Require(
				static_cast<bool>(registry.Define(
					"Pad",
					scene::VirtualDeviceMultiplicity::Singleton,
					std::move(schema),
					OWNER,
					false,
					definition
				))
			);
			scene::VirtualDeviceOptions options;
			options.ExternalSource = "a";
			ecs::Entity device;
			Require(static_cast<bool>(registry.CreateDevice(*store, definition, options, OWNER, 0, device)));
			return store;
		}();
		return *WORLD;
	}

	void Take(ecs::Store &store, script::DeviceFeedLine &line) {
		if (const auto *hello = std::get_if<script::DeviceFeedHello>(&line)) {
			Require(!hello->Token.empty() && hello->Token.size() <= script::MAX_DEVICE_FEED_TOKEN);
			Require(scene::ValidVirtualDeviceName(hello->Name));
		} else if (const auto *end = std::get_if<script::DeviceFeedEnd>(&line)) {
			Require(scene::ValidVirtualDeviceName(end->Source));
			(void)script::EndDeviceFeed(store, "s", end->Source, "SourceEnded");
		} else {
			auto &sample = std::get<script::DeviceFeedSample>(line);
			Require(scene::ValidVirtualDeviceName(sample.Source));
			Require(!sample.Timestamp || std::isfinite(*sample.Timestamp));
			(void)script::FeedDevice(store, std::move(sample), "s");
		}
	}
}

extern "C" int LLVMFuzzerInitialize(int *argc, char ***argv) {
	if (*argc == 3 && std::string_view((*argv)[1]) == "--write-seeds") {
		constexpr std::string_view SEEDS[] = {
			R"({"type":"hello","version":1,"token":"0123456789abcdef","name":"tracker"})",
			R"({"type":"sample","source":"a","sequence":1,"time":0.5,"data":{"on":true,"p":[[0.1,-2e3,3]]}})",
			"{\"type\":\"sample\",\"source\":\"a\",\"data\":\"\\u00e9\\ud83d\\ude00\"}\n{\"type\":\"end\","
			"\"source\":\"a\"}",
		};
		int number = 0;
		for (const std::string_view seed : SEEDS) {
			std::ofstream file(
				std::filesystem::path((*argv)[2]) / std::to_string(number++), std::ios::binary
			);
			file << seed;
			file.close();
			Require(file.good());
		}
		scene::VirtualDeviceTrace trace;
		trace.Devices.push_back(
			{"Pad",
			 "Pad",
			 1,
			 1,
			 {{"On", scene::VirtualDeviceValueType::Boolean}, {"At", scene::VirtualDeviceValueType::Pose}}}
		);
		trace.Ticks = 9;
		scene::VirtualDeviceTraceEntry entry;
		entry.Source = {4, 0.5, "s"};
		entry.Values = {true, scene::VirtualPose{}};
		trace.Entries.push_back(entry);
		entry = {};
		entry.Tick = 9;
		entry.Status = scene::VirtualDeviceStatus::Stale;
		entry.Reason = "TimedOut";
		trace.Entries.push_back(entry);
		const auto bytes = scene::EncodeVirtualDeviceTrace(trace);
		std::ofstream file(std::filesystem::path((*argv)[2]) / "trace", std::ios::binary);
		file.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		file.close();
		Require(file.good());
		std::exit(0);
	}
	return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	ecs::Store &store = World();
	std::string_view text(reinterpret_cast<const char *>(data), size);
	if (text.starts_with("ADVT")) {
		if (const auto trace = scene::DecodeVirtualDeviceTrace(std::as_bytes(std::span(text)))) {
			const auto again = scene::DecodeVirtualDeviceTrace(scene::EncodeVirtualDeviceTrace(*trace));
			Require(again.has_value() && *again == *trace);
			// The world has one of the devices such a trace may name.
			auto &registry = scene::EnsureVirtualDevices(store);
			scene::VirtualDevicePlayback playback(*trace, 0);
			while (playback.Step(registry, OWNER.Runtime, UINT64_MAX)) {}
			Require(playback.Played() + playback.Skipped() == trace->Entries.size());
		}
		return 0;
	}
	while (!text.empty()) {
		const size_t end = text.find('\n');
		script::DeviceFeedLine line;
		std::string reason;
		if (script::ReadDeviceFeedLine(text.substr(0, end), line, reason))
			Take(store, line);
		else
			Require(!reason.empty());
		if (end == std::string_view::npos) break;
		text.remove_prefix(end + 1);
	}
	if (auto *ingress = store.ResourceMutable<script::VirtualDeviceIngress>()) {
		Require(ingress->Size() <= script::MAX_PENDING_DEVICE_SAMPLES);
		for (const auto &sample : ingress->Take(OWNER.Runtime)) {
			const script::RawSampleSize raw = script::MeasureRawSample(sample.Raw);
			Require(raw.Bytes <= script::MAX_RAW_SAMPLE_BYTES);
			Require(raw.Entries <= script::MAX_RAW_SAMPLE_ENTRIES);
			Require(raw.Depth <= script::MAX_RAW_SAMPLE_DEPTH);
		}
	}
	return 0;
}
