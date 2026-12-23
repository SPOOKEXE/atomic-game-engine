#include <engine/core/Log.hpp>
#include <engine/world/Recording.hpp>
#include <engine/world/TickExchangeHost.hpp>

#include <algorithm>
#include <string>
#include <utility>

namespace engine::world {

	namespace {
		// Recognises a recording before anything else is read.
		constexpr uint64_t RECORDING_MAGIC = 0x4443'4552'4F4E'4F4Dull;
	}

	std::optional<uint64_t> FingerprintOf(const Universe &universe) {
		core::ByteWriter writer;
		std::vector<core::Name> leftOut;
		if (!universe.SaveForComparison(writer, leftOut)) {
			return std::nullopt;
		}
		if (!leftOut.empty()) {
			std::sort(leftOut.begin(), leftOut.end(), [](core::Name left, core::Name right) {
				return left.Text() < right.Text();
			});
			std::string names;
			for (const core::Name name : leftOut) {
				if (!names.empty()) names += ", ";
				names += name.Text();
			}
			ENGINE_INFO("the fingerprint leaves out what has no serialisation: {}", names);
		}

		// FNV-1a.
		uint64_t hash = 14695981039346656037ull;
		for (const std::byte value : writer.Bytes()) {
			hash ^= std::to_integer<uint8_t>(value);
			hash *= 1099511628211ull;
		}
		return hash;
	}

	// --- Recorder ----------------------------------------------------------

	bool Recorder::Begin(const Universe &universe) {
		Clear();

		core::ByteWriter writer;
		if (!universe.Save(writer)) {
			ENGINE_ERROR("recorder: the universe cannot be snapshotted, so it cannot be recorded.");
			return false;
		}

		Initial.assign(writer.Bytes().begin(), writer.Bytes().end());
		Started = true;
		return true;
	}

	void Recorder::Capture(const Universe &universe, float frameSeconds) {
		if (!Started) {
			return;
		}

		RecordedBarrier barrier = std::exchange(Noted, {});
		barrier.FrameSeconds = frameSeconds;
		barrier.ClockSeconds = universe.ClockSample();

		const std::span<const Envelope> traffic = universe.LastTraffic();
		barrier.Traffic.assign(traffic.begin(), traffic.end());

		Timeline.push_back(std::move(barrier));
	}

	void Recorder::NoteDelivery(const RemoteDelivery &delivery) {
		if (Started) Noted.Deliveries.push_back(delivery);
	}

	void Recorder::NoteCommand(const TickExchangeCommand &command, bool success) {
		if (!Started) return;
		core::ByteWriter writer;
		if (WriteTickExchangeControl(writer, command))
			Noted.Commands.push_back({writer.TakeBytes(), success});
	}

	void Recorder::End(const Universe &universe) {
		if (Started) {
			EndState = FingerprintOf(universe);
			if (!EndState) {
				ENGINE_WARN("recorder: the end state cannot be read, so a replay will not be checked.");
			}
		}
	}

	bool Recorder::Write(core::ByteWriter &writer) const {
		if (!Started) {
			return false;
		}

		writer.WriteUInt64(RECORDING_MAGIC);
		writer.WriteUInt32(VERSION);

		writer.WriteUInt32(static_cast<uint32_t>(Initial.size()));
		writer.WriteRaw(Initial.data(), Initial.size());

		writer.WriteUInt32(static_cast<uint32_t>(Timeline.size()));
		for (const RecordedBarrier &barrier : Timeline) {
			writer.WriteFloat(barrier.FrameSeconds);
			writer.WriteDouble(barrier.ClockSeconds);
			writer.WriteUInt32(static_cast<uint32_t>(barrier.Traffic.size()));
			for (const Envelope &envelope : barrier.Traffic) {
				WriteEnvelope(writer, envelope);
			}
			writer.WriteUInt32(static_cast<uint32_t>(barrier.Deliveries.size()));
			for (const RemoteDelivery &delivery : barrier.Deliveries) {
				writer.WriteString(delivery.World.Text());
				WriteDelivery(writer, delivery.Message);
			}
			writer.WriteUInt32(static_cast<uint32_t>(barrier.Commands.size()));
			for (const RecordedBarrier::Command &command : barrier.Commands) {
				writer.WriteBool(command.Success);
				writer.WriteUInt32(static_cast<uint32_t>(command.Bytes.size()));
				writer.WriteRaw(command.Bytes.data(), command.Bytes.size());
			}
		}

		writer.WriteBool(EndState.has_value());
		writer.WriteUInt64(EndState.value_or(0));

		return true;
	}

	void Recorder::Clear() {
		Started = false;
		Initial.clear();
		Timeline.clear();
		Noted = {};
		EndState.reset();
	}

	// --- Replayer ----------------------------------------------------------

