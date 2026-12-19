#include "OrbisGpu.h"
#include "OrbisLog.h"

#include <orbis/libkernel.h>
#ifndef LIME_ORBIS_GNM
#include <orbis/Pigletv2VSH.h>
#endif
#include <orbis/SystemService.h>
#include <orbis/VideoOut.h>

#ifdef LIME_ORBIS_GNM
#include "ps4gl.h"
#else
#include <EGL/egl.h>
#endif
#include <GLES2/gl2.h>

#include <map>
#include <vector>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/stat.h>

extern "C" int OrbisLimeDlsym(int handle, const char *symbol, void **address) __asm__("sceKernelDlsym");
extern "C" int OrbisLimeAvailableDirectMemory(off_t start, off_t end, size_t alignment, off_t *physical, size_t *size) __asm__(
	"sceKernelAvailableDirectMemorySize");
extern "C" int OrbisLimeGetFlipStatus(int handle, OrbisVideoOutFlipStatus *status) __asm__("sceVideoOutGetFlipStatus");
extern "C" void OrbisLimeBlitFramebuffer(GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1,
	GLbitfield mask, GLenum filter) __asm__("glBlitFramebuffer");

// hxcpp GC and Lime's queue of collected GL objects
void __hxcpp_collect(bool inMajor);
namespace lime
{
	void gc_gl_run();
}

namespace lime
{
	namespace orbis
	{
#ifndef LIME_ORBIS_GNM
		namespace
		{
			const char *kConfigPath = "/data/FridayNative/gpu_config.txt";
			const uint64_t MB = 1024 * 1024;
			const int kMaxBuffers = 3;
			const size_t kDirectAlignment = 0x200000;
			const uint32_t kPixelFormatA8B8G8R8Srgb = 0x80002200;
			const uint32_t kTilingLinear = 1;
			const int kFlipVsync = 1;

			const EGLint kOpenGlEs3Bit = 0x40;
			const GLenum kReadFramebuffer = 0x8CA8;
			const GLenum kDrawFramebuffer = 0x8CA9;
			const GLenum kDepth24Stencil8 = 0x88F0;
			const GLenum kStencilIndex8 = 0x8D48;

			struct GpuConfig
			{
				// no flexible memory flag: large atlases need the 512 MB video pool
				uint32_t flags = ORBIS_PGL_FLAGS_USE_COMPOSITE_EXT | 0x60;
				int processOrder = 1;
				uint64_t systemShared = 128 * MB;
				uint64_t videoShared = 512 * MB;
				uint64_t flexible = 170 * MB;
				uint64_t drawCommandBuffer = 1 * MB;
				uint64_t lcueResourceBuffer = 1 * MB;
				int buffers = 3;
				int stencil = -1;
				int depth = -1;
				int blit = 1;
			};

			uint64_t ParseSize(const char *text)
			{
				char *end = nullptr;
				uint64_t value = strtoull(text, &end, 0);

				if (end && (*end == 'M' || *end == 'm'))
				{
					value *= MB;
				}
				else if (end && (*end == 'K' || *end == 'k'))
				{
					value *= 1024;
				}

				return value;
			}

