/* mcp_pixels.hpp - internal: the picture as raw pixels for the MCP server's
 * get_pixels (issue 731, docs/mcp-server.md "The picture as pixels"). Not part
 * of the ABI.
 *
 * A tool for a bot - a program that plays by looking at the picture every
 * frame - needs the pixels themselves, quickly, and not a PNG. They are given
 * two ways: as base64 text in the answer, or written into a block of shared
 * memory that the agent's program opens by name, so that only a few numbers
 * travel as JSON. The block is local to the computer, as the pipe is: nothing
 * here is a network.
 *
 * The block, little-endian, 64 bytes of header and then the rows:
 *
 *   0   8 bytes  "CHIMPIX1"
 *   8   u32      the header's size (64): where the first row starts
 *   12  u32      the block's size in bytes
 *   16  u64      the sequence: odd while a picture is being written, even
 *                once it is whole; 2 more for every picture
 *   24  s64      the frame the picture is of
 *   32  u32      width, 36 u32 height, 40 u32 stride (bytes a row)
 *   44  4 bytes  the format, "RGBA" or "BGRA"
 *   48  u32      the bytes of the picture (height * stride)
 *   52  12 bytes zero
 *   64           the rows, top first
 *
 * A reader takes the sequence, the rows, and the sequence again, and keeps
 * what it read only when both are the same even number. */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

struct ce_session;
struct cJSON;

namespace chimera
{

/* A named block of shared memory this process made and writes. Its name goes
 * when it is closed or destroyed (on Linux and macOS a name outlives its
 * process until it is removed; on Windows it goes with the last handle). */
class SharedBlock
{
public:
	SharedBlock() = default;
	~SharedBlock();
	SharedBlock(const SharedBlock &) = delete;
	SharedBlock &operator=(const SharedBlock &) = delete;

	/* makes a block of `bytes` under `name` (letters, digits and '-');
	 * false with why */
	bool create(const std::string &name, size_t bytes, std::string &why);
	void close();
	uint8_t *data() const { return base; }
	size_t size() const { return length; }
	const std::string &name() const { return made; }

private:
	uint8_t *base = nullptr;
	size_t length = 0;
	std::string made;
#ifdef _WIN32
	void *handle = nullptr;
#else
	int fd = -1;
#endif
};

/* What a get_pixels call asks for: how, in which order of bytes, and which
 * part of the picture (all of it when width is 0). */
struct PixelAsk
{
	bool shared = false;   /* the shared block, else base64 in the answer */
	bool bgra = false;     /* the bytes of each pixel B, G, R, A; else R, G, B, A */
	int32_t x = 0, y = 0, width = 0, height = 0;
};

/* Reads a call's 'transport', 'format' and 'region' into `ask`; false with why. */
bool mcpReadPixelAsk(const cJSON *arguments, PixelAsk &ask, std::string &why);

/* The picture of the frame the machine is on, `frame`, as `ask` says, its
 * facts added to `out`: frame, width, height, stride, format, transport, and
 * "data" (base64) or the block's name, size, offset and sequence. The block
 * is `block`, made (or made again, larger, under another name) when it is
 * needed. False with why. */
bool mcpPixelsInto(ce_session *s, int64_t frame, const PixelAsk &ask, std::unique_ptr<SharedBlock> &block,
	uint64_t &sequence, cJSON *out, std::string &why);

} // namespace chimera