	bool Replayer::Load(core::ByteReader &reader) {
		Initial.clear();
		Timeline.clear();
		EndState.reset();
		Position = 0;

		if (reader.ReadUInt64() != RECORDING_MAGIC) {
			ENGINE_ERROR("replayer: not a recording.");
			return false;
		}

		const uint32_t version = reader.ReadUInt32();
		// Version 1 has no timer sample per barrier, so it replays with zero.
		// Version 2 has no end fingerprint, so its replay has nothing to check.
		// Version 3 has nothing about a driver, because no host was recorded.
		if (version == 0 || version > Recorder::VERSION) {
			ENGINE_ERROR("replayer: recording version {}, this build reads {}.", version, Recorder::VERSION);
			return false;
		}

		const uint32_t initial = reader.ReadUInt32();
		Initial.resize(reader.Failed() ? 0 : initial);
		if (!Initial.empty()) {
			reader.ReadRaw(Initial.data(), Initial.size());
		}

		const uint32_t barriers = reader.ReadUInt32();
		for (uint32_t index = 0; index < barriers && !reader.Failed(); index++) {
			RecordedBarrier barrier;
			barrier.FrameSeconds = reader.ReadFloat();
			if (version >= 2) barrier.ClockSeconds = reader.ReadDouble();

			const uint32_t traffic = reader.ReadUInt32();
			for (uint32_t at = 0; at < traffic && !reader.Failed(); at++) {
				barrier.Traffic.push_back(ReadEnvelope(reader));
			}

			if (version >= 4) {
				const uint32_t deliveries = reader.ReadUInt32();
				for (uint32_t at = 0; at < deliveries && !reader.Failed(); at++) {
					RemoteDelivery delivery;
					delivery.World = core::Name(reader.ReadString());
					delivery.Message = ReadDelivery(reader);
					barrier.Deliveries.push_back(std::move(delivery));
				}
				const uint32_t commands = reader.ReadUInt32();
				for (uint32_t at = 0; at < commands && !reader.Failed(); at++) {
					RecordedBarrier::Command command;
					command.Success = reader.ReadBool();
					const uint32_t size = reader.ReadUInt32();
					const bool fits = size <= MAXIMUM_TICK_EXCHANGE_BYTES && size <= reader.Remaining();
					if (!fits) reader.Fail();
					command.Bytes.resize(fits ? size : 0);
					(void)reader.ReadRaw(command.Bytes.data(), command.Bytes.size());
					barrier.Commands.push_back(std::move(command));
				}
			}

			Timeline.push_back(std::move(barrier));
		}

		if (version >= 3) {
			const bool ended = reader.ReadBool();
			const uint64_t fingerprint = reader.ReadUInt64();
			if (ended) EndState = fingerprint;
		}

		if (reader.Failed()) {
			// Left empty rather than partly loaded, for the same reason a store
			// is: half a recording replays into a world nobody can reason about.
			Initial.clear();
			Timeline.clear();
			EndState.reset();
			return false;
		}

		return true;
	}

	bool
	Replayer::Restore(Universe &universe, const std::function<void(Universe &, WorldId)> &configure) const {
		core::ByteReader reader(Initial);
		if (!universe.Load(reader)) {
			return false;
		}

		if (configure) {
			for (const WorldId id : universe.Worlds()) {
				configure(universe, id);
			}
		}
		return true;
	}

	bool Replayer::Step(Universe &universe) {
		if (Position >= Timeline.size()) {
			return false;
		}
		if (!Timeline[Position].Commands.empty()) {
			ENGINE_ERROR(
				"replayer: a host of a split world was recorded, which only its own exchange replays"
			);
			return false;
		}

		const RecordedBarrier &barrier = Timeline[Position++];
		LastFrame = barrier.FrameSeconds;

		// The traffic goes in before the tick, so the barrier applies what was
		// recorded rather than what this run's worlds happen to have queued.
		universe.InjectTraffic(barrier.Traffic);
		universe.Tick(barrier.FrameSeconds, barrier.ClockSeconds);
		return true;
	}

	bool Replayer::OfHost() const {
		return std::ranges::any_of(Timeline, [](const RecordedBarrier &barrier) {
			return !barrier.Commands.empty();
		});
	}

	bool Replayer::Step(Universe &universe, TickExchangeHost &host) {
		if (Position >= Timeline.size() || Differs) return false;
		const RecordedBarrier &barrier = Timeline[Position++];
		LastFrame = barrier.FrameSeconds;
		for (const RemoteDelivery &delivery : barrier.Deliveries)
			(void)universe.Deliver(delivery.World, delivery.Message);
		for (const RecordedBarrier::Command &recorded : barrier.Commands) {
			core::ByteReader reader(recorded.Bytes);
			TickExchangeCommand command;
			Differs = !ReadTickExchangeControl(reader, command) ||
					  host.Handle(command, barrier.ClockSeconds).Success != recorded.Success;
			if (!Differs) continue;
			ENGINE_ERROR("replayer: frame {} of this host did not go as it did", Position - 1);
			return false;
		}
		return true;
	}

	size_t Replayer::Run(Universe &universe) {
		size_t played = 0;
		while (Step(universe)) {
			played++;
		}
		return played;
	}
}
