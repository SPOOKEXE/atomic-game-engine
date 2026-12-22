#include "../PropertyTags.hpp"
#include "../characters/IntentLease.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/characters/CharacterHold.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/vehicles/Seats.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace engine::scene {

	namespace {
		using ecs::Classes;
		using ecs::Components;
		using ecs::ComponentSet;
		using ecs::Entity;
		using ecs::PropertyDescriptor;

		// A direction shorter than this asks for nothing.
		constexpr float LEAST_MOVE = 1e-3f;

		constexpr ecs::ComponentDoc SEAT_COMPONENT_DOCS[] = {
			{"scene.Seat",
			 "On a `Seat`: the humanoid in it, the vehicle it drives and the occupant's lease on that "
			 "vehicle."},
		};

		constexpr ecs::PropertyDoc SEAT_DOCS[] = {
			{"Vehicle", "The VehicleController this seat drives, or nil for a passenger seat."},
			{"Occupant",
			 "The Humanoid in the seat, or nil. Set it on the server to sit somebody down, and to nil to "
			 "make them get up; a seat that is taken or not Enabled keeps who it has."},
			{"Enabled", "Whether anybody may sit here. Turning it off makes the occupant get up."},
		};

		// Whether `seat` still has its occupant: alive, held by it, and on a part.
		bool Holds(const ecs::Store &store, Entity seat, const Seat &row) {
			if (row.Occupant == ecs::NULL_ENTITY || !store.Alive(row.Occupant)) return false;
			const CharacterHold *hold = HoldOf(store, row.Occupant);
			const Humanoid *steering = store.Get<Humanoid>(row.Occupant);
			return hold != nullptr && hold->By == seat && steering != nullptr && !IsDead(*steering) &&
				   store.Has<Transform>(store.ParentOf(seat));
		}

		// Keeps the occupant's lease on the vehicle: a player's when one possesses
		// the character, a bot's otherwise. A player outranks every driver but
		// another player.
		uint32_t KeepLease(ecs::Store &store, const Seat &row) {
			const Entity player = PossessorOf(store, store.ParentOf(row.Occupant));
			const DriverKind kind = player != ecs::NULL_ENTITY ? DriverKind::Player : DriverKind::Bot;
			const Entity holder = player != ecs::NULL_ENTITY ? player : row.Occupant;
			const VehicleIntent *intent = store.Get<VehicleIntent>(row.Vehicle);
			if (row.Lease != 0 && intent != nullptr && intent->Generation == row.Lease &&
				intent->Kind == kind && intent->Holder == holder)
				return row.Lease;
			(void)ReleaseVehicleDriver(store, row.Vehicle, row.Lease);
			return kind == DriverKind::Player ? GrantVehicleDriver(store, row.Vehicle, player)
											  : AcquireVehicleDriver(store, row.Vehicle, kind, holder);
		}

		template <auto Member> PropertyDescriptor SeatReference(std::string_view name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = ecs::PropertyType::Reference;
			property.Size = sizeof(Entity);
			property.Kind = ecs::PropertyKind::Computed;
			property.Reads = &ComponentSet::Intern({Components::Of<Seat>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, Entity instance, void *out) {
				const Seat *row = store.Get<Seat>(instance);
				if (row == nullptr) return false;
				*static_cast<Entity *>(out) = row->*Member;
				return true;
			};
			return property;
		}
	}

	ecs::Entity SeatOf(const ecs::Store &store, ecs::Entity humanoid) {
		const CharacterHold *hold = HoldOf(store, humanoid);
		return hold != nullptr && hold->Kind == HoldKind::Seat ? hold->By : ecs::NULL_ENTITY;
	}

	core::CFrame SeatedFrame(const ecs::Store &store, ecs::Entity seat) {
		return ResolveAttachment(store, seat) * core::CFrame(core::Vector3{0.0f, SEATED_HEIGHT, 0.0f});
	}

	bool LeaveSeat(ecs::Store &store, ecs::Entity seat) {
		const Seat *row = store.Get<Seat>(seat);
		if (store.AdoptOnly() || row == nullptr || row->Occupant == ecs::NULL_ENTITY) return false;
		(void)ReleaseVehicleDriver(store, row->Vehicle, row->Lease);
		Seat empty = *row;
		empty.Occupant = ecs::NULL_ENTITY;
		empty.Lease = 0;
		store.Set(seat, empty);
		return true;
	}

	bool Sit(ecs::Store &store, ecs::Entity seat, ecs::Entity humanoid) {
		const Seat *row = store.Get<Seat>(seat);
		if (store.AdoptOnly() || row == nullptr) return false;
		if (humanoid == ecs::NULL_ENTITY) {
			(void)LeaveSeat(store, seat);
			return true;
		}
		if (row->Occupant == humanoid && Holds(store, seat, *row)) return true;
		if (!row->Enabled || Holds(store, seat, *row) || !store.Has<Transform>(store.ParentOf(seat)) ||
			!HoldCharacter(store, humanoid, HoldKind::Seat, seat))
			return false;
		(void)LeaveSeat(store, seat);
		store.GetMutable<Seat>(seat)->Occupant = humanoid;
		const Entity root = RootOfHumanoid(store, humanoid);
		store.GetMutable<Transform>(root)->Frame = SeatedFrame(store, seat);
		return true;
	}

	VehicleCommand DriveTowards(const core::CFrame &chassis, const core::Vector3 &move) {
		const float ahead = move.Dot(chassis.LookVector()), right = move.Dot(chassis.RightVector());
		const float most = std::max(std::abs(ahead), std::abs(right));
		VehicleCommand command;
		if (!(most > LEAST_MOVE)) return command;
		const float pace = std::min(move.Magnitude(), 1.0f);
		command.Throttle = ahead / most * pace;
		command.Steering = right / most * pace;
		return command;
	}

	size_t DriveSeats(ecs::Store &store) {
		if (store.AdoptOnly()) return 0;
		std::vector<Entity> taken;
		store.Each<const Seat>([&](Entity seat, const Seat &row) {
			if (row.Occupant != ecs::NULL_ENTITY) taken.push_back(seat);
		});
		std::sort(taken.begin(), taken.end(), [](Entity a, Entity b) { return a.Id < b.Id; });
		size_t kept = 0;
		for (const Entity seat : taken) {
			Seat row = *store.Get<Seat>(seat);
			const IntentCommand asked = CommandOf(store, row.Occupant);
			if (!row.Enabled || asked.Jump || !Holds(store, seat, row)) {
				(void)LeaveSeat(store, seat);
				continue;
			}
			kept++;
			const VehicleController *vehicle = store.Get<VehicleController>(row.Vehicle);
			if (vehicle == nullptr) continue;
			if (const uint32_t lease = KeepLease(store, row); lease != row.Lease) {
				row.Lease = lease;
				store.Set(seat, row);
			}
			if (const Transform *chassis = store.Get<Transform>(vehicle->Chassis))
				(void)WriteVehicleIntent(
					store, row.Vehicle, row.Lease, DriveTowards(chassis->Frame, asked.Move)
				);
		}
		return kept;
	}

	void RegisterSeatComponent() {
		Components::Register<Seat>("scene.Seat");
		Components::Document(SEAT_COMPONENT_DOCS);
	}

	void RegisterSeatClass() {
		const ecs::ClassId seat =
			Classes::Register("Seat", AttachmentClass(), std::array{Components::Of<Seat>()});
		Classes::Property<&Seat::Enabled>(seat, "Enabled");
		PropertyDescriptor vehicle = SeatReference<&Seat::Vehicle>("Vehicle");
		vehicle.Set = [](ecs::Store &store, Entity instance, const void *value) {
			Seat *row = store.GetMutable<Seat>(instance);
			if (row == nullptr) return false;
			const Entity next = *static_cast<const Entity *>(value);
			if (next == row->Vehicle) return true;
			(void)ReleaseVehicleDriver(store, row->Vehicle, row->Lease);
			row->Vehicle = next;
			row->Lease = 0;
			return true;
		};
		Classes::Computed(seat, vehicle);
		PropertyDescriptor occupant = SeatReference<&Seat::Occupant>("Occupant");
		occupant.Set = [](ecs::Store &store, Entity instance, const void *value) {
			return Sit(store, instance, *static_cast<const Entity *>(value));
		};
		Classes::Computed(seat, occupant);
		TagDeclaredProperties(seat, core::Name("Physics"));
		Classes::Document(seat, SEAT_DOCS);
	}
}
