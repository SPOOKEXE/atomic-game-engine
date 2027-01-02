#pragma once

// arch-waiver public-header: forward renderer API. Asset hosts retain this
// complete texture residency contract.

// Renderer textures are named device resources with one shared sampler.
// Uploaded mip chains and flipbook metadata belong to each entry.
//
// @tier L12 · client

#include <engine/assets/Texture.hpp>
#include <engine/core/ChannelLayout.hpp>
#include <engine/core/Name.hpp>
#include <engine/render/resources/Flipbook.hpp>

#include <glm/vec4.hpp>

#include <atomic>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

struct SDL_GPUDevice;
struct SDL_GPUSampler;
struct SDL_GPUTexture;

namespace engine::render {
	struct ChannelStorage;

	// Device bytes an image takes once added, its smaller levels included. Reads the pixels,
	// because an image whose channels repeat is stored with fewer of them.
	// @param image The decoded image.
	// @return The resident bytes, or zero for an unknown format.
	size_t TextureResidentBytes(const assets::TextureData &image);

	// One named image in a texture-table transaction. The caller owns Image
	// through the synchronous AddBatch call.
	struct TextureBatchImage {
		// Stable name used to register and look up the image.
		core::Name Name;
		// Borrowed decoded pixels, valid through the synchronous batch call.
		const assets::TextureData *Image = nullptr;
	};

	// Which of the three textures a drawable naming one should sample.
	//
	// @since v0.13
	enum class TextureChoice : uint8_t {
		// The one it named. It is here.
		Named,

		// The default material - white plastic. What a drawable that named
		// nothing gets, and **what one whose sheet is still on its way gets
		// too**.
		Default,

		// The purple checkerboard. Nothing is coming for this name.
		Missing,
	};

	// The three-way choice, as a rule a suite can state.
	//
	// **A free function rather than three lines inside the draw loop**, because
	// the rule is the whole of `D00107` and it is the one part of that entry a
	// test can reach - the loop around it needs a device, a frame and content in
	// flight. A rule nothing can assert is a rule that drifts back.
	//
	// **The middle case is what the entry was about.** A texture still streaming
	// and one that will never arrive used to be the same answer, so an imported
	// model wore the marker for the frames its sheets took to land - a purple
	// shimmer across a scene load, indistinguishable from a misspelling. Now the
	// marker means *nothing is coming*, which is the only meaning that is
	// useful, and a sheet in flight looks like an untextured part until it lands.
	//
	// **No timer, deliberately.** A grace period - "draw the default for the
	// first N frames after a name is asked for" - hides a genuinely missing
	// texture for exactly as long as it hides a streaming one, and with a byte
	// budget in the path there is no N right for both a small scene and a large
	// one.
	//
	// @param found    Whether the table holds it.
	// @param named    Whether the drawable named a texture at all.
	// @param expected Whether content is on its way under that name.
	// @return Which texture to sample.
	// @since v0.13
	constexpr TextureChoice ChooseTexture(bool found, bool named, bool expected) {
		if (found) {
			return TextureChoice::Named;
		}
		if (!named || expected) {
			return TextureChoice::Default;
		}
		return TextureChoice::Missing;
	}

	// How far a banded upload got.
	enum class TextureBandStatus : uint8_t {
		Refused,
		// More rows remain; call again.
		Partial,
		Added,
	};

	// The outcome of copying a render-owned decoded base level for export.
	enum class TextureCopyStatus : uint8_t {
		Copied,
		Missing,
		OverLimit,
		Unsupported,
		Invalid,
	};

	// The textures a renderer can sample.
	// Names are scoped by an optional content owner. An empty owner is the shared
	// namespace; scoped lookups never fall back to another owner or shared content.
	//
	// @client
	// @since v0.9
	class TextureTable {
		struct Entry;

	  public:
		// How much device memory the table will hold, in bytes.
		//
		// Bounds device memory reachable from content. Sized for an Ultra skin
		// body: an 8192 face tile and six 4096 tiles for each of four RGBA8 maps
		// (2.5 GiB), its detail sources and the rasters its bake is reading.
		static constexpr size_t MAXIMUM_BYTES = size_t(6144) * 1024u * 1024u;

		// A source copy exists only for exact owner-scoped export. The individual
		// and aggregate limits keep decoded CPU pixels from becoming a second,
		// unbounded residency cache beside device memory.
		static constexpr size_t MAXIMUM_COPY_BYTES = 16u * 1024u * 1024u;
		// Total budget for retained owner-scoped source copies, in bytes.
		static constexpr size_t MAXIMUM_RETAINED_COPY_BYTES = 256u * 1024u * 1024u;

