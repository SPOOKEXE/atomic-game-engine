// What processing an asset cost, from the piece that recorded it to the
// breakdown of one moment.

#include <engine/assets/WorkLog.hpp>
#include <engine/core/Clock.hpp>
#include <engine/parallel/ThreadClock.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.assets.work_log")

using Catch::Approx;
using engine::assets::BreakDown;
using engine::assets::Describe;
using engine::assets::ShareWithin;
using engine::assets::WORK_STAGE_COUNT;
using engine::assets::WorkBreakdown;
using engine::assets::WorkLog;
using engine::assets::WorkPage;
using engine::assets::WorkSample;
using engine::assets::WorkScope;
using engine::assets::WorkStage;
using engine::assets::WorkStageOf;

namespace {
	constexpr uint64_t MILLISECOND = 1'000'000;

	// Keeps the calling thread on a processor for this much of its own time.
	void Spin(uint64_t milliseconds) {
		const uint64_t until = engine::parallel::ThreadCpuNanoseconds() + milliseconds * MILLISECOND;
		while (engine::parallel::ThreadCpuNanoseconds() < until) {}
	}

	WorkSample Piece(std::string asset, WorkStage stage, uint64_t start, uint64_t end, uint64_t cpu) {
		WorkSample sample;
		sample.Asset = std::move(asset);
		sample.Stage = stage;
		sample.StartNanoseconds = start;
		sample.EndNanoseconds = end;
		sample.CpuNanoseconds = cpu;
		return sample;
	}
}

TEST_CASE("every stage has its own text and reads back from it", "[assets][work]") {
	for (size_t index = 0; index < WORK_STAGE_COUNT; index++) {
		const auto stage = static_cast<WorkStage>(index);
		CHECK(WorkStageOf(Describe(stage)) == stage);
	}
	CHECK(WorkStageOf("polish") == WorkStage::Unknown);
	CHECK(WorkStageOf("") == WorkStage::Unknown);
}

