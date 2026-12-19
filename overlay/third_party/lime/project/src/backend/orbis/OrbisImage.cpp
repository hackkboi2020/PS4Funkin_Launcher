#include "OrbisLog.h"

#include <graphics/ImageBuffer.h>
#include <graphics/format/BMP.h>
#include <graphics/format/JPEG.h>
#include <graphics/format/PNG.h>
#include <graphics/format/SVG.h>
#include <utils/File.h>

#include <orbis/libkernel.h>

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

namespace lime
{
	namespace
	{
		enum Format
		{
			FORMAT_PNG,
			FORMAT_JPEG,
			FORMAT_BMP
		};

		const char *FormatName(Format format)
		{
			switch (format)
			{
				case FORMAT_PNG:
					return "PNG";
				case FORMAT_JPEG:
					return "JPEG";
				default:
					return "BMP";
			}
		}

		bool ReadResource(Resource *resource, std::vector<unsigned char> &out, const unsigned char *&data, size_t &size)
		{
			if (!resource)
			{
				return false;
			}

			if (!resource->path)
			{
				if (!resource->data || !resource->data->b || resource->data->length <= 0)
				{
					return false;
				}

				data = resource->data->b;
				size = (size_t)resource->data->length;
				return true;
			}

			File file(resource->path, "rb");

			if (!file.handle)
			{
				return false;
			}

			const int64_t length = file.Seek(0, SEEK_END);

			if (length <= 0 || length > INT_MAX || file.Seek(0, SEEK_SET) != 0)
			{
				file.Close();
				return false;
			}

			out.resize((size_t)length);
			const size_t read = file.Read(out.data(), out.size());
			file.Close();

			if (read != out.size())
			{
				return false;
			}

			data = out.data();
			size = out.size();
			return true;
		}

		bool Matches(Format format, const unsigned char *data, size_t size)
		{
			switch (format)
			{
				case FORMAT_PNG:
					return size >= 8 && memcmp(data, "\x89PNG\r\n\x1a\n", 8) == 0;
				case FORMAT_JPEG:
					return size >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF;
				default:
					return size >= 2 && data[0] == 'B' && data[1] == 'M';
			}
		}

		/** LZ4 block decoder (format of lz4.org). Returns false on any malformed input. */
		bool Lz4Decode(const unsigned char *src, size_t srcSize, unsigned char *dst, size_t dstSize)
		{
			const unsigned char *ip = src;
			const unsigned char *const iend = src + srcSize;
			unsigned char *op = dst;
			unsigned char *const oend = dst + dstSize;

			while (ip < iend)
			{
				const unsigned token = *ip++;
				size_t literals = token >> 4;

				if (literals == 15)
				{
					unsigned b;
					do
					{
						if (ip >= iend)
							return false;
						b = *ip++;
						literals += b;
					} while (b == 255);
				}

				if (literals > (size_t)(iend - ip) || literals > (size_t)(oend - op))
					return false;

				memcpy(op, ip, literals);
				op += literals;
				ip += literals;

				if (ip >= iend)
					break;
				if (iend - ip < 2)
					return false;

				const size_t offset = (size_t)ip[0] | ((size_t)ip[1] << 8);
				ip += 2;

				if (offset == 0 || offset > (size_t)(op - dst))
					return false;

				size_t length = token & 15;

				if (length == 15)
				{
					unsigned b;
					do
					{
						if (ip >= iend)
							return false;
						b = *ip++;
						length += b;
					} while (b == 255);
				}

				length += 4;

				if (length > (size_t)(oend - op))
					return false;

				const unsigned char *match = op - offset;

				if (offset >= length)
				{
					memcpy(op, match, length);
				}
				else
				{
					// overlapping copy: write one period, then double the copied span (keeps whole periods)
					memcpy(op, match, offset);
					size_t copied = offset;

					while (copied < length)
					{
						const size_t chunk = copied < length - copied ? copied : length - copied;
						memcpy(op + copied, op, chunk);
						copied += chunk;
					}
				}

				op += length;
			}

			return op == oend;
		}

		uint32_t ReadU32(const unsigned char *p)
		{
			return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
		}

