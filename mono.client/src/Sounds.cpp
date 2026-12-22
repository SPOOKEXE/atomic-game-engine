#include <engine/audio/Mp3.hpp>
#include <engine/audio/Wav.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/SoundLengths.hpp>
#include <engine/gui/PlayerGui.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Audio.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/portals/WormholeRider.hpp>
#include <engine/script/DataAudioObservationBridge.hpp>
#include <engine/script/DataSceneService.hpp>

#include <algorithm>
#include <client/Sounds.hpp>
#include <cmath>
#include <fstream>
#include <utility>

// The seam between a world's `Sound` rows and the mixer's graph.
//
// Two rules shape the whole file, and they are the two halves of one fact: the
// command queue is bounded and a full one drops rather than blocks, which is
// right, because the consumer has a deadline.
//
// **Post only what changed**, or a pass that reposted its whole state every
// frame would fill the queue with no-ops and start dropping the commands that
// were real.
//
// **And a drop is repaired, never recorded as landed.** Every `Post` here is
// checked and every last-posted value is written only after one returned true.
// Until v0.19 all fifteen call sites discarded the answer, so a full queue left
// a permanently silent voice, a fader stuck at the old level or a node nothing
// could ever remove - three different permanent faults from one transient
// condition. `audio/Commands.hpp` states the three classes and what each owes a
// refusal; this file is where they are all met.

namespace client {
	namespace {
		using engine::audio::Command;
		using engine::audio::CommandKind;
		using engine::audio::NodeKind;

		// How far ahead a start is scheduled.
		//
		// A tenth of a second, which is what `Client::BeginAudio` already uses:
		// far enough ahead that the command is applied at the deadline it names
		// rather than at the top of whichever block it lands in, and short
		// enough that nobody hears the wait. `audio/AGENTS.md` is explicit that
		// a deadline is the point and "play now" is the thing not to add.
		constexpr uint32_t START_DELAY_DIVISOR = 10;

		// Below this a `Volume` write is not worth a command.
		//
		// Not an optimisation: a float assigned from a script and read back is
		// not always bit-identical, so an exact compare would repost a gain
		// every frame for a sound nobody touched, forever.
		constexpr float GAIN_EPSILON = 1.0f / 4096.0f;

		// A start or seek found within this many seconds is played from where it
		// began. One found later, as on joining, continues from where the row is.
		constexpr double FRESH_SECONDS = 0.25;

		// A clip no longer than this that began and ended between two passes is
		// still played, or a slow frame would swallow a click.
		constexpr double BRIEF_SECONDS = 0.5;

		// Where a voice starts in its clip for a row that is playing now.
		double StartOf(const engine::scene::SoundPlayback &playback, double now) {
			const double run = now - playback.Position;
			const bool fresh = run >= 0.0 && run <= FRESH_SECONDS * static_cast<double>(playback.Speed);
			return fresh ? playback.Position : now;
		}

		double SeekFrame(const engine::audio::SampleBuffer &samples, double seconds) {
			const double frame = seconds * static_cast<double>(samples.Format().SampleRate);
			return std::clamp(frame, 0.0, static_cast<double>(samples.Frames()));
		}
	}

	std::optional<engine::audio::SampleBuffer> DecodeAudio(std::span<const std::byte> bytes) {
		// **On the bytes, not on the name.** A publisher's extension is what
		// somebody typed and the content is what arrived; the two disagree the
		// first time a file is renamed, and a decoder handed the wrong format
		// produces noise at full volume rather than nothing.
		if (engine::audio::IsWav(bytes)) {
			return engine::audio::DecodeWav(bytes);
		}
		if (engine::audio::IsMp3(bytes)) {
			return engine::audio::DecodeMp3(bytes);
		}
		return std::nullopt;
	}

	bool
	SoundCatalogue::Add(engine::core::Name name, std::shared_ptr<const engine::audio::SampleBuffer> samples) {
		if (!name.IsValid() || samples == nullptr || !Fits(samples->Data().size_bytes())) {
			return false;
		}
		engine::scene::RecordSoundLength(Seconds, name, samples->Seconds());
		ByName[name.Id()] = std::move(samples);
		return true;
	}

