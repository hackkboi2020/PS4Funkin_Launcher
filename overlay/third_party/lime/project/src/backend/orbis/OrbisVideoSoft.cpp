// Funkin' Native - software video player (FFmpeg) for the Orbis backend.

#include "OrbisLog.h"
#include "OrbisVideoSoft.h"

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
}

#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include <atomic>
#include <deque>
#include <mutex>
#include <vector>

extern "C"
{
	int sceAudioOutOpen(int userId, int type, int index, unsigned int length, unsigned int frequency, unsigned int format);
	int sceAudioOutOutput(int handle, const void *data);
	int sceAudioOutClose(int handle);
	uint64_t sceKernelGetProcessTime(void);
}

namespace lime
{
namespace orbis
{
namespace softvideo
{
namespace
{
	const unsigned int kGrain = 1024;           // samples per AudioOut block (21.3 ms at 48 kHz)
	const unsigned int kRate = 48000;
	const int kUserSystem = 255;
	const int kPortMain = 0;
	const unsigned int kS16Stereo = 1;
	const size_t kRingFrames = kRate * 2;       // 2 s of stereo audio
	const double kPrebufferSeconds = 0.20;      // audio buffered before the sound starts
	const double kOutputLatency = 0.04;         // block being played plus the one queued in AudioOut
	const size_t kQueueSoft = 6;                // pictures decoded ahead while the sound is fed
	const size_t kQueueHard = 16;               // never more, even when the sound runs dry
	const uint64_t kFirstPictureTimeoutUs = 10000000;

	struct Picture
	{
		std::vector<uint8_t> pixels;
		double time = 0.0;
	};

	struct Coefficients
	{
		int y, yOffset, rv, gu, gv, bu;
	};

	// x256 fixed point
	const Coefficients kBt709Limited = {298, 16, 459, 55, 136, 541};
	const Coefficients kBt601Limited = {298, 16, 409, 100, 208, 516};
	const Coefficients kBt709Full = {256, 0, 403, 48, 120, 475};
	const Coefficients kBt601Full = {256, 0, 359, 88, 183, 454};

	// shared state
	std::mutex g_queueMutex;
	std::deque<Picture> g_queue;
	std::vector<std::vector<uint8_t>> g_pool;

	std::mutex g_ringMutex;
	std::vector<int16_t> g_ring;
	size_t g_ringRead = 0;
	size_t g_ringFill = 0; // stereo frames

	AVFormatContext *g_format = nullptr;
	AVCodecContext *g_video = nullptr;
	AVCodecContext *g_audio = nullptr;
	SwrContext *g_swr = nullptr;
	int g_videoStream = -1;
	int g_audioStream = -1;
	double g_startTime = 0.0;

	pthread_t g_decodeThread;
	pthread_t g_audioThread;
	bool g_decodeStarted = false;
	bool g_audioStarted = false;
	int g_port = -1;

	std::atomic<bool> g_run(false);
	std::atomic<int> g_state(SOFT_IDLE);
	std::atomic<bool> g_paused(false);
	std::atomic<bool> g_decodeDone(false);
	std::atomic<bool> g_audioDone(false);
	std::atomic<bool> g_soundStarted(false);
	std::atomic<int64_t> g_samplesPlayed(0);
	std::atomic<double> g_audioBase(-1.0);
	std::atomic<float> g_volume(1.0f);
	std::atomic<int> g_width(0);
	std::atomic<int> g_height(0);
	std::atomic<double> g_seekTo(-1.0);
	std::atomic<uint64_t> g_pictures(0);
	std::atomic<uint64_t> g_dropped(0);

	bool g_bgra = true;
	uint64_t g_openedUs = 0;
	uint64_t g_wallStartUs = 0;
	uint64_t g_pauseStartUs = 0;
	uint64_t g_pausedUs = 0;
	bool g_formatLogged = false;
	bool g_unsupportedLogged = false;

	inline uint64_t NowUs()
	{
		return sceKernelGetProcessTime();
	}

