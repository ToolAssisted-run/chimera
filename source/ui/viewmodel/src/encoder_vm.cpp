#include "chimera/vm/encoder_vm.hpp"
#include "chimera/vm/tr.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <numeric>
#include <set>
#include <tuple>

#include "chimera/engine.h"
#include "chimera/vm/h264_blocks.hpp"
#include "chimera/vm/nut_muxer.hpp"
#include "chimera/vm/subprocess.hpp"

namespace chimera::vm {

namespace fs = std::filesystem;

const char *const EncoderViewModel::kDefaultCommand = "-c:v libx264 -c:a aac -pix_fmt yuv420p -f mp4";
const char *const EncoderViewModel::kLossless16x = "chimera_16x";

const std::vector<EncoderViewModel::Preset> &EncoderViewModel::presets()
{
	/* Chimera's (its issue 323): the default, four for YouTube at 2160 lines, four at full colour */
	static const std::vector<Preset> list = {
		{"encoder.preset_mp4", kDefaultCommand},
		/* at 2160 lines in the shape the machine shows (dar: a PC-98's
		 * 640x400 is 4:3), square pixels (issue 375) */
		{"encoder.preset_landscape_smooth", "-vf scale=trunc(2160*dar/2)*2:2160:flags=lanczos,setsar=1 -c:v libx264 -crf 12 -pix_fmt yuv420p -c:a aac -b:a 384k -f mp4"},
		{"encoder.preset_landscape_sharp", "-vf scale=trunc(2160*dar/2)*2:2160:flags=neighbor,setsar=1 -c:v libx264 -crf 12 -pix_fmt yuv420p -c:a aac -b:a 384k -f mp4"},
		{"encoder.preset_portrait_smooth", "-vf scale=2160:trunc(2160/dar/2)*2:flags=lanczos,setsar=1 -c:v libx264 -crf 12 -pix_fmt yuv420p -c:a aac -b:a 384k -f mp4"},
		{"encoder.preset_portrait_sharp", "-vf scale=2160:trunc(2160/dar/2)*2:flags=neighbor,setsar=1 -c:v libx264 -crf 12 -pix_fmt yuv420p -c:a aac -b:a 384k -f mp4"},
		/* full colour, FLAC sound: the RGB ones keep every pixel and sample;
		 * the YUV one changes some colours by a level (issue 375) */
		{"encoder.preset_444", "-c:v libx264 -qp 0 -pix_fmt yuv444p -c:a flac -f matroska"},
		{"encoder.preset_h264_rgb", "-c:v libx264rgb -qp 0 -pix_fmt rgb24 -c:a flac -f matroska"},
		{"encoder.preset_h265_rgb", "-c:v libx265 -x265-params lossless=1 -pix_fmt gbrp -c:a flac -f matroska"},
		{"encoder.preset_ut_video", "-c:v utvideo -pix_fmt gbrp -c:a flac -f matroska"},
		/* pixel art 16 times the size, made by Chimera itself (kLossless16x) */
		{"encoder.preset_lossless16x", "-c:v chimera_16x -c:a aac -b:a 384k -f mp4"},
	};
	return list;
}

std::pair<int64_t, int64_t> EncoderViewModel::pixelShape(int32_t sw, int32_t sh, int32_t vw, int32_t vh)
{
	if (sw <= 0 || sh <= 0 || vw <= 0 || vh <= 0) return {1, 1};
	const int64_t num = static_cast<int64_t>(vw) * sh, den = static_cast<int64_t>(vh) * sw, g = std::gcd(num, den);
	return {num / g, den / g};
}

std::string EncoderViewModel::extensionOf(const std::string &command)
{
	const std::vector<std::string> words = splitCommandLine(command);
	for (size_t i = 0; i + 1 < words.size(); i++)
		if (words[i] == "-f") return words[i + 1] == "matroska" ? "mkv" : words[i + 1];
	return {};
}

namespace {
constexpr int32_t kRate = 44100;

/* the picture at another size: stretched to it, or kept in shape with black
 * bars (pad); nearest pixel, so pixel art stays sharp */
void scaleInto(const uint32_t *src, int32_t sw, int32_t sh, std::vector<uint32_t> &dst, int32_t dw, int32_t dh, bool padded)
{
	dst.assign(static_cast<size_t>(dw) * dh, 0xFF000000u);
	int32_t ox = 0, oy = 0, w = dw, h = dh;
	if (padded && sw > 0 && sh > 0)
	{
		if (static_cast<int64_t>(dw) * sh > static_cast<int64_t>(dh) * sw) w = static_cast<int32_t>(static_cast<int64_t>(dh) * sw / sh);
		else h = static_cast<int32_t>(static_cast<int64_t>(dw) * sh / sw);
		ox = (dw - w) / 2;
		oy = (dh - h) / 2;
	}
	for (int32_t y = 0; y < h; y++)
	{
		const int32_t sy = static_cast<int32_t>(static_cast<int64_t>(y) * sh / h);
		for (int32_t x = 0; x < w; x++)
			dst[static_cast<size_t>(y + oy) * dw + (x + ox)] = src[static_cast<size_t>(sy) * sw + static_cast<int32_t>(static_cast<int64_t>(x) * sw / w)] | 0xFF000000u;
	}
}

/* the picture at w x h, nearest pixel, in the middle of a black dw x dh
 * (One file at the largest size, with Pad); one larger than that is made
 * smaller to fit, kept in shape */
void centerInto(const uint32_t *src, int32_t sw, int32_t sh, std::vector<uint32_t> &dst, int32_t dw, int32_t dh, int32_t w, int32_t h)
{
	if (w > dw || h > dh)
	{
		if (static_cast<int64_t>(w) * dh > static_cast<int64_t>(h) * dw) h = std::max<int32_t>(1, static_cast<int32_t>(static_cast<int64_t>(dw) * h / w)), w = dw;
		else w = std::max<int32_t>(1, static_cast<int32_t>(static_cast<int64_t>(dh) * w / h)), h = dh;
	}
	dst.assign(static_cast<size_t>(dw) * dh, 0xFF000000u);
	const int32_t ox = (dw - w) / 2, oy = (dh - h) / 2;
	for (int32_t y = 0; y < h; y++)
	{
		const int32_t sy = static_cast<int32_t>(static_cast<int64_t>(y) * sh / h);
		for (int32_t x = 0; x < w; x++)
			dst[static_cast<size_t>(y + oy) * dw + (x + ox)] = src[static_cast<size_t>(sy) * sw + static_cast<int32_t>(static_cast<int64_t>(x) * sw / w)] | 0xFF000000u;
	}
}
} // namespace

/* one encode, its writing on the machine's thread */
struct EncoderViewModel::Job
{
	std::string ffmpeg, base, ext, command;
	int32_t outW = 0, outH = 0;
	bool resize = false, pad = false, audioSync = true;
	/* the frame rate asked for, 0 for the game's own */
	int64_t rate = 0;
	/* what is drawn over the picture, put in by the window (Capture OSD, Capture Lua) */
	bool osd = false, lua = false;
	std::function<void(std::vector<uint32_t> &, int32_t &, int32_t &, double, double, bool)> compose;
	SessionViewModel *session = nullptr;
	std::vector<uint32_t> composed;
	int64_t from = 0, to = 0;
	std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
	RecentRate recentRate{{{0.0, 0}}};

