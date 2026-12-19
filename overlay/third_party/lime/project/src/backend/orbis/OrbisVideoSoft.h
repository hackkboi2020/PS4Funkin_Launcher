// Funkin' Native - software video player (FFmpeg) for the Orbis backend.

#pragma once

namespace lime
{
namespace orbis
{
namespace softvideo
{
	// Same values as the State enum of OrbisVideo.cpp
	enum
	{
		SOFT_IDLE = 0,
		SOFT_PLAYING = 1,
		SOFT_PAUSED = 2,
		SOFT_ENDED = 3,
		SOFT_ERROR = -1
	};

	// true when the file should skip AvPlayer; reason says why
	bool ShouldUse(const char *path, char *reason, int reasonSize);

	bool Open(const char *path, bool bgra);
	int Frame(unsigned char *out, int capacity); // 1 when a new picture was written (width * height * 4 bytes)
	int Probe();                                 // 1 when the picture size is known
	int Width();
	int Height();
	int State();
	void Pause();
	void Resume();
	double TimeMs();
	void Seek(double milliseconds);
	void SetVolume(float volume);
	void Stop();
}
}
}