		TextureTable() = default;
		~TextureTable();

		TextureTable(const TextureTable &) = delete;
		TextureTable &operator=(const TextureTable &) = delete;

		// Takes the device, creates the shared sampler and uploads the default.
		// Source copies are retained only when the host requests export support.
		//
		// @param device The GPU device. Kept, not owned.
		// @param retainSources Keep decoded source copies for export support.
		// @param maximumBytes Capacity for content textures. Zero uses
		//                     `MAXIMUM_BYTES`.
		// @return `false` when the sampler or the default could not be created.
		bool
		Initialise(SDL_GPUDevice *device, bool retainSources = false, size_t maximumBytes = MAXIMUM_BYTES);

		// Releases every texture and the sampler.
		void Shutdown();

		// View-driven mip residency (R06). With a nonzero `budget`, a texture
		// whose mip chain is larger than `baseSide` keeps the chain on the CPU and
		// is resident only from its first level at or under `baseSide`. Views ask
		// for finer levels with `RequestDetail`. `UpdateStreaming` (once per
		// frame) uploads them in priority order, at most `uploadPerFrame` bytes a
		// frame, a large level in bands over several. What the device holds,
		// textures on their way in and out included, stays inside `budget`: finer
		// detail than anybody asks for goes first, then the least wanted. Textures
		// that do not stream and the tails, from an eighth of `baseSide` down, are
		// always held, so they alone can pass it. A
		// texture nobody asks for falls back to its base level. Levels blend in
		// and out through `SamplerFor`. Zero turns it off for textures added
		// afterwards. The built-in sheets stream too, although they are here before
		// any budget is.
		void SetStreaming(size_t budget, size_t uploadPerFrame, uint32_t baseSide);

		// The `uploadPerFrame` bytes while streaming is on, or zero for no limit.
		// `EditableImageUploader` paces whole-image uploads by it as well.
		size_t UploadPerFrame() const {
			return StreamBudget > 0 ? StreamUploadPerFrame : 0;
		}
		// Whether any texture may ask for detail.
		bool Streaming() const {
			return StreamBudget > 0;
		}

		// A texture that streams, good until the table next changes. Empty for one that is
		// absent or stays whole.
		class StreamHandle {
		  public:
			explicit operator bool() const {
				return Held != nullptr;
			}
			// One order for all handles, so asks for one texture can be brought together.
			auto operator<=>(const StreamHandle &) const = default;

		  private:
			friend class TextureTable;
			Entry *Held = nullptr;
		};
		StreamHandle StreamOf(const core::Name &name, core::Name owner);

		// Asks for the detail a view needs this frame, at `priority` (higher
		// first): `texelsPerPixel` is how much of the texture, in texture
		// coordinates, one pixel covers where it draws nearest. `soon` is the same for
		// where the view is heading: it is brought in when there is room to spare. The
		// finest requests and highest priority win.
		void RequestDetail(StreamHandle texture, float texelsPerPixel, float priority, float soon = 1e30f);

		// Holds `level` for `frames` frames ahead of need, as before a teleport.
		void Prewarm(const core::Name &name, core::Name owner, uint32_t level, uint32_t frames);

		// Moves resident levels towards what was asked for. Once per frame.
		void UpdateStreaming();

		// Where one texture's streaming stands: the level asked for and the level
		// resident, out of Levels.
		struct StreamState {
			bool Streamed = false;
			// The finest level asked for lately, or the level count when none.
			uint32_t Requested = 0;
			uint32_t Resident = 0;
			uint32_t Base = 0;
			uint32_t Levels = 0;
			// Levels still being blended in, or out before they go.
			float Fade = 0;
		};
		StreamState StreamingState(const core::Name &name, core::Name owner = {}) const;

		// The whole table's streaming at a glance.
		struct StreamTotals {
			size_t Budget = 0;
			// Device bytes now, and the most since `SetStreaming`, textures on their
			// way in and out included.
			size_t Held = 0;
			size_t Peak = 0;
			size_t UploadedLastFrame = 0;
			// Streamed textures, those asked for lately, and those still coarser than asked.
			uint32_t Textures = 0;
			uint32_t Asked = 0;
			uint32_t Waiting = 0;
		};
		StreamTotals StreamingTotals() const;

