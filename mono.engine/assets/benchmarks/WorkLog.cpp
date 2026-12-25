// What the content work log costs the work it watches.
//
// The recorder is always on, so the first rows are paid by every cook, import
// and origin request whether anybody looks or not. A memory reading comes at
// most four times a second and is measured alone. The last rows are paid only
// while a panel is open.

#include <engine/assets/WorkLog.hpp>
#include <engine/parallel/Process.hpp>
#include <engine/parallel/ThreadClock.hpp>
#include <engine/testing/Bench.hpp>

#include <cstddef>
#include <cstdint>
#include <string>

TEST_SUITE_ID("engine.assets.bench.work-log")

using engine::assets::WorkLog;
using engine::assets::WorkScope;
using engine::assets::WorkStage;

namespace {
	constexpr size_t PIECES = 1000;
	constexpr const char *NAME = "textures/environment/rock_wall_normal.png";

	// A log that is full, so that every record also writes over the oldest.
	WorkLog &Full() {
		static WorkLog log;
		static const bool filled = [] {
			for (size_t piece = 0; piece < WorkLog::SAMPLES + 1; piece++)
				WorkScope work(NAME + std::to_string(piece), WorkStage::Cook, log);
			return true;
		}();
		(void)filled;
		return log;
	}
}

BENCH("WorkScope, one piece, log full", PIECES) {
	WorkLog &log = Full();
	for (size_t piece = 0; piece < PIECES; piece++)
		WorkScope work(NAME, WorkStage::Encode, log);
}

BENCH("WorkScope, one piece inside another", PIECES) {
	WorkLog &log = Full();
	WorkScope outer(NAME, WorkStage::Cook, log);
	for (size_t piece = 0; piece < PIECES; piece++)
		WorkScope work(NAME, WorkStage::Encode, log);
}

BENCH("one read of the thread's processor time", PIECES) {
	for (size_t piece = 0; piece < PIECES; piece++)
		engine::testing::Consume(engine::parallel::ThreadCpuNanoseconds());
}

BENCH("one reading of the process's memory", 100) {
	for (size_t reading = 0; reading < 100; reading++)
		engine::testing::Consume(engine::parallel::ResidentBytes());
}

BENCH("Read with nothing new", PIECES) {
	WorkLog &log = Full();
	// Past everything the other rows record. Reading it from the log would be the
	// dearest thing here.
	constexpr uint64_t next = UINT64_MAX;
	for (size_t read = 0; read < PIECES; read++)
		engine::testing::Consume(log.Read(next).Next);
}

BENCH("Read of the whole full log", 1) {
	engine::testing::Consume(Full().Read(0).Samples.size());
}