	inline uint8_t Clamp(int value)
	{
		return (uint8_t)(value < 0 ? 0 : (value > 255 ? 255 : value));
	}

	void LogFfmpeg(void *, int level, const char *format, va_list args)
	{
		if (level > AV_LOG_WARNING)
			return;
		char line[512];
		vsnprintf(line, sizeof(line), format, args);
		size_t length = strlen(line);
		while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r'))
			line[--length] = 0;
		if (length > 0)
			ORBIS_WARN("video (ffmpeg): %s", line);
	}

	void InitFfmpeg()
	{
		static bool done = false;
		if (done)
			return;
		done = true;
		av_log_set_level(AV_LOG_WARNING);
		av_log_set_callback(LogFfmpeg);
	}

	const Coefficients &PickCoefficients(const AVFrame *frame)
	{
		const bool full = frame->color_range == AVCOL_RANGE_JPEG || frame->format == AV_PIX_FMT_YUVJ420P;
		bool bt709 = frame->colorspace == AVCOL_SPC_BT709;
		if (frame->colorspace == AVCOL_SPC_UNSPECIFIED)
			bt709 = frame->height >= 720;
		if (full)
			return bt709 ? kBt709Full : kBt601Full;
		return bt709 ? kBt709Limited : kBt601Limited;
	}

	// 8-bit 4:2:0, planar (U and V planes) or semi-planar (NV12: one UV plane), to 32-bit BGRA or RGBA
	void ConvertPicture(const AVFrame *frame, uint8_t *out)
	{
		const Coefficients &k = PickCoefficients(frame);
		const bool nv12 = frame->format == AV_PIX_FMT_NV12;
		const int width = frame->width;
		const int height = frame->height;

		for (int row = 0; row < height; ++row)
		{
			const uint8_t *y = frame->data[0] + (size_t)row * frame->linesize[0];
			const uint8_t *u = frame->data[1] + (size_t)(row >> 1) * frame->linesize[1];
			const uint8_t *v = nv12 ? u + 1 : frame->data[2] + (size_t)(row >> 1) * frame->linesize[2];
			const int step = nv12 ? 2 : 1;
			uint8_t *o = out + (size_t)row * width * 4;

			for (int col = 0; col < width; ++col)
			{
				const int c = ((int)y[col] - k.yOffset) * k.y;
				const int chroma = (col >> 1) * step;
				const int d = (int)u[chroma] - 128;
				const int e = (int)v[chroma] - 128;
				const uint8_t r = Clamp((c + k.rv * e + 128) >> 8);
				const uint8_t g = Clamp((c - k.gu * d - k.gv * e + 128) >> 8);
				const uint8_t b = Clamp((c + k.bu * d + 128) >> 8);
				o[0] = g_bgra ? b : r;
				o[1] = g;
				o[2] = g_bgra ? r : b;
				o[3] = 255;
				o += 4;
			}
		}
	}

	double FrameSeconds(const AVFrame *frame, int stream)
	{
		int64_t pts = frame->best_effort_timestamp;
		if (pts == AV_NOPTS_VALUE)
			pts = frame->pts;
		if (pts == AV_NOPTS_VALUE)
			return -1.0;
		return pts * av_q2d(g_format->streams[stream]->time_base) - g_startTime;
	}

	size_t QueueSize()
	{
		std::lock_guard<std::mutex> lock(g_queueMutex);
		return g_queue.size();
	}

	double AudioBuffered()
	{
		std::lock_guard<std::mutex> lock(g_ringMutex);
		return (double)g_ringFill / kRate;
	}

	void ClearBuffers()
	{
		{
			std::lock_guard<std::mutex> lock(g_queueMutex);
			for (Picture &picture : g_queue)
				g_pool.push_back(std::move(picture.pixels));
			g_queue.clear();
		}
		{
			std::lock_guard<std::mutex> lock(g_ringMutex);
			g_ringRead = 0;
			g_ringFill = 0;
		}
	}

