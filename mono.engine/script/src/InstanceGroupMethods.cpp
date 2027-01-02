// See `InstanceGroupMethods.hpp`.

#include "InstanceGroupMethods.hpp"

#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/meshes/InstanceGroup.hpp>
#include <engine/script/ScriptCall.hpp>

#include <cmath>
#include <cstdint>
#include <vector>

namespace engine::script {
	namespace {
		constexpr const char *INSTANCE_GROUP_CLASS = "InstanceGroup";
		constexpr size_t MOST_BYTES = scene::MAX_INSTANCE_POINTS * scene::INSTANCE_POINT_BYTES;

		const scene::InstanceGroup &RequireInstanceGroup(ScriptCall &call) {
			const auto *group = call.World().Get<scene::InstanceGroup>(call.Subject());
			if (group == nullptr) call.Raise("only an InstanceGroup has points");
			return *group;
		}

		// A client may change only groups it made itself, and a server only shared ones.
		void RequireOwnInstanceGroup(ScriptCall &call) {
			(void)RequireInstanceGroup(call);
			const ecs::Store &store = call.World();
			const bool client = (call.Role().Client && !call.Role().Server) || store.AdoptOnly();
			const bool local = ecs::IsClientLocalInstance(store, call.Subject());
			if (client && !(local && ecs::Store::IsPredicted(call.Subject())))
				call.Raise("client scripts may only change their own local instances");
			if (!client && local) call.Raise("server scripts cannot change client-local instances");
		}

		// A whole number that fits a word, or raises.
		uint32_t AsWord(ScriptCall &call, size_t index, const char *message) {
			const double value = call.AsNumber(index);
			if (!(value >= 0.0 && value <= 4'294'967'295.0) || std::floor(value) != value)
				call.Raise(message);
			return static_cast<uint32_t>(value);
		}

		std::vector<scene::InstancePoint> AsPoints(ScriptCall &call, size_t index) {
			std::vector<scene::InstancePoint> points;
			if (!scene::ReadInstancePoints(call.AsBytes(index, MOST_BYTES), points))
				call.Raise("points take 48 bytes each");
			return points;
		}

		std::vector<scene::InstancePoint> AsFramePoints(ScriptCall &call) {
			if (call.ListLength(0) > scene::MAX_INSTANCE_POINTS) call.Raise("too many frames for one group");
			const uint32_t mesh = call.IsNil(1) ? 0 : AsWord(call, 1, "a mesh is an InstanceMesh.Index");
			std::vector<core::CFrame> frames;
			call.ReadFrames(0, frames);
			std::vector<scene::InstancePoint> points;
			points.reserve(frames.size());
			for (const core::CFrame &frame : frames)
				points.push_back(
					scene::MakeInstancePoint(frame, {1.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 1.0f}, mesh)
				);
			return points;
		}

		void SetPoints(ScriptCall &call) {
			RequireOwnInstanceGroup(call);
			call.ReturnBoolean(scene::SetInstancePoints(call.World(), call.Subject(), AsPoints(call, 0)));
		}

		void WritePoints(ScriptCall &call) {
			RequireOwnInstanceGroup(call);
			const uint32_t first = AsWord(call, 0, "WritePoints counts points from 0");
			call.ReturnBoolean(
				scene::WriteInstancePoints(call.World(), call.Subject(), first, AsPoints(call, 1))
			);
		}

		void SetFrames(ScriptCall &call) {
			RequireOwnInstanceGroup(call);
			call.ReturnBoolean(scene::SetInstancePoints(call.World(), call.Subject(), AsFramePoints(call)));
		}

		void AddFrames(ScriptCall &call) {
			RequireOwnInstanceGroup(call);
			const std::vector<scene::InstancePoint> points = AsFramePoints(call);
			const size_t held = scene::InstancePointCount(RequireInstanceGroup(call));
			call.ReturnBoolean(scene::WriteInstancePoints(call.World(), call.Subject(), held, points));
		}

		void GetPoints(ScriptCall &call) {
			const std::vector<scene::InstancePoint> points =
				scene::InstancePointsOf(RequireInstanceGroup(call));
			call.ReturnBytes(std::as_bytes(std::span(points)));
		}

		void GetPointCount(ScriptCall &call) {
			call.ReturnNumber(static_cast<double>(scene::InstancePointCount(RequireInstanceGroup(call))));
		}
	}

	std::span<const InstanceMethod> InstanceGroupInstanceMethods() {
		static constexpr InstanceMethod METHODS[] = {
			{"SetPoints", SetPoints, INSTANCE_GROUP_CLASS},
			{"WritePoints", WritePoints, INSTANCE_GROUP_CLASS},
			{"SetFrames", SetFrames, INSTANCE_GROUP_CLASS},
			{"AddFrames", AddFrames, INSTANCE_GROUP_CLASS},
			{"GetPoints", GetPoints, INSTANCE_GROUP_CLASS},
			{"GetPointCount", GetPointCount, INSTANCE_GROUP_CLASS},
		};
		return METHODS;
	}
}
