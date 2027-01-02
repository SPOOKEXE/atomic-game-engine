#include <engine/core/SystemSpans.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

TEST_SUITE_ID("engine.core.systemspans")
TEST_DEPENDS("engine.core.framegraph")
TEST_TIER("fast")

using namespace engine::core;

namespace {
	struct Tree {
		std::vector<FrameSpan> Spans;

		uint32_t Add(std::string_view name, uint32_t parent, ProfileCategory category, float self) {
			FrameSpan span;
			span.Name = name;
			span.Parent = parent;
			span.Depth = parent == FrameGraph::NO_PARENT ? 0 : Spans[parent].Depth + 1;
			span.Category = category;
			span.SelfMilliseconds = self;
			Spans.push_back(span);
			return static_cast<uint32_t>(Spans.size() - 1);
		}
	};

	std::string Names(const std::vector<FrameSpan> &spans) {
		std::string text;
		for (const FrameSpan &span : spans) {
			text += std::string(span.Depth, ' ');
			text += span.Name;
			text += '\n';
		}
		return text;
	}
}

TEST_CASE("the coarse frame graph has one bar to a system and loses no time", "[framegraph]") {
	Tree tree;
	const uint32_t frame = tree.Add("frame", FrameGraph::NO_PARENT, ProfileCategory::Engine, 1);
	const uint32_t update = tree.Add("update", frame, ProfileCategory::Simulation, 1);
	const uint32_t tick = tree.Add("tick", update, ProfileCategory::Simulation, 1);
	const uint32_t setup = tree.Add("setup", tick, ProfileCategory::Simulation, 2);
	tree.Add("setup inner", setup, ProfileCategory::Engine, 4);
	const uint32_t systems = tree.Add(SCHEDULER_SPAN, tick, ProfileCategory::ECS, 1);
	const uint32_t phase = tree.Add("Simulation", systems, ProfileCategory::ECS, 1);
	const uint32_t physics = tree.Add("Physics", phase, ProfileCategory::Physics, 1);
	const uint32_t solver = tree.Add("solver", physics, ProfileCategory::Physics, 8);
	const uint32_t wait = tree.Add("wait", solver, ProfileCategory::Idle, 16);
	tree.Spans[wait].IdleMilliseconds = 16;
	// Another system's work inside one is a bar of its own.
	tree.Add("callback", solver, ProfileCategory::Script, 32);
	// A system of the simulation's own category is one too, since a scheduler ran it.
	const uint32_t doors = tree.Add("Doors", phase, ProfileCategory::Simulation, 1);
	const uint32_t doorScan = tree.Add("scan", doors, ProfileCategory::ECS, 64);
	// Ran on another thread, so its time is no part of the bar above it.
	const uint32_t beside = tree.Add("job", doorScan, ProfileCategory::ECS, 1000);
	tree.Spans[beside].Reported = true;
	const uint32_t render = tree.Add("render", frame, ProfileCategory::Render, 1);
	tree.Add("shadows", render, ProfileCategory::Render, 128);

	std::vector<FrameSpan> folded;
	FoldToSystems(tree.Spans, folded);
	CHECK(
		Names(folded) == "frame\n"
						 " update\n"
						 "  tick\n"
						 "   ecs.systems\n"
						 "    Simulation\n"
						 "     Physics\n"
						 "      wait\n"
						 "      callback\n"
						 "     Doors\n"
						 " render\n"
	);
	float total = 0;
	for (const FrameSpan &span : folded)
		total += span.SelfMilliseconds;
	// Every bit of it but the job's.
	CHECK(total == Catch::Approx(1 + 1 + 1 + 2 + 4 + 1 + 1 + 1 + 8 + 16 + 32 + 1 + 64 + 1 + 128));
	for (const FrameSpan &span : folded) {
		if (span.Name == "tick") CHECK(span.SelfMilliseconds == Catch::Approx(7));
		if (span.Name == "Physics") CHECK(span.SelfMilliseconds == Catch::Approx(9));
		if (span.Name == "Doors") CHECK(span.SelfMilliseconds == Catch::Approx(65));
		if (span.Name == "render") CHECK(span.SelfMilliseconds == Catch::Approx(129));
	}

	// What it gives back is already as coarse as it gets.
	std::vector<FrameSpan> again;
	FoldToSystems(folded, again);
	CHECK(Names(again) == Names(folded));
	FoldToSystems(std::vector<FrameSpan>{}, folded);
	CHECK(folded.empty());
}