			GpuConfig LoadConfig()
			{
				GpuConfig config;
				FILE *file = fopen(kConfigPath, "r");

				if (!file)
				{
					return config;
				}

				char line[256];

				while (fgets(line, sizeof(line), file))
				{
					char *hash = strchr(line, '#');
					if (hash) *hash = 0;

					char *equals = strchr(line, '=');
					if (!equals) continue;
					*equals = 0;

					char *key = line;
					char *value = equals + 1;
					while (*key == ' ' || *key == '\t') ++key;
					for (char *end = key + strlen(key); end > key && (end[-1] == ' ' || end[-1] == '\t'); --end) end[-1] = 0;
					while (*value == ' ' || *value == '\t') ++value;
					for (char *end = value + strlen(value); end > value && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n'); --end) end[-1] = 0;

					if (!*key || !*value) continue;

					if (!strcmp(key, "flags")) config.flags = (uint32_t)ParseSize(value);
					else if (!strcmp(key, "process_order")) config.processOrder = (int)ParseSize(value);
					else if (!strcmp(key, "system_shared")) config.systemShared = ParseSize(value);
					else if (!strcmp(key, "video_shared")) config.videoShared = ParseSize(value);
					else if (!strcmp(key, "flexible")) config.flexible = ParseSize(value);
					else if (!strcmp(key, "draw_command_buffer")) config.drawCommandBuffer = ParseSize(value);
					else if (!strcmp(key, "lcue_resource_buffer")) config.lcueResourceBuffer = ParseSize(value);
					else if (!strcmp(key, "buffers")) config.buffers = (int)ParseSize(value);
					else if (!strcmp(key, "stencil")) config.stencil = (int)ParseSize(value);
					else if (!strcmp(key, "depth")) config.depth = (int)ParseSize(value);
					else if (!strcmp(key, "blit")) config.blit = (int)ParseSize(value);
					else ORBIS_WARN("gpu_config: unknown key '%s' ignored", key);
				}

				fclose(file);
				ORBIS_INFO("%s loaded", kConfigPath);

				if (config.buffers < 2) config.buffers = 2;
				if (config.buffers > kMaxBuffers) config.buffers = kMaxBuffers;
				return config;
			}

			const char *g_sandbox = nullptr;
			uint64_t g_shrinkAbove = 160 * MB;
			int g_piglet = -1;
			int g_width = 0;
			int g_height = 0;
			EGLDisplay g_display = EGL_NO_DISPLAY;
			EGLSurface g_surface = EGL_NO_SURFACE;
			EGLContext g_context = EGL_NO_CONTEXT;
			OrbisPglWindow g_window = {0, 1920, 1080};

			typedef void (*TexImageResourceFn)(GLenum target, const void *resource, GLsizei size);

			int g_video = -1;
			OrbisKernelEqueue g_flipQueue;
			int g_bufferCount = 0;
			void *g_buffers[kMaxBuffers] = {nullptr, nullptr, nullptr};
			GLuint g_displayTextures[kMaxBuffers] = {0, 0, 0};
			GLuint g_displayFramebuffers[kMaxBuffers] = {0, 0, 0};
			int g_current = 0;
			int64_t g_flipCount = 0;

			GLuint g_sceneTexture = 0;
			GLuint g_sceneDepthStencil = 0;
			GLuint g_sceneDepth = 0;
			GLuint g_sceneStencil = 0;
			GLuint g_sceneFramebuffer = 0;
			bool g_blit = false;

			uint64_t g_statFrames = 0;
			uint64_t g_statPresent = 0;
			uint64_t g_statWait = 0;
			uint64_t g_statStart = 0;

			int LoadModule(const char *name)
			{
				char path[256] = {0};
				int startResult = 0;

				if (g_sandbox && g_sandbox[0])
				{
					snprintf(path, sizeof(path), "/%s/common/lib/%s", g_sandbox, name);
				}
				else
				{
					snprintf(path, sizeof(path), "/system/common/lib/%s", name);
				}

				int handle = sceKernelLoadStartModule(path, 0, NULL, 0, NULL, &startResult);

				if (handle < 0)
				{
					snprintf(path, sizeof(path), "/app0/sce_module/%s", name);
					handle = sceKernelLoadStartModule(path, 0, NULL, 0, NULL, &startResult);
				}

				if (handle >= 0)
				{
					ORBIS_INFO("module %s: handle %d", name, handle);
				}
				else
				{
					ORBIS_WARN("module %s: not found (0x%08X)", name, handle);
				}

				return handle;
			}

			void HideSplashScreen()
			{
				const int handle = LoadModule("libSceSystemService.sprx");
				void *address = nullptr;

				if (handle >= 0 && OrbisLimeDlsym(handle, "sceSystemServiceHideSplashScreen", &address) == 0 && address)
				{
					ORBIS_INFO("splash screen hidden: 0x%08X", reinterpret_cast<int (*)()>(address)());
				}
			}

			size_t LogDirectMemory(const char *when)
			{
				off_t physical = 0;
				size_t available = 0;
				const int rc = OrbisLimeAvailableDirectMemory(0, sceKernelGetDirectMemorySize(), 0, &physical, &available);
				ORBIS_INFO("direct memory %s: largest free block %zu MB (0x%08X), total %zu MB", when, available / MB, rc,
					(size_t)(sceKernelGetDirectMemorySize() / MB));
				return rc == 0 ? available : 0;
			}

			void FitPigletMemory(GpuConfig &gpu, size_t available)
			{
				const uint64_t reserve = 32 * MB;
				const uint64_t minimumVideo = 128 * MB;
				const uint64_t minimumSystem = 64 * MB;

				if (available == 0 || gpu.systemShared + gpu.videoShared + reserve <= available)
				{
					return;
				}

				const uint64_t budget = available > reserve ? available - reserve : 0;
				const uint64_t requestedSystem = gpu.systemShared;
				const uint64_t requestedVideo = gpu.videoShared;

				if (gpu.systemShared < budget)
				{
					const uint64_t video = (budget - gpu.systemShared) & ~(MB - 1);
					gpu.videoShared = video < minimumVideo ? minimumVideo : video;
				}

				if (gpu.systemShared + gpu.videoShared > budget && budget > gpu.videoShared)
				{
					const uint64_t system = (budget - gpu.videoShared) & ~(MB - 1);
					gpu.systemShared = system < minimumSystem ? minimumSystem : system;
				}

				ORBIS_WARN("Piglet memory reduced to fit %zu MB free: system %lluM -> %lluM, video %lluM -> %lluM", available / MB,
					(unsigned long long)(requestedSystem / MB), (unsigned long long)(gpu.systemShared / MB), (unsigned long long)(requestedVideo / MB),
					(unsigned long long)(gpu.videoShared / MB));
			}

			bool EglFail(const char *call)
			{
				ORBIS_ERROR("%s failed: 0x%04X", call, eglGetError());
				return false;
			}

			// "gd" package diagnostics: tries other Piglet settings until eglGetDisplay works
			EGLDisplay ProbePigletConfigurations(OrbisPglConfig base)
			{
				size_t flexible = 0;
				// libkernel.h declares this with a size_t value; the system call writes the size through a pointer
				const int flexibleRc = reinterpret_cast<int (*)(size_t *)>(&sceKernelAvailableFlexibleMemorySize)(&flexible);
				ORBIS_WARN("piglet probe: sandbox \"%s\", flexible memory available %zu MB (0x%08X), direct memory %zu MB", g_sandbox ? g_sandbox : "",
					flexible / MB, flexibleRc, (size_t)(sceKernelGetDirectMemorySize() / MB));

				const char *modules[] = {"libScePigletv2VSH.sprx", "libScePigletv2ULT.sprx", "libScePigletv2.sprx", "libScePiglet.sprx"};
				for (const char *name : modules)
				{
					char path[256];
					snprintf(path, sizeof(path), "/%s/common/lib/%s", g_sandbox && g_sandbox[0] ? g_sandbox : "system", name);
					struct stat st;
					const int rc = stat(path, &st);
					ORBIS_WARN("piglet probe: %s %s", path, rc == 0 ? "present" : "absent");
				}

				struct Variant
				{
					uint32_t flags;
					uint8_t order;
					uint64_t system;
					uint64_t video;
					uint64_t flexible;
				};
				const Variant variants[] = {
					{0x68, 1, 64 * MB, 256 * MB, 170 * MB},
					{0x68, 0, 128 * MB, 512 * MB, 170 * MB},
					{0x60, 1, 128 * MB, 512 * MB, 170 * MB},
					{0x08, 1, 128 * MB, 512 * MB, 170 * MB},
					{0x00, 1, 128 * MB, 512 * MB, 170 * MB},
					{0x88, 1, 128 * MB, 256 * MB, 448 * MB},
					{0x80, 1, 64 * MB, 128 * MB, 128 * MB},
				};

				for (const Variant &v : variants)
				{
					OrbisPglConfig cfg = base;
					cfg.flags = v.flags;
					cfg.processOrder = v.order;
					cfg.systemSharedMemorySize = v.system;
					cfg.videoSharedMemorySize = v.video;
					cfg.maxMappedFlexibleMemory = v.flexible;

					const bool accepted = scePigletSetConfigurationVSH(&cfg);
					EGLDisplay display = accepted ? eglGetDisplay(EGL_DEFAULT_DISPLAY) : EGL_NO_DISPLAY;
					ORBIS_WARN("piglet probe: flags 0x%X order %d system %lluM video %lluM flexible %lluM -> config %s, display %s (0x%04X)", v.flags,
						v.order, (unsigned long long)(v.system / MB), (unsigned long long)(v.video / MB), (unsigned long long)(v.flexible / MB),
						accepted ? "accepted" : "rejected", display != EGL_NO_DISPLAY ? "OK" : "none", eglGetError());

					if (display != EGL_NO_DISPLAY)
					{
						ORBIS_WARN("piglet probe: using this configuration (put it in gpu_config.txt to make it permanent)");
						return display;
					}
				}

				return EGL_NO_DISPLAY;
			}

			bool InitPiglet(const GpuConfig &gpu)
			{
				g_piglet = LoadModule("libScePigletv2VSH.sprx");

				if (g_piglet < 0)
				{
					ORBIS_ERROR("Piglet module is required");
					return false;
				}

				LoadModule("libScePrecompiledShaders.sprx");
				ORBIS_INFO("OrbisGpu: texture retry v10 (halves uploads above 4096 or out of video memory; render targets keep their size; scaled sub-image updates; collects garbage textures when video memory is full; uploads above 160 MB stored at half size), gd probe");

				OrbisPglConfig cfg;
				memset(&cfg, 0, sizeof(cfg));
				cfg.size = sizeof(OrbisPglConfig);
				cfg.flags = gpu.flags;
				cfg.processOrder = (uint8_t)gpu.processOrder;
				cfg.systemSharedMemorySize = gpu.systemShared;
				cfg.videoSharedMemorySize = gpu.videoShared;
				cfg.maxMappedFlexibleMemory = gpu.flexible;
				cfg.drawCommandBufferSize = (uint32_t)gpu.drawCommandBuffer;
				cfg.lcueResourceBufferSize = (uint32_t)gpu.lcueResourceBuffer;
				cfg.dbgPosCmd_0x40 = g_width;
				cfg.dbgPosCmd_0x44 = g_height;
				cfg.unk_0x5C = 2;

				ORBIS_INFO("piglet config: flags 0x%X, process order %d, system %lluM, video %lluM, flexible %lluM", gpu.flags, gpu.processOrder,
					(unsigned long long)(gpu.systemShared / MB), (unsigned long long)(gpu.videoShared / MB), (unsigned long long)(gpu.flexible / MB));

				const bool accepted = scePigletSetConfigurationVSH(&cfg);
				if (!accepted)
				{
					ORBIS_ERROR("scePigletSetConfigurationVSH rejected the configuration");
				}

				g_display = accepted ? eglGetDisplay(EGL_DEFAULT_DISPLAY) : EGL_NO_DISPLAY;

				if (g_display == EGL_NO_DISPLAY)
				{
					if (accepted)
						EglFail("eglGetDisplay");
					g_display = ProbePigletConfigurations(cfg);
				}

				if (g_display == EGL_NO_DISPLAY)
				{
					ORBIS_ERROR("no Piglet configuration produced a display");
					return false;
				}

				EGLint major = 0;
				EGLint minor = 0;

				if (!eglInitialize(g_display, &major, &minor))
					return EglFail("eglInitialize");
				if (!eglBindAPI(EGL_OPENGL_ES_API))
					return EglFail("eglBindAPI");

				eglSwapInterval(g_display, 0);

				EGLConfig config;
				EGLint clientVersion = 3;

				for (; clientVersion >= 2; --clientVersion)
				{
					const EGLint renderable = clientVersion == 3 ? kOpenGlEs3Bit : EGL_OPENGL_ES2_BIT;
					const EGLint attribs[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 0, EGL_STENCIL_SIZE, 0,
						EGL_RENDERABLE_TYPE, renderable, EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_NONE};
					EGLint count = 0;

					if (eglChooseConfig(g_display, attribs, &config, 1, &count) && count > 0)
					{
						break;
					}

					ORBIS_WARN("no EGL config for OpenGL ES %d (0x%04X)", clientVersion, eglGetError());
				}

				if (clientVersion < 2)
					return EglFail("eglChooseConfig");

				const EGLint surfaceAttribs[] = {EGL_RENDER_BUFFER, EGL_BACK_BUFFER, EGL_NONE};
				g_surface = eglCreateWindowSurface(g_display, config, &g_window, surfaceAttribs);

				if (g_surface == EGL_NO_SURFACE)
					return EglFail("eglCreateWindowSurface");

				for (; clientVersion >= 2 && g_context == EGL_NO_CONTEXT; --clientVersion)
				{
					const EGLint contextAttribs[] = {EGL_CONTEXT_CLIENT_VERSION, clientVersion, EGL_NONE};
					g_context = eglCreateContext(g_display, config, EGL_NO_CONTEXT, contextAttribs);

					if (g_context == EGL_NO_CONTEXT)
					{
						ORBIS_WARN("eglCreateContext(OpenGL ES %d) failed: 0x%04X", clientVersion, eglGetError());
					}
					else
					{
						ORBIS_INFO("OpenGL ES %d context created", clientVersion);
					}
				}

				if (g_context == EGL_NO_CONTEXT)
					return EglFail("eglCreateContext");

				if (!eglMakeCurrent(g_display, g_surface, g_surface, g_context))
					return EglFail("eglMakeCurrent");

				ORBIS_INFO("EGL %d.%d, GL %s | %s", major, minor, (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION));
				return true;
			}

			bool OpenVideoOut(int buffers)
			{
				g_video = sceVideoOutOpen(0xFF, 0, 0, NULL);

				if (g_video < 0)
				{
					ORBIS_ERROR("sceVideoOutOpen failed: 0x%08X", g_video);
					return false;
				}

				int rc = sceKernelCreateEqueue(&g_flipQueue, "lime flip queue");

				if (rc == 0)
				{
					rc = sceVideoOutAddFlipEvent(g_flipQueue, g_video, NULL);
				}

				if (rc != 0)
				{
					ORBIS_ERROR("flip event queue failed: 0x%08X", rc);
					return false;
				}

				const size_t frameSize = (size_t)g_width * g_height * 4;
				const size_t total = (frameSize * buffers + kDirectAlignment - 1) & ~(kDirectAlignment - 1);
				off_t physical = 0;
				rc = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), total, kDirectAlignment, 3, &physical);

