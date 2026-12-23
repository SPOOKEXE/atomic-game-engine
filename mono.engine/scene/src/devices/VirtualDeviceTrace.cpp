#include <engine/core/Bytes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/devices/VirtualDeviceTrace.hpp>

#include <algorithm>
#include <cmath>
#include <utility>
#include <variant>

namespace engine::scene {
	namespace {
		// "ADVT", and the version after it.
		constexpr uint32_t DEVICE_TRACE_MAGIC = 0x54564441u;
		constexpr uint16_t DEVICE_TRACE_VERSION = 1;
		// The fewest bytes an entry takes: a tick, a device, a status and an empty reason.
		constexpr size_t SHORTEST_TRACE_ENTRY = 17;
		// Longest reason kept. The engine's own are far shorter, and a script may give one.
		constexpr size_t LONGEST_TRACE_REASON = 256;

		VirtualDeviceTraceDevice TraceDeviceOf(const VirtualDevice &device) {
			VirtualDeviceTraceDevice out;
			out.Definition = device.DefinitionName;
			out.Name = device.Options.Name;
			out.LocalPlayer = device.Options.LocalPlayer;
			out.SchemaRevision = device.Schema->Revision;
			for (const VirtualDeviceField &field : device.Schema->Fields)
				out.Fields.emplace_back(field.Name, field.Type);
			return out;
		}

		void WriteValue(core::ByteWriter &writer, const VirtualDeviceValue &value) {
			const auto vector = [&writer](const core::Vector3 &three) {
				writer.WriteFloat(three.X);
				writer.WriteFloat(three.Y);
				writer.WriteFloat(three.Z);
			};
			if (const auto *flag = std::get_if<bool>(&value)) {
				writer.WriteBool(*flag);
			} else if (const auto *number = std::get_if<double>(&value)) {
				writer.WriteDouble(*number);
			} else if (const auto *pair = std::get_if<core::Vector2>(&value)) {
				writer.WriteFloat(pair->X);
				writer.WriteFloat(pair->Y);
			} else if (const auto *three = std::get_if<core::Vector3>(&value)) {
				vector(*three);
			} else {
				const auto &pose = std::get<VirtualPose>(value);
				vector(pose.Frame.Position);
				writer.WriteFloat(pose.Frame.QuaternionX);
				writer.WriteFloat(pose.Frame.QuaternionY);
				writer.WriteFloat(pose.Frame.QuaternionZ);
				writer.WriteFloat(pose.Frame.QuaternionW);
				writer.WriteBool(pose.PositionValid);
				writer.WriteBool(pose.OrientationValid);
			}
		}

		VirtualDeviceValue ReadValue(core::ByteReader &reader, VirtualDeviceValueType type) {
			const auto vector = [&reader] {
				core::Vector3 three;
				three.X = reader.ReadFloat();
				three.Y = reader.ReadFloat();
				three.Z = reader.ReadFloat();
				return three;
			};
			switch (type) {
			case VirtualDeviceValueType::Boolean:
				return reader.ReadBool();
			case VirtualDeviceValueType::Scalar:
				return reader.ReadDouble();
			case VirtualDeviceValueType::Vector2: {
				core::Vector2 pair;
				pair.X = reader.ReadFloat();
				pair.Y = reader.ReadFloat();
				return pair;
			}
			case VirtualDeviceValueType::Vector3:
				return vector();
			case VirtualDeviceValueType::Pose: {
				VirtualPose pose;
				pose.Frame.Position = vector();
				pose.Frame.QuaternionX = reader.ReadFloat();
				pose.Frame.QuaternionY = reader.ReadFloat();
				pose.Frame.QuaternionZ = reader.ReadFloat();
				pose.Frame.QuaternionW = reader.ReadFloat();
				pose.PositionValid = reader.ReadBool();
				pose.OrientationValid = reader.ReadBool();
				return pose;
			}
			case VirtualDeviceValueType::Count:
				break;
			}
			return false;
		}

