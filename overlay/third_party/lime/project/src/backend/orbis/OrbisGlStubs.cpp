// GL entry points PS4GL_GNM does not implement: neutral answers, first call logged

#ifdef LIME_ORBIS_GNM

#include "OrbisLog.h"

#include <GLES2/gl2.h>

#include <string.h>

namespace
{
	void FirstCall(bool &seen, const char *name)
	{
		if (!seen)
		{
			seen = true;
			ORBIS_WARN("GL: %s is not supported by PS4GL_GNM, call ignored", name);
		}
	}
} // namespace

#define ORBIS_STUB_ONCE(name) \
	static bool seen = false; \
	FirstCall(seen, name)

extern "C"
{
	GL_APICALL void GL_APIENTRY glCompressedTexSubImage2D(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei, const void *)
	{
		ORBIS_STUB_ONCE("glCompressedTexSubImage2D");
	}

	GL_APICALL void GL_APIENTRY glCopyTexImage2D(GLenum, GLint, GLenum, GLint, GLint, GLsizei, GLsizei, GLint)
	{
		ORBIS_STUB_ONCE("glCopyTexImage2D");
	}

	GL_APICALL void GL_APIENTRY glCopyTexSubImage2D(GLenum, GLint, GLint, GLint, GLint, GLint, GLsizei, GLsizei)
	{
		ORBIS_STUB_ONCE("glCopyTexSubImage2D");
	}

	GL_APICALL void GL_APIENTRY glGetActiveAttrib(GLuint, GLuint, GLsizei bufSize, GLsizei *length, GLint *size, GLenum *type, GLchar *name)
	{
		if (length) *length = 0;
		if (size) *size = 0;
		if (type) *type = 0;
		if (name && bufSize > 0) name[0] = 0;
	}

	GL_APICALL void GL_APIENTRY glGetActiveUniform(GLuint, GLuint, GLsizei bufSize, GLsizei *length, GLint *size, GLenum *type, GLchar *name)
	{
		if (length) *length = 0;
		if (size) *size = 0;
		if (type) *type = 0;
		if (name && bufSize > 0) name[0] = 0;
	}

	GL_APICALL void GL_APIENTRY glGetAttachedShaders(GLuint, GLsizei, GLsizei *count, GLuint *)
	{
		if (count) *count = 0;
	}

	GL_APICALL void GL_APIENTRY glGetBufferParameteriv(GLenum, GLenum, GLint *params)
	{
		if (params) *params = 0;
	}

	GL_APICALL void GL_APIENTRY glGetRenderbufferParameteriv(GLenum, GLenum, GLint *params)
	{
		if (params) *params = 0;
	}

	GL_APICALL void GL_APIENTRY glGetShaderPrecisionFormat(GLenum, GLenum precisiontype, GLint *range, GLint *precision)
	{
		// GCN runs every shader in 32-bit: report IEEE float and 32-bit int ranges
		const bool isInt = precisiontype == GL_LOW_INT || precisiontype == GL_MEDIUM_INT || precisiontype == GL_HIGH_INT;
		if (range)
		{
			range[0] = isInt ? 31 : 127;
			range[1] = isInt ? 30 : 127;
		}
		if (precision) *precision = isInt ? 0 : 23;
	}

	GL_APICALL void GL_APIENTRY glGetShaderSource(GLuint, GLsizei bufSize, GLsizei *length, GLchar *source)
	{
		if (length) *length = 0;
		if (source && bufSize > 0) source[0] = 0;
	}

	GL_APICALL void GL_APIENTRY glGetTexParameterfv(GLenum, GLenum, GLfloat *params)
	{
		if (params) *params = 0.0f;
	}

	GL_APICALL void GL_APIENTRY glGetTexParameteriv(GLenum, GLenum, GLint *params)
	{
		if (params) *params = 0;
	}

	GL_APICALL void GL_APIENTRY glGetUniformfv(GLuint, GLint, GLfloat *params)
	{
		if (params) *params = 0.0f;
	}

	GL_APICALL void GL_APIENTRY glGetUniformiv(GLuint, GLint, GLint *params)
	{
		if (params) *params = 0;
	}

	GL_APICALL void GL_APIENTRY glGetVertexAttribfv(GLuint, GLenum, GLfloat *params)
	{
		if (params) *params = 0.0f;
	}

	GL_APICALL void GL_APIENTRY glGetVertexAttribiv(GLuint, GLenum, GLint *params)
	{
		if (params) *params = 0;
	}

	GL_APICALL void GL_APIENTRY glGetVertexAttribPointerv(GLuint, GLenum, void **pointer)
	{
		if (pointer) *pointer = nullptr;
	}

	// names are never validated by the driver: any non-zero name is reported as a live object
	GL_APICALL GLboolean GL_APIENTRY glIsBuffer(GLuint buffer)
	{
		return buffer != 0 ? GL_TRUE : GL_FALSE;
	}

	GL_APICALL GLboolean GL_APIENTRY glIsFramebuffer(GLuint framebuffer)
	{
		return framebuffer != 0 ? GL_TRUE : GL_FALSE;
	}

	GL_APICALL GLboolean GL_APIENTRY glIsProgram(GLuint program)
	{
		return program != 0 ? GL_TRUE : GL_FALSE;
	}

	GL_APICALL GLboolean GL_APIENTRY glIsRenderbuffer(GLuint renderbuffer)
	{
		return renderbuffer != 0 ? GL_TRUE : GL_FALSE;
	}

	GL_APICALL GLboolean GL_APIENTRY glIsShader(GLuint shader)
	{
		return shader != 0 ? GL_TRUE : GL_FALSE;
	}
	// glVertexAttrib1f..4fv are implemented in ps4gl.cpp (patched for Funkin' Native)
}

#endif // LIME_ORBIS_GNM
