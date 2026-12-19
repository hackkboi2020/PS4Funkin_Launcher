// Video cutscene playback for the Orbis backend.

#include "OrbisLog.h"
#include "OrbisVideoSoft.h"
#include "OrbisInput.h"

#include <orbis/libkernel.h>

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <map>
#include <mutex>
#include <vector>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>

extern "C" uint64_t sceKernelGetProcessTime(void);

extern "C" int OrbisVideoAvailableDirect(off_t start, off_t end, size_t alignment, off_t *physical, size_t *size) __asm__(
	"sceKernelAvailableDirectMemorySize");
extern "C" int OrbisVideoAvailableFlexible(size_t *size) __asm__("sceKernelAvailableFlexibleMemorySize");

// AvPlayer ABI (the OpenOrbis header only lists the symbols)
extern "C"
{
	typedef void *(*SceAvPlayerAllocate)(void *object, uint32_t alignment, uint32_t size);
	typedef void (*SceAvPlayerDeallocate)(void *object, void *memory);
	typedef int (*SceAvPlayerOpenFile)(void *object, const char *filename);
	typedef int (*SceAvPlayerCloseFile)(void *object);
	typedef int (*SceAvPlayerReadOffsetFile)(void *object, uint8_t *buffer, uint64_t position, uint32_t length);
	typedef uint64_t (*SceAvPlayerSizeFile)(void *object);
	typedef void (*SceAvPlayerEventCallback)(void *object, int32_t eventId, int32_t sourceId, void *eventData);

	struct SceAvPlayerMemAllocator
	{
		void *objectPointer;
		SceAvPlayerAllocate allocate;
		SceAvPlayerDeallocate deallocate;
		SceAvPlayerAllocate allocateTexture;
		SceAvPlayerDeallocate deallocateTexture;
	};

	struct SceAvPlayerFileReplacement
	{
		void *objectPointer;
		SceAvPlayerOpenFile open;
		SceAvPlayerCloseFile close;
		SceAvPlayerReadOffsetFile readOffset;
		SceAvPlayerSizeFile size;
	};

	struct SceAvPlayerEventReplacement
	{
		void *objectPointer;
		SceAvPlayerEventCallback eventCallback;
	};

	struct SceAvPlayerInitData
	{
		SceAvPlayerMemAllocator memoryReplacement;
		SceAvPlayerFileReplacement fileReplacement;
		SceAvPlayerEventReplacement eventReplacement;
		int32_t debugLevel;
		uint32_t basePriority;
		int32_t numOutputVideoFrameBuffers;
		bool autoStart;
		uint8_t reserved[3];
		const char *defaultLanguage;
	};

	struct SceAvPlayerAudio
	{
		uint16_t channelCount;
		uint8_t reserved1[2];
		uint32_t sampleRate;
		uint32_t size;
		uint8_t languageCode[4];
	};

	struct SceAvPlayerVideo
	{
		uint32_t width;
		uint32_t height;
		float aspectRatio;
		uint8_t languageCode[4];
	};

	union SceAvPlayerStreamDetails
	{
		uint8_t reserved[16];
		SceAvPlayerAudio audio;
		SceAvPlayerVideo video;
	};

	struct SceAvPlayerFrameInfo
	{
		uint8_t *pData;
		uint8_t reserved[4];
		uint64_t timeStamp;
		SceAvPlayerStreamDetails details;
	};

	struct SceAvPlayerVideoEx
	{
		uint32_t width;
		uint32_t height;
		float aspectRatio;
		uint8_t languageCode[4];
		uint32_t framerate;
		uint32_t cropLeftOffset;
		uint32_t cropRightOffset;
		uint32_t cropTopOffset;
		uint32_t cropBottomOffset;
		uint32_t pitch;
		uint8_t lumaBitDepth;
		uint8_t chromaBitDepth;
		bool videoFullRangeFlag;
		uint8_t reserved1[37];
	};

	struct SceAvPlayerFrameInfoEx
	{
		void *pData;
		uint8_t reserved[4];
		uint64_t timeStamp;
		union
		{
			uint8_t reserved[128]; // larger than any firmware's layout; the library writes its own size
			SceAvPlayerVideoEx video;
		} details;
	};

	typedef void *SceAvPlayerHandle;

	SceAvPlayerHandle sceAvPlayerInit(SceAvPlayerInitData *init);
	int32_t sceAvPlayerAddSource(SceAvPlayerHandle handle, const char *filename);
	bool sceAvPlayerIsActive(SceAvPlayerHandle handle);
	bool sceAvPlayerGetVideoData(SceAvPlayerHandle handle, SceAvPlayerFrameInfo *info);
	bool sceAvPlayerGetAudioData(SceAvPlayerHandle handle, SceAvPlayerFrameInfo *info);
	int32_t sceAvPlayerPause(SceAvPlayerHandle handle);
	int32_t sceAvPlayerResume(SceAvPlayerHandle handle);
	int32_t sceAvPlayerStop(SceAvPlayerHandle handle);
	int32_t sceAvPlayerClose(SceAvPlayerHandle handle);
	uint64_t sceAvPlayerCurrentTime(SceAvPlayerHandle handle);
	int32_t sceAvPlayerJumpToTime(SceAvPlayerHandle handle, uint64_t milliseconds);

	int sceAudioOutOpen(int userId, int type, int index, unsigned int length, unsigned int frequency, unsigned int format);
	int sceAudioOutOutput(int handle, const void *data);
	int sceAudioOutClose(int handle);
}