	bool SoundCatalogue::Fits(size_t bytes) const {
		size_t held = 0;
		for (const auto &[id, samples] : ByName)
			held += samples->Data().size_bytes();
		for (const auto &samples : Retired)
			held += samples->Data().size_bytes();
		return bytes <= MAXIMUM_SOUND_HELD_BYTES && held <= MAXIMUM_SOUND_HELD_BYTES - bytes;
	}

	bool SoundCatalogue::Remove(engine::core::Name name) {
		std::erase_if(Retired, [](const auto &samples) { return samples.use_count() == 1; });
		const auto found = ByName.find(name.Id());
		if (found == ByName.end()) return false;
		if (found->second.use_count() > 1) Retired.push_back(std::move(found->second));
		ByName.erase(found);
		return true;
	}

	std::shared_ptr<const engine::audio::SampleBuffer> SoundCatalogue::Find(engine::core::Name name) const {
		const auto found = ByName.find(name.Id());
		return found == ByName.end() ? nullptr : found->second;
	}

	void PackagedSounds::Index() {
		ENGINE_PROFILE_CAT("client.packaged audio index", engine::core::ProfileCategory::Assets);
		Pending.clear();
		const std::filesystem::path directory = engine::game::PackagedAudioDirectory();
		std::error_code error;
		std::vector<std::filesystem::path> files;
		for (std::filesystem::directory_iterator entries(directory, error), end; entries != end && !error;
			 entries.increment(error)) {
			if (!entries->is_regular_file(error) || entries->path().extension() != ".wav") continue;
			files.push_back(entries->path());
		}
		if (error) {
			ENGINE_WARN("audio: cannot list packaged sounds in {}", directory.string());
			return;
		}
		std::sort(files.begin(), files.end());
		for (const std::filesystem::path &path : files) {
			const engine::core::Name name("audio/" + path.filename().generic_string());
			Pending.emplace(name.Id(), path);
		}
	}

	void PackagedSounds::Load(
		engine::ecs::Store &store, SoundCatalogue &catalogue, const engine::audio::AudioFormat &format
	) {
		if (Pending.empty()) return;
		size_t registered = 0;
		store.Each<const engine::scene::Sound>([&](engine::ecs::Entity instance,
												   const engine::scene::Sound &) {
			const engine::scene::Sound sound = engine::scene::HeardSound(store, instance);
			const auto pending = Pending.find(sound.SoundId.Id());
			if (pending == Pending.end()) return;
			const std::filesystem::path path = std::move(pending->second);
			Pending.erase(pending);
			if (catalogue.Find(sound.SoundId)) return;
			ENGINE_PROFILE_CAT("client.packaged audio", engine::core::ProfileCategory::Assets);
			std::ifstream input(path, std::ios::binary | std::ios::ate);
			const std::streamoff size = input ? static_cast<std::streamoff>(input.tellg()) : 0;
			std::vector<std::byte> bytes(static_cast<size_t>(std::max<std::streamoff>(size, 0)));
			input.seekg(0);
			input.read(reinterpret_cast<char *>(bytes.data()), size);
			if (!input || bytes.empty()) {
				ENGINE_WARN("audio: cannot read packaged sound {}", path.string());
				return;
			}
			engine::core::Metrics::Count("client.audio.packaged.reads", 1.0);
			engine::core::Metrics::Count(
				"client.audio.packaged.read-bytes", static_cast<double>(bytes.size())
			);
			engine::core::Metrics::Count("client.audio.packaged.decodes", 1.0);
			const std::optional<engine::audio::SampleBuffer> samples = DecodeAudio(bytes);
			if (!samples) {
				ENGINE_WARN("audio: packaged sound {} is not audio this engine decodes", path.string());
				return;
			}
			auto ready = std::make_shared<const engine::audio::SampleBuffer>(samples->ConvertTo(format));
			engine::core::Metrics::Count(
				"client.audio.packaged.pcm-bytes", static_cast<double>(ready->Data().size_bytes())
			);
			if (catalogue.Add(sound.SoundId, std::move(ready))) ++registered;
		});
		if (registered != 0) ENGINE_INFO("audio: {} packaged sound(s) registered", registered);
	}

	const Voice *SoundStage::Find(engine::ecs::Entity instance) const {
		const auto found = Voices.find(instance.Id);
		return found == Voices.end() ? nullptr : &found->second;
	}