		bool AllFinite(const VirtualDeviceValue &value) {
			const auto finite = [](auto... numbers) { return (std::isfinite(numbers) && ...); };
			if (const auto *number = std::get_if<double>(&value)) return finite(*number);
			if (const auto *pair = std::get_if<core::Vector2>(&value)) return finite(pair->X, pair->Y);
			if (const auto *three = std::get_if<core::Vector3>(&value))
				return finite(three->X, three->Y, three->Z);
			if (const auto *pose = std::get_if<VirtualPose>(&value)) {
				const core::CFrame &at = pose->Frame;
				return finite(at.Position.X, at.Position.Y, at.Position.Z) &&
					   finite(at.QuaternionX, at.QuaternionY, at.QuaternionZ, at.QuaternionW);
			}
			return true;
		}
	}

	bool VirtualDeviceTraceEntry::operator==(const VirtualDeviceTraceEntry &other) const {
		return Tick == other.Tick && Device == other.Device && Status == other.Status &&
			   Reason == other.Reason && Admission == other.Admission &&
			   Source.Sequence == other.Source.Sequence && Source.Timestamp == other.Source.Timestamp &&
			   Source.Session == other.Source.Session && Values == other.Values;
	}

	// --- bytes ---------------------------------------------------------------------

	std::vector<std::byte> EncodeVirtualDeviceTrace(const VirtualDeviceTrace &trace) {
		core::ByteWriter writer;
		writer.WriteUInt32(DEVICE_TRACE_MAGIC);
		writer.WriteUInt16(DEVICE_TRACE_VERSION);
		writer.WriteBool(trace.Incomplete);
		writer.WriteUInt64(trace.Ticks);
		writer.WriteUInt32(static_cast<uint32_t>(trace.Devices.size()));
		for (const VirtualDeviceTraceDevice &device : trace.Devices) {
			writer.WriteString(device.Definition);
			writer.WriteString(device.Name);
			writer.WriteUInt32(device.LocalPlayer);
			writer.WriteUInt32(device.SchemaRevision);
			writer.WriteUInt8(static_cast<uint8_t>(device.Fields.size()));
			for (const auto &[name, type] : device.Fields) {
				writer.WriteString(name);
				writer.WriteUInt8(static_cast<uint8_t>(type));
			}
		}
		writer.WriteUInt32(static_cast<uint32_t>(trace.Entries.size()));
		for (const VirtualDeviceTraceEntry &entry : trace.Entries) {
			writer.WriteUInt64(entry.Tick);
			writer.WriteUInt32(entry.Device);
			writer.WriteUInt8(static_cast<uint8_t>(entry.Status));
			writer.WriteString(entry.Reason);
			if (entry.Status != VirtualDeviceStatus::Connected) continue;
			writer.WriteUInt64(entry.Admission);
			writer.WriteString(entry.Source.Session);
			writer.WriteBool(entry.Source.Sequence.has_value());
			if (entry.Source.Sequence) writer.WriteUInt64(*entry.Source.Sequence);
			writer.WriteBool(entry.Source.Timestamp.has_value());
			if (entry.Source.Timestamp) writer.WriteDouble(*entry.Source.Timestamp);
			for (const VirtualDeviceValue &value : entry.Values)
				WriteValue(writer, value);
		}
		return writer.TakeBytes();
	}