extern "C" int OrbisVideoDlsym(int handle, const char *symbol, void **address) __asm__("sceKernelDlsym");
#ifdef LIME_ORBIS_GNM
extern "C" int sceSysmoduleLoadModule(uint16_t id);
#endif

// libSceAvPlayer is not loaded by default: load it on first use
#define ORBIS_AVPLAYER_FUNCTIONS(X)                                                                                         \
	X(sceAvPlayerInit)                                                                                                     \
	X(sceAvPlayerAddSource)                                                                                                \
	X(sceAvPlayerIsActive)                                                                                                 \
	X(sceAvPlayerGetVideoData)                                                                                             \
	X(sceAvPlayerGetAudioData)                                                                                             \
	X(sceAvPlayerPause)                                                                                                    \
	X(sceAvPlayerResume)                                                                                                   \
	X(sceAvPlayerStop)                                                                                                     \
	X(sceAvPlayerClose)                                                                                                    \
	X(sceAvPlayerCurrentTime)                                                                                              \
	X(sceAvPlayerJumpToTime)

namespace
{
#define ORBIS_AVPLAYER_POINTER(name) decltype(&::name) p_##name = nullptr;
	ORBIS_AVPLAYER_FUNCTIONS(ORBIS_AVPLAYER_POINTER)
#undef ORBIS_AVPLAYER_POINTER

	int g_avModule = -1;
	typedef bool (*GetVideoDataExFn)(SceAvPlayerHandle, SceAvPlayerFrameInfoEx *);
	GetVideoDataExFn p_getVideoDataEx = nullptr;
	bool g_avTried = false;
	bool g_avReady = false;

	int LoadAvPlayerModule(const char *name)
	{
		char path[256];
		int startResult = 0;
		snprintf(path, sizeof(path), "/system/common/lib/%s", name);
		int handle = sceKernelLoadStartModule(path, 0, NULL, 0, NULL, &startResult);

		if (handle < 0)
		{
			const char *sandbox = sceKernelGetFsSandboxRandomWord();

			if (sandbox && sandbox[0])
			{
				snprintf(path, sizeof(path), "/%s/common/lib/%s", sandbox, name);
				handle = sceKernelLoadStartModule(path, 0, NULL, 0, NULL, &startResult);
			}
		}

		if (handle >= 0)
			ORBIS_INFO("module %s: handle %d", name, handle);
		else
			ORBIS_ERROR("module %s: not loaded (0x%08X)", name, handle);

		return handle;
	}

