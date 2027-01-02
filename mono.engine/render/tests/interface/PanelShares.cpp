#include "interface/PanelShares.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <span>
#include <vector>

TEST_SUITE_ID("engine.render.panelshares")
TEST_DEPENDS("engine.core.framegraph")

using Catch::Approx;
using engine::core::FrameGraph;
using engine::core::FrameSpan;
using engine::core::ProfileCategory;
using engine::render::BusyMillisecondsOf;
using engine::render::BusyShares;
using engine::render::CategoryShares;
using engine::render::DebugPanelData;
using engine::render::UNMARKED_BAR;

namespace {
	FrameSpan Span(ProfileCategory category, float selfMilliseconds) {
		FrameSpan span;
		span.Name = "span";
		span.Parent = FrameGraph::NO_PARENT;
		span.Milliseconds = selfMilliseconds;
		span.SelfMilliseconds = selfMilliseconds;
		span.Category = category;
		return span;
	}

	constexpr size_t Slot(ProfileCategory category) {
		return static_cast<size_t>(category);
	}

	// The panel state as the client fills it: a frame, how much of it was a
	// wait, what no span covered, and the spans themselves.
	DebugPanelData Panel(
		std::span<const FrameSpan> spans,
		float frameMilliseconds,
		float idleMilliseconds,
		float unmarkedMilliseconds = 0.0f
	) {
		DebugPanelData data;
		data.Spans = spans;
		data.FrameMilliseconds = frameMilliseconds;
		data.IdleMilliseconds = idleMilliseconds;
		data.UnmarkedMilliseconds = unmarkedMilliseconds;
		return data;
	}
}

TEST_CASE("category bars are shares of the busy frame, bounded and partitioned", "[panelshares]") {
	{
		// A vsynced frame: 16.7 ms of wall clock, 15 of it a sleep, 1.7 ms of work. Divided by
		// the whole frame every bar is a stub (0.054 and 0.048), which the > 0.4 checks reject
		// by far more than a rounding.
		const std::vector<FrameSpan> spans{
			Span(ProfileCategory::Idle, 15.0f),
			Span(ProfileCategory::Render, 0.9f),
			Span(ProfileCategory::Physics, 0.8f),
		};
		const auto shares = CategoryShares(Panel(spans, 16.7f, 15.0f));
		REQUIRE(shares[Slot(ProfileCategory::Render)] == Approx(0.9f / 1.7f).margin(0.001));
		REQUIRE(shares[Slot(ProfileCategory::Physics)] == Approx(0.8f / 1.7f).margin(0.001));
		REQUIRE(shares[Slot(ProfileCategory::Render)] > 0.4f);
		REQUIRE(shares[Slot(ProfileCategory::Physics)] > 0.4f);

		// Idle is not in the denominator, so it gets no bar rather than one nine panels wide.
		REQUIRE(shares[Slot(ProfileCategory::Idle)] == Approx(0.0f));
	}
	{
		// Every bar plus the unmarked remainder is the busy frame: frame 16, idle 10, busy 6,
		// of which 3.5 is in spans and 2.5 in no span.
		const std::vector<FrameSpan> spans{
			Span(ProfileCategory::Idle, 10.0f),
			Span(ProfileCategory::Render, 2.0f),
			Span(ProfileCategory::ECS, 1.0f),
			Span(ProfileCategory::Network, 0.5f),
		};
		const auto shares = CategoryShares(Panel(spans, 16.0f, 10.0f, 2.5f));
		float total = 0.0f;
		for (float share : shares) {
			total += share;
		}
		REQUIRE(total == Approx(1.0f).margin(0.001));
		REQUIRE(shares[UNMARKED_BAR] == Approx(2.5f / 6.0f).margin(0.001));
	}
	{
		// Reported spans can honestly sum past the wall clock, and Blend clips to the image,
		// not the panel, so an unclamped share draws a bar across the game.
		const std::vector<FrameSpan> spans{
			Span(ProfileCategory::ECS, 40.0f), Span(ProfileCategory::ECS, 40.0f)
		};
		REQUIRE(CategoryShares(Panel(spans, 8.0f, 0.0f))[Slot(ProfileCategory::ECS)] == Approx(1.0f));
	}
	{
		const std::vector<FrameSpan> spans{Span(ProfileCategory::Engine, 0.0f)};
		for (float share : CategoryShares(Panel(spans, 0.0f, 0.0f))) {
			REQUIRE(share >= 0.0f);
			REQUIRE(share <= 1.0f);
		}
	}
	{
		// A category outside the enum, reachable by anyone filling a FrameSpan by hand, is
		// dropped rather than written past the array.
		std::vector<FrameSpan> spans{Span(ProfileCategory::Engine, 1.0f)};
		spans[0].Category = static_cast<ProfileCategory>(200);
		for (float share : CategoryShares(Panel(spans, 2.0f, 0.0f))) {
			REQUIRE(share == Approx(0.0f));
		}
	}
}