				if (rc < 0)
				{
					ORBIS_ERROR("sceKernelAllocateDirectMemory(%zu MB) failed: 0x%08X, direct memory size %zu MB", total / MB, rc,
						(size_t)(sceKernelGetDirectMemorySize() / MB));
					return false;
				}

				void *memory = nullptr;
				rc = sceKernelMapDirectMemory(&memory, total, 0x33, 0, physical, kDirectAlignment);

				if (rc < 0 || !memory)
				{
					ORBIS_ERROR("sceKernelMapDirectMemory failed: 0x%08X", rc);
					return false;
				}

				for (int i = 0; i < buffers; ++i)
				{
					g_buffers[i] = (uint8_t *)memory + frameSize * i;
					memset(g_buffers[i], 0, frameSize);
				}

				OrbisVideoOutBufferAttribute attribute;
				memset(&attribute, 0, sizeof(attribute));
				sceVideoOutSetBufferAttribute(&attribute, kPixelFormatA8B8G8R8Srgb, kTilingLinear, 0, g_width, g_height, g_width);
				rc = sceVideoOutRegisterBuffers(g_video, 0, g_buffers, buffers, &attribute);

				if (rc < 0)
				{
					ORBIS_ERROR("sceVideoOutRegisterBuffers failed: 0x%08X", rc);
					return false;
				}

				sceVideoOutSetFlipRate(g_video, 0);
				g_bufferCount = buffers;
				ORBIS_INFO("VideoOut: %d buffers of %dx%d A8B8G8R8 linear, %zu MB direct memory at %p", buffers, g_width, g_height, total / MB, memory);
				return true;
			}

			bool CreateDisplayTargets()
			{
				TexImageResourceFn texImageResource = (TexImageResourceFn)eglGetProcAddress("glTexImageResourceSCE");

				if (!texImageResource)
				{
					ORBIS_ERROR("glTexImageResourceSCE not available");
					return false;
				}

				for (int i = 0; i < g_bufferCount; ++i)
				{
					const uint64_t address = (uint64_t)g_buffers[i];
					uint32_t words[8] = {0, 0, 0, 0, 0, 0, 0, 0};
					words[0] = (uint32_t)(address >> 8);
					words[1] = (uint32_t)((address >> 40) & 0xFF) | (10u << 20);
					words[2] = (uint32_t)(g_width - 1) | ((uint32_t)(g_height - 1) << 14);
					words[3] = 4u | (5u << 3) | (6u << 6) | (7u << 9) | (8u << 20) | (9u << 28);
					words[4] = (uint32_t)(g_width - 1) << 13;

					glGenTextures(1, &g_displayTextures[i]);
					glBindTexture(GL_TEXTURE_2D, g_displayTextures[i]);
					texImageResource(GL_TEXTURE_2D, words, sizeof(words));
					GLenum error = glGetError();
					glBindTexture(GL_TEXTURE_2D, 0);

					if (error != GL_NO_ERROR)
					{
						ORBIS_ERROR("display buffer %d: glTexImageResourceSCE 0x%04X", i, error);
						return false;
					}

					glGenFramebuffers(1, &g_displayFramebuffers[i]);
					glBindFramebuffer(GL_FRAMEBUFFER, g_displayFramebuffers[i]);
					glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_displayTextures[i], 0);
					const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);

					if (status != GL_FRAMEBUFFER_COMPLETE)
					{
						ORBIS_ERROR("display buffer %d: framebuffer status 0x%04X", i, status);
						return false;
					}
				}