		// .lzi from the asset tool: "LZI1", w, h, stored w, stored h, raw size, packed size, then LZ4 RGBA
		bool LoadPacked(const char *pngPath, ImageBuffer *imageBuffer)
		{
			char path[1024];
			const int written = snprintf(path, sizeof(path), "%s.lzi", pngPath);

			if (written <= 0 || written >= (int)sizeof(path))
				return false;

			FILE *file = fopen(path, "rb");

			if (!file)
				return false;

			unsigned char header[28];
			bool ok = fread(header, 1, sizeof(header), file) == sizeof(header) && memcmp(header, "LZI1", 4) == 0;
			const uint32_t width = ok ? ReadU32(header + 4) : 0;
			const uint32_t height = ok ? ReadU32(header + 8) : 0;
			const uint32_t storedWidth = ok ? ReadU32(header + 12) : 0;
			const uint32_t storedHeight = ok ? ReadU32(header + 16) : 0;
			const uint32_t rawSize = ok ? ReadU32(header + 20) : 0;
			const uint32_t packedSize = ok ? ReadU32(header + 24) : 0;

			ok = ok && width > 0 && height > 0 && width <= 16384 && height <= 16384 && storedWidth > 0 && storedHeight > 0 &&
				storedWidth <= width && storedHeight <= height && (uint64_t)rawSize == (uint64_t)storedWidth * storedHeight * 4 && packedSize > 0;

			std::vector<unsigned char> packed;

			if (ok)
			{
				packed.resize(packedSize);
				ok = fread(packed.data(), 1, packedSize, file) == packedSize;
			}

			fclose(file);

			if (!ok)
			{
				ORBIS_WARN("packed image %s is invalid; decoding the PNG instead", path);
				return false;
			}

			if (storedWidth == width && storedHeight == height)
			{
				imageBuffer->Resize((int)width, (int)height, 32);

				if (!Lz4Decode(packed.data(), packed.size(), imageBuffer->data->buffer->b, rawSize))
				{
					ORBIS_WARN("packed image %s failed to decompress; decoding the PNG instead", path);
					return false;
				}

				return true;
			}

			std::vector<unsigned char> stored(rawSize);

			if (!Lz4Decode(packed.data(), packed.size(), stored.data(), rawSize))
			{
				ORBIS_WARN("packed image %s failed to decompress; decoding the PNG instead", path);
				return false;
			}

			imageBuffer->Resize((int)width, (int)height, 32);
			uint32_t *out = (uint32_t *)imageBuffer->data->buffer->b;
			const uint32_t *in = (const uint32_t *)stored.data();
			std::vector<uint32_t> columns(width);

			for (uint32_t x = 0; x < width; ++x)
				columns[x] = (uint32_t)(((uint64_t)x * storedWidth) / width);

			for (uint32_t y = 0; y < height; ++y)
			{
				const uint32_t *row = in + (size_t)(((uint64_t)y * storedHeight) / height) * storedWidth;
				uint32_t *dst = out + (size_t)y * width;

				for (uint32_t x = 0; x < width; ++x)
					dst[x] = row[columns[x]];
			}

			return true;
		}

		bool DecodeImage(Format format, Resource *resource, ImageBuffer *imageBuffer);

		/** Decodes and reports slow loads (the main loop stalls while images decode). */
		bool Decode(Format format, Resource *resource, ImageBuffer *imageBuffer)
		{
			const uint64_t start = sceKernelGetProcessTime();
			const char *path = resource && resource->path ? resource->path : nullptr;
			bool packed = false;
			bool ok = false;

			if (format == FORMAT_PNG && path && imageBuffer)
			{
				packed = LoadPacked(path, imageBuffer);
				ok = packed;
			}

			if (!ok)
				ok = DecodeImage(format, resource, imageBuffer);

			const uint64_t ms = (sceKernelGetProcessTime() - start) / 1000;

			if (ok && ms >= 40)
			{
				ORBIS_INFO("image %dx%d %s in %llu ms: %s", imageBuffer->width, imageBuffer->height, packed ? "LZI" : FormatName(format),
					(unsigned long long)ms, path ? path : "(from memory)");
			}

			return ok;
		}