	std::optional<VirtualDeviceTrace> DecodeVirtualDeviceTrace(std::span<const std::byte> bytes) {
		if (bytes.size() > MAX_DEVICE_TRACE_BYTES) return std::nullopt;
		core::ByteReader reader(bytes);
		if (reader.ReadUInt32() != DEVICE_TRACE_MAGIC || reader.ReadUInt16() != DEVICE_TRACE_VERSION)
			return std::nullopt;
		const auto name = [&reader](std::string &out) {
			out = reader.ReadString();
			return !reader.Failed() && ValidVirtualDeviceName(out);
		};
		VirtualDeviceTrace trace;
		trace.Incomplete = reader.ReadBool();
		trace.Ticks = reader.ReadUInt64();
		const uint32_t devices = reader.ReadUInt32();
		if (reader.Failed() || devices > MAX_DEVICE_TRACE_DEVICES) return std::nullopt;
		for (uint32_t index = 0; index < devices; index++) {
			VirtualDeviceTraceDevice device;
			if (!name(device.Definition) || !name(device.Name)) return std::nullopt;
			device.LocalPlayer = reader.ReadUInt32();
			device.SchemaRevision = reader.ReadUInt32();
			const uint8_t fields = reader.ReadUInt8();
			if (reader.Failed() || device.LocalPlayer == 0 ||
				device.LocalPlayer > MAX_VIRTUAL_DEVICE_PLAYERS || fields == 0 ||
				fields > MAX_VIRTUAL_DEVICE_VALUES)
				return std::nullopt;
			for (uint8_t field = 0; field < fields; field++) {
				std::string called;
				if (!name(called)) return std::nullopt;
				const uint8_t type = reader.ReadUInt8();
				if (reader.Failed() || type >= static_cast<uint8_t>(VirtualDeviceValueType::Count))
					return std::nullopt;
				device.Fields.emplace_back(std::move(called), static_cast<VirtualDeviceValueType>(type));
			}
			trace.Devices.push_back(std::move(device));
		}

		const uint32_t entries = reader.ReadUInt32();
		if (reader.Failed() || entries > MAX_DEVICE_TRACE_ENTRIES ||
			entries > reader.Remaining() / SHORTEST_TRACE_ENTRY)
			return std::nullopt;
		trace.Entries.reserve(entries);
		uint64_t last = 0;
		for (uint32_t index = 0; index < entries; index++) {
			VirtualDeviceTraceEntry entry;
			entry.Tick = reader.ReadUInt64();
			entry.Device = reader.ReadUInt32();
			const uint8_t status = reader.ReadUInt8();
			entry.Reason = reader.ReadString();
			if (reader.Failed() || entry.Tick < last || entry.Tick > trace.Ticks ||
				entry.Device >= trace.Devices.size() || entry.Reason.size() > LONGEST_TRACE_REASON)
				return std::nullopt;
			last = entry.Tick;
			entry.Status = static_cast<VirtualDeviceStatus>(status);
			if (entry.Status == VirtualDeviceStatus::Connected) {
				entry.Admission = reader.ReadUInt64();
				entry.Source.Session = reader.ReadString();
				if (!entry.Source.Session.empty() && !ValidVirtualDeviceName(entry.Source.Session))
					return std::nullopt;
				if (reader.ReadBool()) entry.Source.Sequence = reader.ReadUInt64();
				if (reader.ReadBool()) entry.Source.Timestamp = reader.ReadDouble();
				if (entry.Source.Timestamp && !std::isfinite(*entry.Source.Timestamp)) return std::nullopt;
				for (const auto &[called, type] : trace.Devices[entry.Device].Fields) {
					entry.Values.push_back(ReadValue(reader, type));
					if (reader.Failed() || !AllFinite(entry.Values.back())) return std::nullopt;
				}
			} else if (entry.Status != VirtualDeviceStatus::Stale &&
					   entry.Status != VirtualDeviceStatus::Disconnected) {
				return std::nullopt;
			}
			trace.Entries.push_back(std::move(entry));
		}
		if (reader.Failed() || !reader.AtEnd()) return std::nullopt;
		return trace;
	}

	// --- recording -----------------------------------------------------------------

	VirtualDeviceTraceEntry *VirtualDeviceRecorder::Add(const VirtualDevice &device, uint64_t tick) {
		auto known = std::ranges::find(Known, device.Handle, &std::pair<ecs::Entity, uint32_t>::first);
		if (known == Known.end()) {
			// A device made again under its old names goes on where the old one was.
			const VirtualDeviceTraceDevice named = TraceDeviceOf(device);
			const auto same = std::ranges::find(Taken.Devices, named);
			const auto at = static_cast<uint32_t>(same - Taken.Devices.begin());
			if (same == Taken.Devices.end()) {
				if (Taken.Devices.size() >= MAX_DEVICE_TRACE_DEVICES) {
					Taken.Incomplete = true;
					return nullptr;
				}
				Taken.Devices.push_back(named);
			}
			known = Known.insert(Known.end(), {device.Handle, at});
		}
		if (Taken.Entries.size() >= MAX_DEVICE_TRACE_ENTRIES) {
			Taken.Incomplete = true;
			return nullptr;
		}
		VirtualDeviceTraceEntry &entry = Taken.Entries.emplace_back();
		entry.Device = known->second;
		entry.Tick = tick > Began ? tick - Began : 0;
		return &entry;
	}