		// The sampler a material reads `texture` through: `Sampler`, or one that
		// holds back levels which are still blending in.
		//
		// A negative `bias` reads finer levels, in steps of a quarter down to minus
		// two. It suits a scene drawn small and built back up over many frames,
		// which would otherwise keep the small picture's blur.
		//
		// It reads up to `Anisotropy` places along a surface seen at a low angle, which
		// `Sampler` does not. Safe from several recording threads.
		SDL_GPUSampler *SamplerFor(const SDL_GPUTexture *texture, float bias = 0);

		// What a material starts with, and the most every device can do.
		static constexpr uint32_t DEFAULT_ANISOTROPY = 4, MAXIMUM_ANISOTROPY = 16;

		// Sets how many places along a surface seen at a low angle a material reads.
		// More keeps ground and roads sharp further out and costs GPU time; one is
		// plain filtering. Held to `MAXIMUM_ANISOTROPY`. Call it between frames.
		void SetAnisotropy(uint32_t places);
		uint32_t Anisotropy() const {
			return MaterialAnisotropy;
		}

		// Device bytes of every content texture, streamed or not.
		size_t ResidentBytes() const {
			return UploadedBytes;
		}

		// Uploads a texture under a name, replacing one already there.
		//
		// Uploads immediately because textures are independent resources. An
		// eight-bit image whose channels repeat, such as a grey map or a white
		// shape cut out by its alpha, is stored with one or two components and
		// samples exactly as before.
		//
		// @param name  The name a `SurfaceAppearance` or a submesh will ask
		//              for.
		// @param image The pixels. An invalid one is refused.
		// @param owner The exact content namespace, or empty for shared content.
		// @return `false` for an invalid image, a full table or a failed
		//         upload.
		bool Add(const core::Name &name, const assets::TextureData &image, core::Name owner = {});

		// Uploads a single-level texture from pixels the caller keeps, as `Add`
		// does, without first copying them into a `TextureData`. The editable
		// image path uses it: a 4096-square image is 64 MiB a copy. The pixels
		// may change again soon, so they are stored as `shape` says without
		// looking for repeated channels. The device makes the smaller levels, so
		// the picture is steady from afar, and they count against the capacity.
		//
		// @param shape  Width, height and format, with empty `Pixels` and `Mips`
		//               and no flipbook. Anything else is refused.
		// @param pixels The base level, laid out as `TextureData::Pixels`.
		// @return As `Add`.
		bool AddBorrowed(
			const core::Name &name,
			const assets::TextureData &shape,
			std::span<const std::byte> pixels,
			core::Name owner = {}
		);

		// Puts new pixels into a texture that changes many times a second, such as
		// a playing video.
		//
		// The device texture and its handle stay when the size and format do, so
		// nothing is created or released for each picture. Anything else, the
		// first picture included, goes through `AddBorrowed`.
		//
		// @param shape  As `AddBorrowed`.
		// @param pixels As `AddBorrowed`.
		// @return As `Add`. A refusal keeps the previous picture.
		bool Refill(
			const core::Name &name,
			const assets::TextureData &shape,
			std::span<const std::byte> pixels,
			core::Name owner = {}
		);

		// Uploads the next rows of a new single-level texture, at most `bandBytes` of
		// them, and publishes it with the last. One upload is in progress at a time:
		// naming another texture abandons it. Keeps no source copy. `layout` is what
		// the caller knows about repeated channels; the pixels are not searched.
		TextureBandStatus AddBand(
			const core::Name &name,
			const assets::TextureData &image,
			size_t bandBytes,
			core::Name owner = {},
			const core::ChannelLayout &layout = {}
		);

		// Replaces up to six names together. A refusal leaves every old entry
		// available; no draw can observe only some of a new skybox generation.
		bool AddBatch(std::span<const TextureBatchImage> images, core::Name owner = {});

