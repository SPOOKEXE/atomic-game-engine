#include "../PartInternal.hpp"
#include "../PropertyTags.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/TimeVolume.hpp>
#include <engine/world/WallClock.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace engine::scene {
	namespace {
		using core::CFrame;
		using core::Vector3;
		using ecs::Entity;

		constexpr float LARGEST_SIZE = 1.0e6f;
		constexpr float LEAST_ANGLE = 1.0f, MOST_ANGLE = 179.0f;
		// A narrower edge than this is a hard one.
		constexpr float LEAST_FEATHER = 1.0e-4f;

		const core::Name &TimeVolumeShapeEnum() {
			static const core::Name name("TimeVolumeShape");
			return name;
		}

		// A walk over constant columns changes nothing, and only the store's signature says
		// otherwise.
		ecs::Store &Walked(const ecs::Store &store) {
			return const_cast<ecs::Store &>(store);
		}

		template <class Row> bool HasAny(const ecs::Store &store) {
			return Walked(store).Query<const Row>().Count() != 0;
		}

		bool Finite(const Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		// What is no number in a volume, or null when it can be used.
		const char *BrokenProperty(const TimeVolume &volume) {
			const CFrame &frame = volume.Frame;
			const float turn = frame.QuaternionX * frame.QuaternionX + frame.QuaternionY * frame.QuaternionY +
							   frame.QuaternionZ * frame.QuaternionZ + frame.QuaternionW * frame.QuaternionW;
			if (!Finite(frame.Position) || !(turn > 0.5f && turn < 2.0f)) return "CFrame";
			if (!Finite(volume.Size)) return "Size";
			if (!std::isfinite(volume.Radius)) return "Radius";
			if (!std::isfinite(volume.Length)) return "Length";
			if (!std::isfinite(volume.Angle)) return "Angle";
			if (!std::isfinite(volume.Rate)) return "Rate";
			if (!std::isfinite(volume.Feather)) return "Feather";
			return nullptr;
		}

		// Where a volume is, at the tick or as it is drawn.
		CFrame PlacedAt(const ecs::Store &store, Entity volume, const CFrame &own, bool drawn) {
			const Entity parent = store.ParentOf(volume);
			if (parent == ecs::NULL_ENTITY) return own;
			CFrame carrier;
			if (drawn) return DrawnParent(store, parent, carrier) ? carrier * own : own;
			if (store.Has<Attachment>(parent)) return ResolveAttachment(store, parent) * own;
			const Transform *placed = store.Get<Transform>(parent);
			return placed == nullptr ? own : placed->Frame * own;
		}

		bool InWorkspace(const ecs::Store &store, Entity workspace, Entity volume) {
			for (Entity up = volume; up != ecs::NULL_ENTITY; up = store.ParentOf(up))
				if (up == workspace) return true;
			return false;
		}

		double ClockLagOf(const ecs::Store &store, Entity row, double now) {
			const TimeVolumeClock *clock = store.Get<TimeVolumeClock>(row);
			if (clock == nullptr) return 0.0;
			return clock->Seconds + static_cast<double>(clock->Rate) * (now - clock->At) - now;
		}

		TimeFieldVolume Ready(const ecs::Store &store, Entity row, const TimeVolume &volume, double now, bool drawn) {
			TimeFieldVolume ready;
			ready.Frame = PlacedAt(store, row, volume.Frame, drawn);
			ready.Rate = std::clamp(volume.Rate, 0.0f, MAXIMUM_TIME_RATE);
			ready.Feather = std::clamp(volume.Feather, 0.0f, LARGEST_SIZE);
			ready.Shape = volume.Shape;
			ready.KeepsPush = volume.KeepsPush;
			ready.ClockLag = ClockLagOf(store, row, now);
			ready.Source = row;
			const auto size = [](float value) { return std::clamp(value, 0.0f, LARGEST_SIZE); };
			switch (volume.Shape) {
			case TimeVolumeShape::Ball: ready.Size.X = size(volume.Radius); break;
			case TimeVolumeShape::Box:
				ready.Size = Vector3{size(volume.Size.X), size(volume.Size.Y), size(volume.Size.Z)} * 0.5f;
				break;
			case TimeVolumeShape::Cone: {
				const float half = std::clamp(volume.Angle, LEAST_ANGLE, MOST_ANGLE) * 0.5f *
								   std::numbers::pi_v<float> / 180.0f;
				ready.Size = {std::sin(half), std::cos(half), size(volume.Length)};
				break;
			}
			case TimeVolumeShape::Everywhere: break;
			}
			return ready;
		}

		TimeField Collect(const ecs::Store &store, bool drawn) {
			struct Found {
				Entity Row;
				const TimeVolume *Volume;
			};
			TimeField field;
			std::vector<Found> found;
			const Entity workspace = WorkspaceOf(store);
			Walked(store).Each<const TimeVolume>([&](Entity row, const TimeVolume &volume) {
				if (!volume.Enabled) return;
				if (workspace != ecs::NULL_ENTITY && !InWorkspace(store, workspace, row)) return;
				if (const char *broken = BrokenProperty(volume)) {
					ENGINE_WARN_EVERY(60.0, "a TimeVolume is not used: its {} is not a number", broken);
					return;
				}
				found.push_back({row, &volume});
			});
			if (found.empty()) return field;
			// Of two with one priority, the first made goes before.
			std::sort(found.begin(), found.end(), [](const Found &a, const Found &b) {
				return a.Volume->Priority != b.Volume->Priority ? a.Volume->Priority > b.Volume->Priority
																: a.Row.Id < b.Row.Id;
			});
			if (found.size() > MAXIMUM_TIME_VOLUMES) {
				ENGINE_WARN_EVERY(
					60.0,
					"{} TimeVolumes are on and {} count at once: the lowest priorities are left out",
					found.size(),
					MAXIMUM_TIME_VOLUMES
				);
				found.resize(MAXIMUM_TIME_VOLUMES);
			}
			const double now = WorldSeconds(store);
			for (size_t at = found.size(); at-- > 0;)
				field.Volumes[field.Count++] = Ready(store, found[at].Row, *found[at].Volume, now, drawn);
			return field;
		}

		// Turns a page in the clock of each volume whose rate changed, and takes away that of one
		// that is off.
		void TurnClocks(ecs::Store &store, double now) {
			std::vector<std::pair<Entity, TimeVolumeClock>> turned;
			std::vector<Entity> off;
			store.Query<const TimeVolume, const TimeVolumeClock>().Each(
				[&](Entity row, const TimeVolume &volume, const TimeVolumeClock &clock) {
					if (!volume.Enabled) {
						off.push_back(row);
						return;
					}
					if (!std::isfinite(volume.Rate)) return;
					const float rate = std::clamp(volume.Rate, 0.0f, MAXIMUM_TIME_RATE);
					if (clock.Rate != rate)
						turned.emplace_back(row, TimeVolumeClock{now + ClockLagOf(store, row, now), now, rate});
				}
			);
			for (const auto &[row, clock] : turned)
				store.Set(row, clock);
			for (const Entity row : off)
				store.Remove<TimeVolumeClock>(row);
		}

		// Gives each volume without a clock the one that runs beneath it at its place, so a lamp
		// lit in a stopped world lets a wave fall from where it hangs. The same on a replica,
		// whose own volumes have no other author.
		void StartClocks(ecs::Store &store, TimeField &field, double now) {
			for (size_t at = 0; at < field.Count; ++at) {
				TimeFieldVolume &volume = field.Volumes[at];
				if (store.Has<TimeVolumeClock>(volume.Source)) continue;
				double lag = 0.0;
				for (size_t under = 0; under < at; ++under)
					lag += (field.Volumes[under].ClockLag - lag) *
						   static_cast<double>(field.WeightAt(under, volume.Frame.Position));
				volume.ClockLag = lag;
				store.Set(volume.Source, TimeVolumeClock{now + lag, now, volume.Rate});
			}
		}

		// Metres from a place to the edge of a volume, below zero inside.
		float OutsideBy(const TimeFieldVolume &volume, const Vector3 &place) {
			const Vector3 local = volume.Frame.PointToObjectSpace(place);
			switch (volume.Shape) {
			case TimeVolumeShape::Ball: return local.Magnitude() - volume.Size.X;
			case TimeVolumeShape::Box:
				return std::max(
					{std::fabs(local.X) - volume.Size.X,
					 std::fabs(local.Y) - volume.Size.Y,
					 std::fabs(local.Z) - volume.Size.Z}
				);
			case TimeVolumeShape::Cone: {
				const float along = -local.Z;
				const float across = std::sqrt(local.X * local.X + local.Y * local.Y);
				return std::max(across * volume.Size.Y - along * volume.Size.X, along - volume.Size.Z);
			}
			case TimeVolumeShape::Everywhere: break;
			}
			return -LARGEST_SIZE;
		}
	}

	float TimeField::WeightAt(size_t volume, const Vector3 &place) const {
		const TimeFieldVolume &asked = Volumes[volume];
		if (asked.Shape == TimeVolumeShape::Everywhere) return 1.0f;
		const float inside = -OutsideBy(asked, place);
		if (!(inside >= 0.0f)) return 0.0f;
		if (asked.Feather < LEAST_FEATHER) return 1.0f;
		const float part = std::min(inside / asked.Feather, 1.0f);
		return part * part * (3.0f - 2.0f * part);
	}

	TimeVolumeEdge TimeField::EdgeAt(size_t volume, const Vector3 &place) const {
		const TimeFieldVolume &asked = Volumes[volume];
		TimeVolumeEdge edge{OutsideBy(asked, place), {}};
		const Vector3 local = asked.Frame.PointToObjectSpace(place);
		// From the nearest point of the volume, for a place outside.
		const auto past = [&](const Vector3 &offset) {
			edge.Distance = offset.Magnitude();
			edge.Away = edge.Distance > 1.0e-6f ? offset / edge.Distance : Vector3{};
		};
		switch (asked.Shape) {
		case TimeVolumeShape::Ball: {
			const float far = local.Magnitude();
			edge.Away = far > 1.0e-6f ? local / far : Vector3{};
			break;
		}
		case TimeVolumeShape::Box: {
			const Vector3 out{
				std::fabs(local.X) - asked.Size.X,
				std::fabs(local.Y) - asked.Size.Y,
				std::fabs(local.Z) - asked.Size.Z
			};
			const Vector3 side{
				std::copysign(1.0f, local.X), std::copysign(1.0f, local.Y), std::copysign(1.0f, local.Z)
			};
			if (edge.Distance > 0.0f)
				past(
					{side.X * std::max(out.X, 0.0f),
					 side.Y * std::max(out.Y, 0.0f),
					 side.Z * std::max(out.Z, 0.0f)}
				);
			else if (out.X >= out.Y && out.X >= out.Z)
				edge.Away = {side.X, 0.0f, 0.0f};
			else if (out.Y >= out.Z)
				edge.Away = {0.0f, side.Y, 0.0f};
			else
				edge.Away = {0.0f, 0.0f, side.Z};
			break;
		}
		case TimeVolumeShape::Cone: {
			const float sine = asked.Size.X, cosine = asked.Size.Y, length = asked.Size.Z;
			const float along = -local.Z;
			const float across = std::sqrt(local.X * local.X + local.Y * local.Y);
			const Vector3 outward =
				across > 1.0e-6f ? Vector3{local.X / across, local.Y / across, 0.0f} : Vector3{};
			const float flank = across * cosine - along * sine, mouth = along - length;
			// Along the side, from the tip. The rim is where that and the mouth meet.
			const float down = along * cosine + across * sine, rim = length * sine / cosine;
			if (edge.Distance > 0.0f && down < 0.0f)
				past(local);
			else if (edge.Distance > 0.0f && across > rim && down * cosine > length)
				past(outward * (across - rim) + Vector3{0.0f, 0.0f, -mouth});
			else if (mouth >= flank || (mouth > 0.0f && across <= rim)) {
				edge.Distance = mouth;
				edge.Away = {0.0f, 0.0f, -1.0f};
			} else {
				edge.Distance = flank;
				edge.Away = outward * cosine + Vector3{0.0f, 0.0f, sine};
			}
			break;
		}
		case TimeVolumeShape::Everywhere: return edge;
		}
		edge.Away = asked.Frame.VectorToWorldSpace(edge.Away);
		return edge;
	}

	float TimeField::RateAt(const Vector3 &place) const {
		float rate = 1.0f;
		for (size_t at = 0; at < Count; ++at)
			rate += (Volumes[at].Rate - rate) * WeightAt(at, place);
		return rate;
	}

	float TimeField::LeastRateIn(const Vector3 &centre, float radius) const {
		float least = 1.0f;
		for (size_t at = 0; at < Count; ++at) {
			const TimeFieldVolume &volume = Volumes[at];
			// The one that has all of every place leaves nothing of those before it.
			if (volume.Shape == TimeVolumeShape::Everywhere)
				least = std::min(volume.Rate, 1.0f);
			else if (!(OutsideBy(volume, centre) > radius))
				least = std::min(least, volume.Rate);
		}
		return least;
	}

	float LocalTimeScale::RateAt(const TimeField &field, const Vector3 &place) const {
		return std::min(Scale * (Volumes ? field.RateAt(place) : 1.0f), MAXIMUM_TIME_RATE);
	}

	double WorldSeconds(const ecs::Store &store) {
		const ecs::WorldTime time = store.Time();
		const auto *authority = store.Resource<world::AuthorityTick>();
		const auto *clock = store.Resource<world::ServerClock>();
		if (store.AdoptOnly() && authority != nullptr && clock != nullptr && clock->TickDelta > 0.0)
			return static_cast<double>(authority->Tick) * clock->TickDelta + time.Elapsed -
				   authority->LocalElapsed;
		return static_cast<double>(time.Tick) * static_cast<double>(time.Delta);
	}

	void SyncTimeField(ecs::Store &store) {
		const TimeField *known = store.Resource<TimeField>();
		if (!HasAny<TimeVolume>(store)) {
			if (known != nullptr && !known->Empty()) store.SetResource(TimeField{});
			return;
		}
		const double now = WorldSeconds(store);
		TurnClocks(store, now);
		TimeField field = Collect(store, false);
		StartClocks(store, field, now);
		store.SetResource(field);
	}

	const TimeField *TimeFieldOf(const ecs::Store &store) {
		const TimeField *field = store.Resource<TimeField>();
		return field != nullptr && !field->Empty() ? field : nullptr;
	}

	TimeField DrawnTimeField(const ecs::Store &store) {
		return HasAny<TimeVolume>(store) ? Collect(store, true) : TimeField{};
	}

	float TimeRateAt(const ecs::Store &store, const Vector3 &place) {
		return HasAny<TimeVolume>(store) ? Collect(store, false).RateAt(place) : 1.0f;
	}

	LocalTimeScale LocalTimeOf(const ecs::Store &store, Entity thing) {
		if (!HasAny<LocalTime>(store)) return {};
		for (Entity up = thing; up != ecs::NULL_ENTITY; up = store.ParentOf(up)) {
			const LocalTime *nearest = nullptr;
			store.EachChild(up, [&](Entity child) {
				const LocalTime *own = store.Get<LocalTime>(child);
				if (nearest == nullptr && own != nullptr && own->Enabled) nearest = own;
			});
			if (nearest == nullptr) continue;
			const float scale = std::isfinite(nearest->Scale) ? nearest->Scale : 1.0f;
			return {std::clamp(scale, 0.0f, MAXIMUM_TIME_RATE), nearest->Volumes};
		}
		return {};
	}

	void RegisterTimeVolumeComponents() {
		ecs::Components::Register<TimeVolume>("scene.TimeVolume");
		ecs::Components::Register<TimeVolumeClock>("scene.TimeVolumeClock");
		ecs::Components::Register<LocalTime>("scene.LocalTime");
		// Made anew from the volumes, which are saved.
		ecs::Components::Register<TimeField>(
			"scene.TimeField",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				std::fill_n(static_cast<TimeField *>(destination), count, TimeField{});
			}
		);
		constexpr ecs::ComponentDoc DOCS[] = {
			{"scene.TimeVolume",
			 "On a `TimeVolume`: its shape, its place on what it is under, and how fast time runs inside."},
			{"scene.TimeVolumeClock",
			 "On a `TimeVolume`: what its own clock showed when its rate last changed, and when that was."},
			{"scene.LocalTime",
			 "On a `LocalTime`: how fast time runs for what it is under, and whether a `TimeVolume` counts."},
			{"scene.TimeField",
			 "Resource: the volumes that count this tick, ready to be asked for the rate of a place. Never "
			 "sent.",
			 true},
		};
		ecs::Components::Document(DOCS);
	}

	void RegisterTimeVolumeClasses() {
		using ecs::Classes;
		ecs::EnumTable::Register(
			TimeVolumeShapeEnum().Text(),
			std::array<std::string_view, 4>{"Ball", "Box", "Cone", "Everywhere"}
		);
		const ecs::ClassId instance = Classes::Find(core::Name("Instance"));
		const ecs::ClassId volume = Classes::Register(
			"TimeVolume", instance, std::array{ecs::Components::Of<TimeVolume>()}
		);
		Classes::Property<&TimeVolume::Enabled>(volume, "Enabled");
		Classes::Computed(
			volume, part_detail::EnumFieldProperty<TimeVolume, &TimeVolume::Shape, TimeVolumeShapeEnum>("Shape")
		);
		Classes::Property<&TimeVolume::Frame>(volume, "CFrame");
		Classes::Property<&TimeVolume::Size>(volume, "Size");
		Classes::ClampedProperty<&TimeVolume::Radius, 0.0f, LARGEST_SIZE>(volume, "Radius");
		Classes::ClampedProperty<&TimeVolume::Length, 0.0f, LARGEST_SIZE>(volume, "Length");
		Classes::ClampedProperty<&TimeVolume::Angle, LEAST_ANGLE, MOST_ANGLE>(volume, "Angle");
		Classes::ClampedProperty<&TimeVolume::Rate, 0.0f, MAXIMUM_TIME_RATE>(volume, "Rate");
		Classes::ClampedProperty<&TimeVolume::Feather, 0.0f, LARGEST_SIZE>(volume, "Feather");
		Classes::Property<&TimeVolume::Priority>(volume, "Priority");
		Classes::Property<&TimeVolume::KeepsPush>(volume, "KeepsPush");
		TagDeclaredProperties(volume, core::Name("Physics"));
		constexpr ecs::PropertyDoc VOLUME_DOCS[] = {
			{"Enabled", "Whether it changes time. Off, the world's time holds there again."},
			{"Shape",
			 "`Ball` uses Radius, `Box` uses Size, `Cone` uses Length and Angle and opens along its look, "
			 "and `Everywhere` is the whole world."},
			{"CFrame",
			 "Where it is on the part or attachment it is under. Under anything else, where it is in the "
			 "world."},
			{"Size", "Edge lengths of a Box, in metres."},
			{"Radius", "Radius of a Ball, in metres."},
			{"Length", "How far a Cone reaches, in metres."},
			{"Angle", "How wide a Cone opens, in degrees from side to side, 1 to 179."},
			{"Rate",
			 "How fast time runs inside, 0 to 4. At 1 it runs as in the world, at 0.25 four times slower, "
			 "and at 0 it stands still."},
			{"Feather",
			 "How far inside its edge the full Rate is reached, in metres. At 0 the edge is hard."},
			{"Priority",
			 "Where two overlap, the higher one has the last word. An Everywhere at Rate 0 with a Cone of "
			 "Rate 1 above it is a world that only moves in a beam of light. At most 8 volumes count."},
			{"KeepsPush",
			 "Whether a thing keeps its momentum when its time speeds up again. A crate pushed while slow "
			 "then leaves fast. Off, it leaves no faster than it was seen to move."},
		};
		Classes::Document(volume, VOLUME_DOCS);

		const ecs::ClassId local = Classes::Register(
			"LocalTime", instance, std::array{ecs::Components::Of<LocalTime>()}
		);
		Classes::Property<&LocalTime::Enabled>(local, "Enabled");
		Classes::ClampedProperty<&LocalTime::Scale, 0.0f, MAXIMUM_TIME_RATE>(local, "Scale");
		Classes::Property<&LocalTime::Volumes>(local, "Volumes");
		TagDeclaredProperties(local, core::Name("Physics"));
		constexpr ecs::PropertyDoc LOCAL_DOCS[] = {
			{"Enabled", "Whether it counts. Off, the next one further up does."},
			{"Scale",
			 "How fast time runs for what it is under, 0 to 4. It multiplies the rate of the place."},
			{"Volumes",
			 "Whether a `TimeVolume` reaches what it is under. Off for the one who holds the light."},
		};
		Classes::Document(local, LOCAL_DOCS);
	}
}
