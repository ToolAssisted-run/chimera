/* test_gl_session.cpp - what a session made through the GL bridge goes with it.
 *
 * The bridge's context used to live for the whole process: no core tears its
 * renderer down when its sandbox is destroyed, so every object a closed
 * session made stayed in the driver, a project's worth with each one opened.
 * Here a buffer is made and bound the way a guest does it, through the
 * dispatcher; the session ends; and in the next session's context the name
 * names nothing. Needs a context (Mesa's EGL here, with or without a GPU),
 * and says SKIP without one.
 */

#include "chimera/engine.h"
#include <glad/gl.h>
#include "gl-bridge-ops.h"
#include "gl-bridge.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

extern "C" int32_t ce_gl_start(char *error_out, int32_t error_len);
extern "C" void ce_gl_session_end(void);
extern "C" void ce_gl_release(void);
#ifdef _WIN32
extern "C" uintptr_t __attribute__((sysv_abi)) ce_gl_dispatch(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
#else
extern "C" uintptr_t ce_gl_dispatch(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
#endif

static uintptr_t call(uintptr_t op, void *args) { return ce_gl_dispatch(op, reinterpret_cast<uintptr_t>(args), 0, 0, 0, 0); }

extern "C" void ce_gl_state_loaded(int64_t to);
extern "C" void ce_gl_rebuild_on_state_load(int32_t on);
extern "C" uint64_t ce_gl_contexts_renewed(void);
extern "C" uint32_t ce_gl_name_mark_limit(uint32_t limit);
extern "C" uint64_t ce_gl_settles(void);
extern "C" uint64_t ce_gl_readback_overruns(void);
extern "C" void ce_gl_guest_check(int (*can)(void *, uintptr_t, uintptr_t, int), void *ctx);

/* A framebuffer of W x H RGBA8 pixels, all one colour, bound for reading. */
static void colourTarget(int W, int H, float r, float g, float b)
{
	GLuint tex = 0, fbo = 0;
	ChimeraGlArgs_glGenTextures gt{ 1, &tex }; call(CHIMERA_GL_OP_glGenTextures, &gt);
	ChimeraGlArgs_glBindTexture bt{ GL_TEXTURE_2D, tex }; call(CHIMERA_GL_OP_glBindTexture, &bt);
	ChimeraGlArgs_glTexImage2D ti{ GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr };
	call(CHIMERA_GL_OP_glTexImage2D, &ti);
	ChimeraGlArgs_glGenFramebuffers gf{ 1, &fbo }; call(CHIMERA_GL_OP_glGenFramebuffers, &gf);
	ChimeraGlArgs_glBindFramebuffer bf{ GL_FRAMEBUFFER, fbo }; call(CHIMERA_GL_OP_glBindFramebuffer, &bf);
	ChimeraGlArgs_glFramebufferTexture2D ft{ GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0 };
	call(CHIMERA_GL_OP_glFramebufferTexture2D, &ft);
	ChimeraGlArgs_glClearColor cc{ r, g, b, 1.0f }; call(CHIMERA_GL_OP_glClearColor, &cc);
	ChimeraGlArgs_glClear cl{ GL_COLOR_BUFFER_BIT }; call(CHIMERA_GL_OP_glClear, &cl);
}

static void packRowLength(int n)
{
	ChimeraGlArgs_glPixelStorei ps{ GL_PACK_ROW_LENGTH, n };
	call(CHIMERA_GL_OP_glPixelStorei, &ps);
}

static int refuseEverything(void *, uintptr_t, uintptr_t, int) { return 0; }

static GLsync fence()
{
	ChimeraGlArgs_glFenceSync a{ GL_SYNC_GPU_COMMANDS_COMPLETE, 0 };
	return reinterpret_cast<GLsync>(ce_gl_dispatch(CHIMERA_GL_OP_glFenceSync, reinterpret_cast<uintptr_t>(&a), 0, 0, 0, 0));
}

static bool isSync(GLsync name)
{
	ChimeraGlArgs_glIsSync a{ name };
	return ce_gl_dispatch(CHIMERA_GL_OP_glIsSync, reinterpret_cast<uintptr_t>(&a), 0, 0, 0, 0) != 0;
}

static bool isTexture(GLuint name)
{
	ChimeraGlArgs_glIsTexture a{ name };
	const bool is = call(CHIMERA_GL_OP_glIsTexture, &a) != 0;
	ce_gl_release();
	return is;
}

/* a texture with storage, under a new name, the way a guest makes one */
static GLuint texture()
{
	GLuint name = 0;
	ChimeraGlArgs_glGenTextures gt{ 1, &name }; call(CHIMERA_GL_OP_glGenTextures, &gt);
	ChimeraGlArgs_glBindTexture bt{ GL_TEXTURE_2D, name }; call(CHIMERA_GL_OP_glBindTexture, &bt);
	ChimeraGlArgs_glTexImage2D ti{ GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr };
	call(CHIMERA_GL_OP_glTexImage2D, &ti);
	return name;
}

static bool isVertexArray(GLuint name)
{
	ChimeraGlArgs_glIsVertexArray a{ name };
	const bool is = call(CHIMERA_GL_OP_glIsVertexArray, &a) != 0;
	ce_gl_release();
	return is;
}

static bool isBuffer(GLuint name)
{
	ChimeraGlArgs_glIsBuffer a{ name };
	const bool is = call(CHIMERA_GL_OP_glIsBuffer, &a) != 0;
	ce_gl_release();
	return is;
}

/* ---- answers about how far the card has got (user-decided, 2026-12-15) ----
 * Work the card cannot have finished at once: a large target cleared again
 * and again, sent with no flush. Asked straight after, a fence, a sync's
 * status and a query's result must all say "done" when the bridge waits for
 * the card first (CHIMERA_GL_SETTLED, on by default), and the readings of the
 * card's memory and clock are fixed. With the switch off, the clock is the
 * driver's and the bridge never waits. */
static void work(GLuint query)
{
	if (query != 0)
	{
		ChimeraGlArgs_glBeginQuery bq{ GL_TIME_ELAPSED, query };
		call(CHIMERA_GL_OP_glBeginQuery, &bq);
	}
	for (int i = 0; i < 16; i++)
	{
		ChimeraGlArgs_glClearColor cc{ (float)(i & 1), 0.5f, (float)(i & 2) / 2.0f, 1.0f };
		call(CHIMERA_GL_OP_glClearColor, &cc);
		ChimeraGlArgs_glClear cl{ GL_COLOR_BUFFER_BIT };
		call(CHIMERA_GL_OP_glClear, &cl);
	}
	if (query != 0)
	{
		ChimeraGlArgs_glEndQuery eq{ GL_TIME_ELAPSED };
		call(CHIMERA_GL_OP_glEndQuery, &eq);
	}
}

static void progressAnswers(bool settled)
{
	colourTarget(2048, 2048, 0.0f, 0.0f, 0.0f);
	const uint64_t before = ce_gl_settles();
	int expired = 0, unsignalled = 0, unavailable = 0, satisfied = 0, failedWaits = 0;
	const int rounds = 10;
	for (int round = 0; round < rounds; round++)
	{
		work(0);
		ChimeraGlArgs_glClientWaitSync wait{ fence(), 0, 0 };
		if ((GLenum)call(CHIMERA_GL_OP_glClientWaitSync, &wait) == GL_TIMEOUT_EXPIRED) expired++;

		work(0);
		GLint status = 0;
		ChimeraGlArgs_glGetSynciv sv{ fence(), GL_SYNC_STATUS, 1, nullptr, &status };
		call(CHIMERA_GL_OP_glGetSynciv, &sv);
		if (status != GL_SIGNALED) unsignalled++;

		GLuint query = 0;
		ChimeraGlArgs_glGenQueries gq{ 1, &query };
		call(CHIMERA_GL_OP_glGenQueries, &gq);
		work(query);
		GLuint available = GL_FALSE;
		ChimeraGlArgs_glGetQueryObjectuiv qa{ query, GL_QUERY_RESULT_AVAILABLE, &available };
		call(CHIMERA_GL_OP_glGetQueryObjectuiv, &qa);
		if (available != GL_TRUE) unavailable++;
		ChimeraGlArgs_glDeleteQueries dq{ 1, &query };
		call(CHIMERA_GL_OP_glDeleteQueries, &dq);

		/* a wait without a limit is the driver's: "it passed while I waited"
		 * is answered as "it had passed" */
		work(0);
		ChimeraGlArgs_glClientWaitSync waitAll{ fence(), 0, GL_TIMEOUT_IGNORED };
		const GLenum all = (GLenum)call(CHIMERA_GL_OP_glClientWaitSync, &waitAll);
		if (all == GL_CONDITION_SATISFIED) satisfied++;
		else if (all != GL_ALREADY_SIGNALED) failedWaits++;
		/* the old fences go at the next one after the frame (see SyncSlot) */
		ce_gl_release();
	}
	std::printf("test_gl_session: %s, asked straight after work the card had not finished, %d times each:"
		" the fence not passed %d, the sync not signalled %d, the query's result not there %d; %llu waits\n",
		settled ? "settled" : "not settled (CHIMERA_GL_SETTLED=0)", rounds, expired, unsignalled, unavailable,
		(unsigned long long)(ce_gl_settles() - before));
	std::printf("test_gl_session: a wait without a limit, %d times: \"it passed while I waited\" %d, neither answer %d\n",
		rounds, satisfied, failedWaits);
	assert(failedWaits == 0);

	GLint free4[4] = { -1, -1, -1, -1 };
	ChimeraGlArgs_glGetIntegerv nvx{ GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX, free4 };
	call(CHIMERA_GL_OP_glGetIntegerv, &nvx);
	const GLint nvxAnswer = free4[0];
	free4[0] = -1;
	ChimeraGlArgs_glGetIntegerv ati{ GL_TEXTURE_FREE_MEMORY_ATI, free4 };
	call(CHIMERA_GL_OP_glGetIntegerv, &ati);
	GLint64 clock = -1;
	ChimeraGlArgs_glGetInteger64v ts{ GL_TIMESTAMP, &clock };
	call(CHIMERA_GL_OP_glGetInteger64v, &ts);
	GLfloat asFloat = -1.0f;   /* the same reading through another getter */
	ChimeraGlArgs_glGetFloatv fv{ GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX, &asFloat };
	call(CHIMERA_GL_OP_glGetFloatv, &fv);
	GLboolean asBoolean = GL_TRUE;
	ChimeraGlArgs_glGetBooleanv bv{ GL_TIMESTAMP, &asBoolean };
	call(CHIMERA_GL_OP_glGetBooleanv, &bv);
	while (glGetError() != GL_NO_ERROR) { }   /* a driver without the two extensions said so */
	ce_gl_release();
	std::printf("test_gl_session: the card's free memory reads %d KB (NVX) and %d, %d, %d, %d KB (ATI); its clock %lld\n",
		nvxAnswer, free4[0], free4[1], free4[2], free4[3], (long long)clock);
	if (settled)
	{
		assert(expired == 0 && unsignalled == 0 && unavailable == 0 && satisfied == 0);
		assert(ce_gl_settles() - before >= (uint64_t)(3 * rounds));
		assert(nvxAnswer == 4 * 1024 * 1024);
		assert(free4[0] == 4 * 1024 * 1024 && free4[1] == 4 * 1024 * 1024 && free4[2] == 0 && free4[3] == 0);
		assert(clock == 0);
		assert(asFloat == 4194304.0f && asBoolean == GL_FALSE);
	}
	else
	{
		/* the driver answers, and the bridge waits for nothing. The clock is
		 * the driver's (printed above): Apple's OpenGL is said to read 0 */
		assert(ce_gl_settles() == before);
		assert(nvxAnswer != 4 * 1024 * 1024 || free4[0] != 4 * 1024 * 1024);
	}
}

int main(int argc, char **argv)
{
	const bool unsettled = argc > 1 && std::strcmp(argv[1], "--unsettled") == 0;
	/* read once, at the bridge's first question: set either way, so that the
	 * settled run does not depend on the shell it is started from */
#ifdef _WIN32
	_putenv(unsettled ? "CHIMERA_GL_SETTLED=0" : "CHIMERA_GL_SETTLED=1");
#else
	setenv("CHIMERA_GL_SETTLED", unsettled ? "0" : "1", 1);
#endif
	char err[256] = "";
	if (ce_gl_start(err, (int32_t)sizeof err) == 0)
	{
		std::printf("test_gl_session: SKIP (no GL context here: %s)\n", err);
		return 0;
	}
	std::printf("test_gl_session: on %s\n", ce_gl_description());
	if (unsettled)
	{
		progressAnswers(false);
		ce_gl_session_end();
		std::printf("test_gl_session: ok\n");
		return 0;
	}
	/* the driver named for a bug report, in its own words (issue 427) */
	assert(*ce_gl_renderer() != '\0' && *ce_gl_version() != '\0');
	GLuint name = 0;
	ChimeraGlArgs_glGenBuffers gen{ 1, &name };
	call(CHIMERA_GL_OP_glGenBuffers, &gen);
	ChimeraGlArgs_glBindBuffer bind{ GL_ARRAY_BUFFER, name };
	call(CHIMERA_GL_OP_glBindBuffer, &bind);
	ce_gl_release();
	assert(name != 0 && isBuffer(name));

	ce_gl_session_end();
	assert(ce_gl_start(err, (int32_t)sizeof err) != 0);
	assert(!isBuffer(name));   /* the new session's context has none of the old one's objects */

	/* one machine per process (2026-12-15): a second session that asks while
	 * this one holds the bridge is refused, and this one goes on drawing */
	{
		char second[256] = "";
		assert(ce_gl_start(second, (int32_t)sizeof second) == 0);
		std::printf("test_gl_session: a second session while one holds the bridge: refused (%s)\n", second);
		assert(std::strstr(second, "one machine at a time") != nullptr);
	}
	gen = ChimeraGlArgs_glGenBuffers{ 1, &name };
	call(CHIMERA_GL_OP_glGenBuffers, &gen);
	bind = ChimeraGlArgs_glBindBuffer{ GL_ARRAY_BUFFER, name };
	call(CHIMERA_GL_OP_glBindBuffer, &bind);
	ce_gl_release();
	assert(name != 0 && isBuffer(name));
	ce_gl_session_end();

	/* A load leaves fences no restored guest knows of; once signalled they
	 * are deleted at the next fence, and a name for one answers as a fence
	 * that is over. */
	assert(ce_gl_start(err, (int32_t)sizeof err) != 0);
	const GLsync before = fence();
	call(CHIMERA_GL_OP_glFinish, nullptr);
	const GLsync second = fence();
	call(CHIMERA_GL_OP_glFinish, nullptr);
	assert(before != nullptr && second != nullptr && isSync(before) && isSync(second));
	ce_gl_release();
	ce_gl_state_loaded(5);
	const GLsync after = fence();
	assert(after != nullptr && isSync(after));
	assert(!isSync(before) && !isSync(second));
	ce_gl_release();
	ce_gl_session_end();

	/* ---- a load that makes the core rebuild gives it a fresh context
	 * (2026-10-19): the old objects go with the old context, and every name
	 * the core still holds is taken in the new one, empty, so no new object
	 * gets a number a stale call in the restored state could reach ---- */
	assert(ce_gl_start(err, (int32_t)sizeof err) != 0);
	{
		const GLuint kept1 = texture(), dropped = texture(), kept2 = texture();
		ChimeraGlArgs_glDeleteTextures del{ 1, &dropped };
		call(CHIMERA_GL_OP_glDeleteTextures, &del);   /* the core let this one go before the load */
		const GLuint program = (GLuint)ce_gl_dispatch(CHIMERA_GL_OP_glCreateProgram, 0, 0, 0, 0, 0);
		ce_gl_release();
		assert(kept1 != 0 && kept2 != 0 && program != 0 && isTexture(kept1) && isTexture(kept2));

		const uint64_t renewed = ce_gl_contexts_renewed();
		ce_gl_state_loaded(7);
		assert(ce_gl_contexts_renewed() == renewed + 1);
		/* the objects went with the context: their names name nothing now */
		assert(!isTexture(kept1) && !isTexture(kept2));
		/* new objects never get a name the core holds; the one it let go may come back */
		GLuint fresh[4] = { 0, 0, 0, 0 };
		for (GLuint &f : fresh)
		{
			f = texture();
			std::printf("test_gl_session: after the load a new texture is %u (the core holds %u and %u)\n",
				(unsigned)f, (unsigned)kept1, (unsigned)kept2);
			assert(f != 0 && f != kept1 && f != kept2);
		}
		const GLuint program2 = (GLuint)ce_gl_dispatch(CHIMERA_GL_OP_glCreateProgram, 0, 0, 0, 0, 0);
		assert(program2 != 0 && program2 != program);
		/* a stale delete of a name the core held leaves the new objects alone */
		ChimeraGlArgs_glDeleteTextures stale{ 1, &kept1 };
		call(CHIMERA_GL_OP_glDeleteTextures, &stale);
		ce_gl_release();
		for (GLuint f : fresh) assert(isTexture(f));
	}
	ce_gl_session_end();

	/* ---- a state another process took (chimera#367): its names were never
	 * seen made in this process, so only the guest's own marks, which the
	 * state carries, can say which numbers to keep from new objects ---- */
	assert(ce_gl_start(err, (int32_t)sizeof err) != 0);
	{
		static ChimeraGlNameMarks marks = { CHIMERA_GL_NAME_MARKS_MAGIC, CHIMERA_GL_NAME_KINDS, { 0 } };
		assert(ce_gl_dispatch(GL_OP_NAME_MARKS, reinterpret_cast<uintptr_t>(&marks), sizeof marks, 0, 0, 0) == 1);
		ce_gl_release();
		/* the restored machine held textures up to 20 and vertex arrays up to 6 */
		marks.high[CHIMERA_GL_NAME_TEXTURE] = 20;
		marks.high[CHIMERA_GL_NAME_VERTEX_ARRAY] = 6;
		ce_gl_state_loaded(-1);
		const GLuint fresh = texture();
		GLuint arrays[2] = { 0, 0 };
		ChimeraGlArgs_glGenVertexArrays gv{ 2, arrays };
		call(CHIMERA_GL_OP_glGenVertexArrays, &gv);
		for (GLuint arr : arrays)
		{
			ChimeraGlArgs_glBindVertexArray bv{ arr };   /* a name is an array once bound */
			call(CHIMERA_GL_OP_glBindVertexArray, &bv);
		}
		std::printf("test_gl_session: after loading another process's state, a new texture is %u and new arrays %u and %u\n",
			(unsigned)fresh, (unsigned)arrays[0], (unsigned)arrays[1]);
		assert(fresh > 20 && arrays[0] > 6 && arrays[1] > 6);
		/* deleting arrays by the old machine's numbers, as a rebuild does,
		 * leaves the new ones alone */
		GLuint old[2] = { 5, 6 };
		ChimeraGlArgs_glDeleteVertexArrays dv{ 2, old };
		call(CHIMERA_GL_OP_glDeleteVertexArrays, &dv);
		ce_gl_release();
		assert(isTexture(fresh) && isVertexArray(arrays[0]) && isVertexArray(arrays[1]));
	}
	ce_gl_session_end();

	/* ---- two loads of the same state hand out the same names (owner,
	 * 2026-12-11): the names taken in the fresh context go up to the
	 * restored machine's marks, not up to the highest this process saw
	 * made, which the frames after the state raise with every run. Before,
	 * the second load's new objects got higher names than the first's, the
	 * core kept them in its memory, and the states after the two loads
	 * differed ---- */
	assert(ce_gl_start(err, (int32_t)sizeof err) != 0);
	{
		static ChimeraGlNameMarks marks = { CHIMERA_GL_NAME_MARKS_MAGIC, CHIMERA_GL_NAME_KINDS, { 0 } };
		assert(ce_gl_dispatch(GL_OP_NAME_MARKS, reinterpret_cast<uintptr_t>(&marks), sizeof marks, 0, 0, 0) == 1);
		ce_gl_release();
		/* the marks rise as the guest kit's wrappers raise them */
		auto made = [&](GLuint name) {
			if (name > marks.high[CHIMERA_GL_NAME_TEXTURE]) marks.high[CHIMERA_GL_NAME_TEXTURE] = name;
			return name;
		};
		const GLuint held1 = made(texture()), held2 = made(texture());
		ce_gl_release();
		const ChimeraGlNameMarks state = marks;   /* the state: the marks are in it */
		/* a run from the state: load, the core makes its objects again, and
		 * the frames after make more that the state never held */
		auto runFromState = [&](int more) {
			marks = state;
			ce_gl_state_loaded(3);
			std::vector<GLuint> got;
			for (int i = 0; i < 2 + more; i++) got.push_back(made(texture()));
			ce_gl_release();
			return std::vector<GLuint>(got.begin(), got.begin() + 2);
		};
		const std::vector<GLuint> first = runFromState(6);
		const std::vector<GLuint> second = runFromState(0);
		const std::vector<GLuint> third = runFromState(0);
		std::printf("test_gl_session: the state holds textures %u and %u; after three loads of it the core's"
			" first two new ones are %u %u, %u %u and %u %u\n", (unsigned)held1, (unsigned)held2,
			(unsigned)first[0], (unsigned)first[1], (unsigned)second[0], (unsigned)second[1],
			(unsigned)third[0], (unsigned)third[1]);
		assert(first == second && second == third);
		/* and still none is a name the state holds */
		for (GLuint f : first) assert(f > held2);
	}
	ce_gl_session_end();

	/* ---- a limit under the names a load takes again (user-decided,
	 * 2026-12-15): a core that makes its objects again after a load without
	 * deleting the names it held raises its marks on every load-play-load
	 * cycle. Each load here is of the state saved after the one before, and
	 * the core makes 10 textures again; at or above the limit a load keeps
	 * the old context instead of taking every name up to the marks ---- */
	assert(ce_gl_start(err, (int32_t)sizeof err) != 0);
	{
		static ChimeraGlNameMarks marks = { CHIMERA_GL_NAME_MARKS_MAGIC, CHIMERA_GL_NAME_KINDS, { 0 } };
		assert(ce_gl_dispatch(GL_OP_NAME_MARKS, reinterpret_cast<uintptr_t>(&marks), sizeof marks, 0, 0, 0) == 1);
		ce_gl_release();
		const uint32_t limit = 64, was = ce_gl_name_mark_limit(limit);
		int renewedLoads = 0, keptLoads = 0;
		uint32_t firstKept = 0;
		for (int load = 0; load < 20; load++)
		{
			const ChimeraGlNameMarks state = marks;   /* saved after the load before */
			marks = state;
			const uint32_t mark = marks.high[CHIMERA_GL_NAME_TEXTURE];
			const uint64_t before = ce_gl_contexts_renewed();
			ce_gl_state_loaded(100 + load);
			const bool renewed = ce_gl_contexts_renewed() == before + 1;
			if (renewed) renewedLoads++;
			else if (keptLoads++ == 0) firstKept = mark;
			assert(renewed == (mark < limit));
			for (int i = 0; i < 10; i++)
			{
				const GLuint t = texture();
				if (t > marks.high[CHIMERA_GL_NAME_TEXTURE]) marks.high[CHIMERA_GL_NAME_TEXTURE] = t;
			}
			ce_gl_release();
		}
		std::printf("test_gl_session: 20 loads, each making 10 textures again without deleting the old: %d in a"
			" fresh context, %d kept the old one from a texture mark of %u (limit %u); the mark is now %u\n",
			renewedLoads, keptLoads, (unsigned)firstKept, (unsigned)limit,
			(unsigned)marks.high[CHIMERA_GL_NAME_TEXTURE]);
		assert(renewedLoads > 0 && keptLoads > 0 && firstKept >= limit);
		ce_gl_name_mark_limit(was);
	}
	ce_gl_session_end();

	/* ---- the porting rule (user-decided, 2026-12-15): a core that deletes
	 * the names it held before it makes its objects again gets the same
	 * numbers after every load, and its marks do not rise. Every kind the
	 * test can make, a shader among them: programs and shaders share one
	 * namespace and the bridge's stand-ins are empty programs ---- */
	assert(ce_gl_start(err, (int32_t)sizeof err) != 0);
	{
		static ChimeraGlNameMarks marks = { CHIMERA_GL_NAME_MARKS_MAGIC, CHIMERA_GL_NAME_KINDS, { 0 } };
		assert(ce_gl_dispatch(GL_OP_NAME_MARKS, reinterpret_cast<uintptr_t>(&marks), sizeof marks, 0, 0, 0) == 1);
		ce_gl_release();
		struct Held
		{
			GLuint tex[3], buf[3], fb[2], rb[2], smp[2], qry[2], va[2], pipe[2], xfb[2], shader, program;
		};
		auto raise = [&](int kind, const GLuint *names, int n) {
			for (int i = 0; i < n; i++)
				if (names[i] > marks.high[kind]) marks.high[kind] = names[i];
		};
		auto make = [&](Held &h) {
			ChimeraGlArgs_glGenTextures gt{ 3, h.tex }; call(CHIMERA_GL_OP_glGenTextures, &gt); raise(CHIMERA_GL_NAME_TEXTURE, h.tex, 3);
			ChimeraGlArgs_glGenBuffers gb{ 3, h.buf }; call(CHIMERA_GL_OP_glGenBuffers, &gb); raise(CHIMERA_GL_NAME_BUFFER, h.buf, 3);
			ChimeraGlArgs_glGenFramebuffers gf{ 2, h.fb }; call(CHIMERA_GL_OP_glGenFramebuffers, &gf); raise(CHIMERA_GL_NAME_FRAMEBUFFER, h.fb, 2);
			ChimeraGlArgs_glGenRenderbuffers gr{ 2, h.rb }; call(CHIMERA_GL_OP_glGenRenderbuffers, &gr); raise(CHIMERA_GL_NAME_RENDERBUFFER, h.rb, 2);
			ChimeraGlArgs_glGenSamplers gs{ 2, h.smp }; call(CHIMERA_GL_OP_glGenSamplers, &gs); raise(CHIMERA_GL_NAME_SAMPLER, h.smp, 2);
			ChimeraGlArgs_glGenQueries gq{ 2, h.qry }; call(CHIMERA_GL_OP_glGenQueries, &gq); raise(CHIMERA_GL_NAME_QUERY, h.qry, 2);
			ChimeraGlArgs_glGenVertexArrays gv{ 2, h.va }; call(CHIMERA_GL_OP_glGenVertexArrays, &gv); raise(CHIMERA_GL_NAME_VERTEX_ARRAY, h.va, 2);
			ChimeraGlArgs_glGenProgramPipelines gp{ 2, h.pipe }; call(CHIMERA_GL_OP_glGenProgramPipelines, &gp); raise(CHIMERA_GL_NAME_PIPELINE, h.pipe, 2);
			ChimeraGlArgs_glGenTransformFeedbacks gx{ 2, h.xfb }; call(CHIMERA_GL_OP_glGenTransformFeedbacks, &gx); raise(CHIMERA_GL_NAME_TRANSFORM_FEEDBACK, h.xfb, 2);
			ChimeraGlArgs_glCreateShader cs{ GL_VERTEX_SHADER };
			h.shader = (GLuint)call(CHIMERA_GL_OP_glCreateShader, &cs); raise(CHIMERA_GL_NAME_PROGRAM, &h.shader, 1);
			h.program = (GLuint)ce_gl_dispatch(CHIMERA_GL_OP_glCreateProgram, 0, 0, 0, 0, 0); raise(CHIMERA_GL_NAME_PROGRAM, &h.program, 1);
		};
		/* what the rule asks of a core: delete every name it held, then make */
		auto drop = [&](Held &h) {
			ChimeraGlArgs_glDeleteTextures dt{ 3, h.tex }; call(CHIMERA_GL_OP_glDeleteTextures, &dt);
			ChimeraGlArgs_glDeleteBuffers db{ 3, h.buf }; call(CHIMERA_GL_OP_glDeleteBuffers, &db);
			ChimeraGlArgs_glDeleteFramebuffers df{ 2, h.fb }; call(CHIMERA_GL_OP_glDeleteFramebuffers, &df);
			ChimeraGlArgs_glDeleteRenderbuffers dr{ 2, h.rb }; call(CHIMERA_GL_OP_glDeleteRenderbuffers, &dr);
			ChimeraGlArgs_glDeleteSamplers ds{ 2, h.smp }; call(CHIMERA_GL_OP_glDeleteSamplers, &ds);
			ChimeraGlArgs_glDeleteQueries dq{ 2, h.qry }; call(CHIMERA_GL_OP_glDeleteQueries, &dq);
			ChimeraGlArgs_glDeleteVertexArrays dv{ 2, h.va }; call(CHIMERA_GL_OP_glDeleteVertexArrays, &dv);
			ChimeraGlArgs_glDeleteProgramPipelines dp{ 2, h.pipe }; call(CHIMERA_GL_OP_glDeleteProgramPipelines, &dp);
			ChimeraGlArgs_glDeleteTransformFeedbacks dx{ 2, h.xfb }; call(CHIMERA_GL_OP_glDeleteTransformFeedbacks, &dx);
			ChimeraGlArgs_glDeleteShader dsh{ h.shader }; call(CHIMERA_GL_OP_glDeleteShader, &dsh);
			const GLenum shaderError = glGetError();
			ChimeraGlArgs_glDeleteProgram dpr{ h.program }; call(CHIMERA_GL_OP_glDeleteProgram, &dpr);
			return shaderError;
		};
		auto same = [](const Held &x, const Held &y) { return std::memcmp(&x, &y, sizeof x) == 0; };
		while (glGetError() != GL_NO_ERROR) { }
		Held held{};
		make(held);
		ce_gl_release();
		const Held first = held;
		const ChimeraGlNameMarks start = marks;
		ChimeraGlNameMarks state = marks;   /* saved */
		int sameLoads = 0, risenLoads = 0;
		GLenum shaderError = GL_NO_ERROR;
		for (int load = 0; load < 20; load++)
		{
			marks = state;   /* the state saved after the load before */
			ce_gl_state_loaded(300 + load);
			const GLenum e = drop(held);
			if (e != GL_NO_ERROR) shaderError = e;
			Held again{};
			make(again);
			ce_gl_release();
			if (same(again, held)) sameLoads++;
			if (std::memcmp(marks.high, state.high, sizeof marks.high) != 0) risenLoads++;
			held = again;
			state = marks;
		}
		std::printf("test_gl_session: 20 loads of a core that deletes the names it held first: the same numbers"
			" after %d, a mark risen after %d; textures %u-%u, shader %u and program %u, now shader %u and program %u;"
			" deleting the held shader's name: GL error 0x%x\n", sameLoads, risenLoads, (unsigned)first.tex[0],
			(unsigned)first.tex[2], (unsigned)first.shader, (unsigned)first.program, (unsigned)held.shader,
			(unsigned)held.program, (unsigned)shaderError);
		std::fflush(stdout);   /* seen even when an assert below ends the run */
		assert(sameLoads == 20 && risenLoads == 0 && same(held, first));
		assert(std::memcmp(marks.high, start.high, sizeof marks.high) == 0);
		assert(shaderError == GL_NO_ERROR);
	}
	ce_gl_session_end();

	/* ---- live-name bitsets (ChimeraGlNameMarksLive, user-decided
	 * 2026-12-16): temporary shaders and scratch textures deleted before a
	 * state save leave holes under high[]. With live bitsets, reserveNames()
	 * frees those dead numbers instead of keeping empty stand-ins, so marks
	 * stay flat and recreated objects keep the same names across 20 loads. ---- */
	assert(ce_gl_start(err, (int32_t)sizeof err) != 0);
	{
		static uint64_t texBits[8], progBits[8];
		static ChimeraGlNameMarksLive live{};
		live.marks = ChimeraGlNameMarks{ CHIMERA_GL_NAME_MARKS_MAGIC, CHIMERA_GL_NAME_KINDS, { 0 } };
		live.live_magic = CHIMERA_GL_NAME_LIVE_MAGIC;
		live.live_kinds = CHIMERA_GL_NAME_KINDS;
		std::memset(texBits, 0, sizeof texBits);
		std::memset(progBits, 0, sizeof progBits);
		live.bits[CHIMERA_GL_NAME_TEXTURE] = reinterpret_cast<uintptr_t>(texBits);
		live.words[CHIMERA_GL_NAME_TEXTURE] = 8;
		live.bits[CHIMERA_GL_NAME_PROGRAM] = reinterpret_cast<uintptr_t>(progBits);
		live.words[CHIMERA_GL_NAME_PROGRAM] = 8;
		assert(ce_gl_dispatch(GL_OP_NAME_MARKS, reinterpret_cast<uintptr_t>(&live), sizeof live, 0, 0, 0) == 1);
		ce_gl_release();
		auto bitsetFor = [&](int kind) -> uint64_t * {
			return kind == CHIMERA_GL_NAME_TEXTURE ? texBits : progBits;
		};
		auto markOne = [&](int kind, GLuint name) {
			if (name == 0) return;
			if (name > live.marks.high[kind]) live.marks.high[kind] = name;
			bitsetFor(kind)[name >> 6] |= (1ull << (name & 63u));
		};
		auto unmarkOne = [&](int kind, GLuint name) {
			if (name == 0) return;
			uint64_t *b = bitsetFor(kind);
			b[name >> 6] &= ~(1ull << (name & 63u));
			if (name == live.marks.high[kind])
			{
				uint32_t top = 0;
				for (uint32_t w = live.words[kind]; w > 0; )
				{
					const uint64_t word = b[--w];
					if (word != 0)
					{
						for (uint32_t b = 64; b > 0; )
						{
							if ((word & (1ull << --b)) != 0)
							{
								top = (w << 6) + b;
								break;
							}
						}
						break;
					}
				}
				live.marks.high[kind] = top;
			}
		};
		auto makeCycle = [&](GLuint &outProg, GLuint &outTex) {
			ChimeraGlArgs_glCreateShader shArgs{ GL_VERTEX_SHADER };
			const GLuint sh1 = (GLuint)call(CHIMERA_GL_OP_glCreateShader, &shArgs); markOne(CHIMERA_GL_NAME_PROGRAM, sh1);
			const GLuint sh2 = (GLuint)call(CHIMERA_GL_OP_glCreateShader, &shArgs); markOne(CHIMERA_GL_NAME_PROGRAM, sh2);
			outProg = (GLuint)ce_gl_dispatch(CHIMERA_GL_OP_glCreateProgram, 0, 0, 0, 0, 0); markOne(CHIMERA_GL_NAME_PROGRAM, outProg);
			ChimeraGlArgs_glDeleteShader d1{ sh1 }; call(CHIMERA_GL_OP_glDeleteShader, &d1); unmarkOne(CHIMERA_GL_NAME_PROGRAM, sh1);
			ChimeraGlArgs_glDeleteShader d2{ sh2 }; call(CHIMERA_GL_OP_glDeleteShader, &d2); unmarkOne(CHIMERA_GL_NAME_PROGRAM, sh2);

			GLuint t[4] = {};
			ChimeraGlArgs_glGenTextures gt{ 3, t }; call(CHIMERA_GL_OP_glGenTextures, &gt);
			for (int i = 0; i < 3; i++) markOne(CHIMERA_GL_NAME_TEXTURE, t[i]);
			ChimeraGlArgs_glGenTextures gtTop{ 1, &t[3] }; call(CHIMERA_GL_OP_glGenTextures, &gtTop);
			markOne(CHIMERA_GL_NAME_TEXTURE, t[3]);
			assert(live.marks.high[CHIMERA_GL_NAME_TEXTURE] == t[3]);
			ChimeraGlArgs_glDeleteTextures dtTop{ 1, &t[3] }; call(CHIMERA_GL_OP_glDeleteTextures, &dtTop);
			unmarkOne(CHIMERA_GL_NAME_TEXTURE, t[3]);
			assert(live.marks.high[CHIMERA_GL_NAME_TEXTURE] == t[2]);
			ChimeraGlArgs_glDeleteTextures dtHoles{ 2, t }; call(CHIMERA_GL_OP_glDeleteTextures, &dtHoles);
			unmarkOne(CHIMERA_GL_NAME_TEXTURE, t[0]);
			unmarkOne(CHIMERA_GL_NAME_TEXTURE, t[1]);
			outTex = t[2];
		};
		auto dropLive = [&](GLuint prog, GLuint tex) {
			ChimeraGlArgs_glDeleteProgram dp{ prog }; call(CHIMERA_GL_OP_glDeleteProgram, &dp); unmarkOne(CHIMERA_GL_NAME_PROGRAM, prog);
			ChimeraGlArgs_glDeleteTextures dt{ 1, &tex }; call(CHIMERA_GL_OP_glDeleteTextures, &dt); unmarkOne(CHIMERA_GL_NAME_TEXTURE, tex);
		};
		struct LiveState
		{
			ChimeraGlNameMarksLive hdr;
			uint64_t tex[8], prog[8];
		};
		auto saveLive = [&](LiveState &s) {
			s.hdr = live;
			std::memcpy(s.tex, texBits, sizeof texBits);
			std::memcpy(s.prog, progBits, sizeof progBits);
		};
		auto restoreLive = [&](const LiveState &s) {
			live = s.hdr;
			std::memcpy(texBits, s.tex, sizeof texBits);
			std::memcpy(progBits, s.prog, sizeof progBits);
			live.bits[CHIMERA_GL_NAME_TEXTURE] = reinterpret_cast<uintptr_t>(texBits);
			live.bits[CHIMERA_GL_NAME_PROGRAM] = reinterpret_cast<uintptr_t>(progBits);
		};

		GLuint firstProg = 0, firstTex = 0;
		makeCycle(firstProg, firstTex);
		ce_gl_release();
		assert(live.marks.high[CHIMERA_GL_NAME_PROGRAM] == 3);
		assert(live.marks.high[CHIMERA_GL_NAME_TEXTURE] == 3);
		LiveState state{};
		saveLive(state);
		GLuint liveProg = firstProg, liveTex = firstTex;
		for (int load = 0; load < 20; load++)
		{
			restoreLive(state);
			ce_gl_state_loaded(400 + load);
			dropLive(liveProg, liveTex);
			GLuint nextProg = 0, nextTex = 0;
			makeCycle(nextProg, nextTex);
			ce_gl_release();
			assert(nextProg == firstProg && nextTex == firstTex);
			assert(live.marks.high[CHIMERA_GL_NAME_PROGRAM] == 3);
			assert(live.marks.high[CHIMERA_GL_NAME_TEXTURE] == 3);
			liveProg = nextProg;
			liveTex = nextTex;
			saveLive(state);
		}
		std::printf("test_gl_session: 20 loads with live-name bitsets and deleted holes: program=%u (high %u), texture=%u (high %u)\n",
			(unsigned)liveProg, (unsigned)live.marks.high[CHIMERA_GL_NAME_PROGRAM],
			(unsigned)liveTex, (unsigned)live.marks.high[CHIMERA_GL_NAME_TEXTURE]);
	}
	ce_gl_session_end();

	/* ---- fences are named by the restored machine too (2026-12-12): the
	 * guest keeps the highest generation of a fence name it was handed
	 * (CHIMERA_GL_NAME_SYNC), and after a load the names start from it.
	 * Before, the generations started from a number taken from the process
	 * and went on across loads, so two loads of one state, or two runs of
	 * one movie in two processes, stored different names ---- */
	{
		static ChimeraGlNameMarks marks;
		auto session = [&]() {
			assert(ce_gl_start(err, (int32_t)sizeof err) != 0);
			marks = ChimeraGlNameMarks{ CHIMERA_GL_NAME_MARKS_MAGIC, CHIMERA_GL_NAME_MARKS_KEPT, { 0 } };
			assert(ce_gl_dispatch(GL_OP_NAME_MARKS, reinterpret_cast<uintptr_t>(&marks), sizeof marks, 0, 0, 0) == 1);
		};
		/* the guest kit's glFenceSync raises the mark */
		auto made = [&]() {
			const uint64_t name = (uint64_t)(uintptr_t)fence();
			const uint32_t gen = (uint32_t)(name >> 32);
			if (gen > marks.high[CHIMERA_GL_NAME_SYNC]) marks.high[CHIMERA_GL_NAME_SYNC] = gen;
			return name;
		};
		session();
		const uint64_t held1 = made(), held2 = made();
		ce_gl_release();
		ce_gl_session_end();
		/* a second process: its first fences are named the same */
		session();
		const uint64_t again1 = made(), again2 = made();
		ce_gl_release();
		std::printf("test_gl_session: the first two fences of two sessions are %#llx %#llx and %#llx %#llx\n",
			(unsigned long long)held1, (unsigned long long)held2, (unsigned long long)again1, (unsigned long long)again2);
		assert(held1 == again1 && held2 == again2);
		const ChimeraGlNameMarks state = marks;   /* the state: the mark is in it */
		auto runFromState = [&](int more) {
			marks = state;
			ce_gl_state_loaded(4);
			std::vector<uint64_t> got;
			for (int i = 0; i < 2 + more; i++) got.push_back(made());
			ce_gl_release();
			return std::vector<uint64_t>(got.begin(), got.begin() + 2);
		};
		const std::vector<uint64_t> first = runFromState(5);
		const std::vector<uint64_t> second = runFromState(0);
		const std::vector<uint64_t> third = runFromState(1);
		std::printf("test_gl_session: after three loads of one state the first two fences are %#llx %#llx,"
			" %#llx %#llx and %#llx %#llx\n", (unsigned long long)first[0], (unsigned long long)first[1],
			(unsigned long long)second[0], (unsigned long long)second[1], (unsigned long long)third[0],
			(unsigned long long)third[1]);
		assert(first == second && second == third);
		/* no name the state holds is a live fence after the load */
		assert(!isSync(reinterpret_cast<GLsync>((uintptr_t)again1)) && !isSync(reinterpret_cast<GLsync>((uintptr_t)again2)));
		for (uint64_t f : first) assert((uint32_t)(f >> 32) > state.high[CHIMERA_GL_NAME_SYNC]);
		ce_gl_release();
		ce_gl_session_end();
	}
	/* a refused second session leaves the bridge to the one that holds it: a
	 * load still gives that one a fresh context, and its end ends the bridge */
	assert(ce_gl_start(err, (int32_t)sizeof err) != 0);
	assert(ce_gl_start(err, (int32_t)sizeof err) == 0);
	{
		const GLuint old = texture();
		ce_gl_release();
		const uint64_t renewed = ce_gl_contexts_renewed();
		ce_gl_state_loaded(9);
		assert(ce_gl_contexts_renewed() == renewed + 1 && !isTexture(old));
	}
	ce_gl_session_end();
	assert(ce_gl_available() == 0);

	/* ---- shadows of mapped buffers (2026-10-19): a mapping the guest flushes
	 * or unmaps is a buffer of its own, filled from the driver and copied back
	 * on the flush and the unmap; a guest that hands in none gets the driver's
	 * pointer, as before ---- */
	assert(ce_gl_start(err, (int32_t)sizeof err) != 0);
	{
		uint8_t pattern[64];
		for (int i = 0; i < 64; i++) pattern[i] = (uint8_t)(i + 1);
		GLuint buf = 0;
		ChimeraGlArgs_glGenBuffers gb{ 1, &buf }; call(CHIMERA_GL_OP_glGenBuffers, &gb);
		ChimeraGlArgs_glBindBuffer bb{ GL_ARRAY_BUFFER, buf }; call(CHIMERA_GL_OP_glBindBuffer, &bb);
		ChimeraGlArgs_glBufferData bd{ GL_ARRAY_BUFFER, 64, pattern, GL_DYNAMIC_DRAW }; call(CHIMERA_GL_OP_glBufferData, &bd);
		auto contents = [&](uint8_t *out) {
			ChimeraGlArgs_glGetBufferSubData gs{ GL_ARRAY_BUFFER, 0, 64, out };
			call(CHIMERA_GL_OP_glGetBufferSubData, &gs);
		};
		assert(ce_gl_dispatch(GL_OP_BUFFER_SIZE, GL_ARRAY_BUFFER, 0, 0, 0, 0) == 64);

		/* a range: filled from the buffer, written back on the unmap */
		alignas(64) uint8_t shadow[32];
		std::memset(shadow, 0xEE, sizeof shadow);
		ChimeraGlArgs_glMapBufferRange mr{ GL_ARRAY_BUFFER, 16, 32, GL_MAP_READ_BIT | GL_MAP_WRITE_BIT };
		const uintptr_t got = ce_gl_dispatch(CHIMERA_GL_OP_glMapBufferRange, reinterpret_cast<uintptr_t>(&mr),
			reinterpret_cast<uintptr_t>(shadow), sizeof shadow, 0, 0);
		assert(got == reinterpret_cast<uintptr_t>(shadow));
		for (int i = 0; i < 32; i++) assert(shadow[i] == pattern[16 + i]);
		std::memcpy(shadow, "WXYZ", 4);
		uint64_t back = 0;
		ChimeraGlArgs_glUnmapBuffer ub{ GL_ARRAY_BUFFER };
		assert(ce_gl_dispatch(CHIMERA_GL_OP_glUnmapBuffer, reinterpret_cast<uintptr_t>(&ub), reinterpret_cast<uintptr_t>(&back), 0, 0, 0) != 0);
		assert(back == reinterpret_cast<uintptr_t>(shadow));
		uint8_t now[64];
		contents(now);
		assert(std::memcmp(now + 16, "WXYZ", 4) == 0 && now[20] == pattern[20] && now[15] == pattern[15]);

		/* a map that lets the range go is not filled */
		std::memset(shadow, 0xEE, sizeof shadow);
		ChimeraGlArgs_glMapBufferRange mi{ GL_ARRAY_BUFFER, 0, 32, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT };
		assert(ce_gl_dispatch(CHIMERA_GL_OP_glMapBufferRange, reinterpret_cast<uintptr_t>(&mi),
			reinterpret_cast<uintptr_t>(shadow), sizeof shadow, 0, 0) == reinterpret_cast<uintptr_t>(shadow));
		assert(shadow[0] == 0xEE && shadow[31] == 0xEE);
		std::memset(shadow, 0x55, sizeof shadow);
		back = 0;
		ce_gl_dispatch(CHIMERA_GL_OP_glUnmapBuffer, reinterpret_cast<uintptr_t>(&ub), reinterpret_cast<uintptr_t>(&back), 0, 0, 0);
		contents(now);
		assert(back == reinterpret_cast<uintptr_t>(shadow) && now[0] == 0x55 && now[31] == 0x55 && now[32] == pattern[32]);

		/* flushed explicitly: only what is flushed reaches the buffer, and a
		 * map only written is not filled (reading it from the driver is slow) */
		std::memset(shadow, 0, sizeof shadow);
		ChimeraGlArgs_glMapBufferRange mf{ GL_ARRAY_BUFFER, 32, 32, GL_MAP_WRITE_BIT | GL_MAP_FLUSH_EXPLICIT_BIT };
		assert(ce_gl_dispatch(CHIMERA_GL_OP_glMapBufferRange, reinterpret_cast<uintptr_t>(&mf),
			reinterpret_cast<uintptr_t>(shadow), sizeof shadow, 0, 0) == reinterpret_cast<uintptr_t>(shadow));
		assert(shadow[0] == 0 && shadow[31] == 0);
		std::memset(shadow, 0x77, sizeof shadow);
		ChimeraGlArgs_glFlushMappedBufferRange fl{ GL_ARRAY_BUFFER, 4, 8 };
		call(CHIMERA_GL_OP_glFlushMappedBufferRange, &fl);
		back = 0;
		ce_gl_dispatch(CHIMERA_GL_OP_glUnmapBuffer, reinterpret_cast<uintptr_t>(&ub), reinterpret_cast<uintptr_t>(&back), 0, 0, 0);
		contents(now);
		assert(now[36] == 0x77 && now[43] == 0x77 && now[44] == pattern[44]);

		/* a whole buffer (glMapBuffer), sized by the host */
		alignas(64) uint8_t whole[64];
		ChimeraGlArgs_glMapBuffer mw{ GL_ARRAY_BUFFER, GL_READ_WRITE };
		assert(ce_gl_dispatch(CHIMERA_GL_OP_glMapBuffer, reinterpret_cast<uintptr_t>(&mw),
			reinterpret_cast<uintptr_t>(whole), sizeof whole, 0, 0) == reinterpret_cast<uintptr_t>(whole));
		assert(whole[36] == 0x77 && whole[44] == pattern[44]);
		whole[63] = 0x99;
		ce_gl_dispatch(CHIMERA_GL_OP_glUnmapBuffer, reinterpret_cast<uintptr_t>(&ub), reinterpret_cast<uintptr_t>(&back), 0, 0, 0);
		contents(now);
		assert(now[63] == 0x99);

		/* a guest built before shadows: the driver's pointer, and nothing given back */
		ChimeraGlArgs_glMapBufferRange mo{ GL_ARRAY_BUFFER, 0, 16, GL_MAP_READ_BIT };
		const uintptr_t driver = call(CHIMERA_GL_OP_glMapBufferRange, &mo);
		assert(driver != 0 && driver != reinterpret_cast<uintptr_t>(shadow) && driver != reinterpret_cast<uintptr_t>(whole));
		assert(call(CHIMERA_GL_OP_glUnmapBuffer, &ub) != 0);

		/* a load that keeps the context (a core that keeps its objects): a
		 * mapping left open by the frames it undid is closed, nothing is copied
		 * and nothing is given back to free; the next map works */
		ce_gl_rebuild_on_state_load(0);
		ChimeraGlArgs_glMapBufferRange ml{ GL_ARRAY_BUFFER, 0, 32, GL_MAP_WRITE_BIT };
		assert(ce_gl_dispatch(CHIMERA_GL_OP_glMapBufferRange, reinterpret_cast<uintptr_t>(&ml),
			reinterpret_cast<uintptr_t>(shadow), sizeof shadow, 0, 0) == reinterpret_cast<uintptr_t>(shadow));
		std::memset(shadow, 0x31, sizeof shadow);
		ce_gl_state_loaded(-1);
		back = 0;
		assert(ce_gl_dispatch(CHIMERA_GL_OP_glUnmapBuffer, reinterpret_cast<uintptr_t>(&ub), reinterpret_cast<uintptr_t>(&back), 0, 0, 0) == 0);
		assert(back == 0);
		call(CHIMERA_GL_OP_glGetError, nullptr);   /* the unmap of a buffer not mapped */
		contents(now);
		assert(now[0] == 0x55 && now[31] == 0x55);
		assert(ce_gl_dispatch(CHIMERA_GL_OP_glMapBufferRange, reinterpret_cast<uintptr_t>(&ml),
			reinterpret_cast<uintptr_t>(shadow), sizeof shadow, 0, 0) == reinterpret_cast<uintptr_t>(shadow));
		ce_gl_dispatch(CHIMERA_GL_OP_glUnmapBuffer, reinterpret_cast<uintptr_t>(&ub), reinterpret_cast<uintptr_t>(&back), 0, 0, 0);
		assert(back == reinterpret_cast<uintptr_t>(shadow));

		/* ...and a persistent one stays open: the restored machine holds it */
		GLuint pbuf = 0;
		ChimeraGlArgs_glGenBuffers gp{ 1, &pbuf }; call(CHIMERA_GL_OP_glGenBuffers, &gp);
		ChimeraGlArgs_glBindBuffer bp{ GL_ARRAY_BUFFER, pbuf }; call(CHIMERA_GL_OP_glBindBuffer, &bp);
		ChimeraGlArgs_glBufferStorage bs{ GL_ARRAY_BUFFER, 64, pattern, GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT };
		call(CHIMERA_GL_OP_glBufferStorage, &bs);
		ChimeraGlArgs_glMapBufferRange mp{ GL_ARRAY_BUFFER, 0, 32, GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_FLUSH_EXPLICIT_BIT };
		const uintptr_t pm = ce_gl_dispatch(CHIMERA_GL_OP_glMapBufferRange, reinterpret_cast<uintptr_t>(&mp),
			reinterpret_cast<uintptr_t>(shadow), sizeof shadow, 0, 0);
		if (pm == 0)
			printf("persistent maps: skipped, the driver has none\n");
		else
		{
			assert(pm == reinterpret_cast<uintptr_t>(shadow));
			ce_gl_state_loaded(-1);
			std::memset(shadow, 0x42, 8);
			ChimeraGlArgs_glFlushMappedBufferRange fp{ GL_ARRAY_BUFFER, 0, 8 };
			call(CHIMERA_GL_OP_glFlushMappedBufferRange, &fp);
			back = 0;
			ce_gl_dispatch(CHIMERA_GL_OP_glUnmapBuffer, reinterpret_cast<uintptr_t>(&ub), reinterpret_cast<uintptr_t>(&back), 0, 0, 0);
			assert(back == reinterpret_cast<uintptr_t>(shadow));
			contents(now);
			assert(now[0] == 0x42 && now[7] == 0x42 && now[8] == pattern[8]);
		}
		ChimeraGlArgs_glDeleteBuffers dp{ 1, &pbuf }; call(CHIMERA_GL_OP_glDeleteBuffers, &dp);
		ce_gl_rebuild_on_state_load(1);
		ce_gl_release();
	}
	ce_gl_session_end();

	/* ---- readbacks, functions a driver lacks, and memory the core does not
	 * have (2026-10-18) ---- */
	assert(ce_gl_start(err, (int32_t)sizeof err) != 0);
	{
		/* rows that overlap (a row length smaller than the width): the guard's
		 * buffer is big enough for what GL writes - the driver wrote past it,
		 * into Chimera's heap, which the guard counts as an overrun */
		const int W = 8192, H = 2;
		colourTarget(W, H, 0.25f, 0.5f, 0.75f);
		packRowLength(1);
		const size_t writes = 16 * (H - 1) + 16 * (size_t)W;   /* RGBA floats: 16 bytes a pixel */
		std::vector<uint8_t> out(writes + 64, 0xAB);
		const uint64_t overrunsBefore = ce_gl_readback_overruns();
		ChimeraGlArgs_glReadPixels rp{ 0, 0, W, H, GL_RGBA, GL_FLOAT, out.data() };
		call(CHIMERA_GL_OP_glReadPixels, &rp);
		std::printf("test_gl_session: overlapping rows, %llu overrun(s)\n",
			(unsigned long long)(ce_gl_readback_overruns() - overrunsBefore));
		assert(ce_gl_readback_overruns() == overrunsBefore);
		for (size_t i = writes; i < out.size(); i++) assert(out[i] == 0xAB);   /* nothing past it */
		packRowLength(0);
		ce_gl_release();

		/* rows with room between them (a row length larger than the width): the
		 * bytes between rows are the guest's and stay so - they used to get
		 * what an earlier readback left in the guard's buffer */
		colourTarget(32, 32, 1.0f, 0.0f, 0.0f);
		std::vector<uint8_t> red(32 * 32 * 4);
		ChimeraGlArgs_glReadPixels first{ 0, 0, 32, 32, GL_RGBA, GL_UNSIGNED_BYTE, red.data() };
		call(CHIMERA_GL_OP_glReadPixels, &first);
		colourTarget(4, 4, 0.0f, 0.0f, 1.0f);
		packRowLength(8);
		std::vector<uint8_t> gaps(32 * 4, 0xAB);   /* stride 32 bytes, 16 of them a row */
		ChimeraGlArgs_glReadPixels rows{ 0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, gaps.data() };
		call(CHIMERA_GL_OP_glReadPixels, &rows);
		for (int r = 0; r < 4; r++)
		{
			for (int x = 0; x < 4; x++) assert(gaps[r * 32 + x * 4 + 2] == 255 && gaps[r * 32 + x * 4] == 0);   /* blue */
			if (r < 3) for (int k = 16; k < 32; k++) assert(gaps[r * 32 + k] == 0xAB);
		}
		packRowLength(0);
		ce_gl_release();

		/* (OpenGL 4.5's: Apple's stops at 4.1, and the bridge refuses what the
		 * driver did not supply, as below) */
		if (glad_glReadnPixels == nullptr || glad_glGetTextureSubImage == nullptr)
			std::printf("glReadnPixels and glGetTextureSubImage: skipped, the driver has none\n");
		else
		{
			/* the same through glReadnPixels and glGetTextureSubImage, which the
			 * guard did not cover: the gaps keep the guest's bytes */
			colourTarget(32, 32, 1.0f, 0.0f, 0.0f);
			call(CHIMERA_GL_OP_glReadPixels, &first);
			colourTarget(4, 4, 0.0f, 1.0f, 0.0f);
			packRowLength(8);
			std::vector<uint8_t> nGaps(32 * 4, 0xAB);
			ChimeraGlArgs_glReadnPixels rn{ 0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, (GLsizei)nGaps.size(), nGaps.data() };
			call(CHIMERA_GL_OP_glReadnPixels, &rn);
			for (int r = 0; r < 4; r++)
			{
				for (int x = 0; x < 4; x++) assert(nGaps[r * 32 + x * 4 + 1] == 255 && nGaps[r * 32 + x * 4] == 0);   /* green */
				if (r < 3) for (int k = 16; k < 32; k++) assert(nGaps[r * 32 + k] == 0xAB);
			}
			GLint boundTex = 0;
			glGetIntegerv(GL_TEXTURE_BINDING_2D, &boundTex);
			std::vector<uint8_t> tGaps(32 * 4, 0xAB);
			ChimeraGlArgs_glGetTextureSubImage ts{ (GLuint)boundTex, 0, 0, 0, 0, 4, 4, 1, GL_RGBA, GL_UNSIGNED_BYTE,
				(GLsizei)tGaps.size(), tGaps.data() };
			call(CHIMERA_GL_OP_glGetTextureSubImage, &ts);
			for (int r = 0; r < 4; r++)
			{
				for (int x = 0; x < 4; x++) assert(tGaps[r * 32 + x * 4 + 1] == 255);
				if (r < 3) for (int k = 16; k < 32; k++) assert(tGaps[r * 32 + k] == 0xAB);
			}
			packRowLength(0);
			ce_gl_release();
		}

		/* a function the driver did not supply, hand-written case and generated:
		 * refused with 0, where calling through the null pointer ended the process */
		auto storage = glad_glBufferStorage;
		glad_glBufferStorage = nullptr;
		ChimeraGlArgs_glBufferStorage bs{ GL_ARRAY_BUFFER, 16, nullptr, 0 };
		assert(call(CHIMERA_GL_OP_glBufferStorage, &bs) == 0);
		glad_glBufferStorage = storage;
		auto blend = glad_glBlendColor;
		glad_glBlendColor = nullptr;
		ChimeraGlArgs_glBlendColor bc{ 0.0f, 0.0f, 0.0f, 0.0f };
		assert(call(CHIMERA_GL_OP_glBlendColor, &bc) == 0);
		glad_glBlendColor = blend;

		/* memory the core does not have: a buffer upload and a readback into it
		 * are refused, as the sandbox answers (here: nothing is the core's) */
		GLuint buf = 0;
		ChimeraGlArgs_glGenBuffers gb{ 1, &buf }; call(CHIMERA_GL_OP_glGenBuffers, &gb);
		ChimeraGlArgs_glBindBuffer bb{ GL_ARRAY_BUFFER, buf }; call(CHIMERA_GL_OP_glBindBuffer, &bb);
		uint8_t bytes[16] = { 1, 2, 3 };
		ce_gl_guest_check(refuseEverything, nullptr);
		ChimeraGlArgs_glBufferData bd{ GL_ARRAY_BUFFER, 16, bytes, GL_STATIC_DRAW };
		call(CHIMERA_GL_OP_glBufferData, &bd);
		std::vector<uint8_t> untouched(4 * 4 * 4, 0xAB);
		ChimeraGlArgs_glReadPixels into{ 0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, untouched.data() };
		call(CHIMERA_GL_OP_glReadPixels, &into);
		/* and the three readbacks the guard covers since 2026-10-18 */
		ChimeraGlArgs_glReadnPixels intoN{ 0, 0, 4, 4, GL_RGBA, GL_UNSIGNED_BYTE, (GLsizei)untouched.size(), untouched.data() };
		call(CHIMERA_GL_OP_glReadnPixels, &intoN);
		GLint texNow = 0;
		glGetIntegerv(GL_TEXTURE_BINDING_2D, &texNow);
		ChimeraGlArgs_glGetTextureSubImage intoT{ (GLuint)texNow, 0, 0, 0, 0, 4, 4, 1, GL_RGBA, GL_UNSIGNED_BYTE,
			(GLsizei)untouched.size(), untouched.data() };
		call(CHIMERA_GL_OP_glGetTextureSubImage, &intoT);
		if (glad_glCreateBuffers != nullptr && glad_glNamedBufferData != nullptr)   /* OpenGL 4.5's */
		{
			GLuint named = 0;
			ChimeraGlArgs_glCreateBuffers cb{ 1, &named };
			call(CHIMERA_GL_OP_glCreateBuffers, &cb);
			glNamedBufferData(named, 16, "0123456789abcdef", GL_STATIC_DRAW);
			ChimeraGlArgs_glGetNamedBufferSubData intoB{ named, 0, 16, untouched.data() };
			call(CHIMERA_GL_OP_glGetNamedBufferSubData, &intoB);
		}
		ce_gl_guest_check(nullptr, nullptr);
		GLint size = -1;
		ChimeraGlArgs_glGetBufferParameteriv gp{ GL_ARRAY_BUFFER, GL_BUFFER_SIZE, &size };
		call(CHIMERA_GL_OP_glGetBufferParameteriv, &gp);
		assert(size == 0);                                   /* the upload was not made */
		for (uint8_t v : untouched) assert(v == 0xAB);       /* nor the readback */
		ce_gl_release();
	}
	ce_gl_session_end();

	assert(ce_gl_start(err, (int32_t)sizeof err) != 0);
	progressAnswers(true);
	ce_gl_session_end();

	std::printf("test_gl_session: ok\n");
	return 0;
}
