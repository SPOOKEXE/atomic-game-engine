#include <engine/control/DataFactoryOperationLedger.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.control.datafactoryoperationledger")

TEST_CASE("operation ledger fences accepted IDs when its capacity is exhausted", "[control][data-factory]") {
	using engine::control::DataFactoryOperationLedger;
	using engine::control::DataFactoryOperationReplay;
	DataFactoryOperationLedger ledger;
	for (size_t index = 0; index < DataFactoryOperationLedger::MAXIMUM_ENTRIES; ++index) {
		const std::string id = "operation-" + std::to_string(index);
		ledger.Store("create_world", id, "{\"id\":" + std::to_string(index) + "}", {{"status", "ok"}}, {});
	}

	nlohmann::json result;
	std::string failure;
	CHECK(
		ledger.Replay("create_world", "operation-0", "{\"id\":0}", result, failure) ==
		DataFactoryOperationReplay::Replay
	);
	CHECK(result.at("status") == "ok");
	CHECK(failure.empty());

	result = {};
	failure.clear();
	CHECK(
		ledger.Replay("create_world", "operation-new", "{\"id\":-1}", result, failure) ==
		DataFactoryOperationReplay::Conflict
	);
	CHECK(failure == "operation_id_capacity: operation ledger is full; retry an existing operation_id");

	ledger.Update("operation-0", {{"status", "completed"}}, {});
	result = {};
	failure.clear();
	CHECK(
		ledger.Replay("create_world", "operation-0", "{\"id\":0}", result, failure) ==
		DataFactoryOperationReplay::Replay
	);
	CHECK(result.at("status") == "completed");
	CHECK(
		ledger.Recent(DataFactoryOperationLedger::MAXIMUM_ENTRIES).size() ==
		DataFactoryOperationLedger::MAXIMUM_ENTRIES
	);
}

TEST_CASE(
	"operation ledger refuses new IDs once its requests fill the byte bound", "[control][data-factory]"
) {
	using engine::control::DataFactoryOperationLedger;
	using engine::control::DataFactoryOperationReplay;
	DataFactoryOperationLedger ledger;
	const std::string package(DataFactoryOperationLedger::MAXIMUM_ARGUMENT_BYTES / 2, ' ');
	nlohmann::json result;
	std::string failure;
	ledger.Store("run_script_package", "first", package, {{"status", "ok"}}, {});
	CHECK(ledger.Replay("pause", "second", "{}", result, failure) == DataFactoryOperationReplay::Fresh);
	ledger.Store("run_script_package", "second", package, {{"status", "ok"}}, {});

	CHECK(ledger.Replay("pause", "third", "{}", result, failure) == DataFactoryOperationReplay::Conflict);
	CHECK(failure.starts_with("operation_id_capacity:"));
	ledger.Store("pause", "third", "{}", {{"status", "ok"}}, {});
	CHECK(ledger.Recent(DataFactoryOperationLedger::MAXIMUM_AUDIT_ROWS).size() == 2);
	CHECK(
		ledger.Replay("run_script_package", "first", package, result, failure) ==
		DataFactoryOperationReplay::Replay
	);
}