				ORBIS_INFO("display targets: %d framebuffers over VideoOut memory", g_bufferCount);
				return true;
			}

			void AttachDepthStencil(GLuint framebuffer, int depthBits, int stencilBits)
			{
				if (depthBits <= 0 && stencilBits <= 0)
				{
					return;
				}

				glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);

				if (g_sceneDepthStencil)
				{
					glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, g_sceneDepthStencil);
					glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g_sceneDepthStencil);
					return;
				}

				if (g_sceneDepth)
					glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, g_sceneDepth);
				if (g_sceneStencil)
					glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g_sceneStencil);
			}

			void CreateDepthStencil(GLuint framebuffer, int depthBits, int stencilBits)
			{
				if (depthBits <= 0 && stencilBits <= 0)
				{
					return;
				}

				glGenRenderbuffers(1, &g_sceneDepthStencil);
				glBindRenderbuffer(GL_RENDERBUFFER, g_sceneDepthStencil);
				glRenderbufferStorage(GL_RENDERBUFFER, kDepth24Stencil8, g_width, g_height);

				if (glGetError() == GL_NO_ERROR)
				{
					AttachDepthStencil(framebuffer, depthBits, stencilBits);

					if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
					{
						ORBIS_INFO("depth/stencil: packed D24S8 renderbuffer");
						return;
					}
				}

				ORBIS_WARN("packed D24S8 unavailable, trying separate depth and stencil");
				glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
				glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, 0);
				glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
				glDeleteRenderbuffers(1, &g_sceneDepthStencil);
				g_sceneDepthStencil = 0;
				glGetError();

				if (depthBits > 0)
				{
					glGenRenderbuffers(1, &g_sceneDepth);
					glBindRenderbuffer(GL_RENDERBUFFER, g_sceneDepth);
					glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, g_width, g_height);
				}

				if (stencilBits > 0)
				{
					glGenRenderbuffers(1, &g_sceneStencil);
					glBindRenderbuffer(GL_RENDERBUFFER, g_sceneStencil);
					glRenderbufferStorage(GL_RENDERBUFFER, kStencilIndex8, g_width, g_height);
				}

				AttachDepthStencil(framebuffer, depthBits, stencilBits);
				const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);

				if (status == GL_FRAMEBUFFER_COMPLETE)
				{
					ORBIS_INFO("depth/stencil: separate renderbuffers (depth %d, stencil %d)", g_sceneDepth != 0, g_sceneStencil != 0);
					return;
				}

				ORBIS_WARN("separate depth/stencil incomplete (0x%04X), rendering without them", status);
				glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
				glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, 0);
				glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
				if (g_sceneDepth) glDeleteRenderbuffers(1, &g_sceneDepth);
				if (g_sceneStencil) glDeleteRenderbuffers(1, &g_sceneStencil);
				g_sceneDepth = 0;
				g_sceneStencil = 0;
				glGetError();
			}

			bool CreateScene(int depthBits, int stencilBits)
			{
				glGenTextures(1, &g_sceneTexture);
				glBindTexture(GL_TEXTURE_2D, g_sceneTexture);
				glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_width, g_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
				glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
				glBindTexture(GL_TEXTURE_2D, 0);

				glGenFramebuffers(1, &g_sceneFramebuffer);
				glBindFramebuffer(GL_FRAMEBUFFER, g_sceneFramebuffer);
				glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_sceneTexture, 0);
				const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);

				if (status != GL_FRAMEBUFFER_COMPLETE)
				{
					ORBIS_WARN("scene framebuffer status 0x%04X", status);
					return false;
				}

				CreateDepthStencil(g_sceneFramebuffer, depthBits, stencilBits);
				return true;
			}

			GLenum g_blitError = GL_NO_ERROR;

			bool BlitScene(int target)
			{
				while (glGetError() != GL_NO_ERROR)
				{
				}

				glBindFramebuffer(kReadFramebuffer, g_sceneFramebuffer);
				glBindFramebuffer(kDrawFramebuffer, g_displayFramebuffers[target]);
				OrbisLimeBlitFramebuffer(0, 0, g_width, g_height, 0, g_height, g_width, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
				g_blitError = glGetError();
				return g_blitError == GL_NO_ERROR;
			}

			bool ProbeBlit()
			{
				glGetError();
				glBindFramebuffer(GL_FRAMEBUFFER, g_sceneFramebuffer);
				glViewport(0, 0, g_width, g_height);
				glDisable(GL_SCISSOR_TEST);
				glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
				glClear(GL_COLOR_BUFFER_BIT);
				glScissor(0, 0, 64, 64);
				glEnable(GL_SCISSOR_TEST);
				glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
				glClear(GL_COLOR_BUFFER_BIT);
				glDisable(GL_SCISSOR_TEST);

				const bool ok = BlitScene(0);
				glFinish();

				const uint32_t *pixels = (const uint32_t *)g_buffers[0];
				const uint32_t topLeft = pixels[(size_t)8 * g_width + 8];
				const uint32_t bottomLeft = pixels[(size_t)(g_height - 8) * g_width + 8];
				ORBIS_INFO("blit probe: %s, memory top-left 0x%08X, bottom-left 0x%08X", ok ? "no GL error" : "GL error", topLeft, bottomLeft);

				memset(g_buffers[0], 0, (size_t)g_width * g_height * 4);
				return ok && bottomLeft == 0xFFFFFFFF && topLeft != 0xFFFFFFFF;
			}

			void WaitForFreeBuffer()
			{
				for (int guard = 0; guard < 8; ++guard)
				{
					OrbisVideoOutFlipStatus status;
					memset(&status, 0, sizeof(status));

					if (OrbisLimeGetFlipStatus(g_video, &status) != 0 || status.numFlipPending <= g_bufferCount - 2)
					{
						return;
					}

					OrbisKernelEvent event;
					int count = 0;
					sceKernelWaitEqueue(g_flipQueue, &event, 1, &count, NULL);
				}
			}

		} // namespace

		bool GpuInit(int width, int height, bool stencil, bool depth)
		{
			if (g_display != EGL_NO_DISPLAY)
			{
				return true;
			}

			if (width != 1920 || height != 1080)
			{
				ORBIS_INFO("window %dx%d requested, rendering at 1920x1080", width, height);
			}

			g_width = 1920;
			g_height = 1080;
			g_sandbox = sceKernelGetFsSandboxRandomWord();

			GpuConfig gpu = LoadConfig();

			LogDirectMemory("at start");

			if (!OpenVideoOut(gpu.buffers))
			{
				return false;
			}

			FitPigletMemory(gpu, LogDirectMemory("after VideoOut"));
			const bool piglet = InitPiglet(gpu);
			LogDirectMemory(piglet ? "after Piglet" : "after failed Piglet init");

			if (!piglet || !CreateDisplayTargets())
			{
				return false;
			}

			const int stencilBits = gpu.stencil >= 0 ? gpu.stencil : (stencil ? 8 : 0);
			const int depthBits = gpu.depth >= 0 ? gpu.depth : (depth ? 24 : 0);

			g_blit = gpu.blit != 0 && CreateScene(depthBits, stencilBits) && ProbeBlit();

			if (g_blit)
			{
				ORBIS_INFO("presentation: scene framebuffer, flipped blit into VideoOut buffers");
			}
			else
			{
				ORBIS_WARN("presentation: direct rendering into VideoOut buffers (image is upside down)");

				if (!g_sceneDepthStencil && !g_sceneDepth && !g_sceneStencil && g_displayFramebuffers[0])
				{
					CreateDepthStencil(g_displayFramebuffers[0], depthBits, stencilBits);
				}

				for (int i = 1; i < g_bufferCount; ++i)
				{
					AttachDepthStencil(g_displayFramebuffers[i], depthBits, stencilBits);
				}
			}

			glBindFramebuffer(GL_FRAMEBUFFER, GpuDefaultFramebuffer());
			glViewport(0, 0, g_width, g_height);
			glDisable(GL_DEPTH_TEST);
			glDisable(GL_SCISSOR_TEST);
			glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
			glClear(GL_COLOR_BUFFER_BIT);
			glGetError();

			HideSplashScreen();
			g_statStart = sceKernelGetProcessTime();
			return true;
		}

		void GpuShutdown()
		{
			if (g_display == EGL_NO_DISPLAY)
			{
				return;
			}

			glFinish();
			eglMakeCurrent(g_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);

			if (g_context != EGL_NO_CONTEXT)
				eglDestroyContext(g_display, g_context);
			if (g_surface != EGL_NO_SURFACE)
				eglDestroySurface(g_display, g_surface);

			eglTerminate(g_display);
			g_context = EGL_NO_CONTEXT;
			g_surface = EGL_NO_SURFACE;
			g_display = EGL_NO_DISPLAY;

			if (g_video >= 0)
			{
				sceVideoOutClose(g_video);
				g_video = -1;
			}

			ORBIS_INFO("GPU released after %llu presented frames", (unsigned long long)g_flipCount);
		}

		bool GpuSwap()
		{
			if (g_display == EGL_NO_DISPLAY || g_video < 0)
			{
				return false;
			}

			const uint64_t start = sceKernelGetProcessTime();
			GLint previous = 0;
			glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous);

			if (g_blit)
			{
				const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
				GLboolean mask[4] = {GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
				glGetBooleanv(GL_COLOR_WRITEMASK, mask);
				glDisable(GL_SCISSOR_TEST);
				glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

				if (!BlitScene(g_current) && g_flipCount < 3)
				{
					ORBIS_WARN("frame %lld: blit reported GL error 0x%04X", (long long)g_flipCount, g_blitError);
				}

				glColorMask(mask[0], mask[1], mask[2], mask[3]);

				if (scissor)
				{
					glEnable(GL_SCISSOR_TEST);
				}
			}

			glFinish();
			const int presented = g_current;
			const int rc = sceVideoOutSubmitFlip(g_video, presented, kFlipVsync, g_flipCount);

			if (rc != 0 && g_flipCount < 3)
			{
				ORBIS_WARN("sceVideoOutSubmitFlip(%d): 0x%08X", presented, rc);
			}

			++g_flipCount;
			g_current = (g_current + 1) % g_bufferCount;

			const uint64_t beforeWait = sceKernelGetProcessTime();
			WaitForFreeBuffer();
			const uint64_t end = sceKernelGetProcessTime();

			if (g_blit)
			{
				glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)previous);
			}
			else
			{
				const bool wasDisplay = (GLuint)previous == g_displayFramebuffers[presented];
				glBindFramebuffer(GL_FRAMEBUFFER, wasDisplay ? g_displayFramebuffers[g_current] : (GLuint)previous);
			}

			g_statFrames++;
			g_statPresent += beforeWait - start;
			g_statWait += end - beforeWait;

			if (g_flipCount <= 3 || end - g_statStart >= 10000000)
			{
				ORBIS_INFO("present: %llu frames in %.1f s, blit+finish %.2f ms, wait %.2f ms per frame", (unsigned long long)g_statFrames,
					(double)(end - g_statStart) / 1000000.0, (double)g_statPresent / g_statFrames / 1000.0, (double)g_statWait / g_statFrames / 1000.0);

				if (g_flipCount > 3)
				{
					GpuTexturesReport();
					g_statFrames = 0;
					g_statPresent = 0;
					g_statWait = 0;
					g_statStart = end;
				}
			}

			return true;
		}

		bool GpuSetSwapInterval(int interval)
		{
			static bool reported = false;

			if (!reported)
			{
				reported = true;
				ORBIS_INFO("vsync %s requested; VideoOut flips always wait for vblank", interval != 0 ? "on" : "off");
			}

			return g_display != EGL_NO_DISPLAY;
		}

		unsigned int GpuDefaultFramebuffer()
		{
			if (g_blit)
			{
				return g_sceneFramebuffer;
			}

			return g_bufferCount > 0 ? g_displayFramebuffers[g_current] : 0;
		}
