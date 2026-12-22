#include <engine/core/Bytes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/streaming/StreamingLeases.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>

#include <algorithm>
#include <cmath>

namespace engine::scene {

	namespace {
		bool IsLeasedBox(const StreamingLease &lease) {
			for (const float value : {lease.Centre.X, lease.Centre.Y, lease.Centre.Z})
				if (!std::isfinite(value) || std::abs(value) > 1e9f) return false;
			for (const float value : {lease.HalfExtent.X, lease.HalfExtent.Y, lease.HalfExtent.Z})
				if (!std::isfinite(value) || value < 0.0f || value > MAXIMUM_LEASE_HALF_EXTENT) return false;
			return true;
		}

		void WriteLeases(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const StreamingLeases *>(source);
			for (size_t row = 0; row < count; row++) {
				writer.WriteUInt32(rows[row].Next);
				writer.WriteUInt32(static_cast<uint32_t>(rows[row].Leases.size()));
				for (const StreamingLease &lease : rows[row].Leases) {
					writer.WriteUInt32(lease.Id);
					writer.WriteUInt64(lease.Owner.Id);
					for (const core::Vector3 &value : {lease.Centre, lease.HalfExtent}) {
						writer.WriteFloat(value.X);
						writer.WriteFloat(value.Y);
						writer.WriteFloat(value.Z);
					}
					writer.WriteUInt8(static_cast<uint8_t>(lease.Class));
					writer.WriteUInt8(static_cast<uint8_t>(lease.Needs));
					writer.WriteUInt64(lease.ExpiryTick);
					writer.WriteName(lease.Purpose);
					writer.WriteUInt32(lease.Region);
				}
			}
		}

		void ReadLeases(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<StreamingLeases *>(destination);
			for (size_t row = 0; row < count; row++) {
				rows[row] = {};
				rows[row].Next = reader.ReadUInt32();
				const uint32_t held = reader.ReadUInt32();
				if (held > MAXIMUM_LEASES) reader.Fail();
				for (uint32_t index = 0; index < held && !reader.Failed(); index++) {
					StreamingLease lease;
					lease.Id = reader.ReadUInt32();
					lease.Owner.Id = reader.ReadUInt64();
					for (core::Vector3 *value : {&lease.Centre, &lease.HalfExtent}) {
						value->X = reader.ReadFloat();
						value->Y = reader.ReadFloat();
						value->Z = reader.ReadFloat();
					}
					const uint8_t priority = reader.ReadUInt8();
					lease.Class = static_cast<world::CellPriority>(priority);
					lease.Needs = static_cast<world::CellNeed>(reader.ReadUInt8());
					lease.ExpiryTick = reader.ReadUInt64();
					lease.Purpose = reader.ReadName();
					lease.Region = reader.ReadUInt32();
					if (priority > static_cast<uint8_t>(world::CellPriority::Speculative) ||
						!IsLeasedBox(lease))
						reader.Fail();
					rows[row].Leases.push_back(lease);
				}
			}
		}
	}

	uint32_t TakeStreamingLease(ecs::Store &store, StreamingLease lease, float seconds) {
		if (!IsLeasedBox(lease) || !std::isfinite(seconds) || seconds <= 0.0f) return 0;
		StreamingLeases leases;
		if (const auto *held = store.Resource<StreamingLeases>()) leases = *held;
		const size_t owned = static_cast<size_t>(
			std::count_if(leases.Leases.begin(), leases.Leases.end(), [&](const StreamingLease &other) {
				return other.Owner == lease.Owner;
			})
		);
		if (leases.Leases.size() >= MAXIMUM_LEASES || owned >= MAXIMUM_LEASES_PER_OWNER) return 0;

		const float step = store.Time().Delta > 0.0f ? store.Time().Delta : 1.0f / 60.0f;
		const double ticks = std::ceil(std::min(seconds, MAXIMUM_LEASE_SECONDS) / step);
		lease.ExpiryTick = store.Time().Tick + std::max<uint64_t>(1, static_cast<uint64_t>(ticks));
		lease.Id = leases.Next++;
		if (leases.Next == 0) leases.Next = 1;
		leases.Leases.push_back(lease);
		store.SetResource(leases);
		return lease.Id;
	}

