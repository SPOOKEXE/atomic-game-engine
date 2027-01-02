#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/inputactions/World.hpp>
#include <engine/scene/devices/VirtualDevices.hpp>
#include <engine/script/DeviceActions.hpp>
#include <engine/script/VirtualDeviceService.hpp>

#include <algorithm>
#include <limits>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace engine::script {
	namespace {
		using inputactions::ActionValue;
		using inputactions::DeviceHandle;
		using inputactions::InputActions;
		using scene::VirtualDevice;
		using scene::VirtualDeviceEvent;
		using scene::VirtualDeviceRegistry;
		using scene::VirtualDeviceSchema;
		using scene::VirtualDeviceStatus;
		using scene::VirtualDeviceValue;

		static_assert(scene::MAX_VIRTUAL_DEVICE_VALUES == inputactions::MAXIMUM_SOURCE_FIELDS);
		static_assert(scene::MAX_VIRTUAL_DEVICE_PLAYERS == inputactions::MAXIMUM_SLOTS);
		static_assert(
			static_cast<size_t>(scene::VirtualDeviceValueType::Count) ==
			static_cast<size_t>(inputactions::ValueKind::Count)
		);

		// Values passed on in one tick. Half of what the actions queue holds, so that a
		// burst from a script can never cost the player a key. The rest waits a tick.
		constexpr size_t MOST_PUBLISHED = 512;
		// Ticks before a device the actions had no room for is offered again.
		constexpr uint64_t RETRY_TICKS = 60;

		// One device's place among the actions.
		struct DeviceLink {
			ecs::Entity Device;
			DeviceHandle Source;
			// What the actions were last told of each field, neutral after a cancel.
			std::vector<VirtualDeviceValue> Told;
			std::shared_ptr<const VirtualDeviceSchema> Schema;
			// The slot it belongs to, and whether nobody plays there yet.
			//@{
			uint8_t Slot = inputactions::NO_SLOT;
			bool Unplaced = false;
			//@}
			// When to offer it again, while `Source` is not valid.
			uint64_t Retry = 0;
		};

		// How far a world's actions have followed its devices.
		struct VirtualDeviceActions {
			std::vector<DeviceLink> Links;
			// The last transition passed on.
			uint64_t Cursor = 0;
			// The link that is served first, so that no device starves behind a busy one.
			size_t First = 0;
		};

		float Single(double number) {
			constexpr double MOST = std::numeric_limits<float>::max();
			return static_cast<float>(std::clamp(number, -MOST, MOST));
		}

		ActionValue Convert(const VirtualDeviceValue &value) {
			if (const auto *pose = std::get_if<scene::VirtualPose>(&value)) {
				ActionValue out = ActionValue::Of(pose->Frame);
				out.PositionValid = pose->PositionValid;
				out.OrientationValid = pose->OrientationValid;
				return out;
			}
			if (const auto *number = std::get_if<double>(&value)) return ActionValue::Of(Single(*number));
			if (const auto *flag = std::get_if<bool>(&value)) return ActionValue::Of(*flag);
			if (const auto *pair = std::get_if<core::Vector2>(&value)) return ActionValue::Of(*pair);
			return ActionValue::Of(std::get<core::Vector3>(value));
		}

		void Forget(DeviceLink &link) {
			link.Told.clear();
			for (const scene::VirtualDeviceField &field : link.Schema->Fields)
				link.Told.push_back(scene::EmptyVirtualDeviceValue(field.Type));
		}

		void Open(InputActions &actions, DeviceLink &link, const VirtualDevice &device, uint64_t tick) {
			link.Slot = ActionSlotOf(device.Options.LocalPlayer);
			link.Unplaced = actions.Slot(link.Slot) == nullptr;
			inputactions::SourceDescription source;
			source.Definition = device.DefinitionName;
			source.Instance = device.Options.Name;
			source.Slot = link.Unplaced ? inputactions::NO_SLOT : link.Slot;
			for (const scene::VirtualDeviceField &field : link.Schema->Fields)
				source.Fields.push_back({field.Name, static_cast<inputactions::ValueKind>(field.Type)});
			link.Source = actions.OpenSource(source);
			if (link.Source.IsValid()) return;
			if (link.Retry == 0)
				ENGINE_WARN(
					"virtual device {}/{} cannot drive actions yet: another source has its name, or too many "
					"devices are connected",
					source.Definition,
					source.Instance
				);
			link.Retry = tick + RETRY_TICKS;
		}

		// Passes one field on. False when it is not what the actions already have.
		bool Tell(InputActions &actions, DeviceLink &link, size_t field, const VirtualDeviceValue &value) {
			if (link.Told[field] == value) return false;
			(void)actions.Publish(link.Source, static_cast<uint8_t>(field), Convert(value));
			link.Told[field] = value;
			return true;
		}

		// Follows the devices through everything that happened to them since last time.
		void Follow(
			InputActions &actions,
			VirtualDeviceActions &world,
			const VirtualDeviceRegistry &registry,
			size_t &published
		) {
			uint64_t missed = 0;
			while (const VirtualDeviceEvent *event = registry.Next(world.Cursor, missed)) {
				world.Cursor = event->Index;
				const auto link = std::ranges::find(world.Links, event->Device, &DeviceLink::Device);
				if (link == world.Links.end() || !link->Source.IsValid()) continue;
				const bool ended = event->Kind == scene::VirtualDeviceEventKind::Status &&
								   event->After != VirtualDeviceStatus::Connected &&
								   event->Before == VirtualDeviceStatus::Connected;
				if (ended) {
					(void)actions.CancelSource(link->Source);
					Forget(*link);
					continue;
				}
				if (event->Kind != scene::VirtualDeviceEventKind::Data || event->Sample == nullptr) continue;
				const auto &values = event->Sample->Values;
				// Only a button has edges that a later value would hide.
				for (size_t field = 0; field < values.size() && field < link->Told.size(); field++) {
					if (!std::holds_alternative<bool>(values[field]) || published >= MOST_PUBLISHED) continue;
					if (Tell(actions, *link, field, values[field])) published++;
				}
			}
			if (missed == 0) return;
			// What went by unseen may have held or ended anything, so nothing is held.
			for (DeviceLink &link : world.Links) {
				if (!link.Source.IsValid()) continue;
				(void)actions.CancelSource(link.Source);
				Forget(link);
			}
		}

		// Passes on the newest values, as many as there is room for.
		void PublishNewest(
			InputActions &actions,
			VirtualDeviceActions &world,
			const VirtualDeviceRegistry &registry,
			size_t &published
		) {
			const size_t count = world.Links.size();
			const size_t first = count == 0 ? 0 : world.First % count;
			for (size_t step = 0; step < count; step++) {
				const size_t at = (first + step) % count;
				DeviceLink &link = world.Links[at];
				const VirtualDevice *device = registry.Find(link.Device);
				if (!link.Source.IsValid() || device->Status != VirtualDeviceStatus::Connected) continue;
				for (size_t field = 0; field < link.Told.size(); field++) {
					if (published >= MOST_PUBLISHED) {
						world.First = at;
						return;
					}
					if (Tell(actions, link, field, device->Current->Values[field])) published++;
				}
			}
		}
	}

	uint8_t ActionSlotOf(uint32_t localPlayer) {
		return localPlayer >= 1 && localPlayer <= inputactions::MAXIMUM_SLOTS
				   ? static_cast<uint8_t>(localPlayer - 1)
				   : inputactions::NO_SLOT;
	}

	void SyncDeviceActions(ecs::Store &store) {
		InputActions *actions = inputactions::ActionsOf(store);
		const auto *registry = store.Resource<VirtualDeviceRegistry>();
		if (actions == nullptr || registry == nullptr) return;
		if (store.Resource<VirtualDeviceActions>() == nullptr) {
			if (registry->Devices().empty()) return;
			store.SetResource(VirtualDeviceActions{});
		}
		ENGINE_PROFILE_CAT("virtual device actions", core::ProfileCategory::Script);
		// A runtime that ended while its device held a button.
		ReapEndedRuntimes(store);
		actions = inputactions::ActionsOf(store);
		registry = store.Resource<VirtualDeviceRegistry>();
		auto &world = *store.ResourceMutable<VirtualDeviceActions>();
		const uint64_t tick = store.Time().Tick;

		for (const VirtualDevice &device : registry->Devices()) {
			if (device.Options.ServerLocal) continue;
			auto link = std::ranges::find(world.Links, device.Handle, &DeviceLink::Device);
			if (link == world.Links.end()) {
				world.Links.push_back({device.Handle, {}, {}, device.Schema});
				link = std::prev(world.Links.end());
				Forget(*link);
			}
			if (!link->Source.IsValid()) {
				if (tick >= link->Retry) Open(*actions, *link, device, tick);
				continue;
			}
			// Its player may sit down after it was made, or leave and come back.
			const bool empty = actions->Slot(link->Slot) == nullptr;
			if (link->Unplaced && !empty) (void)actions->AssignDevice(link->Source, link->Slot);
			link->Unplaced = empty;
		}

		size_t published = 0;
		Follow(*actions, world, *registry, published);
		std::erase_if(world.Links, [&](const DeviceLink &link) {
			if (registry->Find(link.Device) != nullptr) return false;
			(void)actions->CloseSource(link.Source);
			return true;
		});
		PublishNewest(*actions, world, *registry, published);
	}

	void InstallDeviceActions(ecs::Scheduler &scheduler) {
		if (scheduler.HasSystem("virtual-device-actions", ecs::Phase::Input)) return;
		scheduler.Add(
			"virtual-device-actions",
			ecs::Phase::Input,
			SyncDeviceActions,
			ecs::SystemOrder{{}, {}, {"input-actions"}, {}},
			ecs::SystemLifetime::Portable
		);
		scheduler.SetCategory("virtual-device-actions", core::ProfileCategory::Script);
	}

	void RegisterDeviceActionComponents() {
		ecs::Components::Register<VirtualDeviceActions>(
			"script.VirtualDeviceActions",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<VirtualDeviceActions *>(destination);
				for (size_t index = 0; index < count; index++)
					rows[index] = {};
			}
		);
	}
}