#else // LIME_ORBIS_GNM
		// PS4GL_GNM (MIT): OpenGL ES style driver on GNM, owns VideoOut and presentation
		namespace
		{
			const char *kConfigPath = "/data/FridayNative/gpu_config.txt";
			const uint64_t MB = 1024 * 1024;
			const uint64_t kDefaultVideoPool = 1024 * MB;

			bool g_ready = false;
			uint64_t g_shrinkAbove = 768 * MB;
			int g_width = 0;
			int g_height = 0;
			int64_t g_flipCount = 0;
			uint64_t g_videoPool = kDefaultVideoPool;

			uint64_t g_statFrames = 0;
			uint64_t g_statPresent = 0;
			uint64_t g_statStart = 0;

			// gpu_config.txt: gnm_video_pool = 1536M
			void LoadGnmConfig()
			{
				FILE *file = fopen(kConfigPath, "r");
				if (!file) return;

				char line[256];
				while (fgets(line, sizeof(line), file))
				{
					char *hash = strchr(line, '#');
					if (hash) *hash = 0;
					char *equals = strchr(line, '=');
					if (!equals) continue;
					*equals = 0;

					char *key = line;
					while (*key == ' ' || *key == '\t') ++key;
					for (char *end = key + strlen(key); end > key && (end[-1] == ' ' || end[-1] == '\t'); --end) end[-1] = 0;
					if (strcmp(key, "gnm_video_pool") != 0) continue;

					char *unit = nullptr;
					uint64_t value = strtoull(equals + 1, &unit, 0);
					while (unit && (*unit == ' ' || *unit == '\t')) ++unit;
					if (unit && (*unit == 'M' || *unit == 'm')) value *= MB;
					if (value >= 256 * MB) g_videoPool = value;
				}

				fclose(file);
			}
		} // namespace

		bool GpuInit(int width, int height, bool stencil, bool depth)
		{
			if (g_ready)
			{
				return true;
			}

			if (width != 1920 || height != 1080)
			{
				ORBIS_INFO("window %dx%d requested, rendering at 1920x1080", width, height);
			}

			LoadGnmConfig();

			if (ps4glInit((size_t)g_videoPool) != 1)
			{
				ORBIS_ERROR("ps4glInit(%llu MB) failed, see /data/ps4gl/log.txt", (unsigned long long)(g_videoPool / MB));
				return false;
			}

			g_ready = true;
			g_width = 1920;
			g_height = 1080;
			// halve large images only when the pool is nearly full
			g_shrinkAbove = g_videoPool > 512 * MB ? g_videoPool - 256 * MB : g_videoPool / 2;

			ORBIS_INFO("GPU: PS4GL_GNM, video pool %llu MB, %s, GL %s | %s", (unsigned long long)(g_videoPool / MB),
				ps4glIsProMode() ? "PS4 Pro mode" : "base mode", (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION));
			ORBIS_INFO("presentation: PS4GL_GNM default framebuffer, stencil %s, depth %s (stencil is not supported by the driver)",
				stencil ? "requested" : "off", depth ? "requested" : "off");

			glBindFramebuffer(GL_FRAMEBUFFER, 0);
			glViewport(0, 0, g_width, g_height);
			glDisable(GL_DEPTH_TEST);
			glDisable(GL_SCISSOR_TEST);
			glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
			glClear(GL_COLOR_BUFFER_BIT);
			glGetError();

			ORBIS_INFO("OrbisGpu: texture retry v10 on PS4GL_GNM (images above %llu MB live stored at half size)",
				(unsigned long long)(g_shrinkAbove / MB));
			g_statStart = sceKernelGetProcessTime();
			return true;
		}

		void GpuShutdown()
		{
			if (g_ready)
			{
				ORBIS_INFO("GPU released after %llu presented frames", (unsigned long long)g_flipCount);
			}
		}

		bool GpuSwap()
		{
			if (!g_ready)
			{
				return false;
			}

			const uint64_t start = sceKernelGetProcessTime();
			ps4glSwapBuffers();
			const uint64_t end = sceKernelGetProcessTime();
			++g_flipCount;

			g_statFrames++;
			g_statPresent += end - start;

			if (g_flipCount <= 3 || end - g_statStart >= 10000000)
			{
				ORBIS_INFO("present: %llu frames in %.1f s, swap %.2f ms per frame", (unsigned long long)g_statFrames,
					(double)(end - g_statStart) / 1000000.0, (double)g_statPresent / g_statFrames / 1000.0);

				if (g_flipCount > 3)
				{
					GpuTexturesReport();
					g_statFrames = 0;
					g_statPresent = 0;
					g_statStart = end;
				}
			}

			return true;
		}

		bool GpuSetSwapInterval(int interval)
		{
			static bool reported = false;

			if (!reported)
			{
				reported = true;
				ORBIS_INFO("vsync %s requested; PS4GL_GNM flips always wait for vblank", interval != 0 ? "on" : "off");
			}

			return g_ready;
		}

		unsigned int GpuDefaultFramebuffer()
		{
			return 0;
		}