	bool LoadAvPlayer()
	{
		if (g_avTried)
			return g_avReady;

		g_avTried = true;
#ifdef LIME_ORBIS_GNM
		{
			const int rc = sceSysmoduleLoadModule(0x0095); // SCE_SYSMODULE_AV_PLAYER
			ORBIS_INFO("video: sceSysmoduleLoadModule(AV_PLAYER) 0x%08X", rc);
		}
#endif
		g_avModule = LoadAvPlayerModule("libSceAvPlayer.sprx");

		if (g_avModule < 0)
			return false;

		int missing = 0;
#define ORBIS_AVPLAYER_RESOLVE(name)                                                                                        \
	{                                                                                                                          \
		void *address = nullptr;                                                                                               \
		if (OrbisVideoDlsym(g_avModule, #name, &address) != 0 || !address)                                                   \
		{                                                                                                                      \
			ORBIS_ERROR("video: %s not found in libSceAvPlayer", #name);                                                         \
			++missing;                                                                                                         \
		}                                                                                                                      \
		p_##name = (decltype(p_##name))address;                                                                                \
	}
		ORBIS_AVPLAYER_FUNCTIONS(ORBIS_AVPLAYER_RESOLVE)
#undef ORBIS_AVPLAYER_RESOLVE

		{
			void *address = nullptr;
			if (OrbisVideoDlsym(g_avModule, "sceAvPlayerGetVideoDataEx", &address) == 0 && address)
				p_getVideoDataEx = (GetVideoDataExFn)address;
			ORBIS_INFO("video: sceAvPlayerGetVideoDataEx %s", p_getVideoDataEx ? "available" : "not found, using sceAvPlayerGetVideoData");
		}
		g_avReady = missing == 0;
		ORBIS_INFO("video: AvPlayer %s", g_avReady ? "ready" : "unavailable, videos are skipped");
		return g_avReady;
	}
} // namespace

#define sceAvPlayerInit p_sceAvPlayerInit
#define sceAvPlayerAddSource p_sceAvPlayerAddSource
#define sceAvPlayerIsActive p_sceAvPlayerIsActive
#define sceAvPlayerGetVideoData p_sceAvPlayerGetVideoData
#define sceAvPlayerGetAudioData p_sceAvPlayerGetAudioData
#define sceAvPlayerPause p_sceAvPlayerPause
#define sceAvPlayerResume p_sceAvPlayerResume
#define sceAvPlayerStop p_sceAvPlayerStop
#define sceAvPlayerClose p_sceAvPlayerClose
#define sceAvPlayerCurrentTime p_sceAvPlayerCurrentTime
#define sceAvPlayerJumpToTime p_sceAvPlayerJumpToTime

namespace
{
	const uint32_t kAudioGrain = 1024;
	const uint32_t kOutputRate = 48000;
	const int kAudioUserSystem = 255;
	const int kAudioPortMain = 0;
	const unsigned int kAudioS16Stereo = 1;
	const int kMemoryWbOnion = 0;
	const int kProtCpuGpuReadWrite = 0x33;
	const size_t kDirectPage = 64 * 1024;
	const int kMemoryWcGarlic = 3;
	const int kProtCpuReadGpuAll = 0x31;
	const uint64_t kFirstFrameTimeoutMs = 10000;

	enum State
	{
		STATE_IDLE = 0,
		STATE_PLAYING = 1,
		STATE_PAUSED = 2,
		STATE_ENDED = 3,
		STATE_ERROR = -1
	};

	struct DirectBlock
	{
		off_t physical;
		size_t size;
	};

	std::mutex g_mutex;          // player handle and state; never held while AvPlayer may call back into this file
	std::mutex g_textureMutex;   // texture block map, used from AvPlayer callbacks
	std::map<void *, DirectBlock> g_textures;
	std::atomic<int> g_textureAllocs(0);
	std::atomic<uint64_t> g_audioBlocks(0);
	std::atomic<int> g_textureFailures(0);
	bool g_useGarlic = false;
	uint64_t g_openedAt = 0;
	uint64_t g_lastWaitLog = 0;
	SceAvPlayerHandle g_player = nullptr;
	std::atomic<int> g_state(STATE_IDLE);
	std::atomic<bool> g_audioRun(false);
	std::atomic<float> g_volume(1.0f);
	pthread_t g_audioThread;
	bool g_audioThreadStarted = false;
	int g_audioPort = -1;
	int g_width = 0;
	int g_height = 0;
	uint64_t g_frames = 0;
	bool g_sawActive = false;

	uint64_t NowMs()
	{
		return sceKernelGetProcessTime() / 1000ull;
	}

	int g_basePriority = 0;
	bool g_outBgra = true;   // video_channels
	bool g_chromaVu = false; // video_chroma
	bool g_verboseLog = false; // video_log
	int g_decoderMode = 0;     // video_decoder: 0 auto, 1 avplayer, 2 software
	bool g_soft = false;       // the current video plays in the software player
	char g_sourcePath[1024] = {0};
	const uint64_t kSoundOnlyFallbackMs = 3000;
	bool g_ownFileIo = true;

	// File access for AvPlayer (fileReplacement). One file per player.
	struct VideoFile
	{
		int fd = -1;
		uint64_t size = 0;
		std::atomic<uint64_t> reads{0};
		std::atomic<uint64_t> bytes{0};
		std::atomic<uint64_t> failures{0};
	};
	VideoFile g_file;

	int FileOpen(void *, const char *filename)
	{
		g_file.reads.store(0);
		g_file.bytes.store(0);
		g_file.failures.store(0);
		g_file.fd = open(filename, O_RDONLY);
		if (g_file.fd < 0)
		{
			ORBIS_ERROR("video: file open failed for %s (errno %d)", filename, errno);
			return -1;
		}
		const off_t end = lseek(g_file.fd, 0, SEEK_END);
		lseek(g_file.fd, 0, SEEK_SET);
		g_file.size = end > 0 ? (uint64_t)end : 0;
		ORBIS_INFO("video: file opened by the player, %llu bytes (%.1f MB)", (unsigned long long)g_file.size,
			(double)g_file.size / (1024.0 * 1024.0));
		return 0;
	}

	int FileClose(void *)
	{
		if (g_file.fd >= 0)
		{
			ORBIS_INFO("video: file closed after %llu reads, %llu MB, %llu failed",
				(unsigned long long)g_file.reads.load(), (unsigned long long)(g_file.bytes.load() / (1024 * 1024)),
				(unsigned long long)g_file.failures.load());
			close(g_file.fd);
			g_file.fd = -1;
		}
		return 0;
	}

	int FileReadOffset(void *, uint8_t *buffer, uint64_t position, uint32_t length)
	{
		if (g_file.fd < 0 || !buffer)
			return -1;
		if (position >= g_file.size)
			return 0;
		uint64_t remaining = g_file.size - position;
		size_t want = (size_t)(length < remaining ? length : remaining);
		size_t done = 0;
		while (done < want)
		{
			ssize_t got = pread(g_file.fd, buffer + done, want - done, (off_t)(position + done));
			if (got <= 0)
			{
				if (got < 0 && errno == EINTR)
					continue;
				g_file.failures.fetch_add(1);
				if (g_file.failures.load() <= 3)
					ORBIS_ERROR("video: read of %u bytes at %llu failed (errno %d)", length,
						(unsigned long long)position, errno);
				break;
			}
			done += (size_t)got;
		}
		const uint64_t count = g_file.reads.fetch_add(1) + 1;
		const uint64_t before = g_file.bytes.fetch_add(done);
		const uint64_t after = before + done;
		const uint64_t step = 2ull * 1024 * 1024;
		if (g_verboseLog && count <= 3)
			ORBIS_INFO("video: read %u bytes at %llu -> %zu", length, (unsigned long long)position, done);
		else if (g_verboseLog && after <= 8 * step && before / step != after / step)
			ORBIS_INFO("video: streamed %llu MB in %llu reads", (unsigned long long)(after / (1024 * 1024)),
				(unsigned long long)count);
		return done > 0 || want == 0 ? (int)done : -1;
	}

	uint64_t FileSize(void *)
	{
		return g_file.size;
	}

	void ReadVideoConfig()
	{
		g_useGarlic = false;
		g_basePriority = 0;
		g_ownFileIo = true;
		g_outBgra = true;
		g_chromaVu = false;
		g_verboseLog = false;
		g_decoderMode = 0;
		FILE *file = fopen("/data/FridayNative/gpu_config.txt", "r");
		if (!file)
			return;
		char line[256];
		while (fgets(line, sizeof(line), file))
		{
			char key[64] = {0};
			char value[64] = {0};
			if (sscanf(line, " %63[^= \t] = %63s", key, value) != 2)
				continue;
			if (strcmp(key, "video_memory") == 0)
				g_useGarlic = strcmp(value, "garlic") == 0;
			else if (strcmp(key, "video_priority") == 0)
				g_basePriority = atoi(value);
			else if (strcmp(key, "video_file_io") == 0)
				g_ownFileIo = strcmp(value, "system") != 0;
			else if (strcmp(key, "video_channels") == 0)
				g_outBgra = strcmp(value, "rgba") != 0;
			else if (strcmp(key, "video_chroma") == 0)
				g_chromaVu = strcmp(value, "vu") == 0;
			else if (strcmp(key, "video_log") == 0)
				g_verboseLog = strcmp(value, "verbose") == 0;
			else if (strcmp(key, "video_decoder") == 0)
				g_decoderMode = strcmp(value, "avplayer") == 0 ? 1 : (strcmp(value, "software") == 0 ? 2 : 0);
		}
		fclose(file);
	}

	const char *EventName(int32_t id)
	{
		switch (id)
		{
		case 0x01: return "state stop";
		case 0x02: return "state ready";
		case 0x03: return "state play";
		case 0x04: return "state pause";
		case 0x05: return "state buffering";
		case 0x10: return "timed text";
		case 0x20: return "warning";
		case 0x30: return "encryption";
		case 0x40: return "DRM error";
		default: return "event";
		}
	}

	void OnPlayerEvent(void *, int32_t eventId, int32_t sourceId, void *eventData)
	{
		if (eventId == 0x10)
			return;
		if (eventId == 0x20 || eventId == 0x40)
			ORBIS_WARN("video: player %s 0x%02X (source %d, data 0x%08X)", EventName(eventId), eventId, sourceId,
				eventData ? *(int32_t *)eventData : 0);
		else
			ORBIS_INFO("video: player %s 0x%02X (source %d)", EventName(eventId), eventId, sourceId);
	}

	void LogMemory(const char *when)
	{
		off_t physical = 0;
		size_t largest = 0;
		size_t flexible = 0;
		const int directRc = OrbisVideoAvailableDirect(0, sceKernelGetDirectMemorySize(), 64 * 1024, &physical, &largest);
		const int flexibleRc = OrbisVideoAvailableFlexible(&flexible);
		ORBIS_INFO("video: %s; direct memory largest free block %zu MB (0x%08X), flexible memory free %zu MB (0x%08X)", when,
			largest / (1024 * 1024), directRc, flexible / (1024 * 1024), flexibleRc);
	}

	void *Allocate(void *, uint32_t alignment, uint32_t size)
	{
		void *memory = nullptr;
		if (posix_memalign(&memory, alignment < 16 ? 16 : alignment, size) != 0)
		{
			ORBIS_ERROR("video: %u bytes of memory could not be allocated", size);
			return nullptr;
		}
		return memory;
	}

	void Deallocate(void *, void *memory)
	{
		free(memory);
	}

	// hardware decoder output: direct memory, onion for the CPU read
	void *AllocateTexture(void *, uint32_t alignment, uint32_t size)
	{
		size_t align = alignment < kDirectPage ? kDirectPage : alignment;
		size_t length = (size + align - 1) & ~(align - 1);
		off_t physical = 0;
		const int type = g_useGarlic ? kMemoryWcGarlic : kMemoryWbOnion;
		const int prot = g_useGarlic ? kProtCpuReadGpuAll : kProtCpuGpuReadWrite;
		int rc = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), length, align, type, &physical);
		if (rc < 0)
		{
			ORBIS_ERROR("video: direct memory for %u bytes failed 0x%08X", size, rc);
			g_textureFailures.fetch_add(1);
			return nullptr;
		}

		void *address = nullptr;
		rc = sceKernelMapDirectMemory(&address, length, prot, 0, physical, align);
		if (rc < 0)
		{
			ORBIS_ERROR("video: mapping %zu bytes failed 0x%08X", length, rc);
			sceKernelReleaseDirectMemory(physical, length);
			g_textureFailures.fetch_add(1);
			return nullptr;
		}

		const int count = g_textureAllocs.fetch_add(1) + 1;
		if (count <= 4)
			ORBIS_INFO("video: frame memory %d: %u bytes, alignment %u (%s)", count, size, alignment,
				g_useGarlic ? "garlic" : "onion");

		std::lock_guard<std::mutex> lock(g_textureMutex);
		g_textures[address] = DirectBlock{physical, length};
		return address;
	}

	void DeallocateTexture(void *, void *memory)
	{
		DirectBlock block;
		{
			std::lock_guard<std::mutex> lock(g_textureMutex);
			auto found = g_textures.find(memory);
			if (found == g_textures.end())
				return;
			block = found->second;
			g_textures.erase(found);
		}
		sceKernelMunmap(memory, block.size);
		sceKernelReleaseDirectMemory(block.physical, block.size);
	}

	inline uint8_t Clamp(int value)
	{
		return (uint8_t)(value < 0 ? 0 : (value > 255 ? 255 : value));
	}

	// NV12 (BT.709, limited range) to RGBA
	void ConvertNv12(const uint8_t *y, const uint8_t *uv, int width, int height, int pitch, uint8_t *out)
	{
		for (int row = 0; row < height; ++row)
		{
			const uint8_t *yRow = y + (size_t)row * pitch;
			const uint8_t *uvRow = uv + (size_t)(row / 2) * pitch;
			uint8_t *o = out + (size_t)row * width * 4;

			for (int col = 0; col < width; ++col)
			{
				const int c = ((int)yRow[col] - 16) * 298;
				int d = (int)uvRow[col & ~1] - 128;       // Cb
				int e = (int)uvRow[(col & ~1) + 1] - 128; // Cr
				if (g_chromaVu)
				{
					const int t = d;
					d = e;
					e = t;
				}
				const uint8_t r = Clamp((c + 459 * e + 128) >> 8);
				const uint8_t g = Clamp((c - 55 * d - 136 * e + 128) >> 8);
				const uint8_t b = Clamp((c + 541 * d + 128) >> 8);
				o[0] = g_outBgra ? b : r;
				o[1] = g;
				o[2] = g_outBgra ? r : b;
				o[3] = 255;
				o += 4;
			}
		}
	}

	void *AudioThread(void *)
	{
		int16_t block[kAudioGrain * 2];
		std::vector<int16_t> pending;
		double phase = 0.0;

		while (g_audioRun.load())
		{
			if (!g_player || g_state.load() != STATE_PLAYING)
			{
				usleep(2000);
				continue;
			}

			SceAvPlayerFrameInfo frame;
			memset(&frame, 0, sizeof(frame));
			bool got = false;
			{
				std::lock_guard<std::mutex> lock(g_mutex);
				got = g_player && sceAvPlayerGetAudioData(g_player, &frame) && frame.pData;
			}

			if (!got)
			{
				usleep(2000);
				continue;
			}
			g_audioBlocks.fetch_add(1);

			const int channels = frame.details.audio.channelCount > 0 ? frame.details.audio.channelCount : 2;
			const uint32_t rate = frame.details.audio.sampleRate > 0 ? frame.details.audio.sampleRate : kOutputRate;
			const int16_t *samples = (const int16_t *)frame.pData;
			const size_t count = frame.details.audio.size / (sizeof(int16_t) * channels);
			const float volume = g_volume.load();

			// resample to 48 kHz stereo (linear) and queue
			const double step = (double)rate / (double)kOutputRate;
			for (; phase < (double)count - 1.0; phase += step)
			{
				const size_t i = (size_t)phase;
				const double t = phase - (double)i;
				for (int ch = 0; ch < 2; ++ch)
				{
					const int src = channels == 1 ? 0 : ch;
					const double a = samples[i * channels + src];
					const double b = samples[(i + 1) * channels + src];
					double v = (a + (b - a) * t) * volume;
					v = v < -32768.0 ? -32768.0 : (v > 32767.0 ? 32767.0 : v);
					pending.push_back((int16_t)v);
				}
			}
			phase -= (double)(count > 0 ? count - 1 : 0);
			if (phase < 0.0)
				phase = 0.0;

			while (pending.size() >= kAudioGrain * 2)
			{
				memcpy(block, pending.data(), sizeof(block));
				pending.erase(pending.begin(), pending.begin() + kAudioGrain * 2);
				if (g_audioPort >= 0)
					sceAudioOutOutput(g_audioPort, block);
			}
		}

		return nullptr;
	}

	// One decoded frame: luma and chroma planes of the visible picture.
	struct VideoFrame
	{
		const uint8_t *y = nullptr;
		const uint8_t *uv = nullptr;
		int width = 0;
		int height = 0;
		int pitch = 0;
	};

	bool g_layoutLogged = false;

	// Caller holds g_mutex.
	bool FetchFrame(VideoFrame &out)
	{
		if (p_getVideoDataEx)
		{
			SceAvPlayerFrameInfoEx info;
			memset(&info, 0, sizeof(info));
			if (!p_getVideoDataEx(g_player, &info) || !info.pData)
				return false;
			const SceAvPlayerVideoEx &v = info.details.video;
			if (v.width == 0 || v.height == 0)
				return false;
			const int pitch = v.pitch >= v.width ? (int)v.pitch : (int)v.width;
			const uint8_t *base = (const uint8_t *)info.pData;
			const uint8_t *uvBase = base + (size_t)pitch * v.height;
			const int left = (int)v.cropLeftOffset, top = (int)v.cropTopOffset;
			out.width = (int)v.width - left - (int)v.cropRightOffset;
			out.height = (int)v.height - top - (int)v.cropBottomOffset;
			out.pitch = pitch;
			if (out.width <= 0 || out.height <= 0)
			{
				out.width = (int)v.width;
				out.height = (int)v.height;
				out.y = base;
				out.uv = uvBase;
			}
			else
			{
				out.y = base + (size_t)top * pitch + left;
				out.uv = uvBase + (size_t)(top / 2) * pitch + (left & ~1);
			}
			if (!g_layoutLogged)
			{
				g_layoutLogged = true;
				ORBIS_INFO("video: first frame %ux%u, pitch %u, crop l%u r%u t%u b%u, %u fps, luma %u bit (Ex)", v.width, v.height,
					v.pitch, v.cropLeftOffset, v.cropRightOffset, v.cropTopOffset, v.cropBottomOffset, v.framerate, v.lumaBitDepth);
			}
			return true;
		}

		SceAvPlayerFrameInfo info;
		memset(&info, 0, sizeof(info));
		if (!sceAvPlayerGetVideoData(g_player, &info) || !info.pData)
			return false;
		if (info.details.video.width == 0 || info.details.video.height == 0)
			return false;
		out.width = (int)info.details.video.width;
		out.height = (int)info.details.video.height;
		out.pitch = out.width;
		out.y = info.pData;
		out.uv = info.pData + (size_t)out.width * out.height;
		if (!g_layoutLogged)
		{
			g_layoutLogged = true;
			ORBIS_INFO("video: first frame %dx%d (no pitch information)", out.width, out.height);
		}
		return true;
	}

	// detaches the player under g_mutex; close it after releasing the lock
	SceAvPlayerHandle TakePlayer()
	{
		std::lock_guard<std::mutex> lock(g_mutex);
		SceAvPlayerHandle player = g_player;
		g_player = nullptr;
		return player;
	}

	// AvPlayer frees from inside Stop/Close: never hold g_mutex here
	void ClosePlayer(SceAvPlayerHandle player)
	{
		if (!player)
			return;
		sceAvPlayerStop(player);
		sceAvPlayerClose(player);
		ORBIS_INFO("video: player closed, %d frame buffers allocated", g_textureAllocs.load());
	}

	void StopAudioThread()
	{
		if (g_audioThreadStarted)
		{
			g_audioRun.store(false);
			pthread_join(g_audioThread, nullptr);
			g_audioThreadStarted = false;
		}
		if (g_audioPort >= 0)
		{
			sceAudioOutClose(g_audioPort);
			g_audioPort = -1;
		}
	}
} // namespace

extern "C"
{
	int orbis_video_open(const char *path)
	{
		StopAudioThread();
		ClosePlayer(TakePlayer());
		lime::orbis::softvideo::Stop();
		g_soft = false;

		g_state.store(STATE_IDLE);
		g_textureAllocs.store(0);
		g_textureFailures.store(0);
		g_audioBlocks.store(0);
		g_layoutLogged = false;
		ReadVideoConfig();
		g_width = 0;
		g_height = 0;
		g_frames = 0;
		g_sawActive = false;

		SceAvPlayerInitData init;
		memset(&init, 0, sizeof(init));
		init.memoryReplacement.allocate = Allocate;
		init.memoryReplacement.deallocate = Deallocate;
		init.memoryReplacement.allocateTexture = AllocateTexture;
		init.memoryReplacement.deallocateTexture = DeallocateTexture;
		init.eventReplacement.eventCallback = OnPlayerEvent;
		if (g_ownFileIo)
		{
			init.fileReplacement.open = FileOpen;
			init.fileReplacement.close = FileClose;
			init.fileReplacement.readOffset = FileReadOffset;
			init.fileReplacement.size = FileSize;
		}
		init.debugLevel = 0;
		init.basePriority = (uint32_t)g_basePriority;
		init.numOutputVideoFrameBuffers = 2;
		init.autoStart = true;
		init.defaultLanguage = "eng";

		// prefer the <name>.ps4.mp4 copy from convert_videos.ps1
		char converted[1024];
		bool hasCopy = false;
		const char *dot = strrchr(path, '.');
		const char *slash = strrchr(path, '/');
		if (dot && (!slash || dot > slash))
		{
			snprintf(converted, sizeof(converted), "%.*s.ps4.mp4", (int)(dot - path), path);
			struct stat info;
			if (stat(converted, &info) == 0)
			{
				ORBIS_INFO("video: using converted copy %s", converted);
				path = converted;
				hasCopy = true;
			}
		}
		snprintf(g_sourcePath, sizeof(g_sourcePath), "%s", path);

		bool soft = g_decoderMode == 2;
		if (g_decoderMode == 0 && !hasCopy)
		{
			char reason[160] = {0};
			soft = lime::orbis::softvideo::ShouldUse(path, reason, sizeof(reason));
			ORBIS_INFO("video: %s player for %s (%s)", soft ? "software" : "AvPlayer", path, reason);
		}

		if (soft)
		{
			lime::orbis::InputSuspendDevices();
			if (lime::orbis::softvideo::Open(path, g_outBgra))
			{
				g_soft = true;
				g_openedAt = NowMs();
				ORBIS_INFO("video: OrbisVideo r49, software player, output %s", g_outBgra ? "BGRA" : "RGBA");
				return 1;
			}
			lime::orbis::InputResumeDevices();
			const char *ext = strrchr(path, '.');
			if (!ext || (strcasecmp(ext, ".mp4") != 0 && strcasecmp(ext, ".m4v") != 0))
			{
				g_state.store(STATE_ERROR);
				return 0;
			}
			ORBIS_WARN("video: software player failed, trying AvPlayer");
		}

		if (!LoadAvPlayer())
		{
			ORBIS_ERROR("video: player library unavailable, skipping %s", path);
			g_state.store(STATE_ERROR);
			return 0;
		}

		lime::orbis::InputSuspendDevices();
		LogMemory("opening");
		SceAvPlayerHandle player = sceAvPlayerInit(&init);
		ORBIS_INFO("video: OrbisVideo r49, player created (%s), priority %d, file access %s, frame memory %s, output %s, chroma %s",
			player ? "ok" : "failed", g_basePriority, g_ownFileIo ? "own" : "system", g_useGarlic ? "garlic" : "onion",
			g_outBgra ? "BGRA" : "RGBA", g_chromaVu ? "VU" : "UV");
		if (!player)
		{
			ORBIS_ERROR("video: sceAvPlayerInit failed");
			lime::orbis::InputResumeDevices();
			g_state.store(STATE_ERROR);
			return 0;
		}

		{
			const char *ext = strrchr(path, '.');
			const bool mp4 = ext && (strcasecmp(ext, ".mp4") == 0 || strcasecmp(ext, ".m4v") == 0);
			if (!mp4)
			{
				ORBIS_ERROR("video: %s is not MP4, AvPlayer cannot play it (video_decoder = avplayer?); skipping", path);
				lime::orbis::InputResumeDevices();
				sceAvPlayerClose(player);
				g_state.store(STATE_ERROR);
				return 0;
			}
		}

		ORBIS_INFO("video: adding source %s", path);
		const int rc = sceAvPlayerAddSource(player, path);
		if (rc < 0)
		{
			ORBIS_ERROR("video: sceAvPlayerAddSource(%s) failed 0x%08X", path, rc);
			lime::orbis::InputResumeDevices();
			sceAvPlayerClose(player);
			g_state.store(STATE_ERROR);
			return 0;
		}

		{
			std::lock_guard<std::mutex> lock(g_mutex);
			g_player = player;
		}

		g_audioPort = sceAudioOutOpen(kAudioUserSystem, kAudioPortMain, 0, kAudioGrain, kOutputRate, kAudioS16Stereo);
		if (g_audioPort < 0)
			ORBIS_WARN("video: audio port could not be opened (0x%08X), playing without sound", g_audioPort);

		g_audioRun.store(true);
		g_audioThreadStarted = pthread_create(&g_audioThread, nullptr, AudioThread, nullptr) == 0;
		g_openedAt = NowMs();
		g_lastWaitLog = g_openedAt;
		g_state.store(STATE_PLAYING);
		ORBIS_INFO("video: playing %s", path);
		LogMemory("started");
		return 1;
	}

	// copies the newest frame into rgba, returns 1 on success
	int orbis_video_frame(unsigned char *rgba, int capacity)
	{
		if (g_soft)
		{
			const int copied = lime::orbis::softvideo::Frame(rgba, capacity);
			const int state = lime::orbis::softvideo::State();
			if (state == STATE_ENDED || state == STATE_ERROR)
			{
				if (g_state.load() != state)
					lime::orbis::InputResumeDevices();
				g_state.store(state);
			}
			if (copied)
				++g_frames;
			return copied;
		}

		std::lock_guard<std::mutex> lock(g_mutex);
		if (!g_player || g_state.load() != STATE_PLAYING)
			return 0;

		if (sceAvPlayerIsActive(g_player))
		{
			g_sawActive = true;
		}
		else if (g_sawActive || g_frames > 0)
		{
			ORBIS_INFO("video: ended after %llu frames", (unsigned long long)g_frames);
			lime::orbis::InputResumeDevices();
			g_state.store(STATE_ENDED);
			return 0;
		}

		VideoFrame frame;
		if (!FetchFrame(frame))
			return 0;

		const int width = frame.width;
		const int height = frame.height;

		if (width != g_width || height != g_height)
		{
			g_width = width;
			g_height = height;
			ORBIS_INFO("video: %dx%d frames", width, height);
		}

		if (!rgba || capacity < width * height * 4)
			return 0;

		ConvertNv12(frame.y, frame.uv, width, height, frame.pitch, rgba);
		++g_frames;
		return 1;
	}

	int orbis_video_width()
	{
		return g_soft ? lime::orbis::softvideo::Width() : g_width;
	}

	int orbis_video_height()
	{
		return g_soft ? lime::orbis::softvideo::Height() : g_height;
	}

	// polls until the first frame size is known, returns 1 when it is
	int orbis_video_probe()
	{
		if (g_soft)
		{
			const int known = lime::orbis::softvideo::Probe();
			if (known)
			{
				g_width = lime::orbis::softvideo::Width();
				g_height = lime::orbis::softvideo::Height();
			}
			else if (lime::orbis::softvideo::State() == STATE_ERROR)
			{
				lime::orbis::InputResumeDevices();
				g_state.store(STATE_ERROR);
			}
			return known;
		}

		if (g_width > 0)
			return 1;

		// AvPlayer gives sound but no picture (H.264 it cannot show): start over in the software player
		bool switchToSoft = false;
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			switchToSoft = g_player && g_decoderMode == 0 && NowMs() - g_openedAt >= kSoundOnlyFallbackMs && g_audioBlocks.load() > 0;
		}
		if (switchToSoft)
		{
			ORBIS_WARN("video: AvPlayer gave sound but no picture for %llu ms, switching to the software player",
				(unsigned long long)kSoundOnlyFallbackMs);
			StopAudioThread();
			ClosePlayer(TakePlayer());
			if (lime::orbis::softvideo::Open(g_sourcePath, g_outBgra))
			{
				g_soft = true;
				g_openedAt = NowMs();
				return 0;
			}
			lime::orbis::InputResumeDevices();
			g_state.store(STATE_ERROR);
			return 0;
		}

		std::lock_guard<std::mutex> lock(g_mutex);
		if (!g_player)
			return 0;
		VideoFrame frame;
		if (FetchFrame(frame))
		{
			g_width = frame.width;
			g_height = frame.height;
			ORBIS_INFO("video: %dx%d frames", g_width, g_height);
			return 1;
		}
		const bool active = sceAvPlayerIsActive(g_player);
		if (active)
			g_sawActive = true;

		const uint64_t now = NowMs();
		const uint64_t waited = now - g_openedAt;
		if (now - g_lastWaitLog >= 1000)
		{
			g_lastWaitLog = now;
			ORBIS_WARN("video: no frame after %llu ms (active %d, time %llu ms, frame buffers %d, failed %d, reads %llu, %llu KB, audio blocks %llu)",
				(unsigned long long)waited, active ? 1 : 0, (unsigned long long)sceAvPlayerCurrentTime(g_player),
				g_textureAllocs.load(), g_textureFailures.load(), (unsigned long long)g_file.reads.load(),
				(unsigned long long)(g_file.bytes.load() / 1024), (unsigned long long)g_audioBlocks.load());
		}
		if (waited >= kFirstFrameTimeoutMs)
		{
			ORBIS_ERROR("video: no frame in %llu ms, ending the video", (unsigned long long)kFirstFrameTimeoutMs);
			g_state.store(STATE_ERROR);
		}
		return 0;
	}

