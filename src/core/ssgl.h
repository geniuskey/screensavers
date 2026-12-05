/*
 * OpenGL 3.3 core access for both hosts.
 *
 * Windows: every entry point (including GL 1.1) is a function pointer named
 * exactly like the GL function, loaded by ssgl_load() after a context exists.
 * macOS:   the system <OpenGL/gl3.h> declares them directly (used only by the
 *          offscreen snapshot tool for verification).
 *
 * To use a GL function that is not listed, add it to SSGL_FUNCS below.
 */
#ifndef SSGL_H
#define SSGL_H

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <GL/glcorearb.h>
/* <windows.h> defines these as empty macros; artworks use them as names. */
#  undef near
#  undef far

#define SSGL_FUNCS(X) \
  X(PFNGLCLEARPROC, glClear) \
  X(PFNGLCLEARCOLORPROC, glClearColor) \
  X(PFNGLCLEARDEPTHPROC, glClearDepth) \
  X(PFNGLVIEWPORTPROC, glViewport) \
  X(PFNGLSCISSORPROC, glScissor) \
  X(PFNGLENABLEPROC, glEnable) \
  X(PFNGLDISABLEPROC, glDisable) \
  X(PFNGLBLENDFUNCPROC, glBlendFunc) \
  X(PFNGLDEPTHFUNCPROC, glDepthFunc) \
  X(PFNGLDEPTHMASKPROC, glDepthMask) \
  X(PFNGLCOLORMASKPROC, glColorMask) \
  X(PFNGLCULLFACEPROC, glCullFace) \
  X(PFNGLFRONTFACEPROC, glFrontFace) \
  X(PFNGLLINEWIDTHPROC, glLineWidth) \
  X(PFNGLPOLYGONOFFSETPROC, glPolygonOffset) \
  X(PFNGLDRAWARRAYSPROC, glDrawArrays) \
  X(PFNGLDRAWELEMENTSPROC, glDrawElements) \
  X(PFNGLGETERRORPROC, glGetError) \
  X(PFNGLGETINTEGERVPROC, glGetIntegerv) \
  X(PFNGLGETFLOATVPROC, glGetFloatv) \
  X(PFNGLGETSTRINGPROC, glGetString) \
  X(PFNGLREADPIXELSPROC, glReadPixels) \
  X(PFNGLPIXELSTOREIPROC, glPixelStorei) \
  X(PFNGLFINISHPROC, glFinish) \
  X(PFNGLFLUSHPROC, glFlush) \
  X(PFNGLGENTEXTURESPROC, glGenTextures) \
  X(PFNGLDELETETEXTURESPROC, glDeleteTextures) \
  X(PFNGLBINDTEXTUREPROC, glBindTexture) \
  X(PFNGLTEXIMAGE2DPROC, glTexImage2D) \
  X(PFNGLTEXSUBIMAGE2DPROC, glTexSubImage2D) \
  X(PFNGLTEXPARAMETERIPROC, glTexParameteri) \
  X(PFNGLTEXPARAMETERFPROC, glTexParameterf) \
  X(PFNGLCOPYTEXSUBIMAGE2DPROC, glCopyTexSubImage2D) \
  X(PFNGLTEXIMAGE3DPROC, glTexImage3D) \
  X(PFNGLTEXSUBIMAGE3DPROC, glTexSubImage3D) \
  X(PFNGLACTIVETEXTUREPROC, glActiveTexture) \
  X(PFNGLGENERATEMIPMAPPROC, glGenerateMipmap) \
  X(PFNGLBLENDFUNCSEPARATEPROC, glBlendFuncSeparate) \
  X(PFNGLBLENDEQUATIONPROC, glBlendEquation) \
  X(PFNGLBLENDEQUATIONSEPARATEPROC, glBlendEquationSeparate) \
  X(PFNGLBLENDCOLORPROC, glBlendColor) \
  X(PFNGLGENBUFFERSPROC, glGenBuffers) \
  X(PFNGLDELETEBUFFERSPROC, glDeleteBuffers) \
  X(PFNGLBINDBUFFERPROC, glBindBuffer) \
  X(PFNGLBUFFERDATAPROC, glBufferData) \
  X(PFNGLBUFFERSUBDATAPROC, glBufferSubData) \
  X(PFNGLGETBUFFERSUBDATAPROC, glGetBufferSubData) \
  X(PFNGLCOPYBUFFERSUBDATAPROC, glCopyBufferSubData) \
  X(PFNGLMAPBUFFERRANGEPROC, glMapBufferRange) \
  X(PFNGLUNMAPBUFFERPROC, glUnmapBuffer) \
  X(PFNGLBINDBUFFERBASEPROC, glBindBufferBase) \
  X(PFNGLBINDBUFFERRANGEPROC, glBindBufferRange) \
  X(PFNGLCREATESHADERPROC, glCreateShader) \
  X(PFNGLSHADERSOURCEPROC, glShaderSource) \
  X(PFNGLCOMPILESHADERPROC, glCompileShader) \
  X(PFNGLGETSHADERIVPROC, glGetShaderiv) \
  X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog) \
  X(PFNGLDELETESHADERPROC, glDeleteShader) \
  X(PFNGLCREATEPROGRAMPROC, glCreateProgram) \
  X(PFNGLATTACHSHADERPROC, glAttachShader) \
  X(PFNGLLINKPROGRAMPROC, glLinkProgram) \
  X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) \
  X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog) \
  X(PFNGLDELETEPROGRAMPROC, glDeleteProgram) \
  X(PFNGLUSEPROGRAMPROC, glUseProgram) \
  X(PFNGLBINDATTRIBLOCATIONPROC, glBindAttribLocation) \
  X(PFNGLGETATTRIBLOCATIONPROC, glGetAttribLocation) \
  X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation) \
  X(PFNGLGETUNIFORMBLOCKINDEXPROC, glGetUniformBlockIndex) \
  X(PFNGLUNIFORMBLOCKBINDINGPROC, glUniformBlockBinding) \
  X(PFNGLTRANSFORMFEEDBACKVARYINGSPROC, glTransformFeedbackVaryings) \
  X(PFNGLBEGINTRANSFORMFEEDBACKPROC, glBeginTransformFeedback) \
  X(PFNGLENDTRANSFORMFEEDBACKPROC, glEndTransformFeedback) \
  X(PFNGLGENTRANSFORMFEEDBACKSPROC, glGenTransformFeedbacks) \
  X(PFNGLDELETETRANSFORMFEEDBACKSPROC, glDeleteTransformFeedbacks) \
  X(PFNGLBINDTRANSFORMFEEDBACKPROC, glBindTransformFeedback) \
  X(PFNGLUNIFORM1FPROC, glUniform1f) \
  X(PFNGLUNIFORM2FPROC, glUniform2f) \
  X(PFNGLUNIFORM3FPROC, glUniform3f) \
  X(PFNGLUNIFORM4FPROC, glUniform4f) \
  X(PFNGLUNIFORM1IPROC, glUniform1i) \
  X(PFNGLUNIFORM2IPROC, glUniform2i) \
  X(PFNGLUNIFORM3IPROC, glUniform3i) \
  X(PFNGLUNIFORM4IPROC, glUniform4i) \
  X(PFNGLUNIFORM1UIPROC, glUniform1ui) \
  X(PFNGLUNIFORM1FVPROC, glUniform1fv) \
  X(PFNGLUNIFORM2FVPROC, glUniform2fv) \
  X(PFNGLUNIFORM3FVPROC, glUniform3fv) \
  X(PFNGLUNIFORM4FVPROC, glUniform4fv) \
  X(PFNGLUNIFORM1IVPROC, glUniform1iv) \
  X(PFNGLUNIFORM2IVPROC, glUniform2iv) \
  X(PFNGLUNIFORM3IVPROC, glUniform3iv) \
  X(PFNGLUNIFORM4IVPROC, glUniform4iv) \
  X(PFNGLUNIFORM1UIVPROC, glUniform1uiv) \
  X(PFNGLUNIFORMMATRIX2FVPROC, glUniformMatrix2fv) \
  X(PFNGLUNIFORMMATRIX3FVPROC, glUniformMatrix3fv) \
  X(PFNGLUNIFORMMATRIX4FVPROC, glUniformMatrix4fv) \
  X(PFNGLENABLEVERTEXATTRIBARRAYPROC, glEnableVertexAttribArray) \
  X(PFNGLDISABLEVERTEXATTRIBARRAYPROC, glDisableVertexAttribArray) \
  X(PFNGLVERTEXATTRIBPOINTERPROC, glVertexAttribPointer) \
  X(PFNGLVERTEXATTRIBIPOINTERPROC, glVertexAttribIPointer) \
  X(PFNGLVERTEXATTRIBDIVISORPROC, glVertexAttribDivisor) \
  X(PFNGLVERTEXATTRIB1FPROC, glVertexAttrib1f) \
  X(PFNGLVERTEXATTRIB2FPROC, glVertexAttrib2f) \
  X(PFNGLVERTEXATTRIB3FPROC, glVertexAttrib3f) \
  X(PFNGLVERTEXATTRIB4FPROC, glVertexAttrib4f) \
  X(PFNGLGENVERTEXARRAYSPROC, glGenVertexArrays) \
  X(PFNGLDELETEVERTEXARRAYSPROC, glDeleteVertexArrays) \
  X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray) \
  X(PFNGLDRAWARRAYSINSTANCEDPROC, glDrawArraysInstanced) \
  X(PFNGLDRAWELEMENTSINSTANCEDPROC, glDrawElementsInstanced) \
  X(PFNGLGENFRAMEBUFFERSPROC, glGenFramebuffers) \
  X(PFNGLDELETEFRAMEBUFFERSPROC, glDeleteFramebuffers) \
  X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer) \
  X(PFNGLFRAMEBUFFERTEXTURE2DPROC, glFramebufferTexture2D) \
  X(PFNGLFRAMEBUFFERTEXTURELAYERPROC, glFramebufferTextureLayer) \
  X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, glCheckFramebufferStatus) \
  X(PFNGLDRAWBUFFERSPROC, glDrawBuffers) \
  X(PFNGLREADBUFFERPROC, glReadBuffer) \
  X(PFNGLBLITFRAMEBUFFERPROC, glBlitFramebuffer) \
  X(PFNGLGENRENDERBUFFERSPROC, glGenRenderbuffers) \
  X(PFNGLDELETERENDERBUFFERSPROC, glDeleteRenderbuffers) \
  X(PFNGLBINDRENDERBUFFERPROC, glBindRenderbuffer) \
  X(PFNGLRENDERBUFFERSTORAGEPROC, glRenderbufferStorage) \
  X(PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC, glRenderbufferStorageMultisample) \
  X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, glFramebufferRenderbuffer) \
  X(PFNGLCLEARBUFFERFVPROC, glClearBufferfv) \
  X(PFNGLCLEARBUFFERIVPROC, glClearBufferiv) \
  X(PFNGLCLEARBUFFERUIVPROC, glClearBufferuiv) \
  X(PFNGLCLEARBUFFERFIPROC, glClearBufferfi) \
  X(PFNGLCLEARSTENCILPROC, glClearStencil) \
  X(PFNGLSTENCILFUNCPROC, glStencilFunc) \
  X(PFNGLSTENCILOPPROC, glStencilOp) \
  X(PFNGLSTENCILMASKPROC, glStencilMask) \
  X(PFNGLSTENCILFUNCSEPARATEPROC, glStencilFuncSeparate) \
  X(PFNGLSTENCILOPSEPARATEPROC, glStencilOpSeparate) \
  X(PFNGLISENABLEDPROC, glIsEnabled) \
  X(PFNGLGETBOOLEANVPROC, glGetBooleanv) \
  X(PFNGLPOINTSIZEPROC, glPointSize) \
  X(PFNGLPOLYGONMODEPROC, glPolygonMode) \
  X(PFNGLDRAWBUFFERPROC, glDrawBuffer) \
  X(PFNGLDRAWRANGEELEMENTSPROC, glDrawRangeElements) \
  X(PFNGLTEXPARAMETERIVPROC, glTexParameteriv) \
  X(PFNGLTEXPARAMETERFVPROC, glTexParameterfv) \
  X(PFNGLTEXIMAGE2DMULTISAMPLEPROC, glTexImage2DMultisample) \
  X(PFNGLBINDFRAGDATALOCATIONPROC, glBindFragDataLocation) \
  X(PFNGLGETACTIVEUNIFORMPROC, glGetActiveUniform) \
  X(PFNGLUNIFORM2UIPROC, glUniform2ui) \
  X(PFNGLUNIFORM3UIPROC, glUniform3ui) \
  X(PFNGLUNIFORM4UIPROC, glUniform4ui) \
  X(PFNGLUNIFORM2UIVPROC, glUniform2uiv) \
  X(PFNGLUNIFORM3UIVPROC, glUniform3uiv) \
  X(PFNGLUNIFORM4UIVPROC, glUniform4uiv) \
  X(PFNGLVERTEXATTRIBI4IPROC, glVertexAttribI4i) \
  X(PFNGLVERTEXATTRIBI4UIPROC, glVertexAttribI4ui) \
  X(PFNGLGETTEXIMAGEPROC, glGetTexImage) \
  X(PFNGLSAMPLECOVERAGEPROC, glSampleCoverage) \
  X(PFNGLGENSAMPLERSPROC, glGenSamplers) \
  X(PFNGLDELETESAMPLERSPROC, glDeleteSamplers) \
  X(PFNGLBINDSAMPLERPROC, glBindSampler) \
  X(PFNGLSAMPLERPARAMETERIPROC, glSamplerParameteri)

#define X(type, name) extern type name;
SSGL_FUNCS(X)
#undef X

/* Returns 0 when a required entry point is missing (pre-3.3 driver). */
int ssgl_load(void);

#else /* macOS snapshot build */
#  define GL_SILENCE_DEPRECATION 1
#  include <OpenGL/gl3.h>
static inline int ssgl_load(void) { return 1; }
#endif

#endif