	/* the current file */
	std::unique_ptr<Subprocess> process;
	std::unique_ptr<NutMuxer> muxer;
	/* the picture made H.264 here (kLossless16x), not by ffmpeg */
	bool lossless16x = false;
	std::unique_ptr<H264Blocks> blocks;
	int32_t w = 0, h = 0;
	/* a pixel's shape, wide to high */
	std::pair<int64_t, int64_t> shape{1, 1};
	int segment = 0;
	std::vector<std::string> files;
	/* the stretchers' arithmetic (Chimera's AVSync) */
	int64_t fpsNum = 60, fpsDen = 1, soundRemainder = 0, extraAudio = 0;
	std::vector<int16_t> fifo, chunk;
	std::vector<uint32_t> scaled;
	std::mutex levelsM;
	double peakL = 0, peakR = 0;
	std::string error;
	/* a script's client.pause_av: the frames run meanwhile are not written */
	std::shared_ptr<std::atomic<bool>> paused;

	/* One file at the largest size (issue 815): the range played a first
	 * time only to see each picture's size and pixel shape (`seen`), then
	 * every frame written at the largest (fitW x fitH, its pixels fitShape) */
	bool largest = false;
	/* 1 while the pictures are measured, 2 while they are written */
	std::atomic<int> pass{2};
	std::set<std::tuple<int32_t, int32_t, int64_t, int64_t>> seen;
	bool fitted = false;
	int32_t fitW = 0, fitH = 0;
	std::pair<int64_t, int64_t> fitShape{1, 1};
	/* the view's own: the pass the progress last showed */
	int shownPass = 0;