		// Takes ownership of a texture somebody else created.
		//
		// **The one way into this table that does not start from pixels on the
		// host**, and it exists for a picture the GPU already drew: a rendered
		// thumbnail is a scene target, and reading it back to the CPU only to
		// upload it again would be a round trip across the bus for bytes that
		// never needed to leave the device.
		//
		// **Ownership transfers, which is the whole contract.** The table
		// releases it on `Drop`, on replacement and on `Shutdown`, exactly as it
		// does for one it uploaded - so a caller that also released it would be
		// a double free, and one that kept using the handle after a `Drop` would
		// be reading freed device memory. Hand it over and forget it.
		//
		// @param name    The name to publish it under.
		// @param texture The texture. Null is refused.
		// @param width   Its width in pixels, for `SizeOf`.
		// @param height  Its height.
		// @param bytes   What it cost in device memory, counted against
		//                `MAXIMUM_BYTES` like any upload. A caller that guessed
		//                low would let the ceiling be walked past.
		// @param owner   The exact content namespace, or empty for shared content.
		// @param format  Sampling interpretation of the adopted native texture.
		// @return `false` for an invalid name, a null texture or a full table -
		//         and on `false` the caller still owns it.
		// @since v0.10
		bool Adopt(
			const core::Name &name,
			SDL_GPUTexture *texture,
			uint32_t width,
			uint32_t height,
			size_t bytes,
			core::Name owner = {},
			assets::TextureFormat format = assets::TextureFormat::RGBA8_LINEAR
		);

		// Replaces one owned texture without releasing the prior handle. The caller
		// must retire that handle only after the frame which sampled it completes.
		// `format` records the logical pixel format even when the GPU upload uses
		// a wider supported representation.
		bool ReplaceAdopt(
			const core::Name &name,
			SDL_GPUTexture *texture,
			uint32_t width,
			uint32_t height,
			size_t bytes,
			core::Name owner,
			SDL_GPUTexture *&retired,
			assets::TextureFormat format = assets::TextureFormat::RGBA8_LINEAR
		);

		// The texture for a name, or null when it is not registered.
		//
		// **Stays honest about absence**, which is what makes it usable for the
		// two callers that need to tell "not registered" from "registered as
		// something": a thumbnail that has not been built and a particle run
		// whose sheet has not streamed both want null. A caller that wants a
		// picture instead of an answer asks `Default()` for one.
		//
		// @param name The name.
		// @param owner The exact content namespace, or empty for shared content.
		// @return The texture, or null.
		//
		// `Find` brings a streamed texture in whole, whatever else asks for it:
		// an interface, a particle or a decal cannot say how large it draws.
		// `FindWorn` is for a surface of a view, which has asked through
		// `RequestDetail`; only one that no view asked for is brought in whole.
		// `Peek` asks for nothing, for a reader that wants what is there.
		//@{
		SDL_GPUTexture *Find(const core::Name &name, core::Name owner = {}) const;
		SDL_GPUTexture *FindWorn(const core::Name &name, core::Name owner = {}) const;
		SDL_GPUTexture *Peek(const core::Name &name, core::Name owner = {}) const;
		//@}

		// `Find` for a host that keeps the handle, which `TakeWatchedReads` does not tell of.
		SDL_GPUTexture *FindForHost(const core::Name &name, core::Name owner = {}) const;

		// Notes that a texture is looked up to be drawn, so that who records a view learns
		// which of those it shows. Ends with the texture.
		//
		// @param mark What `TakeWatchedReads` gives for it, one bit.
		//@{
		void WatchReads(const core::Name &name, core::Name owner, uint64_t mark);
		uint64_t TakeWatchedReads();
		//@}

		// What to sample when a drawable names no texture, or names one that is
		// not here.
		//
		// **A real texture and not the one white texel.** `render/AGENTS.md` and
		// `DefaultTexture.hpp` carry the argument: a fallback binding exists so a
		// sampler is not reading uninitialised memory, and a *default material*
		// is what an author sees on a part they have not textured. Conflating the
		// two is why every untextured part in the engine was flat white.
		//
		// **Held apart from the map rather than under a reserved name**, so no
		// `Add` can replace it and no `Drop` can release it. A name would have to
		// be one content could never spell, and a rule like that is only as good
		// as the next person who reads it.
		//
		// @return The default texture. Null only before `Initialise`.
		// @since v0.10
		SDL_GPUTexture *Default() const {
			return DefaultHandle;
		}

		// What to sample when a drawable names a texture this table does not
		// hold.
		//
		// **Not the same answer as `Default`, and that is the point.** A part
		// nobody textured is finished and looks like the default material; a
		// part that names a sheet which is not here is not finished, and drawing
		// the two the same way makes a typo indistinguishable from a decision.
		// `MissingTexture.hpp` carries why it is a purple checkerboard.
		//
		// **Held apart from the map like the default**, so no `Add` can replace
		// it and no `Drop` can release it.
		//
		// @return The marker. Null only before `Initialise`.
		// @since v0.12
		SDL_GPUTexture *Missing() const {
			return MissingHandle;
		}

