#include "impostor/ImpostorLedger.hpp"

#include "ContentHash.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace engine::render {
	namespace {
		// What an impostor has to reach to be shown.
		constexpr float IMPOSTOR_LEAST_OUTLINE = 0.85f, IMPOSTOR_MOST_COLOUR = 0.05f;
		// The same for its worst view. Thin bars that line up from one side and not
		// from the next fail here: a lattice tower's worst is 0.69 and a bare tree's
		// too, where crowns reach 0.84 and solids 0.92.
		constexpr float IMPOSTOR_LEAST_VIEW = 0.78f;
		// What an impostor has to stay under to cast its mesh's shade.
		constexpr float IMPOSTOR_MOST_SHADE = 0.15f, IMPOSTOR_MOST_VIEW_SHADE = 0.3f;
		// How far from its mesh's area an impostor may cover without a coarser mesh that is
		// further off. Beeches cover 1.10 to 1.13 times it and leafy crowns that close their holes
		// 1.26 times, and a wood of beeches as meshes is tens of millions of triangles.
		constexpr float IMPOSTOR_MOST_COVER = 0.15f;
		// Frames a half baked mesh waits for something to want it again.
		constexpr uint64_t IMPOSTOR_WAIT_FRAMES = 30;
		// Frames after which an atlas nothing asked for is worth half of what it was.
		constexpr uint64_t IMPOSTOR_WORTH_FRAMES = 600;
		// How many times as much a mesh has to save as the atlas whose place it takes. What
		// plants save goes up and down as one walks among them, and every swap is two bakes.
		constexpr double IMPOSTOR_TAKES_OVER = 4.0;
		// What is remembered of keys and of looks without an atlas before the oldest is
		// forgotten, and the frames that makes it old.
		constexpr size_t IMPOSTOR_MOST_SOURCES = 512, IMPOSTOR_MOST_ENTRIES = 1024;
		constexpr uint64_t IMPOSTOR_FORGET_FRAMES = 600;
	}

	bool AcceptsImpostor(const ImpostorMatch &match) {
		return match.Outline >= IMPOSTOR_LEAST_OUTLINE && match.Worst >= IMPOSTOR_LEAST_VIEW &&
			   match.Colour <= IMPOSTOR_MOST_COLOUR;
	}

	bool ReplacesMesh(const ImpostorMatch &impostor, const ImpostorMatch &coarse) {
		const float solid = std::max(std::abs(coarse.Cover - 1.0f), IMPOSTOR_MOST_COVER);
		return coarse.Outline > 0.0f && std::abs(impostor.Cover - 1.0f) <= solid &&
			   impostor.Outline >= coarse.Outline && impostor.Worst >= coarse.Worst &&
			   impostor.Shade <= coarse.Shade &&
			   impostor.Colour <= std::max(coarse.Colour, IMPOSTOR_MOST_COLOUR);
	}

	bool AcceptsImpostorShade(const ImpostorMatch &match) {
		return match.Shade <= IMPOSTOR_MOST_SHADE && match.WorstShade <= IMPOSTOR_MOST_VIEW_SHADE;
	}

	// --- What is asked for ----------------------------------------------------

	void ImpostorLedger::Begin(uint64_t frame) {
		if (Working()) WorkedAt = Frame;
		Frame = frame;
		Wanted.clear();
		Unread.clear();
		Stuck = Resting = Found = false;
		Barred = 0;
		size_t held = 0;
		for (auto &[place, entry] : Entries) {
			if (entry.Shaded + IMPOSTOR_SHADE_FRAMES < Frame) entry.Shades = false;
			if ((entry.State == Stage::Refused && !entry.Shades) || entry.Yields) Drop(entry);
			held += entry.Held ? 1 : 0;
		}
		Full = held >= Places;
		std::erase_if(Waits, [&](const auto &wait) {
			return wait.second.Last + IMPOSTOR_IDLE_FRAMES < Frame;
		});
		if (Sources.size() > IMPOSTOR_MOST_SOURCES)
			std::erase_if(Sources, [&](const auto &source) {
				return source.second.Used + IMPOSTOR_FORGET_FRAMES < Frame;
			});
		if (Entries.size() > IMPOSTOR_MOST_ENTRIES)
			std::erase_if(Entries, [&](const auto &held) {
				return !held.second.Held && held.first != MakingPlace && held.first != JudgedPlace &&
					   held.second.Used + IMPOSTOR_FORGET_FRAMES < Frame;
			});
	}

	ImpostorLedger::Entry *ImpostorLedger::EntryOf(uint64_t key, uint64_t mesh) {
		const auto source = Sources.find(key);
		if (source == Sources.end() || source->second.Mesh != mesh) return nullptr;
		source->second.Used = Frame;
		const auto found = Entries.find(source->second.Place);
		return found == Entries.end() ? nullptr : &found->second;
	}

	void ImpostorLedger::Touch(Entry &entry) {
		if (entry.Used == Frame) return;
		if (entry.Used + IMPOSTOR_IDLE_FRAMES < Frame) entry.Since = Frame;
		if (entry.Shown || entry.Shades) ++entry.Served;
		entry.Used = Frame;
	}

	bool ImpostorLedger::MayReturn(const Entry &entry) const {
		return !Full || !entry.Lost || entry.Served >= IMPOSTOR_PAYS_FRAMES ||
			   entry.Since + IMPOSTOR_PAYS_FRAMES <= Frame;
	}

	const ImpostorAtlas *ImpostorLedger::Find(uint64_t key, uint64_t mesh) {
		Entry *const entry = EntryOf(key, mesh);
		if (entry == nullptr) return nullptr;
		Touch(*entry);
		return entry->Shown ? &entry->Atlas : nullptr;
	}

	const ImpostorAtlas *ImpostorLedger::FindShade(uint64_t key, uint64_t mesh) {
		const Entry *const entry = EntryOf(key, mesh);
		return entry != nullptr && entry->Shades ? &entry->Atlas : nullptr;
	}

	void ImpostorLedger::KeepShade(uint64_t key) {
		const auto source = Sources.find(key);
		if (source == Sources.end()) return;
		if (const auto found = Entries.find(source->second.Place); found != Entries.end())
			found->second.Shaded = Frame;
	}

	void ImpostorLedger::Want(ImpostorSubject subject) {
		const uint64_t mesh = subject.Mesh->Revision;
		const auto [at, unheard] = Sources.try_emplace(subject.Key);
		Source &source = at->second;
		if (source.Mesh != mesh) {
			const uint64_t patience =
				unheard ? 0
				: Frame > source.Since + IMPOSTOR_MOST_STILL_FRAMES
					? IMPOSTOR_STILL_FRAMES
					: std::clamp(source.Patience * 2, IMPOSTOR_STILL_FRAMES, IMPOSTOR_MOST_STILL_FRAMES);
			source = {};
			source.Mesh = mesh;
			source.Since = Frame;
			source.Patience = patience;
		}
		source.Used = Frame;
		if (!source.Known) {
			if (Frame < source.Since + source.Patience) {
				// A still picture waits for a mesh that changed once, and not for one that is
				// moved all the time.
				Resting = Resting || source.Patience == IMPOSTOR_STILL_FRAMES;
				return;
			}
			Unread.push_back({subject.Key, subject.Mesh, subject.Worth});
			return;
		}
		const uint64_t place = ContentHash().Add(source.Reader.Content()).Add(subject.Look).Value();
		const bool moved = std::exchange(source.Place, place) != place;
		if (const auto found = Entries.find(source.Place); found != Entries.end()) {
			Entry &entry = found->second;
			Found = Found || (moved && entry.Shown);
			Touch(entry);
			if (subject.Worth >= Saves(entry)) {
				entry.Worth = subject.Worth;
				entry.WorthAt = Frame;
			}
			if (source.Place == JudgedPlace) return;
			if (entry.State == Stage::Accepted || entry.State == Stage::Refused) {
				const bool same = entry.Recipe == subject.Recipe && (subject.Blurred || !entry.Blurred);
				// One that gave its place away is baked again, and so is shade that was not
				// needed until now.
				const bool gone =
					!entry.Held && (entry.State == Stage::Accepted ||
									(entry.Shaded == Frame && AcceptsImpostorShade(entry.Match)));
				if (same && !gone) return;
				if (!same && Frame < entry.Settled + IMPOSTOR_REST_FRAMES) {
					// A still picture waits for it, or it would show the old texture for good.
					Resting = true;
					return;
				}
			}
			if (!MayReturn(entry)) {
				// A still picture waits for this too.
				Resting = true;
				++Barred;
				return;
			}
		}
		// Two worlds that show one tree ask for one atlas.
		if (const auto asked = std::ranges::find(Wanted, source.Place, &Asked::Place);
			asked != Wanted.end()) {
			asked->Subject.Worth += subject.Worth;
			return;
		}
		Wanted.push_back({source.Place, source.Reader.Box(), std::move(subject)});
	}

	void ImpostorLedger::Read(const MeshTable &meshes) {
		if (Unread.empty() || ReadAt == Frame) return;
		ReadAt = Frame;
		ENGINE_PROFILE_CAT("read impostor meshes", core::ProfileCategory::Render);
		ENGINE_DELTA("render.impostors.meshes.read");
		std::ranges::stable_sort(Unread, std::greater{}, &Reading::Worth);
		size_t most = IMPOSTOR_FRAME_VERTICES;
		for (const Reading &reading : Unread) {
			if (most == 0) break;
			Source &source = Sources.at(reading.Key);
			if (!source.Known) source.Known = source.Reader.Read(meshes, *reading.Mesh, most);
		}
	}

	bool ImpostorLedger::Working() const {
		return MakingPlace != 0 || JudgedPlace != 0 || Resting || Found || !Unread.empty() ||
			   (!Wanted.empty() && !Stuck);
	}

	uint64_t ImpostorLedger::WorkSignature() const {
		const bool worked = WorkedAt != 0 && WorkedAt + 1 >= Frame;
		return Working() || worked ? std::max<uint64_t>(Frame, 1) : 0;
	}

	// --- Places ---------------------------------------------------------------

	size_t ImpostorLedger::Held() const {
		return size_t(std::ranges::count_if(Entries, [](const auto &entry) { return entry.second.Held; }));
	}

	size_t ImpostorLedger::Ready() const {
		return size_t(std::ranges::count_if(Entries, [](const auto &entry) {
			return entry.second.Held && entry.second.State == Stage::Accepted;
		}));
	}

	size_t ImpostorLedger::Refused() const {
		return size_t(std::ranges::count(Entries, Stage::Refused, [](const auto &entry) {
			return entry.second.State;
		}));
	}

	size_t ImpostorLedger::Showing() const {
		return size_t(std::ranges::count_if(Entries, [&](const auto &entry) {
			return entry.second.Shown && entry.second.Used == Frame;
		}));
	}

	size_t ImpostorLedger::Without() const {
		return Barred + Unread.size() + size_t(std::ranges::count_if(Wanted, [&](const Asked &asked) {
				   const auto found = Entries.find(asked.Place);
				   return !ForShade(asked) && (found == Entries.end() || !found->second.Shown);
			   }));
	}

	const ImpostorMatch *ImpostorLedger::MatchOf(uint64_t key) const {
		const auto source = Sources.find(key);
		if (source == Sources.end()) return nullptr;
		const auto found = Entries.find(source->second.Place);
		return found != Entries.end() && found->second.Judged ? &found->second.Match : nullptr;
	}

	double ImpostorLedger::Saves(const Entry &entry) const {
		const uint64_t halves = (Frame - std::min(entry.WorthAt, Frame)) / IMPOSTOR_WORTH_FRAMES;
		return halves > 60 ? 0.0 : std::ldexp(entry.Worth, -int(halves));
	}

	bool ImpostorLedger::AnyIdle() const {
		return std::ranges::any_of(Entries, [&](const auto &entry) {
			return entry.second.Held && entry.second.Used < Frame;
		});
	}

	void ImpostorLedger::Drop(Entry &entry) {
		if (entry.Atlas.Colour != nullptr || entry.Atlas.Surface != nullptr || entry.Atlas.Traits != nullptr)
			Dropped.push_back(entry.Atlas);
		// One that was refused or no longer needed for its shade gave its place away itself.
		if (entry.Held) entry.Lost = entry.Shown || entry.Shades || entry.State == Stage::Baking;
		entry.Atlas = {};
		entry.Held = entry.Shown = entry.Shades = entry.Yields = false;
	}

	std::vector<ImpostorAtlas> ImpostorLedger::TakeDropped() {
		return std::exchange(Dropped, {});
	}

	void ImpostorLedger::Clear() {
		for (auto &[place, entry] : Entries)
			Drop(entry);
		Entries.clear();
		Sources.clear();
		Waits.clear();
		Wanted.clear();
		Unread.clear();
		Resting = Found = false;
		MakingPlace = JudgedPlace = WorkedAt = 0;
	}

	bool ImpostorLedger::Room() {
		if (Held() < Places) return true;
		Entry *oldest = nullptr;
		for (auto &[place, entry] : Entries)
			if (entry.Held && place != JudgedPlace && (oldest == nullptr || entry.Used < oldest->Used))
				oldest = &entry;
		if (oldest == nullptr || oldest->Used + IMPOSTOR_IDLE_FRAMES >= Frame) return false;
		Drop(*oldest);
		return true;
	}

	void ImpostorLedger::WaitFor(const Asked &asked) {
		const bool idle = AnyIdle();
		Waiting &wait = Waits[asked.Place];
		if (wait.From == 0 || !idle) wait.From = Frame;
		wait.Last = Frame;
		// What this view leaves unused may be on the panel beside it. That shows within a few
		// frames, and after them it is as good as used.
		if (idle && Frame <= wait.From + IMPOSTOR_IDLE_FRAMES + 1) return;
		Stuck = true;
		if (ForShade(asked)) return;
		// What only casts shade leaves its place to what may be seen, from the next view on.
		for (auto &[place, entry] : Entries)
			if (entry.State == Stage::Refused && entry.Shades) {
				entry.Shades = Stuck = false;
				return;
			}
		Entry *least = nullptr;
		for (auto &[place, entry] : Entries) {
			if (entry.State != Stage::Accepted || !entry.Held) continue;
			if (least == nullptr || Saves(entry) < Saves(*least)) least = &entry;
		}
		if (least == nullptr || Saves(*least) * IMPOSTOR_TAKES_OVER >= asked.Subject.Worth) return;
		least->Yields = true;
		Stuck = false;
	}

	// --- What is made ---------------------------------------------------------

	bool ImpostorLedger::ForShade(const Asked &asked) const {
		const auto found = Entries.find(asked.Place);
		return found != Entries.end() && found->second.State == Stage::Refused &&
			   found->second.Recipe == asked.Subject.Recipe &&
			   (asked.Subject.Blurred || !found->second.Blurred);
	}

	bool ImpostorLedger::Sift() {
		// What is known to be good for shade alone comes after everything that may be
		// shown, and only into a place nobody uses. Two that both wait would otherwise
		// take one place from each other for ever.
		const auto shades = [&](const Asked &asked) { return ForShade(asked); };
		const bool busy = Held() >= Places && !AnyIdle();
		if (busy || !std::ranges::all_of(Wanted, shades)) std::erase_if(Wanted, shades);
		return !Wanted.empty();
	}

	ImpostorLedger::Turn ImpostorLedger::Next() {
		if (Wanted.empty()) return {};
		// What was started is finished first, while something still wants it. Another
		// view of the frame may, or the next frame.
		auto asked = std::ranges::find(Wanted, MakingPlace, &Asked::Place);
		if (MakingPlace != 0 && asked == Wanted.end() && Frame <= MadeAt + IMPOSTOR_WAIT_FRAMES) return {};
		if (MakingPlace == 0 || asked == Wanted.end()) {
			Abandon();
			asked = std::ranges::max_element(Wanted, {}, [](const Asked &one) { return one.Subject.Worth; });
		}
		const ImpostorSubject &subject = asked->Subject;
		Entry &entry = Entries[asked->Place];
		Touch(entry);
		const bool fresh = MakingPlace == 0 || entry.Recipe != subject.Recipe;
		if (fresh) {
			if (!entry.Held && !Room()) {
				WaitFor(*asked);
				return {};
			}
			const bool same = entry.Recipe == subject.Recipe, sharper = entry.Blurred && !subject.Blurred;
			entry.Judged = entry.Judged && same && !sharper;
			entry.Sharpened = same && (entry.Sharpened || sharper);
			entry.State = Stage::Baking;
			if (!entry.Held) entry.Served = 0;
			entry.Held = true;
			entry.Lost = false;
			entry.Recipe = subject.Recipe;
			entry.Blurred = false;
			entry.Atlas.Box = asked->Box;
			entry.Worth = subject.Worth;
			entry.WorthAt = Frame;
			MakingPlace = asked->Place;
			Waits.erase(asked->Place);
		}
		entry.Blurred = (entry.Blurred || subject.Blurred) && !entry.Sharpened;
		MadeAt = Frame;
		return {&subject, &entry, fresh};
	}

	ImpostorLedger::Entry *ImpostorLedger::Making() {
		const auto found = Entries.find(MakingPlace);
		return MakingPlace == 0 || found == Entries.end() ? nullptr : &found->second;
	}

	void ImpostorLedger::Answer() {
		if (Entry *const entry = Making(); entry != nullptr) End(*entry);
		(void)Release();
	}

	void ImpostorLedger::Fail() {
		if (Entry *const entry = Making(); entry != nullptr) {
			entry->Match = {};
			entry->Passed = false;
			entry->Judged = true;
		}
		Answer();
	}

	uint64_t ImpostorLedger::Release() {
		std::erase_if(Wanted, [&](const Asked &asked) { return asked.Place == MakingPlace; });
		return std::exchange(MakingPlace, 0);
	}

	void ImpostorLedger::Judge() {
		JudgedPlace = Release();
	}

	ImpostorLedger::Entry *ImpostorLedger::Judging() {
		const auto found = Entries.find(JudgedPlace);
		return JudgedPlace == 0 || found == Entries.end() ? nullptr : &found->second;
	}

	void ImpostorLedger::Answer(const ImpostorMatch &match, const ImpostorMatch &coarse) {
		Entry *const entry = Judging();
		JudgedPlace = 0;
		if (entry == nullptr) return;
		entry->Match = match;
		entry->Passed = AcceptsImpostor(match) || ReplacesMesh(match, coarse);
		entry->Judged = true;
		End(*entry);
	}

	void ImpostorLedger::Forget() {
		if (Entry *const entry = Judging(); entry != nullptr) entry->State = Stage::Baking;
		JudgedPlace = 0;
	}

	void ImpostorLedger::End(Entry &entry) {
		entry.Settled = Frame;
		entry.Shown = entry.Passed;
		entry.Atlas.Thin = entry.Match.Thin;
		entry.State = entry.Passed ? Stage::Accepted : Stage::Refused;
		// Images nobody will see are let go when the next view begins, because this one may
		// still draw them.
		entry.Shades = !entry.Passed && AcceptsImpostorShade(entry.Match) && entry.Shaded != 0 &&
					   entry.Shaded + IMPOSTOR_SHADE_FRAMES >= Frame;
	}

	void ImpostorLedger::Abandon() {
		if (Entry *const entry = Making(); entry != nullptr) entry->State = Stage::Baking;
		MakingPlace = 0;
	}
}