	/* a picture of w x h whose pixels are `of` wide to high, in pixels of
	 * the file's shape: stretched along the side that keeps every pixel */
	std::pair<int32_t, int32_t> fittedSize(int32_t w, int32_t h, std::pair<int64_t, int64_t> of) const
	{
		const int64_t num = of.first * fitShape.second, den = of.second * fitShape.first;
		if (num == den || num <= 0 || den <= 0) return {w, h};
		if (num > den) return {static_cast<int32_t>((static_cast<int64_t>(w) * num + den / 2) / den), h};
		return {w, static_cast<int32_t>((static_cast<int64_t>(h) * den + num / 2) / num)};
	}
	/* between the two passes: the size every frame is written at. Pixels of
	 * one shape are kept in it; pictures of different shapes are written in
	 * square pixels. Nothing seen (every frame paused): as without the option */
	void settle()
	{
		fitted = !seen.empty();
		if (fitted)
		{
			const auto &first = *seen.begin();
			fitShape = {std::get<2>(first), std::get<3>(first)};
			for (const auto &t : seen)
				if (std::get<2>(t) != fitShape.first || std::get<3>(t) != fitShape.second) fitShape = {1, 1};
			fitW = fitH = 0;
			for (const auto &[w, h, a, b] : seen)
			{
				const auto [fw, fh] = fittedSize(w, h, {a, b});
				fitW = std::max(fitW, fw);
				fitH = std::max(fitH, fh);
			}
		}
		pass.store(2);
	}

	std::string fileName() const { return base + (segment == 0 ? "" : "_" + std::to_string(segment)) + ext; }

	bool open(std::string &why)
	{
		if (lossless16x && H264Blocks::level(w, h, fpsNum, fpsDen) == 0)
		{
			char fps[32];
			std::snprintf(fps, sizeof fps, "%.2f", static_cast<double>(fpsNum) / static_cast<double>(fpsDen));
			why = tr("encoder.lossless16x_too_large", {std::to_string(H264Blocks::kMaxWidth), std::to_string(H264Blocks::kMaxHeight),
				std::to_string(w), std::to_string(h), fps});
			return false;
		}
		process = std::make_unique<Subprocess>();
		std::vector<std::string> args = {"-y", "-f", "nut", "-i", "-"};
		/* a rate asked for: ffmpeg repeats frames to keep to it, so a 35
		 * frames-a-second game at 60 keeps every frame (issue 547) */
		if (rate > 0) args.insert(args.end(), {"-r", std::to_string(rate)});
		for (const std::string &word : splitCommandLine(command)) args.push_back(word == kLossless16x ? "copy" : word);
		args.push_back(fileName());
		if (!process->start(ffmpeg, args, why)) return false;
		Subprocess *p = process.get();
		blocks = lossless16x ? std::make_unique<H264Blocks>(w, h, fpsNum, fpsDen, shape.first, shape.second) : nullptr;
		const int32_t side = blocks ? H264Blocks::kSide : 1;
		muxer = std::make_unique<NutMuxer>(w * side, h * side, fpsNum, fpsDen, kRate, 2, [p](const uint8_t *d, size_t n) { return p->write(d, n); },
			shape.first, shape.second, blocks ? blocks->headers() : std::vector<uint8_t>{});
		files.push_back(fileName());
		if (!muxer->failed()) return true;
		why = died();
		return false;
	}
	std::string died()
	{
		if (!process) return tr("encoder.ffmpeg_not_running");
		process->closeInput();
		process->wait(5000);
		const std::string tail = process->errorTail();
		return tail.empty() ? tr("encoder.ffmpeg_stopped") : tr("encoder.ffmpeg_stopped_saying", {tail});
	}
	/* finishes the current file; false with why when ffmpeg did not end well */
	bool close(std::string &why)
	{
		if (!muxer) return true;
		const bool fed = muxer->finish();
		muxer.reset();
		process->closeInput();
		/* how long ffmpeg takes to finish the file, at most */
		int code = process->wait(20000);
		if (code < 0)
		{
			process->kill();
			code = process->wait(-1);
		}
		const std::string tail = process->errorTail();
		process.reset();
		if (fed && code == 0) return true;
		why = tail.empty() ? tr("encoder.ffmpeg_ended", {std::to_string(code)}) : tr("encoder.ffmpeg_ended_saying", {std::to_string(code), tail});
		return false;
	}
	bool video(const uint32_t *px, std::string &why)
	{
		const H264Blocks::Frame *coded = blocks ? &blocks->encode(px) : nullptr;
		if (coded ? !muxer->writeH264(coded->bytes, coded->key) : !muxer->writeVideo(px, static_cast<size_t>(w) * h))
		{
			why = died();
			return false;
		}
		return true;
	}
	bool audio(const int16_t *s, size_t n, std::string &why)
	{
		if (!muxer->writeAudio(s, n))
		{
			why = died();
			return false;
		}
		return true;
	}