		// Says that content is on its way under this name.
		//
		// **The fact the renderer was missing, and only a host can supply it.**
		// This table knows what it holds; what is in flight belongs to the
		// content pump, which is a layer this module must not reach up into. So
		// the pump tells it, on both edges - see `StopExpecting`.
		//
		// Idempotent, and it says nothing about the *kind* of the content: a
		// host asking for a mesh marks that name too, which costs a set entry
		// and is honest - "something is coming for this name" is exactly what
		// the draw loop wants to know.
		//
		// @param name What was asked for.
		// @param owner The exact content namespace, or empty for shared content.
		// @since v0.13
		void Expect(const core::Name &name, core::Name owner = {});

		// Says that nothing more is coming under this name.
		//
		// **Called when the request finishes, whichever way it finished**, and
		// that is the half the deferred entry warned about: unmarking only on
		// arrival leaves a misspelled name expected for ever, which is precisely
		// the case the marker exists for. A host that unmarks on completion
		// rather than on success cannot get it wrong in any branch.
		//
		// `Add` and `Adopt` unmark too, so an arrival needs no second call.
		//
		// @param name What was asked for.
		// @param owner The exact content namespace, or empty for shared content.
		// @since v0.13
		void StopExpecting(const core::Name &name, core::Name owner = {});

		// Whether content is on its way under this name.
		//
		// @param name The name.
		// @param owner The exact content namespace, or empty for shared content.
		// @return `true` between `Expect` and whatever finishes it.
		// @since v0.13
		bool Expecting(const core::Name &name, core::Name owner = {}) const;

		// How many names are in flight.
		//
		// For a diagnostic panel and for a test: a set that only ever grows is
		// the failure mode of this pair, and a number is how somebody sees it.
		//
		// @return The count.
		// @since v0.13
		size_t Awaited() const {
			return Awaiting.size();
		}

		// How big a registered texture is, in source pixels.
		//
		// @param name   The name.
		// @param width  Set to the width, or left alone when the name is absent.
		// @param height Set to the height, likewise.
		// @param owner  The exact content namespace, or empty for shared content.
		// @return `false` for a name this table does not hold.
		// @since v0.10
		bool SizeOf(const core::Name &name, uint32_t &width, uint32_t &height, core::Name owner = {}) const;

		// The source layout and colour-space intent retained for a named texture.
		// Returns false for an absent name and leaves `format` alone.
		bool FormatOf(const core::Name &name, assets::TextureFormat &format, core::Name owner = {}) const;

		// The textures the device decodes from sRGB as they are sampled, in no order.
		//
		// @param out  Filled anew, or left alone when the answer is still `seen`.
		// @param seen What this answered for the content of `out`, or zero.
		// @return A number that moves with every texture that comes, goes or is replaced.
		uint64_t SRGBTextures(std::vector<const void *> &out, uint64_t seen) const;

		// Which channels the texture is known to repeat. Four plain channels for an absent
		// name, an adopted texture and an image nothing was found in.
		core::ChannelLayout LayoutOf(const core::Name &name, core::Name owner = {}) const;

		// Pixel content generation, distinct from animation timing. Missing names return zero.
		uint64_t RevisionOf(const core::Name &name, core::Name owner = {}) const;

		// The same for the picture alone: levels that stream in and out leave it as it is.
		uint64_t ContentRevisionOf(const core::Name &name, core::Name owner = {}) const;

		// Copies only the decoded base level retained by `Add`. This never reads
		// device memory and never falls back across content owners. Refusal leaves
		// `out` unchanged.
		TextureCopyStatus
		Copy(const core::Name &name, assets::TextureData &out, size_t byteLimit, core::Name owner = {}) const;

		// Where this texture's current cell sits, for a sheet that animates.
		//
		// **The identity for anything that is not a sheet**, so a caller applies
		// the transform unconditionally - `render::FlipbookCell` carries why
		// that shape rather than a cell index.
		//
		// @param name    The texture.
		// @param seconds How long animation has been running. The caller's
		//                clock; this module holds none.
		// @param owner   The exact content namespace, or empty for shared content.
		// @return The transform, or the identity for a still or an absent name.
		// @since v0.10
		FlipbookCell CellOf(const core::Name &name, double seconds, core::Name owner = {}) const;