	// Position only: a listener's facing would need the camera's rotation, and panning
	// against a right vector nobody set would put a sound in the wrong ear rather than
	// in the middle. That is why `scene::ListenerMode` has two members where Roblox's
	// `Enum.ListenerType` has four.
	//
	// A named listener that was destroyed falls back to the camera rather than to the
	// origin, which would be a scene that goes quiet for no stated reason.
	engine::core::Vector3 ResolveListener(const engine::ecs::Store &store, engine::core::Vector3 camera) {
		const auto *audio = store.Resource<engine::scene::AudioState>();
		const auto *placed = audio == nullptr || audio->Mode != engine::scene::ListenerMode::ObjectPosition
								 ? nullptr
								 : store.Get<engine::scene::Transform>(audio->Listener);
		return placed == nullptr ? engine::scene::EarOf(store, camera) : placed->Frame.Position;
	}

	std::optional<engine::core::Vector3>
	SoundPlace(const engine::ecs::Store &store, engine::ecs::Entity parent) {
		if (store.Get<engine::scene::Attachment>(parent) != nullptr)
			return engine::scene::ResolveAttachment(store, parent).Position;
		const auto *placement = store.Get<engine::scene::Transform>(parent);
		static const engine::ecs::ClassId model = engine::ecs::Classes::Find(engine::core::Name("Model"));
		if (placement == nullptr || engine::ecs::Classes::IsA(store.ClassOf(parent), model))
			return std::nullopt;
		return placement->Frame.Position;
	}

	engine::core::Vector3
	DataFactoryListener(const engine::ecs::Store &store, engine::core::Vector3 fallback) {
		const auto *active = store.Resource<engine::scene::ActiveCamera>();
		const auto *camera =
			active == nullptr ? nullptr : store.Get<engine::scene::Transform>(active->Entity);
		return camera == nullptr ? fallback : camera->Frame.Position;
	}

	bool SoundStage::CollectObservationSources(
		const engine::ecs::Store &store,
		std::vector<AudioObservationSourceBinding> &sources,
		std::string &detail
	) {
		sources.clear();
		sources.reserve((Voices.size() + Closing.size() + Draining.size() + CompletedObservation.size()) * 3);
		auto identify = [&](Voice &voice, uint64_t entityId, bool live) {
			if (!live && voice.ObservationId.empty()) return true;
			if (live) {
				engine::ecs::AttributeValue attribute;
				const engine::ecs::Entity entity{entityId};
				if (!engine::ecs::GetAttribute(
						store, entity, engine::core::Name(engine::script::DATA_SCENE_ID_ATTRIBUTE), attribute
					) ||
					attribute.Type != engine::ecs::PropertyType::String ||
					!engine::script::IsDataAudioObservationText(
						attribute.String, engine::script::MAX_AUDIO_OBSERVATION_ID_BYTES
					)) {
					detail = "every active Sound needs an authored valid DataFactoryId";
					return false;
				}
				voice.ObservationId = attribute.String;
			}
			auto append = [&](engine::audio::NodeId node, std::string_view role) {
				if (!node.IsValid()) return true;
				const std::string id = voice.ObservationId + "/" +
									   std::to_string(voice.ObservationGeneration) + "/" + std::string(role);
				if (!engine::script::IsDataAudioObservationText(
						id, engine::script::MAX_AUDIO_OBSERVATION_ID_BYTES
					)) {
					detail = "DataFactoryId is too long to identify every audio node";
					return false;
				}
				sources.push_back({id, node});
				return true;
			};
			return append(voice.Player, "player") && append(voice.Fader, "fader") &&
				   append(voice.Placement, "emitter");
		};
		for (auto &[entityId, voice] : Voices) {
			if (!identify(voice, entityId, true)) {
				sources.clear();
				return false;
			}
		}
		for (Voice &voice : Closing) {
			if (!identify(voice, 0, false)) {
				sources.clear();
				return false;
			}
		}
		for (Voice &voice : Draining) {
			if (!identify(voice, 0, false)) {
				sources.clear();
				return false;
			}
		}
		for (Voice &voice : CompletedObservation) {
			if (!identify(voice, 0, false)) {
				sources.clear();
				return false;
			}
		}
		std::sort(sources.begin(), sources.end(), [](const auto &left, const auto &right) {
			return left.SourceId < right.SourceId;
		});
		for (size_t index = 1; index < sources.size(); ++index) {
			if (sources[index - 1].SourceId == sources[index].SourceId) {
				detail = "two active Sound rows have the same DataFactoryId";
				sources.clear();
				return false;
			}
		}
		detail.clear();
		return true;
	}

