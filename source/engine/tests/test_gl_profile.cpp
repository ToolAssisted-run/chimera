/* test_gl_profile.cpp - the kind of OpenGL context a core asks for
 * (video.glProfile, user-decided 2026-12-08).
 *
 * By default the bridge's context is the core profile, and the old OpenGL
 * draws nothing on it. A core that asks for the compatibility profile gets
 * one: a quad drawn in immediate mode, through the dispatcher as a guest
 * calls it, comes out red. A fresh context after a load is the same kind,
 * and the names of the compatibility profile's objects the core holds
 * (display lists, assembly programs) are kept from new objects, as the other
 * kinds are. A second session that asks for the other kind while one holds
 * the context is refused. Needs a context (Mesa's EGL here, with or without
 * a GPU) and says SKIP without one, or without a compatibility profile.
 */

#include "chimera/engine.h"
#include <glad/gl.h>
#include "gl-bridge-ops.h"
#include "gl-bridge.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" int32_t ce_gl_start(char *error_out, int32_t error_len);
extern "C" void ce_gl_session_end(void);
extern "C" void ce_gl_release(void);
extern "C" void ce_gl_state_loaded(int64_t to);
extern "C" uint64_t ce_gl_contexts_renewed(void);
#ifdef _WIN32
extern "C" uintptr_t __attribute__((sysv_abi)) ce_gl_dispatch(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
#else
extern "C" uintptr_t ce_gl_dispatch(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
#endif

static uintptr_t call(uintptr_t op, void *args) { return ce_gl_dispatch(op, reinterpret_cast<uintptr_t>(args), 0, 0, 0, 0); }

/* A framebuffer of 16 x 16 RGBA8 pixels cleared blue, bound to draw and read */
static void blueTarget()
{
	GLuint tex = 0, fbo = 0;
	ChimeraGlArgs_glGenTextures gt{ 1, &tex }; call(CHIMERA_GL_OP_glGenTextures, &gt);
	ChimeraGlArgs_glBindTexture bt{ GL_TEXTURE_2D, tex }; call(CHIMERA_GL_OP_glBindTexture, &bt);
	ChimeraGlArgs_glTexImage2D ti{ GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr };
	call(CHIMERA_GL_OP_glTexImage2D, &ti);
	ChimeraGlArgs_glGenFramebuffers gf{ 1, &fbo }; call(CHIMERA_GL_OP_glGenFramebuffers, &gf);
	ChimeraGlArgs_glBindFramebuffer bf{ GL_FRAMEBUFFER, fbo }; call(CHIMERA_GL_OP_glBindFramebuffer, &bf);
	ChimeraGlArgs_glFramebufferTexture2D ft{ GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0 };
	call(CHIMERA_GL_OP_glFramebufferTexture2D, &ft);
	ChimeraGlArgs_glViewport vp{ 0, 0, 16, 16 }; call(CHIMERA_GL_OP_glViewport, &vp);
	ChimeraGlArgs_glClearColor cc{ 0.0f, 0.0f, 1.0f, 1.0f }; call(CHIMERA_GL_OP_glClearColor, &cc);
	ChimeraGlArgs_glClear cl{ GL_COLOR_BUFFER_BIT }; call(CHIMERA_GL_OP_glClear, &cl);
}

/* A red quad over the whole target, in immediate mode */
static void redQuad()
{
	ChimeraGlArgs_glBegin b{ GL_QUADS }; call(CHIMERA_GL_OP_glBegin, &b);
	ChimeraGlArgs_glColor3f c{ 1.0f, 0.0f, 0.0f }; call(CHIMERA_GL_OP_glColor3f, &c);
	const float corners[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
	for (const auto &p : corners)
	{
		ChimeraGlArgs_glVertex2f v{ p[0], p[1] };
		call(CHIMERA_GL_OP_glVertex2f, &v);
	}
	call(CHIMERA_GL_OP_glEnd, nullptr);
}

static uint32_t centre()
{
	uint32_t pixel = 0;
	ChimeraGlArgs_glReadPixels rp{ 8, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, &pixel };
	call(CHIMERA_GL_OP_glReadPixels, &rp);
	return pixel;
}

static GLuint lists(GLsizei range)
{
	ChimeraGlArgs_glGenLists g{ range };
	return (GLuint)call(CHIMERA_GL_OP_glGenLists, &g);
}

static GLuint asmProgram()
{
	GLuint p = 0;
	ChimeraGlArgs_glGenProgramsARB g{ 1, &p };
	call(CHIMERA_GL_OP_glGenProgramsARB, &g);
	return p;
}

int main()
{
	char err[256] = "";

	/* ---- the default: the core profile, where the old OpenGL draws nothing ---- */
	ce_gl_profile(0);
	if (ce_gl_start(err, (int32_t)sizeof err) == 0)
	{
		std::printf("test_gl_profile: SKIP (no GL context here: %s)\n", err);
		return 0;
	}
	assert(ce_gl_compatibility() == 0);
	assert(std::strstr(ce_gl_description(), "core") != nullptr || std::strstr(ce_gl_description(), "Core") != nullptr);
	blueTarget();
	redQuad();
	const uint32_t core = centre();
	ce_gl_release();
	std::printf("test_gl_profile: core profile: %s, the quad's centre reads %08x\n", ce_gl_description(), core);
	assert(core == 0xFFFF0000u);   /* still the blue it was cleared to (RGBA bytes, little-endian) */
	ce_gl_session_end();

	/* ---- the compatibility profile, asked for ---- */
	ce_gl_profile(1);
	if (ce_gl_start(err, (int32_t)sizeof err) == 0)
	{
		std::printf("test_gl_profile: SKIP the compatibility profile (%s)\n", err);
		return 0;
	}
	assert(ce_gl_compatibility() == 1);
	std::printf("test_gl_profile: compatibility profile: %s\n", ce_gl_description());
	blueTarget();
	redQuad();
	const uint32_t compat = centre();
	std::printf("test_gl_profile: the quad's centre reads %08x\n", compat);
	assert(compat == 0xFF0000FFu);   /* red */

	/* the old kinds of name, held across a load: a fresh context of the same
	 * kind, and no new list or program is given a number the core holds */
	const GLuint list = lists(3), program = asmProgram();
	ce_gl_release();
	assert(list != 0 && program != 0);
	const uint64_t renewed = ce_gl_contexts_renewed();
	ce_gl_state_loaded(3);
	assert(ce_gl_contexts_renewed() == renewed + 1);
	assert(ce_gl_compatibility() == 1);
	/* as many new ones as it takes to pass the numbers held: a fresh context
	 * hands out the lowest free names */
	GLuint lastList = 0, lastProgram = 0;
	for (GLuint i = 0; i < list + 8; i++)
	{
		const GLuint l = lists(1), p = asmProgram();
		assert(l != 0 && (l < list || l > list + 2));
		assert(p != 0 && p != program);
		lastList = l;
		lastProgram = p;
	}
	std::printf("test_gl_profile: after the load %u new lists and programs, the last %u and %u: none is a list the core holds (%u to %u) or its program %u\n",
		(unsigned)(list + 8), (unsigned)lastList, (unsigned)lastProgram, (unsigned)list, (unsigned)(list + 2), (unsigned)program);
	blueTarget();
	redQuad();
	assert(centre() == 0xFF0000FFu);   /* the fresh context draws the old OpenGL too */
	ce_gl_release();

	/* ---- a second session while this one holds it is refused, whichever
	 * kind it asks for: a process runs one machine (2026-12-15) ---- */
	ce_gl_profile(0);
	assert(ce_gl_start(err, (int32_t)sizeof err) == 0);
	std::printf("test_gl_profile: a core-profile session while it is held: refused (%s)\n", err);
	ce_gl_profile(1);
	assert(ce_gl_start(err, (int32_t)sizeof err) == 0);
	std::printf("test_gl_profile: a compatibility-profile session while it is held: refused (%s)\n", err);
	assert(ce_gl_compatibility() == 1);   /* the one held is as it was */
	ce_gl_session_end();

	std::printf("test_gl_profile: ok\n");
	return 0;
}