		// The average colour of an image in linear light, from up to 4,096 of its
		// pixels, or of the default sheet for an empty name. Nothing for an image that
		// is not here, was drawn on the device or does not have eight bits a channel.
		// @since v0.28
		std::optional<glm::vec4> MeanOf(const core::Name &name, core::Name owner = {}) const;

		// Empty for a fixed-rate sheet or missing name. The span remains valid
		// until this texture is replaced or dropped.
		std::span<const float> TimingOf(const core::Name &name, core::Name owner = {}) const;
		// Changes when any texture is added, replaced or dropped, and with it any
		// registered animation timing. Never zero.
		uint64_t TimingRevision() const {
			return TimingGeneration;
		}

		// A process-local signature of every registered animated sheet's current
		// frame. Static textures contribute nothing.
		//
		// @param seconds   How long animation has been running.
		// @param drawnOnly Whether to leave out a sheet no draw has asked `CellOf`
		//                  about. It is on no picture, and counting it would redraw
		//                  a still world for as long as the sheet stays loaded.
		uint64_t AnimationSignature(double seconds, bool drawnOnly = false) const;

		// The shared sampler.
		SDL_GPUSampler *Sampler() const {
			return SharedSampler;
		}

		// Returns the shared nearest-neighbour sampler.
		SDL_GPUSampler *PixelSampler() const {
			return NearestSampler;
		}

		// How many textures are registered.
		size_t Count() const {
			return Textures.size();
		}

		// Forgets a texture and releases it.
		//
		// **Because a thumbnail cache has to have a ceiling.** Everything else
		// here is content that lives as long as the session; a preview is built
		// for a row somebody scrolled past, and a table that only ever grew
		// would hold a store's worth of images in video memory by the time they
		// had browsed it.
		//
		// @param name The name to drop.
		// @param owner The exact content namespace, or empty for shared content.
		// @return `false` for a name this table does not hold.
		// @since v0.10
		bool Drop(const core::Name &name, core::Name owner = {});

		// Releases one named owner and cancels its expected arrivals. Shared entries
		// are retained; an empty owner is refused. Returns the textures released.
		size_t DropOwner(core::Name owner);

		// How many bytes of device memory the table has uploaded.
		size_t Bytes() const {
			return UploadedBytes;
		}

		// Calls `visit(name, bytes)` for every texture of every owner, in no
		// order, with the device bytes of the levels it holds now.
		template <class Visit> void EachResident(Visit &&visit) const {
			for (const auto &[key, entry] : Textures)
				visit(core::Name::FromId(static_cast<uint32_t>(key)), uint64_t(entry.Bytes));
		}

		// Content texture capacity for this table, in bytes.
		size_t CapacityBytes() const {
			return MaximumBytes;
		}

	  private:
		static uint64_t TextureKey(const core::Name &name, core::Name owner) {
			return (uint64_t(owner.Id()) << 32) | name.Id();
		}

		// The GPU composer reserves a map slot before submission and commits it without
		// allocating afterwards. Its reservation never exposes an unfinished texture.
		friend struct ImageGraphGpuState;
		// One registered texture and what it cost.
		//
		// **The size is held per texture rather than only summed**, which it was
		// not before `Drop` existed - and the sum was wrong because of it:
		// replacing a texture under a name added the new size and never
		// subtracted the old, so a session that re-registered content drifted
		// upward until `MAXIMUM_BYTES` refused an upload that would have fit.
		// Nothing noticed, because nothing replaced a texture often.
		struct Entry {
			SDL_GPUTexture *Texture = nullptr;
			size_t Bytes = 0;
			uint64_t Revision = 0;
			// The revision its picture came with, once a streamed level has changed `Revision`.
			uint64_t Content = 0;

			// **What was uploaded, because a caller cannot ask the device.** A
			// nine-sliced or tiled `ImageLabel` is laid out in *source* pixels -
			// `gui::DrawCommand`'s slice insets are in them - so a painter
			// resolving a name to a handle needs the dimensions with it or it
			// draws every slice at the wrong scale.
			uint32_t Width = 0;
			uint32_t Height = 0;
			assets::TextureFormat Format = assets::TextureFormat::RGBA8_LINEAR;
			// The channels the device copy repeats; with Format it gives the storage.
			core::ChannelLayout Layout;

