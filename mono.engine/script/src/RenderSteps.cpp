#include <engine/script/RenderSteps.hpp>

#include <algorithm>
#include <array>
#include <utility>

namespace engine::script {

	std::optional<int> RenderPriorityValue(core::Name member) {
		struct Priority {
			std::string_view Name;
			int Value;
		};
		// Roblox's numbers, so a script that adds to `Camera`'s value means what
		// it means there.
		static constexpr std::array<Priority, 5> PRIORITIES{{
			{"First", 0},
			{"Input", 100},
			{"Camera", 200},
			{"Character", 300},
			{"Last", 2000},
		}};
		for (const Priority &priority : PRIORITIES) {
			if (member == core::Name(priority.Name)) return priority.Value;
		}
		return std::nullopt;
	}

	bool RenderStepBindings::Bind(RenderStepBinding binding, CallbackRef &released) {
		bool replaced = false;
		const auto existing = std::find_if(Bound.begin(), Bound.end(), [&](const RenderStepBinding &bound) {
			return bound.Name == binding.Name;
		});
		if (existing != Bound.end()) {
			released = existing->Callback;
			replaced = true;
			Bound.erase(existing);
		}
		// After every binding at or below its priority, so ties run in bind order.
		const auto at = std::upper_bound(
			Bound.begin(), Bound.end(), binding.Priority, [](int priority, const RenderStepBinding &bound) {
				return priority < bound.Priority;
			}
		);
		Bound.insert(at, std::move(binding));
		return replaced;
	}

	bool RenderStepBindings::Unbind(std::string_view name, CallbackRef &released) {
		const auto found = std::find_if(Bound.begin(), Bound.end(), [name](const RenderStepBinding &bound) {
			return bound.Name == name;
		});
		if (found == Bound.end()) return false;
		released = found->Callback;
		Bound.erase(found);
		return true;
	}

	bool RenderStepBindings::DropCallback(CallbackRef callback) {
		return std::erase_if(Bound, [callback](const RenderStepBinding &bound) {
				   return bound.Callback == callback;
			   }) != 0;
	}

	std::span<const RenderStepBinding> RenderStepBindings::Entries() const {
		return Bound;
	}
}
