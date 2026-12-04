// See `BoneControllerMethods.hpp`.

#include "BoneControllerMethods.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/scene/characters/Skinning.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/script/ScriptCall.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <string>
#include <vector>

namespace engine::script {

	namespace {
		void RequireController(ScriptCall &call, const char *method) {
			if (call.World().Get<scene::IKBoneController>(call.Subject()) == nullptr)
				call.Raise((std::string(method) + " needs an IK bone controller").c_str());
		}

		void RequireCustom(ScriptCall &call, const char *method) {
			if (call.World().Get<scene::IKCustomChain>(call.Subject()) == nullptr)
				call.Raise((std::string(method) + " needs an IKCustomBoneController").c_str());
		}

		ScriptValue Frame(const core::CFrame &frame) {
			ScriptValue out(ValueTag::CFrame);
			out.Frame = frame;
			return out;
		}
	}

	void BoneControllerSolve(ScriptCall &call) {
		RequireController(call, "Solve");
		call.ReturnBoolean(scene::SolveBoneController(call.World(), call.Subject()));
	}

	void BoneControllerGetChain(ScriptCall &call) {
		RequireController(call, "GetChain");
		const std::vector<ecs::Entity> chain = scene::BoneChainOf(call.World(), call.Subject());
		call.ReturnInstances(chain);
	}

	void BoneControllerSetChain(ScriptCall &call) {
		RequireCustom(call, "SetChain");
		std::vector<ecs::Entity> bones;
		call.ReadInstances(0, bones);
		call.ReturnBoolean(scene::SetBoneChain(call.World(), call.Subject(), bones));
	}

	void BoneControllerAddBone(ScriptCall &call) {
		RequireCustom(call, "AddBone");
		std::vector<ecs::Entity> bones = scene::BoneChainOf(call.World(), call.Subject());
		bones.push_back(call.AsInstance(0));
		call.ReturnBoolean(scene::SetBoneChain(call.World(), call.Subject(), bones));
	}

	void BoneControllerClearChain(ScriptCall &call) {
		RequireCustom(call, "ClearChain");
		(void)scene::SetBoneChain(call.World(), call.Subject(), {});
		call.ReturnNil();
	}

	void BoneControllerGetBoneInterpolations(ScriptCall &call) {
		RequireController(call, "GetBoneInterpolations");
		const bool blend = !call.IsNil(0);
		const float alpha = blend ? std::clamp(float(call.AsNumber(0)), 0.0f, 1.0f) : 0.0f;
		ScriptValue out(ValueTag::Array);
		const std::vector<scene::BoneInterpolation> record =
			scene::BoneInterpolations(call.World(), call.Subject());
		for (size_t i = 0; i < record.size(); ++i) {
			const scene::BoneInterpolation &entry = record[i];
			ScriptValue row(ValueTag::Map);
			// A value cannot carry an instance, so a row names its bone by its
			// place in the chain the solve used: `GetChain()[Index]`.
			ScriptValue index(ValueTag::Number);
			index.Number = double(i + 1);
			row.Entries.emplace_back("Index", std::move(index));
			row.Entries.emplace_back("Previous", Frame(entry.Previous));
			row.Entries.emplace_back("Current", Frame(entry.Current));
			if (blend) {
				const core::CFrame mixed(
					entry.Previous.Position + (entry.Current.Position - entry.Previous.Position) * alpha,
					glm::slerp(entry.Previous.Rotation(), entry.Current.Rotation(), alpha)
				);
				row.Entries.emplace_back("Interpolated", Frame(mixed));
			}
			out.Items.push_back(std::move(row));
		}
		call.ReturnValue(out);
	}

	void BoneControllerGetTargetError(ScriptCall &call) {
		RequireController(call, "GetTargetError");
		if (const auto error = scene::BoneControllerError(call.World(), call.Subject()))
			call.ReturnNumber(*error);
		else
			call.ReturnNil();
	}
}
