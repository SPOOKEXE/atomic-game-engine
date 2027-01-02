#include "Json.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/script/DeviceFeed.hpp>
#include <engine/script/VirtualDeviceService.hpp>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace engine::script {
	namespace {
		// Reads the members of one message and notices the ones nobody asked for.
		class FeedMembers {
		  public:
			explicit FeedMembers(ScriptValue &message) : Message(message) {}

			// A member, or null when it is absent.
			ScriptValue *Take(std::string_view name) {
				for (auto &[key, value] : Message.Entries) {
					if (key != name) continue;
					Taken++;
					return &value;
				}
				return nullptr;
			}

			// Whether every member was asked for. A name given twice is counted once, so
			// it is refused too.
			bool AllTaken() const {
				return Taken == Message.Entries.size();
			}

		  private:
			ScriptValue &Message;
			size_t Taken = 0;
		};

		bool ReadFeedName(ScriptValue *value, std::string_view what, std::string &out, std::string &reason) {
			if (value == nullptr || value->Tag != ValueTag::String ||
				!scene::ValidVirtualDeviceName(value->Text)) {
				reason = std::string(what) + " is a name of 1 to 64 bytes";
				return false;
			}
			out = std::move(value->Text);
			return true;
		}

		// The largest whole number a double holds exactly.
		constexpr double LARGEST_FEED_SEQUENCE = 9007199254740991.0;

		const scene::VirtualDevice *DeviceOfSource(const ecs::Store &store, std::string_view source) {
			const auto *registry = store.Resource<scene::VirtualDeviceRegistry>();
			if (registry == nullptr || source.empty()) return nullptr;
			const auto &devices = registry->Devices();
			const auto found =
				std::find_if(devices.begin(), devices.end(), [&](const scene::VirtualDevice &device) {
					return device.Options.ExternalSource == source;
				});
			return found == devices.end() ? nullptr : &*found;
		}

		ScriptValue FeedText(std::string text) {
			ScriptValue out(ValueTag::String);
			out.Text = std::move(text);
			return out;
		}
		ScriptValue FeedNumber(double number) {
			ScriptValue out(ValueTag::Number);
			out.Number = number;
			return out;
		}
	}

	bool ReadDeviceFeedLine(std::string_view text, DeviceFeedLine &out, std::string &reason) {
		if (text.size() > MAX_DEVICE_FEED_LINE) {
			reason = "the line is longer than 65536 bytes";
			return false;
		}
		ScriptValue message;
		if (!ReadJsonText(text, message, reason)) return false;
		if (message.Tag != ValueTag::Map) {
			reason = "a message is an object";
			return false;
		}
		FeedMembers members(message);
		const ScriptValue *type = members.Take("type");
		if (type == nullptr || type->Tag != ValueTag::String) {
			reason = "a message has a type";
			return false;
		}

		if (type->Text == "hello") {
			DeviceFeedHello hello;
			const ScriptValue *version = members.Take("version");
			if (version == nullptr || version->Tag != ValueTag::Number ||
				version->Number != DEVICE_FEED_VERSION) {
				reason = "version is 1";
				return false;
			}
			ScriptValue *token = members.Take("token");
			if (token == nullptr || token->Tag != ValueTag::String || token->Text.empty() ||
				token->Text.size() > MAX_DEVICE_FEED_TOKEN) {
				reason = "token is the host's token";
				return false;
			}
			hello.Token = std::move(token->Text);
			if (!ReadFeedName(members.Take("name"), "name", hello.Name, reason)) return false;
			out = std::move(hello);
		} else if (type->Text == "sample") {
			DeviceFeedSample sample;
			if (!ReadFeedName(members.Take("source"), "source", sample.Source, reason)) return false;
			if (const ScriptValue *sequence = members.Take("sequence")) {
				if (sequence->Tag != ValueTag::Number || !(sequence->Number >= 0.0) ||
					sequence->Number > LARGEST_FEED_SEQUENCE ||
					std::floor(sequence->Number) != sequence->Number) {
					reason = "sequence is a whole number from 0";
					return false;
				}
				sample.Sequence = static_cast<uint64_t>(sequence->Number);
			}
			if (const ScriptValue *time = members.Take("time")) {
				if (time->Tag != ValueTag::Number || !std::isfinite(time->Number)) {
					reason = "time is a number of seconds";
					return false;
				}
				sample.Timestamp = time->Number;
			}
			ScriptValue *data = members.Take("data");
			if (data == nullptr || data->Tag == ValueTag::Nil) {
				reason = "a sample has data";
				return false;
			}
			sample.Data = std::move(*data);
			out = std::move(sample);
		} else if (type->Text == "end") {
			DeviceFeedEnd end;
			if (!ReadFeedName(members.Take("source"), "source", end.Source, reason)) return false;
			out = std::move(end);
		} else {
			reason = "type is hello, sample or end";
			return false;
		}

		if (!members.AllTaken()) {
			reason = "the message has a member that its type does not";
			return false;
		}
		return true;
	}

	scene::VirtualDeviceRefusal
	FeedDevice(ecs::Store &store, DeviceFeedSample sample, std::string_view session) {
		// A runtime that ended still has its devices until somebody looks.
		ReapEndedRuntimes(store);
		const scene::VirtualDevice *device = DeviceOfSource(store, sample.Source);
		if (device == nullptr) return scene::VirtualDeviceRefusal::NotFound;

		ScriptValue metadata(ValueTag::Map);
		scene::VirtualDeviceSource source;
		source.Session = session;
		metadata.Entries.emplace_back("Source", FeedText(std::move(sample.Source)));
		metadata.Entries.emplace_back("SourceSession", FeedText(source.Session));
		if (sample.Sequence) {
			source.Sequence = sample.Sequence;
			metadata.Entries.emplace_back(
				"SourceSequence", FeedNumber(static_cast<double>(*sample.Sequence))
			);
		}
		if (sample.Timestamp) {
			source.Timestamp = sample.Timestamp;
			metadata.Entries.emplace_back("SourceTimestamp", FeedNumber(*sample.Timestamp));
		}
		return QueueDeviceSample(
			store, device->Handle, std::move(sample.Data), std::move(metadata), std::move(source)
		);
	}

	size_t EndDeviceFeed(
		ecs::Store &store, std::string_view session, std::string_view source, std::string_view reason
	) {
		auto *registry = store.ResourceMutable<scene::VirtualDeviceRegistry>();
		if (registry == nullptr) return 0;
		auto *ingress = store.ResourceMutable<VirtualDeviceIngress>();
		std::vector<ecs::Entity> fed;
		for (const scene::VirtualDevice &device : registry->Devices()) {
			if (device.Options.ExternalSource.empty()) continue;
			if (!source.empty() && device.Options.ExternalSource != source) continue;
			// A script may push to the same device in a session of its own.
			if (device.Session == session ||
				(ingress != nullptr && ingress->WaitsFor(device.Handle, session)))
				fed.push_back(device.Handle);
		}
		size_t ended = 0;
		for (const ecs::Entity device : fed) {
			if (ingress != nullptr) ingress->Clear(device);
			ended +=
				registry->Cancel(device, scene::VirtualDeviceStatus::Disconnected, reason, store.Time().Tick)
					? 1
					: 0;
		}
		return ended;
	}
}