	bool ReleaseStreamingLease(ecs::Store &store, uint32_t id, ecs::Entity owner) {
		const auto *held = store.Resource<StreamingLeases>();
		if (held == nullptr) return false;
		StreamingLeases leases = *held;
		const auto found = std::find_if(leases.Leases.begin(), leases.Leases.end(), [&](const auto &lease) {
			return lease.Id == id && lease.Owner == owner;
		});
		if (found == leases.Leases.end()) return false;
		leases.Leases.erase(found);
		store.SetResource(leases);
		return true;
	}

	void ExpireStreamingLeases(ecs::Store &store) {
		const auto *held = store.Resource<StreamingLeases>();
		if (held == nullptr || held->Leases.empty()) return;
		const uint64_t tick = store.Time().Tick;
		const auto over = [&](const StreamingLease &lease) {
			return lease.ExpiryTick < tick || (lease.Owner != ecs::NULL_ENTITY && !store.Alive(lease.Owner));
		};
		if (std::none_of(held->Leases.begin(), held->Leases.end(), over)) return;
		StreamingLeases leases = *held;
		std::erase_if(leases.Leases, over);
		store.SetResource(leases);
	}

	void AppendLeaseInterest(
		const ecs::Store &store, ecs::Entity owner, bool everybody, std::vector<world::InterestSource> &out
	) {
		const auto *held = store.Resource<StreamingLeases>();
		if (held == nullptr) return;
		for (const StreamingLease &lease : held->Leases) {
			if (!everybody && lease.Owner != owner) continue;
			world::InterestSource source;
			source.Name = lease.Purpose.IsValid() ? lease.Purpose : core::Name("lease");
			source.Kind = world::InterestKind::Script;
			source.Needs = lease.Needs;
			source.Class = lease.Class;
			source.Position = lease.Centre;
			source.HalfExtent = lease.HalfExtent;
			source.ExpiryTick = lease.ExpiryTick;
			out.push_back(source);
		}
	}

	double SecondsAway(const ecs::Store &store, const StreamingEvent &event) {
		return static_cast<double>(event.Away) * static_cast<double>(store.Time().Delta);
	}

	void PublishStreamingEvents(ecs::Store &store, std::vector<StreamingEvent> events, bool underPressure) {
		const auto *held = store.Resource<StreamingEvents>();
		if (events.empty() && (held == nullptr ? !underPressure : held->UnderPressure == underPressure))
			return;
		StreamingEvents log;
		if (held != nullptr) log = *held;
		if (log.UnderPressure != underPressure) {
			log.UnderPressure = underPressure;
			log.PressureChanges++;
		}
		log.Log.insert(log.Log.end(), events.begin(), events.end());
		if (log.Log.size() > StreamingEvents::MAXIMUM_LOG) {
			const size_t dropped = log.Log.size() - StreamingEvents::MAXIMUM_LOG;
			log.Log.erase(log.Log.begin(), log.Log.begin() + static_cast<std::ptrdiff_t>(dropped));
			log.Base += dropped;
		}
		store.SetResource(log);
	}

	StreamingNews TakeStreamingNews(const ecs::Store &store, StreamingEventCursor &cursor) {
		const auto *held = store.Resource<StreamingEvents>();
		const uint64_t end = held == nullptr ? 0 : held->Base + held->Log.size();
		const uint32_t pressure = held == nullptr ? 0 : held->PressureChanges;
		StreamingNews news;
		// A cursor past the end is a new reader's, or the world was replaced.
		if (held != nullptr && cursor.Next <= end) {
			const uint64_t from = std::max(cursor.Next, held->Base) - held->Base;
			news.Events.assign(held->Log.begin() + static_cast<std::ptrdiff_t>(from), held->Log.end());
			if (pressure != cursor.Pressure) news.UnderPressure = held->UnderPressure;
		}
		cursor = {.Next = end, .Pressure = pressure};
		return news;
	}

	void RegisterStreamingLeaseComponents() {
		ecs::Components::Register<StreamingLeases>("scene.StreamingLeases", WriteLeases, ReadLeases);
		// What happened in this process, for its own scripts.
		ecs::Components::Register<StreamingEvents>(
			"scene.StreamingEvents",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<StreamingEvents *>(destination);
				for (size_t row = 0; row < count; row++)
					rows[row] = {};
			}
		);
	}
}
