#include "chimera/vm/h264_blocks.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <numeric>

namespace chimera::vm {

/* The names in brackets are the H.264 standard's (ITU-T H.264), to look up. */

/* writes numbers of so many bits, highest bit first */
class H264Blocks::Bits
{
public:
	explicit Bits(std::vector<uint8_t> &out) : out_(out) { out_.clear(); }
	void put(uint32_t value, int count)
	{
		held_ = held_ << count | value;
		n_ += count;
		while (n_ >= 8)
		{
			n_ -= 8;
			out_.push_back(static_cast<uint8_t>(held_ >> n_));
		}
	}
	/* a number of any size, small ones short: ue(v) */
	void number(uint32_t v)
	{
		int digits = 1;
		while ((v + 1) >> digits != 0) digits++;
		put(0, digits - 1);
		put(v + 1, digits);
	}
	/* the same below zero too: se(v) */
	void signedNumber(int32_t v) { number(v > 0 ? 2 * static_cast<uint32_t>(v) - 1 : 2 * static_cast<uint32_t>(-v)); }
	/* a 1, then zeros to a whole byte */
	void end()
	{
		put(1, 1);
		if (n_ > 0) put(0, 8 - n_);
	}

private:
	std::vector<uint8_t> &out_;
	uint64_t held_ = 0;
	int n_ = 0;
};

namespace {
struct Yuv
{
	int32_t y, u, v;
};

/* BT.709, limited range, rounded to the nearest: brightness is 0.2126 r +
 * 0.7152 g + 0.0722 b, here in ten thousandths, and u and v are what blue
 * and red differ from it by, over 1.8556 and 1.5748. The 128 inside keeps
 * what is divided above zero */
Yuv yuvOf(uint32_t p)
{
	const int32_t r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
	const int32_t light = 2126 * r + 7152 * g + 722 * b;
	constexpr int32_t forY = 255 * 10000, forU = 255 * 18556, forV = 255 * 15748;
	return {16 + (219 * light + forY / 2) / forY, (128 * forU + 224 * (10000 * b - light) + forU / 2) / forU,
		(128 * forV + 224 * (10000 * r - light) + forV / 2) / forV};
}

/* A block's one number, its first (residual_block_cavlc with a single
 * coefficient): `token` in 6 bits says there is one. A number is never 1 or
 * -1 here, as those are written another way: they come as twice or four times
 * a difference. */
template <class B> void oneNumber(B &bits, int32_t v, uint32_t token)
{
	const uint32_t code = static_cast<uint32_t>(v > 0 ? 2 * v - 4 : -2 * v - 3);
	bits.put(token, 6);
	if (code < 14) bits.put(1, static_cast<int>(code) + 1);
	else if (code < 30)
	{
		bits.put(1, 15);
		bits.put(code - 14, 4);
	}
	else
	{
		bits.put(1, 16);
		bits.put(code - 30, 12);
	}
	bits.put(1, 1); /* no zeros before it */
}

int32_t middle(int32_t a, int32_t b, int32_t c)
{
	return std::max(std::min(a, b), std::min(std::max(a, b), c));
}
} // namespace

int H264Blocks::level(int32_t w, int32_t h, int64_t fpsNum, int64_t fpsDen)
{
	if (w < 1 || h < 1 || w > kMaxWidth || h > kMaxHeight || fpsNum < 1 || fpsDen < 1) return 0;
	/* the blocks a second a decoder of each level keeps up with (MaxMBPS) */
	const double blocks = static_cast<double>(w) * h * static_cast<double>(fpsNum) / static_cast<double>(fpsDen);
	return blocks <= 4177920 ? 60 : blocks <= 8355840 ? 61 : blocks <= 16711680 ? 62 : 0;
}

H264Blocks::H264Blocks(int32_t width, int32_t height, int64_t fpsNum, int64_t fpsDen, int64_t sarNum, int64_t sarDen)
	: width_(width), height_(height), above_(static_cast<size_t>(width)), row_(static_cast<size_t>(width))
{
	const int64_t rate = std::max<int64_t>(1, std::gcd(fpsNum, fpsDen));
	fpsNum /= rate;
	fpsDen /= rate;
	if (sarNum < 1 || sarDen < 1) sarNum = sarDen = 1;
	const int64_t shape = std::gcd(sarNum, sarDen);
	sarNum /= shape;
	sarDen /= shape;
	/* 16 bits a side is what the header has room for */
	while (sarNum > 65535 || sarDen > 65535)
	{
		sarNum = std::max<int64_t>(1, sarNum / 2);
		sarDen = std::max<int64_t>(1, sarDen / 2);
	}
	{
		/* the sequence (seq_parameter_set) */
		Bits b(content_);
		b.put(66, 8);   /* Baseline, and within what every */
		b.put(0xC0, 8); /* decoder of it has (Constrained Baseline) */
		b.put(static_cast<uint32_t>(level(width, height, fpsNum, fpsDen)), 8);
		b.number(0);
		b.number(12); /* frames are counted in 16 bits */
		b.number(2);  /* frames are shown in the order they come */
		b.number(1);  /* one earlier frame is looked at */
		b.put(0, 1);
		b.number(static_cast<uint32_t>(width) - 1);
		b.number(static_cast<uint32_t>(height) - 1);
		b.put(1, 1); /* whole frames, no fields */
		b.put(1, 1);
		b.put(0, 1); /* nothing cut off */
		b.put(1, 1); /* how to show it follows (vui_parameters) */
		b.put(1, 1);
		if (sarNum == sarDen) b.put(1, 8); /* square pixels */
		else
		{
			b.put(255, 8); /* a pixel's shape as two numbers */
			b.put(static_cast<uint32_t>(sarNum), 16);
			b.put(static_cast<uint32_t>(sarDen), 16);
		}
		b.put(0, 1);
		b.put(1, 1);
		b.put(5, 3);
		b.put(0, 1); /* limited range */
		b.put(1, 1);
		for (int i = 0; i < 3; i++) b.put(1, 8); /* BT.709: primaries, transfer, matrix */
		b.put(0, 1);
		/* the exact frame rate, when it fits; the file's own times say it too */
		const bool timed = fpsNum > 0 && fpsDen > 0 && fpsNum <= INT32_MAX && fpsDen <= INT32_MAX;
		b.put(timed, 1);
		if (timed)
		{
			b.put(static_cast<uint32_t>(fpsDen), 32);
			b.put(static_cast<uint32_t>(2 * fpsNum), 32); /* counted in half frames */
			b.put(1, 1);
		}
		b.put(0, 4);
		b.end();
		wrap(0x67, headers_);
	}
	{
		/* the pictures (pic_parameter_set) */
		Bits b(content_);
		b.number(0);
		b.number(0);
		b.put(0, 2);
		for (int i = 0; i < 3; i++) b.number(0);
		b.put(0, 3);
		b.signedNumber(-4); /* brightness at quantizer 22: twice a difference comes back as the difference */
		b.signedNumber(0);
		b.signedNumber(-12); /* colour at 10: four times a difference does */
		b.put(1, 1);         /* a frame says that its edges are not smoothed */
		b.put(0, 2);
		b.end();
		wrap(0x68, headers_);
	}
}

/* what is in content_, as a unit of its own (nal_unit) at the end of out. Two
 * zero bytes and one of 3 or less would read as the start of a unit: a 3 goes
 * between them */
void H264Blocks::wrap(uint8_t header, std::vector<uint8_t> &out) const
{
	out.insert(out.end(), {0, 0, 0, 1, header});
	int zeros = 0;
	for (const uint8_t byte : content_)
	{
		if (zeros >= 2 && byte <= 3)
		{
			out.push_back(3);
			zeros = 0;
		}
		out.push_back(byte);
		zeros = byte == 0 ? zeros + 1 : 0;
	}
}

const H264Blocks::Frame &H264Blocks::encode(const uint32_t *pixels)
{
	const bool key = frame_.key = last_.empty() || sinceKey_ == kKeyEvery;
	if (key)
	{
		sinceKey_ = 0;
		keyId_ ^= 1;
	}
	Bits bits(content_);
	bits.number(0);
	bits.number(key ? 7 : 5); /* colours only, or the last frame's blocks too */
	bits.number(0);
	bits.put(static_cast<uint32_t>(sinceKey_), 16);
	if (key) bits.number(keyId_); /* two key frames in a row differ in it */
	bits.put(0, key ? 2 : 3);
	bits.signedNumber(0);
	bits.number(1); /* edges are not smoothed */
	if (key) keyBlocks(bits, pixels);
	else changedBlocks(bits, pixels);
	bits.end();
	sinceKey_++;
	last_.assign(pixels, pixels + static_cast<size_t>(width_) * height_);
	frame_.bytes.clear();
	wrap(key ? 0x65 : 0x41, frame_.bytes);
	return frame_;
}

void H264Blocks::keyBlocks(Bits &bits, const uint32_t *now) const
{
	for (int32_t y = 0; y < height_; y++)
		for (int32_t x = 0; x < width_; x++) colour(bits, now, x, y, 0);
}

/* a block of one colour, as what it differs by from the block to its left, or
 * from the one above in the first column, or from grey (Intra_16x16) */
void H264Blocks::colour(Bits &bits, const uint32_t *now, int32_t x, int32_t y, uint32_t firstType) const
{
	const uint32_t *p = now + static_cast<size_t>(y) * width_ + x;
	Yuv from{128, 128, 128};
	uint32_t brightnessFrom = 2, colourFrom = 0;
	if (x > 0)
	{
		from = yuvOf(p[-1]);
		brightnessFrom = colourFrom = 1;
	}
	else if (y > 0)
	{
		from = yuvOf(p[-width_]);
		brightnessFrom = 0;
		colourFrom = 2;
	}
	const Yuv is = yuvOf(*p);
	const int32_t dy = is.y - from.y, du = is.u - from.u, dv = is.v - from.v;
	const bool coloured = du != 0 || dv != 0;
	bits.number(firstType + 1 + brightnessFrom + (coloured ? 4 : 0));
	bits.number(colourFrom);
	bits.signedNumber(0);
	if (dy == 0) bits.put(1, 1);
	else oneNumber(bits, 2 * dy, 5);
	if (!coloured) return;
	for (const int32_t d : {du, dv})
		if (d == 0) bits.put(1, 2);
		else oneNumber(bits, 4 * d, 7);
}

/* how far the picture seems to have moved sideways, and how far up or down: of
 * up to 16 pixels each way, the one that most pixels of a few changed rows
 * agree with. Only the video's size depends on it, never the picture */
void H264Blocks::findScroll(const uint32_t *now, const std::vector<int32_t> &changedRows, Movement found[2]) const
{
	const size_t rows = std::min<size_t>(8, changedRows.size());
	int64_t most[2] = {-1, -1};
	for (int32_t d = -16; d <= 16; d++)
	{
		if (d == 0) continue;
		int64_t agree[2] = {0, 0};
		for (size_t i = 0; i < rows; i++)
		{
			const int32_t y = changedRows[i * changedRows.size() / rows];
			const uint32_t *is = now + static_cast<size_t>(y) * width_, *was = last_.data() + static_cast<size_t>(y) * width_;
			for (int32_t x = std::max(0, -d); x < std::min(width_, width_ - d); x++) agree[0] += is[x] == was[x + d];
			if (y + d < 0 || y + d >= height_) continue;
			was = last_.data() + static_cast<size_t>(y + d) * width_;
			for (int32_t x = 0; x < width_; x++) agree[1] += is[x] == was[x];
		}
		for (int k = 0; k < 2; k++)
			if (agree[k] > most[k])
			{
				most[k] = agree[k];
				found[k] = k == 0 ? Movement{d, 0, true} : Movement{0, d, true};
			}
	}
}

void H264Blocks::changedBlocks(Bits &bits, const uint32_t *now)
{
	const size_t rowBytes = static_cast<size_t>(width_) * sizeof(uint32_t);
	changedRows_.clear();
	for (int32_t y = 0; y < height_; y++)
		if (std::memcmp(now + static_cast<size_t>(y) * width_, last_.data() + static_cast<size_t>(y) * width_, rowBytes) != 0)
			changedRows_.push_back(y);
	const Movement still{0, 0, true};
	Movement scroll[2];
	bool scrollFound = false;
	uint32_t unchanged = 0; /* blocks passed over since the last one written (mb_skip_run) */
	size_t next = 0;
	for (int32_t y = 0; y < height_; y++)
	{
		if (next == changedRows_.size() || changedRows_[next] != y)
		{
			unchanged += static_cast<uint32_t>(width_);
			std::fill(above_.begin(), above_.end(), still);
			continue;
		}
		next++;
		for (int32_t x = 0; x < width_; x++)
		{
			const size_t at = static_cast<size_t>(y) * width_ + x;
			const uint32_t is = now[at];
			const auto fits = [&](const Movement &m) {
				return m.x >= -128 && m.x < 128 && m.y >= -32 && m.y < 32 && x + m.x >= 0 && x + m.x < width_ && y + m.y >= 0 &&
					y + m.y < height_ && last_[at + static_cast<ptrdiff_t>(m.y) * width_ + m.x] == is;
			};
			/* the movement a decoder expects, from the blocks to the left,
			 * above and above to the right (8.4.1.3) */
			const Movement left = x > 0 ? row_[x - 1] : Movement{};
			const Movement up = y > 0 ? above_[x] : Movement{};
			const Movement corner = y == 0 ? Movement{} : x + 1 < width_ ? above_[x + 1] : x > 0 ? above_[x - 1] : Movement{};
			Movement expected = still;
			if (y == 0)
			{
				if (left.known) expected = left;
			}
			else if (left.known + up.known + corner.known == 1) expected = left.known ? left : up.known ? up : corner;
			else expected = {middle(left.x, up.x, corner.x), middle(left.y, up.y, corner.y), true};
			/* and the one it takes for a block passed over (8.4.1.1) */
			const auto isStill = [](const Movement &m) { return m.known && m.x == 0 && m.y == 0; };
			const Movement passed = x == 0 || y == 0 || isStill(left) || isStill(up) ? still : expected;
			if (fits(passed))
			{
				unchanged++;
				row_[x] = passed;
				continue;
			}
			bits.number(unchanged);
			unchanged = 0;
			Movement best;
			int32_t bestFar = 0;
			const auto consider = [&](const Movement &m) {
				if (!m.known || !fits(m)) return;
				const int32_t far = std::abs(m.x - expected.x) + std::abs(m.y - expected.y);
				if (!best.known || far < bestFar)
				{
					best = m;
					bestFar = far;
				}
			};
			for (const Movement &m : {expected, still, left, up}) consider(m);
			if (!best.known)
			{
				if (!scrollFound) findScroll(now, changedRows_, scroll);
				scrollFound = true;
				consider(scroll[0]);
				consider(scroll[1]);
			}
			row_[x] = best;
			if (!best.known)
			{
				colour(bits, now, x, y, 5);
				continue;
			}
			/* moved: P_L0_16x16, in quarters of a pixel of the video */
			bits.number(0);
			bits.signedNumber(4 * kSide * (best.x - expected.x));
			bits.signedNumber(4 * kSide * (best.y - expected.y));
			bits.number(0);
		}
		above_.swap(row_);
	}
	if (unchanged > 0) bits.number(unchanged);
}

} // namespace chimera::vm