	void SoundStage::ConsumeObservationSources() {
		CompletedObservation.clear();
	}

	std::optional<Voice> SoundStage::Open(
		engine::audio::AudioMixer &mixer,
		const std::shared_ptr<const engine::audio::SampleBuffer> &samples,
		bool positional,
		double from
	) {
		auto &queue = mixer.Commands();

		// **Counted here so the reservation and the posts cannot disagree.**
		// Three nodes and three wires for a positional voice, two and two for
		// one under a service, plus the `SetSound` and the `Seek` either way. A number written
		// twice is a number that drifts, and the way it would fail is a burst
		// that half fits.
		const size_t nodes = positional ? 3 : 2;
		const size_t wires = positional ? 3 : 2;
		const size_t burst = nodes + wires + 2;
		if (queue.Free() < burst) {
			RefusedCommands += burst;
			return std::nullopt;
		}

		Voice voice;
		voice.Player = queue.Allocate();
		voice.Fader = queue.Allocate();
		if (positional) {
			voice.Placement = queue.Allocate();
		}

		// **Unchecked from here, and that is the reservation doing its job.**
		// One producer is the whole contract of `CommandQueue`, so nothing else
		// can take the room that was there a line ago and the consumer only ever
		// frees more. Checking each post again would be code no test could
		// reach.
		Command command;
		command.Kind = CommandKind::AddNode;
		command.Target = voice.Player;
		command.Node = NodeKind::Player;
		(void)queue.Post(command);

		command.Target = voice.Fader;
		command.Node = NodeKind::Fader;
		(void)queue.Post(command);

		if (positional) {
			command.Target = voice.Placement;
			command.Node = NodeKind::Emitter;
			(void)queue.Post(command);
		}

		// Player into fader, fader into the emitter when there is one, and
		// whichever is last into the output. **The emitter is after the fader
		// rather than before it** so that `Volume` means what a script thinks
		// it means: a level authored on the sound, then distance applied to it.
		// The other order would make a distant sound's volume slider do almost
		// nothing.
		command = {};
		command.Kind = CommandKind::Connect;
		command.Target = voice.Player;
		command.Second = voice.Fader;
		(void)queue.Post(command);

		if (positional) {
			command.Target = voice.Fader;
			command.Second = voice.Placement;
			(void)queue.Post(command);

			command.Target = voice.Placement;
			command.Second = mixer.Graph().Output();
			(void)queue.Post(command);
		} else {
			command.Target = voice.Fader;
			command.Second = mixer.Graph().Output();
			(void)queue.Post(command);
		}

		command = {};
		command.Kind = CommandKind::SetSound;
		command.Target = voice.Player;
		command.Sound = samples;
		(void)queue.Post(command);

		command = {};
		command.Kind = CommandKind::Seek;
		command.Target = voice.Player;
		command.CursorFrames = SeekFrame(*samples, from);
		(void)queue.Post(command);

		return voice;
	}

	bool SoundStage::Close(engine::audio::AudioMixer &mixer, const Voice &voice) {
		auto &queue = mixer.Commands();

		size_t burst = 1;
		for (const engine::audio::NodeId node : {voice.Player, voice.Fader, voice.Placement}) {
			burst += node.IsValid() ? 1 : 0;
		}

		// **Reserved for the same reason `Open` is, arriving at a worse
		// failure.** A half-posted teardown removes the fader and leaves the
		// player, and the entity that named them has already gone - so nothing
		// is left that could finish the job. The caller holds the voice instead
		// and this runs again next pass.
		if (queue.Free() < burst) {
			RefusedCommands += burst;
			return false;
		}

		// Stopped before it is removed. `RemoveNode` takes its wires with it,
		// so the order is not load-bearing for correctness - but a player that
		// is removed mid-block while still marked playing is a state the graph
		// briefly holds and nothing needs it to.
		Command command;
		command.Kind = CommandKind::Stop;
		command.Target = voice.Player;
		(void)queue.Post(command);

		command = {};
		command.Kind = CommandKind::RemoveNode;
		for (const engine::audio::NodeId node : {voice.Player, voice.Fader, voice.Placement}) {
			if (node.IsValid()) {
				command.Target = node;
				(void)queue.Post(command);
			}
		}
		if (!voice.ObservationId.empty()) {
			const auto retained = std::find_if(
				CompletedObservation.begin(), CompletedObservation.end(), [&](const Voice &candidate) {
					return candidate.Player == voice.Player;
				}
			);
			if (retained == CompletedObservation.end()) CompletedObservation.push_back(voice);
		}

		return true;
	}

