/* Lossless H.264 at 16 times the size (H264Blocks), read back by the ffmpeg
 * the build ships: pictures made up here are written as Encode Video writes
 * them (H264Blocks, NutMuxer, ffmpeg copying the video), the file is decoded,
 * and every pixel of every block of every frame is compared with the colour
 * worked out here from the definition of BT.709. One wrong bit in a frame
 * tears the rest of it, so a frame that compares equal was written right.
 *
 * A stream broken on purpose has to be seen as broken, or the comparison
 * would prove nothing.
 *
 *   CHIMERA_FFMPEG=<ffmpeg> test-h264-blocks
 *
 * Without an ffmpeg the level checks still run and the rest is skipped (77 on
 * Unix, 0 on Windows where tools/run-tests.py counts any exit but 0 as a failure). */
#include "chimera/vm/h264_blocks.hpp"
#include "chimera/vm/nut_muxer.hpp"
#include "chimera/vm/subprocess.hpp"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <vector>

using namespace chimera::vm;
namespace fs = std::filesystem;

namespace {
int failures = 0;
#define CHECK(x) \
	do \
	{ \
		if (!(x)) \
		{ \
			std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
			failures++; \
		} \
	} while (false)

std::string ffmpeg;
fs::path dir;

using Picture = std::vector<uint32_t>;

struct Clip
{
	int32_t w = 0, h = 0;
	std::vector<Picture> frames;
	int64_t fpsNum = 60, fpsDen = 1, sarNum = 1, sarDen = 1;
	/* one bit of this frame turned over, -1 for none */
	int broken = -1;
	/* filled in: the H.264 bytes of each frame, and which stand alone */
	std::vector<size_t> bytes{};
	std::vector<bool> keys{};
};

/* runs ffmpeg to its end; what it said, and whether it ended well */
bool run(const std::vector<std::string> &args, std::string &said)
{
	Subprocess p;
	std::string why;
	p.onLine = [&said](const std::string &line) { said += line + "\n"; };
	if (!p.start(ffmpeg, args, why))
	{
		said = why;
		return false;
	}
	p.closeInput();
	return p.wait(-1) == 0;
}

/* as Encode Video does: the video copied, a sound beside it */
bool write(Clip &clip, const fs::path &file)
{
	Subprocess ff;
	std::string why;
	const std::vector<std::string> format = file.extension() == ".mp4" ? std::vector<std::string>{"-c:a", "aac", "-f", "mp4"}
		: std::vector<std::string>{"-c:a", "flac", "-f", "matroska"};
	std::vector<std::string> args = {"-y", "-f", "nut", "-i", "-", "-c:v", "copy"};
	args.insert(args.end(), format.begin(), format.end());
	args.push_back(file.string());
	if (!ff.start(ffmpeg, args, why)) return false;
	H264Blocks blocks(clip.w, clip.h, clip.fpsNum, clip.fpsDen, clip.sarNum, clip.sarDen);
	NutMuxer mux(clip.w * H264Blocks::kSide, clip.h * H264Blocks::kSide, clip.fpsNum, clip.fpsDen, 44100, 2,
		[&ff](const uint8_t *data, size_t size) { return ff.write(data, size); }, clip.sarNum, clip.sarDen, blocks.headers());
	const std::vector<int16_t> quiet(static_cast<size_t>(44100 * clip.fpsDen / clip.fpsNum) * 2, 0);
	clip.bytes.clear();
	clip.keys.clear();
	bool fed = true;
	for (size_t i = 0; i < clip.frames.size(); i++)
	{
		H264Blocks::Frame frame = blocks.encode(clip.frames[i].data());
		clip.bytes.push_back(frame.bytes.size());
		clip.keys.push_back(frame.key);
		if (clip.broken == static_cast<int>(i)) frame.bytes[frame.bytes.size() / 2] ^= 0x10;
		fed = fed && mux.writeH264(frame.bytes, frame.key) && mux.writeAudio(quiet.data(), quiet.size());
	}
	fed = mux.finish() && fed;
	ff.closeInput();
	const bool ended = ff.wait(-1) == 0;
	if (!ended) std::printf("%s\n", ff.errorTail().c_str());
	return fed && ended;
}

/* BT.709 in limited range, from its definition, for r, g and b of 0 to 1 */
void yuvOf(uint32_t p, uint8_t out[3])
{
	const double r = (p >> 16 & 255) / 255.0, g = (p >> 8 & 255) / 255.0, b = (p & 255) / 255.0;
	const double y = 0.2126 * r + 0.7152 * g + 0.0722 * b;
	out[0] = static_cast<uint8_t>(std::floor(16 + 219 * y + 0.5));
	out[1] = static_cast<uint8_t>(std::floor(128 + 224 * (b - y) / 1.8556 + 0.5));
	out[2] = static_cast<uint8_t>(std::floor(128 + 224 * (r - y) / 1.5748 + 0.5));
}

/* whether the file, decoded, is the clip: "" or what is wrong */
std::string compare(const Clip &clip, const fs::path &file)
{
	const fs::path raw = dir / "back.yuv";
	std::error_code gone;
	fs::remove(raw, gone);
	std::string said;
	if (!run({"-y", "-xerror", "-err_detect", "explode", "-i", file.string(), "-map", "0:v:0", "-fps_mode", "passthrough", "-f", "rawvideo", "-pix_fmt", "yuv420p", raw.string()}, said))
		return "ffmpeg cannot decode it";
	std::ifstream in(raw, std::ios::binary);
	std::vector<uint8_t> got, want;
	uint8_t c[3];
	for (size_t t = 0; t < clip.frames.size(); t++)
		for (int plane = 0; plane < 3; plane++)
		{
			const size_t side = plane == 0 ? H264Blocks::kSide : H264Blocks::kSide / 2, wide = clip.w * side;
			want.resize(wide);
			got.resize(wide * side);
			for (int32_t y = 0; y < clip.h; y++)
			{
				for (int32_t x = 0; x < clip.w; x++)
				{
					yuvOf(clip.frames[t][static_cast<size_t>(y) * clip.w + x], c);
					std::memset(want.data() + x * side, c[plane], side);
				}
				if (!in.read(reinterpret_cast<char *>(got.data()), static_cast<std::streamsize>(got.size())))
					return "frame " + std::to_string(t) + " is not there";
				for (size_t line = 0; line < side; line++)
					if (std::memcmp(got.data() + line * wide, want.data(), wide) != 0)
						return "frame " + std::to_string(t) + ", plane " + std::to_string(plane) + ", row " + std::to_string(y) + " differs";
			}
		}
	if (in.get() != std::ifstream::traits_type::eof()) return "more frames than were written";
	return {};
}

void check(const char *name, Clip clip, const char *container = "mkv")
{
	const fs::path file = dir / (std::string("clip.") + container);
	std::string wrong = write(clip, file) ? compare(clip, file) : "ffmpeg does not take it";
	size_t total = 0;
	for (const size_t n : clip.bytes) total += n;
	std::printf("%s: %zu frames of %d x %d, %zu bytes: %s\n", name, clip.frames.size(), clip.w, clip.h, total, wrong.empty() ? "every block kept" : wrong.c_str());
	CHECK(wrong.empty());
}

std::mt19937 dice(1);
/* any colour at all in each pixel, black and white among them */
Picture noise(int32_t w, int32_t h)
{
	Picture p(static_cast<size_t>(w) * h);
	for (uint32_t &c : p)
	{
		c = 0xFF000000u | (dice() & 0xFFFFFFu);
		if (dice() % 16 == 0) c = dice() % 2 ? 0xFFFFFFFFu : 0xFF000000u;
	}
	return p;
}

/* a scene larger than the picture seen from dx, dy, under a bar that stands
 * still, with something that moves by itself */
Picture scene(int32_t w, int32_t h, int32_t dx, int32_t dy, int32_t t)
{
	static const Picture big = noise(97, 89);
	Picture p(static_cast<size_t>(w) * h);
	for (int32_t y = 0; y < h; y++)
		for (int32_t x = 0; x < w; x++)
			p[static_cast<size_t>(y) * w + x] = y < 8 ? 0xFF204060u + (x / 9 % 2) : big[static_cast<size_t>((y + dy + 890) / 3 % 89) * 97 + (x + dx + 970) / 3 % 97];
	for (int32_t y = 0; y < 8; y++)
		for (int32_t x = 0; x < 8; x++)
			if (20 + y + t < h && 10 + x + 2 * t < w) p[static_cast<size_t>(20 + y + t) * w + 10 + x + 2 * t] = 0xFFF0E010u;
	return p;
}
} // namespace

