/* OpenAL Soft extension stubs for OpenALBindings.cpp */

#define ORBIS_AL_INVALID_OPERATION 0xA004

void OrbisAudioSetError(int error);
void OrbisAudioSetPaused(int paused);

void alGenEffects(int count, unsigned int *ids) { (void)count; (void)ids; OrbisAudioSetError(ORBIS_AL_INVALID_OPERATION); }
void alDeleteEffects(int count, const unsigned int *ids) { (void)count; (void)ids; }
char alIsEffect(unsigned int id) { (void)id; return 0; }
void alEffecti(unsigned int id, int param, int value) { (void)id; (void)param; (void)value; }
void alEffectiv(unsigned int id, int param, const int *values) { (void)id; (void)param; (void)values; }
void alEffectf(unsigned int id, int param, float value) { (void)id; (void)param; (void)value; }
void alEffectfv(unsigned int id, int param, const float *values) { (void)id; (void)param; (void)values; }

void alGenFilters(int count, unsigned int *ids) { (void)count; (void)ids; OrbisAudioSetError(ORBIS_AL_INVALID_OPERATION); }
void alDeleteFilters(int count, const unsigned int *ids) { (void)count; (void)ids; }
void alFilteri(unsigned int id, int param, int value) { (void)id; (void)param; (void)value; }
void alFilterf(unsigned int id, int param, float value) { (void)id; (void)param; (void)value; }
void alGetFilteri(unsigned int id, int param, int *value) { (void)id; (void)param; if (value) *value = 0; OrbisAudioSetError(ORBIS_AL_INVALID_OPERATION); }

void alGenAuxiliaryEffectSlots(int count, unsigned int *ids)
{
	int i;
	for (i = 0; ids && i < count; i++) ids[i] = 0;
	OrbisAudioSetError(ORBIS_AL_INVALID_OPERATION);
}
void alDeleteAuxiliaryEffectSlots(int count, const unsigned int *ids) { (void)count; (void)ids; }
char alIsAuxiliaryEffectSlot(unsigned int id) { (void)id; return 0; }
void alAuxiliaryEffectSloti(unsigned int id, int param, int value) { (void)id; (void)param; (void)value; }
void alAuxiliaryEffectSlotiv(unsigned int id, int param, const int *values) { (void)id; (void)param; (void)values; }
void alAuxiliaryEffectSlotf(unsigned int id, int param, float value) { (void)id; (void)param; (void)value; }
void alAuxiliaryEffectSlotfv(unsigned int id, int param, const float *values) { (void)id; (void)param; (void)values; }

void alGetSourcedvSOFT(unsigned int source, int param, double *values) { (void)source; (void)param; if (values) values[0] = 0.0; OrbisAudioSetError(ORBIS_AL_INVALID_OPERATION); }

void alcDevicePauseSOFT(void *device) { (void)device; OrbisAudioSetPaused(1); }
void alcDeviceResumeSOFT(void *device) { (void)device; OrbisAudioSetPaused(0); }
char alcReopenDeviceSOFT(void *device, const char *name, const int *attributes) { (void)device; (void)name; (void)attributes; return 0; }
char alcEventControlSOFT(int count, const int *events, char enable) { (void)count; (void)events; (void)enable; return 0; }
void alcEventCallbackSOFT(void *callback, void *user) { (void)callback; (void)user; }