	/* the frame's picture as it is written before any size is asked for:
	 * what is drawn over it, by the window, as Chimera's: what scripts draw
	 * at the picture's own size (Capture Lua), or the picture as the window
	 * shows it, at the size of its picture area (Capture OSD), in square
	 * pixels (`square`). Measuring, it is drawn over only when that changes
	 * its size (Capture OSD) */
	bool picture(ce_session *s, const uint32_t *&px, int32_t &sw, int32_t &sh, bool &square, bool measuring, std::string &why)
	{
		px = ce_session_video(s);
		sw = ce_session_video_width(s);
		sh = ce_session_video_height(s);
		square = false;
		if (px == nullptr || sw <= 0 || sh <= 0)
		{
			why = tr("encoder.no_picture");
			return false;
		}
		if ((osd || (lua && !measuring)) && compose && session != nullptr)
		{
			composed.assign(px, px + static_cast<size_t>(sw) * sh);
			for (uint32_t &p : composed) p |= 0xFF000000u;
			double shownW = 0, shownH = 0;
			SessionViewModel::shownSize(s, shownW, shownH);
			int32_t cw = sw, ch = sh;
			if (!session->onWindowWait([&] { compose(composed, cw, ch, shownW, shownH, osd); }))
			{
				why = tr("encoder.window_closing");
				return false;
			}
			if (cw <= 0 || ch <= 0 || composed.size() < static_cast<size_t>(cw) * ch)
			{
				why = tr("encoder.no_picture");
				return false;
			}
			px = composed.data();
			sw = cw;
			sh = ch;
			square = osd;
		}
		return true;
	}
	/* the pixel shape of a frame's picture of sw x sh, as the machine shows it */
	static std::pair<int64_t, int64_t> shapeOf(ce_session *s, int32_t sw, int32_t sh, bool square)
	{
		return square ? std::make_pair(int64_t{1}, int64_t{1}) : pixelShape(sw, sh, ce_session_virtual_width(s), ce_session_virtual_height(s));
	}
	/* the first pass of One file at the largest size: the picture's size and shape seen */
	bool measure(ce_session *s, std::string &why)
	{
		if (paused && paused->load()) return true;
		const uint32_t *px = nullptr;
		int32_t sw = 0, sh = 0;
		bool square = false;
		if (!picture(s, px, sw, sh, square, true, why)) return false;
		const auto shape = shapeOf(s, sw, sh, square);
		seen.emplace(sw, sh, shape.first, shape.second);
		return true;
	}

