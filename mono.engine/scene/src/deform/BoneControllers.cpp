// See `engine/scene/deform/BoneControllers.hpp`.
//
// A bone's world frame is parent * Rest * Transform (`ResolveBone`), so a
// wanted world frame W gives Transform = Rest^-1 * parent^-1 * W, with parent
// recovered as world * (Rest * Transform)^-1.

#include "../PropertyTags.hpp"
#include "EnumField.hpp"

#include <engine/core/Kinematics.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/characters/Skinning.hpp>
#include <engine/scene/deform/BoneControllers.hpp>
#include <engine/scene/deform/MeshTracker.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <map>
#include <mutex>

namespace engine::scene {

	namespace {
		namespace kin = core::kinematics;
		using core::CFrame;
		using core::Vector3;

		std::mutex &Lock() {
			static std::mutex lock;
			return lock;
		}

		// How far each controller's tip ended from its target, by (world,
		// controller).
		std::map<std::pair<uint64_t, uint64_t>, float> &Errors() {
			static std::map<std::pair<uint64_t, uint64_t>, float> errors;
			return errors;
		}

		// Last solve per (world, controller).
		std::map<std::pair<uint64_t, uint64_t>, std::vector<BoneInterpolation>> &Solves() {
			static std::map<std::pair<uint64_t, uint64_t>, std::vector<BoneInterpolation>> solves;
			return solves;
		}

		CFrame Blend(const CFrame &from, const CFrame &to, float weight) {
			const float w = std::clamp(weight, 0.0f, 1.0f);
			return CFrame(from.Position + (to.Position - from.Position) * w, glm::slerp(from.Rotation(), to.Rotation(), w));
		}
	}

	const core::Name &IKSolverEnum() {
		static const core::Name name("IKSolver");
		return name;
	}

	ecs::ClassId IKHierarchyBoneControllerClass() {
		return ecs::Classes::Find(core::Name("IKHierarchyBoneController"));
	}

	ecs::ClassId IKCustomBoneControllerClass() {
		return ecs::Classes::Find(core::Name("IKCustomBoneController"));
	}

	std::optional<CFrame> TargetFrameOf(const ecs::Store &store, ecs::Entity target) {
		if (target == ecs::NULL_ENTITY || !store.Alive(target)) return std::nullopt;
		if (store.Get<TrackedVertex>(target) || store.Get<TrackedTriangle>(target)) {
			const std::optional<MeshPoint> point = EvaluateTracked(store, target);
			if (!point) return std::nullopt;
			return point->Frame();
		}
		if (store.Get<Bone>(target)) return ResolveBone(store, target);
		if (const Attachment *attachment = store.Get<Attachment>(target)) return attachment->WorldFrame;
		if (const Transform *transform = store.Get<Transform>(target)) return transform->Frame;
		return std::nullopt;
	}

	std::vector<ecs::Entity> BoneChainOf(const ecs::Store &store, ecs::Entity controller) {
		std::vector<ecs::Entity> chain;
		if (const IKHierarchyChain *hierarchy = store.Get<IKHierarchyChain>(controller)) {
			ecs::Entity bone = hierarchy->RootBone;
			const size_t limit = hierarchy->ChainLength > 0 ? size_t(hierarchy->ChainLength) : 256;
			while (bone != ecs::NULL_ENTITY && store.Alive(bone) && store.Get<Bone>(bone) && chain.size() < limit) {
				chain.push_back(bone);
				ecs::Entity next = ecs::NULL_ENTITY;
				store.EachChild(bone, [&](ecs::Entity child) {
					if (next == ecs::NULL_ENTITY && store.Get<Bone>(child)) next = child;
				});
				bone = next;
			}
		} else if (const IKCustomChain *custom = store.Get<IKCustomChain>(controller)) {
			for (uint32_t i = 0; i < std::min<uint32_t>(custom->Count, IK_CUSTOM_CAPACITY); ++i)
				if (store.Alive(custom->Bones[i]) && store.Get<Bone>(custom->Bones[i])) chain.push_back(custom->Bones[i]);
		}
		return chain;
	}

	bool SetBoneChain(ecs::Store &store, ecs::Entity controller, std::span<const ecs::Entity> bones) {
		IKCustomChain *custom = store.GetMutable<IKCustomChain>(controller);
		if (custom == nullptr || bones.size() > IK_CUSTOM_CAPACITY) return false;
		for (const ecs::Entity bone : bones)
			if (!store.Alive(bone) || store.Get<Bone>(bone) == nullptr) return false;
		*custom = IKCustomChain{};
		custom->Count = uint32_t(bones.size());
		std::copy(bones.begin(), bones.end(), custom->Bones);
		return true;
	}