int main()
{
	/* the level a picture needs, and what is too large or too fast */
	CHECK(H264Blocks::level(256, 240, 39375000, 655171) == 60 && H264Blocks::level(256, 240, 100, 1) == 61 && H264Blocks::level(256, 544, 60, 1) == 61);
	CHECK(H264Blocks::level(256, 544, 120, 1) == 62 && H264Blocks::level(256, 544, 121, 1) == 0 && H264Blocks::level(160, 144, 60, 1) == 60);
	CHECK(H264Blocks::level(257, 240, 60, 1) == 0 && H264Blocks::level(256, 545, 60, 1) == 0 && H264Blocks::level(0, 240, 60, 1) == 0 && H264Blocks::level(256, 240, 60, 0) == 0);

	std::error_code ec;
	if (const char *f = std::getenv("CHIMERA_FFMPEG"); f != nullptr) ffmpeg = f;
	if (ffmpeg.empty() || !fs::is_regular_file(ffmpeg, ec))
	{
		std::printf("SKIP: no ffmpeg (CHIMERA_FFMPEG)\n");
#ifdef _WIN32
		return failures == 0 ? 0 : 1;
#else
		return failures == 0 ? 77 : 1;
#endif
	}
	dir = fs::temp_directory_path() / ("chimera-test-h264-blocks-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(dir);

	/* a NES's picture, all of it new each frame: only colours */
	check("noise", {256, 240, {noise(256, 240), noise(256, 240), noise(256, 240)}, 39375000, 655171, 8, 7}, "mp4");

	/* a picture that stands still costs a few bytes a frame, whatever is on it */
	{
		Clip c{160, 144, std::vector<Picture>(12, noise(160, 144))};
		check("still", c);
		write(c, dir / "still.mkv");
		CHECK(c.keys[0] && !c.keys[1] && c.bytes[1] < 20 && c.bytes[11] < 20);
	}

	/* scrolling both ways at once, back, by more than is looked for, and by
	 * odd steps: the movements a decoder expects have to be expected here too */
	{
		const int32_t at[][2] = {{0, 0}, {0, 0}, {2, 0}, {5, 0}, {5, 3}, {5, -4}, {4, -4}, {3, -5}, {40, -5}, {41, -5}, {42, 11}, {42, 11}};
		Clip c{160, 144, {}};
		for (int32_t t = 0; t < 12; t++) c.frames.push_back(scene(160, 144, at[t][0], at[t][1], t));
		check("scrolling", c);
		write(c, dir / "scrolling.mkv");
		/* copied, not written as colours again */
		CHECK(c.bytes[2] < c.bytes[0] / 5 && c.bytes[5] < c.bytes[0] / 5);
	}

	/* noise with parts of it kept, moved or new, at random: every mix of what a block's neighbours are */
	{
		Clip c{61, 43, {noise(61, 43)}};
		for (int t = 1; t < 60; t++)
		{
			Picture p = c.frames.back();
			for (int n = 0; n < 40; n++)
			{
				const int32_t x = static_cast<int32_t>(dice() % 61), y = static_cast<int32_t>(dice() % 43), mx = static_cast<int32_t>(dice() % 7) - 3,
					my = static_cast<int32_t>(dice() % 7) - 3;
				const bool fresh = dice() % 4 == 0;
				for (int32_t j = y; j < std::min(43, y + 9); j++)
					for (int32_t i = x; i < std::min(61, x + 9); i++)
						p[static_cast<size_t>(j) * 61 + i] = fresh ? 0xFF000000u | (dice() & 0xFFFFFFu)
							: c.frames.back()[static_cast<size_t>((j + my + 43) % 43) * 61 + (i + mx + 61) % 61];
			}
			c.frames.push_back(p);
		}
		check("mixed", c);
	}

	/* past two key frames */
	{
		Clip c{20, 30, {}};
		for (int32_t t = 0; t < 2 * H264Blocks::kKeyEvery + 5; t++) c.frames.push_back(scene(20, 30, t / 2, t / 7, t % 9));
		check("three key frames", c, "mp4");
		write(c, dir / "keys.mp4");
		int keys = 0;
		for (size_t t = 0; t < c.keys.size(); t++)
		{
			keys += c.keys[t];
			CHECK(c.keys[t] == (t % H264Blocks::kKeyEvery == 0));
		}
		CHECK(keys == 3);
	}

	/* the narrowest pictures, where a block has no neighbour on one side, and the largest */
	for (const auto &[w, h] : {std::pair{1, 1}, {1, 40}, {2, 33}, {40, 1}})
		check("narrow", {w, h, {noise(w, h), scene(w, h, 0, 0, 0), scene(w, h, 0, 1, 0), scene(w, h, 1, 1, 1), noise(w, h)}});
	check("largest", {H264Blocks::kMaxWidth, H264Blocks::kMaxHeight, {scene(256, 544, 0, 0, 0), scene(256, 544, 3, 0, 1)}});

	/* the pixels' shape and the frame rate are in the file: with the sound
	 * and the video as Encode Video hands them over */
	{
		Clip c{256, 240, {scene(256, 240, 0, 0, 0), scene(256, 240, 1, 0, 1)}, 39375000, 655171, 8, 7};
		std::string said;
		CHECK(write(c, dir / "shape.mp4"));
		run({"-hide_banner", "-i", (dir / "shape.mp4").string()}, said);
		CHECK(said.find("4096x3840 [SAR 8:7 DAR 128:105]") != std::string::npos && said.find("60.10 fps") != std::string::npos &&
			said.find("yuv420p(tv, bt709") != std::string::npos);
		if (failures > 0) std::printf("%s\n", said.c_str());
	}

	/* broken on purpose: one bit of the third frame turned over is seen */
	{
		Clip c{160, 144, {scene(160, 144, 0, 0, 0), scene(160, 144, 1, 0, 1), noise(160, 144), scene(160, 144, 2, 0, 2)}};
		c.broken = 2;
		CHECK(write(c, dir / "broken.mkv"));
		const std::string wrong = compare(c, dir / "broken.mkv");
		std::printf("one bit turned over: %s\n", wrong.empty() ? "not seen" : wrong.c_str());
		CHECK(!wrong.empty());
		/* and so is one block a shade off in a file that decodes without a complaint */
		c.broken = -1;
		CHECK(write(c, dir / "shade.mkv") && compare(c, dir / "shade.mkv").empty());
		c.frames[3][100 * 160 + 80] ^= 0x040404u;
		CHECK(compare(c, dir / "shade.mkv") == "frame 3, plane 0, row 100 differs");
	}

	std::error_code gone;
	fs::remove_all(dir, gone);
	std::printf("%d failed\n", failures);
	return failures == 0 ? 0 : 1;
}