// --- the SHARE, BUSY and IDLE columns ----------------------------------------
//
// A span's Milliseconds is inclusive and the denominator is the frame less its idle time, so a
// render span enclosing the swapchain wait read 2634%. The numerator has the wait taken out.

namespace {
	// A vsynced frame: 16.737 ms, of which `acquire swapchain` waited 16.115 ms, so the busy
	// part is 0.622 ms and `Renderer::Render` covers 16.385 ms of it.
	std::vector<FrameSpan> VsyncedFrame() {
		std::vector<FrameSpan> spans(3);

		spans[0].Name = "Renderer::Render";
		spans[0].Depth = 0;
		spans[0].Parent = 0;
		spans[0].Milliseconds = 16.385f;
		spans[0].SelfMilliseconds = 0.270f;
		spans[0].Category = ProfileCategory::Render;

		spans[1].Name = "acquire swapchain";
		spans[1].Depth = 1;
		spans[1].Parent = 0;
		spans[1].Milliseconds = 16.115f;
		spans[1].SelfMilliseconds = 16.115f;
		spans[1].Category = ProfileCategory::Idle;

		spans[2].Name = "simulation";
		spans[2].Depth = 0;
		spans[2].Parent = 2;
		spans[2].Milliseconds = 0.231f;
		spans[2].SelfMilliseconds = 0.231f;
		spans[2].Category = ProfileCategory::Simulation;

		return spans;
	}
}

TEST_CASE(
	"a span's busy and idle time split its inclusive time, and its share is the busy part", "[panelshares]"
) {
	std::vector<FrameSpan> spans = VsyncedFrame();
	engine::core::AccumulateIdleMilliseconds(spans);

	// Checked as numbers, not only as a ratio that stays right when both halves are wrong.
	CHECK(spans[0].IdleMilliseconds == Approx(16.115f).margin(0.001));
	CHECK(BusyMillisecondsOf(spans[0]) == Approx(0.270f).margin(0.001));
	CHECK(spans[1].IdleMilliseconds == Approx(16.115f).margin(0.001));
	CHECK(BusyMillisecondsOf(spans[1]) == Approx(0.0f).margin(0.001));
	// A sibling that never waited reports no idle, distinct from not measured.
	CHECK(spans[2].IdleMilliseconds == Approx(0.0f).margin(0.001));
	CHECK(BusyMillisecondsOf(spans[2]) == Approx(0.231f).margin(0.001));
	for (const FrameSpan &span : spans) {
		CHECK(BusyMillisecondsOf(span) + span.IdleMilliseconds == Approx(span.Milliseconds).margin(0.001));
	}

	const std::vector<float> shares = BusyShares(Panel(spans, 16.737f, 16.115f));
	REQUIRE(shares.size() == spans.size());
	CHECK(shares[0] == Approx(0.270f / 0.622f).margin(0.01));
	// A scope whose whole job is to block accounts for none of the busy time.
	CHECK(shares[1] == Approx(0.0f).margin(0.001));
	CHECK(shares[2] == Approx(0.231f / 0.622f).margin(0.01));
	for (const float share : shares) {
		CHECK(share >= 0.0f);
		CHECK(share <= 1.0f);
	}
}

