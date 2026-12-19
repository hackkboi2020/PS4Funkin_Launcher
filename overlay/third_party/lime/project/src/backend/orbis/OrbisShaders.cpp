#include "OrbisShaders.h"
#include "OrbisGpu.h"
#include "OrbisLog.h"

#include <orbis/libkernel.h>

#include <GLES2/gl2.h>

#include <mutex>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace lime
{
	namespace orbis
	{
		namespace
		{
			const char *kPackagePath = "/app0/shaders/cache.bin";
			const char *kUserPath = "/data/FridayNative/shader_cache.bin";
			const char *kMissPath = "/data/FridayNative/shader_misses.txt";
			const GLenum kBinaryFormat = 0;
			const size_t kMaxBinary = 5 * 1024 * 1024;

			typedef void (*GetShaderBinaryFn)(GLuint, GLsizei, GLsizei *, GLenum *, void *);

			struct Entry
			{
				int32_t type = 0;
				unsigned char hash[32] = {0};
				std::vector<unsigned char> data;
				bool user = false;
			};

			struct ShaderState
			{
				std::string source;
				std::string log;
				int status = 0;
				bool missing = false;
			};

			class Sha256
			{
			  public:
				Sha256()
				{
					static const uint32_t init[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
					memcpy(state, init, sizeof(state));
				}

				void Update(const void *data, size_t size)
				{
					const unsigned char *p = (const unsigned char *)data;
					total += size;

					while (size > 0)
					{
						const size_t take = size < 64 - used ? size : 64 - used;
						memcpy(block + used, p, take);
						used += take;
						p += take;
						size -= take;

						if (used == 64)
						{
							Transform(block);
							used = 0;
						}
					}
				}

				void Final(unsigned char out[32])
				{
					const uint64_t bits = total * 8;
					const unsigned char pad = 0x80;
					const unsigned char zero = 0;
					Update(&pad, 1);

					while (used != 56)
					{
						Update(&zero, 1);
					}

					unsigned char length[8];
					for (int i = 0; i < 8; ++i)
					{
						length[i] = (unsigned char)(bits >> (56 - i * 8));
					}
					Update(length, 8);

					for (int i = 0; i < 8; ++i)
					{
						out[i * 4] = (unsigned char)(state[i] >> 24);
						out[i * 4 + 1] = (unsigned char)(state[i] >> 16);
						out[i * 4 + 2] = (unsigned char)(state[i] >> 8);
						out[i * 4 + 3] = (unsigned char)state[i];
					}
				}

			  private:
				static uint32_t Rotr(uint32_t x, int n)
				{
					return (x >> n) | (x << (32 - n));
				}

				void Transform(const unsigned char *data)
				{
					static const uint32_t k[64] = {0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
						0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
						0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
						0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb,
						0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
						0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f,
						0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

					uint32_t w[64];
					for (int i = 0; i < 16; ++i)
					{
						w[i] = ((uint32_t)data[i * 4] << 24) | ((uint32_t)data[i * 4 + 1] << 16) | ((uint32_t)data[i * 4 + 2] << 8) | (uint32_t)data[i * 4 + 3];
					}
					for (int i = 16; i < 64; ++i)
					{
						const uint32_t s0 = Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
						const uint32_t s1 = Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
						w[i] = w[i - 16] + s0 + w[i - 7] + s1;
					}

					uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
					uint32_t e = state[4], f = state[5], g = state[6], h = state[7];

					for (int i = 0; i < 64; ++i)
					{
						const uint32_t s1 = Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25);
						const uint32_t ch = (e & f) ^ (~e & g);
						const uint32_t t1 = h + s1 + ch + k[i] + w[i];
						const uint32_t s0 = Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22);
						const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
						const uint32_t t2 = s0 + maj;
						h = g;
						g = f;
						f = e;
						e = d + t1;
						d = c;
						c = b;
						b = a;
						a = t1 + t2;
					}

					state[0] += a;
					state[1] += b;
					state[2] += c;
					state[3] += d;
					state[4] += e;
					state[5] += f;
					state[6] += g;
					state[7] += h;
				}

				uint32_t state[8];
				unsigned char block[64] = {0};
				size_t used = 0;
				uint64_t total = 0;
			};

			std::mutex g_mutex;
			bool g_ready = false;
			bool g_hasCompiler = false;
			GetShaderBinaryFn g_getBinary = nullptr;
			std::vector<Entry> g_entries;
			std::vector<std::vector<unsigned char>> g_reported;
			std::unordered_map<unsigned int, ShaderState> g_shaders;
			int g_hits = 0;
			int g_compiled = 0;
			int g_misses = 0;
			std::unordered_map<unsigned int, std::vector<unsigned int>> g_programs;
			int g_failures = 0;

			void Hash(const std::string &source, unsigned char out[32])
			{
				Sha256 sha;
				sha.Update(source.data(), source.size());
				sha.Final(out);
			}

			void HashHex(const unsigned char *hash, char *out, int bytes = 32)
			{
				static const char *digits = "0123456789abcdef";
				for (int i = 0; i < bytes; ++i)
				{
					out[i * 2] = digits[hash[i] >> 4];
					out[i * 2 + 1] = digits[hash[i] & 15];
				}
				out[bytes * 2] = 0;
			}

			const char *TypeName(GLenum type)
			{
				return type == GL_VERTEX_SHADER ? "vertex" : "fragment";
			}

			const Entry *Find(GLenum type, const unsigned char *hash)
			{
				for (const Entry &entry : g_entries)
				{
					if ((GLenum)entry.type == type && memcmp(entry.hash, hash, 32) == 0)
					{
						return &entry;
					}
				}
				return nullptr;
			}

			bool Add(GLenum type, const unsigned char *hash, const unsigned char *data, size_t size, bool user)
			{
				if (!data || size == 0 || size > kMaxBinary || Find(type, hash))
				{
					return false;
				}

				Entry entry;
				entry.type = (int32_t)type;
				memcpy(entry.hash, hash, 32);
				entry.data.assign(data, data + size);
				entry.user = user;
				g_entries.push_back(entry);
				return true;
			}

			void LoadFile(const char *path, bool user)
			{
				FILE *file = fopen(path, "rb");

				if (!file)
				{
					ORBIS_INFO("shader cache %s: not found", path);
					return;
				}

				fseek(file, 0, SEEK_END);
				const long size = ftell(file);
				fseek(file, 0, SEEK_SET);
				std::vector<unsigned char> bytes(size > 0 ? (size_t)size : 0);
				const size_t read = size > 0 ? fread(bytes.data(), 1, (size_t)size, file) : 0;
				fclose(file);

				if (size < 4 || read != (size_t)size)
				{
					ORBIS_WARN("shader cache %s: unreadable (%ld bytes)", path, size);
					return;
				}

				int32_t count = 0;
				memcpy(&count, bytes.data(), 4);
				size_t offset = 4;
				int parsed = 0;
				int added = 0;

				for (int i = 0; i < count; ++i)
				{
					if (offset + 40 > bytes.size())
					{
						break;
					}

					int32_t type = 0;
					int32_t length = 0;
					memcpy(&type, bytes.data() + offset, 4);
					const unsigned char *hash = bytes.data() + offset + 4;
					memcpy(&length, bytes.data() + offset + 36, 4);
					offset += 40;

					if (length <= 0 || offset + (size_t)length > bytes.size())
					{
						break;
					}

					if (Add((GLenum)type, hash, bytes.data() + offset, (size_t)length, user))
					{
						++added;
					}

					offset += (size_t)length;
					++parsed;
				}

				if (parsed != count || offset != bytes.size())
				{
					ORBIS_WARN("shader cache %s: %d of %d entries parsed, %zu bytes left", path, parsed, count, bytes.size() - offset);
				}

				ORBIS_INFO("shader cache %s: %d entries, %d new", path, parsed, added);
			}

			void SaveUser()
			{
				int count = 0;
				for (const Entry &entry : g_entries)
				{
					if (entry.user)
					{
						++count;
					}
				}

				sceKernelMkdir("/data/FridayNative", 0777);
				FILE *file = fopen(kUserPath, "wb");

				if (!file)
				{
					ORBIS_WARN("could not write %s", kUserPath);
					return;
				}

				const int32_t total = count;
				fwrite(&total, 4, 1, file);

				for (const Entry &entry : g_entries)
				{
					if (!entry.user)
					{
						continue;
					}

					const int32_t length = (int32_t)entry.data.size();
					fwrite(&entry.type, 4, 1, file);
					fwrite(entry.hash, 1, 32, file);
					fwrite(&length, 4, 1, file);
					fwrite(entry.data.data(), 1, entry.data.size(), file);
				}

				fclose(file);
			}

			void RecordMiss(GLenum type, const unsigned char *hash, const std::string &source)
			{
				for (const auto &reported : g_reported)
				{
					if (memcmp(reported.data(), hash, 32) == 0)
					{
						return;
					}
				}

				g_reported.emplace_back(hash, hash + 32);

				char hex[65];
				HashHex(hash, hex);
				ORBIS_WARN("shader not in cache: %s %s (%zu bytes of source)", TypeName(type), hex, source.size());

				sceKernelMkdir("/data/FridayNative", 0777);
				FILE *file = fopen(kMissPath, "ab");

				if (!file)
				{
					return;
				}

				fprintf(file, "=== %s %s %zu\n", TypeName(type), hex, source.size());
				fwrite(source.data(), 1, source.size(), file);
				fprintf(file, "\n=== end\n");
				fclose(file);
			}

			bool BinaryToShader(GLuint shader, const Entry &entry)
			{
				while (glGetError() != GL_NO_ERROR)
				{
				}

				glShaderBinary(1, &shader, kBinaryFormat, entry.data.data(), (GLsizei)entry.data.size());
				const GLenum error = glGetError();
				GLint status = 0;
				glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
				return error == GL_NO_ERROR && status != 0;
			}

			void Init()
			{
				if (g_ready)
				{
					return;
				}

				g_ready = true;

				GLboolean compiler = GL_FALSE;
				glGetBooleanv(GL_SHADER_COMPILER, &compiler);
				g_hasCompiler = compiler == GL_TRUE;
				g_getBinary = (GetShaderBinaryFn)GpuGetProcAddress("glPigletGetShaderBinarySCE");

				ORBIS_INFO("shader cache: runtime compiler %s, binary export %s", g_hasCompiler ? "available" : "none",
					g_getBinary ? "available" : "none");

				LoadFile(kPackagePath, false);
				LoadFile(kUserPath, true);
				ORBIS_INFO("shader cache ready: %d entries", (int)g_entries.size());
			}

			void Compile(GLuint shader, ShaderState &state)
			{
				GLint typeValue = 0;
				glGetShaderiv(shader, GL_SHADER_TYPE, &typeValue);
				const GLenum type = (GLenum)typeValue;

				unsigned char hash[32];
				Hash(state.source, hash);
				char shortHex[17];
				HashHex(hash, shortHex, 8);

				if (const Entry *entry = Find(type, hash))
				{
					if (BinaryToShader(shader, *entry))
					{
						++g_hits;
						state.status = 1;
						state.log.clear();
						ORBIS_INFO("shader %u: %s %s loaded from cache", shader, TypeName(type), shortHex);
						return;
					}

					++g_failures;
					state.status = 0;
					state.log = std::string("Funkin Native: cached ") + TypeName(type) + " shader " + shortHex + " was rejected by glShaderBinary";
					ORBIS_ERROR("shader %u: cached %s %s rejected by glShaderBinary", shader, TypeName(type), shortHex);
					return;
				}

				if (!g_hasCompiler)
				{
					++g_misses;
					RecordMiss(type, hash, state.source);
					state.status = 1;
					state.missing = true;
					state.log = std::string("Funkin Native: ") + TypeName(type) + " shader " + shortHex +
						" is not in the shader cache; its source was saved to " + kMissPath;
					ORBIS_WARN("shader %u: %s %s reported as compiled so the app keeps running; it will not draw", shader, TypeName(type),
						shortHex);
					return;
				}

				const char *text = state.source.c_str();
				glShaderSource(shader, 1, &text, nullptr);
				glCompileShader(shader);

				GLint status = 0;
				glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
				state.status = status ? 1 : 0;
				state.log.clear();

				if (!status)
				{
					++g_failures;
					GLint length = 0;
					glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);

					if (length > 1)
					{
						std::string log((size_t)length, '\0');
						glGetShaderInfoLog(shader, length, nullptr, &log[0]);
						state.log = log.c_str();
					}

					ORBIS_ERROR("shader %u: %s %s failed to compile: %s", shader, TypeName(type), shortHex, state.log.c_str());
					return;
				}

				++g_compiled;
				ORBIS_INFO("shader %u: %s %s compiled at runtime", shader, TypeName(type), shortHex);

				if (g_getBinary)
				{
					std::vector<unsigned char> buffer(kMaxBinary);
					GLsizei length = 0;
					GLenum format = kBinaryFormat;
					g_getBinary(shader, (GLsizei)buffer.size(), &length, &format, buffer.data());

					if (length > 0 && Add(type, hash, buffer.data(), (size_t)length, true))
					{
						SaveUser();
					}
				}
			}

		} // namespace

		void ShaderSource(unsigned int shader, const char *source)
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			Init();
			ShaderState &state = g_shaders[shader];
			state.source = source ? source : "";

			if (state.source.size() >= 3 && (unsigned char)state.source[0] == 0xEF && (unsigned char)state.source[1] == 0xBB &&
				(unsigned char)state.source[2] == 0xBF)
			{
				state.source.erase(0, 3);
			}

			state.status = 0;
			state.missing = false;
			state.log.clear();
		}

		void CompileShader(unsigned int shader)
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			auto found = g_shaders.find(shader);

			if (found == g_shaders.end())
			{
				glCompileShader(shader);
				return;
			}

			Compile(shader, found->second);
		}

		bool ShaderParameter(unsigned int shader, int pname, int *value)
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			auto found = g_shaders.find(shader);

			if (found == g_shaders.end())
			{
				return false;
			}

			const ShaderState &state = found->second;

			switch (pname)
			{
				case GL_COMPILE_STATUS:
					*value = state.status;
					return true;

				case GL_INFO_LOG_LENGTH:
					*value = state.log.empty() ? 0 : (int)state.log.size() + 1;
					return true;

				case GL_SHADER_SOURCE_LENGTH:
					*value = state.source.empty() ? 0 : (int)state.source.size() + 1;
					return true;

				default:
					return false;
			}
		}

		void AttachShader(unsigned int program, unsigned int shader)
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			g_programs[program].push_back(shader);
		}

		bool ProgramParameter(unsigned int program, int pname, int *value)
		{
			if (pname != GL_LINK_STATUS && pname != GL_VALIDATE_STATUS)
			{
				return false;
			}

			std::lock_guard<std::mutex> lock(g_mutex);
			auto program_it = g_programs.find(program);

			if (program_it == g_programs.end())
			{
				return false;
			}

			for (unsigned int shader : program_it->second)
			{
				auto found = g_shaders.find(shader);

				if (found != g_shaders.end() && found->second.missing)
				{
					static int reported = 0;

					if (reported++ < 16)
					{
						ORBIS_WARN("program %u uses shader %u that is missing from the cache; reporting a successful link", program, shader);
					}

					*value = 1;
					return true;
				}
			}

			return false;
		}

		void ForgetProgram(unsigned int program)
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			g_programs.erase(program);
		}

		namespace
		{
			bool g_skipDraws = false;
			int g_skippedPrograms = 0;
		} // namespace

		unsigned int UseProgram(unsigned int program)
		{
			// program with a missing shader: unbind and skip draws until a usable one is selected
			bool missing = false;
			{
				std::lock_guard<std::mutex> lock(g_mutex);
				auto program_it = g_programs.find(program);

				if (program_it != g_programs.end())
				{
					for (unsigned int shader : program_it->second)
					{
						auto found = g_shaders.find(shader);

						if (found != g_shaders.end() && found->second.missing)
						{
							missing = true;
							break;
						}
					}
				}
			}

			if (missing && g_skippedPrograms++ < 16)
			{
				ORBIS_WARN("program %u is incomplete (shader missing from the cache): its draws are skipped", program);
			}

			g_skipDraws = missing;
			return missing ? 0 : program;
		}

		bool DrawSkipped()
		{
			return g_skipDraws;
		}

		const char *ShaderInfoLog(unsigned int shader)
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			auto found = g_shaders.find(shader);

			if (found == g_shaders.end() || found->second.log.empty())
			{
				return nullptr;
			}

			return found->second.log.c_str();
		}

		void ForgetShader(unsigned int shader)
		{
			std::lock_guard<std::mutex> lock(g_mutex);
			g_shaders.erase(shader);
		}

		void ShadersReport()
		{
			std::lock_guard<std::mutex> lock(g_mutex);

			if (!g_ready)
			{
				return;
			}

			ORBIS_INFO("shader cache summary: %d from cache, %d compiled, %d missing, %d failed", g_hits, g_compiled, g_misses, g_failures);
		}

	} // namespace orbis
} // namespace lime