	void HandleVideo(AVFrame *frame)
	{
		const int format = frame->format;
		if (format != AV_PIX_FMT_YUV420P && format != AV_PIX_FMT_YUVJ420P && format != AV_PIX_FMT_NV12)
		{
			if (!g_unsupportedLogged)
			{
				g_unsupportedLogged = true;
				const char *name = av_get_pix_fmt_name((AVPixelFormat)format);
				ORBIS_ERROR("video (soft): pixel format %s is not supported (8-bit 4:2:0 only); the picture stays black",
					name ? name : "unknown");
			}
			return;
		}

		if (!g_formatLogged)
		{
			g_formatLogged = true;
			const char *name = av_get_pix_fmt_name((AVPixelFormat)format);
			ORBIS_INFO("video (soft): first picture %dx%d %s, range %s, colorspace %d", frame->width, frame->height,
				name ? name : "?", frame->color_range == AVCOL_RANGE_JPEG ? "full" : "limited", (int)frame->colorspace);
		}

		const size_t bytes = (size_t)frame->width * frame->height * 4;
		Picture picture;
		{
			std::lock_guard<std::mutex> lock(g_queueMutex);
			if (!g_pool.empty())
			{
				picture.pixels = std::move(g_pool.back());
				g_pool.pop_back();
			}
		}
		picture.pixels.resize(bytes);
		ConvertPicture(frame, picture.pixels.data());
		picture.time = FrameSeconds(frame, g_videoStream);

		g_width.store(frame->width);
		g_height.store(frame->height);

		std::lock_guard<std::mutex> lock(g_queueMutex);
		if (picture.time < 0.0)
			picture.time = g_queue.empty() ? 0.0 : g_queue.back().time + 1.0 / 30.0;
		g_queue.push_back(std::move(picture));
		if (g_wallStartUs == 0)
			g_wallStartUs = NowUs();
	}

	void HandleAudio(AVFrame *frame)
	{
		if (!g_swr)
		{
			AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
			if (swr_alloc_set_opts2(&g_swr, &stereo, AV_SAMPLE_FMT_S16, kRate, &frame->ch_layout, (AVSampleFormat)frame->format,
					frame->sample_rate, 0, nullptr) < 0 ||
				swr_init(g_swr) < 0)
			{
				ORBIS_ERROR("video (soft): audio resampler could not be set up, playing without sound");
				swr_free(&g_swr);
				g_audioStream = -1;
				return;
			}
			ORBIS_INFO("video (soft): audio %d Hz, %d channel(s), %s", frame->sample_rate, frame->ch_layout.nb_channels,
				av_get_sample_fmt_name((AVSampleFormat)frame->format));
		}

		if (g_audioBase.load() < 0.0)
		{
			const double time = FrameSeconds(frame, g_audioStream);
			g_audioBase.store(time > 0.0 ? time : 0.0);
		}

		const int capacity = swr_get_out_samples(g_swr, frame->nb_samples);
		if (capacity <= 0)
			return;
		std::vector<int16_t> converted((size_t)capacity * 2);
		uint8_t *output = (uint8_t *)converted.data();
		const int count = swr_convert(g_swr, &output, capacity, (const uint8_t **)frame->extended_data, frame->nb_samples);
		if (count <= 0)
			return;

		size_t written = 0;
		while (written < (size_t)count && g_run.load() && g_seekTo.load() < 0.0)
		{
			{
				std::lock_guard<std::mutex> lock(g_ringMutex);
				while (written < (size_t)count && g_ringFill < kRingFrames)
				{
					const size_t slot = (g_ringRead + g_ringFill) % kRingFrames;
					g_ring[slot * 2] = converted[written * 2];
					g_ring[slot * 2 + 1] = converted[written * 2 + 1];
					++g_ringFill;
					++written;
				}
			}
			if (written < (size_t)count)
				usleep(5000); // ring full: the sound is far enough ahead
		}
	}

	void ReceiveFrames(AVCodecContext *codec, AVFrame *frame, bool video)
	{
		while (avcodec_receive_frame(codec, frame) == 0)
		{
			if (video)
				HandleVideo(frame);
			else
				HandleAudio(frame);
			av_frame_unref(frame);
		}
	}