TEST_CASE("a statistic brings its own busy time and category totals", "[panelshares]") {
	// Picked one by one, so neither follows from the spans or from each other.
	engine::core::FrameReading reading;
	reading.BusyMilliseconds = 4.0f;
	reading.Categories[static_cast<size_t>(ProfileCategory::Render)] = 3.0f;
	const std::vector<FrameSpan> spans{Span(ProfileCategory::Render, 1.0f)};

	DebugPanelData data;
	data.Reading = &reading;
	data.Spans = spans;
	data.FrameMilliseconds = 10.0f;
	data.IdleMilliseconds = 9.0f;
	data.UnmarkedMilliseconds = 2.0f;
	CHECK(data.BusyMilliseconds() == Approx(4.0f));
	const auto shares = CategoryShares(data);
	CHECK(shares[static_cast<size_t>(ProfileCategory::Render)] == Approx(0.75f));
	CHECK(shares[UNMARKED_BAR] == Approx(0.5f));
	CHECK(BusyShares(data).front() == Approx(0.25f));
}

TEST_CASE("span shares stay bounded on nested, reported and cyclic trees", "[panelshares]") {
	{
		// A wait inside a wait: subtracting inclusive time at both levels would remove the
		// inner one twice. 10 inclusive less 8 waiting is the whole 2 ms busy frame.
		std::vector<FrameSpan> spans(3);
		spans[0].Name = "outer";
		spans[0].Depth = 0;
		spans[0].Parent = 0;
		spans[0].Milliseconds = 10.0f;
		spans[0].SelfMilliseconds = 2.0f;
		spans[0].Category = ProfileCategory::Render;
		spans[1].Depth = 1;
		spans[1].Parent = 0;
		spans[1].Milliseconds = 8.0f;
		spans[1].SelfMilliseconds = 3.0f;
		spans[1].Category = ProfileCategory::Idle;
		spans[2].Depth = 2;
		spans[2].Parent = 1;
		spans[2].Milliseconds = 5.0f;
		spans[2].SelfMilliseconds = 5.0f;
		spans[2].Category = ProfileCategory::Idle;
		engine::core::AccumulateIdleMilliseconds(spans);
		const std::vector<float> shares = BusyShares(Panel(spans, 10.0f, 8.0f));
		CHECK(shares[0] == Approx(1.0f).margin(0.001));
		CHECK(shares[1] == Approx(0.0f).margin(0.001));
		CHECK(shares[2] == Approx(0.0f).margin(0.001));
	}
	{
		// A Reported child measured on another thread can hold more idle than its parent has
		// wall clock; busy must not go negative.
		std::vector<FrameSpan> spans(2);
		spans[0].Depth = 0;
		spans[0].Parent = 0;
		spans[0].Milliseconds = 1.0f;
		spans[0].SelfMilliseconds = 1.0f;
		spans[0].Category = ProfileCategory::Render;
		spans[1].Depth = 1;
		spans[1].Parent = 0;
		spans[1].Milliseconds = 5.0f;
		spans[1].SelfMilliseconds = 5.0f;
		spans[1].Category = ProfileCategory::Idle;
		spans[1].Reported = true;
		engine::core::AccumulateIdleMilliseconds(spans);
		CHECK(BusyMillisecondsOf(spans[0]) >= 0.0f);
		CHECK(BusyShares(Panel(spans, 1.0f, 0.0f))[0] >= 0.0f);
	}
	{
		// With no idle the correction does nothing.
		std::vector<FrameSpan> spans(1);
		spans[0].Depth = 0;
		spans[0].Parent = 0;
		spans[0].Milliseconds = 4.0f;
		spans[0].SelfMilliseconds = 4.0f;
		spans[0].Category = ProfileCategory::Simulation;
		CHECK(BusyShares(Panel(spans, 8.0f, 0.0f))[0] == Approx(0.5f).margin(0.001));
	}
	{
		// A parent cycle is not something the frame graph makes, but the overlay must not
		// hang the frame it profiles if one arrives.
		std::vector<FrameSpan> spans(2);
		spans[0].Depth = 0;
		spans[0].Parent = 1;
		spans[0].Milliseconds = 1.0f;
		spans[0].Category = ProfileCategory::Idle;
		spans[0].SelfMilliseconds = 1.0f;
		spans[1].Depth = 0;
		spans[1].Parent = 0;
		spans[1].Milliseconds = 1.0f;
		spans[1].Category = ProfileCategory::Render;
		engine::core::AccumulateIdleMilliseconds(spans);
		CHECK(BusyShares(Panel(spans, 1.0f, 0.0f)).size() == 2);
	}
}