	void SoundStage::RetireClosed(engine::audio::AudioMixer &mixer) {
		size_t kept = 0;
		for (Voice &voice : Closing) {
			if (!Close(mixer, voice)) {
				Closing[kept++] = voice;
			}
		}
		Closing.resize(kept);
	}

	void SoundStage::Release(engine::audio::AudioMixer &mixer, const Voice &voice, bool ended) {
		if (ended && voice.EndsAt > mixer.Clock()) {
			Draining.push_back(voice);
		} else if (!Close(mixer, voice)) {
			Closing.push_back(voice);
		}
	}

	void SoundStage::Clear(engine::audio::AudioMixer &mixer) {
		RetireClosed(mixer);
		for (const auto &[entity, voice] : Voices) {
			if (!Close(mixer, voice)) {
				Closing.push_back(voice);
			}
		}
		Voices.clear();
		for (const Voice &voice : Draining) {
			if (!Close(mixer, voice)) Closing.push_back(voice);
		}
		Draining.clear();

		// **Said out loud, because nothing after this will try again.** `Clear`
		// is what a world teardown calls, so a teardown that did not fit is
		// nodes left in a mixer with the last thing that knew their ids about to
		// be destroyed. Every other refusal in this file repairs itself; this
		// one cannot.
		if (!Closing.empty()) {
			ENGINE_WARN(
				"audio: {} voice(s) could not be torn down - the command queue was full at teardown, so "
				"their nodes stay in the mixer",
				Closing.size()
			);
		}
	}

	void SoundStage::Follow(
		const engine::ecs::Store &store,
		engine::audio::AudioMixer &mixer,
		engine::ecs::Entity instance,
		const engine::scene::Sound &sound,
		float master,
		Voice &voice
	) {
		auto &queue = mixer.Commands();
		Command command;

		// **The world's master gain and the groups multiply the sound's own**, which is
		// what makes `SoundService.Volume` mean "turn this place down"
		// rather than "replace what every sound was authored at". `Level` is
		// the product because it is what was last *posted*, and the
		// change-detection this file is built around compares against that.
		const float level = sound.Volume * engine::scene::SoundGroupVolume(store, sound.Group) * master;
		if (std::abs(voice.Level - level) > GAIN_EPSILON) {
			command = {};
			command.Kind = CommandKind::SetGain;
			command.Target = voice.Fader;
			command.Value = level;

			// **Recorded only if it landed.** This is the coalescable class
			// and the whole of what makes it coalesce: a refusal leaves
			// `Level` where it was, the compare above is still true next
			// pass, and the gain is posted again. Assigning first - which
			// this file did until v0.19 - turns one dropped command into a
			// fader stuck at the old level for the life of the world.
			if (queue.Post(command)) {
				voice.Level = level;
			} else {
				RefusedCommands++;
			}
		}

		// Pan has the same retry rule as gain. A full command queue must not
		// leave a moving ambient layer permanently in its old stereo position.
		if (std::abs(voice.Pan - sound.Pan) > GAIN_EPSILON) {
			command = {};
			command.Kind = CommandKind::SetPan;
			command.Target = voice.Fader;
			command.Value = sound.Pan;
			if (queue.Post(command)) {
				voice.Pan = sound.Pan;
			} else {
				RefusedCommands++;
			}
		}

		const float rate = engine::scene::HeardPlayback(store, instance).Speed;
		if (voice.Rate != rate) {
			command = {};
			command.Kind = CommandKind::SetRate;
			command.Target = voice.Player;
			command.Value = rate;
			if (queue.Post(command)) {
				voice.Rate = rate;
			} else {
				RefusedCommands++;
			}
		}

		if (!voice.LoopsPosted || voice.Loops != sound.Looped) {
			command = {};
			command.Kind = CommandKind::SetLooping;
			command.Target = voice.Player;
			command.Flag = sound.Looped;
			if (queue.Post(command)) {
				voice.Loops = sound.Looped;
				voice.LoopsPosted = true;
			} else {
				RefusedCommands++;
			}
		}

		// The parent a positional voice was built for, which still has a place.
		const auto place = SoundPlace(store, store.ParentOf(instance));
		if (voice.Placement.IsValid() && place) {
			engine::audio::EmitterPlacement where;
			where.X = place->X;
			where.Y = place->Y;
			where.Z = place->Z;
			where.FalloffStart = sound.RollOffMinDistance;
			where.FalloffEnd = sound.RollOffMaxDistance;

			// Posted every frame for a moving emitter and skipped for a
			// still one. A part that has not moved is the common case in
			// a level full of ambience, and a command per still emitter
			// per frame is what fills the queue.
			const engine::audio::EmitterPlacement &last = voice.Where;
			const bool moved = where.X != last.X || where.Y != last.Y || where.Z != last.Z ||
							   where.FalloffStart != last.FalloffStart || where.FalloffEnd != last.FalloffEnd;
			if (!voice.WherePosted || moved) {
				command = {};
				command.Kind = CommandKind::SetPlacement;
				command.Target = voice.Placement;
				command.Placement = where;
				if (queue.Post(command)) {
					voice.Where = where;
					voice.WherePosted = true;
				} else {
					RefusedCommands++;
				}
			}
		}
	}

