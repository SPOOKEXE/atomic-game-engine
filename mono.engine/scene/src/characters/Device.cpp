#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/Device.hpp>

namespace engine::scene {

	bool HeadsetState::Changed(UserCFrame point) const {
		const size_t index = static_cast<size_t>(point);
		const core::CFrame &now = Poses[index];
		const core::CFrame &before = Previous[index];
		return now.Position.X != before.Position.X || now.Position.Y != before.Position.Y ||
			   now.Position.Z != before.Position.Z || now.QuaternionX != before.QuaternionX ||
			   now.QuaternionY != before.QuaternionY || now.QuaternionZ != before.QuaternionZ ||
			   now.QuaternionW != before.QuaternionW;
	}

	bool HeadsetState::AnyChanged() const {
		for (size_t index = 0; index < USER_CFRAME_COUNT; index++) {
			if (Changed(static_cast<UserCFrame>(index))) return true;
		}
		return false;
	}

	const char *Describe(UserCFrame point) {
		switch (point) {
		case UserCFrame::Head:
			return "Head";
		case UserCFrame::LeftHand:
			return "LeftHand";
		case UserCFrame::RightHand:
			return "RightHand";
		case UserCFrame::Floor:
		case UserCFrame::Count:
			break;
		}
		return "Floor";
	}

	void HeadsetState::Roll() {
		for (size_t index = 0; index < USER_CFRAME_COUNT; index++) {
			Previous[index] = Poses[index];
		}
	}

	const DeviceProfile *EmulatedDevice(const ecs::Store &store) {
		return store.Resource<DeviceProfile>();
	}

	// Both cross a snapshot with their plain layout, so a recording replays the
	// device it was made on and the head it was made with.
	void RegisterDeviceComponents() {
		ecs::Components::Register<DeviceProfile>("scene.DeviceProfile");
		ecs::Components::Register<HeadsetState>("scene.HeadsetState");

		// In `UserCFrame` order, which is Roblox's.
		static const std::string_view USER_CFRAMES[] = {
			Describe(UserCFrame::Head),
			Describe(UserCFrame::LeftHand),
			Describe(UserCFrame::RightHand),
			Describe(UserCFrame::Floor)
		};
		ecs::EnumTable::Register("UserCFrame", USER_CFRAMES);
	}
}