			// **The sheet layout, kept because the pass that plays it has only a
			// name.** A GIF bakes to an ordinary texture carrying its grid,
			// frame count and rate - `assets::TextureData` - and every one of
			// those was thrown away on upload, so nothing downstream could tell
			// an animation from a tile atlas. Variable timing also retains the
			// bounded duration and cumulative-end arrays used by consumers.
			uint8_t FlipbookSide = 0;
			uint16_t FlipbookFrames = 0;
			float FlipbookFrameRate = 0.0f;
			std::vector<float> FlipbookFrameDurations;
			std::vector<float> FlipbookCumulativeEnds;

			// Whether `CellOf` has answered for this sheet. Written from a const
			// read on any recording thread, so only through `std::atomic_ref`.
			mutable bool CellRead = false;

			// The mark of `WatchReads`.
			uint64_t Watched = 0;

			// What `MeanOf` answers, taken as the pixels went up.
			std::optional<glm::vec4> Mean;

			// The decoded base level is retained for exact host-owned export. Mips
			// stay device-only: the export seam promises source pixels, not a second
			// unbounded copy of every upload chain. Empty while `Stream` holds them.
			std::vector<std::byte> SourcePixels;
			TextureCopyStatus CopyStatus = TextureCopyStatus::Unsupported;

			// Streaming state, when the texture streams (see `SetStreaming`).
			struct Streamed {
				std::shared_ptr<const assets::TextureData> Source;
				uint32_t Base = 0;
				uint32_t Resident = 0;
				// What views need now, and what they will need on their way.
				uint32_t Wanted = 0;
				uint32_t Soon = 0;
				float Priority = 0.0f;
				uint64_t LastRequested = 0;
				uint64_t PrewarmUntil = 0;
				uint32_t PrewarmLevel = 0;
				// Bytes of the chain from each level down.
				std::vector<size_t> ChainBytes;
				// The coarsest level a full budget may push it to.
				uint32_t Tail = 0;
				// Levels the sampler holds back; see `SamplerFor`.
				float Fade = 0;
				// Set by `Find` and by `FindWorn`, from recording threads, through
				// `std::atomic_ref`.
				bool Touched = false;
				bool Worn = false;
				// The next finer chain while its new level arrives in bands.
				SDL_GPUTexture *Incoming = nullptr;
				uint32_t IncomingLevel = 0;
				uint32_t IncomingRow = 0;
				size_t IncomingBytes = 0;
				TextureTable *Table = nullptr;

				Streamed() = default;
				Streamed(const Streamed &) = delete;
				Streamed &operator=(const Streamed &) = delete;
				// Hands an unfinished chain back, whichever way the entry went.
				~Streamed();
			};
			std::shared_ptr<Streamed> Stream;
		};

		// Creates one device texture and fills it, narrowing to `storage` on the way.
		//
		// **Shared by `Add` and by the default's upload**, because two copies of
		// a create-transfer-copy-submit sequence is two chances to get the row
		// pitch wrong and only one of them under test.
		//
		// Every level the image carries is uploaded. A texture baked without a
		// chain gets one level: its publisher may have left the chain out on
		// purpose. A picture made while the engine runs has no publisher, so
		// `AddBorrowed` asks for `filledLevels`, which the device makes from the first.
		//
		// @param image  The shape and the mip levels. Assumed valid; callers check.
		// @param base   The base level's pixels: `image.Pixels`, or a borrowed span.
		// @param storage The device format and channels to keep.
		// @param label  What to name in a log line if it fails.
		// @param bytes  Set to what the upload cost in device memory.
		// @return The texture, or null.
		// `firstLevel` uploads the chain from that level down, as a smaller texture.
		// `filledLevels` above one is for an image of one level.
		SDL_GPUTexture *Upload(
			const assets::TextureData &image,
			std::span<const std::byte> base,
			const ChannelStorage &storage,
			std::string_view label,
			size_t &bytes,
			uint32_t firstLevel = 0,
			uint32_t filledLevels = 1
		);

		// Registers `assets::BuiltinTexture`'s sheets, and once there is a budget
		// makes those stream that are larger than its base side.
		// @return `false` when the device refused one.
		bool AddBuiltins();

		// The body of `Add` and `AddBorrowed`; `base` is the base level's pixels,
		// `layout` what is known about its channels and `filledLevels` as in `Upload`.
		bool AddFrom(
			const core::Name &name,
			const assets::TextureData &image,
			std::span<const std::byte> base,
			const core::ChannelLayout &layout,
			core::Name owner,
			uint32_t filledLevels = 1
		);

		// Tells `TakeWatchedReads` of a look-up.
		void NoteRead(const Entry &entry) const;

