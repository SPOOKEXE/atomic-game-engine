#include <engine/ecs/Store.hpp>
#include <engine/script/ChildWaiters.hpp>
#include <engine/script/InstanceShim.hpp>
#include <engine/world/Postbox.hpp>

#include <algorithm>
#include <utility>

namespace engine::script {

	uint64_t ChildWaiters::Add(ecs::Entity parent, std::string name, uint64_t dueTick, bool clientExecution) {
		if (Waits.size() >= MAXIMUM) {
			return 0;
		}

		const uint64_t id = NextSequence++;
		Waits.push_back(Wait{parent, std::move(name), dueTick, id, clientExecution, {}});
		return id;
	}

	uint64_t ChildWaiters::AddCondition(Condition condition, uint64_t dueTick, bool yesOrNo) {
		if (Waits.size() >= MAXIMUM) return 0;
		const uint64_t id = NextSequence++;
		Waits.push_back(Wait{ecs::NULL_ENTITY, {}, dueTick, id, false, std::move(condition), yesOrNo});
		return id;
	}

	bool ChildWaiters::Cancel(uint64_t waiter) {
		return std::erase_if(Waits, [waiter](const Wait &wait) { return wait.Sequence == waiter; }) != 0;
	}

	void ChildWaiters::Advance(const ecs::Store &store, uint64_t tick, std::vector<Resumption> &ready) {
		if (Waits.empty()) {
			return;
		}

		// Rebuilt rather than erased through, so one pass decides every waiter
		// and the survivors keep their insertion order.
		std::vector<Wait> waiting;
		waiting.reserve(Waits.size());

		for (Wait &wait : Waits) {
			if (wait.Until) {
				Resumption answer{wait.Sequence, ecs::NULL_ENTITY, std::nullopt};
				if (wait.YesOrNo) answer.Met = false;
				if (wait.Until(store, answer) || tick >= wait.DueTick)
					ready.push_back(answer);
				else
					waiting.push_back(std::move(wait));
				continue;
			}

			// **The parent first, because a dead row cannot answer either
			// question.** `FindFirstChild` on a destroyed instance is a walk of
			// nothing, and the honest answer to "wait for a child of this" when
			// "this" has gone is nothing, now.
			if (InstanceForScriptRead(store, wait.Parent, wait.ClientExecution) == ecs::NULL_ENTITY) {
				ready.push_back(Resumption{wait.Sequence, ecs::NULL_ENTITY, {}});
				continue;
			}

			// Non-recursive, which is `WaitForChild`'s own shape: Roblox's takes
			// no recursive flag, and a wait that matched a grandchild would
			// answer with something `FindFirstChild(name)` never would.
			if (const ecs::Entity child =
					FindInstanceChild(store, wait.Parent, wait.Name, false, wait.ClientExecution);
				child != ecs::NULL_ENTITY && !world::IsArriving(store, child)) {
				ready.push_back(Resumption{wait.Sequence, child, {}});
				continue;
			}

			// **At or past, rather than past.** The deadline is the tick the
			// wait gives up *on*, so a one-tick wait made on tick five is
			// answered on tick six and never on tick seven - which is what makes
			// `TicksFor`'s "at least one tick, never zero" mean one beat of
			// waiting rather than one or two depending on where in the barrier
			// the call happened to land.
			if (tick >= wait.DueTick) {
				ready.push_back(Resumption{wait.Sequence, ecs::NULL_ENTITY, {}});
				continue;
			}

			waiting.push_back(std::move(wait));
		}

		Waits = std::move(waiting);
	}
}