	void VirtualDeviceRecorder::Start(const VirtualDeviceRegistry &registry, uint64_t tick) {
		*this = {};
		Began = tick;
		Cursor = registry.LastEvent();
		Running = true;
		for (const VirtualDevice &device : registry.Devices()) {
			if (device.Status != VirtualDeviceStatus::Connected || device.Options.ServerLocal) continue;
			VirtualDeviceTraceEntry *entry = Add(device, tick);
			if (entry == nullptr) return;
			entry->Admission = device.Current->Admission;
			entry->Source = device.Current->Source;
			entry->Values = device.Current->Values;
		}
	}

	void VirtualDeviceRecorder::Follow(const VirtualDeviceRegistry &registry) {
		if (!Running) return;
		uint64_t missed = 0;
		while (const VirtualDeviceEvent *event = registry.Next(Cursor, missed)) {
			Cursor = event->Index;
			// Its game ends a device again by itself, and an error changed nothing.
			if (event->Kind == VirtualDeviceEventKind::Error ||
				event->After == VirtualDeviceStatus::Destroyed)
				continue;
			const VirtualDevice *device = registry.Find(event->Device);
			if (device == nullptr || device->Options.ServerLocal) continue;
			VirtualDeviceTraceEntry *entry = Add(*device, event->Tick);
			if (entry == nullptr) break;
			if (event->Kind == VirtualDeviceEventKind::Data) {
				entry->Admission = event->Sample->Admission;
				entry->Source = event->Sample->Source;
				entry->Values = event->Sample->Values;
			} else {
				entry->Status = event->After;
				entry->Reason = event->Reason.substr(0, LONGEST_TRACE_REASON);
			}
		}
		if (missed > 0) Taken.Incomplete = true;
	}

	VirtualDeviceTrace VirtualDeviceRecorder::Finish(uint64_t tick) {
		VirtualDeviceTrace out = std::move(Taken);
		out.Ticks = tick > Began ? tick - Began : 0;
		if (!out.Entries.empty()) out.Ticks = std::max(out.Ticks, out.Entries.back().Tick);
		*this = {};
		return out;
	}

	// --- playing -------------------------------------------------------------------

	VirtualDevicePlayback::VirtualDevicePlayback(VirtualDeviceTrace trace, uint64_t tick)
		: Trace(std::move(trace)), Done(Trace.Entries.size()), Start(tick) {}

	bool VirtualDevicePlayback::Step(VirtualDeviceRegistry &registry, uint64_t runtime, uint64_t tick) {
		if (tick < Start) return false;
		const uint64_t now = tick - Start;
		for (size_t index = First; index < Trace.Entries.size() && Trace.Entries[index].Tick <= now;
			 index++) {
			if (Done[index]) continue;
			const VirtualDeviceTraceEntry &entry = Trace.Entries[index];
			const VirtualDeviceTraceDevice &named = Trace.Devices[entry.Device];
			const VirtualDevice *device =
				registry.Find(named.Definition, named.Name, named.LocalPlayer, false);
			if (device != nullptr && device->Owner.Runtime != runtime) continue;

			bool played = device != nullptr && TraceDeviceOf(*device) == named;
			if (played && entry.Status == VirtualDeviceStatus::Connected)
				played = static_cast<bool>(
					registry.Restore(device->Handle, entry.Values, entry.Source, entry.Admission, tick)
				);
			else if (played)
				(void)registry.Cancel(device->Handle, entry.Status, entry.Reason, tick);
			Done[index] = true;
			(played ? PlayedCount : SkippedCount)++;
			while (First < Done.size() && Done[First])
				First++;
			if (played) return true;
		}
		return false;
	}

	void PlayVirtualDeviceTrace(ecs::Store &store, VirtualDeviceTrace trace) {
		store.SetResource(VirtualDevicePlayback(std::move(trace), store.Time().Tick));
	}

	VirtualDevicePlayback *PlayingDeviceTrace(ecs::Store &store) {
		auto *playback = store.ResourceMutable<VirtualDevicePlayback>();
		return playback == nullptr || playback->Finished(store.Time().Tick) ? nullptr : playback;
	}
}