	void SoundStage::Sync(
		engine::ecs::Store &store,
		engine::audio::AudioMixer &mixer,
		const SoundCatalogue &catalogue,
		const engine::core::Vector3 &listener,
		uint32_t sampleRate
	) {
		ENGINE_PROFILE_CAT("client::SoundStage::Sync", engine::core::ProfileCategory::Audio);

		Seen.clear();
		auto &queue = mixer.Commands();
		const uint64_t startAt = mixer.Clock() + (sampleRate / START_DELAY_DIVISOR);
		const uint64_t refusedBefore = RefusedCommands;

		// **Before anything new is opened.** A teardown is the one refusal
		// nothing else remembers, so it gets the room first; opening a voice
		// ahead of it would keep the graph full of nodes whose rows have gone.
		RetireClosed(mixer);
		std::erase_if(Draining, [&](const Voice &voice) {
			return mixer.Clock() >= voice.EndsAt && Close(mixer, voice);
		});

		// What the world decided about itself, or the defaults for a world that
		// has never been told. **Read once per pass, not once per row**, because a
		// resource lookup per sound in a level full of ambience is a hash probe
		// for a number that cannot have changed inside the walk.
		const engine::scene::AudioState *audio = store.Resource<engine::scene::AudioState>();

		// Negative gain is a phase inversion rather than a quieter sound, and a
		// script that wrote one meant silence. Clamped here rather than in the
		// property setter so the resource keeps what was written and only what is
		// *posted* is bounded - the same split `Sound::Volume` is on, where above
		// 1 is legal and the output stage clips it once.
		const float master = audio == nullptr ? 1.0f : std::max(audio->MasterVolume, 0.0f);

		// Read before the rows below give their voices up.
		Brief.clear();
		if (!Events) Events = engine::scene::FirstSoundEvent(store);
		for (const engine::scene::SoundEvent &event : engine::scene::TakeSoundEvents(store, *Events)) {
			if (event.Kind == engine::scene::SoundEventKind::Ended && store.Alive(event.Instance) &&
				!Voices.contains(event.Instance.Id) &&
				std::find(Brief.begin(), Brief.end(), event.Instance) == Brief.end())
				Brief.push_back(event.Instance);
		}

		store.Each<const engine::scene::Sound>([&](engine::ecs::Entity instance,
												   const engine::scene::Sound &) {
			Seen.push_back(instance.Id);
			const engine::scene::Sound sound = engine::scene::HeardSound(store, instance);

			const auto samples = catalogue.Find(sound.SoundId);
			const auto existing = Voices.find(instance.Id);

			const bool playing = engine::scene::SoundPlaying(store, instance);

			// A sound that should not be sounding, or one whose asset has
			// not arrived yet. The second is the ordinary state while
			// content streams, not an error - and it is why a script may
			// set `Playing` before anything has been delivered and still
			// have it start when it does.
			//
			// The server's half of a `PlayerGui` is never heard: the player's own
			// copy of the same sound is.
			if (!playing || samples == nullptr || engine::gui::IsPlayerGuiSource(store, instance)) {
				if (existing != Voices.end()) {
					const engine::scene::SoundPlayback last = engine::scene::HeardPlayback(store, instance);
					// `Playing` in the row of a sound that is not playing here means
					// the clip ran out ahead of the server.
					const bool ended =
						!playing && (last.Playing || last.Action == engine::scene::SoundAction::End);
					Release(mixer, existing->second, ended);
					Voices.erase(existing);
				}
				return;
			}

			// **Where it is heard from is its parent's**, which is the whole
			// of the positional rule and is read here rather than stored.
			const bool positional = SoundPlace(store, store.ParentOf(instance)).has_value();

			if (existing != Voices.end() && (existing->second.Sound != sound.SoundId ||
											 existing->second.Placement.IsValid() != positional)) {
				// A different asset, or reparented between a service and a
				// part. Rebuilt rather than repointed in both cases: `SetSound`
				// rewinds and a caller who changed the name meant a different
				// sound rather than a seek, and a chain of a different shape is
				// a different chain.
				if (!Close(mixer, existing->second)) {
					Closing.push_back(existing->second);
				}
				Voices.erase(existing);
			}

			const engine::scene::SoundPlayback playback = engine::scene::HeardPlayback(store, instance);
			const uint64_t jump = engine::scene::SoundJump(store, instance);
			const double now = engine::scene::SoundPosition(store, instance);
			const double from = StartOf(playback, now);
			auto voice = Voices.find(instance.Id);
			if (voice == Voices.end()) {
				// **Nothing is recorded when there was no room.** The row keeps
				// no voice, so the next pass reaches exactly this branch again
				// and builds it - which is the whole repair. Recording a
				// half-built one instead is a voice that is silent for ever and
				// looks perfectly healthy from every side.
				std::optional<Voice> made = Open(mixer, samples, positional, from);
				if (!made.has_value()) {
					return;
				}
				made->Sound = sound.SoundId;
				made->Jump = jump;
				made->Behind = now - from +
							   static_cast<double>(playback.Speed) / static_cast<double>(START_DELAY_DIVISOR);
				made->ObservationGeneration = NextObservationGeneration++;
				voice = Voices.emplace(instance.Id, *made).first;
			} else if (voice->second.Jump != jump) {
				// Played again or sought. The player may have run out already, so it
				// is started as well, and a refusal leaves `Jump` for the next pass.
				if (queue.Free() < 2) {
					RefusedCommands += 2;
				} else {
					Command seek;
					seek.Kind = CommandKind::Seek;
					seek.Target = voice->second.Player;
					seek.CursorFrames = SeekFrame(*samples, from);
					(void)queue.Post(seek);
					seek = {};
					seek.Kind = CommandKind::Play;
					seek.Target = voice->second.Player;
					(void)queue.Post(seek);
					voice->second.Jump = jump;
					voice->second.Behind = now - from;
					voice->second.Started = true;
				}
			}

			Follow(store, mixer, instance, sound, master, voice->second);

			if (!voice->second.Started) {
				// **Scheduled against the sample clock**, which is the
				// whole reason `Command` carries a deadline: a start
				// applied at the top of whichever block it lands in
				// quantises to the block, and a run of them is audibly
				// uneven. `audio/AGENTS.md` names this as the one place
				// "close enough to the frame" is wrong.
				//
				// **Against this pass's deadline, so a retry is not late by
				// however long it waited.** `startAt` is a tenth of a second
				// ahead of *now*, and a refused `Play` reposted next frame
				// against the frame before's deadline would be applied at the
				// top of the next block, which is exactly the quantisation the
				// deadline exists to avoid.
				Command command;
				command.Kind = CommandKind::Play;
				command.Target = voice->second.Player;
				command.AtSample = startAt;
				if (queue.Post(command)) {
					voice->second.Started = true;
				} else {
					RefusedCommands++;
				}
			}

			const double left = samples->Seconds() - now + voice->second.Behind;
			voice->second.EndsAt =
				sound.Looped || !(playback.Speed > 0.0f)
					? 0
					: mixer.Clock() + static_cast<uint64_t>(
										  std::max(0.0, left) / static_cast<double>(playback.Speed) *
										  static_cast<double>(sampleRate)
									  );
		});

		for (const engine::ecs::Entity instance : Brief) {
			const engine::scene::Sound sound = engine::scene::HeardSound(store, instance);
			const auto samples = catalogue.Find(sound.SoundId);
			if (samples == nullptr || samples->Seconds() > BRIEF_SECONDS ||
				engine::scene::SoundPlaying(store, instance) ||
				engine::gui::IsPlayerGuiSource(store, instance))
				continue;
			const engine::scene::SoundPlayback playback = engine::scene::HeardPlayback(store, instance);
			if (!(playback.Speed > 0.0f)) continue;
			const bool positional = SoundPlace(store, store.ParentOf(instance)).has_value();
			std::optional<Voice> made = Open(mixer, samples, positional, playback.Start);
			if (!made) continue;
			made->Sound = sound.SoundId;
			made->ObservationGeneration = NextObservationGeneration++;
			Follow(store, mixer, instance, sound, master, *made);
			Command command;
			command.Kind = CommandKind::Play;
			command.Target = made->Player;
			command.AtSample = startAt;
			if (!queue.Post(command)) RefusedCommands++;
			made->EndsAt = startAt + static_cast<uint64_t>(
										 (samples->Seconds() - playback.Start) /
										 static_cast<double>(playback.Speed) * static_cast<double>(sampleRate)
									 );
			Draining.push_back(*made);
		}

		// **Posted when it moves, not every pass.** `SetListener` is the same
		// coalescable kind as a gain and was the one command here with no
		// last-posted value beside it, so a still listener spent a queue slot
		// per world per frame saying where it already was.
		if (!EarPosted || listener.X != Ear.X || listener.Y != Ear.Y || listener.Z != Ear.Z) {
			Command listen;
			listen.Kind = CommandKind::SetListener;
			listen.Pose.X = listener.X;
			listen.Pose.Y = listener.Y;
			listen.Pose.Z = listener.Z;
			if (queue.Post(listen)) {
				Ear = listen.Pose;
				EarPosted = true;
			} else {
				RefusedCommands++;
			}
		}

		// Anything that had a voice and is no longer a row. A `Sound` that was
		// destroyed leaves nodes behind otherwise, and a mixer accumulates
		// players walking buffers nothing references.
		std::sort(Seen.begin(), Seen.end());
		for (auto entry = Voices.begin(); entry != Voices.end();) {
			if (std::binary_search(Seen.begin(), Seen.end(), entry->first)) {
				++entry;
				continue;
			}
			// A sound destroyed as it ended, which is what most scripts do with one,
			// is still let out to its end.
			const Voice &gone = entry->second;
			const double behind = gone.Rate > 0.0f ? gone.Behind / static_cast<double>(gone.Rate) : 0.0;
			const auto tail = static_cast<uint64_t>(
				(std::max(0.0, behind) + 1.0 / START_DELAY_DIVISOR) * static_cast<double>(sampleRate)
			);
			Release(mixer, gone, gone.EndsAt <= mixer.Clock() + tail);
			entry = Voices.erase(entry);
		}

		// **Rate limited, because this is a per-frame failure.** A queue that is
		// full is full for as long as the scene is doing whatever filled it, so
		// a line per pass would be sixty a second and the first one - the only
		// one that says when it started - would be gone from the terminal. The
		// counts are cumulative for the same reason: what an operator needs is
		// the trend, not this frame's number.
		if (RefusedCommands != refusedBefore) {
			ENGINE_WARN_EVERY(
				5.0,
				"audio: the mixer command queue is full - {} command(s) refused for this world's sounds so "
				"far, {} teardown(s) still waiting. Voices repair themselves; a reading that keeps climbing "
				"means the queue is too small for what this scene does.",
				RefusedCommands,
				Closing.size()
			);
		}
		engine::core::FrameGraph::Report(
			"audio mix (device thread)", engine::core::ProfileCategory::Audio, mixer.TakeMixMilliseconds()
		);
		engine::core::FrameGraph::Count(
			"voices", engine::core::ProfileCategory::Audio, static_cast<double>(Voices.size())
		);
	}
}