	void SendPacket(AVCodecContext *codec, const AVPacket *packet, AVFrame *frame, bool video)
	{
		int rc;
		while ((rc = avcodec_send_packet(codec, packet)) == AVERROR(EAGAIN))
			ReceiveFrames(codec, frame, video);
		if (rc < 0 && rc != AVERROR_EOF)
		{
			char text[128];
			av_strerror(rc, text, sizeof(text));
			ORBIS_WARN("video (soft): %s packet rejected: %s", video ? "video" : "audio", text);
		}
		ReceiveFrames(codec, frame, video);
	}

	void DoSeek(double seconds)
	{
		const int64_t target = (int64_t)((seconds + g_startTime) * AV_TIME_BASE);
		if (av_seek_frame(g_format, -1, target, AVSEEK_FLAG_BACKWARD) < 0)
			ORBIS_WARN("video (soft): seek to %.2f s failed", seconds);
		if (g_video)
			avcodec_flush_buffers(g_video);
		if (g_audio)
			avcodec_flush_buffers(g_audio);
		ClearBuffers();
		g_samplesPlayed.store(0);
		g_audioBase.store(g_audioStream >= 0 ? seconds : -1.0);
		g_soundStarted.store(false);
		g_wallStartUs = NowUs() - (uint64_t)(seconds * 1000000.0);
		g_pausedUs = 0;
	}

	void *DecodeThread(void *)
	{
		AVPacket *packet = av_packet_alloc();
		AVFrame *frame = av_frame_alloc();
		bool flushed = false;

		while (g_run.load())
		{
			const double seek = g_seekTo.exchange(-1.0);
			if (seek >= 0.0)
			{
				DoSeek(seek);
				flushed = false;
				g_decodeDone.store(false);
			}

			if (flushed || g_paused.load())
			{
				usleep(5000);
				continue;
			}

			const size_t queued = QueueSize();
			const bool soundFed = g_audioStream < 0 || AudioBuffered() >= 0.15;
			if (queued >= kQueueHard || (queued >= kQueueSoft && soundFed))
			{
				usleep(2000);
				continue;
			}

			const int rc = av_read_frame(g_format, packet);
			if (rc < 0)
			{
				// end of the file: drain what the decoders still hold
				if (g_video)
					SendPacket(g_video, nullptr, frame, true);
				if (g_audio && g_audioStream >= 0)
					SendPacket(g_audio, nullptr, frame, false);
				flushed = true;
				g_decodeDone.store(true);
				ORBIS_INFO("video (soft): file decoded, %llu video packets", (unsigned long long)g_pictures.load());
				continue;
			}

			if (packet->stream_index == g_videoStream)
			{
				SendPacket(g_video, packet, frame, true);
				g_pictures.fetch_add(1);
			}
			else if (packet->stream_index == g_audioStream && g_audio)
			{
				SendPacket(g_audio, packet, frame, false);
			}
			av_packet_unref(packet);
		}

		av_frame_free(&frame);
		av_packet_free(&packet);
		return nullptr;
	}

	void *AudioThread(void *)
	{
		std::vector<int16_t> block(kGrain * 2);

		while (g_run.load())
		{
			if (g_paused.load() || g_seekTo.load() >= 0.0)
			{
				usleep(5000);
				continue;
			}

			if (!g_soundStarted.load())
			{
				if (AudioBuffered() < kPrebufferSeconds && !g_decodeDone.load())
				{
					usleep(2000);
					continue;
				}
				g_soundStarted.store(true);
			}

			size_t got = 0;
			{
				std::lock_guard<std::mutex> lock(g_ringMutex);
				while (got < kGrain && g_ringFill > 0)
				{
					block[got * 2] = g_ring[g_ringRead * 2];
					block[got * 2 + 1] = g_ring[g_ringRead * 2 + 1];
					g_ringRead = (g_ringRead + 1) % kRingFrames;
					--g_ringFill;
					++got;
				}
			}

			if (got == 0 && g_decodeDone.load())
			{
				g_audioDone.store(true);
				usleep(5000);
				continue;
			}

			// pad short reads with silence so the clock keeps moving
			for (size_t i = got * 2; i < block.size(); ++i)
				block[i] = 0;

			const float volume = g_volume.load();
			if (volume < 0.999f)
			{
				for (int16_t &sample : block)
					sample = (int16_t)(sample * volume);
			}

			if (g_port >= 0)
				sceAudioOutOutput(g_port, block.data());
			else
				usleep(kGrain * 1000000 / kRate);
			g_samplesPlayed.fetch_add(kGrain);
		}
		return nullptr;
	}