	int orbis_video_state()
	{
		if (g_soft)
		{
			const int state = lime::orbis::softvideo::State();
			return state == STATE_IDLE ? g_state.load() : state;
		}
		return g_state.load();
	}

	void orbis_video_pause()
	{
		if (g_soft)
		{
			lime::orbis::softvideo::Pause();
			return;
		}
		std::lock_guard<std::mutex> lock(g_mutex);
		if (g_player && g_state.load() == STATE_PLAYING)
		{
			sceAvPlayerPause(g_player);
			g_state.store(STATE_PAUSED);
		}
	}

	void orbis_video_resume()
	{
		if (g_soft)
		{
			lime::orbis::softvideo::Resume();
			return;
		}
		std::lock_guard<std::mutex> lock(g_mutex);
		if (g_player && g_state.load() == STATE_PAUSED)
		{
			sceAvPlayerResume(g_player);
			g_state.store(STATE_PLAYING);
		}
	}

	double orbis_video_time()
	{
		if (g_soft)
			return lime::orbis::softvideo::TimeMs();
		std::lock_guard<std::mutex> lock(g_mutex);
		return g_player ? (double)sceAvPlayerCurrentTime(g_player) : 0.0;
	}

	void orbis_video_seek(double milliseconds)
	{
		if (g_soft)
		{
			lime::orbis::softvideo::Seek(milliseconds);
			return;
		}
		std::lock_guard<std::mutex> lock(g_mutex);
		if (g_player)
			sceAvPlayerJumpToTime(g_player, (uint64_t)(milliseconds < 0 ? 0 : milliseconds));
	}

	void orbis_video_set_volume(double volume)
	{
		g_volume.store((float)(volume < 0 ? 0 : (volume > 1 ? 1 : volume)));
		lime::orbis::softvideo::SetVolume((float)volume);
	}

	void orbis_video_stop()
	{
		lime::orbis::softvideo::Stop();
		g_soft = false;
		StopAudioThread();
		ClosePlayer(TakePlayer());
		g_state.store(STATE_IDLE);
		lime::orbis::InputResumeDevices();
	}
}