#endif // LIME_ORBIS_GNM

		namespace
		{
			struct CoreFunction
			{
				const char *name;
				void *address;
			};

#define ORBIS_GL(name) {#name, (void *)&name}
			const CoreFunction kCoreFunctions[] = {
			ORBIS_GL(glActiveTexture), ORBIS_GL(glAttachShader), ORBIS_GL(glBindAttribLocation), ORBIS_GL(glBindBuffer),
			ORBIS_GL(glBindFramebuffer), ORBIS_GL(glBindRenderbuffer), ORBIS_GL(glBindTexture), ORBIS_GL(glBlendColor), ORBIS_GL(glBlendEquation),
			ORBIS_GL(glBlendEquationSeparate), ORBIS_GL(glBlendFunc), ORBIS_GL(glBlendFuncSeparate), ORBIS_GL(glBufferData),
			ORBIS_GL(glBufferSubData), ORBIS_GL(glCheckFramebufferStatus), ORBIS_GL(glClear), ORBIS_GL(glClearColor), ORBIS_GL(glClearDepthf),
			ORBIS_GL(glClearStencil), ORBIS_GL(glColorMask), ORBIS_GL(glCompileShader), ORBIS_GL(glCompressedTexImage2D),
			ORBIS_GL(glCompressedTexSubImage2D), ORBIS_GL(glCopyTexImage2D), ORBIS_GL(glCopyTexSubImage2D), ORBIS_GL(glCreateProgram),
			ORBIS_GL(glCreateShader), ORBIS_GL(glCullFace), ORBIS_GL(glDeleteBuffers), ORBIS_GL(glDeleteFramebuffers), ORBIS_GL(glDeleteProgram),
			ORBIS_GL(glDeleteRenderbuffers), ORBIS_GL(glDeleteShader), ORBIS_GL(glDeleteTextures), ORBIS_GL(glDepthFunc), ORBIS_GL(glDepthMask),
			ORBIS_GL(glDepthRangef), ORBIS_GL(glDetachShader), ORBIS_GL(glDisable), ORBIS_GL(glDisableVertexAttribArray), ORBIS_GL(glDrawArrays),
			ORBIS_GL(glDrawElements), ORBIS_GL(glEnable), ORBIS_GL(glEnableVertexAttribArray), ORBIS_GL(glFinish), ORBIS_GL(glFlush),
			ORBIS_GL(glFramebufferRenderbuffer), ORBIS_GL(glFramebufferTexture2D), ORBIS_GL(glFrontFace), ORBIS_GL(glGenBuffers),
			ORBIS_GL(glGenerateMipmap), ORBIS_GL(glGenFramebuffers), ORBIS_GL(glGenRenderbuffers), ORBIS_GL(glGenTextures),
			ORBIS_GL(glGetActiveAttrib), ORBIS_GL(glGetActiveUniform), ORBIS_GL(glGetAttachedShaders), ORBIS_GL(glGetAttribLocation),
			ORBIS_GL(glGetBooleanv), ORBIS_GL(glGetBufferParameteriv), ORBIS_GL(glGetError), ORBIS_GL(glGetFloatv),
			ORBIS_GL(glGetFramebufferAttachmentParameteriv), ORBIS_GL(glGetIntegerv), ORBIS_GL(glGetProgramiv), ORBIS_GL(glGetProgramInfoLog),
			ORBIS_GL(glGetRenderbufferParameteriv), ORBIS_GL(glGetShaderiv), ORBIS_GL(glGetShaderInfoLog), ORBIS_GL(glGetShaderPrecisionFormat),
			ORBIS_GL(glGetShaderSource), ORBIS_GL(glGetString), ORBIS_GL(glGetTexParameterfv), ORBIS_GL(glGetTexParameteriv),
			ORBIS_GL(glGetUniformfv), ORBIS_GL(glGetUniformiv), ORBIS_GL(glGetUniformLocation), ORBIS_GL(glGetVertexAttribfv),
			ORBIS_GL(glGetVertexAttribiv), ORBIS_GL(glGetVertexAttribPointerv), ORBIS_GL(glHint), ORBIS_GL(glIsBuffer), ORBIS_GL(glIsEnabled),
			ORBIS_GL(glIsFramebuffer), ORBIS_GL(glIsProgram), ORBIS_GL(glIsRenderbuffer), ORBIS_GL(glIsShader), ORBIS_GL(glIsTexture),
			ORBIS_GL(glLineWidth), ORBIS_GL(glLinkProgram), ORBIS_GL(glPixelStorei), ORBIS_GL(glPolygonOffset), ORBIS_GL(glReadPixels),
			ORBIS_GL(glReleaseShaderCompiler), ORBIS_GL(glRenderbufferStorage), ORBIS_GL(glSampleCoverage), ORBIS_GL(glScissor),
			ORBIS_GL(glShaderBinary), ORBIS_GL(glShaderSource), ORBIS_GL(glStencilFunc), ORBIS_GL(glStencilFuncSeparate), ORBIS_GL(glStencilMask),
			ORBIS_GL(glStencilMaskSeparate), ORBIS_GL(glStencilOp), ORBIS_GL(glStencilOpSeparate), ORBIS_GL(glTexImage2D),
			ORBIS_GL(glTexParameterf), ORBIS_GL(glTexParameterfv), ORBIS_GL(glTexParameteri), ORBIS_GL(glTexParameteriv), ORBIS_GL(glTexSubImage2D),
			ORBIS_GL(glUniform1f), ORBIS_GL(glUniform1fv), ORBIS_GL(glUniform1i), ORBIS_GL(glUniform1iv), ORBIS_GL(glUniform2f),
			ORBIS_GL(glUniform2fv), ORBIS_GL(glUniform2i), ORBIS_GL(glUniform2iv), ORBIS_GL(glUniform3f), ORBIS_GL(glUniform3fv),
			ORBIS_GL(glUniform3i), ORBIS_GL(glUniform3iv), ORBIS_GL(glUniform4f), ORBIS_GL(glUniform4fv), ORBIS_GL(glUniform4i),
			ORBIS_GL(glUniform4iv), ORBIS_GL(glUniformMatrix2fv), ORBIS_GL(glUniformMatrix3fv), ORBIS_GL(glUniformMatrix4fv),
			ORBIS_GL(glUseProgram), ORBIS_GL(glValidateProgram), ORBIS_GL(glVertexAttrib1f), ORBIS_GL(glVertexAttrib1fv),
			ORBIS_GL(glVertexAttrib2f), ORBIS_GL(glVertexAttrib2fv), ORBIS_GL(glVertexAttrib3f), ORBIS_GL(glVertexAttrib3fv),
			ORBIS_GL(glVertexAttrib4f), ORBIS_GL(glVertexAttrib4fv), ORBIS_GL(glVertexAttribPointer), ORBIS_GL(glViewport)
			};
#undef ORBIS_GL

			int g_fromImports = 0;
			int g_fromModule = 0;
			int g_fromEgl = 0;
			int g_missing = 0;
		} // namespace

#ifndef LIME_ORBIS_GNM
		void *GpuGetProcAddress(const char *name)
		{
			if (!name)
			{
				return nullptr;
			}

			for (const CoreFunction &function : kCoreFunctions)
			{
				if (strcmp(function.name, name) == 0)
				{
					++g_fromImports;
					return function.address;
				}
			}

			void *address = nullptr;

			if (g_piglet >= 0 && OrbisLimeDlsym(g_piglet, name, &address) == 0 && address)
			{
				++g_fromModule;
				return address;
			}

			address = (void *)eglGetProcAddress(name);

			if (address)
			{
				++g_fromEgl;
			}
			else
			{
				++g_missing;
			}

			return address;
		}

		void GpuReportProcAddresses()
		{
			ORBIS_INFO("GL functions: %d from linked imports, %d from the Piglet module, %d from eglGetProcAddress, %d not found", g_fromImports,
				g_fromModule, g_fromEgl, g_missing);
		}

		void *GpuContext()
		{
			return g_context == EGL_NO_CONTEXT ? nullptr : (void *)g_context;
		}

#else // LIME_ORBIS_GNM
		void *GpuGetProcAddress(const char *name)
		{
			if (!name)
			{
				return nullptr;
			}

			for (const CoreFunction &function : kCoreFunctions)
			{
				if (strcmp(function.name, name) == 0)
				{
					++g_fromImports;
					return function.address;
				}
			}

			void *address = (void *)ps4glGetProcAddress(name);

			if (address)
			{
				++g_fromModule;
			}
			else
			{
				++g_missing;
			}

			return address;
		}

		void GpuReportProcAddresses()
		{
			ORBIS_INFO("GL functions: %d from linked imports, %d from ps4glGetProcAddress, %d not found", g_fromImports, g_fromModule, g_missing);
		}

		void *GpuContext()
		{
			static int context = 1;
			return g_ready ? (void *)&context : nullptr;
		}