	double Clock()
	{
		if (g_audioStream >= 0 && g_port >= 0)
		{
			if (!g_soundStarted.load())
				return -1.0;
			const double base = g_audioBase.load();
			return (base < 0.0 ? 0.0 : base) + (double)g_samplesPlayed.load() / kRate - kOutputLatency;
		}
		if (g_wallStartUs == 0)
			return -1.0;
		uint64_t now = NowUs();
		if (g_paused.load())
			now = g_pauseStartUs;
		return (double)(now - g_wallStartUs - g_pausedUs) / 1000000.0;
	}

	AVCodecContext *OpenDecoder(int stream, bool video)
	{
		AVCodecParameters *parameters = g_format->streams[stream]->codecpar;
		const AVCodec *codec = avcodec_find_decoder(parameters->codec_id);
		if (!codec)
		{
			ORBIS_ERROR("video (soft): no decoder for %s %s", video ? "video" : "audio", avcodec_get_name(parameters->codec_id));
			return nullptr;
		}
		AVCodecContext *context = avcodec_alloc_context3(codec);
		avcodec_parameters_to_context(context, parameters);
		if (video)
		{
			context->thread_count = 4;
			context->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
		}
		if (avcodec_open2(context, codec, nullptr) < 0)
		{
			ORBIS_ERROR("video (soft): %s decoder %s could not be opened", video ? "video" : "audio", codec->name);
			avcodec_free_context(&context);
			return nullptr;
		}
		return context;
	}

