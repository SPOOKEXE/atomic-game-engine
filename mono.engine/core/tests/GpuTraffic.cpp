#include <engine/core/GpuTraffic.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string_view>

TEST_SUITE_ID("engine.core.gputraffic")

using engine::core::GpuTraffic;
using engine::core::GpuTrafficSample;
using engine::core::GpuTrafficSource;
using engine::core::GpuTransfer;

namespace {
	const GpuTrafficSource *SourceNamed(const GpuTrafficSample &sample, std::string_view name) {
		for (const GpuTrafficSource &source : sample.Sources)
			if (source.Name == name) return &source;
		return nullptr;
	}
}

TEST_CASE("gpu traffic keeps nothing while disabled", "[gputraffic]") {
	GpuTraffic::SetEnabled(false);
	GpuTraffic::Record("ignored", GpuTransfer::Upload, 64);
	GpuTraffic::EndFrame();
	GpuTrafficSample sample;
	GpuTraffic::Read(sample);
	CHECK(sample.Frames.empty());
	CHECK(SourceNamed(sample, "ignored") == nullptr);
}

TEST_CASE("gpu traffic sums each label by direction and counts its streak", "[gputraffic]") {
	GpuTraffic::SetEnabled(true);
	// Frame 1: two uploads from one label, a readback and its wait from another.
	GpuTraffic::Record("instances", GpuTransfer::Upload, 100);
	GpuTraffic::Record("instances", GpuTransfer::Upload, 28);
	GpuTraffic::Record("picking", GpuTransfer::Download, 16);
	GpuTraffic::Record("picking", GpuTransfer::Wait, 250);
	GpuTraffic::EndFrame();
	// Frames 2 and 3: only the uploader moves anything.
	GpuTraffic::Record("instances", GpuTransfer::Upload, 128);
	GpuTraffic::EndFrame();
	GpuTraffic::Record("instances", GpuTransfer::Upload, 128);
	GpuTraffic::EndFrame();

	GpuTrafficSample sample;
	GpuTraffic::Read(sample);
	REQUIRE(sample.Frames.size() == 3);
	CHECK(sample.ClosedFrames == 3);
	CHECK(sample.Frames[0].UploadBytes == 128);
	CHECK(sample.Frames[0].DownloadBytes == 16);
	CHECK(sample.Frames[0].Waits == 1);
	CHECK(sample.Frames[2].DownloadBytes == 0);

	const GpuTrafficSource *instances = SourceNamed(sample, "instances");
	REQUIRE(instances != nullptr);
	CHECK(instances->Last.Uploads == 1);
	CHECK(instances->Total.UploadBytes == 384);
	CHECK(instances->Total.Uploads == 4);
	CHECK(instances->Streak == 3);
	CHECK(instances->ActiveFrames == 3);

	const GpuTrafficSource *picking = SourceNamed(sample, "picking");
	REQUIRE(picking != nullptr);
	CHECK(picking->Total.DownloadBytes == 16);
	CHECK(picking->Total.Waits == 1);
	CHECK(picking->Total.WaitMicroseconds == 250);
	CHECK(picking->Streak == 0);
	CHECK(picking->LongestStreak == 1);
	CHECK(!picking->Last.Active());

	// Turning recording off and on again starts every count from zero.
	GpuTraffic::SetEnabled(false);
	GpuTraffic::SetEnabled(true);
	GpuTraffic::Read(sample);
	CHECK(sample.Frames.empty());
	CHECK(SourceNamed(sample, "instances") == nullptr);
	GpuTraffic::SetEnabled(false);
}