#endif // LIME_ORBIS_GNM
		int GpuWidth()
		{
			return g_width;
		}

		int GpuHeight()
		{
			return g_height;
		}

		namespace
		{
			// live texture memory (level 0 of 2D textures)
			std::map<GLuint, uint64_t> g_textureBytes;
			uint64_t g_textureTotal = 0;
			uint64_t g_texturePeak = 0;
			int g_textureFailures = 0;
			GLenum g_pendingError = 0xFFFFFFFFu;
			int g_retryWidth = 0;
			int g_retryHeight = 0;
			int g_downscaled = 0;

			// 2x2 box filter of a tightly packed 32-bit image (odd edges are clamped)
			std::vector<unsigned char> HalveImage(const unsigned char *src, int width, int height, int &outWidth, int &outHeight)
			{
				outWidth = width > 1 ? width / 2 : 1;
				outHeight = height > 1 ? height / 2 : 1;
				std::vector<unsigned char> dst((size_t)outWidth * (size_t)outHeight * 4);

				for (int y = 0; y < outHeight; ++y)
				{
					const int y0 = y * 2 < height ? y * 2 : height - 1;
					const int y1 = y0 + 1 < height ? y0 + 1 : y0;

					for (int x = 0; x < outWidth; ++x)
					{
						const int x0 = x * 2 < width ? x * 2 : width - 1;
						const int x1 = x0 + 1 < width ? x0 + 1 : x0;
						const unsigned char *a = src + ((size_t)y0 * width + x0) * 4;
						const unsigned char *b = src + ((size_t)y0 * width + x1) * 4;
						const unsigned char *c = src + ((size_t)y1 * width + x0) * 4;
						const unsigned char *d = src + ((size_t)y1 * width + x1) * 4;
						unsigned char *o = &dst[((size_t)y * outWidth + x) * 4];

						for (int k = 0; k < 4; ++k)
						{
							o[k] = (unsigned char)((a[k] + b[k] + c[k] + d[k] + 2) / 4);
						}
					}
				}

				return dst;
			}

			uint64_t BytesPerPixel(GLenum format, GLenum type)
			{
				if (type == GL_UNSIGNED_SHORT_5_6_5 || type == GL_UNSIGNED_SHORT_4_4_4_4 || type == GL_UNSIGNED_SHORT_5_5_5_1)
					return 2;
				switch (format)
				{
					case GL_ALPHA:
					case GL_LUMINANCE:
						return 1;
					case GL_LUMINANCE_ALPHA:
						return 2;
					case GL_RGB:
						return 3;
					default:
						return 4;
				}
			}

			struct ScaledTexture
			{
				int requestedWidth;
				int requestedHeight;
				int width;
				int height;
			};

			// textures stored smaller than the game asked for (halved uploads and allocations)
			std::map<GLuint, ScaledTexture> g_scaledTextures;
			int g_subImageLogs = 0;

			// size and internal format each texture was allocated with
			struct TextureInfo
			{
				int width;
				int height;
				GLint internal;
			};
			std::map<GLuint, TextureInfo> g_textureInfo;
			GLint g_lastInternalFormat = GL_RGBA;
			int g_shrinkLogs = 0;
			int g_shrunk = 0;

			void ForgetTexture(GLuint texture)
			{
				g_scaledTextures.erase(texture);
				g_textureInfo.erase(texture);
				std::map<GLuint, uint64_t>::iterator it = g_textureBytes.find(texture);
				if (it != g_textureBytes.end())
				{
					g_textureTotal -= it->second;
					g_textureBytes.erase(it);
				}
			}
		} // namespace

		void GpuTextureBegin()
		{
			// clear errors left by earlier calls
			for (int i = 0; i < 8 && glGetError() != GL_NO_ERROR; ++i)
			{
			}
		}

		static int g_retrySkipped = 0;
		static uint64_t g_lastCollect = 0;
		static uint64_t g_lastCollectFreed = 0;
		static int g_collectLogs = 0;

		// out of video memory: run a major GC so Lime frees collected textures
		static void CollectGarbageTextures()
		{
			const uint64_t now = sceKernelGetProcessTime();
			// one collection per burst, then wait 2 s unless the last one freed memory
			if (g_lastCollect != 0 && now - g_lastCollect < 2000000 && g_lastCollectFreed < 8u * 1024u * 1024u)
				return;

			const uint64_t before = g_textureTotal;
			const size_t countBefore = g_textureBytes.size();
			__hxcpp_collect(true);
			lime::gc_gl_run();
			glFinish();
			while (glGetError() != GL_NO_ERROR)
			{
			}

			g_lastCollect = sceKernelGetProcessTime();
			g_lastCollectFreed = before > g_textureTotal ? before - g_textureTotal : 0;

			if (g_collectLogs++ < 30)
			{
				ORBIS_WARN("video memory full: garbage collection freed %zu textures, %.1f MB (%.1f MB live) in %.0f ms",
					countBefore > g_textureBytes.size() ? countBefore - g_textureBytes.size() : (size_t)0, (double)g_lastCollectFreed / (1024.0 * 1024.0),
					(double)g_textureTotal / (1024.0 * 1024.0), (double)(g_lastCollect - now) / 1000.0);
			}
		}

		void GpuTextureRetry(unsigned int target, int level, int internalformat, int width, int height, int border, unsigned int format,
			unsigned int type, const void *data)
		{
			// the pool fragments: wait for pending frees, then fall back to halved copies
			g_retryWidth = 0;
			g_retryHeight = 0;
			g_lastInternalFormat = internalformat;
			GLenum error = glGetError();

			GLint maxSize = 4096;
			glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
			// 8192-wide RGBA uploads fail, so 4096 and up counts as oversized
#ifndef LIME_ORBIS_GNM
			if (maxSize > 4096)
				maxSize = 4096;
#endif
			const bool oversized = width > maxSize || height > maxSize;

			if (target != GL_TEXTURE_2D || level != 0 || !(error == GL_OUT_OF_MEMORY || (error == GL_INVALID_VALUE && oversized)))
			{
				g_pendingError = error;
				return;
			}

			if (error == GL_OUT_OF_MEMORY || error == GL_INVALID_VALUE)
			{
				if (error == GL_OUT_OF_MEMORY)
					CollectGarbageTextures();
				glFinish();
				glTexImage2D(target, level, internalformat, width, height, border, format, type, data);
				error = glGetError();
			}

			const bool packed32 = type == GL_UNSIGNED_BYTE && (format == GL_RGBA || format == 0x80E1 /* GL_BGRA_EXT */);
			std::vector<unsigned char> scaled;
			const unsigned char *pixels = (const unsigned char *)data;
			int w = width;
			int h = height;

			// textures above GL_MAX_TEXTURE_SIZE (8192-wide atlases) are halved until they fit
			while (((error == GL_OUT_OF_MEMORY && (w > 256 || h > 256)) || (error == GL_INVALID_VALUE && (w > 256 || h > 256))) &&
				packed32 && pixels)
			{
				int nw = 0;
				int nh = 0;
				std::vector<unsigned char> next = HalveImage(pixels, w, h, nw, nh);
				scaled.swap(next);
				pixels = scaled.data();
				w = nw;
				h = nh;
				glTexImage2D(target, level, internalformat, w, h, border, format, type, pixels);
				error = glGetError();
			}

			// empty allocations above the limit are halved too; render targets are never shrunk
			while (error != GL_NO_ERROR && !data && oversized && (error == GL_OUT_OF_MEMORY || error == GL_INVALID_VALUE) &&
				(w > maxSize || h > maxSize))
			{
				w = w > 1 ? w / 2 : 1;
				h = h > 1 ? h / 2 : 1;
				glTexImage2D(target, level, internalformat, w, h, border, format, type, NULL);
				error = glGetError();
			}

			if (error != GL_NO_ERROR && (!packed32 || !pixels) && g_retrySkipped++ < 20)
			{
				ORBIS_WARN("texture %dx%d was not retried smaller: format 0x%04X type 0x%04X internal 0x%04X data %s", width, height, format, type,
					internalformat, pixels ? "present" : "null");
			}

			if (error == GL_NO_ERROR && (w != width || h != height))
			{
				g_retryWidth = w;
				g_retryHeight = h;

				if (g_downscaled++ < 50)
				{
					ORBIS_WARN("texture %dx%d did not fit (video memory or size limit %d): uploaded at %dx%d", width, height, (int)maxSize, w, h);
				}
			}

			g_pendingError = error;
		}

		void GpuTextureImage(unsigned int target, int level, int width, int height, unsigned int format, unsigned int type)
		{
			GLenum error = glGetError();

			if (g_pendingError != 0xFFFFFFFFu)
			{
				error = g_pendingError != GL_NO_ERROR ? g_pendingError : error;
				g_pendingError = 0xFFFFFFFFu;
			}

			const int requestedWidth = width;
			const int requestedHeight = height;

			if (g_retryWidth > 0)
			{
				width = g_retryWidth;
				height = g_retryHeight;
				g_retryWidth = 0;
			}

			if (target != GL_TEXTURE_2D || level != 0)
				return;

			GLint bound = 0;
			glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
			const GLuint texture = (GLuint)bound;

			ForgetTexture(texture);

			if (error == GL_NO_ERROR && (width != requestedWidth || height != requestedHeight))
			{
				ScaledTexture scaled = {requestedWidth, requestedHeight, width, height};
				g_scaledTextures[texture] = scaled;
			}
			if (error == GL_NO_ERROR)
			{
				const uint64_t bytes = (uint64_t)width * (uint64_t)height * BytesPerPixel(format, type);
				g_textureBytes[texture] = bytes;
				g_textureTotal += bytes;
				if (g_textureTotal > g_texturePeak)
					g_texturePeak = g_textureTotal;
				TextureInfo info = {width, height, g_lastInternalFormat};
				g_textureInfo[texture] = info;
			}
			else if (g_textureFailures++ < 50)
			{
				ORBIS_ERROR("texture %u: %dx%d upload failed with GL error 0x%04X (0x0505 = out of video memory); %zu textures, %.1f MB live", texture, width, height, error,
					g_textureBytes.size(), (double)g_textureTotal / (1024.0 * 1024.0));
			}
		}

		[[maybe_unused]] static bool IsPowerOfTwo(int value)
		{
			return value > 0 && (value & (value - 1)) == 0;
		}

		// large images go to half size when video memory gets full; render targets are never touched
		static bool ShrinkImageUpload(GLuint texture, int x, int y, int width, int height, GLenum format, GLenum type)
		{
			if (x != 0 || y != 0)
				return false;

			const bool packed32 = type == GL_UNSIGNED_BYTE && (format == GL_RGBA || format == 0x80E1 /* GL_BGRA_EXT */);
			if (!packed32)
				return false;

			std::map<GLuint, TextureInfo>::iterator info = g_textureInfo.find(texture);
			if (info == g_textureInfo.end() || info->second.width != width || info->second.height != height)
				return false;

			const uint64_t pixels = (uint64_t)width * (uint64_t)height;
			// full quality until live textures pass 160 MB
			const bool memoryFull = g_textureTotal >= g_shrinkAbove && pixels >= 1024u * 1024u;

			if (!memoryFull)
				return false;

			const GLint internal = info->second.internal;
			const int w = width > 1 ? width / 2 : 1;
			const int h = height > 1 ? height / 2 : 1;

			while (glGetError() != GL_NO_ERROR)
			{
			}
			glTexImage2D(GL_TEXTURE_2D, 0, internal, w, h, 0, format, type, NULL);
			if (glGetError() != GL_NO_ERROR)
				return false;

			const uint64_t before = g_textureTotal;
			ForgetTexture(texture);
			const uint64_t bytes = (uint64_t)w * (uint64_t)h * 4u;
			g_textureBytes[texture] = bytes;
			g_textureTotal += bytes;
			TextureInfo stored = {w, h, internal};
			g_textureInfo[texture] = stored;
			ScaledTexture scaled = {width, height, w, h};
			g_scaledTextures[texture] = scaled;
			g_shrunk++;

			if (g_shrinkLogs++ < 40)
			{
				ORBIS_INFO("texture %u: %dx%d image stored at %dx%d (video memory above %llu MB), saves %.1f MB; %.1f MB live", texture,
					width, height, w, h, (unsigned long long)(g_shrinkAbove / MB), (double)(before - g_textureTotal) / (1024.0 * 1024.0),
					(double)g_textureTotal / (1024.0 * 1024.0));
			}

			return true;
		}

		bool GpuTextureSubImage(unsigned int target, int level, int xoffset, int yoffset, int width, int height, unsigned int format,
			unsigned int type, const void *data)
		{
			// allocation stored smaller: halve the pixels the same way and write at the scaled position
			if (target != GL_TEXTURE_2D || level != 0 || !data)
				return false;

			GLint bound = 0;
			glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
			std::map<GLuint, ScaledTexture>::iterator it = g_scaledTextures.find((GLuint)bound);

			if (it == g_scaledTextures.end())
			{
				if (!ShrinkImageUpload((GLuint)bound, xoffset, yoffset, width, height, format, type))
					return false;
				it = g_scaledTextures.find((GLuint)bound);
				if (it == g_scaledTextures.end())
					return false;
			}

			const ScaledTexture &texture = it->second;
			const bool packed32 = type == GL_UNSIGNED_BYTE && (format == GL_RGBA || format == 0x80E1 /* GL_BGRA_EXT */);

			if (!packed32)
			{
				if (g_subImageLogs++ < 20)
				{
					ORBIS_WARN("texture %d: %dx%d update not scaled (format 0x%04X type 0x%04X)", bound, width, height, format, type);
				}
				return false;
			}

			std::vector<unsigned char> scaled;
			const unsigned char *pixels = (const unsigned char *)data;
			int w = width;
			int h = height;
			int x = xoffset;
			int y = yoffset;
			int fullWidth = texture.requestedWidth;
			int fullHeight = texture.requestedHeight;

			while ((fullWidth > texture.width || fullHeight > texture.height) && (w > 1 || h > 1))
			{
				int nw = 0;
				int nh = 0;
				std::vector<unsigned char> next = HalveImage(pixels, w, h, nw, nh);
				scaled.swap(next);
				pixels = scaled.data();
				w = nw;
				h = nh;
				x /= 2;
				y /= 2;
				fullWidth = fullWidth > 1 ? fullWidth / 2 : 1;
				fullHeight = fullHeight > 1 ? fullHeight / 2 : 1;
			}

			const int stride = w;

			if (x + w > texture.width)
				w = texture.width - x;
			if (y + h > texture.height)
				h = texture.height - y;

			if (w > 0 && h > 0)
			{
				GLint alignment = 4;
				glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
				glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

				if (w == stride)
				{
					glTexSubImage2D(target, level, x, y, w, h, format, type, pixels);
				}
				else
				{
					// clipped at the right edge: rows are written one by one from the wider source rows
					for (int row = 0; row < h; ++row)
					{
						glTexSubImage2D(target, level, x, y + row, w, 1, format, type, pixels + (size_t)row * (size_t)stride * 4);
					}
				}

				glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
			}

			if (g_subImageLogs++ < 20)
			{
				ORBIS_INFO("texture %d: %dx%d update at %d,%d written scaled to %dx%d at %d,%d (texture %dx%d of %dx%d)", bound, width, height,
					xoffset, yoffset, w, h, x, y, texture.width, texture.height, texture.requestedWidth, texture.requestedHeight);
			}

			return true;
		}

		void GpuTextureDeleted(unsigned int texture)
		{
			ForgetTexture((GLuint)texture);
		}

		void GpuTexturesReport()
		{
			ORBIS_INFO("textures: %zu live, %.1f MB (peak %.1f MB), %d failed uploads, %d downscaled, %d stored at half size", g_textureBytes.size(),
				(double)g_textureTotal / (1024.0 * 1024.0), (double)g_texturePeak / (1024.0 * 1024.0), g_textureFailures, g_downscaled, g_shrunk);
		}

	} // namespace orbis
} // namespace lime