	void FreeAll()
	{
		if (g_swr)
			swr_free(&g_swr);
		if (g_video)
			avcodec_free_context(&g_video);
		if (g_audio)
			avcodec_free_context(&g_audio);
		if (g_format)
			avformat_close_input(&g_format);
		g_videoStream = -1;
		g_audioStream = -1;
		ClearBuffers();
		std::lock_guard<std::mutex> lock(g_queueMutex);
		g_pool.clear();
	}
} // namespace

bool ShouldUse(const char *path, char *reason, int reasonSize)
{
	InitFfmpeg();
	AVFormatContext *format = nullptr;
	if (avformat_open_input(&format, path, nullptr, nullptr) < 0)
	{
		snprintf(reason, reasonSize, "could not be read by FFmpeg");
		return false;
	}
	if (avformat_find_stream_info(format, nullptr) < 0)
	{
		snprintf(reason, reasonSize, "stream info could not be read");
		avformat_close_input(&format);
		return false;
	}

	bool soft = false;
	const char *container = format->iformat ? format->iformat->name : "?";
	if (!strstr(container, "mp4") && !strstr(container, "mov"))
	{
		snprintf(reason, reasonSize, "container %s", container);
		soft = true;
	}

	for (unsigned int i = 0; i < format->nb_streams && !soft; ++i)
	{
		const AVCodecParameters *p = format->streams[i]->codecpar;
		if (p->codec_type == AVMEDIA_TYPE_VIDEO)
		{
			if (p->codec_id != AV_CODEC_ID_H264)
			{
				snprintf(reason, reasonSize, "video codec %s", avcodec_get_name(p->codec_id));
				soft = true;
			}
			else if (p->profile != AV_PROFILE_H264_BASELINE && p->profile != AV_PROFILE_H264_CONSTRAINED_BASELINE &&
					 p->profile != AV_PROFILE_H264_MAIN)
			{
				snprintf(reason, reasonSize, "H.264 profile %d (AvPlayer shows no picture)", p->profile);
				soft = true;
			}
			else if (p->video_delay > 0)
			{
				snprintf(reason, reasonSize, "H.264 with B-frames (AvPlayer shows no picture)");
				soft = true;
			}
			else if (p->height > 1080)
			{
				snprintf(reason, reasonSize, "height %d above 1080", p->height);
				soft = true;
			}
		}
		else if (p->codec_type == AVMEDIA_TYPE_AUDIO && p->codec_id != AV_CODEC_ID_AAC)
		{
			snprintf(reason, reasonSize, "audio codec %s", avcodec_get_name(p->codec_id));
			soft = true;
		}
	}

	if (!soft)
		snprintf(reason, reasonSize, "H.264 Main/Baseline without B-frames, AAC: AvPlayer can play it");
	avformat_close_input(&format);
	return soft;
}

bool Open(const char *path, bool bgra)
{
	Stop();
	InitFfmpeg();

	g_bgra = bgra;
	g_state.store(SOFT_IDLE);
	g_paused.store(false);
	g_decodeDone.store(false);
	g_audioDone.store(false);
	g_soundStarted.store(false);
	g_samplesPlayed.store(0);
	g_audioBase.store(-1.0);
	g_seekTo.store(-1.0);
	g_width.store(0);
	g_height.store(0);
	g_pictures.store(0);
	g_dropped.store(0);
	g_wallStartUs = 0;
	g_pausedUs = 0;
	g_formatLogged = false;
	g_unsupportedLogged = false;

	if (avformat_open_input(&g_format, path, nullptr, nullptr) < 0)
	{
		ORBIS_ERROR("video (soft): %s could not be opened", path);
		g_state.store(SOFT_ERROR);
		return false;
	}
	if (avformat_find_stream_info(g_format, nullptr) < 0)
		ORBIS_WARN("video (soft): stream info incomplete for %s", path);

	g_startTime = g_format->start_time != AV_NOPTS_VALUE ? (double)g_format->start_time / AV_TIME_BASE : 0.0;
	g_videoStream = av_find_best_stream(g_format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
	g_audioStream = av_find_best_stream(g_format, AVMEDIA_TYPE_AUDIO, -1, g_videoStream, nullptr, 0);
	if (g_videoStream < 0)
	{
		ORBIS_ERROR("video (soft): %s has no video stream", path);
		FreeAll();
		g_state.store(SOFT_ERROR);
		return false;
	}

	g_video = OpenDecoder(g_videoStream, true);
	if (!g_video)
	{
		FreeAll();
		g_state.store(SOFT_ERROR);
		return false;
	}
	if (g_audioStream >= 0)
	{
		g_audio = OpenDecoder(g_audioStream, false);
		if (!g_audio)
			g_audioStream = -1;
	}

	const AVCodecParameters *vp = g_format->streams[g_videoStream]->codecpar;
	ORBIS_INFO("video (soft): FFmpeg %s, %s, video %s %dx%d, audio %s, %.1f s", av_version_info(), g_format->iformat->name,
		avcodec_get_name(vp->codec_id), vp->width, vp->height,
		g_audioStream >= 0 ? avcodec_get_name(g_format->streams[g_audioStream]->codecpar->codec_id) : "none",
		g_format->duration != AV_NOPTS_VALUE ? (double)g_format->duration / AV_TIME_BASE : 0.0);

	g_ring.assign(kRingFrames * 2, 0);
	g_ringRead = 0;
	g_ringFill = 0;

	if (g_audioStream >= 0)
	{
		g_port = sceAudioOutOpen(kUserSystem, kPortMain, 0, kGrain, kRate, kS16Stereo);
		if (g_port < 0)
			ORBIS_WARN("video (soft): audio port could not be opened (0x%08X), playing without sound", g_port);
	}

	g_openedUs = NowUs();
	g_run.store(true);
	g_state.store(SOFT_PLAYING);
	g_decodeStarted = pthread_create(&g_decodeThread, nullptr, DecodeThread, nullptr) == 0;
	g_audioStarted = pthread_create(&g_audioThread, nullptr, AudioThread, nullptr) == 0;
	if (!g_decodeStarted)
	{
		ORBIS_ERROR("video (soft): decode thread could not be started");
		Stop();
		g_state.store(SOFT_ERROR);
		return false;
	}
	return true;
}

int Frame(unsigned char *out, int capacity)
{
	if (g_state.load() != SOFT_PLAYING)
		return 0;

	const double clock = Clock();
	Picture chosen;
	bool have = false;
	bool empty = false;
	{
		std::lock_guard<std::mutex> lock(g_queueMutex);
		while (!g_queue.empty() && clock >= 0.0 && g_queue.front().time <= clock + 0.005)
		{
			if (have)
			{
				g_pool.push_back(std::move(chosen.pixels));
				g_dropped.fetch_add(1);
			}
			chosen = std::move(g_queue.front());
			g_queue.pop_front();
			have = true;
		}
		empty = g_queue.empty();
	}

	if (!have)
	{
		if (empty && g_decodeDone.load() && (g_audioStream < 0 || g_port < 0 || g_audioDone.load()))
		{
			ORBIS_INFO("video (soft): ended, %llu video packets, %llu pictures dropped to keep up", (unsigned long long)g_pictures.load(),
				(unsigned long long)g_dropped.load());
			g_state.store(SOFT_ENDED);
		}
		return 0;
	}

	const int width = g_width.load();
	const int height = g_height.load();
	int result = 0;
	if (out && capacity >= width * height * 4 && chosen.pixels.size() >= (size_t)width * height * 4)
	{
		memcpy(out, chosen.pixels.data(), (size_t)width * height * 4);
		result = 1;
	}

	std::lock_guard<std::mutex> lock(g_queueMutex);
	g_pool.push_back(std::move(chosen.pixels));
	return result;
}

int Probe()
{
	if (g_width.load() > 0)
		return 1;
	if (g_state.load() == SOFT_PLAYING && NowUs() - g_openedUs > kFirstPictureTimeoutUs)
	{
		ORBIS_ERROR("video (soft): no picture in %llu ms, ending the video", (unsigned long long)(kFirstPictureTimeoutUs / 1000));
		g_state.store(SOFT_ERROR);
	}
	return 0;
}

int Width()
{
	return g_width.load();
}

int Height()
{
	return g_height.load();
}

int State()
{
	return g_state.load();
}

void Pause()
{
	if (g_state.load() != SOFT_PLAYING)
		return;
	g_pauseStartUs = NowUs();
	g_paused.store(true);
	g_state.store(SOFT_PAUSED);
}

void Resume()
{
	if (g_state.load() != SOFT_PAUSED)
		return;
	g_pausedUs += NowUs() - g_pauseStartUs;
	g_paused.store(false);
	g_state.store(SOFT_PLAYING);
}

double TimeMs()
{
	const double clock = Clock();
	return clock > 0.0 ? clock * 1000.0 : 0.0;
}

void Seek(double milliseconds)
{
	if (g_state.load() == SOFT_PLAYING || g_state.load() == SOFT_PAUSED)
		g_seekTo.store(milliseconds > 0.0 ? milliseconds / 1000.0 : 0.0);
}

void SetVolume(float volume)
{
	g_volume.store(volume < 0.0f ? 0.0f : (volume > 1.0f ? 1.0f : volume));
}

void Stop()
{
	g_run.store(false);
	if (g_decodeStarted)
	{
		pthread_join(g_decodeThread, nullptr);
		g_decodeStarted = false;
	}
	if (g_audioStarted)
	{
		pthread_join(g_audioThread, nullptr);
		g_audioStarted = false;
	}
	if (g_port >= 0)
	{
		sceAudioOutClose(g_port);
		g_port = -1;
	}
	FreeAll();
	if (g_state.load() != SOFT_ERROR)
		g_state.store(SOFT_IDLE);
}
}
}
}