TEST_CASE("nested work is counted once, and sleeping is not work", "[assets][work]") {
	WorkLog log;
	{
		WorkScope cook("rock.png", WorkStage::Check, log);
		cook.In(100);
		cook.Become(WorkStage::Cook);
		Spin(10);
		{
			WorkScope encode("rock.png", WorkStage::Encode, log);
			encode.Out(40);
			Spin(30);

			// Work in progress is named, outermost first.
			const WorkPage during = log.Read(0);
			CHECK(during.Samples.empty());
			REQUIRE(during.Open.size() == 2);
			CHECK(during.Open[0].Stage == WorkStage::Cook);
			CHECK(during.Open[1].Stage == WorkStage::Encode);
		}
		{
			// A refused request: no sample, and its time stays with the cook.
			WorkScope refused("rock.png", WorkStage::Serve, log);
			Spin(10);
			refused.Drop();
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}

	const WorkPage page = log.Read(0);
	CHECK(page.Open.empty());
	REQUIRE(page.Samples.size() == 2);
	const WorkSample &encode = page.Samples[0];
	const WorkSample &cook = page.Samples[1];
	CHECK(encode.Stage == WorkStage::Encode);
	CHECK(encode.BytesOut == 40);
	CHECK(encode.CpuNanoseconds >= 30 * MILLISECOND);
	CHECK(cook.Stage == WorkStage::Cook);
	CHECK(cook.BytesIn == 100);
	CHECK(cook.CpuNanoseconds >= 19 * MILLISECOND);
	// Were the encode or the sleep in it, this would be fifty or more. The
	// room above twenty is for the log's own work.
	CHECK(cook.CpuNanoseconds < 40 * MILLISECOND);
	CHECK(cook.EndNanoseconds - cook.StartNanoseconds >= 90 * MILLISECOND);
	CHECK(cook.StartNanoseconds <= encode.StartNanoseconds);
	CHECK(cook.EndNanoseconds >= encode.EndNanoseconds);
	CHECK(cook.GpuNanoseconds == 0);
}

TEST_CASE("the log keeps its newest samples and says from when it is whole", "[assets][work]") {
	WorkLog log(4);
	const uint64_t begun = log.Read(0).CompleteFrom;
	for (uint64_t index = 1; index <= 6; index++)
		log.Record(Piece("a" + std::to_string(index), WorkStage::Hash, begun, begun + index * 10, 1));

	WorkPage all = log.Read(0);
	REQUIRE(all.Samples.size() == 4);
	CHECK(all.Samples.front().Asset == "a3");
	CHECK(all.Samples.back().Asset == "a6");
	CHECK(all.CompleteFrom == begun + 20);
	// One that had read the second before it went has missed nothing. The first
	// may share the count with a memory reading, so it is found by its number.
	const uint64_t third = all.Samples.front().Sequence;
	CHECK(log.Read(third - 1).CompleteFrom == 0);
	CHECK(log.Read(1).CompleteFrom == begun + 20);
	CHECK_FALSE(all.More);

	// Pages join back into the whole, whatever mix of samples and readings.
	std::vector<std::string> names;
	size_t readings = 0;
	uint64_t cursor = 0;
	for (int page = 0; page < 20; page++) {
		const WorkPage part = log.Read(cursor, 1);
		CHECK(part.Samples.size() + part.Memory.size() == 1);
		for (const WorkSample &sample : part.Samples)
			names.push_back(sample.Asset);
		readings += part.Memory.size();
		cursor = part.Next;
		if (!part.More) break;
	}
	CHECK(names == std::vector<std::string>{"a3", "a4", "a5", "a6"});
	CHECK(readings == all.Memory.size());
	CHECK(log.Read(cursor).Samples.empty());

	// A cursor from another run may be ahead of everything here.
	CHECK(log.Read(UINT64_MAX).Samples.empty());
	CHECK(log.Read(0, 0).Next == 0);
	CHECK(WorkLog().Read(0).Run != 0);

	// The last stretch leaves out what ended before it, and one longer than the
	// clock has run is everything.
	CHECK(log.ReadLast(UINT64_MAX).Samples.size() == 4);
	std::this_thread::sleep_for(std::chrono::milliseconds(20));
	log.Record(Piece("late", WorkStage::Hash, begun, engine::core::Clock::Nanoseconds(), 1));
	const WorkPage last = log.ReadLast(15 * MILLISECOND);
	REQUIRE(last.Samples.size() == 1);
	CHECK(last.Samples[0].Asset == "late");
}

TEST_CASE("a name is cut at a whole character and a backwards time is empty", "[assets][work]") {
	WorkLog log;
	// The limit falls inside the two bytes of the last character.
	log.Record(Piece(std::string(WorkLog::NAME_BYTES - 1, 'n') + "\xC3\xA9", WorkStage::Load, 20, 10, 5));
	const WorkPage page = log.Read(0);
	REQUIRE(page.Samples.size() == 1);
	CHECK(page.Samples[0].Asset == std::string(WorkLog::NAME_BYTES - 1, 'n'));
	CHECK(page.Samples[0].EndNanoseconds == 20);
}

TEST_CASE("threads record together and readings are rare", "[assets][work]") {
	WorkLog log;
	std::vector<std::thread> threads;
	for (int thread = 0; thread < 4; thread++)
		threads.emplace_back([&log, thread] {
			for (int piece = 0; piece < 200; piece++)
				WorkScope scope("asset " + std::to_string(thread), WorkStage::Compress, log);
		});
	for (std::thread &thread : threads)
		thread.join();
	for (int read = 0; read < 100; read++)
		log.ReadMemory();

	const WorkPage page = log.Read(0);
	CHECK(page.Samples.size() == 800);
	CHECK(page.Open.empty());
	CHECK(std::ranges::is_sorted(page.Samples, {}, &WorkSample::Sequence));
	const uint64_t lived = page.NowNanoseconds - page.CompleteFrom;
	CHECK(page.Memory.size() <= lived / WorkLog::READING_NANOSECONDS + 1);
#if defined(__linux__)
	REQUIRE_FALSE(page.Memory.empty());
	CHECK(page.Memory[0].Bytes > 0);
#endif
}

TEST_CASE("a moment is broken down by asset, the dearest first", "[assets][work]") {
	std::vector<WorkSample> samples;
	// Half of the encode is inside the span, all of the decode, none of the rest.
	samples.push_back(Piece("rock.png", WorkStage::Encode, 0, 200, 1000));
	samples.push_back(Piece("rock.png", WorkStage::Decode, 100, 150, 100));
	samples.push_back(Piece("sky.png", WorkStage::Decode, 110, 120, 900));
	samples.push_back(Piece("late.png", WorkStage::Decode, 200, 220, 5000));
	samples.back().BytesIn = 7;
	samples.push_back(Piece("instant", WorkStage::Check, 100, 100, 3));
	samples.push_back(Piece("gpu.imagegraph", WorkStage::GpuGraph, 100, 200, 0));
	samples.back().GpuNanoseconds = 700;
	samples[0].BytesIn = 64;

	CHECK(ShareWithin(samples[0], {100, 200}) == Approx(0.5));
	CHECK(ShareWithin(samples[4], {100, 200}) == 1.0);
	CHECK(ShareWithin(samples[4], {0, 100}) == 0.0);
	CHECK(ShareWithin(samples[0], {300, 300}) == 0.0);

	const WorkBreakdown moment = BreakDown(samples, {100, 200});
	REQUIRE(moment.Assets.size() == 4);
	CHECK(moment.Assets[0].Asset == "sky.png");
	CHECK(moment.Assets[1].Asset == "gpu.imagegraph");
	CHECK(moment.Assets[2].Asset == "rock.png");
	CHECK(moment.Assets[3].Asset == "instant");
	const auto &rock = moment.Assets[2];
	REQUIRE(rock.Stages.size() == 2);
	CHECK(rock.Stages[0].Stage == WorkStage::Encode);
	CHECK(rock.Stages[0].CpuNanoseconds == Approx(500));
	CHECK(rock.Stages[0].WholeCpuNanoseconds == Approx(1000));
	CHECK(rock.Total.CpuNanoseconds == Approx(600));
	CHECK(rock.Total.BytesIn == 64);
	CHECK(moment.Total.CpuNanoseconds == Approx(1503));
	CHECK(moment.Total.GpuNanoseconds == Approx(700));
	CHECK(moment.Total.Pieces == 5);

	// Neighbouring spans add up to the whole, so no cost is lost or doubled.
	double sum = 0;
	for (uint64_t from = 0; from < 220; from += 10)
		sum += BreakDown(samples, {from, from + 10}).Total.CpuNanoseconds;
	CHECK(sum == Approx(1000 + 100 + 900 + 5000 + 3));
	CHECK(BreakDown({}, {0, 100}).Assets.empty());
}
