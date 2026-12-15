#include <engine/core/Log.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/bodies/GpuBodies.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/environment/Gravity.hpp>

#include <algorithm>
#include <atomic>

namespace engine::render {
	void CollectGpuBodyFields(ecs::Store &store, std::vector<GpuBodyFieldView> &fields) {
		store.Observe<scene::GpuBodyField>();
		// Two stores count their writes alike, and a world can be made again under
		// its old name.
		const uint64_t revision =
			scene::MixSignature(store.Identity(), store.ComponentChangeVersion<scene::GpuBodyField>()) | 1;
		const scene::Gravity *const held = store.Resource<scene::Gravity>();
		const core::Vector3 gravity = (held != nullptr ? *held : scene::Gravity{}).Acceleration;
		size_t count = 0;
		store.Query<const scene::GpuBodyField, const scene::Transform>().Without<scene::OutsideWorld>().Each(
			[&](ecs::Entity instance, const scene::GpuBodyField &field, const scene::Transform &transform) {
				if (!field.Enabled) return;
				if (count >= MAXIMUM_GPU_BODY_FIELDS) {
					static std::atomic<bool> warned{false};
					if (!warned.exchange(true))
						ENGINE_WARN(
							"device bodies: a world has more than {} fields; the rest are not drawn",
							MAXIMUM_GPU_BODY_FIELDS
						);
					return;
				}
				if (count == fields.size()) fields.emplace_back();
				GpuBodyFieldView &view = fields[count++];
				if (view.Source != instance || view.DefinitionRevision != revision) view.Field = field;
				view.Source = instance;
				view.DefinitionRevision = revision;
				view.Frame = transform.Frame;
				view.Gravity = gravity;
			}
		);
		fields.resize(count);
	}
}