	bool frame(ce_session *s, std::string &why)
	{
		if (pass.load() == 1) return measure(s, why);
		if (paused && paused->load()) return true;
		int32_t pairs = 0;
		/* at 44100 Hz, the rate the stream says, whatever the core mixes at */
		const int16_t *samples = ce_session_sound(s, &pairs);
		const uint32_t *px = nullptr;
		int32_t sw = 0, sh = 0;
		bool square = false;
		if (!picture(s, px, sw, sh, square, false, why)) return false;
		/* the picture at the size asked for */
		const uint32_t *pic = px;
		int32_t pw = sw, ph = sh;
		if (resize && outW > 0 && outH > 0)
		{
			scaleInto(px, sw, sh, scaled, outW, outH, pad);
			pic = scaled.data();
			pw = outW;
			ph = outH;
		}
		else if (fitted)
		{
			/* One file at the largest size: each picture in the middle with
			 * borders (Pad), or stretched to fill it; first made the file's
			 * pixel shape, so it is shown as the machine shows it */
			if (pad)
			{
				const auto [fw, fh] = fittedSize(sw, sh, shapeOf(s, sw, sh, square));
				centerInto(px, sw, sh, scaled, fitW, fitH, fw, fh);
			}
			else
				scaleInto(px, sw, sh, scaled, fitW, fitH, false);
			pic = scaled.data();
			pw = fitW;
			ph = fitH;
		}
		else
		{
			scaled.assign(px, px + static_cast<size_t>(sw) * sh);
			for (uint32_t &p : scaled) p |= 0xFF000000u;
			pic = scaled.data();
		}
		/* the first frame says the size; a new size, a new file */
		if (!muxer || pw != w || ph != h)
		{
			if (muxer)
			{
				if (!close(why)) return false;
				segment++;
			}
			w = pw;
			h = ph;
			/* the shape the machine shows its picture in; a size asked for
			 * and the window's picture are square pixels; one file at the
			 * largest size is in the shape settled for it */
			shape = (resize && outW > 0 && outH > 0) ? std::make_pair(int64_t{1}, int64_t{1}) : fitted ? fitShape : shapeOf(s, sw, sh, square);
			fpsNum = ce_session_vsync_numerator(s);
			fpsDen = ce_session_vsync_denominator(s);
			if (fpsNum <= 0 || fpsDen <= 0) fpsNum = 60, fpsDen = 1;
			if (!open(why)) return false;
		}
		/* the sound's peaks, for the meters */
		{
			int16_t l = 0, r = 0;
			for (int32_t i = 0; i < pairs; i++)
			{
				l = std::max<int16_t>(l, static_cast<int16_t>(std::min(32767, std::abs(static_cast<int>(samples[2 * i])))));
				r = std::max<int16_t>(r, static_cast<int16_t>(std::min(32767, std::abs(static_cast<int>(samples[2 * i + 1])))));
			}
			std::lock_guard<std::mutex> lock(levelsM);
			peakL = std::max(peakL, l / 32767.0);
			peakR = std::max(peakR, r / 32767.0);
		}
		if (audioSync)
		{
			/* the sound as it came, the picture dropped or doubled to keep up */
			const int64_t total = fpsDen * kRate, one = total * 4 / 10, more = total * 9 / 10;
			extraAudio += static_cast<int64_t>(pairs) * fpsNum;
			if (extraAudio >= one)
			{
				if (!video(pic, why)) return false;
				extraAudio -= total;
			}
			while (extraAudio >= more)
			{
				if (!video(pic, why)) return false;
				extraAudio -= total;
			}
			return pairs == 0 || audio(samples, static_cast<size_t>(pairs) * 2, why);
		}
		/* a frame each time, and exactly a frame's worth of sound with it */
		if (!video(pic, why)) return false;
		const int64_t num = static_cast<int64_t>(kRate) * fpsDen + soundRemainder;
		const int64_t want = num / fpsNum;
		soundRemainder = num % fpsNum;
		if (samples != nullptr && pairs > 0) fifo.insert(fifo.end(), samples, samples + static_cast<size_t>(pairs) * 2);
		chunk.assign(static_cast<size_t>(want) * 2, 0);
		const size_t have = std::min(chunk.size(), fifo.size());
		std::copy(fifo.begin(), fifo.begin() + static_cast<std::ptrdiff_t>(have), chunk.begin());
		fifo.erase(fifo.begin(), fifo.begin() + static_cast<std::ptrdiff_t>(have));
		/* more than a second behind: the oldest goes */
		if (fifo.size() > static_cast<size_t>(kRate) * 2) fifo.erase(fifo.begin(), fifo.end() - kRate * 2);
		return audio(chunk.data(), chunk.size(), why);
	}
};

EncoderViewModel::EncoderViewModel(Dispatcher &dispatcher, SessionViewModel &session, std::string appDir)
	: ViewModel("encoder", dispatcher), session_(session), appDir_(std::move(appDir))
{
	expose("output", "the file the video is written to; its extension follows the command's container", output, true);
	expose("command", "the ffmpeg command that fills it (Chimera's preset or one's own)", commandLine, true);
	expose("preset", "the preset the command is, or \"Your own command\"", preset);
	expose("fromFrame", "the first frame encoded (a marker's)", fromFrame, true);
	expose("toFrame", "the last frame encoded, included (a marker's)", toFrame, true);
	expose("resize", "the picture made another size", resize, true);
	expose("width", "that size's width", width, true);
	expose("height", "that size's height", height, true);
	expose("pad", "kept in shape with black bars, not stretched; with oneFile, a smaller picture in the middle with borders", pad, true);
	expose("oneFile", "one file at the largest size: with no size asked for (resize), the range is played once first, "
		"without encoding, to find its largest picture, and every frame is written at that size (pad or stretched)", oneFile, true);
	expose("changeFrameRate", "the video written at frameRate frames a second, the game's frames repeated to keep to it", changeFrameRate, true);
	expose("frameRate", "that rate, 1 to 240 frames a second", frameRate, true);
	rateWatch_ = frameRate.changed.connect([this] {
		if (frameRate.get() < 1 || frameRate.get() > 240) frameRate.set(std::clamp<int64_t>(frameRate.get(), 1, 240));
	});
	expose("audioSync", "the sound kept whole, the picture's frames dropped or doubled to match it", audioSync, true);
	expose("captureOsd", "the counters, messages and what scripts draw are in the video (Chimera's Capture OSD)", captureOsd, true);
	expose("captureLua", "what scripts draw is in the video (Chimera's Capture Lua)", captureLua, true);
	osdTakesLua_ = captureOsd.changed.connect([this] {
		if (captureOsd.get()) captureLua.set(true);
	});
	luaOffTakesOsd_ = captureLua.changed.connect([this] {
		if (!captureLua.get()) captureOsd.set(false);
	});
	expose("phase", "idle, encoding, done, stopped or failed", phase);
	expose("step", "the step the encode is on: 0 for an encode of one step; 1 finding the largest picture, 2 writing (oneFile)", step);
	expose("status", "how it is going, or how it went", status);
	expose("framesDone", "frames written", framesDone);
	expose("frameCount", "frames to write", frameCount);
	expose("framesPerSecond", "average frames written a second over the current pass", framesPerSecond);
	expose("instantFramesPerSecond", "frames written a second over the last second", instantFramesPerSecond);
	expose("secondsLeft", "roughly how much longer", secondsLeft);
	expose("levelLeft", "the sound's left peak lately, 0 to 1", levelLeft);
	expose("levelRight", "the sound's right peak lately, 0 to 1", levelRight);
	expose("written", "the file last written", written);
	rows("presets", "Chimera's presets: the language key of the name, the command", presetRows_);

	auto follow = [this] {
		/* the box shows the preset the command is; the file the container's extension */
		const std::string c = commandLine.get();
		std::string name = "encoder.preset_own";
		for (const Preset &p : presets())
			if (c == p.command) name = p.key;
		preset.set(name);
		const std::string ext = extensionOf(c);
		if (!ext.empty() && !output.get().empty())
		{
			fs::path p(output.get());
			if (p.extension().string() != "." + ext)
			{
				p.replace_extension(ext);
				output.set(p.string());
			}
		}
	};
	follow();
	commandWatch_ = commandLine.changed.connect(follow);

	command("usePreset", "the preset's command into the command box", {"index"}, [this](const Args &a, std::string &error) -> Value {
		int64_t i = 0;
		if (!arg(a, 0, i, error)) return {};
		if (i < 0 || i >= static_cast<int64_t>(presets().size()))
		{
			error = tr("encoder.no_preset", {std::to_string(i)});
			return {};
		}
		commandLine.set(presets()[static_cast<size_t>(i)].command);
		return {};
	});
	command("currentSize", "the size boxes to the machine's picture times the window's scale (Current size): "
		"the picture's width and height at 1x, as Config > Display shows it, and the scale",
		{"width", "height", "scale"}, [this](const Args &a, std::string &error) -> Value {
			int64_t w = 0, h = 0, k = 0;
			if (!arg(a, 0, w, error) || !arg(a, 1, h, error) || !arg(a, 2, k, error)) return {};
			/* before the first picture: 640 x 480, as before */
			if (w <= 0 || h <= 0)
			{
				width.set(640);
				height.set(480);
				return {};
			}
			k = std::clamp<int64_t>(k, 1, 10);
			width.set(std::min<int64_t>(w * k, 8192));
			height.set(std::min<int64_t>(h * k, 8192));
			return {};
		});
	command("restoreDefaults", "the command, sync, size and frame rate back to a fresh install's (the file and markers stay)", {},
		[this](const Args &, std::string &) -> Value {
			commandLine.set(kDefaultCommand);
			audioSync.set(true);
			pad.set(false);
			resize.set(false);
			oneFile.set(false);
			changeFrameRate.set(false);
			return {};
		});
	command("suggest", "the file to write: the folder and name given, the command's extension", {"folder", "name"},
		[this](const Args &a, std::string &error) -> Value {
			std::string folder, name;
			if (!arg(a, 0, folder, error) || !arg(a, 1, name, error)) return {};
			suggestFile(folder, name);
			return output.get();
		});
	command("suggestForProject",
		"the file to write as the window opens: named for the open project (else the game, else \"video\") in the folder given. "
		"A file chosen by hand is kept while the same project is open; another project, or this one saved under "
		"another name, gets a file named for it",
		{"folder"}, [this](const Args &a, std::string &error) -> Value {
			std::string folder;
			if (!arg(a, 0, folder, error)) return {};
			const std::string project = session_.projectPath.get();
			const std::string game = session_.gameName.get();
			/* the project's own name: what is after the last slash or backslash, without its extension */
			std::string name = project.substr(project.find_last_of("/\\") == std::string::npos ? 0 : project.find_last_of("/\\") + 1);
			if (const size_t dot = name.find_last_of('.'); dot != std::string::npos && dot > 0) name.erase(dot);
			if (name.empty()) name = !game.empty() ? game : "video";
			const std::string key = project.empty() ? "game:" + game : "project:" + project;
			/* the first time, a file already given (by a script, say) is kept, as before */
			if (output.get().empty() || (opened_ && key != openedFor_)) suggestFile(folder, name);
			opened_ = true;
			openedFor_ = key;
			return output.get();
		});
	command("ffmpegPath", "the ffmpeg the encode runs, \"\" when there is none", {}, [this](const Args &, std::string &) -> Value {
		return ffmpegPath();
	});
	command("start", "winds the run to the first frame, encodes to the last, and gives the machine back", {},
		[this](const Args &, std::string &error) -> Value {
			if (job_)
			{
				error = tr("encoder.already_running");
				return {};
			}
			if (!session_.hasProject.get())
			{
				error = tr("main.open_a_project_first_a_video");
				return {};
			}
			if (toFrame.get() < fromFrame.get())
			{
				error = tr("session.end_before_start");
				return {};
			}
			if (output.get().empty())
			{
				error = tr("encoder.choose_file");
				return {};
			}
			if (splitCommandLine(commandLine.get()).empty())
			{
				error = tr("encoder.empty_command");
				return {};
			}
			const std::vector<std::string> words = splitCommandLine(commandLine.get());
			const bool lossless16x = std::find(words.begin(), words.end(), kLossless16x) != words.end();
			/* one is the window's picture, far larger than the machine's; the
			 * other is ffmpeg's work, which only copies here */
			if (lossless16x && (captureOsd.get() || changeFrameRate.get()))
			{
				error = tr("encoder.lossless16x_machine_only");
				return {};
			}
			const std::string ff = ffmpegPath();
			if (ff.empty())
			{
				error = tr("encoder.no_ffmpeg");
				return {};
			}
			const fs::path out(output.get());
			if (out.has_parent_path() && !fs::is_directory(out.parent_path()))
			{
				error = tr("encoder.no_folder", {out.parent_path().string()});
				return {};
			}
			auto job = std::make_shared<Job>();
			job->ffmpeg = ff;
			job->ext = out.extension().string();
			job->base = (out.parent_path() / out.stem()).string();
			job->command = commandLine.get();
			job->lossless16x = lossless16x;
			job->resize = resize.get();
			job->outW = static_cast<int32_t>(width.get());
			job->outH = static_cast<int32_t>(height.get());
			job->pad = pad.get();
			job->rate = changeFrameRate.get() ? frameRate.get() : 0;
			job->audioSync = audioSync.get();
			/* as Chimera's: the OSD takes what scripts draw with it */
			job->osd = captureOsd.get();
			job->lua = captureLua.get() || job->osd;
			job->compose = compose;
			job->session = &session_;
			job->from = fromFrame.get();
			job->paused = avPaused_;
			job->to = toFrame.get();
			if (job->resize && (job->outW < 2 || job->outH < 2))
			{
				error = tr("encoder.too_small");
				return {};
			}
			/* One file at the largest size: a first pass to find it, unless a size is asked for */
			job->largest = oneFile.get() && !job->resize;
			job->pass.store(job->largest ? 1 : 2);
			job_ = job;
			step.set(job->largest ? 1 : 0);
			phase.set("encoding");
			framesDone.set(0);
			frameCount.set(job->to - job->from + 1);
			framesPerSecond.set(0);
			instantFramesPerSecond.set(0);
			secondsLeft.set(0);
			status.set(tr("encoder.winding", {std::to_string(job->from)}));
			session_.borrowMachine(
				job->from, job->to, [job](ce_session *s, std::string &why) { return job->frame(s, why); },
				[job] {
					std::string why;
					if (!job->close(why) && job->error.empty()) job->error = why;
				},
				[this, job](int ended, std::string why) {
					const bool measuring = job->pass.load() == 1;
					if (!job->error.empty()) why += (why.empty() ? "" : " ") + job->error;
					const int64_t n = session_.borrowedFrames();
					framesDone.set(n);
					std::string files;
					for (const std::string &f : job->files) files += (files.empty() ? "" : ", ") + fs::path(f).filename().string();
					if (!job->files.empty()) written.set(job->files.front());
					if (ended == 0 && job->error.empty())
					{
						phase.set("done");
						status.set(tr("encoder.wrote", n, {files}));
					}
					else if (ended == 1 && measuring)
					{
						phase.set("stopped");
						status.set(tr("encoder.stopped_measuring") + (why.empty() ? "" : " " + why));
					}
					else if (ended == 1)
					{
						phase.set("stopped");
						status.set(tr("encoder.stopped_after", {std::to_string(n), std::to_string(frameCount.get())}) + (why.empty() ? "" : " " + why));
					}
					else
					{
						phase.set("failed");
						status.set(why.empty() ? tr("encoder.failed") : why);
					}
					levelLeft.set(0);
					levelRight.set(0);
					step.set(0);
					job_.reset();
				},
				job->largest ? 2 : 1,
				[this, job](std::string &) {
					job->settle();
					later([this, job] {
						if (job_ == job) step.set(2);
					});
					return true;
				});
			return {};
		});
	command("pauseAv", "the frames run from now on are not written, or are again (Chimera's client.pause_av and unpause_av)",
		{"paused"}, [this](const Args &a, std::string &error) -> Value {
			bool on = true;
			if (!arg(a, 0, on, error)) return {};
			avPaused_->store(on);
			return {};
		});
	command("stop", "ends the encode after the frame it is on; what was written stays, and plays", {},
		[this](const Args &, std::string &) -> Value {
			if (job_) session_.stopBorrow();
			return {};
		});
	command("poll", "reads how far the encode has got (the window asks five times a second)", {},
		[this](const Args &, std::string &) -> Value {
			poll();
			return {};
		});
}

EncoderViewModel::~EncoderViewModel()
{
	if (job_) session_.stopBorrow();
}

void EncoderViewModel::RecentRate::reset(double nowSeconds, int64_t frames)
{
	samples.clear();
	samples.emplace_back(nowSeconds, frames);
}

double EncoderViewModel::RecentRate::update(double nowSeconds, int64_t frames)
{
	if (samples.empty() || frames < samples.back().second)
	{
		reset(nowSeconds, frames);
		return 0.0;
	}
	if (frames == 0)
	{
		/* still winding to the first frame: move the origin forward so winding
		 * time does not dilute the initial instant FPS */
		reset(nowSeconds, 0);
		return 0.0;
	}
	if (nowSeconds > samples.back().first)
		samples.emplace_back(nowSeconds, frames);
	else
		samples.back().second = frames;
	while (samples.size() > 2 && nowSeconds - samples[1].first >= kWindowSeconds - 1e-9)
		samples.erase(samples.begin());
	const double dt = nowSeconds - samples.front().first;
	const int64_t dn = frames - samples.front().second;
	return dt > 0 ? static_cast<double>(dn) / dt : 0.0;
}

void EncoderViewModel::poll()
{
	if (!job_) return;
	const auto now = std::chrono::steady_clock::now();
	/* a second pass: its own count of frames, and its own speed */
	const int pass = job_->pass.load();
	if (pass != job_->shownPass)
	{
		if (job_->shownPass != 0)
		{
			job_->started = now;
			job_->recentRate.reset(0.0, 0);
		}
		job_->shownPass = pass;
	}
	const int64_t n = session_.borrowedFrames();
	framesDone.set(n);
	const double secs = std::chrono::duration<double>(now - job_->started).count();
	const double fps = secs > 0 ? n / secs : 0;
	const double instant = job_->recentRate.update(secs, n);
	framesPerSecond.set(fps);
	instantFramesPerSecond.set(instant);
	secondsLeft.set(fps > 0 ? (frameCount.get() - n) / fps : 0);
	/* One file at the largest size says which of its two steps this is */
	if (job_->largest && pass == 1)
	{
		if (n > 0) status.set(tr("encoder.step_measuring", {progressText(n, frameCount.get(), fps, instant)}));
	}
	else if (job_->largest && job_->fitted)
		status.set(tr("encoder.step_writing", {std::to_string(job_->fitW), std::to_string(job_->fitH), progressText(n, frameCount.get(), fps, instant)}));
	else if (n > 0) status.set(progressText(n, frameCount.get(), fps, instant));
	double l = 0, r = 0;
	{
		std::lock_guard<std::mutex> lock(job_->levelsM);
		l = job_->peakL;
		r = job_->peakR;
		job_->peakL = job_->peakR = 0;
	}
	/* the meters fall back slowly, as meters do */
	levelLeft.set(std::max(l, levelLeft.get() * 0.6));
	levelRight.set(std::max(r, levelRight.get() * 0.6));
}

std::string EncoderViewModel::progressText(int64_t done, int64_t total, double framesPerSecond, double instantFramesPerSecond)
{
	/* a count as Chimera's N0 writes it: 1,234 */
	auto grouped = [](int64_t n) {
		std::string text = std::to_string(n < 0 ? -n : n);
		for (int at = static_cast<int>(text.size()) - 3; at > 0; at -= 3) text.insert(static_cast<size_t>(at), ",");
		return n < 0 ? "-" + text : text;
	};
	const double shownFps = instantFramesPerSecond >= 0 ? instantFramesPerSecond : framesPerSecond;
	std::string text = tr("encoder.progress", {grouped(done), grouped(total), grouped(std::llround(shownFps))});
	if (instantFramesPerSecond >= 0)
		text += " (" + tr("session.average_fps", {grouped(std::llround(framesPerSecond))}) + ")";
	if (framesPerSecond > 0)
	{
		const int64_t left = static_cast<int64_t>(static_cast<double>(std::max<int64_t>(0, total - done)) / framesPerSecond);
		const int64_t h = left / 3600, m = left / 60 % 60, sec = left % 60;
		text += "   " + tr("encoder.remaining", {h >= 1 ? tr("encoder.hours_minutes", {std::to_string(h), std::to_string(m)})
										   : left >= 60 ? tr("encoder.minutes_seconds", {std::to_string(left / 60), std::to_string(sec)})
														: tr("encoder.seconds", {std::to_string(sec)})});
	}
	return text;
}

void EncoderViewModel::suggestFile(const std::string &folder, const std::string &name)
{
	const std::string ext = extensionOf(commandLine.get());
	output.set((fs::path(folder) / (name + "." + (ext.empty() ? std::string("mp4") : ext))).string());
}

std::string EncoderViewModel::ffmpegPath() const
{
	std::error_code ec;
	if (const char *env = std::getenv("CHIMERA_FFMPEG"); env != nullptr && *env != '\0')
		return fs::is_regular_file(env, ec) ? std::string(env) : std::string();
#ifdef _WIN32
	const char *name = "ffmpeg.exe";
#else
	const char *name = "ffmpeg";
#endif
	const fs::path dir(appDir_);
	/* the Qt bundle keeps it in bin/, Chimera's beside the program or in dll/; a build in build/dll */
	for (const fs::path &p : {dir / "bin" / name, dir / name, dir / "dll" / name, dir / ".." / ".." / ".." / "dll" / name})
		if (fs::is_regular_file(p, ec)) return fs::weakly_canonical(p, ec).string();
	return {};
}

} // namespace chimera::vm
