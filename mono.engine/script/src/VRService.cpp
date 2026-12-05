// `VRService`, over `scene::HeadsetState` and `scene::DeviceProfile`.
//
// The host owns the headset: Studio's device emulator writes the resources
// today, and an XR runtime adapter would write the same ones. This file only
// answers from them, so a script cannot tell an emulated headset from a real
// one, which is the point of emulating it.
//
// Present on every world. Without a headset `VREnabled` is false,
// `GetUserCFrame` is the identity and `GetUserCFrameEnabled` is false, which is
// what Roblox answers on a desktop.

#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/Device.hpp>
#include <engine/script/LuauTags.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ServiceCatalogue.hpp>
#include <engine/script/ServiceSurface.hpp>

#include <array>

namespace engine::script {
	namespace {
		constexpr const char *VR_METHODS_KEY = "engine.vrservice.methods";

		const scene::HeadsetState *Headset(ScriptCall &call) {
			return call.World().Resource<scene::HeadsetState>();
		}

		// The `Enum.UserCFrame` argument, raising on anything else.
		scene::UserCFrame ReadPoint(ScriptCall &call) {
			core::Name member;
			if (!call.ReadEnum(0, core::Name("UserCFrame"), member)) {
				call.Raise("expected an Enum.UserCFrame");
			}
			for (size_t index = 0; index < scene::USER_CFRAME_COUNT; index++) {
				const auto point = static_cast<scene::UserCFrame>(index);
				if (member.Text() == scene::Describe(point)) {
					return point;
				}
			}
			call.Raise("expected an Enum.UserCFrame");
			return scene::UserCFrame::Head;
		}

		// `VRService.VREnabled`: a headset is offered and tracking.
		void GetVrEnabled(ScriptCall &call) {
			const scene::DeviceProfile *device = scene::EmulatedDevice(call.World());
			const bool offered = device == nullptr || device->Has(scene::DeviceInput::Headset);
			call.ReturnBoolean(offered && Headset(call) != nullptr);
		}

		// `VRService:GetUserCFrame(type)`: the tracked pose, identity untracked.
		void GetUserCFrame(ScriptCall &call) {
			const scene::UserCFrame point = ReadPoint(call);
			const scene::HeadsetState *headset = Headset(call);
			call.ReturnCFrame(headset != nullptr ? headset->Pose(point) : core::CFrame{});
		}

		// `VRService:GetUserCFrameEnabled(type)`.
		void GetUserCFrameEnabled(ScriptCall &call) {
			const scene::UserCFrame point = ReadPoint(call);
			const scene::HeadsetState *headset = Headset(call);
			call.ReturnBoolean(headset != nullptr && headset->Tracked[static_cast<size_t>(point)]);
		}

		// `VRService:RecenterUserHeadCFrame()`: asks the host to make the
		// current head the neutral one. Nothing without a headset.
		void RecenterUserHeadCFrame(ScriptCall &call) {
			if (auto *headset = call.World().ResourceMutable<scene::HeadsetState>()) {
				headset->RecenterRequests++;
			}
			call.ReturnNil();
		}
	}

	const ServiceSurface &VRServiceSurface() {
		static constexpr std::array<ServiceMethod, 3> METHODS{{
			{"GetUserCFrame", GetUserCFrame},
			{"GetUserCFrameEnabled", GetUserCFrameEnabled},
			{"RecenterUserHeadCFrame", RecenterUserHeadCFrame},
		}};

		static constexpr std::array<ServiceProperty, 1> PROPERTIES{{
			{"VREnabled", GetVrEnabled, nullptr},
		}};

		// Fired by each language's input pump from `HeadsetState`'s two frames,
		// with the point and its new pose.
		static constexpr std::array<ServiceSignal, 1> SIGNALS{{
			{"UserCFrameChanged", SignalKind::Input, "UserCFrameChanged"},
		}};

		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "VRService";
			surface.Methods = METHODS;
			surface.Properties = PROPERTIES;
			surface.Signals = SIGNALS;

			// A live property needs a userdata in Luau; see `ServiceSurface`.
			surface.Tag = TAG_VR_SERVICE;
			surface.MethodsKey = VR_METHODS_KEY;
			return surface;
		}();
		return SURFACE;
	}
}