		bool DecodeImage(Format format, Resource *resource, ImageBuffer *imageBuffer)
		{
			std::vector<unsigned char> storage;
			const unsigned char *data = nullptr;
			size_t size = 0;

			if (!imageBuffer || !ReadResource(resource, storage, data, size) || size > INT_MAX)
			{
				return false;
			}

			if (!Matches(format, data, size))
			{
				return false;
			}

			int width = 0;
			int height = 0;
			int channels = 0;
			stbi_uc *pixels = stbi_load_from_memory(data, (int)size, &width, &height, &channels, 4);

			if (!pixels)
			{
				ORBIS_WARN("%s decode failed (%s): %s", FormatName(format), resource->path ? resource->path : "memory", stbi_failure_reason());
				return false;
			}

			imageBuffer->Resize(width, height, 32);
			memcpy(imageBuffer->data->buffer->b, pixels, (size_t)width * (size_t)height * 4);
			stbi_image_free(pixels);
			return true;
		}

		void WriteToBytes(void *context, void *data, int size)
		{
			std::vector<unsigned char> *out = (std::vector<unsigned char> *)context;
			const unsigned char *bytes = (const unsigned char *)data;
			out->insert(out->end(), bytes, bytes + size);
		}

		bool Finish(std::vector<unsigned char> &encoded, Bytes *bytes)
		{
			if (!bytes || encoded.empty() || encoded.size() > INT_MAX)
			{
				return false;
			}

			bytes->Resize((int)encoded.size());
			memcpy(bytes->b, encoded.data(), encoded.size());
			return true;
		}

		bool Valid(ImageBuffer *imageBuffer)
		{
			return imageBuffer && imageBuffer->data && imageBuffer->data->buffer && imageBuffer->width > 0 && imageBuffer->height > 0;
		}

	} // namespace

	bool PNG::Decode(Resource *resource, ImageBuffer *imageBuffer)
	{
		return lime::Decode(FORMAT_PNG, resource, imageBuffer);
	}

	bool PNG::Encode(ImageBuffer *imageBuffer, Bytes *bytes)
	{
		if (!Valid(imageBuffer))
		{
			return false;
		}

		std::vector<unsigned char> encoded;
		const int ok = stbi_write_png_to_func(WriteToBytes, &encoded, imageBuffer->width, imageBuffer->height, 4, imageBuffer->data->buffer->b,
			imageBuffer->Stride());
		return ok && Finish(encoded, bytes);
	}

	bool JPEG::Decode(Resource *resource, ImageBuffer *imageBuffer)
	{
		return lime::Decode(FORMAT_JPEG, resource, imageBuffer);
	}

	bool JPEG::Encode(ImageBuffer *imageBuffer, Bytes *bytes, int quality)
	{
		if (!Valid(imageBuffer))
		{
			return false;
		}

		std::vector<unsigned char> encoded;
		const int ok = stbi_write_jpg_to_func(WriteToBytes, &encoded, imageBuffer->width, imageBuffer->height, 4, imageBuffer->data->buffer->b,
			quality < 1 ? 90 : (quality > 100 ? 100 : quality));
		return ok && Finish(encoded, bytes);
	}

	bool BMP::Decode(Resource *resource, ImageBuffer *imageBuffer)
	{
		return lime::Decode(FORMAT_BMP, resource, imageBuffer);
	}

	bool BMP::Encode(ImageBuffer *imageBuffer, Bytes *bytes)
	{
		if (!Valid(imageBuffer))
		{
			return false;
		}

		std::vector<unsigned char> encoded;
		const int ok = stbi_write_bmp_to_func(WriteToBytes, &encoded, imageBuffer->width, imageBuffer->height, 4, imageBuffer->data->buffer->b);
		return ok && Finish(encoded, bytes);
	}

	bool SVG::Decode(Resource *resource, ImageBuffer *imageBuffer)
	{
		return false;
	}

	bool SVG::DecodeSized(Resource *resource, int width, int height, ImageBuffer *imageBuffer)
	{
		return false;
	}

} // namespace lime
