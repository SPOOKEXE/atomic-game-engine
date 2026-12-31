#pragma once

// The per-frame scope tree the F5 overlay draws.
//
// Tracy is the real profiler and this is not trying to be one. This exists
// because a flamegraph has to be visible *inside the running game*, with no
// second process attached, on a machine that is not the developer's. It records
// one frame at a time, from one thread, into a fixed buffer.
//
// Scopes are opened by the ENGINE_PROFILE macros in Profiling.hpp, which feed
// Tracy and this at the same time.
//
// Three things here are about a frame you are *not* looking at:
//
//   - `RecentMaximum` is the worst reading a span reached in the last few
//     hundred frames. A span costing 0.2 ms now and 14 ms every fortieth frame
//     reads as 0.2 on any panel a person can watch, and the fortieth frame is
//     the one worth knowing about.
//   - the history window keeps five seconds of per-span readings.
//   - `WriteSnapshot` dumps that window: percentiles per span, then the worst
//     frames and what was in them.
//
// @tier L0 · shared

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::core {
	struct FrameRecord;
	struct FrameReading;
	class FrameWindow;
	enum class FrameStatistic : uint8_t;

	// Which product layer submitted a span. This stays separate from
	// `ProfileCategory`: Studio can submit render work, and engine code can run
	// beneath a Studio application scope. `All` is a view filter and is never
	// stored on a span.
	//
	// @since v0.22
	enum class ProfileOwner : uint8_t {
		All,
		Engine,
		Server,
		Client,
		Studio,
		Count,
	};

	// Returns the stable display name for a profile owner, or `?` for `Count`
	// and values outside the enum.
	//
	// @since v0.22
	std::string_view GetProfileOwnerName(ProfileOwner owner);

	// A broad work kind used to group a span's self time in the frame overlay.
	enum class ProfileCategory : uint8_t {
		Engine, // General engine work.
		Render, // Rendering work: culling, ordering, and recording commands.

		// Time the *device* spent executing, as its own timestamps measured it.
		//
		// **A category rather than part of `Render`, because the two are
		// different resources and adding them makes the panel lie.** `Render` is
		// CPU wall clock inside this process: how long it took to walk the draw
		// list and record command buffers. This is how long the GPU was busy
		// afterwards, which overlaps that recording, overlaps the next frame's,
		// and is not spent by this thread at all. Folded into `Render` it would
		// read as a renderer that costs twice what it does, and a frame CPU-bound
		// on command recording would be indistinguishable from one GPU-bound on
		// fill rate - which is the single most useful thing a reader wants this
		// panel to tell them apart.
		//
		// **Always a `Reported` span, and never a `Scope`.** Nothing on the CPU
		// can hold a scope open across a GPU pass, so this arrives after the fact
		// through `FrameGraph::Report` once the device's query pool resolves -
		// which is up to a few frames after the work happened.
		// `render::Renderer::CollectTimings` is the only producer, and the
		// guarantee it keeps is that every measurement is reported exactly once:
		// per-frame attribution lags, and totals over a run are exact.
		//
		// @since v0.19
		Gpu,

		// Time inside the entity-component system: the scheduler, and every
		// system it ran that no narrower category below claims.
		//
		// **This is the default home of a game's systems, not all of them.**
		// Everything runs through the ECS, so this bar would be the whole
		// frame if it took everything the scheduler dispatched - which is a
		// bar that says "the game ran" and nothing else. The carve-outs below
		// are the subsystems large enough that a reader wants them named
		// before they want them grouped, and `Script` was the first of them
		// long before `Physics` joined it.
		//
		// It is separate from `Simulation` because the two answer different
		// questions: this one is "what did the systems cost", and that one is
		// "what did the machinery around them cost" - a driver spending more
		// on its barrier than on its worlds is a real and findable problem,
		// and one category could not show it.
		ECS,

		// Collision and rigid-body work: broad phase, narrow phase, the
		// solver, integration, and publishing the result back to the store.
		//
		// **Carved out of `ECS` because it is the system a slow frame is
		// usually about.** Physics runs as scheduler systems like everything
		// else, so it was ECS time and indistinguishable from it - and "ECS
		// 9 ms" sends a reader to the scheduler when the answer is a
		// broadphase rebuild. The per-system view could always tell them
		// apart; the category view is the one read first, and it could not.
		//
		// @since v0.7
		Physics,

		// Simulation work that is not a system: the fixed-timestep accumulator,
		// the driver's barrier, bus routing, snapshotting.
		Simulation,

		Script, // Script runtime work.

		// Replication and transport: the link, the handshake, sealing and
		// opening packets, and applying what arrived to the store.
		//
		// **Not `Idle`, even though most of it is waiting on somebody else.**
		// A wait is time the frame cannot use; this is time the frame spends
		// on the network's behalf and can be made cheaper. The blocking parts
		// open an `Idle` scope of their own, exactly as the swapchain wait
		// does, so the two stay separable.
		//
		// @since v0.7
		Network,

		// Content: hashing, chunking, manifests, signatures, decompression,
		// and the cache in front of them.
		//
		// **Separate from `Network` because a stall in one is not a stall in
		// the other**, and they are reached by the same call. An asset that
		// arrived instantly and cost 12 ms to verify and an asset that took
		// 12 ms to arrive are different problems with different fixes, and a
		// single I/O category reports them as the same number.
		//
		// @since v0.7
		Assets,

		// Each system below owns its work wherever it runs, in a world's tick or
		// in the renderer, so hiding one takes all of its CPU time with it.
		//
		// @since v0.27
		//@{
		Interface, // ScreenGuis: layout, compiling, typing, hover and recording.
		Particles, // Emitters, trails, beams and their draw batches.
		Animation, // Tracks, clips and root motion.
		Bones,	   // Posing, IK, ragdolls and skin palettes.
		Cloth,	   // Cloth, soft bodies and strands.
		Audio,	   // Mixing, emitters and playback.
		Weather,   // Clouds, rain, wetness and the weather clock.
		Terrain,   // Generated ground and the plants on it.
		Images,	   // Image graphs and editable images.
		Portals,   // Portals, mirrors, wormholes and surface cameras.
		//@}

		// Time the frame spent waiting rather than working - the wait for the
		// display, above all.
		//
		// It is a category rather than something excluded from the graph because
		// it is real time and a frame that spends it is really that long. But it
		// is not *work*, and mixing the two makes a profiler lie by arithmetic:
		// with vertical sync on, fifteen of a sixteen millisecond frame are a
		// sleep, and every span that actually did something reads as one per
		// cent of the frame. The panel subtracts this to get a busy figure, and
		// shares that mean something.
		Idle,

		Count, // Number of categories; not a span category.
	};

	// Returns the short display name for a profile category, or `?` for `Count`
	// and values outside the enum.
	//
	// @param category The category to name.
	// @return The static display name.
	std::string_view GetCategoryName(ProfileCategory category);

	// Which of the two loops a span's work belongs to. Studio and the client
	// render at their own frame rate and simulate at each world's fixed tick
	// rate, so the frame graph splits its time the same way. Derived from the
	// category; `All` is a view filter and never stored.
	//
	// @since v0.26
	enum class ProfileDomain : uint8_t {
		All,
		Simulation, // ECS, Physics, Simulation, Script, Network, Animation, Bones, Cloth and Terrain.
		Render,		// Render, Gpu, Interface, Particles, Weather, Images and Portals.
		Other,		// Engine, Assets, Audio and Idle.
		Count,
	};

	// Returns the domain `category` belongs to. `Count` and unknown values are `Other`.
	//
	// @since v0.26
	ProfileDomain DomainOf(ProfileCategory category);

	// Returns the stable display name for a domain, or `?` for `Count`.
	//
	// @since v0.26
	std::string_view GetProfileDomainName(ProfileDomain domain);

	// One completed timing span published for the in-game frame overlay.
	struct FrameSpan {
		// Either a literal the caller owns for the life of the process, or a
		// copy the frame owns - see `Scope` and `CopiedScope`. The overlay reads
		// these after the frame that produced them has ended, so anything with a
		// shorter life is a dangling read rather than a wrong label.
		std::string_view Name;

		// Zero-based nesting level within the frame's recorded scope tree.
		uint32_t Depth = 0;

		// Index of the span this one opened inside. Kept as well as the depth so
		// that a view showing one subtree can take it directly, rather than
		// re-deriving parentage by scanning the depth column.
		uint32_t Parent = 0;

		// Milliseconds from BeginFrame() until this span opened.
		float StartMilliseconds = 0.0f;

		// Inclusive duration of this span in milliseconds.
		float Milliseconds = 0.0f;

		// Time in this span but not in any of its children. What a "where did
		// the frame go" answer is made of, and what the category totals sum.
		float SelfMilliseconds = 0.0f;

		// Of `Milliseconds`, how much was spent waiting - this span's own idle
		// time and every idle span beneath it.
		//
		// **Because an inclusive duration is not a cost.** `Renderer::Render`
		// on a vsynced frame reads 16 ms, and 15.9 of that is one child
		// blocking on the display. A reader looking at the biggest number goes
		// and optimises the renderer, which is what happened - twice - before
		// this field existed. `Milliseconds - IdleMilliseconds` is the part
		// anybody can do something about, and it is the number the overlay
		// leads with.
		//
		// Idle *self* time is what accumulates, so a wait nested inside another
		// wait is counted once, and it is added to every ancestor rather than
		// to the immediate parent alone - every span that contains a wait
		// contains it.
		//
		// @since v0.6
		float IdleMilliseconds = 0.0f;

		// Of `SelfMilliseconds`, how much went into scopes opened directly inside
		// this span that were not recorded, being past `MAXIMUM_DEPTH` or
		// `MAXIMUM_SPANS`. Known apart so that work the graph itself lost does not
		// read as code nobody marked.
		//
		// @since v0.28
		float DroppedMilliseconds = 0.0f;

		// Broad work kind used when accumulating category self time.
		ProfileCategory Category = ProfileCategory::Engine;

		// Product layer whose translation unit submitted this span.
		ProfileOwner Owner = ProfileOwner::Engine;

		// Whether this duration was measured somewhere else and handed over.
		//
		// **A reported span is not wall time on this thread**, so it must not
		// be subtracted from its parent's self time. Eight workers each
		// reporting five milliseconds under a batch that took one would give
		// that batch a self time of minus thirty-nine - a number that is not
		// wrong by a little, it is a different quantity. The tree maths skips
		// these, and the parent keeps the wall time it actually spent waiting.
		//
		// It follows that a frame's spans no longer sum to the frame, and that
		// is correct: eight workers really did do eight milliseconds of work in
		// one millisecond of wall clock. The overlay marks them so a reader
		// knows which bars are concurrent.
		bool Reported = false;

		// Whether this reported span is a structural total whose direct
		// reported children break that total down.
		//
		// Ordinary reported spans are leaves and are not subtracted from a
		// measured parent's self time. A summary is different: its duration is
		// already the total of the work below it, so retaining every child's
		// duration as self time would count that work once per tree level.
		bool Summary = false;

		// Whether this span was already reported inside the worker trace it came
		// from, so it ran beside its parent and is not part of its time even
		// though both are reported here.
		//
		// @since v0.27
		bool Concurrent = false;
	};

	// How much of something one system handled in a frame: glyphs, joints, live
	// particles. Shown beside the category's time, so a slow system can be told
	// from a busy one.
	//
	// @since v0.27
	struct FrameCount {
		// A literal, or text outliving the frame.
		std::string_view Name;
		// The system it belongs to.
		ProfileCategory Category = ProfileCategory::Engine;
		double Value = 0.0;
	};

	// Fills in `FrameSpan::IdleMilliseconds` across a frame's spans.
	//
	// **Public because two callers need the same answer and one of them is a
	// test.** `EndFrame` runs it before publishing so the overlay and the RMAX
	// history agree; the panel suite runs it over hand-built spans so the
	// invariants it checks - a share never above 100%, a wait inside a wait
	// counted once - stay properties of this arithmetic rather than of a
	// number a test wrote down.
	//
	// Idle *self* time is what accumulates, added to the span itself and to
	// every ancestor whose own time contains it: a worker's wait stays below the
	// span it was reported under. Safe on a malformed parent chain: the walk is bounded by
	// the span count as well as by depth.
	//
	// @param spans A frame's spans in open order, with `Parent` set. Their
	//              `IdleMilliseconds` are added to rather than replaced, so
	//              call once per frame.
	// @since v0.6
	void AccumulateIdleMilliseconds(std::span<FrameSpan> spans);

	// A running total of folded stacks, keyed by `root;child;leaf`.
	//
	// `std::map` rather than an unordered one because the output is written in
	// this order and a flamegraph two runs apart is compared line by line.
	//
	// @since v0.16
	using FoldedStacks = std::map<std::string, double, std::less<>>;

	// Adds one frame's spans to a running total of folded stacks.
	//
	// Folded is the interchange format every flamegraph renderer reads: one line
	// per distinct stack, `root;child;leaf <microseconds>`, and a renderer sums
	// the prefixes back up so a parent's width is its own line plus every line
	// beneath it.
	//
	// **Self time, because that is what a folded line means.** A line carrying
	// inclusive time would be counted again by every ancestor and the graph
	// would be wider than the run.
	//
	// **A `Reported` span keeps its own line**, so the totals of a run that
	// dispatched work to workers add up to more than its wall clock. That is the
	// same arithmetic `FrameSpan::Reported` already describes rather than a new
	// exception, and it is why a reader compares two runs rather than reading a
	// percentage off one.
	//
	// Free rather than a method so the arithmetic is testable over hand-built
	// spans with no collector running and no file on disk.
	//
	// @param spans  A frame's spans in open order, with `Parent` and
	//               `SelfMilliseconds` filled in - which is what `EndFrame`
	//               does before publishing.
	// @param totals Added to. Microseconds, so a span costing a few microseconds
	//               a frame is still distinguishable after a long run.
	// @since v0.16
	void AccumulateFoldedStacks(std::span<const FrameSpan> spans, FoldedStacks &totals);

	// Writes folded stacks to `path`, one line per stack in stack order.
	//
	// @param path   The file to create or replace.
	// @param totals What to write. A stack that rounds to zero microseconds is
	//               left out rather than written as a line the renderer would
	//               draw with no width.
	// @return `false` when the file cannot be opened or writing does not
	//         complete.
	// @since v0.16
	bool WriteFoldedStacks(const std::filesystem::path &path, const FoldedStacks &totals);

	// How a rule compares a reading with its threshold.
	//
	// @since v0.19
	enum class TriggerTest : uint8_t {
		Above, // The reading is greater than the threshold.
		Below, // The reading is less than the threshold.
	};

	// What a rule reads out of a completed frame.
	//
	// @since v0.19
	enum class TriggerSubject : uint8_t {
		// Total inclusive milliseconds of every span named `Name`. A frame
		// that did not run the span is not a reading at all rather than a
		// reading of zero, so an `under` rule waits for the span rather than
		// firing on the first frame without it.
		Span,
		SpanSelf, // The same, self time only, and absent the same way.
		Category, // `CategoryMilliseconds(Category)`.
		Frame,	  // `FrameMilliseconds()`.
		Unmarked, // `UnmarkedMilliseconds()`.
		Dropped,  // `Dropped()`, as a count rather than a duration.
	};

	// One condition that stops the graph when a frame meets it.
	//
	// **Deliberately one comparison and no expression language.** Every rule
	// anybody has asked for is "this number got too big"; a grammar would be a
	// second thing to learn for the same answer, and a rule nobody can read at
	// a glance is one nobody trusts when it fires.
	//
	// @since v0.19
	struct FrameTrigger {
		// The span name to total, exactly. Ignored unless `Subject` is `Span`
		// or `SpanSelf`.
		//
		// Owned rather than a view: a rule outlives the frame that named it,
		// and the panel's text field is edited under it.
		std::string Name;

		// Which category to read. Ignored unless `Subject` is `Category`.
		ProfileCategory Category = ProfileCategory::Engine;

		// What this rule reads, which decides whether `Name` or `Category` is
		// the one that matters.
		TriggerSubject Subject = TriggerSubject::Span;

		// Which side of `Threshold` fires the rule.
		TriggerTest Test = TriggerTest::Above;

		// Milliseconds, or a count for `Dropped`.
		float Threshold = 0.0f;

		// A rule that is off is kept rather than removed, so somebody may
		// switch one on for a run without retyping it.
		bool Enabled = true;
	};

	// Returns the name a rule's subject is written under, in a file and in the
	// panel's list. Stable: preferences are matched against it.
	//
	// @since v0.19
	std::string_view GetTriggerSubjectName(TriggerSubject subject);

	// Returns the name a rule's comparison is written under. Stable, for the
	// same reason.
	//
	// @since v0.19
	std::string_view GetTriggerTestName(TriggerTest test);

	// What fired, and what the reading was.
	//
	// @since v0.19
	struct FrameTriggerHit {
		// Index into the list that was armed. The list may have been edited
		// since, which is why the name below is copied rather than looked up.
		size_t Rule = 0;

		// The reading that met the condition.
		float Reading = 0.0f;

		// The threshold it met.
		float Threshold = 0.0f;

		// What the rule was reading, spelled for a person. The span name for a
		// span rule, the category name for a category rule, and the subject's
		// own name otherwise.
		std::string Subject;
	};

	// One finished frame, as the analysis hands it to a `FrameGraph::Sink`. The
	// views are good for the call only.
	//
	// @since v0.27
	struct AnalysedFrame {
		std::span<const FrameSpan> Spans;
		// One row per name and category.
		std::span<const FrameCount> Counts;
		// When the frame ended, on `Clock`.
		double Seconds = 0.0;
		float Milliseconds = 0.0f;
		float IdleMilliseconds = 0.0f;
		float UnmarkedMilliseconds = 0.0f;
		size_t Dropped = 0;
		// Of `Dropped`, the scopes other threads opened, which cost the frame no
		// time. The rest is lost from the tree.
		size_t OffThreadDropped = 0;
		// The rule this frame met, or null.
		const FrameTriggerHit *Hit = nullptr;
		// What `EndFrame` was told.
		bool Drew = true;
	};

	// Collects one thread's nested scopes into a bounded per-frame tree and
	// short spike history for the in-game overlay.
	//
	// BeginFrame() selects the collecting thread. A scope opened on another
	// thread is recorded when that thread holds a `TraceRecording`, and dropped
	// and counted otherwise. Read and control the graph from the collecting
	// thread.
	//
	// Recording a span is two clock readings and an append. Everything worked out
	// from the spans - self time, totals, history, rules, folding - happens after
	// the frame, on the analysis thread when `SetBackgroundAnalysis` started one.
	class FrameGraph {
	  public:
		// Overflow is counted, not resized: reallocating mid-frame would show up
		// in the measurement.
		//
		// **Sixty-five thousand, and the number moved again at v0.18 because a
		// granular server capture proved 16384 was still a truncated frame.** The
		// argument for the original 4096 figure was
		// that a frame wanting more had an instrumentation bug - which holds for
		// a client drawing one world and does not hold for a server, where
		// several of the spans are *per connection* and one is per packet. A
		// two-hundred-client host measured about 4500 and lost 79671 scopes
		// across a 218-tick capture, all of them at the end of a frame: the
		// clients served last simply vanished, and their time was absorbed into
		// the self time of whatever was still open. A profile that is missing
		// its tail is worse than no profile, because the tail is where a load
		// test's answer is.
		//
		// The cost is the reservation, taken once when collection turns on and
		// paid only while something is watching.
		static constexpr size_t MAXIMUM_SPANS = 65536;

		// How many spans a frame may hold before RecordNamed() stops adding a
		// span per call. Past it a record folds into the earlier one with the
		// same name and parent, so per-call records (a script's bindings, tens
		// of thousands a frame in ClothBench) cannot use up the buffer and drop
		// every scope that opens after them.
		static constexpr size_t MAXIMUM_RECORDED_SPANS = MAXIMUM_SPANS / 2;

		// Deep enough to reach past the schedule. The first levels are spent
		// before any real work starts - frame, phase, system - so a smaller
		// budget records the schedule and throws away the frame.
		//
		// Past this the depth is still tracked, so Pop stays balanced, but
		// nothing is recorded, the drop is counted and its time is kept as the
		// parent's `DroppedMilliseconds`.
		//
		// Sixty-four, because scripts nest scopes of their own below the schedule
		// and a module calling modules runs out of half that. A level costs one
		// entry on the stack of open scopes and nothing per span.
		static constexpr uint32_t MAXIMUM_DEPTH = 64;

		// Marks a root span's parent and the root of a filtered view.
		static constexpr uint32_t NO_PARENT = UINT32_MAX;

		// Enables or disables collection. A state change clears the retained
		// history; disabling also clears the published frame.
		//
		// Collection is off until something asks for it, so the macros cost a
		// predictable branch and nothing else in an ordinary run.
		//
		// @param enabled Whether subsequent complete frames should be collected.
		static void SetEnabled(bool enabled);

		// Reports whether frame collection is enabled.
		static bool IsEnabled();

		// Reports whether a record made on the calling thread now would be
		// kept: collection is recording a frame and this is its owner thread.
		// Work on any other thread is dropped, so a caller can skip measuring it.
		static bool RecordsOnThisThread();

		// The category of the span open on the calling thread, or `Engine` when it
		// records nothing. For shared code whose time belongs to its caller.
		//
		// @since v0.27
		static ProfileCategory OpenCategory();

		// Starts collecting a frame on the calling thread when enabled.
		//
		// Call once per frame around all measured work. Scopes opened outside the
		// BeginFrame()/EndFrame() pair do not participate.
		static void BeginFrame();

		// Publishes the frame started by BeginFrame().
		//
		// All Scope objects must be destroyed before this call. An open span is
		// measured to the frame boundary for diagnostics, but destroying its stale
		// Scope after publication is unsupported.
		//
		// @warning End every profiling scope before ending its frame.
		// @param drew False for a pass of the main loop that made no image, only
		//             waited or ticked between two. It is a frame of its own here
		//             and part of the next drawn one in a `FrameWindow`, which
		//             would otherwise fill with waits on a capped client.
		static void EndFrame(bool drew = true);

		// Frames that may wait for the analysis thread before one is skipped.
		// @since v0.27
		static constexpr size_t MAXIMUM_PENDING_FRAMES = 4;

		// Moves the analysis of finished frames to its own thread, or back into
		// EndFrame(). Off by default.
		//
		// With it on, the readers below describe a frame that ended one or two
		// EndFrame() calls ago. A frame that ends while MAXIMUM_PENDING_FRAMES
		// wait is skipped and counted instead of holding the frame thread up.
		// Turning it off, and SetEnabled(), wait for the frames already handed
		// over.
		//
		// @since v0.27
		static void SetBackgroundAnalysis(bool enabled);

		// Waits for every finished frame to be analysed and publishes the last,
		// or the one a rule fired on. The window readers and writers below call
		// it themselves.
		//
		// @since v0.27
		static void Flush();

		// Frames the analysis thread had no room for since the process began.
		// @since v0.27
		static size_t SkippedFrames();

		// Called once for every analysed frame, on the thread that analysed it.
		// It must not call back into `FrameGraph`.
		// @since v0.27
		using Sink = std::function<void(const AnalysedFrame &)>;

		// Replaces the sink; an empty one removes it. Returns once no call to the
		// old one is running.
		// @since v0.27
		static void SetSink(Sink sink);

		// Returns the spans from the last completed frame in open order.
		//
		// The reference and its copied names remain stable until the next EndFrame()
		// or until SetEnabled(false), so the overlay can read it while the next
		// frame is built.
		static const std::vector<FrameSpan> &Spans();

		// Returns the total duration of the last completed frame in milliseconds.
		static float FrameMilliseconds();

		// Returns how much of the last completed frame ran inside no span at all.
		//
		// The frame's own self time - FrameMilliseconds() less the inclusive
		// duration of the root spans. Everything else this class reports is time
		// somebody thought to name; this is the rest of it, and on a frame that
		// is only partly instrumented it is usually most of it.
		//
		// The overlay shows it as a row of its own because the alternative is a
		// panel listing 0.3 ms of spans beneath a heading that says 1.1 ms and
		// leaving the reader to work out which number is wrong. Neither is: the
		// other 0.8 ms is real work nobody has put a scope around yet.
		//
		// @return Milliseconds inside the frame and outside every span.
		static float UnmarkedMilliseconds();

		// Returns the last completed frame's accumulated self time for a category.
		// Invalid categories return zero. `Idle` covers the frame's own thread,
		// so a worker's wait does not make the frame look idle.
		//
		// @param category The category to total.
		// @return Self time in milliseconds.
		static float CategoryMilliseconds(ProfileCategory category);

		// Returns the last completed frame's accumulated self time for a product
		// owner. `All` returns the total for every recorded owner. Invalid owners
		// return zero.
		//
		// Reported work follows category-total arithmetic and can overlap the
		// frame-owning thread, so `All` is total work rather than wall time.
		//
		// @param owner The product owner to total, or `All`.
		// @return Self time in milliseconds.
		// @since v0.22
		static float OwnerMilliseconds(ProfileOwner owner);

		// Returns the scopes dropped from the last completed frame.
		//
		// Drops include buffer overflow, scopes past MAXIMUM_DEPTH, and scopes
		// opened outside the thread that called BeginFrame(). The overlay shows the
		// count because a partial flame graph must not look complete.
		static size_t Dropped();

		// Scopes and reports excluded from the last completed frame because
		// they originated outside its owning thread. These do not mean missing
		// owner-thread wall time; worker traces belong to Tracy.
		static size_t OffThreadDropped();

		// Owner-thread spans lost to invalid durations, depth or storage limits.
		// A nonzero count makes the recorded CPU category totals partial.
		static size_t OwnerDropped();

		// The counter `EndFrame` adds every frame's drops to.
		//
		// **Because the overlay was the only thing that could see them**, and a
		// headless server is precisely the program that runs parallel compute
		// and has no overlay. `docs/retired/ARCH_REVIEW.md` §G2 asks for the drop to be
		// visible rather than silent; this is how. Named here rather than
		// spelled twice, because a counter whose name is a literal in two files
		// is a counter that gets renamed in one of them.
		//
		// Nothing is added on a frame that dropped nothing, so a report with no
		// such row is a run that lost no spans.
		//
		// @since v0.19
		static constexpr std::string_view DROPPED_COUNTER = "core.framegraph.dropped";

		// --- timings measured somewhere else -----------------------------------

		// Records a span whose duration was measured on another thread or in
		// another process.
		//
		// **A worker's time cannot be recorded live.** `Push` refuses a span
		// opened on any thread but the frame's owner, and it is right to: the
		// depth is the owning thread's stack, and a worker moving it would
		// corrupt that thread's nesting. Locking instead would put contention
		// in the one path that runs on every span of every frame - so today
		// every worker's work is counted by `Dropped()` and shown nowhere.
		//
		// The answer is not to time it from here. It is for the producer to
		// measure itself and hand the number back, and for the owner to plot
		// **the latest timing it received**. That is a frame behind for a
		// worker and a barrier behind for a host process, and being a frame
		// behind about a worker is worth far more than being silent about one.
		//
		// The span is placed at the current depth, so a reported worker sits
		// under whatever opened the batch. EndFrame packs reported siblings in
		// their recorded order from their parent's start. Their producer supplied
		// no wall-clock start, so this is deliberately a logical work layout: it
		// preserves the hierarchy without drawing every reconstructed child at
		// the instant the report was copied onto this thread.
		//
		// @param name         What ran. Same lifetime rule as `Scope`: a
		//                     literal, or text outliving the frame.
		// @param category     Broad work kind used for category totals.
		// @param milliseconds What the producer said it took. A negative value
		//                     is ignored rather than clamped - it means the
		//                     producer measured wrongly, and turning it into
		//                     zero would hide that.
		// @param owner        Product layer that submitted the report.
		static void Report(
			std::string_view name,
			ProfileCategory category,
			float milliseconds,
			ProfileOwner owner = ProfileOwner::Engine
		);

		// Records a reported span whose name is only known at runtime.
		//
		// For a producer named at runtime - a worker index, a host name. The
		// text is copied into frame-owned storage, exactly as `CopiedScope`
		// does and for the same reason.
		//
		// @param fallback     Stable name used when `name` is empty.
		// @param name         Runtime name to copy.
		// @param category     Broad work kind used for category totals.
		// @param milliseconds What the producer said it took.
		// @param owner        Product layer that submitted the report.
		static void ReportNamed(
			std::string_view fallback,
			std::string_view name,
			ProfileCategory category,
			float milliseconds,
			ProfileOwner owner = ProfileOwner::Engine
		);

		// Records synchronous work after it completed normally.
		//
		// This is for an adapter whose callee can leave through foreign control
		// flow, such as a VM error or a coroutine yield. A C++ Scope cannot cross
		// that boundary because its destructor would not run. The caller measures
		// the completed call and records it here instead. Unlike ReportNamed(),
		// the work happened on this frame's owner thread, so it is an ordinary
		// child whose duration contributes to its parent's self-time arithmetic.
		// Once the frame holds MAXIMUM_RECORDED_SPANS spans, a repeated name
		// under the same parent adds its duration to that name's earlier span
		// instead (the bar then starts at its first call and covers them all).
		//
		// @param fallback Stable name used when `name` is empty.
		// @param name Runtime name copied into frame-owned storage.
		// @param category Broad work kind used for category totals.
		// @param milliseconds Measured synchronous duration.
		// @param owner Product layer that submitted the record.
		static void RecordNamed(
			std::string_view fallback,
			std::string_view name,
			ProfileCategory category,
			float milliseconds,
			ProfileOwner owner = ProfileOwner::Engine
		);

		// Counts recorded past this many in one frame are dropped.
		// @since v0.27
		static constexpr size_t MAXIMUM_COUNTS = 4096;

		// Adds to one of a system's counts for this frame. Nothing is kept while
		// the calling thread is not recording.
		//
		// @param name     A literal, or text outliving the frame.
		// @param category The system it belongs to.
		// @param value    Added to the same count's other values this frame.
		// @since v0.27
		static void Count(std::string_view name, ProfileCategory category, double value);

		// The last completed frame's counts, one row per name and category.
		// @since v0.27
		static const std::vector<FrameCount> &Counts();

		// What a worker thread recorded, on its way to the frame that joins it.
		//
		// Keep one with the work rather than with the thread: a world's tick, a
		// batch. The worker fills it through a `TraceRecording` and the frame's
		// thread hands it to `Splice` after the join.
		//
		// @since v0.27
		class Trace {
		  public:
			Trace();
			~Trace();
			Trace(Trace &&other) noexcept;
			Trace &operator=(Trace &&other) noexcept;
			Trace(const Trace &) = delete;
			Trace &operator=(const Trace &) = delete;

			bool IsEmpty() const;
			// Forgets what was recorded.
			void Clear();

		  private:
			friend class FrameGraph;
			std::unique_ptr<FrameRecord> Data;
		};

		// While it lives, scopes, reports and counts made on this thread go into
		// `trace`, after what is already there. Does nothing when collection is off
		// or the thread is already recording, so shared code may open one wherever
		// it runs.
		//
		// @since v0.27
		class TraceRecording {
		  public:
			explicit TraceRecording(Trace &trace);
			~TraceRecording();
			TraceRecording(const TraceRecording &) = delete;
			TraceRecording &operator=(const TraceRecording &) = delete;

		  private:
			uint64_t StartNanoseconds = 0;
			bool Active = false;
		};

		// Puts a worker's spans under the span now open, as reported work, and
		// empties the trace. Call on the frame's thread, after the join.
		//
		// @since v0.27
		static void Splice(Trace &trace);

		// How long the calling thread has spent inside `TraceRecording`s since it
		// began. A pool timing a worker takes the difference out, because the
		// trace already says where that time went.
		//
		// @since v0.27
		static uint64_t TracedNanoseconds();

		// --- history ---------------------------------------------------------

		// Maximum number of completed frames searched by RecentMaximum().
		static constexpr size_t RECENT_FRAMES = 300;

		// Maximum elapsed time retained for WriteSnapshot().
		static constexpr double HISTORY_SECONDS = 5.0;

		// Maximum retained frame count.
		//
		// A bound on how many frames the window may describe. It is **not** the
		// bound on what the window costs - `MAXIMUM_HISTORY_READINGS` is, and at
		// a few thousand frames a second that is the one that binds first.
		static constexpr size_t MAXIMUM_HISTORY_FRAMES = 20000;

		// Span readings the retained window holds across every frame in it.
		//
		// **This is the memory bound, and it exists because the old one was not
		// one.** Each retained frame used to own a `std::vector` of its readings,
		// so the window's cost was twenty thousand heap blocks growing towards
		// twenty thousand times the busiest frame anybody had recorded - about
		// forty megabytes, approached slowly enough to read as a leak. The heap
		// profiler caught a headless client at 10 MiB across 20,249 blocks and
		// still climbing after forty seconds, for a panel nobody had open.
		//
		// One million readings is exactly 8 MiB, allocated once when
		// collection is switched on. What it buys in window depth depends on how
		// many distinct spans a frame has: fifty is about five thousand frames,
		// while five hundred is about two thousand frames. Both cover the five
		// second window at the rates those workloads sustain. `HistoryFrames` and
		// `HistorySeconds` report what was actually kept, so a snapshot says what
		// it covers rather than assuming.
		//
		// @since v0.18
		static constexpr size_t MAXIMUM_HISTORY_READINGS = 1 << 20;

		// Distinct span names the history tracks. Past this a name is not
		// recorded and the snapshot says how many it turned away. The original
		// 256 bound was below this repository's own instrumentation: a Studio run
		// of its three default worlds measured 29,711 refused occurrences in five
		// seconds, making the retained names depend on which systems ran first.
		// Two thousand names retain every first-party section with room for
		// runtime system names while keeping arbitrary script text bounded.
		static constexpr size_t MAXIMUM_HISTORY_NAMES = 2048;

		// Returns the worst *single* reading for a named span in any of the last
		// RECENT_FRAMES frames - not a total. A span that opens six times in a
		// frame contributes its worst of the six, so the number is comparable
		// with the per-frame figure beside it rather than being six times
		// larger.
		//
		// Zero for a span that has not appeared in the window, so one that stops
		// running decays out rather than keeping its worst reading forever.
		//
		// @param name The exact span name to find.
		// @return The worst duration in milliseconds, or zero when absent.
		static float RecentMaximum(std::string_view name);

		// Returns the number of completed frames currently retained.
		static size_t HistoryFrames();

		// Returns the elapsed seconds covered by the retained frame window.
		// Fewer than two frames cover zero seconds.
		static double HistorySeconds();

		// Writes the retained window to a text file at `path`.
		//
		// The file contains a summary per span, then the
		// frames that took longest and what was in them.
		//
		// Per-span totals rather than the full tree, because five seconds of
		// frames is millions of spans, and what a spike hunt needs is which
		// frame was slow and what was in it.
		//
		// @param path The file to create or replace.
		// @return False if no history is retained, the file cannot be opened, or
		//         writing does not complete successfully.
		static bool WriteSnapshot(const std::filesystem::path &path);

		// Empties the retained window and its name table, so the next
		// WriteSnapshot() covers only frames recorded after this call. The
		// client's `--profile-snapshot-interval` calls it after each periodic
		// snapshot so every file describes its own interval.
		static void ResetHistory();

		// Starts or stops keeping the last frames whole, tree and all, for
		// `ReadRecent`. The history above keeps one reading for each name, which
		// is not enough to draw a tree from. Off by default, because every frame
		// is then copied. Turning it off, and SetEnabled(), empty the window.
		//
		// @since v0.28
		static void SetRecentKept(bool kept);

		// One statistic over the last ten frames (FrameWindow.hpp).
		// @since v0.28
		static FrameReading ReadRecent(FrameStatistic statistic);

		// A copy of those frames, for a report that reads them several times.
		// @since v0.28
		static FrameWindow CopyRecent();

		// Whether the engine was compiled with optimisation. Without it every
		// time here is tens of times what a shipped program costs.
		// @since v0.28
		static bool IsOptimisedBuild();

		// --- triggers --------------------------------------------------------
		//
		// **A rule cannot be evaluated by a panel, and that is the whole design
		// decision.** A panel draws once per repaint and, at the 250 ms interval
		// it offers, samples four times a second - so the 12 ms `pump events` in
		// one frame out of fifteen is gone before anything looks at it. That is
		// the exact failure this exists to fix. So a rule runs in `EndFrame`,
		// where the tree is still in hand, and it latches.

		// Replaces the armed rules.
		//
		// Evaluated at the end of every collected frame, on the collecting
		// thread, before the frame is published - so a rule that fires does so
		// on the frame a reader is about to be shown.
		//
		// @param triggers The rules. Copied. An empty list disarms.
		// @since v0.19
		static void SetTriggers(std::span<const FrameTrigger> triggers);

		// Returns the rule that fired, or `nullptr`.
		//
		// **A latch, not a poll.** The reader looks a few times a second and the
		// spike is one frame long; a reader asking "is anything wrong now" would
		// answer no on the frame after every hit worth catching. Stays set until
		// `ClearTrigger`, and while it is set no further rule is evaluated - the
		// frame that fired is the frame being kept, and overwriting it with the
		// next one would lose it.
		//
		// @since v0.19
		static const FrameTriggerHit *Triggered();

		// Disarms the latch so the next matching frame can set it again.
		// @since v0.19
		static void ClearTrigger();

		// --- folded stacks ---------------------------------------------------
		//
		// **Accumulated live rather than derived from the window above, and the
		// reason is what the window keeps.** A retained frame holds one worst
		// reading per span *name* and no parentage at all, so a stack cannot be
		// rebuilt from it after the fact - and the window is five seconds deep
		// where a flamegraph of a stress run wants the whole run. So the folding
		// happens in `EndFrame`, while the tree is still in hand, into a total
		// that is as long as collection has been on.
		//
		// It costs a stack string per span per frame, which is why it is a
		// separate switch from `SetEnabled` rather than something every panel
		// pays for.

		// Starts or stops folding every collected frame into stacks.
		//
		// Turning it *on* clears whatever was accumulated, so a capture covers
		// one run. Turning it off keeps the totals, so `WriteFolded` may be
		// called afterwards.
		//
		// @param enabled Whether to fold subsequent completed frames.
		// @since v0.16
		static void SetFoldingEnabled(bool enabled);

		// Reports whether folding is on.
		// @since v0.16
		static bool IsFolding();

		// How many frames have been folded since folding was last turned on.
		//
		// The divisor for a per-frame figure, and the number that says whether a
		// capture saw the run or a corner of it.
		//
		// @since v0.16
		static size_t FoldedFrames();

		// Writes the accumulated stacks to `path`.
		//
		// @param path The file to create or replace.
		// @return `false` when nothing has been folded, or when the file cannot
		//         be written.
		// @since v0.16
		static bool WriteFolded(const std::filesystem::path &path);

		// --- scopes ----------------------------------------------------------

		// Opens a frame span whose name storage remains valid through publication.
		//
		// Construct at the start of a C++ scope and let destruction close the span.
		// The name is not copied: pass a literal or storage that remains valid until
		// at least the next EndFrame().
		class Scope {
		  public:
			// Opens a span when a frame is being collected on this thread.
			//
			// @param name Stable span name storage; the text is not copied.
			// @param category Broad work kind used for category totals.
			// @param owner Product layer that submitted the scope.
			Scope(std::string_view name, ProfileCategory category, ProfileOwner owner = ProfileOwner::Engine);

			// Closes the span opened by this object.
			~Scope();

			// Scope objects uniquely own their stack entry and cannot be copied.
			Scope(const Scope &) = delete;

			// Scope objects cannot take ownership of another stack entry by copy.
			Scope &operator=(const Scope &) = delete;

			// Scope objects cannot move because destruction order closes the span.
			Scope(Scope &&) = delete;

			// Scope objects cannot take ownership of another stack entry by move.
			Scope &operator=(Scope &&) = delete;

		  protected:
			// Creates an inactive base for CopiedScope, which must copy before Push().
			Scope() = default;

			// The opened span or an internal sentinel describing how it participated.
			size_t Index = NOT_RECORDING;
		};

		// Opens a frame span after copying a runtime name into frame-owned storage.
		//
		// Use for a name that does not outlive the call - a script chunk, a node
		// kind built on the stack. The text is copied into a pool the frame
		// owns, so the view the overlay reads stays good until that frame is
		// replaced.
		//
		// Falls back to `fallback` when the caller had nothing to say, which is
		// when frame collection turns on: a caller only looks a
		// name up when something is listening, and whether that is true is
		// decided one frame and acted on the next.
		class CopiedScope : public Scope {
		  public:
			// Copies and opens `name`, or opens `fallback` when `name` is empty.
			//
			// No text is copied when collection is inactive, on another thread, or
			// beyond a frame bound.
			//
			// @param fallback Stable name used when `name` is empty.
			// @param name Runtime name to copy into frame-owned storage.
			// @param category Broad work kind used for category totals.
			// @param owner Product layer that submitted the scope.
			CopiedScope(
				std::string_view fallback,
				std::string_view name,
				ProfileCategory category,
				ProfileOwner owner = ProfileOwner::Engine
			);

			// Closes the copied-name span through Scope's RAII destructor.
			~CopiedScope() = default;
		};

		// Opens a reported container whose duration was measured by its producer.
		//
		// Unlike `Report`, this may contain other reported spans. It is used when
		// a worker hands the owner a hierarchy such as world, scheduler, phase and
		// system after the work has joined. The supplied duration replaces the
		// negligible time spent constructing the tree on this thread.
		class ReportedScope {
		  public:
			// Opens a structural reported span at the current depth.
			//
			// @param name Stable span name storage; the text is not copied.
			// @param category Broad work kind used for category totals.
			// @param milliseconds Inclusive duration measured by the producer.
			// @param owner Product layer that submitted the report.
			ReportedScope(
				std::string_view name,
				ProfileCategory category,
				float milliseconds,
				ProfileOwner owner = ProfileOwner::Engine
			);

			// Closes the span and publishes the producer's duration.
			~ReportedScope();

			ReportedScope(const ReportedScope &) = delete;
			ReportedScope &operator=(const ReportedScope &) = delete;
			ReportedScope(ReportedScope &&) = delete;
			ReportedScope &operator=(ReportedScope &&) = delete;

		  private:
			size_t Index = NOT_RECORDING;
			float Milliseconds = 0.0f;
		};

	  private:
		// A scope that did not participate at all: collection is off, or it was
		// opened on a thread that does not own the frame.
		static constexpr size_t NOT_RECORDING = static_cast<size_t>(-1);
		// A scope past MAXIMUM_DEPTH or past MAXIMUM_SPANS. No span was stored,
		// but the depth moved - so the matching close has to move it back, or
		// every sibling after it is recorded one level too deep.
		static constexpr size_t DEPTH_ONLY = static_cast<size_t>(-2);

		// Nested classes reach these; nothing outside the header can.
		static size_t Push(std::string_view name, ProfileCategory category, ProfileOwner owner);
		static void Pop(size_t index);
	};
}
