#pragma once
/* Lossless H.264 at 16 times the size, for pixel art. H.264 describes a
 * picture in blocks of 16 x 16 pixels, so with every pixel of the machine
 * made one block, a block has a single colour and needs only one of three
 * descriptions: the same as in the last frame, the same as the last frame's
 * block some whole pixels away (scrolling), or a colour. The large picture is
 * never made: frames are compared at the machine's size and written straight
 * as H.264. The quantizers are chosen so that a decoder gets every block's
 * colour back exactly, so the last frame as given is also the last frame as
 * the decoder has it.
 *
 * A colour is turned into 8-bit YUV (BT.709, limited range) once, as in any
 * 4:2:0 video; after that nothing is lost, and the halved colour resolution
 * costs nothing since a block has one colour. */

#include <cstdint>
#include <vector>

namespace chimera::vm {

class H264Blocks
{
public:
	/* a pixel's side in the video, and the largest picture taken: 256 wide
	 * is a video of 4096, what decoders in graphics cards commonly take, and
	 * H.264's level 6 has room for 544 rows of it */
	static constexpr int32_t kSide = 16, kMaxWidth = 256, kMaxHeight = 544;
	/* a frame that stands alone this often, for players to seek to */
	static constexpr int32_t kKeyEvery = 120;

	/* the H.264 level a picture of w x h at this frame rate needs: 60, 61 or
	 * 62 (6.0 to 6.2); 0 when it is too large or too fast for them all */
	static int level(int32_t w, int32_t h, int64_t fpsNum, int64_t fpsDen);

	/* the picture's size, one that level() takes; the frame rate as a
	 * fraction; and the shape of a pixel (sarNum:sarDen, wide to high) */
	H264Blocks(int32_t width, int32_t height, int64_t fpsNum, int64_t fpsDen, int64_t sarNum = 1, int64_t sarDen = 1);
	/* what a decoder is told once, before the first frame */
	const std::vector<uint8_t> &headers() const { return headers_; }
	/* a frame's H.264, and whether it stands alone */
	struct Frame
	{
		std::vector<uint8_t> bytes;
		bool key = false;
	};
	/* the next frame, from its pixels, width * height of them as
	 * 0xAARRGGBB, all alpha alike; good until the next call */
	const Frame &encode(const uint32_t *pixels);

private:
	/* where a block's colour comes from in the last frame, in pixels; not
	 * `known` for a block written as a colour, or outside the picture */
	struct Movement
	{
		int32_t x = 0, y = 0;
		bool known = false;
	};
	class Bits;
	void keyBlocks(Bits &bits, const uint32_t *now) const;
	void changedBlocks(Bits &bits, const uint32_t *now);
	void colour(Bits &bits, const uint32_t *now, int32_t x, int32_t y, uint32_t firstType) const;
	void findScroll(const uint32_t *now, const std::vector<int32_t> &changedRows, Movement found[2]) const;
	void wrap(uint8_t header, std::vector<uint8_t> &out) const;

	int32_t width_, height_;
	int32_t sinceKey_ = 0;
	uint32_t keyId_ = 1;
	std::vector<uint32_t> last_;
	/* the movements of the row above and of the row being written */
	std::vector<Movement> above_, row_;
	std::vector<uint8_t> headers_, content_;
	Frame frame_;
	std::vector<int32_t> changedRows_;
};

} // namespace chimera::vm