	bool SolveBoneController(ecs::Store &store, ecs::Entity controller) {
		const IKBoneController *settings = store.Get<IKBoneController>(controller);
		if (settings == nullptr || !settings->Enabled) return false;
		const std::vector<ecs::Entity> chain = BoneChainOf(store, controller);
		const std::optional<CFrame> target = TargetFrameOf(store, settings->Target);
		if (chain.size() < 2 || !target) return false;

		std::vector<CFrame> worlds;
		std::vector<Vector3> joints;
		for (const ecs::Entity bone : chain) {
			worlds.push_back(ResolveBone(store, bone));
			joints.push_back(worlds.back().Position);
		}
		const std::optional<CFrame> pole = TargetFrameOf(store, settings->Pole);
		kin::ChainOptions options;
		options.Iterations = std::clamp(settings->Iterations, 1, 1000);
		options.Tolerance = settings->Tolerance;
		if (pole) options.Pole = pole->Position;

		std::vector<CFrame> solved;
		if (settings->Solver == IKSolver::Ccd) {
			const std::vector<CFrame> locals = kin::ToLocal(CFrame(), worlds);
			const kin::CcdResult result = kin::Ccd(CFrame(), locals, target->Position, options);
			solved = kin::Forward(CFrame(), result.Locals);
		} else if (settings->Solver == IKSolver::TwoBone && joints.size() == 3) {
			const kin::TwoBoneResult result = kin::TwoBone(
				joints[0], joints[1], joints[2], target->Position, pole ? std::optional(pole->Position) : std::nullopt
			);
			solved = kin::Aim(worlds, std::vector<Vector3>{joints[0], result.Mid, result.Tip});
		} else {
			const kin::FabrikResult result = kin::Fabrik(joints, target->Position, options);
			solved = kin::Aim(worlds, result.Joints);
		}

		std::vector<BoneInterpolation> record;
		for (size_t i = 0; i < chain.size(); ++i) {
			Bone *bone = store.GetMutable<Bone>(chain[i]);
			const CFrame local = bone->Rest * bone->Transform;
			// Re-resolved, because the bones above this one have just turned.
			const CFrame parent = ResolveBone(store, chain[i]) * local.Inverse();
			const CFrame wanted = bone->Rest.Inverse() * parent.Inverse() * solved[i];
			const CFrame before = bone->Transform;
			bone->Transform = Blend(before, wanted, settings->Weight);
			record.push_back({chain[i], before, bone->Transform});
		}
		const float error = std::sqrt((ResolveBone(store, chain.back()).Position - target->Position).MagnitudeSquared());
		std::lock_guard guard(Lock());
		Solves()[{store.Identity(), controller.Id}] = std::move(record);
		Errors()[{store.Identity(), controller.Id}] = error;
		return true;
	}

	size_t SolveBoneControllers(ecs::Store &store) {
		std::vector<ecs::Entity> controllers;
		store.Query<const IKBoneController>().Each([&](ecs::Entity e, const IKBoneController &settings) {
			if (settings.AutoTick && settings.Enabled) controllers.push_back(e);
		});
		std::sort(controllers.begin(), controllers.end(), [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; });
		size_t solved = 0;
		for (const ecs::Entity controller : controllers)
			solved += SolveBoneController(store, controller) ? 1 : 0;
		return solved;
	}

	void RegisterBoneControllerSystem(ecs::Scheduler &scheduler) {
		if (scheduler.HasSystem("scene.ik", ecs::Phase::PreRender)) return;
		scheduler.Add(
			"scene.ik",
			ecs::Phase::PreRender,
			[](ecs::Store &store) { (void)SolveBoneControllers(store); },
			ecs::SystemOrder{{}, {}, {"resolve-bones"}, {"evaluate-animations"}}
		);
	}

	std::vector<BoneInterpolation> BoneInterpolations(const ecs::Store &store, ecs::Entity controller) {
		std::lock_guard guard(Lock());
		const auto found = Solves().find({store.Identity(), controller.Id});
		return found == Solves().end() ? std::vector<BoneInterpolation>{} : found->second;
	}

	void RegisterBoneControllerComponents() {
		ecs::Components::Register<IKBoneController>("scene.IKBoneController");
		ecs::Components::Register<IKHierarchyChain>("scene.IKHierarchyChain");
		ecs::Components::Register<IKCustomChain>("scene.IKCustomChain");
	}

	void RegisterBoneControllerClasses(ecs::ClassId instance) {
		ecs::EnumTable::Register(IKSolverEnum().Text(), std::array<std::string_view, 3>{"TwoBone", "Fabrik", "Ccd"});

		auto settings = [](ecs::ClassId owner) {
			ecs::Classes::Property<&IKBoneController::Target>(owner, "Target");
			ecs::Classes::Property<&IKBoneController::Pole>(owner, "Pole");
			ecs::Classes::ClampedProperty<&IKBoneController::Weight, 0.0f, 1.0f>(owner, "Weight");
			ecs::Classes::ClampedProperty<&IKBoneController::Tolerance, 0.0f, 1000.0f>(owner, "Tolerance");
			ecs::Classes::Property<&IKBoneController::Iterations>(owner, "Iterations");
			ecs::Classes::Computed(
				owner, deform_detail::EnumField<IKBoneController, &IKBoneController::Solver, IKSolverEnum>("Solver")
			);
			ecs::Classes::Property<&IKBoneController::AutoTick>(owner, "AutoTick");
			ecs::Classes::Property<&IKBoneController::Enabled>(owner, "Enabled");
		};

		const ecs::ClassId hierarchy = ecs::Classes::Register(
			"IKHierarchyBoneController",
			instance,
			std::array{ecs::Components::Of<IKBoneController>(), ecs::Components::Of<IKHierarchyChain>()}
		);
		settings(hierarchy);
		ecs::Classes::Property<&IKHierarchyChain::RootBone>(hierarchy, "RootBone");
		ecs::Classes::Property<&IKHierarchyChain::ChainLength>(hierarchy, "ChainLength");
		TagDeclaredProperties(hierarchy, core::Name("Animation"));

		const ecs::ClassId custom = ecs::Classes::Register(
			"IKCustomBoneController",
			instance,
			std::array{ecs::Components::Of<IKBoneController>(), ecs::Components::Of<IKCustomChain>()}
		);
		settings(custom);
		TagDeclaredProperties(custom, core::Name("Animation"));
	}

	std::optional<float> BoneControllerError(const ecs::Store &store, ecs::Entity controller) {
		std::lock_guard guard(Lock());
		const auto found = Errors().find({store.Identity(), controller.Id});
		if (found == Errors().end()) return std::nullopt;
		return found->second;
	}
}
