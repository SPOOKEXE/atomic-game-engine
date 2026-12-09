#include <studio/Operators.hpp>
#include <utility>

namespace studio {

	bool OperatorTable::Add(Operator op) {
		if (op.Id == Action::Count || !op.Poll || !op.Run) {
			return false;
		}

		if (Find(op.Id) != nullptr) {
			return false;
		}

		Registered.push_back(std::move(op));
		return true;
	}

	const Operator *OperatorTable::Find(Action id) const {
		for (const Operator &op : Registered) {
			if (op.Id == id) {
				return &op;
			}
		}
		return nullptr;
	}

	Availability OperatorTable::Available(Action id) const {
		const Operator *op = Find(id);
		if (op == nullptr) {
			return Availability::No("no such command");
		}
		return op->Poll();
	}

	bool OperatorTable::Run(Action id) const {
		const Operator *op = Find(id);
		if (op == nullptr || !op->Poll().Ready) {
			return false;
		}

		op->Run();
		return true;
	}
}