		// One entry from an upload and the image it came from. See the body.
		// `source` is the base level a retained copy is taken from.
		static Entry Describe(
			SDL_GPUTexture *texture,
			size_t bytes,
			const assets::TextureData &image,
			const core::ChannelLayout &layout,
			std::span<const std::byte> source,
			bool retainSource
		);

		// The mean of a base level, as `MeanOf` gives it.
		static std::optional<glm::vec4> Average(
			assets::TextureFormat format, uint32_t width, uint32_t height, std::span<const std::byte> pixels
		);

		SDL_GPUDevice *Device = nullptr;
		uint64_t TimingGeneration = 1;
		uint64_t ContentGeneration = 1;

		// `TakeWatchedReads`. Written on recording threads, so only through `std::atomic_ref`.
		alignas(std::atomic_ref<uint64_t>::required_alignment) mutable uint64_t Reads = 0;

		SDL_GPUSampler *SharedSampler = nullptr;
		SDL_GPUSampler *NearestSampler = nullptr;

		// The default, outside `Textures` on purpose - see `Default()`. Its
		// bytes are not counted against `MAXIMUM_BYTES`: it is sixteen kilobytes
		// the engine always holds, and a ceiling that content can spend should
		// not shrink by a constant nobody can see.
		SDL_GPUTexture *DefaultHandle = nullptr;

		// The marker, outside `Textures` for the same reason and likewise not
		// counted against `MAXIMUM_BYTES`.
		SDL_GPUTexture *MissingHandle = nullptr;

		std::unordered_map<uint64_t, Entry> Textures;

		// The names something is fetching right now. See `Expect`.
		//
		// **Interned ids rather than strings**, like `Textures` beside it: the
		// draw loop asks this once per submesh per frame and a string compare
		// per draw is what `core::Name` exists to avoid.
		std::unordered_set<uint64_t> Awaiting;

		size_t UploadedBytes = 0;
		size_t MaximumBytes = MAXIMUM_BYTES;

		// Releases the texture a banded upload is filling.
		void AbandonBands();
		struct BandedUpload {
			uint64_t Key = 0;
			SDL_GPUTexture *Texture = nullptr;
			uint32_t Row = 0;
			uint32_t Width = 0;
			uint32_t Height = 0;
		};
		BandedUpload Bands;
		size_t RetainedCopyBytes = 0;
		bool RetainSources = false;

		size_t StreamBudget = 0;
		size_t StreamUploadPerFrame = 0;
		uint32_t StreamBaseSide = 256;
		uint64_t StreamFrame = 1;
		size_t StreamUploaded = 0;
		size_t StreamPeak = 0;
		// Device bytes of chains that are arriving, and of replaced ones that wait.
		size_t IncomingBytes = 0;
		size_t RetiredBytes = 0;
		struct RetiredTexture {
			uint64_t Frame;
			SDL_GPUTexture *Texture;
			size_t Bytes;
		};
		// Handles a swap replaced, released once no frame in flight can use them.
		std::vector<RetiredTexture> Retired;
		// The textures not at full blend, sorted by handle, and the samplers they read through.
		std::vector<std::pair<const SDL_GPUTexture *, uint32_t>> Fading;
		// Sampler steps for each level of blend and the levels they reach, and the
		// quarter levels a bias goes finer.
		static constexpr uint32_t FADE_STEPS = 8, FADE_LEVELS = 8, BIAS_STEPS = 8;
		// By steps of blend, then of bias, each made when first read through. Its length
		// never changes while the device lives, because recording threads fill it.
		std::vector<SDL_GPUSampler *> MaterialSamplers;
		uint32_t MaterialAnisotropy = DEFAULT_ANISOTROPY;

		// Rows of a new level one frame uploads, and a chain that is ready to take over.
		struct StreamBand {
			Entry *Held;
			uint32_t Row, Rows;
			size_t Offset, Bytes;
		};
		struct StreamSwap {
			Entry *Held;
			SDL_GPUTexture *Texture;
			uint32_t Level;
		};
		void
		SendStreaming(std::span<const StreamBand> bands, std::span<const StreamSwap> swaps, size_t bytes);
		SDL_GPUTexture *MakeStreamed(const Entry &entry, uint32_t firstLevel) const;
		SDL_GPUSampler *MaterialSampler(uint32_t fade, uint32_t bias);
		void DropIncoming(Entry &entry);
		void Retire(SDL_GPUTexture *texture, size_t bytes);
		size_t HeldBytes() const;
	};
}
